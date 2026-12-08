//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     butterfly_plot.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    ButterflyPlot overlays the evoked responses of many channels, with stimulus, baseline and time markers.
 */

#ifndef VIZ_BUTTERFLY_PLOT_H
#define VIZ_BUTTERFLY_PLOT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "canvas.h"
#include "../viz_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

/**
 * @brief Evoked responses of many channels drawn on top of each other, as in MNE-Python's butterfly plot.
 *
 * Each channel's traces are scaled so that its range fills half the height above and below the zero line; bad
 * channels are drawn faint. A dashed red line marks the stimulus, a light red band the baseline interval and
 * dashed grey lines every 50 ms, labelled at the bottom.
 *
 * With axes (set_axes()) the traces leave room for a title, a time axis in ms and an amplitude axis in a unit of
 * choice, with grid lines at their ticks; plot_area(), time_at() and value_at() map between the figure and the
 * data, e.g. for a cursor readout. The global field power (set_gfp()) is drawn as a filled band mirrored around
 * the zero line.
 *
 * Geometry follows the single-precision arithmetic of the QPainter code it replaces, so the QPainter backend
 * draws the same pixels as before.
 *
 * @snippet ex_viz_figures/main.cpp scene_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT ButterflyPlot
{
public:
    /** One average of a channel. */
    struct Trace
    {
        std::vector<double> samples; /**< Values, one per sample. */
        Color color;                 /**< Line colour. */
    };

    /** One channel. */
    struct Channel
    {
        std::vector<Trace> traces; /**< Averages, drawn in order. */
        double max_value = 1.0;    /**< Value drawn at the top edge. */
        bool bad = false;          /**< Bad channels are drawn faint. */
    };

    /** Labelled axes and a title around the traces. */
    struct Axes
    {
        std::string title;        /**< Title above the traces, none if empty. */
        std::string unit;         /**< Unit of the amplitude labels, e.g. "fT/cm". */
        double unit_factor = 1.0; /**< Factor from values to @ref unit, e.g. 1e13 from T/m to fT/cm. */
        double max_value = 1.0;   /**< Value at the top edge of the amplitude axis. */
    };

    /**
     * Sets the time axis.
     *
     * @param[in] samples          Samples per trace.
     * @param[in] preStimSamples   Samples before the stimulus.
     * @param[in] sfreq            Sampling frequency in Hz.
     */
    void set_timing(int samples, int preStimSamples, float sfreq);

    /**
     * Sets the baseline interval in seconds relative to the stimulus.
     *
     * @param[in] from   Start in seconds.
     * @param[in] to     End in seconds.
     */
    void set_baseline(float from, float to);

    /**
     * Shows or hides the lines every 50 ms.
     *
     * @param[in] on   Whether the lines are shown.
     */
    void set_time_spacers(bool on);

    /**
     * Sets the background colour.
     *
     * @param[in] color   Background colour.
     */
    void set_background(Color color);

    /**
     * Sets the colour of the frame, the zero line and the time lines and their labels.
     *
     * @param[in] color   Foreground colour, black by default.
     */
    void set_foreground(Color color);

    /**
     * Draws the traces half transparent, to compare a frozen average with live data.
     *
     * @param[in] frozen   Whether the traces are frozen.
     */
    void set_frozen(bool frozen);

    /**
     * Sets the channels, drawn in order.
     *
     * @param[in] channels   Channels in drawing order.
     */
    void set_channels(std::vector<Channel> channels);

    /** @return The channels. */
    const std::vector<Channel>& channels() const
    {
        return m_channels;
    }

    /**
     * Draws labelled axes and a title around the traces, or none.
     *
     * @param[in] axes   The axes; std::nullopt to let the traces fill the plot (the default).
     *
     * @since 3.0.0
     */
    void set_axes(std::optional<Axes> axes);

    /** @return The axes, if they are drawn. */
    const std::optional<Axes>& axes() const
    {
        return m_axes;
    }

    /**
     * Sets the global field power of the averages, drawn as filled bands mirrored around the zero line and scaled
     * like the amplitude axis (the first channel's scale without axes).
     *
     * @param[in] traces   One trace per average, non-negative values one per sample; empty for none.
     *
     * @since 3.0.0
     */
    void set_gfp(std::vector<Trace> traces);

    /** @return The global field power traces. */
    const std::vector<Trace>& gfp() const
    {
        return m_gfp;
    }

    /**
     * @param[in] width    Width of the plot in pixels.
     * @param[in] height   Height of the plot in pixels.
     *
     * @return The rectangle the traces are drawn in: the whole plot without axes, inside the axes with them.
     *
     * @since 3.0.0
     */
    Rect plot_area(double width, double height) const;

    /**
     * @param[in] x        Horizontal position in the plot.
     * @param[in] width    Width of the plot in pixels.
     * @param[in] height   Height of the plot in pixels.
     *
     * @return The time at @p x in seconds relative to the stimulus.
     *
     * @since 3.0.0
     */
    double time_at(double x, double width, double height) const;

    /**
     * @param[in] y        Vertical position in the plot.
     * @param[in] width    Width of the plot in pixels.
     * @param[in] height   Height of the plot in pixels.
     *
     * @return The value at @p y on the amplitude axis (the first channel's scale without axes).
     *
     * @since 3.0.0
     */
    double value_at(double y, double width, double height) const;

    /**
     * Draws the plot into the rectangle (0, 0, width, height) of @p canvas.
     *
     * @param[in] canvas   Canvas.
     * @param[in] font     Font of the time labels.
     */
    void draw(Canvas& canvas, const Font& font) const;

    /**
     * @param[in] width   Width in pixels.
     * @param[in] height   Height in pixels.
     * @param[in] font   Font of the time labels.
     *
     * @return The plot as a figure of @p width x @p height.
     */
    DisplayList render(double width, double height, const Font& font) const;

private:
    void drawArea(Canvas& canvas, const Font& font, int w, int h) const;
    void drawChannel(Canvas& canvas, const Channel& channel, int width, int height) const;
    void drawGFP(Canvas& canvas, int width, int height) const;
    void drawAxes(Canvas& canvas, const Font& font, const Rect& area) const;
    double amplitudeScale() const;

    int m_samples = 0;
    int m_preStimSamples = 0;
    float m_sfreq = 1.0f;
    float m_baselineFrom = 0.0f;
    float m_baselineTo = 0.0f;
    bool m_timeSpacers = true;
    bool m_frozen = false;
    Color m_background = Color::white();
    Color m_foreground = Color::black();
    std::vector<Channel> m_channels;
    std::optional<Axes> m_axes;
    std::vector<Trace> m_gfp;
};

} // namespace mne::viz

#endif // VIZ_BUTTERFLY_PLOT_H
