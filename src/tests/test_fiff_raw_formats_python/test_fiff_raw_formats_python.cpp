//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_fiff_raw_formats_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Reads raw FIFF data stored as short, int, single and double against mne-python.
 *
 * data/raw_{short,int,single,double}_raw.fif hold 12 channels x 120 samples of
 * the sample raw file, written by mne-python in each storage format
 * (make_raw_format_fixtures.py). Each file is read whole and with a channel
 * selection, with and without SSP, and compared with mne.io.Raw.get_data()
 * on the same file (values printed by the fixture script).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/channel_name.h>
#include <mne/core/evoked.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/annotations.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/inv/dipole_fit/dipole_fit_filter_settings.h>
#include <mne/inv/dipole_fit/detail/filtered_raw_reader.h>
#include <mne/inv/dipole_fit/detail/fit_projections.h>
#include <mne/inv/sss_info.h>
#include <mne/io/fiff/fiff_annotations_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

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

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

QString fixture(const QString& fmt)
{
    return QStringLiteral(MNE_RAW_FORMATS_DATA_DIR "/raw_%1_raw.fif").arg(fmt);
}

bool closeTo(double actual, double expected, double rel)
{
    return std::abs(actual - expected) <= rel * std::abs(expected);
}

} // namespace

//=============================================================================================================
/**
 * Reads raw data in every FIFF storage format.
 */
class TestFiffRawFormatsPython : public QObject
{
    Q_OBJECT

private slots:
    void readsFormat_data();
    void readsFormat();
    void readsAcquisitionSkip();
    void readsLeadingSkip();
    void projectsAcrossSkip();
    void readsSssInfo();
    void mneRawDataMatches_data();
    void mneRawDataMatches();
    void mneRawDataNormalisesChannels();
    void measDataKeepsTrigger();
};

//=============================================================================================================

void TestFiffRawFormatsPython::readsFormat_data()
{
    QTest::addColumn<QString>("fmt");
    QTest::addColumn<double>("absSum");
    QTest::addColumn<double>("eeg7");
    QTest::addColumn<double>("projAbsSum");
    QTest::addColumn<double>("projMeg5");
    QTest::addColumn<double>("selSum");
    QTest::addColumn<double>("selProjSum");

    // mne-python: data channels 0-8 abs sum, EEG 001 sample 7, the same after apply_proj(),
    // MEG 0113 sample 5 projected, and samples 20-39 of (EOG 061, MEG 0113, EEG 001).
    QTest::newRow("short (DAU_PACK16)") << "short" << 3.7340294521826274e-06 << -8.299999966834837e-09 << 1.0532204256066103e-06 << -6.230000285419382e-15 << 2.28944088735189e-07 << 1.9395908887498217e-07;
    QTest::newRow("int") << "int" << 3.7340294521826274e-06 << -8.299999966834837e-09 << 1.0532204256066103e-06 << -6.230000285419382e-15 << 2.28944088735189e-07 << 1.9395908887498217e-07;
    QTest::newRow("single") << "single" << 3.734759701859785e-06 << -8.301816373077579e-09 << 1.0535215929356122e-06 << -6.230249308868291e-15 << 2.2902833386270715e-07 << 1.9403356743244809e-07;
    QTest::newRow("double") << "double" << 3.734759713188641e-06 << -8.301816550715775e-09 << 1.0535215955914416e-06 << -6.2302493568295474e-15 << 2.2902833419616957e-07 << 1.9403356787203518e-07;
}

