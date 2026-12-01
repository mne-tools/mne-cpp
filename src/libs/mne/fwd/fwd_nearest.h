//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_nearest.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Per-source-space-vertex nearest-cortex-vertex mapping.
 *
 * @ref mne::FwdNearest records, for each vertex of an
 * @ref mne::FwdSourceSpace, the index of and distance to the closest vertex
 * of the full cortical surface. It is the structure stored under
 * @c FIFF_MNE_SOURCE_SPACE_NEAREST / @c _NEAREST_DIST and is used to
 * map decimated source-space values back onto the dense cortex for
 * rendering and morphing.
 */

#ifndef FWD_NEAREST_H
#define FWD_NEAREST_H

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

class FwdPatchInfo;

//=============================================================================================================
/**
 * Implements the MNE Nearest description (Replaces *mneNearest,mneNearestRec; struct of MNE-C mne_types.h).
 *
 * @brief This is used in the patch definitions
 */
class FWDSHARED_EXPORT FwdNearest
{
public:
    //=========================================================================================================
    /**
     * Constructs the MNE Nearest
     */
    FwdNearest();

    //=========================================================================================================
    /**
     * Destroys the MNE Nearest
     * Refactored:  (.c)
     */
    ~FwdNearest();

public:
    int vert;            /**< Vertex index in the full surface mesh. */
    int nearest;         /**< Index of the nearest 'inuse' vertex. */
    float dist;          /**< Distance to the nearest 'inuse' vertex (meters). */
    FwdPatchInfo* patch; /**< Non-owning pointer to the patch this vertex belongs to.
                             *   Owned by FwdSourceSpace::patches (unique_ptr).
                             *   Multiple FwdNearest objects share the same FwdPatchInfo. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_mne

#endif // FWD_NEAREST_H
