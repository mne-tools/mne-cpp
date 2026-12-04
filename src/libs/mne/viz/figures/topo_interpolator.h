//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     topo_interpolator.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    TopoInterpolator: sensor values interpolated over the head plane as mne.viz.plot_topomap does.
 */

#ifndef VIZ_TOPO_INTERPOLATOR_H
#define VIZ_TOPO_INTERPOLATOR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include "geometry.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

/**
 * How the values between the sensors are interpolated (the @c image_interp of mne.viz.plot_topomap).
 *
 * @since 3.0.0
 */
enum class TopoInterpolation
{
    Cubic,  /**< Clough-Tocher on the Delaunay triangulation, smooth (C1); MNE's default. */
    Linear, /**< Linear on each Delaunay triangle. */
    Nearest /**< The value of the nearest sensor or extra point. */
};

/**
 * Where extra points are placed so that the field extends beyond the sensors (the @c extrapolate of
 * mne.viz.plot_topomap).
 *
 * @since 3.0.0
 */
enum class TopoExtrapolation
{
    Head,  /**< On a circle around the head; MNE's choice for EEG. */
    Local, /**< Just outside the convex hull of the sensors, which also clips the map; MNE's choice for MEG. */
    Box    /**< On the corners of a box three times the size of the sensor area. */
};

/**
 * Options of TopoInterpolator.
 *
 * @snippet ex_viz_figures/main.cpp topo_map_usage
 *
 * @since 3.0.0
 */
struct TopoInterpolatorOptions
{
    TopoInterpolation interpolation = TopoInterpolation::Cubic; /**< Interpolation between the points. */
    TopoExtrapolation extrapolation = TopoExtrapolation::Head;  /**< Placement of the extra points. */
    std::optional<double> border;                               /**< Value of the extra points; unset: the mean of their neighbouring sensors. */
    std::optional<double> spacing;                              /**< Sensor spacing that places the extra points; unset: computed. */
};

