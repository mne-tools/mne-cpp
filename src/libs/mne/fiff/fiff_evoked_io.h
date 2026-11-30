//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_evoked_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing evoked responses in FIFF files, as mne.read_evokeds and mne.write_evokeds.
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
#include <mne/core/evoked_set.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <vector>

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


//=============================================================================================================
/**
 * Reads evoked data sets of a FIFF file in one pass, like mne.read_evokeds.
 *
 * @param[in] path         The file.
 * @param[in] conditions   Indices or comments of the averages to read, in this order; empty reads all.
 * @param[in] baseline     Interval to subtract the mean of, or none for no baseline correction.
 * @param[in] proj         Apply the SSP projectors of the file.
 *
 * @return The evoked data sets, or why the file does not hold them.
 *
 * @since 3.0.0
 */
[[nodiscard]] FIFFSHARED_EXPORT mne::Expected<EvokedSet> read_evokeds(const std::filesystem::path& path,
                                                                      const std::vector<Evoked::Condition>& conditions = {},
                                                                      const Evoked::Baseline& baseline = {},
                                                                      bool proj = true);

//=============================================================================================================
/**
 * Writes evoked data sets to a FIFF file, like mne.write_evokeds.
 *
 * @param[in] path      The file.
 * @param[in] evokeds   The evoked data sets.
 *
 * @return Nothing, or why the file cannot be written.
 *
 * @since 3.0.0
 */
[[nodiscard]] FIFFSHARED_EXPORT mne::Expected<void> write_evokeds(const std::filesystem::path& path, const EvokedSet& evokeds);

} // namespace mne

#endif // FIFF_EVOKED_IO_H
