//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     robust_scaler.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    RobustScaler: centres every channel on its median and scales it by its interquartile range.
 *
 * The statistics of @c sklearn.preprocessing.RobustScaler with its defaults, for data laid out as MNE-CPP holds it
 * (one channel per row, samples along the columns): what scikit-learn computes on the transposed matrix. The median
 * and the percentiles ignore NaN and interpolate linearly between order statistics, as numpy does.
 */

#ifndef ML_ROBUST_SCALER_H
#define ML_ROBUST_SCALER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ml_global.h"
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Fits the median (centre) and the interquartile range (scale) of every row and maps x to (x - centre) / scale, as
 * @c sklearn.preprocessing.RobustScaler does per feature. A scale below ten times the machine epsilon is replaced by
 * 1, so that a constant channel is only centred. Include <mne/math/matrix.h> for the owning transform results.
 *
 * @brief Median and interquartile-range scaling per channel, as scikit-learn's RobustScaler.
 *
 * @snippet ex_ubm_preprocessing/main.cpp robust_scaler_usage
 *
 * @since 3.0.0
 */
class MLSHARED_EXPORT RobustScaler
{
public:
    //=========================================================================================================
    /**
     * @param[in] lowerPercentile   Lower percentile of the range, in percent (scikit-learn's default 25).
     * @param[in] upperPercentile   Upper percentile of the range, in percent (scikit-learn's default 75).
     *
     * @since 3.0.0
     */
    explicit RobustScaler(double lowerPercentile = 25.0, double upperPercentile = 75.0);

    //=========================================================================================================
    /**
     * Fits the centre and scale of every row of @p data.
     *
     * @param[in] data   Channels x samples. A row of NaN only gets a NaN centre and scale.
     *
     * @since 3.0.0
     */
    void fit(MatrixView<const double> data);

    //=========================================================================================================
    /**
     * @param[in] data   Channels x samples, with the rows of the fitted data.
     *
     * @return (data - centre) / scale, row by row; @p data unchanged if its row count differs from the fit.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Matrix<double> transform(MatrixView<const double> data) const;

    //=========================================================================================================
    /**
     * Fits the statistics of @p data and scales it.
     *
     * @param[in] data   Channels x samples.
     *
     * @return The scaled data.
     *
     * @since 3.0.0
     */
    [[nodiscard]] Matrix<double> fitTransform(MatrixView<const double> data);

    /** @return Channel medians, borrowed until the next fit or destruction. @since 3.0.0 */
    [[nodiscard]] VectorView<const double> center() const& noexcept;
    VectorView<const double> center() const&& = delete;

    /** @return Channel scales (1 for near-zero IQR), borrowed until the next fit or destruction. @since 3.0.0 */
    [[nodiscard]] VectorView<const double> scale() const& noexcept;
    VectorView<const double> scale() const&& = delete;

    //=========================================================================================================
    /**
     * @param[in] values       The values, NaN ignored; reordered.
     * @param[in] percentile   The percentile, 0 to 100.
     *
     * @return The percentile with linear interpolation between order statistics, as numpy.nanpercentile; NaN
     *         without a finite value.
     *
     * @since 3.0.0
     */
    static double percentile(VectorView<double> values, double percentile);

private:
    double m_lowerPercentile;
    double m_upperPercentile;
    std::vector<double> m_center; /**< Median of every row. */
    std::vector<double> m_scale;  /**< Interquartile range of every row. */
};

} // namespace mne

#endif // ML_ROBUST_SCALER_H
