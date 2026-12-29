//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ubm_pool_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Event pooling shared by offline and acquisition-driven UBM inference.
 */

#ifndef APPS_UBM_POOL_P_H
#define APPS_UBM_POOL_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/ml/universal_brain_encoder.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdint>
#include <vector>

namespace mne::detail
{
/** Average [0, 1) s of one event's channel-major tokens after the encoder has removed padding. @since 3.0.0 */
inline Expected<std::vector<double>> pool_ubm_event(const InferenceTensor& tokens)
{
    constexpr auto patches = 1600 / UniversalBrainEncoder::tokenSamples;
    if (tokens.ndim() != 3 || tokens.shape(0) != 1 || tokens.shape(1) <= 0 || tokens.shape(1) % patches != 0 || tokens.shape(2) <= 0 || tokens.shape(2) > 768) {
        return fail(ErrorCode::InvalidArgument, "Expected one eight-second UBM token grid.");
    }
    const auto width = tokens.shape(2);
    const auto channels = tokens.shape(1) / patches;
    std::vector<double> pooled(static_cast<std::size_t>(width));
    for (std::int64_t channel = 0; channel < channels; ++channel) {
        for (const int patch : {4, 5}) {
            const auto offset = (channel * patches + patch) * width;
            for (std::int64_t feature = 0; feature < width; ++feature) {
                pooled[feature] += tokens.data()[offset + feature];
            }
        }
    }
    for (double& value : pooled) {
        if (!std::isfinite(value)) {
            return fail(ErrorCode::InvalidArgument, "Non-finite UBM event embedding.");
        }
        value /= static_cast<double>(2 * channels);
    }
    return pooled;
}
} // namespace mne::detail

#endif // APPS_UBM_POOL_P_H
