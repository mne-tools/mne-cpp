//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     gradient_solver.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Closed-form trapezoidal gradient lobes on the raster.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "gradient_solver.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::detail;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr double tolerance = 1.0 + 1e-12;

/** Whether ramps of @p ramp ticks keep the slew rate for a lobe of @p magnitude in @p duration ticks. */
bool keeps_slew(double magnitude, std::int32_t ramp, std::int32_t duration, double dt, double max_slew) noexcept MNE_NONBLOCKING
{
    const double amplitude = magnitude / ((duration - ramp) * dt);
    return amplitude / (ramp * dt) <= max_slew * tolerance;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::int32_t mne::detail::ticks_for(MRTime duration, MRTime raster) noexcept MNE_NONBLOCKING
{
    return static_cast<std::int32_t>(std::ceil((duration / raster).si() - 1e-9));
}

//=============================================================================================================

TrapezoidFit mne::detail::fit_trapezoid(MRGradientMoment area, std::int32_t duration, const GradientLimits& limits) noexcept MNE_NONBLOCKING
{
    const double magnitude = std::abs(area.si());
    if (magnitude == 0.0) {
        return {Trapezoid{}, true};
    }
    if (duration < 2) {
        return {Trapezoid{}, false};
    }
    const double dt = limits.raster.si();
    const double slew = limits.max_slew.si();
    // r (D - r) >= K grows with r up to D / 2: the smallest ramp is the lower root, rounded up and checked exactly
    const double k = magnitude / (slew * tolerance * dt * dt);
    const double d = duration;
    const double discriminant = d * d - 4.0 * k;
    if (discriminant < -1e-9 * d * d) {
        return {Trapezoid{}, false};
    }
    auto ramp = static_cast<std::int32_t>(std::ceil(0.5 * (d - std::sqrt(std::max(0.0, discriminant)))));
    ramp = std::clamp(ramp, std::int32_t{1}, duration / 2);
    while (ramp > 1 && keeps_slew(magnitude, ramp - 1, duration, dt, slew)) {
        --ramp;
    }
    while (2 * ramp <= duration && !keeps_slew(magnitude, ramp, duration, dt, slew)) {
        ++ramp;
    }
    if (2 * ramp > duration) {
        return {Trapezoid{}, false};
    }
    const double amplitude = magnitude / ((duration - ramp) * dt);
    if (amplitude > limits.max_amplitude.si() * tolerance) {
        return {Trapezoid{}, false};
    }
    return {Trapezoid{MRGradient(std::copysign(amplitude, area.si())), ramp, duration - 2 * ramp, ramp}, true};
}

//=============================================================================================================

TrapezoidFit mne::detail::shortest_trapezoid(MRGradientMoment area, const GradientLimits& limits) noexcept MNE_NONBLOCKING
{
    const double magnitude = std::abs(area.si());
    if (magnitude == 0.0) {
        return {Trapezoid{}, true};
    }
    const double dt = limits.raster.si();
    const double amplitude = limits.max_amplitude.si();
    const double slew = limits.max_slew.si();
    // Continuous optimum: a triangle of 2 sqrt(A / S) below the amplitude limit, else A / G + G / S
    const double seconds = magnitude <= amplitude * amplitude / slew ? 2.0 * std::sqrt(magnitude / slew) : magnitude / amplitude + amplitude / slew;
    // The raster only lengthens a lobe: search upwards from just below the continuous optimum
    constexpr std::int32_t longest = 1 << 16;
    for (auto duration = std::max(std::int32_t{0}, static_cast<std::int32_t>(std::floor(seconds / dt)) - 2); duration <= longest; ++duration) {
        const TrapezoidFit fit = fit_trapezoid(area, duration, limits);
        if (fit.feasible) {
            return fit;
        }
    }
    return {Trapezoid{}, false};
}

//=============================================================================================================

TrapezoidFit mne::detail::plateau_trapezoid(MRGradient amplitude, std::int32_t flat, const GradientLimits& limits) noexcept MNE_NONBLOCKING
{
    const MRGradient magnitude(std::abs(amplitude.si()));
    const std::int32_t ramp = ticks_for(magnitude / limits.max_slew, limits.raster);
    return {Trapezoid{amplitude, ramp, flat, ramp}, magnitude <= limits.max_amplitude * (1.0 + 1e-12)};
}

//=============================================================================================================

GradientLimits mne::detail::derate_for_rotation(const GradientLimits& limits, const MRRotation& rotation) noexcept MNE_NONBLOCKING
{
    double factor = 1.0;
    for (std::size_t row = 0; row < 3; ++row) {
        factor = std::max(factor, std::abs(rotation.m[3 * row]) + std::abs(rotation.m[3 * row + 1]) + std::abs(rotation.m[3 * row + 2]));
    }
    return {limits.max_amplitude / factor, limits.max_slew / factor, limits.raster};
}
