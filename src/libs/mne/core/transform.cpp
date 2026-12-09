//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     transform.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Jana Kiesel <jana.kiesel@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     October 2012
 * @brief    Implementation of @ref Transform: 4x4 FIFF affine I/O, composition, inversion and (from, to) frame lookup.
 *
 * Backs the @c FIFFV_COORD_DEVICE / @c FIFFV_COORD_HEAD /
 * @c FIFFV_COORD_MRI / @c FIFFV_COORD_HPI transforms threaded through
 * @ref Info and through ``-trans.fif'' files.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "transform.h"
#include <mne/base/placement_issue.h>

#include "constants.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <format>
#include <cstdint>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

mne::Transform::Transform()
: from(-1)
, to(-1)
, trans(MatrixXf::Identity(4, 4))
, invtrans(MatrixXf::Identity(4, 4))
{
}

//=============================================================================================================

mne::Transform::Transform(const mne::Transform& p_Transform)
: from(p_Transform.from)
, to(p_Transform.to)
, trans(p_Transform.trans)
, invtrans(p_Transform.invtrans)
{
}

//=============================================================================================================

mne::Transform::~Transform()
{
}

//=============================================================================================================

void mne::Transform::clear()
{
    from = -1;
    to = -1;
    trans.setIdentity();
    invtrans.setIdentity();
}

//=============================================================================================================

bool mne::Transform::invert_transform()
{
    std::int32_t from_new = this->to;
    this->to = this->from;
    this->from = from_new;
    this->trans = this->trans.inverse().eval();
    this->invtrans = this->invtrans.inverse().eval();

    return true;
}

//=============================================================================================================

MatrixX3f mne::Transform::apply_trans(const MatrixX3f& rr, bool do_move) const
{
    MatrixX4f rr_ones(rr.rows(), 4);
    if (do_move) {
        rr_ones.setOnes();
    } else {
        rr_ones.setZero();
    }
    rr_ones.block(0, 0, rr.rows(), 3) = rr;
    return rr_ones * trans.block<3, 4>(0, 0).transpose();
}

//=============================================================================================================

MatrixX3f mne::Transform::apply_inverse_trans(const MatrixX3f& rr, bool do_move) const
{
    MatrixX4f rr_ones(rr.rows(), 4);
    if (do_move) {
        rr_ones.setOnes();
    } else {
        rr_ones.setZero();
    }
    rr_ones.block(0, 0, rr.rows(), 3) = rr;
    return rr_ones * invtrans.block<3, 4>(0, 0).transpose();
}

//=============================================================================================================

std::string_view mne::Transform::frame_name(int frame)
{
    switch (frame) {
        case FIFFV_COORD_UNKNOWN:
            return "unknown";
        case FIFFV_COORD_DEVICE:
            return "MEG device";
        case FIFFV_COORD_ISOTRAK:
            return "isotrak";
        case FIFFV_COORD_HPI:
            return "hpi";
        case FIFFV_COORD_HEAD:
            return "head";
        case FIFFV_COORD_MRI:
            return "MRI (surface RAS)";
        case FIFFV_MNE_COORD_MRI_VOXEL:
            return "MRI voxel";
        case FIFFV_COORD_MRI_SLICE:
            return "MRI slice";
        case FIFFV_COORD_MRI_DISPLAY:
            return "MRI display";
        case FIFFV_MNE_COORD_CTF_DEVICE:
            return "CTF MEG device";
        case FIFFV_MNE_COORD_CTF_HEAD:
            return "CTF/4D/KIT head";
        case FIFFV_MNE_COORD_RAS:
            return "RAS (non-zero origin)";
        case FIFFV_MNE_COORD_MNI_TAL:
            return "MNI Talairach";
        case FIFFV_MNE_COORD_FS_TAL_GTZ:
            return "Talairach (MNI z > 0)";
        case FIFFV_MNE_COORD_FS_TAL_LTZ:
            return "Talairach (MNI z < 0)";
        default:
            return "unknown";
    }
}

//=============================================================================================================

