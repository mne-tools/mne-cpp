//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     nearest_source.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     January 2017
 * @brief    Implementation of @ref mne::NearestSource.
 *
 * Provides constructors and the FIFF reader for the nearest-vertex /
 * nearest-distance tags.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "nearest_source.h"
#include "source_patch.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

NearestSource::NearestSource()
{
}

//=============================================================================================================

NearestSource::~NearestSource()
{
}
