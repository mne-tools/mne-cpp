//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     annotations.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Implementation of @ref Annotation / @ref Annotations, including the JSON and CSV serializers.
 *
 * FiffStream reads and writes them under @c FIFFB_MNE_ANNOTATIONS. The JSON and
 * CSV paths exist so the same annotations can be exchanged with BIDS
 * sidecars and external scoring tools that do not parse FIFF.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "annotations.h"

#include "channel_name.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;


//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void Annotations::append(double onset, double duration, std::string description, std::vector<std::string> ch_names)
{
    m_annotations.push_back({onset, duration, std::move(description), std::move(ch_names), {}, {}});
}

//=============================================================================================================

int Annotations::onset_to_sample(std::size_t index, double sfreq, int first_sample) const
{
    return static_cast<int>(m_annotations[index].onset * sfreq) + first_sample;
}

//=============================================================================================================

int Annotations::end_to_sample(std::size_t index, double sfreq, int first_sample) const
{
    const Annotation& a = m_annotations[index];
    return static_cast<int>((a.onset + a.duration) * sfreq) + first_sample;
}

//=============================================================================================================

Annotations Annotations::select(std::string_view prefix) const
{
    Annotations result;
    std::ranges::copy_if(m_annotations, std::back_inserter(result.m_annotations), [prefix](const Annotation& a) {
        return a.description.starts_with(prefix);
    });
    return result;
}

//=============================================================================================================

Annotations Annotations::select_by_channel(std::string_view ch_name) const
{
    Annotations result;
    std::ranges::copy_if(m_annotations, std::back_inserter(result.m_annotations), [ch_name](const Annotation& a) {
        return a.ch_names.empty() || has_channel(a.ch_names, ch_name);
    });
    return result;
}

//=============================================================================================================

Annotations Annotations::crop(double tmin, double tmax) const
{
    Annotations result;
    for (const Annotation& a : m_annotations) {
        if (a.onset > tmax || a.onset + a.duration < tmin) {
            continue;
        }
        Annotation clipped = a;
        if (clipped.onset < tmin) {
            clipped.duration -= tmin - clipped.onset;
            clipped.onset = tmin;
        }
        clipped.duration = std::min(clipped.duration, tmax - clipped.onset);
        result.m_annotations.push_back(std::move(clipped));
    }
    return result;
}

//=============================================================================================================
