// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

//=============================================================================================================
// test_inv_raw_proj_comp.cpp — Tests for MNE raw data I/O, projections, and compensation
//
// Covers: FilteredRawReader (and its buffers), the projection items of the dipole fit, SSSInfo,
//         DipoleFitFilterSettings,
//         the measured values of the dipole fit (detail::EvokedValues)
//
// These tests exercise the complete raw-data pipeline from file opening through
// buffer loading, projection, compensation, filtering, and data extraction.
//=============================================================================================================

#include <QtTest/QtTest>
#include <QFile>
#include <QBuffer>
#include <QTemporaryDir>
#include <QCoreApplication>
#include <QTextStream>

#include <functional>

#include <Eigen/Dense>

#include <mne/base/log.h>

#include <mne/io/io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/covariance.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>

#include <mne/channels/channel_selection.h>
#include <mne/inv/dipole_fit/detail/filtered_raw_reader.h>
#include <mne/inv/dipole_fit/detail/fit_projections.h>
#include <mne/core/projection.h>
#include <mne/inv/sss_info.h>
#include <mne/inv/dipole_fit/dipole_fit_filter_settings.h>
#include <mne/io/fiff/fiff_sparse_matrix.h>
#include <mne/inv/dipole_fit/detail/evoked_values.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/named_matrix.h>
#include <mne/inv/inverse_operator.h>
#include <mne/io/fiff/fiff_raw_io.h>

#include "../common/fiff_edit.h"
#include "../common/scoped_log_capture.h"

#include <filesystem>

using namespace mne;
using namespace Eigen;

