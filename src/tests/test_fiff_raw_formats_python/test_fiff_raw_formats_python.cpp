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

#include "../common/mne_test.h"
#include <mne/base/string_utils.h>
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
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <string>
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

std::string fixture(const std::string& fmt)
{
    return std::format(MNE_RAW_FORMATS_DATA_DIR "/raw_{}_raw.fif", fmt);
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
class TestFiffRawFormatsPython
{
public:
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
    mne::test::add_column<std::string>("fmt");
    mne::test::add_column<double>("absSum");
    mne::test::add_column<double>("eeg7");
    mne::test::add_column<double>("projAbsSum");
    mne::test::add_column<double>("projMeg5");
    mne::test::add_column<double>("selSum");
    mne::test::add_column<double>("selProjSum");

    // mne-python: data channels 0-8 abs sum, EEG 001 sample 7, the same after apply_proj(),
    // MEG 0113 sample 5 projected, and samples 20-39 of (EOG 061, MEG 0113, EEG 001).
    mne::test::new_row("short (DAU_PACK16)") << "short" << 3.7340294521826274e-06 << -8.299999966834837e-09 << 1.0532204256066103e-06 << -6.230000285419382e-15 << 2.28944088735189e-07 << 1.9395908887498217e-07;
    mne::test::new_row("int") << "int" << 3.7340294521826274e-06 << -8.299999966834837e-09 << 1.0532204256066103e-06 << -6.230000285419382e-15 << 2.28944088735189e-07 << 1.9395908887498217e-07;
    mne::test::new_row("single") << "single" << 3.734759701859785e-06 << -8.301816373077579e-09 << 1.0535215929356122e-06 << -6.230249308868291e-15 << 2.2902833386270715e-07 << 1.9403356743244809e-07;
    mne::test::new_row("double") << "double" << 3.734759713188641e-06 << -8.301816550715775e-09 << 1.0535215955914416e-06 << -6.2302493568295474e-15 << 2.2902833419616957e-07 << 1.9403356787203518e-07;
}

void TestFiffRawFormatsPython::readsFormat()
{
    MNE_FETCH(std::string, fmt);
    MNE_FETCH(double, absSum);
    MNE_FETCH(double, eeg7);
    MNE_FETCH(double, projAbsSum);
    MNE_FETCH(double, projMeg5);
    MNE_FETCH(double, selSum);
    MNE_FETCH(double, selProjSum);

    Raw raw = read_raw_fif(fixture(fmt)).value();
    MNE_COMPARE(raw.first_samp, 13900);
    MNE_COMPARE(raw.last_samp, 14019);
    MNE_COMPARE(raw.info.nchan, 12);

    MatrixXd data, times;
    MNE_VERIFY(raw.read_raw_segment(data, times));
    MNE_COMPARE(data.rows(), 12);
    MNE_COMPARE(data.cols(), 120);
    MNE_VERIFY2(closeTo(data.topRows(9).cwiseAbs().sum(), absSum, 1e-6), std::format("{:.12g}", data.topRows(9).cwiseAbs().sum()));
    MNE_VERIFY(closeTo(data(6, 7), eeg7, 1e-6));
    MNE_COMPARE(data.row(9).maxCoeff(), 2.0);
    // MNE-Python 1.13.2: raw.first_time + raw.times[[0, -1]] in acquisition seconds.
    MNE_COMPARE(times.rows(), 1);
    MNE_COMPARE(times.cols(), 120);
    MNE_COMPARE(times(0, 0), 46.28589104835986);
    MNE_COMPARE(times(0, 119), 46.68215155445733);

    // Channel selection in a different order, part of the record only.
    RowVectorXi sel(3);
    sel << 10, 0, 6;
    MatrixXd selData, selTimes;
    MNE_VERIFY(raw.read_raw_segment(selData, selTimes, raw.first_samp + 20, raw.first_samp + 39, sel));
    MNE_COMPARE(selData.rows(), 3);
    MNE_COMPARE(selData.cols(), 20);
    MNE_VERIFY2(closeTo(selData.cwiseAbs().sum(), selSum, 1e-6), std::format("{:.12g}", selData.cwiseAbs().sum()));
    MNE_COMPARE(selData.row(1), data.block(0, 20, 1, 20));

    // The time-based reader picks the same samples.
    MatrixXd timeData, timeTimes;
    MNE_VERIFY(raw.read_raw_segment_times(timeData, timeTimes, (raw.first_samp + 20) / raw.info.sfreq, (raw.first_samp + 39) / raw.info.sfreq, sel));
    MNE_COMPARE(timeData, selData);

    // SSP as mne-python's apply_proj() (PCA-v1..3 and the average EEG reference).
    raw.activate_projections();
    MNE_VERIFY(raw.proj.size() > 0);
    MatrixXd proj, projTimes;
    MNE_VERIFY(raw.read_raw_segment(proj, projTimes));
    MNE_VERIFY2(closeTo(proj.topRows(9).cwiseAbs().sum(), projAbsSum, 1e-5), std::format("{:.12g}", proj.topRows(9).cwiseAbs().sum()));
    MNE_VERIFY2(closeTo(proj(0, 5), projMeg5, 1e-4), std::format("{:.12g}", proj(0, 5)));
    MatrixXd selProj, selProjTimes;
    MNE_VERIFY(raw.read_raw_segment(selProj, selProjTimes, raw.first_samp + 20, raw.first_samp + 39, sel));
    MNE_VERIFY2(closeTo(selProj.cwiseAbs().sum(), selProjSum, 1e-5), std::format("{:.12g}", selProj.cwiseAbs().sum()));

    // The overload used by the browsers also returns the operator it applied to the stored samples:
    // projector times calibration, so mult * (data / cal) reproduces the projected segment.
    SparseMatrix<double> mult;
    MatrixXd multData, multTimes, none, noneTimes;
    MNE_VERIFY(raw.read_raw_segment(multData, multTimes, mult, raw.first_samp + 20, raw.first_samp + 39, sel));
    MNE_VERIFY((multData - selProj).cwiseAbs().maxCoeff() <= 1e-12 * selProj.cwiseAbs().maxCoeff());
    MNE_COMPARE(static_cast<int>(mult.rows()), 3);
    MNE_COMPARE(static_cast<int>(mult.cols()), 12);
    const MatrixXd stored = raw.cals.asDiagonal().inverse() * data.middleCols(20, 20);
    MNE_VERIFY((MatrixXd(mult) * stored - selProj).cwiseAbs().maxCoeff() <= 1e-9 * selProj.cwiseAbs().maxCoeff());
    MNE_VERIFY(raw.read_raw_segment(multData, multTimes, mult));
    MNE_VERIFY((multData - proj).cwiseAbs().maxCoeff() <= 1e-12 * proj.cwiseAbs().maxCoeff());
    MNE_VERIFY(!raw.read_raw_segment(none, noneTimes, mult, raw.last_samp + 10, raw.last_samp + 20));

    // Without a projector the overload returns the calibration alone.
    raw.proj = MatrixXd();
    MNE_VERIFY(raw.read_raw_segment(multData, multTimes, mult, raw.first_samp + 20, raw.first_samp + 39, sel));
    MNE_COMPARE(multData, selData);
    MNE_VERIFY((MatrixXd(mult).diagonal() - Vector3d(raw.cals(10), raw.cals(0), raw.cals(6))).cwiseAbs().maxCoeff() == 0.0);
    MNE_VERIFY(raw.read_raw_segment(multData, multTimes, mult));
    MNE_COMPARE(multData, data);

    // Out-of-range requests fail cleanly.
    MNE_VERIFY(!raw.read_raw_segment(none, noneTimes, raw.last_samp + 10, raw.last_samp + 20));
}

//=============================================================================================================

void TestFiffRawFormatsPython::readsAcquisitionSkip()
{
    // data/raw_skip_raw.fif (make_skip_fixture.py): ramp data whose samples 70-89 were written as a
    // two-buffer FIFF_DATA_SKIP; mne-python reads them as zeros.
    Raw raw = read_raw_fif(fixture("skip")).value();
    MNE_COMPARE(raw.first_samp, 50);
    MNE_COMPARE(raw.last_samp, 149);

    MatrixXd data, times;
    MNE_VERIFY(raw.read_raw_segment(data, times));
    MNE_COMPARE(data.cols(), 100);
    for (int s = 0; s < 100; ++s) {
        const double expected = (s >= 70 && s < 90) ? 0.0 : s * 1e-6;
        // Stored as float32.
        MNE_VERIFY2(std::abs(data(0, s) - expected) < 1e-12 + 1e-7 * std::abs(expected), std::format("sample {}: {}", s, data(0, s)));
    }
    MNE_VERIFY(std::abs(data(1, 95) + 95e-6) < 1e-11);

    // A selection spanning the skip, starting and ending inside data buffers.
    RowVectorXi sel(2);
    sel << 2, 1;
    MatrixXd part, partTimes;
    MNE_VERIFY(raw.read_raw_segment(part, partTimes, raw.first_samp + 65, raw.first_samp + 94, sel));
    MNE_COMPARE(part.rows(), 2);
    MNE_COMPARE(part.cols(), 30);
    MNE_COMPARE(part.row(1), data.block(1, 65, 1, 30));
    MNE_VERIFY(std::abs(part(0, 0) - 7e-6) < 1e-12);
    MNE_COMPARE(part(0, 10), 0.0);

    // The bad_acq_skip annotation as mne.annotations._read_annotations_fif returns it (no orig_time).
    FIFFStream stream(mne::path_from_utf8(fixture("skip")));
    MNE_VERIFY(stream.open());
    Annotations annotations;
    fiff_int_t origTime[2] = {0, 0};
    MNE_VERIFY(stream.read_annotations(stream.dirtree(), annotations, origTime));
    MNE_COMPARE(origTime[0], -1);
    MNE_COMPARE(annotations.size(), std::size_t{1});
    MNE_COMPARE(annotations[0].onset, 1.2000000476837158);
    MNE_COMPARE(annotations[0].duration, 0.19999992847442627);
    MNE_COMPARE(annotations[0].description, std::string("bad_acq_skip"));
    MNE_VERIFY(annotations[0].ch_names.empty());

    FIFFStream noAnnotations(mne::path_from_utf8(fixture("single")));
    MNE_VERIFY(noAnnotations.open());
    MNE_VERIFY(!noAnnotations.read_annotations(noAnnotations.dirtree(), annotations, origTime));
    MNE_VERIFY(annotations.empty());
}

//=============================================================================================================

void TestFiffRawFormatsPython::readsLeadingSkip()
{
    // data/raw_skip_start_raw.fif (make_skip_fixture.py): the first two buffers (samples 0-19 of
    // first_samp 50) are a FIFF_DATA_SKIP; mne-python starts the recording at sample 70.
    Raw raw = read_raw_fif(fixture("skip_start")).value();
    MNE_COMPARE(raw.first_samp, 70);
    MNE_COMPARE(raw.last_samp, 149);
    MatrixXd ref, times;
    MNE_VERIFY(raw.read_raw_segment(ref, times));
    MNE_COMPARE(ref.cols(), 80);
    MNE_VERIFY(std::abs(ref(0, 0) - 20e-6) < 1e-11);

    // MNE-C either counts the skip into first_samp or, with omit_skip, starts at zero.
    for (bool omit : {false, true}) {
        std::unique_ptr<detail::FilteredRawReader> mne(detail::FilteredRawReader::open_file(mne::path_from_utf8(fixture("skip_start")), omit, false, DipoleFitFilterSettings()));
        MNE_VERIFY(mne);
        MNE_COMPARE(mne->first_samp, omit ? 0 : 70);
        MNE_COMPARE(mne->omit_samp, omit ? 70 : 0);
        Eigen::Matrix<float, Dynamic, Dynamic, RowMajor> values(mne->info.nchan, 80);
        MNE_COMPARE(mne->pick_data(nullptr, mne->first_samp, values), 0);
        MNE_VERIFY((values.cast<double>() - ref).cwiseAbs().maxCoeff() <= 1e-6 * ref.cwiseAbs().maxCoeff());
    }
}

//=============================================================================================================

void TestFiffRawFormatsPython::projectsAcrossSkip()
{
    // raw_skip_raw.fif: EEG 001 = s, EEG 002 = -s (x 1e-6, s from 0), samples 70-89 skipped.
    // The average reference over the two EEG channels leaves them unchanged (their mean is 0).
    std::unique_ptr<detail::FilteredRawReader> mne(detail::FilteredRawReader::open_file(mne::path_from_utf8(fixture("skip")), false, false, DipoleFitFilterSettings()));
    MNE_VERIFY(mne);
    const auto avref = detail::average_eeg_reference(mne->info.chs);
    MNE_VERIFY(avref);
    MNE_COMPARE(Projection::make_projector({*avref}, mne->ch_names, mne->proj), 1);

    // From 2 samples before the data to 3 past its end, across the skip.
    const int first = mne->first_samp - 2;
    const int ns = 105;
    for (bool project : {false, true}) {
        Eigen::Matrix<float, Dynamic, Dynamic, RowMajor> values(3, ns);
        MNE_COMPARE(project ? mne->pick_data_proj(nullptr, first, values) : mne->pick_data(nullptr, first, values), 0);
        for (int k = 0; k < ns; ++k) {
            const int s = std::clamp(k - 2, 0, 99);
            const float expected = (k < 2 || (s >= 70 && s < 90)) ? 0.0f : s * 1e-6f;
            const float tol = 1e-12f + 1e-6f * expected;
            MNE_VERIFY2(std::abs(values(0, k) - expected) <= tol && std::abs(values(1, k) + expected) <= tol,
                        std::format("{} sample {}: {}", project, k, values(0, k)));
        }
    }
}

//=============================================================================================================

void TestFiffRawFormatsPython::readsSssInfo()
{
    // data/raw_sss_raw.fif (make_sss_fixture.py) carries the SSS block of an mne-python maxwell_filter
    // run: job 2, head frame, origin (0, 0, 40) mm, 306 channels, orders 8 / 3, 70 of 80 internal
    // and all 15 external components in use.
    auto sss = SSSInfo::read(mne::path_from_utf8(fixture("sss")));
    MNE_VERIFY(sss);
    MNE_COMPARE(sss->job, FIFFV_SSS_JOB_FILTER);
    MNE_COMPARE(sss->coord_frame, FIFFV_COORD_HEAD);
    MNE_VERIFY((Map<const Vector3f>(sss->origin) - Vector3f(0.0f, 0.0f, 0.04f)).norm() < 1e-7f);
    MNE_COMPARE(sss->nchan, 306);
    MNE_COMPARE(sss->in_order, 8);
    MNE_COMPARE(sss->out_order, 3);
    MNE_COMPARE(sss->comp_info.size(), 95);
    MNE_COMPARE(sss->in_nuse, 70);
    MNE_COMPARE(sss->out_nuse, 15);

    // detail::FilteredRawReader keeps it; a file without SSS information has none.
    std::unique_ptr<detail::FilteredRawReader> mne(detail::FilteredRawReader::open_file(mne::path_from_utf8(fixture("sss")), false, false, DipoleFitFilterSettings()));
    MNE_VERIFY(mne && mne->sss);
    MNE_COMPARE(mne->sss->in_nuse, 70);
    std::unique_ptr<detail::FilteredRawReader> plain(detail::FilteredRawReader::open_file(mne::path_from_utf8(fixture("single")), false, false, DipoleFitFilterSettings()));
    MNE_VERIFY(plain && !plain->sss);
}

//=============================================================================================================

void TestFiffRawFormatsPython::mneRawDataMatches_data()
{
    mne::test::add_column<std::string>("fmt");
    for (const char* fmt : {"short", "int", "single", "double", "skip"})
        mne::test::new_row(fmt) << std::string(fmt);
}

void TestFiffRawFormatsPython::mneRawDataMatches()
{
    // MNE-C's buffered reader must return what Raw (checked against mne-python above) does.
    MNE_FETCH(std::string, fmt);
    Raw raw = read_raw_fif(fixture(fmt)).value();
    MatrixXd ref, times;
    MNE_VERIFY(raw.read_raw_segment(ref, times));

    std::unique_ptr<detail::FilteredRawReader> mne(detail::FilteredRawReader::open_file(mne::path_from_utf8(fixture(fmt)), false, false, DipoleFitFilterSettings()));
    MNE_VERIFY(mne);
    MNE_COMPARE(mne->first_samp, raw.first_samp);
    const int nchan = mne->info.nchan;
    const int ns = static_cast<int>(ref.cols());
    Eigen::Matrix<float, Dynamic, Dynamic, RowMajor> values(nchan, ns);
    MNE_COMPARE(mne->pick_data(nullptr, mne->first_samp, values), 0);
    const double scale = ref.cwiseAbs().maxCoeff();
    MNE_VERIFY2((values.cast<double>() - ref).cwiseAbs().maxCoeff() <= 1e-6 * scale,
                std::format("{}", (values.cast<double>() - ref).cwiseAbs().maxCoeff() / scale));
}

//=============================================================================================================

void TestFiffRawFormatsPython::mneRawDataNormalisesChannels()
{
    // data/raw_unit_mul_raw.fif (make_unit_mul_fixture.py): EEG 002 has unit_mul -6 and STI 014 range 2.
    // As in MNE-C's mne_open_raw_data, unit_mul is folded into cal and the trigger range reset to 1.
    Raw raw = read_raw_fif(fixture("unit_mul")).value();
    MatrixXd ref, times;
    MNE_VERIFY(raw.read_raw_segment(ref, times));

    std::unique_ptr<detail::FilteredRawReader> mne(detail::FilteredRawReader::open_file(mne::path_from_utf8(fixture("unit_mul")), false, false, DipoleFitFilterSettings()));
    MNE_VERIFY(mne);
    MNE_COMPARE(mne->info.chs[1].unit_mul, 0);
    MNE_COMPARE(mne->info.chs[2].range, 1.0f);
    Eigen::Matrix<float, Dynamic, Dynamic, RowMajor> values(3, 20);
    MNE_COMPARE(mne->pick_data(nullptr, mne->first_samp, values), 0);
    MNE_VERIFY((values.row(0).cast<double>() - ref.row(0)).cwiseAbs().maxCoeff() < 1e-12);
    MNE_VERIFY((values.row(1).cast<double>() - 1e-6 * ref.row(1)).cwiseAbs().maxCoeff() < 1e-6 * 1e-6 * ref.row(1).cwiseAbs().maxCoeff());
    MNE_VERIFY((values.row(2).cast<double>() - 0.5 * ref.row(2)).cwiseAbs().maxCoeff() < 1e-6);
}

//=============================================================================================================

void TestFiffRawFormatsPython::measDataKeepsTrigger()
{
    // data/trigger-ave.fif (make_trigger_evoked_fixture.py): STI 014 with cal 2 next to two EEG channels.
    // The trigger channel divided by its calibration gives the codes, as MNE-C's stim14 of the measurement data.
    const Evoked meas = read_evoked(mne::path_from_utf8(std::string(MNE_RAW_FORMATS_DATA_DIR "/trigger-ave.fif")), 0, {}, false).value();
    const int sti = mne::channel_index(meas.info.ch_names, "STI 014");
    MNE_VERIFY(sti >= 0);
    MNE_COMPARE(meas.info.chs[sti].cal, 2.0f);
    VectorXd codes(8);
    codes << 0, 6, 6, 0, 0, 10, 10, 0;
    MNE_COMPARE(meas.data.cols(), Index(8));
    MNE_VERIFY((meas.data.row(sti).transpose() / meas.info.chs[sti].cal - codes / 2.0).cwiseAbs().maxCoeff() < 1e-6);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestFiffRawFormatsPython, MNE_TEST_DATA(readsFormat), MNE_TEST(readsAcquisitionSkip), MNE_TEST(readsLeadingSkip), MNE_TEST(projectsAcrossSkip), MNE_TEST(readsSssInfo), MNE_TEST_DATA(mneRawDataMatches), MNE_TEST(mneRawDataNormalisesChannels), MNE_TEST(measDataKeepsTrigger))
