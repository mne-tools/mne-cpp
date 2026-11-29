//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     transform_set.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     April 2017
 * @brief    Implementation of @ref mne::TransformSet: reading the Talairach @c .xfm file,
 *           collecting the chain from FIFF files and mapping head coordinates to MNI and Talairach.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "transform_set.h"

#include "constants.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

bool TransformSet::addTalairach(const mne::Transform& rasMni)
{
    if (rasMni.empty()) {
        return false;
    }
    // M. Brett's MNI -> Talairach approximation, separately above and below the AC-PC plane.
    Matrix3f above;
    above << 0.99f, 0.0f, 0.0f, 0.0f, 0.9688f, 0.046f, 0.0f, -0.0485f, 0.9189f;
    Matrix3f below;
    below << 0.99f, 0.0f, 0.0f, 0.0f, 0.9688f, 0.042f, 0.0f, -0.0485f, 0.839f;
    RAS_MNI_tal_t = rasMni;
    MNI_tal_tal_gtz_t = mne::Transform(FIFFV_MNE_COORD_MNI_TAL, FIFFV_MNE_COORD_FS_TAL_GTZ, above, Vector3f::Zero());
    MNI_tal_tal_ltz_t = mne::Transform(FIFFV_MNE_COORD_MNI_TAL, FIFFV_MNE_COORD_FS_TAL_LTZ, below, Vector3f::Zero());
    return true;
}

//=============================================================================================================

int TransformSet::add(const mne::Transform& t)
{
    const struct
    {
        int from;
        int to;
        mne::Transform TransformSet::* member;
    } links[] = {
        {FIFFV_COORD_HEAD, FIFFV_COORD_MRI, &TransformSet::head_surf_RAS_t},
        {FIFFV_COORD_MRI, FIFFV_MNE_COORD_RAS, &TransformSet::surf_RAS_RAS_t},
        {FIFFV_MNE_COORD_RAS, FIFFV_MNE_COORD_MNI_TAL, &TransformSet::RAS_MNI_tal_t},
        {FIFFV_MNE_COORD_MNI_TAL, FIFFV_MNE_COORD_FS_TAL_GTZ, &TransformSet::MNI_tal_tal_gtz_t},
        {FIFFV_MNE_COORD_MNI_TAL, FIFFV_MNE_COORD_FS_TAL_LTZ, &TransformSet::MNI_tal_tal_ltz_t},
    };
    int count = 0;
    for (const auto& link : links) {
        if (t.from == link.from && t.to == link.to) {
            this->*link.member = t;
            ++count;
        } else if (t.from == link.to && t.to == link.from) {
            this->*link.member = t.inverted();
            ++count;
        }
    }
    return count;
}

//=============================================================================================================

std::vector<mne::Transform> TransformSet::links() const
{
    std::vector<mne::Transform> result;
    result.reserve(5);
    for (const mne::Transform* t : {&head_surf_RAS_t, &surf_RAS_RAS_t, &RAS_MNI_tal_t, &MNI_tal_tal_gtz_t, &MNI_tal_tal_ltz_t}) {
        if (!t->empty()) {
            result.push_back(*t);
        }
    }
    return result;
}

//=============================================================================================================

MatrixX3f TransformSet::headToMni(const MatrixX3f& rr) const
{
    if (head_surf_RAS_t.empty() || surf_RAS_RAS_t.empty() || RAS_MNI_tal_t.empty()) {
        return MatrixX3f();
    }
    return RAS_MNI_tal_t.apply_trans(surf_RAS_RAS_t.apply_trans(head_surf_RAS_t.apply_trans(rr)));
}

//=============================================================================================================

MatrixX3f TransformSet::mniToTalairach(const MatrixX3f& rr) const
{
    if (MNI_tal_tal_gtz_t.empty() || MNI_tal_tal_ltz_t.empty()) {
        return MatrixX3f();
    }
    const MatrixX3f above = MNI_tal_tal_gtz_t.apply_trans(rr);
    const MatrixX3f below = MNI_tal_tal_ltz_t.apply_trans(rr);
    MatrixX3f result(rr.rows(), 3);
    for (Index k = 0; k < rr.rows(); ++k) {
        result.row(k) = rr(k, 2) > 0.0f ? above.row(k) : below.row(k);
    }
    return result;
}
