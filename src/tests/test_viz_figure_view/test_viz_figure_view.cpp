//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_figure_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests FigureView, the toolkit-free host of interactive figures, the sensor and average layout figures,
 *           AverageLayoutPanel, ButterflyFigure and SpectrumPanel, with synthetic input and golden images.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/scene_golden.h"
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/info.h>
#include <mne/viz/figures/average_layout_figure.h>
#include <mne/viz/figures/butterfly_figure.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/channel_scale.h>
#include <mne/viz/figures/chart_figure.h>
#include <mne/viz/figures/figure_placement.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/filter_response_figure.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/text_metrics.h>
#include <mne/dsp/filter/filter_design.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/viz/figures/sensor_layout_figure.h>
#include <mne/viz/figures/vector_plot.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/panels/average_layout_panel.h>
#include <mne/viz/panels/figure_view.h>
#include <mne/viz/panels/panel.h>
#include <mne/viz/panels/panel_view.h>
#include <mne/viz/panels/spectrum_panel.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <string>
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

bool near(double a, double b, double tolerance = 1e-9)
{
    return std::abs(a - b) <= tolerance;
}

class CountingSurface : public RenderSurface
{
public:
    void request_update() override
    {
        ++updates;
    }

    std::int64_t now_ms() const override
    {
        return 0;
    }

    int updates = 0;
};

/** A 100 x 50 rectangle at the origin that records what reaches it. */
class RecordingFigure : public SceneFigure
{
public:
    Rect bounds() const override
    {
        return area;
    }

    void draw(Canvas& canvas, const TextMetrics& /*metrics*/, const Font& /*font*/) const override
    {
        canvas.set_brush(Brush::solid(Color{200, 0, 0}));
        canvas.draw_rect(area);
    }

    bool zoomable() const override
    {
        return zoom;
    }

    void resize(double width, double height) override
    {
        size = {width, height};
        if (!zoom) {
            area = {0, 0, width, 3 * height};
        }
    }

    bool press(Point point, Modifier /*modifiers*/) override
    {
        presses.push_back(point);
        return area.contains(point) && takes_press;
    }

    void release(Point point) override
    {
        releases.push_back(point);
    }

    void hover(std::optional<Point> point) override
    {
        hovered = point;
    }

    bool double_click(Point /*point*/) override
    {
        return takes_double_click;
    }

    bool band_selection_enabled() const override
    {
        return true;
    }

    void band_selected(const Rect& rect, Modifier modifiers) override
    {
        band = rect;
        band_modifiers = modifiers;
    }

    void grow()
    {
        area.width *= 2;
        changed(Change::Bounds);
    }

    Rect area{0, 0, 100, 50};
    bool zoom = true;
    bool takes_press = false;
    bool takes_double_click = false;
    Point size;
    std::vector<Point> presses;
    std::vector<Point> releases;
    std::optional<Point> hovered;
    std::optional<Rect> band;
    Modifier band_modifiers = Modifier::None;
};

PointerEvent pointer(PointerEvent::Type type, double x, double y, MouseButton button = MouseButton::None,
                     Modifier modifiers = Modifier::None)
{
    PointerEvent event;
    event.type = type;
    event.x = x;
    event.y = y;
    event.button = button;
    event.modifiers = modifiers;
    return event;
}

WheelEvent wheel(double x, double y, double delta)
{
    WheelEvent event;
    event.x = x;
    event.y = y;
    event.angle_delta_y = delta;
    return event;
}

void drag(FigureView& view, MouseButton button, Point from, Point to, Modifier modifiers = Modifier::None)
{
    view.handle_pointer(pointer(PointerEvent::Type::Press, from.x, from.y, button, modifiers));
    view.handle_pointer(pointer(PointerEvent::Type::Move, to.x, to.y));
    view.handle_pointer(pointer(PointerEvent::Type::Release, to.x, to.y, button));
}

//=============================================================================================================

void test_zoom_pan_and_fit()
{
    RecordingFigure figure;
    FigureView view(figure);
    CountingSurface surface;
    view.attach(&surface);

    // A 100 x 50 figure fills a 204 x 104 view but for the 2 px margin: 2 px per unit, centred
    view.set_view_size(204, 104);
    CHECK(view.fitted() && near(view.zoom(), 2.0));
    CHECK(near(view.map_from_scene({50, 25}).x, 102) && near(view.map_from_scene({50, 25}).y, 52));

    // One notch in zooms by 1.15 around the pointer, one notch out undoes it
    const Point anchor = view.map_to_scene({40, 30});
    CHECK(view.handle_wheel(wheel(40, 30, 120)));
    CHECK(!view.fitted() && near(view.zoom(), 2.3));
    CHECK(near(view.map_from_scene(anchor).x, 40) && near(view.map_from_scene(anchor).y, 30));
    view.handle_wheel(wheel(40, 30, -120));
    CHECK(near(view.zoom(), 2.0));

    // The right button pans
    const Point before = view.map_from_scene({0, 0});
    drag(view, MouseButton::Right, {100, 100}, {130, 80});
    CHECK(near(view.map_from_scene({0, 0}).x - before.x, 30) && near(view.map_from_scene({0, 0}).y - before.y, -20));

    // A resize keeps the zoom of a figure that is not fitted; a double click fits again
    view.set_view_size(404, 204);
    CHECK(near(view.zoom(), 2.0));
    CHECK(view.handle_pointer(pointer(PointerEvent::Type::DoubleClick, 1, 1, MouseButton::Left)));
    CHECK(view.fitted() && near(view.zoom(), 4.0));

    // A figure that grows is refitted and repainted
    const int updates = surface.updates;
    figure.grow();
    CHECK(near(view.zoom(), 2.0) && surface.updates > updates);

    // A figure that takes the double click is not refitted
    view.handle_wheel(wheel(10, 10, 120));
    figure.takes_double_click = true;
    view.handle_pointer(pointer(PointerEvent::Type::DoubleClick, 1, 1, MouseButton::Left));
    CHECK(!view.fitted());
}

//=============================================================================================================

void test_clicks_hovers_and_bands()
{
    RecordingFigure figure;
    FigureView view(figure);
    view.set_view_size(204, 104);

    // Hovers reach the figure in scene coordinates, and so does leaving the view
    view.handle_pointer(pointer(PointerEvent::Type::Move, 102, 52));
    CHECK(figure.hovered && near(figure.hovered->x, 50) && near(figure.hovered->y, 25));
    view.leave();
    CHECK(!figure.hovered);

    // A press the figure takes is released to it and spans no band
    figure.takes_press = true;
    drag(view, MouseButton::Left, {22, 12}, {42, 22});
    CHECK(figure.presses.size() == 1 && near(figure.presses[0].x, 10) && near(figure.presses[0].y, 5));
    CHECK(figure.releases.size() == 1 && near(figure.releases[0].x, 20) && !figure.band);

    // Otherwise a left drag spans a band, drawn while it is spanned and reported in scene coordinates
    figure.takes_press = false;
    view.handle_pointer(pointer(PointerEvent::Type::Press, 62, 42, MouseButton::Left, Modifier::Ctrl));
    view.handle_pointer(pointer(PointerEvent::Type::Move, 22, 2));
    CHECK(view.band() && near(view.band()->x, 22) && near(view.band()->width, 40));
    view.handle_pointer(pointer(PointerEvent::Type::Release, 22, 2, MouseButton::Left));
    CHECK(!view.band());
    CHECK(figure.band && near(figure.band->x, 10) && near(figure.band->y, 0) && near(figure.band->width, 20) &&
          near(figure.band->height, 20));
    CHECK(figure.band_modifiers == Modifier::Ctrl);
}

//=============================================================================================================

/** A figure with a fixed layout as tall as its view, e.g. the playback of MNE Analyze's inspector: zoomable() as the base. */
class FixedLayoutFigure : public SceneFigure
{
public:
    Rect bounds() const override
    {
        return Rect{0.0, 0.0, width, height};
    }

