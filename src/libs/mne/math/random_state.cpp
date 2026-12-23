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

Vector<double> RandomState::uniform(double low, double high, std::size_t size)
{
    Vector<double> values(size);
    for (auto& value : values.view()) {
        value = low + (high - low) * random_sample();
    }
    return values;
}

//=============================================================================================================

Matrix<double> RandomState::normal(std::size_t rows, std::size_t cols)
{
    Matrix<double> values(rows, cols);
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < cols; ++c) {
            values[r, c] = standard_normal();
        }
    }
    return values;
}

//=============================================================================================================

std::vector<std::ptrdiff_t> RandomState::random_permutation(std::size_t n)
{
    const auto keys = uniform(0.0, 1.0, n);
    std::vector<std::ptrdiff_t> order(n);
    std::iota(order.begin(), order.end(), std::ptrdiff_t{0});
    std::ranges::sort(order, [&keys](std::size_t a, std::size_t b) { return keys[a] < keys[b]; });
    return order;
}
