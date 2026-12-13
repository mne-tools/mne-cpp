//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     annotate_artifact.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of annotate_muscle_zscore and annotate_amplitude.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "annotate_artifact.h"

#include <mne/dsp/filter/fir_filter.h>
#include <mne/base/log.h>
#include <mne/connectivity/metrics/amplitude_envelope_correlation.h>
#include <mne/core/annotations.h>
#include <mne/core/info.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <utility>
#include <cmath>
#include <algorithm>
#include <cctype>
#include <format>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// STATIC HELPERS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * @brief Collect contiguous runs of true values into (start, end) pairs (inclusive).
 */
std::vector<std::pair<int, int>> findContiguousSegments(const VectorXi& mask)
{
    std::vector<std::pair<int, int>> segs;
    const int n = static_cast<int>(mask.size());
    int i = 0;
    while (i < n) {
        if (mask(i)) {
            int start = i;
            while (i < n && mask(i))
                ++i;
            segs.push_back({start, i - 1});
        } else {
            ++i;
        }
    }
    return segs;
}

//=============================================================================================================
/**
 * @brief Remove segments shorter than minSamples.
 */
void removeShortSegments(std::vector<std::pair<int, int>>& segs, int minSamples)
{
    if (minSamples <= 1)
        return;
    std::vector<std::pair<int, int>> filtered;
    for (const auto& seg : segs) {
        if (seg.second - seg.first + 1 >= minSamples)
            filtered.push_back(seg);
    }
    segs = filtered;
}

//=============================================================================================================
/**
 * @brief Smallest 2^a 3^b 5^c >= n (mne.filter.next_fast_len, the FFT length of apply_hilbert's n_fft="auto").
 */
int nextFastLen(int n)
{
    int best = std::numeric_limits<int>::max();
    for (long long p5 = 1; p5 < 2LL * n + 1; p5 *= 5) {
        for (long long p35 = p5; p35 < 2LL * n + 1; p35 *= 3) {
            long long v = p35;
            while (v < n)
                v *= 2;
            best = static_cast<int>(std::min<long long>(best, v));
        }
    }
    return best;
}

} // anonymous namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Annotations mne::annotate_muscle_zscore(
    const MatrixXd& data,
    const Info& info,
    double sfreq,
    const AnnotateMuscleZscoreParams& params,
    RowVectorXd* scores)
{
    // Adapted from mne.preprocessing.annotate_muscle_zscore (MNE-Python, BSD-3-Clause).
    Annotations annot;
    const Index nTimes = data.cols();
    if (data.rows() == 0 || nTimes == 0)
        return annot;

    // The first of mag, grad and eeg, then all channels of that type, the bad ones too, as raw.pick(ch_type)
    std::string chType = params.sChType;
    if (chType.empty()) {
        for (const char* type : {"mag", "grad", "eeg"}) {
            if (info.pick(StringList{type}).has_value()) {
                chType = type;
                break;
            }
        }
    }
    Expected<RowVectorXi> picked = chType.empty() ? Expected<RowVectorXi>(RowVectorXi()) : info.pick(StringList{chType});
    if (!picked || picked->size() == 0) {
        Log::warning("annotate_muscle_zscore: no MEG or EEG channels found");
        return annot;
    }
    const RowVectorXi& picks = *picked;
    MatrixXd sub(picks.size(), nTimes);
    for (Index i = 0; i < picks.size(); ++i)
        sub.row(i) = data.row(picks(i));

    const MatrixXd band = FIRFilter::filterData(sub, sfreq, params.dFilterLow, params.dFilterHigh);
    const int nFft = nextFastLen(static_cast<int>(nTimes));
    RowVectorXd score = RowVectorXd::Zero(nTimes);
    for (Index i = 0; i < band.rows(); ++i) {
        const RowVectorXd env = AmplitudeEnvelopeCorrelation::hilbertEnvelope(band.row(i).transpose(), nFft).transpose();
        const double mean = env.mean();
        const double sd = std::sqrt((env.array() - mean).square().mean());
        if (sd > 0.0)
            score += (env.array() - mean).matrix() / sd;
    }
    score /= std::sqrt(static_cast<double>(band.rows()));
    score = FIRFilter::filterData(score, sfreq, -1.0, 4.0);
    if (scores)
        *scores = score;

    VectorXi mask(nTimes);
    for (Index i = 0; i < nTimes; ++i)
        mask(i) = score(i) > params.dThreshold ? 1 : 0;
    // Good stretches shorter than min_length_good, including those at the edges, become bad.
    const double minGood = params.dMinLengthGood * sfreq;
    for (const auto& seg : findContiguousSegments((1 - mask.array()).matrix())) {
        if (seg.second - seg.first + 1 < minGood)
            mask.segment(seg.first, seg.second - seg.first + 1).setOnes();
    }
    for (const auto& seg : findContiguousSegments(mask)) {
        const int last = std::min(seg.second + 1, static_cast<int>(nTimes) - 1);
        annot.append(seg.first / sfreq, (last - seg.first) / sfreq, "BAD_muscle");
    }
    return annot;
}

