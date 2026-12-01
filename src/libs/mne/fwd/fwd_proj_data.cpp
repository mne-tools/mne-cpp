//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fwd_proj_data.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     April 2017
 * @brief    Implementation of @ref mne::FwdProjData.
 *
 * Implements lifecycle, channel-list assembly and the on-demand rebuild
 * of the active projection operator against the current sensor set.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fwd_proj_data.h"
#include "fwd_surface.h"
#include <mne/mne/mne_triangle.h>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FwdProjData::FwdProjData(const mne::FwdSurface* s)
{
    a.resize(s->ntri);
    b.resize(s->ntri);
    c.resize(s->ntri);
    act.resize(s->ntri);

    const MNETriangle* tri = s->tris.data();
    for (int k = 0; k < s->ntri; k++, tri++) {
        a[k] = tri->r12.dot(tri->r12);
        b[k] = tri->r13.dot(tri->r13);
        c[k] = tri->r12.dot(tri->r13);

        act[k] = 1;
    }
    nactive = s->ntri;
}
