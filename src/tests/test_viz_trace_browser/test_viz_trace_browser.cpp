//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_trace_browser.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests the toolkit-free raw-data browser: layout, hit-testing, scroll bars, ruler ticks, channel order
 *           and TraceBrowserClient's input routing and frames, without Qt.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/scene_golden.h"
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/base/json.h>
#include <mne/viz/host/trace_browser_client.h>
#include <mne/viz/host/trace_tools.h>
#include <mne/viz/workbench/tool_registry.h>
#include <mne/viz/views/trace_browser.h>
#include <mne/viz/views/trace_buffer.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <format>
#include <functional>
#include <numbers>
#include <optional>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

int g_failures = 0;

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

bool near(double a, double b, double tolerance = 1e-6)
{
    return std::abs(a - b) <= tolerance;
}

bool same(const Rect& a, const Rect& b)
{
    return near(a.x, b.x) && near(a.y, b.y) && near(a.width, b.width) && near(a.height, b.height);
}

/** Five channels A to E with constant values: C is bad, E is derived. */
class TestSource : public TraceSource
{
public:
    int channel_count() const override
    {
        return 5;
    }

    std::optional<Channel> channel(int index) const override
    {
        static constexpr std::array<const char*, 5> kTypes = {"EEG", "MEG grad", "EEG", "MEG mag", "STIM"};
        if (index < 0 || index >= 5) {
            return std::nullopt;
        }
        return Channel{std::string(1, static_cast<char>('A' + index)), kTypes[static_cast<std::size_t>(index)], 1.f, Color{}, index == 2};
    }

    float value_at(int index, int /*sample*/) const override
    {
        return 2.f + static_cast<float>(index);
    }

    int sample_count() const override
    {
        return 100;
    }

    bool is_virtual(int index) const override
    {
        return index == 4;
    }
};

/** A recording of @p channels channels and 5 s at 1 kHz: EEG and MEG types, channel 2 bad. */
void fill_buffer(TraceBuffer& buffer, int channels)
{
    std::vector<TraceBuffer::ChannelSpec> specs;
    specs.reserve(static_cast<std::size_t>(channels));
    for (int ch = 0; ch < channels; ++ch) {
        TraceBuffer::ChannelSpec spec;
        spec.name = "C" + std::to_string(ch);
        spec.type_label = ch % 3 == 1 ? "MEG grad" : "EEG";
        spec.color = ch % 3 == 1 ? Color{30, 60, 160} : Color{170, 55, 10};
        spec.default_scale = 1.f;
        spec.bad = ch == 2;
        specs.push_back(std::move(spec));
    }
    buffer.set_channels(std::move(specs));
    buffer.set_sample_rate(1000.f);
    buffer.set_capacity(10000);
    Eigen::MatrixXd data(channels, 5000);
    for (int ch = 0; ch < channels; ++ch) {
        for (int s = 0; s < 5000; ++s) {
            data(ch, s) = 0.4 * std::sin(2.0 * std::numbers::pi * (3.0 + ch) * s / 1000.0);
        }
    }
    buffer.set_data(data, 0);
}

PointerEvent pointer(PointerEvent::Type type, double x, double y, MouseButton button = MouseButton::Left,
                     Modifier modifiers = Modifier::None)
{
    PointerEvent event;
    event.type = type;
    event.x = x;
    event.y = y;
    event.button = type == PointerEvent::Type::Move ? MouseButton::None : button;
    event.modifiers = modifiers;
    const bool held = type == PointerEvent::Type::Press || type == PointerEvent::Type::DoubleClick || type == PointerEvent::Type::Move;
    event.buttons = held ? button_flag(button) : MouseButtons::None;
    return event;
}

void click(TraceBrowserClient& client, double x, double y, MouseButton button = MouseButton::Left)
{
    client.handle_pointer(pointer(PointerEvent::Type::Press, x, y, button));
    client.handle_pointer(pointer(PointerEvent::Type::Release, x, y, button));
}

void drag(TraceBrowserClient& client, double x0, double y0, double x1, double y1, Modifier modifiers = Modifier::None)
{
    client.handle_pointer(pointer(PointerEvent::Type::Press, x0, y0, MouseButton::Left, modifiers));
    client.handle_pointer(pointer(PointerEvent::Type::Move, (x0 + x1) / 2.0, (y0 + y1) / 2.0, MouseButton::Left, modifiers));
    client.handle_pointer(pointer(PointerEvent::Type::Move, x1, y1, MouseButton::Left, modifiers));
    client.handle_pointer(pointer(PointerEvent::Type::Release, x1, y1, MouseButton::Left, modifiers));
}

KeyEvent character(char32_t c, Modifier modifiers = Modifier::None)
{
    KeyEvent key;
    key.key = Key::Character;
    key.character = c;
    key.modifiers = modifiers;
    return key;
}

RenderSurfaceSize surface_size(int width, int height)
{
    RenderSurfaceSize size;
    size.width = width;
    size.height = height;
    size.pixel_width = width;
    size.pixel_height = height;
    return size;
}

//=============================================================================================================
// TESTS
//=============================================================================================================

void test_layout()
{
    const TraceBrowserMetrics metrics;
    const TraceBrowserLayout layout = TraceBrowserLayout::compute(800, 600, metrics, true);
    CHECK(same(layout.header, {0, 0, 120, 44}));
    CHECK(same(layout.ruler, {120, 0, 666, 44}));
    CHECK(same(layout.corner, {786, 0, 14, 44}));
    CHECK(same(layout.labels, {0, 44, 120, 494}));
    CHECK(same(layout.traces, {120, 44, 666, 494}));
    CHECK(same(layout.channel_scrollbar, {786, 44, 14, 494}));
    CHECK(same(layout.overview, {0, 538, 800, 48}));
    CHECK(same(layout.time_scrollbar, {0, 586, 756, 14}));
    CHECK(same(layout.scroll_mode_button, {756, 586, 44, 14}));

    CHECK(layout.hit_test(300, 300) == TraceBrowserPart::Traces);
    CHECK(layout.hit_test(10, 300) == TraceBrowserPart::Labels);
    CHECK(layout.hit_test(10, 10) == TraceBrowserPart::Header);
    CHECK(layout.hit_test(300, 10) == TraceBrowserPart::Ruler);
    CHECK(layout.hit_test(790, 10) == TraceBrowserPart::Corner);
    CHECK(layout.hit_test(790, 300) == TraceBrowserPart::ChannelScrollBar);
    CHECK(layout.hit_test(300, 560) == TraceBrowserPart::Overview);
    CHECK(layout.hit_test(300, 590) == TraceBrowserPart::TimeScrollBar);
    CHECK(layout.hit_test(780, 590) == TraceBrowserPart::ScrollModeButton);
    // Shared edges belong to one part: the left and top edges of the traces are theirs
    CHECK(layout.hit_test(120, 44) == TraceBrowserPart::Traces);
    CHECK(layout.hit_test(119.9, 44) == TraceBrowserPart::Labels);
    CHECK(layout.hit_test(-1, 0) == TraceBrowserPart::None && layout.hit_test(800, 300) == TraceBrowserPart::None);
    CHECK(same(layout.rect_of(TraceBrowserPart::Overview), layout.overview) && layout.rect_of(TraceBrowserPart::None).empty());

    // Without the overview bar the traces take its height
    const TraceBrowserLayout hidden = TraceBrowserLayout::compute(800, 600, metrics, false);
    CHECK(hidden.overview.empty() && near(hidden.traces.height, 542));
    CHECK(hidden.hit_test(300, 560) == TraceBrowserPart::Traces);

    // A window smaller than the fixed parts leaves the traces empty, never negative
    const TraceBrowserLayout tiny = TraceBrowserLayout::compute(50, 30, metrics, true);
    CHECK(tiny.traces.width == 0.0 && tiny.traces.height == 0.0 && tiny.labels.width == 50.0);
    CHECK(tiny.time_scrollbar.height >= 0.0 && tiny.overview.height >= 0.0);
}

//=============================================================================================================

