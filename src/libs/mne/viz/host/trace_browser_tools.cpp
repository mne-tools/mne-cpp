//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     trace_browser_tools.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The tools of TraceBrowserClient: what the left button, Escape, Delete and Backspace do with each, what
 *           the tools draw over the traces and read for the context bar, and what agents ask them to do.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "trace_browser_client.h"
#include <mne/viz/figures/canvas.h>
#include <mne/viz/views/trace_source.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>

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

constexpr double kToolDrag = 4.0;   // Pixels a press moves before it is a drag
constexpr double kEdgeGrab = 5.0;   // Pixels from a span's edge or an event that take it
constexpr double kSnapPixels = 6.0; // How far the Measure tool's cursors snap, in pixels

const Color kAccent{33, 118, 255};
const Color kSecond{247, 107, 21};
const Color kBad{229, 72, 77};

Color alpha(Color color, std::uint8_t a)
{
    color.a = a;
    return color;
}

Font tool_font(double size, bool bold = false)
{
    Font font;
    font.pixel_size = size;
    font.bold = bold;
    return font;
}

bool is(const std::string& tool, std::string_view id)
{
    return tool == id;
}

/** A chip with a text over the traces, e.g. a cursor's name. */
void chip(Canvas& canvas, Point at, const std::string& label, Color fill, double size = 10.5)
{
    const double w = 8.0 + static_cast<double>(label.size()) * size * 0.58;
    const Rect box{at.x - w / 2.0, at.y, w, size + 7.0};
    Pen none;
    none.style = LineStyle::None;
    canvas.set_pen(none);
    canvas.set_brush(Brush::solid(fill));
    canvas.draw_rounded_rect(box, 4.0, 4.0);
    canvas.set_font(tool_font(size, true));
    canvas.set_pen(Color::white());
    canvas.draw_text(box, Align::Center, label);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::string TraceBrowserClient::tool_unavailable(const std::string& tool) const
{
    if (m_order.source() == nullptr || m_order.channel_count() == 0) {
        return "No traces: open a recording";
    }
    const bool moving = m_timeLocked && !view().frozen();
    if (moving && (is(tool, trace_tool::zoom) || is(tool, trace_tool::span) || is(tool, trace_tool::measure) || is(tool, trace_tool::annotate) || is(tool, trace_tool::event))) {
        return "The traces move in real time: freeze them (double-click a trace) to use this tool";
    }
    if (is(tool, trace_tool::measure) && butterfly_mode()) {
        return "Measure works on one channel: turn Butterfly off (Shift+B)";
    }
    if ((is(tool, trace_tool::annotate) || is(tool, trace_tool::bad)) && !m_callbacks.tool_span_drawn) {
        return "This view cannot annotate its traces";
    }
    if (is(tool, trace_tool::bad) && !m_callbacks.channel_bad_toggled) {
        return "This view cannot mark channels bad";
    }
    if (is(tool, trace_tool::event) && !m_callbacks.tool_clicked) {
        return "This view cannot add events";
    }
    return {};
}

//=============================================================================================================

void TraceBrowserClient::set_tool(const std::string& tool, SettingsForm* options)
{
    const bool changed = tool != m_tool;
    m_tool = tool;
    m_toolOptions = options;
    if (changed) {
        m_toolDrag = ToolDrag{};
    }
    // What this view has for the tool, e.g. a span, makes its actions available; nothing here disables them, as
    // the other views of the window get the same options
    if (options != nullptr && is(tool, trace_tool::span) && m_span) {
        for (const SettingField& field : std::vector<SettingField>(options->fields())) {
            options->set_enabled(field.key, true);
        }
    }
    if (options != nullptr && is(tool, trace_tool::zoom) && !m_zoomHistory.empty()) {
        options->set_enabled("back", true);
    }
    if (changed) {
        if (surface() != nullptr) {
            surface()->set_cursor(CursorShape::Default);
        }
        overlay_changed();
    }
}

//=============================================================================================================

void TraceBrowserClient::tool_changed()
{
    if (m_toolOptions != nullptr) {
        if (is(m_tool, trace_tool::span)) {
            for (const SettingField& field : std::vector<SettingField>(m_toolOptions->fields())) {
                m_toolOptions->set_enabled(field.key, m_span.has_value(), "Drag a span on the traces first");
            }
        } else if (is(m_tool, trace_tool::zoom)) {
            m_toolOptions->set_enabled("back", !m_zoomHistory.empty(), "Nothing zoomed yet");
        }
    }
    if (m_callbacks.tool_changed) {
        m_callbacks.tool_changed(m_tool);
    }
    overlay_changed();
}

//=============================================================================================================

int TraceBrowserClient::tool_row_at(double y) const
{
    const int rows = view().visible_rows();
    if (butterfly_mode() || rows <= 0 || m_layout.traces.height <= 0.0) {
        return -1;
    }
    const double lane = m_layout.traces.height / rows;
    return view().first_visible_channel() + std::clamp(static_cast<int>(y / lane), 0, rows - 1);
}

//=============================================================================================================

double TraceBrowserClient::tool_x_of(double sample) const
{
    const double spp = view().samples_per_pixel();
    return spp > 0.0 ? (sample - view().scroll_sample()) / spp : 0.0;
}

//=============================================================================================================

int TraceBrowserClient::tool_sample_at(double x) const
{
    return static_cast<int>(std::lround(view().sample_at(x)));
}

//=============================================================================================================

double TraceBrowserClient::tool_time_of(int sample) const
{
    return view().sfreq() > 0.0 ? static_cast<double>(sample - view().first_file_sample()) / view().sfreq() : 0.0;
}

//=============================================================================================================

int TraceBrowserClient::tool_sample_of(double seconds) const
{
    return view().first_file_sample() + static_cast<int>(std::lround(seconds * view().sfreq()));
}

//=============================================================================================================

int TraceBrowserClient::tool_row_of(const std::string& channel) const
{
    for (int row = 0; row < m_order.channel_count(); ++row) {
        if (const std::optional<TraceSource::Channel> info = m_order.channel(row); info && info->name == channel) {
            return row;
        }
    }
    return -1;
}

//=============================================================================================================

TraceSnap TraceBrowserClient::tool_snap() const
{
    const std::string snap = m_toolOptions != nullptr && is(m_tool, trace_tool::measure) ? m_toolOptions->get<std::string>("snap") : std::string();
    return snap == "peak" ? TraceSnap::Peak : snap == "zero" ? TraceSnap::ZeroCrossing
                                                             : TraceSnap::None;
}

//=============================================================================================================

void TraceBrowserClient::show_window(int first, int count)
{
    count = std::max(count, 8);
    if (m_callbacks.view_requested) {
        m_callbacks.view_requested(first, count);
        return;
    }
    if (view().sfreq() > 0.0) {
        set_window_seconds(static_cast<double>(count) / view().sfreq());
    }
    scroll_to_sample(first, false);
}

//=============================================================================================================

void TraceBrowserClient::zoom_box(double x0, double x1, double y0, double y1, bool out)
{
    push_zoom();
    const double width = std::max(std::abs(x1 - x0), 1.0);
    const int rows = std::max(1, butterfly_mode() ? static_cast<int>(m_order.groups().size()) : view().visible_rows());
    const double lane = m_layout.traces.height / rows;
    const double height = std::abs(y1 - y0);
    const bool amplitude = m_toolOptions == nullptr || m_toolOptions->get<bool>("amplitude", true);
    const int top = tool_row_at(std::min(y0, y1));
    const int bottom = tool_row_at(std::max(y0, y1));
    const int covered = top >= 0 && bottom >= top ? bottom - top + 1 : 0;
    if (!out) {
        // In: the box's time; its channels when it spans several, else the amplitude of its height (90 % of the lane)
        const int first = tool_sample_at(std::min(x0, x1));
        const int last = tool_sample_at(std::max(x0, x1));
        if (covered >= 2) {
            set_rows_per_page(covered);
            view().set_first_visible_channel(top);
        } else if (amplitude && height >= 4.0 && height <= 0.9 * lane) {
            apply_amplitude(m_amplitudeZoom * std::clamp(0.9 * lane / height, 1.0, 64.0));
        }
        show_window(first, last - first);
    } else {
        // Out, with Alt: what is shown now fits into the box
        const double factor = std::max(1.0, m_layout.traces.width / width);
        const int count = static_cast<int>(std::lround(visible_sample_count() * factor));
        const int center = tool_sample_at((x0 + x1) / 2.0);
        if (covered >= 2) {
            set_rows_per_page(std::min(std::max(1, m_order.channel_count()), static_cast<int>(std::lround(rows * m_layout.traces.height / std::max(height, 1.0)))));
        } else if (amplitude && height >= 4.0 && height <= 0.9 * lane) {
            apply_amplitude(m_amplitudeZoom / std::clamp(0.9 * lane / height, 1.0, 64.0));
        }
        show_window(center - count / 2, count);
    }
    tool_changed();
}

//=============================================================================================================

TraceBrowserClient::ZoomStep TraceBrowserClient::zoom_step() const
{
    return ZoomStep{first_visible_sample(), visible_sample_count(), m_amplitudeZoom, m_rowsPerPage, view().first_visible_channel()};
}

//=============================================================================================================

void TraceBrowserClient::push_zoom()
{
    m_zoomHistory.push_back(zoom_step());
    if (m_zoomHistory.size() > 64) {
        m_zoomHistory.erase(m_zoomHistory.begin());
    }
}

//=============================================================================================================

void TraceBrowserClient::apply_amplitude(double amplitude)
{
    amplitude = std::clamp(amplitude, 1.0 / 64.0, 1024.0);
    const double factor = amplitude / m_amplitudeZoom;
    if (std::abs(factor - 1.0) < 1e-12) {
        return;
    }
    m_amplitudeZoom = amplitude;
    if (m_callbacks.amplitude_zoom_requested) {
        m_callbacks.amplitude_zoom_requested(factor);
    } else {
        view().set_amplitude_gain(view().amplitude_gain() * factor);
        m_trace.builder().invalidate_overlay();
        overlay_changed();
    }
    update();
}

//=============================================================================================================

int TraceBrowserClient::fitting_rows() const
{
    const int total = m_order.channel_count();
    if (m_layout.traces.height <= 0.0 || total <= 0) {
        return 0;
    }
    // About 28 units a row, as MNE-Python shows 20 channels in a browser of its usual height
    return std::clamp(static_cast<int>(std::lround(m_layout.traces.height / 28.0)), 1, total);
}

//=============================================================================================================

void TraceBrowserClient::apply_rows()
{
    const int rows = m_rowsPerPage > 0 ? m_rowsPerPage : (m_fitRows > 0 ? m_fitRows : fitting_rows());
    if (rows <= 0) {
        return;
    }
    if (m_callbacks.rows_requested) {
        if (view().visible_channel_count() != rows) {
            m_callbacks.rows_requested(rows);
        }
        return;
    }
    if (view().set_visible_channel_count(rows)) {
        view().set_first_visible_channel(view().first_visible_channel());
        m_trace.builder().geometry().invalidate();
        overlay_changed();
        update();
    }
}

//=============================================================================================================

void TraceBrowserClient::set_rows_per_page(int rows)
{
    m_rowsPerPage = std::max(rows, 0);
    apply_rows();
}

//=============================================================================================================

void TraceBrowserClient::set_fit_view(double seconds, int rows)
{
    m_fitSeconds = seconds > 0.0 ? seconds : 10.0;
    m_fitRows = std::max(rows, 0);
    if (m_rowsPerPage == 0 && !m_callbacks.rows_requested) {
        apply_rows();
    }
}

//=============================================================================================================

void TraceBrowserClient::zoom_time(double factor, std::optional<int> center)
{
    if ((m_timeLocked && !view().frozen()) || factor <= 0.0 || view().sfreq() <= 0.0) {
        return;
    }
    const int first = first_visible_sample();
    const int count = std::max(visible_sample_count(), 1);
    const int at = center.value_or(first + count / 2);
    int wanted = std::max(8, static_cast<int>(std::lround(count * factor)));
    if (m_fileFirst >= 0 && m_fileLast > m_fileFirst) {
        wanted = std::min(wanted, m_fileLast - m_fileFirst + 1);
    }
    push_zoom();
    // The sample under the centre stays where it is
    const double fraction = static_cast<double>(at - first) / count;
    show_window(at - static_cast<int>(std::lround(fraction * wanted)), wanted);
    tool_changed();
}

//=============================================================================================================

void TraceBrowserClient::zoom_rows(int steps)
{
    static constexpr std::array<int, 24> kRows = {1, 2, 3, 4, 5, 6, 8, 10, 12, 15, 20, 25, 30, 40, 50, 60, 80, 100, 120, 150, 200, 250, 300, 400};
    const int total = std::max(m_order.channel_count(), 1);
    int rows = view().visible_channel_count();
    for (int i = 0; i < std::abs(steps); ++i) {
        if (steps > 0) {
            const auto next = std::ranges::upper_bound(kRows, rows);
            rows = next != kRows.end() ? *next : rows;
        } else {
            const auto next = std::ranges::lower_bound(kRows, rows);
            rows = next != kRows.begin() ? *std::prev(next) : rows;
        }
    }
    rows = std::clamp(rows, 1, total);
    if (rows == view().visible_channel_count()) {
        return;
    }
    push_zoom();
    set_rows_per_page(rows);
    tool_changed();
}

//=============================================================================================================

void TraceBrowserClient::zoom_amplitude(int steps)
{
    const double amplitude = std::clamp(m_amplitudeZoom * std::pow(2.0, steps), 1.0 / 64.0, 1024.0);
    if (amplitude == m_amplitudeZoom) {
        return;
    }
    push_zoom();
    apply_amplitude(amplitude);
    tool_changed();
}

//=============================================================================================================

void TraceBrowserClient::zoom_fit()
{
    push_zoom();
    if (!(m_timeLocked && !view().frozen()) && view().sfreq() > 0.0) {
        show_window(first_visible_sample(), static_cast<int>(std::lround(m_fitSeconds * view().sfreq())));
    }
    set_rows_per_page(0);
    if (m_callbacks.rows_requested && m_fitRows > 0) {
        m_callbacks.rows_requested(m_fitRows);
    }
    apply_amplitude(1.0);
    tool_changed();
}

//=============================================================================================================

std::string TraceBrowserClient::zoom_summary() const
{
    const double seconds = view().sfreq() > 0.0 ? visible_sample_count() / view().sfreq() : 0.0;
    const std::string rows = butterfly_mode() ? std::string("butterfly") : std::format("{} channels", view().visible_channel_count());
    // The time as it reads best: 10 s, 2.5 s, 250 ms, 600 s
    const std::string time = seconds >= 100.0 ? std::format("{:.0f} s", seconds) : seconds >= 1.0 ? std::format("{:.3g} s", seconds)
                                                                                                  : std::format("{:.3g} ms", seconds * 1000.0);
    return std::format("{} \xC2\xB7 {} \xC2\xB7 \xC3\x97{:.3g} amplitude", time, rows, m_amplitudeZoom);
}

//=============================================================================================================

bool TraceBrowserClient::tool_action(const std::string& /*tool*/, const std::string& action)
{
    // The zoom of the view, from the Zoom tool's options and from View › Zoom In, Zoom Out and Fit in any tool
    if (action == "in") {
        zoom_time(0.5);
    } else if (action == "out") {
        zoom_time(2.0);
    } else if (action == "back") {
        zoom_back();
    } else if (action == "fit") {
        zoom_fit();
    } else if (action == "rows:dec" || action == "rows:inc") {
        zoom_rows(action == "rows:inc" ? 1 : -1);
    } else if (action == "gain:dec" || action == "gain:inc") {
        zoom_amplitude(action == "gain:inc" ? 1 : -1);
    } else {
        return false;
    }
    return true;
}

//=============================================================================================================

void TraceBrowserClient::tool_option_changed(const std::string& tool, const std::string& key, SettingsForm& options)
{
    if (!is(tool, trace_tool::zoom)) {
        return;
    }
    if (key == "rows") {
        const int rows = std::clamp(options.get<int>("rows", view().visible_channel_count()), 1, std::max(m_order.channel_count(), 1));
        if (rows != view().visible_channel_count()) {
            push_zoom();
            set_rows_per_page(rows);
            tool_changed();
        }
    } else if (key == "gain") {
        const double amplitude = options.get<double>("gain", m_amplitudeZoom);
        if (amplitude > 0.0 && std::abs(amplitude - m_amplitudeZoom) > 1e-9) {
            push_zoom();
            apply_amplitude(amplitude);
            tool_changed();
        }
    }
}

//=============================================================================================================

void TraceBrowserClient::sync_tool_options(const std::string& tool, SettingsForm& options) const
{
    if (!is(tool, trace_tool::zoom)) {
        return;
    }
    if (options.field("rows") != nullptr && options.get<int>("rows") != view().visible_channel_count()) {
        options.set_value("rows", view().visible_channel_count());
    }
    if (options.field("gain") != nullptr && std::abs(options.get<double>("gain") - m_amplitudeZoom) > 1e-9) {
        options.set_value("gain", m_amplitudeZoom);
    }
    if (options.field("back") != nullptr && options.is_enabled("back") != !m_zoomHistory.empty()) {
        options.set_enabled("back", !m_zoomHistory.empty(), "Nothing zoomed yet");
    }
}

//=============================================================================================================

bool TraceBrowserClient::zoom_back()
{
    if (m_zoomHistory.empty()) {
        return false;
    }
    const ZoomStep step = m_zoomHistory.back();
    m_zoomHistory.pop_back();
    apply_amplitude(step.amplitude);
    if (step.rows != m_rowsPerPage) {
        set_rows_per_page(step.rows);
        if (step.rows == 0 && m_callbacks.rows_requested && m_fitRows > 0) {
            m_callbacks.rows_requested(m_fitRows);
        }
    }
    view().set_first_visible_channel(step.first_channel);
    show_window(step.first, step.count);
    tool_changed();
    return true;
}

//=============================================================================================================

void TraceBrowserClient::clear_tool_span()
{
    if (m_span) {
        m_span.reset();
        tool_changed();
    }
}

//=============================================================================================================

std::optional<TraceMeasurement> TraceBrowserClient::measurement() const
{
    if (!m_cursors || m_measureRow < 0) {
        return std::nullopt;
    }
    return measure_trace(m_order, m_measureRow, m_cursors->first, m_cursors->second, view().sfreq());
}

//=============================================================================================================

bool TraceBrowserClient::pointer_tool(const PointerEvent& event)
{
    if (m_tool.empty() || is(m_tool, trace_tool::navigate) || !tool_unavailable(m_tool).empty()) {
        return false;
    }
    // An annotation boundary dragged with the Annotate tool is the trace view's
    if (view().annotation_dragging()) {
        return false;
    }
    const Point p{event.x, event.y};
    if (event.type == PointerEvent::Type::Move && !m_toolDrag.active) {
        m_toolHover = p;
        if (surface() != nullptr) {
            CursorShape cursor = is(m_tool, trace_tool::bad) ? CursorShape::Pointer : CursorShape::Crosshair;
            // Over the edge of a span or an event: they move
            if (is(m_tool, trace_tool::span) && m_span &&
                (std::abs(p.x - tool_x_of(m_span->first)) <= kEdgeGrab || std::abs(p.x - tool_x_of(m_span->second)) <= kEdgeGrab)) {
                cursor = CursorShape::SizeHorizontal;
            }
            if (is(m_tool, trace_tool::event)) {
                for (const TraceMarkers::Event& e : m_trace.markers().events()) {
                    if (std::abs(p.x - tool_x_of(e.sample)) <= kEdgeGrab) {
                        cursor = CursorShape::SizeHorizontal;
                    }
                }
            }
            surface()->set_cursor(cursor);
        }
        // Readouts follow the pointer
        if (is(m_tool, trace_tool::probe) || is(m_tool, trace_tool::annotate) || is(m_tool, trace_tool::event) || is(m_tool, trace_tool::bad)) {
            tool_changed();
        }
        return false;
    }
    // The left button only; Alt + left scrolls as with every tool
    if (event.type == PointerEvent::Type::Press || event.type == PointerEvent::Type::DoubleClick) {
        if (event.button != MouseButton::Left || (has_flag(event.modifiers, Modifier::Alt) && !is(m_tool, trace_tool::zoom))) {
            return false;
        }
        // The Annotate tool leaves a press on a boundary to the trace view, which resizes the annotation
        if (is(m_tool, trace_tool::annotate) && view().annotation_selection_enabled()) {
            bool start = false;
            if (view().hit_test_annotation_boundary(event.x, start) >= 0) {
                return false;
            }
        }
        m_toolDrag = ToolDrag{};
        m_toolDrag.active = true;
        m_toolDrag.start = p;
        m_toolDrag.current = p;
        m_toolDrag.row = tool_row_at(p.y);
        m_toolDrag.out = has_flag(event.modifiers, Modifier::Alt);
        if (is(m_tool, trace_tool::span) && m_span) {
            if (std::abs(p.x - tool_x_of(m_span->first)) <= kEdgeGrab) {
                m_toolDrag.edge = -1;
            } else if (std::abs(p.x - tool_x_of(m_span->second)) <= kEdgeGrab) {
                m_toolDrag.edge = 1;
            }
        }
        if (is(m_tool, trace_tool::event)) {
            const std::vector<TraceMarkers::Event>& events = m_trace.markers().events();
            double nearest = kEdgeGrab + 1.0;
            for (std::size_t i = 0; i < events.size(); ++i) {
                if (const double d = std::abs(p.x - tool_x_of(events[i].sample)); d < nearest) {
                    nearest = d;
                    m_toolDrag.event = static_cast<int>(i);
                }
            }
            if (m_toolDrag.event >= 0) {
                m_selectedEvent = m_toolDrag.event;
            }
        }
        if (is(m_tool, trace_tool::measure)) {
            const int radius = std::max(1, static_cast<int>(std::lround(kSnapPixels * view().samples_per_pixel())));
            const int a = snap_trace_sample(m_order, m_toolDrag.row, tool_sample_at(p.x), radius, tool_snap());
            m_cursors = std::pair{a, a};
            m_measureRow = m_toolDrag.row;
        }
        tool_changed();
        return true;
    }
    if (!m_toolDrag.active) {
        return false;
    }
    if (event.type == PointerEvent::Type::Move) {
        m_toolDrag.current = p;
        m_toolDrag.moved = m_toolDrag.moved || std::hypot(p.x - m_toolDrag.start.x, p.y - m_toolDrag.start.y) > kToolDrag;
        if (is(m_tool, trace_tool::measure) && m_cursors) {
            const int radius = std::max(1, static_cast<int>(std::lround(kSnapPixels * view().samples_per_pixel())));
            m_cursors->second = snap_trace_sample(m_order, m_measureRow, tool_sample_at(p.x), radius, tool_snap());
        }
        if (is(m_tool, trace_tool::span) && m_toolDrag.moved) {
            const int at = tool_sample_at(p.x);
            if (m_toolDrag.edge != 0 && m_span) {
                (m_toolDrag.edge < 0 ? m_span->first : m_span->second) = at;
            } else {
                m_span = std::pair{tool_sample_at(m_toolDrag.start.x), at};
            }
        }
        tool_changed();
        return true;
    }
    if (event.type != PointerEvent::Type::Release) {
        return true;
    }
    const ToolDrag drag = std::exchange(m_toolDrag, ToolDrag{});
    const int at = tool_sample_at(p.x);
    const int from = std::min(tool_sample_at(drag.start.x), at);
    const int to = std::max(tool_sample_at(drag.start.x), at);
    if (is(m_tool, trace_tool::zoom)) {
        const bool out = drag.out || has_flag(event.modifiers, Modifier::Alt);
        if (drag.moved && std::abs(p.x - drag.start.x) > kToolDrag) {
            zoom_box(drag.start.x, p.x, drag.start.y, p.y, out);
        } else {
            // A click zooms in twice about the sample, Alt+click out
            zoom_time(out ? 2.0 : 0.5, at);
        }
    } else if (is(m_tool, trace_tool::span)) {
        if (m_span && m_span->first > m_span->second) {
            std::swap(m_span->first, m_span->second);
        }
        if (!drag.moved) {
            // A click clears the span
            m_span.reset();
        }
        tool_changed();
    } else if (is(m_tool, trace_tool::annotate) || is(m_tool, trace_tool::bad) || is(m_tool, trace_tool::probe)) {
        if (drag.moved && to > from) {
            if (m_callbacks.tool_span_drawn) {
                m_callbacks.tool_span_drawn(m_tool, from, to, drag.row);
            }
        } else if (is(m_tool, trace_tool::bad)) {
            if (drag.row >= 0) {
                toggle_bad(drag.row);
            }
        } else if (is(m_tool, trace_tool::annotate)) {
            // A click selects the annotation under it
            m_selectedAnnotation = -1;
            const std::vector<TraceView::Annotation>& annotations = view().annotations();
            for (std::size_t i = 0; i < annotations.size(); ++i) {
                if (at >= annotations[i].start_sample && at <= annotations[i].end_sample) {
                    m_selectedAnnotation = static_cast<int>(i);
                }
            }
        } else if (m_callbacks.tool_clicked) {
            m_callbacks.tool_clicked(m_tool, at, drag.row);
        }
        tool_changed();
    } else if (is(m_tool, trace_tool::event)) {
        if (drag.event >= 0) {
            if (drag.moved && m_callbacks.event_moved) {
                m_callbacks.event_moved(drag.event, at);
            }
        } else if (!drag.moved && m_callbacks.tool_clicked) {
            m_selectedEvent = -1;
            m_callbacks.tool_clicked(m_tool, at, drag.row);
        }
        tool_changed();
    } else if (is(m_tool, trace_tool::measure)) {
        tool_changed();
    }
    return true;
}

//=============================================================================================================

bool TraceBrowserClient::key_tool(const KeyEvent& event)
{
    if (m_tool.empty() || is(m_tool, trace_tool::navigate)) {
        return false;
    }
    if (event.key == Key::Escape) {
        const bool any = m_span || m_cursors || m_selectedAnnotation >= 0 || m_selectedEvent >= 0 || m_toolDrag.active;
        m_span.reset();
        m_cursors.reset();
        m_selectedAnnotation = -1;
        m_selectedEvent = -1;
        m_toolDrag = ToolDrag{};
        if (any) {
            tool_changed();
        }
        return any;
    }
    if (event.key == Key::Delete || event.key == Key::Backspace) {
        if (is(m_tool, trace_tool::annotate) && m_selectedAnnotation >= 0 && m_callbacks.tool_deleted) {
            m_callbacks.tool_deleted(m_tool, std::exchange(m_selectedAnnotation, -1));
            tool_changed();
            return true;
        }
        if (is(m_tool, trace_tool::event) && m_selectedEvent >= 0 && m_callbacks.tool_deleted) {
            m_callbacks.tool_deleted(m_tool, std::exchange(m_selectedEvent, -1));
            tool_changed();
            return true;
        }
        if (is(m_tool, trace_tool::zoom) && event.key == Key::Backspace) {
            return zoom_back();
        }
    }
    return false;
}

//=============================================================================================================

std::vector<ToolReadout> TraceBrowserClient::tool_readout() const
{
    std::vector<ToolReadout> readout;
    if (m_order.source() == nullptr || view().sfreq() <= 0.0) {
        return readout;
    }
    const auto hover = [&]() {
        if (!m_toolHover) {
            return;
        }
        const int sample = tool_sample_at(m_toolHover->x);
        readout.push_back(ToolReadout{"t", std::format("{:.3f} s", tool_time_of(sample)), "Time under the pointer, from the first sample of the recording"});
        const int row = tool_row_at(m_toolHover->y);
        if (const std::optional<TraceSource::Channel> channel = row >= 0 ? m_order.channel(row) : std::nullopt) {
            readout.push_back(ToolReadout{"Channel", channel->name + (channel->bad ? " (bad)" : ""), channel->type_label});
            if (!is(m_tool, trace_tool::bad)) {
                readout.push_back(ToolReadout{"Value", format_trace_value(m_order.value_at(row, sample), trace_display_unit(channel->type_label)), "The value under the pointer"});
            }
        }
    };
    if (is(m_tool, trace_tool::navigate) || is(m_tool, trace_tool::zoom)) {
        const int first = first_visible_sample();
        readout.push_back(ToolReadout{"View", zoom_summary(), "The time, the channels at once and the amplitude against the scales: Fit (Ctrl+0) shows the view as it first was"});
        readout.push_back(ToolReadout{"Shown", std::format("{:.2f}\xE2\x80\x93{:.2f} s", tool_time_of(first), tool_time_of(first + visible_sample_count())), "The time window"});
    } else if (is(m_tool, trace_tool::span)) {
        if (m_span) {
            const int from = std::min(m_span->first, m_span->second);
            const int to = std::max(m_span->first, m_span->second);
            readout.push_back(ToolReadout{"From", std::format("{:.3f} s", tool_time_of(from)), ""});
            readout.push_back(ToolReadout{"To", std::format("{:.3f} s", tool_time_of(to)), ""});
            readout.push_back(ToolReadout{"Length", format_trace_duration(static_cast<double>(to - from) / view().sfreq()), std::format("{} samples", to - from + 1)});
        }
    } else if (is(m_tool, trace_tool::measure)) {
        if (const std::optional<TraceMeasurement> m = measurement()) {
            readout.push_back(ToolReadout{"Channel", m->channel, ""});
            readout.push_back(ToolReadout{"\xCE\x94t", format_trace_duration(m->dt), "Time from cursor A to cursor B"});
            if (m->dt != 0.0) {
                readout.push_back(ToolReadout{"1/\xCE\x94t", std::format("{:.4g} Hz", 1.0 / std::abs(m->dt)), "The frequency of a period of \xCE\x94t"});
            }
            readout.push_back(ToolReadout{"\xCE\x94"
                                          "A",
                                          format_trace_value(m->value_second - m->value_first, m->unit), "Value at B minus value at A"});
            readout.push_back(ToolReadout{"Peak-to-peak", format_trace_value(m->peak_to_peak, m->unit), "Largest minus smallest value from A to B"});
            readout.push_back(ToolReadout{"RMS", format_trace_value(m->rms, m->unit), "Root mean square of the samples from A to B"});
        } else {
            hover();
        }
    } else {
        hover();
        if (is(m_tool, trace_tool::event) && m_selectedEvent >= 0 && m_selectedEvent < static_cast<int>(m_trace.markers().events().size())) {
            const TraceMarkers::Event& e = m_trace.markers().events()[static_cast<std::size_t>(m_selectedEvent)];
            readout.insert(readout.begin(), ToolReadout{"Event", std::format("{} at {:.3f} s", e.label.empty() ? std::to_string(e.type) : e.label, tool_time_of(e.sample)), "Selected: Delete removes it, a drag moves it"});
        }
        if (is(m_tool, trace_tool::annotate) && m_selectedAnnotation >= 0 && m_selectedAnnotation < static_cast<int>(view().annotations().size())) {
            const TraceView::Annotation& a = view().annotations()[static_cast<std::size_t>(m_selectedAnnotation)];
            readout.insert(readout.begin(),
                           ToolReadout{"Annotation", std::format("{} ({})", a.label, format_trace_duration(static_cast<double>(a.end_sample - a.start_sample) / view().sfreq())),
                                       "Selected: Delete removes it, its edges resize it"});
        }
    }
    return readout;
}

//=============================================================================================================

void TraceBrowserClient::draw_tool(Canvas& canvas) const
{
    const Rect& r = m_layout.traces;
    canvas.translate(r.x, r.y);
    const double h = r.height;
    Pen none;
    none.style = LineStyle::None;
    const auto band = [&](double x0, double x1, Color fill, Color edge) {
        const double left = std::min(x0, x1);
        const double right = std::max(x0, x1);
        canvas.set_pen(none);
        canvas.set_brush(Brush::solid(fill));
        canvas.draw_rect(Rect{left, 0.0, right - left, h});
        canvas.set_pen(Pen{edge, 1.5});
        canvas.draw_line({left, 0.0}, {left, h});
        canvas.draw_line({right, 0.0}, {right, h});
    };
    const int rows = std::max(1, view().visible_rows());
    const double lane = h / rows;
    const auto row_band = [&](int row, Color fill) {
        if (row < view().first_visible_channel() || row >= view().first_visible_channel() + rows) {
            return;
        }
        canvas.set_pen(none);
        canvas.set_brush(Brush::solid(fill));
        canvas.draw_rect(Rect{0.0, (row - view().first_visible_channel()) * lane, r.width, lane});
    };

    if (is(m_tool, trace_tool::zoom) && m_toolDrag.active && m_toolDrag.moved) {
        const Rect box{std::min(m_toolDrag.start.x, m_toolDrag.current.x), std::min(m_toolDrag.start.y, m_toolDrag.current.y), std::abs(m_toolDrag.current.x - m_toolDrag.start.x),
                       std::abs(m_toolDrag.current.y - m_toolDrag.start.y)};
        canvas.set_pen(Pen{kAccent, 1.5});
        canvas.set_brush(Brush::solid(alpha(kAccent, 28)));
        canvas.draw_rect(box);
    }
    if (is(m_tool, trace_tool::span) && m_span) {
        const double x0 = tool_x_of(m_span->first);
        const double x1 = tool_x_of(m_span->second);
        band(x0, x1, alpha(kAccent, 36), kAccent);
        for (const double x : {x0, x1}) {
            canvas.set_pen(none);
            canvas.set_brush(Brush::solid(kAccent));
            canvas.draw_rounded_rect(Rect{x - 3.0, h / 2.0 - 12.0, 6.0, 24.0}, 3.0, 3.0);
        }
        chip(canvas, {(x0 + x1) / 2.0, 6.0}, format_trace_duration(std::abs(m_span->second - m_span->first) / std::max(1.0, view().sfreq())), kAccent);
    }
    if ((is(m_tool, trace_tool::annotate) || is(m_tool, trace_tool::bad) || is(m_tool, trace_tool::probe)) && m_toolDrag.active && m_toolDrag.moved) {
        Color color = is(m_tool, trace_tool::probe) ? kAccent : kBad;
        if (is(m_tool, trace_tool::annotate) && m_toolOptions != nullptr) {
            const std::string hex = m_toolOptions->get<std::string>("color");
            if (hex.size() >= 7 && hex[0] == '#') {
                color = Color{static_cast<std::uint8_t>(std::stoi(hex.substr(1, 2), nullptr, 16)), static_cast<std::uint8_t>(std::stoi(hex.substr(3, 2), nullptr, 16)),
                              static_cast<std::uint8_t>(std::stoi(hex.substr(5, 2), nullptr, 16))};
            }
        }
        band(m_toolDrag.start.x, m_toolDrag.current.x, alpha(color, 40), color);
        std::string label = is(m_tool, trace_tool::probe) ? std::string("Spectrum") : std::string();
        if (m_toolOptions != nullptr && is(m_tool, trace_tool::annotate)) {
            label = annotation_description(*m_toolOptions);
        } else if (m_toolOptions != nullptr && is(m_tool, trace_tool::bad)) {
            label = m_toolOptions->get<std::string>("label");
        }
        chip(canvas, {(m_toolDrag.start.x + m_toolDrag.current.x) / 2.0, 6.0}, label, color);
    }
    if (is(m_tool, trace_tool::annotate) && m_selectedAnnotation >= 0 && m_selectedAnnotation < static_cast<int>(view().annotations().size())) {
        const TraceView::Annotation& a = view().annotations()[static_cast<std::size_t>(m_selectedAnnotation)];
        const double x0 = tool_x_of(a.start_sample);
        const double x1 = tool_x_of(a.end_sample);
        canvas.set_pen(Pen{kAccent, 2.0});
        canvas.set_brush(Brush{});
        canvas.draw_rect(Rect{x0, 1.0, x1 - x0, h - 2.0});
    }
    if (is(m_tool, trace_tool::event)) {
        const std::vector<TraceMarkers::Event>& events = m_trace.markers().events();
        if (m_selectedEvent >= 0 && m_selectedEvent < static_cast<int>(events.size())) {
            const double x = tool_x_of(events[static_cast<std::size_t>(m_selectedEvent)].sample);
            canvas.set_pen(Pen{kAccent, 3.0});
            canvas.draw_line({x, 0.0}, {x, h});
        }
        if (m_toolDrag.active && m_toolDrag.event >= 0 && m_toolDrag.moved) {
            Pen dashed{kAccent, 1.5};
            dashed.style = LineStyle::Dash;
            canvas.set_pen(dashed);
            canvas.draw_line({m_toolDrag.current.x, 0.0}, {m_toolDrag.current.x, h});
        }
    }
    if (is(m_tool, trace_tool::measure) && m_cursors) {
        row_band(m_measureRow, alpha(kAccent, 22));
        const double xa = tool_x_of(m_cursors->first);
        const double xb = tool_x_of(m_cursors->second);
        canvas.set_pen(Pen{kAccent, 1.5});
        canvas.draw_line({xa, 0.0}, {xa, h});
        chip(canvas, {xa, 4.0}, "A", kAccent);
        if (m_cursors->second != m_cursors->first) {
            canvas.set_pen(Pen{kSecond, 1.5});
            canvas.draw_line({xb, 0.0}, {xb, h});
            chip(canvas, {xb, 4.0}, "B", kSecond);
            // The span between the cursors on the measured channel
            const double y = (m_measureRow - view().first_visible_channel() + 0.5) * lane;
            if (y > 0.0 && y < h) {
                Pen bracket{alpha(kAccent, 200), 1.0};
                bracket.style = LineStyle::Dash;
                canvas.set_pen(bracket);
                canvas.draw_line({xa, y}, {xb, y});
            }
            if (const std::optional<TraceMeasurement> m = measurement()) {
                chip(canvas, {(xa + xb) / 2.0, 24.0}, "\xCE\x94t " + format_trace_duration(m->dt), alpha(Color{40, 40, 48}, 220));
            }
        }
    }
    if (is(m_tool, trace_tool::probe) && m_toolHover && !m_toolDrag.active) {
        Pen dashed{alpha(kAccent, 200), 1.0};
        dashed.style = LineStyle::Dash;
        canvas.set_pen(dashed);
        canvas.draw_line({m_toolHover->x, 0.0}, {m_toolHover->x, h});
        row_band(tool_row_at(m_toolHover->y), alpha(kAccent, 18));
    }
    canvas.translate(-r.x, -r.y);
}

//=============================================================================================================

std::expected<JSONValue, std::string> TraceBrowserClient::apply_tool(const std::string& tool, const JSONObject& params)
{
    if (const std::string reason = tool_unavailable(tool); !reason.empty()) {
        return std::unexpected(reason);
    }
    const auto sample_of = [this, &params](const char* key) -> std::optional<int> {
        if (!params[key].is_number()) {
            return std::nullopt;
        }
        return tool_sample_of(params[key].to_double());
    };
    const auto row_of = [this, &params]() -> std::expected<int, std::string> {
        const std::string channel = params["channel"].to_std_string();
        const int row = tool_row_of(channel);
        if (row < 0) {
            return std::unexpected(channel.empty() ? std::string("needs a channel") : "no channel '" + channel + "' among the traces shown");
        }
        return row;
    };
    const std::optional<int> t0 = sample_of("t0");
    const std::optional<int> t1 = sample_of("t1");
    if (is(tool, trace_tool::zoom)) {
        const auto zoomed = [this](std::optional<bool> back = std::nullopt) {
            JSONObject result{{"first_sample", first_visible_sample()},
                              {"samples", visible_sample_count()},
                              {"seconds", view().sfreq() > 0.0 ? visible_sample_count() / view().sfreq() : 0.0},
                              {"rows", view().visible_channel_count()},
                              {"amplitude", m_amplitudeZoom},
                              {"view", zoom_summary()}};
            if (back) {
                result.insert("back", *back);
            }
            return JSONValue(result);
        };
        if (params["back"].to_bool(false)) {
            return zoomed(zoom_back());
        }
        for (const char* action : {"fit", "in", "out"}) {
            if (params[action].to_bool(false)) {
                static_cast<void>(tool_action(tool, action));
                return zoomed();
            }
        }
        const bool rows = params["rows"].is_number();
        const bool amplitude = params["amplitude"].is_number();
        if (rows || amplitude) {
            push_zoom();
            if (rows) {
                set_rows_per_page(std::clamp(static_cast<int>(params["rows"].to_integer()), 0, std::max(m_order.channel_count(), 1)));
            }
            if (amplitude && params["amplitude"].to_double() > 0.0) {
                apply_amplitude(params["amplitude"].to_double());
            }
            tool_changed();
            if (!t0 && !t1) {
                return zoomed();
            }
        }
        if (!t0 || !t1 || *t1 <= *t0) {
            return std::unexpected("needs t0 < t1 in seconds; or rows (0: as many as fit) and amplitude (×); or in, out, fit or back");
        }
        if (!rows && !amplitude) {
            push_zoom();
        }
        show_window(*t0, *t1 - *t0);
        tool_changed();
        return zoomed();
    }
    if (is(tool, trace_tool::span)) {
        if (params["clear"].to_bool(false)) {
            clear_tool_span();
            return JSONValue(JSONObject{{"span", JSONValue()}});
        }
        if (!t0 || !t1 || *t1 <= *t0) {
            return std::unexpected("needs t0 < t1 in seconds, or clear");
        }
        m_span = std::pair{*t0, *t1};
        tool_changed();
        // An action of the context bar on the span, as its button does
        if (const std::string action = params["action"].to_std_string(); !action.empty()) {
            if (m_toolOptions == nullptr || !is(m_tool, trace_tool::span) || m_toolOptions->field(action) == nullptr ||
                m_toolOptions->field(action)->kind != SettingField::Kind::Action) {
                return std::unexpected("no action '" + action + "' of the span here: choose the span tool first (ui.tool.select), ui.tool.list lists its actions");
            }
            m_toolOptions->trigger(action);
        }
        return JSONValue(JSONObject{{"first_sample", *t0}, {"last_sample", *t1}, {"t0", tool_time_of(*t0)}, {"t1", tool_time_of(*t1)}});
    }
    if (is(tool, trace_tool::measure)) {
        const std::expected<int, std::string> row = row_of();
        if (!row) {
            return std::unexpected(row.error());
        }
        if (!t0 || !t1) {
            return std::unexpected("needs t0 and t1 in seconds");
        }
        m_cursors = std::pair{*t0, *t1};
        m_measureRow = *row;
        const std::optional<TraceMeasurement> m = measurement();
        if (!m) {
            return std::unexpected("the traces hold no samples at t0 or t1");
        }
        tool_changed();
        const double f = m->unit.factor;
        JSONObject result{{"channel", m->channel},
                          {"unit", m->unit.unit},
                          {"first_sample", m->first},
                          {"second_sample", m->second},
                          {"dt", m->dt},
                          {"delta", (m->value_second - m->value_first) * f},
                          {"peak_to_peak", m->peak_to_peak * f},
                          {"rms", m->rms * f}};
        if (m->dt != 0.0) {
            result.insert("frequency", 1.0 / std::abs(m->dt));
        }
        return JSONValue(result);
    }
    if (is(tool, trace_tool::probe)) {
        const std::optional<int> t = sample_of("t");
        const std::expected<int, std::string> row = row_of();
        if (!t || !row) {
            return std::unexpected("needs t in seconds and a channel");
        }
        const std::optional<TraceSource::Channel> channel = m_order.channel(*row);
        const TraceDisplayUnit unit = trace_display_unit(channel->type_label);
        if (params["topomap"].to_bool(false) && m_callbacks.tool_clicked) {
            m_callbacks.tool_clicked(tool, *t, *row);
        }
        return JSONValue(JSONObject{{"channel", channel->name}, {"sample", *t}, {"value", m_order.value_at(*row, *t) * unit.factor}, {"unit", unit.unit}});
    }
    if (is(tool, trace_tool::annotate) || (is(tool, trace_tool::bad) && t0)) {
        if (!t0 || !t1 || *t1 <= *t0) {
            return std::unexpected("needs t0 < t1 in seconds");
        }
        m_callbacks.tool_span_drawn(tool, *t0, *t1, -1);
        return JSONValue(JSONObject{{"first_sample", *t0}, {"last_sample", *t1}});
    }
    if (is(tool, trace_tool::bad)) {
        const std::expected<int, std::string> row = row_of();
        if (!row) {
            return std::unexpected(row.error() + ", or t0 and t1 of a bad span");
        }
        const bool bad = m_order.channel(*row)->bad;
        toggle_bad(*row);
        return JSONValue(JSONObject{{"channel", params["channel"].to_std_string()}, {"bad", !bad}});
    }
    if (is(tool, trace_tool::event)) {
        const std::optional<int> t = sample_of("t");
        const int index = params["index"].to_int(-1);
        const int count = static_cast<int>(m_trace.markers().events().size());
        if (index >= 0 && index >= count) {
            return std::unexpected(std::format("no event {} ({} events)", index, count));
        }
        if (index >= 0 && params["remove"].to_bool(false)) {
            if (!m_callbacks.tool_deleted) {
                return std::unexpected("this view cannot remove events");
            }
            m_callbacks.tool_deleted(tool, index);
            return JSONValue(JSONObject{{"removed", index}});
        }
        if (!t) {
            return std::unexpected("needs t in seconds (and index to move an event)");
        }
        if (index >= 0) {
            if (!m_callbacks.event_moved) {
                return std::unexpected("this view cannot move events");
            }
            m_callbacks.event_moved(index, *t);
            return JSONValue(JSONObject{{"moved", index}, {"sample", *t}});
        }
        m_callbacks.tool_clicked(tool, *t, -1);
        return JSONValue(JSONObject{{"added", *t}});
    }
    return std::unexpected("the traces take no parameters for '" + tool + "'");
}