    void draw(Canvas& canvas, const TextMetrics& /*metrics*/, const Font& /*font*/) const override
    {
        canvas.set_brush(Brush::solid(Color{0, 120, 200}));
        canvas.draw_rect(Rect{10.0, 10.0, 40.0, 20.0});
    }

    void resize(double w, double h) override
    {
        width = w;
        height = h;
        changed(Change::Bounds);
    }

    double width = 0.0;
    double height = 0.0;
};

void test_fixed_layout_keeps_its_place()
{
    // A figure that lays itself out to its view is not zoomed: the wheel over it (an inspector section, a panel)
    // leaves it in place and goes on to what holds it, which scrolls
    FixedLayoutFigure figure;
    CHECK(!figure.zoomable());
    FigureView view(figure);
    view.set_view_size(327, 156);
    const Point corner = view.map_from_scene({10, 10});
    const Point far = view.map_from_scene({300, 150});
    for (const double delta : {-120.0, 120.0, -360.0, 360.0}) {
        CHECK(!view.handle_wheel(wheel(160, 80, delta)));
    }
    CHECK(near(view.zoom(), 1.0));
    CHECK(near(view.map_from_scene({10, 10}).x, corner.x) && near(view.map_from_scene({10, 10}).y, corner.y));
    CHECK(near(view.map_from_scene({300, 150}).x, far.x) && near(view.map_from_scene({300, 150}).y, far.y));
    // The layouts of sensors and averages stay zoomable
    CHECK(SensorLayoutFigure().zoomable());
}

//=============================================================================================================

void test_scrolling_figure()
{
    // A figure that is not zoomable lays itself out to the view and only scrolls
    RecordingFigure figure;
    figure.zoom = false;
    FigureView view(figure);
    view.set_view_size(200, 100);
    CHECK(near(figure.size.x, 200) && near(figure.size.y, 100));
    CHECK(near(view.zoom(), 1.0) && near(view.map_to_scene({10, 10}).y, 10));

    // A notch scrolls 48 px; the scroll stops at both ends of the 300 px tall figure
    CHECK(view.handle_wheel(wheel(10, 10, -120)));
    CHECK(near(view.map_to_scene({10, 10}).y, 58));
    view.handle_wheel(wheel(10, 10, -1200));
    CHECK(near(view.map_to_scene({0, 0}).y, 200));
    CHECK(!view.handle_wheel(wheel(10, 10, -120)));
    view.handle_wheel(wheel(10, 10, 2400));
    CHECK(near(view.map_to_scene({0, 0}).y, 0));
    view.handle_wheel(wheel(10, 10, 120));
    CHECK(near(view.zoom(), 1.0));

    // A picture lays the figure out to its own size and restores the view's layout afterwards
    const DisplayList picture = view.picture(50, 40);
    CHECK(!picture.commands.empty());
    CHECK(near(figure.size.x, 200));
}

//=============================================================================================================

void test_sensor_layout_figure()
{
    SensorLayoutFigure figure;
    int changes = 0;
    figure.set_selection_callback([&changes]() {
        ++changes;
    });
    figure.set_layout({{"MEG 0111", {0, 0}}, {"MEG 0121", {10, 0}}, {"EEG 001", {5, -5}}}, {"MEG 0121"});
    CHECK(figure.sensor_layout().sensors().size() == 3);
    CHECK(figure.sensor_layout().sensors()[0].kind == FIFFV_EEG_CH && figure.sensor_layout().sensors()[2].bad);

    // Without a selection, all shown sensors are the selection
    CHECK(figure.selection().size() == 3);
    FigureView view(figure);
    view.set_view_size(300, 300);
    const auto at = [&view](double x, double y) {
        return view.map_from_scene({10 * x, -10 * y});
    };
    const Point first = at(0, 0);
    view.handle_pointer(pointer(PointerEvent::Type::Press, first.x, first.y, MouseButton::Left));
    view.handle_pointer(pointer(PointerEvent::Type::Release, first.x, first.y, MouseButton::Left));
    CHECK(figure.selected_names() == std::vector<std::string>({"MEG 0111"}));
    CHECK(changes == 1 && figure.selection().size() == 1);

    // Ctrl+band adds to the selection
    drag(view, MouseButton::Left, at(6, 6), at(12, -1), Modifier::Ctrl);
    CHECK(figure.selected_names() == std::vector<std::string>({"MEG 0111", "MEG 0121"}));

    // A wheel notch in zooms by 1.15 around the pointer and leaves the fit; a notch out undoes it
    CHECK(view.fitted());
    const double fitted = view.zoom();
    const Point anchor = view.map_to_scene({50, 50});
    view.handle_wheel(wheel(50, 50, 120));
    CHECK(near(view.zoom(), fitted * 1.15, 1e-9) && !view.fitted());
    CHECK(near(view.map_from_scene(anchor).x, 50, 1e-9) && near(view.map_from_scene(anchor).y, 50, 1e-9));
    view.handle_wheel(wheel(50, 50, -120));
    CHECK(near(view.zoom(), fitted, 1e-9));

    // A right drag pans; a double click fits the sensors again
    const Point before = view.map_from_scene({0, 0});
    drag(view, MouseButton::Right, {100, 100}, {130, 80});
    CHECK(near(view.map_from_scene({0, 0}).x - before.x, 30, 1e-9) && near(view.map_from_scene({0, 0}).y - before.y, -20, 1e-9));
    view.handle_pointer(pointer(PointerEvent::Type::DoubleClick, 1, 1, MouseButton::Left));
    CHECK(view.fitted() && near(view.zoom(), fitted, 1e-9));

    // The picture of the view is the fitted figure at any size, in the view's font
    Font font;
    font.pixel_size = 9.0;
    view.set_font(font);
    CHECK(near(view.font().pixel_size, 9.0, 1e-12));
    const DisplayList picture = view.picture(600, 600);
    CHECK(near(picture.width, 600) && !picture.commands.empty());
    // Too small for the margins: only the background
    const DisplayList tiny = view.picture(10, 10);
    CHECK(near(tiny.width, 10) && near(tiny.height, 10));

    // Showing only some MEG sensors drops the others from the selection
    figure.set_channel_kind(FIFFV_MEG_CH);
    figure.set_selectable({"MEG 0111"});
    CHECK(figure.selected_names() == std::vector<std::string>({"MEG 0111"}));
    figure.highlight_names({"MEG 0121"});
    CHECK(figure.sensor_layout().sensors()[2].highlighted);
    figure.clear();
    CHECK(figure.sensor_layout().sensors().empty() && changes == 4);
}

//=============================================================================================================

void test_channel_scale()
{
    CHECK(default_channel_scale(FIFFV_MEG_CH, FIFF_UNIT_T_M) == 1e-15f);
    CHECK(default_channel_scale(FIFFV_MEG_CH, FIFF_UNIT_T) == 1e-12f);
    CHECK(default_channel_scale(FIFFV_EEG_CH, 0) == 1e-5f);
    CHECK(default_channel_scale(-1, 0) == 1e-9f);
    // MEG channels are keyed by unit, the others by kind; zero and NaN fall back to the default
    const std::map<int, float> scales = {{FIFF_UNIT_T, 2e-12f}, {FIFFV_EEG_CH, 0.0f}, {FIFFV_EOG_CH, std::numeric_limits<float>::quiet_NaN()}};
    CHECK(channel_scale(scales, FIFFV_MEG_CH, FIFF_UNIT_T) == 2e-12f);
    CHECK(channel_scale(scales, FIFFV_EEG_CH, 0) == 1e-5f);
    CHECK(channel_scale(scales, FIFFV_EOG_CH, 0) == 1e-6f);
}

//=============================================================================================================

