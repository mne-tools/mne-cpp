//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_raw_data_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Cross validates detail::FilteredRawReader buffered reading and SSP projection against mne-python.
 *
 * detail::FilteredRawReader is the buffered raw reader behind the MNE-C style tools (raw
 * dipole fits, mne_browse_raw ports). It calibrates, picks across buffer
 * boundaries, pads outside the data and projects on the fly. Expected values
 * come from mne-python on sample_audvis_trunc_raw.fif (first_samp 12900,
 * 6007 samples, 376 channels):
 *
 *   d = read_raw_fif(f, preload=True).get_data()                 # calibrated
 *   d[picks, s0:s0+n] for (s0, n) in (0, 5), (2990, 25), (6000, 7)
 *   P = make_projector(info['projs'], ch_names, bads=[])[0]; P @ d[:, 2990:3015]
 *
 * with picks = MEG 0113, MEG 0112, MEG 0111, EEG 001, STI 014, EOG 061.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/inv/dipole_fit/detail/filtered_raw_reader.h>
#include <mne/base/string_utils.h>
#include <mne/channels/channel_selection.h>
#include <mne/inv/dipole_fit/detail/fit_projections.h>
#include <mne/core/projection.h>
#include <mne/inv/dipole_fit/dipole_fit_filter_settings.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QFile>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{


//=============================================================================================================
/**
 * A channels x samples buffer prefilled with a sentinel, so samples detail::FilteredRawReader leaves untouched stand out.
 */
struct PickBuffer
{
    PickBuffer(int nchan, int ns)
    : values(nchan, ns)
    {
        values.setConstant(12345.0f);
    }

    detail::FilteredRawReader::RowMajorMatrixXf values;
};

bool closeTo(double actual, double expected, double rel)
{
    return std::abs(actual - expected) <= rel * std::abs(expected);
}

} // namespace

//=============================================================================================================
/**
 * Cross validates detail::FilteredRawReader against mne-python.
 */
class TestMneRawDataPython : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void readsLayout();
    void picksSegments_data();
    void picksSegments();
    void padsOutsideData();
    void projectsSegment();
    void filterIsTransparentWhenOff();
    void filtersSegments_data();
    void filtersSegments();
    void rejectsMissingFile();
    void padsBeforeDataWhenProjected();

private:
    VectorXi makeSelection() const;
    Eigen::MatrixXd fileProjector(const StringList& bads = {}, int* nvec = nullptr) const;

    QString m_rawPath;
    std::unique_ptr<detail::FilteredRawReader> m_raw;
};

//=============================================================================================================

void TestMneRawDataPython::initTestCase()
{
    m_rawPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    QVERIFY2(QFile::exists(m_rawPath), "test data missing");
    m_raw.reset(detail::FilteredRawReader::open_file(m_rawPath.toStdU16String(), false, false, DipoleFitFilterSettings()));
    QVERIFY(m_raw);
}

//=============================================================================================================

VectorXi TestMneRawDataPython::makeSelection() const
{
    const ChannelSelection sel{"picks", {"MEG 0113", "MEG 0112", "MEG 0111", "EEG 001", "STI 014", "EOG 061"}};
    return detail::FilteredRawReader::match_channels(sel, m_raw->info.chs);
}

//=============================================================================================================

Eigen::MatrixXd TestMneRawDataPython::fileProjector(const StringList& bads, int* nvec) const
{
    // The SSP of the file, switched on as the dipole fit reads them, over all channels
    const auto projs = detail::read_fit_projections({m_rawPath.toStdU16String()}, m_raw->info.chs);
    Eigen::MatrixXd proj;
    const int count = projs ? Projection::make_projector(*projs, m_raw->ch_names, proj, bads) : -1;
    if (nvec)
        *nvec = count;
    return proj;
}

//=============================================================================================================

