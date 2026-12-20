//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     trace_browser_client.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    TraceBrowserClient, the complete raw-data browser in one surface of any backend.
 *
 * The browser shows the traces of a TraceViewClient with the column of channel labels, the time ruler with its
 * stimulus lane, the overview bar of the whole recording and the scroll bars around them, all drawn into the same
 * GPUFrame: the traces with a viewport on their rectangle, every other part as a figure texture on its own
 * rectangle. Pointer and wheel events are routed to the part under the pointer; a press keeps its part until the
 * buttons are released.
 */

#ifndef VIZ_TRACE_BROWSER_CLIENT_H
#define VIZ_TRACE_BROWSER_CLIENT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../views/trace_browser.h"
#include "../viz_global.h"
#include <mne/viz/workbench/tool_registry.h>
#include "render_surface.h"
#include "trace_tools.h"
#include "trace_view_client.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief The whole recording reduced to bins, for the overview bar of a TraceBrowserClient whose TraceSource holds
 * only the samples around the view: the application computes it once per file and processing (e.g. filter) and hands
 * it to TraceBrowserClient::set_overview().
 *
 * Bin b covers the samples [bin_start(b), bin_start(b + 1)), bin_start(b) = first_sample + b * sample_count / bins
 * (integer division), numbered as the TraceSource numbers its samples; the values are in the units of
 * TraceSource::value_at(), the channels its indices.
 *
 * @since 3.0.0
 */
struct TraceOverview
{
    int first_sample = 0;       /**< First sample of the first bin. */
    int sample_count = 0;       /**< Samples covered, at least bins. */
    int channels = 0;           /**< Channels, as the TraceSource indexes them. */
    int bins = 0;               /**< Number of bins. */
    std::vector<float> minimum; /**< The smallest value of each channel in each bin: minimum[channel * bins + bin]. */
    std::vector<float> maximum; /**< The largest value of each channel in each bin: maximum[channel * bins + bin]. */

    /** @param[in] bin A bin, 0..bins. @return Its first sample; bin_start(bins) is one past the last. @since 3.0.0 */
    [[nodiscard]] int bin_start(int bin) const
    {
        return first_sample + static_cast<int>(static_cast<std::int64_t>(bin) * sample_count / bins);
    }

    /** @return Whether the sizes agree: bins in 1..sample_count, channels x bins values of each. @since 3.0.0 */
    [[nodiscard]] bool valid() const
    {
        const auto values = static_cast<std::size_t>(channels) * static_cast<std::size_t>(bins);
        return channels > 0 && bins > 0 && sample_count >= bins && minimum.size() == values && maximum.size() == values;
    }
};

//=============================================================================================================
/**
 * @brief What the overview bar draws: per channel type a lane, per pixel column its level.
 *
 * @since 3.0.0
 */
struct TraceOverviewEnvelope
{
    std::vector<std::string> types;         /**< The channel types, in the order the source first lists them. */
    std::vector<Color> colors;              /**< The colour of each type: that of its first channel. */
    std::vector<std::vector<float>> levels; /**< Per type and column: its level (trace_overview_envelope()). */
    bool binned = false;                    /**< Whether the levels come from a TraceOverview (peak-to-peak) rather than from samples of the source. */
};