void test_average_layout_panel()
{
    // Three channels: MEG 0111 (row 0), MEG 0112 (row 1, bad), EEG 001 (row 2)
    auto info = std::make_shared<mne::Info>();
    const char* names[] = {"MEG 0111", "MEG 0112", "EEG 001"};
    for (int i = 0; i < 3; ++i) {
        mne::ChannelInfo ch;
        ch.ch_name = names[i];
        ch.kind = i < 2 ? FIFFV_MEG_CH : FIFFV_EEG_CH;
        ch.unit = i < 2 ? FIFF_UNIT_T : FIFF_UNIT_V;
        info->chs.push_back(ch);
        info->ch_names.push_back(names[i]);
    }
    info->nchan = 3;
    Eigen::MatrixXd aud = Eigen::MatrixXd::Zero(3, 40);
    aud.row(0).tail(20).setConstant(0.5e-12);
    aud.row(2).tail(20).setConstant(-0.5e-5);

    AverageLayoutPanel panel;
    CHECK(panel.figure().get() == &panel.layout());
    CHECK(panel.form().fields().empty());

    // The selection names the layout positions; without info nothing is drawn yet
    std::vector<AverageLayoutFigure::Channel> selection(2);
    selection[0].name = "MEG 0111";
    selection[0].position = {-1, 0};
    selection[1].name = "EEG 001";
    selection[1].position = {1, 0};
    panel.set_selection(selection);
    EvokedAverages evoked;
    evoked.averages = {{"aud", aud.data(), 40, 3}};
    evoked.first_sample = -20;
    evoked.bad = {false, true, false};
    panel.set_evoked(evoked);
    CHECK(panel.layout().channels()[0].averages.empty());

    // The lookup gives the rows, the info the kinds and units
    panel.set_info(info);
    panel.set_channel_lookup([&info](const std::string& name) {
        for (std::size_t i = 0; i < info->ch_names.size(); ++i) {
            if (info->ch_names[i] == name) {
                return static_cast<int>(i);
            }
        }
        return -1;
    });
    const AverageLayoutFigure& layout = panel.layout();
    CHECK(layout.channels()[1].number == 2 && layout.channels()[1].kind == FIFFV_EEG_CH);
    CHECK(layout.channels()[1].averages.size() == 1 && layout.channels()[1].averages[0].data == aud.data() + 2);
    CHECK(layout.channels()[0].first_sample == -20 && !layout.channels()[0].bad);

    // The tiles take the scale of their channel kind and the colour of their average
    panel.set_scale_map({{FIFF_UNIT_T, 1e-12f}, {FIFFV_EEG_CH, 1e-5f}});
    panel.set_average_colors({{"aud", Color{255, 0, 0}}});
    AverageLayout tiles = layout.average_layout();
    CHECK(tiles.tiles().size() == 2 && near(tiles.tiles()[0].max_value, 1e-12, 1e-20));
    CHECK(tiles.tiles()[0].traces.size() == 1 && tiles.tiles()[0].traces[0].color == (Color{255, 0, 0}));
    CHECK(near(tiles.tiles()[0].traces[0].samples.back(), 0.5e-12, 1e-20));
    CHECK(near(tiles.tiles()[1].traces[0].samples.back(), -0.5e-5, 1e-12));

    panel.set_single_average_color(Color{0, 0, 0});
    CHECK(panel.average_colors().at("aud") == (Color{0, 0, 0}) && layout.signal_color() == (Color{0, 0, 0}));
    panel.set_average_activation({{"aud", false}});
    CHECK(layout.average_layout().tiles()[0].traces.empty() && !panel.average_activation().at("aud"));

    // A bad row is marked; clearing the evoked set keeps the tiles but drops the averages
    panel.set_channel_lookup([](const std::string& name) {
        return name == "MEG 0111" ? 1 : -1;
    });
    CHECK(layout.channels()[0].bad && layout.channels()[1].averages.empty());
    panel.clear_evoked();
    CHECK(layout.channels().size() == 2 && layout.channels()[0].averages.empty());

    // Pressing a tile enlarges its name until the release
    FigureView view(panel.layout());
    view.set_view_size(400, 200);
    const Point centre = view.map_from_scene(AverageLayout::box_at({-1, 0}).center());
    view.handle_pointer(pointer(PointerEvent::Type::Press, centre.x, centre.y, MouseButton::Left));
    CHECK(near(layout.average_layout().tiles()[0].name_size, 6.0));
    view.handle_pointer(pointer(PointerEvent::Type::Release, centre.x, centre.y, MouseButton::Left));
    CHECK(near(layout.average_layout().tiles()[0].name_size, 3.0));
}

//=============================================================================================================

std::vector<std::string> texts(const DisplayList& list)
{
    std::vector<std::string> result;
    for (const Command& command : list.commands) {
        if (const auto* text = std::get_if<TextShape>(&command.shape)) {
            result.push_back(text->text);
        }
    }
    return result;
}

bool contains(const std::vector<std::string>& list, const std::string& text)
{
    return std::ranges::find(list, text) != list.end();
}

//=============================================================================================================

