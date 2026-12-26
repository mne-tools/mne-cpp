//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_universal_brain_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    UniversalBrainPreprocessor on the MNE sample data against the reference processor of the Universal Brain
 *           Model: every stage, the model inputs of EEG and MEG, and the channel positions in MNI305.
 *
 * The expected values were generated with MNE-Python and universal_brain (universal_brain.load_processor, NeuralSet
 * 0.5, MNE-Python 1.13; data/make_ubm_preprocessing_oracle.py) from sample_audvis_raw.fif. The tolerances and why:
 *
 * - notch, band-pass, resampling (float64): 1e-9 of the largest value of the excerpt. Both sides compute in double
 *   with FFTs of different libraries (pocketfft, kissfft) and the oracle keeps 12 digits.
 * - robust scaling statistics (median, interquartile range): 1e-9 relative.
 * - model input x (float32, robust-scaled, clipped to +/- 20): 2e-6 absolute, one float32 step at 20 (the float64
 *   results before the cast differ by about 1e-12); the window sums 3.1e-3 absolute (1600 such steps). The filter
 *   edges (the first and last window) are reproduced as well, since both sides pad the same way (odd reflection).
 * - channel positions and directions in MNI305: 1e-6 m (float32 positions; 0.001 mm), against mne.head_to_mni for
 *   the subject's own chain 0.1 mm (D45).
 *
 * Placement: the electrodes lie on the fsaverage scalp (within 15 mm) and the MEG sensors outside it.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/core/transform_set.h>
#include <mne/dsp/filter/fir_filter.h>
#include <mne/dsp/filter/resample.h>
#include <mne/dsp/universal_brain_preprocessor.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/io/raw_reader.h>
#include <mne/ml/inference_tensor.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;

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

constexpr double stage_tolerance = 1e-9;
constexpr double statistics_tolerance = 1e-9;
constexpr double input_tolerance = 2e-6;
constexpr double window_sum_tolerance = 3.1e-3;
constexpr double position_tolerance = 1e-6;
constexpr double subject_mni_tolerance = 1e-4;

std::filesystem::path data(const std::string& relative)
{
    return resource_path("data") / path_from_utf8(relative);
}

JSONDocument read_json(const std::filesystem::path& path)
{
    std::ifstream in(path);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return JSONDocument::from_json(text);
}

