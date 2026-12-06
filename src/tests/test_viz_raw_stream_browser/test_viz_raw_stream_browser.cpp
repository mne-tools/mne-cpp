//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_raw_stream_browser.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests the toolkit-free real-time sweep view: SweepTraceSource and RawStreamBrowser, without Qt.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/string_utils.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/info.h>
#include <mne/core/named_matrix.h>
#include <mne/core/projection.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/text_metrics.h>
#include <mne/viz/host/raw_stream_browser.h>
#include <mne/viz/models/sweep_trace_source.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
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

bool near(double a, double b, double tolerance = 1e-9)
{
    return std::abs(a - b) <= tolerance;
}

/** Three magnetometers and a stimulus channel at 1 kHz; MEG 0112 is bad. */
std::shared_ptr<Info> make_info()
{
    auto info = std::make_shared<Info>();
    info->sfreq = 1000.0f;
    info->nchan = 4;
    info->ch_names = {"MEG 0111", "MEG 0112", "MEG 0113", "STI 014"};
    info->chs.resize(4);
    for (int i = 0; i < 4; ++i) {
        ChannelInfo& ch = info->chs[static_cast<std::size_t>(i)];
        ch.ch_name = info->ch_names[static_cast<std::size_t>(i)];
        ch.scanNo = i + 1;
        ch.logNo = i + 1;
        ch.chpos.coil_type = FIFFV_COIL_VV_MAG_T3;
        ch.coord_frame = FIFFV_COORD_DEVICE;
        ch.cal = 1.0f;
        ch.range = 1.0f;
        ch.unit_mul = 0;
        ch.kind = i == 3 ? FIFFV_STIM_CH : FIFFV_MEG_CH;
        ch.unit = i == 3 ? FIFF_UNIT_NONE : FIFF_UNIT_T;
    }
    info->bads = {"MEG 0112"};
    return info;
}

/** A source of make_info() with a window of 100 samples. */
void init_source(SweepTraceSource& source, const std::shared_ptr<Info>& info)
{
    source.set_info(info);
    source.set_sampling(100.0, 1, true);
}