//=============================================================================================================
/**
 * Computes the envelope of the overview bar. Column c of @p columns covers the samples [first + c * s, first +
 * (c + 1) * s) with s = (last - first) / columns, both ends truncated to whole samples.
 *
 * With a valid @p overview of the source's channels, the level of a type in a column is the largest peak-to-peak
 * amplitude (largest minus smallest value, so free of a channel's offset) of the type's channels over the column's
 * samples relative to twice their TraceSource::Channel::amplitude_max: the part of its row the busiest channel fills.
 * The values are those of the overview's bins that hold the column's samples, so a column takes in at most the rest
 * of the bins at its edges and misses no sample. Without one, four samples per column of the source (as far as it
 * holds them) tell no peak-to-peak amplitude: the level is their largest absolute value relative to amplitude_max.
 *
 * @param[in] source    The channels, their types, colours and scales (and the samples without an overview).
 * @param[in] overview  The whole recording in bins; nullptr for none.
 * @param[in] first     First sample of the bar.
 * @param[in] last      One past its last sample.
 * @param[in] columns   Number of columns.
 *
 * @return The lanes with their levels; no lanes without channels, columns or samples.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT TraceOverviewEnvelope trace_overview_envelope(const TraceSource& source, const TraceOverview* overview, int first, int last, int columns);

//=============================================================================================================
/**
 * @brief The raw-data browser: traces, channel labels, time ruler, overview bar and scroll bars, hosted through a
 * Surface.
 *
 * The data come from any TraceSource, e.g. a TraceBuffer; the browser shows its channels through a
 * TraceChannelOrder, so the view, markers and callbacks count rows (logical channels) while the callbacks about
 * channels report underlying source indices. The host tells the browser about changed data with data_changed().
 *
 * @snippet ex_viz_sdl/main.cpp trace_browser_client_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT TraceBrowserClient : public RenderSurfaceClient, public ToolTarget
{
public:
    /** A display setting the keyboard or the scroll-mode button toggles. */
    enum class Toggle
    {
        Crosshair,           /**< The crosshair (key X). */
        Butterfly,           /**< Butterfly mode (key B). */
        Scalebars,           /**< The scalebars (key S). */
        Events,              /**< The event lines (key E). */
        Annotations,         /**< The annotation spans (Shift+A). */
        EpochMarkers,        /**< The epoch markers (key G). */
        Clipping,            /**< Red clipped segments (key C). */
        ZScore,              /**< Z-scored traces (key Z). */
        OverviewBar,         /**< The overview bar (key O). */
        WheelScrollsChannels /**< Whether the vertical wheel scrolls channels rather than time (the mode button). */
    };

    /** The colours of the browser's chrome around the traces (labels, rulers, bars); the defaults are its light look. */
    struct Colors
    {
        Color ruler_time{245, 245, 247};          /**< Time row of the ruler and the header. */
        Color ruler_stim{238, 238, 246};          /**< Stim row of the ruler and the header. */
        Color label_background{242, 242, 242};    /**< Channel labels. */
        Color overview_background{38, 38, 42};    /**< Overview bar. */
        Color track{236, 236, 240};               /**< Scrollbar tracks. */
        Color thumb{172, 172, 182};               /**< Scrollbar thumbs. */
        Color thumb_pressed{140, 140, 152};       /**< A dragged thumb. */
        Color rule{190, 190, 205};                /**< Rule between the ruler rows. */
        Color edge{185, 185, 195};                /**< Outer edges of the ruler, the header and the corner. */
        Color divider{200, 200, 200};             /**< Lines between labels. */
        Color track_edge{205, 205, 212};          /**< Edges of the tracks and the mode button. */
        Color text{25, 25, 25};                   /**< Channel names. */
        Color header_text{60, 60, 70};            /**< "Time" in the header. */
        Color stim_text{90, 90, 110};             /**< "Stim" in the header. */
        Color muted_text{110, 110, 120};          /**< Channel types and counts. */
        Color subtle_text{130, 130, 145};         /**< Time format in the header. */
        Color tick_major{100, 100, 115};          /**< Major ticks of the ruler. */
        Color tick_minor{165, 165, 175};          /**< Minor ticks of the ruler. */
        Color tick_label{65, 65, 80};             /**< Labels of the ruler. */
        Color level_track{215, 215, 215};         /**< Track of a label's level bar. */
        Color selection{200, 215, 245, 160};      /**< Selected labels. */
        Color button{226, 226, 232};              /**< The scroll-mode button. */
        Color button_active{218, 228, 245};       /**< The scroll-mode button scrolling channels. */
        Color button_pressed{205, 205, 215};      /**< The pressed scroll-mode button. */
        Color button_edge{190, 190, 200};         /**< Left edge of the scroll-mode button. */
        Color button_text{50, 50, 65};            /**< Text of the scroll-mode button. */
        Color overview_text{200, 200, 200, 180};  /**< Captions in the overview bar. */
        Color overview_empty_text{120, 120, 130}; /**< "No data" in the overview bar. */
    };

    /** A persistent marker on the time ruler. */
    struct ReferenceMark
    {
        int sample = 0;    /**< Absolute sample. */
        Color color;       /**< Line and chip colour. */
        std::string label; /**< Chip text, e.g. "M1"; empty shows the sample. */
    };

    /** A right click on the time ruler: the host shows a menu to add, remove or clear reference marks. */
    struct RulerMenu
    {
        double x = 0.0;          /**< Position of the click in the surface. */
        double y = 0.0;          /**< Position of the click in the surface. */
        int sample = 0;          /**< Absolute sample under the click. */
        int nearest_marker = -1; /**< Index of the reference mark within 8 units of the click, or -1. */
        int marker_count = 0;    /**< Number of reference marks. */
    };

    /** What the browser tells the application; every callback may be empty. */
    struct Callbacks
    {
        std::function<void(int)> sample_clicked;                                                    /**< A click on the traces at an absolute sample. */
        std::function<void(int)> scroll_changed;                                                    /**< The sample at the left edge changed; during a scroll (scrolling()) at every step. */
        std::function<void(int)> scroll_settled;                                                    /**< A scroll came to rest: at once, or at the end of a drag or glide (scrolling()); the sample at the left edge. @since 3.0.0 */
        std::function<void(double)> zoom_changed;                                                   /**< The samples per pixel changed. */
        std::function<void(int)> channel_offset_changed;                                            /**< The first visible row changed. */
        std::function<void(int, int)> range_selected;                                               /**< A new annotation range, first and last sample. */
        std::function<void(int, bool, int)> annotation_boundary_moved;                              /**< Annotation index, start boundary, new sample. */
        std::function<void(const TraceView::CursorData&)> cursor_data_changed;                      /**< The crosshair moved. */
        std::function<void(int, bool)> channel_bad_toggled;                                         /**< A label click or a double click on a trace asks to mark a source channel bad or good. */
        std::function<void(const std::vector<int>&)> channel_order_changed;                         /**< A label was dragged to another row; the new order of source channels. */
        std::function<void(const RulerMenu&)> ruler_menu_requested;                                 /**< A right click on the time ruler. */
        std::function<void(Toggle, bool)> toggled;                                                  /**< A key or the mode button toggled a setting. */
        std::function<void(double)> scroll_speed_changed;                                           /**< The keys [ and ] changed the scroll speed factor. */
        std::function<void()> detrend_cycle_requested;                                              /**< Key D: the host cycles the detrending of its source. */
        std::function<void(int)> trace_double_clicked;                                              /**< A double click on the trace of a row, e.g. to freeze a real-time view; if set, it replaces channel_bad_toggled for such clicks. */
        std::function<void(int first, int count)> view_requested;                                   /**< The Zoom tool asks to show the samples [first, first + count); without it the browser shows them itself. @since 3.0.0 */
        std::function<void(double factor)> amplitude_zoom_requested;                                /**< A zoom asks to show the amplitudes @p factor times as large, e.g. by smaller scales of the host; without it the browser draws them larger itself (TraceView::set_amplitude_gain()). @since 3.0.0 */
        std::function<void(int rows)> rows_requested;                                               /**< A zoom asks to show @p rows channels at once; without it the browser shows them itself. @since 3.0.0 */
        std::function<void(const std::string& tool, int first, int last, int row)> tool_span_drawn; /**< A span drawn with the Annotate or Mark bad tool: first and last absolute sample, the row it was drawn on. @since 3.0.0 */
        std::function<void(const std::string& tool, int sample, int row)> tool_clicked;             /**< A click with the Event tool (add an event) or the Probe tool (the topography at that time), and the row; -1 between rows. @since 3.0.0 */
        std::function<void(int index, int sample)> event_moved;                                     /**< The Event tool moved the event @p index of set_events() to @p sample. @since 3.0.0 */
        std::function<void(const std::string& tool, int index)> tool_deleted;                       /**< Delete with the Annotate tool (the selected annotation of set_annotations()) or the Event tool (the selected event). @since 3.0.0 */
        std::function<void(const std::string& tool)> tool_changed;                                  /**< What the active tool shows changed: its span, cursors or selection. @since 3.0.0 */
    };

    //=========================================================================================================
    /**
     * Creates the browser without data, with a 10 s window and the default style.
     *
     * @since 3.0.0
     */
    TraceBrowserClient();

    TraceBrowserClient(const TraceBrowserClient&) = delete;
    TraceBrowserClient& operator=(const TraceBrowserClient&) = delete;

    //=========================================================================================================
    /**
     * Destroys the browser.
     *
     * @since 3.0.0
     */
    ~TraceBrowserClient() override;

    //=========================================================================================================
    /**
     * @param[in] callbacks     What the browser tells the application.
     *
     * @since 3.0.0
     */
    void set_callbacks(Callbacks callbacks);

    // ── Data ──────────────────────────────────────────────────────────

    //=========================================================================================================
    /**
     * Sets the channels and samples to show.
     *
     * @param[in] source    The data; it outlives the browser or is replaced first. nullptr shows none.
     *
     * @since 3.0.0
     */
    void set_source(const TraceSource* source);

    //=========================================================================================================
    /**
     * @return The data, or nullptr.
     *
     * @since 3.0.0
     */
    const TraceSource* source() const
    {
        return m_order.source();
    }

    //=========================================================================================================
    /**
     * Tells the browser that the samples or channels of the source changed, e.g. new data streamed in or a
     * channel was marked bad.
     *
     * @since 3.0.0
     */
    void data_changed();

    //=========================================================================================================
    /**
     * @return The rows shown: the source's channels in display order.
     *
     * @since 3.0.0
     */
    const TraceChannelOrder& channels() const
    {
        return m_order;
    }

    // ── Parts ─────────────────────────────────────────────────────────

    //=========================================================================================================
    /**
     * @return The trace area: view, markers, style, frame builder and animator.
     *
     * @since 3.0.0
     */
    TraceViewClient& traces()
    {
        return m_trace;
    }

    //=========================================================================================================
    /**
     * @return The trace view: viewport, channel window, overlays and input handling.
     *
     * @since 3.0.0
     */
    TraceView& view()
    {
        return m_trace.view();
    }

    //=========================================================================================================
    /**
     * @return The trace view.
     *
     * @since 3.0.0
     */
    const TraceView& view() const
    {
        return m_trace.view();
    }

    //=========================================================================================================
    /**
     * @return Events and epoch markers; use the setters of the browser, which also redraw the ruler and overview.
     *
     * @since 3.0.0
     */
    const TraceMarkers& markers() const
    {
        return m_trace.markers();
    }

    //=========================================================================================================
    /**
     * @param[in] metrics   Sizes of the label column, ruler, scroll bars and overview bar.
     *
     * @since 3.0.0
     */
    void set_metrics(const TraceBrowserMetrics& metrics);

    //=========================================================================================================
    /**
     * @return The sizes of the fixed parts.
     *
     * @since 3.0.0
     */
    const TraceBrowserMetrics& metrics() const
    {
        return m_metrics;
    }

    //=========================================================================================================
    /**
     * @return Where the parts lie in the surface.
     *
     * @since 3.0.0
     */
    const TraceBrowserLayout& layout() const
    {
        return m_layout;
    }

    //=========================================================================================================
    /**
     * @return The rectangle of the traces in the surface.
     *
     * @since 3.0.0
     */
    Rect trace_rect() const
    {
        return m_layout.traces;
    }

    // ── Time axis ─────────────────────────────────────────────────────

    //=========================================================================================================
    /**
     * Sets the sampling frequency of the time axis.
     *
     * @param[in] sfreq     Frequency in Hz.
     *
     * @since 3.0.0
     */
    void set_sfreq(double sfreq);

    //=========================================================================================================
    /**
     * Sets how many seconds the traces span; with zoom() it sets the samples per pixel whenever the traces resize.
     *
     * @param[in] seconds   Window length; 0 or less leaves the samples per pixel to the view.
     *
     * @since 3.0.0
     */
    void set_window_seconds(double seconds);

    //=========================================================================================================
    /**
     * @return The window length in seconds.
     *
     * @since 3.0.0
     */
    double window_seconds() const
    {
        return m_windowSeconds;
    }

    //=========================================================================================================
    /**
     * @param[in] factor    Zoom of the window, above 1 shows fewer seconds; at least 0.001.
     *
     * @since 3.0.0
     */
    void set_zoom(double factor);

    //=========================================================================================================
    /**
     * @return The zoom of the window.
     *
     * @since 3.0.0
     */
    double zoom() const
    {
        return m_zoom;
    }

    //=========================================================================================================
    /**
     * Scrolls so that a sample is at the left edge.
     *
     * @param[in] sample    Absolute sample.
     * @param[in] animate   Whether to animate the scroll (200 ms).
     *
     * @since 3.0.0
     */
    void scroll_to_sample(int sample, bool animate = true);

    //=========================================================================================================
    /**
     * Sets the samples of the whole file, the range of the time scroll bar and overview bar.
     *
     * @param[in] first     First sample of the file, time 0 of the ruler.
     * @param[in] last      Last sample of the file.
     *
     * @since 3.0.0
     */
    void set_file_bounds(int first, int last);

    //=========================================================================================================
    /**
     * Gives the overview bar the whole recording, for a source that holds only the samples around the view: the bar
     * draws its envelope (trace_overview_envelope()) instead of sampling the source, each type's lane scaled to its
     * largest column, so the quiet and the busy parts of the recording (e.g. blinks, movements) stand apart. Where the
     * view shows samples the source does not hold (yet), each row shows the band between the smallest and largest
     * value of its channel in the overview's bins, centred on the row and lighter than a trace, until they arrive.
     *
     * @param[in] overview  The recording in bins, of the source's channels; nullptr to sample the source.
     *
     * @since 3.0.0
     */
    void set_overview(std::shared_ptr<const TraceOverview> overview);

    /** @return The overview given with set_overview(); nullptr for none. @since 3.0.0 */
    [[nodiscard]] const std::shared_ptr<const TraceOverview>& overview() const noexcept
    {
        return m_overview;
    }

    //=========================================================================================================
    /**
     * @return The first visible sample.
     *
     * @since 3.0.0
     */
    int first_visible_sample() const;

    //=========================================================================================================
    /**
     * @return The number of visible samples.
     *
     * @since 3.0.0
     */
    int visible_sample_count() const;

    //=========================================================================================================
    /**
     * @return Whether the view is being scrolled: a drag through the overview bar, of the time scroll bar's thumb or
     *         of the traces holds the pointer, or a scroll or zoom glides. Callbacks::scroll_changed then reports
     *         every step and Callbacks::scroll_settled the end, so an application can follow the steps cheaply and
     *         act on the end once.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool scrolling() const;

    //=========================================================================================================
    /**
     * @param[in] sample    Absolute sample.
     *
     * @return Its x in the surface, limited to the traces.
     *
     * @since 3.0.0
     */
    int sample_to_x(int sample) const;

    //=========================================================================================================
    /**
     * @param[in] x     Position in the surface; limited to the traces.
     *
     * @return The absolute sample at @p x.
     *
     * @since 3.0.0
     */
    int x_to_sample(int x) const;

    //=========================================================================================================
    /**
     * @param[in] factor    Wheel scroll multiplier.
     *
     * @since 3.0.0
     */
    void set_scroll_speed_factor(double factor);

    //=========================================================================================================
    /**
     * @return The wheel scroll multiplier.
     *
     * @since 3.0.0
     */
    double scroll_speed_factor() const
    {
        return view().scroll_speed_factor();
    }

    //=========================================================================================================
    /**
     * @param[in] format    How the ruler labels time; Clock also switches the crosshair label to clock time.
     *
     * @since 3.0.0
     */
    void set_time_format(TraceTimeFormat format);

    //=========================================================================================================
    /**
     * @return How the ruler labels time.
     *
     * @since 3.0.0
     */
    TraceTimeFormat time_format() const
    {
        return m_timeFormat;
    }

    //=========================================================================================================
    /**
     * Switches between seconds and clock time.
     *
     * @since 3.0.0
     */
    void toggle_time_format();

    // ── Channels ──────────────────────────────────────────────────────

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
        return m_order.hide_bad();
    }

    //=========================================================================================================
    /**
     * @param[in] names     Names of the channels to show; empty shows all. Derived channels are always shown.
     *
     * @since 3.0.0
     */
    void set_channel_filter(std::vector<std::string> names);

    //=========================================================================================================
    /**
     * @param[in] order     Source channel indices in display order; empty for the source order.
     *
     * @since 3.0.0
     */
    void set_channel_order(std::vector<int> order);

    //=========================================================================================================
    /**
     * @return The display order, empty for the source order.
     *
     * @since 3.0.0
     */
    const std::vector<int>& channel_order() const
    {
        return m_order.order();
    }

    //=========================================================================================================
    /**
     * Orders the channels by type (see TraceChannelOrder::sort_by_type()).
     *
     * @since 3.0.0
     */
    void sort_channels_by_type();

    //=========================================================================================================
    /**
     * Shows the channels in the source order again.
     *
     * @since 3.0.0
     */
    void reset_channel_order();

    //=========================================================================================================
    /**
     * @param[in] enabled   Whether all channels of a type are overlaid in one lane, labelled by type.
     *
     * @since 3.0.0
     */
    void set_butterfly_mode(bool enabled);

    //=========================================================================================================
    /**
     * @return Whether butterfly mode is on.
     *
     * @since 3.0.0
     */
    bool butterfly_mode() const
    {
        return view().butterfly_mode();
    }

    // ── Markers ───────────────────────────────────────────────────────

    //=========================================================================================================
    /**
     * @param[in] events    Events drawn on the traces, the ruler's stimulus lane and the overview bar.
     *
     * @since 3.0.0
     */
    void set_events(std::vector<TraceMarkers::Event> events);

    //=========================================================================================================
    /**
     * @param[in] samples   Epoch trigger samples.
     *
     * @since 3.0.0
     */
    void set_epoch_markers(std::vector<int> samples);

    //=========================================================================================================
    /**
     * @param[in] annotations   Annotation spans drawn on the traces and the overview bar.
     *
     * @since 3.0.0
     */
    void set_annotations(std::vector<TraceView::Annotation> annotations);

    //=========================================================================================================
    /**
     * @param[in] enabled   Whether the right button selects annotation ranges and boundaries can be dragged.
     *
     * @since 3.0.0
     */
    void set_annotation_selection_enabled(bool enabled);

    //=========================================================================================================
    /**
     * @param[in] visible   Whether the event lines are drawn.
     *
     * @since 3.0.0
     */
    void set_events_visible(bool visible);

    //=========================================================================================================
    /**
     * @return Whether the event lines are drawn.
     *
     * @since 3.0.0
     */
    bool events_visible() const
    {
        return m_trace.markers().events_visible();
    }

    //=========================================================================================================
    /**
     * @param[in] visible   Whether the annotation spans are drawn.
     *
     * @since 3.0.0
     */
    void set_annotations_visible(bool visible);

    //=========================================================================================================
    /**
     * @return Whether the annotation spans are drawn.
     *
     * @since 3.0.0
     */
    bool annotations_visible() const
    {
        return m_trace.markers().annotations_visible();
    }

    //=========================================================================================================
    /**
     * @param[in] visible   Whether the epoch markers are drawn.
     *
     * @since 3.0.0
     */
    void set_epoch_markers_visible(bool visible);

    //=========================================================================================================
    /**
     * @return Whether the epoch markers are drawn.
     *
     * @since 3.0.0
     */
    bool epoch_markers_visible() const
    {
        return m_trace.markers().epoch_markers_visible();
    }

    //=========================================================================================================
    /**
     * @param[in] marks     Reference marks drawn on the time ruler.
     *
     * @since 3.0.0
     */
    void set_reference_markers(std::vector<ReferenceMark> marks);

    //=========================================================================================================
    /**
     * @return The reference marks.
     *
     * @since 3.0.0
     */
    const std::vector<ReferenceMark>& reference_markers() const
    {
        return m_referenceMarks;
    }

    //=========================================================================================================
    /**
     * @param[in] sample        Absolute sample.
     * @param[in] tolerance     Largest distance in logical units.
     *
     * @return The index of the reference mark nearest to @p sample within the tolerance, or -1.
     *
     * @since 3.0.0
     */
    int nearest_reference_marker(int sample, double tolerance = 8.0) const;

    //=========================================================================================================
    /**
     * Draws dashed time spacers on the traces, e.g. every 100 ms.
     *
     * @param[in] spacing   Samples between two spacers, counted from the first file sample; 0 or less draws none.
     *
     * @since 3.0.0
     */
    void set_time_spacing(double spacing);

    //=========================================================================================================
    /**
     * @return The samples between two time spacers, 0 for none.
     *
     * @since 3.0.0
     */
    double time_spacing() const
    {
        return m_trace.markers().time_spacing();
    }

    //=========================================================================================================
    /**
     * Draws the sweep cursor of a real-time view, where new samples overwrite the previous sweep.
     *
     * @param[in] sample    Absolute sample of the cursor; negative hides it.
     *
     * @since 3.0.0
     */
    void set_sweep_cursor(int sample);

    //=========================================================================================================
    /**
     * Tells the browser that only the samples @p first to @p last of the source changed, e.g. the columns a
     * real-time sweep wrote. The next frame reports as its damage only the columns of these samples, of the sweep
     * cursor and of changed events in the traces, the ruler when events changed, and the chrome whose drawing
     * changed (e.g. the level bars of the labels), so a host that keeps the previous frame redraws just that strip.
     * Any other change since the last frame (scrolling, size, colours, rows, the overview) makes the frame report no
     * damage: everything is drawn.
     *
     * @param[in] first     First changed sample.
     * @param[in] last      Last changed sample.
     *
     * @since 3.0.0
     */
    void samples_changed(int first, int last);

    //=========================================================================================================
    /**
     * @return The sample of the sweep cursor, -1 if hidden.
     *
     * @since 3.0.0
     */
    int sweep_cursor() const
    {
        return m_trace.markers().sweep_cursor();
    }

    // ── Display ───────────────────────────────────────────────────────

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
        return m_trace.style().background;
    }

    //=========================================================================================================
    /**
     * Sets the colours of the chrome around the traces, e.g. those of an application's theme.
     *
     * @param[in] colors    The colours of labels, rulers and bars.
     *
     * @since 3.0.0
     */
    void set_colors(const Colors& colors);

    //=========================================================================================================
    /**
     * @return The colours of the chrome around the traces.
     *
     * @since 3.0.0
     */
    const Colors& colors() const
    {
        return m_colors;
    }

    //=========================================================================================================
    /**
     * @param[in] visible   Whether clipped segments of good channels are red.
     *
     * @since 3.0.0
     */
    void set_clipping_visible(bool visible);

    //=========================================================================================================
    /**
     * @return Whether clipped segments are red.
     *
     * @since 3.0.0
     */
    bool clipping_visible() const
    {
        return m_trace.style().show_clipping;
    }

    //=========================================================================================================
    /**
     * @param[in] enabled   Whether the traces show z-scores.
     *
     * @since 3.0.0
     */
    void set_z_score_mode(bool enabled);

    //=========================================================================================================
    /**
     * @return Whether the traces show z-scores.
     *
     * @since 3.0.0
     */
    bool z_score_mode() const
    {
        return m_trace.style().z_score;
    }

    //=========================================================================================================
    /**
     * @param[in] enabled   Whether the crosshair follows the pointer.
     *
     * @since 3.0.0
     */
    void set_crosshair_enabled(bool enabled);

    //=========================================================================================================
    /**
     * @return Whether the crosshair is enabled.
     *
     * @since 3.0.0
     */
    bool crosshair_enabled() const
    {
        return view().crosshair_enabled();
    }

    //=========================================================================================================
    /**
     * @param[in] visible   Whether the scalebars are drawn.
     *
     * @since 3.0.0
     */
    void set_scalebars_visible(bool visible);

    //=========================================================================================================
    /**
     * @return Whether the scalebars are drawn.
     *
     * @since 3.0.0
     */
    bool scalebars_visible() const
    {
        return view().scalebars_visible();
    }

    //=========================================================================================================
    /**
     * @param[in] visible   Whether the overview bar is shown.
     *
     * @since 3.0.0
     */
    void set_overview_visible(bool visible);

    //=========================================================================================================
    /**
     * @return Whether the overview bar is shown.
     *
     * @since 3.0.0
     */
    bool overview_visible() const
    {
        return m_overviewVisible;
    }

    //=========================================================================================================
    /**
     * Locks the time axis, e.g. for the fixed window of a real-time sweep: the keys, wheel, drags, scroll bar and
     * overview bar no longer scroll or zoom in time, and the vertical wheel always scrolls channels.
     * set_window_seconds(), set_zoom() and scroll_to_sample() still apply.
     *
     * @param[in] locked    Whether time is locked.
     *
     * @since 3.0.0
     */
    void set_time_locked(bool locked);

    //=========================================================================================================
    /**
     * @return Whether the time axis is locked.
     *
     * @since 3.0.0
     */
    bool time_locked() const
    {
        return m_timeLocked;
    }

    //=========================================================================================================
    /**
     * @param[in] channels  Whether the vertical wheel scrolls channel rows (true) or time.
     *
     * @since 3.0.0
     */
    void set_wheel_scrolls_channels(bool channels);

    //=========================================================================================================
    /**
     * Describes what the label column shows at a point, as the tooltip of a channel.
     *
     * @param[in] x     Horizontal position in the surface.
     * @param[in] y     Vertical position in the surface.
     *
     * @return Name, type, scale, level, bad and derived state of the channel under the point, or empty.
     *
     * @since 3.0.0
     */
    std::string tooltip(double x, double y) const override;

    //=========================================================================================================
    /**
     * @param[in] y     Vertical position in the surface.
     *
     * @return The row of the label at @p y, or -1 outside the rows (and in butterfly mode).
     *
     * @since 3.0.0
     */
    int label_row_at(double y) const;

    // ── Tools ─────────────────────────────────────────────────────────

    //=========================================================================================================
    /**
     * @param[in] tool  A tool of trace_tool_descriptions().
     *
     * @return Empty if it works now, else why not: without data none works; the Measure tool and a drawn span need
     *         the channels in rows, not in butterfly mode; editing tools need the host's callbacks.
     *
     * @since 3.0.0
     */
    std::string tool_unavailable(const std::string& tool) const override;

    //=========================================================================================================
    /**
     * Takes the active tool: the left button and the keys Escape, Delete and Backspace work as it says; the right and
     * the middle button, Alt + left and the wheel keep working as with Navigate.
     *
     * @param[in] tool      The tool; one that is not a trace tool works as Navigate.
     * @param[in] options   Its options (add_trace_tool_options()); nullptr for the defaults.
     *
     * @since 3.0.0
     */
    void set_tool(const std::string& tool, SettingsForm* options) override;

    /** @return The active tool. @since 3.0.0 */
    [[nodiscard]] const std::string& tool() const
    {
        return m_tool;
    }

    //=========================================================================================================
    /**
     * @return What the active tool reads now: the window (Navigate, Zoom), the span (Select span), the cursors with
     *         Δt, 1/Δt, ΔA, peak-to-peak and RMS (Measure), the value under the pointer (Probe, Annotate, Event).
     *
     * @since 3.0.0
     */
    std::vector<ToolReadout> tool_readout() const override;

    //=========================================================================================================
    /**
     * Does what a person does with a tool, in seconds from the first file sample: "zoom" {t0, t1}, {rows, amplitude}, {in}, {out}, {fit} or {back}, "span"
     * {t0, t1, action} or {clear}, "measure" {t0, t1, channel}, "probe" {t, channel}, "annotate" {t0, t1}, "bad" {channel} or
     * {t0, t1}, "event" {t}, {index, t} or {index, remove}.
     *
     * @param[in] tool      The tool.
     * @param[in] params    What to do.
     *
     * @return What it did or read, else why not.
     *
     * @since 3.0.0
     */
    std::expected<JSONValue, std::string> apply_tool(const std::string& tool, const JSONObject& params) override;

    /** @return The span of the Select span tool: first and last absolute sample; none without one. @since 3.0.0 */
    [[nodiscard]] std::optional<std::pair<int, int>> tool_span() const
    {
        return m_span;
    }

    /** Clears the span of the Select span tool. @since 3.0.0 */
    void clear_tool_span();

    /** @return What the Measure tool reads between its cursors; none without them. @since 3.0.0 */
    [[nodiscard]] std::optional<TraceMeasurement> measurement() const;

    /** Returns to the view before the last zoom: its time, channels and amplitude. @return Whether there was one. @since 3.0.0 */
    bool zoom_back();

    //=========================================================================================================
    /**
     * Zooms the time axis about the middle of the window (or a sample), as Ctrl+= and Ctrl+− do: @p factor 0.5 shows
     * half the time, 2 twice the time; Back returns.
     *
     * @param[in] factor    Factor of the time shown.
     * @param[in] center    Absolute sample that stays in place; none for the middle of the window.
     *
     * @since 3.0.0
     */
    void zoom_time(double factor, std::optional<int> center = std::nullopt);

    //=========================================================================================================
    /**
     * Shows fewer (@p steps below 0, larger rows) or more channels at once, one step of 1, 2, 3, 4, 5, 6, 8, 10, 12,
     * 15, 20, 25, 30, 40, 50, 60, 80, 100 ... per step; Back returns.
     *
     * @param[in] steps     Steps on that scale.
     *
     * @since 3.0.0
     */
    void zoom_rows(int steps);

    //=========================================================================================================
    /**
     * Draws the amplitudes larger (@p steps above 0) or smaller, twice or half per step; Back returns.
     *
     * @param[in] steps     Doublings.
     *
     * @since 3.0.0
     */
    void zoom_amplitude(int steps);

    //=========================================================================================================
    /**
     * The view as it first was, as Ctrl+0 does: the time of set_fit_view() from the start of the window, the
     * channels per page of set_fit_view() (or as many as fit at about 28 units each) and the amplitudes of the
     * scales; Back returns.
     *
     * @since 3.0.0
     */
    void zoom_fit();

    //=========================================================================================================
    /**
     * @param[in] seconds   The time zoom_fit() shows; 10 s by default, as MNE-Python's browser.
     * @param[in] rows      The channels it shows at once; 0 (the default) for as many as fit at about 28 units a row,
     *                      which the browser keeps when it is resized until a zoom chooses a number.
     *
     * @since 3.0.0
     */
    void set_fit_view(double seconds, int rows = 0);

    //=========================================================================================================
    /**
     * @param[in] rows  Channels shown at once; 0 for as many as fit (see set_fit_view()).
     *
     * @since 3.0.0
     */
    void set_rows_per_page(int rows);

    /** @return How the view is zoomed, e.g. "10 s · 20 channels · ×2 amplitude". @since 3.0.0 */
    [[nodiscard]] std::string zoom_summary() const;

    /** @return The amplitude zoom since the scales: 2 for amplitudes drawn twice as large. @since 3.0.0 */
    [[nodiscard]] double amplitude_zoom() const noexcept
    {
        return m_amplitudeZoom;
    }

    //=========================================================================================================
    /**
     * @param[in] width     Width of the channel column; 0 (the default) to fit the longest channel name. A drag on
     *                      the column's right edge sets it, a double click there fits it again.
     *
     * @since 3.0.0
     */
    void set_label_width(double width);

    /** @return The width of the channel column now. @since 3.0.0 */
    [[nodiscard]] double label_width() const noexcept
    {
        return m_layout.labels.width;
    }

    bool tool_action(const std::string& tool, const std::string& action) override;
    void tool_option_changed(const std::string& tool, const std::string& key, SettingsForm& options) override;
    void sync_tool_options(const std::string& tool, SettingsForm& options) const override;

    void attach(RenderSurface* surface) override;
    void set_text_metrics(const TextMetrics* metrics) override;
    void resize(const RenderSurfaceSize& size) override;
    bool handle_pointer(const PointerEvent& event) override;
    bool handle_wheel(const WheelEvent& event) override;
    bool handle_key(const KeyEvent& event) override;
    bool tick(std::int64_t now_ms) override;
    GPUFrame frame(const GPUFrameTarget& target) override;
    const GPUResources& resources() const override;