MatrixXd matrix_of(const JSONValue& rows)
{
    const JSONArray array = rows.to_array(JSONArray());
    if (array.size() == 0) {
        return {};
    }
    MatrixXd matrix(static_cast<Index>(array.size()), static_cast<Index>(array.at(0).to_array(JSONArray()).size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        const JSONArray row = array.at(i).to_array(JSONArray());
        for (std::size_t j = 0; j < row.size() && static_cast<Index>(j) < matrix.cols(); ++j) {
            matrix(static_cast<Index>(i), static_cast<Index>(j)) = row.at(j).to_double();
        }
    }
    return matrix;
}

Eigen::VectorXd vector_of(const JSONValue& values)
{
    const JSONArray array = values.to_array(JSONArray());
    Eigen::VectorXd vector(static_cast<Index>(array.size()));
    for (std::size_t i = 0; i < array.size(); ++i) {
        vector(static_cast<Index>(i)) = array.at(i).to_double();
    }
    return vector;
}

std::vector<std::string> strings_of(const JSONValue& values)
{
    std::vector<std::string> strings;
    for (const JSONValue& value : values.to_array(JSONArray())) {
        strings.emplace_back(value.to_string());
    }
    return strings;
}

/** @return The largest absolute difference relative to the largest absolute value of @p want. */
double relative_difference(const MatrixXd& got, const MatrixXd& want)
{
    if (got.rows() != want.rows() || got.cols() != want.cols()) {
        return 1e300;
    }
    return (got - want).cwiseAbs().maxCoeff() / std::max(want.cwiseAbs().maxCoeff(), 1e-300);
}

double absolute_difference(const MatrixXd& got, const MatrixXd& want)
{
    if (got.rows() != want.rows() || got.cols() != want.cols()) {
        return 1e300;
    }
    return (got - want).cwiseAbs().maxCoeff();
}

/** The stages of one device in the order of the preprocessor, on the rows of the stage channels. */
struct Stages
{
    MatrixXd notch;
    MatrixXd bandpass;
    MatrixXd resampled;
};

Stages run_stages(const MatrixXd& rows, double sfreq, const std::vector<double>& notch)
{
    Stages stages;
    stages.notch = FIRFilter::notchData(rows, sfreq, notch);
    stages.bandpass = FIRFilter::filterKernel(stages.notch, FIRFilter::designMne(sfreq, 0.1, 75.0));
    stages.resampled = Resample::resampleFft(stages.bandpass, 200.0, sfreq);
    return stages;
}

/** Signed distance of each position to the nearest vertex of the scalp along its outward normal, in m. */
Eigen::VectorXd scalp_distance(const Eigen::MatrixX3f& positions, const BEMSurface& scalp)
{
    Eigen::VectorXd distance(positions.rows());
    for (Index p = 0; p < positions.rows(); ++p) {
        Index nearest = 0;
        (scalp.rr.rowwise() - positions.row(p)).rowwise().squaredNorm().minCoeff(&nearest);
        distance(p) = static_cast<double>((positions.row(p) - scalp.rr.row(nearest)).dot(scalp.nn.row(nearest)));
    }
    return distance;
}

void compare_device(const char* device,
                    UniversalBrainDevice which,
                    const JSONDocument& oracle,
                    const Raw& raw,
                    const MatrixXd& all,
                    const Transform& subjectHeadToMni305,
                    const BEMSurface& scalp)
{
    const JSONValue& want = oracle[device];
    const UniversalBrainPreprocessor preprocessor(which);
    const double sfreq = static_cast<double>(raw.info.sfreq);

    // The channels: the device's, bad channels kept
    const std::vector<int> picks = preprocessor.picks(raw.info);
    std::vector<std::string> names;
    for (const int p : picks) {
        names.push_back(raw.info.chs[static_cast<std::size_t>(p)].ch_name);
    }
    CHECK(names == strings_of(want["ch_names"]));

    // Each stage on the three stage channels, over the whole recording
    const std::vector<std::string> stageChannels = strings_of(want["stage_channels"]);
    MatrixXd stageRows(static_cast<Index>(stageChannels.size()), all.cols());
    for (std::size_t s = 0; s < stageChannels.size(); ++s) {
        const auto it = std::ranges::find(raw.info.ch_names, stageChannels[s]);
        CHECK(it != raw.info.ch_names.end());
        stageRows.row(static_cast<Index>(s)) = all.row(std::distance(raw.info.ch_names.begin(), it));
    }
    std::vector<double> notch;
    for (const JSONValue& f : oracle["notch_freqs"].to_array(JSONArray())) {
        notch.push_back(f.to_double());
    }
    const Stages stages = run_stages(stageRows, sfreq, notch);
    CHECK(stages.resampled.cols() == want["n_resampled"].to_int());

    // The whole recording
    auto recording = preprocessor.prepare(raw.info, all);
    CHECK(recording.has_value());
    if (!recording) {
        std::fprintf(stderr, "%s: %s\n", device, recording.error().what());
        return;
    }
    CHECK(recording->channelNames == names);
    CHECK(recording->data.cols() == want["n_resampled"].to_int());
    const double centerError = relative_difference(recording->center, vector_of(want["center"]));
    const double scaleError = relative_difference(recording->scale, vector_of(want["scale"]));
    CHECK(centerError < statistics_tolerance);
    CHECK(scaleError < statistics_tolerance);

    std::vector<double> starts;
    for (const JSONValue& window : want["windows"].to_array(JSONArray())) {
        starts.push_back(window["start"].to_double());
    }
    auto x = recording->windows(starts);
    CHECK(x.has_value());
    if (!x) {
        return;
    }
    const std::vector<int64_t> shape = x->shape();
    CHECK(shape.size() == 3);
    const JSONArray wantShape = want["x_shape"].to_array(JSONArray());
    for (std::size_t d = 0; d < shape.size() && d < wantShape.size(); ++d) {
        CHECK(shape[d] == wantShape.at(d).to_integer());
    }
    const Index nChannels = shape[1];
    const Index nSamples = shape[2];

    double notchError = 0.0;
    double bandpassError = 0.0;
    double resampledError = 0.0;
    double inputError = 0.0;
    double sumError = 0.0;
    double extremeError = 0.0;
    for (std::size_t w = 0; w < starts.size(); ++w) {
        const JSONValue& window = want["windows"][w];
        const auto native = static_cast<Index>(window["native_first"].to_integer());
        const auto resampled = static_cast<Index>(std::nearbyint(starts[w] * 200.0));
        const MatrixXd wantNotch = matrix_of(window["notch"]);
        const MatrixXd wantBandpass = matrix_of(window["bandpass"]);
        const MatrixXd wantResampled = matrix_of(window["resampled"]);
        notchError = std::max(notchError, relative_difference(stages.notch.middleCols(native, wantNotch.cols()), wantNotch));
        bandpassError = std::max(bandpassError, relative_difference(stages.bandpass.middleCols(native, wantBandpass.cols()), wantBandpass));
        resampledError = std::max(resampledError, relative_difference(stages.resampled.middleCols(resampled, wantResampled.cols()), wantResampled));

        // The window tensor, (window, channel, sample) row-major
        const float* values = x->data() + static_cast<Index>(w) * nChannels * nSamples;
        const MatrixXd wantX = matrix_of(window["x"]);
        for (std::size_t s = 0; s < stageChannels.size(); ++s) {
            const auto c = static_cast<Index>(std::distance(names.begin(), std::ranges::find(names, stageChannels[s])));
            for (Index t = 0; t < wantX.cols(); ++t) {
                inputError = std::max(inputError, std::abs(static_cast<double>(values[c * nSamples + t]) - wantX(static_cast<Index>(s), t)));
            }
        }
        const Eigen::VectorXd wantSum = vector_of(window["x_sum"]);
        const Eigen::VectorXd wantSquares = vector_of(window["x_sum_squares"]);
        const Eigen::VectorXd wantMin = vector_of(window["x_min"]);
        const Eigen::VectorXd wantMax = vector_of(window["x_max"]);
        for (Index c = 0; c < nChannels; ++c) {
            const Eigen::Map<const Eigen::VectorXf> row(values + c * nSamples, nSamples);
            const Eigen::VectorXd rowD = row.cast<double>();
            sumError = std::max({sumError, std::abs(rowD.sum() - wantSum(c)), std::abs(rowD.squaredNorm() - wantSquares(c)) / std::max(1.0, wantSquares(c) / static_cast<double>(nSamples))});
            extremeError = std::max({extremeError, std::abs(rowD.minCoeff() - wantMin(c)), std::abs(rowD.maxCoeff() - wantMax(c))});
        }
    }
    CHECK(notchError < stage_tolerance);
    CHECK(bandpassError < stage_tolerance);
    CHECK(resampledError < stage_tolerance);
    CHECK(inputError < input_tolerance);
    CHECK(extremeError < input_tolerance);
    CHECK(sumError < window_sum_tolerance);

    // The channel description in MNI305, as the model reads it
    const MatrixXd wantFeatures = matrix_of(want["features"]);
    const MatrixXd features = recording->channelFeatures.cast<double>();
    const double featureError = absolute_difference(features, wantFeatures);
    CHECK(featureError < position_tolerance);
    const InferenceTensor positions = recording->channelPositions(static_cast<Index>(starts.size()));
    CHECK(positions.shape() == (std::vector<int64_t>{static_cast<int64_t>(starts.size()), nChannels, features.cols()}));
    CHECK(recording->positions.frame() == FIFFV_MNE_COORD_MNI_TAL);

    // The subject's own chain head -> MRI -> MNI305 (talairach.xfm) against mne.head_to_mni
    PositionSet subject;
    auto subjectFeatures = preprocessor.channelFeatures(raw.info, subjectHeadToMni305, subject);
    CHECK(subjectFeatures.has_value());
    const MatrixXd wantSubject = matrix_of(want["subject_mni"]);
    const double subjectError = absolute_difference(subject.rr().cast<double>(), wantSubject);
    CHECK(subjectError < subject_mni_tolerance);
    const double chainDistance = (recording->positions.rr() - subject.rr()).rowwise().norm().cast<double>().mean();

    // Placement on the fsaverage scalp (MNI305): electrodes on it, MEG sensors outside it
    const Eigen::VectorXd onScalp = scalp_distance(recording->positions.rr(), scalp);
    if (which == UniversalBrainDevice::Eeg) {
        CHECK(onScalp.cwiseAbs().maxCoeff() < 0.015);
        Index top = 0;
        recording->positions.rr().col(2).maxCoeff(&top);
        const Eigen::RowVector3f vertex = recording->positions.rr().row(top);
        CHECK(std::abs(vertex.x()) < 0.03f && vertex.y() > -0.06f && vertex.y() < 0.02f && vertex.z() > 0.08f && vertex.z() < 0.12f);
    } else {
        CHECK(onScalp.minCoeff() > 0.01 && onScalp.maxCoeff() < 0.06);
    }

    std::printf("%s: %ld channels, %ld samples at 200 Hz; max relative difference notch %.2e, band-pass %.2e, resampled %.2e, "
                "center %.2e, scale %.2e; model input max abs %.2e (min/max %.2e, sums %.2e); positions %.2e mm; subject chain "
                "vs mne.head_to_mni %.2e mm; UBM vs subject chain %.1f mm on average; scalp distance %.1f to %.1f mm\n",
                device,
                static_cast<long>(nChannels),
                static_cast<long>(recording->data.cols()),
                notchError,
                bandpassError,
                resampledError,
                centerError,
                scaleError,
                inputError,
                extremeError,
                sumError,
                featureError * 1e3,
                subjectError * 1e3,
                chainDistance * 1e3,
                onScalp.minCoeff() * 1e3,
                onScalp.maxCoeff() * 1e3);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const JSONDocument oracle = read_json(std::filesystem::path(DATA_DIR) / "ubm_preprocessing_oracle.json");
    CHECK(oracle.is_object());

    // The embedded head -> MNI305 transform is MNE-Python's fsaverage-trans.fif
    const Transform fsaverage = UniversalBrainPreprocessor::fsaverageHeadToMni305();
    const MatrixXd wantTrans = matrix_of(oracle["fsaverage_head_to_mni305"]);
    CHECK(absolute_difference(fsaverage.trans.cast<double>(), wantTrans) == 0.0);
    auto fromFile = read_trans(resource_path("general/hpiAlignment/fsaverage-trans.fif"));
    CHECK(fromFile.has_value() && fromFile->trans == fsaverage.trans && fromFile->from == FIFFV_COORD_HEAD);

    // The notched frequencies
    const double sfreq = oracle["sfreq"].to_double();
    std::vector<double> wantNotch;
    for (const JSONValue& f : oracle["notch_freqs"].to_array(JSONArray())) {
        wantNotch.push_back(f.to_double());
    }
    CHECK(UniversalBrainPreprocessor::notchFrequencies(sfreq, {50.0, 60.0}) == wantNotch);

    auto raw = read_raw(data("MNE-sample-data/MEG/sample/sample_audvis_raw.fif"));
    CHECK(raw.has_value());
    if (!raw) {
        return 1;
    }
    MatrixXd all;
    MatrixXd times;
    CHECK(raw->read_raw_segment(all, times));
    CHECK(all.cols() == oracle["n_times"].to_integer());
    CHECK(static_cast<double>(raw->info.sfreq) == sfreq);

    // head -> MRI (coregistration), surface RAS -> RAS (COR.fif) and RAS -> MNI305 (talairach.xfm)
    TransformSet chain;
    CHECK(read_trans_chain(data("mne-cpp-test-data/subjects/sample/mri/brain-neuromag/sets/COR.fif"), chain) == 2);
    CHECK(read_trans_chain(data("MNE-sample-data/MEG/sample/sample_audvis_raw-trans.fif"), chain) == 1);
    CHECK(chain.addTalairach(read_mni_transform(data("MNE-sample-data/subjects/sample/mri/transforms/talairach.xfm"))));
    const Transform subjectHeadToMni305 = chain.headToMniTransform();
    CHECK(!subjectHeadToMni305.empty());

    // fsaverage's scalp; its surface RAS is MNI305
    auto head = BEMSurfaceSet::read(resource_path("general/hpiAlignment/fsaverage-head.fif"));
    CHECK(head.has_value() && !head->empty());
    if (!head || head->empty()) {
        return 1;
    }
    CHECK((*head)[0].coord_frame == FIFFV_COORD_MRI);

    compare_device("eeg", UniversalBrainDevice::Eeg, oracle, *raw, all, subjectHeadToMni305, (*head)[0]);
    compare_device("meg", UniversalBrainDevice::Meg, oracle, *raw, all, subjectHeadToMni305, (*head)[0]);

    // MNE-Python 1.13.2: filter and resample the two crops separately, RobustScaler.fit on the first only.
    const UniversalBrainPreprocessor eeg(UniversalBrainDevice::Eeg);
    auto train = eeg.prepareSegment(*raw, 25800, 90000);
    CHECK(train.has_value());
    if (!train) {
        return 1;
    }
    CHECK(train->channelNames.front() == "EEG 001");
    CHECK(std::abs(train->center(0) + 2.48729868041897e-6) < 1e-14);
    CHECK(std::abs(train->scale(0) - 1.74493386996174e-5) < 1e-14);
    const auto held = eeg.prepareSegment(*raw, 108000, 150000, &*train);
    CHECK(held && held->center == train->center && held->scale == train->scale);
    CHECK(!eeg.prepareSegment(*raw, raw->first_samp - 1, 90000));
    CHECK(!eeg.prepareSegment(*raw, 108000, raw->last_samp + 2));
    std::swap(train->channelNames[0], train->channelNames[1]);
    CHECK(!eeg.prepareSegment(*raw, 108000, 150000, &*train));

    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All checks passed\n");
    return 0;
}
