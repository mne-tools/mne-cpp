//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_evoked_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading one evoked response of a FIFF file, as mne.read_evokeds with a condition.
 */

#ifndef FIFF_EVOKED_IO_H
#define FIFF_EVOKED_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_global.h"
#include "fiff_types.h"
#include <mne/base/error.h>
#include <mne/core/constants.h>
#include <mne/core/evoked.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Reads one evoked data set of a FIFF file, like mne.read_evokeds.
 *
 * @param[in] path        The file.
 * @param[in] condition   Index of the data set, or its comment together with @p kind.
 * @param[in] baseline    Interval to subtract the mean of, or none for no baseline correction.
 * @param[in] proj        Apply the SSP projectors of the file.
 * @param[in] kind        FIFFV_ASPECT_AVERAGE or FIFFV_ASPECT_STD_ERR; selects among sets of the same comment.
 *
 * @return The evoked data, or why the file holds none matching @p condition.
 *
 * @since 3.0.0
 */
[[nodiscard]] FIFFSHARED_EXPORT mne::Expected<Evoked> read_evoked(const std::filesystem::path& path,
                                                                  const Evoked::Condition& condition = 0,
                                                                  const Evoked::Baseline& baseline = {},
                                                                  bool proj = true,
                                                                  fiff_int_t kind = FIFFV_ASPECT_AVERAGE);


} // namespace mne

#endif // FIFF_EVOKED_IO_H