void test_spectrum_panel()
{
    // 3 channels at 1000 Hz, 101 bins of 5 Hz up to 500 Hz; channel 0 peaks at 100 Hz (bin 20)
    auto info = std::make_shared<mne::Info>();
    const char* names[] = {"MEG 0111", "MEG 0112", "EEG 001"};
    for (const char* name : names) {
        mne::ChannelInfo ch;
        ch.ch_name = name;
        info->chs.push_back(ch);
        info->ch_names.push_back(name);
    }
    info->nchan = 3;
    info->sfreq = 1000.0;
    Eigen::MatrixXd spectrum = Eigen::MatrixXd::Constant(3, 101, 1.0);
    for (int b = 0; b < 101; ++b) {
        spectrum(0, b) = 1.0 + 9.0 * std::exp(-0.5 * std::pow((b - 20) / 2.0, 2));
    }

    SpectrumPanel panel;
    SpectrumFigure& figure = panel.spectrum();
    CHECK(panel.figure().get() == &figure && !figure.zoomable());
    // Spectra before the channels are known are dropped; bounds set before apply with the first spectra
    panel.form().set_value("upper", 40.0);
    panel.add_data(spectrum);
    CHECK(figure.table().bins() == 0);
    panel.init(info, SpectrumTable::Scale::Linear);
    panel.add_data(spectrum);
    CHECK(figure.table().row_count() == 3 && figure.table().bins() == 101 && figure.table().upper_bin() < 20);

    // The user's bounds are reported; the lower one stays below the upper one
    std::vector<float> bounds;
    panel.set_bounds_callback([&bounds](float lower, float upper) {
        bounds = {lower, upper};
    });
    panel.form().set_value("upper", 500.0);
    CHECK(bounds.size() == 2 && near(bounds[1], 500.0) && figure.table().upper_bin() == 100);
    panel.form().set_value("lower", 600.0);
    CHECK(near(panel.lower_bound(), 500.0));
    panel.set_boundaries(0.0f, 500.0f);

    // One 140 px row per channel across the view, scrolled by the host
    FigureView view(figure);
    view.set_view_size(480, 300);
    CHECK(near(figure.bounds().width, 480) && near(figure.bounds().height, 3 * SpectrumFigure::row_height));
    CHECK(view.handle_wheel(wheel(10, 10, -120)) && near(view.map_to_scene({0, 0}).y, 48));
    view.fit_to_contents();

    // Names, and a grid labelled at 100..400 Hz
    std::vector<std::string> drawn = texts(view.draw());
    CHECK(contains(drawn, "MEG 0111") && contains(drawn, "EEG 001"));
    CHECK(contains(drawn, "100Hz") && contains(drawn, "400Hz") && !contains(drawn, "0Hz"));

    // The pointer over the peak of row 0 reads out its bin; the plot starts right of the names
    const double plotWidth = 480 - SpectrumFigure::name_width;
    const double peakX = SpectrumFigure::name_width + 0.2 * plotWidth;
    view.handle_pointer(pointer(PointerEvent::Type::Move, peakX, 70));
    std::optional<SpectrumFigure::Readout> readout = figure.readout();
    CHECK(readout && readout->row == 0 && readout->bin == 20);
    CHECK(readout && near(readout->value, 10.0) && near(readout->frequency, 100.0, 1e-6));
    drawn = texts(view.draw());
    CHECK(contains(drawn, "10 [dB], 100 [Hz]"));
    // Over the names, or after leaving, there is no read-out
    view.handle_pointer(pointer(PointerEvent::Type::Move, 10, 70));
    CHECK(!figure.readout());
    view.handle_pointer(pointer(PointerEvent::Type::Move, peakX, 70 + SpectrumFigure::row_height));
    CHECK(figure.readout() && figure.readout()->row == 1);
    view.leave();
    CHECK(!figure.readout());

    // Narrowing the bounds to 50..150 Hz stretches the band: the peak moves to the centre
    panel.set_boundaries(50.0f, 150.0f);
    CHECK(figure.table().lower_bin() == 9 && figure.table().upper_bin() == 31);
    view.handle_pointer(pointer(PointerEvent::Type::Move, SpectrumFigure::name_width + 0.5 * plotWidth, 70));
    CHECK(figure.readout() && figure.readout()->bin == 20);
    panel.set_boundaries(0.0f, 500.0f);

    // A double click freezes the spectra while new data arrive, and a second thaws them
    CHECK(view.handle_pointer(pointer(PointerEvent::Type::DoubleClick, peakX, 70, MouseButton::Left)));
    CHECK(figure.table().frozen());
    panel.add_data(spectrum * 2.0);
    CHECK(near((*figure.table().spectrum(0))[20], 10.0));
    view.handle_pointer(pointer(PointerEvent::Type::DoubleClick, peakX, 70, MouseButton::Left));
    CHECK(!figure.table().frozen() && near((*figure.table().spectrum(0))[20], 20.0));

    // A selection of channels shows fewer rows
    figure.select({2});
    CHECK(figure.table().row_count() == 1 && near(figure.bounds().height, SpectrumFigure::row_height));
    figure.reset_selection();

    // A log scale labels the decades
    panel.init(info, SpectrumTable::Scale::Log);
    panel.add_data(spectrum);
    drawn = texts(view.draw());
    CHECK(contains(drawn, "10Hz") && contains(drawn, "100Hz"));

    // Two rows with the read-out over the peak, drawn with the bundled fonts
    panel.init(info, SpectrumTable::Scale::Linear);
    panel.add_data(spectrum);
    const auto fonts = std::make_shared<FontLibrary>();
    const FontTextMetrics metrics(fonts);
    view.set_text_metrics(&metrics);
    GPUFrameTarget target;
    target.pixel_width = 480;
    target.pixel_height = 280;
    view.set_view_size(480, 280);
    view.handle_pointer(pointer(PointerEvent::Type::Move, peakX, 70));
    SoftwareRenderer renderer;
    renderer.set_fonts(fonts);
    CHECK(scene_golden::matches_png(renderer.render(view.frame(target), view.resources()), GOLDEN_DIR "/spectrum_panel.png"));
}

//=============================================================================================================

void test_butterfly_figure()
{
    // A magnetometer, a gradiometer, an EEG and a bad EOG channel; 100 samples at 1 kHz, 20 before the stimulus
    const int kinds[] = {FIFFV_MEG_CH, FIFFV_MEG_CH, FIFFV_EEG_CH, FIFFV_EOG_CH};
    const int units[] = {FIFF_UNIT_T, FIFF_UNIT_T_M, FIFF_UNIT_V, FIFF_UNIT_V};
    Eigen::MatrixXd aud = Eigen::MatrixXd::Zero(4, 100);
    for (int s = 20; s < 100; ++s) {
        aud(0, s) = std::sin((s - 20) / 10.0) * 0.8e-12;
        aud(1, s) = std::cos((s - 20) / 15.0) * 0.5e-10;
        aud(2, s) = -std::sin((s - 20) / 20.0) * 0.6e-5;
        aud(3, s) = 0.4e-4;
    }
    // A row of the evoked data per channel: its average starts at its row of the column-major data, a stride apart
    std::vector<ButterflyFigure::Channel> channels(4);
    for (int row = 0; row < 4; ++row) {
        channels[row].kind = kinds[row];
        channels[row].unit = units[row];
        channels[row].bad = row == 3;
        channels[row].averages = {{"aud", aud.data() + row, 100, 4}};
    }
    ButterflyFigure::Timing timing;
    timing.samples = 100;
    timing.pre_stim_samples = 20;
    timing.sfreq = 1000.0f;
    timing.baseline_from = -0.02f;
    timing.baseline_to = 0.0f;

    ButterflyFigure figure;
    CHECK(!figure.zoomable());
    figure.set_timing(timing);
    CHECK(figure.channels().empty() && figure.timing().samples == 100);
    figure.set_channels(channels);
    CHECK(figure.channels().size() == 4 && figure.channels()[1].unit == FIFF_UNIT_T_M && figure.channels()[3].bad);
    CHECK(figure.channels()[2].averages.size() == 1 && figure.channels()[2].averages[0].data == aud.data() + 2);

    // Only selected channels of shown modalities are drawn, with their active averages
    CHECK(!figure.shown(0) && figure.plot().channels().empty());
    figure.set_selected_channels({0, 1, 2, 3});
    CHECK(figure.selected_channels() == std::vector<int>({0, 1, 2, 3}));
    CHECK(!figure.shown(0));
    figure.set_modality_map({{"MAG", true}, {"GRAD", false}});
    CHECK(figure.shown(0) && !figure.shown(1) && !figure.shown(2));
    CHECK(figure.plot().channels().size() == 1 && figure.plot().channels()[0].traces.empty());
    figure.set_average_activation({{"aud", true}});
    figure.set_scale_map({{FIFF_UNIT_T, 2e-12f}});
    ButterflyPlot plot = figure.plot();
    CHECK(plot.channels().size() == 1 && plot.channels()[0].traces.size() == 1);
    CHECK(near(plot.channels()[0].max_value, 2e-12, 1e-20));
    CHECK(plot.channels()[0].traces[0].samples.size() == 100);
    CHECK(near(plot.channels()[0].traces[0].samples[30], aud(0, 30), 1e-24));
    CHECK(plot.channels()[0].traces[0].color == Color::black());
    figure.set_average_colors({{"aud", Color{0, 0, 200}}});
    CHECK(figure.plot().channels()[0].traces[0].color == (Color{0, 0, 200}));
    figure.set_signal_color(Color{0, 120, 0});
    CHECK(figure.signal_color() == (Color{0, 120, 0}));

    // All modalities: the bad EOG channel is faint
    figure.set_modality_map({{"MAG", true}, {"GRAD", true}, {"EEG", true}, {"EOG", true}, {"MISC", true}});
    plot = figure.plot();
    CHECK(plot.channels().size() == 4 && plot.channels()[3].bad && !plot.channels()[2].bad);
    figure.set_selected_channels({2});
    CHECK(figure.plot().channels().size() == 1 && figure.shown(2) && !figure.shown(0));
    figure.set_selected_channels({0, 1, 2, 3});
    figure.set_average_activation({{"aud", false}});
    CHECK(figure.plot().channels()[0].traces.empty());
    figure.set_average_activation({{"aud", true}});

    // The figure lays itself out to the view; the picture holds the stimulus and the time axis in the foreground
    FigureView view(figure);
    view.set_view_size(300, 150);
    CHECK(near(figure.bounds().width, 300) && near(figure.bounds().height, 150));
    figure.set_foreground(Color{0, 0, 120});
    const DisplayList picture = figure.picture(300, 150, Font{});
    CHECK(near(picture.width, 300) && contains(texts(picture), "0ms / Stimulus") && contains(texts(picture), "50ms"));
    const std::size_t paths = std::ranges::count_if(picture.commands, [](const Command& command) {
        return std::holds_alternative<PathShape>(command.shape);
    });
    CHECK(paths == 4);
    const bool zeroLine = std::ranges::any_of(picture.commands, [](const Command& command) {
        const auto* line = std::get_if<LineShape>(&command.shape);
        return line && near(line->from.y, 75) && near(line->to.y, 75) && line->pen.color == (Color{0, 0, 120});
    });
    CHECK(zeroLine);
    CHECK(contains(texts(view.draw()), "0ms / Stimulus"));

    // A double click reports when wanted, otherwise it is left to the host
    CHECK(!figure.double_click({10, 10}));
    int doubleClicks = 0;
    figure.set_double_click_handler([&doubleClicks]() {
        ++doubleClicks;
    });
    view.handle_pointer(pointer(PointerEvent::Type::DoubleClick, 10, 10, MouseButton::Left));
    CHECK(doubleClicks == 1);

    // The averages over a dark background with a light foreground, drawn with the bundled fonts
    figure.set_background(Color{20, 20, 40});
    figure.set_foreground(Color{230, 230, 230});
    figure.set_average_colors({{"aud", Color{255, 200, 0}}});
    figure.set_scale_map({{FIFF_UNIT_T, 1e-12f}, {FIFF_UNIT_T_M, 1e-10f}, {FIFFV_EEG_CH, 1e-5f}, {FIFFV_EOG_CH, 1e-4f}});
    const auto fonts = std::make_shared<FontLibrary>();
    const FontTextMetrics metrics(fonts);
    view.set_text_metrics(&metrics);
    GPUFrameTarget target;
    target.pixel_width = 320;
    target.pixel_height = 160;
    view.set_view_size(320, 160);
    SoftwareRenderer renderer;
    renderer.set_fonts(fonts);
    CHECK(scene_golden::matches_png(renderer.render(view.frame(target), view.resources()), GOLDEN_DIR "/butterfly_figure.png"));

    // A dashed line every 50 ms, also before a longer pre-stimulus interval
    ButterflyFigure::Timing longer = timing;
    longer.samples = 100;
    longer.pre_stim_samples = 80;
    figure.set_timing(longer);
    const std::vector<std::string> labels = texts(figure.picture(300, 150, Font{}));
    CHECK(contains(labels, "-50ms") && contains(labels, "0ms / Stimulus"));

    // Without the averages only the background is left
    figure.set_timing({});
    figure.set_channels({});
    CHECK(figure.channels().empty() && figure.timing().samples == 0 && figure.plot().channels().empty());
}

