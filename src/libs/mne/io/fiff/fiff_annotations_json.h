//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_annotations_json.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    JSON form of annotation channel names and extras, shared by the FIFF and JSON annotation files (internal).
 */

#ifndef IO_FIFF_ANNOTATIONS_JSON_H
#define IO_FIFF_ANNOTATIONS_JSON_H

#include <mne/core/annotations.h>

#include <mne/base/json.h>

#include <string>
#include <vector>

namespace mne
{

/**
 * @param[in] names   Channel names.
 *
 * @return The names as a JSON array of strings.
 */
mne::JSONArray names_to_json(const std::vector<std::string>& names);

/**
 * @param[in] array   A JSON array of strings.
 *
 * @return The strings.
 */
std::vector<std::string> names_from_json(const mne::JSONArray& array);

/**
 * @param[in] extras   Annotation extras.
 *
 * @return The extras as a JSON object.
 */
mne::JSONObject extras_to_json(const Annotation::Extras& extras);

/**
 * @param[in] object   A JSON object.
 *
 * @return Its values as extras; values other than null, bool, number or string are skipped.
 */
Annotation::Extras extras_from_json(const mne::JSONObject& object);

/**
 * @param[in] annotations   Annotations.
 *
 * @return Their channel names as json.dumps writes the tuple of tuples MNE-Python stores in FIFF_MNE_EPOCHS_DROP_LOG.
 */
std::string channel_names_python_json(const Annotations& annotations);

/**
 * @param[in] annotations   Annotations.
 *
 * @return Their extras as json.dumps writes the list of dicts MNE-Python stores in FIFF_FREE_LIST (floats as Python
 *         writes them, e.g. 1.0, so MNE-Python reads them back as floats).
 */
std::string extras_python_json(const Annotations& annotations);

} // namespace mne

#endif // IO_FIFF_ANNOTATIONS_JSON_H