void add(SweepTraceSource& source, const Eigen::MatrixXd& block)
{
    source.add_data(std::vector<Eigen::MatrixXd>{block});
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

PointerEvent pointer(PointerEvent::Type type, double x, double y)
{
    PointerEvent event;
    event.type = type;
    event.x = x;
    event.y = y;
    event.button = MouseButton::Left;
    const bool held = type == PointerEvent::Type::Press || type == PointerEvent::Type::DoubleClick;
    event.buttons = held ? button_flag(MouseButton::Left) : MouseButtons::None;
    return event;
}

//=============================================================================================================
// TESTS
//=============================================================================================================

void test_sweep_wrap()
{
    // A ramp (value = stream sample) reads back at column s mod N, for blocks that do and do not divide N
    const int n = 100;
    for (const int blockSize : {60, 64, 100, 37, 25}) {
        SweepTraceSource source;
        init_source(source, make_info());
        CHECK(source.window() == n && source.sample_count() == n && source.first_sample() == 0);

        int total = 0;
        while (total < 5 * n + 13) {
            Eigen::MatrixXd block = Eigen::MatrixXd::Zero(4, blockSize);
            for (int s = 0; s < blockSize; ++s) {
                block.col(s).setConstant(total + s);
            }
            add(source, block);
            total += blockSize;

            const int cursor = source.cursor();
            CHECK(cursor == (total - 1) % n + 1);
            CHECK(source.sweep_start() == total - cursor);
            CHECK(source.last_block() == block);
            for (int c = 0; c < n; ++c) {
                const int s = c < cursor ? source.sweep_start() + c : source.sweep_start() - n + c;
                if (s >= 0 && (source.value(0, c) != s || source.value_at(0, c) != static_cast<float>(s) || source.sample_at_column(c) != s)) {
                    std::fprintf(stderr, "block %d, %d samples: column %d holds %g, expected %d\n", blockSize, total, c, source.value(0, c), s);
                    ++g_failures;
                    return;
                }
            }
        }
    }

    // A block of the wrong channel count is not written
    SweepTraceSource source;
    init_source(source, make_info());
    CHECK(!source.add_data(std::vector<Eigen::MatrixXd>{Eigen::MatrixXd::Zero(3, 10)}));
    CHECK(source.cursor() == 0);
    CHECK(source.value(9, 0) == 0.0 && source.value(0, 100) == 0.0);
}

//=============================================================================================================

void test_filtered()
{
    // The overlap-add output equals the offline convolution, delayed by half the kernel
    SweepTraceSource source;
    init_source(source, make_info());
    const int n = 100;
    const FilterKernel kernel("lp", 0, 50, 0.2, 0.0, 0.05, 100.0, 0);
    const Eigen::RowVectorXd& h = kernel.coefficients();
    const auto length = static_cast<int>(h.cols());
    const int delay = length / 2;
    source.set_filter_channel_type("MEG");
    source.set_filters({kernel});
    source.set_filter_active(true);
    CHECK(source.display().filtering());

    const int blockSize = 64;
    const int total = 8 * blockSize;
    Eigen::MatrixXd stream = Eigen::MatrixXd::Zero(4, total);
    for (int s = 0; s < total; ++s) {
        stream(0, s) = std::sin(0.13 * s) + 0.5 * std::sin(1.7 * s);
        stream(3, s) = s % 7;
    }
    for (int b = 0; b < total / blockSize; ++b) {
        add(source, stream.middleCols(b * blockSize, blockSize));
    }
    // The cursor trails the write position by the filter delay
    CHECK(source.cursor() == (total - 1) % n + 1 - delay);

    for (int t = total - n; t < total - delay; ++t) {
        double y = 0.0;
        for (int j = 0; j < length && t + delay - j >= 0; ++j) {
            y += h(j) * stream(0, t + delay - j);
        }
        if (std::abs(source.value(0, t % n) - y) > 1e-9) {
            std::fprintf(stderr, "filtered sample %d: %g, expected %g\n", t, source.value(0, t % n), y);
            ++g_failures;
            break;
        }
    }
    for (int t = total - n; t < total; ++t) {
        CHECK(source.value(3, t % n) == stream(3, t));
    }

    // A channel type that matches no channel leaves the MEG rows unfiltered
    source.set_filter_channel_type("EEG");
    add(source, stream.middleCols(0, blockSize));
    for (int s = 0; s < blockSize; ++s) {
        CHECK(source.value(0, (total + s) % n) == stream(0, s));
    }
}

//=============================================================================================================

void test_triggers()
{
    SweepTraceSource source;
    init_source(source, make_info());
    std::vector<int> counts;
    source.set_trigger_callback([&](int count, const SweepTraceSource::TriggerMap& triggers) {
        counts.push_back(count);
        CHECK(triggers.contains(3));
    });
    source.set_trigger_detection(true, "STI 014", 1.0);
    CHECK(source.trigger_detection_active() && source.trigger_channel_name() == "STI 014");
    CHECK(source.display().trigger_channel() == 3 && source.display().trigger_threshold() == 1.0);

    // Pulses at stream samples 90 (before the wrap inside block 60..119) and 215 (after the wrap inside 180..239)
    Eigen::MatrixXd stream = Eigen::MatrixXd::Zero(4, 240);
    stream(3, 90) = 2.0;
    stream(3, 215) = 2.0;
    add(source, stream.middleCols(0, 60));
    add(source, stream.middleCols(60, 60));
    using Flanks = std::vector<std::pair<int, double>>;
    CHECK(source.previous_triggers() == (Flanks{{90, 2.0}}));
    CHECK(source.detected_triggers().empty());
    // The cursor is at column 20: the flank of the previous sweep at column 90 is still on screen
    CHECK(source.visible_triggers() == (Flanks{{90, 2.0}}));
    add(source, stream.middleCols(120, 60));
    add(source, stream.middleCols(180, 60));
    CHECK(source.detected_triggers() == (Flanks{{15, 2.0}}));
    CHECK(source.previous_triggers().empty());
    CHECK(source.visible_triggers() == (Flanks{{15, 2.0}}));
    CHECK((counts == std::vector<int>{1, 2}) && source.detected_trigger_count() == 2);

    // Frozen: the flanks of the moment stay while new ones are detected
    source.set_frozen(true);
    Eigen::MatrixXd pulse = Eigen::MatrixXd::Zero(4, 10);
    pulse(3, 4) = 2.0;
    add(source, pulse);
    CHECK(source.detected_triggers() == (Flanks{{15, 2.0}}));
    source.set_frozen(false);
    CHECK(source.detected_triggers() == (Flanks{{15, 2.0}, {44, 2.0}}));
    CHECK(source.detected_trigger_count() == 3);
    source.reset_trigger_counter();
    CHECK(source.detected_trigger_count() == 0);

    // Off: no flanks are reported
    source.set_trigger_detection(false, "STI 014", 1.0);
    CHECK(source.detected_triggers().empty() && source.visible_triggers().empty());
}

//=============================================================================================================

void test_projection_and_freeze()
{
    SweepTraceSource source;
    auto info = make_info();
    info->bads.clear();
    init_source(source, info);

    // An active projector removing the common mode of the three MEG channels
    Eigen::MatrixXd vec(1, 3);
    vec.setConstant(1.0 / std::sqrt(3.0));
    NamedMatrix vectors(1, 3, {}, StringList(info->ch_names.begin(), info->ch_names.begin() + 3), vec);
    source.update_projection({Projection(FIFFV_PROJ_ITEM_FIELD, true, "common", vectors)});
    source.update_compensator(0);
    CHECK(info->projs.size() == 1);

    // Three blocks of 40 into 100 columns: the third wraps to columns 0..19, so column 10 holds sample 110
    Eigen::MatrixXd block(4, 40);
    for (int b = 0; b < 3; ++b) {
        for (int s = 0; s < 40; ++s) {
            const double t = 40 * b + s;
            block(0, s) = 5.0 + std::sin(0.1 * t);
            block(1, s) = 5.0;
            block(2, s) = 5.0 - std::sin(0.1 * t);
            block(3, s) = s == 7 ? 2.0 : 0.0;
        }
        add(source, block);
    }
    CHECK(source.cursor() == 20);
    const Eigen::MatrixXd last = source.last_block();
    for (int s = 0; s < 40; ++s) {
        const double d = std::sin(0.1 * (80 + s));
        CHECK(near(last(0, s), d, 1e-12) && near(last(1, s), 0.0, 1e-12) && near(last(2, s), -d, 1e-12));
        CHECK(last(3, s) == (s == 7 ? 2.0 : 0.0));
    }
    CHECK(near(source.value(0, 10), std::sin(0.1 * 110), 1e-12));

    // Freezing keeps showing the snapshot, its cursor and the frozen colour while data go on
    source.set_signal_color({0, 0, 255});
    source.set_frozen(true);
    add(source, block * 0.0);
    CHECK(source.frozen() && source.cursor() == 20);
    CHECK(near(source.value(0, 10), std::sin(0.1 * 110), 1e-12));
    CHECK(source.channel(0)->color == SweepTraceSource::frozen_color());
    source.set_frozen(false);
    CHECK(source.cursor() == 60 && source.value(0, 30) == 0.0);
    CHECK((source.channel(0)->color == Color{0, 0, 255}));

    // Filtering is linear: the projected tone stays 2/3 on channel 0 and -1/3 on channels 1 and 2
    source.set_filter_channel_type("MEG");
    source.set_filters({FilterKernel("lp", 0, 50, 0.2, 0.0, 0.05, 100.0, 0)});
    source.set_filter_active(true);
    Eigen::MatrixXd tone(4, 50);
    for (int s = 0; s < 50; ++s) {
        tone.col(s) << std::sin(0.2 * s), 0.0, 0.0, s % 5;
    }
    for (int b = 0; b < 4; ++b) {
        add(source, tone);
    }
    const Eigen::MatrixXd filtered = source.last_block();
    CHECK(filtered.allFinite());
    CHECK(filtered.row(3) == tone.row(3));
    CHECK(filtered.row(1).cwiseAbs().maxCoeff() > 0.1);
    CHECK((filtered.row(1) - filtered.row(2)).cwiseAbs().maxCoeff() < 1e-12);
    CHECK((filtered.row(0) + 2.0 * filtered.row(1)).cwiseAbs().maxCoeff() < 1e-12);
    source.set_filter_active(false);
    CHECK(source.last_block().row(3) == tone.row(3));
    source.set_sphara_active(true);
    add(source, tone);
    source.set_sphara_active(false);
    CHECK(source.last_block().allFinite());

    source.clear();
    CHECK(source.value(0, 10) == 0.0);
}

//=============================================================================================================

void test_channels_and_scales()
{
    SweepTraceSource source;
    auto info = make_info();
    info->chs[2].unit = FIFF_UNIT_T_M;
    init_source(source, info);

    CHECK(source.channel_count() == 4 && !source.channel(4) && !source.channel(-1));
    const std::optional<TraceSource::Channel> mag = source.channel(0);
    CHECK(mag && mag->name == "MEG 0111" && mag->type_label == "MEG mag" && !mag->bad);
    CHECK(source.channel(1)->bad && source.channel(2)->type_label == "MEG grad" && source.channel(3)->type_label == "STIM");

    // Default amplitude per type, then the scale map
    CHECK(near(source.amplitude_max(0), 1e-11) && near(source.amplitude_max(2), 1e-10) && near(source.amplitude_max(3), 5.0));
    source.set_scale_map({{FIFF_UNIT_T, 2e-12f}, {FIFF_UNIT_T_M, 3e-11f}, {FIFFV_STIM_CH, 4.0f}});
    CHECK(near(source.amplitude_max(0), 2e-12f) && near(source.amplitude_max(2), 3e-11f) && near(source.amplitude_max(3), 4.0));
    CHECK(near(source.channel(0)->amplitude_max, 2e-12f) && source.scale_map().size() == 3);

    // Marking edits the shared info
    CHECK(source.set_channel_bad(0, true) && std::ranges::contains(info->bads, "MEG 0111") && source.channel(0)->bad);
    CHECK(!source.set_channel_bad(0, true));
    CHECK(source.set_channel_bad(1, false) && !std::ranges::contains(info->bads, "MEG 0112"));
    CHECK(!source.set_channel_bad(7, true));

    // Vertices of the displayed columns, decimated to the pixels
    Eigen::MatrixXd ramp(4, 100);
    for (int s = 0; s < 100; ++s) {
        ramp.col(s).setConstant(s);
    }
    add(source, ramp);
    const TraceVertices all = source.vertices(0, -50, 150, 1000);
    CHECK(all.first_sample == 0 && all.vertex_count() == 100);
    CHECK(all.xy.size() >= 4 && all.xy[1] == 0.f && all.xy[3] == 1.f);
    const TraceVertices decimated = source.vertices(0, 0, 100, 10);
    CHECK(decimated.vertex_count() > 0 && decimated.vertex_count() <= 40);
    CHECK(source.vertices(0, 100, 150, 10).xy.empty() && source.vertices(9, 0, 100, 10).xy.empty());
}

//=============================================================================================================

void test_browser()
{
    RawStreamBrowser browser;
    TraceBrowserClient& client = browser.client();
    CHECK(client.time_locked() && !client.overview_visible());

    int markings = 0;
    std::vector<bool> frozen;
    std::vector<int> triggerCounts;
    RawStreamBrowser::Callbacks callbacks;
    callbacks.channel_marking_changed = [&] {
        ++markings;
    };
    callbacks.frozen_changed = [&](bool on) {
        frozen.push_back(on);
    };
    callbacks.triggers_detected = [&](int count, const SweepTraceSource::TriggerMap&) {
        triggerCounts.push_back(count);
    };
    browser.set_callbacks(std::move(callbacks));

    auto info = make_info();
    browser.init(info);
    client.resize(surface_size(800, 600));
    browser.set_window_size(1);
    CHECK(browser.window_size() == 1 && browser.source().window() == 1000);
    CHECK(client.view().first_file_sample() == 0 && client.view().last_file_sample() == 999);
    CHECK(near(client.window_seconds(), 1.0) && client.first_visible_sample() == 0);
    CHECK(std::abs(client.visible_sample_count() - 1000) <= 1);

    // Four of the channels in 16 rows: the shown channels fill the view
    CHECK(browser.zoom() == 16.0 && client.view().visible_channel_count() == 4);
    browser.set_zoom(2.0);
    CHECK(browser.zoom() == 2.0 && client.view().visible_channel_count() == 2);
    browser.set_zoom(16.0);

    // A spacer every 200 ms; distances that do not divide a second are rounded to a number per second
    browser.set_time_spacer(200);
    CHECK(browser.time_spacer() == 200 && near(client.time_spacing(), 200.0));
    browser.set_time_spacer(300);
    CHECK(near(client.time_spacing(), 1000.0 / 3.0));
    browser.set_time_spacer(0);
    CHECK(near(client.time_spacing(), 1000.0));

    browser.set_background_color({10, 20, 30});
    CHECK((browser.background_color() == Color{10, 20, 30}) && (client.background_color() == Color{10, 20, 30}));
    browser.set_signal_color({0, 0, 200});
    CHECK((browser.signal_color() == Color{0, 0, 200}) && (client.channels().channel(0)->color == Color{0, 0, 200}));
    browser.set_scale_map({{FIFF_UNIT_T, 2.0f}});
    CHECK(browser.scale_map().at(FIFF_UNIT_T) == 2.0f && client.channels().channel(0)->amplitude_max == 2.0f);

    // Streamed data move the sweep cursor; the flanks at 100, 400 and 700 become event lines in the colour of their value
    browser.set_trigger_info({{3.0, Color{255, 0, 0}}}, true, "STI 014", 1.0);
    CHECK(browser.trigger_colors().size() == 1);
    for (int b = 0; b < 3; ++b) {
        Eigen::MatrixXd block = Eigen::MatrixXd::Zero(4, 300);
        for (int s = 0; s < 300; ++s) {
            const int t = 300 * b + s;
            block(0, s) = std::sin(0.02 * t);
            block(3, s) = t % 300 >= 100 && t % 300 < 105 ? 3.0 : 0.0;
        }
        CHECK(browser.add_data(std::vector<Eigen::MatrixXd>{block}));
    }
    CHECK(!browser.add_data({}));
    CHECK(client.sweep_cursor() == 900 && browser.last_block().cols() == 300);
    CHECK(!triggerCounts.empty() && triggerCounts.back() == 3);
    const std::vector<TraceMarkers::Event>& events = client.markers().events();
    CHECK(events.size() == 3);
    CHECK(std::ranges::all_of(events, [](const TraceMarkers::Event& event) {
        return event.color == Color{255, 0, 0} && event.type == 3 && event.label == "3";
    }));
    CHECK(events.size() == 3 && events[0].sample == 100 && events[1].sample == 400 && events[2].sample == 700);
    browser.reset_trigger_counter();
    CHECK(browser.source().detected_trigger_count() == 0);

    // A double click on a trace freezes and thaws the display
    const Rect traces = client.trace_rect();
    const double y = traces.y + traces.height / 8.0;
    client.handle_pointer(pointer(PointerEvent::Type::DoubleClick, traces.x + 100, y));
    client.handle_pointer(pointer(PointerEvent::Type::Release, traces.x + 100, y));
    CHECK(browser.frozen() && frozen == std::vector<bool>{true});
    CHECK(client.channels().channel(0)->color == SweepTraceSource::frozen_color());
    browser.add_data(std::vector<Eigen::MatrixXd>{Eigen::MatrixXd::Zero(4, 50)});
    CHECK(client.sweep_cursor() == 900);
    client.handle_pointer(pointer(PointerEvent::Type::DoubleClick, traces.x + 100, y));
    client.handle_pointer(pointer(PointerEvent::Type::Release, traces.x + 100, y));
    CHECK(!browser.frozen() && (frozen == std::vector<bool>{true, false}) && client.sweep_cursor() == 950);

    // A click on a label marks the channel; MEG 0112 is bad already
    const Rect labels = client.layout().labels;
    const double lane = labels.height / 4.0;
    client.handle_pointer(pointer(PointerEvent::Type::Press, labels.x + 40, labels.y + lane * 0.5));
    client.handle_pointer(pointer(PointerEvent::Type::Release, labels.x + 40, labels.y + lane * 0.5));
    CHECK(markings == 1 && std::ranges::contains(info->bads, "MEG 0111"));
    browser.set_channel_bad(0, false);
    CHECK(markings == 2 && !std::ranges::contains(info->bads, "MEG 0111"));
    browser.set_channel_bad(0, false);
    CHECK(markings == 2);

    // Hiding bad channels and selecting channels by name leave fewer rows
    browser.set_hide_bad_channels(true);
    CHECK(browser.bad_channels_hidden() && client.channels().channel_count() == 3 && client.view().visible_channel_count() == 3);
    browser.show_channels({"MEG 0111", "STI 014"});
    CHECK(client.channels().channel_count() == 2 && client.view().visible_channel_count() == 2);
    browser.set_hide_bad_channels(false);
    browser.show_channels({});
    CHECK(client.channels().channel_count() == 4);

    // A new window keeps the cursor position within it and the time axis locked
    browser.set_window_size(2);
    CHECK(browser.source().window() == 2000 && client.view().last_file_sample() == 1999 && client.first_visible_sample() == 0);

    // The screenshot figure: background, traces, trigger lines and the sweep cursor
    const ApproximateTextMetrics metrics;
    const DisplayList figure = browser.figure(400, 200, metrics);
    CHECK(figure.width == 400.0 && figure.height == 200.0 && (figure.background == Color{10, 20, 30}));
    const bool hasCursor = std::ranges::any_of(figure.commands, [](const Command& command) {
        const auto* line = std::get_if<LineShape>(&command.shape);
        return line && line->pen.color == TraceMarkers::sweep_cursor_color();
    });
    CHECK(hasCursor && figure.commands.size() > 10);
}

//=============================================================================================================

void test_sweep_damage()
{
    // Colours per channel and scales of other kinds by their kind
    auto info = make_info();
    info->chs[2].kind = FIFFV_FNIRS_CH;
    info->chs[2].unit = FIFF_UNIT_MOL;
    RawStreamBrowser browser;
    browser.init(info);
    browser.set_window_size(1);
    browser.set_scale_map({{FIFFV_FNIRS_CH, 4e-6f}});
    CHECK(near(browser.source().amplitude_max(2), 4e-6f));
    browser.set_channel_colors({Color{1, 2, 3}, Color{4, 5, 6}});
    CHECK((browser.client().channels().channel(0)->color == Color{1, 2, 3}) && (browser.client().channels().channel(2)->color == browser.signal_color()));

    TraceBrowserClient& client = browser.client();
    client.resize(surface_size(600, 300));
    GPUFrameTarget target;
    target.pixel_width = 600;
    target.pixel_height = 300;
    browser.add_data(std::vector<Eigen::MatrixXd>{Eigen::MatrixXd::Random(4, 400)});
    CHECK(!client.frame(target).damage.has_value());

    // A block of 100 samples of the 1000 of the sweep damages about a tenth of the traces, and the chrome that changed
    browser.add_data(std::vector<Eigen::MatrixXd>{Eigen::MatrixXd::Random(4, 100)});
    const GPUFrame frame = client.frame(target);
    CHECK(frame.damage.has_value() && !frame.damage->empty());
    const Rect traces = client.trace_rect();
    bool strip = false;
    for (const GPURect& rect : frame.damage.value_or(std::vector<GPURect>{})) {
        // The strip from sample 400 to 500 of the window
        strip = strip || (rect.x <= static_cast<int>(traces.x + traces.width * 0.4) && rect.x + rect.width >= static_cast<int>(traces.x + traces.width * 0.5) && rect.width < traces.width * 0.5);
    }
    CHECK(strip);

    // Nothing changed: no damage of its own; any other change draws everything
    CHECK(!client.frame(target).damage.has_value());
    browser.add_data(std::vector<Eigen::MatrixXd>{Eigen::MatrixXd::Random(4, 10)});
    client.set_background_color({1, 1, 1});
    CHECK(!client.frame(target).damage.has_value());
    // A sweep that wraps damages its end and its start
    browser.add_data(std::vector<Eigen::MatrixXd>{Eigen::MatrixXd::Random(4, 600)});
    const GPUFrame wrapped = client.frame(target);
    CHECK(wrapped.damage.has_value() && wrapped.damage->size() >= 2);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"sweep_wrap", test_sweep_wrap},
        {"filtered", test_filtered},
        {"triggers", test_triggers},
        {"projection_and_freeze", test_projection_and_freeze},
        {"channels_and_scales", test_channels_and_scales},
        {"browser", test_browser},
        {"sweep_damage", test_sweep_damage},
    };
    for (const auto& [name, test] : tests) {
        const int before = g_failures;
        test();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", name);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