//=============================================================================================================

void test_filter_response_figure()
{
    // A 100-tap low pass at 20 Hz of 200 Hz data: its response from 0 to the Nyquist frequency, drawn with its name
    const mne::FilterKernel filter("lp", 0, 100, 0.2, 0.0, 0.05, 200.0, 0);
    FilterResponseFigure figure;
    figure.set_filter(filter);
    CHECK(!figure.zoomable() && !figure.plot().magnitude_db().empty() && near(figure.plot().nyquist(), 100.0));
    figure.resize(320.0, 200.0);
    CHECK(near(figure.bounds().width, 320.0) && near(figure.bounds().height, 200.0));
    const ApproximateTextMetrics metrics;
    const auto curve_and_title = [&filter](const DisplayList& list) {
        bool curve = false;
        bool title = false;
        for (const Command& command : list.commands) {
            if (const auto* path = std::get_if<PathShape>(&command.shape)) {
                curve = curve || path->points.size() > 10;
            } else if (const auto* text = std::get_if<TextShape>(&command.shape)) {
                title = title || text->text == filter.name();
            }
        }
        return curve && title;
    };
    Canvas canvas(320.0, 200.0);
    figure.draw(canvas, metrics, Font{});
    CHECK(curve_and_title(canvas.display_list()));

    // The picture at another size, as for export, leaves the figure's own size alone
    const DisplayList picture = figure.picture(640.0, 400.0, metrics, Font{});
    CHECK(near(picture.width, 640.0) && curve_and_title(picture) && near(figure.bounds().width, 320.0));
    // A figure without a double-click action leaves it to the host
    CHECK(!figure.double_click({10, 10}));

    // Designed filters as applied: the band-pass and the notch of the sample data in cascade
    const double sfreq = 600.614990234375;
    const mne::Expected<mne::DesignedFilter> band = mne::create_filter(sfreq, 1.0, 40.0, mne::FilterDesign{});
    const mne::Expected<mne::DesignedFilter> notch = mne::create_notch_filter(sfreq, {60.0}, mne::NotchDesign{});
    CHECK(band.has_value() && notch.has_value());
    FilterResponseFigure designed;
    designed.set_filters({&*band, &*notch}, "1-40 Hz and 60 Hz");
    const FilterResponsePlot& plot = designed.plot();
    // The magnitude is the product of both responses, in dB re 1, on 16385 frequencies from 0 to Nyquist
    const std::vector<double> db = plot.magnitude_db();
    CHECK(db.size() == 16385 && near(plot.nyquist(), sfreq / 2.0));
    const auto at = [&](double hz) {
        return static_cast<std::size_t>(std::lround(hz / (sfreq / 2.0) * 16384.0));
    };
    const double hz = static_cast<double>(at(10.0)) * (sfreq / 2.0) / 16384.0;
    const double expected = 20.0 * std::log10(std::abs(mne::filter_response(*band, hz)) * std::abs(mne::filter_response(*notch, hz)));
    CHECK(std::abs(db[at(10.0)] - expected) < 1e-9);
    // Zero phase: no group delay where the gain is above -60 dB, undefined (NaN) in the stop band
    CHECK(plot.group_delay()[at(10.0)] == 0.0 && std::isnan(plot.group_delay()[at(150.0)]));
    // The edges of both filters marked; the impulse response of the cascade centred on 0
    CHECK(std::ranges::find(plot.cutoffs(), 60.0) != plot.cutoffs().end() && std::ranges::find(plot.cutoffs(), 40.0) != plot.cutoffs().end());
    CHECK(std::ranges::find(plot.stop_edges(), 50.0) != plot.stop_edges().end());
    CHECK(!plot.impulse_response().empty());
}

//=============================================================================================================

