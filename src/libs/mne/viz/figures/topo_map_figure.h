//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     topo_map_figure.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    TopoMapFigure: the sensor topography of mne.viz.plot_topomap, with head outline, contours, colour bar
 *           and sensor markers, as a SceneFigure.
 */

#ifndef VIZ_TOPO_MAP_FIGURE_H
#define VIZ_TOPO_MAP_FIGURE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include "display_list.h"
#include "scene_figure.h"
#include "sensor_layout.h"
#include "topo_interpolator.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief A topographic map: sensor values interpolated over the head (TopoInterpolator), coloured, with contour
 * lines, the outline of head, nose and ears, the sensors as markers and a colour bar, as a SceneFigure.
 *
 * The sensors are those of a SensorLayout, in layout units with y pointing up; hidden and bad sensors take no part
 * in the map, bad ones are drawn red. Without set_head() the head is the smallest circle around the bounding-box
 * centre of the sensors that holds them all. As in mne.viz.plot_topomap the map is clipped to the head, enlarged
 * when sensors lie outside it, or to the hull of the sensors with TopoExtrapolation::Local; the colour range is
 * symmetric around 0 (from 0 for norms) unless set, and the contour lines lie at round values.
 *
 * The figure is not zoomable: it lays itself out to the view size. picture() renders it at any size, e.g. to
 * export it with write_svg() or to_raster().
 *
 * @snippet ex_viz_figures/main.cpp topo_map_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT TopoMapFigure : public SceneFigure
{
public:
    TopoMapFigure();

    //=========================================================================================================
    /**
     * Sets the sensors; their values are reset.
     *
     * @param[in] sensors   The sensors with their layout positions.
     */
    void set_sensors(std::vector<SensorLayout::Sensor> sensors);

    //=========================================================================================================
    /**
     * @return The sensors.
     */
    const std::vector<SensorLayout::Sensor>& sensors() const
    {
        return m_sensors;
    }

    //=========================================================================================================
    /**
     * Places the head.
     *
     * @param[in] origin   Centre of the head in layout units.
     * @param[in] radius   Radius of the head in layout units.
     */
    void set_head(Point origin, double radius);

    //=========================================================================================================
    /**
     * Fits the head around the sensors again, as without set_head().
     */
    void fit_head();

    //=========================================================================================================
    /**
     * @return The centre of the head.
     */
    Point head_origin() const
    {
        return m_origin;
    }

    //=========================================================================================================
    /**
     * @return The radius of the head.
     */
    double head_radius() const
    {
        return m_radius;
    }

    //=========================================================================================================
    /**
     * @return The radius the map is clipped to: the head radius, or 1.01 times the farthest sensor beyond it.
     */
    double clip_radius() const
    {
        return m_clipRadius;
    }

    //=========================================================================================================
    /**
     * @param[in] options   Interpolation, extrapolation, border value and spacing.
     */
    void set_options(TopoInterpolatorOptions options);

    //=========================================================================================================
    /**
     * @return Interpolation, extrapolation, border value and spacing.
     */
    const TopoInterpolatorOptions& options() const
    {
        return m_options;
    }

    //=========================================================================================================
    /**
     * Sets the values; nothing is drawn but the outline while there are not as many values as sensors.
     *
     * @param[in] values   One value per sensor, in the order of the sensors.
     */
    void set_values(std::vector<double> values);

    //=========================================================================================================
    /**
     * @return The values, one per sensor.
     */
    const std::vector<double>& values() const
    {
        return m_values;
    }

    //=========================================================================================================
    /**
     * @param[in] norm   Whether the values are norms, e.g. gradiometer amplitudes: the colour range starts at 0.
     */
    void set_norm(bool norm);

    //=========================================================================================================
    /**
     * Maps @p min to the low and @p max to the high end of the colour map, instead of the automatic range.
     *
     * @param[in] min   Value at the low end.
     * @param[in] max   Value at the high end.
     */
    void set_color_range(double min, double max);

    //=========================================================================================================
    /**
     * Returns to the automatic colour range: +-max|value|, or 0 to max for norms.
     */
    void reset_color_range();

    //=========================================================================================================
    /**
     * @return The value at the low end of the colour map.
     */
    double color_min() const
    {
        return m_min;
    }

    //=========================================================================================================
    /**
     * @return The value at the high end of the colour map.
     */
    double color_max() const
    {
        return m_max;
    }

    //=========================================================================================================
    /**
     * @param[in] name   Colour map name (see map_color()); "red_blue" by default.
     */
    void set_colormap(std::string name);

    //=========================================================================================================
    /**
     * @param[in] count   About how many contour lines to draw (MNE's @c contours, 6 by default); 0 for none.
     */
    void set_contours(int count);

    //=========================================================================================================
    /**
     * @return The values of the contour lines, inside the colour range.
     */
    std::vector<double> contour_levels() const;

    //=========================================================================================================
    /**
     * @param[in] cells   Grid points along each side of the map (MNE's @c res, 64 by default), at least 2.
     */
    void set_resolution(int cells);

    //=========================================================================================================
    /**
     * @return The grid points along each side of the map.
     */
    int resolution() const
    {
        return m_resolution;
    }

    //=========================================================================================================
    /**
     * @return The interpolated field on the grid over the clip circle, row by row from the top; NaN where nothing is
     *         drawn. Empty without values.
     */
    const std::vector<double>& field() const
    {
        return m_field;
    }

    //=========================================================================================================
    /**
     * @param[in] title   Title above the map.
     */
    void set_title(std::string title);

    //=========================================================================================================
    /**
     * @param[in] label   Label of the colour bar, e.g. the unit.
     */
    void set_colorbar_label(std::string label);

    //=========================================================================================================
    /**
     * @param[in] show   Whether the sensor names are drawn next to their markers.
     */
    void set_show_names(bool show);

    //=========================================================================================================
    /**
     * @param[in] color   Colour behind the map.
     */
    void set_background(Color color);

    //=========================================================================================================
    /**
     * Renders the figure on a picture of its own.
     *
     * @param[in] width     Width of the picture in pixels.
     * @param[in] height    Height of the picture in pixels.
     * @param[in] metrics   Measures the text.
     * @param[in] font      Font of ticks, labels and names.
     *
     * @return The picture.
     */
    DisplayList picture(double width, double height, const TextMetrics& metrics, const Font& font) const;

    Rect bounds() const override;

    void draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const override;

    bool zoomable() const override;

    void resize(double width, double height) override;

private:
    void rebuild();
    void update();
    void paint(Canvas& canvas, double width, double height, const TextMetrics& metrics, const Font& font) const;
    bool inside_clip(Point point) const;

    std::vector<SensorLayout::Sensor> m_sensors;         /**< The sensors. */
    std::vector<std::size_t> m_used;                     /**< Sensors in the map: visible and good. */
    std::vector<double> m_values;                        /**< One value per sensor. */
    Point m_origin;                                      /**< Centre of the head. */
    double m_radius = 1.0;                               /**< Radius of the head. */
    double m_clipRadius = 1.0;                           /**< Radius the map is clipped to. */
    bool m_headSet = false;                              /**< Whether set_head() placed the head. */
    TopoInterpolatorOptions m_options;                   /**< Interpolation options. */
    std::optional<TopoInterpolator> m_interpolator;      /**< The interpolator of the used sensors. */
    std::vector<TopoInterpolator::Location> m_locations; /**< Where each grid point lies. */
    std::vector<double> m_field;                         /**< Interpolated grid, row by row from the top. */
    std::shared_ptr<const Image> m_image;                /**< The coloured grid. */
    std::shared_ptr<const Image> m_colorbar;             /**< The colour bar, top to bottom. */
    bool m_norm = false;                                 /**< Whether the values are norms. */
    bool m_rangeSet = false;                             /**< Whether set_color_range() fixed the range. */
    double m_min = -1.0;                                 /**< Value at the low end of the colour map. */
    double m_max = 1.0;                                  /**< Value at the high end of the colour map. */
    std::string m_colormap = "red_blue";                 /**< Colour map name. */
    int m_contours = 6;                                  /**< About how many contour lines. */
    int m_resolution = 64;                               /**< Grid points along each side. */
    std::string m_title;                                 /**< Title. */
    std::string m_colorbarLabel;                         /**< Label of the colour bar. */
    bool m_showNames = false;                            /**< Whether the names are drawn. */
    Color m_background = Color::white();                 /**< Colour behind the map. */
    double m_width = 400.0;                              /**< View width. */
    double m_height = 320.0;                             /**< View height. */
};

//=============================================================================================================
/**
 * The position of a sensor on a topographic map, as mne.viz.plot_topomap places it (_auto_topomap_coords with
 * to_sphere): projected azimuthally around the centre of the head, at its polar angle from the vertical scaled by
 * its distance from the centre over pi / 2, so that a sensor on the horizontal plane through the centre lies at its
 * distance from it.
 *
 * @param[in] position   The sensor position relative to the centre of the head, in m, z up.
 * @param[in] center     The centre of the head in the plane of the map.
 *
 * @return The position of the sensor on the map.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT Point topomap_position(const Eigen::Vector3d& position, Point center);

} // namespace mne::viz

#endif // VIZ_TOPO_MAP_FIGURE_H