void TestFiffRawFormatsPython::readsFormat()
{
    QFETCH(QString, fmt);
    QFETCH(double, absSum);
    QFETCH(double, eeg7);
    QFETCH(double, projAbsSum);
    QFETCH(double, projMeg5);
    QFETCH(double, selSum);
    QFETCH(double, selProjSum);

    Raw raw = read_raw_fif(fixture(fmt).toStdString()).value();
    QCOMPARE(raw.first_samp, 13900);
    QCOMPARE(raw.last_samp, 14019);
    QCOMPARE(raw.info.nchan, 12);

    MatrixXd data, times;
    QVERIFY(raw.read_raw_segment(data, times));
    QCOMPARE(data.rows(), 12);
    QCOMPARE(data.cols(), 120);
    QVERIFY2(closeTo(data.topRows(9).cwiseAbs().sum(), absSum, 1e-6), qPrintable(QString::number(data.topRows(9).cwiseAbs().sum(), 'g', 12)));
    QVERIFY(closeTo(data(6, 7), eeg7, 1e-6));
    QCOMPARE(data.row(9).maxCoeff(), 2.0);
    QVERIFY(std::abs(times(0, 0) - 13900 / raw.info.sfreq) < 1e-6);

    // Channel selection in a different order, part of the record only.
    RowVectorXi sel(3);
    sel << 10, 0, 6;
    MatrixXd selData, selTimes;
    QVERIFY(raw.read_raw_segment(selData, selTimes, raw.first_samp + 20, raw.first_samp + 39, sel));
    QCOMPARE(selData.rows(), 3);
    QCOMPARE(selData.cols(), 20);
    QVERIFY2(closeTo(selData.cwiseAbs().sum(), selSum, 1e-6), qPrintable(QString::number(selData.cwiseAbs().sum(), 'g', 12)));
    QCOMPARE(selData.row(1), data.block(0, 20, 1, 20));

    // The time-based reader picks the same samples.
    MatrixXd timeData, timeTimes;
    QVERIFY(raw.read_raw_segment_times(timeData, timeTimes, (raw.first_samp + 20) / raw.info.sfreq, (raw.first_samp + 39) / raw.info.sfreq, sel));
    QCOMPARE(timeData, selData);

    // SSP as mne-python's apply_proj() (PCA-v1..3 and the average EEG reference).
    raw.activate_projections();
    QVERIFY(raw.proj.size() > 0);
    MatrixXd proj, projTimes;
    QVERIFY(raw.read_raw_segment(proj, projTimes));
    QVERIFY2(closeTo(proj.topRows(9).cwiseAbs().sum(), projAbsSum, 1e-5), qPrintable(QString::number(proj.topRows(9).cwiseAbs().sum(), 'g', 12)));
    QVERIFY2(closeTo(proj(0, 5), projMeg5, 1e-4), qPrintable(QString::number(proj(0, 5), 'g', 12)));
    MatrixXd selProj, selProjTimes;
    QVERIFY(raw.read_raw_segment(selProj, selProjTimes, raw.first_samp + 20, raw.first_samp + 39, sel));
    QVERIFY2(closeTo(selProj.cwiseAbs().sum(), selProjSum, 1e-5), qPrintable(QString::number(selProj.cwiseAbs().sum(), 'g', 12)));

    // The overload used by the browsers also returns the operator it applied to the stored samples:
    // projector times calibration, so mult * (data / cal) reproduces the projected segment.
    SparseMatrix<double> mult;
    MatrixXd multData, multTimes, none, noneTimes;
    QVERIFY(raw.read_raw_segment(multData, multTimes, mult, raw.first_samp + 20, raw.first_samp + 39, sel));
    QVERIFY((multData - selProj).cwiseAbs().maxCoeff() <= 1e-12 * selProj.cwiseAbs().maxCoeff());
    QCOMPARE(static_cast<int>(mult.rows()), 3);
    QCOMPARE(static_cast<int>(mult.cols()), 12);
    const MatrixXd stored = raw.cals.asDiagonal().inverse() * data.middleCols(20, 20);
    QVERIFY((MatrixXd(mult) * stored - selProj).cwiseAbs().maxCoeff() <= 1e-9 * selProj.cwiseAbs().maxCoeff());
    QVERIFY(raw.read_raw_segment(multData, multTimes, mult));
    QVERIFY((multData - proj).cwiseAbs().maxCoeff() <= 1e-12 * proj.cwiseAbs().maxCoeff());
    QVERIFY(!raw.read_raw_segment(none, noneTimes, mult, raw.last_samp + 10, raw.last_samp + 20));

    // Without a projector the overload returns the calibration alone.
    raw.proj = MatrixXd();
    QVERIFY(raw.read_raw_segment(multData, multTimes, mult, raw.first_samp + 20, raw.first_samp + 39, sel));
    QCOMPARE(multData, selData);
    QVERIFY((MatrixXd(mult).diagonal() - Vector3d(raw.cals(10), raw.cals(0), raw.cals(6))).cwiseAbs().maxCoeff() == 0.0);
    QVERIFY(raw.read_raw_segment(multData, multTimes, mult));
    QCOMPARE(multData, data);

    // Out-of-range requests fail cleanly.
    QVERIFY(!raw.read_raw_segment(none, noneTimes, raw.last_samp + 10, raw.last_samp + 20));
}