void test_butterfly_axes()
{
    // Two gradiometers and an EEG channel, two averages; 51 samples at 500 Hz, 10 before the stimulus
    Eigen::MatrixXd aud = Eigen::MatrixXd::Zero(3, 51);
    Eigen::MatrixXd vis = Eigen::MatrixXd::Zero(3, 51);
    for (int s = 0; s < 51; ++s) {
        aud(0, s) = 3e-11;
        aud(1, s) = -4e-11;
        vis(0, s) = 1e-11;
        vis(1, s) = 1e-11;
        aud(2, s) = 5e-6;
    }
    const int kinds[] = {FIFFV_MEG_CH, FIFFV_MEG_CH, FIFFV_EEG_CH};
    const int units[] = {FIFF_UNIT_T_M, FIFF_UNIT_T_M, FIFF_UNIT_V};
    std::vector<ButterflyFigure::Channel> channels;
    for (int c = 0; c < 3; ++c) {
        ButterflyFigure::Channel channel;
        channel.kind = kinds[c];
        channel.unit = units[c];
        channel.averages = {{"aud", aud.data() + c, 51, 3}, {"vis", vis.data() + c, 51, 3}};
        channels.push_back(std::move(channel));
    }
    channels[1].color = Color{0, 150, 0};
    ButterflyFigure figure;
    figure.set_channels(std::move(channels));
    ButterflyFigure::Timing timing;
    timing.samples = 51;
    timing.pre_stim_samples = 10;
    timing.sfreq = 500.0f;
    timing.time_spacers = false;
    figure.set_timing(timing);
    figure.set_selected_channels({0, 1, 2});
    figure.set_modality_map({{"GRAD", true}});
    figure.set_average_activation({{"aud", true}, {"vis", true}});
    figure.set_average_colors({{"aud", Color{200, 0, 0}}});
    figure.set_scale_map({{FIFF_UNIT_T_M, 1e-10f}});

    // A channel colour wins over the colours of the averages
    ButterflyPlot plot = figure.plot();
    CHECK(plot.channels().size() == 2 && !plot.axes() && plot.gfp().empty());
    CHECK(plot.channels()[0].traces[0].color == (Color{200, 0, 0}) && plot.channels()[0].traces[1].color == Color::black());
    CHECK(plot.channels()[1].traces[0].color == (Color{0, 150, 0}) && plot.channels()[1].traces[1].color == (Color{0, 150, 0}));

    // The axes take the unit and scale of the first shown channel
    int changes = 0;
    figure.add_listener([&changes](SceneFigure::Change) {
        ++changes;
    });
    figure.set_axes(true);
    figure.set_title("aud, vis");
    CHECK(figure.axes_shown() && figure.title() == "aud, vis" && changes == 2);
    plot = figure.plot();
    CHECK(plot.axes() && plot.axes()->unit == "fT/cm" && plot.axes()->unit_factor == 1e13 && plot.axes()->title == "aud, vis");
    CHECK(near(plot.axes()->max_value, 1e-10, 1e-16));

    // The global field power of each average over the shown good channels, in its colour or the default
    figure.set_gfp(true);
    CHECK(figure.gfp_shown());
    plot = figure.plot();
    CHECK(plot.gfp().size() == 2 && plot.gfp()[0].samples.size() == 51);
    CHECK(near(plot.gfp()[0].samples[7], std::sqrt((9e-22 + 16e-22) / 2.0), 1e-20) && near(plot.gfp()[1].samples[0], 1e-11, 1e-20));
    CHECK(plot.gfp()[0].color == (Color{200, 0, 0}) && plot.gfp()[1].color == (Color{108, 92, 231}));

    // Under the pointer a crosshair reads the time and value; it is not part of the picture
    figure.resize(400, 300);
    const Rect area = plot.plot_area(400, 300);
    const int zeroRow = static_cast<int>(area.height) / 2;
    const Point at{area.x + 1.0 + (area.width - 2.0) * 20.0 / 50.0, area.y + zeroRow};
    const int before = changes;
    figure.hover(at);
    CHECK(figure.cursor() && changes == before + 1);
    Canvas canvas(400, 300);
    figure.draw(canvas, ApproximateTextMetrics(), Font{});
    const std::vector<std::string> drawn = texts(canvas.take());
    CHECK(contains(drawn, "20.0 ms, 0.0 fT/cm") && contains(drawn, "aud, vis") && contains(drawn, "Time (ms)"));
    CHECK(!contains(texts(figure.picture(400, 300, Font{})), "20.0 ms, 0.0 fT/cm"));
    figure.hover(std::nullopt);
    CHECK(!figure.cursor() && changes == before + 2);

    // A title too wide for the axes drops its " · " parts from the end, then ends in an ellipsis
    const ApproximateTextMetrics approx;
    Font bold;
    bold.bold = true;
    figure.set_title("Left Auditory \xC2\xB7 203 gradiometers \xC2\xB7 55 averages");
    const double fullWidth = approx.advance(bold, figure.title());
    const double firstTwo = approx.advance(bold, "Left Auditory \xC2\xB7 203 gradiometers");
    const auto drawnTitle = [&](double width) {
        figure.resize(width, 300);
        Canvas narrow(width, 300);
        figure.draw(narrow, approx, Font{});
        for (const std::string& text : texts(narrow.take())) {
            if (text.starts_with("Left")) {
                return text;
            }
        }
        return std::string();
    };
    const double margins = 400.0 - plot.plot_area(400, 300).width;
    CHECK(drawnTitle(fullWidth + margins + 4.0) == figure.title());
    CHECK(drawnTitle(firstTwo + margins + 4.0) == "Left Auditory \xC2\xB7 203 gradiometers");
    const std::string shortened = drawnTitle(approx.advance(bold, "Left Aud") + margins + 12.0);
    CHECK(shortened.starts_with("Left") && shortened.ends_with("\xE2\x80\xA6") && approx.advance(bold, shortened) <= approx.advance(bold, "Left Aud") + 12.0);
    figure.set_title("aud, vis");
    figure.resize(400, 300);

    // EEG reads in microvolts with two decimals
    figure.set_modality_map({{"EEG", true}});
    figure.set_scale_map({{FIFFV_EEG_CH, 1e-5f}});
    figure.hover(Point{at.x, area.y});
    Canvas eeg(400, 300);
    figure.draw(eeg, ApproximateTextMetrics(), Font{});
    CHECK(figure.plot().axes()->unit == "\u00b5V" && contains(texts(eeg.take()), "20.0 ms, 10.00 \u00b5V"));
}

//=============================================================================================================

void test_golden()
{
    // A sensor layout with a selection and a rubber band, through the GPU frame of the view
    SensorLayoutFigure figure;
    std::map<std::string, Point> layout;
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 4; ++column) {
            layout.emplace("MEG " + std::to_string(row * 4 + column + 1), Point{8.0 * column, -8.0 * row});
        }
    }
    figure.set_layout(layout, {"MEG 6"});
    figure.select_names({"MEG 1", "MEG 2"});
    figure.highlight_names({"MEG 12"});

    const auto fonts = std::make_shared<FontLibrary>();
    const FontTextMetrics metrics(fonts);
    FigureView view(figure);
    view.set_text_metrics(&metrics);
    GPUFrameTarget target;
    target.pixel_width = 320;
    target.pixel_height = 240;
    const GPUFrame frame = view.frame(target);
    CHECK(frame.passes.size() == 1 && frame.passes[0].draws.size() == 1);
    // A band from the gap between the sensors over the lower right ones
    const Point from = view.map_from_scene({40, 120});
    const Point to = view.map_from_scene({230, 190});
    view.handle_pointer(pointer(PointerEvent::Type::Press, from.x, from.y, MouseButton::Left, Modifier::Ctrl));
    view.handle_pointer(pointer(PointerEvent::Type::Move, to.x, to.y));
    CHECK(view.band().has_value());

    SoftwareRenderer renderer;
    renderer.set_fonts(fonts);
    const Image image = renderer.render(view.frame(target), view.resources());
    CHECK(image.width == 320 && image.pixel(1, 1) == (Color{255, 255, 255}));
    CHECK(scene_golden::matches_png(image, GOLDEN_DIR "/figure_view.png"));

    // Averages of a 3 x 2 grid of EEG sensors, one of them bad
    auto info = std::make_shared<mne::Info>();
    Eigen::MatrixXd evoked = Eigen::MatrixXd::Zero(6, 200);
    std::vector<AverageLayoutFigure::Channel> selection;
    for (int i = 0; i < 6; ++i) {
        mne::ChannelInfo ch;
        ch.ch_name = "EEG " + std::to_string(i + 1);
        ch.kind = FIFFV_EEG_CH;
        info->chs.push_back(ch);
        for (int s = 50; s < 200; ++s) {
            evoked(i, s) = std::sin((s - 50) / 25.0) * (i + 1) * 1.5e-6;
        }
        AverageLayoutFigure::Channel tile;
        tile.name = ch.ch_name;
        tile.number = i;
        const int row = i / 3;
        tile.position = {1.4 * (i % 3), -1.0 * row};
        selection.push_back(std::move(tile));
    }
    AverageLayoutPanel panel;
    panel.set_info(info);
    panel.set_selection(std::move(selection));
    panel.set_scale_map({{FIFFV_EEG_CH, 1e-5f}});
    EvokedAverages averages;
    averages.averages = {{"aud", evoked.data(), 200, 6}};
    averages.first_sample = -50;
    averages.bad = {false, false, false, false, true, false};
    panel.set_evoked(std::move(averages));
    FigureView averageView(*panel.figure());
    averageView.set_text_metrics(&metrics);
    const Image tiles = renderer.render(averageView.frame(target), averageView.resources());
    CHECK(scene_golden::matches_png(tiles, GOLDEN_DIR "/average_layout_panel.png"));
}