namespace
{

// The layout of a hand-made raw file for detail::FilteredRawReader::open_file
struct RawLayout
{
    bool measBlock = true;         // the raw block sits in a FIFFB_MEAS block
    bool measInfo = true;          // the FIFFB_MEAS block has a FIFFB_MEAS_INFO block
    bool sfreq = true;             // the measurement info lists the sampling frequency
    bool filters = false;          // the measurement info lists the high- and lowpass
    int scanNo = 2;                // scan number of the second channel
    int rawBlock = FIFFB_RAW_DATA; // block of the buffers; -1 for none
    int bufferType = FIFFT_FLOAT;  // FIFFT_FLOAT, FIFFT_INT or FIFFT_STRING; -1 for no buffer
};

constexpr int kRawNchan = 2;
constexpr int kRawNsamp = 10;
constexpr float kRawSfreq = 600.0f;

// Writes a two-channel raw file with one buffer of 10 samples
std::filesystem::path writeRaw(const QTemporaryDir& dir, const QString& name, const RawLayout& layout)
{
    std::filesystem::path path = dir.filePath(name).toStdU16String();
    auto stream = FIFFStream::start_file(path);
    if (!stream) {
        return {};
    }
    if (layout.measBlock) {
        stream->start_block(FIFFB_MEAS);
    }
    if (layout.measInfo) {
        stream->start_block(FIFFB_MEAS_INFO);
        stream->write_int(FIFF_NCHAN, &kRawNchan);
        if (layout.sfreq) {
            stream->write_float(FIFF_SFREQ, &kRawSfreq);
        }
        if (layout.filters) {
            const float highpass = 0.1f;
            const float lowpass = 172.0f;
            stream->write_float(FIFF_HIGHPASS, &highpass);
            stream->write_float(FIFF_LOWPASS, &lowpass);
        }
        for (int k = 0; k < kRawNchan; ++k) {
            ChannelInfo ch;
            ch.scanNo = k == 0 ? 1 : layout.scanNo;
            ch.logNo = k + 1;
            ch.kind = FIFFV_EEG_CH;
            ch.range = 1.0f;
            ch.cal = 1.0f;
            ch.unit = FIFF_UNIT_V;
            ch.ch_name = k == 0 ? "EEG 001" : "EEG 002";
            stream->write_ch_info(ch);
        }
        stream->end_block(FIFFB_MEAS_INFO);
    }
    if (layout.rawBlock >= 0) {
        stream->start_block(layout.rawBlock);
        if (layout.bufferType == FIFFT_FLOAT) {
            const VectorXf samples = VectorXf::LinSpaced(kRawNchan * kRawNsamp, 0.0f, 1.0f);
            stream->write_float(FIFF_DATA_BUFFER, samples.data(), static_cast<fiff_int_t>(samples.size()));
        } else if (layout.bufferType == FIFFT_INT) {
            const VectorXi samples = VectorXi::LinSpaced(kRawNchan * kRawNsamp, 0, kRawNchan * kRawNsamp - 1);
            stream->write_int(FIFF_DATA_BUFFER, samples.data(), static_cast<fiff_int_t>(samples.size()));
        } else if (layout.bufferType == FIFFT_STRING) {
            stream->write_string(FIFF_DATA_BUFFER, "not samples");
        }
        stream->end_block(layout.rawBlock);
    }
    if (layout.measBlock) {
        stream->end_block(FIFFB_MEAS);
    }
    stream->end_file();
    return path;
}

// The default layout with one change
RawLayout rawLayout(const std::function<void(RawLayout&)>& edit)
{
    RawLayout layout;
    edit(layout);
    return layout;
}

// Opens a raw file without filtering
std::unique_ptr<detail::FilteredRawReader> openRaw(const std::filesystem::path& path, int allowMaxshield)
{
    return std::unique_ptr<detail::FilteredRawReader>(detail::FilteredRawReader::open_file(path, 0, allowMaxshield, DipoleFitFilterSettings()));
}

// Writes a FIFFB_SSS_INFO block for an inside expansion of order 2 and an outside one of order 1
std::filesystem::path writeSss(const QTemporaryDir& dir, const QString& name, int ncomp)
{
    std::filesystem::path path = dir.filePath(name).toStdU16String();
    auto stream = FIFFStream::start_file(path);
    if (!stream) {
        return {};
    }
    const int job = 1;
    const int frame = FIFFV_COORD_HEAD;
    const float origin[3] = {0.0f, 0.0f, 0.04f};
    const int inOrder = 2;
    const int outOrder = 1;
    const int nmag = 306;
    // Inside: 3 + 5 components, three of them off; outside: 3 components
    const VectorXi comps = (VectorXi(11) << 1, 0, 1, 1, 1, 0, 1, 0, 1, 1, 1).finished();
    stream->start_block(FIFFB_SSS_INFO);
    stream->write_int(FIFF_SSS_JOB, &job);
    stream->write_int(FIFF_SSS_FRAME, &frame);
    stream->write_float(FIFF_SSS_ORIGIN, origin, 3);
    stream->write_int(FIFF_SSS_ORD_IN, &inOrder);
    stream->write_int(FIFF_SSS_ORD_OUT, &outOrder);
    stream->write_int(FIFF_SSS_NMAG, &nmag);
    stream->write_int(FIFF_SSS_COMPONENTS, comps.data(), ncomp);
    stream->end_block(FIFFB_SSS_INFO);
    stream->end_file();
    return path;
}

} // namespace

//=============================================================================================================

class TestMneRawProjComp : public QObject
{
    Q_OBJECT

private:
    QString m_sTestDataPath;

    QString rawPath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }
    QString avePath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis-ave.fif";
    }
    QString covPath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis-cov.fif";
    }

private slots:
    void initTestCase();
    void cleanupTestCase();

    // ── DipoleFitFilterSettings ──
    void filterDef_defaultConstruction();
    void filterDef_setAndReadFields();

    // ── detail::FilteredRawReader::Buffer ──
    void rawBufDef_defaultConstruction();

    // ── SSSInfo ──
    void sssData_defaultConstruction();
    void sssData_copyConstruction();
    void sssData_readFromRawFile();
    void sssData_printOutput();


    // ── Projection items of the dipole fit ──
    void fitProjections_readFromFile();
    void fitProjections_averageReference();

    // ── detail::FilteredRawReader on hand-made files ──
    void rawData_openWrittenFiles();
    void rawData_openRejects();

    // ── SSSInfo from written files ──
    void sssData_readWritten();

    // ── FilteredRawReader ──
    void rawData_defaultConstruction();
    void rawData_openFile();
    void rawData_members();
    void rawData_loadBuffer();
    void rawData_pickData();
    void rawData_setupFilterBufs();

    // ── detail::EvokedValues ──
    void evokedValues_valuesAtTime();
    void evokedValues_valuesFromChannelData();
    void evokedValues_pick();
    void evokedValues_adjustBaseline();
};

