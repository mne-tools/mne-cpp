//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     workbench_root.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    WorkbenchRoot: the root client of an application window: its WorkbenchShell and, for hosts without
 *           native menus, a drawn menu bar above it.
 */

#ifndef VIZ_WORKBENCH_ROOT_H
#define VIZ_WORKBENCH_ROOT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/figures/text_metrics.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/viz_global.h>
#include <mne/viz/workbench/popup_menu.h>
#include <mne/viz/workbench/surface_compositor.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class WorkbenchShell;

//=============================================================================================================
/**
 * @brief The root client of an application window: draws its WorkbenchShell and, where the host has no native
 * menus (the SDL host on Windows, Linux and in the browser), a compact menu bar above it, in the colour of the top
 * bar: the titles of the top-level menus, each opening its entries below it (a submenu as a heading with its entries).
 * As on Windows and Linux it works with the keyboard: Alt pressed and released alone or F10 (Key::Menu, Key::F10)
 * selects the first title and underlines the access keys, Alt and an access key opens that menu, Left and Right move
 * between the titles (also with a menu open), Down, Return or Space open a menu, Escape steps back. While a menu is
 * open the pointer over another title opens that one. Remembers whether the last frame had damage, for the frame
 * statistics.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT WorkbenchRoot : public RenderSurfaceClient
{
public:
    /**
     * @brief What the root asks its window for.
     *
     * @since 3.0.0
     */
    struct Callbacks
    {
        std::function<std::vector<MenuItemDescription>()> menus;    /**< The menu bar. */
        std::function<void(const std::string& command)> trigger;    /**< Runs a chosen menu entry. */
        std::function<void(const RenderSurfaceSize& size)> resized; /**< The host gave the root a new size. */
    };

    /** Height of the drawn menu bar in logical pixels. @since 3.0.0 */
    static constexpr double menu_bar_height = 28.0;

    //=========================================================================================================
    /**
     * @param[in] shell     The shell it draws; it outlives the root.
     * @param[in] callbacks What it asks its window for.
     *
     * @since 3.0.0
     */
    WorkbenchRoot(WorkbenchShell& shell, Callbacks callbacks);

    ~WorkbenchRoot() override;

    WorkbenchRoot(const WorkbenchRoot&) = delete;
    WorkbenchRoot& operator=(const WorkbenchRoot&) = delete;
    WorkbenchRoot(WorkbenchRoot&&) = delete;
    WorkbenchRoot& operator=(WorkbenchRoot&&) = delete;

    //=========================================================================================================
    /**
     * @param[in] drawn     Whether the root draws the menu bar above the shell (hosts without native menus).
     *
     * @since 3.0.0
     */
    void set_drawn_menus(bool drawn);

    /** @return Whether the root draws the menu bar. @since 3.0.0 */
    [[nodiscard]] bool drawn_menus() const
    {
        return m_drawnMenus;
    }

    /** @return Where the shell lies in the root: below the drawn menu bar. @since 3.0.0 */
    [[nodiscard]] Point shell_origin() const;

    /** @return Whether the last frame had no damage. @since 3.0.0 */
    [[nodiscard]] bool unchanged() const
    {
        return m_unchanged;
    }

    //=========================================================================================================
    /**
     * Opens a menu of the drawn menu bar below its title.
     *
     * @param[in] title     The menu's title, e.g. "File"; empty for the first.
     *
     * @return Whether the bar has the menu and draws it.
     *
     * @since 3.0.0
     */
    bool open_menu(const std::string& title = {});

    /** Reads the window's menus again for the drawn menu bar, e.g. after its commands changed. @since 3.0.0 */
    void refresh_menus();

    /** @return Whether a menu of the drawn menu bar is open. @since 3.0.0 */
    [[nodiscard]] bool menu_open() const
    {
        return m_menu.is_open();
    }

    /** @return The title of the open menu, else of the title selected with the keyboard; empty for none. @since 3.0.0 */
    [[nodiscard]] std::string active_menu() const;

    /** @param[in] title A top-level menu, e.g. "View". @return Where its title is drawn in the menu bar; none without it. @since 3.0.0 */
    [[nodiscard]] std::optional<Rect> menu_title_rect(const std::string& title) const;

    /** @param[in] title A top-level menu. @return Its access key (Alt and the letter open it), in upper case; 0 for none. @since 3.0.0 */
    [[nodiscard]] char32_t access_key(const std::string& title) const;

    void attach(RenderSurface* surface) override;
    void resize(const RenderSurfaceSize& size) override;
    bool handle_pointer(const PointerEvent& event) override;
    bool handle_wheel(const WheelEvent& event) override;
    bool handle_key(const KeyEvent& event) override;
    bool handle_text_editing(const TextEditingEvent& event) override;
    bool tick(std::int64_t now_ms) override;
    void set_text_metrics(const TextMetrics* metrics) override;
    std::string tooltip(double x, double y) const override;
    GPUFrame frame(const GPUFrameTarget& target) override;
    const GPUResources& resources() const override;

private:
    struct Title
    {
        std::string label;
        Rect rect;
        std::size_t access = std::string::npos; /**< Index of the access key in the label. */
        std::vector<MenuItemDescription> entries;
    };

    void lay_out_titles();
    void open_index(int index);
    void close_menus();
    [[nodiscard]] int title_at(Point p) const;
    [[nodiscard]] double bar_height() const;
    [[nodiscard]] RenderSurfaceSize shell_size() const;
    DisplayList draw_bar() const;
    void request();

    WorkbenchShell& m_shell;
    Callbacks m_callbacks;
    EmbeddedSurface m_embedded;
    SurfaceCompositor m_compositor;
    PopupMenu m_menu;
    ApproximateTextMetrics m_approximate;
    const TextMetrics* m_metrics = &m_approximate;
    std::vector<Title> m_titles;
    RenderSurfaceSize m_size;
    double m_width = 0.0;
    double m_height = 0.0;
    std::uint64_t m_revision = 1;
    int m_open = -1;         /**< The title whose menu is open. */
    int m_selected = -1;     /**< The title selected with the keyboard while no menu is open. */
    int m_hovered = -1;      /**< The title under the pointer. */
    bool m_keyboard = false; /**< The bar was reached with the keyboard: access keys are underlined. */
    bool m_laidOut = false;  /**< The titles were read from the window's menus. */
    bool m_drawnMenus = false;
    bool m_unchanged = false;
};

} // namespace mne::viz

#endif // VIZ_WORKBENCH_ROOT_H
