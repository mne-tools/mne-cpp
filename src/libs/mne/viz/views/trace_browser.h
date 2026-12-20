//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     trace_browser.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Layout, time ruler, scroll bars and channel order of the raw-data browser, without a GUI toolkit.
 *
 * The raw-data browser shows the traces of a TraceView between a column of channel labels, a time ruler, a
 * channel scroll bar, an overview bar of the whole recording and a time scroll bar. TraceBrowserLayout places
 * these parts in a window and tells which part lies under the pointer, TraceScrollBar maps a scroll bar's value
 * to its thumb and back, trace_ruler_ticks() places and labels the ticks of the time ruler and TraceChannelOrder
 * reorders, filters and hides the channels of a TraceSource. TraceBrowserClient draws and drives them.
 */

#ifndef VIZ_TRACE_BROWSER_H
#define VIZ_TRACE_BROWSER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../figures/geometry.h"
#include "../viz_global.h"
#include "trace_source.h"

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

//=============================================================================================================
/**
 * The parts of the raw-data browser.
 *
 * @since 3.0.0
 */
enum class TraceBrowserPart
{
    None,             /**< Outside the browser. */
    Header,           /**< The corner above the labels, naming the ruler's zones. */
    Labels,           /**< The column of channel labels. */
    Ruler,            /**< The time ruler with the stimulus lane. */
    Corner,           /**< The corner above the channel scroll bar. */
    Traces,           /**< The traces. */
    ChannelScrollBar, /**< The vertical scroll bar of the channel rows. */
    Overview,         /**< The overview bar of the whole recording. */
    TimeScrollBar,    /**< The horizontal scroll bar of the time axis. */
    ScrollModeButton  /**< The button that switches the vertical wheel between channels and time. */
};

//=============================================================================================================
/**
 * @brief Sizes of the fixed parts of the browser in logical units.
 *
 * @since 3.0.0
 */
struct TraceBrowserMetrics
{
    double label_width = 120.0;        /**< Width of the label column; TraceBrowserClient sets it to fit the longest channel name, or as dragged. */
    double ruler_time_height = 28.0;   /**< Height of the ruler's time zone (ticks and labels). */
    double ruler_stim_height = 16.0;   /**< Height of the ruler's stimulus lane (event chips). */
    double scrollbar_thickness = 14.0; /**< Thickness of both scroll bars. */
    double overview_height = 48.0;     /**< Height of the overview bar. */
    double mode_button_width = 44.0;   /**< Width of the scroll-mode button next to the time scroll bar. */

    /** @return The height of the whole ruler. */
    double ruler_height() const
    {
        return ruler_time_height + ruler_stim_height;
    }
};

//=============================================================================================================
/**
 * @brief Where the parts of the browser lie in a window.
 *
 * The ruler and the header sit on top, the labels, traces and channel scroll bar in the middle, the overview bar
 * (when visible) and the time scroll bar with the scroll-mode button at the bottom.
 *
 * @since 3.0.0
 */
struct VIZSHARED_EXPORT TraceBrowserLayout
{
    Rect header;             /**< Corner above the labels. */
    Rect labels;             /**< Label column. */
    Rect ruler;              /**< Time ruler. */
    Rect corner;             /**< Corner above the channel scroll bar. */
    Rect traces;             /**< Traces. */
    Rect channel_scrollbar;  /**< Channel scroll bar. */
    Rect overview;           /**< Overview bar; empty when hidden. */
    Rect time_scrollbar;     /**< Time scroll bar. */
    Rect scroll_mode_button; /**< Scroll-mode button. */

    //=========================================================================================================
    /**
     * Lays the browser out in a window.
     *
     * @param[in] width             Width of the window.
     * @param[in] height            Height of the window.
     * @param[in] metrics           Sizes of the fixed parts.
     * @param[in] overview_visible  Whether the overview bar is shown.
     *
     * @return The layout; parts that do not fit are empty.
     *
     * @since 3.0.0
     */
    static TraceBrowserLayout compute(double width, double height, const TraceBrowserMetrics& metrics,
                                      bool overview_visible);

    //=========================================================================================================
    /**
     * @param[in] x     Horizontal position in the window.
     * @param[in] y     Vertical position in the window.
     *
     * @return The part under the point.
     *
     * @since 3.0.0
     */
    TraceBrowserPart hit_test(double x, double y) const;

    //=========================================================================================================
    /**
     * @param[in] part  A part.
     *
     * @return Its rectangle; empty for TraceBrowserPart::None.
     *
     * @since 3.0.0
     */
    Rect rect_of(TraceBrowserPart part) const;
};