void test_scrollbar()
{
    TraceScrollBar bar;
    bar.maximum = 900.0;
    bar.page = 100.0;
    bar.value = 450.0;
    const Rect track{0, 0, 200, 14};
    // The thumb shows a tenth of the content, at the middle of the free track
    CHECK(same(bar.thumb(track), {90, 0, 20, 14}));
    CHECK(near(bar.value_at(track, 90), 450) && near(bar.value_at(track, 0), 0) && near(bar.value_at(track, 500), 900));
    CHECK(bar.hit(track, 95, 5) == TraceScrollBar::Hit::Thumb && bar.hit(track, 10, 5) == TraceScrollBar::Hit::Before);
    CHECK(bar.hit(track, 150, 5) == TraceScrollBar::Hit::After && bar.hit(track, 300, 5) == TraceScrollBar::Hit::None);
    CHECK(near(bar.clamp(-5), 0) && near(bar.clamp(1000), 900));

    // Vertical, everything visible: the thumb fills the track
    TraceScrollBar channels;
    channels.vertical = true;
    channels.page = 12.0;
    CHECK(same(channels.thumb({0, 10, 14, 300}), {0, 10, 14, 300}));
    CHECK(near(channels.value_at({0, 10, 14, 300}, 100), 0));

    // A long range keeps the thumb grabbable
    TraceScrollBar longBar;
    longBar.maximum = 100000.0;
    longBar.page = 1.0;
    longBar.value = 100000.0;
    const Rect thumb = longBar.thumb(track);
    CHECK(near(thumb.width, TraceScrollBar::kMinThumb) && near(thumb.right(), 200));
}

//=============================================================================================================

void test_ruler_ticks()
{
    CHECK(near(trace_ruler_interval(10.0, 1000.0), 1.0));
    CHECK(near(trace_ruler_interval(1.0, 1000.0), 0.1));
    CHECK(near(trace_ruler_interval(1000.0, 1000.0), 60.0));
    CHECK(trace_ruler_interval(0.0, 1000.0) == 0.0 && trace_ruler_interval(1.0, 0.0) == 0.0);

    // 1 s majors 100 px apart, minors every 20 px
    const std::vector<TraceRulerTick> ticks = trace_ruler_ticks(0.0, 10.0, 1000.0, 0, 400.0, TraceTimeFormat::Seconds);
    CHECK(ticks.size() == 21);
    int majors = 0;
    for (const TraceRulerTick& tick : ticks) {
        majors += tick.major ? 1 : 0;
    }
    CHECK(majors == 5);
    CHECK(ticks.size() > 5 && ticks[5].major && near(ticks[5].x, 100.0) && ticks[5].label == "1.0 s");
    CHECK(ticks.size() > 1 && !ticks[1].major && near(ticks[1].x, 20.0) && ticks[1].label.empty());

    const std::vector<TraceRulerTick> clock = trace_ruler_ticks(0.0, 10.0, 1000.0, 0, 400.0, TraceTimeFormat::Clock);
    CHECK(clock.size() > 5 && clock[5].label == "00:01.000");
    // Samples are absolute; ticks count from the first file sample, also after scrolling
    bool found = false;
    for (const TraceRulerTick& tick : trace_ruler_ticks(1250.0, 10.0, 1000.0, 500, 400.0, TraceTimeFormat::Samples)) {
        if (tick.major && near(tick.x, 25.0)) {
            found = tick.label == "1500";
        }
    }
    CHECK(found);

    CHECK(format_trace_time(0.5) == "0.50 s");
    CHECK(format_trace_time(5.0) == "5.0 s");
    CHECK(format_trace_time(12.4) == "12 s");
    CHECK(format_trace_time(75.3) == "1:15.3");
    CHECK(format_trace_time(3725.0) == "1:02:05");
    CHECK(format_trace_time(0.0042) == "4.2 ms");
    CHECK(format_trace_time(-1.0) == "0 s");
    CHECK(format_trace_time(0.0) == "0 s");
    CHECK(format_trace_time(125.5, TraceTimeFormat::Clock) == "02:05.500");
}

//=============================================================================================================

void test_channel_order()
{
    const TestSource source;
    TraceChannelOrder order;
    CHECK(order.channel_count() == 0 && !order.channel(0));
    order.set_source(&source);
    CHECK((order.rows() == std::vector<int>{0, 1, 2, 3, 4}));
    order.set_hide_bad(true);
    CHECK((order.rows() == std::vector<int>{0, 1, 3, 4}));
    CHECK(order.channel(2)->name == "D" && order.actual(2) == 3 && order.row_of(3) == 2 && order.row_of(2) == -1);
    CHECK(near(order.value_at(2, 0), 5.0) && near(order.rms(2, 0, 100), 5.0) && order.is_virtual(3) && order.sample_count() == 100);

    // The filter keeps derived channels
    order.set_hide_bad(false);
    order.set_filter({"A", "D"});
    CHECK((order.rows() == std::vector<int>{0, 3, 4}));
    order.set_filter({});

    // Sorting by type: MEG grad, MEG mag, EEG, then STIM
    order.sort_by_type();
    CHECK((order.order() == std::vector<int>{1, 3, 0, 2, 4}));
    order.set_order({});

    // Dragging down drops after the target, dragging up before it
    CHECK(order.move(0, 2));
    CHECK((order.order() == std::vector<int>{1, 2, 0, 3, 4}));
    CHECK(order.move(3, 1));
    CHECK((order.order() == std::vector<int>{1, 3, 2, 0, 4}));
    CHECK(!order.move(1, 1) && !order.move(0, 7));

    // Hidden channels keep their place in the order
    order.set_order({});
    order.set_hide_bad(true);
    CHECK(order.move(0, 2));
    CHECK((order.order() == std::vector<int>{1, 2, 3, 0, 4}));
    CHECK((order.rows() == std::vector<int>{1, 3, 0, 4}));

    // Refresh reports changed rows only
    CHECK(!order.refresh());
    order.set_source(nullptr);
    CHECK(order.rows().empty() && !order.refresh());
}

//=============================================================================================================

void test_client_mapping()
{
    TraceBuffer buffer;
    fill_buffer(buffer, 8);
    TraceBrowserClient client;
    client.set_source(&buffer);
    client.set_label_width(120.0);
    client.set_sfreq(1000.0);
    client.set_window_seconds(2.0);
    client.resize(surface_size(800, 600));
    CHECK(same(client.trace_rect(), {120, 44, 666, 494}));
    CHECK(client.view().view_width() == 666 && client.view().view_height() == 494);
    const double spp = 2000.0 / 666.0;
    CHECK(near(client.view().samples_per_pixel(), spp));
    CHECK(client.x_to_sample(220) == static_cast<int>(std::lround(100 * spp)));
    CHECK(client.sample_to_x(client.x_to_sample(220)) == 220);
    CHECK(client.sample_to_x(-100) == 120 && client.x_to_sample(0) == 0);

    // Zoom halves the window; the overview bar's height goes to the traces
    client.set_zoom(2.0);
    CHECK(near(client.view().samples_per_pixel(), spp / 2.0));
    client.set_zoom(1.0);
    client.set_overview_visible(false);
    CHECK(client.view().view_height() == 542 && client.layout().overview.empty());
    client.set_overview_visible(true);

    // Hidden bad channels and filters change the rows the view scrolls through
    CHECK(client.view().total_channels() == 8);
    client.set_hide_bad_channels(true);
    CHECK(client.view().total_channels() == 7 && client.channels().actual(2) == 3);
    client.set_channel_filter({"C0", "C5"});
    CHECK(client.view().total_channels() == 2);
    client.set_channel_filter({});
    client.set_hide_bad_channels(false);
    client.sort_channels_by_type();
    CHECK(client.channels().channel(0)->type_label == "MEG grad");
    client.reset_channel_order();
    CHECK(client.channel_order().empty());

    // A bad flag set in the source is seen after data_changed()
    client.set_hide_bad_channels(true);
    buffer.set_channel_bad(0, true);
    client.data_changed();
    CHECK(client.view().total_channels() == 6 && client.channels().actual(0) == 1);
}

//=============================================================================================================

