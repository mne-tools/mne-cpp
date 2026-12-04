//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     coregistration.h
 * @author   Ruben Doerfel <doerfelruben@aol.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     July 2020
 * @brief    Coregistration of the head (digitizer) and MRI coordinate frames on a head surface.
 *
 * @ref mne::Coregistration holds the head surface of a subject and aligns digitizer data to it, as
 * mne.coreg.Coregistration does: the fiducial alignment with optional head scaling and outlier rejection, refined by
 * an iterative closest-point fit of the digitizer points to the surface (MNE-C mne_analyze), and the point-to-surface
 * ICP used by the coregistration tools: @c fitMatchedPoints aligns matched point pairs (e.g. fiducials),
 * @c discard3DPointOutliers drops points far from the surface, and @c performIcp projects each point onto the
 * nearest triangle (via @ref mne::SurfaceProjector), solves a rigid-body least squares with SVD and iterates until
 * convergence.
 */

#ifndef FWD_COREGISTRATION_H
#define FWD_COREGISTRATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>
#include <mne/fwd/bem/bem_surface.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <optional>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// mne FORWARD DECLARATIONS
//=============================================================================================================

class DigitizerData;
class SurfaceProjector;
class Transform;

//=============================================================================================================
/**
 * Coregistration of digitizer data with the head surface of a subject (mne.coreg.Coregistration).
 *
 * @brief Aligns the head and MRI coordinate frames on a head surface.
 *
 * @snippet ex_bem_source_spaces/main.cpp mne_icp_usage
 *
 * @since 3.0.0
 */
class FWDSHARED_EXPORT Coregistration
{
public:
    //=========================================================================================================
    /**
     * Constructs the coregistration on a head surface and completes its triangle and neighbourhood geometry for the
     * closest-point searches, as MNE-C does when it loads a BEM surface for the alignment.
     *
     * @param[in] head  The head (scalp) surface in MRI coordinates, e.g. the FIFFV_BEM_SURF_ID_HEAD surface of a
     *                  BEMSurfaceSet.
     *
     * @since 3.0.0
     */
    explicit Coregistration(const BEMSurface& head);

    //=========================================================================================================
    /**
     * @return The head surface, scaled if align_fiducials() scaled the head.
     *
     * @since 3.0.0
     */
    const BEMSurface& head() const
    {
        return m_head;
    }

    //=========================================================================================================
    /**
     * Align MEG and MRI coordinate systems using fiducial points and ICP.
     *
     * @param[in, out] head_dig    MEG digitizer data (transformed in-place).
     * @param[in]      mri_dig     MRI digitizer data with fiducial locations.
     * @param[in]      niter       Number of ICP iterations.
     * @param[in]      scale_head  If non-zero, scale the head surface to match digitizer.
     * @param[in]      omit_dist   Discard digitizer points farther than this from the surface (m).
     * @param[out]     scales      Receives the per-axis scale factors applied.
     *
     * @return OK (0) on success, FAIL (-1) on error.
     *
     * @since 3.0.0
     */
    int align_fiducials(mne::DigitizerData& head_dig,
                        const mne::DigitizerData& mri_dig,
                        int niter,
                        int scale_head,
                        float omit_dist,
                        Eigen::Vector3f& scales);

    //=========================================================================================================
    /**
     * Compute a uniform head scale factor by fitting spheres.
     *
     * @param[in]  dig      Digitizer data; points with positive z are used for the sphere fit.
     * @param[in]  mri_fid  MRI fiducial locations (LPA, nasion, RPA rows), in m.
     * @param[out] scales   Receives the per-axis scale factors (all set to 1 if a sphere fit fails).
     *
     * @since 3.0.0
     */
    void get_head_scale(mne::DigitizerData& dig,
                        const Eigen::Matrix<float, 3, 3, Eigen::RowMajor>& mri_fid,
                        Eigen::Vector3f& scales) const;

    //=========================================================================================================
    /**
     * Mark digitizer points whose distance to the head surface exceeds maxdist.
     *
     * @param[in, out] d        Digitizer data; its discard flags and distances are updated.
     * @param[in]      maxdist  Maximum allowed distance to the surface, in m; cardinal and HPI points are never discarded.
     *
     * @return Number of points discarded.
     *
     * @since 3.0.0
     */
    int discard_outlier_digitizer_points(mne::DigitizerData& d,
                                         float maxdist) const;

    //=========================================================================================================
    /**
     * Compute the distance from each active digitizer point to the head surface.
     *
     * @param[in, out] dig        Digitizer data; dist, closest and closest_point are updated.
     * @param[in]      do_all     If true, include inactive and discarded points.
     * @param[in]      do_approx  If true, start the closest-point search from the previously found triangles.
     *
     * @since 3.0.0
     */
    void calculate_digitizer_distances(mne::DigitizerData& dig,
                                       bool do_all,
                                       bool do_approx) const;