//=============================================================================================================

Annotations mne::annotate_amplitude(
    const MatrixXd& data,
    const Info& info,
    double sfreq,
    const AnnotateAmplitudeParams& params,
    StringList* bads)
{
    Annotations annot;
    if (bads)
        bads->clear();
    const Eigen::Index nTimes = data.cols();
    if (data.rows() == 0 || nTimes < 2 || (!params.peak && !params.flat))
        return annot;

    const int minSamples = static_cast<int>(std::round(params.dMinDuration * sfreq));
    VectorXi anyFlat = VectorXi::Zero(nTimes - 1);
    VectorXi anyPeak = VectorXi::Zero(nTimes - 1);

    for (const int ch : info.pick_data_channels(info.bads)) {
        if (ch >= data.rows())
            break;
        const ArrayXd diff = (data.row(ch).tail(nTimes - 1) - data.row(ch).head(nTimes - 1)).array().abs().transpose();
        bool bad = false;
        for (const auto& [threshold, isPeak] : {std::pair{params.flat, false}, std::pair{params.peak, true}}) {
            if (!threshold)
                continue;
            const VectorXi mask = isPeak ? (diff >= *threshold).cast<int>().matrix().eval() : (diff <= *threshold).cast<int>().matrix().eval();
            // Runs shorter than the minimum duration do not count
            std::vector<std::pair<int, int>> segs = findContiguousSegments(mask);
            removeShortSegments(segs, minSamples);
            int count = 0;
            for (const auto& seg : segs)
                count += seg.second - seg.first + 1;
            // A run of n differences spans n + 1 samples
            const double percent = (count > 0 ? count + 1 : 0) * 100.0 / static_cast<double>(nTimes);
            if (percent >= params.dBadPercent) {
                bad = true;
            } else if (percent > 0.0) {
                VectorXi& any = isPeak ? anyPeak : anyFlat;
                for (const auto& seg : segs)
                    any.segment(seg.first, seg.second - seg.first + 1).setOnes();
            }
        }
        if (bad && bads)
            bads->push_back(info.ch_names[ch]);
    }

    for (const auto& [any, description] : {std::pair{&anyFlat, "BAD_flat"}, std::pair{&anyPeak, "BAD_peak"}}) {
        for (const auto& seg : findContiguousSegments(*any))
            annot.append(seg.first / sfreq, (seg.second - seg.first + 1) / sfreq, description);
    }
    return annot;
}

//=============================================================================================================

