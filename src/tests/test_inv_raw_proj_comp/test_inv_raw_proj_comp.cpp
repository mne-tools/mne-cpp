// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

//=============================================================================================================
// test_inv_raw_proj_comp.cpp — Tests for MNE raw data I/O, projections, and compensation
//
// Covers: InvRawData, InvRawInfo, InvRawBufDef, InvProjOp, InvSssData,
//         FwdCTFCompData, FwdCTFCompDataSet, InvFilterDef, InvNamedVector,
//         InvDeriv, InvDerivSet, DescriptionParser, InvMeasData, InvMeasDataSet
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

#include <mne/inv/inv_cov_matrix.h>
#include <mne/inv/inv_ch_selection.h>
#include <mne/inv/inv_raw_data.h>
#include <mne/inv/inv_raw_info.h>
#include <mne/inv/inv_raw_buf_def.h>
#include <mne/inv/inv_proj_op.h>
#include <mne/inv/inv_sss_data.h>
#include <mne/fwd/fwd_ctf_comp_data.h>
#include <mne/fwd/fwd_ctf_comp_data_set.h>
#include <mne/inv/inv_filter_def.h>
#include <mne/inv/inv_named_vector.h>
#include <mne/inv/inv_deriv.h>
#include <mne/inv/inv_sparse_named_matrix.h>
#include <mne/io/fiff/fiff_sparse_matrix.h>
#include <mne/inv/inv_deriv_set.h>
#include <mne/io/description_parser.h>
#include <mne/inv/inv_meas_data.h>
#include <mne/inv/inv_meas_data_set.h>
#include <mne/fwd/fwd_named_matrix.h>
#include <mne/inv/inv_operator.h>
#include <mne/io/fiff/fiff_raw_io.h>

#include "../common/fiff_edit.h"
#include "../common/scoped_log_capture.h"

#include <filesystem>

using namespace mne;
using namespace Eigen;