void test_client_pointer()
{
    TraceBuffer buffer;
    fill_buffer(buffer, 8);
    TraceBrowserClient client;
    client.set_source(&buffer);
    client.set_label_width(120.0);
    client.set_sfreq(1000.0);
    client.set_window_seconds(2.0);
    client.resize(surface_size(800, 600));
    client.set_rows_per_page(4);

    int clicked = -1;
    std::vector<std::pair<int, bool>> badToggles;
    std::vector<int> order;
    int offset = -1;
    TraceBrowserClient::RulerMenu menu;
    std::vector<std::pair<TraceBrowserClient::Toggle, bool>> toggles;
    TraceBrowserClient::Callbacks callbacks;
    callbacks.sample_clicked = [&](int sample) {
        clicked = sample;
    };
    callbacks.channel_bad_toggled = [&](int channel, bool bad) {
        badToggles.emplace_back(channel, bad);
    };
    callbacks.channel_order_changed = [&](const std::vector<int>& newOrder) {
        order = newOrder;
    };
    callbacks.channel_offset_changed = [&](int first) {
        offset = first;
    };
    callbacks.ruler_menu_requested = [&](const TraceBrowserClient::RulerMenu& request) {
        menu = request;
    };
    callbacks.toggled = [&](TraceBrowserClient::Toggle toggle, bool on) {
        toggles.emplace_back(toggle, on);
    };
    client.set_callbacks(std::move(callbacks));

    const TraceBrowserLayout layout = client.layout();
    const double lane = layout.labels.height / 4.0;
    const double spp = client.view().samples_per_pixel();

    // A click on the traces reports the sample under it, in trace coordinates
    click(client, 170, 100);
    CHECK(std::abs(clicked - static_cast<int>(50 * spp)) <= 1);

    // A click on a label asks to toggle its channel; the double click that follows does not toggle again
    click(client, 60, layout.labels.y + lane * 1.5);
    CHECK(badToggles.size() == 1 && badToggles[0] == std::make_pair(1, true));
    client.handle_pointer(pointer(PointerEvent::Type::DoubleClick, 60, layout.labels.y + lane * 1.5));
    client.handle_pointer(pointer(PointerEvent::Type::Release, 60, layout.labels.y + lane * 1.5));
    CHECK(badToggles.size() == 1);
    click(client, 60, layout.labels.y + lane * 2.5);
    CHECK(badToggles.size() == 2 && badToggles[1] == std::make_pair(2, false));
    CHECK(client.label_row_at(layout.labels.y + lane * 3.5) == 3 && client.label_row_at(layout.labels.y - 1) == -1);

    // Dragging a label up scrolls to later channels, one row per lane
    drag(client, 60, 300, 60, 300 - 2 * lane - 1);
    CHECK(client.view().first_visible_channel() == 2 && offset == 2);
    drag(client, 60, 100, 60, 100 + 5 * lane);
    CHECK(client.view().first_visible_channel() == 0);
    CHECK(badToggles.size() == 2);

    // Shift-dragging a label (or dragging its colour strip) moves its channel to the row it is dropped on
    drag(client, 60, layout.labels.y + lane * 0.5, 60, layout.labels.y + lane * 2.5, Modifier::Shift);
    CHECK((order == std::vector<int>{1, 2, 0, 3, 4, 5, 6, 7}));
    CHECK(client.channels().actual(2) == 0 && client.view().first_visible_channel() == 0);
    drag(client, 4, layout.labels.y + lane * 3.5, 4, layout.labels.y + lane * 0.2);
    CHECK((order == std::vector<int>{3, 1, 2, 0, 4, 5, 6, 7}));
    CHECK(badToggles.size() == 2);
    client.reset_channel_order();

    // The channel scroll bar: the wheel steps one row, the track pages
    WheelEvent wheel;
    wheel.x = 790;
    wheel.y = 300;
    wheel.angle_delta_y = -120;
    CHECK(client.handle_wheel(wheel) && client.view().first_visible_channel() == 1);
    click(client, 790, layout.channel_scrollbar.bottom() - 2);
    CHECK(client.view().first_visible_channel() == 4);

    // Dragging the time scroll bar's thumb maps the track to the scrollable range
    client.view().set_scroll_sample(0.0);
    const double visible = client.visible_sample_count();
    const double thumbLength = layout.time_scrollbar.width * visible / 5000.0;
    const double free = layout.time_scrollbar.width - thumbLength;
    drag(client, thumbLength / 2.0, layout.time_scrollbar.y + 7, thumbLength / 2.0 + free / 2.0, layout.time_scrollbar.y + 7);
    CHECK(std::abs(client.view().scroll_sample() - (5000.0 - visible) / 2.0) < 2.0);

    // A click on the overview bar scrolls the clicked time to the centre, animated
    client.view().set_scroll_sample(0.0);
    click(client, layout.overview.x + layout.overview.width * 0.5, layout.overview.y + 10);
    CHECK(client.view().scroll_animation_running() && std::abs(client.view().scroll_target() - (2500.0 - visible / 2.0)) < 1.0);
    client.tick(1000);
    CHECK(std::abs(client.view().scroll_sample() - (2500.0 - visible / 2.0)) < 1.0);

    // The wheel over the ruler scrolls time even in channel mode
    const double before = client.view().scroll_sample();
    wheel.x = 300;
    wheel.y = 10;
    CHECK(client.handle_wheel(wheel) && client.view().scroll_target() > before);
    client.tick(2000);

    // A right click on the ruler asks for its menu, with the nearest reference mark
    client.view().set_scroll_sample(0.0);
    client.set_reference_markers({{1000, Color{200, 0, 0}, "M1"}});
    const double markX = layout.ruler.x + 1000.0 / spp;
    click(client, markX + 3, 20, MouseButton::Right);
    CHECK(menu.marker_count == 1 && menu.nearest_marker == 0 && std::abs(menu.sample - static_cast<int>(1000 + 3 * spp)) <= 1);
    click(client, markX + 40, 20, MouseButton::Right);
    CHECK(menu.nearest_marker == -1);

    // The mode button switches what the vertical wheel scrolls
    CHECK(client.view().wheel_scrolls_channels());
    click(client, 780, 593);
    CHECK(!client.view().wheel_scrolls_channels() && !toggles.empty() && toggles.back().first == TraceBrowserClient::Toggle::WheelScrollsChannels);

    // The tooltip of a label describes its channel
    client.view().set_first_visible_channel(0);
    const std::string tip = client.tooltip(60, layout.labels.y + lane * 0.5);
    CHECK(tip.starts_with("C0\nType: EEG\n") && tip.find("Bad: no") != std::string::npos);
    CHECK(client.tooltip(300, 300).empty());
}

//=============================================================================================================

void test_client_keys()
{
    TraceBuffer buffer;
    fill_buffer(buffer, 8);
    TraceBrowserClient client;
    client.set_source(&buffer);
    client.resize(surface_size(800, 600));
    std::vector<std::pair<TraceBrowserClient::Toggle, bool>> toggles;
    int detrend = 0;
    TraceBrowserClient::Callbacks callbacks;
    callbacks.toggled = [&](TraceBrowserClient::Toggle toggle, bool on) {
        toggles.emplace_back(toggle, on);
    };
    callbacks.detrend_cycle_requested = [&] {
        ++detrend;
    };
    client.set_callbacks(std::move(callbacks));

    CHECK(client.handle_key(character(U'b')) && client.butterfly_mode());
    CHECK(!toggles.empty() && toggles.back() == std::make_pair(TraceBrowserClient::Toggle::Butterfly, true));
    // In butterfly mode the labels name the types and are not clickable
    CHECK(client.label_row_at(300) == -1);
    CHECK(client.handle_key(character(U'B')) && !client.butterfly_mode());
    CHECK(client.handle_key(character(U'x')) && client.crosshair_enabled());
    CHECK(client.handle_key(character(U's')) && client.scalebars_visible());
    CHECK(client.handle_key(character(U'z')) && client.z_score_mode());
    CHECK(client.handle_key(character(U'c')) && !client.clipping_visible());
    CHECK(client.handle_key(character(U'e')) && !client.events_visible());
    CHECK(client.handle_key(character(U'g')) && !client.epoch_markers_visible());
    CHECK(!client.handle_key(character(U'a')) && client.annotations_visible());
    CHECK(client.handle_key(character(U'A', Modifier::Shift)) && !client.annotations_visible());
    CHECK(client.handle_key(character(U'o')) && !client.overview_visible() && client.layout().overview.empty());
    CHECK(client.handle_key(character(U't')) && client.time_format() == TraceTimeFormat::Clock && client.view().clock_time_format());
    CHECK(client.handle_key(character(U']')) && near(client.scroll_speed_factor(), 1.5));
    CHECK(client.handle_key(character(U'd')) && detrend == 1);
    CHECK(!client.handle_key(character(U'q')));
    CHECK(toggles.size() == 10);

    KeyEvent right;
    right.key = Key::Right;
    CHECK(client.handle_key(right) && client.view().scroll_animation_running());
}

//=============================================================================================================

