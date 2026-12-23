//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_library_view.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The library of MNE Inspect on the shared frame (T27.2): a grid of previews with badges or a list of
 *           metadata, the comparison of two files, the filter bar in the side panel and the selected file in the
 *           inspector - every action an inspect.library.* command.
 */

#ifndef MNE_INSPECT_LIBRARY_VIEW_H
#define MNE_INSPECT_LIBRARY_VIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inspect_library_commands.h"

#include <analyze_window.h>

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The files of the library as a grid of previews with badges (flag, stars, bad channels, datatype) or as a
 * list with a column per metadata field, under a bar with the library's name, the files listed and the switch of
 * grid and list. A click selects a file, a double click views it, a shift click compares it with the selected one;
 * in the grid a click on the flag or the stars of a card flags or rates it.
 *
 * @since 3.0.0
 */
class InspectLibraryFigure : public viz::SceneFigure
{
public:
    /** Runs a command of the registry for a person's action. */
    using Runner = std::function<void(const std::string& id, const JSONObject& params)>;

    //=========================================================================================================
    /**
     * @param[in] library   The library's session; it outlives the figure.
     * @param[in] run       Runs the inspect.library.* command of an action.
     *
     * @since 3.0.0
     */
    InspectLibraryFigure(const InspectLibrarySession& library, Runner run);

    /** @param[in] theme The colours and fonts. @since 3.0.0 */
    void set_theme(const viz::Theme& theme);

    /** Takes the previews that became ready and draws what changed. @since 3.0.0 */
    void refresh();

    /** @return The ids of the files drawn, in order; with the rectangle of each the last time they were drawn. @since 3.0.0 */
    [[nodiscard]] const std::vector<std::pair<std::string, viz::Rect>>& drawn() const noexcept
    {
        return m_drawn;
    }

    //=========================================================================================================
    /**
     * @param[in] action    "select" (a card or row), "flag", "rate" (a star; @p value its number) or "layout" (@p id
     *                      "grid" or "list").
     * @param[in] id        The file, or the layout.
     * @param[in] value     The star.
     *
     * @return Where a click does it, as last drawn; nothing if it was not drawn.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<viz::Rect> target(std::string_view action, std::string_view id, int value = 0) const;

    /** @return How many previews are drawn as images. @since 3.0.0 */
    [[nodiscard]] int thumbnails() const noexcept
    {
        return m_thumbnails;
    }

    // SceneFigure
    [[nodiscard]] viz::Rect bounds() const override;
    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    [[nodiscard]] bool zoomable() const override;
    void resize(double width, double height) override;
    bool press(viz::Point point, viz::Modifier modifiers) override;
    bool double_click(viz::Point point) override;

private:
    struct Hit
    {
        viz::Rect rect;
        std::string action;
        std::string id;
        int value = 0;
    };

    void draw_bar(viz::Canvas& canvas, const viz::TextMetrics& metrics) const;
    void draw_grid(viz::Canvas& canvas, const viz::TextMetrics& metrics) const;
    void draw_list(viz::Canvas& canvas, const viz::TextMetrics& metrics) const;
    void draw_card(viz::Canvas& canvas, const viz::TextMetrics& metrics, const InspectLibraryItem& item, const viz::Rect& card) const;
    void draw_preview(viz::Canvas& canvas, const InspectLibraryItem& item, const viz::Rect& area) const;
    void draw_stars(viz::Canvas& canvas, const std::string& id, int rating, viz::Point origin, double size, bool hits) const;
    [[nodiscard]] double content_height() const;
    [[nodiscard]] int columns() const;
    [[nodiscard]] const Hit* hit_at(viz::Point point) const;

    const InspectLibrarySession& m_library;
    Runner m_run;
    viz::Theme m_theme;
    double m_width = 600.0;
    double m_height = 400.0;
    std::uint64_t m_generation = 0;
    std::map<std::string, std::shared_ptr<const viz::Image>, std::less<>> m_images;
    int m_thumbnails = 0;
    mutable std::vector<Hit> m_hits;
    mutable std::vector<std::pair<std::string, viz::Rect>> m_drawn;
};

//=============================================================================================================
/**
 * @brief Two files of the library side by side: their previews, and their metadata row by row with the rows that
 * differ marked and the channels bad in one of them only.
 *
 * @since 3.0.0
 */
class InspectCompareFigure : public viz::SceneFigure
{
public:
    /** @param[in] library The library's session; it outlives the figure. @since 3.0.0 */
    explicit InspectCompareFigure(const InspectLibrarySession& library);

    /** @param[in] theme The colours and fonts. @since 3.0.0 */
    void set_theme(const viz::Theme& theme);

    /** Reads the comparison and the previews again. @since 3.0.0 */
    void refresh();