mne::Transform::Transform(int from, int to, const Matrix3f& rot, const Vector3f& move)
{
    this->trans = MatrixXf::Zero(4, 4);

    this->from = from;
    this->to = to;

    this->trans.block<3, 3>(0, 0) = rot;
    this->trans.block<3, 1>(0, 3) = move;
    this->trans(3, 3) = 1.0f;

    add_inverse(*this);
}

//=============================================================================================================

mne::Transform::Transform(int from, int to, const Matrix4f& matTrans, bool bStandard)
{
    this->trans = matTrans;
    this->from = from;
    this->to = to;

    if (bStandard) {
        // make sure that it is a standard transform if requested
        this->trans.row(3) = Vector4f(0, 0, 0, 1).transpose();
    }

    add_inverse(*this);
}

//=============================================================================================================

bool mne::Transform::add_inverse(mne::Transform& t)
{
    t.invtrans = t.trans.inverse().eval();
    return true;
}

//=============================================================================================================

void mne::Transform::print() const
{
    mne::Log::info("Coordinate transformation: {} -> {}", frame_name(from), frame_name(to));
    for (int p = 0; p < 3; p++)
        mne::Log::info("\t{: 8.6f} {: 8.6f} {: 8.6f}\t{: 7.2f} mm", trans(p, 0), trans(p, 1), trans(p, 2), 1000 * trans(p, 3));
    mne::Log::info("\t{: 8.6f} {: 8.6f} {: 8.6f}   {: 7.2f}", trans(3, 0), trans(3, 1), trans(3, 2), trans(3, 3));
}

//=============================================================================================================

float mne::Transform::angle_to(const Eigen::MatrixX4f& mTransDest) const
{
    MatrixX4f mDevHeadT = this->trans;
    Matrix3f mRot = mDevHeadT.block(0, 0, 3, 3);
    Matrix3f mRotNew = mTransDest.block(0, 0, 3, 3);

    Quaternionf quat(mRot);
    Quaternionf quatNew(mRotNew);

    float fAngle;

    // calculate rotation
    Quaternionf quatCompare;

    quatCompare = quat * quatNew.inverse();
    fAngle = quat.angularDistance(quatNew);
    fAngle = fAngle * 180 / std::numbers::pi;

    return fAngle;
}

//=============================================================================================================

float mne::Transform::translation_to(const Eigen::MatrixX4f& mTransDest) const
{
    VectorXf vTrans = this->trans.col(3);
    VectorXf vTransDest = mTransDest.col(3);

    float fMove = (vTrans - vTransDest).norm();
    return fMove;
}

//=============================================================================================================

void mne::Transform::apply_trans(float r[3], const mne::Transform& t, bool do_move)
{
    float res[3];
    for (int j = 0; j < 3; j++) {
        res[j] = do_move ? t.trans(j, 3) : 0.0f;
        for (int k = 0; k < 3; k++)
            res[j] += t.trans(j, k) * r[k];
    }
    for (int j = 0; j < 3; j++)
        r[j] = res[j];
}

//=============================================================================================================

void mne::Transform::apply_inverse_trans(float r[3], const mne::Transform& t, bool do_move)
{
    float res[3];
    for (int j = 0; j < 3; j++) {
        res[j] = do_move ? t.invtrans(j, 3) : 0.0f;
        for (int k = 0; k < 3; k++)
            res[j] += t.invtrans(j, k) * r[k];
    }
    for (int j = 0; j < 3; j++)
        r[j] = res[j];
}

//=============================================================================================================

mne::Transform mne::Transform::identity(int from, int to)
{
    mne::Transform t;
    t.from = from;
    t.to = to;
    // trans and invtrans are already identity from default constructor
    return t;
}

//=============================================================================================================

mne::Transform mne::Transform::inverted() const
{
    mne::Transform t;
    t.from = this->to;
    t.to = this->from;
    t.trans = this->invtrans;
    t.invtrans = this->trans;
    return t;
}

//=============================================================================================================

