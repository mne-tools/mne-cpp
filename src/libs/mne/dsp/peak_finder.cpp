//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     peak_finder.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Peak detection implementation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "peak_finder.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <utility>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

int sample_count(std::span<const double> data)
{
    if (!std::in_range<int>(data.size())) {
        throw std::length_error("peak_finder: signal too long for int sample indices");
    }
    return static_cast<int>(data.size());
}

// Search each side up to the first higher peak, then use the higher of the two valleys.
double prominence(std::span<const double> data, std::size_t index)
{
    const double height = data[index];
    double left = height;
    for (std::size_t i = index; i > 0; --i) {
        if (data[i - 1] > height)
            break;
        left = std::min(left, data[i - 1]);
    }
    double right = height;
    for (std::size_t i = index + 1; i < data.size(); ++i) {
        if (data[i] > height)
            break;
        right = std::min(right, data[i]);
    }
    return height - std::max(left, right);
}

} // namespace

//=============================================================================================================
// DEFINE FUNCTIONS
//=============================================================================================================

std::vector<double> mne::peak_prominences(std::span<const double> data, std::span<const int> peakIndices)
{
    std::vector<double> proms(peakIndices.size());
    for (std::size_t p = 0; p < peakIndices.size(); ++p) {
        const auto index = static_cast<std::size_t>(peakIndices[p]);
        if (index >= data.size()) {
            throw std::out_of_range("peak_prominences: sample index outside the signal");
        }
        proms[p] = prominence(data, index);
    }
    return proms;
}

//=============================================================================================================

std::vector<std::pair<int, double>> mne::peak_finder(std::span<const double> data,
                                                     const PeakFinderParams& params)
{
    const int n = sample_count(data);
    std::vector<std::pair<int, double>> peaks;

    if (n < 3) {
        return peaks;
    }

    // Step 1: Find all local maxima (strictly greater than both neighbours)
    std::vector<int> peakIdx;
    for (int i = 1; i < n - 1; ++i) {
        if (data[i] > data[i - 1] && data[i] > data[i + 1] && data[i] >= params.dMinHeight) {
            peakIdx.push_back(i);
        }
    }

    // Step 2: Filter by prominence
    if (params.dProminence > 0.0) {
        std::erase_if(peakIdx, [&](int i) { return !(prominence(data, i) >= params.dProminence); });
    }

    // Step 3: Filter by minimum distance (keep highest peaks)
    if (params.iMinDistance > 1 && !peakIdx.empty()) {
        // Sort peaks by height descending
        std::sort(peakIdx.begin(), peakIdx.end(),
                  [data](int a, int b) { return data[a] > data[b]; });

        std::vector<bool> suppressed(data.size(), false);
        std::size_t kept = 0;
        for (int idx : peakIdx) {
            if (suppressed[idx])
                continue;
            peakIdx[kept++] = idx;

            const int lo = std::max(0, idx - params.iMinDistance);
            const int hi = idx + std::min(n - 1 - idx, params.iMinDistance);
            std::fill(suppressed.begin() + lo, suppressed.begin() + hi + 1, true);
        }

        peakIdx.resize(kept);
        std::sort(peakIdx.begin(), peakIdx.end());
    }

    peaks.reserve(peakIdx.size());
    for (int idx : peakIdx) {
        peaks.emplace_back(idx, data[idx]);
    }

    return peaks;
}

//=============================================================================================================

std::vector<std::pair<int, double>> mne::peak_finder_mne(std::span<const double> data, double thresh, int extrema)
{
    // Adapted from mne.preprocessing.peak_finder (MNE-Python, BSD-3-Clause).
    std::vector<std::pair<int, double>> result;
    const int n = sample_count(data);
    if (n == 0)
        return result;
    const auto magnitude = [data, extrema](int i) {
        return extrema < 0 ? -data[i] : data[i];
    };

    // Measure the range while collecting turning points. Treat a flat slope as negative to pick the first plateau sample.
    std::vector<int> turns{0};
    double low = data[0];
    double high = data[0];
    double previousSlope = 0.0;
    for (int i = 1; i < n; ++i) {
        low = std::min(low, data[i]);
        high = std::max(high, data[i]);
        double slope = magnitude(i) - magnitude(i - 1);
        if (slope == 0.0)
            slope = -std::numeric_limits<double>::epsilon();
        if (previousSlope * slope < 0.0)
            turns.push_back(i - 1);
        previousSlope = slope;
    }
    turns.push_back(n - 1);
    if (std::isnan(thresh))
        thresh = (high - low) / 4.0;

    double minMag = magnitude(0);
    for (int sample : turns)
        minMag = std::min(minMag, magnitude(sample));

    const auto x = [&](int i) {
        return magnitude(turns[i]);
    };
    const auto emit_peak = [&](int i) {
        const int sample = turns[i];
        result.emplace_back(sample, data[sample]);
    };
    if (turns.size() == 2) {
        const int best = x(1) > x(0) ? 1 : 0;
        if (x(best) > minMag + thresh)
            emit_peak(best);
        return result;
    }

    const auto sign = [](double v) {
        return (v > 0.0) - (v < 0.0);
    };
    const int sign0 = sign(x(1) - x(0));
    const int sign1 = sign(x(2) - x(1));
    int ii = sign0 <= 0 ? -1 : 0;
    if (sign0 == sign1)
        turns.erase(turns.begin() + (sign0 <= 0 ? 1 : 0));

    double tempMag = minMag;
    double leftMin = minMag;
    bool foundPeak = false;
    int tempLoc = 0;
    const int length = static_cast<int>(turns.size());
    // MNE compares with the last slot of its preallocated peak array, which stays 0 until it is filled.
    const std::size_t maxPeaks = (turns.size() + 1) / 2;
    while (ii < length - 1) {
        ++ii;
        const double lastSlot = result.size() == maxPeaks ? magnitude(result.back().first) : 0.0;
        if (foundPeak && (x(ii) > lastSlot || leftMin < lastSlot - thresh)) {
            tempMag = minMag;
            foundPeak = false;
        }
        if (ii == length - 1)
            break;
        if (x(ii) > tempMag && x(ii) > leftMin + thresh) {
            tempLoc = ii;
            tempMag = x(ii);
        }
        ++ii;
        if (!foundPeak && tempMag > thresh + x(ii)) {
            foundPeak = true;
            leftMin = x(ii);
            emit_peak(tempLoc);
        } else if (x(ii) < leftMin) {
            leftMin = x(ii);
        }
    }
    if (x(length - 1) > tempMag && x(length - 1) > leftMin + thresh) {
        emit_peak(length - 1);
    } else if (!foundPeak && tempMag > minMag) {
        emit_peak(tempLoc);
    }
    return result;
}
