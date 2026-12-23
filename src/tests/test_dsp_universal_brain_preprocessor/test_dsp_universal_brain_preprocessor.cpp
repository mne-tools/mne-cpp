//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_universal_brain_preprocessor.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    UniversalBrainPreprocessor, Resample::resampleFft, RobustScaler and TransformSet::headToMniTransform on
 *           synthetic recordings against closed forms: sines through the filters and the resampler, quartiles of
 *           known samples, channel features through known transforms, and every refusal.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/transform.h>
#include <mne/core/transform_set.h>
#include <mne/dsp/filter/resample.h>
#include <mne/dsp/universal_brain_preprocessor.h>
#include <mne/math/matrix.h>
#include <mne/ml/inference_tensor.h>
#include <mne/ml/robust_scaler.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::Vector3f;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

constexpr double sample_sfreq = 600.614990234375; // the MNE sample data

ChannelInfo channel(const std::string& name, int kind, int unit, const Vector3f& r0, int frame)
{
    ChannelInfo ch;
    ch.ch_name = name;
    ch.kind = kind;
    ch.unit = unit;
    ch.chpos.r0 = r0;
    ch.chpos.ex = Vector3f(1.0f, 0.0f, 0.0f);
    ch.chpos.ey = Vector3f(0.0f, 1.0f, 0.0f);
    ch.chpos.ez = Vector3f(0.0f, 0.0f, 1.0f);
    ch.coord_frame = frame;
    return ch;
}

Info info_of(const std::vector<ChannelInfo>& chs, double sfreq)
{
    Info info;
    info.sfreq = static_cast<float>(sfreq);
    info.chs = chs;
    info.nchan = static_cast<int>(chs.size());
    for (const ChannelInfo& ch : chs) {
        info.ch_names.push_back(ch.ch_name);
    }
    return info;
}

Eigen::RowVectorXd sine(Index n, double sfreq, double freq, double amplitude)
{
    Eigen::RowVectorXd x(n);
    for (Index i = 0; i < n; ++i) {
        x(i) = amplitude * std::sin(2.0 * std::numbers::pi * freq * static_cast<double>(i) / sfreq);
    }
    return x;
}

/**
 * Where the samples of Resample::resampleFft() lie, in s: the FFT resampling pads n samples by P in front
 * to a power of two L, resamples that to N = round(L new / old) samples and cuts R = round(P new / old) in front, so
 * that sample m lies at ((m + R) L / N - P) / old, up to half a sample and a rate error of 1 / 2 N off m / new.
 */
Eigen::RowVectorXd fft_sample_times(Index n, double newSfreq, double oldSfreq)
{
    const Index minAdd = std::min<Index>(n / 8, 100) * 2;
    Index padded = 1;
    while (padded < n + minAdd) {
        padded <<= 1;
    }
    const auto front = static_cast<double>((padded - n) / 2);
    const double resampled = std::nearbyint(static_cast<double>(padded) * newSfreq / oldSfreq);
    const double cut = std::nearbyint(front * newSfreq / oldSfreq);
    const Index nOut = Resample::resampledLength(n, newSfreq, oldSfreq);
    Eigen::RowVectorXd times(nOut);
    for (Index m = 0; m < nOut; ++m) {
        times(m) = ((static_cast<double>(m) + cut) * static_cast<double>(padded) / resampled - front) / oldSfreq;
    }
    return times;
}

/** @return The sine of @p freq and @p amplitude at @p times. */
Eigen::RowVectorXd sine_at(const Eigen::RowVectorXd& times, double freq, double amplitude)
{
    return (2.0 * std::numbers::pi * freq * times).array().sin() * amplitude;
}

/** @return The largest absolute difference of @p y and @p want between @p part and 1 - @p part of them. */
double interior_error(const Eigen::RowVectorXd& y, const Eigen::RowVectorXd& want, double part = 0.1)
{
    const auto first = static_cast<Index>(part * static_cast<double>(y.size()));
    return (y - want).segment(first, y.size() - 2 * first).cwiseAbs().maxCoeff();
}

