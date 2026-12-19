//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_colormap.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The colours of a source estimate on the cortex, as MNE-Python's plot_source_estimates gives them.
 *
 * A signed estimate (MNE with pick_ori="normal", a beamformer's signed output) is drawn with a two-sided map: the
 * colour tells the sign, the limits are those of the magnitude (MNE-Python's clim pos_lims) and what lies between
 * -lower and lower is transparent. An estimate of magnitudes (dSPM, sLORETA or eLORETA of free orientations) is drawn
 * with a one-sided map (clim lims). The automatic choice is that of MNE-Python's colormap="auto", clim="auto" and
 * transparent=True: "mne" with the 96th, 97.5th and 99.95th percentile of |data| when the data has a negative value,
 * else "hot" with those of the data (mne.viz._3d._process_clim, _separate_map and _linearize_map).
 */

#ifndef VIZ_SOURCE_COLORMAP_H
#define VIZ_SOURCE_COLORMAP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include "style.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <span>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

/**
 * The colour limits of a source estimate, as MNE-Python's clim of kind "value": three control points of the values
 * (lims, one-sided) or of the magnitudes on either side of zero (pos_lims, two-sided).
 *
 * @snippet ex_brain_scene/main.cpp source_color_usage
 *
 * @since 3.0.0
 */
struct SourceColorLimits
{
    double lower = 0.0;     /**< Below it (|value| for two-sided limits) the estimate is transparent. */
    double middle = 0.5;    /**< Opaque from here; the middle of the map (of each half of a two-sided map). */
    double upper = 1.0;     /**< The end of the map; larger values take its colour. */
    bool two_sided = false; /**< Whether the limits are those of the magnitude, the map spanning -upper to upper. */

    friend bool operator==(const SourceColorLimits&, const SourceColorLimits&) = default;
};

/**
 * @param[in] name   A colour map name of colormap_names().
 *
 * @return Whether MNE-Python draws a source estimate with this map two-sided (its diverging maps: mne, RdBu_r,
 *         coolwarm, and MNE-C's red_blue).
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT bool is_two_sided_colormap(std::string_view name);

/**
 * @param[in] has_negative   Whether the estimate has a negative value.
 *
 * @return The map of MNE-Python's colormap="auto": "mne" for signed data, else "hot".
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string_view auto_source_colormap(bool has_negative);

/**
 * Makes limits usable as MNE-Python's _separate_map does: three equal limits become 0, half and all of the value (0,
 * 1, 2 when all are zero); two equal ones are moved apart by 1e-5 of the range.
 *
 * @param[in] limits   Rising limits.
 *
 * @return The limits, separated.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT SourceColorLimits separate_source_color_limits(SourceColorLimits limits);

/**
 * The limits of MNE-Python's clim="auto": the 96th, 97.5th and 99.95th percentile (numpy's linear interpolation) of
 * |values| for two-sided limits, else of the values; not yet separated.
 *
 * @param[in] values      Every value of the estimate, all sources and times.
 * @param[in] two_sided   Whether the map is two-sided (is_two_sided_colormap()).
 *
 * @return The limits; all zero without values.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT SourceColorLimits auto_source_color_limits(std::span<const double> values, bool two_sided);

/**
 * The colour of a value of a source estimate, as MNE-Python's _linearize_map with transparent=True: for one-sided
 * limits lower, middle and upper go to 0, 0.5 and 1 of the map, the opacity rising from 0 at lower to 1 at middle;
 * for two-sided ones -upper, -middle, -lower, lower, middle and upper go to 0, 0.25, 0.5, 0.5, 0.75 and 1, the
 * opacity falling from 1 at -middle to 0 at -lower and rising again from lower to middle. "mne" is
 * mne.viz.utils.mne_analyze_colormap([0, 1, 2]), the map MNE-Python's source estimates use (cyan, blue, grey,
 * red, yellow); the other names give map_color().
 *
 * @param[in] colormap   A colour map name of colormap_names().
 * @param[in] limits     Separated limits (separate_source_color_limits()).
 * @param[in] value      The value.
 *
 * @return Its colour; alpha 0 where the estimate is transparent.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT Color source_color(std::string_view colormap, const SourceColorLimits& limits, double value);

} // namespace mne::viz

#endif // VIZ_SOURCE_COLORMAP_H