void TestMneRawDataPython::readsLayout()
{
    QCOMPARE(m_raw->first_samp, 12900);
    QCOMPARE(m_raw->nsamp, 6007);
    QCOMPARE(m_raw->info.nchan, 376);
    QVERIFY(std::abs(m_raw->info.sfreq - 300.3074951171875) < 1e-4);
    QCOMPARE(m_raw->badlist, (StringList{"MEG 2443", "EEG 053"}));
    QCOMPARE(m_raw->bad.sum(), 2);
    {
        mne::LogCapture log;
        std::unique_ptr<detail::FilteredRawReader> again(detail::FilteredRawReader::open_file(m_rawPath.toStdU16String(), false, false, DipoleFitFilterSettings()));
        QVERIFY(again);
        QCOMPARE(log.count(mne::Log::Level::Info, ": MEG 2443 EEG 053"), 1);
    }
    QCOMPARE(makeSelection().minCoeff() >= 0, true);

    // Buffers tile the recording without gaps.
    int expected = m_raw->first_samp;
    int total = 0;
    for (const detail::FilteredRawReader::Buffer& buf : m_raw->bufs) {
        QCOMPARE(buf.firsts, expected);
        expected = buf.lasts + 1;
        total += buf.ns;
    }
    QCOMPARE(total, m_raw->nsamp);
    QVERIFY(m_raw->bufs.size() > 1);
}

//=============================================================================================================

void TestMneRawDataPython::picksSegments_data()
{
    QTest::addColumn<int>("offset");
    QTest::addColumn<int>("ns");
    QTest::addColumn<double>("absSum");
    QTest::addColumn<double>("eegFirst");
    QTest::addColumn<double>("eogLast");

    QTest::newRow("start") << 0 << 5 << 1.9254763827887736e-08 << 4.491140926785156e-10 << -1.8442066106497779e-10;
    QTest::newRow("across buffers") << 2990 << 25 << 1.8063671136130195e-07 << -1.0122332562412516e-09 << -4.235911209260794e-09;
    QTest::newRow("last samples") << 6000 << 7 << 3.362881495091471e-08 << -3.0773814992155044e-09 << -4.98549522435683e-09;
}

void TestMneRawDataPython::picksSegments()
{
    QFETCH(int, offset);
    QFETCH(int, ns);
    QFETCH(double, absSum);
    QFETCH(double, eegFirst);
    QFETCH(double, eogLast);

    const VectorXi sel = makeSelection();
    PickBuffer buf(static_cast<int>(sel.size()), ns);
    QCOMPARE(m_raw->pick_data(&sel, m_raw->first_samp + offset, buf.values), 0);

    QVERIFY2(closeTo(buf.values.cast<double>().cwiseAbs().sum(), absSum, 1e-5),
             qPrintable(QStringLiteral("abs sum %1").arg(buf.values.cast<double>().cwiseAbs().sum(), 0, 'g', 12)));
    QVERIFY(closeTo(buf.values(3, 0), eegFirst, 1e-5));
    QVERIFY(closeTo(buf.values(5, ns - 1), eogLast, 1e-5));

    // The same data without a selection, every channel in file order.
    PickBuffer all(m_raw->info.nchan, ns);
    QCOMPARE(m_raw->pick_data(nullptr, m_raw->first_samp + offset, all.values), 0);
    for (int c = 0; c < static_cast<int>(sel.size()); ++c)
        QCOMPARE(all.values.row(sel[c]), buf.values.row(c));
}

//=============================================================================================================