/**
 * Checks a recording channel that was a sine of @p freq and @p amplitude with @p n samples at @p sfreq: the filters
 * pass it, so it is the robust-scaled sine at the resampled sample times. The frequency is incommensurate with
 * 200 Hz: the quartiles of a sine sampled at a few fixed phases hinge on those phases. Compared in the middle third: the odd
 * reflection at the end of a sine that does not end on a zero crossing has a kink, which the 33-s high-pass and the
 * 6.6-s notch filters spread over seconds, and the FFT resampling wraps around; in the middle this stays at the 1 %
 * level. Equality with the Universal Brain Model's own preprocessing is checked by test_dsp_universal_brain_python.
 */
void check_scaled_sine(const UniversalBrainRecording& recording, Index row, Index n, double sfreq, double freq, double amplitude)
{
    const Eigen::RowVectorXd ideal = sine_at(fft_sample_times(n, 200.0, sfreq), freq, amplitude);
    RobustScaler scaler;
    const auto scaled = scaler.fitTransform(MatrixView<const double>(ideal.data(), 1, ideal.size()));
    const Eigen::Map<const Eigen::RowVectorXd> want(scaled.data_handle(), scaled.size());
    CHECK(interior_error(recording.data.row(row).cast<double>(), want, 1.0 / 3.0) < 0.03);
    CHECK(std::abs(recording.scale(row) / scaler.scale()[0] - 1.0) < 0.01);
    CHECK(std::abs(recording.center(row) - scaler.center()[0]) < 0.02 * scaler.scale()[0]);
}

void test_resample_fft()
{
    // A 3 Hz sine down to 200 Hz from the sample data's rate: the new length (87292 = 4 x 139 x 157 for the padded
    // signal) takes the chirp-z path
    const Eigen::RowVectorXd x = sine(30000, sample_sfreq, 3.0, 1.0);
    const MatrixXd down = Resample::resampleFft(x, 200.0, sample_sfreq);
    CHECK(down.cols() == Resample::resampledLength(30000, 200.0, sample_sfreq));
    CHECK(down.cols() == 9990);
    CHECK(interior_error(down.row(0), sine_at(fft_sample_times(30000, 200.0, sample_sfreq), 3.0, 1.0)) < 1e-3);

    // Up from 150 to 200 Hz (smooth lengths, kissfft), and down by an integer factor
    const MatrixXd up = Resample::resampleFft(sine(6000, 150.0, 7.0, 2.0), 200.0, 150.0);
    CHECK(up.cols() == 8000);
    CHECK(interior_error(up.row(0), sine_at(fft_sample_times(6000, 200.0, 150.0), 7.0, 2.0)) < 2e-3);
    const MatrixXd integer = Resample::resampleFft(sine(10000, 1000.0, 11.0, 1.0), 200.0, 1000.0);
    CHECK(integer.cols() == 2000);
    CHECK(interior_error(integer.row(0), sine_at(fft_sample_times(10000, 200.0, 1000.0), 11.0, 1.0)) < 1e-3);

    // Equal rates and empty input pass through; a constant stays constant
    CHECK(Resample::resampleFft(x, sample_sfreq, sample_sfreq) == MatrixXd(x));
    CHECK(Resample::resampleFft(MatrixXd(0, 0), 200.0, 1000.0).size() == 0);
    const MatrixXd constant = Resample::resampleFft(MatrixXd::Constant(2, 1001, 3.5), 200.0, 1000.0);
    CHECK((constant.array() - 3.5).abs().maxCoeff() < 1e-12);
    CHECK(Resample::resampledLength(1, 200.0, 1000.0) == 1);
}