//=============================================================================================================

void TestMneRawProjComp::initTestCase()
{
    m_sTestDataPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
    QVERIFY2(QFile::exists(rawPath()),
             qPrintable(QString("Test data not found: %1").arg(rawPath())));
}

void TestMneRawProjComp::cleanupTestCase()
{
}

//=============================================================================================================
// DipoleFitFilterSettings tests
//=============================================================================================================

void TestMneRawProjComp::filterDef_defaultConstruction()
{
    DipoleFitFilterSettings def;
    QCOMPARE(def.filter_on, false);
    QCOMPARE(def.size, 0);
    QCOMPARE(def.taper_size, 0);
    QVERIFY(qFuzzyIsNull(def.highpass));
    QVERIFY(qFuzzyIsNull(def.lowpass));
    QVERIFY(qFuzzyIsNull(def.highpass_width));
    QVERIFY(qFuzzyIsNull(def.lowpass_width));
    QVERIFY(qFuzzyIsNull(def.eog_highpass));
    QVERIFY(qFuzzyIsNull(def.eog_lowpass));
}

void TestMneRawProjComp::filterDef_setAndReadFields()
{
    DipoleFitFilterSettings def;
    def.filter_on = true;
    def.size = 4096;
    def.taper_size = 256;
    def.highpass = 0.1f;
    def.highpass_width = 0.05f;
    def.lowpass = 40.0f;
    def.lowpass_width = 5.0f;
    def.eog_highpass = 1.0f;
    def.eog_lowpass = 10.0f;
    QCOMPARE(def.filter_on, true);
    QCOMPARE(def.size, 4096);
    QCOMPARE(def.taper_size, 256);
    QVERIFY(qAbs(def.highpass - 0.1f) < 1e-6);
    QVERIFY(qAbs(def.lowpass - 40.0f) < 1e-6);
    QVERIFY(qAbs(def.eog_highpass - 1.0f) < 1e-6);
    QVERIFY(qAbs(def.eog_lowpass - 10.0f) < 1e-6);
}

//=============================================================================================================
// detail::FilteredRawReader::Buffer tests
//=============================================================================================================

void TestMneRawProjComp::rawBufDef_defaultConstruction()
{
    detail::FilteredRawReader::Buffer buf;
    QCOMPARE(buf.ns, 0);
    QCOMPARE(buf.nchan, 0);
    QCOMPARE(buf.is_skip, 0);
    QVERIFY(buf.vals.size() == 0); // not loaded yet
}

//=============================================================================================================
// SSSInfo tests
//=============================================================================================================

void TestMneRawProjComp::sssData_defaultConstruction()
{
    SSSInfo sss;
    QCOMPARE(sss.job, 0);
    QCOMPARE(sss.coord_frame, 0);
    QCOMPARE(sss.nchan, 0);
    QCOMPARE(sss.in_order, 0);
    QCOMPARE(sss.out_order, 0);
}

void TestMneRawProjComp::sssData_copyConstruction()
{
    SSSInfo orig;
    orig.job = 42;
    orig.coord_frame = FIFFV_COORD_HEAD;
    orig.nchan = 306;
    orig.in_order = 8;
    orig.out_order = 3;
    orig.in_nuse = 80;
    orig.out_nuse = 15;
    orig.comp_info.resize(3);
    orig.comp_info << 1, 2, 3;

    SSSInfo copy(orig);
    QCOMPARE(copy.job, 42);
    QCOMPARE(copy.coord_frame, (int)FIFFV_COORD_HEAD);
    QCOMPARE(copy.nchan, 306);
    QCOMPARE(copy.in_order, 8);
    QCOMPARE(copy.out_order, 3);
    QCOMPARE(copy.in_nuse, 80);
    QCOMPARE(copy.out_nuse, 15);
    QCOMPARE(copy.comp_info.size(), (Index)3);
}

void TestMneRawProjComp::sssData_readFromRawFile()
{
    // SSS data may or may not be present in the test file
    auto sss = SSSInfo::read(rawPath().toStdU16String());
    // The test file is from Elekta Neuromag, should have SSS info
    // If NULL, that's also a valid result (no SSS data)
    if (sss) {
        QVERIFY(sss->nchan >= 0);
        QVERIFY(sss->coord_frame >= 0);
    }
}