private:
    /** A press of the left button with a tool, in the coordinates of the traces. */
    struct ToolDrag
    {
        bool active = false;
        bool moved = false;
        Point start;
        Point current;
        int row = -1;     // the logical channel under the press
        int edge = 0;     // a span's edge being moved: -1 its start, 1 its end
        int event = -1;   // the event being moved
        bool out = false; // Alt held at the press: the Zoom tool zooms out
    };

    /** A window, amplitude and channels to return to with Back. */
    struct ZoomStep
    {
        int first = 0;
        int count = 0;
        double amplitude = 1.0;
        int rows = 0; // 0: as many as fit
        int first_channel = 0;
    };

    [[nodiscard]] ZoomStep zoom_step() const;
    void push_zoom();
    void apply_amplitude(double amplitude);
    void apply_rows();
    [[nodiscard]] int fitting_rows() const;
    [[nodiscard]] double fitting_label_width() const;

    bool pointer_tool(const PointerEvent& event);
    bool key_tool(const KeyEvent& event);
    void draw_tool(Canvas& canvas) const;
    [[nodiscard]] int tool_row_at(double y) const;
    [[nodiscard]] double tool_x_of(double sample) const;
    [[nodiscard]] int tool_sample_at(double x) const;
    [[nodiscard]] double tool_time_of(int sample) const;
    [[nodiscard]] int tool_sample_of(double seconds) const;
    [[nodiscard]] int tool_row_of(const std::string& channel) const;
    [[nodiscard]] TraceSnap tool_snap() const;
    void show_window(int first, int count);
    void zoom_box(double x0, double x1, double y0, double y1, bool out = false);
    void tool_changed();

    class ForwardSurface;

    /** A press on a label: scrolls the rows when dragged, or moves the channel with Shift or from the strip. */
    struct LabelDrag
    {
        bool active = false;
        bool activated = false;
        bool reorder = false;
        double start_y = 0.0;
        int start_first = 0;
        int row = -1;
        int drop_row = -1;
    };

    /** A press on a scroll bar's thumb. */
    struct ThumbDrag
    {
        bool active = false;
        double grab = 0.0; // pointer minus thumb start along the track
    };

    /** Columns of the traces that changed since the last frame, in samples. */
    struct SampleSpan
    {
        double first = 0.0;
        double last = 0.0;
    };

    void install_effects();
    void track_samples(double first, double last);
    void request() const;
    void relayout();
    void apply_window();
    void refresh_rows();
    void update() const;
    void geometry_changed();
    void overlay_changed();
    void toggle_bad(int row);
    void report(Toggle toggle, bool on) const;
    TraceScrollBar time_scrollbar() const;
    TraceScrollBar channel_scrollbar() const;
    void time_range(int& first, int& last) const;
    double label_lane_height() const;

    bool pointer_traces(const PointerEvent& event);
    bool pointer_labels(const PointerEvent& event);
    bool pointer_ruler(const PointerEvent& event);
    bool pointer_overview(const PointerEvent& event);
    void settle_scroll();
    [[nodiscard]] bool samples_missing() const;
    void draw_stand_in(Canvas& canvas) const;
    bool pointer_scrollbar(const PointerEvent& event, bool vertical);
    bool pointer_mode_button(const PointerEvent& event);

    void draw_header(Canvas& canvas) const;
    void draw_labels(Canvas& canvas) const;
    void draw_ruler(Canvas& canvas) const;
    void draw_corner(Canvas& canvas) const;
    void draw_channel_scrollbar(Canvas& canvas) const;
    void draw_overview(Canvas& canvas);
    void draw_bottom_bar(Canvas& canvas) const;
    void rebuild_envelope();
    GPUDraw chrome_draw(std::size_t index, const Rect& rect, DisplayList list, double scale);

    std::unique_ptr<ForwardSurface> m_forward;
    TraceViewClient m_trace;
    TraceChannelOrder m_order;
    Callbacks m_callbacks;
    TraceBrowserMetrics m_metrics;
    Colors m_colors;
    TraceBrowserLayout m_layout;
    RenderSurfaceSize m_size;
    ApproximateTextMetrics m_approximateMetrics;
    const TextMetrics* m_textMetrics = &m_approximateMetrics;

    double m_windowSeconds = 10.0;
    double m_zoom = 1.0;
    int m_fileFirst = -1;
    int m_fileLast = -1;
    TraceTimeFormat m_timeFormat = TraceTimeFormat::Seconds;
    bool m_overviewVisible = true;
    bool m_timeLocked = false;
    std::vector<TraceMarkers::Event> m_rulerEvents; // sorted by sample
    std::vector<ReferenceMark> m_referenceMarks;

    TraceBrowserPart m_capture = TraceBrowserPart::None;
    TraceBrowserPart m_hover = TraceBrowserPart::None;
    LabelDrag m_labelDrag;
    ThumbDrag m_thumbDrag;
    bool m_overviewDrag = false;
    bool m_scrollUnsettled = false; // the view scrolled since the last Callbacks::scroll_settled
    bool m_modePressed = false;

    std::shared_ptr<const TraceOverview> m_overview;
    std::shared_ptr<const Image> m_envelope;
    std::vector<std::string> m_envelopeTypes;
    std::uint64_t m_dataRevision = 0;
    std::uint64_t m_envelopeRevision = ~std::uint64_t{0};
    int m_envelopeWidth = 0;
    int m_envelopeFirst = 0;
    int m_envelopeLast = 0;

    GpuHandle m_chromePipeline = 0;
    GpuHandle m_chromeQuad = 0;
    std::array<GpuHandle, 6> m_chromeTextures{};
    std::array<std::uint64_t, 6> m_chromeRevisions{};

    // Tools
    std::string m_tool = std::string(trace_tool::navigate);
    SettingsForm* m_toolOptions = nullptr;
    ToolDrag m_toolDrag;
    std::optional<std::pair<int, int>> m_span;    // Select span: first and last sample
    std::optional<std::pair<int, int>> m_cursors; // Measure: cursors A and B
    int m_measureRow = -1;                        // Measure: the logical channel
    std::optional<Point> m_toolHover;             // The pointer over the traces
    int m_selectedAnnotation = -1;
    int m_selectedEvent = -1;
    std::vector<ZoomStep> m_zoomHistory;
    double m_amplitudeZoom = 1.0; // Of the amplitude, since the scales
    double m_fitSeconds = 10.0;   // The time zoom_fit() shows
    int m_fitRows = 0;            // The channels zoom_fit() shows; 0: as many as fit
    int m_rowsPerPage = 0;        // The channels shown at once; 0: as many as fit
    double m_labelWidth = 0.0;    // The channel column as dragged; 0: fit the longest name
    bool m_labelResize = false;   // The channel column's edge is being dragged
    bool m_edgeHover = false;     // The pointer is over the channel column's edge
    mutable double m_labelFit = 96.0;
    mutable std::uint64_t m_labelFitRevision = ~std::uint64_t{0};
    bool m_standInShown = false; // the last frame drew the overview where the source holds no samples

    // Damage: what changed since the last frame, if every change was tracked
    std::vector<SampleSpan> m_changedSamples;
    bool m_rulerChanged = false;
    mutable bool m_untracked = true;
};

} // namespace mne::viz

#endif // VIZ_TRACE_BROWSER_CLIENT_H
