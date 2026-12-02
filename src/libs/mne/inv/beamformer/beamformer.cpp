//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     beamformer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of the @ref mne::Beamformer container.
 *
 * Implements the default constructor and the small bookkeeping methods.
 * All non-inline accessors return shape information derived from the
 * held weight matrices; the heavy numerical work lives in
 * @ref BeamformerCompute and the @c make / @c apply members of
 * @ref LCMV and @ref DICS.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "beamformer.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Beamformer::Beamformer()
: isFreOri(false)
, nSourcesTotal(0)
, weightNorm(BeamformerWeightNorm::None)
, pickOri(BeamformerPickOri::None)
, inversion(BeamformerInversion::Matrix)
, reg(0.05)
, rank(0)
{
}
