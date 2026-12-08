//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_surface_mapping.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Places the values of the sources of a source space, clustered or not, on a cortical surface.
 *
 * @ref mne::viz::map_source_values "map_source_values" is the one way to put a source estimate, a sensitivity
 * or any other value per source on a FreeSurfer surface of the same subject: the sources of the surface's
 * hemisphere stand on their vertices (a clustered source space, whose vertno holds label ids, on the vertices of
 * each cluster), and @ref mne::viz::spread_over_surface "spread_over_surface" spreads their values over the
 * mesh as @ref mne::viz::SurfaceSpread chooses; @ref mne::viz::source_value_matrix "source_value_matrix" is the same
 * mapping as a sparse matrix, which the brain view applies to every sample. The white, pial, inflated and orig surfaces of a hemisphere share
 * their vertex indices, so any of them can be used. Input that does not fit together - a surface of another size
 * than the source space, a vertex off the mesh, a cluster without vertices, a missing hemisphere - is an error,
 * not an empty patch on the cortex.
 */

#ifndef VIZ_SOURCE_SURFACE_MAPPING_H
#define VIZ_SOURCE_SURFACE_MAPPING_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class FreeSurferSurface;
class SourceSpaces;
} // namespace mne

namespace mne::viz
{

//=============================================================================================================
/**
 * How the values of sources spread from their vertices over the surface.
 *
 * @since 3.0.0
 */
enum class SurfaceSpreadMethod
{
    FillThenSmooth,     /**< Every vertex without a value takes the mean of its neighbours that have one, step by step until all connected vertices have one, as the smoothing steps of mne_render; then SurfaceSpread::steps rounds of averaging over the neighbours. */
    NearestWithinReach, /**< Every vertex within SurfaceSpread::reach of a source, along the edges of the mesh, takes the value of the nearest source; then SurfaceSpread::steps rounds of averaging over the neighbours within reach. */
    Grow                /**< SurfaceSpread::steps times, every vertex without a value next to one with a value takes it; for regions rather than values, no averaging. */
};

//=============================================================================================================
/**
 * How values of sources spread over a surface; made by fill_then_smooth(), nearest_within() or grow().
 *
 * @brief Spreading of source values over a surface.
 *
 * @snippet ex_clustered_inverse_mne/main.cpp map_source_values_usage
 *
 * @since 3.0.0
 */
struct SurfaceSpread
{
    SurfaceSpreadMethod method = SurfaceSpreadMethod::FillThenSmooth; /**< How the values spread. */
    float reach = 0.0f;                                               /**< Largest distance from a source along the mesh in m, for NearestWithinReach. */
    int steps = 5;                                                    /**< Averaging rounds for FillThenSmooth and NearestWithinReach, growing steps for Grow. */

    /**
     * @param[in] smoothing   Rounds of averaging over the neighbours after every connected vertex has a value.
     *
     * @return Spreading over the whole connected mesh, as mne_render.
     */
    static constexpr SurfaceSpread fill_then_smooth(int smoothing = 5)
    {
        return {SurfaceSpreadMethod::FillThenSmooth, 0.0f, smoothing};
    }

    /**
     * @param[in] reach       Largest distance from a source along the edges of the mesh, in m.
     * @param[in] smoothing   Rounds of averaging over the neighbours within reach.
     *
     * @return Spreading to the vertices within @p reach, each taking the value of its nearest source.
     */
    static constexpr SurfaceSpread nearest_within(float reach, int smoothing)
    {
        return {SurfaceSpreadMethod::NearestWithinReach, reach, smoothing};
    }