mne::Transform mne::Transform::combine(int from, int to, const mne::Transform& t1, const mne::Transform& t2)
{
    mne::Transform a, b;
    bool found = false;

    for (int swapped = 0; swapped < 2 && !found; swapped++) {
        const mne::Transform& s1 = (swapped == 0) ? t1 : t2;
        const mne::Transform& s2 = (swapped == 0) ? t2 : t1;

        if (s1.to == to && s2.from == from) {
            a = s1;
            b = s2;
            found = true;
        } else if (s1.from == to && s2.from == from) {
            a = s1.inverted();
            b = s2;
            found = true;
        } else if (s1.to == to && s2.to == from) {
            a = s1;
            b = s2.inverted();
            found = true;
        } else if (s1.from == to && s2.to == from) {
            a = s1.inverted();
            b = s2.inverted();
            found = true;
        }
    }

    if (!found || a.from != b.to) {
        mne::Log::critical("{} Cannot combine coordinate transforms", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch));
        return mne::Transform();
    }

    // Catenate: result = a * b (apply b first, then a)
    mne::Transform result;
    result.from = b.from;
    result.to = a.to;
    result.trans = a.trans * b.trans;
    result.trans.row(3) << 0.0f, 0.0f, 0.0f, 1.0f;
    add_inverse(result);
    return result;
}

//=============================================================================================================

mne::Transform mne::Transform::from_cardinal_points(int from, int to,
                                                    const float* rL,
                                                    const float* rN,
                                                    const float* rR)
{
    Map<const Vector3f> L(rL);
    Map<const Vector3f> N(rN);
    Map<const Vector3f> R(rR);

    Vector3f diff1 = N - L;
    Vector3f diff2 = R - L;

    float alpha = diff1.dot(diff2) / diff2.dot(diff2);
    Vector3f r0 = (1.0f - alpha) * L + alpha * R;
    Vector3f ex = diff2.normalized();
    Vector3f ey = (N - r0).normalized();
    Vector3f ez = ex.cross(ey);

    mne::Transform result;
    result.from = from;
    result.to = to;
    result.rot().col(0) = ex;
    result.rot().col(1) = ey;
    result.rot().col(2) = ez;
    result.move() = r0;
    add_inverse(result);
    return result;
}

//=============================================================================================================

mne::Transform mne::Transform::procrustes_align(int from_frame,
                                                int to_frame,
                                                const Eigen::MatrixXf& fromPts,
                                                const Eigen::MatrixXf& toPts,
                                                const Eigen::VectorXf& w,
                                                float max_diff)
{
    int np = fromPts.rows();

    /* Calculate centroids and subtract */
    Eigen::Vector3f from0 = fromPts.colwise().mean();
    Eigen::Vector3f to0 = toPts.colwise().mean();

    Eigen::MatrixXf fromC = fromPts.rowwise() - from0.transpose();
    Eigen::MatrixXf toC = toPts.rowwise() - to0.transpose();

    /* Compute the cross-covariance matrix S */
    Eigen::Matrix3f S;
    if (w.size() > 0) {
        S = fromC.transpose() * w.asDiagonal() * toC;
    } else {
        S = fromC.transpose() * toC;
    }

    /* SVD of S to solve the orthogonal Procrustes problem */
    Eigen::JacobiSVD<Eigen::Matrix3f> svd(S, Eigen::ComputeFullU | Eigen::ComputeFullV);
    Eigen::Matrix3f R = svd.matrixV() * svd.matrixU().transpose();

    /* Translation */
    Eigen::Vector3f moveVec = to0 - R * from0;

    /* Test the transformation */
    for (int p = 0; p < np; ++p) {
        Eigen::Vector3f rr = R * fromPts.row(p).transpose() + moveVec;
        float diff = (toPts.row(p).transpose() - rr).norm();
        if (diff > max_diff) {
            mne::Log::warning("Too large difference in matching : {:7.1f} > {:7.1f} mm", 1000.0f * diff, 1000.0f * max_diff);
            return mne::Transform();
        }
    }

    return mne::Transform(from_frame, to_frame, R, moveVec);
}
