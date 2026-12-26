//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     universal_brain_preprocessor.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of UniversalBrainPreprocessor.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "universal_brain_preprocessor.h"

#include "filter/fir_filter.h"
#include "filter/resample.h"

#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/math/matrix.h>
#include <mne/ml/inference_tensor.h>
#include <mne/ml/robust_scaler.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <numeric>
#include <string_view>
#include <tuple>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Channels filtered and resampled at a time: the FIR spectra are computed once per block. */
constexpr Index channel_block = 32;

/** Features of an EEG electrode (position) and of an MEG sensor (position, direction, magnetometer, gradiometer). */
constexpr Index eeg_features = 3;
constexpr Index meg_features = 8;

bool is_meg_sensor(const ChannelInfo& ch)
{
    return ch.kind == FIFFV_MEG_CH && (ch.unit == FIFF_UNIT_T || ch.unit == FIFF_UNIT_T_M);
}

std::string_view device_name(UniversalBrainDevice device)
{
    return device == UniversalBrainDevice::Eeg ? "EEG" : "MEG";
}

/**
 * neuralset MneRaw._preprocess_raw on the rows @p rows of @p data: notch filters, band-pass, resampling, robust
 * scaling.
 */
Expected<UniversalBrainRecording> process_rows(const UniversalBrainSettings& settings,
                                               UniversalBrainDevice device,
                                               const MatrixXd& data,
                                               const std::vector<Index>& rows,
                                               double sfreq,
                                               const UniversalBrainRecording* calibration = nullptr)
{
    if (rows.empty() || data.cols() == 0 || !(sfreq > 0.0)) {
        return fail(ErrorCode::InvalidArgument, "no {} data to prepare ({} x {} at {} Hz)", device_name(device), rows.size(), data.cols(), sfreq);
    }
    const Index nTimes = data.cols();
    const double nyquist = sfreq / 2.0;

    // neuralset MneRaw._band_filter: a cutoff at or above Nyquist is dropped, a FIR longer than the recording refused
    double lFreq = settings.highpass;
    double hFreq = settings.lowpass;
    if (hFreq >= nyquist) {
        hFreq = 0.0;
    }
    if (lFreq >= nyquist) {
        lFreq = 0.0;
    }
    for (const auto& [name, low, high] : {std::tuple{"high-pass", lFreq, 0.0}, std::tuple{"low-pass", 0.0, hFreq}}) {
        if (low <= 0.0 && high <= 0.0) {
            continue;
        }
        const Index nFir = FIRFilter::designMne(sfreq, low, high).size();
        if (nFir > nTimes) {
            return fail(ErrorCode::InvalidArgument,
                        "the {} of the Universal Brain Model needs a FIR of {:.1f} s, longer than the recording of {:.1f} s",
                        name,
                        static_cast<double>(nFir) / sfreq,
                        static_cast<double>(nTimes) / sfreq);
        }
    }
    const std::vector<double> notch = UniversalBrainPreprocessor::notchFrequencies(sfreq, settings.lineFrequencies);
    RowVectorXd bandPass;
    if (lFreq > 0.0 || hFreq > 0.0) {
        bandPass = FIRFilter::designMne(sfreq, lFreq, hFreq);
    }
    const bool resample = sfreq != settings.sfreq;
    const Index nOut = resample ? Resample::resampledLength(nTimes, settings.sfreq, sfreq) : nTimes;

    const auto nRows = static_cast<Index>(rows.size());
    MatrixXd resampled(nRows, nOut);
    for (Index first = 0; first < nRows; first += channel_block) {
        const Index n = std::min(channel_block, nRows - first);
        MatrixXd block(n, nTimes);
        for (Index i = 0; i < n; ++i) {
            block.row(i) = data.row(rows[static_cast<std::size_t>(first + i)]);
        }
        if (!notch.empty()) {
            block = FIRFilter::notchData(block, sfreq, notch);
        }
        if (bandPass.size() > 0) {
            block = FIRFilter::filterKernel(block, bandPass);
        }
        if (resample) {
            block = Resample::resampleFft(block, settings.sfreq, sfreq);
        }
        resampled.middleRows(first, n) = block;
    }

    UniversalBrainRecording recording;
    recording.device = device;
    recording.sfreq = settings.sfreq;
    recording.clamp = settings.clamp;
    if (calibration) {
        if (calibration->device != device || calibration->sfreq != settings.sfreq || calibration->center.size() != nRows ||
            calibration->scale.size() != nRows || !calibration->center.allFinite() || !calibration->scale.allFinite() ||
            (calibration->scale.array() <= 0.0).any()) {
            return fail(ErrorCode::InvalidArgument, "Invalid training calibration for {}", device_name(device));
        }
        recording.center = calibration->center;
        recording.scale = calibration->scale;
        resampled.colwise() -= recording.center;
        resampled.array().colwise() /= recording.scale.array();
        recording.data = resampled.cast<float>();
        return recording;
    }
    RobustScaler scaler;
    static_assert(!MatrixXd::IsRowMajor);
    const auto scaled = scaler.fitTransform(MatrixView<const double>(resampled.data(), nRows, nOut));
    recording.data = Map<const MatrixXd>(scaled.data_handle(), nRows, nOut).cast<float>();
    recording.center = Map<const VectorXd>(scaler.center().data(), nRows);
    recording.scale = Map<const VectorXd>(scaler.scale().data(), nRows);
    return recording;
}

} // namespace