void test_robust_scaler()
{
    static_assert(!MatrixXd::IsRowMajor);
    MatrixXd data(4, 9);
    data.row(0) << 1, 2, 3, 4, 5, 6, 7, 8, 9;
    data.row(1) << 9, 8, 7, 6, 5, 4, 3, 2, 1;
    data.row(2).setConstant(2.0);
    data.row(3) << 1, 2, 3, 4, std::numeric_limits<double>::quiet_NaN(), 5, 6, 7, 8;

    RobustScaler scaler;
    const auto scaled = scaler.fitTransform(MatrixView<const double>(data.data(), data.rows(), data.cols()));
    // 1..9: median 5, quartiles 3 and 7; 1..8 (NaN dropped): median 4.5, quartiles 2.75 and 6.25 (linear)
    CHECK(scaler.center()[0] == 5.0 && scaler.scale()[0] == 4.0);
    CHECK(scaler.center()[1] == 5.0 && scaler.scale()[1] == 4.0);
    CHECK(scaler.center()[2] == 2.0 && scaler.scale()[2] == 1.0); // constant: only centred
    CHECK(scaler.center()[3] == 4.5 && scaler.scale()[3] == 3.5);
    CHECK((scaled[0, 8] == 1.0 && scaled[2, 3] == 0.0));
    CHECK(std::isnan(scaled[3, 4]));

    // Another range, a NaN row and a mismatched transform
    RobustScaler deciles(10.0, 90.0);
    MatrixXd nan = MatrixXd::Constant(1, 3, std::numeric_limits<double>::quiet_NaN());
    const MatrixXd first = data.topRows(1);
    deciles.fit(MatrixView<const double>(first.data(), first.rows(), first.cols()));
    CHECK(std::abs(deciles.scale()[0] - 6.4) < 1e-12);
    const MatrixXd three = data.topRows(3);
    const auto unchanged = deciles.transform(MatrixView<const double>(three.data(), three.rows(), three.cols()));
    CHECK(Eigen::Map<const MatrixXd>(unchanged.data_handle(), unchanged.extent(0), unchanged.extent(1)) == three); // fitted on one row: unchanged
    deciles.fit(MatrixView<const double>(nan.data(), nan.rows(), nan.cols()));
    CHECK(std::isnan(deciles.center()[0]) && std::isnan(deciles.scale()[0]));
    double values[]{4.0, 1.0, 3.0, 2.0};
    CHECK(RobustScaler::percentile(values, 50.0) == 2.5);
}

void test_notch_frequencies()
{
    CHECK(UniversalBrainPreprocessor::notchFrequencies(sample_sfreq, {50.0, 60.0}) ==
          (std::vector<double>{50.0, 100.0, 150.0, 200.0, 250.0, 60.0, 120.0, 180.0, 240.0}));
    CHECK(UniversalBrainPreprocessor::notchFrequencies(1000.0, {50.0}) == (std::vector<double>{50.0, 100.0, 150.0, 200.0, 250.0, 300.0}));
    CHECK(UniversalBrainPreprocessor::notchFrequencies(200.0, {50.0, 60.0}) == (std::vector<double>{50.0, 60.0}));
    CHECK(UniversalBrainPreprocessor::notchFrequencies(100.0, {50.0, 60.0, -1.0}).empty());
}