//=============================================================================================================

void TestFiffRawFormatsPython::readsAcquisitionSkip()
{
    // data/raw_skip_raw.fif (make_skip_fixture.py): ramp data whose samples 70-89 were written as a
    // two-buffer FIFF_DATA_SKIP; mne-python reads them as zeros.
    Raw raw = read_raw_fif(fixture("skip").toStdString()).value();
    QCOMPARE(raw.first_samp, 50);
    QCOMPARE(raw.last_samp, 149);

    MatrixXd data, times;
    QVERIFY(raw.read_raw_segment(data, times));
    QCOMPARE(data.cols(), 100);
    for (int s = 0; s < 100; ++s) {
        const double expected = (s >= 70 && s < 90) ? 0.0 : s * 1e-6;
        // Stored as float32.
        QVERIFY2(std::abs(data(0, s) - expected) < 1e-12 + 1e-7 * std::abs(expected), qPrintable(QString("sample %1: %2").arg(s).arg(data(0, s))));
    }
    QVERIFY(std::abs(data(1, 95) + 95e-6) < 1e-11);

    // A selection spanning the skip, starting and ending inside data buffers.
    RowVectorXi sel(2);
    sel << 2, 1;
    MatrixXd part, partTimes;
    QVERIFY(raw.read_raw_segment(part, partTimes, raw.first_samp + 65, raw.first_samp + 94, sel));
    QCOMPARE(part.rows(), 2);
    QCOMPARE(part.cols(), 30);
    QCOMPARE(part.row(1), data.block(1, 65, 1, 30));
    QVERIFY(std::abs(part(0, 0) - 7e-6) < 1e-12);
    QCOMPARE(part(0, 10), 0.0);

    // The bad_acq_skip annotation as mne.annotations._read_annotations_fif returns it (no orig_time).
    FIFFStream stream(QString(fixture("skip")).toStdU16String());
    QVERIFY(stream.open());
    Annotations annotations;
    fiff_int_t origTime[2] = {0, 0};
    QVERIFY(stream.read_annotations(stream.dirtree(), annotations, origTime));
    QCOMPARE(origTime[0], -1);
    QCOMPARE(annotations.size(), std::size_t{1});
    QCOMPARE(annotations[0].onset, 1.2000000476837158);
    QCOMPARE(annotations[0].duration, 0.19999992847442627);
    QCOMPARE(annotations[0].description, std::string("bad_acq_skip"));
    QVERIFY(annotations[0].ch_names.empty());

    FIFFStream noAnnotations(QString(fixture("single")).toStdU16String());
    QVERIFY(noAnnotations.open());
    QVERIFY(!noAnnotations.read_annotations(noAnnotations.dirtree(), annotations, origTime));
    QVERIFY(annotations.empty());
}

//=============================================================================================================

void TestFiffRawFormatsPython::readsLeadingSkip()
{
    // data/raw_skip_start_raw.fif (make_skip_fixture.py): the first two buffers (samples 0-19 of
    // first_samp 50) are a FIFF_DATA_SKIP; mne-python starts the recording at sample 70.
    Raw raw = read_raw_fif(fixture("skip_start").toStdString()).value();
    QCOMPARE(raw.first_samp, 70);
    QCOMPARE(raw.last_samp, 149);
    MatrixXd ref, times;
    QVERIFY(raw.read_raw_segment(ref, times));
    QCOMPARE(ref.cols(), 80);
    QVERIFY(std::abs(ref(0, 0) - 20e-6) < 1e-11);

    // MNE-C either counts the skip into first_samp or, with omit_skip, starts at zero.
    for (bool omit : {false, true}) {
        std::unique_ptr<detail::FilteredRawReader> mne(detail::FilteredRawReader::open_file(fixture("skip_start").toStdU16String(), omit, false, DipoleFitFilterSettings()));
        QVERIFY(mne);
        QCOMPARE(mne->first_samp, omit ? 0 : 70);
        QCOMPARE(mne->omit_samp, omit ? 70 : 0);
        Matrix<float, Dynamic, Dynamic, RowMajor> values(mne->info.nchan, 80);
        QCOMPARE(mne->pick_data(nullptr, mne->first_samp, values), 0);
        QVERIFY((values.cast<double>() - ref).cwiseAbs().maxCoeff() <= 1e-6 * ref.cwiseAbs().maxCoeff());
    }
}

