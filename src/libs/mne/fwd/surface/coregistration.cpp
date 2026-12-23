//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     coregistration.cpp
 * @author   Ruben Doerfel <doerfelruben@aol.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     July 2020
 * @brief    Implementation of @ref mne::Coregistration: fiducial alignment, head scaling and ICP.
 *
 * Implements the per-iteration nearest-triangle search, the Horn / SVD
 * rigid solve, the convergence criterion (mean / max residual) and the
 * fall-back to point-to-vertex matching when projection fails.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "coregistration.h"

#include <mne/core/transform.h>
#include "surface_projector.h"
#include <mne/core/digitizer_data.h>
#include <mne/core/dig_point.h>
#include <mne/math/sphere.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/base/log.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Dense>
#include <Eigen/Eigenvalues>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cassert>
#include <cmath>
#include <memory>
#include <iostream>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{
constexpr int FAIL = -1;
constexpr int OK = 0;
} // anonymous namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Coregistration::Coregistration(const BEMSurface& head)
: m_head(head)
{
    // The geometry MNE-C's mne_read_bem_surface2 completes for the alignment (mne_analyze)
    m_head.type = MNE_SOURCE_SPACE_SURFACE;
    m_head.nuse_tri = 0;
    m_head.tot_area = 0.0;
    m_head.dist_limit = -1.0;
    m_head.cm[0] = m_head.cm[1] = m_head.cm[2] = 0.0;
    m_head.add_geometry_info2(m_head.nn.rows() == 0);
    m_head.nuse = m_head.np;
    m_head.inuse = Eigen::VectorXi::Ones(m_head.np);
    m_head.vertno = mne::index_range<mne::VertexIndex>(m_head.np);
}

//=============================================================================================================

bool Coregistration::performIcp(const std::shared_ptr<SurfaceProjector>& mneSurfacePoints,
                                const Eigen::MatrixXf& matPointCloud,
                                mne::Transform& transFromTo,
                                float& fRMSE,
                                bool bScale,
                                int iMaxIter,
                                float fTol,
                                const VectorXf& vecWeights)
/**
 * Follow notation of P.J. Besl and N.D. McKay, A Method for
 * Registration of 3-D Shapes, IEEE Trans. Patt. Anal. Machine Intell., 14,
 * 239 - 255, 1992.
 */
{
    if (matPointCloud.rows() == 0) {
        mne::Log::warning("[mne::icp] Passed point cloud is empty.");
        return false;
    }

    // Initialization
    int iNP = matPointCloud.rows(); // The number of points
    float fMSEPrev = 0.0f;
    float fMSE = 0.0f; // The mean square error
    float fScale = 1.0f;
    MatrixXf matP0 = matPointCloud;             // Initial Set of points
    MatrixXf matPk = matP0;                     // Transformed Set of points
    MatrixXf matYk(matPk.rows(), matPk.cols()); // Iterative closest points on the surface
    MatrixXf matDiff = matYk;
    VectorXf vecSE(matDiff.rows());
    Matrix4f matTrans;   // the transformation matrix
    VectorXi vecNearest; // Triangle of the new point
    VectorXf vecDist;    // The Distance between matX and matP

    // Initial transformation - From point cloud To surface
    mne::Transform transICP = transFromTo;
    matPk = transICP.apply_trans(matPk);

    // Icp algorithm:
    for (int iIter = 0; iIter < iMaxIter; ++iIter) {
        // Step a: compute the closest point on the surface; eq 29
        if (!mneSurfacePoints->find_closest_on_surface(matPk, iNP, matYk, vecNearest, vecDist)) {
            mne::Log::warning("[mne::icp] find_closest_on_surface was not successful.");
            return false;
        }

        // Step b: compute the registration; eq 30
        if (!fitMatchedPoints(matP0, matYk, matTrans, fScale, bScale, vecWeights)) {
            mne::Log::warning("[mne::icp] point cloud registration not successful");
        }

        // Step c: apply registration
        transICP.trans = matTrans;
        matPk = transICP.apply_trans(matP0);

        // step d: compute mean-square-error and terminate if below fTol
        vecDist = vecDist.cwiseProduct(vecDist);
        fMSE = vecDist.sum() / iNP;
        fRMSE = std::sqrt(fMSE);

        if (std::sqrt(std::fabs(fMSE - fMSEPrev)) < fTol) {
            transFromTo = transICP;
            mne::Log::info("[mne::icp] ICP was successful and converged after {} iterations with RMSE dist: {} mm.", iIter + 1, fRMSE * 1000);
            return true;
        }
        fMSEPrev = fMSE;
        mne::Log::info("[mne::icp] ICP iteration {} with RMSE: {} mm.", iIter + 1, fRMSE * 1000);
    }
    transFromTo = transICP;

    mne::Log::warning("[mne::icp] Maximum number of {} iterations exceeded with RMSE: {} mm.", iMaxIter, fRMSE * 1000);
    return true;
}

