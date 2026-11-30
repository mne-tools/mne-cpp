//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_events_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing event files, as mne.read_events and mne.write_events.
 */

#ifndef IO_FIFF_EVENTS_IO_H
#define IO_FIFF_EVENTS_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/base/error.h>
#include <mne/core/events.h>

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
 * Reads an event file, like mne.read_events: a FIFF file if its name holds ".fif", text otherwise.
 *
 * @param[in] path   The event file.
 *
 * @return The events, or why the file cannot be read.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Events> read_events(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Reads the event list of a FIFF file.
 *
 * @param[in] path   The FIFF file.
 *
 * @return The events, or why the file cannot be read: Io if it cannot be opened, NotFound if it
 *         holds no event list.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Events> read_events_fif(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Reads a text event file: one event per line as "sample [time] before after"; lines starting
 * with '%' or '#' are comments.
 *
 * @param[in] path   The text file.
 *
 * @return The events, or why the file cannot be read: Io if it cannot be opened, Format if a line
 *         does not start with a sample number.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Events> read_events_ascii(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Writes events, like mne.write_events: to FIFF if the name holds ".fif", as text otherwise.
 *
 * @param[in] path     The file.
 * @param[in] events   The events.
 * @param[in] sfreq    Sampling frequency for the time column of a text file; 0 writes zeros.
 *
 * @return Nothing, or why the file cannot be written.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_events(const std::filesystem::path& path, const Events& events, float sfreq = 0.0f);

//=============================================================================================================
/**
 * Writes events to a FIFF file.
 *
 * @param[in] path     The FIFF file.
 * @param[in] events   The events.
 *
 * @return Nothing, or why the file cannot be written: Format if there are no events, Io otherwise.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_events_fif(const std::filesystem::path& path, const Events& events);

//=============================================================================================================
/**
 * Writes events as text, one "sample time before after" line each, as MNE-C does.
 *
 * @param[in] path     The text file.
 * @param[in] events   The events.
 * @param[in] sfreq    Sampling frequency for the time column; 0 writes zeros.
 *
 * @return Nothing, or why the file cannot be written (Io).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_events_ascii(const std::filesystem::path& path, const Events& events, float sfreq = 0.0f);

} // namespace mne

#endif // IO_FIFF_EVENTS_IO_H
