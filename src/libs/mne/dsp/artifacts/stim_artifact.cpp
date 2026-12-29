//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stim_artifact.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of fix_stim_artifact.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stim_artifact.h"

#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstddef>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE FUNCTIONS
//=============================================================================================================

Expected<void> mne::fix_stim_artifact(MatrixView<double> data,
                                      MatrixView<const int> events,
                                      double sfreq,
                                      int eventId,
                                      double tmin,
                                      double tmax,
                                      StimArtifactMode mode,
                                      std::optional<std::pair<double, double>> baseline,
                                      int first_samp,
                                      std::span<const int> picks)
{
    // Adapted from mne.preprocessing.fix_stim_artifact (MNE-Python, BSD-3-Clause).
    constexpr auto invalid = ErrorCode::InvalidArgument;
    if (!std::isfinite(sfreq) || sfreq <= 0) {
        return fail(invalid, "fix_stim_artifact: sampling frequency must be positive and finite");
    }
    if (mode == StimArtifactMode::Constant && !baseline) {
        return fail(invalid, "fix_stim_artifact: the constant mode needs a baseline");
    }
    const double start = std::ceil(sfreq * tmin);
    const double end = std::ceil(sfreq * tmax);
    if (mode == StimArtifactMode::Window && end - start < 4) {
        return fail(invalid, "fix_stim_artifact: the window is shorter than 4 samples; use a larger interval or the linear mode");
    }
    if (events.extent(0) == 0 || events.extent(1) < 3) {
        return fail(invalid, "fix_stim_artifact: expected events with sample, before and after columns");
    }
    for (const int pick : picks) {
        if (pick < 0 || std::cmp_greater_equal(pick, data.extent(0))) {
            return fail(invalid, "fix_stim_artifact: the pick {} is no row of the {} rows of data", pick, data.extent(0));
        }
    }
    const double bStart = baseline ? std::ceil(sfreq * baseline->first) : 0;
    const double bEnd = baseline ? std::ceil(sfreq * baseline->second) : 0;
    const double nTimes = static_cast<double>(data.extent(1));
    const auto selected = [&](std::size_t e) {
        return eventId < 0 || events[e, 2] == eventId;
    };
    const auto onset = [&](std::size_t e) {
        return static_cast<double>(events[e, 0]) - first_samp;
    };

    // Validate before converting offsets to unsigned indices or changing any earlier event.
    for (std::size_t e = 0; e < events.extent(0); ++e) {
        if (!selected(e)) {
            continue;
        }
        const double first = onset(e) + start;
        const double last = onset(e) + end;
        // Only linear interpolation reads the sample at the exclusive end.
        if (!(0 <= first && first < last && last <= nTimes) || (mode == StimArtifactMode::Linear && last == nTimes)) {
            return fail(invalid, "fix_stim_artifact: the window {} ... {} of the event at sample {} is not inside the data", first, last, events[e, 0]);
        }
        if (mode == StimArtifactMode::Constant && !(0 <= onset(e) + bStart && bStart < bEnd && onset(e) + bEnd <= nTimes)) {
            return fail(invalid, "fix_stim_artifact: the baseline {} ... {} of the event at sample {} is not inside the data", onset(e) + bStart, onset(e) + bEnd, events[e, 0]);
        }
    }

    const std::size_t rows = picks.empty() ? data.extent(0) : picks.size();
    const auto row = [&](std::size_t i) {
        return picks.empty() ? i : static_cast<std::size_t>(picks[i]);
    };
    for (std::size_t e = 0; e < events.extent(0); ++e) {
        if (!selected(e)) {
            continue;
        }
        const auto first = static_cast<std::size_t>(onset(e) + start);
        const auto last = static_cast<std::size_t>(onset(e) + end);
        switch (mode) {
            case StimArtifactMode::Linear: {
                const std::size_t length = last - first;
                for (std::size_t i = 0; i < rows; ++i) {
                    const auto r = row(i);
                    const double from = data[r, first];
                    const double step = (data[r, last] - from) / static_cast<double>(length);
                    for (std::size_t s = 0; s < length; ++s) {
                        data[r, first + s] = from + step * static_cast<double>(s);
                    }
                }
                break;
            }
            case StimArtifactMode::Window:
                // 1 - hann(4): leave the endpoints intact and taper the adjacent samples.
                for (std::size_t i = 0; i < rows; ++i) {
                    const auto r = row(i);
                    data[r, first + 1] *= 0.25;
                    for (std::size_t s = first + 2; s < last - 2; ++s) {
                        data[r, s] *= 0.0;
                    }
                    data[r, last - 2] *= 0.25;
                }
                break;
            case StimArtifactMode::Constant: {
                const auto b1 = static_cast<std::size_t>(onset(e) + bStart);
                const auto b2 = static_cast<std::size_t>(onset(e) + bEnd);
                for (std::size_t i = 0; i < rows; ++i) {
                    const auto r = row(i);
                    double sum = 0.0;
                    for (std::size_t s = b1; s < b2; ++s) {
                        sum += data[r, s];
                    }
                    const double mean = sum / static_cast<double>(b2 - b1);
                    for (std::size_t s = first; s < last; ++s) {
                        data[r, s] = mean;
                    }
                }
                break;
            }
        }
    }
    return {};
}