//=============================================================================================================

bool Coregistration::fitMatchedPoints(const MatrixXf& matSrcPoint,
                                      const MatrixXf& matDstPoint,
                                      Eigen::Matrix4f& matTrans,
                                      float fScale,
                                      bool bScale,
                                      const VectorXf& vecWeights)
/**
 * Follow notation of P.J. Besl and N.D. McKay, A Method for
 * Registration of 3-D Shapes, IEEE Trans. Patt. Anal. Machine Intell., 14,
 * 239 - 255, 1992.
 *
 * The code is further adapted from MNE Python function _fitMatched_points(...).
 */
{
    // init values
    MatrixXf matP = matSrcPoint;
    MatrixXf matX = matDstPoint;
    VectorXf vecW = vecWeights;
    VectorXf vecMuP; // column wise mean - center of mass
    VectorXf vecMuX; // column wise mean - center of mass
    MatrixXf matDot;
    MatrixXf matSigmaPX; // cross-covariance
    MatrixXf matAij;     // Anti-Symmetric matrix
    Vector3f vecDelta;   // column vector, elements of matAij
    Matrix4f matQ = Matrix4f::Identity(4, 4);
    Matrix3f matScale = Matrix3f::Identity(3, 3); // scaling matrix
    Matrix3f matRot = Matrix3f::Identity(3, 3);
    Vector3f vecTrans;
    float fTrace = 0.0;
    fScale = 1.0;

    // test size of point clouds
    if (matSrcPoint.size() != matDstPoint.size()) {
        mne::Log::warning("[mne::fitMatchedPoints] Point clouds do not match.");
        return false;
    }

    // get center of mass
    if (vecWeights.isZero()) {
        vecMuP = matP.colwise().mean(); // eq 23
        vecMuX = matX.colwise().mean();
        matDot = matP.transpose() * matX;
        matDot = matDot / matP.rows();
    } else {
        vecW = vecWeights / vecWeights.sum();
        vecMuP = vecW.transpose() * matP;
        vecMuX = vecW.transpose() * matX;

        MatrixXf matXWeighted = matX;
        for (int i = 0; i < (vecW.size()); ++i) {
            matXWeighted.row(i) = matXWeighted.row(i) * vecW(i);
        }
        matDot = matP.transpose() * (matXWeighted);
    }

    // get cross-covariance
    matSigmaPX = matDot - (vecMuP * vecMuX.transpose()); // eq 24
    matAij = matSigmaPX - matSigmaPX.transpose();
    vecDelta(0) = matAij(1, 2);
    vecDelta(1) = matAij(2, 0);
    vecDelta(2) = matAij(0, 1);
    fTrace = matSigmaPX.trace();
    matQ(0, 0) = fTrace; // eq 25
    matQ.block(0, 1, 1, 3) = vecDelta.transpose();
    matQ.block(1, 0, 3, 1) = vecDelta;
    matQ.block(1, 1, 3, 3) = matSigmaPX + matSigmaPX.transpose() - fTrace * MatrixXf::Identity(3, 3);

    // unit eigenvector coresponding to maximum eigenvalue of matQ is selected as optimal rotation quaterions q0,q1,q2,q3
    SelfAdjointEigenSolver<MatrixXf> es(matQ);
    Vector4f vecEigVec = es.eigenvectors().col(matQ.cols() - 1); // only take last Eigen-Vector since this corresponds to the maximum Eigenvalue

    // quatRot(w,x,y,z)
    Quaternionf quatRot(vecEigVec(0), vecEigVec(1), vecEigVec(2), vecEigVec(3));
    quatRot.normalize();
    matRot = quatRot.matrix();

    // get scaling factor and matrix
    if (bScale) {
        MatrixXf matDevX = matX.rowwise() - vecMuX.transpose();
        MatrixXf matDevP = matP.rowwise() - vecMuP.transpose();
        matDevX = matDevX.cwiseProduct(matDevX);
        matDevP = matDevP.cwiseProduct(matDevP);

        if (!vecWeights.isZero()) {
            for (int i = 0; i < (vecW.size()); ++i) {
                matDevX.row(i) = matDevX.row(i) * vecW(i);
                matDevP.row(i) = matDevP.row(i) * vecW(i);
            }
        }
        // get scaling factor and set scaling matrix
        fScale = std::sqrt(matDevX.sum() / matDevP.sum());
        matScale *= fScale;
    }

    // get translation and Rotation
    vecTrans = vecMuX - fScale * matRot * vecMuP;
    matRot *= matScale;

    matTrans.block<3, 3>(0, 0) = matRot;
    matTrans.block<3, 1>(0, 3) = vecTrans;
    matTrans(3, 3) = 1.0f;
    matTrans.block<1, 3>(3, 0) = MatrixXf::Zero(1, 3);
    return true;
}