// Sets or (with nullptr) removes MNE_CPP_FIGURE_DIR
void set_figure_dir(const char* value)
{
#ifdef _WIN32
    _putenv_s("MNE_CPP_FIGURE_DIR", value ? value : "");
#else
    if (value) {
        setenv("MNE_CPP_FIGURE_DIR", value, 1);
    } else {
        unsetenv("MNE_CPP_FIGURE_DIR");
    }
#endif
}

std::string png_caption(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    for (const mne::PNGText& chunk : mne::RasterImage::png_text(bytes)) {
        if (chunk.keyword == "Description") {
            return chunk.value;
        }
    }
    return {};
}

void test_figure_writer()
{
    const std::filesystem::path dir = std::filesystem::path(OUTPUT_DIR) / "figure_writer";
    std::filesystem::remove_all(dir);
    const mne::RasterImage plain(40, 30, mne::RGB{200, 30, 40});

    // Nothing is written without MNE_CPP_FIGURE_DIR
    set_figure_dir(nullptr);
    CHECK(!FigureWriter::enabled() && FigureWriter::directory().empty() && FigureWriter::next_path("a").empty());
    CHECK(FigureWriter::save(plain, "a", "First").empty());
    CHECK(!std::filesystem::exists(dir));

    // With it, figures are numbered in the order they are saved, captioned and their directory is created
    set_figure_dir((dir / "figures").string().c_str());
    CHECK(FigureWriter::enabled() && FigureWriter::directory() == dir / "figures");
    const std::filesystem::path first = FigureWriter::save(plain, "a", "First figure");
    Canvas canvas(100, 50, Color::white());
    canvas.set_brush(Brush::solid({70, 130, 180}));
    canvas.draw_rect({10, 10, 30, 20});
    canvas.draw_text(Rect{0, 30, 100, 20}, Align::Center, "Scene");
    const std::filesystem::path second = FigureWriter::save(canvas.take(), "b c/d", "Second figure, 3 \u00b5V \u2265 0");
    Image rgba = Image::transparent(8, 6);
    rgba.set_pixel(1, 1, Color{0, 0, 255, 255});
    const std::filesystem::path third = FigureWriter::save(rgba, "rgba", "Third");
    const std::filesystem::path reserved = FigureWriter::next_path("next");
    CHECK(FigureWriter::save(mne::RasterImage(0, 0), "empty", "Empty").empty());
    set_figure_dir(nullptr);

    CHECK(first.filename() == "01_a.png" && second.filename() == "02_b_c_d.png" && third.filename() == "03_rgba.png");
    CHECK(reserved.filename() == "04_next.png" && !std::filesystem::exists(reserved));
    CHECK(png_caption(first) == "First figure");
    CHECK(png_caption(second) == "Second figure, 3 \u00b5V \u2265 0");
    const mne::Expected<mne::RasterImage> figure = mne::RasterImage::load_png(second);
    // Twice the figure size; the rectangle is filled
    CHECK(figure && figure->width() == 200 && figure->height() == 100 && figure->pixel(50, 30) == (mne::RGB{70, 130, 180}));
    // Transparent pixels of an RGBA image are white
    const mne::Expected<mne::RasterImage> composed = mne::RasterImage::load_png(third);
    CHECK(composed && composed->pixel(0, 0) == (mne::RGB{255, 255, 255}) && composed->pixel(1, 1) == (mne::RGB{0, 0, 255}));

    // An export to a file of the user's choice, whatever MNE_CPP_FIGURE_DIR says, in the format of its extension
    Canvas exported(60, 40, Color::white());
    exported.set_brush(Brush::solid({70, 130, 180}));
    exported.draw_rect({0, 0, 30, 40});
    const DisplayList picture = exported.take();
    std::filesystem::create_directories(dir);
    CHECK(FigureWriter::write(picture, dir / "plot.svg").has_value());
    {
        // Closed before the directory is removed: Windows does not delete open files
        std::ifstream svg(dir / "plot.svg");
        const std::string svgText((std::istreambuf_iterator<char>(svg)), std::istreambuf_iterator<char>());
        CHECK(svgText.find("<svg") != std::string::npos);
    }
    CHECK(FigureWriter::write(picture, dir / "plot.PNG", 2.0).has_value());
    const mne::Expected<mne::RasterImage> png = mne::RasterImage::load_png(dir / "plot.PNG");
    CHECK(png && png->width() == 120 && png->height() == 80 && png->pixel(10, 10) == (mne::RGB{70, 130, 180}));
    const mne::Expected<void> unsupported = FigureWriter::write(picture, dir / "plot.pdf");
    CHECK(!unsupported && unsupported.error().code == mne::ErrorCode::Unsupported && !std::filesystem::exists(dir / "plot.pdf"));
    CHECK(!FigureWriter::write(picture, dir / "missing" / "plot.svg"));
    std::error_code removed;
    std::filesystem::remove_all(dir, removed);
    CHECK(!removed);
}

//=============================================================================================================

void test_figure_placement()
{
    const mne::TemporaryDirectory tmp("test_figure_placement");
    const mne::RasterImage plain(40, 30, mne::RGB{200, 30, 40});

    // What a figure shows where: a peak of each hemisphere, a sensor by position and channel, a cursor in a voxel
    FigurePlacement placement(FIFFV_COORD_HEAD);
    placement.set_surface("inflated");
    placement.set_time(0.1);
    Eigen::VectorXf lh = Eigen::VectorXf::Zero(5);
    lh(3) = -4.0f;
    lh(1) = 2.0f;
    placement.add_peak("peak", 0, lh);
    placement.add_peak("peak", 1, Eigen::VectorXf::Zero(4)); // nothing drawn, no peak
    placement.add("sensor").at(mne::Position(Eigen::Vector3f(0.01f, -0.02f, 0.1f), FIFFV_COORD_HEAD)).at_channel("MEG 0111").on_layout(-3.0, 4.0).with_name("left").at_time(0.25);
    placement.add("cursor").in_voxel(171, 93, 113);
    CHECK(placement.points().size() == 3 && placement.points()[0].vertex() == mne::VertexIndex(3) && placement.points()[0].value() == -4.0);

    // Not written without a figure; next to it otherwise, named after it
    CHECK(placement.save({}).empty());
    set_figure_dir(mne::utf8_from_path(tmp.path()).c_str());
    const std::filesystem::path figure = FigureWriter::save(plain, "field", "Field");
    const std::filesystem::path record = placement.save(figure);
    set_figure_dir(nullptr);
    // Figures are numbered per process: NN_field.png gets NN_field.placement.json
    const std::string stem = mne::utf8_from_path(figure.stem());
    CHECK(stem.ends_with("_field") && record == tmp.path() / (stem + ".placement.json") && std::filesystem::exists(record));

    std::ifstream in(record);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const mne::JSONDocument json = mne::JSONDocument::from_json(text);
    CHECK(json["format"].to_string() == "mne-cpp-figure-placement/1" && json["figure"].to_string() == stem + ".png");
    CHECK(json["frame"].to_string() == "head" && json["surface"].to_string() == "inflated" && std::abs(json["time_ms"].to_double() - 100.0) < 1e-9);
    const mne::JSONArray& points = json["points"].to_array();
    CHECK(points.size() == 3);
    if (points.size() == 3) {
        const mne::JSONObject& peak = points[0].to_object();
        CHECK(peak["role"].to_string() == "peak" && peak["hemi"].to_string() == "lh" && peak["vertex"].to_int() == 3 && peak["value"].to_double() == -4.0);
        CHECK(!peak.contains("position") && !peak.contains("time_ms"));
        const mne::JSONObject& sensor = points[1].to_object();
        const mne::JSONArray& position = sensor["position"].to_array();
        CHECK(position.size() == 3 && position[1].to_double() == static_cast<double>(-0.02f) && sensor["channel"].to_string() == "MEG 0111");
        CHECK(sensor["layout"].to_array().size() == 2 && sensor["layout"].to_array()[1].to_double() == 4.0 && sensor["name"].to_string() == "left");
        CHECK(!sensor.contains("hemi") && !sensor.contains("value") && std::abs(sensor["time_ms"].to_double() - 250.0) < 1e-9);
        const mne::JSONArray& voxel = points[2].to_object()["voxel"].to_array();
        CHECK(voxel.size() == 3 && voxel[0].to_int() == 171 && voxel[2].to_int() == 113);
    }

    // A record of head coordinates takes no position in MRI coordinates: no record rather than a misplaced point
    placement.add("vertex").at(mne::Position(Eigen::Vector3f(0.0f, 0.0f, 0.05f), FIFFV_COORD_MRI));
    CHECK(!placement.to_json().has_value());
    set_figure_dir(mne::utf8_from_path(tmp.path()).c_str());
    const std::filesystem::path refused = placement.save(FigureWriter::save(plain, "refused", "Refused"));
    set_figure_dir(nullptr);
    CHECK(refused.empty());
}