//=============================================================================================================

void TestFiffRawFormatsPython::projectsAcrossSkip()
{
    // raw_skip_raw.fif: EEG 001 = s, EEG 002 = -s (x 1e-6, s from 0), samples 70-89 skipped.
    // The average reference over the two EEG channels leaves them unchanged (their mean is 0).
    std::unique_ptr<detail::FilteredRawReader> mne(detail::FilteredRawReader::open_file(fixture("skip").toStdU16String(), false, false, DipoleFitFilterSettings()));
    QVERIFY(mne);
    const auto avref = detail::average_eeg_reference(mne->info.chs);
    QVERIFY(avref);
    QCOMPARE(Projection::make_projector({*avref}, mne->ch_names, mne->proj), 1);

    // From 2 samples before the data to 3 past its end, across the skip.
    const int first = mne->first_samp - 2;
    const int ns = 105;
    for (bool project : {false, true}) {
        Matrix<float, Dynamic, Dynamic, RowMajor> values(3, ns);
        QCOMPARE(project ? mne->pick_data_proj(nullptr, first, values) : mne->pick_data(nullptr, first, values), 0);
        for (int k = 0; k < ns; ++k) {
            const int s = std::clamp(k - 2, 0, 99);
            const float expected = (k < 2 || (s >= 70 && s < 90)) ? 0.0f : s * 1e-6f;
            const float tol = 1e-12f + 1e-6f * expected;
            QVERIFY2(std::abs(values(0, k) - expected) <= tol && std::abs(values(1, k) + expected) <= tol,
                     qPrintable(QString("%1 sample %2: %3").arg(project).arg(k).arg(values(0, k))));
        }
    }
}

//=============================================================================================================

void TestFiffRawFormatsPython::readsSssInfo()
{
    // data/raw_sss_raw.fif (make_sss_fixture.py) carries the SSS block of an mne-python maxwell_filter
    // run: job 2, head frame, origin (0, 0, 40) mm, 306 channels, orders 8 / 3, 70 of 80 internal
    // and all 15 external components in use.
    auto sss = SSSInfo::read(fixture("sss").toStdU16String());
    QVERIFY(sss);
    QCOMPARE(sss->job, FIFFV_SSS_JOB_FILTER);
    QCOMPARE(sss->coord_frame, FIFFV_COORD_HEAD);
    QVERIFY((Map<const Vector3f>(sss->origin) - Vector3f(0.0f, 0.0f, 0.04f)).norm() < 1e-7f);
    QCOMPARE(sss->nchan, 306);
    QCOMPARE(sss->in_order, 8);
    QCOMPARE(sss->out_order, 3);
    QCOMPARE(sss->comp_info.size(), 95);
    QCOMPARE(sss->in_nuse, 70);
    QCOMPARE(sss->out_nuse, 15);

    // detail::FilteredRawReader keeps it; a file without SSS information has none.
    std::unique_ptr<detail::FilteredRawReader> mne(detail::FilteredRawReader::open_file(fixture("sss").toStdU16String(), false, false, DipoleFitFilterSettings()));
    QVERIFY(mne && mne->sss);
    QCOMPARE(mne->sss->in_nuse, 70);
    std::unique_ptr<detail::FilteredRawReader> plain(detail::FilteredRawReader::open_file(fixture("single").toStdU16String(), false, false, DipoleFitFilterSettings()));
    QVERIFY(plain && !plain->sss);
}

//=============================================================================================================

