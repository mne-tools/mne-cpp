//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     rank_one_update.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of the rank-one update kernels.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "rank_one_update.h"
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

void mne::symmetric_rank_update(MatrixView<double> lower, MatrixView<const double> columns) noexcept MNE_NONBLOCKING
{
    const auto rows = columns.extent(0);
    if (rows == 0 || lower.extent(0) != rows || lower.extent(1) != rows) {
        return;
    }
    // Preserve the sample order of the streaming accumulator, walking contiguous column tails.
    for (std::size_t t = 0; t < columns.extent(1); ++t) {
        symmetric_rank_one_update(lower, 1.0, {columns.data_handle() + t * rows, rows});
    }
}

//=============================================================================================================

void mne::symmetric_rank_one_update(MatrixView<double> lower, double alpha, VectorView<const double> x) noexcept MNE_NONBLOCKING
{
    const auto rows = x.size();
    if (lower.extent(0) != rows || lower.extent(1) != rows) {
        return;
    }
    for (std::size_t j = 0; j < rows; ++j) {
        const double scale = alpha * x[j];
        for (std::size_t i = j; i < rows; ++i) {
            lower[i, j] += scale * x[i];
        }
    }
}

//=============================================================================================================

bool mne::cholesky_rank_one_update(MatrixView<double> factor, VectorView<double> x, double sigma) noexcept MNE_NONBLOCKING
{
    const auto n = factor.extent(0);
    if (factor.extent(1) != n || x.size() != n) {
        return false;
    }
    if (sigma == 0.0) {
        return true;
    }
    // L Lᵀ + sigma x xᵀ = L Lᵀ + s (sqrt|sigma| x)(sqrt|sigma| x)ᵀ with s = +-1, one plane rotation per column
    const double scale = std::sqrt(std::abs(sigma));
    const double sign = sigma > 0.0 ? 1.0 : -1.0;
    for (double& value : x) {
        value *= scale;
    }
    for (std::size_t k = 0; k < n; ++k) {
        const double diagonal = factor[k, k];
        const double squared = diagonal * diagonal + sign * x[k] * x[k];
        if (!(squared > 0.0) || diagonal == 0.0) {
            return false;
        }
        const double r = std::sqrt(squared);
        const double c = r / diagonal;
        const double s = x[k] / diagonal;
        factor[k, k] = r;
        for (std::size_t i = k + 1; i < n; ++i) {
            factor[i, k] = (factor[i, k] + sign * s * x[i]) / c;
            x[i] = c * x[i] - s * factor[i, k];
        }
    }
    return true;
}

//=============================================================================================================

bool mne::inverse_rank_one_update(MatrixView<double> inverse, double alpha, VectorView<const double> u, VectorView<double> work) noexcept MNE_NONBLOCKING
{
    const auto n = inverse.extent(0);
    if (inverse.extent(1) != n || u.size() != n || work.size() != n) {
        return false;
    }
    // work = A⁻¹u as dot products of the rows, in a fixed order
    double quadratic = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        double sum = 0.0;
        for (std::size_t j = 0; j < n; ++j) {
            sum += inverse[i, j] * u[j];
        }
        work[i] = sum;
        quadratic += u[i] * sum;
    }
    const double denominator = 1.0 + alpha * quadratic;
    if (denominator == 0.0 || !std::isfinite(denominator)) {
        return false;
    }
    const double gain = alpha / denominator;
    for (std::size_t j = 0; j < n; ++j) {
        for (std::size_t i = 0; i < n; ++i) {
            inverse[i, j] -= gain * work[i] * work[j];
        }
    }
    return true;
}