    /** @return The comparison drawn (inspect_compare()); empty while nothing is compared. @since 3.0.0 */
    [[nodiscard]] const JSONObject& comparison() const noexcept
    {
        return m_comparison;
    }

    // SceneFigure
    [[nodiscard]] viz::Rect bounds() const override;
    void draw(viz::Canvas& canvas, const viz::TextMetrics& metrics, const viz::Font& font) const override;
    [[nodiscard]] bool zoomable() const override;
    void resize(double width, double height) override;

private:
    const InspectLibrarySession& m_library;
    viz::Theme m_theme;
    double m_width = 600.0;
    double m_height = 400.0;
    JSONObject m_comparison;
    std::array<std::shared_ptr<const viz::Image>, 2> m_images{};
    std::array<std::string, 2> m_titles{};
};

//=============================================================================================================
/**
 * @brief The library of MNE Inspect in the window of MNE Analyze's views (AnalyzeWindowExtension): the tiles
 * "library" (InspectLibraryFigure) and "compare" (InspectCompareFigure), the Library entry of the rail with the
 * filter bar as its panel, the welcome card that opens a library, and the selected file with all its metadata,
 * its flag, stars and note in the inspector. Every action runs an inspect.library.* command, as an agent would.
 *
 * @since 3.0.0
 */
class InspectLibraryView : public AnalyzeWindowExtension
{
public:
    //=========================================================================================================
    /**
     * @param[in] frame         The frame; it outlives the view.
     * @param[in] application   The application; it outlives the view.
     * @param[in] library       The library's session; it outlives the view.
     *
     * @since 3.0.0
     */
    InspectLibraryView(viz::ApplicationFrame& frame, viz::Application& application, InspectLibrarySession& library);
    ~InspectLibraryView() override;

    InspectLibraryView(const InspectLibraryView&) = delete;
    InspectLibraryView& operator=(const InspectLibraryView&) = delete;

    /** @return The grid or list. @since 3.0.0 */
    [[nodiscard]] InspectLibraryFigure& figure() noexcept
    {
        return *m_figure;
    }

    /** @return The comparison. @since 3.0.0 */
    [[nodiscard]] InspectCompareFigure& comparison() noexcept
    {
        return *m_compare;
    }

    /** @return The filter bar of the side panel. @since 3.0.0 */
    [[nodiscard]] viz::SettingsForm& filters() noexcept
    {
        return *m_filterForm;
    }

    /** @return The flag, stars and note of the selected file in the inspector; nullptr while none is selected. @since 3.0.0 */
    [[nodiscard]] viz::SettingsForm* annotation_form() noexcept
    {
        return m_annotationForm.get();
    }

    // AnalyzeWindowExtension
    void attach(AnalyzeWindow& window) override;
    [[nodiscard]] std::vector<viz::WorkbenchTile> tiles() override;
    [[nodiscard]] bool has_content() const override;
    [[nodiscard]] std::vector<viz::PresetCard> welcome_cards() const override;
    [[nodiscard]] std::vector<viz::RailEntry> rail_entries() const override;
    std::optional<std::pair<std::string, viz::RenderSurfaceClient*>> side_panel(const std::string& id) override;
    [[nodiscard]] std::vector<viz::InspectorSection> inspector_sections() override;
    [[nodiscard]] std::string inspector_title() const override;
    bool chrome_command(const std::string& command) override;
    [[nodiscard]] JSONObject inspect() const override;
    void apply_theme(const viz::Theme& theme) override;

private:
    void run(const std::string& id, const JSONObject& params);
    void on_change(InspectLibrarySession::Change change);
    void build_filters();
    void read_filters();
    void build_annotation_form();

    viz::ApplicationFrame& m_frame;
    viz::Application& m_application;
    InspectLibrarySession& m_library;
    AnalyzeWindow* m_window = nullptr;
    viz::Theme m_theme;
    std::unique_ptr<InspectLibraryFigure> m_figure;
    std::unique_ptr<viz::FigureView> m_figureView;
    std::unique_ptr<InspectCompareFigure> m_compare;
    std::unique_ptr<viz::FigureView> m_compareView;
    std::unique_ptr<viz::SettingsForm> m_filterForm;
    std::unique_ptr<viz::FormView> m_filterView;
    JSONObject m_filterFacets; /**< The facets of the library the filters offer as choices. */
    std::unique_ptr<viz::SettingsForm> m_annotationForm;
    std::unique_ptr<viz::FormView> m_annotationView;
    std::unique_ptr<viz::SettingsForm> m_retiredAnnotationForm;
    std::unique_ptr<viz::FormView> m_retiredAnnotationView;
    std::string m_annotated;
    int m_listener = 0;
    bool m_applying = false;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

} // namespace mne

#endif // MNE_INSPECT_LIBRARY_VIEW_H
