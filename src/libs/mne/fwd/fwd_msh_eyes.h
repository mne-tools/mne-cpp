//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_msh_eyes.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     April 2017
 * @brief    Mesh-viewer camera state (position, focal point, up vector, field of view).
 *
 * @ref mne::FwdMshEyes captures the camera parameters that the
 * @c tksurfer / @c mneAnalyze viewers serialised next to a scene; used
 * by mne-cpp's 3D viewers to reproduce a saved viewpoint exactly.
 */

#ifndef FWD_MSH_EYES_H
#define FWD_MSH_EYES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Eye/camera position and gaze direction for 3-D surface rendering.
 *
 * Stores left and right hemisphere viewpoints and up-vectors.
 */
class FWDSHARED_EXPORT FwdMshEyes
{
public:
    //=========================================================================================================
    /**
     * Constructs an empty FwdMshEyes.
     */
    FwdMshEyes() = default;

    //=========================================================================================================
    /**
     * Destructor.
     */
    ~FwdMshEyes() = default;

public:
    std::string name;       /**< Name of this viewpoint definition. */
    float left[3] = {};     /**< Left hemisphere viewpoint (x, y, z). */
    float right[3] = {};    /**< Right hemisphere viewpoint (x, y, z). */
    float left_up[3] = {};  /**< Left hemisphere up-vector. */
    float right_up[3] = {}; /**< Right hemisphere up-vector. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_mne

#endif // FWD_MSH_EYES_H
