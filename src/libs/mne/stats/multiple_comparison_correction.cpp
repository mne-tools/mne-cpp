//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     multiple_comparison_correction.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Bonferroni, Holm-Bonferroni, Benjamini-Hochberg and Benjamini-Yekutieli corrections.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "multiple_comparison_correction.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <span>
#include <stdexcept>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

void validate_probabilities(std::span<const double> pValues, double alpha = 1.0)
{
    const auto valid = [](double p) {
        return 0.0 <= p && p <= 1.0;
    };
    if (!valid(alpha) || !std::ranges::all_of(pValues, valid)) {
        throw std::invalid_argument("p-values and alpha must be in [0, 1]");
    }
}

//=============================================================================================================

std::vector<std::size_t> sorted_indices(std::span<const double> pValues)
{
    std::vector<std::size_t> order(pValues.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::sort(order, {}, [pValues](std::size_t index) { return pValues[index]; });
    return order;
}

} // namespace

//=============================================================================================================
// DEFINE METHODS
//=============================================================================================================

std::vector<double> MultipleComparisonCorrection::bonferroni(std::span<const double> pValues, double alpha, RejectMask* reject)
{
    validate_probabilities(pValues, alpha);
    std::vector<double> corrected(pValues.size());
    if (reject) {
        reject->resize(pValues.size());
    }
    for (std::size_t i = 0; i < pValues.size(); ++i) {
        corrected[i] = std::min(pValues[i] * static_cast<double>(pValues.size()), 1.0);
        if (reject) {
            (*reject)[i] = corrected[i] < alpha;
        }
    }
    return corrected;
}

//=============================================================================================================

std::vector<double> MultipleComparisonCorrection::holmBonferroni(std::span<const double> pValues)
{
    validate_probabilities(pValues);
    const auto order = sorted_indices(pValues);
    std::vector<double> corrected(pValues.size());
    double maximum = 0.0;
    for (std::size_t i = 0; i < order.size(); ++i) {
        const auto index = order[i];
        maximum = std::max(maximum, pValues[index] * static_cast<double>(order.size() - i));
        corrected[index] = std::min(maximum, 1.0);
    }
    return corrected;
}

//=============================================================================================================

std::vector<double> MultipleComparisonCorrection::fdr(std::span<const double> pValues, double alpha, FdrMethod method, RejectMask* reject)
{
    validate_probabilities(pValues, alpha);
    const auto order = sorted_indices(pValues);
    double harmonic = 1.0;
    if (method == FdrMethod::NegativelyCorrelated) {
        for (std::size_t k = 2; k <= order.size(); ++k) {
            harmonic += 1.0 / static_cast<double>(k);
        }
    }

    std::vector<double> corrected(pValues.size());
    if (reject) {
        reject->resize(pValues.size());
    }
    // All ranks below a passing rank also reject. Compare before division can round the adjusted value.
    double minimum = 1.0;
    bool rejected = false;
    for (std::size_t rank = order.size(); rank > 0; --rank) {
        const auto index = order[rank - 1];
        const double factor = static_cast<double>(rank) / static_cast<double>(order.size()) / harmonic;
        minimum = std::min(minimum, pValues[index] / factor);
        corrected[index] = minimum;
        if (reject) {
            rejected = rejected || pValues[index] < factor * alpha;
            (*reject)[index] = rejected;
        }
    }
    return corrected;
}
