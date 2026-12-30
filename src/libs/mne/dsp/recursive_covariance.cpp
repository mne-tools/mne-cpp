//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     recursive_covariance.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of RecursiveCovariance and exponentially_weighted_covariance().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "recursive_covariance.h"
#include "rank_one_update.h"
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

MatrixXd mne::exponentially_weighted_covariance(const MatrixXd& data, double decay)
{
    const Index n = data.cols();
    if (n < 2) {
        return {};
    }
    VectorXd weights(n);
    weights(n - 1) = 1.0;
    for (Index t = n - 2; t >= 0; --t) {
        weights(t) = weights(t + 1) * decay;
    }
    const double total = weights.sum();
    const VectorXd mean = data * weights / total;
    const MatrixXd centred = data.colwise() - mean;
    const MatrixXd scatter = centred * weights.asDiagonal() * centred.transpose();
    return scatter / (total - weights.squaredNorm() / total);
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RecursiveCovariance::RecursiveCovariance(Index channels, Index max_samples, double decay)
: m_decay(decay)
, m_mean(VectorXd::Zero(std::max<Index>(channels, 0)))
, m_scatter(MatrixXd::Zero(std::max<Index>(channels, 0), std::max<Index>(channels, 0)))
, m_blockMean(VectorXd::Zero(std::max<Index>(channels, 0)))
, m_delta(VectorXd::Zero(std::max<Index>(channels, 0)))
{
    reserve(max_samples);
}

//=============================================================================================================

void RecursiveCovariance::reserve(Index max_samples)
{
    if (max_samples > m_block.cols()) {
        m_block.resize(m_mean.size(), max_samples);
        m_weights.resize(max_samples);
    }
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
bool RecursiveCovariance::update(const Ref<const MatrixXd>& data, std::span<const int> rows) noexcept MNE_NONBLOCKING
{
    const Index n = data.cols();
    const Index used = m_mean.size();
    if (n > m_block.cols() || (rows.empty() ? data.rows() != used : std::ssize(rows) != used)) {
        return false;
    }
    if (n == 0) {
        return true;
    }
    auto block = m_block.leftCols(n);
    if (rows.empty()) {
        block = data;
    } else {
        for (Index k = 0; k < used; ++k) {
            block.row(k) = data.row(rows[static_cast<std::size_t>(k)]);
        }
    }

    // The newest sample has weight 1, each older one m_decay times the next
    auto weights = m_weights.head(n);
    weights.setOnes();
    for (Index t = n - 2; t >= 0 && m_decay != 1.0; --t) {
        weights(t) = weights(t + 1) * m_decay;
    }
    const double blockWeight = weights.sum();
    m_blockMean.noalias() = block * weights;
    m_blockMean /= blockWeight;
    block.colwise() -= m_blockMean;
    if (m_decay != 1.0) {
        for (Index t = 0; t < n; ++t) {
            block.col(t) *= std::sqrt(weights(t));
        }
    }

    const auto count = static_cast<std::size_t>(used);
    MatrixView<double> lower(m_scatter.data(), count, count);
    const MatrixView<const double> columns(block.data(), count, static_cast<std::size_t>(n));
    if (m_weight == 0.0) {
        m_mean = m_blockMean;
        m_scatter.setZero();
        symmetric_rank_update(lower, columns);
        m_weight = blockWeight;
        m_weightSq = weights.squaredNorm();
        return true;
    }
    // Age the running statistics by the block, then merge the block's centred statistics into them
    const double aging = std::pow(m_decay, static_cast<double>(n));
    m_weight *= aging;
    m_weightSq *= aging * aging;
    m_scatter *= aging;
    m_delta = m_blockMean - m_mean;
    const double total = m_weight + blockWeight;
    symmetric_rank_update(lower, columns);
    // The shift between the two means, weighted as in the pairwise update of Chan, Golub and LeVeque
    symmetric_rank_one_update(lower, m_weight * blockWeight / total, {m_delta.data(), count});
    m_mean += m_delta * (blockWeight / total);
    m_weight = total;
    m_weightSq += weights.squaredNorm();
    return true;
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void RecursiveCovariance::reset() noexcept MNE_NONBLOCKING
{
    m_weight = 0.0;
    m_weightSq = 0.0;
}

//=============================================================================================================

Index RecursiveCovariance::channels() const noexcept MNE_NONBLOCKING
{
    return m_mean.size();
}

//=============================================================================================================

Index RecursiveCovariance::max_samples() const noexcept MNE_NONBLOCKING
{
    return m_block.cols();
}

//=============================================================================================================

double RecursiveCovariance::decay() const noexcept MNE_NONBLOCKING
{
    return m_decay;
}

//=============================================================================================================

double RecursiveCovariance::weight() const noexcept MNE_NONBLOCKING
{
    return m_weight;
}

//=============================================================================================================

double RecursiveCovariance::weight_squared() const noexcept MNE_NONBLOCKING
{
    return m_weightSq;
}

//=============================================================================================================

double RecursiveCovariance::degrees_of_freedom() const noexcept MNE_NONBLOCKING
{
    return m_weight > 0.0 ? m_weight - m_weightSq / m_weight : 0.0;
}

//=============================================================================================================

const VectorXd& RecursiveCovariance::mean() const noexcept MNE_NONBLOCKING
{
    return m_mean;
}

//=============================================================================================================

const MatrixXd& RecursiveCovariance::scatter() const noexcept MNE_NONBLOCKING
{
    return m_scatter;
}

//=============================================================================================================

MatrixXd RecursiveCovariance::covariance() const
{
    const double dof = degrees_of_freedom();
    if (dof <= 0.0) {
        return {};
    }
    return MatrixXd(m_scatter.selfadjointView<Lower>()) / dof;
}