//=============================================================================================================
// MEMBER METHODS
//=============================================================================================================

Expected<InferenceTensor> UniversalBrainRecording::windows(const std::vector<double>& starts, double duration) const
{
    // neuralset Frequency.to_ind: round(seconds * frequency), half to even
    const auto nSamples = static_cast<Index>(std::nearbyint(duration * sfreq));
    if (nSamples <= 0 || nSamples % tokenSamples != 0) {
        return fail(ErrorCode::InvalidArgument,
                    "a window of {} s ({} samples) is no multiple of the {}-sample token of the Universal Brain Model",
                    duration,
                    nSamples,
                    tokenSamples);
    }
    const Index nChannels = data.rows();
    std::vector<float> values(starts.size() * static_cast<std::size_t>(nChannels * nSamples));
    const auto limit = static_cast<float>(clamp);
    for (std::size_t w = 0; w < starts.size(); ++w) {
        const auto first = static_cast<Index>(std::nearbyint(starts[w] * sfreq));
        if (first < 0 || first + nSamples > data.cols()) {
            return fail(ErrorCode::InvalidArgument,
                        "the window from {} s to {} s lies outside the recording of {} s",
                        starts[w],
                        starts[w] + duration,
                        static_cast<double>(data.cols()) / sfreq);
        }
        float* out = values.data() + w * static_cast<std::size_t>(nChannels * nSamples);
        for (Index c = 0; c < nChannels; ++c) {
            for (Index t = 0; t < nSamples; ++t) {
                *out++ = std::clamp(data(c, first + t), -limit, limit);
            }
        }
    }
    return InferenceTensor(std::move(values), {static_cast<int64_t>(starts.size()), static_cast<int64_t>(nChannels), static_cast<int64_t>(nSamples)});
}

//=============================================================================================================

InferenceTensor UniversalBrainRecording::channelPositions(Index nWindows) const
{
    const Index nChannels = channelFeatures.rows();
    const Index nFeatures = channelFeatures.cols();
    std::vector<float> values(static_cast<std::size_t>(std::max<Index>(nWindows, 0) * nChannels * nFeatures));
    auto out = values.begin();
    for (Index w = 0; w < nWindows; ++w) {
        for (Index c = 0; c < nChannels; ++c) {
            for (Index f = 0; f < nFeatures; ++f) {
                *out++ = channelFeatures(c, f);
            }
        }
    }
    return InferenceTensor(std::move(values), {static_cast<int64_t>(nWindows), static_cast<int64_t>(nChannels), static_cast<int64_t>(nFeatures)});
}