void test_eeg()
{
    // Three electrodes, one without a position, and a stimulus channel; 120 s at the sample data's rate
    const std::vector<ChannelInfo> chs{channel("EEG 001", FIFFV_EEG_CH, FIFF_UNIT_V, Vector3f(0.0f, 0.0f, 0.09f), FIFFV_COORD_HEAD),
                                       channel("EEG 002", FIFFV_EEG_CH, FIFF_UNIT_V, Vector3f(0.07f, 0.0f, 0.0f), FIFFV_COORD_HEAD),
                                       channel("STI 014", FIFFV_STIM_CH, FIFF_UNIT_NONE, Vector3f::Zero(), FIFFV_COORD_UNKNOWN),
                                       channel("EEG 003", FIFFV_EEG_CH, FIFF_UNIT_V, Vector3f::Zero(), FIFFV_COORD_HEAD)};
    const Info info = info_of(chs, sample_sfreq);
    const auto n = static_cast<Index>(120.0 * sample_sfreq);
    MatrixXd data(4, n);
    // A 10.37 Hz rhythm on 50 Hz line noise and an offset, a spike on the third electrode
    for (Index c = 0; c < 4; ++c) {
        data.row(c) = sine(n, sample_sfreq, 10.37, 1e-5 * static_cast<double>(c + 1)) + sine(n, sample_sfreq, 50.0, 5e-6);
        data.row(c).array() += 1e-4;
    }
    data(3, static_cast<Index>(20.0 * sample_sfreq)) = 1e-2;

    const UniversalBrainPreprocessor preprocessor(UniversalBrainDevice::Eeg);
    CHECK(preprocessor.device() == UniversalBrainDevice::Eeg && preprocessor.settings().sfreq == 200.0);
    CHECK(preprocessor.picks(info) == (std::vector<int>{0, 1, 3}));
    auto recording = preprocessor.prepare(info, data);
    CHECK(recording.has_value());
    if (!recording) {
        return;
    }
    CHECK(recording->channelNames == (std::vector<std::string>{"EEG 001", "EEG 002", "EEG 003"}));
    CHECK(recording->data.cols() == Resample::resampledLength(n, 200.0, sample_sfreq));
    // The offset and the line noise are gone; the rhythm, robust-scaled by its interquartile range, keeps its phase
    for (Index c = 0; c < 2; ++c) {
        check_scaled_sine(*recording, c, n, sample_sfreq, 10.37, 1e-5 * static_cast<double>(c + 1));
    }

    // Channel features: fsaverage's head -> MNI305 transform, -0.1 without a position
    const Transform toMni = UniversalBrainPreprocessor::fsaverageHeadToMni305();
    CHECK(toMni.from == FIFFV_COORD_HEAD && toMni.to == FIFFV_MNE_COORD_MNI_TAL);
    const Eigen::MatrixX3f mni = toMni.apply_trans(Eigen::RowVector3f(0.0f, 0.0f, 0.09f));
    CHECK((recording->channelFeatures.row(0) - mni.row(0)).cwiseAbs().maxCoeff() < 1e-7f);
    CHECK((recording->channelFeatures.row(2).array() == UniversalBrainPreprocessor::unknownPosition).all());
    CHECK(recording->positions.frame() == FIFFV_MNE_COORD_MNI_TAL && std::isnan(recording->positions.rr()(2, 0)));

    // Windows: (windows, channels, samples), clipped; the channel features repeated
    auto x = recording->windows({0.0, 15.0}, 8.0);
    CHECK(x.has_value() && x->shape() == (std::vector<int64_t>{2, 3, 1600}));
    if (x) {
        float peak = 0.0f;
        for (Index i = 0; i < x->size(); ++i) {
            peak = std::max(peak, std::abs(x->data()[i]));
        }
        CHECK(peak == 20.0f); // the spike at 20 s, clipped
    }
    const InferenceTensor positions = recording->channelPositions(2);
    CHECK(positions.shape() == (std::vector<int64_t>{2, 3, 3}) && positions.data()[9] == recording->channelFeatures(0, 0));
    CHECK(!recording->windows({0.0}, 7.3).has_value());   // no whole number of tokens
    CHECK(!recording->windows({115.0}, 8.0).has_value()); // past the end
    CHECK(!recording->windows({-1.0}, 1.0).has_value());

    // Refused: too short for the high-pass, mismatched data, no electrode, another frame
    CHECK(!preprocessor.prepare(info, data.leftCols(static_cast<Index>(10.0 * sample_sfreq))).has_value());
    CHECK(!preprocessor.prepare(info, data.topRows(3)).has_value());
    CHECK(!preprocessor.prepare(info_of({chs[2]}, sample_sfreq), data.topRows(1)).has_value());
    CHECK(!preprocessor.processSignals(MatrixXd(0, 0), sample_sfreq).has_value());
    std::vector<ChannelInfo> device = chs;
    device[0].coord_frame = FIFFV_COORD_DEVICE;
    CHECK(!preprocessor.prepare(info_of(device, sample_sfreq), data).has_value());
    PositionSet unused;
    CHECK(!preprocessor.channelFeatures(info, toMni.inverted(), unused).has_value());

    // No position at all: the unknown recording, every feature 0
    std::vector<ChannelInfo> unplaced = chs;
    unplaced[0].chpos.r0.setZero();
    unplaced[1].chpos.r0.setZero();
    auto unknown = preprocessor.channelFeatures(info_of(unplaced, sample_sfreq), toMni, unused);
    CHECK(unknown.has_value() && unknown->isZero(0.0f));
}