//=============================================================================================================
/**
 * @brief The model of a scroll bar: a value in a range, a page and the thumb that shows them in a track.
 *
 * The value runs from minimum to maximum; the page is how much of the content is visible at once and sets the
 * thumb's share of the track, as with QScrollBar.
 *
 * @since 3.0.0
 */
struct VIZSHARED_EXPORT TraceScrollBar
{
    /** What lies under a point of the track. */
    enum class Hit
    {
        None,   /**< Outside the track. */
        Before, /**< The track before the thumb. */
        Thumb,  /**< The thumb. */
        After   /**< The track after the thumb. */
    };

    double minimum = 0.0;  /**< Smallest value. */
    double maximum = 0.0;  /**< Largest value. */
    double page = 1.0;     /**< Visible extent in value units. */
    double value = 0.0;    /**< Current value. */
    bool vertical = false; /**< Whether the track runs top to bottom. */

    /** Shortest thumb in logical units. */
    static constexpr double kMinThumb = 16.0;

    //=========================================================================================================
    /**
     * @param[in] v     A value.
     *
     * @return @p v limited to the range.
     *
     * @since 3.0.0
     */
    double clamp(double v) const;

    //=========================================================================================================
    /**
     * @param[in] track     The track.
     *
     * @return The thumb in the track.
     *
     * @since 3.0.0
     */
    Rect thumb(const Rect& track) const;

    //=========================================================================================================
    /**
     * Maps a thumb position back to a value, e.g. while the thumb is dragged.
     *
     * @param[in] track         The track.
     * @param[in] thumb_start   Left (or top) edge of the thumb.
     *
     * @return The value, limited to the range.
     *
     * @since 3.0.0
     */
    double value_at(const Rect& track, double thumb_start) const;

    //=========================================================================================================
    /**
     * @param[in] track     The track.
     * @param[in] x         Horizontal position.
     * @param[in] y         Vertical position.
     *
     * @return What lies at the point.
     *
     * @since 3.0.0
     */
    Hit hit(const Rect& track, double x, double y) const;
};

//=============================================================================================================
/**
 * How the time ruler labels its ticks.
 *
 * @since 3.0.0
 */
enum class TraceTimeFormat
{
    Seconds, /**< Seconds from the first file sample, e.g. "1.5 s", "250.0 ms", "2:05.0". */
    Clock,   /**< Clock time from the first file sample, "mm:ss.mmm". */
    Samples  /**< The absolute sample. */
};

//=============================================================================================================
/**
 * @brief A tick of the time ruler.
 *
 * @since 3.0.0
 */
struct TraceRulerTick
{
    double x = 0.0;      /**< Position relative to the left edge of the traces. */
    double sample = 0.0; /**< Absolute sample. */
    bool major = false;  /**< Whether it is a major (labelled) tick. */
    std::string label;   /**< Label of a major tick; may be empty before the first file sample. */
};