void TestMneRawDataPython::padsOutsideData()
{
    // Before the first sample the data are zero; past the end the last sample repeats.
    const VectorXi sel = makeSelection();
    PickBuffer before(static_cast<int>(sel.size()), 8);
    QCOMPARE(m_raw->pick_data(&sel, m_raw->first_samp - 3, before.values), 0);
    QVERIFY((before.values.leftCols(3).array() == 0.0f).all());
    QVERIFY(closeTo(before.values(3, 3), 4.491140926785156e-10, 1e-5));

    PickBuffer after(static_cast<int>(sel.size()), 10);
    QCOMPARE(m_raw->pick_data(&sel, m_raw->first_samp + 6000, after.values), 0);
    for (int s = 7; s < 10; ++s)
        QCOMPARE(after.values.col(s), after.values.col(6));
    PickBuffer allAfter(m_raw->info.nchan, 10);
    QCOMPARE(m_raw->pick_data(nullptr, m_raw->first_samp + 6000, allAfter.values), 0);
    for (int s = 7; s < 10; ++s)
        QCOMPARE(allAfter.values.col(s), allAfter.values.col(6));
    // A request that starts past the end has no sample to repeat
    PickBuffer beyond(static_cast<int>(sel.size()), 4);
    beyond.values.setConstant(1.0f);
    QCOMPARE(m_raw->pick_data(&sel, m_raw->first_samp + 7000, beyond.values), 0);
    QVERIFY((beyond.values.array() == 0.0f).all());

    // A buffer whose row count does not match the selection is refused, not overrun
    for (const int nrow : {static_cast<int>(sel.size()) - 1, static_cast<int>(sel.size()) + 1}) {
        PickBuffer wrong(nrow, 4);
        mne::LogCapture log;
        QCOMPARE(m_raw->pick_data(&sel, m_raw->first_samp, wrong.values), -1);
        QCOMPARE(log.count(mne::Log::Level::Warning, "rows"), 1);
        QVERIFY((wrong.values.array() == 12345.0f).all());
    }

    // Projected reads pad the same way
    m_raw->proj = fileProjector();
    for (const VectorXi* picks : {&sel, static_cast<const VectorXi*>(nullptr)}) {
        const int nchan = picks ? static_cast<int>(sel.size()) : m_raw->info.nchan;
        PickBuffer projected(nchan, 10);
        QCOMPARE(m_raw->pick_data_proj(picks, m_raw->first_samp + 6000, projected.values), 0);
        for (int s = 7; s < 10; ++s)
            QCOMPARE(projected.values.col(s), projected.values.col(6));
        PickBuffer projectedBeyond(nchan, 4);
        projectedBeyond.values.setConstant(1.0f);
        QCOMPARE(m_raw->pick_data_proj(picks, m_raw->first_samp + 7000, projectedBeyond.values), 0);
        QVERIFY((projectedBeyond.values.array() == 0.0f).all());
    }
    m_raw->proj.resize(0, 0);

    // A trigger channel is read uncalibrated: the first event (sample 13988) has code 2.
    PickBuffer stim(static_cast<int>(sel.size()), 3);
    QCOMPARE(m_raw->pick_data(&sel, 13987, stim.values), 0);
    QCOMPARE(stim.values(4, 0), 0.0f);
    QCOMPARE(stim.values(4, 1), 2.0f);
    QCOMPARE(stim.values(4, 2), 2.0f);
}

//=============================================================================================================

