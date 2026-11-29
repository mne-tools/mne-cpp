//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     dig_montage.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Digitizer points with the names of their EEG electrodes, as mne.channels.DigMontage.
 */

#ifndef CORE_DIG_MONTAGE_H
#define CORE_DIG_MONTAGE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include "dig_point_set.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Digitizer points with the names of their EEG electrodes, like mne.channels.DigMontage.
 *
 * The points come in the order of mne.channels.make_dig_montage: the cardinal points (LPA, nasion,
 * RPA), HPI coils, head shape points, then the EEG electrodes. Electrodes are numbered by the last
 * three characters of their names when all of those are numbers, and 1..n otherwise; a repeated
 * name keeps its first place and its last position. All points are in digitizer coordinates
 * (FIFFV_COORD_UNKNOWN) and in metres.
 *
 * @snippet ex_fiff_api/main.cpp fiff_dig_montage_usage
 */
struct DigMontage
{
    DigPointSet dig;                   /**< The digitizer points. */
    std::vector<std::string> ch_names; /**< Names of the EEG electrodes, in the order of their points. */
};

} // namespace mne

#endif // CORE_DIG_MONTAGE_H
