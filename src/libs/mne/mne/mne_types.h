//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     mne_types.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     December 2016
 * @brief    Legacy MNE-C constants and shared typedefs used across mne_mne structures.
 *
 * Mirrors a curated subset of the @c mne_types.h shipped with the
 * original MNE C tooling so ported code can continue to refer to the
 * familiar constants (source-space types, channel-selection origins, CTF
 * compensation grades, the default trigger channel) without dragging the
 * full C header tree into every consumer. It holds constants only and
 * includes no other mne_mne header.
 */

#ifndef MNE_TYPES_H
#define MNE_TYPES_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// SOURCE-SPACE TYPE CONSTANTS
//=============================================================================================================

/**
 * @name Source-space types
 * Discriminators for the @c type field in MNESurfaceOrVolume / MNESourceSpace.
 * @{
 */
inline constexpr auto MNE_SOURCE_SPACE_UNKNOWN = -1; /**< Type not yet determined. */
inline constexpr auto MNE_SOURCE_SPACE_SURFACE = 1;  /**< FsSurface-based source space. */
inline constexpr auto MNE_SOURCE_SPACE_VOLUME = 2;   /**< Volumetric (3-D grid) source space. */
inline constexpr auto MNE_SOURCE_SPACE_DISCRETE = 3; /**< Discrete point set. */
/** @} */

} // namespace mne

#endif // MNE_TYPES_H
