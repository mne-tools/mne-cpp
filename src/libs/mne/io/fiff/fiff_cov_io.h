//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_cov_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing covariance matrices in FIFF files, as mne.read_cov and mne.write_cov.
 */

#ifndef IO_FIFF_COV_IO_H
#define IO_FIFF_COV_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/base/error.h>
#include <mne/core/covariance.h>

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
 * Reads the noise covariance stored in a FIFF file, like mne.read_cov.
 *
 * @param[in] path   The file.
 *
 * @return The covariance, or why the file holds none.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Covariance> read_cov(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Writes a covariance to a new FIFF file, like mne.write_cov.
 *
 * @param[in] path   Output file.
 * @param[in] cov    The covariance.
 *
 * @return Nothing, or why the file cannot be written.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_cov(const std::filesystem::path& path, const Covariance& cov);

} // namespace mne

#endif // IO_FIFF_COV_IO_H