void test_meg()
{
    // A magnetometer, a gradiometer, a sensor without a position and a reference magnetometer (not picked)
    std::vector<ChannelInfo> chs{channel("MEG 0111", FIFFV_MEG_CH, FIFF_UNIT_T, Vector3f(0.0f, 0.0f, 0.12f), FIFFV_COORD_DEVICE),
                                 channel("MEG 0112", FIFFV_MEG_CH, FIFF_UNIT_T_M, Vector3f(0.05f, 0.0f, 0.1f), FIFFV_COORD_DEVICE),
                                 channel("MEG 0113", FIFFV_MEG_CH, FIFF_UNIT_T_M, Vector3f::Zero(), FIFFV_COORD_DEVICE),
                                 channel("REF 001", FIFFV_REF_MEG_CH, FIFF_UNIT_T, Vector3f(0.0f, 0.0f, 0.3f), FIFFV_COORD_DEVICE)};
    Info info = info_of(chs, 1000.0);
    const Eigen::Matrix3f rotation = Eigen::AngleAxisf(static_cast<float>(std::numbers::pi / 2.0), Vector3f::UnitZ()).toRotationMatrix();
    info.dev_head_t = Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, rotation, Vector3f(0.0f, 0.0f, -0.04f));

    const UniversalBrainPreprocessor preprocessor(UniversalBrainDevice::Meg);
    CHECK(preprocessor.picks(info) == (std::vector<int>{0, 1, 2}));
    const Transform toMni = UniversalBrainPreprocessor::fsaverageHeadToMni305();
    PositionSet positions;
    auto features = preprocessor.channelFeatures(info, toMni, positions);
    CHECK(features.has_value() && features->cols() == 8);
    if (features) {
        // Position through device -> head -> MNI305; the coil normal (magnetometer) or gradient direction
        // (gradiometer) turned by both rotations; one-hot magnetometer, gradiometer
        const Eigen::Matrix3f turn = toMni.trans.topLeftCorner<3, 3>() * rotation;
        const Vector3f magnetometer = toMni.trans.topLeftCorner<3, 3>() * (rotation * Vector3f(0.0f, 0.0f, 0.12f) + Vector3f(0.0f, 0.0f, -0.04f)) +
            toMni.trans.topRightCorner<3, 1>();
        CHECK((features->block<1, 3>(0, 0).transpose() - magnetometer).cwiseAbs().maxCoeff() < 1e-7f);
        CHECK((features->block<1, 3>(0, 3).transpose() - turn * Vector3f::UnitZ()).cwiseAbs().maxCoeff() < 1e-7f);
        CHECK((features->block<1, 3>(1, 3).transpose() - turn * Vector3f::UnitX()).cwiseAbs().maxCoeff() < 1e-7f);
        CHECK((*features)(0, 6) == 1.0f && (*features)(0, 7) == 0.0f && (*features)(1, 6) == 0.0f && (*features)(1, 7) == 1.0f);
        CHECK((features->row(2).array() == UniversalBrainPreprocessor::unknownPosition).all());
    }

    // The whole chain on data: 120 s at 1000 Hz down to 200 Hz
    const auto n = static_cast<Index>(120000);
    MatrixXd data(4, n);
    for (Index c = 0; c < 4; ++c) {
        data.row(c) = sine(n, 1000.0, 10.37, 1e-12) + sine(n, 1000.0, 60.0, 1e-12);
    }
    auto recording = preprocessor.prepare(info, data);
    CHECK(recording.has_value() && recording->data.rows() == 3 && recording->data.cols() == 24000);
    if (recording) {
        check_scaled_sine(*recording, 0, n, 1000.0, 10.37, 1e-12);
        CHECK(recording->channelPositions(1).shape() == (std::vector<int64_t>{1, 3, 8}));
    }

    // Without a device to head transform the sensors have no position: zeros and their type
    Info frameless = info;
    frameless.dev_head_t = Transform();
    auto unknown = preprocessor.channelFeatures(frameless, toMni, positions);
    CHECK(unknown.has_value());
    if (unknown) {
        CHECK(unknown->leftCols(6).isZero(0.0f) && (*unknown)(0, 6) == 1.0f && (*unknown)(2, 7) == 1.0f);
    }
    // Refused: a transform between other frames, a sensor given in head coordinates
    Info turned = info;
    turned.dev_head_t = info.dev_head_t.inverted();
    CHECK(!preprocessor.channelFeatures(turned, toMni, positions).has_value());
    Info inHead = info;
    inHead.chs[0].coord_frame = FIFFV_COORD_HEAD;
    CHECK(!preprocessor.channelFeatures(inHead, toMni, positions).has_value());
}