    //=========================================================================================================
    /**
     * Perform one iteration of ICP-like alignment.
     *
     * @param[in, out] dig            Digitizer data; head_mri_t_adj and distances are updated.
     * @param[in]      nasion_weight  Weight of the nasion point in the Procrustes fit.
     * @param[in]      nasion_mri     Optional fixed MRI location of the nasion, in m.
     * @param[in]      last_step      Non-zero if this is the final iteration (enables exact distances).
     *
     * @return OK (0) on success, FAIL (-1) if no adjustable transform exists, fewer than 3 points are active, or the
     *         fit fails.
     *
     * @since 3.0.0
     */
    int iterate_alignment_once(mne::DigitizerData& dig,
                               int nasion_weight,
                               const std::optional<Eigen::Vector3f>& nasion_mri,
                               int last_step) const;

    //=========================================================================================================
    /**
     * Compute the RMS distance from active digitizer points to the head surface.
     *
     * @param[in, out] dig  Digitizer data; distances are recomputed if not valid.
     *
     * @return RMS distance of the active, non-discarded points, in m.
     *
     * @since 3.0.0
     */
    float rms_digitizer_distance(mne::DigitizerData& dig) const;

    //=========================================================================================================
    /**
     * Scale all vertex positions of the head surface.
     *
     * @param[in] scales  Per-axis scale factors (x, y, z).
     *
     * @since 3.0.0
     */
    void scale(const Eigen::Vector3f& scales);

    //=========================================================================================================
    /**
     * The ICP algorithm to register a point cloud with a surface.
     *
     * @param[in] mneSurfacePoints    The SurfaceProjector object that contains the surface triangles etc. (To).
     * @param[in] matPointCloud       The point cloud to be registered (From).
     * @param[in, out] transFromTo    The forward transformation matrix. It can contain an initial transformation (e.g. from fiducial alignment).
     * @param[in, out] fRMSE         The resulting Root-Mean-Square-Error in m.
     * @param[in] bScale              Whether to apply scaling or not. Should be false for matching data sets, defaults to false.
     * @param[in] iMaxIter            The maximum number of iterations for the ICP algorithm, defaults to 20.
     * @param[in] fTol                The convergence tolerance, defaults to 0.001.
     * @param[in] vecWeights          The weights to apply, defaults to none (all points weigh the same).
     *
     * @return Whether the registration was successful.
     *
     * @since 3.0.0
     */
    static bool performIcp(const std::shared_ptr<mne::SurfaceProjector>& mneSurfacePoints,
                           const Eigen::MatrixXf& matPointCloud,
                           mne::Transform& transFromTo,
                           float& fRMSE,
                           bool bScale = false,
                           int iMaxIter = 20,
                           float fTol = 0.001f,
                           const Eigen::VectorXf& vecWeights = Eigen::VectorXf());

    //=========================================================================================================
    /**
     * Corresponding point set registration using quaternions.
     *
     * @param[in] matSrcPoint         The source point set.
     * @param[in] matDstPoint         The destination point set.
     * @param[in, out] matTrans       The forward transformation matrix.
     * @param[in, out] fScale         The scaling parameter, defaults to 1.0.
     * @param[in] bScale              Whether to apply scaling or not. Should be false for matching data sets, defaults to false.
     * @param[in] vecWeights          The weights to apply, defaults to none (all points weigh the same).
     *
     * @return Whether the matching was successful.
     *
     * @since 3.0.0
     */
    static bool fitMatchedPoints(const Eigen::MatrixXf& matSrcPoint,
                                 const Eigen::MatrixXf& matDstPoint,
                                 Eigen::Matrix4f& matTrans,
                                 float fScale = 1.0,
                                 bool bScale = false,
                                 const Eigen::VectorXf& vecWeights = Eigen::VectorXf());

    //=========================================================================================================
    /**
     * Discard outliers compared to a given 3D surface.
     *
     * @param[in] mneSurfacePoints    The SurfaceProjector object that contains the surface triangles etc. (To).
     * @param[in] matPointCloud       The point cloud to be registered (From).
     * @param[in] transFromTo         The forward transformation matrix.
     * @param[out] vecTake            The index of taken digitizers.
     * @param[out] matTakePoint       The digitizer points to take.
     * @param[in] fMaxDist            The maximum distance to the surface in mm, defaults to 0 mm.
     *
     * @return Whether the discarding was successful.
     *
     * @since 3.0.0
     */
    static bool discard3DPointOutliers(const std::shared_ptr<mne::SurfaceProjector>& mneSurfacePoints,
                                       const Eigen::MatrixXf& matPointCloud,
                                       const mne::Transform& transFromTo,
                                       Eigen::VectorXi& vecTake,
                                       Eigen::MatrixXf& matTakePoint,
                                       float fMaxDist = 0.0);

private:
    BEMSurface m_head; /**< The head surface with its MNE-C triangle and neighbourhood geometry. */
};

} // namespace mne

#endif // FWD_COREGISTRATION_H