Annotations mne::annotate_nan(const MatrixXd& data, const Info& info, double sfreq)
{
    // _annotations_from_mask(times, isnan(row), "BAD_NAN"): from the first NaN sample to the one after the run,
    // limited to the last sample
    std::vector<Annotation> found;
    const Index n = data.cols();
    for (Index r = 0; r < data.rows() && r < static_cast<Index>(info.ch_names.size()); ++r) {
        for (Index i = 0; i < n;) {
            if (!std::isnan(data(r, i))) {
                ++i;
                continue;
            }
            const Index start = i;
            while (i < n && std::isnan(data(r, i))) {
                ++i;
            }
            const Index stop = std::min(i, n - 1);
            Annotation annotation;
            annotation.onset = static_cast<double>(start) / sfreq;
            annotation.duration = static_cast<double>(stop - start) / sfreq;
            annotation.description = "BAD_NAN";
            annotation.ch_names = {info.ch_names[static_cast<std::size_t>(r)]};
            found.push_back(std::move(annotation));
        }
    }
    // mne.Annotations keeps its annotations in the order of their onsets
    std::ranges::stable_sort(found, {}, &Annotation::onset);
    Annotations annotations;
    for (Annotation& annotation : found) {
        annotations.push_back(std::move(annotation));
    }
    return annotations;
}

//=============================================================================================================

Expected<Annotations> mne::annotate_break(const Annotations& annotations,
                                          const MatrixXi& events,
                                          double sfreq,
                                          int first_samp,
                                          Index n_times,
                                          double min_break_duration,
                                          double t_start_after_previous,
                                          double t_stop_before_next,
                                          const std::vector<std::string>& ignore)
{
    if (min_break_duration - t_start_after_previous - t_stop_before_next <= 0.0) {
        return std::unexpected(Error(ErrorCode::InvalidArgument,
                                     std::format("annotate_break: min_break_duration - t_start_after_previous - t_stop_before_next is {}, not above 0",
                                                 min_break_duration - t_start_after_previous - t_stop_before_next)));
    }
    // The spans in s from the first sample, in order of their onsets
    std::vector<std::pair<double, double>> spans;
    if (events.rows() > 0) {
        for (Index e = 0; e < events.rows(); ++e) {
            const double onset = static_cast<double>(events(e, 0) - first_samp) / sfreq;
            spans.emplace_back(onset, onset);
        }
    } else {
        for (const Annotation& annotation : annotations) {
            std::string description = annotation.description;
            std::ranges::transform(description, description.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (std::ranges::any_of(ignore, [&description](const std::string& prefix) { return description.starts_with(prefix); })) {
                continue;
            }
            spans.emplace_back(annotation.onset, annotation.onset + annotation.duration);
        }
    }
    if (spans.empty()) {
        return std::unexpected(Error(ErrorCode::NotFound, "annotate_break: no annotation or event to find the breaks between"));
    }
    std::ranges::stable_sort(spans, {}, &std::pair<double, double>::first);
    std::vector<std::pair<double, double>> merged{spans.front()};
    for (const auto& [start, stop] : spans) {
        if (stop < merged.back().second) {
            continue;
        }
        if (start <= merged.back().second) {
            merged.back().second = stop;
        } else {
            merged.emplace_back(start, stop);
        }
    }
    Annotations breaks;
    const double last = static_cast<double>(n_times - 1) / sfreq;
    if (merged.front().first > 0.0 && merged.front().first >= min_break_duration) {
        breaks.append(0.0, merged.front().first - t_stop_before_next, "BAD_break");
    }
    for (std::size_t k = 1; k < merged.size(); ++k) {
        if (merged[k].first - merged[k - 1].second < min_break_duration) {
            continue;
        }
        const double onset = merged[k - 1].second + t_start_after_previous;
        breaks.append(onset, merged[k].first - t_stop_before_next - onset, "BAD_break");
    }
    if (last > merged.back().second && last - merged.back().second >= min_break_duration) {
        const double onset = merged.back().second + t_start_after_previous;
        breaks.append(onset, last - onset, "BAD_break");
    }
    return breaks;
}
