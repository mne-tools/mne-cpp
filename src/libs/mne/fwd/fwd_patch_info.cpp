//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_patch_info.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Implementation of @ref mne::FwdPatchInfo.
 *
 * Implements patch construction from the source-space @ref FwdNearest
 * mapping and the FIFF read/write of @c FIFF_MNE_SOURCE_SPACE_PATCH_INFO
 * tags.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_patch_info.h"
#include "fwd_source_space.h"
#include <mne/mne/mne_triangle.h>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

// Axis indices for coordinate access (kept for documentation).
[[maybe_unused]] constexpr int X = 0;
[[maybe_unused]] constexpr int Y = 1;
[[maybe_unused]] constexpr int Z = 2;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FwdPatchInfo::FwdPatchInfo()
: vert(-1)
, area(0)
, dev_nn(0)
{
    ave_nn[0] = 0;
    ave_nn[1] = 0;
    ave_nn[2] = 0;
}

//=============================================================================================================

FwdPatchInfo::~FwdPatchInfo() = default;

//=============================================================================================================

void FwdPatchInfo::calculate_area(FwdSourceSpace* s)
{
    int k, q;
    int nneigh;

    area = 0.0;
    for (k = 0; k < memb_vert.size(); k++) {
        nneigh = s->nneighbor_tri[memb_vert[k]];
        const Eigen::VectorXi& neigh = s->neighbor_tri[memb_vert[k]];
        for (q = 0; q < nneigh; q++)
            area += s->tris[neigh[q]].area / 3.0;
    }
}

//=============================================================================================================

void FwdPatchInfo::calculate_normal_stats(FwdSourceSpace* s)
{
    int k;
    float cos_theta, size;

    Eigen::Map<Eigen::Vector3f> ave(ave_nn);
    ave.setZero();

    for (k = 0; k < memb_vert.size(); k++) {
        ave += s->nn.row(memb_vert[k]).transpose();
    }
    size = ave.norm();
    ave /= size;

    dev_nn = 0.0;
    for (k = 0; k < memb_vert.size(); k++) {
        cos_theta = s->nn.row(memb_vert[k]).dot(ave);
        if (cos_theta < -1.0)
            cos_theta = -1.0;
        else if (cos_theta > 1.0)
            cos_theta = 1.0;
        dev_nn += acos(cos_theta);
    }
    dev_nn = dev_nn / memb_vert.size();

    return;
}
