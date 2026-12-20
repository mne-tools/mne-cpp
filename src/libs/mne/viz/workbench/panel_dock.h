//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     panel_dock.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    PanelDock: the panels of a window in one dock at the right, as tabs of groups stacked one above the
 *           other, as an image editor arranges them.
 */

#ifndef VIZ_PANEL_DOCK_H
#define VIZ_PANEL_DOCK_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/viz/figures/geometry.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief A group of the dock: panels as tabs, one shown, the group collapsed to its header or open with its share of
 * the dock's height.
 *
 * @since 3.0.0
 */
struct DockGroup
{
    std::vector<std::string> panels{}; /**< The panels in tab order. */
    std::string active{};              /**< The panel shown; the first one shown otherwise. */
    bool collapsed = false;            /**< Whether only the group's header shows. */
    double weight = 1.0;               /**< Share of the dock's height among the open groups. */

    bool operator==(const DockGroup&) const = default;
};

//=============================================================================================================
/**
 * @brief Where a group of the dock lies: its header with the tabs of the panels it shows, and below it their content.
 *
 * @since 3.0.0
 */
struct DockGroupSlot
{
    int group = -1;                  /**< Index of the group in PanelDock::groups(). */
    Rect header;                     /**< The header: tabs and the collapse button. */
    Rect content;                    /**< The panel shown; empty while the group is collapsed. */
    std::vector<std::string> panels; /**< The panels of the group that are there now, in tab order. */
    std::string active;              /**< The panel shown. */
    bool collapsed = false;          /**< Whether the group is collapsed. */
};

//=============================================================================================================
/**
 * @brief The dock of a window's panels at its right: the panel of the step, the inspector and the panels of the
 * application (its files, sources, events, ...) as tabs of groups stacked one above the other.
 *
 * The person shows a panel with its tab, collapses a group to its header, drags a tab into another group, behind
 * another tab or into a group of its own, and resizes the groups and the dock; the whole dock collapses to a strip of
 * the panels' icons (set_strip()). Panels that are not there now (the step has no panel, the inspector is closed)
 * take no tab; a group without any takes no room. The arrangement is plain data (to_json(), from_json()) that the
 * window remembers and can undo.
 *
 * @snippet ex_viz_workbench/main.cpp panel_dock_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT PanelDock
{
public:
    static constexpr double header_height = 32.0;   /**< Height of a group's header. */
    static constexpr double default_width = 320.0;  /**< Width of the dock as it first is. */
    static constexpr double strip_width = 40.0;     /**< Width of the dock collapsed to the panels' icons. */
    static constexpr double minimum_width = 240.0;  /**< Narrowest width of the open dock. */
    static constexpr double maximum_width = 640.0;  /**< Widest width of the open dock. */
    static constexpr double minimum_content = 96.0; /**< Lowest content of an open group. */

    //=========================================================================================================
    /**
     * @param[in] groups    The groups as the window first arranges them; also what reset() returns to.
     *
     * @since 3.0.0
     */
    void set_default(std::vector<DockGroup> groups);

    /** Arranges the dock as set_default() did, open at its default width. @since 3.0.0 */
    void reset();

    /** @return The groups from top to bottom. @since 3.0.0 */
    [[nodiscard]] const std::vector<DockGroup>& groups() const noexcept
    {
        return m_groups;
    }

    /** @param[in] panel A panel. @return Its group; -1 if the dock does not have it. @since 3.0.0 */
    [[nodiscard]] int group_of(const std::string& panel) const;

    //=========================================================================================================
    /**
     * Adds a panel the dock does not have yet as the last tab of a group.
     *
     * @param[in] panel     The panel.
     * @param[in] group     The group; one past the last adds a group of its own.
     *
     * @return Whether it was added.
     *
     * @since 3.0.0
     */
    bool add(const std::string& panel, int group = 0);

    /** @param[in] panel The panel to take out of its group, which goes when it is empty. @return Whether it was there. @since 3.0.0 */
    bool remove(const std::string& panel);

    //=========================================================================================================
    /**
     * Shows a panel: its tab becomes the shown one, its group opens and the dock leaves its strip.
     *
     * @param[in] panel     A panel of the dock.
     *
     * @return Whether anything changed.
     *
     * @since 3.0.0
     */
    bool show(const std::string& panel);

    //=========================================================================================================
    /**
     * Moves a panel, as dragging its tab does.
     *
     * @param[in] panel     A panel of the dock.
     * @param[in] group     The group it goes into.
     * @param[in] index     Its tab position there; -1 for the last.
     * @param[in] own_group Whether it goes into a group of its own, inserted at @p group (one past the last for the
     *                      bottom).
     *
     * @return Whether anything changed.
     *
     * @since 3.0.0
     */
    bool move(const std::string& panel, int group, int index = -1, bool own_group = false);

    /** @param[in] group A group. @param[in] collapsed Whether only its header shows. @return Whether it changed. @since 3.0.0 */
    bool set_collapsed(int group, bool collapsed);

    /** @param[in] group A group. @param[in] weight Its share of the height, at least 0.1. @return Whether it changed. @since 3.0.0 */
    bool set_weight(int group, double weight);

    /** @param[in] width The width of the open dock, kept within minimum_width and maximum_width. @return Whether it changed. @since 3.0.0 */
    bool set_width(double width);

    /** @return The width of the open dock. @since 3.0.0 */
    [[nodiscard]] double width() const noexcept
    {
        return m_width;
    }

    /** @param[in] strip Whether the dock collapses to a strip of the panels' icons. @return Whether it changed. @since 3.0.0 */
    bool set_strip(bool strip);

    /** @return Whether the dock is collapsed to the strip of the panels' icons. @since 3.0.0 */
    [[nodiscard]] bool strip() const noexcept
    {
        return m_strip;
    }

    //=========================================================================================================
    /**
     * Lays the groups out in the dock.
     *
     * @param[in] rect      The dock's rectangle.
     * @param[in] available Whether a panel is there now; groups without any take no room.
     *
     * @return The groups shown, from top to bottom.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<DockGroupSlot> arrange(const Rect& rect, const std::function<bool(const std::string&)>& available) const;

    /** @return The arrangement as JSON: groups (panels, active, collapsed, weight), width and strip. @since 3.0.0 */
    [[nodiscard]] JSONObject to_json() const;

    //=========================================================================================================
    /**
     * Takes an arrangement of to_json(); a panel of the default it does not name stays where the default has it.
     *
     * @param[in] json  The arrangement.
     *
     * @return Whether it was one.
     *
     * @since 3.0.0
     */
    bool from_json(const JSONObject& json);

private:
    void tidy();

    std::vector<DockGroup> m_default;
    std::vector<DockGroup> m_groups;
    double m_width = default_width;
    bool m_strip = false;
};

} // namespace mne::viz

#endif // VIZ_PANEL_DOCK_H
