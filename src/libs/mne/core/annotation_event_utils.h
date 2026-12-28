//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     annotation_event_utils.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Conversion helpers between FIFF annotations and the integer stim-channel event list used by epoching / averaging.
 *
 * Two representations coexist in MNE workflows: free-text @ref
 * mne::Annotation entries (onset / duration / description) and integer
 * (sample, prev, code) event triples extracted from a stim channel or
 * fed to @c mne.Epochs. These functions map between event samples and
 * annotation onsets in seconds. Durations and previous stimulus values
 * are not preserved. Include @c <mne/math/math.h> for the owning matrix
 * returned by events_from_annotations().
 *
 * @snippet ex_core_api/main.cpp fiff_annotations_usage
 */

#ifndef CORE_ANNOTATION_EVENT_UTILS_H
#define CORE_ANNOTATION_EVENT_UTILS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include "annotations.h"
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Converts events to annotations, like mne.annotations_from_events.
 *
 * Each event becomes a point annotation at (sample - first_sample) / sfreq, described by the label of
 * its id (the third column) or, without a label, by the id itself.
 *
 * @param[in] events          Borrowed column-major event table, one row [sample, before, id] per event.
 * @param[in] sfreq           Sampling frequency in Hz.
 * @param[in] event_desc      Label of each event id.
 * @param[in] first_sample    First sample of the recording.
 *
 * @return One annotation per event in seconds; none for fewer than three columns, nonpositive or
 *         nonfinite @p sfreq, or unrepresentable onsets.
 * @since 3.0.0
 */
CORESHARED_EXPORT Annotations annotations_from_events(MatrixView<const int> events,
                                                      double sfreq,
                                                      const std::map<int, std::string>& event_desc = {},
                                                      int first_sample = 0);

//=============================================================================================================
/**
 * Converts annotations to events, like mne.events_from_annotations.
 *
 * Each annotation becomes a row [sample, 0, id], with the id of its description in @p event_id or,
 * failing that, the description read as an integer, or 0.
 *
 * @param[in] annotations    The annotations.
 * @param[in] sfreq          Sampling frequency in Hz.
 * @param[in] event_id       Id of each description.
 * @param[in] first_sample   First sample of the recording.
 *
 * @return A column-major N x 3 matrix, one row per annotation. Onsets are rounded to the nearest sample
 *         (ties to even) before adding @p first_sample. Empty input, nonpositive or nonfinite @p sfreq,
 *         or a sample outside the integer range yields a 0 x 3 matrix.
 * @since 3.0.0
 */
CORESHARED_EXPORT Matrix<int> events_from_annotations(const Annotations& annotations,
                                                      double sfreq,
                                                      const std::map<std::string, int, std::less<>>& event_id = {},
                                                      int first_sample = 0);

//=============================================================================================================
/**
 * Counts annotations by description, like mne.count_annotations.
 *
 * @param[in] annotations   The annotations.
 *
 * @return The number of annotations with each description.
 */
CORESHARED_EXPORT std::map<std::string, int, std::less<>> count_annotations(const Annotations& annotations);

} // namespace mne

#endif // CORE_ANNOTATION_EVENT_UTILS_H
