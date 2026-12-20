//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_tools.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The tools of MNE Analyze's brain and MRI views: Probe (a vertex or a point with its label, value and MRI
 *           and MNI coordinates), Measure (the distance of two points), Draw label (a label grown from a seed, saved
 *           as an MNE label) and Fiducial (the fiducials of the coregistration).
 */

#ifndef MNE_ANALYZE_TOOLS_H
#define MNE_ANALYZE_TOOLS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <analyze_session.h>
#include <mne/fs/fs.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <optional>
#include <utility>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @return The tools of MNE Analyze in palette order: those of its raw traces that read them (Navigate, Zoom, Select
 *         span, Measure, Probe; Measure and Probe also in the brain and the MRI), Draw label (L) and Fiducial (F).
 *
 * @since 3.0.0
 */
[[nodiscard]] std::vector<viz::ToolDescription> analyze_tool_descriptions();

//=============================================================================================================
/**
 * Fills the options of MNE Analyze's tools: those of the traces, the radius and name of Draw label with Save and
 * Clear, the fiducial Fiducial places.
 *
 * @param[in, out] tools    The window's tools.
 *
 * @since 3.0.0
 */
void add_analyze_tool_options(viz::ToolRegistry& tools);

//=============================================================================================================
/**
 * @return The position of a point of MRI surface RAS in MNI coordinates, as mne.vertex_to_mni (MNI305 through the
 *         subject's talairach.xfm); none without the transform.
 *
 * @param[in] subject   The subject.
 * @param[in] point     MRI surface RAS, m.
 *
 * @since 3.0.0
 */
[[nodiscard]] std::optional<Eigen::Vector3d> analyze_mni_of(const AnalyzeSubject& subject, const Eigen::Vector3d& point);

//=============================================================================================================
/**
 * @brief What the tools do in the brain or the MRI view of MNE Analyze: a click of the view comes here first
 * (take_point()); Navigate and Probe pick as before, Measure, Draw label and Fiducial take the point themselves.
 *
 * All positions are MRI surface RAS of the subject (FreeSurfer's tkregister RAS), the frame the readouts name;
 * vertices are those of the subject's surfaces, never source-space indices.
 *
 * @since 3.0.0
 */
class AnalyzeTools : public viz::ToolTarget
{
public:
    /** @brief The view. */
    enum class View
    {
        Brain, /**< The 3D brain scene. */
        Mri    /**< The MRI slices. */
    };

    /** Runs an analyze.* command, as the window does. */
    using Runner = std::function<void(const std::string& id, const JSONObject& params)>;

    //=========================================================================================================
    /**
     * @param[in] session   The session; it outlives the tools.
     * @param[in] view      Which view they serve.
     * @param[in] run       Runs the commands the tools issue: analyze.pick, analyze.view.crosshair, analyze.coreg.fiducial.
     *
     * @since 3.0.0
     */
    AnalyzeTools(AnalyzeSession& session, View view, Runner run);

    std::string tool_unavailable(const std::string& tool) const override;
    void set_tool(const std::string& tool, viz::SettingsForm* options) override;
    std::vector<viz::ToolReadout> tool_readout() const override;

    /** The snapping of trace cursors means nothing in the brain or the MRI. @since 3.0.0 */
    bool tool_option_applies(const std::string& tool, const std::string& key) const override;

    //=========================================================================================================
    /**
     * As a click does: "probe" {hemisphere, vertex} or {x, y, z} in mm, "measure" {a, b}, each [x, y, z] in mm or
     * {hemisphere, vertex} (its place on the pial, or white, surface), "label" {hemisphere, vertex, radius} in mm and optionally {file} to save it, "fiducial" {fiducial, x, y, z}.
     */
    std::expected<JSONValue, std::string> apply_tool(const std::string& tool, const JSONObject& params) override;

    //=========================================================================================================
    /**
     * A click of the view at a point, on a cortical vertex if @p hemisphere and @p vertex are given.
     *
     * @param[in] point         MRI surface RAS, m.
     * @param[in] hemisphere    0 or 1 on a vertex, else -1.
     * @param[in] vertex        The vertex of the subject's surfaces, else -1.
     *
     * @return Whether the active tool took it; else the view picks as Navigate does.
     *
     * @since 3.0.0
     */
    bool take_point(const Eigen::Vector3d& point, int hemisphere = -1, int vertex = -1);

    /** @return The markers to show: the vertex probed, the measured points, the outline of the label drawn. @since 3.0.0 */
    [[nodiscard]] std::vector<viz::BrainMarker> markers() const;

    /** @return The line of the measured distance, from A to B; none before both are set. @since 3.0.0 */
    [[nodiscard]] std::optional<std::pair<Eigen::Vector3f, Eigen::Vector3f>> ray() const;

    /** @return The label drawn with Draw label; none before one. @since 3.0.0 */
    [[nodiscard]] const std::optional<Label>& label() const noexcept
    {
        return m_label;
    }

    /** @return The distance of the measured points in mm; none before two. @since 3.0.0 */
    [[nodiscard]] std::optional<double> distance_mm() const;

    //=========================================================================================================
    /**
     * Saves the label drawn as mne.write_label does.
     *
     * @param[in] file  The file; "-lh"/"-rh" and ".label" are added as MNE-Python adds them.
     *
     * @return The file written, or why not.
     *
     * @since 3.0.0
     */
    Expected<std::filesystem::path> save_label(const std::filesystem::path& file) const;

    /** Clears the measured points and the label. @since 3.0.0 */
    void clear();

    /** @param[in] changed Called when the markers or readouts change. @since 3.0.0 */
    void set_changed_handler(std::function<void()> changed);

    /**
     * @param[in] locate    Where the view draws a vertex (hemisphere, vertex) of the cortex it shows, in its world
     *                      coordinates (m), e.g. on the inflated surface away from its place in the head; none for a
     *                      vertex it does not show. The markers of vertices stand there.
     *
     * @since 3.0.0
     */
    void set_vertex_locator(std::function<std::optional<Eigen::Vector3d>(int, int)> locate);

    /** Shows the markers again, e.g. on the surface the view shows now. @since 3.0.0 */
    void refresh();

private:
    Expected<Label> grow(int hemisphere, int vertex, double radius_mm);
    void changed();
    Eigen::Vector3d shown_at(const Eigen::Vector3d& point, int hemisphere, int vertex) const;
    void add_point(const Eigen::Vector3d& point, int hemisphere, int vertex);

    AnalyzeSession& m_session;
    View m_view;
    Runner m_run;
    std::string m_tool;
    viz::SettingsForm* m_options = nullptr;
    std::vector<Eigen::Vector3d> m_points;            // Measure: one or two, in MRI surface RAS (m)
    std::vector<std::pair<int, int>> m_pointVertices; // Their hemisphere and vertex, (-1, -1) off the cortex
    std::optional<Label> m_label;
    std::vector<int> m_outline; // The label's border vertices
    std::function<void()> m_changed;
    std::function<std::optional<Eigen::Vector3d>(int, int)> m_locate;
};

} // namespace mne

#endif // MNE_ANALYZE_TOOLS_H
