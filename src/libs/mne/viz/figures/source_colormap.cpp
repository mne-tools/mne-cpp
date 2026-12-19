//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_colormap.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the colours of a source estimate.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_colormap.h"
#include "colormap.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

// The q-th percentile of values as numpy's default (linear) method: between the sorted values at floor and ceil of
// q / 100 * (n - 1); values is reordered
double percentile(std::vector<double>& values, double q)
{
    const double position = q / 100.0 * static_cast<double>(values.size() - 1);
    const auto below = static_cast<std::size_t>(std::floor(position));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(below), values.end());
    const double low = values[below];
    if (below + 1 >= values.size()) {
        return low;
    }
    const double high = *std::min_element(values.begin() + static_cast<std::ptrdiff_t>(below) + 1, values.end());
    return low + (position - static_cast<double>(below)) * (high - low);
}

// mne.viz.utils.mne_analyze_colormap([0, 1, 2], format="matplotlib"): cyan at 0, blue at 0.25, grey at 0.5, red at
// 0.75, yellow at 1, linear in between
Color mne_source_map(double y)
{
    struct Stop
    {
        double at;
        std::array<double, 3> rgb;
    };
    static constexpr std::array<Stop, 5> kStops{{{0.0, {0.0, 1.0, 1.0}}, {0.25, {0.0, 0.0, 1.0}}, {0.5, {0.5, 0.5, 0.5}}, {0.75, {1.0, 0.0, 0.0}}, {1.0, {1.0, 1.0, 0.0}}}};
    const double x = std::clamp(y, 0.0, 1.0);
    std::size_t segment = 0;
    while (segment + 2 < kStops.size() && x > kStops.at(segment + 1).at) {
        ++segment;
    }
    const Stop& from = kStops.at(segment);
    const Stop& to = kStops.at(segment + 1);
    const double t = (x - from.at) / (to.at - from.at);
    const auto channel = [&](std::size_t c) {
        return static_cast<std::uint8_t>(std::lround(255.0 * (from.rgb.at(c) + t * (to.rgb.at(c) - from.rgb.at(c)))));
    };
    return Color{channel(0), channel(1), channel(2), 255};
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

bool mne::viz::is_two_sided_colormap(std::string_view name)
{
    return name == "mne" || name == "RdBu_r" || name == "coolwarm" || name == "red_blue";
}

//=============================================================================================================

std::string_view mne::viz::auto_source_colormap(bool has_negative)
{
    return has_negative ? "mne" : "hot";
}

//=============================================================================================================

SourceColorLimits mne::viz::separate_source_color_limits(SourceColorLimits limits)
{
    if (limits.lower == limits.middle && limits.middle == limits.upper) {
        if (limits.upper == 0.0) {
            limits.lower = 0.0;
            limits.middle = 1.0;
            limits.upper = 2.0;
        } else {
            limits.lower = 0.0;
            limits.middle = 0.5 * limits.upper;
        }
    } else if (limits.lower == limits.middle) {
        limits.middle = limits.lower + 1e-5 * (limits.upper - limits.lower);
    } else if (limits.middle == limits.upper) {
        // _separate_map subtracts the bump from the lower limit, which leaves the middle below it; it is meant to be
        // a tiny bit below the upper one
        limits.middle = limits.upper - 1e-5 * (limits.upper - limits.lower);
    }
    return limits;
}

//=============================================================================================================

SourceColorLimits mne::viz::auto_source_color_limits(std::span<const double> values, bool two_sided)
{
    SourceColorLimits limits{0.0, 0.0, 0.0, two_sided};
    if (values.empty()) {
        return limits;
    }
    std::vector<double> data(values.begin(), values.end());
    if (two_sided) {
        std::ranges::transform(data, data.begin(), [](double v) { return std::abs(v); });
    }
    limits.lower = percentile(data, 96.0);
    limits.middle = percentile(data, 97.5);
    limits.upper = percentile(data, 99.95);
    return limits;
}

//=============================================================================================================

Color mne::viz::source_color(std::string_view colormap, const SourceColorLimits& limits, double value)
{
    double position = 0.0;
    double alpha = 0.0;
    if (limits.two_sided) {
        // -upper, -middle, -lower, 0, lower, middle, upper to 0, 0.25, 0.5, 0.5, 0.5, 0.75, 1 of the map
        const double magnitude = std::abs(value);
        double offset = 0.0;
        if (magnitude <= limits.lower) {
            offset = 0.0;
            alpha = 0.0;
        } else if (magnitude < limits.middle) {
            const double t = (magnitude - limits.lower) / (limits.middle - limits.lower);
            offset = 0.25 * t;
            alpha = t;
        } else if (magnitude < limits.upper) {
            offset = 0.25 + 0.25 * (magnitude - limits.middle) / (limits.upper - limits.middle);
            alpha = 1.0;
        } else {
            offset = 0.5;
            alpha = 1.0;
        }
        position = value < 0.0 ? 0.5 - offset : 0.5 + offset;
    } else {
        // lower, middle, upper to 0, 0.5, 1 of the map
        if (value <= limits.lower) {
            position = 0.0;
            alpha = 0.0;
        } else if (value < limits.middle) {
            const double t = (value - limits.lower) / (limits.middle - limits.lower);
            position = 0.5 * t;
            alpha = t;
        } else if (value < limits.upper) {
            position = 0.5 + 0.5 * (value - limits.middle) / (limits.upper - limits.middle);
            alpha = 1.0;
        } else {
            position = 1.0;
            alpha = 1.0;
        }
    }
    Color color = colormap == "mne" ? mne_source_map(position) : map_color(colormap, position);
    color.a = static_cast<std::uint8_t>(std::lround(255.0 * alpha));
    return color;
}
