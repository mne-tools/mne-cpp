//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_ubm_windows.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Bounded offline Scan contexts on the prepared UBM sample clock.
 */

#ifndef MNE_SCAN_UBM_WINDOWS_H
#define MNE_SCAN_UBM_WINDOWS_H

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

namespace mne
{
/** Original support and anchor, plus the offset into the prepared interval. @since 3.0.0 */
struct ScanUBMWindow
{
    static constexpr int modelRate = 200;
    static constexpr int length = 8 * modelRate;
    static constexpr int anchor = 2 * modelRate;
    static constexpr int maximum = 512;

    std::int64_t begin;
    std::int64_t sample;
    std::int64_t end;
    std::optional<std::size_t> event;
    std::int64_t modelBegin = 0;
};

/** Merge validated, ordered event contexts with the complete held-out grid before any inference. @since 3.0.0 */
inline std::expected<void, std::string> add_ubm_grid(std::vector<ScanUBMWindow>& windows, std::int64_t begin, std::int64_t end,
                                                     double rate, std::int64_t modelSamples, int stride)
{
    using Window = ScanUBMWindow;
    if (stride <= 0 || stride >= Window::length || modelSamples < Window::length) {
        return std::unexpected("Need a complete eight-second interval and an overlapping stride of 1 to 1599 model samples.");
    }
    const auto last = modelSamples - Window::length;
    const auto events = windows.size();
    std::int64_t previous = -1;
    for (auto& window : windows) {
        // Match Analyze's windows({onset - 2.0}) rounding, including half-to-even ties. Never invert it for labels.
        const double onset = static_cast<double>(window.sample - begin) / rate;
        window.modelBegin = static_cast<std::int64_t>(std::nearbyint((onset - 2.0) * Window::modelRate));
        if (window.modelBegin <= previous || window.modelBegin > last) {
            return std::unexpected("Event context outside the prepared interval or repeated on the model clock.");
        }
        previous = window.modelBegin;
    }
    const auto native = [rate](std::int64_t offset) {
        return static_cast<double>(offset) * rate / Window::modelRate;
    };
    std::size_t next = 0;
    for (std::int64_t offset = 0; offset <= last; offset += stride) {
        while (next < events && windows[next].modelBegin < offset) {
            ++next;
        }
        if (next < events && windows[next].modelBegin == offset) {
            continue;
        }
        if (windows.size() >= Window::maximum) {
            return std::unexpected("Sliding replay exceeds 512 distinct windows. Increase --ubm-stride-samples or use a shorter Analyze interval.");
        }
        // Map each boundary independently. The last resampled interval can round up by half a model sample.
        const auto left = static_cast<std::int64_t>(std::floor(native(offset)));
        const auto center = static_cast<std::int64_t>(std::nearbyint(native(offset + Window::anchor)));
        const auto right = std::min(end - begin, static_cast<std::int64_t>(std::ceil(native(offset + Window::length))));
        if (left > center || center >= right) {
            return std::unexpected("Window anchor outside its original sample support.");
        }
        windows.push_back({begin + left, begin + center, begin + right, std::nullopt, offset});
    }
    std::ranges::sort(windows, {}, &Window::modelBegin);
    return {};
}
} // namespace mne

#endif // MNE_SCAN_UBM_WINDOWS_H
