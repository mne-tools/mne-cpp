//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_annotations_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing annotations as JSON and CSV files, as mne.read_annotations and Annotations.save.
 *
 * FiffStream::read_annotations() and FiffStream::write_annotations() read and write them in FIFF files.
 */

#ifndef IO_FIFF_ANNOTATIONS_IO_H
#define IO_FIFF_ANNOTATIONS_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/base/error.h>
#include <mne/core/annotations.h>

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
 * Reads annotations from a .json or .csv file; other extensions are tried as JSON, then as CSV.
 *
 * @param[in] path   The file.
 *
 * @return The annotations, or why the file cannot be read.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Annotations> read_annotations(const std::filesystem::path& path);


//=============================================================================================================
/**
 * Reads annotations from a JSON file ({"annotations": [{"onset", "duration", "description",
 * "channel_names", "comment", "extras"}, ...]}).
 *
 * @param[in] path   The file.
 *
 * @return The annotations, or why the file cannot be read (Io or Format).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Annotations> read_annotations_json(const std::filesystem::path& path);


//=============================================================================================================
/**
 * Reads annotations from a CSV file ("onset,duration,description" after a header row); rows
 * whose onset or duration is not a number are skipped.
 *
 * @param[in] path   The file.
 *
 * @return The annotations, or why the file cannot be read (Io).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Annotations> read_annotations_csv(const std::filesystem::path& path);


//=============================================================================================================
/**
 * Writes the annotations to a .csv file, or to JSON for any other extension.
 *
 * @param[in] path   The file.
 * @param[in] annotations   The annotations.
 *
 * @return Nothing, or why the file cannot be written (Io).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_annotations(const std::filesystem::path& path, const Annotations& annotations);


//=============================================================================================================
/**
 * Writes the annotations to a JSON file.
 *
 * @param[in] path   The file.
 * @param[in] annotations   The annotations.
 *
 * @return Nothing, or why the file cannot be written (Io).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_annotations_json(const std::filesystem::path& path, const Annotations& annotations);


//=============================================================================================================
/**
 * Writes onset, duration and description of the annotations to a CSV file.
 *
 * @param[in] path   The file.
 * @param[in] annotations   The annotations.
 *
 * @return Nothing, or why the file cannot be written (Io).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_annotations_csv(const std::filesystem::path& path, const Annotations& annotations);


} // namespace mne

#endif // IO_FIFF_ANNOTATIONS_IO_H
