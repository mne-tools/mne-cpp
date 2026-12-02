//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     nearest_source.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Per-source-space-vertex nearest-cortex-vertex mapping.
 *
 * @ref mne::NearestSource records, for each vertex of an
 * @ref mne::SourceSpace, the index of and distance to the closest vertex
 * of the full cortical surface. It is the structure stored under
 * @c FIFF_MNE_SOURCE_SPACE_NEAREST / @c _NEAREST_DIST and is used to
 * map decimated source-space values back onto the dense cortex for
 * rendering and morphing.
 */

#ifndef FWD_NEAREST_SOURCE_H
#define FWD_NEAREST_SOURCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>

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

class SourcePatch;

//=============================================================================================================
/**
 * Implements the MNE Nearest description (Replaces *mneNearest,mneNearestRec; struct of MNE-C mne_types.h).
 *
 * @brief This is used in the patch definitions
 */
class FWDSHARED_EXPORT NearestSource
{
public:
    //=========================================================================================================
    /**
     * Constructs the MNE Nearest
     */
    NearestSource();

    //=========================================================================================================
    /**
     * Destroys the MNE Nearest
     * Refactored:  (.c)
     */
    ~NearestSource();

public:
    int vert;           /**< Vertex index in the full surface mesh. */
    int nearest;        /**< Index of the nearest 'inuse' vertex. */
    float dist;         /**< Distance to the nearest 'inuse' vertex (meters). */
    SourcePatch* patch; /**< Non-owning pointer to the patch this vertex belongs to.
                             *   Owned by SourceSpace::patches (unique_ptr).
                             *   Multiple NearestSource objects share the same SourcePatch. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne

#endif // FWD_NEAREST_SOURCE_H