//=============================================================================================================

UniversalBrainPreprocessor::UniversalBrainPreprocessor(UniversalBrainDevice device, UniversalBrainSettings settings)
: m_device(device)
, m_settings(std::move(settings))
{
}

//=============================================================================================================

std::vector<int> UniversalBrainPreprocessor::picks(const Info& info) const
{
    std::vector<int> rows;
    for (std::size_t i = 0; i < info.chs.size(); ++i) {
        const ChannelInfo& ch = info.chs[i];
        if (m_device == UniversalBrainDevice::Eeg ? ch.kind == FIFFV_EEG_CH : is_meg_sensor(ch)) {
            rows.push_back(static_cast<int>(i));
        }
    }
    return rows;
}

//=============================================================================================================

std::vector<double> UniversalBrainPreprocessor::notchFrequencies(double sfreq, const std::vector<double>& lineFrequencies)
{
    // neuralset MneRaw._notch_filter: np.arange(f, min(nyquist, 301), f), then MNE's stop band f + f / 400 + 0.5 Hz
    // must end below Nyquist
    const double nyquist = sfreq / 2.0;
    const double stop = std::min(nyquist, 301.0);
    std::vector<double> freqs;
    for (const double line : lineFrequencies) {
        if (line <= 0.0) {
            continue;
        }
        for (int k = 1; static_cast<double>(k) * line < stop; ++k) {
            const double f = static_cast<double>(k) * line;
            if (f * 1.0025 + 0.5 < nyquist) {
                freqs.push_back(f);
            }
        }
    }
    return freqs;
}

//=============================================================================================================

mne::Transform UniversalBrainPreprocessor::fsaverageHeadToMni305()
{
    // mne/data/fsaverage/fsaverage-trans.fif of MNE-Python (BSD-3-Clause), head -> MRI (surface RAS) of fsaverage,
    // whose surface RAS is MNI305; the float32 values of the file
    Matrix4f trans;
    trans << 0.99999380111694336f, -0.0035576112568378448f, -5.7016848131752340e-07f, 0.0018733639735728502f, //
        0.0035518724471330643f, 0.99838906526565552f, -0.056626535952091217f, -0.028795761987566948f,         //
        0.00020203967869747430f, 0.056625932455062866f, 0.99839538335800171f, -0.041294101625680923f,         //
        0.0f, 0.0f, 0.0f, 1.0f;
    return mne::Transform(FIFFV_COORD_HEAD, FIFFV_MNE_COORD_MNI_TAL, trans);
}

//=============================================================================================================

Expected<UniversalBrainRecording> UniversalBrainPreprocessor::processSignals(const MatrixXd& data, double sfreq) const
{
    std::vector<Index> rows(static_cast<std::size_t>(data.rows()));
    for (std::size_t i = 0; i < rows.size(); ++i) {
        rows[i] = static_cast<Index>(i);
    }
    return process_rows(m_settings, m_device, data, rows, sfreq);
}

//=============================================================================================================

