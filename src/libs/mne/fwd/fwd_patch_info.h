//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_patch_info.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Patch information (cluster of cortex vertices around each decimated source) used by orientation priors.
 *
 * @ref mne::FwdPatchInfo stores, for every decimated source vertex,
 * the list of dense-cortex vertices that map to it (the @c patch) and a
 * summary triangle normal used as the patch-averaged surface normal.
 * Required for the loose-orientation MNE prior and for patch-based
 * current-density rendering.
 */

#ifndef FWD_PATCH_INFO_H
#define FWD_PATCH_INFO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class FwdSourceSpace;

//=============================================================================================================
/**
 * Implements an MNE Patch Information (Replaces *mnePatchInfo,mnePatchInfoRec; struct of MNE-C mne_types.h).
 *
 * @brief Patch information for a single source space point including vertex members and area.
 */
class FWDSHARED_EXPORT FwdPatchInfo
{
public:
    //=========================================================================================================
    /**
     * Constructs the MNE Patch Information
     * Refactored: mne_new_patch (mne_source_space.c)
     */
    FwdPatchInfo();

    //=========================================================================================================
    /**
     * Destroys the MNE Patch Information
     * Refactored: mne_free_patch (mne_source_space.c)
     */
    ~FwdPatchInfo();

    //=========================================================================================================
    /**
     * Calculates the total surface area of this patch.
     *
     * Iterates over all member vertices of the patch. For each vertex, sums
     * one-third of the area of every neighboring triangle. The factor of 1/3
     * accounts for each triangle being shared among its three vertices. The
     * result is stored in the member variable area.
     *
     * Refactored from: calculate_patch_area (mne_patches.c).
     *
     * @param[in] s   Pointer to the source space containing the triangle mesh
     *                (neighbor triangles and triangle areas).
     */
    void calculate_area(FwdSourceSpace* s);

    //=========================================================================================================
    /**
     * Calculates the average surface normal and its deviation for this patch.
     *
     * Computes the mean normal direction (ave_nn) by summing the normals of all
     * member vertices and normalizing the result to unit length. Then computes
     * the average angular deviation (dev_nn) of each member vertex normal from
     * the mean normal, in radians, using the arccosine of the dot product.
     *
     * @param[in] s   Pointer to the source space containing vertex normals (nn)
     *                for each vertex in the mesh.
     */
    void calculate_normal_stats(FwdSourceSpace* s);

public:
    int vert;                  /**< Source vertex index this patch applies to. */
    Eigen::VectorXi memb_vert; /**< Vertex indices that constitute the patch. */
    float area;                /**< Total surface area of the patch (m^2). */
    float ave_nn[3];           /**< Average outward surface normal of the patch. */
    float dev_nn;              /**< Average angular deviation of member normals from ave_nn (radians). */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_mne

#endif // FWD_PATCH_INFO_H
