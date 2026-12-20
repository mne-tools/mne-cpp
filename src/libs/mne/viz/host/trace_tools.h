//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     trace_tools.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The tools of a trace view (Navigate, Zoom, Select span, Measure, Annotate, Mark bad, Event, Probe), their
 *           options, and the measurements they read from a TraceSource: units, snapping, time and amplitude
 *           differences, peak-to-peak amplitude and RMS.
 */

#ifndef VIZ_TRACE_TOOLS_H
#define VIZ_TRACE_TOOLS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz_global.h>
#include <mne/viz/workbench/tool_registry.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class TraceSource;

//=============================================================================================================
/**
 * @brief The ids of the tools of a trace view, as ToolRegistry, TraceBrowserClient and the commands tool.\<id\> name them.
 *
 * @since 3.0.0
 */
namespace trace_tool
{
inline constexpr std::string_view navigate = "navigate"; /**< Scroll and zoom with the pointer and the wheel; the right button measures with the ruler. */
inline constexpr std::string_view zoom = "zoom";         /**< A box zooms into time and amplitude; a click zooms in, Alt+click out, Back returns. */
inline constexpr std::string_view span = "span";         /**< Select a time span for the actions of the context bar. */
inline constexpr std::string_view measure = "measure";   /**< Two cursors on a channel: time and amplitude differences, peak-to-peak, RMS. */
inline constexpr std::string_view annotate = "annotate"; /**< Draw an annotation span with the label of the context bar. */
inline constexpr std::string_view bad = "bad";           /**< A click on a channel marks it bad or good; a drag marks a BAD_ span. */
inline constexpr std::string_view event = "event";       /**< A click adds an event, a drag moves one, Delete removes the selected one. */
inline constexpr std::string_view probe = "probe";       /**< The values under the pointer; a click shows the topography at that time. */
} // namespace trace_tool

//=============================================================================================================
/**
 * @brief What the actions of the Select span tool's context bar offer, by what the window can do with a span.
 *
 * @since 3.0.0
 */
struct TraceSpanActions
{
    bool annotate = true; /**< Annotate the span with the Annotate tool's label. */
    bool spectrum = true; /**< The power spectral density of the span. */
    bool topomap = true;  /**< The topography of the mean over the span. */
    bool save = true;     /**< Save the span as a raw file of its own. */
};

//=============================================================================================================
/**
 * @param[in] events    Whether the window adds, moves and removes events (Event tool).
 * @param[in] edits     Whether the window annotates and marks bad channels and spans (Annotate and Mark bad tools).
 * @param[in] span      Whether the window does something with a span (Select span tool, see TraceSpanActions); a
 *                      span with nothing to do adds nothing to Measure, which reads its length too.
 *
 * @return The tools of a trace view in palette order: Navigate (V), Zoom (Z), Select span (S), Measure (M), Probe
 *         (I), Annotate (A), Mark bad (B), Event (E); Measure and Probe share a slot, as do Annotate and Mark bad.
 *         A window that only shows traces (e.g. a live view) leaves out the tools that edit.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::vector<ToolDescription> trace_tool_descriptions(bool events = true, bool edits = true, bool span = true);

//=============================================================================================================
/**
 * Fills the options of the trace tools in @p tools: Zoom (amplitude too, Back), Select span (its actions and Clear),
 * Measure (snap to a peak or a zero crossing), Annotate (label, BAD_ prefix, colour), Mark bad (the label of a bad
 * span) and Event (the event id).
 *
 * @param[in, out] tools    The registry with the trace tools.
 * @param[in] actions       The span actions the window offers.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT void add_trace_tool_options(ToolRegistry& tools, const TraceSpanActions& actions = {});

//=============================================================================================================
/**
 * @param[in] annotate  The options of the Annotate tool.
 *
 * @return The description of a new annotation: the label, with "BAD_" before it if the prefix is on and it does not
 *         start with "BAD" already; "BAD_" for an empty label with the prefix.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string annotation_description(const SettingsForm& annotate);

//=============================================================================================================
/**
 * @brief The factor and unit a trace's values are shown in, by the type of its channel.
 *
 * @since 3.0.0
 */