void TestMneRawDataPython::projectsSegment()
{
    const VectorXi sel = makeSelection();

    // Without an operator the projected read is the plain read.
    PickBuffer plain(static_cast<int>(sel.size()), 25);
    QCOMPARE(m_raw->pick_data_proj(&sel, m_raw->first_samp + 2990, plain.values), 0);
    QVERIFY(closeTo(plain.values.cast<double>().cwiseAbs().sum(), 1.8063671136130195e-07, 1e-5));

    // The file stores its projectors as inactive; the dipole fit switches them on, as MNE-C does.
    QCOMPARE(m_raw->info.projs.size(), std::size_t{4});
    QCOMPARE(m_raw->info.projs[0].active, false);
    auto made = detail::read_fit_projections({m_rawPath.toStdU16String()}, m_raw->info.chs);
    QVERIFY(made);
    QCOMPARE(made->size(), std::size_t{4});
    QVERIFY(std::ranges::all_of(*made, [](const Projection& p) { return p.active; }));
    int nvec = 0;
    m_raw->proj = fileProjector({}, &nvec);
    QCOMPARE(nvec, 4);

    PickBuffer buf(static_cast<int>(sel.size()), 25);
    QCOMPARE(m_raw->pick_data_proj(&sel, m_raw->first_samp + 2990, buf.values), 0);
    QVERIFY2(closeTo(buf.values.cast<double>().cwiseAbs().sum(), 1.8631954154371812e-07, 1e-4),
             qPrintable(QStringLiteral("projected abs sum %1").arg(buf.values.cast<double>().cwiseAbs().sum(), 0, 'g', 12)));
    QVERIFY(closeTo(buf.values(2, 0), -1.4097316494010995e-16, 1e-3));
    QVERIFY(closeTo(buf.values(3, 0), -4.107782047805238e-10, 1e-4));
    QCOMPARE(buf.values(4, 0), 0.0f);

    PickBuffer all(m_raw->info.nchan, 25);
    QCOMPARE(m_raw->pick_data_proj(nullptr, m_raw->first_samp + 2990, all.values), 0);
    QVERIFY2(closeTo(all.values.cast<double>().cwiseAbs().sum(), 4.027555929286992e-06, 1e-4),
             qPrintable(QStringLiteral("all projected %1").arg(all.values.cast<double>().cwiseAbs().sum(), 0, 'g', 12)));
    m_raw->proj.resize(0, 0);

    // Without projection files EEG channels still get MNE-C's average reference; MEG alone needs nothing
    std::vector<ChannelInfo> eeg, meg, stim;
    for (const ChannelInfo& ch : std::as_const(m_raw->info.chs)) {
        (ch.kind == FIFFV_EEG_CH ? eeg : ch.kind == FIFFV_MEG_CH ? meg
                                                                 : stim)
            .push_back(ch);
    }
    made = detail::read_fit_projections({}, eeg);
    QVERIFY(made);
    QCOMPARE(made->size(), std::size_t{1});
    const Projection& avref = made->front();
    QCOMPARE(avref.kind, FIFFV_MNE_PROJ_ITEM_EEG_AVREF);
    QCOMPARE(avref.data.data.cols(), static_cast<Eigen::Index>(eeg.size()));
    QVERIFY(std::fabs(avref.data.data(0, 0) - 1.0 / std::sqrt(static_cast<double>(eeg.size()))) < 1e-7);
    const QString listing = QString::fromStdString(detail::report_projections(*made, "#", true, {eeg[1].ch_name}));
    QVERIFY2(listing.startsWith(QStringLiteral("#\n## 1 : Average EEG reference : 1 vecs : %1 chs EEG active\n#\n").arg(eeg.size())), qPrintable(listing));
    // MNE-C mne_proj_op_report_data: names "%-10s", weights "%10.5g "; the excluded channel's weight is zero
    QVERIFY(listing.contains(QString::fromStdString(std::format("{:<10} {:<10} ", eeg[0].ch_name, eeg[1].ch_name))));
    const std::string weight = std::format("{:10.5g}  ", 1.0 / std::sqrt(static_cast<double>(eeg.size())));
    QVERIFY2(listing.contains(QString::fromStdString(weight + "         0  " + weight)), qPrintable(listing));
    made = detail::read_fit_projections({}, meg);
    QVERIFY(made && made->empty());
    // Projectors that touch none of the channels are dropped, and an unreadable file fails
    made = detail::read_fit_projections({m_rawPath.toStdU16String()}, stim);
    QVERIFY(made && made->empty());
    made = detail::read_fit_projections({(m_rawPath + QStringLiteral(".missing")).toStdU16String()}, meg);
    QVERIFY(!made);
    QCOMPARE(made.error().code, mne::ErrorCode::Io);

    // Bad channels are left out of the vectors before orthogonalisation (mne make_projector(projs, ch_names, bads)):
    // the average EEG reference then spans 59 channels, and with every EEG channel bad it disappears
    const auto projector = [&](const StringList& bads, int& count) {
        return fileProjector(bads, &count);
    };
    const int eeg1 = mne::index_of(m_raw->ch_names, "EEG 001");
    const int meg2443 = mne::index_of(m_raw->ch_names, "MEG 2443");
    QVERIFY(eeg1 >= 0 && meg2443 >= 0);
    Eigen::MatrixXd p = projector({}, nvec);
    QCOMPARE(nvec, 4);
    QVERIFY(std::fabs(p(eeg1, eeg1) - 0.9833333333333333) < 1e-6);
    p = projector({"MEG 2443", "EEG 053"}, nvec);
    QCOMPARE(nvec, 4);
    QVERIFY(std::fabs(p.trace() - 372.0) < 1e-4);
    QVERIFY2(std::fabs(p(eeg1, eeg1) - 0.9830508474576272) < 1e-6, qPrintable(QString::number(p(eeg1, eeg1), 'g', 10)));
    QVERIFY(std::fabs(p(meg2443, meg2443) - 1.0) < 1e-6);
    StringList allEeg;
    for (const std::string& name : m_raw->ch_names) {
        if (name.starts_with("EEG")) {
            allEeg.push_back(name);
        }
    }
    p = projector(allEeg, nvec);
    QCOMPARE(nvec, 3);
    QVERIFY(std::fabs(p.trace() - 373.0) < 1e-4);
    QVERIFY(std::fabs(p(eeg1, eeg1) - 1.0) < 1e-6);
}