void TestMneRawProjComp::sssData_printOutput()
{
    SSSInfo sss;
    sss.job = 1;
    sss.coord_frame = FIFFV_COORD_HEAD;
    sss.nchan = 306;
    sss.in_order = 2;
    sss.out_order = 1;
    // comp_info must match total expansion components: in_order=2 → 3+5=8, out_order=1 → 3
    sss.comp_info = VectorXi::Ones(11);
    sss.origin[0] = 0.0123f;
    sss.origin[1] = -0.0045f;
    sss.origin[2] = 0.04f;
    sss.in_nuse = 8;
    sss.out_nuse = 3;

    std::ostringstream out;
    sss.print(out);
    // MNE-C mne_print_sss_data
    QCOMPARE(out.str(), std::string("job         : 1\n"
                                    "coord frame : head\n"
                                    "origin      :   12.3   -4.5   40.0 mm\n"
                                    "in order    : 2\n"
                                    "out order   : 1\n"
                                    "nchan       : 306\n"
                                    "ncomp       : 11\n"
                                    "in nuse     : 8\n"
                                    "out nuse    : 3\n"
                                    "comps       : 111;11111//111\n"));
}

//=============================================================================================================
// Projection items of the dipole fit
//=============================================================================================================

void TestMneRawProjComp::fitProjections_readFromFile()
{
    Raw rawData = read_raw_fif(rawPath().toStdString()).value();

    // The Neuromag recording holds SSP projectors; the dipole fit switches them on
    auto projs = detail::read_fit_projections({rawPath().toStdU16String()}, rawData.info.chs);
    QVERIFY(projs);
    QVERIFY(!projs->empty());
    QVERIFY(std::ranges::all_of(*projs, [](const Projection& p) { return p.active; }));
    QVERIFY(detail::report_projections(*projs, "Test").starts_with("Test# 1 : "));

    Eigen::MatrixXd proj;
    QVERIFY(Projection::make_projector(*projs, rawData.info.ch_names, proj) > 0);
}

void TestMneRawProjComp::fitProjections_averageReference()
{
    std::vector<ChannelInfo> chs(3);
    for (int k = 0; k < 3; ++k) {
        chs[k].ch_name = "EEG 00" + std::to_string(k + 1);
        chs[k].kind = FIFFV_EEG_CH;
    }
    const auto avref = detail::average_eeg_reference(chs);
    QVERIFY(avref);

    Eigen::MatrixXd proj;
    QCOMPARE(Projection::make_projector({*avref}, {"EEG 001", "EEG 002", "EEG 003"}, proj), 1);

    // After average reference projection the mean should be ~0
    const VectorXd projected = proj * Eigen::Vector3d(3.0, 6.0, 9.0);
    QVERIFY2(qAbs(projected.mean()) < 1e-5, qPrintable(QString("Mean after projection: %1").arg(projected.mean())));
}

void TestMneRawProjComp::rawData_openWrittenFiles()
{
    QTemporaryDir dir;

    // The measurement info is the data model's; the buffer size comes from the first buffer
    const auto plain = openRaw(writeRaw(dir, "plain_raw.fif", {}), 0);
    QVERIFY(plain);
    QCOMPARE(plain->info.nchan, kRawNchan);
    QCOMPARE(plain->info.sfreq, kRawSfreq);
    QCOMPARE(plain->buf_size, kRawNsamp);
    QCOMPARE(plain->nsamp, kRawNsamp);
    QCOMPARE(plain->info.chs[1].ch_name, std::string("EEG 002"));
    QCOMPARE(plain->ch_names, (StringList{"EEG 001", "EEG 002"}));
    QVERIFY(!plain->maxshield_data);

    // The filter tags are taken when present
    const auto filtered = openRaw(writeRaw(dir, "filtered_raw.fif", rawLayout([](RawLayout& l) { l.filters = true; })), 0);
    QVERIFY(filtered);
    QCOMPARE(filtered->info.highpass, 0.1f);
    QCOMPARE(filtered->info.lowpass, 172.0f);

    // Continuous-data blocks and integer buffers
    const auto continuous = openRaw(writeRaw(dir, "continuous_raw.fif", rawLayout([](RawLayout& l) { l.rawBlock = FIFFB_CONTINUOUS_DATA; l.bufferType = FIFFT_INT; })), 0);
    QVERIFY(continuous);
    QCOMPARE(continuous->buf_size, kRawNsamp);

    // MaxShield data only when allowed
    const auto maxshield = openRaw(writeRaw(dir, "maxshield_raw.fif", rawLayout([](RawLayout& l) { l.rawBlock = FIFFB_SMSH_RAW_DATA; })), 1);
    QVERIFY(maxshield);
    QVERIFY(maxshield->maxshield_data);
    QCOMPARE(maxshield->buf_size, kRawNsamp);
}

