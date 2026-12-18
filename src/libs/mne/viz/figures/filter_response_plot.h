//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_response_plot.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    FilterResponsePlot draws the magnitude response of a filter in dB, and optionally its phase or group
 *           delay and its impulse response, with its pass- and stop-band edges.
 */

#ifndef VIZ_FILTER_RESPONSE_PLOT_H
#define VIZ_FILTER_RESPONSE_PLOT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "canvas.h"
#include "../viz_global.h"
#include "style.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class TextMetrics;

/**
 * @brief Magnitude response of a filter from 0 Hz to the Nyquist frequency in dB, with its phase or group delay and
 * its impulse response.
 *
 * The response is normalised to its largest value, so the pass band sits at 0 dB (or, with set_normalized(false),
 * shown in dB re a gain of 1, so pass-band loss stays visible), and cut at the floor (-100 dB by default). Cut-off
 * (pass-band) frequencies are solid vertical marker lines, stop-band edges (set_stop_edges()) dashed ones, reference
 * levels (set_reference_levels(), e.g. -3 and -6 dB) dotted horizontal lines. When the response has more points than
 * the plot has pixels, each pixel column draws the lowest and highest value it covers, so narrow notches stay
 * visible. With a phase response (set_phase()) alone the plot has two panels side by side, "Magnitude" and "Phase"
 * from -180 to 180 degrees. With a group delay (set_group_delay()) or an impulse response (set_impulse_response())
 * the magnitude spans the width on top and the phase or group delay (in ms over frequency) and the impulse response
 * (over time in ms) share the row below.
 *
 * @snippet ex_viz_figures/main.cpp filter_response_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT FilterResponsePlot
{
public:
    /**
     * Sets the response.
     *
     * @param[in] magnitude   Linear magnitude |H(f)| at frequencies spaced evenly from 0 Hz to @p nyquist, both
     *                        included.
     * @param[in] nyquist     Nyquist frequency in Hz, half the sampling frequency.
     */
    void set_response(std::vector<double> magnitude, double nyquist);

    /**
     * Sets the phase response, drawn in a second panel to the right of the magnitude.
     *
     * @param[in] degrees   Phase in degrees at the frequencies of the magnitude response, wrapped to -180 to 180;
     *                      empty to draw the magnitude alone.
     *
     * @since 3.0.0
     */
    void set_phase(std::vector<double> degrees);

    /** @return The phase response in degrees; empty if only the magnitude is drawn. */
    const std::vector<double>& phase() const
    {
        return m_phase;
    }

    /**
     * Sets the colour of the phase response.
     *
     * @param[in] color   Line colour (default dark blue).
     *
     * @since 3.0.0
     */
    void set_phase_color(Color color);

    /**
     * Sets the cut-off frequencies drawn as markers.
     *
     * @param[in] frequencies   Frequencies in Hz; those outside 0 Hz to the Nyquist frequency are not drawn.
     */
    void set_cutoffs(std::vector<double> frequencies);

    /**
     * Sets the stop-band edges, drawn as dashed markers in the colour of the cut-offs.
     *
     * @param[in] frequencies   Frequencies in Hz.
     *
     * @since 3.0.0
     */
    void set_stop_edges(std::vector<double> frequencies);

    /** @return The stop-band edges in Hz. @since 3.0.0 */
    const std::vector<double>& stop_edges() const
    {
        return m_stopEdges;
    }

    /**
     * Sets levels of the magnitude drawn as dotted, labelled horizontal lines, e.g. -3 and -6 dB.
     *
     * @param[in] decibels   Levels in dB.
     *
     * @since 3.0.0
     */
    void set_reference_levels(std::vector<double> decibels);

    /**
     * Sets whether the magnitude is normalised to its largest value (the default) or shown in dB re a gain of 1.
     *
     * @param[in] normalized   true: 0 dB is the largest value; false: 0 dB is a gain of 1.
     *
     * @since 3.0.0
     */
    void set_normalized(bool normalized);

    /**
     * Sets the group delay, drawn in its own panel over frequency (instead of the phase).
     *
     * @param[in] milliseconds   Group delay in ms at the frequencies of the magnitude response, NaN where it is undefined
     *                           (not drawn); empty for none.
     *
     * @since 3.0.0
     */
    void set_group_delay(std::vector<double> milliseconds);

    /** @return The group delay in ms; empty if none is drawn. @since 3.0.0 */
    const std::vector<double>& group_delay() const
    {
        return m_delay;
    }

    /**
     * Sets the impulse response, drawn in its own panel over time.
     *
     * @param[in] times    Time of each sample in s, increasing (negative before the impulse of a non-causal filter).
     * @param[in] values   The response at each time; empty for none.
     *
     * @since 3.0.0
     */
    void set_impulse_response(std::vector<double> times, std::vector<double> values);

    /** @return The values of the impulse response; empty if none is drawn. @since 3.0.0 */
    const std::vector<double>& impulse_response() const
    {
        return m_impulse;
    }

    /**
     * Sets the title above the plot, e.g. the filter's name.
     *
     * @param[in] title   Title text.
     */
    void set_title(std::string title);

    /**
     * Sets the lowest level shown; lower values are drawn at it.
     *
     * @param[in] db   Floor in dB, below 0 (default -100).
     */
    void set_floor_db(double db);

    /**
     * Sets the colours.
     *
     * @param[in] foreground   Text, frame, grid and response (default black).
     * @param[in] cutoff       Cut-off markers (default red).
     */
    void set_colors(Color foreground, Color cutoff = {220, 0, 0});

    /** @return The response in dB relative to its maximum (re 1 if not normalised), cut at the floor; empty without a response. */
    std::vector<double> magnitude_db() const;

    /** @return The colour of the axes, labels and response. @since 3.0.0 */
    Color foreground() const
    {
        return m_foreground;
    }

    /** @return The colour of the cut-off markers. @since 3.0.0 */
    Color cutoff_color() const
    {
        return m_cutoff;
    }

    /** @return The Nyquist frequency in Hz. */
    double nyquist() const
    {
        return m_nyquist;
    }

    /** @return The cut-off frequencies in Hz. */
    const std::vector<double>& cutoffs() const
    {
        return m_cutoffs;
    }

    /**
     * Draws the plot onto @p canvas, filling its size.
     *
     * @param[in, out] canvas    Canvas to draw on.
     * @param[in]      metrics   Text metrics of the backend, for the margins.
     * @param[in]      font      Font of the tick labels; the title is larger and bold.
     */
    void draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const;

    /**
     * @param[in] width     Width of the figure in pixels.
     * @param[in] height    Height of the figure in pixels.
     * @param[in] metrics   Text metrics of the backend.
     * @param[in] font      Font of the tick labels.
     *
     * @return The plot as a display list.
     */
    DisplayList render(double width, double height, const TextMetrics& metrics, const Font& font) const;

