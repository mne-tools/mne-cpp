//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2025-2026 MNE-CPP Authors
 *
 * @file     inv_types.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     June 2025
 * @brief    Strongly-typed enumerations that tag a source estimate with the inverse method and the orientation constraint that produced it.
 *
 * Defines @ref mne::InverseMethod (MNE, dSPM, sLORETA, eLORETA,
 * LCMV, DICS, SAM, MixedNorm, GammaMAP, DipoleFit, RapMusic, PwlRapMusic) and
 * @ref mne::SourceOrientation (fixed, free, loose). Together with the
 * @ref mne::SourceSpaceType of the source space, these tags travel
 * on every @ref mne::SourceEstimate so downstream consumers
 * (visualisation, ROI extraction, tokenisation, CSV export) can branch on
 * the algorithm and geometry that produced the data without re-inspecting
 * matrix shapes.
 */

#ifndef INV_TYPES_H
#define INV_TYPES_H

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Enumerates the inverse estimation method that produced a source estimate.
 */
enum class InverseMethod
{
    Unknown = 0,
    MNE,
    dSPM,
    sLORETA,
    eLORETA,
    LCMV,
    DICS,
    SAM,
    MixedNorm,
    GammaMAP,
    DipoleFit,
    RapMusic,
    PwlRapMusic
};

//=============================================================================================================
/**
 * Enumerates the orientation constraint used during source estimation.
 */
enum class SourceOrientation
{
    Unknown = 0,
    Fixed,
    Free,
    Loose
};

} // NAMESPACE mne_inv

#endif // INV_TYPES_H
