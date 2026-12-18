//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_response_figure.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    FilterResponseFigure: the magnitude response of a FilterKernel in dB up to the Nyquist frequency.
 */

#ifndef VIZ_FILTER_RESPONSE_FIGURE_H
#define VIZ_FILTER_RESPONSE_FIGURE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "display_list.h"
#include "filter_response_plot.h"
#include "scene_figure.h"

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{
class FilterKernel;
struct DesignedFilter;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief The magnitude response of a filter kernel in dB from 0 Hz to the Nyquist frequency, with its cut-off
 * frequencies marked, as a SceneFigure.
 *
 * set_filters() shows designed filters (FIR or IIR) as they are applied, with their group delay and impulse
 * response; set_plot() shows any other response. The figure is not zoomable: it lays the FilterResponsePlot out to
 * the view size. picture() renders it at any size, e.g. to export it with write_svg() or to_raster().
 *
 * @snippet ex_dsp_filter/main.cpp filter_response_figure_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT FilterResponseFigure : public SceneFigure
{
public:
    //=========================================================================================================
    /**
     * Shows the response of @p filter, titled with its name; filters without coefficients leave the figure as
     * it is.
     *
     * @param[in] filter   The filter kernel.
     */
    void set_filter(const mne::FilterKernel& filter);

    //=========================================================================================================
    /**
     * Shows designed filters applied one after the other (e.g. a band filter and a notch, mne_dsp's
     * create_filter() and create_notch_filter()) as they are applied: the magnitude of their product in dB re a gain
     * of 1 on 16385 frequencies (-120 dB floor) with the -3 and -6 dB levels, their summed group delay in ms where the
     * gain is above -60 dB (undefined where it vanishes, not drawn there), and the
     * impulse response of the cascade, cut to where it exceeds 1e-3 of its peak; the pass-band edges and notch
     * frequencies are solid markers, the stop-band edges dashed.
     *
     * @param[in] filters   The filters; none shows nothing.
     * @param[in] title     The title, e.g. the design.
     *
     * @since 3.0.0
     */
    void set_filters(const std::vector<const mne::DesignedFilter*>& filters, std::string title = {});

    //=========================================================================================================
    /**
     * Shows a response prepared by the caller, e.g. the magnitude and phase of an IIR filter.
     *
     * @param[in] plot   The plot with its response, cut-offs, title and colours.
     *
     * @since 3.0.0
     */
    void set_plot(FilterResponsePlot plot);

    //=========================================================================================================
    /**
     * @param[in] foreground   Colour of the axes, labels and response.
     * @param[in] cutoff       Colour of the cut-off markers.
     */
    void set_colors(Color foreground, Color cutoff = {220, 0, 0});

    //=========================================================================================================
    /**
     * @return The plot with the response shown.
     */
    const FilterResponsePlot& plot() const
    {
        return m_plot;
    }

    //=========================================================================================================
    /**
     * Renders the figure on a white picture of its own.
     *
     * @param[in] width     Width of the picture in pixels.
     * @param[in] height    Height of the picture in pixels.
     * @param[in] metrics   Metrics of the font, to lay out text.
     * @param[in] font      Base font.
     *
     * @return The picture.
     */
    DisplayList picture(double width, double height, const TextMetrics& metrics, const Font& font) const;

    Rect bounds() const override;
    void draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const override;
    bool zoomable() const override;
    void resize(double width, double height) override;

private:
    FilterResponsePlot m_plot; /**< The response, its cut-offs and colours. */
    double m_width = 400.0;    /**< Width of the view. */
    double m_height = 250.0;   /**< Height of the view. */
};

} // namespace mne::viz

#endif // VIZ_FILTER_RESPONSE_FIGURE_H