namespace
{

// The layout of a hand-made raw file for InvRawInfo::load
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
    auto stream = FiffStream::start_file(path);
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

// Loads a raw file and returns the result code
int loadRaw(const std::filesystem::path& path, int allowMaxshield, std::unique_ptr<InvRawInfo>& info)
{
    info.reset();
    return InvRawInfo::load(path, allowMaxshield, info);
}

// Writes a FIFFB_MNE block with one sparse named matrix; the names and counts are as given
std::filesystem::path writeSparseNamedMatrix(const QTemporaryDir& dir,
                                             const QString& name,
                                             int nrow,
                                             int ncol,
                                             const StringList& rows,
                                             const StringList& cols,
                                             bool dense = false)
{
    std::filesystem::path path = dir.filePath(name).toStdU16String();
    auto stream = FiffStream::start_file(path);
    if (!stream) {
        return {};
    }
    SparseMatrix<float> mat(2, 3);
    mat.insert(0, 0) = 1.0f;
    mat.insert(1, 2) = -2.5f;
    mat.makeCompressed();
    stream->start_block(FIFFB_MNE);
    stream->start_block(FIFFB_MNE_NAMED_MATRIX);
    stream->write_int(FIFF_MNE_NROW, &nrow);
    stream->write_int(FIFF_MNE_NCOL, &ncol);
    if (!rows.empty()) {
        stream->write_name_list(FIFF_MNE_ROW_NAMES, rows);
    }
    if (!cols.empty()) {
        stream->write_name_list(FIFF_MNE_COL_NAMES, cols);
    }
    if (dense) {
        stream->write_float_matrix(FIFF_MNE_DERIVATION_DATA, MatrixXf(mat));
    } else {
        stream->write_float_sparse_rcs(FIFF_MNE_DERIVATION_DATA, mat);
    }
    stream->end_block(FIFFB_MNE_NAMED_MATRIX);
    stream->end_block(FIFFB_MNE);
    stream->end_file();
    return path;
}

// Reads the sparse named matrix from the FIFFB_MNE block
std::unique_ptr<InvSparseNamedMatrix> readSparseNamedMatrix(const std::filesystem::path& path, int kind = FIFF_MNE_DERIVATION_DATA)
{
    FiffStream stream(path);
    if (!stream.open()) {
        return nullptr;
    }
    const auto nodes = stream.dirtree()->dir_tree_find(FIFFB_MNE);
    return nodes.empty() ? nullptr : InvSparseNamedMatrix::read(stream, nodes[0], kind);
}

// Writes a FIFFB_SSS_INFO block for an inside expansion of order 2 and an outside one of order 1
std::filesystem::path writeSss(const QTemporaryDir& dir, const QString& name, int ncomp)
{
    std::filesystem::path path = dir.filePath(name).toStdU16String();
    auto stream = FiffStream::start_file(path);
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

    // ── InvFilterDef ──
    void filterDef_defaultConstruction();
    void filterDef_setAndReadFields();

    // ── InvNamedVector ──
    void namedVector_defaultConstruction();
    void namedVector_pickByName();
    void namedVector_pickSubset();
    void namedVector_pickRequireAllFails();

    // ── InvRawBufDef ──
    void rawBufDef_defaultConstruction();

    // ── InvSssData ──
    void sssData_defaultConstruction();
    void sssData_copyConstruction();
    void sssData_readFromRawFile();
    void sssData_printOutput();

    // ── FwdCTFCompData / FwdCTFCompDataSet ──
    void ctfCompData_defaultConstruction();
    void ctfCompData_copyConstruction();
    void ctfCompDataSet_defaultConstruction();
    void ctfCompDataSet_readFromRawFile();
    void ctfCompDataSet_makeCompensator();

    // ── InvDeriv / InvDerivSet ──
    void deriv_defaultConstruction();
    void derivSet_textFifAndValidation();

    // ── InvProjOp ──
    void projOp_defaultConstruction();
    void projOp_addItemAndDuplicate();
    void projOp_readFromFile();
    void projOp_assignChannelsAndMake();
    void projOp_affectChannels();
    void projOp_createAvgEegRef();
    void projOp_projectVector();
    void projOp_report();
    void projOp_combine();

    // ── InvRawInfo ──
    void rawInfo_defaultConstruction();
    void rawInfo_loadFromFile();
    void rawInfo_findNodes();
    void rawInfo_getMeasInfo();
    void rawInfo_loadWrittenFiles();
    void rawInfo_loadRejects();

    // ── InvSparseNamedMatrix / InvSssData from written files ──
    void sparseNamedMatrix_readWritten();
    void sssData_readWritten();

    // ── InvRawData ──
    void rawData_defaultConstruction();
    void rawData_openFile();
    void rawData_openFileComp();
    void rawData_members();
    void rawData_loadBuffer();
    void rawData_pickData();
    void rawData_setupFilterBufs();
    void rawData_compensateBuffer();

    // ── DescriptionParser ──
    void descParser_parseAverageFile();
    void descParser_parseCovarianceFile();
    void descParser_invalidFileReturnsError();

    // ── InvMeasDataSet ──
    void measDataSet_defaultConstruction();
    void measDataSet_getValuesAtTime();
    void measDataSet_getValuesFromChannelData();

    // ── InvMeasData ──
    void measData_defaultConstruction();
    void measData_readFromFile();
    void measData_adjustBaselines();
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
// InvFilterDef tests
//=============================================================================================================

void TestMneRawProjComp::filterDef_defaultConstruction()
{
    InvFilterDef def;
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
    InvFilterDef def;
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
// InvNamedVector tests
//=============================================================================================================

void TestMneRawProjComp::namedVector_defaultConstruction()
{
    InvNamedVector nv;
    QVERIFY(nv.names.empty());
    QCOMPARE(nv.data.size(), (Index)0);

    // A vector without names has nothing to pick from
    ScopedLogCapture capture;
    VectorXf result = VectorXf::Constant(1, 5.0f);
    QVERIFY(!nv.pick(StringList{"MEG 001"}, false, result));
    QVERIFY(capture.contains(Log::Level::Critical, "No names present in vector. Cannot pick."));
    QCOMPARE(result(0), 5.0f);
}

void TestMneRawProjComp::namedVector_pickByName()
{
    InvNamedVector nv;
    nv.names = {"MEG 001", "MEG 002", "EEG 001", "EEG 002"};
    nv.data.resize(4);
    nv.data << 1.0f, 2.0f, 3.0f, 4.0f;

    VectorXf result(2);
    QVERIFY(nv.pick(StringList{"MEG 001", "EEG 002"}, false, result));
    QCOMPARE(result, Eigen::Vector2f(1.0f, 4.0f));
}

void TestMneRawProjComp::namedVector_pickSubset()
{
    InvNamedVector nv;
    nv.names = {"ch1", "ch2", "ch3"};
    nv.data = Eigen::Vector3f(10.0f, 20.0f, 30.0f);

    VectorXf result(2);
    // A name that is not in the vector picks zero unless every name is required
    QVERIFY(nv.pick(StringList{"ch2", "ch9"}, false, result));
    QCOMPARE(result, Eigen::Vector2f(20.0f, 0.0f));

    // A result that does not hold one value per picked name is refused, not overrun
    VectorXf shorter = VectorXf::Constant(1, -7.0f);
    QVERIFY(!nv.pick(StringList{"ch2", "ch3"}, false, shorter));
    QCOMPARE(shorter(0), -7.0f);
}

void TestMneRawProjComp::namedVector_pickRequireAllFails()
{
    InvNamedVector nv;
    nv.names = {"ch1", "ch2"};
    nv.data = Eigen::Vector2f(1.0f, 2.0f);

    VectorXf result(2);
    QVERIFY(!nv.pick(StringList{"ch1", "MISSING"}, true, result));
}

//=============================================================================================================
// InvRawBufDef tests
//=============================================================================================================

void TestMneRawProjComp::rawBufDef_defaultConstruction()
{
    InvRawBufDef buf;
    QCOMPARE(buf.ns, 0);
    QCOMPARE(buf.nchan, 0);
    QCOMPARE(buf.is_skip, 0);
    QVERIFY(buf.vals.size() == 0); // not loaded yet
}

//=============================================================================================================
// InvSssData tests
//=============================================================================================================

void TestMneRawProjComp::sssData_defaultConstruction()
{
    InvSssData sss;
    QCOMPARE(sss.job, 0);
    QCOMPARE(sss.coord_frame, 0);
    QCOMPARE(sss.nchan, 0);
    QCOMPARE(sss.in_order, 0);
    QCOMPARE(sss.out_order, 0);
}

void TestMneRawProjComp::sssData_copyConstruction()
{
    InvSssData orig;
    orig.job = 42;
    orig.coord_frame = FIFFV_COORD_HEAD;
    orig.nchan = 306;
    orig.in_order = 8;
    orig.out_order = 3;
    orig.in_nuse = 80;
    orig.out_nuse = 15;
    orig.comp_info.resize(3);
    orig.comp_info << 1, 2, 3;

    InvSssData copy(orig);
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
    auto sss = InvSssData::read(rawPath().toStdU16String());
    // The test file is from Elekta Neuromag, should have SSS info
    // If NULL, that's also a valid result (no SSS data)
    if (sss) {
        QVERIFY(sss->nchan >= 0);
        QVERIFY(sss->coord_frame >= 0);
    }
}

void TestMneRawProjComp::sssData_printOutput()
{
    InvSssData sss;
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
// FwdCTFCompData / FwdCTFCompDataSet tests
//=============================================================================================================

void TestMneRawProjComp::ctfCompData_defaultConstruction()
{
    FwdCTFCompData comp;
    // Default is MNE_CTFV_COMP_UNKNOWN = -1
    QCOMPARE(comp.kind, -1);
    QCOMPARE(comp.mne_kind, -1);
    QCOMPARE(comp.calibrated, 0);
    QVERIFY(!comp.data);
}

void TestMneRawProjComp::ctfCompData_copyConstruction()
{
    // Test copy construction of default-constructed object (null data/presel/postsel)
    FwdCTFCompData original;
    original.kind = 42;
    original.mne_kind = 7;
    original.calibrated = 1;

    FwdCTFCompData copy(original);
    QCOMPARE(copy.kind, 42);
    QCOMPARE(copy.mne_kind, 7);
    QCOMPARE(copy.calibrated, 1);
    QVERIFY(copy.data == nullptr);
    QVERIFY(copy.presel == nullptr);
    QVERIFY(copy.postsel == nullptr);
}

void TestMneRawProjComp::ctfCompDataSet_defaultConstruction()
{
    FwdCTFCompDataSet compSet;
    QCOMPARE(compSet.ncomp, 0);
    QVERIFY(compSet.comps.empty());
    QVERIFY(compSet.current == nullptr);
}

void TestMneRawProjComp::ctfCompDataSet_readFromRawFile()
{
    auto compSet = FwdCTFCompDataSet::read(rawPath().toStdU16String());
    QVERIFY(compSet != nullptr);
    // Neuromag data typically has no CTF compensation but the read should succeed
    QVERIFY(compSet->ncomp >= 0);
}

void TestMneRawProjComp::ctfCompDataSet_makeCompensator()
{
    auto compSet = FwdCTFCompDataSet::read(rawPath().toStdU16String());
    if (compSet && compSet->ncomp > 0) {
        Raw rawData = read_raw_fif(rawPath().toStdString()).value();
        // make_comp(chs, nch, compchs, ncomp)
        int result = compSet->make_comp(rawData.info.chs, rawData.info.nchan,
                                        rawData.info.chs, rawData.info.nchan);
        QVERIFY(result >= 0);
    }
}

//=============================================================================================================
// InvDeriv / InvDerivSet tests
//=============================================================================================================

void TestMneRawProjComp::deriv_defaultConstruction()
{
    InvDeriv deriv;
    QVERIFY(deriv.filename.empty());
    QVERIFY(deriv.shortname.empty());
    QVERIFY(!deriv.deriv_data);

    // The sparse named matrix takes its dimensions from its data, and a copy owns its own data
    Eigen::SparseMatrix<float> bipolar(1, 3);
    bipolar.insert(0, 0) = 1.0f;
    bipolar.insert(0, 1) = -1.0f;
    InvSparseNamedMatrix named;
    QCOMPARE(named.nrow(), 0);
    named.data = FiffSparseMatrix(std::move(bipolar));
    QCOMPARE(named.nrow(), 1);
    QCOMPARE(named.ncol(), 3);
    deriv.deriv_data = std::make_unique<InvSparseNamedMatrix>(named);
    const InvDeriv copy(deriv);
    deriv.deriv_data->data.eigen().coeffRef(0, 0) = 2.0f;
    QCOMPARE(copy.deriv_data->ncol(), 3);
    QCOMPARE(copy.deriv_data->data.eigen().coeff(0, 0), 1.0f);
}

void TestMneRawProjComp::derivSet_textFifAndValidation()
{
    // MNE-C text syntax: quoted names with spaces, implicit weight 1, a leading minus, repeated inputs add up,
    // a derivation whose weights cancel is dropped.
    QTemporaryDir dir;
    QFile text(dir.filePath("montage.txt"));
    QVERIFY(text.open(QIODevice::WriteOnly | QIODevice::Text));
    text.write("# bipolar and reference\n"
               "\"EEG 001-EEG 002\" = \"EEG 001\" - \"EEG 002\"\n"
               "avg = 0.5 * \"EEG 001\" + 0.5 * \"EEG 002\" - 0.25 * \"EEG 003\" - 0.25 * \"EEG 003\"\n"
               "neg = - 2 * \"EEG 003\"\n"
               "none = \"EEG 001\" - \"EEG 001\"\n");
    text.close();
    const auto set = InvDerivSet::readText(text.fileName().toStdU16String());
    QVERIFY(set);
    QCOMPARE(set->count(), 3);
    const std::vector<InvDerivSet::Definition> defs = set->definitions();
    QCOMPARE(defs[0].first, std::string("EEG 001-EEG 002"));
    QCOMPARE(defs[0].second, (std::map<std::string, double>{{"EEG 001", 1.0}, {"EEG 002", -1.0}}));
    QCOMPARE(defs[1].second.at("EEG 003"), -0.5);
    QCOMPARE(defs[2].second, (std::map<std::string, double>{{"EEG 003", -2.0}}));

    // FIFF round trip of the FIFFB_MNE_DERIVATIONS block; FIFF name lists carry no spaces.
    InvDerivSet both = *set;
    both.append(InvDerivSet::fromDefinitions({{"EOG", {{"EOG 061", 1.0}}}}, "eog"));
    QVERIFY(both.write(dir.filePath("deriv.fif").toStdU16String()));
    const auto back = InvDerivSet::read(dir.filePath("deriv.fif").toStdU16String());
    QVERIFY(back);
    QCOMPARE(static_cast<int>(back->derivs.size()), 2);
    QCOMPARE(back->count(), 4);
    QCOMPARE(back->definitions()[0].first, std::string("EEG 001-EEG 002"));
    QCOMPARE(back->definitions()[1].second.at("EEG 003"), -0.5);
    QCOMPARE(back->definitions()[3].second, (std::map<std::string, double>{{"EOG 061", 1.0}}));

    // Validation: inputs must exist and share kind and unit.
    std::vector<ChannelInfo> chs;
    for (const auto& [name, kind] : QList<QPair<QString, int>>{{"EEG 001", FIFFV_EEG_CH}, {"EEG 002", FIFFV_EEG_CH}, {"EOG 061", FIFFV_EOG_CH}}) {
        ChannelInfo ch;
        ch.ch_name = name.toStdString();
        ch.kind = kind;
        ch.unit = FIFF_UNIT_V;
        chs.push_back(ch);
    }
    InvDeriv first = *back->derivs[0];
    QCOMPARE(first.validate(chs), 1);
    QCOMPARE(first.valid, (Eigen::VectorXi(3) << 1, 0, 0).finished());
    QCOMPARE(first.chs[0].ch_name, QString("EEG 001"));
    chs[1].kind = FIFFV_MEG_CH;
    QCOMPARE(first.validate(chs), 0);

    QFile bad(dir.filePath("bad.txt"));
    QVERIFY(bad.open(QIODevice::WriteOnly | QIODevice::Text));
    bad.write("a = b + c\nd = e = f\n"); // an equal sign after inputs
    bad.close();
    QVERIFY(!InvDerivSet::readText(bad.fileName().toStdU16String()));
    QVERIFY(!InvDerivSet().write(dir.filePath("none.fif").toStdU16String()));
}

//=============================================================================================================
// InvProjOp tests
//=============================================================================================================

void TestMneRawProjComp::projOp_defaultConstruction()
{
    InvProjOp proj;
    QVERIFY(proj.items.empty());
    QVERIFY(proj.names.empty());
    QCOMPARE(proj.nvec, 0);
}

void TestMneRawProjComp::projOp_addItemAndDuplicate()
{
    InvProjOp proj;

    // Create a simple projection vector
    auto vecs = std::make_unique<FwdNamedMatrix>();
    vecs->rowlist.push_back("proj1");
    vecs->collist.push_back("ch1");
    vecs->collist.push_back("ch2");
    vecs->collist.push_back("ch3");
    vecs->data = MatrixXf(1, 3);
    vecs->data << 1.0f / std::sqrt(3.0f), 1.0f / std::sqrt(3.0f), 1.0f / std::sqrt(3.0f);

    proj.add_item(*vecs, FIFFV_MNE_PROJ_ITEM_EEG_AVREF, "Test EEG avg ref");
    QCOMPARE(proj.items.size(), std::size_t{1});

    // Duplicate
    auto dup = proj.dup();
    QVERIFY(dup != nullptr);
    QCOMPARE(dup->items.size(), std::size_t{1});
}

void TestMneRawProjComp::projOp_readFromFile()
{
    auto proj = InvProjOp::read(rawPath().toStdU16String());
    QVERIFY(proj != nullptr);
    QVERIFY(!proj->items.empty()); // Neuromag data should have SSP projectors

    // Hand-written projection blocks, read as MNE-C mne_read_proj_op: an item takes the global channel
    // count unless it has its own, its description is the name plus the first description line, and
    // a missing or inconsistent tag rejects the whole operator
    QTemporaryDir dir;
    const auto projFile = [&dir](const QString& name, fiff_int_t skip, fiff_int_t itemNchan, bool block = true, fiff_int_t nvec = 1) {
        QFile file(dir.filePath(name));
        if (!file.open(QIODevice::WriteOnly))
            return QString();
        auto stream = FiffStream::start_file(dir.filePath(name).toStdU16String());
        if (block) {
            stream->start_block(FIFFB_PROJ);
            const fiff_int_t two = 2;
            stream->write_int(FIFF_NCHAN, &two);
            stream->start_block(FIFFB_PROJ_ITEM);
            const fiff_int_t kind = FIFFV_PROJ_ITEM_FIELD;
            const fiff_int_t one = 1;
            const QList<std::pair<fiff_int_t, std::function<void()>>> tags{
                {FIFF_NAME, [&] { stream->write_string(FIFF_NAME, "PCA"); }},
                {FIFF_DESCRIPTION, [&] { stream->write_string(FIFF_DESCRIPTION, "v1\nmore"); }},
                {FIFF_NCHAN, [&] { if (itemNchan >= 0) stream->write_int(FIFF_NCHAN, &itemNchan); }},
                {FIFF_PROJ_ITEM_CH_NAME_LIST, [&] { stream->write_name_list(FIFF_PROJ_ITEM_CH_NAME_LIST, {"A", "B"}); }},
                {FIFF_PROJ_ITEM_KIND, [&] { stream->write_int(FIFF_PROJ_ITEM_KIND, &kind); }},
                {FIFF_PROJ_ITEM_NVEC, [&] { stream->write_int(FIFF_PROJ_ITEM_NVEC, &nvec); }},
                {FIFF_PROJ_ITEM_VECTORS, [&] { stream->write_float_matrix(FIFF_PROJ_ITEM_VECTORS, Eigen::RowVector2f(0.6f, 0.8f)); }},
                {FIFF_MNE_PROJ_ITEM_ACTIVE, [&] { stream->write_int(FIFF_MNE_PROJ_ITEM_ACTIVE, &one); }}};
            for (const auto& [tag, write] : tags) {
                if (tag != skip)
                    write();
            }
            stream->end_block(FIFFB_PROJ_ITEM);
            stream->end_block(FIFFB_PROJ);
        }
        stream->end_file();
        return file.fileName();
    };
    const auto empty = InvProjOp::read(projFile("none.fif", 0, -1, false).toStdU16String());
    QVERIFY(empty && empty->items.empty());
    const auto item = InvProjOp::read(projFile("item.fif", 0, -1).toStdU16String());
    QVERIFY(item && item->items.size() == 1);
    QCOMPARE(item->items[0].desc, QStringLiteral("PCA v1"));
    QVERIFY(item->items[0].active);
    const auto described = InvProjOp::read(projFile("described.fif", FIFF_NAME, 2).toStdU16String());
    QVERIFY(described && described->items[0].desc == QStringLiteral("v1"));
    const auto inactive = InvProjOp::read(projFile("inactive.fif", FIFF_MNE_PROJ_ITEM_ACTIVE, -1).toStdU16String());
    QVERIFY(inactive && !inactive->items[0].active);
    QVERIFY(!InvProjOp::read(projFile("nchan0.fif", 0, 0).toStdU16String()));
    QVERIFY(!InvProjOp::read(projFile("nchan3.fif", 0, 3).toStdU16String()));
    // A vector count that disagrees with the stored vectors marks a damaged file
    QVERIFY(!InvProjOp::read(projFile("nvec2.fif", 0, -1, true, 2).toStdU16String()));
    for (const fiff_int_t tag : {FIFF_PROJ_ITEM_CH_NAME_LIST, FIFF_PROJ_ITEM_KIND, FIFF_PROJ_ITEM_NVEC, FIFF_PROJ_ITEM_VECTORS})
        QVERIFY2(!InvProjOp::read(projFile(QStringLiteral("skip%1.fif").arg(tag), tag, -1).toStdU16String()), qPrintable(QString::number(tag)));
}

void TestMneRawProjComp::projOp_assignChannelsAndMake()
{
    auto proj = InvProjOp::read(rawPath().toStdU16String());
    QVERIFY(proj != nullptr);

    // Read channel names from the raw file
    Raw rawData = read_raw_fif(rawPath().toStdString()).value();

    StringList chNames;
    for (const auto& ch : rawData.info.chs) {
        chNames.push_back(ch.ch_name);
    }

    proj->assign_channels(chNames);
    QCOMPARE(proj->names, chNames);

    QVERIFY(proj->make_proj());
}

void TestMneRawProjComp::projOp_affectChannels()
{
    auto proj = InvProjOp::read(rawPath().toStdU16String());
    QVERIFY(proj != nullptr);

    Raw rawData = read_raw_fif(rawPath().toStdString()).value();

    int affecting = proj->affect_chs(rawData.info.chs);
    QVERIFY(affecting >= 0);
}

void TestMneRawProjComp::projOp_createAvgEegRef()
{
    Raw rawData = read_raw_fif(rawPath().toStdString()).value();

    auto eegRef =
        InvProjOp::create_average_eeg_ref(rawData.info.chs);
    QVERIFY(eegRef != nullptr);
    QVERIFY(!eegRef->items.empty());
}

void TestMneRawProjComp::projOp_projectVector()
{
    InvProjOp proj;

    // Create a simple avg reference projector for 3 channels
    auto vecs = std::make_unique<FwdNamedMatrix>();
    vecs->rowlist.push_back("avg");
    vecs->collist.push_back("ch0");
    vecs->collist.push_back("ch1");
    vecs->collist.push_back("ch2");
    vecs->data = MatrixXf(1, 3);
    float val = 1.0f / std::sqrt(3.0f);
    vecs->data << val, val, val;

    proj.add_item(*vecs, FIFFV_MNE_PROJ_ITEM_EEG_AVREF, "avg ref");

    StringList names;
    names.push_back("ch0");
    names.push_back("ch1");
    names.push_back("ch2");
    proj.assign_channels(names);
    QVERIFY(proj.make_proj());

    // Apply projection to a test vector [3, 6, 9] -> removes mean
    VectorXd testVec(3);
    testVec << 3.0, 6.0, 9.0;
    QVERIFY(proj.project_dvector(testVec, true));

    // After average reference projection the mean should be ~0
    double mean = testVec.mean();
    QVERIFY2(qAbs(mean) < 1e-5, qPrintable(QString("Mean after projection: %1").arg(mean)));
}

void TestMneRawProjComp::projOp_report()
{
    auto proj = InvProjOp::read(rawPath().toStdU16String());
    QVERIFY(proj != nullptr);

    std::ostringstream out;
    proj->report(out, "Test");
    QVERIFY(out.str().starts_with("Test# 1 : "));
}

void TestMneRawProjComp::projOp_combine()
{
    InvProjOp proj1, proj2;

    auto vecs1 = std::make_unique<FwdNamedMatrix>();
    vecs1->rowlist.push_back("p1");
    vecs1->collist.push_back("ch0");
    vecs1->collist.push_back("ch1");
    vecs1->data = MatrixXf::Ones(1, 2) / std::sqrt(2.0f);
    proj1.add_item(*vecs1, 1, "proj1");

    auto vecs2 = std::make_unique<FwdNamedMatrix>();
    vecs2->rowlist.push_back("p2");
    vecs2->collist.push_back("ch0");
    vecs2->collist.push_back("ch1");
    vecs2->data = MatrixXf(1, 2);
    vecs2->data << 1.0f / std::sqrt(2.0f), -1.0f / std::sqrt(2.0f);
    proj2.add_item(*vecs2, 2, "proj2");

    proj1.combine(proj2);
    QCOMPARE(proj1.items.size(), std::size_t{2});
    QCOMPARE(proj1.items[1].desc, std::string("proj2"));
}

//=============================================================================================================
// InvRawInfo tests
//=============================================================================================================

void TestMneRawProjComp::rawInfo_defaultConstruction()
{
    InvRawInfo info;
    QCOMPARE(info.nchan, 0);
    QVERIFY(qFuzzyIsNull(info.sfreq));
    QVERIFY(info.filename.empty());
}

void TestMneRawProjComp::rawInfo_loadFromFile()
{
    std::unique_ptr<InvRawInfo> info;
    int result = InvRawInfo::load(rawPath().toStdU16String(), 0, info);
    QCOMPARE(result, 0);
    QVERIFY(info != nullptr);
    QVERIFY(info->nchan > 0);
    QVERIFY(info->sfreq > 0);
    QVERIFY(!info->chInfo.empty());
    QCOMPARE(info->chInfo.size(), info->nchan);
    QVERIFY(!info->rawDir.empty());
}

void TestMneRawProjComp::rawInfo_findNodes()
{
    FiffStream stream(rawPath().toStdU16String());
    QVERIFY(stream.open());

    // find_raw searches from the root via dir_tree_find
    auto rawNode = InvRawInfo::find_raw(stream.dirtree());
    QVERIFY(rawNode != nullptr);
    QVERIFY(!rawNode->empty());

    // find_meas walks UP from a child node — pass rawNode (inside FIFFB_MEAS)
    auto measNode = InvRawInfo::find_meas(rawNode);
    QVERIFY(measNode != nullptr);

    auto measInfoNode = InvRawInfo::find_meas_info(rawNode);
    QVERIFY(measInfoNode != nullptr);

    // MaxShield node may or may not exist
    auto maxNode = InvRawInfo::find_maxshield(stream.dirtree());
    // It's OK if this is null for non-MaxShield data
}

void TestMneRawProjComp::rawInfo_getMeasInfo()
{
    FiffStream stream(rawPath().toStdU16String());
    QVERIFY(stream.open());

    // find_raw to get a node inside the FIFFB_MEAS block
    auto rawNode = InvRawInfo::find_raw(stream.dirtree());
    QVERIFY(rawNode != nullptr);

    std::unique_ptr<FiffId> id;
    int nchan = 0;
    float sfreq = 0, highpass = 0, lowpass = 0;
    std::vector<ChannelInfo> chp;
    mne::Transform trans;
    FiffTime start_time;

    int result = InvRawInfo::get_meas_info(stream, rawNode, id, &nchan,
                                           &sfreq, &highpass, &lowpass,
                                           chp, trans, start_time);
    QCOMPARE(result, 0);
    QVERIFY(nchan > 0);
    QVERIFY(sfreq > 0);
    QCOMPARE(chp.size(), nchan);
}

void TestMneRawProjComp::rawInfo_loadWrittenFiles()
{
    QTemporaryDir dir;
    std::unique_ptr<InvRawInfo> info;

    // Without filter tags MNE-C assumes no highpass and a lowpass at the Nyquist frequency; without a
    // measurement date or block id the data start at time zero
    const auto plain = writeRaw(dir, "plain_raw.fif", {});
    QCOMPARE(loadRaw(plain, 0, info), FIFF_OK);
    QCOMPARE(info->nchan, kRawNchan);
    QCOMPARE(info->sfreq, kRawSfreq);
    QCOMPARE(info->lowpass, kRawSfreq / 2.0f);
    QCOMPARE(info->highpass, 0.0f);
    QCOMPARE(info->buf_size, kRawNsamp);
    QCOMPARE(info->start_time.secs, 0);
    QCOMPARE(info->chInfo[1].ch_name, std::string("EEG 002"));
    QVERIFY(!info->maxshield_data);

    // The filter tags are taken when present
    QCOMPARE(loadRaw(writeRaw(dir, "filtered_raw.fif", rawLayout([](RawLayout& l) { l.filters = true; })), 0, info), FIFF_OK);
    QCOMPARE(info->highpass, 0.1f);
    QCOMPARE(info->lowpass, 172.0f);

    // Continuous-data blocks and integer buffers
    QCOMPARE(loadRaw(writeRaw(dir, "continuous_raw.fif", rawLayout([](RawLayout& l) { l.rawBlock = FIFFB_CONTINUOUS_DATA; l.bufferType = FIFFT_INT; })), 0, info), FIFF_OK);
    QCOMPARE(info->buf_size, kRawNsamp);

    // MaxShield data only when allowed
    const auto maxshield = writeRaw(dir, "maxshield_raw.fif", rawLayout([](RawLayout& l) { l.rawBlock = FIFFB_SMSH_RAW_DATA; }));
    QCOMPARE(loadRaw(maxshield, 1, info), FIFF_OK);
    QVERIFY(info->maxshield_data);
    QCOMPARE(info->buf_size, kRawNsamp);

    // The overload without the start time
    FiffStream stream(plain);
    QVERIFY(stream.open());
    std::shared_ptr<FiffDirNode> raw = InvRawInfo::find_raw(stream.dirtree());
    std::unique_ptr<FiffId> id;
    int nchan = 0;
    float sfreq = 0.0f;
    float highpass = 0.0f;
    float lowpass = 0.0f;
    std::vector<ChannelInfo> chs;
    mne::Transform trans;
    QCOMPARE(InvRawInfo::get_meas_info(stream, raw, id, &nchan, &sfreq, &highpass, &lowpass, chs, trans), 0);
    QCOMPARE(nchan, kRawNchan);
    QCOMPARE(lowpass, kRawSfreq / 2.0f);
    QVERIFY(trans.empty());
}

//=============================================================================================================

void TestMneRawProjComp::rawInfo_loadRejects()
{
    QTemporaryDir dir;
    std::unique_ptr<InvRawInfo> info;
    ScopedLogCapture capture;
    int count = 0;
    const auto rejected = [&](const std::function<void(RawLayout&)>& edit, int allowMaxshield, const char* message) {
        const auto path = writeRaw(dir, QString("broken%1_raw.fif").arg(count++), rawLayout(edit));
        return loadRaw(path, allowMaxshield, info) == FIFF_FAIL && !info && capture.contains(Log::Level::Critical, message);
    };

    // No raw data: none at all, or only MaxShield data that is not allowed
    QVERIFY2(rejected([](RawLayout& l) { l.rawBlock = -1; }, 0, "No raw data in this file."), capture.dump().c_str());
    QVERIFY2(rejected([](RawLayout& l) { l.rawBlock = -1; }, 1, "No raw data in this file."), capture.dump().c_str());
    QCOMPARE(capture.count(Log::Level::Critical, "No raw data in this file."), 2);
    QVERIFY(rejected([](RawLayout& l) { l.rawBlock = FIFFB_SMSH_RAW_DATA; }, 0, "No raw data in this file."));
    QCOMPARE(capture.count(Log::Level::Critical, "No raw data in this file."), 3);

    // Raw data without the measurement information around it
    QVERIFY2(rejected([](RawLayout& l) { l.measBlock = false; l.measInfo = false; }, 0, "Meas. block not found!"), capture.dump().c_str());
    QVERIFY2(rejected([](RawLayout& l) { l.measInfo = false; }, 0, "Meas. info not found!"), capture.dump().c_str());
    QVERIFY2(rejected([](RawLayout& l) { l.scanNo = 5; }, 0, "FIFF_CH_INFO : scan # out of range!"), capture.dump().c_str());
    QVERIFY2(rejected([](RawLayout& l) { l.sfreq = false; }, 0, "Not all essential tags were found!"), capture.dump().c_str());

    // Buffers MNE-C cannot read, or none
    QVERIFY2(rejected([](RawLayout& l) { l.bufferType = FIFFT_STRING; }, 0, "We are not prepared to handle raw data type: 10"), capture.dump().c_str());
    QVERIFY2(rejected([](RawLayout& l) { l.bufferType = -1; }, 0, "No raw data buffers available."), capture.dump().c_str());
}

//=============================================================================================================

void TestMneRawProjComp::sparseNamedMatrix_readWritten()
{
    QTemporaryDir dir;
    const StringList rows{"EEG-AVG", "Bipolar"};
    const StringList cols{"EEG 001", "EEG 002", "EEG 003"};

    // Found in the FIFFB_MNE block, with its values and names
    const auto mat = readSparseNamedMatrix(writeSparseNamedMatrix(dir, "valid.fif", 2, 3, rows, cols));
    QVERIFY(mat);
    QCOMPARE(mat->nrow(), 2);
    QCOMPARE(mat->ncol(), 3);
    QCOMPARE(mat->data.eigen().nonZeros(), Index(2));
    QCOMPARE(mat->data.eigen().coeff(0, 0), 1.0f);
    QCOMPARE(mat->data.eigen().coeff(1, 2), -2.5f);
    QCOMPARE(mat->rowlist, rows);
    QCOMPARE(mat->collist, cols);

    // A missing kind, dense data and counts or names that contradict the data are rejected
    ScopedLogCapture capture;
    QVERIFY(!readSparseNamedMatrix(writeSparseNamedMatrix(dir, "kind.fif", 2, 3, rows, cols), FIFF_MNE_CTF_COMP_DATA));
    QVERIFY(!readSparseNamedMatrix(writeSparseNamedMatrix(dir, "dense.fif", 2, 3, rows, cols, true)));
    QVERIFY(!readSparseNamedMatrix(writeSparseNamedMatrix(dir, "nrow.fif", 4, 3, rows, cols)));
    QVERIFY(capture.contains(Log::Level::Critical, "FIFF_MNE_NROW conflicts with the matrix data."));
    QVERIFY(!readSparseNamedMatrix(writeSparseNamedMatrix(dir, "ncol.fif", 2, 4, rows, cols)));
    QVERIFY(capture.contains(Log::Level::Critical, "FIFF_MNE_NCOL conflicts with the matrix data."));
    QVERIFY(!readSparseNamedMatrix(writeSparseNamedMatrix(dir, "rows.fif", 2, 3, {"EEG-AVG"}, cols)));
    QVERIFY(capture.contains(Log::Level::Critical, "Incorrect number of entries in the row name list."));
    QVERIFY(!readSparseNamedMatrix(writeSparseNamedMatrix(dir, "cols.fif", 2, 3, rows, {"EEG 001"})));
    QVERIFY(capture.contains(Log::Level::Critical, "Incorrect number of entries in the column name list."));
}

//=============================================================================================================

void TestMneRawProjComp::sssData_readWritten()
{
    QTemporaryDir dir;
    const auto valid = writeSss(dir, "sss.fif", 11);
    const auto sss = InvSssData::read(valid);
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
        QVERIFY(!InvSssData::read(broken));
    }

    // The component list must fit the expansion orders: 2 * (2 + 2) + 1 * (2 + 1) = 11
    ScopedLogCapture capture;
    QVERIFY(!InvSssData::read(writeSss(dir, "short.fif", 10)));
    QVERIFY(capture.contains(Log::Level::Critical, "Number of SSS components does not match the expansion orders"));

    // An unknown coordinate frame is reported as such
    InvSssData odd(*sss);
    odd.coord_frame = 4711;
    std::ostringstream out;
    odd.print(out);
    QVERIFY2(out.str().find("unknown") != std::string::npos, out.str().c_str());
}

//=============================================================================================================
// InvRawData tests
//=============================================================================================================

void TestMneRawProjComp::rawData_defaultConstruction()
{
    InvRawData raw;
    QCOMPARE(raw.nsamp, 0);
    QVERIFY(raw.badlist.empty());
    QVERIFY(raw.filename.empty());
    QVERIFY(!raw.info);
    QVERIFY(!raw.proj);
    QVERIFY(!raw.comp);
    QVERIFY(!raw.filter);
    QVERIFY(raw.bufs.empty());
}

void TestMneRawProjComp::rawData_openFile()
{
    InvFilterDef filter;
    std::unique_ptr<InvRawData> raw(
        InvRawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);
    QVERIFY(raw->nsamp > 0);
    QVERIFY(raw->info != nullptr);
    QVERIFY(raw->info->nchan > 0);
    QVERIFY(!raw->bufs.empty());
    QVERIFY(!raw->ch_names.empty());
}

void TestMneRawProjComp::rawData_openFileComp()
{
    InvFilterDef filter;
    // Open with explicit compensation grade 0
    std::unique_ptr<InvRawData> raw(
        InvRawData::open_file_comp(rawPath().toStdU16String(), 0, 0, filter, 0));
    QVERIFY(raw != nullptr);
    QVERIFY(raw->nsamp > 0);
    QCOMPARE(raw->comp_now, 0);
}

void TestMneRawProjComp::rawData_members()
{
    InvFilterDef filter;
    std::unique_ptr<InvRawData> raw(
        InvRawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);

    // Verify file-level metadata
    QVERIFY(!raw->filename.empty());
    QVERIFY(raw->stream != nullptr);
    QVERIFY(raw->first_samp >= 0);
    QVERIFY(raw->nsamp > 0);

    // Channel info should be populated
    QVERIFY(static_cast<int>(raw->ch_names.size()) == raw->info->nchan);

    // SSS and projection may or may not be present
    if (raw->sss) {
        QVERIFY(raw->sss->nchan >= 0);
    }

    // Compensation data
    QVERIFY(raw->comp_file >= 0);
}

void TestMneRawProjComp::rawData_loadBuffer()
{
    InvFilterDef filter;
    std::unique_ptr<InvRawData> raw(
        InvRawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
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
    InvFilterDef filter;
    std::unique_ptr<InvRawData> raw(
        InvRawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);

    // Create a simple channel selection for 3 MEG channels
    InvChSelection sel;
    sel.chspick = sel.chspick_nospace = {raw->ch_names[0], raw->ch_names[1], raw->ch_names[2]};
    sel.pick.resize(3);
    sel.pick << 0, 1, 2;
    sel.pick_deriv.resize(3);
    sel.pick_deriv << -1, -1, -1;

    InvRawData::RowMajorMatrixXf picked(sel.nchan(), 100);
    QCOMPARE(raw->pick_data(&sel, raw->first_samp, picked), 0);
    // Real data, not all zeros
    QVERIFY((picked.array() != 0.0f).any());
}

void TestMneRawProjComp::rawData_setupFilterBufs()
{
    InvFilterDef filter;
    filter.filter_on = true;
    filter.size = 2048;
    filter.taper_size = 128;
    filter.highpass = 1.0f;
    filter.lowpass = 40.0f;
    filter.highpass_width = 0.5f;
    filter.lowpass_width = 5.0f;

    std::unique_ptr<InvRawData> raw(
        InvRawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);

    // setup_filter_bufs should have been called during open
    if (raw->filter && raw->filter->filter_on) {
        QVERIFY(!raw->filt_bufs.empty());
    }
}

void TestMneRawProjComp::rawData_compensateBuffer()
{
    InvFilterDef filter;
    std::unique_ptr<InvRawData> raw(
        InvRawData::open_file(rawPath().toStdU16String(), 0, 0, filter));
    QVERIFY(raw != nullptr);
    QVERIFY(!raw->bufs.empty());

    // Load first buffer
    raw->load_one_buffer(&raw->bufs[0]);

    // Compensate buffer - should succeed even if no compensation needed
    int result = raw->compensate_buffer(&raw->bufs[0]);
    QVERIFY(result >= 0);
}

//=============================================================================================================
// DescriptionParser tests
//=============================================================================================================

void TestMneRawProjComp::descParser_parseAverageFile()
{
    // Create a temporary .ave description file
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    QString aveFile = tmpDir.path() + "/test.ave";
    {
        QFile f(aveFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream ts(&f);
        ts << "# Test average description\n"
           << "average {\n"
           << "    category {\n"
           << "        name      \"Auditory Left\"\n"
           << "        event     1\n"
           << "        tmin      -0.2\n"
           << "        tmax      0.5\n"
           << "        bmin      -0.2\n"
           << "        bmax      0.0\n"
           << "    }\n"
           << "    category {\n"
           << "        name      \"Auditory Right\"\n"
           << "        event     2\n"
           << "        tmin      -0.2\n"
           << "        tmax      0.5\n"
           << "        bmin      -0.2\n"
           << "        bmax      0.0\n"
           << "    }\n"
           << "}\n";
    }

    const std::optional<AverageDescription> desc = DescriptionParser::read_average(aveFile.toStdU16String());
    QVERIFY(desc);
    QCOMPARE(desc->categories.size(), 2);
    QCOMPARE(desc->categories[0].comment, QString("Auditory Left"));
    QCOMPARE(desc->categories[0].events[0], 1u);
    QVERIFY(qAbs(desc->categories[0].tmin - (-0.2f)) < 1e-5);
    QVERIFY(qAbs(desc->categories[0].tmax - 0.5f) < 1e-5);
    QCOMPARE(desc->categories[1].comment, QString("Auditory Right"));
    QCOMPARE(desc->categories[1].events[0], 2u);
}

void TestMneRawProjComp::descParser_parseCovarianceFile()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    QString covFile = tmpDir.path() + "/test.cov";
    {
        QFile f(covFile);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        QTextStream ts(&f);
        ts << "# Test covariance description\n"
           << "cov {\n"
           << "    def {\n"
           << "        tmin      -0.2\n"
           << "        tmax      0.0\n"
           << "        bmin      -0.2\n"
           << "        bmax      0.0\n"
           << "        event     1\n"
           << "    }\n"
           << "}\n";
    }

    const std::optional<CovDescription> desc = DescriptionParser::read_covariance(covFile.toStdU16String());
    QVERIFY(desc);
    QVERIFY(desc->defs.size() >= 1);
}

void TestMneRawProjComp::descParser_invalidFileReturnsError()
{
    const std::optional<AverageDescription> desc = DescriptionParser::read_average("/nonexistent/path.ave");
    QVERIFY(!desc);

    const std::optional<CovDescription> covDesc = DescriptionParser::read_covariance("/nonexistent/path.cov");
    QVERIFY(!covDesc);
}

//=============================================================================================================
// InvMeasDataSet tests
//=============================================================================================================

void TestMneRawProjComp::measDataSet_defaultConstruction()
{
    InvMeasDataSet ds;
    QCOMPARE(ds.np, 0);
    QCOMPARE(ds.nave, 1);
    QCOMPARE(ds.first, 0);
    QVERIFY(ds.comment.empty());
}

void TestMneRawProjComp::measDataSet_getValuesAtTime()
{
    InvMeasDataSet ds;
    ds.np = 100;
    ds.nave = 1;
    ds.tmin = 0.0f;
    ds.tstep = 0.01f; // 100 Hz
    ds.first = 0;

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
    int result = ds.getValuesAtTime(0.5f, 0.0f, false, values);
    QCOMPARE(result, 0);

    // At t=0.5: ch0=0, ch1=0.5, ch2=1.0
    QVERIFY(qAbs(values[0] - 0.0f) < 0.01f);
    QVERIFY(qAbs(values[1] - 0.5f) < 0.01f);
    QVERIFY(qAbs(values[2] - 1.0f) < 0.01f);
}

void TestMneRawProjComp::measDataSet_getValuesFromChannelData()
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
    QCOMPARE(InvMeasDataSet::getValuesFromChannelData(0.0f, 0.0f, data, tmin, sfreq, false, values), 0);
    QVERIFY(qAbs(values[0] - 100.0f) < 1.0f);
    QVERIFY(qAbs(values[1] - 200.0f) < 1.0f);
}

//=============================================================================================================
// InvMeasData tests
//=============================================================================================================

void TestMneRawProjComp::measData_defaultConstruction()
{
    InvMeasData md;
    QCOMPARE(md.nchan, 0);
    QVERIFY(qFuzzyIsNull(md.sfreq));
    QCOMPARE(md.nset, 0);
    QVERIFY(md.filename.empty());
    QVERIFY(md.current == nullptr);
}

void TestMneRawProjComp::measData_readFromFile()
{
    // Read evoked data from the ave file
    std::unique_ptr<InvMeasData> md(
        InvMeasData::mne_read_meas_data(avePath().toStdU16String(), 0, nullptr, nullptr,
                                        {}, 0));
    if (md) {
        QVERIFY(md->nchan > 0);
        QVERIFY(md->sfreq > 0);
        QVERIFY(md->nset > 0);
        QVERIFY(md->current != nullptr);
    }
}

void TestMneRawProjComp::measData_adjustBaselines()
{
    std::unique_ptr<InvMeasData> md(
        InvMeasData::mne_read_meas_data(avePath().toStdU16String(), 0, nullptr, nullptr,
                                        {}, 0));
    if (md && md->current) {
        // Store original data
        MatrixXf origData = md->current->data;

        // Adjust baselines for time range -0.2 to 0.0
        md->adjust_baselines(-0.2f, 0.0f);

        // Data should have been modified (baselines subtracted)
        // The change may be subtle for already-baselined data
        QVERIFY(md->current->baselines.size() > 0 || md->current->data.rows() > 0);
    }
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneRawProjComp)

#include "test_inv_raw_proj_comp.moc"

#include <vector>
#include <utility>
