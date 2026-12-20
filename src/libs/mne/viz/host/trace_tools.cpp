//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     trace_tools.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The tools of a trace view and their measurements.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "trace_tools.h"
#include <mne/viz/views/trace_source.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return Whether @p sample lies in the samples @p source holds. */
bool held(const TraceSource& source, int sample)
{
    return source.sample_count() <= 0 || (sample >= source.first_sample() && sample < source.first_sample() + source.sample_count());
}

std::string tool_id(std::string_view id)
{
    return std::string(id);
}

/** @return A switch of a tool's options with its explanation. */
SettingField switch_field(std::string key, std::string label, bool value, std::string tooltip)
{
    SettingField field;
    field.key = std::move(key);
    field.kind = SettingField::Kind::Bool;
    field.label = std::move(label);
    field.tooltip = std::move(tooltip);
    field.default_value = value;
    return field;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<ToolDescription> mne::viz::trace_tool_descriptions(bool events, bool edits, bool span)
{
    std::vector<ToolDescription> tools{
        ToolDescription{tool_id(trace_tool::navigate), "Navigate", Icon::Pointer, U'V', CursorShape::Default, {}, "Drag the traces through time, the wheel scrolls and zooms; the right button measures with the ruler."},
        ToolDescription{tool_id(trace_tool::zoom), "Zoom", Icon::ZoomIn, U'Z', CursorShape::Crosshair, {}, "Drag a box to zoom into its time and its channels (or, within one channel, its amplitude); a click zooms in, Alt+click or Alt+drag out; "
                                                                                                           "Ctrl+= and Ctrl+\xE2\x88\x92 zoom in any tool, Ctrl+0 fits, Back returns (params: t0, t1 in s; rows, amplitude; in, out, fit or back)."},
        ToolDescription{tool_id(trace_tool::span), "Select span", Icon::Span, U'S', CursorShape::Crosshair, {}, "Drag a time span for the actions of the context bar; drag its edges to adjust it (params: t0, t1 in s and an action of the context bar; or clear)."},
        ToolDescription{tool_id(trace_tool::measure), "Measure", Icon::Ruler, U'M', CursorShape::Crosshair, "inspect",
                        "Drag between two times on a channel: time and amplitude differences, 1/\xCE\x94t, peak-to-peak and RMS (params: t0, t1 in s, channel)."},
        ToolDescription{tool_id(trace_tool::probe), "Probe", Icon::Crosshair, U'I', CursorShape::Crosshair, "inspect",
                        "The time, channel and value under the pointer; a click shows the topography at that time (params: t in s, channel)."},
    };
    if (!span) {
        std::erase_if(tools, [](const ToolDescription& tool) { return tool.id == tool_id(trace_tool::span); });
    }
    if (edits) {
        tools.push_back(ToolDescription{tool_id(trace_tool::annotate), "Annotate", Icon::Tag, U'A', CursorShape::Crosshair, "mark",
                                        "Drag a span to annotate it with the label of the context bar; a click selects an annotation, Delete removes it "
                                        "(params: t0, t1 in s, label)."});
        tools.push_back(ToolDescription{tool_id(trace_tool::bad), "Mark bad", Icon::ChannelBad, U'B', CursorShape::Pointer, "mark",
                                        "A click on a channel marks it bad or good; a drag across time marks a bad span (params: channel; or t0, t1 in s)."});
    }
    if (events) {
        tools.push_back(ToolDescription{tool_id(trace_tool::event), "Event", Icon::Flag, U'E', CursorShape::Crosshair, {}, "A click adds an event with the id of the context bar, a drag moves one, Delete removes the selected one (params: t "
                                                                                                                           "in s; index and t to move; index and remove)."});
    }
    return tools;
}

//=============================================================================================================

void mne::viz::add_trace_tool_options(ToolRegistry& tools, const TraceSpanActions& actions)
{
    if (SettingsForm* zoom = tools.options(tool_id(trace_tool::zoom))) {
        // As in an image editor: out and in, back to the view before, the view as it first was; then the channels
        // at once and the amplitude, each with its \xE2\x88\x92 and +, which also show where the view stands
        const auto action = [](std::string key, std::string label, std::string tooltip) {
            SettingField field;
            field.key = std::move(key);
            field.kind = SettingField::Kind::Action;
            field.label = std::move(label);
            field.tooltip = std::move(tooltip);
            return field;
        };
        zoom->add(action("out", "\xE2\x88\x92", "Zoom out: twice the time (Ctrl+\xE2\x88\x92, Alt+click)"));
        zoom->add(action("in", "+", "Zoom in: half the time (Ctrl+=, click)"));
        zoom->add(action("back", "Back", "The view before the last zoom (Backspace)"));
        zoom->set_enabled("back", false, "Nothing zoomed yet");
        zoom->add(action("fit", "Fit", "The view as it first was: its time, as many channels as fit and the amplitude of the scales (Ctrl+0)"));
        SettingField rows;
        rows.key = "rows";
        rows.kind = SettingField::Kind::Int;
        rows.label = "Channels";
        rows.tooltip = "Channels shown at once: \xE2\x88\x92 fewer and taller, + more (Ctrl+Shift+wheel)";
        rows.default_value = 20;
        rows.minimum = 1;
        rows.maximum = 1000;
        zoom->add(rows);
        SettingField gain;
        gain.key = "gain";
        gain.kind = SettingField::Kind::Double;
        gain.label = "Amplitude";
        gain.tooltip = "The traces against their scales: \xE2\x88\x92 half as tall, + twice (Alt+wheel)";
        gain.default_value = 1.0;
        gain.minimum = 1.0 / 64.0;
        gain.maximum = 1024.0;
        gain.decimals = 3;
        gain.prefix = "\xC3\x97";
        zoom->add(gain);
        zoom->add(switch_field("amplitude", "Box: amplitude", true, "A box within one channel zooms into the amplitude of its height as well as into its time"));
    }
    if (SettingsForm* span = tools.options(tool_id(trace_tool::span))) {
        if (actions.annotate) {
            span->add_action("annotate", "Annotate");
        }
        if (actions.spectrum) {
            span->add_action("spectrum", "Spectrum");
        }
        if (actions.topomap) {
            span->add_action("topomap", "Topomap");
        }
        if (actions.save) {
            span->add_action("save", "Save as\xE2\x80\xA6");
        }
        span->add_action("clear", "Clear");
        for (const SettingField& field : std::vector<SettingField>(span->fields())) {
            span->set_enabled(field.key, false, "Drag a span on the traces first");
        }
    }
    if (SettingsForm* measure = tools.options(tool_id(trace_tool::measure))) {
        measure->add_choice("snap", "Snap to", {SettingChoice{"none", "Pointer"}, SettingChoice{"peak", "Peak"}, SettingChoice{"zero", "Zero crossing"}}, "none");
    }
    if (SettingsForm* annotate = tools.options(tool_id(trace_tool::annotate))) {
        annotate->add_text("label", "Label", "blink");
        annotate->add(switch_field("bad", "BAD_", true, "Start the label with BAD_: the span is left out of averages and covariances"));
        annotate->add_color("color", "Colour", "#e5484d");
    }
    if (SettingsForm* bad = tools.options(tool_id(trace_tool::bad))) {
        SettingField label;
        label.key = "label";
        label.kind = SettingField::Kind::Choice;
        label.label = "Bad span";
        label.tooltip = "The description of a span marked bad by a drag; MNE-Python leaves spans starting with BAD out";
        label.style = SettingField::Style::Select;
        for (const char* choice : {"BAD_", "BAD_muscle", "BAD_blink", "BAD_movement", "BAD_jump", "BAD_flat"}) {
            label.choices.push_back(SettingChoice{choice, choice});
        }
        label.default_value = std::string("BAD_");
        bad->add(label);
    }
    if (SettingsForm* event = tools.options(tool_id(trace_tool::event))) {
        event->add_int("id", "Event id", 1, 1, 65535);
    }
}

//=============================================================================================================

std::string mne::viz::annotation_description(const SettingsForm& annotate)
{
    const std::string label = annotate.get<std::string>("label");
    if (!annotate.get<bool>("bad", false) || label.starts_with("BAD") || label.starts_with("bad")) {
        return label;
    }
    return "BAD_" + label;
}

//=============================================================================================================

TraceDisplayUnit mne::viz::trace_display_unit(std::string_view type_label)
{
    if (type_label == "MEG grad") {
        return {1e13, "fT/cm"};
    }
    if (type_label == "MEG mag" || type_label == "MEG") {
        return {1e15, "fT"};
    }
    if (type_label == "EEG" || type_label == "EOG" || type_label == "ECG" || type_label == "EMG") {
        return {1e6, "\xC2\xB5V"};
    }
    return {1.0, ""};
}

//=============================================================================================================

int mne::viz::snap_trace_sample(const TraceSource& source, int row, int sample, int radius, TraceSnap snap)
{
    if (snap == TraceSnap::None || radius <= 0 || !held(source, sample)) {
        return sample;
    }
    int from = sample - radius;
    int to = sample + radius;
    if (source.sample_count() > 0) {
        from = std::max(from, source.first_sample());
        to = std::min(to, source.first_sample() + source.sample_count() - 1);
    }
    if (snap == TraceSnap::Peak) {
        // The turning points of the window (slope changes sign), the one most prominent from the window's mean;
        // without one the trace is monotonic there and the cursor stays
        double mean = 0.0;
        for (int s = from; s <= to; ++s) {
            mean += source.value_at(row, s);
        }
        mean /= static_cast<double>(to - from + 1);
        int best = sample;
        double furthest = -1.0;
        for (int s = from + 1; s < to; ++s) {
            const double before = source.value_at(row, s) - source.value_at(row, s - 1);
            const double after = source.value_at(row, s + 1) - source.value_at(row, s);
            if (before * after > 0.0 || (before == 0.0 && after == 0.0)) {
                continue;
            }
            const double distance = std::abs(source.value_at(row, s) - mean);
            if (distance > furthest || (distance == furthest && std::abs(s - sample) < std::abs(best - sample))) {
                furthest = distance;
                best = s;
            }
        }
        return best;
    }
    // The change of sign nearest to the pointer, at the sample of the pair closer to zero
    int best = sample;
    int nearest = radius + 1;
    for (int s = from; s < to; ++s) {
        const double a = source.value_at(row, s);
        const double b = source.value_at(row, s + 1);
        if ((a <= 0.0 && b > 0.0) || (a >= 0.0 && b < 0.0)) {
            const int at = std::abs(a) <= std::abs(b) ? s : s + 1;
            if (std::abs(at - sample) < nearest) {
                nearest = std::abs(at - sample);
                best = at;
            }
        }
    }
    return best;
}

//=============================================================================================================

std::optional<TraceMeasurement> mne::viz::measure_trace(const TraceSource& source, int row, int first, int second, double sfreq)
{
    const std::optional<TraceSource::Channel> channel = source.channel(row);
    if (!channel || sfreq <= 0.0 || !held(source, first) || !held(source, second)) {
        return std::nullopt;
    }
    TraceMeasurement m;
    m.first = first;
    m.second = second;
    m.channel = channel->name;
    m.unit = trace_display_unit(channel->type_label);
    m.dt = static_cast<double>(second - first) / sfreq;
    m.value_first = source.value_at(row, first);
    m.value_second = source.value_at(row, second);
    const int from = std::min(first, second);
    const int to = std::max(first, second);
    double low = m.value_first;
    double high = m.value_first;
    for (int s = from; s <= to; ++s) {
        const double v = source.value_at(row, s);
        low = std::min(low, v);
        high = std::max(high, v);
    }
    m.peak_to_peak = high - low;
    double sum = 0.0;
    const int count = std::max(1, to - from);
    for (int s = from; s < from + count; ++s) {
        const double v = source.value_at(row, s);
        sum += v * v;
    }
    m.rms = std::sqrt(sum / static_cast<double>(count));
    return m;
}

//=============================================================================================================

std::string mne::viz::format_trace_value(double value, const TraceDisplayUnit& unit)
{
    const double shown = value * unit.factor;
    return unit.unit.empty() ? std::format("{:.4g}", shown) : std::format("{:.4g} {}", shown, unit.unit);
}

//=============================================================================================================

std::string mne::viz::format_trace_duration(double seconds)
{
    if (std::abs(seconds) < 1.0) {
        return std::format("{:.1f} ms", seconds * 1000.0);
    }
    return std::format("{:.3f} s", seconds);
}
