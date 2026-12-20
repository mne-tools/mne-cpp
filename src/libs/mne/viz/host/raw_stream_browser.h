//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_stream_browser.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    RawStreamBrowser, the real-time raw-data sweep view in a TraceBrowserClient.
 */

#ifndef VIZ_RAW_STREAM_BROWSER_H
#define VIZ_RAW_STREAM_BROWSER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/models/sweep_trace_source.h>
#include "trace_browser_client.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class TextMetrics;

//=============================================================================================================
/**
 * @brief The real-time raw-data view: a SweepTraceSource shown by a TraceBrowserClient in sweep mode.
 *
 * The browser shows the fixed window of the sweep with its time axis locked, the sweep cursor where new samples
 * overwrite the previous sweep, dashed time spacers and the detected trigger flanks as event lines in the colour
 * of their value. A double click on a trace freezes or thaws the display, a click on a channel label marks the
 * channel bad or good. Host the client() in any Surface, e.g. qt::RenderSurfaceView.
 *
 * @code
 * RawStreamBrowser browser;
 * browser.init(info);                         // the channels and sampling frequency
 * surfaceView->setClient(&browser.client());
 * browser.add_data(blocks);                   // for every new block
 * @endcode
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT RawStreamBrowser
{
public:
    /** What the view tells the application; every callback may be empty. */
    struct Callbacks
    {
        std::function<void(int, const SweepTraceSource::TriggerMap&)> triggers_detected; /**< Triggers detected since the last reset and the flanks of the sweep. */
        std::function<void()> channel_marking_changed;                                   /**< A channel was marked bad or good. */
        std::function<void(bool)> frozen_changed;                                        /**< A double click froze or thawed the display. */
        std::function<void(int)> rows_requested;                                         /**< A zoom asks for that many channel rows at once; without it the view sets them itself (set_zoom()). @since 3.0.0 */
        std::function<void(double)> amplitude_zoom_requested;                            /**< A zoom asks to draw the amplitudes that many times as large; without it the view draws them so itself. @since 3.0.0 */
    };

    //=========================================================================================================
    /**
     * Creates the view without channels: a 10 s window, 16 channel rows and a time spacer every second.
     *
     * @since 3.0.0
     */
    RawStreamBrowser();

    RawStreamBrowser(const RawStreamBrowser&) = delete;
    RawStreamBrowser& operator=(const RawStreamBrowser&) = delete;

    //=========================================================================================================
    /**
     * @param[in] callbacks     What the view tells the application.
     *
     * @since 3.0.0
     */
    void set_callbacks(Callbacks callbacks);

    //=========================================================================================================
    /**
     * @return The browser to host in a Surface.
     *
     * @since 3.0.0
     */
    TraceBrowserClient& client()
    {
        return m_client;
    }

    //=========================================================================================================
    /**
     * @return The browser.
     *
     * @since 3.0.0
     */
    const TraceBrowserClient& client() const
    {
        return m_client;
    }

    //=========================================================================================================
    /**
     * @return The data and their processing (projection, compensator, SPHARA, filters); call refresh() after
     *         changing them.
     *
     * @since 3.0.0
     */
    SweepTraceSource& source()
    {
        return m_source;
    }

    //=========================================================================================================
    /**
     * @return The data.
     *
     * @since 3.0.0
     */
    const SweepTraceSource& source() const
    {
        return m_source;
    }

    //=========================================================================================================
    /**
     * Shows the channels of a measurement and clears the sweep.
     *
     * @param[in] info  Measurement info, shared with the host: marking a channel bad edits its bads.
     *
     * @since 3.0.0
     */
    void init(std::shared_ptr<Info> info);

    //=========================================================================================================
    /**
     * Adds streamed blocks to the sweep and redraws.
     *
     * @param[in] blocks    Blocks of channels x samples.
     *
     * @return Whether any block was added.
     *
     * @since 3.0.0
     */
    bool add_data(std::span<const Eigen::MatrixXd> blocks);

    //=========================================================================================================
    /**
     * @return The last added block as displayed.
     *
     * @since 3.0.0
     */
    Eigen::MatrixXd last_block() const
    {
        return m_source.last_block();
    }

    //=========================================================================================================
    /**
     * Redraws the traces, the sweep cursor and the trigger lines, e.g. after a processing change of source().
     *
     * @since 3.0.0
     */
    void refresh();

    //=========================================================================================================
    /**
     * @param[in] seconds   Length of the sweep, at least 1 s.
     *
     * @since 3.0.0
     */
    void set_window_size(int seconds);

    //=========================================================================================================
    /**
     * @return The length of the sweep in seconds.
     *
     * @since 3.0.0
     */
    int window_size() const
    {
        return m_source.window_seconds();
    }

    //=========================================================================================================
    /**
     * Sets how many channel rows are shown at once; fewer shown channels fill the view.
     *
     * @param[in] channels  Number of rows, at least 1.
     *
     * @since 3.0.0
     */
    void set_zoom(double channels);

    //=========================================================================================================
    /**
     * @return The number of channel rows shown at once.
     *
     * @since 3.0.0
     */
    double zoom() const
    {
        return m_zoom;
    }

    //=========================================================================================================
    /**
     * Sets the distance of the dashed time spacers; every second is marked as well.
     *
     * @param[in] milliseconds  Distance; spacers divide every second evenly, so 300 ms gives three per second.
     *                          0 or less, or 1000 and more, marks seconds only.
     *
     * @since 3.0.0
     */
    void set_time_spacer(int milliseconds);

    //=========================================================================================================
    /**
     * @return The distance of the time spacers in milliseconds.
     *
     * @since 3.0.0
     */
    int time_spacer() const
    {
        return m_spacerMs;
    }

    //=========================================================================================================
    /**
     * @param[in] color     Background of the traces.
     *
     * @since 3.0.0
     */
    void set_background_color(Color color);

    //=========================================================================================================
    /**
     * @return The background of the traces.
     *
     * @since 3.0.0
     */
    Color background_color() const
    {
        return m_client.background_color();
    }

    //=========================================================================================================
    /**
     * @param[in] color     Colour of the traces while not frozen.
     *
     * @since 3.0.0
     */
    void set_signal_color(Color color);

    //=========================================================================================================
    /**
     * @return The colour of the traces while not frozen.
     *
     * @since 3.0.0
     */
    Color signal_color() const
    {
        return m_source.signal_color();
    }

    //=========================================================================================================
    /**
     * @param[in] colors    Colours of the traces by channel index while not frozen (see
     *                      SweepTraceSource::set_channel_colors()).
     *
     * @since 3.0.0
     */
    void set_channel_colors(std::vector<Color> colors);

    //=========================================================================================================
    /**
     * @param[in] scale_map     Amplitudes per channel type (see SweepTraceSource::set_scale_map()).
     *
     * @since 3.0.0
     */
    void set_scale_map(std::map<int, float> scale_map);

    //=========================================================================================================
    /**
     * @return The amplitudes per channel type.
     *
     * @since 3.0.0
     */
    const std::map<int, float>& scale_map() const
    {
        return m_source.scale_map();
    }

    //=========================================================================================================
    /**
     * @param[in] hide  Whether bad channels are hidden.
     *
     * @since 3.0.0
     */
    void set_hide_bad_channels(bool hide);

    //=========================================================================================================
    /**
     * @return Whether bad channels are hidden.
     *
     * @since 3.0.0
     */
    bool bad_channels_hidden() const
    {
        return m_client.bad_channels_hidden();
    }

    //=========================================================================================================
    /**
     * Shows only the named channels.
     *
     * @param[in] names     Channel names; empty shows every channel.
     *
     * @since 3.0.0
     */
    void show_channels(std::vector<std::string> names);

    //=========================================================================================================
    /**
     * Marks a channel bad or good and reports channel_marking_changed.
     *
     * @param[in] channel   Channel index.
     * @param[in] bad       Whether the channel is bad.
     *
     * @since 3.0.0
     */
    void set_channel_bad(int channel, bool bad);

    //=========================================================================================================
    /**
     * Sets the trigger detection and the colours of the trigger lines.
     *
     * @param[in] colors        Line colour per trigger value; other values are drawn black.
     * @param[in] active        Whether flanks are detected.
     * @param[in] channel       Name of the stimulus channel.
     * @param[in] threshold     Threshold of a flank.
     *
     * @since 3.0.0
     */
    void set_trigger_info(std::map<double, Color> colors, bool active, const std::string& channel, double threshold);

    //=========================================================================================================
    /**
     * @return The line colour per trigger value.
     *
     * @since 3.0.0
     */
    const std::map<double, Color>& trigger_colors() const
    {
        return m_triggerColors;
    }

    //=========================================================================================================
    /**
     * Restarts counting the detected triggers.
     *
     * @since 3.0.0
     */
    void reset_trigger_counter()
    {
        m_source.reset_trigger_counter();
    }

    //=========================================================================================================
    /**
     * Freezes or thaws the display; data go on streaming into the sweep.
     *
     * @param[in] frozen    Whether to freeze.
     *
     * @since 3.0.0
     */
    void set_frozen(bool frozen);

    //=========================================================================================================
    /**
     * @return Whether the display is frozen.
     *
     * @since 3.0.0
     */
    bool frozen() const
    {
        return m_source.frozen();
    }

    //=========================================================================================================
    /**
     * Draws the traces as an image would show them: background, second bands, time spacers, traces, trigger lines
     * and sweep cursor, e.g. for a screenshot.
     *
     * @param[in] width     Width of the figure.
     * @param[in] height    Height of the figure.
     * @param[in] metrics   Measures text.
     *
     * @return The figure.
     *
     * @since 3.0.0
     */
    DisplayList figure(int width, int height, const TextMetrics& metrics);

private:
    void apply_window();
    void apply_rows();
    void update_markers();

    SweepTraceSource m_source;
    TraceBrowserClient m_client;
    Callbacks m_callbacks;
    std::map<double, Color> m_triggerColors;
    double m_zoom = 16.0;
    int m_spacerMs = 1000;
};

} // namespace mne::viz

#endif // VIZ_RAW_STREAM_BROWSER_H
