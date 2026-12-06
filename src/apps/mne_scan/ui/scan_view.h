//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_view.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanView: the base of the views of the MNE Scan window, painted with mne_viz's canvas in the Clinical
 *           Calm tokens of the window's theme, and the painting helpers they share.
 */

#ifndef MNE_SCAN_VIEW_H
#define MNE_SCAN_VIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A view of the MNE Scan window: a render-surface client whose content a subclass paints on a canvas with the
 * window's theme; it is painted again only after changed().
 *
 * @since 3.0.0
 */
class ScanView : public viz::RenderSurfaceClient
{
public:
    //=========================================================================================================
    /**
     * Makes a view.
     *
     * @param[in] theme     The window's theme; it outlives the view.
     *
     * @since 3.0.0
     */
    explicit ScanView(const viz::Theme& theme);

    ~ScanView() override;

    ScanView(const ScanView&) = delete;
    ScanView& operator=(const ScanView&) = delete;

    //=========================================================================================================
    /**
     * Marks the content as changed: the next frame paints it again.
     *
     * @since 3.0.0
     */
    void changed();

    //=========================================================================================================
    /**
     * @return What the view shows, e.g. "traces" or "butterfly", for ui.inspect.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual std::string kind() const = 0;

    //=========================================================================================================
    /**
     * @return What the view shows now, for ui.inspect and tests: its kind and view-specific facts.
     *
     * @since 3.0.0
     */
    [[nodiscard]] virtual JSONObject inspect() const;

    //=========================================================================================================
    /**
     * @return Times the content was painted, for tests.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::uint64_t paints() const
    {
        return m_paints;
    }

    void set_text_metrics(const viz::TextMetrics* metrics) override;
    void resize(const viz::RenderSurfaceSize& size) override;
    viz::GPUFrame frame(const viz::GPUFrameTarget& target) override;
    const viz::GPUResources& resources() const override;

protected:
    //=========================================================================================================
    /**
     * Paints the content.
     *
     * @param[in] canvas    The canvas, cleared to the theme's surface.
     * @param[in] area      The view's rectangle.
     * @param[in] painter   A painter on @p canvas with the theme and the text metrics.
     *
     * @since 3.0.0
     */
    virtual void paint(viz::Canvas& canvas, const viz::Rect& area, const viz::ChromePainter& painter) = 0;

    /** @return The theme. @since 3.0.0 */
    [[nodiscard]] const viz::Theme& theme() const
    {
        return m_theme;
    }

    /** @return The view's width in logical units. @since 3.0.0 */
    [[nodiscard]] double width() const
    {
        return m_width;
    }

    /** @return The view's height in logical units. @since 3.0.0 */
    [[nodiscard]] double height() const
    {
        return m_height;
    }

private:
    const viz::Theme& m_theme;
    viz::ApproximateTextMetrics m_approximate;
    const viz::TextMetrics* m_metrics = &m_approximate;
    viz::SurfaceCompositor m_compositor;
    double m_width = 0.0;
    double m_height = 0.0;
    std::uint64_t m_revision = 1;
    std::uint64_t m_paints = 0;
    bool m_dark = false;
};

//=============================================================================================================
/**
 * @param[in] v     A value from -1 to 1.
 * @param[in] dark  Whether the theme is dark: the centre is a dim grey then, so the map does not glare.
 *
 * @return A calm diverging colour: blue below zero, grey at zero, red above.
 *
 * @since 3.0.0
 */
viz::Color scan_diverging_color(double v, bool dark);

//=============================================================================================================
/**
 * @param[in] color     Colour.
 * @param[in] width     Width.
 *
 * @return A pen with round caps and joins.
 *
 * @since 3.0.0
 */
viz::Pen scan_round_pen(viz::Color color, double width);

//=============================================================================================================
/**
 * Draws a head seen from above: the outline, the nose and the ears.
 *
 * @param[in] canvas    The canvas.
 * @param[in] center    Centre.
 * @param[in] radius    Radius.
 * @param[in] ink       Colour of the outline.
 * @param[in] fill      Fill of the head; transparent for none.
 *
 * @since 3.0.0
 */
void scan_draw_head(viz::Canvas& canvas, viz::Point center, double radius, viz::Color ink, viz::Color fill);

//=============================================================================================================
/**
 * Draws an empty state: an icon, a headline and a hint, centred in an area.
 *
 * @param[in] painter   The painter.
 * @param[in] area      The area.
 * @param[in] icon      The icon.
 * @param[in] title     The headline.
 * @param[in] hint      A line below it.
 *
 * @since 3.0.0
 */
void scan_draw_empty(const viz::ChromePainter& painter, const viz::Rect& area, viz::Icon icon, std::string_view title, std::string_view hint);

//=============================================================================================================
/**
 * Draws a row of legend chips, e.g. the quality classes of a map.
 *
 * @param[in] painter   The painter.
 * @param[in] origin    Left end of the row's baseline box.
 * @param[in] chips     Text and severity of each chip.
 *
 * @return The right end of the row.
 *
 * @since 3.0.0
 */
double scan_draw_legend(const viz::ChromePainter& painter, viz::Point origin, std::span<const std::pair<std::string, viz::StatusSeverity>> chips);

//=============================================================================================================
/**
 * Gives a trace browser the Clinical Calm colours of a theme: background, signal colour and the colours of its
 * channel types.
 *
 * @param[in, out] browser  The browser.
 * @param[in] theme         The theme.
 *
 * @since 3.0.0
 */
void scan_apply_trace_theme(viz::TraceBrowserClient& browser, const viz::Theme& theme);

} // namespace mne

#endif // MNE_SCAN_VIEW_H