//=============================================================================================================

void test_chart_figure()
{
    // A line chart fills the view and is redrawn on refresh()
    LineChart chart;
    chart.set_title("Sine");
    chart.add_series({0.0, 1.0, 2.0, 3.0}, {0.0, 1.0, 0.0, -1.0}, "sine");
    ChartFigure figure(ChartFigure::painter_of(chart));
    CHECK(!figure.zoomable());
    FigureView view(figure);
    CountingSurface surface;
    view.attach(&surface);
    view.set_view_size(400, 300);
    CHECK(figure.bounds() == (Rect{0, 0, 400, 300}));
    const ApproximateTextMetrics metrics;
    const DisplayList picture = figure.picture(200, 100, metrics, Font{});
    CHECK(!picture.commands.empty());
    const int updates = surface.updates;
    chart.set_title("Cosine");
    figure.refresh();
    CHECK(surface.updates > updates);

    // A chart that draws without a font, and no chart at all
    VectorPlot vector;
    vector.set_data({1.0, 2.0, 3.0});
    figure.set_painter(ChartFigure::painter_of(vector));
    CHECK(!figure.picture(200, 100, metrics, Font{}).commands.empty());
    figure.set_painter({});
    CHECK(figure.picture(200, 100, metrics, Font{}).commands.empty());
    view.attach(nullptr);
}

//=============================================================================================================

/** A panel with a figure and, optionally, a form with one field. */
class FigurePanel : public Panel
{
public:
    explicit FigurePanel(bool fields, bool withFigure = true)
    : Panel("FigurePanel", "Figure panel")
    {
        if (fields) {
            form().add_double("gain", "Gain", 1.0, 0.0, 10.0, 0.5, 1);
        }
        if (withFigure) {
            auto recording = std::make_shared<RecordingFigure>();
            recording->zoom = false;
            recording->takes_press = true;
            figure_ptr = recording.get();
            set_figure(std::move(recording));
        }
    }

    RecordingFigure* figure_ptr = nullptr;
};

RenderSurfaceSize surface_size(int width, int height)
{
    RenderSurfaceSize size;
    size.width = width;
    size.height = height;
    size.pixel_width = width;
    size.pixel_height = height;
    return size;
}

void test_panel_view()
{
    CountingSurface surface;

    // Without a figure the form fills the view
    auto formOnly = std::make_shared<FigurePanel>(true, false);
    PanelView plain(formOnly);
    plain.attach(&surface);
    plain.resize(surface_size(300, 200));
    CHECK(plain.figure_view() == nullptr && &plain.panel() == formOnly.get());
    CHECK(plain.form_rect() == (Rect{0, 0, 300, 200}) && plain.figure_rect().empty());
    plain.attach(nullptr);

    // With one, the form keeps its rows (at most its share) above the figure
    auto panel = std::make_shared<FigurePanel>(true);
    PanelView view(panel);
    view.attach(&surface);
    view.resize(surface_size(400, 300));
    const Rect form = view.form_rect();
    const Rect figure = view.figure_rect();
    CHECK(view.figure_view() != nullptr);
    CHECK(form.height > 0.0 && form.height <= 300 * PanelView::max_form_share);
    CHECK(near(figure.y, form.height) && near(figure.height, 300 - form.height) && near(figure.width, 400));
    CHECK(near(panel->figure_ptr->size.x, 400) && near(panel->figure_ptr->size.y, figure.height));

    // A press in the figure reaches it in its own coordinates and keeps the pointer until the release
    view.handle_pointer(pointer(PointerEvent::Type::Press, 50, figure.y + 20, MouseButton::Left));
    CHECK(!panel->figure_ptr->presses.empty() && near(panel->figure_ptr->presses.back().x, 50) && near(panel->figure_ptr->presses.back().y, 20));
    view.handle_pointer(pointer(PointerEvent::Type::Release, 60, 5, MouseButton::Left));
    CHECK(!panel->figure_ptr->releases.empty() && near(panel->figure_ptr->releases.back().y, 5 - figure.y));

    // A press in the form does not reach the figure
    const std::size_t presses = panel->figure_ptr->presses.size();
    view.handle_pointer(pointer(PointerEvent::Type::Press, 50, form.height / 2, MouseButton::Left));
    view.handle_pointer(pointer(PointerEvent::Type::Release, 50, form.height / 2, MouseButton::Left));
    CHECK(panel->figure_ptr->presses.size() == presses);

    // A form without fields leaves the view to the figure
    auto figureOnly = std::make_shared<FigurePanel>(false);
    PanelView bare(figureOnly);
    bare.attach(&surface);
    bare.resize(surface_size(400, 300));
    CHECK(bare.form_rect().empty() && bare.figure_rect() == (Rect{0, 0, 400, 300}));

    // Both parts are composed into one frame
    const auto fonts = std::make_shared<FontLibrary>();
    const FontTextMetrics metrics(fonts);
    view.set_text_metrics(&metrics);
    GPUFrameTarget target;
    target.pixel_width = 400;
    target.pixel_height = 300;
    SoftwareRenderer renderer;
    renderer.set_fonts(fonts);
    const Image image = renderer.render(view.frame(target), view.resources());
    CHECK(image.width == 400 && image.height == 300);
    // The recording figure fills its area red
    CHECK(image.pixel(200, static_cast<int>(figure.y + figure.height / 2)) == (Color{200, 0, 0}));
    view.set_theme(Theme::dark());
    CHECK(view.theme().surface == Theme::dark().surface);
    bare.attach(nullptr);
    view.attach(nullptr);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    test_zoom_pan_and_fit();
    test_clicks_hovers_and_bands();
    test_scrolling_figure();
    test_fixed_layout_keeps_its_place();
    test_sensor_layout_figure();
    test_channel_scale();
    test_average_layout_panel();
    test_spectrum_panel();
    test_butterfly_figure();
    test_filter_response_figure();
    test_butterfly_axes();
    test_golden();
    test_figure_writer();
    test_figure_placement();
    test_chart_figure();
    test_panel_view();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All figure view tests passed\n");
    return 0;
}
