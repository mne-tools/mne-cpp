//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     dig_point.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Jana Kiesel <jana.kiesel@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           doerfelruben@aol.com <rdorfel@mgh.harvard.edu>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     October 2012
 * @brief    Single digitization point (FIFF_DIG_POINT) with kind (cardinal/HPI/EEG/extra), identifier and 3D coordinates.
 *
 * The Polhemus / optical digitizer used for MEG/EEG coregistration writes
 * one @c FIFF_DIG_POINT tag per landmark into the @c FIFFB_ISOTRAK block.
 * Each tag carries a kind (@c FIFFV_POINT_CARDINAL for nasion / LPA / RPA,
 * @c FIFFV_POINT_HPI for head-position-indicator coils, @c FIFFV_POINT_EEG
 * for electrode positions, @c FIFFV_POINT_EXTRA for additional head-shape
 * samples), a per-kind index, and the (x, y, z) position in metres in the
 * @c FIFFV_COORD_HEAD frame.
 *
 * @ref mne::DigPoint wraps that record. The point cloud assembled from
 * all dig points drives head-shape based coregistration and the iterative
 * closest-point fit in @c mne_analyze, mirroring the
 * @c info['dig'] list consumed by @c mne.io.Info in MNE-Python.
 */

#ifndef CORE_DIG_POINT_H
#define CORE_DIG_POINT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief One digitizer point: kind (cardinal/HPI/EEG/extra), ident, 3D position in @c FIFFV_COORD_HEAD.
 *
 * Field layout matches @c fiffDigPointRec on disk. The (@c kind, @c ident)
 * pair is the lookup key used everywhere else in the codebase — for
 * example, the LPA/Nasion/RPA fiducials are found by searching for
 * @c kind == @c FIFFV_POINT_CARDINAL and @c ident == 1 / 2 / 3.
 *
 * @snippet ex_fiff_api/main.cpp fiff_dig_point_set_usage
 */
class CORESHARED_EXPORT DigPoint
{
public:
    //=========================================================================================================
    /**
     * Constructs the digitization point description
     */
    DigPoint();

    //=========================================================================================================
    /**
     * Destroys the digitization point description
     */
    ~DigPoint() = default;

public:
    std::int32_t kind;        /**< FIFFV_POINT_CARDINAL, FIFFV_POINT_HPI, FIFFV_POINT_EXTRA or FIFFV_POINT_EEG. */
    std::int32_t ident;       /**< Number identifying this point. */
    float r[3];               /**< Point location. */
    std::int32_t coord_frame; /**< Newly added to stay consistent with fiff MATLAB implementation. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

} // NAMESPACE

#endif // CORE_DIG_POINT_H
