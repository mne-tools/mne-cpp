//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     beamformer_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_beamformer() and write_beamformer(): LCMV and DICS filters in MNE-Python's HDF5 format
 *           (TASK 29, T29.2).
 */

#ifndef INV_BEAMFORMER_IO_H
#define INV_BEAMFORMER_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "beamformer.h"

#include <mne/base/error.h>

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
 * Reads the LCMV or DICS filter MNE-Python saved (filters.save, read by mne.beamformer.read_beamformer): the
 * weights (one matrix per frequency for DICS), whitener, SSP projector, channels, the vertices of each source
 * space, source normals, pick_ori, weight_norm, inversion, rank, max_power_ori, src_type, subject and, for DICS,
 * the frequencies of its CSD. LCMV::applyLCMV and DICS::applyDICSCsd apply it as MNE-Python's apply_lcmv and
 * apply_dics_csd do.
 *
 * MNE-Python stores the weights complex; MNE-CPP's filters are real, so a filter with non-zero imaginary parts
 * (DICS with real_filter=False) gives Unsupported. The data and noise covariances and the CSD of the file are not
 * kept (applying a filter does not need them).
 *
 * @param[in] path   The -lcmv.h5 or -dics.h5 file.
 *
 * @return The filter; Unsupported for complex filters, Format for a file that is not a beamformer.
 *
 * @since 3.0.0
 */
[[nodiscard]] INVSHARED_EXPORT Expected<Beamformer> read_beamformer(const std::filesystem::path& path);

/**
 * Writes @p filters as MNE-Python's Beamformer.save does, so that read_beamformer reads them back and
 * apply_lcmv / apply_dics_csd apply them as MNE-CPP does (is_ssp True: the projector is checked against the
 * data's).
 *
 * @param[in] path      The file (MNE-Python's name ends in -lcmv.h5 or -dics.h5).
 * @param[in] filters   The filter.
 *
 * @return Nothing, or InvalidArgument for a filter whose weights, channels and sources do not agree.
 *
 * @since 3.0.0
 */
[[nodiscard]] INVSHARED_EXPORT Expected<void> write_beamformer(const std::filesystem::path& path, const Beamformer& filters);

} // namespace mne

#endif // INV_BEAMFORMER_IO_H
