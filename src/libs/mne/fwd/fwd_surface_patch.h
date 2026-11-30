//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_surface_patch.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     April 2017
 * @brief    Local surface patch (neighbours-of-neighbours) used by patch-based source priors.
 *
 * @ref mne::FwdSurfacePatch stores the vertex set, triangle subset
 * and geodesic distances of a cortical patch grown from a seed vertex.
 * Patches feed the cortical-orientation prior of the inverse operator
 * (@ref mne::MNEPatchInfo) and are also used for source-space decimation
 * quality checks.
 */

#ifndef FWD_SURFACE_PATCH_H
#define FWD_SURFACE_PATCH_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// mne FORWARD DECLARATIONS
//=============================================================================================================

class MNESourceSpace;

//=============================================================================================================
/**
 * @brief Cortical surface patch linking a set of vertices to a single source space point.
 *
 * Each patch represents a contiguous region of a FreeSurfer cortical surface.
 * It stores the mapping between patch-local and full-surface vertex/triangle
 * indices and marks which vertices lie on the patch border.
 */
class FWDSHARED_EXPORT FwdSurfacePatch
{
public:
    //=========================================================================================================
    /**
     * Constructs a patch with @p np vertices.
     *
     * @param[in] np  Number of vertices in the patch (0 for an empty patch).
     */
    FwdSurfacePatch(int np);

    //=========================================================================================================
    /**
     * Destroys the FwdSurfacePatch.
     */
    ~FwdSurfacePatch();

public:
    std::unique_ptr<MNESourceSpace> s; /**< Patch represented as a source space surface. */
    Eigen::VectorXi vert;              /**< Vertex numbers in the complete surface (size np). */
    Eigen::VectorXi surf_vert;         /**< Map from complete-surface vertex index to patch vertex index (-1 if absent). */
    Eigen::VectorXi tri;               /**< Map from patch triangle index to complete-surface triangle index. */
    Eigen::VectorXi surf_tri;          /**< Map from complete-surface triangle index to patch triangle index (-1 if absent). */
    Eigen::VectorXi border;            /**< Per-vertex flag: non-zero if the vertex lies on the patch border (size np). */
    int flat = 0;                      /**< Non-zero if the patch has been flattened. */
};

} // NAMESPACE mne_mne

#endif // FWD_SURFACE_PATCH_H
