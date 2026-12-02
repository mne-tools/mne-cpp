//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     freesurfer_surface_set.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     March 2013
 * @brief    Implementation of @ref mne::FreeSurferSurfaceSet: bundles the lh + rh @ref mne::FreeSurferSurface for one subject and surface kind.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "freesurfer_surface_set.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FreeSurferSurfaceSet::FreeSurferSurfaceSet()
{
}

//=============================================================================================================

FreeSurferSurfaceSet::FreeSurferSurfaceSet(const std::string& subject_id, std::int32_t hemi, const std::string& surf, const std::filesystem::path& subjects_dir)
{
    FreeSurferSurface t_Surface;
    if (hemi == 0 || hemi == 1) {
        if (FreeSurferSurface::read(subject_id, hemi, surf, subjects_dir, t_Surface))
            insert(t_Surface);
    } else if (hemi == 2) {
        if (FreeSurferSurface::read(subject_id, 0, surf, subjects_dir, t_Surface))
            insert(t_Surface);
        if (FreeSurferSurface::read(subject_id, 1, surf, subjects_dir, t_Surface))
            insert(t_Surface);
    }

    calcOffset();
}

//=============================================================================================================

FreeSurferSurfaceSet::FreeSurferSurfaceSet(const std::filesystem::path& path, std::int32_t hemi, const std::string& surf)
{
    FreeSurferSurface t_Surface;
    if (hemi == 0 || hemi == 1) {
        if (FreeSurferSurface::read(path, hemi, surf, t_Surface))
            insert(t_Surface);
    } else if (hemi == 2) {
        if (FreeSurferSurface::read(path, 0, surf, t_Surface))
            insert(t_Surface);
        if (FreeSurferSurface::read(path, 1, surf, t_Surface))
            insert(t_Surface);
    }

    calcOffset();
}

//=============================================================================================================

FreeSurferSurfaceSet::FreeSurferSurfaceSet(const FreeSurferSurface& p_LHSurface, const FreeSurferSurface& p_RHSurface)
{
    if (p_LHSurface.hemi() == 0)
        m_surfs.insert_or_assign(0, p_LHSurface);
    else
        mne::Log::warning("Left hemisphere id is not 0. LH surface not assigned!");

    if (p_RHSurface.hemi() == 1)
        m_surfs.insert_or_assign(1, p_RHSurface);
    else
        mne::Log::warning("Right hemisphere id is not 1. RH surface not assigned!");

    calcOffset();
}

//=============================================================================================================

FreeSurferSurfaceSet::FreeSurferSurfaceSet(const std::filesystem::path& p_sLHFileName, const std::filesystem::path& p_sRHFileName)
{
    FreeSurferSurfaceSet t_SurfaceSet;
    if (FreeSurferSurfaceSet::read(p_sLHFileName, p_sRHFileName, t_SurfaceSet))
        *this = t_SurfaceSet;
}

//=============================================================================================================

FreeSurferSurfaceSet::~FreeSurferSurfaceSet()
{
}

//=============================================================================================================

void FreeSurferSurfaceSet::clear()
{
    m_surfs.clear();
}

//=============================================================================================================

void FreeSurferSurfaceSet::insert(const FreeSurferSurface& p_Surface)
{
    if (p_Surface.empty())
        return;

    m_surfs.insert_or_assign(p_Surface.hemi(), p_Surface);
}

//=============================================================================================================

bool FreeSurferSurfaceSet::read(const std::filesystem::path& p_sLHFileName, const std::filesystem::path& p_sRHFileName, FreeSurferSurfaceSet& p_SurfaceSet)
{
    p_SurfaceSet.clear();

    for (const std::filesystem::path* file : {&p_sLHFileName, &p_sRHFileName}) {
        FreeSurferSurface t_Surface;
        if (FreeSurferSurface::read(*file, t_Surface))
            p_SurfaceSet.m_surfs.insert_or_assign(t_Surface.hemi(), std::move(t_Surface));
    }

    if (p_SurfaceSet.m_surfs.empty())
        return false;

    p_SurfaceSet.calcOffset();

    return true;
}

//=============================================================================================================

namespace
{

std::int32_t hemiIndex(std::int32_t idx)
{
    if (idx != 0 && idx != 1) {
        mne::Log::warning("Warning: Index is not '0' or '1'! Returning '0'.");
        return 0;
    }
    return idx;
}

std::int32_t hemiIndex(std::string_view idt)
{
    if (idt == "rh")
        return 1;
    if (idt != "lh")
        mne::Log::warning("Warning: Identifier is not 'lh' or 'rh'! Returning 'lh'.");
    return 0;
}

const FreeSurferSurface& surfaceOrEmpty(const std::map<int, FreeSurferSurface>& surfs, std::int32_t hemi)
{
    static const FreeSurferSurface empty;
    const auto it = surfs.find(hemi);
    return it != surfs.end() ? it->second : empty;
}

} // namespace

//=============================================================================================================

const FreeSurferSurface& FreeSurferSurfaceSet::operator[](std::int32_t idx) const
{
    return surfaceOrEmpty(m_surfs, hemiIndex(idx));
}

//=============================================================================================================

FreeSurferSurface& FreeSurferSurfaceSet::operator[](std::int32_t idx)
{
    return m_surfs[hemiIndex(idx)];
}

//=============================================================================================================

const FreeSurferSurface& FreeSurferSurfaceSet::operator[](std::string_view idt) const
{
    return surfaceOrEmpty(m_surfs, hemiIndex(idt));
}

//=============================================================================================================

FreeSurferSurface& FreeSurferSurfaceSet::operator[](std::string_view idt)
{
    return m_surfs[hemiIndex(idt)];
}

//=============================================================================================================

void FreeSurferSurfaceSet::calcOffset()
{
    //
    // Correct inflated offset
    //
    if (m_surfs.size() == 2 && m_surfs.begin()->second.surf() == "inflated") {
        float xOffset = m_surfs.at(0).rr().col(0).maxCoeff() - m_surfs.at(1).rr().col(0).minCoeff();
        Vector3f vecLhOffset, vecRhOffset;
        vecLhOffset << (xOffset / 2.0f), 0, 0;
        vecRhOffset << (-xOffset / 2.0f), 0, 0;
        m_surfs.at(0).offset() = vecLhOffset;
        m_surfs.at(1).offset() = vecRhOffset;
    }
}
