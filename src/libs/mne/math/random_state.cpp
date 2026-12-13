//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     random_state.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the RandomState class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "random_state.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <numeric>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RandomState::RandomState(std::uint32_t seed)
: m_engine(seed)
{
}

//=============================================================================================================

double RandomState::random_sample()
{
    // numpy's mt19937_next_double: 27 and 26 bits of two outputs
    const auto a = static_cast<std::uint32_t>(m_engine()) >> 5;
    const auto b = static_cast<std::uint32_t>(m_engine()) >> 6;
    return (static_cast<double>(a) * 67108864.0 + static_cast<double>(b)) / 9007199254740992.0;
}

//=============================================================================================================

double RandomState::standard_normal()
{
    // numpy's legacy_gauss
    if (m_hasGauss) {
        m_hasGauss = false;
        return m_gauss;
    }
    double x1 = 0.0;
    double x2 = 0.0;
    double r2 = 0.0;
    do {
        x1 = 2.0 * random_sample() - 1.0;
        x2 = 2.0 * random_sample() - 1.0;
        r2 = x1 * x1 + x2 * x2;
    } while (r2 >= 1.0 || r2 == 0.0);
    const double f = std::sqrt(-2.0 * std::log(r2) / r2);
    m_gauss = f * x1;
    m_hasGauss = true;
    return f * x2;
}

//=============================================================================================================

Eigen::VectorXd RandomState::uniform(double low, double high, Index size)
{
    Eigen::VectorXd values(size);
    for (Index i = 0; i < size; ++i) {
        values(i) = low + (high - low) * random_sample();
    }
    return values;
}

//=============================================================================================================

Eigen::MatrixXd RandomState::normal(Index rows, Index cols)
{
    Eigen::MatrixXd values(rows, cols);
    for (Index r = 0; r < rows; ++r) {
        for (Index c = 0; c < cols; ++c) {
            values(r, c) = standard_normal();
        }
    }
    return values;
}

//=============================================================================================================

std::vector<Index> RandomState::random_permutation(Index n)
{
    const Eigen::VectorXd keys = uniform(0.0, 1.0, n);
    std::vector<Index> order(static_cast<std::size_t>(n));
    std::iota(order.begin(), order.end(), Index(0));
    std::ranges::sort(order, [&keys](Index a, Index b) { return keys(a) < keys(b); });
    return order;
}
