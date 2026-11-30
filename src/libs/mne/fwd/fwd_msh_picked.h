//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_msh_picked.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     April 2017
 * @brief    Picked vertices / triangles on a mesh display surface.
 *
 * @ref mne::FwdMshPicked stores the indices selected by the user in
 * the legacy mesh viewer together with the kind of selection (vertex,
 * label, ROI). Used to round-trip @c tksurfer selection state into
 * mne-cpp.
 */

#ifndef FWD_MSH_PICKED_H
#define FWD_MSH_PICKED_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_global.h"

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
/**
 * Replaces *mshPicked, mshPickedRec struct (analyze_types.c).
 *
 * @brief Picked point on a displayed surface storing vertex index, coordinates, and source value.
 */
class FWDSHARED_EXPORT FwdMshPicked
{
public:
    int vert = 0;        /**< Index of the picked vertex. */
    bool sparse = false; /**< Whether this is an isolated point. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_mne

#endif // FWD_MSH_PICKED_H
