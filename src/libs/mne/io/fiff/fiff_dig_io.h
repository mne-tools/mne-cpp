//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_dig_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing digitizer points and digitizer data in FIFF files.
 *
 * The functions read and write the @ref mne::DigPointSet and @ref mne::DigitizerData of mne_core,
 * as @c mne.channels.read_dig_fif and @c mne.io.write_dig do in MNE-Python.
 */

#ifndef IO_FIFF_DIG_IO_H
#define IO_FIFF_DIG_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/base/error.h>
#include <mne/core/digitizer_data.h>
#include <mne/core/dig_point_set.h>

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
// FORWARD DECLARATIONS
//=============================================================================================================

class FiffStream;

//=============================================================================================================
/**
 * Reads the digitizer points of a FIFF file (the FIFFB_ISOTRAK block), as mne.channels.read_dig_fif.
 *
 * @param[in] path   The FIFF file.
 *
 * @return The points, or why the file cannot be read.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<DigPointSet> read_dig_fif(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Reads the digitizer points of a FIFF stream (the FIFFB_ISOTRAK block); a closed stream is opened and closed
 * again.
 *
 * @param[in] stream   The FIFF stream.
 *
 * @return The points, or why the stream cannot be read.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<DigPointSet> read_dig_fif(FiffStream& stream);

//=============================================================================================================
/**
 * Writes digitizer points to a new FIFF file, in a measurement info block, as mne.io.write_dig.
 *
 * @param[in] path   The FIFF file to create.
 * @param[in] dig    The points.
 *
 * @return Nothing, or why the file cannot be written.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_dig(const std::filesystem::path& path, const DigPointSet& dig);

//=============================================================================================================
/**
 * Writes digitizer points to a FIFF stream: a measurement info block with the FIFFB_ISOTRAK block of the points.
 *
 * @param[in] stream   The FIFF stream.
 * @param[in] dig      The points.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT void write_dig(FiffStream& stream, const DigPointSet& dig);

//=============================================================================================================
/**
 * Reads the digitizer data (points, MRI fiducials and the head -> MRI transform) of a FIFF file.
 *
 * @param[in] path   The FIFF file.
 *
 * @return The digitizer data, or why the file cannot be read.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<DigitizerData> read_digitizer_data(const std::filesystem::path& path);

} // namespace mne

#endif // IO_FIFF_DIG_IO_H