void test_low_rates()
{
    // At 150 Hz the 75 Hz low-pass sits at Nyquist and is dropped; the recording is upsampled to 200 Hz
    const UniversalBrainPreprocessor preprocessor(UniversalBrainDevice::Eeg);
    const auto n = static_cast<Index>(120 * 150);
    auto upsampled = preprocessor.processSignals(sine(n, 150.0, 5.37, 1e-5), 150.0);
    CHECK(upsampled.has_value() && upsampled->data.cols() == 24000);
    if (upsampled) {
        check_scaled_sine(*upsampled, 0, n, 150.0, 5.37, 1e-5);
    }
    // At 200 Hz nothing is resampled; without band-pass and notches only the scaling remains
    UniversalBrainSettings settings;
    settings.highpass = 0.0;
    settings.lowpass = 0.0;
    settings.lineFrequencies.clear();
    const UniversalBrainPreprocessor scalingOnly(UniversalBrainDevice::Eeg, settings);
    const MatrixXd x = sine(400, 200.0, 5.0, 2.0);
    auto scaled = scalingOnly.processSignals(x, 200.0);
    CHECK(scaled.has_value() && scaled->data.cols() == 400);
    if (scaled) {
        RobustScaler scaler;
        const auto want = scaler.fitTransform(MatrixView<const double>(x.data(), x.rows(), x.cols()));
        const Eigen::Map<const MatrixXd> expected(want.data_handle(), want.extent(0), want.extent(1));
        CHECK((scaled->data.cast<double>() - expected).cwiseAbs().maxCoeff() < 1e-6);
    }
}

void test_head_to_mni_transform()
{
    // A chain of known links composes to one transform equal to applying them in turn
    TransformSet chain;
    CHECK(chain.headToMniTransform().empty());
    chain.head_surf_RAS_t = Transform(FIFFV_COORD_HEAD, FIFFV_COORD_MRI, Eigen::Matrix3f::Identity(), Vector3f(0.0f, 0.01f, 0.02f));
    chain.surf_RAS_RAS_t = Transform(FIFFV_COORD_MRI, FIFFV_MNE_COORD_RAS, Eigen::Matrix3f::Identity(), Vector3f(-0.005f, 0.0f, 0.0f));
    chain.RAS_MNI_tal_t = Transform(FIFFV_MNE_COORD_RAS, FIFFV_MNE_COORD_MNI_TAL, 1.1f * Eigen::Matrix3f::Identity(), Vector3f(0.0f, -0.02f, 0.0f));
    const Transform composed = chain.headToMniTransform();
    CHECK(composed.from == FIFFV_COORD_HEAD && composed.to == FIFFV_MNE_COORD_MNI_TAL);
    Eigen::MatrixX3f rr(2, 3);
    rr << 0.01f, 0.02f, 0.03f, -0.05f, 0.0f, 0.08f;
    CHECK((composed.apply_trans(rr) - chain.headToMni(rr)).cwiseAbs().maxCoeff() < 1e-7f);
    chain.surf_RAS_RAS_t = chain.surf_RAS_RAS_t.inverted(); // a link the wrong way round
    CHECK(chain.headToMniTransform().empty());
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    test_resample_fft();
    test_robust_scaler();
    test_notch_frequencies();
    test_eeg();
    test_meg();
    test_low_rates();
    test_head_to_mni_transform();
    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All checks passed\n");
    return 0;
}
