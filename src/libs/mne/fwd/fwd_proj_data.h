//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_proj_data.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     April 2017
 * @brief    Legacy MNE-C aggregator for SSP projections plus the channel list they apply to.
 *
 * @ref mne::FwdProjData ports @c mneProjDataRec - the cached state
 * kept by the C raw-data path so projection vectors do not have to be
 * rebuilt for every buffer. It owns the active @ref mne::InvProjOp, the
 * channel-name list it was assembled against and the dirty flag the C
 * tools used to invalidate the cache when the channel selection changed.
 */

#ifndef FWD_PROJ_DATA_H
#define FWD_PROJ_DATA_H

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

class FwdSurface;

//=============================================================================================================
/**
 * Replaces *projData,projDataRec struct (mne_project_to_surface.c).
 *
 * @brief Auxiliary projection data computed from InvProjOp for efficient repeated application.
 */
class FWDSHARED_EXPORT FwdProjData
{
public:
    //=========================================================================================================
    /**
     * Constructs the FwdProjData.
     *
     * @param[in] s  Surface whose triangles are precomputed (non-owning, must not be null); all triangles start active.
     */
    FwdProjData(const mne::FwdSurface* s);

    //=========================================================================================================
    /**
     * Destroys the FwdProjData.
     */
    ~FwdProjData() = default;

public:
    Eigen::VectorXf a;   /**< Triangle-local dot product r12 . r12 for each triangle. */
    Eigen::VectorXf b;   /**< Triangle-local dot product r13 . r13 for each triangle. */
    Eigen::VectorXf c;   /**< Triangle-local dot product r12 . r13 for each triangle. */
    Eigen::VectorXi act; /**< Per-triangle boolean flag: 1 if this triangle is active. */
    int nactive = 0;     /**< Number of currently active triangles. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE mne_mne

#endif // FWD_PROJ_DATA_H
