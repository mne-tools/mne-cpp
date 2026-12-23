//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     warp.h
 * @author   Jana Kiesel <jana.kiesel@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     November 2015
 * @brief    Thin-plate-spline 3-D warp from landmark correspondences.
 *
 * @ref mne::Warp implements Bookstein's thin-plate spline (TPS), the
 * minimum-bending-energy interpolant that maps an @c n×3 set of source
 * landmarks exactly onto an @c n×3 set of destination landmarks and
 * extends smoothly to the rest of @c R^3. It is mne-cpp's reference
 * tool for non-rigid registration of EEG electrodes and MEG digitiser
 * points onto a subject MRI scalp, and for warping a template mesh
 * (cortex, head surface) into the geometry of an individual subject.
 *
 * The warp evaluates as
 * @f$f(\mathbf{x}) = A\mathbf{x} + \mathbf{t} + \sum_i w_i\,U(\|\mathbf{x}-\mathbf{p}_i\|)@f$
 * with @f$U(r) = r@f$ for 3-D. Fitting requires one @c (n+4)×(n+4)
 * linear solve; evaluation at @c m points is then
 * @c O(m*n + m). The class is also a wrapper around a tiny landmark
 * file reader (@ref mne::Warp::readsLm "readsLm") so calibration data shipped as plain text
 * can be ingested without extra glue.
 *
 * Reference: Bookstein (1989) "Principal Warps: Thin-Plate Splines and
 * the Decomposition of Deformations".
 */

#ifndef WARP_H
#define WARP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "math_global.h"
#include "matrix.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * A 3-D thin-plate spline maps corresponding source landmarks onto destination
 * landmarks. For a unique fit, use distinct, non-coplanar source landmarks.
 * Each row is an (x, y, z) point. Supply vertices in the frame and units of
 * the source landmarks. Results use the destination frame and units; no
 * implicit frame or unit conversion is applied.
 *
 * @brief Thin-plate-spline 3-D warp fitted from landmark correspondences.
 *
 * @snippet ex_math/main.cpp warp_calculate
 */
class MATHSHARED_EXPORT Warp
{
public:
    //=========================================================================================================
    /**
     * Fit the spline and map a set of vertices.
     *
     * @param[in] source       n × 3 source landmarks.
     * @param[in] destination  n × 3 destination landmarks in matching row order.
     * @param[in] vertices     m × 3 source vertices.
     * @return An independent m × 3 matrix of destination vertices.
     * @throws std::invalid_argument if the point sets lack three columns or landmark counts differ.
     * @since 3.0.0
     */
    Matrix<float> calculate(MatrixView<const float> source, MatrixView<const float> destination, MatrixView<const float> vertices);

    //=========================================================================================================
    /**
     * Fit once and warp multiple vertex sets.
     *
     * @param[in] source        n × 3 source landmarks.
     * @param[in] destination   n × 3 destination landmarks in matching row order.
     * @param[in,out] surfaces  Source vertex matrices, each with three columns, replaced by their warped coordinates.
     * @throws std::invalid_argument for incompatible dimensions, before changing any surface.
     * @since 3.0.0
     */
    void calculate(MatrixView<const float> source, MatrixView<const float> destination, std::vector<Matrix<float>>& surfaces);

    //=========================================================================================================
    /**
     * Read electrode positions without rescaling or changing the coordinate frame.
     *
     * @param[in] electrodeFileName Text file with a count at the end of the first line and x, y, z at the end of each subsequent line.
     * @return One row per declared electrode (missing rows are zero), or an empty matrix if the file cannot be opened or is empty.
     * @throws std::out_of_range if more electrodes are provided than declared or required fields are missing.
     * @throws std::invalid_argument if a required field is not numeric.
     * @since 3.0.0
     */
    Matrix<float> readsLm(const std::string& electrodeFileName);
};
} // NAMESPACE

#endif // WARP_H