//=============================================================================================================
/**
 * @brief Sensor values interpolated over the head plane, the field of a topographic map.
 *
 * The sensors and extra points around them (see TopoExtrapolation) are triangulated (Delaunay); the extra points
 * take the mean value of the sensors they are connected to, or a fixed border value. Values in between are
 * interpolated with the Clough-Tocher scheme and the global gradient estimate of SciPy's
 * CloughTocher2DInterpolator, linearly, or from the nearest point, so the field equals the image of
 * mne.viz.plot_topomap.
 *
 * The spacing that places the extra points is the median edge length of the triangulation of the sensors. MNE
 * takes two of the three edges of each triangle in Qhull's vertex order, which is not reproducible; this class
 * takes all three. Pass MNE's value as TopoInterpolatorOptions::spacing to reproduce its extra points exactly.
 *
 * Construction places the points and triangulates them once; set_values() is cheap, and locate() caches where a
 * point lies, so a fixed grid can be re-evaluated for every new sample.
 *
 * @snippet ex_viz_figures/main.cpp topo_map_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT TopoInterpolator
{
public:
    /** Where a point lies: its triangle and barycentric coordinates, or its nearest point. */
    struct Location
    {
        int triangle = -1;                      /**< Triangle that holds the point, or -1 outside. */
        std::array<double, 3> barycentric = {}; /**< Barycentric coordinates in that triangle. */
        int nearest = -1;                       /**< Nearest point, for TopoInterpolation::Nearest. */
    };

    //=========================================================================================================
    /**
     * Places the extra points and triangulates.
     *
     * @param[in] positions   Sensor positions in the head plane.
     * @param[in] origin      Centre of the head.
     * @param[in] radius      Radius of the head, which places the extra points of TopoExtrapolation::Head.
     * @param[in] options     Interpolation, extrapolation, border value and spacing.
     */
    TopoInterpolator(std::vector<Point> positions, Point origin, double radius, TopoInterpolatorOptions options = {});

    //=========================================================================================================
    /**
     * @return Whether the sensors span an area, i.e. there are at least three and they are not on one line,
     *         or TopoExtrapolation::Head or TopoExtrapolation::Local surrounds them.
     */
    bool valid() const
    {
        return !m_triangles.empty();
    }

    //=========================================================================================================
    /**
     * Sets the sensor values; nothing changes if there are not as many as sensors.
     *
     * @param[in] values   One value per sensor, in the order of the positions.
     */
    void set_values(std::span<const double> values);

    //=========================================================================================================
    /**
     * @param[in] point   Point in the head plane.
     *
     * @return Where @p point lies.
     */
    Location locate(Point point) const;

    //=========================================================================================================
    /**
     * @param[in] location   A location from locate().
     *
     * @return The interpolated value there; NaN outside the triangulation or before set_values().
     */
    double value(const Location& location) const;

    //=========================================================================================================
    /**
     * @param[in] point   Point in the head plane.
     *
     * @return The interpolated value at @p point; NaN outside the triangulation or before set_values().
     */
    double value_at(Point point) const
    {
        return value(locate(point));
    }

    //=========================================================================================================
    /**
     * Evaluates a regular grid as numpy.meshgrid(numpy.linspace(x0, x1, columns), numpy.linspace(y0, y1, rows)).
     *
     * @param[in] x0        X of the first column.
     * @param[in] x1        X of the last column.
     * @param[in] y0        Y of the first row.
     * @param[in] y1        Y of the last row.
     * @param[in] columns   Columns, at least 2.
     * @param[in] rows      Rows, at least 2.
     *
     * @return rows * columns values, row by row; NaN outside the triangulation.
     */
    std::vector<double> grid(double x0, double x1, double y0, double y1, int columns, int rows) const;

    //=========================================================================================================
    /**
     * @return The spacing that placed the extra points.
     */
    double spacing() const
    {
        return m_spacing;
    }

    //=========================================================================================================
    /**
     * @return The extra points, after the sensors in the triangulation.
     */
    const std::vector<Point>& extra_points() const
    {
        return m_extra;
    }

    //=========================================================================================================
    /**
     * @return The polygon that clips the map of TopoExtrapolation::Local, counter-clockwise; empty otherwise.
     */
    const std::vector<Point>& mask() const
    {
        return m_mask;
    }

    //=========================================================================================================
    /**
     * @return The triangles as indices into the sensors followed by the extra points, counter-clockwise.
     */
    const std::vector<std::array<int, 3>>& triangles() const
    {
        return m_triangles;
    }

    //=========================================================================================================
    /**
     * @return The values of the sensors followed by those of the extra points; empty before set_values().
     */
    const std::vector<double>& point_values() const
    {
        return m_values;
    }

private:
    void place_extra_points(Point origin, double radius);
    void connect();
    void estimate_gradients();
    double clough_tocher(int triangle, const std::array<double, 3>& b) const;

    TopoInterpolatorOptions m_options;              /**< Interpolation, extrapolation, border and spacing. */
    std::size_t m_sensors = 0;                      /**< Number of sensors, the first points. */
    std::vector<Point> m_points;                    /**< Sensors followed by the extra points. */
    std::vector<Point> m_extra;                     /**< The extra points. */
    std::vector<Point> m_mask;                      /**< Clip polygon of TopoExtrapolation::Local. */
    double m_spacing = 0.0;                         /**< Spacing that placed the extra points. */
    std::vector<std::array<int, 3>> m_triangles;    /**< Delaunay triangles, counter-clockwise. */
    std::vector<std::array<int, 3>> m_neighbors;    /**< Triangle opposite each vertex, or -1. */
    std::vector<std::vector<int>> m_adjacent;       /**< Points connected to each point. */
    std::vector<double> m_values;                   /**< Values of all points. */
    std::vector<std::array<double, 2>> m_gradients; /**< Estimated gradient at each point. */
};

} // namespace mne::viz

#endif // VIZ_TOPO_INTERPOLATOR_H
