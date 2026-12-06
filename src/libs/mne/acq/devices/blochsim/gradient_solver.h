//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     gradient_solver.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Trapezoidal gradient lobes on the raster within amplitude and slew-rate limits, in closed form.
 */

#ifndef BLOCHSIM_GRADIENT_SOLVER_H
#define BLOCHSIM_GRADIENT_SOLVER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mr_units.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

//=============================================================================================================
/**
 * @brief The limits of the gradient system and its raster.
 *
 * @since 3.0.0
 */
struct GradientLimits
{
    MRGradient max_amplitude; ///< Largest amplitude per physical axis.
    MRSlewRate max_slew;      ///< Largest slew rate per physical axis.
    MRTime raster;            ///< Gradient raster time; every corner of a lobe lies on it.

    /** @return Whether the limits are equal: all their values are. */
    bool operator==(const GradientLimits&) const = default;
};

//=============================================================================================================
/**
 * A trapezoidal gradient lobe; its corners lie on the raster (all durations in raster ticks), so the waveform is
 * linear within every tick.
 *
 * @brief A trapezoidal gradient lobe.
 *
 * @since 3.0.0
 */
struct Trapezoid
{
    MRGradient amplitude;       ///< Flat-top amplitude, signed.
    std::int32_t ramp_up = 0;   ///< Ticks of the rising ramp.
    std::int32_t flat = 0;      ///< Ticks of the flat top.
    std::int32_t ramp_down = 0; ///< Ticks of the falling ramp.

    /** @return The ticks of the whole lobe. */
    [[nodiscard]] constexpr std::int32_t duration() const noexcept MNE_NONBLOCKING
    {
        return ramp_up + flat + ramp_down;
    }

    /**
     * @param[in] t     Time since the start of the lobe, in ticks (fractional).
     * @return The amplitude at @p t in T/m.
     */
    [[nodiscard]] double value_at(double t) const noexcept MNE_NONBLOCKING
    {
        const double total = duration();
        if (t <= 0.0 || t >= total) {
            return 0.0;
        }
        if (t < ramp_up) {
            return amplitude.si() * t / ramp_up;
        }
        if (t <= ramp_up + flat) {
            return amplitude.si();
        }
        return amplitude.si() * (total - t) / ramp_down;
    }

    /** @return Whether the lobes are equal: all their values are. */
    bool operator==(const Trapezoid&) const = default;
};

//=============================================================================================================
/**
 * @brief A lobe and whether it satisfies the limits.
 *
 * @since 3.0.0
 */
struct TrapezoidFit
{
    Trapezoid shape;      ///< The lobe; zero when infeasible.
    bool feasible = true; ///< Whether the lobe satisfies the limits.
};

/**
 * @param[in] duration   A duration.
 * @param[in] raster     The raster.
 * @return The ticks @p duration needs on @p raster, rounded up.
 */
std::int32_t ticks_for(MRTime duration, MRTime raster) noexcept MNE_NONBLOCKING;

/**
 * Fits a symmetric lobe of @p area into exactly @p duration ticks with the lowest amplitude the slew rate allows:
 * the shortest ramps that keep the slew rate, the rest flat. The ramp r solves r (duration - r) >= |area| / (slew
 * raster^2) in closed form.
 *
 * @param[in] area      The area of the lobe.
 * @param[in] duration  The ticks the lobe has.
 * @param[in] limits    The limits to keep.
 * @return The lobe, infeasible when no lobe of @p area fits into @p duration.
 */
TrapezoidFit fit_trapezoid(MRGradientMoment area, std::int32_t duration, const GradientLimits& limits) noexcept MNE_NONBLOCKING;

/**
 * The shortest lobe of @p area on the raster: a triangle while the amplitude stays below the limit, else a
 * trapezoid at the largest amplitude, both from the closed-form duration, rounded onto the raster.
 *
 * @param[in] area      The area of the lobe.
 * @param[in] limits    The limits to keep.
 * @return The lobe.
 */
TrapezoidFit shortest_trapezoid(MRGradientMoment area, const GradientLimits& limits) noexcept MNE_NONBLOCKING;

/**
 * @param[in] amplitude     The flat-top amplitude.
 * @param[in] flat          The ticks of the flat top.
 * @param[in] limits        The limits to keep.
 * @return A lobe with the given flat top and the shortest ramps the slew rate allows.
 */
TrapezoidFit plateau_trapezoid(MRGradient amplitude, std::int32_t flat, const GradientLimits& limits) noexcept MNE_NONBLOCKING;

/**
 * Limits for lobes that play on all three logical axes at once while the axes are rotated: a physical axis then
 * carries a sum of logical lobes, at most the largest row sum of |R| times the logical amplitude.
 *
 * @param[in] limits    The limits of every physical axis.
 * @param[in] rotation  The rotation of the logical axes.
 * @return The limits for each logical axis.
 */
GradientLimits derate_for_rotation(const GradientLimits& limits, const MRRotation& rotation) noexcept MNE_NONBLOCKING;

} // namespace mne::detail

#endif // BLOCHSIM_GRADIENT_SOLVER_H