//=============================================================================================================

void TestMneRawDataPython::filterIsTransparentWhenOff()
{
    // With the filter switched off pick_data_filt must return the raw data.
    const VectorXi sel = makeSelection();
    PickBuffer raw(static_cast<int>(sel.size()), 25);
    PickBuffer filt(static_cast<int>(sel.size()), 25);
    QCOMPARE(m_raw->pick_data(&sel, m_raw->first_samp + 2990, raw.values), 0);
    QVERIFY(m_raw->filter);
    QVERIFY(!m_raw->filter->filter_on);
    QCOMPARE(m_raw->pick_data_filt(&sel, m_raw->first_samp + 2990, filt.values), 0);
    QCOMPARE(filt.values, raw.values);
}

//=============================================================================================================

void TestMneRawDataPython::filtersSegments_data()
{
    QTest::addColumn<double>("highpass");
    QTest::addColumn<int>("offset");
    QTest::addColumn<int>("ns");
    QTest::addColumn<double>("absSum");
    QTest::addColumn<double>("eegFirst");
    QTest::addColumn<double>("eogLast");

    // numpy port of MNE-C's overlap-add filter (mne_apply_filter.c, mne_raw_routines.c):
    // 4096-sample blocks with 2048-sample zero tapers, the first sample's value removed,
    // rfft * cos^2-edged response (lowpass 40 Hz, width 5 Hz), stim channels unfiltered.
    // Like the reader, it repeats the last sample past the end. absSum excludes the stim channel.
    QTest::newRow("lowpass, start") << 0.0 << 0 << 5 << 2.023919891690633e-08 << -1.5030550064406802e-09 << 6.185775627031829e-11;
    QTest::newRow("lowpass, across buffers") << 0.0 << 2990 << 25 << 1.7383534600305496e-07 << -1.064022285676407e-09 << -3.919694732307241e-09;
    QTest::newRow("lowpass, end") << 0.0 << 6000 << 7 << 3.491180168507228e-08 << -3.666942281729456e-09 << -4.807140128919311e-09;
    QTest::newRow("bandpass, start") << 1.0 << 0 << 5 << 1.5276783148546238e-08 << 2.396619036799164e-09 << -1.8021456675591414e-09;
    QTest::newRow("bandpass, across buffers") << 1.0 << 2990 << 25 << 5.940930901345105e-08 << 1.7552299025034232e-09 << 1.3481973317834655e-10;
    QTest::newRow("bandpass, end") << 1.0 << 6000 << 7 << 2.0515146096757774e-08 << -7.04241517427401e-10 << -1.2819215478145205e-09;
}