//=============================================================================================================
/**
 * Chooses the spacing of the major ticks: the shortest of 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 30 and 60 seconds
 * that keeps them at least 80 pixels apart (60 s when none does).
 *
 * @param[in] samples_per_pixel     Horizontal scale.
 * @param[in] sfreq                 Sampling frequency in Hz.
 *
 * @return The spacing in seconds, 0 for a non-positive scale or frequency.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT double trace_ruler_interval(double samples_per_pixel, double sfreq);

//=============================================================================================================
/**
 * Places the ticks of the time ruler: major ticks every trace_ruler_interval() from the first file sample, four
 * minor ticks between them.
 *
 * @param[in] scroll_sample         Sample at the left edge.
 * @param[in] samples_per_pixel     Horizontal scale.
 * @param[in] sfreq                 Sampling frequency in Hz.
 * @param[in] first_file_sample     Sample of time 0.
 * @param[in] width                 Width of the ruler; ticks up to 2 units outside are kept.
 * @param[in] format                How major ticks are labelled.
 *
 * @return The ticks from left to right.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::vector<TraceRulerTick> trace_ruler_ticks(double scroll_sample, double samples_per_pixel, double sfreq,
                                                               int first_file_sample, double width, TraceTimeFormat format);

//=============================================================================================================
/**
 * Formats a time for the ruler.
 *
 * @param[in] seconds   Seconds from the first file sample; negative values show as 0 in seconds format.
 * @param[in] format    Seconds or clock time; TraceTimeFormat::Samples formats seconds.
 *
 * @return The label, e.g. "1.5 s", "2:05.0" or "02:05.000".
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string format_trace_time(double seconds, TraceTimeFormat format = TraceTimeFormat::Seconds);

//=============================================================================================================
/**
 * @brief The channels of a TraceSource in another order, filtered by name and without bad channels if asked.
 *
 * The browser shows the rows of this source: the order (all channels when empty), restricted to the names of the
 * filter (derived channels always stay) and without bad channels when they are hidden. Call refresh() after the
 * underlying channels changed, e.g. a channel was marked bad.
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT TraceChannelOrder : public TraceSource
{
public:
    //=========================================================================================================
    /**
     * Sets the underlying channels.
     *
     * @param[in] source    The channels; they outlive this object or are replaced first. nullptr shows none.
     *
     * @since 3.0.0
     */
    void set_source(const TraceSource* source);

    //=========================================================================================================
    /**
     * @return The underlying channels, or nullptr.
     *
     * @since 3.0.0
     */
    const TraceSource* source() const
    {
        return m_source;
    }

    //=========================================================================================================
    /**
     * Sets the order of the underlying channels.
     *
     * @param[in] order     Underlying channel indices in display order; empty for the source order. Unknown
     *                      indices are skipped, channels not listed are not shown.
     *
     * @since 3.0.0
     */
    void set_order(std::vector<int> order);

    //=========================================================================================================
    /**
     * @return The order, empty for the source order.
     *
     * @since 3.0.0
     */
    const std::vector<int>& order() const
    {
        return m_order;
    }

    //=========================================================================================================
    /**
     * Restricts the rows to channels of the given names.
     *
     * @param[in] names     Channel names; empty shows every channel. Derived channels are always shown.
     *
     * @since 3.0.0
     */
    void set_filter(std::vector<std::string> names);

    //=========================================================================================================
    /**
     * @return The channel names of the filter, empty without a filter.
     *
     * @since 3.0.0
     */
    const std::vector<std::string>& filter() const
    {
        return m_filter;
    }

    //=========================================================================================================
    /**
     * @param[in] hide  Whether bad channels are left out.
     *
     * @since 3.0.0
     */
    void set_hide_bad(bool hide);

    //=========================================================================================================
    /**
     * @return Whether bad channels are left out.
     *
     * @since 3.0.0
     */
    bool hide_bad() const
    {
        return m_hideBad;
    }

    //=========================================================================================================
    /**
     * Recomputes the rows from the source.
     *
     * @return Whether the rows changed.
     *
     * @since 3.0.0
     */
    bool refresh();

    //=========================================================================================================
    /**
     * @return The underlying channel index of every row.
     *
     * @since 3.0.0
     */
    const std::vector<int>& rows() const
    {
        return m_rows;
    }

    //=========================================================================================================
    /**
     * @param[in] row   A row.
     *
     * @return The underlying channel index of the row, -1 for no row.
     *
     * @since 3.0.0
     */
    int actual(int row) const;

    //=========================================================================================================
    /**
     * @param[in] channel   An underlying channel index.
     *
     * @return The row showing it, -1 if it is not shown.
     *
     * @since 3.0.0
     */
    int row_of(int channel) const;

    //=========================================================================================================
    /**
     * Moves the channel of one row to another row, e.g. after a label was dragged; channels that are not shown
     * keep their place in the order.
     *
     * @param[in] from_row  Row of the moved channel.
     * @param[in] to_row    Row it moves to.
     *
     * @return Whether the order changed.
     *
     * @since 3.0.0
     */
    bool move(int from_row, int to_row);

    //=========================================================================================================
    /**
     * Orders the channels by type: MEG grad, MEG mag, EEG, EOG, ECG, EMG, STIM, MISC, then the rest, keeping the
     * source order within a type.
     *
     * @since 3.0.0
     */
    void sort_by_type();

    int channel_count() const override;
    std::optional<Channel> channel(int index) const override;
    float value_at(int index, int sample) const override;
    int first_sample() const override;
    int sample_count() const override;
    TraceVertices vertices(int index, int first, int last, int pixel_width) const override;
    float rms(int index, int first, int last) const override;
    bool is_virtual(int index) const override;

private:
    std::vector<int> compute_rows() const;

    const TraceSource* m_source = nullptr;
    std::vector<int> m_order;
    std::vector<std::string> m_filter;
    bool m_hideBad = false;
    std::vector<int> m_rows;
};

} // namespace mne::viz

#endif // VIZ_TRACE_BROWSER_H