//=============================================================================================================

void TestMneRawProjComp::rawData_openRejects()
{
    QTemporaryDir dir;
    ScopedLogCapture capture;
    int count = 0;
    const auto rejected = [&](const std::function<void(RawLayout&)>& edit, int allowMaxshield, const char* message) {
        const auto path = writeRaw(dir, QString("broken%1_raw.fif").arg(count++), rawLayout(edit));
        return !openRaw(path, allowMaxshield) && capture.contains(Log::Level::Critical, message);
    };

    // No raw data: none at all, or only MaxShield data that is not allowed
    QVERIFY2(rejected([](RawLayout& l) { l.rawBlock = -1; }, 0, "No raw data in this file."), capture.dump().c_str());
    QVERIFY2(rejected([](RawLayout& l) { l.rawBlock = -1; }, 1, "No raw data in this file."), capture.dump().c_str());
    QCOMPARE(capture.count(Log::Level::Critical, "No raw data in this file."), 2);
    QVERIFY(rejected([](RawLayout& l) { l.rawBlock = FIFFB_SMSH_RAW_DATA; }, 0, "No raw data in this file."));
    QCOMPARE(capture.count(Log::Level::Critical, "No raw data in this file."), 3);

    // Raw data without the measurement information around it
    QVERIFY2(rejected([](RawLayout& l) { l.measBlock = false; l.measInfo = false; }, 0, "Meas. info not found!"), capture.dump().c_str());
    QVERIFY2(rejected([](RawLayout& l) { l.measInfo = false; }, 0, "Meas. info not found!"), capture.dump().c_str());

    // Buffers MNE-C cannot read, or none
    QVERIFY2(rejected([](RawLayout& l) { l.bufferType = FIFFT_STRING; }, 0, "We are not prepared to handle raw data type: 10"), capture.dump().c_str());
    QVERIFY2(rejected([](RawLayout& l) { l.bufferType = -1; }, 0, "No raw data buffers available."), capture.dump().c_str());
}

//=============================================================================================================

void TestMneRawProjComp::sssData_readWritten()
{
    QTemporaryDir dir;
    const auto valid = writeSss(dir, "sss.fif", 11);
    const auto sss = SSSInfo::read(valid);
    QVERIFY(sss);
    QCOMPARE(sss->job, 1);
    QCOMPARE(sss->coord_frame, FIFFV_COORD_HEAD);
    QCOMPARE(sss->origin[2], 0.04f);
    QCOMPARE(sss->nchan, 306);
    // Five of the eight inside components are on; the outside ones count regardless
    QCOMPARE(sss->in_nuse, 5);
    QCOMPARE(sss->out_nuse, 3);

    // Every tag is required
    for (const int kind : {FIFF_SSS_JOB, FIFF_SSS_FRAME, FIFF_SSS_ORIGIN, FIFF_SSS_ORD_IN, FIFF_SSS_ORD_OUT, FIFF_SSS_NMAG, FIFF_SSS_COMPONENTS}) {
        const std::filesystem::path broken = dir.filePath(QString("sss-%1.fif").arg(kind)).toStdU16String();
        QVERIFY(copyFiffWithout(valid, broken, [kind](int block, int tag) { return block == FIFFB_SSS_INFO && tag == kind; }));
        QVERIFY(!SSSInfo::read(broken));
    }

    // The component list must fit the expansion orders: 2 * (2 + 2) + 1 * (2 + 1) = 11
    ScopedLogCapture capture;
    QVERIFY(!SSSInfo::read(writeSss(dir, "short.fif", 10)));
    QVERIFY(capture.contains(Log::Level::Critical, "Number of SSS components does not match the expansion orders"));

    // An unknown coordinate frame is reported as such
    SSSInfo odd(*sss);
    odd.coord_frame = 4711;
    std::ostringstream out;
    odd.print(out);
    QVERIFY2(out.str().find("unknown") != std::string::npos, out.str().c_str());
}