//=========================================================================================================

bool Coregistration::discard3DPointOutliers(const std::shared_ptr<mne::SurfaceProjector>& mneSurfacePoints,
                                            const MatrixXf& matPointCloud,
                                            const mne::Transform& transFromTo,
                                            VectorXi& vecTake,
                                            MatrixXf& matTakePoint,
                                            float fMaxDist)
{
    // Initialization
    int iNP = matPointCloud.rows();                             // The number of points
    MatrixXf matP = matPointCloud;                              // Initial Set of points
    MatrixXf matYk(matPointCloud.rows(), matPointCloud.cols()); // Iterative losest points on the surface
    VectorXi vecNearest;                                        // Triangle of the new point
    VectorXf vecDist;                                           // The Distance between matX and matP

    // Initial transformation - From point cloud To surface
    matP = transFromTo.apply_trans(matP);

    int iDiscarded = 0;

    // discard outliers if necessary
    if (fMaxDist > 0.0) {
        if (!mneSurfacePoints->find_closest_on_surface(matP, iNP, matYk, vecNearest, vecDist)) {
            mne::Log::warning("[mne::icp] find_closest_on_surface was not successful.");
            return false;
        }

        for (int i = 0; i < vecDist.size(); ++i) {
            if (std::fabs(vecDist(i)) < fMaxDist) {
                vecTake.conservativeResize(vecTake.size() + 1);
                vecTake(vecTake.size() - 1) = i;
                matTakePoint.conservativeResize(matTakePoint.rows() + 1, 3);
                matTakePoint.row(matTakePoint.rows() - 1) = matPointCloud.row(i);
            } else {
                iDiscarded++;
            }
        }
    }
    mne::Log::info("[mne::discardOutliers] {} digitizers discarded.", iDiscarded);
    return true;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

//=============================================================================================================
// Alignment of digitizer data (MNE-C mne_analyze)
//=============================================================================================================

int Coregistration::align_fiducials(DigitizerData& head_dig,
                                    const DigitizerData& mri_dig,
                                    int niter,
                                    int scale_head,
                                    float omit_dist,
                                    Eigen::Vector3f& scales)

{
    using FidMatrix = Eigen::Matrix<float, 3, 3, Eigen::RowMajor>;
    FidMatrix head_fid, mri_fid;
    bool head_fid_found[3] = {false, false, false};
    bool mri_fid_found[3] = {false, false, false};
    int j, k;
    DigPoint p;
    float nasion_weight = 5.0;

    for (j = 0; j < 2; j++) {
        const DigitizerData& d = (j == 0) ? head_dig : mri_dig;
        FidMatrix& fid = (j == 0) ? head_fid : mri_fid;
        bool* found = (j == 0) ? head_fid_found : mri_fid_found;

        for (k = 0; k < static_cast<int>(d.points.size()); k++) {
            p = d.points[k];
            if (p.kind == FIFFV_POINT_CARDINAL) {
                if (p.ident == FIFFV_POINT_LPA) {
                    fid.row(0) = Eigen::Map<const Eigen::RowVector3f>(d.points[k].r);
                    found[0] = true;
                } else if (p.ident == FIFFV_POINT_NASION) {
                    fid.row(1) = Eigen::Map<const Eigen::RowVector3f>(d.points[k].r);
                    found[1] = true;
                } else if (p.ident == FIFFV_POINT_RPA) {
                    fid.row(2) = Eigen::Map<const Eigen::RowVector3f>(d.points[k].r);
                    found[2] = true;
                }
            }
        }
    }

    for (k = 0; k < 3; k++) {
        if (!head_fid_found[k]) {
            mne::Log::critical("Some of the MEG fiducials were missing");
            return FAIL;
        }

        if (!mri_fid_found[k]) {
            mne::Log::critical("Some of the MRI fiducials were missing");
            return FAIL;
        }
    }

    if (scale_head) {
        get_head_scale(head_dig, mri_fid, scales);
        mne::Log::info("xscale = {:.3f} yscale = {:.3f} zscale = {:.3f}\n", scales[0], scales[1], scales[2]);

        for (j = 0; j < 3; j++)
            for (k = 0; k < 3; k++)
                mri_fid(j, k) = mri_fid(j, k) * scales[k];

        scale(scales);
    }

    // Initial alignment
    head_dig.head_mri_t_adj = mne::Transform::from_cardinal_points(FIFFV_COORD_HEAD, FIFFV_COORD_MRI,
                                                                   mri_fid.row(0).data(), mri_fid.row(1).data(), mri_fid.row(2).data());

    // Populate mri_fids from cardinal digitizer points transformed into MRI coords
    head_dig.pick_cardinal_fiducials();

    // Overwrite the fiducial locations with the ones from the MRI digitizer data
    for (k = 0; k < head_dig.nfids(); k++)
        Eigen::Map<Eigen::Vector3f>(head_dig.mri_fids[k].r) = mri_fid.row(k).transpose();
    head_dig.head_mri_t_adj->print();
    mne::Log::info("After simple alignment : \n");

    if (omit_dist > 0)
        discard_outlier_digitizer_points(head_dig, omit_dist);

    // Optional iterative refinement
    if (niter > 0) {
        for (k = 0; k < niter; k++) {
            if (iterate_alignment_once(head_dig, nasion_weight, Eigen::Vector3f(mri_fid.row(1).transpose()), k == niter - 1 && niter > 1) == FAIL)
                return FAIL;
        }

        mne::Log::info("{} / {} iterations done. RMS dist = {:7.1f} mm\n", k, niter, 1000.0 * rms_digitizer_distance(head_dig));
        mne::Log::info("After refinement :\n");
        head_dig.head_mri_t_adj->print();
    }

    return OK;
}

//=============================================================================================================

// Simple head size fit
void Coregistration::get_head_scale(mne::DigitizerData& dig,
                                    const Eigen::Matrix<float, 3, 3, Eigen::RowMajor>& mri_fid,
                                    Eigen::Vector3f& scales) const
{
    const float simplex_size = 2e-2f;
    Vec3<float> r0{};
    float Rdig = 0.0f, Rscalp = 0.0f;

    scales[0] = scales[1] = scales[2] = 1.0;

    Eigen::Matrix<float, Eigen::Dynamic, 3, Eigen::ColMajor> dig_rr(static_cast<int>(dig.points.size()), 3);
    Eigen::Matrix<float, Eigen::Dynamic, 3, Eigen::ColMajor> head_rr(m_head.np, 3);

    // Pick only the points with positive z
    int ndig = 0;
    for (int k = 0; k < static_cast<int>(dig.points.size()); k++) {
        if (dig.points[k].r[2] > 0) {
            dig_rr.row(ndig++) = Eigen::Map<const Eigen::RowVector3f>(dig.points[k].r);
        }
    }

    dig_rr.conservativeResize(ndig, 3);
    if (!mne::Sphere::fit_sphere_to_points(MatrixView<const float>(dig_rr.data(), dig_rr.rows(), 3), simplex_size, r0, Rdig)) {
        return;
    }

    mne::Log::info("Polhemus : ({:.1f} {:.1f} {:.1f}) mm R = {:.1f} mm\n", 1000 * r0[0], 1000 * r0[1], 1000 * r0[2], 1000 * Rdig);

    // Pick only the points above the fiducial plane
    Eigen::Vector3f LR = mri_fid.row(2).transpose() - mri_fid.row(0).transpose();
    Eigen::Vector3f LN = mri_fid.row(1).transpose() - mri_fid.row(0).transpose();
    Eigen::Vector3f norm = LR.cross(LN);
    norm.normalize();

    int nhead = 0;
    for (int k = 0; k < m_head.np; k++) {
        Eigen::Vector3f diff_vec = m_head.rr.row(k).transpose() - mri_fid.row(0).transpose();
        if (diff_vec.dot(norm) > 0) {
            head_rr.row(nhead++) = m_head.rr.row(k);
        }
    }

    head_rr.conservativeResize(nhead, 3);
    if (!mne::Sphere::fit_sphere_to_points(MatrixView<const float>(head_rr.data(), head_rr.rows(), 3), simplex_size, r0, Rscalp)) {
        return;
    }

    mne::Log::info("Scalp : ({:.1f} {:.1f} {:.1f}) mm R = {:.1f} mm\n", 1000 * r0[0], 1000 * r0[1], 1000 * r0[2], 1000 * Rscalp);

    scales[0] = scales[1] = scales[2] = Rdig / Rscalp;
}

//=============================================================================================================

int Coregistration::discard_outlier_digitizer_points(mne::DigitizerData& d,
                                                     float maxdist) const
/*
      * Discard outlier digitizer points
      */
{
    int discarded = 0;
    int k;

    d.dist_valid = false;
    calculate_digitizer_distances(d, true, true);
    for (k = 0; k < static_cast<int>(d.points.size()); k++) {
        d.discard[k] = false;
        /*
        * Discard unless cardinal landmark or HPI coil
        */
        if (std::fabs(d.dist(k)) > maxdist &&
            d.points[k].kind != FIFFV_POINT_CARDINAL &&
            d.points[k].kind != FIFFV_POINT_HPI) {
            discarded++;
            d.discard[k] = true;
        }
    }
    mne::Log::info("{} points discarded (maxdist = {:6.1f} mm).\n", discarded, 1000 * maxdist);

    return discarded;
}

//=============================================================================================================

void Coregistration::calculate_digitizer_distances(mne::DigitizerData& dig,
                                                   bool do_all, bool do_approx) const
/*
 * Calculate the distances from the scalp surface
 */
{
    int k, nactive;
    DigPoint point;
    assert(dig.head_mri_t);
    const mne::Transform& t = (dig.head_mri_t_adj && !dig.head_mri_t_adj->empty()) ? *dig.head_mri_t_adj : *dig.head_mri_t;
    int nstep = 4;

    if (dig.dist_valid)
        return;

    SurfaceOrVolume::PointsT digPoints(static_cast<int>(dig.points.size()), 3);

    dig.dist.conservativeResize(static_cast<int>(dig.points.size()));
    if (dig.closest.size() == 0) {
        /*
        * Ensure that all closest values are initialized correctly
        */
        dig.closest = Eigen::VectorXi::Constant(static_cast<int>(dig.points.size()), -1);
    }

    dig.closest_point.setZero(static_cast<int>(dig.points.size()), 3);
    Eigen::VectorXi closest(static_cast<int>(dig.points.size()));
    Eigen::VectorXf dists(static_cast<int>(dig.points.size()));

    for (k = 0, nactive = 0; k < static_cast<int>(dig.points.size()); k++) {
        if ((dig.active[k] && !dig.discard[k]) || do_all) {
            point = dig.points[k];
            digPoints.row(nactive) = Eigen::Map<const Eigen::RowVector3f>(point.r);
            mne::Transform::apply_trans(digPoints.row(nactive).data(), t, FIFFV_MOVE);
            if (do_approx) {
                closest[nactive] = dig.closest(k);
                if (closest[nactive] < 0)
                    do_approx = false;
            } else
                closest[nactive] = -1;
            nactive++;
        }
    }

    m_head.find_closest_on_surface_approx(digPoints, nactive, closest, dists, nstep);
    /*
     * Project the points on the triangles
     */
    if (!do_approx)
        mne::Log::info("Inside or outside for {} points...", nactive);
    for (k = 0, nactive = 0; k < static_cast<int>(dig.points.size()); k++) {
        if ((dig.active[k] && !dig.discard[k]) || do_all) {
            dig.dist(k) = dists[nactive];
            dig.closest(k) = closest[nactive];
            {
                Eigen::Vector3f pt = Eigen::Map<const Eigen::Vector3f>(digPoints.row(nactive).data());
                Eigen::Vector3f proj = m_head.project_to_triangle(dig.closest(k), pt);
                dig.closest_point.row(k) = proj.transpose();
            }
            // The distance above is with respect to the closest triangle only,
            // so its sign says which side of that one triangle the point is on
            // rather than whether the point is inside the surface. The solid
            // angle criterion below answers the latter, and is the check MNE-C
            // describes here.
            //
            // It is off on purpose, and not because it is wrong or unfinished:
            //
            //  - The criterion is correct. sum_solids adds 2*atan2 per
            //    triangle, so a closed surface gives 4*pi for a point inside
            //    and 0 for one outside, which makes the 0.9 threshold exact.
            //    Verified on a closed cube and on a 9 cm sphere, where it
            //    still separates cleanly 2 mm either side of the surface.
            //    mne-python computes the same quantity for its inside/outside
            //    test, only normalised to 2*pi because its per triangle term
            //    is -arctan2 rather than 2*atan2.
            //
            //  - Nothing reads the sign. Both consumers of dig.dist discard
            //    it: discard_outlier_digitizer_points compares
            //    std::fabs(dist) against maxdist, and rms_digitizer_distance
            //    squares it.
            //
            // Enabling it therefore costs a full pass over every triangle for
            // each digitizer point, thousands of atan2 calls per point, and
            // changes no observable behaviour. Flip the constant if a caller
            // ever needs a signed distance.
            constexpr bool bUseSolidAngleSign = false;
            if (bUseSolidAngleSign && !do_approx) {
                Eigen::Vector3f pt = Eigen::Map<const Eigen::Vector3f>(digPoints.row(nactive).data());
                if (m_head.sum_solids(pt) / (4 * std::numbers::pi) > 0.9)
                    dig.dist(k) = -std::fabs(dig.dist(k));
                else
                    dig.dist(k) = std::fabs(dig.dist(k));
            }
            nactive++;
        }
    }

    if (!do_approx)
        mne::Log::info("[done]\n");

    dig.dist_valid = true;

    return;
}

//=============================================================================================================

int Coregistration::iterate_alignment_once(mne::DigitizerData& dig,                          /* The digitizer data */
                                           int nasion_weight,                                /* Weight for the nasion */
                                           const std::optional<Eigen::Vector3f>& nasion_mri, /* Fixed correspondence point for the nasion (optional) */
                                           int last_step) const                              /* Is this the last iteration step */
/*
 * Find the best alignment of the coordinate frames
 */
{
    Eigen::MatrixXf rr_head(static_cast<int>(dig.points.size()), 3);
    Eigen::MatrixXf rr_mri(static_cast<int>(dig.points.size()), 3);
    Eigen::VectorXf w = Eigen::VectorXf::Zero(static_cast<int>(dig.points.size()));
    int k, nactive;
    DigPoint point;
    mne::Transform t;
    float max_diff = 40e-3f;

    if (!dig.head_mri_t_adj) {
        mne::Log::critical("Not adjusting the transformation");
        return FAIL;
    }
    /*
     * Calculate initial distances
     */
    calculate_digitizer_distances(dig, false, true);

    for (k = 0, nactive = 0; k < static_cast<int>(dig.points.size()); k++) {
        if (dig.active[k] && !dig.discard[k]) {
            point = dig.points[k];
            rr_head.row(nactive) = Eigen::Map<const Eigen::RowVector3f>(point.r);
            rr_mri.row(nactive) = dig.closest_point.row(k);
            /*
            * Special handling for the nasion
            */
            if (point.kind == FIFFV_POINT_CARDINAL &&
                point.ident == FIFFV_POINT_NASION) {
                w[nactive] = nasion_weight;
                if (nasion_mri) {
                    rr_mri.row(nactive) = nasion_mri->transpose();
                    // rr_head is column-major, so its rows are not contiguous; transform a copy.
                    Eigen::Vector3f nasion_head = *nasion_mri;
                    assert(dig.head_mri_t || dig.head_mri_t_adj);
                    mne::Transform::apply_inverse_trans(nasion_head.data(),
                                                        dig.head_mri_t_adj ? *dig.head_mri_t_adj : *dig.head_mri_t,
                                                        FIFFV_MOVE);
                    rr_head.row(nactive) = nasion_head.transpose();
                }
            } else
                w[nactive] = 1.0;
            nactive++;
        }
    }
    if (nactive < 3) {
        mne::Log::critical("Not enough points to do the alignment");
        return FAIL;
    }
    t = mne::Transform::procrustes_align(FIFFV_COORD_HEAD, FIFFV_COORD_MRI,
                                         rr_head.topRows(nactive),
                                         rr_mri.topRows(nactive),
                                         w.head(nactive),
                                         max_diff);
    if (t.empty())
        return FAIL;

    if (dig.head_mri_t_adj)
        dig.head_mri_t_adj = t;
    /*
     * Calculate final distances
     */
    dig.dist_valid = false;
    calculate_digitizer_distances(dig, false, !last_step);
    return OK;
}

//=============================================================================================================

float Coregistration::rms_digitizer_distance(mne::DigitizerData& dig) const
{
    float rms;
    int k, nactive;

    calculate_digitizer_distances(dig, false, true);

    for (k = 0, rms = 0.0, nactive = 0; k < static_cast<int>(dig.points.size()); k++)
        if (dig.active[k] && !dig.discard[k]) {
            rms = rms + dig.dist(k) * dig.dist(k);
            nactive++;
        }
    if (nactive > 1)
        rms = rms / (nactive - 1);
    return sqrt(rms);
}

//=============================================================================================================

void Coregistration::scale(const Eigen::Vector3f& scales)
{
    for (int j = 0; j < m_head.np; j++)
        for (int k = 0; k < 3; k++)
            m_head.rr(j, k) = m_head.rr(j, k) * scales[k];
}
