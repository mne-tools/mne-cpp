//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_coupling.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Definition of the @ref mne::SourceCoupling default constructor.
 *
 * Initialises the empty grid-index and moment vectors plus the time
 * window to zero, so an @ref SourceCoupling produced by aggregate
 * initialisation has well-defined defaults for the fields that
 * downstream code reads unconditionally.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_coupling.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SourceCoupling::SourceCoupling()
: tmin(0.0f)
, tmax(0.0f)
{
}