Expected<MatrixXf> UniversalBrainPreprocessor::channelFeatures(const Info& info, const mne::Transform& headToMni305, PositionSet& positions) const
{
    if (headToMni305.from != FIFFV_COORD_HEAD || headToMni305.to != FIFFV_MNE_COORD_MNI_TAL) {
        return frame_mismatch("UniversalBrainPreprocessor: the transform to MNI305", headToMni305.from, FIFFV_COORD_HEAD);
    }
    const std::vector<int> rows = picks(info);
    const auto nChannels = static_cast<Index>(rows.size());
    const bool meg = m_device == UniversalBrainDevice::Meg;
    const int ownFrame = meg ? FIFFV_COORD_DEVICE : FIFFV_COORD_HEAD;
    const float nan = std::numeric_limits<float>::quiet_NaN();

    // Positions (and MEG directions) in the frame of the channels, known where the location is not all zero
    MatrixX3f rr = MatrixX3f::Zero(nChannels, 3);
    MatrixX3f directions = MatrixX3f::Zero(nChannels, 3);
    std::vector<bool> known(rows.size(), false);
    for (Index c = 0; c < nChannels; ++c) {
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(rows[static_cast<std::size_t>(c)])];
        known[static_cast<std::size_t>(c)] = !ch.chpos.r0.isZero(0.0f);
        if (!known[static_cast<std::size_t>(c)]) {
            continue;
        }
        if (auto frame = Position(ch.chpos.r0, ch.coord_frame).expect_frame(ownFrame, std::format("UniversalBrainPreprocessor: channel {}", ch.ch_name)); !frame) {
            return std::unexpected(frame.error());
        }
        rr.row(c) = ch.chpos.r0.transpose();
        directions.row(c) = (ch.unit == FIFF_UNIT_T_M ? ch.chpos.ex : ch.chpos.ez).transpose();
    }

    // MEG sensors move to the head frame with the device to head transform; without it they have no position
    bool frameless = false;
    PositionSet head(FIFFV_COORD_HEAD);
    MatrixX3f headDirections = directions;
    if (meg) {
        const mne::Transform& devHead = info.dev_head_t;
        if (devHead.empty()) {
            frameless = true;
        } else if (devHead.from != FIFFV_COORD_DEVICE || devHead.to != FIFFV_COORD_HEAD) {
            return frame_mismatch("UniversalBrainPreprocessor: the device to head transform", devHead.from, FIFFV_COORD_DEVICE);
        }
        if (!frameless) {
            auto moved = devHead.apply(PositionSet(rr, FIFFV_COORD_DEVICE));
            auto turned = devHead.apply(PositionSet(directions, FIFFV_COORD_DEVICE), false);
            if (!moved || !turned) {
                return std::unexpected(moved ? turned.error() : moved.error());
            }
            head = *moved;
            headDirections = turned->rr();
        }
    } else {
        head = PositionSet(rr, FIFFV_COORD_HEAD);
    }

    MatrixX3f mni = MatrixX3f::Constant(nChannels, 3, nan);
    MatrixX3f mniDirections = MatrixX3f::Zero(nChannels, 3);
    if (!frameless) {
        auto moved = headToMni305.apply(head);
        auto turned = headToMni305.apply(PositionSet(headDirections, FIFFV_COORD_HEAD), false);
        if (!moved || !turned) {
            return std::unexpected(moved ? turned.error() : moved.error());
        }
        for (Index c = 0; c < nChannels; ++c) {
            if (known[static_cast<std::size_t>(c)]) {
                mni.row(c) = moved->rr().row(c);
                mniDirections.row(c) = turned->rr().row(c);
            }
        }
    }
    positions = PositionSet(mni, FIFFV_MNE_COORD_MNI_TAL);

    // neuralset ChannelPositions._compute_positions: no position at all is the unknown recording (0), a missing
    // one is INVALID_VALUE
    const bool unknownRecording = !mni.array().isFinite().any();
    MatrixXf features = MatrixXf::Zero(nChannels, meg ? meg_features : eeg_features);
    for (Index c = 0; c < nChannels; ++c) {
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(rows[static_cast<std::size_t>(c)])];
        if (unknownRecording) {
            if (meg) {
                features(c, ch.unit == FIFF_UNIT_T_M ? 7 : 6) = 1.0f;
            }
            continue;
        }
        if (!known[static_cast<std::size_t>(c)]) {
            features.row(c).setConstant(unknownPosition);
            continue;
        }
        features.block<1, 3>(c, 0) = mni.row(c);
        if (meg) {
            features.block<1, 3>(c, 3) = mniDirections.row(c);
            features(c, ch.unit == FIFF_UNIT_T_M ? 7 : 6) = 1.0f;
        }
    }
    return features;
}

//=============================================================================================================

