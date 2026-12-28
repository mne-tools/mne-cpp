//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     annotation_event_utils.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of the annotation ↔ event conversion helpers declared in @ref annotation_event_utils.h.
 *
 * Mirrors @c mne.events_from_annotations / @c mne.annotations_from_events
 * in MNE-Python.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "annotation_event_utils.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <limits>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE FUNCTIONS
//=============================================================================================================

Annotations mne::annotations_from_events(MatrixView<const int> events,
                                         double sfreq,
                                         const std::map<int, std::string>& event_desc,
                                         int first_sample)
{
    Annotations annotations;
    if (events.extent(0) == 0 || events.extent(1) < 3) {
        return annotations;
    }
    if (!std::isfinite(sfreq) || sfreq <= 0.0) {
        mne::Log::warning("annotations_from_events: sfreq must be finite and positive, got {:f}", sfreq);
        return annotations;
    }
    for (std::size_t i = 0; i < events.extent(0); ++i) {
        const int id = events[i, 2];
        const auto label = event_desc.find(id);
        const double onset = (static_cast<double>(events[i, 0]) - first_sample) / sfreq;
        if (!std::isfinite(onset)) {
            mne::Log::warning("annotations_from_events: event {} has an unrepresentable onset", i);
            return {};
        }
        annotations.append(onset, 0.0, label != event_desc.end() ? label->second : std::to_string(id));
    }
    return annotations;
}

//=============================================================================================================

Matrix<int> mne::events_from_annotations(const Annotations& annotations,
                                         double sfreq,
                                         const std::map<std::string, int, std::less<>>& event_id,
                                         int first_sample)
{
    if (annotations.empty()) {
        return Matrix<int>(0, 3);
    }
    if (!std::isfinite(sfreq) || sfreq <= 0.0) {
        mne::Log::warning("events_from_annotations: sfreq must be finite and positive, got {:f}", sfreq);
        return Matrix<int>(0, 3);
    }
    Matrix<int> result(annotations.size(), 3); // The previous stimulus column stays zero-initialized.
    std::size_t row = 0;
    for (const Annotation& a : annotations) {
        const auto id = event_id.find(a.description);
        const double sample = std::nearbyint(a.onset * sfreq) + first_sample;
        if (!std::isfinite(sample) || sample < std::numeric_limits<int>::min() || sample > std::numeric_limits<int>::max()) {
            mne::Log::warning("events_from_annotations: annotation {} is outside the event sample range", row);
            return Matrix<int>(0, 3);
        }
        result[row, 0] = static_cast<int>(sample);
        result[row, 2] = id != event_id.end() ? id->second : mne::to_int(a.description).value_or(0);
        ++row;
    }
    return result;
}

//=============================================================================================================

std::map<std::string, int, std::less<>> mne::count_annotations(const Annotations& annotations)
{
    std::map<std::string, int, std::less<>> counts;
    for (const Annotation& a : annotations) {
        ++counts[a.description];
    }
    return counts;
}