void TestMneRawDataPython::filtersSegments()
{
    QFETCH(double, highpass);
    QFETCH(int, offset);
    QFETCH(int, ns);
    QFETCH(double, absSum);
    QFETCH(double, eegFirst);
    QFETCH(double, eogLast);

    DipoleFitFilterSettings filter;
    filter.filter_on = true;
    filter.size = 4096;
    filter.taper_size = 2048;
    filter.highpass = filter.eog_highpass = static_cast<float>(highpass);
    filter.lowpass = filter.eog_lowpass = 40.0f;
    filter.lowpass_width = filter.eog_lowpass_width = 5.0f;
    std::unique_ptr<detail::FilteredRawReader> raw(detail::FilteredRawReader::open_file(m_rawPath.toStdU16String(), false, false, filter));
    QVERIFY(raw);

    const VectorXi sel = makeSelection();
    PickBuffer buf(static_cast<int>(sel.size()), ns);
    QCOMPARE(raw->pick_data_filt(&sel, raw->first_samp + offset, buf.values), 0);

    double sum = 0.0;
    for (int c = 0; c < static_cast<int>(sel.size()); ++c)
        if (c != 4)
            sum += buf.values.row(c).cast<double>().cwiseAbs().sum();
    QVERIFY2(closeTo(sum, absSum, 1e-4), qPrintable(QStringLiteral("abs sum %1").arg(sum, 0, 'g', 12)));
    QVERIFY2(closeTo(buf.values(3, 0), eegFirst, 1e-3), qPrintable(QStringLiteral("EEG %1").arg(buf.values(3, 0), 0, 'g', 12)));
    QVERIFY2(closeTo(buf.values(5, ns - 1), eogLast, 1e-3), qPrintable(QStringLiteral("EOG %1").arg(buf.values(5, ns - 1), 0, 'g', 12)));

    // The stimulus channel passes through unfiltered.
    PickBuffer plain(static_cast<int>(sel.size()), ns);
    QCOMPARE(raw->pick_data(&sel, raw->first_samp + offset, plain.values), 0);
    QCOMPARE(buf.values.row(4), plain.values.row(4));

    // Without a selection every channel is filtered, in file order; a fresh reader has no cached buffers.
    std::unique_ptr<detail::FilteredRawReader> fresh(detail::FilteredRawReader::open_file(m_rawPath.toStdU16String(), false, false, filter));
    PickBuffer all(fresh->info.nchan, ns);
    QCOMPARE(fresh->pick_data_filt(nullptr, fresh->first_samp + offset, all.values), 0);
    for (int c = 0; c < static_cast<int>(sel.size()); ++c)
        QCOMPARE(all.values.row(sel[c]), buf.values.row(c));

    // Switching to this filter from another one, after data was filtered with that, gives the same data
    DipoleFitFilterSettings other = filter;
    other.highpass = other.eog_highpass = static_cast<float>(1.0 - highpass);
    std::unique_ptr<detail::FilteredRawReader> switched(detail::FilteredRawReader::open_file(m_rawPath.toStdU16String(), false, false, other));
    PickBuffer before(static_cast<int>(sel.size()), ns);
    QCOMPARE(switched->pick_data_filt(&sel, switched->first_samp + offset, before.values), 0);
    QVERIFY(before.values != buf.values);
    QVERIFY(switched->setFilter(filter));
    QVERIFY(!switched->setFilter(filter));
    PickBuffer after(static_cast<int>(sel.size()), ns);
    QCOMPARE(switched->pick_data_filt(&sel, switched->first_samp + offset, after.values), 0);
    QCOMPARE(after.values, buf.values);
}

//=============================================================================================================

void TestMneRawDataPython::rejectsMissingFile()
{
    std::unique_ptr<detail::FilteredRawReader> missing(detail::FilteredRawReader::open_file((m_rawPath + ".missing").toStdU16String(), false, false, DipoleFitFilterSettings()));
    QVERIFY(!missing);
}

//=============================================================================================================

void TestMneRawDataPython::padsBeforeDataWhenProjected()
{
    // A projected read that starts before the data is zero there and continues with projected data.
    const VectorXi sel = makeSelection();
    m_raw->proj = fileProjector();
    PickBuffer padded(static_cast<int>(sel.size()), 28);
    QCOMPARE(m_raw->pick_data_proj(&sel, m_raw->first_samp - 3, padded.values), 0);
    PickBuffer unpadded(static_cast<int>(sel.size()), 25);
    QCOMPARE(m_raw->pick_data_proj(&sel, m_raw->first_samp, unpadded.values), 0);
    m_raw->proj.resize(0, 0);
    QVERIFY((padded.values.leftCols(3).array() == 0.0f).all());
    QVERIFY(padded.values.col(3).head(3).cwiseAbs().minCoeff() > 0.0f);
    QCOMPARE(padded.values.rightCols(25), unpadded.values);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneRawDataPython)
#include "test_inv_raw_data_python.moc"
