//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     figure_placement.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    FigurePlacement class declaration: the record of where a figure places its data, checked against the expected anatomy.
 */

#ifndef VIZ_FIGURE_PLACEMENT_H
#define VIZ_FIGURE_PLACEMENT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * One point a figure shows: its role (e.g. @c peak, @c dipole, @c sensor) and where it is - a vertex of a hemisphere,
 * a position, a channel, a voxel or a position on a 2-D layout - with an optional value, name and time. The setters return the
 * point, so a point is described in one expression.
 *
 * @brief A point of a FigurePlacement.
 *
 * @snippet ex_inverse_mne_raw/main.cpp figure_placement_usage
 *
 * @since 3.0.0
 */
class PlacementPoint
{
public:
    //=========================================================================================================
    /**
     * @param[in] role   What the point is in the figure, e.g. "peak"; expectations select points by it.
     *
     * @since 3.0.0
     */
    explicit PlacementPoint(std::string role)
    : m_role(std::move(role))
    {
    }

    //=========================================================================================================
    /**
     * @param[in] hemi     Hemisphere, 0 for left, 1 for right.
     * @param[in] vertex   Index of the vertex on the subject's FreeSurfer surfaces (all share the vertex indices).
     *
     * @return This point.
     *
     * @since 3.0.0
     */
    PlacementPoint& on_vertex(int hemi, int vertex)
    {
        m_hemi = hemi;
        m_vertex = vertex;
        return *this;
    }

    //=========================================================================================================
    /**
     * @param[in] position   Position in m, in the coordinate frame of the FigurePlacement.
     *
     * @return This point.
     *
     * @since 3.0.0
     */
    PlacementPoint& at(const Eigen::Vector3d& position)
    {
        m_position = position;
        return *this;
    }

    //=========================================================================================================
    /**
     * @param[in] channel   Name of the channel the point stands for; its position is that of the measurement.
     *
     * @return This point.
     *
     * @since 3.0.0
     */
    PlacementPoint& at_channel(std::string channel)
    {
        m_channel = std::move(channel);
        return *this;
    }

    //=========================================================================================================
    /**
     * @param[in] x   Horizontal position on a 2-D layout or topographic map, right positive.
     * @param[in] y   Vertical position on it, up (towards the nose) positive.
     *
     * @return This point.
     *
     * @since 3.0.0
     */
    PlacementPoint& on_layout(double x, double y)
    {
        m_layout = std::array<double, 2>{x, y};
        return *this;
    }

    //=========================================================================================================
    /**
     * @param[in] i   Column of the voxel of a volume the point is drawn at.
     * @param[in] j   Row of the voxel.
     * @param[in] k   Slice of the voxel.
     *
     * @return This point.
     *
     * @since 3.0.0
     */
    PlacementPoint& in_voxel(int i, int j, int k)
    {
        m_voxel = std::array<int, 3>{i, j, k};
        return *this;
    }

    //=========================================================================================================
    /**
     * @param[in] value   The value the figure shows at the point; selects the largest or smallest point.
     *
     * @return This point.
     *
     * @since 3.0.0
     */
    PlacementPoint& with_value(double value)
    {
        m_value = value;
        return *this;
    }

    //=========================================================================================================
    /**
     * @param[in] name   Name the figure gives the point, e.g. the parcel it is drawn as.
     *
     * @return This point.
     *
     * @since 3.0.0
     */
    PlacementPoint& with_name(std::string name)
    {
        m_name = std::move(name);
        return *this;
    }

    //=========================================================================================================
    /**
     * @param[in] seconds   Time of the point, when it differs from the time of the figure.
     *
     * @return This point.
     *
     * @since 3.0.0
     */
    PlacementPoint& at_time(double seconds)
    {
        m_time = seconds;
        return *this;
    }

    /** @return What the point is in the figure. @since 3.0.0 */
    const std::string& role() const noexcept
    {
        return m_role;
    }

    /** @return Hemisphere, -1 if the point is not on a vertex. @since 3.0.0 */
    int hemi() const noexcept
    {
        return m_hemi;
    }

    /** @return Vertex, -1 if the point is not on one. @since 3.0.0 */
    int vertex() const noexcept
    {
        return m_vertex;
    }

    /** @return Position in m in the frame of the record, if given. @since 3.0.0 */
    const std::optional<Eigen::Vector3d>& position() const noexcept
    {
        return m_position;
    }

    /** @return Channel name, empty if none. @since 3.0.0 */
    const std::string& channel() const noexcept
    {
        return m_channel;
    }

    /** @return Position on a 2-D layout, if given. @since 3.0.0 */
    const std::optional<std::array<double, 2>>& layout() const noexcept
    {
        return m_layout;
    }

