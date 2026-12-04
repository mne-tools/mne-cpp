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

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void mne::symmetric_rank_update(Ref<MatrixXd> lower, const Ref<const MatrixXd>& columns) noexcept MNE_NONBLOCKING
{
    // One column at a time: a general matrix product (and Eigen's rank update, which is one) allocates its blocking
    // buffers on the heap for large operands
    const Index rows = lower.rows();
    for (Index t = 0; t < columns.cols(); ++t) {
        for (Index j = 0; j < rows; ++j) {
            lower.col(j).tail(rows - j) += columns(j, t) * columns.col(t).tail(rows - j);
        }
    }
}

//=============================================================================================================

void mne::symmetric_rank_one_update(Ref<MatrixXd> lower, double alpha, const Ref<const VectorXd>& x) noexcept MNE_NONBLOCKING
{
    const Index rows = lower.rows();
    for (Index j = 0; j < rows; ++j) {
        lower.col(j).tail(rows - j) += (alpha * x(j)) * x.tail(rows - j);
    }
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

bool mne::cholesky_rank_one_update(Ref<MatrixXd> factor, Ref<VectorXd> x, double sigma) noexcept MNE_NONBLOCKING
{
    const Index n = factor.rows();
    if (factor.cols() != n || x.size() != n) {
        return false;
    }
    if (sigma == 0.0) {
        return true;
    }
    // L Lᵀ + sigma x xᵀ = L Lᵀ + s (sqrt|sigma| x)(sqrt|sigma| x)ᵀ with s = +-1, one plane rotation per column
    const double scale = std::sqrt(std::abs(sigma));
    const double sign = sigma > 0.0 ? 1.0 : -1.0;
    for (Index i = 0; i < n; ++i) {
        x(i) *= scale;
    }
    for (Index k = 0; k < n; ++k) {
        const double diagonal = factor(k, k);
        const double squared = diagonal * diagonal + sign * x(k) * x(k);
        if (!(squared > 0.0) || diagonal == 0.0) {
            return false;
        }
        const double r = std::sqrt(squared);
        const double c = r / diagonal;
        const double s = x(k) / diagonal;
        factor(k, k) = r;
        for (Index i = k + 1; i < n; ++i) {
            factor(i, k) = (factor(i, k) + sign * s * x(i)) / c;
            x(i) = c * x(i) - s * factor(i, k);
        }
    }
    return true;
}

//=============================================================================================================

bool mne::inverse_rank_one_update(Ref<MatrixXd> inverse, double alpha, const Ref<const VectorXd>& u, Ref<VectorXd> work) noexcept MNE_NONBLOCKING
{
    const Index n = inverse.rows();
    if (inverse.cols() != n || u.size() != n || work.size() != n) {
        return false;
    }
    // work = A⁻¹u as dot products of the rows, in a fixed order
    double quadratic = 0.0;
    for (Index i = 0; i < n; ++i) {
        double sum = 0.0;
        for (Index j = 0; j < n; ++j) {
            sum += inverse(i, j) * u(j);
        }
        work(i) = sum;
        quadratic += u(i) * sum;
    }
    const double denominator = 1.0 + alpha * quadratic;
    if (denominator == 0.0 || !std::isfinite(denominator)) {
        return false;
    }
    const double gain = alpha / denominator;
    for (Index j = 0; j < n; ++j) {
        for (Index i = 0; i < n; ++i) {
            inverse(i, j) -= gain * work(i) * work(j);
        }
    }
    return true;
}
