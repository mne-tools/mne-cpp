//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     dig_point_set.cpp
 * @author   Jana Kiesel <jana.kiesel@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>
 * @since    0.1.0
 * @date     July 2016
 * @brief    Implementation of @ref DigPointSet: parses an entire FIFFB_ISOTRAK block into a list of @ref DigPoint records.
 *
 * Mirrors the @c info['dig'] list in MNE-Python. Used by the
 * registration GUIs and by the head-shape coregistration paths.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dig_point_set.h"
#include <mne/base/placement_issue.h>

#include "constants.h"
#include "transform.h"

#include "dig_point.h"
#include <mne/base/log.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DigPointSet::DigPointSet(std::vector<DigPoint> points)
: m_points(std::move(points))
{
}

//=============================================================================================================

DigPointSet DigPointSet::pick_types(std::span<const int> kinds) const
{
    DigPointSet picked;
    for (const DigPoint& point : m_points) {
        if (std::ranges::find(kinds, point.kind) != kinds.end()) {
            picked.m_points.push_back(point);
        }
    }
    return picked;
}

//=============================================================================================================

void DigPointSet::apply_transform(const mne::Transform& coordTrans, bool inverse)
{
    const auto& trans = inverse ? coordTrans.invtrans : coordTrans.trans;
    for (DigPoint& point : m_points) {
        const Vector4f r = trans * Vector4f(point.r[0], point.r[1], point.r[2], 1.0f);
        point.r[0] = r(0);
        point.r[1] = r(1);
        point.r[2] = r(2);
    }
}

//=============================================================================================================

bool DigPointSet::transform_to_head()
{
    const DigPoint* fid[3] = {nullptr, nullptr, nullptr};
    for (const DigPoint& p : m_points) {
        if (p.kind == FIFFV_POINT_CARDINAL && p.ident >= FIFFV_POINT_LPA && p.ident <= FIFFV_POINT_RPA) {
            fid[p.ident - FIFFV_POINT_LPA] = &p;
        }
    }
    if (!fid[0] || !fid[1] || !fid[2] || fid[0]->coord_frame != fid[1]->coord_frame || fid[0]->coord_frame != fid[2]->coord_frame) {
        mne::Log::warning("{} [DigPointSet::transform_to_head] LPA, nasion and RPA in one frame are required.", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch));
        return false;
    }
    const int frame = fid[0]->coord_frame;
    if (frame == FIFFV_COORD_HEAD) {
        return true;
    }
    // head -> native, built from the fiducials given in the native frame
    const mne::Transform headNative = mne::Transform::from_cardinal_points(FIFFV_COORD_HEAD, frame, fid[0]->r, fid[1]->r, fid[2]->r);
    for (DigPoint& p : m_points) {
        if (p.coord_frame == frame) {
            mne::Transform::apply_inverse_trans(p.r, headNative, true);
            p.coord_frame = FIFFV_COORD_HEAD;
        }
    }
    return true;
}
