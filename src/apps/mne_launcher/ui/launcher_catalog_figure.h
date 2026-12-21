//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_catalog_figure.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherCatalogFigure: the components of MNE-CPP as cards in a grid or rows of a list, in the sections
 *           Installed and Available, with a toolbar (search, channel, Update all, refresh, grid or list) - the main
 *           view of MNE Launcher's window, drawn by mne_viz.
 */

#ifndef MNE_LAUNCHER_CATALOG_FIGURE_H
#define MNE_LAUNCHER_CATALOG_FIGURE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <launcher_catalog.h>

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The catalog of MNE Launcher: cards in a grid or rows of a list.
 *
 * A click reports an action to the window: "primary" (Open, Install or Update to x.y of a component), "select",
 * "menu.<item>" (an entry of a component's "..." menu: notes, repair, rollback, remove, install_all, details),
 * "layout" (grid or list), "update_all", "refresh", "channel" (an entry of the channel menu), "search", "clear_search"
 * and "cancel" (the job of a component).
 *
 * @since 3.0.0
 */
class LauncherCatalogFigure : public viz::SceneFigure
{
public:
    using Action = std::function<void(const std::string& action, const std::string& id, const std::string& value)>;

    //=========================================================================================================
    /**
     * @param[in] catalog   The catalog shown; it outlives the figure.
     * @param[in] act       Receives the actions of clicks.
     *
     * @since 3.0.0
     */
    LauncherCatalogFigure(const LauncherCatalog& catalog, Action act);

    /** @param[in] theme The tokens. @since 3.0.0 */
    void set_theme(const viz::Theme& theme);

    /** The catalog changed: draws it again. @since 3.0.0 */
    void refresh();

    /** @param[in] metrics The metrics of the host's fonts, for the "..." menus. @since 3.0.0 */
    void set_text_metrics(const viz::TextMetrics* metrics);

    //=========================================================================================================
    /**
     * @param[in] id    A component.
     * @param[in] png   Its icon, a PNG (an application's or a component's); drawn as a rounded square
     *                  (viz::ChromePainter::application_icon()).
     *
     * @since 3.0.0
     */
    void set_icon(const std::string& id, std::span<const std::uint8_t> png);

    /** @param[in] id A component. @return Its icon; nullptr if it has none (a monogram is drawn). @since 3.0.0 */
    [[nodiscard]] const viz::ApplicationIcon* icon(std::string_view id) const;

    //=========================================================================================================
    /**
     * @param[in] action   An action, e.g. "primary".
     * @param[in] id       The component or value it belongs to; empty for the toolbar's.
     *
     * @return Where its control was drawn last; nothing if it was not (tests click there).
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<viz::Rect> target(std::string_view action, std::string_view id = {}) const;

    /** @return The cards drawn last, by component, in their order. @since 3.0.0 */
    [[nodiscard]] const std::vector<std::pair<std::string, viz::Rect>>& drawn() const noexcept;

    //=========================================================================================================
    /**
     * Opens the "..." menu of a component (or the channel menu for "channel").
     *
     * @param[in] id   The component, or "channel".
     *
     * @return Whether it opened.
     *
     * @since 3.0.0
     */
    bool open_menu(const std::string& id);

    /** @return The entries of the open menu; empty if none is open. @since 3.0.0 */
    [[nodiscard]] std::vector<viz::MenuItemDescription> menu_items() const;

    /** @return The component (or "channel") whose menu is open; empty if none. @since 3.0.0 */
    [[nodiscard]] const std::string& menu_owner() const noexcept;

    /** Closes the open menu. @since 3.0.0 */
    void close_menu();

    // SceneFigure
    [[nodiscard]] viz::Rect bounds() const override;
    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    [[nodiscard]] bool zoomable() const override;
    void resize(double width, double height) override;
    bool press(viz::Point point, viz::Modifier modifiers) override;
    void release(viz::Point point) override;
    void hover(std::optional<viz::Point> point) override;
    bool double_click(viz::Point point) override;

private:
    struct Hit
    {
        viz::Rect rect;
        std::string action;
        std::string id;
        std::string value;
    };

    /** The widths of the toolbar's parts. */
    struct ToolbarWidths
    {
        double tabs = 0.0;    // the kinds
        double left = 0.0;    // the kinds and the search
        double channel = 0.0; // the channel's select box
        double update = 0.0;  // Update all
        double right = 0.0;   // the controls on the right
    };
    [[nodiscard]] ToolbarWidths toolbar_widths(const viz::ChromePainter& painter) const;
    [[nodiscard]] bool toolbar_wraps() const;
    [[nodiscard]] double toolbar_height() const;
    [[nodiscard]] std::string channel_label() const;
    [[nodiscard]] std::string update_label() const;
    void draw_toolbar(viz::Canvas& canvas, const viz::ChromePainter& painter) const;
    double draw_banner(viz::Canvas& canvas, const viz::ChromePainter& painter, double y) const;
    double draw_section(viz::Canvas& canvas, const viz::ChromePainter& painter, double y, const std::string& title, const std::string& note,
                        const std::vector<const LauncherCard*>& cards) const;
    void draw_card(viz::Canvas& canvas, const viz::ChromePainter& painter, const LauncherCard& card, const viz::Rect& rect) const;
    void draw_row(viz::Canvas& canvas, const viz::ChromePainter& painter, const LauncherCard& card, const viz::Rect& rect) const;
    void draw_actions(viz::Canvas& canvas, const viz::ChromePainter& painter, const LauncherCard& card, const viz::Rect& area, bool compact) const;
    void draw_progress(viz::Canvas& canvas, const viz::ChromePainter& painter, const LauncherCard& card, const viz::Rect& area) const;
    void draw_component_icon(viz::Canvas& canvas, const viz::ChromePainter& painter, const LauncherCard& card, const viz::Rect& box) const;
    void button(const viz::ChromePainter& painter, const viz::Rect& rect, const std::string& label, viz::ButtonKind kind, const std::string& action,
                const std::string& id, std::optional<viz::Icon> icon = std::nullopt, bool enabled = true) const;
    [[nodiscard]] double content_height() const;
    [[nodiscard]] int columns() const;
    [[nodiscard]] double section_height(std::size_t count) const;
    [[nodiscard]] const Hit* hit_at(viz::Point point) const;
    [[nodiscard]] std::vector<viz::MenuItemDescription> items_for(const std::string& id) const;
    [[nodiscard]] std::string hit_key(const Hit& hit) const;

    const LauncherCatalog& m_catalog;
    Action m_act;
    viz::Theme m_theme;
    const viz::TextMetrics* m_metrics = nullptr;
    double m_width = 1100.0;
    double m_height = 760.0;
    std::map<std::string, viz::ApplicationIcon, std::less<>> m_icons;
    std::string m_hovered;
    std::string m_pressed;
    viz::PopupMenu m_menu;
    std::string m_menuOwner;
    mutable std::vector<Hit> m_hits;
    mutable std::vector<std::pair<std::string, viz::Rect>> m_drawn;
};

//=============================================================================================================
/**
 * @param[in] png      An icon, a PNG (RGB).
 * @param[in] side     The side of the image, pixels.
 *
 * @return The icon resampled to @p side, each pixel the mean of its area; nullptr if the PNG cannot be read.
 *
 * @since 3.0.0
 */
std::shared_ptr<const viz::Image> launcher_icon_image(std::span<const std::uint8_t> png, int side);

} // namespace mne

#endif // MNE_LAUNCHER_CATALOG_FIGURE_H
