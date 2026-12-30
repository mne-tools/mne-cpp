//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bad_channel_detector.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of BadChannelDetector.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bad_channel_detector.h"
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// PRIVATE
//=============================================================================================================

namespace
{

std::size_t channel_count(MatrixView<const double> data)
{
    if (!std::in_range<int>(data.extent(0))) {
        throw std::length_error("BadChannelDetector: too many channels for int indices");
    }
    return data.extent(0);
}

struct ChannelMoments
{
    Vector<double> means;
    Vector<double> sumsOfSquares;
};

ChannelMoments channel_moments(MatrixView<const double> data)
{
    const auto nCh = data.extent(0);
    const auto nSamples = data.extent(1);
    ChannelMoments result{Vector<double>(nCh), Vector<double>(nCh)};
    // Sum relative to the first sample so a constant channel has exactly zero variance.
    for (std::size_t t = 1; t < nSamples; ++t) {
        for (std::size_t ch = 0; ch < nCh; ++ch) {
            result.means[ch] += data[ch, t] - data[ch, 0];
        }
    }
    for (std::size_t ch = 0; ch < nCh; ++ch) {
        result.means[ch] = data[ch, 0] + result.means[ch] / static_cast<double>(nSamples);
    }
    for (std::size_t t = 0; t < nSamples; ++t) {
        for (std::size_t ch = 0; ch < nCh; ++ch) {
            const double centered = data[ch, t] - result.means[ch];
            result.sumsOfSquares[ch] += centered * centered;
        }
    }
    return result;
}

double median(std::span<double> values)
{
    std::ranges::sort(values);
    const auto n = values.size();
    if (n % 2 == 1)
        return values[n / 2];
    return 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

} // namespace

//=============================================================================================================
// PUBLIC
//=============================================================================================================

std::vector<int> BadChannelDetector::detect(MatrixView<const double> matData,
                                            const Params& params)
{
    auto result = detectFlat(matData, params.dFlatThreshold);
    const auto noisy = detectHighVariance(matData, params.dVarZThresh);
    const auto low = detectLowCorrelation(matData, params.dCorrThresh, params.iNeighbours);
    result.insert(result.end(), noisy.begin(), noisy.end());
    result.insert(result.end(), low.begin(), low.end());
    std::ranges::sort(result);
    result.erase(std::unique(result.begin(), result.end()), result.end());
    return result;
}

//=============================================================================================================

std::vector<int> BadChannelDetector::detectFlat(MatrixView<const double> matData,
                                                double dThreshold)
{
    const auto nCh = channel_count(matData);
    if (matData.extent(1) == 0)
        return {};

    std::vector<int> bad;
    for (std::size_t ch = 0; ch < nCh; ++ch) {
        double low = matData[ch, 0];
        double high = low;
        for (std::size_t t = 1; t < matData.extent(1); ++t) {
            low = std::min(low, matData[ch, t]);
            high = std::max(high, matData[ch, t]);
        }
        if (high - low < dThreshold)
            bad.push_back(static_cast<int>(ch));
    }
    return bad;
}

//=============================================================================================================

std::vector<int> BadChannelDetector::detectHighVariance(MatrixView<const double> matData,
                                                        double dZThresh)
{
    const auto nCh = channel_count(matData);
    if (nCh < 3 || matData.extent(1) == 0)
        return {};

    auto stds = channel_moments(matData).sumsOfSquares;
    for (double& value : stds.view()) {
        value = std::sqrt(value / static_cast<double>(matData.extent(1)));
    }

    // Median and MAD of std across channels
    Vector<double> absDevs = stds;
    const double med = median(absDevs.view());
    for (std::size_t ch = 0; ch < nCh; ++ch)
        absDevs[ch] = std::abs(stds[ch] - med);
    const double mad = median(absDevs.view());

    // Consistency factor: MAD -> sigma for Gaussian = 1.4826
    double sigma = 1.4826 * mad;

    // If the robust scale collapses because most channels are identical and only
    // a few are outliers, fall back to the classical std-dev across channel stds.
    if (sigma < 1e-30) {
        double meanStd = 0.0;
        for (double value : stds.view()) {
            meanStd += value;
        }
        meanStd /= static_cast<double>(nCh);

        double varStd = 0.0;
        for (double value : stds.view()) {
            const double diff = value - meanStd;
            varStd += diff * diff;
        }
        sigma = std::sqrt(varStd / static_cast<double>(nCh));
    }

    if (sigma < 1e-30)
        return {}; // All channels identical (e.g. all zeros)

    // Equal-power channels can accumulate their squared samples in different orders. A tiny MAD
    // must not amplify differences within the relative rounding error of the sum into outliers.
    const double resolution = med * (static_cast<double>(matData.extent(1)) * std::numeric_limits<double>::epsilon());
    std::vector<int> bad;
    for (std::size_t ch = 0; ch < nCh; ++ch) {
        const double excess = stds[ch] - med;
        if (excess > resolution && excess / sigma > dZThresh)
            bad.push_back(static_cast<int>(ch));
    }
    return bad;
}

//=============================================================================================================

std::vector<int> BadChannelDetector::detectLowCorrelation(MatrixView<const double> matData,
                                                          double dCorrThresh,
                                                          int iNeighbours)
{
    const auto nCh = channel_count(matData);
    if (nCh < 2 || matData.extent(1) == 0 || iNeighbours <= 0)
        return {};

    const auto radius = static_cast<std::size_t>(iNeighbours);
    auto [means, norms] = channel_moments(matData);
    for (double& value : norms.view()) {
        value = std::sqrt(value);
    }

    // Each pair contributes the same absolute Pearson coefficient to both channels.
    Vector<double> sums(nCh);
    std::vector<int> bad;
    for (std::size_t ch = 0; ch < nCh; ++ch) {
        const auto left = std::min(ch, radius);
        const auto right = std::min(nCh - 1 - ch, radius);
        for (std::size_t nb = ch + 1; nb <= ch + right; ++nb) {
            if (norms[ch] < 1e-30 || norms[nb] < 1e-30)
                continue;
            double product = 0.0;
            for (std::size_t t = 0; t < matData.extent(1); ++t) {
                product += (matData[ch, t] - means[ch]) * (matData[nb, t] - means[nb]);
            }
            const double correlation = std::abs(product) / (norms[ch] * norms[nb]);
            sums[ch] += correlation;
            sums[nb] += correlation;
        }
        if (sums[ch] / static_cast<double>(left + right) < dCorrThresh)
            bad.push_back(static_cast<int>(ch));
    }
    return bad;
}
