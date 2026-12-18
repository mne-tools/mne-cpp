//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_annotations_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Annotation files as mne.Annotations.save writes and mne.read_annotations reads them (-annot.fif, MNE text,
 *           MNE CSV) and as JSON, and placing annotations in a recording as Raw.set_annotations does.
 *
 * FIFFStream::read_annotations() and FIFFStream::write_annotations() read and write the annotation block of FIFF files.
 */

#ifndef IO_FIFF_ANNOTATIONS_IO_H
#define IO_FIFF_ANNOTATIONS_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include <mne/base/error.h>
#include <mne/core/annotations.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Annotations with the time origin of their onsets, as an mne.Annotations object holds them: onsets in seconds
 * after orig_time, or, without orig_time, after the first sample of the recording they belong to.
 *
 * @snippet ex_core_api/main.cpp fiff_annotations_usage
 *
 * @since 3.0.0
 */
struct IOSHARED_EXPORT TimedAnnotations
{
    /** A UTC time with microseconds, as FIFF and MNE-Python keep them. */
    using Time = std::chrono::sys_time<std::chrono::microseconds>;

    Annotations annotations;       /**< The annotations. */
    std::optional<Time> orig_time; /**< UTC time origin of the onsets, as mne.Annotations.orig_time. */
};

//=============================================================================================================
/**
 * Reads an annotation file by its extension, as mne.read_annotations: ".fif" (the FIFFB_MNE_ANNOTATIONS block of an
 * -annot.fif or a raw file), ".txt" (MNE text: "# MNE-Annotations", "# orig_time : ...", onsets in seconds), ".csv"
 * (MNE CSV: onsets as dates; the first date is the time origin, the date 1970-01-01 00:00:00 none) and ".json"
 * (MNE-CPP's {"orig_time", "annotations": [...]}). The annotations are sorted by onset and duration as mne.Annotations
 * sorts them. Unlike MNE-Python, the text reader also takes an orig_time without microseconds or with 'T' (MNE-Python
 * drops it and counts the onsets from the first sample), and the CSV reader takes onsets in seconds (no time origin)
 * where MNE-Python reads them as nanoseconds since 1970.
 *
 * @param[in] path   The file.
 *
 * @return The annotations, or why the file cannot be read (Io, Format, NotFound for a FIFF file without annotations).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<TimedAnnotations> read_annotations(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Writes an annotation file by its extension, as mne.Annotations.save: ".fif" (FIFF annotations block; the name should
 * end in -annot.fif), ".txt" (MNE text) or ".csv" (MNE CSV, onsets as dates truncated to microseconds), or ".json".
 * The text format cannot hold descriptions, channel names or extras with a comma, '#' or a line break, and the CSV
 * format needs a time origin (MNE-Python reads its first date as one): those are refused instead of written in a form
 * MNE-Python reads differently.
 *
 * @param[in] path          The file.
 * @param[in] annotations   The annotations.
 *
 * @return Nothing, or why the file cannot be written (InvalidArgument for another extension or what the format
 *         cannot hold, Io).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<void> write_annotations(const std::filesystem::path& path, const TimedAnnotations& annotations);

//=============================================================================================================
/**
 * Places annotations in a recording as Raw.set_annotations does: with orig_time, the onsets are moved from it to the
 * measurement date, without one they count from the first sample; the annotations are cropped to the recording in
 * microseconds as mne.Annotations.crop does.
 *
 * @param[in] annotations   The annotations, e.g. of read_annotations().
 * @param[in] info          The measurement info of the recording: its measurement date and channels.
 * @param[in] first_sample  The first sample of the recording (first_samp).
 * @param[in] samples       The number of samples of the recording.
 * @param[out] omitted      If given, the number of annotations outside the recording.
 *
 * @return The annotations with onsets in seconds from the first sample, or InvalidArgument for annotations with an
 *         orig_time in a recording without measurement date or with channels the recording does not have.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT mne::Expected<Annotations>
annotations_in_recording(const TimedAnnotations& annotations, const Info& info, int first_sample, int samples, std::size_t* omitted = nullptr);

//=============================================================================================================
/**
 * The annotations of a recording for an annotation file, as raw.annotations.save writes them: with a measurement
 * date the onsets count from it (orig_time = meas_date, onset = first_time + time from the first sample); without one
 * they count from the first sample and have no orig_time, so that mne.read_annotations followed by
 * Raw.set_annotations places them where they were.
 *
 * @param[in] annotations   The annotations, onsets in seconds from the first sample.
 * @param[in] info          The measurement info of the recording.
 * @param[in] first_sample  The first sample of the recording (first_samp).
 *
 * @return The annotations with their time origin.
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT TimedAnnotations annotations_of_recording(const Annotations& annotations, const Info& info, int first_sample);

//=============================================================================================================
/**
 * @param[in] info  A measurement info.
 *
 * @return Its measurement date as a UTC time; none for MNE-Python's DATE_NONE (0, 2^31 - 1) or MNE-CPP's (-1, 0).
 *
 * @since 3.0.0
 */
[[nodiscard]] IOSHARED_EXPORT std::optional<TimedAnnotations::Time> measurement_date(const Info& info);

} // namespace mne

#endif // IO_FIFF_ANNOTATIONS_IO_H
