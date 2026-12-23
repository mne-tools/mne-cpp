//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     robust_scaler.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of RobustScaler.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "robust_scaler.h"
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Compact the non-NaN values into a sorted prefix of the scratch buffer. */
VectorView<const double> sort_finite(VectorView<double> values)
{
    const auto end = std::remove_if(values.begin(), values.end(), [](double v) { return std::isnan(v); });
    std::sort(values.begin(), end);
    return {values.begin(), end};
}

/** Linear interpolation as numpy's _lerp, exact at both ends. */
double lerp(double a, double b, double t)
{
    const double diff = b - a;
    return t >= 0.5 ? b - diff * (1.0 - t) : a + diff * t;
}

/** The percentile @p q of the sorted values (numpy's "linear" method). */
double sorted_percentile(VectorView<const double> sorted, double q)
{
    const auto n = sorted.size();
    if (n == 0) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    const double virtualIndex = q / 100.0 * static_cast<double>(n - 1);
    const auto previous = static_cast<std::size_t>(std::clamp(std::floor(virtualIndex), 0.0, static_cast<double>(n - 1)));
    const auto next = std::min(previous + 1, n - 1);
    return lerp(sorted[previous], sorted[next], virtualIndex - static_cast<double>(previous));
}

/** The median of the sorted values, the mean of the two middle ones for even n (numpy.median). */
double sorted_median(VectorView<const double> sorted)
{
    const auto n = sorted.size();
    if (n == 0) {
        return std::numeric_limits<double>::quiet_NaN();
    }
    return n % 2 == 1 ? sorted[n / 2] : (sorted[n / 2 - 1] + sorted[n / 2]) / 2.0;
}

} // namespace

//=============================================================================================================
// MEMBER METHODS
//=============================================================================================================

RobustScaler::RobustScaler(double lowerPercentile, double upperPercentile)
: m_lowerPercentile(lowerPercentile)
, m_upperPercentile(upperPercentile)
{
}

//=============================================================================================================

void RobustScaler::fit(MatrixView<const double> data)
{
    m_center.resize(data.extent(0));
    m_scale.resize(data.extent(0));
    std::vector<double> row(data.extent(1));
    for (std::size_t r = 0; r < data.extent(0); ++r) {
        for (std::size_t c = 0; c < data.extent(1); ++c) {
            row[c] = data[r, c];
        }
        const auto sorted = sort_finite(row);
        m_center[r] = sorted_median(sorted);
        const double scale = sorted_percentile(sorted, m_upperPercentile) - sorted_percentile(sorted, m_lowerPercentile);
        // sklearn's _handle_zeros_in_scale: almost constant rows are only centred
        m_scale[r] = scale < 10.0 * std::numeric_limits<double>::epsilon() ? 1.0 : scale;
    }
}

//=============================================================================================================

Matrix<double> RobustScaler::transform(MatrixView<const double> data) const
{
    Matrix<double> result(data.extent(0), data.extent(1));
    if (data.extent(0) != m_center.size()) {
        std::copy_n(data.data_handle(), data.size(), result.data_handle());
        return result;
    }
    for (std::size_t c = 0; c < data.extent(1); ++c) {
        for (std::size_t r = 0; r < data.extent(0); ++r) {
            result[r, c] = (data[r, c] - m_center[r]) / m_scale[r];
        }
    }
    return result;
}

//=============================================================================================================

Matrix<double> RobustScaler::fitTransform(MatrixView<const double> data)
{
    fit(data);
    return transform(data);
}

//=============================================================================================================

VectorView<const double> RobustScaler::center() const& noexcept
{
    return m_center;
}

//=============================================================================================================

VectorView<const double> RobustScaler::scale() const& noexcept
{
    return m_scale;
}

//=============================================================================================================

double RobustScaler::percentile(VectorView<double> values, double percentile)
{
    return sorted_percentile(sort_finite(values), percentile);
}
