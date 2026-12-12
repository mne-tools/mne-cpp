//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     colormap.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     March 2013
 * @brief    Colour maps (matplotlib's, MNE-Python's and MNE-C's) from values in [0, 1] to colours.
 *
 * The colour maps of figures and of the Qt widgets (with qt::to_qcolor()), without Qt. colormap_names() lists every
 * map by the name MNE-Python users know: the maps of matplotlib (hot, viridis, RdBu_r, coolwarm, magma, inferno,
 * plasma, cividis, Reds, Blues, jet, bone, cool and viridis_r) and MNE's (mne) give matplotlib's colours, interpolated
 * between the 256 of its table; MNE-C's maps have snake_case names (red_blue, hot_negative_1, hot_negative_2).
 */

#ifndef VIZ_COLORMAP_H
#define VIZ_COLORMAP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "style.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

/**
 * The colour maps.
 *
 * @since 3.0.0
 */
enum class Colormap
{
    Jet,          /**< Blue, cyan, yellow, red: matplotlib's jet (since 3.0.0; before, MNE-C's). */
    Hot,          /**< Black, red, yellow, white: matplotlib's hot (since 3.0.0; before, MNE-C's). */
    HotNegative1, /**< MNE-C's hot, starting later. */
    HotNegative2, /**< MNE-C's hot, starting even later. */
    Bone,         /**< Grey-blue: matplotlib's bone (since 3.0.0; before, MNE-C's). */
    RedBlue,      /**< MNE-C's blue at -1, white at 0, red at 1. */
    Cool,         /**< Cyan to magenta: matplotlib's cool (since 3.0.0; before, MNE-C's). */
    Viridis,      /**< Perceptually uniform, purple to yellow: matplotlib's viridis. */
    ViridisR,     /**< Viridis reversed: matplotlib's viridis_r (since 3.0.0). */
    Mne,          /**< MNE's diverging field map: cyan, blue, grey around 0.5, red, yellow; mne.viz.utils.mne_analyze_colormap((0.3, 0.9, 1.0)) (since 3.0.0). */
    RdBuR,        /**< Blue, white at 0.5, red: matplotlib's RdBu_r, MNE-Python's map of topomaps and evoked images (since 3.0.0). */
    Coolwarm,     /**< Blue, grey at 0.5, red: matplotlib's coolwarm (since 3.0.0). */
    Magma,        /**< Black, purple, orange, light yellow: matplotlib's magma (since 3.0.0). */
    Inferno,      /**< Black, purple, orange, yellow: matplotlib's inferno (since 3.0.0). */
    Plasma,       /**< Blue, purple, orange, yellow: matplotlib's plasma (since 3.0.0). */
    Cividis,      /**< Blue to yellow, for colour vision deficiency: matplotlib's cividis (since 3.0.0). */
    Reds,         /**< White to dark red: matplotlib's Reds (since 3.0.0). */
    Blues         /**< White to dark blue: matplotlib's Blues (since 3.0.0). */
};

/**
 * @return The names of every colour map, those of MNE-Python's figures first: "hot", "mne", "RdBu_r", "coolwarm",
 *         "viridis", "magma", "inferno", "plasma", "cividis", "Reds", "Blues", then matplotlib's "jet", "bone", "cool"
 *         and "viridis_r", and MNE-C's "red_blue", "hot_negative_1" and "hot_negative_2". Selectors and the options
 *         of commands are made from this list, so a map added here appears everywhere.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT const std::vector<std::string>& colormap_names();

/**
 * @param[in] name   A name of colormap_names(); the names are case-sensitive.
 *
 * @return The colour map of that name, or none.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::optional<Colormap> colormap_from_name(std::string_view name);

/**
 * @param[in] map   A colour map.
 *
 * @return Its name in colormap_names().
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string_view colormap_name(Colormap map);

/**
 * The colours of a map at evenly spaced points from 0 to 1, e.g. for the gradient of a swatch or a colour bar.
 *
 * @param[in] name    Colour map name as for map_color(std::string_view, double).
 * @param[in] count   Number of colours, at least 2.
 *
 * @return The colours at 0, 1 / (count - 1), ..., 1.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::vector<Color> colormap_stops(std::string_view name, int count);

/**
 * @param[in] map     Colour map.
 * @param[in] value   Position in the map, 0 to 1; RedBlue takes -1 to 1.
 *
 * @return The opaque colour at @p value. The maps of matplotlib give colour k of its table at k / 255 and interpolate
 *         linearly in between (matplotlib's own colour, at min(int(value * 256), 255), is one of the two), and the
 *         colour of the nearer end outside [0, 1], except viridis and viridis_r, which give transparent black there;
 *         MNE-C's maps wrap each channel to 8 bits as qRgb does.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT Color map_color(Colormap map, double value);

/**
 * @param[in] name    Colour map name as for colormap_from_name(); unknown names give jet.
 * @param[in] value   Position in the map, 0 to 1 for every map (red_blue included).
 *
 * @return The colour at @p value.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT Color map_color(std::string_view name, double value);

/**
 * Colour from hue, saturation and lightness.
 *
 * @param[in] hue          Hue in [0, 1), wrapping around.
 * @param[in] saturation   Saturation in [0, 1].
 * @param[in] lightness    Lightness in [0, 1].
 * @param[in] alpha        Opacity in [0, 1].
 * @return The colour.
 * @since 3.0.0
 */
VIZSHARED_EXPORT Color color_from_hsl(double hue, double saturation, double lightness, double alpha = 1.0);

/**
 * Darker version of a colour, scaling its value (HSV) by 100 / @p factor like QColor::darker.
 *
 * @param[in] color    The colour.
 * @param[in] factor   Darkening in percent; 150 gives a colour at two thirds of the value. 100 or less returns @p color.
 * @return The darker colour, with the opacity of @p color.
 * @since 3.0.0
 */
VIZSHARED_EXPORT Color darker(Color color, int factor = 200);

} // namespace mne::viz

#endif // VIZ_COLORMAP_H