Expected<UniversalBrainRecording> UniversalBrainPreprocessor::prepareSegment(const Raw& raw, std::int64_t begin, std::int64_t end,
                                                                             const UniversalBrainRecording* calibration) const
{
    const double rate = raw.info.sfreq;
    if (begin < 0 || begin < raw.first_samp || end <= begin || end - 1 > raw.last_samp || !std::isfinite(rate) || rate <= 0.0) {
        return fail(ErrorCode::InvalidArgument, "Invalid UBM interval [{}, {}) for recording samples {} to {}", begin, end, raw.first_samp, raw.last_samp);
    }
    for (const auto& annotation : raw.annotations) {
        const auto label = to_lower(annotation.description);
        const double onset = std::nearbyint(annotation.onset * rate);
        if ((label.starts_with("bad") || label.starts_with("edge")) && onset < static_cast<double>(end) &&
            (onset >= static_cast<double>(begin) || std::nearbyint((annotation.onset + annotation.duration) * rate) > static_cast<double>(begin))) {
            return fail(ErrorCode::InvalidArgument, "UBM interval intersects annotation '{}'", annotation.description);
        }
    }
    const auto selected = picks(raw.info);
    if (selected.empty()) {
        return fail(ErrorCode::InvalidArgument, "the recording has no {} channel", device_name(m_device));
    }
    std::vector<std::string> names;
    for (const int index : selected) {
        names.push_back(raw.info.chs[index].ch_name);
    }
    if (calibration && names != calibration->channelNames) {
        return fail(ErrorCode::InvalidArgument, "The recording channel order differs from the training calibration");
    }
    PositionSet positions;
    auto features = channelFeatures(raw.info, fsaverageHeadToMni305(), positions);
    if (!features) {
        return std::unexpected(features.error());
    }
    MatrixXd data, times;
    const Map<const RowVectorXi> selection(selected.data(), std::ssize(selected));
    if (!raw.read_raw_segment(data, times, static_cast<int>(begin), static_cast<int>(end - 1), selection) ||
        data.rows() != std::ssize(selected) || data.cols() != end - begin || !data.allFinite()) {
        return fail(ErrorCode::Io, "Cannot read a complete, finite UBM interval [{}, {})", begin, end);
    }
    std::vector<Index> rows(selected.size());
    std::iota(rows.begin(), rows.end(), Index{0});
    auto recording = process_rows(m_settings, m_device, data, rows, rate, calibration);
    if (!recording) {
        return recording;
    }
    recording->channelNames = std::move(names);
    recording->channelFeatures = std::move(*features);
    recording->positions = std::move(positions);
    return recording;
}

//=============================================================================================================

Expected<UniversalBrainRecording> UniversalBrainPreprocessor::prepare(const Info& info, const MatrixXd& data) const
{
    return prepare(info, data, fsaverageHeadToMni305());
}

//=============================================================================================================

Expected<UniversalBrainRecording> UniversalBrainPreprocessor::prepare(const Info& info, const MatrixXd& data, const mne::Transform& headToMni305) const
{
    if (data.rows() != static_cast<Index>(info.chs.size())) {
        return fail(ErrorCode::InvalidArgument, "{} rows of data for the {} channels of the measurement info", data.rows(), info.chs.size());
    }
    const std::vector<int> rows = picks(info);
    if (rows.empty()) {
        return fail(ErrorCode::InvalidArgument, "the recording has no {} channel", device_name(m_device));
    }
    PositionSet positions;
    auto features = channelFeatures(info, headToMni305, positions);
    if (!features) {
        return std::unexpected(features.error());
    }

    auto recording = process_rows(m_settings, m_device, data, std::vector<Index>(rows.begin(), rows.end()), static_cast<double>(info.sfreq));
    if (!recording) {
        return recording;
    }
    recording->channelNames.reserve(rows.size());
    for (const int row : rows) {
        recording->channelNames.push_back(info.chs[static_cast<std::size_t>(row)].ch_name);
    }
    recording->channelFeatures = std::move(*features);
    recording->positions = std::move(positions);
    return recording;
}
