//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     chart_figure.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ChartFigure: any chart that draws itself into a Canvas (LineChart, ImagePlot, ...) as a SceneFigure.
 */

#ifndef VIZ_CHART_FIGURE_H
#define VIZ_CHART_FIGURE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include "display_list.h"
#include "scene_figure.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief A chart that draws itself into a Canvas of the view size - a LineChart, ImagePlot, BarChart, VectorPlot,
 * SplinePlot or any other painter - as a SceneFigure, so FigureView shows it in every backend.
 *
 * The figure fills the view and is not zoomable, as the chart lays itself out to the canvas size. The chart is
 * drawn by a painter function, e.g. painter_of() of a chart, which captures it by reference; call refresh() after
 * changing the chart. picture() renders it at any size, e.g. to save it with FigureWriter or write_svg().
 *
 * @snippet ex_plot_widgets/main.cpp chart_figure_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT ChartFigure : public SceneFigure
{
public:
    /** Draws the chart into a canvas of the view size with the given text metrics and font. */
    using Painter = std::function<void(Canvas& canvas, const TextMetrics& metrics, const Font& font)>;

    //=========================================================================================================
    /**
     * Constructs the figure of a chart.
     *
     * @param[in] painter   Draws the chart; without one the figure is empty.
     *
     * @since 3.0.0
     */
    explicit ChartFigure(Painter painter = {});

    //=========================================================================================================
    /**
     * Makes the painter of a chart that draws itself with draw(canvas, metrics, font) or draw(canvas, metrics).
     *
     * @param[in] chart   The chart; it must outlive the painter.
     *
     * @return A painter that draws the chart.
     *
     * @since 3.0.0
     */
    template<typename Chart>
    static Painter painter_of(const Chart& chart)
    {
        return [&chart](Canvas& canvas, const TextMetrics& metrics, const Font& font) {
            if constexpr (requires { chart.draw(canvas, metrics, font); }) {
                chart.draw(canvas, metrics, font);
            } else {
                static_cast<void>(font);
                chart.draw(canvas, metrics);
            }
        };
    }

    //=========================================================================================================
    /**
     * Replaces the painter and repaints.
     *
     * @param[in] painter   Draws the chart; without one the figure is empty.
     *
     * @since 3.0.0
     */
    void set_painter(Painter painter);

    //=========================================================================================================
    /**
     * Repaints the figure after its chart changed.
     *
     * @since 3.0.0
     */
    void refresh();

    //=========================================================================================================
    /**
     * Renders the chart at a size of its own, independent of the view.
     *
     * @param[in] width     Width of the picture in logical units.
     * @param[in] height    Height of the picture in logical units.
     * @param[in] metrics   Text metrics of the font.
     * @param[in] font      Font of the texts.
     *
     * @return The chart as a display list.
     *
     * @since 3.0.0
     */
    DisplayList picture(double width, double height, const TextMetrics& metrics, const Font& font) const;

    Rect bounds() const override;
    void draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const override;
    bool zoomable() const override;
    void resize(double width, double height) override;

private:
    Painter m_painter;       /**< Draws the chart. */
    double m_width = 800.0;  /**< Width of the view. */
    double m_height = 450.0; /**< Height of the view. */
};

} // namespace mne::viz

#endif // VIZ_CHART_FIGURE_H