private:
    /**
     * Draws one panel: grid, tick labels, the values, the cut-off markers and the frame.
     *
     * @param[in, out] canvas      Canvas to draw on.
     * @param[in]      frameLeft   Left edge of the panel; the value labels fill the space up to the area.
     * @param[in]      area        Area of the values; the tick labels go to its left and below it.
     * @param[in]      values      Values at frequencies spaced evenly from 0 Hz to the Nyquist frequency.
     * @param[in]      low         Value at the bottom edge.
     * @param[in]      high        Value at the top edge.
     * @param[in]      yTicks      Values of the horizontal grid lines.
     * @param[in]      unit        Suffix of the value labels.
     * @param[in]      line        Colour of the values.
     * @param[in]      metrics     Text metrics of the backend.
     * @param[in]      font        Font of the tick labels.
     */
    void drawPanel(Canvas& canvas, double frameLeft, const Rect& area, const std::vector<double>& values, double low,
                   double high, const std::vector<double>& yTicks, const std::string& unit, Color line,
                   const TextMetrics& metrics, const Font& font) const;

    /**
     * Draws the impulse response panel: values over time in ms with a zero line.
     *
     * @param[in, out] canvas      Canvas to draw on.
     * @param[in]      frameLeft   Left edge of the panel.
     * @param[in]      area        Area of the values.
     * @param[in]      metrics     Text metrics of the backend.
     * @param[in]      font        Font of the tick labels.
     */
    void drawImpulse(Canvas& canvas, double frameLeft, const Rect& area, const TextMetrics& metrics, const Font& font) const;

    std::vector<double> m_magnitude;
    std::vector<double> m_phase;
    std::vector<double> m_delay;
    std::vector<double> m_impulseTimes;
    std::vector<double> m_impulse;
    std::vector<double> m_cutoffs;
    std::vector<double> m_stopEdges;
    std::vector<double> m_levels;
    bool m_normalized = true;
    std::string m_title;
    double m_nyquist = 0.0;
    double m_floorDb = -100.0;
    Color m_foreground = Color::black();
    Color m_cutoff{220, 0, 0};
    Color m_phaseColor{35, 73, 138};
};

} // namespace mne::viz

#endif // VIZ_FILTER_RESPONSE_PLOT_H
