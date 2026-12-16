//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     annotations_crop_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private: annotations as MNE-Python's Raw.set_annotations keeps them, for the readers of mne_io.
 */

#ifndef IO_ANNOTATIONS_CROP_P_H
#define IO_ANNOTATIONS_CROP_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/annotations.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne::detail
{

/**
 * Crops annotations to [0, end] as mne.Annotations.crop does when Raw.set_annotations sets them: in
 * datetime.timedelta, so onsets fall on whole microseconds, NaN durations become zero (crop rebinds them), and a
 * duration clipped at the end is the difference of the two microsecond times; other durations are kept.
 *
 * @param[in] annotations   The annotations, onsets in seconds from the first sample.
 * @param[in] end           The end of the data in seconds (samples / sfreq).
 *
 * @return The annotations MNE-Python keeps.
 */
inline Annotations crop_annotations_as_set(const Annotations& annotations, double end)
{
    const double endUs = std::nearbyint(end * 1e6);
    Annotations out;
    for (std::size_t i = 0; i < annotations.size(); ++i) {
        const Annotation& a = annotations[i];
        double onsetUs = std::nearbyint(a.onset * 1e6);
        const double kept = std::isnan(a.duration) ? 0.0 : a.duration;
        const double offsetUs = onsetUs + std::nearbyint(kept * 1e6);
        if (onsetUs > endUs || offsetUs < 0.0) {
            continue;
        }
        const bool left = onsetUs < 0.0;
        const bool right = offsetUs > endUs;
        onsetUs = left ? 0.0 : onsetUs;
        const double duration = left || right ? ((right ? endUs : offsetUs) - onsetUs) / 1e6 : kept;
        out.append(onsetUs / 1e6, duration, a.description, a.ch_names);
    }
    return out;
}

} // namespace mne::detail

#endif // IO_ANNOTATIONS_CROP_P_H