void TestFiffRawFormatsPython::mneRawDataMatches_data()
{
    QTest::addColumn<QString>("fmt");
    for (const char* fmt : {"short", "int", "single", "double", "skip"})
        QTest::newRow(fmt) << QString(fmt);
}

void TestFiffRawFormatsPython::mneRawDataMatches()
{
    // MNE-C's buffered reader must return what Raw (checked against mne-python above) does.
    QFETCH(QString, fmt);
    Raw raw = read_raw_fif(fixture(fmt).toStdString()).value();
    MatrixXd ref, times;
    QVERIFY(raw.read_raw_segment(ref, times));

    std::unique_ptr<detail::FilteredRawReader> mne(detail::FilteredRawReader::open_file(fixture(fmt).toStdU16String(), false, false, DipoleFitFilterSettings()));
    QVERIFY(mne);
    QCOMPARE(mne->first_samp, raw.first_samp);
    const int nchan = mne->info.nchan;
    const int ns = static_cast<int>(ref.cols());
    Matrix<float, Dynamic, Dynamic, RowMajor> values(nchan, ns);
    QCOMPARE(mne->pick_data(nullptr, mne->first_samp, values), 0);
    const double scale = ref.cwiseAbs().maxCoeff();
    QVERIFY2((values.cast<double>() - ref).cwiseAbs().maxCoeff() <= 1e-6 * scale,
             qPrintable(QString::number((values.cast<double>() - ref).cwiseAbs().maxCoeff() / scale)));
}

//=============================================================================================================

void TestFiffRawFormatsPython::mneRawDataNormalisesChannels()
{
    // data/raw_unit_mul_raw.fif (make_unit_mul_fixture.py): EEG 002 has unit_mul -6 and STI 014 range 2.
    // As in MNE-C's mne_open_raw_data, unit_mul is folded into cal and the trigger range reset to 1.
    Raw raw = read_raw_fif(fixture("unit_mul").toStdString()).value();
    MatrixXd ref, times;
    QVERIFY(raw.read_raw_segment(ref, times));

    std::unique_ptr<detail::FilteredRawReader> mne(detail::FilteredRawReader::open_file(fixture("unit_mul").toStdU16String(), false, false, DipoleFitFilterSettings()));
    QVERIFY(mne);
    QCOMPARE(mne->info.chs[1].unit_mul, 0);
    QCOMPARE(mne->info.chs[2].range, 1.0f);
    Matrix<float, Dynamic, Dynamic, RowMajor> values(3, 20);
    QCOMPARE(mne->pick_data(nullptr, mne->first_samp, values), 0);
    QVERIFY((values.row(0).cast<double>() - ref.row(0)).cwiseAbs().maxCoeff() < 1e-12);
    QVERIFY((values.row(1).cast<double>() - 1e-6 * ref.row(1)).cwiseAbs().maxCoeff() < 1e-6 * 1e-6 * ref.row(1).cwiseAbs().maxCoeff());
    QVERIFY((values.row(2).cast<double>() - 0.5 * ref.row(2)).cwiseAbs().maxCoeff() < 1e-6);
}

//=============================================================================================================

void TestFiffRawFormatsPython::measDataKeepsTrigger()
{
    // data/trigger-ave.fif (make_trigger_evoked_fixture.py): STI 014 with cal 2 next to two EEG channels.
    // The trigger channel divided by its calibration gives the codes, as MNE-C's stim14 of the measurement data.
    const Evoked meas = read_evoked(QStringLiteral(MNE_RAW_FORMATS_DATA_DIR "/trigger-ave.fif").toStdU16String(), 0, {}, false).value();
    const int sti = mne::channel_index(meas.info.ch_names, "STI 014");
    QVERIFY(sti >= 0);
    QCOMPARE(meas.info.chs[sti].cal, 2.0f);
    VectorXd codes(8);
    codes << 0, 6, 6, 0, 0, 10, 10, 0;
    QCOMPARE(meas.data.cols(), Index(8));
    QVERIFY((meas.data.row(sti).transpose() / meas.info.chs[sti].cal - codes / 2.0).cwiseAbs().maxCoeff() < 1e-6);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestFiffRawFormatsPython)
#include "test_fiff_raw_formats_python.moc"
