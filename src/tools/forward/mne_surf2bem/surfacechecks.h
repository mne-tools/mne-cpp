//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     surfacechecks.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     2004
 * @brief    SurfaceChecks class declaration.
 *
 *           Ported from surface_checks.c in the original MNE C tool mne_surf2bem
 *           by Matti Hamalainen (SVN $Id: surface_checks.c 3186).
 *
 *           Provides topology verification for BEM surfaces:
 *             - Solid angle test for surface completeness
 *             - Containment test (brain inside skull inside skin)
 *             - Triangle area reporting
 *             - Inter-surface distance measurement
 *             - FreeSurferSurface size validation (meters vs mm detection)
 */

#ifndef SURFACECHECKS_H
#define SURFACECHECKS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_bem_surface.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE MNESURF2BEM
//=============================================================================================================

namespace MNESURF2BEM
{

//=============================================================================================================
/**
 * Provides topology checks for BEM surfaces.
 *
 * Ported from surface_checks.c in the original MNE C tool by Matti Hamalainen.
 * All checks use the van Oosterom solid angle formula to verify surface
 * completeness and proper nesting.
 *
 * @brief BEM surface topology checks.
 */
class SurfaceChecks
{
public:
    //=========================================================================================================
    /**
     * Returns a human-readable name for a BEM surface id.
     *
     * @param[in] id  BEM surface id (FIFFV_BEM_SURF_ID_*).
     *
     * @return Human-readable name string.
     */
    static std::string getNameOf(int id);

    //=========================================================================================================
    /**
     * Checks whether a surface is complete (closed) by computing the sum of
     * solid angles from the center of mass. For a complete surface, this
     * should equal 4*pi (normalized to 1.0).
     *
     * @param[in] surf  The BEM surface to check.
     *
     * @return true if the surface is complete.
     */
    static bool isCompleteSurface(const mne::FwdBemSurface& surf);

    //=========================================================================================================
    /**
     * Checks that all surfaces are complete and properly nested
     * (each surface inside the previous one).
     *
     * When nsurf == 3, expects ordering: head (outermost), skull, brain (innermost).
     *
     * @param[in] surfs  Vector of BEM surfaces to check.
     *
     * @return true if all checks pass.
     */
    static bool checkSurfaces(const std::vector<mne::FwdBemSurface>& surfs);

    //=========================================================================================================
    /**
     * Reports the minimum distance between adjacent surfaces.
     *
     * @param[in] surfs  Vector of BEM surfaces.
     *
     * @return true if thickness check passes.
     */
    static bool checkThicknesses(const std::vector<mne::FwdBemSurface>& surfs);

    //=========================================================================================================
    /**
     * Checks that the surface coordinate dimensions are reasonable.
     * Detects if coordinates might be in meters instead of the expected
     * millimeters (FIFF convention is meters, but surface files use mm).
     *
     * @param[in] surf  The BEM surface to check.
     *
     * @return true if surface dimensions look reasonable.
     */
    static bool checkSurfaceSize(const mne::FwdBemSurface& surf);

    //=========================================================================================================
    /**
     * Reports the minimum and maximum triangle areas for a surface.
     *
     * @param[in] surf  The BEM surface.
     * @param[in] name  Display name for the surface.
     */
    static void reportTriangleAreas(const mne::FwdBemSurface& surf, const std::string& name);

private:
    //=========================================================================================================
    /**
     * Computes the solid angle subtended by a single triangle as seen from
     * a given point, using van Oosterom's formula.
     *
     * @param[in] from   The observation point (3D).
     * @param[in] v0     First triangle vertex.
     * @param[in] v1     Second triangle vertex.
     * @param[in] v2     Third triangle vertex.
     *
     * @return Solid angle in steradians.
     */
    static double solidAngle(const Eigen::Vector3f& from,
                             const Eigen::Vector3f& v0,
                             const Eigen::Vector3f& v1,
                             const Eigen::Vector3f& v2);

    //=========================================================================================================
    /**
     * Computes the total solid angle subtended by all triangles in a surface
     * as seen from a given point.
     *
     * @param[in] from  The observation point (3D).
     * @param[in] surf  The BEM surface.
     *
     * @return Total solid angle in steradians.
     */
    static double sumSolids(const Eigen::Vector3f& from,
                            const mne::FwdBemSurface& surf);

    //=========================================================================================================
    /**
     * Checks whether all vertices of surface 'from' are inside surface 'to'.
     *
     * @param[in] from  The surface that should be inside.
     * @param[in] to    The enclosing surface.
     *
     * @return true if 'from' is completely inside 'to'.
     */
    static bool isInside(const mne::FwdBemSurface& from,
                         const mne::FwdBemSurface& to);

    //=========================================================================================================
    /**
     * Computes the minimum distance between vertices of two surfaces.
     *
     * @param[in] s1  First surface.
     * @param[in] s2  Second surface.
     *
     * @return Minimum distance in meters.
     */
    static float minSurfaceDistance(const mne::FwdBemSurface& s1,
                                    const mne::FwdBemSurface& s2);
};

} // namespace MNESURF2BEM

#endif // SURFACECHECKS_H
