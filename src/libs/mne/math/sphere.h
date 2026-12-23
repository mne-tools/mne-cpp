//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     sphere.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     April 2016
 * @brief    Best-fit sphere from a 3-D point cloud with closed-form and Nelder–Mead solvers.
 *
 * @ref mne::Sphere fits a single sphere
 * @f$(\mathbf{c}, r)@f$ to an @c n×3 point cloud and is the geometric
 * primitive used to build the spherical head models consumed by
 * mne_fwd's BEM solvers and by mne_inv's depth weighting. Two solvers
 * are provided: a closed-form algebraic fit due to Alan Jennings
 * (University of Dayton) that solves a single linear system in
 * @c O(n) and returns the algebraic best fit in one shot, and a
 * Nelder–Mead refinement (@ref mne::Sphere::fit_sphere_simplex "fit_sphere_simplex") that minimises the
 * geometric residual @f$\sum_i (\|\mathbf{p}_i - \mathbf{c}\| - r)^2@f$
 * via @ref mne::SimplexAlgorithm and is more robust on noisy
 * digitiser data where the algebraic fit is biased toward outliers.
 *
 * The class itself is a lightweight value type carrying @c (center, radius);
 * the fit routines are static factories so the same object layout is
 * shared between MRI head-shape extraction, HPI coil fitting and the
 * spherical-shell BEM construction in mne_fwd.
 */

#ifndef SPHERE_H
#define SPHERE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "math_global.h"
#include "matrix.h"

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Best-fit sphere primitive carrying centre and radius, with static
 * factories for the closed-form algebraic fit (Jennings) and the
 * Nelder–Mead geometric-residual refinement. Used to build spherical
 * head models, fit HPI coils and digitiser scalps.
 *
 * @brief 3-D sphere value type with algebraic and Nelder–Mead best-fit factories.
 *
 * @snippet ex_math/main.cpp sphere_fit
 */
class MATHSHARED_EXPORT Sphere
{
public:
    //=========================================================================================================
    /**
     * Constructs a sphere.
     *
     * @param[in] center     The sphere's center.
     * @param[in] radius     The sphere's radius.
     * @since 3.0.0
     */
    Sphere(const Vec3<float>& center, float radius);

    //=========================================================================================================
    /**
     * Algebraic fit by Alan Jennings, University of Dayton. Rank-deficient clouds
     * need not determine a unique sphere; the solver still returns its solution.
     *
     * @param[in] points     Borrowed n × 3 matrix with contiguous x, y, z columns.
     *
     * @return The fitted sphere, or a zero sphere for empty input or a column count other than three.
     * @since 3.0.0
     */
    static Sphere fit_sphere(MatrixView<const float> points);

    //=========================================================================================================
    /**
     * Fits a sphere by Nelder–Mead minimization.
     *
     * @param[in] points         Borrowed n × 3 matrix with contiguous x, y, z columns.
     * @param[in] simplex_size   The simplex size.
     *
     * @return The fitted sphere, or a zero sphere if fit_sphere_to_points() fails.
     * @since 3.0.0
     */
    static Sphere fit_sphere_simplex(MatrixView<const float> points, double simplex_size = 2e-2);

    //=========================================================================================================
    /**
     * The center of the sphere.
     *
     * @return reference to the sphere's center.
     * @since 3.0.0
     */
    Vec3<float>& center()
    {
        return m_center;
    }

    //=========================================================================================================
    /**
     * The center of the sphere.
     *
     * @return the sphere's center.
     * @since 3.0.0
     */
    const Vec3<float>& center() const
    {
        return m_center;
    }

    //=========================================================================================================
    /**
     * The radius of the sphere.
     *
     * @return reference to the sphere's radius.
     */
    float& radius()
    {
        return m_r;
    }

    //=========================================================================================================
    /**
     * The radius of the sphere.
     *
     * @return the sphere's radius.
     */
    float radius() const
    {
        return m_r;
    }

    //=========================================================================================================
    /**
     * Fits a sphere by Nelder–Mead minimization starting at the centroid.
     * On failure both outputs are unchanged.
     *
     * @param[in] rr             Borrowed n × 3 matrix with contiguous x, y, z columns.
     * @param[in] simplex_size   Initial simplex step in the units of the coordinates.
     * @param[out] r0            Center in x, y, z order.
     * @param[out] R             Radius.
     *
     * @return False for empty input, a column count other than three or failure to converge.
     * @since 3.0.0
     */
    static bool fit_sphere_to_points(MatrixView<const float> rr, float simplex_size, Vec3<float>& r0, float& R);

    //=========================================================================================================
    /**
     * Fits a sphere to separately stored rows using the same simplex fit.
     *
     * @param[in] rr             Pointers to rows of three coordinates each.
     * @param[in] np             Number of rows.
     * @param[in] simplex_size   Initial simplex step in the units of the coordinates.
     * @param[out] r0            Three center coordinates in x, y, z order.
     * @param[out] R             Radius.
     *
     * @return False for null pointers, a nonpositive row count or failure to converge. Outputs are unchanged on failure.
     */
    static bool fit_sphere_to_points(float** rr, int np, float simplex_size, float* r0, float* R);

private:
    Vec3<float> m_center; /**< Sphere's center. */
    float m_r;            /**< Sphere's radius. */
};
} // NAMESPACE

#endif // SPHERE_H