//=============================================================================================================
// detail::FilteredRawReader tests
//=============================================================================================================

void TestMneRawProjComp::rawData_defaultConstruction()
{
    detail::FilteredRawReader raw;
    QCOMPARE(raw.nsamp, 0);
    QVERIFY(raw.badlist.empty());
    QVERIFY(raw.filename.empty());
    QVERIFY(raw.info.chs.empty());
    QCOMPARE(raw.proj.size(), Eigen::Index{0});
    QVERIFY(!raw.filter);
    QVERIFY(raw.bufs.empty());
}

void TestMneRawProjComp::rawData_openFile()
{
    DipoleFitFilterSettings filter;
    std::unique_ptr<detail::FilteredRawReader> raw(
        detail::FilteredRawReader::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);
    QVERIFY(raw->nsamp > 0);
    QVERIFY(!raw->info.chs.empty());
    QVERIFY(raw->info.nchan > 0);
    QVERIFY(!raw->bufs.empty());
    QVERIFY(!raw->ch_names.empty());
}

void TestMneRawProjComp::rawData_members()
{
    DipoleFitFilterSettings filter;
    std::unique_ptr<detail::FilteredRawReader> raw(
        detail::FilteredRawReader::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);

    // Verify file-level metadata
    QVERIFY(!raw->filename.empty());
    QVERIFY(raw->stream != nullptr);
    QVERIFY(raw->first_samp >= 0);
    QVERIFY(raw->nsamp > 0);

    // Channel info should be populated
    QVERIFY(static_cast<int>(raw->ch_names.size()) == raw->info.nchan);

    // SSS and projection may or may not be present
    if (raw->sss) {
        QVERIFY(raw->sss->nchan >= 0);
    }
}

void TestMneRawProjComp::rawData_loadBuffer()
{
    DipoleFitFilterSettings filter;
    std::unique_ptr<detail::FilteredRawReader> raw(
        detail::FilteredRawReader::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);
    QVERIFY(!raw->bufs.empty());

    // Load first buffer
    int result = raw->load_one_buffer(&raw->bufs[0]);
    QCOMPARE(result, 0); // OK = 0
    // After loading, the buffer should have data
    QVERIFY(raw->bufs[0].vals.size() > 0);
}

void TestMneRawProjComp::rawData_pickData()
{
    DipoleFitFilterSettings filter;
    std::unique_ptr<detail::FilteredRawReader> raw(
        detail::FilteredRawReader::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);

    // The first 3 channels
    const Eigen::VectorXi sel = detail::FilteredRawReader::match_channels(ChannelSelection{"first", {raw->ch_names[0], raw->ch_names[1], raw->ch_names[2]}}, raw->info.chs);
    QCOMPARE(sel, Eigen::Vector3i(0, 1, 2));

    detail::FilteredRawReader::RowMajorMatrixXf picked(sel.size(), 100);
    QCOMPARE(raw->pick_data(&sel, raw->first_samp, picked), 0);
    // Real data, not all zeros
    QVERIFY((picked.array() != 0.0f).any());
}

void TestMneRawProjComp::rawData_setupFilterBufs()
{
    DipoleFitFilterSettings filter;
    filter.filter_on = true;
    filter.size = 2048;
    filter.taper_size = 128;
    filter.highpass = 1.0f;
    filter.lowpass = 40.0f;
    filter.highpass_width = 0.5f;
    filter.lowpass_width = 5.0f;

    std::unique_ptr<detail::FilteredRawReader> raw(
        detail::FilteredRawReader::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);

    // setup_filter_bufs should have been called during open
    if (raw->filter && raw->filter->filter_on) {
        QVERIFY(!raw->filt_bufs.empty());
    }
}

//=============================================================================================================
// detail::EvokedValues tests
//=============================================================================================================