struct TraceDisplayUnit
{
    double factor = 1.0; /**< From the physical unit of TraceSource::value_at(), e.g. 1e13 from T/m. */
    std::string unit;    /**< E.g. "fT/cm"; empty for none. */
};

//=============================================================================================================
/**
 * @param[in] type_label    The type of a channel as TraceSource::Channel::type_label gives it, e.g. "MEG grad".
 *
 * @return fT/cm for gradiometers (T/m), fT for magnetometers (T), µV for EEG, EOG, ECG and EMG (V), the value as it
 *         is for others.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT TraceDisplayUnit trace_display_unit(std::string_view type_label);

//=============================================================================================================
/**
 * @brief Where the Measure tool's cursors snap to.
 *
 * @since 3.0.0
 */
enum class TraceSnap
{
    None,        /**< Where the pointer is. */
    Peak,        /**< The turning point (peak or trough) furthest from the mean of the samples around the pointer; none: the pointer. */
    ZeroCrossing /**< The sample next to the nearest change of sign of the value, the one closer to zero. */
};

//=============================================================================================================
/**
 * @param[in] source    The traces.
 * @param[in] row       A logical channel of @p source.
 * @param[in] sample    The absolute sample under the pointer.
 * @param[in] radius    How far to look on each side, in samples.
 * @param[in] snap      What to snap to.
 *
 * @return The sample snapped to within [sample - radius, sample + radius] of the samples @p source holds; @p sample
 *         itself for TraceSnap::None or without a match.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT int snap_trace_sample(const TraceSource& source, int row, int sample, int radius, TraceSnap snap);

//=============================================================================================================
/**
 * @brief What the Measure tool reads between its two cursors on one channel.
 *
 * @since 3.0.0
 */
struct TraceMeasurement
{
    int first = 0;             /**< Absolute sample of cursor A. */
    int second = 0;            /**< Absolute sample of cursor B. */
    std::string channel;       /**< The channel measured. */
    TraceDisplayUnit unit;     /**< How its values are shown. */
    double dt = 0.0;           /**< Time from A to B in seconds: (second - first) / sfreq. */
    double value_first = 0.0;  /**< The value at A, physical unit. */
    double value_second = 0.0; /**< The value at B, physical unit. */
    double peak_to_peak = 0.0; /**< Largest minus smallest value of the samples from A to B, both included, physical unit. */
    double rms = 0.0;          /**< Root mean square of the |second - first| samples from the earlier cursor on (the samples of an interval of length |dt|), physical unit; the value of A for one sample. */
};

//=============================================================================================================
/**
 * @param[in] source    The traces.
 * @param[in] row       A logical channel of @p source.
 * @param[in] first     Absolute sample of cursor A.
 * @param[in] second    Absolute sample of cursor B.
 * @param[in] sfreq     Sampling frequency in Hz.
 *
 * @return The measurement; none for an unknown channel, no sampling frequency or a cursor outside the samples @p
 *         source holds.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::optional<TraceMeasurement> measure_trace(const TraceSource& source, int row, int first, int second, double sfreq);

//=============================================================================================================
/**
 * @param[in] value     A value in a physical unit.
 * @param[in] unit      How it is shown.
 *
 * @return The value in the shown unit with four significant digits, e.g. "-123.4 fT/cm".
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string format_trace_value(double value, const TraceDisplayUnit& unit);

//=============================================================================================================
/**
 * @param[in] seconds   A duration in seconds.
 *
 * @return Milliseconds below one second ("120.0 ms"), else seconds ("1.250 s").
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string format_trace_duration(double seconds);

} // namespace mne::viz

#endif // VIZ_TRACE_TOOLS_H