    /**
     * @param[in] steps   Number of growing steps, each one ring of neighbours.
     *
     * @return Growing of the sources' patches by @p steps rings of neighbours, keeping their values.
     */
    static constexpr SurfaceSpread grow(int steps)
    {
        return {SurfaceSpreadMethod::Grow, 0.0f, steps};
    }
};

//=============================================================================================================
/**
 * Spreads values given on groups of vertices over a surface: the vertices of each group take its value (a vertex
 * in several groups the value of the last), then the value spreads as @p spread chooses.
 *
 * @param[in] surface    The surface.
 * @param[in] vertices   The vertices of each group, rows of the surface's rr.
 * @param[in] values     One value per group.
 * @param[in] spread     How the values spread over the mesh.
 *
 * @return One value per vertex of the surface, 0 where no group reaches; ErrorCode::InvalidArgument for a surface
 *         without vertices, as many groups as values, an empty group, a vertex that is not on the surface or a
 *         spreading with a negative number of steps or, for NearestWithinReach, no reach.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT mne::Expected<Eigen::VectorXf> spread_over_surface(const mne::FreeSurferSurface& surface,
                                                                    const std::vector<Eigen::VectorXi>& vertices,
                                                                    const Eigen::VectorXd& values,
                                                                    const SurfaceSpread& spread = {});

//=============================================================================================================
/**
 * Places the values of the sources of a source space on a surface of the same subject: the sources of the
 * surface's hemisphere stand on their vertices, those of their clusters for a clustered source space (whose vertno
 * holds label ids, not vertices), and their values spread over the mesh as @p spread chooses.
 *
 * @param[in] surface   A surface of one hemisphere (white, pial, inflated, orig: they share their vertices).
 * @param[in] src       The source spaces the values belong to, clustered or not.
 * @param[in] values    One value per source of @p src, the sources of its first source space first, as the rows of
 *                      a source estimate on @p src.
 * @param[in] spread    How the values spread over the mesh.
 *
 * @return One value per vertex of the surface, 0 where no source reaches; ErrorCode::InvalidArgument if @p src has
 *         no source space of the surface's hemisphere, the surface has another number of vertices than that
 *         source space, there are not as many values as sources, or a source has no vertex on the surface.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT mne::Expected<Eigen::VectorXf> map_source_values(const mne::FreeSurferSurface& surface,
                                                                  const mne::SourceSpaces& src,
                                                                  const Eigen::VectorXd& values,
                                                                  const SurfaceSpread& spread = {});

//=============================================================================================================
/**
 * The matrix of map_source_values() on a surface: the spreadings are linear in the values, so that the values on the
 * surface are this matrix times the values of the sources of the surface's hemisphere. The brain view multiplies it
 * with each sample of an estimate, so that it shows the estimate as map_source_values() and the figures place it.
 *
 * @param[in] surface   A surface of one hemisphere.
 * @param[in] src       The source spaces, clustered or not.
 * @param[in] spread    How the values spread over the mesh.
 *
 * @return A sparse matrix of one row per vertex and one column per source of the surface's hemisphere; equal to
 *         map_source_values() up to the rounding of float sums. The errors of map_source_values().
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT mne::Expected<Eigen::SparseMatrix<float>> source_value_matrix(const mne::FreeSurferSurface& surface,
                                                                               const mne::SourceSpaces& src,
                                                                               const SurfaceSpread& spread = {});

//=============================================================================================================
/**
 * source_value_matrix() for a mesh given by its vertices and triangles, such as a BrainSurface.
 *
 * @param[in] rr       Vertex positions, in m (any frame: only distances along the mesh count).
 * @param[in] tris     Three vertex indices per triangle.
 * @param[in] hemi     Hemisphere of the mesh, 0 for left, 1 for right.
 * @param[in] src      The source spaces, clustered or not.
 * @param[in] spread   How the values spread over the mesh.
 *
 * @return The matrix; also ErrorCode::InvalidArgument for a triangle of vertices the mesh does not have.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT mne::Expected<Eigen::SparseMatrix<float>> source_value_matrix(const Eigen::MatrixX3f& rr,
                                                                               const Eigen::MatrixX3i& tris,
                                                                               int hemi,
                                                                               const mne::SourceSpaces& src,
                                                                               const SurfaceSpread& spread = {});

} // namespace mne::viz

#endif // VIZ_SOURCE_SURFACE_MAPPING_H