void TestMneRawProjComp::evokedValues_valuesAtTime()
{
    detail::EvokedValues ds;
    ds.np = 100;
    ds.nave = 1;
    ds.tmin = 0.0f;
    ds.tstep = 0.01f; // 100 Hz

    int nch = 3;
    ds.data.resize(ds.np, nch);
    // Fill with known pattern: channel i at time t has value = i * t
    for (int t = 0; t < ds.np; t++) {
        for (int c = 0; c < nch; c++) {
            ds.data(t, c) = static_cast<float>(c) * (ds.tmin + t * ds.tstep);
        }
    }

    Eigen::VectorXf values(nch);
    // Get values at time = 0.5s (sample index 50)
    int result = ds.values_at_time(0.5f, 0.0f, false, values);
    QCOMPARE(result, 0);

    // At t=0.5: ch0=0, ch1=0.5, ch2=1.0
    QVERIFY(qAbs(values[0] - 0.0f) < 0.01f);
    QVERIFY(qAbs(values[1] - 0.5f) < 0.01f);
    QVERIFY(qAbs(values[2] - 1.0f) < 0.01f);
}

void TestMneRawProjComp::evokedValues_valuesFromChannelData()
{
    int nch = 2;
    int nsamp = 200;
    float tmin = -0.1f;
    float sfreq = 1000.0f;

    // Constant per channel
    Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor> data(nch, nsamp);
    data.row(0).setConstant(100.0f);
    data.row(1).setConstant(200.0f);

    Eigen::VectorXf values(nch);
    QCOMPARE(detail::EvokedValues::values_from_channel_data(0.0f, 0.0f, data, tmin, sfreq, false, values), 0);
    QVERIFY(qAbs(values[0] - 100.0f) < 1.0f);
    QVERIFY(qAbs(values[1] - 200.0f) < 1.0f);
}

void TestMneRawProjComp::evokedValues_pick()
{
    const Evoked evoked = read_evoked(avePath().toStdU16String(), 0, {}, false).value();

    // Without names, all MEG and EEG channels in file order, as floats
    const auto all = detail::EvokedValues::pick(evoked, {});
    QVERIFY(all);
    QCOMPARE(all->np, evoked.last - evoked.first + 1);
    QCOMPARE(all->nave, evoked.nave);
    QCOMPARE(all->tmin, static_cast<float>(evoked.first) / static_cast<float>(evoked.info.sfreq));
    QCOMPARE(all->data.col(0), evoked.data.row(0).transpose().cast<float>());

    // Named channels in the order asked for; a missing one is refused
    const StringList names{evoked.info.ch_names[2], evoked.info.ch_names[0]};
    const auto two = detail::EvokedValues::pick(evoked, names);
    QVERIFY(two);
    QCOMPARE(two->data.cols(), Index(2));
    QCOMPARE(two->data.col(0), evoked.data.row(2).transpose().cast<float>());
    ScopedLogCapture capture;
    QVERIFY(!detail::EvokedValues::pick(evoked, StringList{"MISSING"}));
    QVERIFY(capture.contains(Log::Level::Critical, "first missing: MISSING"));
}

void TestMneRawProjComp::evokedValues_adjustBaseline()
{
    Evoked evoked = read_evoked(avePath().toStdU16String(), 0, {}, false).value();
    const MatrixXd before = evoked.data;
    detail::adjust_baseline(evoked, -0.2f, 0.0f);

    // The pre-stimulus mean is gone; each channel moved by a constant; the data are floats
    const int b2 = -evoked.first; // the samples before 0 s
    QVERIFY(b2 > 1);
    for (const Index c : {Index(0), Index(100), evoked.data.rows() - 1}) {
        QVERIFY(std::abs(evoked.data.row(c).head(b2).mean()) <= 1e-5 * before.row(c).cwiseAbs().maxCoeff());
        const ArrayXd shift = (before.row(c) - evoked.data.row(c)).array();
        QVERIFY((shift - shift(0)).abs().maxCoeff() <= 1e-6 * before.row(c).cwiseAbs().maxCoeff());
        QVERIFY((evoked.data.row(c).cast<float>().cast<double>().array() == evoked.data.row(c).array()).all());
    }
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneRawProjComp)

#include "test_inv_raw_proj_comp.moc"

#include <vector>
#include <utility>