    /** @return Voxel of a volume, if given. @since 3.0.0 */
    const std::optional<std::array<int, 3>>& voxel() const noexcept
    {
        return m_voxel;
    }

    /** @return Value, NaN if none. @since 3.0.0 */
    double value() const noexcept
    {
        return m_value;
    }

    /** @return Name, empty if none. @since 3.0.0 */
    const std::string& name() const noexcept
    {
        return m_name;
    }

    /** @return Time in s, NaN if the point has the time of the figure. @since 3.0.0 */
    double time() const noexcept
    {
        return m_time;
    }

private:
    std::string m_role;
    int m_hemi = -1;
    int m_vertex = -1;
    std::optional<Eigen::Vector3d> m_position;
    std::string m_channel;
    std::optional<std::array<double, 2>> m_layout;
    std::optional<std::array<int, 3>> m_voxel;
    double m_value = std::numeric_limits<double>::quiet_NaN();
    std::string m_name;
    double m_time = std::numeric_limits<double>::quiet_NaN();
};

//=============================================================================================================
/**
 * Where a figure places its data, written next to the figure as @c NN_<name>.placement.json, so that the example
 * gallery can check it against the anatomy the example expects (@c expected_anatomy.json beside the example,
 * @c scripts/doxy2mdx/placement.py). The record states what the figure shows - the vertex with the largest value of
 * each hemisphere, the dipoles, the sensor positions in the frame they are drawn in - not what the anatomy is: the
 * checker looks labels, surfaces and transforms up on its own.
 *
 * @brief Record of the points a figure places in space.
 *
 * @snippet ex_inverse_mne_raw/main.cpp figure_placement_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT FigurePlacement
{
public:
    /** Coordinate frame of the positions of a record. */
    enum class Frame
    {
        Mri,   /**< MRI (FreeSurfer surface RAS) coordinates, those of the subject's surfaces. */
        Head,  /**< Head coordinates, defined by the nasion and the preauricular points. */
        Device /**< MEG device coordinates. */
    };

    //=========================================================================================================
    /**
     * @param[in] frame   Coordinate frame of the positions given with PlacementPoint::at().
     *
     * @since 3.0.0
     */
    explicit FigurePlacement(Frame frame = Frame::Mri);

    //=========================================================================================================
    /**
     * @param[in] surface   FreeSurfer surface ("white", "pial", "orig", ...) whose vertices the positions of points on
     *                      vertices are on; "white" by default, the surface of the source spaces.
     *
     * @since 3.0.0
     */
    void set_surface(std::string surface);

    //=========================================================================================================
    /**
     * @param[in] seconds   Time the figure shows, relative to the stimulus.
     *
     * @since 3.0.0
     */
    void set_time(double seconds);

    //=========================================================================================================
    /**
     * Adds a point; describe it with the setters of the returned point. The reference is valid until the next
     * point is added.
     *
     * @param[in] role   What the point is in the figure.
     *
     * @return The new point.
     *
     * @since 3.0.0
     */
    PlacementPoint& add(std::string role);

    //=========================================================================================================
    /**
     * Adds the vertex with the largest magnitude of @p values, the values a figure draws on the surface of one
     * hemisphere; nothing if all are zero or there are none.
     *
     * @param[in] role     What the point is in the figure, e.g. "peak".
     * @param[in] hemi     Hemisphere of the surface, 0 for left, 1 for right.
     * @param[in] values   Value per vertex of the surface.
     *
     * @since 3.0.0
     */
    void add_peak(std::string role, int hemi, const Eigen::VectorXf& values);

    /** @return The points added so far. @since 3.0.0 */
    const std::vector<PlacementPoint>& points() const noexcept;

    //=========================================================================================================
    /**
     * @param[in] figure   File name of the figure the record belongs to, e.g. "01_source_estimate.png".
     *
     * @return The record as JSON text.
     *
     * @since 3.0.0
     */
    std::string to_json(const std::string& figure = {}) const;

    //=========================================================================================================
    /**
     * Writes the record next to a figure, as @c NN_<name>.placement.json for @c NN_<name>.png.
     *
     * @param[in] figure   Path of the figure, as returned by FigureWriter::save(); empty when figures are not written.
     *
     * @return The path of the record, or an empty path when @p figure is empty or writing failed.
     *
     * @since 3.0.0
     */
    std::filesystem::path save(const std::filesystem::path& figure) const;

private:
    Frame m_frame;
    std::string m_surface = "white";
    double m_time = std::numeric_limits<double>::quiet_NaN();
    std::vector<PlacementPoint> m_points;
};

} // namespace mne::viz

#endif // VIZ_FIGURE_PLACEMENT_H
