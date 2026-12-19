//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     panel_view.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    PanelView: a Panel shown in one render surface, its form above its figure.
 */

#ifndef VIZ_PANEL_VIEW_H
#define VIZ_PANEL_VIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include <mne/viz/figures/geometry.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/workbench/surface_compositor.h>
#include "figure_view.h"
#include "form_view.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class Panel;

//=============================================================================================================
/**
 * @brief Shows a Panel - its form with its item lists and trees, and its figure - in one render surface, the same
 * in every backend (qt::RenderSurfaceView, the SDL host, a workbench tile).
 *
 * The form is a FormView and the figure a FigureView, composed into one frame. Without a figure the form fills
 * the view. With one, the form keeps the height of its rows (at most @ref max_form_share of the view, scrolling
 * beyond) and the figure takes the rest; a form without fields leaves the whole view to the figure. Pointer
 * presses go to the part under the pointer and stay with it until the last button is released; keys and text go
 * to the form. The view keeps the panel alive; load and save its settings with Panel::load() and Panel::save().
 *
 * @snippet ex_viz_figures/main.cpp panel_view_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT PanelView : public RenderSurfaceClient
{
public:
    /** Largest share of the view height the form takes above a figure. */
    static constexpr double max_form_share = 0.6;

    //=========================================================================================================
    /**
     * Constructs the view of a panel.
     *
     * @param[in] panel   The panel; must not be null.
     * @param[in] theme   Colours and fonts of the form and the figure.
     *
     * @since 3.0.0
     */
    explicit PanelView(std::shared_ptr<Panel> panel, Theme theme = Theme::light());

    ~PanelView() override;
    PanelView(const PanelView&) = delete;
    PanelView& operator=(const PanelView&) = delete;

    //=========================================================================================================
    /**
     * @return The panel shown.
     *
     * @since 3.0.0
     */
    Panel& panel() const
    {
        return *m_panel;
    }

    //=========================================================================================================
    /**
     * @return The view of the panel's form.
     *
     * @since 3.0.0
     */
    FormView& form_view()
    {
        return m_formView;
    }

    //=========================================================================================================
    /**
     * @return The view of the panel's figure, or nullptr if the panel has none.
     *
     * @since 3.0.0
     */
    FigureView* figure_view() const
    {
        return m_figureView.get();
    }

    //=========================================================================================================
    /**
     * Changes the colours and fonts of the form and the figure.
     *
     * @param[in] theme   The theme.
     *
     * @since 3.0.0
     */
    void set_theme(const Theme& theme);

    //=========================================================================================================
    /**
     * @return The theme.
     *
     * @since 3.0.0
     */
    const Theme& theme() const
    {
        return m_theme;
    }

    //=========================================================================================================
    /**
     * @return Where the form is drawn, in view coordinates; empty if it is hidden.
     *
     * @since 3.0.0
     */
    Rect form_rect() const;

    //=========================================================================================================
    /**
     * @return Where the figure is drawn, in view coordinates; empty without a figure.
     *
     * @since 3.0.0
     */
    Rect figure_rect() const;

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
    SettingsForm* settings_form() override;

private:
    enum class Part
    {
        None,
        Form,
        Figure
    };

    void layout();
    Part part_at(double x, double y) const;
    RenderSurfaceClient* client_of(Part part);
    Rect rect_of(Part part) const;

    std::shared_ptr<Panel> m_panel;           /**< The panel shown. */
    Theme m_theme;                            /**< Colours and fonts. */
    FormView m_formView;                      /**< The form. */
    std::unique_ptr<FigureView> m_figureView; /**< The figure, if the panel has one. */
    EmbeddedSurface m_formSurface;            /**< The surface the form draws into. */
    EmbeddedSurface m_figureSurface;          /**< The surface the figure draws into. */
    SurfaceCompositor m_compositor;           /**< Composes both into one frame. */
    double m_width = 0.0;                     /**< Width of the view. */
    double m_height = 0.0;                    /**< Height of the view. */
    double m_ratio = 1.0;                     /**< Pixels per logical unit. */
    Rect m_formRect;                          /**< Where the form is drawn. */
    Rect m_figureRect;                        /**< Where the figure is drawn. */
    Part m_pressed = Part::None;              /**< The part holding the pointer while a button is down. */
};

} // namespace mne::viz

#endif // VIZ_PANEL_VIEW_H