void test_client_frame()
{
    TraceBuffer buffer;
    fill_buffer(buffer, 6);
    TraceBrowserClient client;
    client.set_source(&buffer);
    client.set_label_width(120.0);
    client.set_sfreq(1000.0);
    client.set_window_seconds(2.0);
    client.set_file_bounds(0, 4999);
    client.set_rows_per_page(6);
    client.view().set_scroll_sample(500.0);
    client.set_events({{900, 1, Color{220, 0, 0}, "1"}, {1700, 2, Color{0, 140, 0}, "2"}});
    client.set_annotations({{1100, 1300, Color{0, 90, 200}, "blink"}});
    client.set_reference_markers({{2000, Color{120, 0, 160}, "M1"}});
    client.set_background_color(Color::white());
    client.resize(surface_size(640, 400));

    GPUFrameTarget target;
    target.pixel_width = 640;
    target.pixel_height = 400;
    const GPUFrame frame = client.frame(target);
    CHECK(frame.pixel_width == 640 && frame.pixel_height == 400 && frame.passes.size() == 1);
    const std::vector<GPUDraw>& draws = frame.passes[0].draws;
    // Six traces and the marker overlay on the traces' rectangle, then the four figures around them
    CHECK(draws.size() == 11);
    if (draws.size() == 11) {
        const GPURect traces{120, 44, 506, 294};
        CHECK(draws[0].viewport == traces && draws[0].scissor == traces && draws[6].viewport == traces);
        CHECK(client.resources().pipeline(draws[0].pipeline)->shader == "channeldata");
        CHECK(draws[7].viewport == (GPURect{0, 0, 120, 338}));
        CHECK(draws[8].viewport == (GPURect{120, 0, 520, 44}));
        CHECK(draws[9].viewport == (GPURect{626, 44, 14, 294}));
        CHECK(draws[10].viewport == (GPURect{0, 338, 640, 62}));
        for (std::size_t i = 6; i < draws.size(); ++i) {
            CHECK(client.resources().pipeline(draws[i].pipeline)->shader == "overlay");
        }
    }

    SoftwareRenderer renderer;
    const Image image = renderer.render(frame, client.resources());
    CHECK(image.width == 640 && image.height == 400);
    // The overview bar is dark, the label column light
    const Color overview = image.pixel(600, 350);
    CHECK(overview.r < 100 && overview.g < 100);
    CHECK(image.pixel(100, 300).r > 200);
    CHECK(scene_golden::matches_png(image, GOLDEN_DIR "/trace_browser.png"));

    // At twice the pixel density the rectangles scale, the layout does not
    RenderSurfaceSize hidpi = surface_size(640, 400);
    hidpi.pixel_width = 1280;
    hidpi.pixel_height = 800;
    hidpi.device_pixel_ratio = 2.0;
    client.resize(hidpi);
    target.pixel_width = 1280;
    target.pixel_height = 800;
    target.device_pixel_ratio = 2.0;
    const GPUFrame sharp = client.frame(target);
    CHECK(!sharp.passes[0].draws.empty() && sharp.passes[0].draws[0].viewport == (GPURect{240, 88, 1012, 588}));
    CHECK(client.resources().texture(sharp.passes[0].draws.back().textures[0].texture)->pixel_width() == 1280);

    // An application's colours replace the light chrome: dark labels, a light overview
    TraceBrowserClient::Colors colors;
    colors.label_background = Color{20, 24, 30};
    colors.overview_background = Color{230, 232, 236};
    client.set_colors(colors);
    CHECK(client.colors().label_background == colors.label_background);
    client.resize(surface_size(640, 400));
    target.pixel_width = 640;
    target.pixel_height = 400;
    target.device_pixel_ratio = 1.0;
    const Image themed = renderer.render(client.frame(target), client.resources());
    CHECK(themed.pixel(100, 300).r < 60);
    CHECK(themed.pixel(600, 350).r > 120); // dimmed outside the visible window
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

void test_client_sweep_mode()
{
    TraceBuffer buffer;
    fill_buffer(buffer, 8);
    TraceBrowserClient client;
    client.set_source(&buffer);
    client.set_sfreq(1000.0);
    client.set_file_bounds(0, 1999);
    client.set_window_seconds(2.0);
    client.resize(surface_size(800, 600));
    client.view().set_visible_channel_count(4);

    std::vector<int> doubleClicked;
    std::vector<std::pair<int, bool>> badToggles;
    TraceBrowserClient::Callbacks callbacks;
    callbacks.trace_double_clicked = [&](int row) {
        doubleClicked.push_back(row);
    };
    callbacks.channel_bad_toggled = [&](int channel, bool bad) {
        badToggles.emplace_back(channel, bad);
    };
    client.set_callbacks(std::move(callbacks));
    const TraceBrowserLayout layout = client.layout();
    const double lane = layout.traces.height / 4.0;

    // A double click on a trace goes to trace_double_clicked instead of marking the channel bad
    client.handle_pointer(pointer(PointerEvent::Type::Press, 300, layout.traces.y + lane * 2.5));
    client.handle_pointer(pointer(PointerEvent::Type::Release, 300, layout.traces.y + lane * 2.5));
    client.handle_pointer(pointer(PointerEvent::Type::DoubleClick, 300, layout.traces.y + lane * 2.5));
    client.handle_pointer(pointer(PointerEvent::Type::Release, 300, layout.traces.y + lane * 2.5));
    CHECK(doubleClicked == std::vector<int>{2});
    CHECK(badToggles.empty());

    // Locked time: neither keys, wheel, drags nor the time scroll bar move or zoom the window
    client.set_time_locked(true);
    CHECK(client.time_locked() && client.view().frozen());
    const double spp = client.view().samples_per_pixel();
    KeyEvent right;
    right.key = Key::Right;
    CHECK(!client.handle_key(right) && !client.handle_key(character(U'+')));
    CHECK(client.handle_key(character(U'b')) && client.butterfly_mode());
    client.set_butterfly_mode(false);
    WheelEvent wheel;
    wheel.x = 300;
    wheel.y = 300;
    wheel.angle_delta_y = 120;
    wheel.modifiers = Modifier::Ctrl;
    CHECK(client.handle_wheel(wheel) && near(client.view().samples_per_pixel(), spp));
    wheel.modifiers = Modifier::None;
    wheel.angle_delta_y = -120;
    client.set_wheel_scrolls_channels(false);
    CHECK(client.handle_wheel(wheel) && client.view().first_visible_channel() == 1 && client.view().scroll_sample() == 0.0);
    wheel.y = layout.ruler.y + 2;
    CHECK(!client.handle_wheel(wheel));
    drag(client, 400, 300, 200, 300);
    click(client, layout.time_scrollbar.right() - 30, layout.time_scrollbar.y + layout.time_scrollbar.height / 2);
    CHECK(client.view().scroll_sample() == 0.0 && !client.view().scroll_animation_running());

    // Spacers and the sweep cursor are drawn over the traces
    client.set_time_spacing(250.0);
    client.set_sweep_cursor(700);
    CHECK(near(client.time_spacing(), 250.0) && client.sweep_cursor() == 700);
    Canvas canvas(800, 100);
    client.markers().draw_lines(canvas, 0.0, 800.0 / 2000.0);
    int spacers = 0;
    int cursors = 0;
    for (const Command& command : canvas.display_list().commands) {
        if (const auto* line = std::get_if<LineShape>(&command.shape)) {
            spacers += line->pen.style == LineStyle::Dash ? 1 : 0;
            if (line->pen.color == TraceMarkers::sweep_cursor_color()) {
                ++cursors;
                CHECK(near(line->from.x, 280.0));
            }
        }
    }
    CHECK(spacers == 9 && cursors == 1);
    client.set_sweep_cursor(-5);
    client.set_time_spacing(0.0);
    CHECK(client.sweep_cursor() == -1 && client.time_spacing() == 0.0);
}

//=============================================================================================================

void test_client_scrolls_back_past_the_loaded_window()
{
    // MNE Browse loads only the window shown and one on either side of it: the view must scroll back to the start of
    // the file, not stop at the first loaded sample (where no reload would ever be asked for)
    TraceBuffer buffer;
    fill_buffer(buffer, 3);
    Eigen::MatrixXd window = Eigen::MatrixXd::Zero(3, 3000);
    buffer.set_data(window, 20000);
    TraceBrowserClient client;
    client.set_source(&buffer);
    client.set_sfreq(1000.0);
    client.set_window_seconds(1.0);
    client.set_file_bounds(0, 29999);
    client.resize(surface_size(640, 400));
    client.view().set_scroll_sample(21000.0);
    client.view().set_scroll_sample(15000.0);
    CHECK(client.first_visible_sample() == 15000);
    client.view().set_scroll_sample(-500.0);
    CHECK(client.first_visible_sample() == 0);
    // and still never past the end of the file
    client.view().set_scroll_sample(40000.0);
    CHECK(client.first_visible_sample() == 29000);
}

//=============================================================================================================

void test_overview_of_the_whole_recording()
{
    // MNE Browse holds only the samples around the view in the source; the overview bar shows the whole recording
    // from bins the application computed (TraceOverview). Each type's lane must match the data
    constexpr int kChannels = 6;
    constexpr int kSamples = 30000;
    Eigen::MatrixXd data(kChannels, kSamples);
    for (int ch = 0; ch < kChannels; ++ch) {
        for (int s = 0; s < kSamples; ++s) {
            // A slow envelope and a spike every 997 samples, so neighbouring columns differ, on an offset of each channel
            // larger than its scale, which the peak-to-peak levels leave out
            const double envelope = 0.2 + 0.8 * std::abs(std::sin(std::numbers::pi * s / (6000.0 + 700.0 * ch)));
            data(ch, s) = (ch % 2 == 0 ? 2.5 : -1.5) + envelope * std::sin(2.0 * std::numbers::pi * (5.0 + ch) * s / 1000.0) +
                (s % 997 == ch ? 1.5 - 0.2 * ch : 0.0);
            // The bad channel (2) is noisy; the lanes leave it out
            if (ch == 2 && s % 3001 == 0) {
                data(ch, s) += 40.0;
            }
        }
    }
    TraceBuffer buffer;
    fill_buffer(buffer, kChannels);
    buffer.set_data(data.middleCols(20000, 3000), 20000);
    const auto overview_of = [&data](int bins) {
        auto overview = std::make_shared<TraceOverview>();
        overview->first_sample = 0;
        overview->sample_count = kSamples;
        overview->channels = kChannels;
        overview->bins = bins;
        for (int ch = 0; ch < kChannels; ++ch) {
            for (int bin = 0; bin < bins; ++bin) {
                const int from = overview->bin_start(bin);
                const int count = overview->bin_start(bin + 1) - from;
                overview->minimum.push_back(static_cast<float>(data.row(ch).segment(from, count).minCoeff()));
                overview->maximum.push_back(static_cast<float>(data.row(ch).segment(from, count).maxCoeff()));
            }
        }
        return overview;
    };
    // The level of a lane over samples [from, to) straight from the data: the largest peak-to-peak amplitude of its
    // good channels relative to twice their scale
    const auto exact = [&](const std::string& type, int from, int to) {
        double level = 0.0;
        for (int ch = 0; ch < kChannels; ++ch) {
            const std::optional<TraceSource::Channel> info = buffer.channel(ch);
            if (info && info->type_label == type && info->amplitude_max > 0.f && !info->bad) {
                const auto samples = data.row(ch).segment(from, to - from);
                level = std::max(level, (samples.maxCoeff() - samples.minCoeff()) / (2.0 * info->amplitude_max));
            }
        }
        return level;
    };

    // Bins that fall on the columns' edges: every level equals the data's
    constexpr int kColumns = 300;
    const std::shared_ptr<TraceOverview> aligned = overview_of(1500);
    CHECK(aligned->valid());
    const TraceOverviewEnvelope envelope = trace_overview_envelope(buffer, aligned.get(), 0, kSamples, kColumns);
    CHECK((envelope.types == std::vector<std::string>{"EEG", "MEG grad"}) && envelope.levels.size() == 2);
    double worst = 0.0;
    for (std::size_t lane = 0; lane < envelope.types.size(); ++lane) {
        for (int column = 0; column < kColumns; ++column) {
            const double want = exact(envelope.types[lane], column * 100, (column + 1) * 100);
            worst = std::max(worst, std::abs(envelope.levels[lane][static_cast<std::size_t>(column)] - want) / std::max(want, 1e-12));
        }
    }
    std::printf("overview envelope vs data: relative max |diff| %.2e\n", worst);
    CHECK(worst < 1e-6);
    // The offsets do not fill the lanes: a quiet column stays below half of a row
    const auto quietest = std::ranges::min_element(envelope.levels[0]);
    CHECK(*quietest < 0.5f && *std::ranges::max_element(envelope.levels[0]) > 0.9f);

    // Bins across the columns' edges: a column takes in all its samples and at most the rest of its edge bins
    const std::shared_ptr<TraceOverview> coarse = overview_of(701);
    const TraceOverviewEnvelope across = trace_overview_envelope(buffer, coarse.get(), 0, kSamples, 257);
    const double perColumn = static_cast<double>(kSamples) / 257.0;
    const int binWidth = kSamples / 701 + 1;
    bool bounded = true;
    for (std::size_t lane = 0; lane < across.types.size(); ++lane) {
        for (int column = 0; column < 257; ++column) {
            const int from = static_cast<int>(column * perColumn);
            const int to = std::min(static_cast<int>((column + 1) * perColumn), kSamples);
            const double level = across.levels[lane][static_cast<std::size_t>(column)];
            bounded = bounded && level >= exact(across.types[lane], from, to) * (1.0 - 1e-6) &&
                level <= exact(across.types[lane], std::max(0, from - binWidth), std::min(kSamples, to + binWidth)) * (1.0 + 1e-6);
        }
    }
    CHECK(bounded);

    // Without the overview only the samples of the source show: the rest of the bar stays empty
    const TraceOverviewEnvelope sampled = trace_overview_envelope(buffer, nullptr, 0, kSamples, kColumns);
    CHECK(sampled.levels.size() == 2 && sampled.levels[0][10] == 0.f && sampled.levels[0][210] > 0.f);
    CHECK(envelope.levels[0][10] > 0.f);
    // An overview of other channels is not used
    std::shared_ptr<TraceOverview> other = overview_of(1500);
    other->channels = kChannels - 1;
    CHECK(trace_overview_envelope(buffer, other.get(), 0, kSamples, kColumns).levels[0][10] == 0.f);

    // The client draws it: the overview bar is no longer empty left of the loaded samples
    TraceBrowserClient client;
    client.set_source(&buffer);
    client.set_sfreq(1000.0);
    client.set_window_seconds(1.0);
    client.set_file_bounds(0, kSamples - 1);
    client.view().set_scroll_sample(20500.0);
    client.set_background_color(Color::white());
    client.resize(surface_size(640, 400));
    client.set_overview(aligned);
    CHECK(client.overview() == aligned);
    GPUFrameTarget target;
    target.pixel_width = 640;
    target.pixel_height = 400;
    SoftwareRenderer renderer;
    const Image image = renderer.render(client.frame(target), client.resources());
    // A column of the bar a quarter into the recording, far from the loaded samples, has the lanes' colours
    const Rect bar = client.layout().overview;
    int coloured = 0;
    for (int y = static_cast<int>(bar.y) + 1; y < static_cast<int>(bar.bottom()) - 1; ++y) {
        const Color c = image.pixel(static_cast<int>(bar.x + bar.width * 0.25), y);
        coloured += std::abs(c.r - c.b) > 30 ? 1 : 0;
    }
    CHECK(coloured > 3);

    // Where the source holds no samples, each row shows the band of its channel in the overview: about as high as the
    // channel's peak-to-peak amplitude over the column, at the traces' scale (45 % of a row for amplitude_max)
    client.view().set_scroll_sample(5000.0);
    const Image standIn = renderer.render(client.frame(target), client.resources());
    FigureWriter::save(standIn, "trace_browser_stand_in", "The overview stands in for samples the source does not hold");
    const Rect traces = client.layout().traces;
    const double lane = traces.height / client.view().visible_rows();
    const double spp = client.view().samples_per_pixel();
    int matched = 0;
    int columns = 0;
    for (int x = static_cast<int>(traces.x) + 20; x < static_cast<int>(traces.right()) - 20; x += 37) {
        // Row 0 is channel 0 (EEG, a scale of 1)
        const int from = static_cast<int>(client.view().scroll_sample() + (x - traces.x) * spp);
        const int to = static_cast<int>(client.view().scroll_sample() + (x + 1 - traces.x) * spp);
        const int firstBin = from * 1500 / kSamples;
        const int lastBin = std::max(from, to - 1) * 1500 / kSamples;
        float low = aligned->minimum[static_cast<std::size_t>(firstBin)];
        float high = aligned->maximum[static_cast<std::size_t>(firstBin)];
        for (int bin = firstBin + 1; bin <= lastBin; ++bin) {
            low = std::min(low, aligned->minimum[static_cast<std::size_t>(bin)]);
            high = std::max(high, aligned->maximum[static_cast<std::size_t>(bin)]);
        }
        const double expected = std::min((high - low) * 0.45 * lane, lane);
        int tinted = 0;
        for (int y = static_cast<int>(traces.y); y < static_cast<int>(traces.y + lane); ++y) {
            const Color c = standIn.pixel(x, y);
            tinted += c.r > c.b + 20 ? 1 : 0;
        }
        ++columns;
        matched += std::abs(tinted - expected) <= 3.0 ? 1 : 0;
    }
    CHECK(columns > 5 && matched == columns);
    // With the samples there again, no band
    client.view().set_scroll_sample(20500.0);
    const Image held = renderer.render(client.frame(target), client.resources());
    CHECK(held.pixel(static_cast<int>(traces.x) + 5, static_cast<int>(traces.y + lane * 0.5)) != standIn.pixel(static_cast<int>(traces.x) + 5, static_cast<int>(traces.y + lane * 0.5)));
    client.set_overview(nullptr);
    CHECK(client.overview() == nullptr);
}

//=============================================================================================================

void test_client_scroll_settles()
{
    // Every step of a scroll is reported; where it comes to rest once: at once for a scroll without a gesture, at the
    // release of a drag, at the end of a glide
    TraceBuffer buffer;
    fill_buffer(buffer, 8);
    TraceBrowserClient client;
    client.set_source(&buffer);
    client.set_sfreq(1000.0);
    client.set_window_seconds(1.0);
    client.resize(surface_size(800, 600));
    int steps = 0;
    std::vector<int> settled;
    TraceBrowserClient::Callbacks callbacks;
    callbacks.scroll_changed = [&](int) {
        ++steps;
    };
    callbacks.scroll_settled = [&](int sample) {
        settled.push_back(sample);
    };
    client.set_callbacks(std::move(callbacks));
    const TraceBrowserLayout layout = client.layout();
    const int visible = client.visible_sample_count();

    client.view().set_scroll_sample(100.0);
    CHECK(steps == 1 && settled == std::vector<int>{100} && !client.scrolling());

    // A drag through the overview bar follows the pointer at once and comes to rest at the release
    steps = 0;
    settled.clear();
    const double y = layout.overview.y + layout.overview.height / 2.0;
    client.handle_pointer(pointer(PointerEvent::Type::Press, layout.overview.x + layout.overview.width * 0.2, y));
    bool followed = true;
    for (int move = 1; move <= 10; ++move) {
        const double fraction = 0.2 + 0.06 * move;
        client.handle_pointer(pointer(PointerEvent::Type::Move, layout.overview.x + layout.overview.width * fraction, y));
        const int want = std::clamp(static_cast<int>(fraction * 5000.0 - visible * 0.5), 0, 5000 - visible);
        followed = followed && std::abs(client.first_visible_sample() - want) <= 1;
    }
    CHECK(followed && client.scrolling() && steps >= 10 && settled.empty());
    client.handle_pointer(pointer(PointerEvent::Type::Release, layout.overview.x + layout.overview.width * 0.8, y));
    CHECK(!client.scrolling() && settled == std::vector<int>{client.first_visible_sample()});
    CHECK(std::abs(client.first_visible_sample() - static_cast<int>(0.8 * 5000.0 - visible * 0.5)) <= 1);

    // The time scroll bar's thumb: the same
    client.view().set_scroll_sample(0.0);
    steps = 0;
    settled.clear();
    const double thumb = layout.time_scrollbar.width * visible / 5000.0;
    const double track = layout.time_scrollbar.y + layout.time_scrollbar.height / 2.0;
    client.handle_pointer(pointer(PointerEvent::Type::Press, thumb / 2.0, track));
    for (int move = 1; move <= 10; ++move) {
        client.handle_pointer(pointer(PointerEvent::Type::Move, thumb / 2.0 + 30.0 * move, track));
    }
    CHECK(client.scrolling() && steps == 10 && settled.empty());
    client.handle_pointer(pointer(PointerEvent::Type::Release, thumb / 2.0 + 300.0, track));
    CHECK(!client.scrolling() && settled.size() == 1 && settled.front() == client.first_visible_sample() && settled.front() > 0);

    // A click on the overview bar glides there: it comes to rest at the end of the glide
    settled.clear();
    click(client, layout.overview.x + layout.overview.width * 0.5, y);
    CHECK(client.scrolling() && settled.empty());
    client.tick(1000);
    CHECK(!client.scrolling() && settled == std::vector<int>{client.first_visible_sample()});
}

//=============================================================================================================

void test_trace_measurements()
{
    // Channel C5 of fill_buffer(): 0.4 V sin(2 pi 8 t) at 1 kHz, EEG, so a period of 125 samples, shown in µV
    TraceBuffer buffer;
    fill_buffer(buffer, 8);
    CHECK(trace_display_unit("MEG grad").factor == 1e13 && trace_display_unit("MEG grad").unit == "fT/cm");
    CHECK(trace_display_unit("MEG mag").factor == 1e15 && trace_display_unit("EEG").unit == "\xC2\xB5V" && trace_display_unit("STIM").factor == 1.0);
    const std::optional<TraceMeasurement> period = measure_trace(buffer, 5, 0, 125, 1000.0);
    CHECK(period.has_value());
    if (period) {
        // Closed forms: one period of a sine of amplitude A has RMS A / sqrt(2) over its 125 samples, and the
        // samples next to its crest and trough (k = 31 and 94 of 125) bound its peak-to-peak amplitude
        CHECK(near(period->dt, 0.125) && near(1.0 / period->dt, 8.0));
        CHECK(near(period->rms, 0.4 / std::sqrt(2.0), 1e-9));
        const double crest = 0.4 * std::sin(2.0 * std::numbers::pi * 31.0 / 125.0);
        const double trough = 0.4 * std::sin(2.0 * std::numbers::pi * 94.0 / 125.0);
        CHECK(near(period->peak_to_peak, crest - trough, 1e-6) && near(period->value_second - period->value_first, 0.0, 1e-6));
        CHECK(period->channel == "C5" && period->unit.unit == "\xC2\xB5V");
        CHECK(format_trace_value(period->rms, period->unit) == "2.828e+05 \xC2\xB5V");
    }
    // Cursors in either order measure the same span; B before A is a negative time
    const std::optional<TraceMeasurement> back = measure_trace(buffer, 5, 125, 0, 1000.0);
    CHECK(back && near(back->dt, -0.125) && near(back->rms, period->rms, 1e-12) && near(back->peak_to_peak, period->peak_to_peak, 1e-12));
    CHECK(!measure_trace(buffer, 5, 0, 6000, 1000.0) && !measure_trace(buffer, 99, 0, 10, 1000.0) && !measure_trace(buffer, 5, 0, 10, 0.0));
    // Snapping: the crest near the pointer (31.25 samples into the period, sample 31 the nearer of 31 and 32), a zero
    // crossing (62.5: sample 62 is the closer to zero), the pointer itself on a monotonic stretch
    CHECK(snap_trace_sample(buffer, 5, 27, 6, TraceSnap::Peak) == 31);
    CHECK(snap_trace_sample(buffer, 5, 58, 6, TraceSnap::ZeroCrossing) == 62 || snap_trace_sample(buffer, 5, 58, 6, TraceSnap::ZeroCrossing) == 63);
    CHECK(snap_trace_sample(buffer, 5, 10, 3, TraceSnap::Peak) == 10 && snap_trace_sample(buffer, 5, 27, 6, TraceSnap::None) == 27);
    CHECK(format_trace_duration(0.125) == "125.0 ms" && format_trace_duration(1.25) == "1.250 s");
}

//=============================================================================================================

void test_client_tools()
{
    TraceBuffer buffer;
    fill_buffer(buffer, 8);
    TraceBrowserClient client;
    client.set_source(&buffer);
    client.set_sfreq(1000.0);
    client.set_window_seconds(2.0);
    client.set_file_bounds(0, 4999);
    client.resize(surface_size(800, 600));
    client.view().set_visible_channel_count(8);
    const TraceBrowserLayout layout = client.layout();
    const Rect traces = layout.traces;
    const double lane = traces.height / 8.0;
    const auto x_of = [&](double sample) {
        return traces.x + (sample - client.view().scroll_sample()) / client.view().samples_per_pixel();
    };
    const auto y_of = [&](int row) {
        return traces.y + (row + 0.5) * lane;
    };

    ToolRegistry tools;
    tools.set_tools(trace_tool_descriptions());
    add_trace_tool_options(tools);
    CHECK(tools.tools().size() == 8 && tools.find("measure")->key == U'M' && tools.find("annotate")->slot == tools.find("bad")->slot);
    CHECK(trace_tool_descriptions(false, false).size() == 5);
    CHECK(trace_tool_descriptions(false, false, false).size() == 4);
    std::vector<std::string> spans;
    std::vector<std::string> clicks;
    std::vector<std::pair<int, bool>> bads;
    std::vector<std::pair<int, int>> moved;
    std::vector<std::pair<std::string, int>> deleted;
    std::vector<std::pair<int, int>> windows;
    std::vector<double> amplitudes;
    TraceBrowserClient::Callbacks callbacks;
    callbacks.tool_span_drawn = [&](const std::string& tool, int first, int last, int row) {
        spans.push_back(std::format("{} {} {} {}", tool, first, last, row));
    };
    callbacks.tool_clicked = [&](const std::string& tool, int sample, int row) {
        clicks.push_back(std::format("{} {} {}", tool, sample, row));
    };
    callbacks.channel_bad_toggled = [&](int channel, bool bad) {
        bads.emplace_back(channel, bad);
    };
    callbacks.event_moved = [&](int index, int sample) {
        moved.emplace_back(index, sample);
    };
    callbacks.tool_deleted = [&](const std::string& tool, int index) {
        deleted.emplace_back(tool, index);
    };
    callbacks.amplitude_zoom_requested = [&](double factor) {
        amplitudes.push_back(factor);
    };
    client.set_callbacks(callbacks);

    // Without a tool, or with Navigate, a left drag scrolls the traces
    const auto use = [&](std::string_view id) {
        tools.activate(std::string(id));
        client.set_tool(std::string(id), tools.options(std::string(id)));
    };
    use(trace_tool::navigate);
    CHECK(client.tool_unavailable("measure").empty());

    // Measure: a drag on C5 from one crest to the next, snapped to the crests
    use(trace_tool::measure);
    tools.options("measure")->set_value("snap", std::string("peak"));
    client.set_tool("measure", tools.options("measure"));
    drag(client, x_of(29.0), y_of(5), x_of(158.0), y_of(5));
    const std::optional<TraceMeasurement> m = client.measurement();
    CHECK(m && m->first == 31 && m->second == 156 && m->channel == "C5" && near(m->dt, 0.125));
    const std::vector<ToolReadout> readout = client.tool_readout();
    CHECK(readout.size() == 6 && readout[0].value == "C5" && readout[1].value == "125.0 ms" && readout[2].value == "8 Hz");
    // As an agent asks: between two times on a named channel, in its unit
    const std::expected<mne::JSONValue, std::string> measured =
        client.apply_tool("measure", mne::JSONObject{{"t0", 0.0}, {"t1", 0.125}, {"channel", "C5"}});
    CHECK(measured && near((*measured)["frequency"].to_double(), 8.0) && near((*measured)["rms"].to_double(), 0.4e6 / std::sqrt(2.0), 1e-3));
    CHECK((*measured)["unit"].to_string() == "\xC2\xB5V");
    CHECK(!client.apply_tool("measure", mne::JSONObject{{"t0", 0.0}, {"t1", 0.1}, {"channel", "X9"}}));
    // Escape clears the cursors
    KeyEvent escape;
    escape.key = Key::Escape;
    CHECK(client.handle_key(escape) && !client.measurement());

    // Zoom: a box within a lane zooms into its time and amplitude; Back returns
    use(trace_tool::zoom);
    const int before = client.visible_sample_count();
    drag(client, x_of(200.0), y_of(3) - 10.0, x_of(600.0), y_of(3) + 10.0);
    CHECK(std::abs(client.visible_sample_count() - 400) <= 2 && std::abs(client.first_visible_sample() - 200) <= 2);
    CHECK(amplitudes.size() == 1 && near(amplitudes[0], 0.9 * lane / 20.0, 1e-9));
    CHECK(tools.options("zoom")->is_enabled("back"));
    CHECK(client.zoom_back() && std::abs(client.visible_sample_count() - before) <= 2 && amplitudes.size() == 2 && near(amplitudes[0] * amplitudes[1], 1.0, 1e-12));
    CHECK(!tools.options("zoom")->is_enabled("back"));
    // A box over several lanes zooms into their time and channels, not the amplitude; a click zooms in about it
    drag(client, x_of(200.0), y_of(1), x_of(600.0), y_of(6));
    CHECK(amplitudes.size() == 2 && client.view().visible_channel_count() == 6 && client.view().first_visible_channel() == 1);
    CHECK(client.zoom_back() && client.view().visible_channel_count() == 8 && client.view().first_visible_channel() == 0);
    callbacks.view_requested = [&](int first, int count) {
        windows.emplace_back(first, count);
    };
    client.set_callbacks(callbacks);
    // The sample clicked stays under the pointer
    const double clickX = x_of(1000.0);
    const double fraction = (clickX - traces.x) / traces.width;
    click(client, clickX, y_of(2));
    CHECK(windows.size() == 1 && std::abs(windows[0].first + fraction * windows[0].second - 1000) <= 2 && std::abs(windows[0].second - before / 2) <= 2);
    callbacks.view_requested = {};
    client.set_callbacks(callbacks);
    client.zoom_back();

    // Select span: drag, adjust an edge, clear with a click
    use(trace_tool::span);
    CHECK(!tools.options("span")->is_enabled("spectrum"));
    drag(client, x_of(300.0), y_of(2), x_of(700.0), y_of(2));
    CHECK(client.tool_span() && std::abs(client.tool_span()->first - 300) <= 1 && std::abs(client.tool_span()->second - 700) <= 1);
    CHECK(tools.options("span")->is_enabled("spectrum") && client.tool_readout().size() == 3);
    drag(client, x_of(client.tool_span()->second), y_of(2), x_of(900.0), y_of(2));
    CHECK(std::abs(client.tool_span()->second - 900) <= 1 && std::abs(client.tool_span()->first - 300) <= 1);
    click(client, x_of(1500.0), y_of(2));
    CHECK(!client.tool_span() && !tools.options("span")->is_enabled("spectrum"));

    // Annotate: a drag annotates with the label of the context bar; a click selects, Delete removes
    use(trace_tool::annotate);
    CHECK(annotation_description(*tools.options("annotate")) == "BAD_blink");
    tools.options("annotate")->set_value("bad", false);
    CHECK(annotation_description(*tools.options("annotate")) == "blink");
    drag(client, x_of(100.0), y_of(1), x_of(400.0), y_of(1));
    CHECK(spans.size() == 1 && spans[0].starts_with("annotate 100 ") && spans[0].ends_with(" 1"));
    client.set_annotations({{100, 400, Color{200, 0, 0}, "blink"}});
    client.set_annotation_selection_enabled(true);
    click(client, x_of(250.0), y_of(1));
    KeyEvent remove;
    remove.key = Key::Delete;
    CHECK(client.handle_key(remove) && deleted.size() == 1 && deleted[0] == std::make_pair(std::string("annotate"), 0));

    // Mark bad: a click on a channel's trace toggles it, a drag marks a bad span
    use(trace_tool::bad);
    click(client, x_of(500.0), y_of(4));
    CHECK(bads.size() == 1 && bads[0] == std::make_pair(4, true));
    drag(client, x_of(1000.0), y_of(4), x_of(1200.0), y_of(4));
    CHECK(spans.size() == 2 && spans[1].starts_with("bad 1000 "));

    // Event: a click adds one, a drag moves one, Delete removes the selected one
    use(trace_tool::event);
    client.set_events({{900, 1, Color{220, 0, 0}, "1"}});
    click(client, x_of(1500.0), y_of(0));
    CHECK(clicks.size() == 1 && clicks[0] == "event 1500 0");
    drag(client, x_of(900.0), y_of(2), x_of(1100.0), y_of(2));
    CHECK(moved.size() == 1 && moved[0].first == 0 && std::abs(moved[0].second - 1100) <= 1);
    CHECK(client.handle_key(remove) && deleted.size() == 2 && deleted[1] == std::make_pair(std::string("event"), 0));

    // Probe: the value under the pointer; a click asks for the topography at its time
    use(trace_tool::probe);
    client.handle_pointer(pointer(PointerEvent::Type::Move, x_of(31.0), y_of(5), MouseButton::None));
    const std::vector<ToolReadout> probed = client.tool_readout();
    CHECK(probed.size() == 3 && probed[1].value == "C5" && probed[2].value == format_trace_value(buffer.value_at(5, 31), trace_display_unit("EEG")));
    click(client, x_of(31.0), y_of(5));
    CHECK(clicks.size() == 2 && clicks[1] == "probe 31 5");

    // What does not work, and why
    client.set_butterfly_mode(true);
    CHECK(!client.tool_unavailable("measure").empty() && client.tool_unavailable("probe").empty());
    client.set_butterfly_mode(false);
    TraceBrowserClient empty;
    CHECK(empty.tool_unavailable("zoom") == "No traces: open a recording");
    CHECK(!empty.tool_unavailable("annotate").empty());

    // The overlay of a tool is drawn over the traces
    use(trace_tool::span);
    CHECK(client.apply_tool("span", mne::JSONObject{{"t0", 0.5}, {"t1", 1.0}}).has_value());
    GPUFrameTarget target;
    target.pixel_width = 800;
    target.pixel_height = 600;
    const GPUFrame frame = client.frame(target);
    CHECK(!frame.passes.empty() && std::ranges::any_of(frame.passes[0].draws, [&](const GPUDraw& draw) {
        return draw.viewport == GPURect{static_cast<int>(traces.x), static_cast<int>(traces.y), static_cast<int>(traces.width), static_cast<int>(traces.height)} &&
            client.resources().pipeline(draw.pipeline)->shader == "overlay";
    }));
}

//=============================================================================================================

void test_client_zoom()
{
    // Zoom out as well as in: the time, the channels at once and the amplitude, each with a way back, and Fit
    TraceBuffer buffer;
    fill_buffer(buffer, 30);
    TraceBrowserClient client;
    client.set_source(&buffer);
    client.set_sfreq(1000.0);
    client.set_window_seconds(2.0);
    client.set_file_bounds(0, 4999);
    client.set_fit_view(2.0);
    client.resize(surface_size(800, 600));
    // As many rows as fit at about 28 units, and a channel column as wide as the names need
    const TraceBrowserLayout layout = client.layout();
    CHECK(client.view().visible_channel_count() == static_cast<int>(std::lround(layout.traces.height / 28.0)));
    CHECK(client.label_width() >= 64.0 && client.label_width() < 120.0);
    const int fit = client.view().visible_channel_count();
    CHECK(client.zoom_summary() == std::format("2 s \xC2\xB7 {} channels \xC2\xB7 \xC3\x97"
                                               "1 amplitude",
                                               fit));

    // Rows: fewer and more on the steps 1, 2, 3, 4, 5, 6, 8, 10, 12, 15, 20 ...; Back returns
    client.zoom_rows(-1);
    CHECK(client.view().visible_channel_count() < fit);
    client.zoom_rows(+3);
    CHECK(client.view().visible_channel_count() > fit);
    CHECK(client.zoom_back() && client.zoom_back() && client.view().visible_channel_count() == fit);

    // Amplitude: twice and half, drawn by the view itself without a host's scales
    client.zoom_amplitude(1);
    CHECK(near(client.amplitude_zoom(), 2.0) && near(client.view().amplitude_gain(), 2.0));
    client.zoom_amplitude(-2);
    CHECK(near(client.amplitude_zoom(), 0.5) && near(client.view().amplitude_gain(), 0.5));

    // Time: Ctrl+= half, Ctrl+- twice, in any tool; Ctrl+0 fits everything again
    const int count = client.visible_sample_count();
    CHECK(client.handle_key(character(U'=', Modifier::Ctrl)) && std::abs(client.visible_sample_count() - count / 2) <= 2);
    CHECK(client.handle_key(character(U'-', Modifier::Ctrl)) && client.handle_key(character(U'-', Modifier::Ctrl)));
    CHECK(std::abs(client.visible_sample_count() - 2 * count) <= 4);
    client.set_rows_per_page(3);
    CHECK(client.handle_key(character(U'0', Modifier::Ctrl)));
    CHECK(std::abs(client.visible_sample_count() - 2000) <= 2 && client.view().visible_channel_count() == fit && near(client.amplitude_zoom(), 1.0) &&
          near(client.view().amplitude_gain(), 1.0));

    // Alt+click with the Zoom tool zooms out about the click; Alt+drag fits the view into the box
    ToolRegistry tools;
    tools.set_tools(trace_tool_descriptions());
    add_trace_tool_options(tools);
    tools.activate("zoom");
    client.set_tool("zoom", tools.options("zoom"));
    const Rect traces = client.layout().traces;
    client.handle_pointer(pointer(PointerEvent::Type::Press, traces.center().x, traces.center().y, MouseButton::Left, Modifier::Alt));
    client.handle_pointer(pointer(PointerEvent::Type::Release, traces.center().x, traces.center().y, MouseButton::Left, Modifier::Alt));
    CHECK(std::abs(client.visible_sample_count() - 4000) <= 4);
    client.zoom_back();
    drag(client, traces.x + traces.width * 0.25, traces.y + 2.0, traces.x + traces.width * 0.75, traces.y + 10.0, Modifier::Alt);
    CHECK(std::abs(client.visible_sample_count() - 4000) <= 8);
    client.zoom_fit();

    // The options of the Zoom tool: its buttons and the steps of its channels and amplitude go to the view
    CHECK(client.tool_action("zoom", "rows:dec") && client.view().visible_channel_count() < fit);
    CHECK(client.tool_action("zoom", "gain:inc") && near(client.amplitude_zoom(), 2.0));
    CHECK(client.tool_action("zoom", "fit") && client.view().visible_channel_count() == fit && near(client.amplitude_zoom(), 1.0));
    CHECK(!client.tool_action("zoom", "nothing"));
    SettingsForm& options = *tools.options("zoom");
    client.sync_tool_options("zoom", options);
    CHECK(options.get<int>("rows") == fit && near(options.get<double>("gain"), 1.0));
    options.set_value("rows", 5);
    client.tool_option_changed("zoom", "rows", options);
    CHECK(client.view().visible_channel_count() == 5);
    CHECK(client.apply_tool("zoom", mne::JSONObject{{"rows", 0}, {"amplitude", 4.0}}));
    CHECK(client.view().visible_channel_count() == fit && near(client.amplitude_zoom(), 4.0));

    // The wheel: Alt the amplitude, Ctrl+Shift the channels
    WheelEvent wheel;
    wheel.x = traces.center().x;
    wheel.y = traces.center().y;
    wheel.angle_delta_y = 120.0;
    wheel.modifiers = Modifier::Alt;
    CHECK(client.handle_wheel(wheel) && near(client.amplitude_zoom(), 5.0));
    wheel.modifiers = Modifier::Ctrl | Modifier::Shift;
    CHECK(client.handle_wheel(wheel) && client.view().visible_channel_count() == fit - 1);

    // The channel column: a drag on its edge sets its width, a double click fits it again
    const double fitted = client.label_width();
    client.handle_pointer(pointer(PointerEvent::Type::Press, fitted, traces.y + 20.0));
    client.handle_pointer(pointer(PointerEvent::Type::Move, 150.0, traces.y + 20.0));
    client.handle_pointer(pointer(PointerEvent::Type::Release, 150.0, traces.y + 20.0));
    CHECK(near(client.label_width(), 150.0) && near(client.layout().traces.x, 150.0));
    client.handle_pointer(pointer(PointerEvent::Type::DoubleClick, 150.0, traces.y + 20.0));
    CHECK(near(client.label_width(), fitted));
}

int main()
{
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"layout", test_layout},
        {"scrollbar", test_scrollbar},
        {"ruler_ticks", test_ruler_ticks},
        {"channel_order", test_channel_order},
        {"client_mapping", test_client_mapping},
        {"client_pointer", test_client_pointer},
        {"client_keys", test_client_keys},
        {"client_frame", test_client_frame},
        {"client_sweep_mode", test_client_sweep_mode},
        {"client_scrolls_back_past_the_loaded_window", test_client_scrolls_back_past_the_loaded_window},
        {"client_scroll_settles", test_client_scroll_settles},
        {"overview_of_the_whole_recording", test_overview_of_the_whole_recording},
        {"trace_measurements", test_trace_measurements},
        {"client_tools", test_client_tools},
        {"client_zoom", test_client_zoom},
    };
    for (const auto& [name, test] : tests) {
        const int before = g_failures;
        test();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", name);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
