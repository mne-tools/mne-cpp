//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_render.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests the display list, the canvas and the SVG and raster renderers of mne_scene.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/golden.h"
#include <mne/viz/figures/average_layout.h>
#include <mne/viz/figures/average_tile.h>
#include <mne/viz/figures/bar_chart.h>
#include <mne/viz/figures/butterfly_plot.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/colormap.h>
#include <mne/viz/figures/filter_response_plot.h>
#include <mne/viz/figures/image_plot.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/viz/figures/raster_renderer.h>
#include <mne/viz/figures/sensor_layout.h>
#include <mne/viz/figures/svg_renderer.h>
#include <mne/viz/figures/text_metrics.h>
#include <mne/viz/figures/spline_plot.h>
#include <mne/viz/figures/ticks.h>
#include <mne/viz/figures/vector_plot.h>
#include <mne/viz/workbench/chrome_painter.h>
#include <mne/base/byte_stream.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <functional>
#include <memory>
#include <numbers>
#include <string>
#include <vector>
#include <filesystem>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

namespace
{

// A figure with every kind of command: shapes, a gradient, clipped and rotated text, an image
DisplayList sampleFigure()
{
    Canvas canvas(160, 100, Color::white());
    canvas.set_antialiasing(true);

    canvas.set_brush(Brush::solid({70, 130, 180}));
    canvas.set_pen(Pen{{50, 100, 150}, 1.0});
    canvas.draw_rect({10, 10, 40, 30});

    canvas.set_pen(Pen{{196, 78, 82}, 2.5, LineStyle::Solid, LineCap::Round, LineJoin::Round});
    const std::array<Point, 4> line = {{{10, 90}, {40, 55}, {70, 80}, {100, 50}}};
    canvas.draw_polyline(line);

    canvas.set_pen(Pen{{85, 168, 104}, 1.5, LineStyle::Dash, LineCap::Flat});
    canvas.draw_line({60, 10}, {150, 10});

    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::linear_gradient({110, 0}, {150, 0}, {{0.0, {0, 0, 255}}, {0.5, {255, 255, 255}}, {1.0, {255, 0, 0}}}));
    canvas.draw_rect({110, 20, 40, 20});

    canvas.set_pen(Pen{{0, 0, 0}, 1.0});
    canvas.set_brush(Brush::solid({255, 255, 255, 225}));
    canvas.draw_rounded_rect({60, 25, 40, 20}, 4, 4);
    canvas.set_brush(Brush::solid({218, 139, 195}));
    canvas.draw_ellipse({130, 75}, 12, 8);

    auto image = std::make_shared<Image>(Image::transparent(2, 2));
    image->set_pixel(0, 0, {255, 0, 0});
    image->set_pixel(1, 0, {0, 255, 0});
    image->set_pixel(0, 1, {0, 0, 255});
    image->set_pixel(1, 1, {255, 255, 0});
    canvas.draw_image({110, 50, 16, 16}, image);

    canvas.set_pen(Color{51, 51, 51});
    canvas.set_font(Font{"", 0.0, 12.0});
    canvas.draw_text(Rect{60, 25, 40, 20}, Align::Center, "a<b");
    canvas.save();
    canvas.clip_rect({0, 0, 80, 100});
    canvas.translate(6, 50);
    canvas.rotate(-90);
    canvas.draw_text(Rect{-30, 0, 60, 12}, Align::Center, "volts");
    canvas.restore();
    canvas.draw_text(Point{12, 54}, "x=1");
    return canvas.take();
}

// The plots of mne_scene with fixed data, as the disp widgets show them
DisplayList plotFigure(const std::string& name)
{
    const ApproximateTextMetrics metrics;
    const Font font{"", 0.0, 13.0};
    std::vector<double> x;
    std::vector<double> y;
    std::vector<double> y2;
    for (int i = 0; i < 50; ++i) {
        x.push_back(i * 0.1);
        y.push_back(std::sin(i * 0.2));
        y2.push_back(std::cos(i * 0.15) * 0.5);
    }
    if (name == "line_chart") {
        LineChart plot;
        plot.set_title("Line plot");
        plot.set_x_label("time (s)");
        plot.set_y_label("amplitude");
        plot.add_series(x, y, "sine");
        plot.add_series(x, y2, "cosine", std::nullopt, LineStyle::Dash);
        return plot.render(480, 320, metrics, font);
    }
    if (name == "bar_chart") {
        BarChart chart;
        chart.set_title("Histogram");
        chart.set_x_label("bins");
        chart.set_y_label("count");
        chart.set_bars({"0 to 1", "1 to 2", "2 to 3", "3 to 4", "a long category label"}, {3, 7, 12, 5, 1});
        return chart.render(480, 320, metrics, font);
    }
    if (name == "spline_plot") {
        SplinePlot plot;
        plot.set_title("Spline");
        plot.set_x_label("value");
        plot.set_y_label("count");
        plot.set_classes({{0.5, 3}, {1.5, 7}, {2.5, 12}, {3.5, 5}, {4.5, 1}}, 0.0, 5.0);
        plot.set_thresholds(1.5, 2.5, 3.5);
        plot.set_colormap("jet");
        return plot.render(480, 320, metrics, font);
    }
    if (name == "image_plot") {
        ImagePlot plot;
        std::vector<double> values;
        for (int r = 0; r < 20; ++r) {
            for (int c = 0; c < 30; ++c) {
                values.push_back(std::sin(r * 0.3) * std::cos(c * 0.2));
            }
        }
        plot.set_data(20, 30, values);
        plot.set_colormap("viridis");
        plot.set_extent(0.0, 2.9, 5.0, 40.0);
        plot.set_title("ImagePlot");
        plot.set_x_label("Time [s]");
        plot.set_y_label("Frequency [Hz]");
        plot.set_colorbar_label("value");
        return plot.render(480, 320, metrics, font);
    }
    if (name == "butterfly_plot") {
        ButterflyPlot plot;
        plot.set_timing(120, 30, 600.0f);
        plot.set_baseline(-0.05f, 0.0f);
        plot.set_background({250, 250, 240});
        std::vector<ButterflyPlot::Channel> channels;
        for (int c = 0; c < 6; ++c) {
            ButterflyPlot::Channel channel;
            channel.bad = c == 5;
            std::vector<double> samples;
            samples.reserve(120);
            for (int i = 0; i < 120; ++i) {
                samples.push_back(i < 30 ? 0.0 : (0.2 + 0.1 * c) * std::sin((i - 30) * 0.08) * std::exp(-(i - 30) * 0.02));
            }
            channel.traces.push_back({samples, map_color(Colormap::Jet, c / 5.0)});
            channels.push_back(channel);
        }
        plot.set_channels(channels);
        return plot.render(480, 320, font);
    }
    if (name == "filter_response_plot") {
        // Band pass 1 to 40 Hz at 250 Hz sampling: a smooth pass band and a notch above the upper edge
        std::vector<double> magnitude;
        magnitude.reserve(2001);
        for (int i = 0; i <= 2000; ++i) {
            const double f = i * 125.0 / 2000;
            const double band = 1.0 / std::sqrt(1.0 + std::pow(1.0 / std::max(f, 1e-3), 8)) / std::sqrt(1.0 + std::pow(f / 40.0, 8));
            magnitude.push_back(i == 1000 ? 0.0 : band);
        }
        FilterResponsePlot plot;
        plot.set_title("BPF_1_40");
        plot.set_response(magnitude, 125.0);
        plot.set_cutoffs({1.0, 40.0, 200.0});
        plot.set_colors({30, 30, 30});
        return plot.render(480, 320, metrics, font);
    }
    if (name == "sensor_layout") {
        SensorLayout layout;
        std::vector<SensorLayout::Sensor> sensors;
        for (int i = 0; i < 9; ++i) {
            SensorLayout::Sensor sensor;
            sensor.name = "MEG " + std::to_string(111 + i);
            const int row = i / 3; // rows of three
            sensor.position = {(i % 3) * 6.0, -row * 6.0};
            sensors.push_back(sensor);
        }
        sensors[1].bad = true;
        sensors[2].selectable = false;
        sensors[4].selected = true;
        sensors[5].highlighted = true;
        sensors[8].visible = false;
        layout.set_sensors(sensors);
        Canvas canvas(480, 320, Color::white());
        canvas.translate(120, 60);
        canvas.scale(1.5, 1.5);
        layout.draw(canvas, metrics, font);
        return canvas.take();
    }
    if (name == "average_layout") {
        std::vector<AverageTile> tiles;
        for (int t = 0; t < 4; ++t) {
            AverageTile tile;
            const int row = t / 2; // two rows
            tile.box = AverageLayout::box_at({(t % 2) * 1.0, -row * 0.6});
            tile.name = "EEG 00" + std::to_string(t + 1);
            tile.bad = t == 3;
            tile.stim_sample = -20;
            tile.columns = 100;
            AverageTile::Trace trace;
            trace.color = {0, 80, 180};
            for (int i = 0; i < 100; ++i) {
                trace.samples.push_back((0.4 + 0.2 * t) * std::sin(i * 0.12));
            }
            tile.traces.push_back(trace);
            tiles.push_back(tile);
        }
        AverageLayout layout;
        layout.set_tiles(tiles);
        const Rect bounds = layout.bounds();
        Canvas canvas(480, 320, Color::white());
        const double zoom = std::min(460 / bounds.width, 300 / bounds.height);
        canvas.translate(240 - bounds.center().x * zoom, 160 - bounds.center().y * zoom);
        canvas.scale(zoom, zoom);
        layout.draw(canvas, font);
        return canvas.take();
    }
    if (name == "average_tile") {
        Canvas canvas(480, 320, Color::white());
        for (int t = 0; t < 2; ++t) {
            AverageTile tile;
            tile.box = {-60, -30, 120, 60};
            tile.name = t == 0 ? "MEG 0111" : "MEG 0113";
            tile.name_size = 6;
            tile.bad = t == 1;
            tile.stim_sample = -20;
            tile.columns = 120;
            for (int k = 0; k < 2; ++k) {
                AverageTile::Trace trace;
                trace.color = k == 0 ? Color{20, 120, 40} : Color{0, 0, 255};
                for (int i = 0; i < 120; ++i) {
                    trace.samples.push_back((k == 0 ? 1.3 : 0.6) * std::sin(i * 0.1 + k));
                }
                tile.traces.push_back(trace);
            }
            canvas.save();
            canvas.translate(120 + 240 * t, 160);
            canvas.scale(1.8, 1.8);
            tile.draw(canvas, font);
            canvas.restore();
        }
        return canvas.take();
    }
    VectorPlot plot;
    plot.set_data(y);
    plot.set_title("Plot");
    plot.set_x_label("x");
    plot.set_y_label("y");
    return plot.render(480, 320, metrics);
}

/** A 2D affine transform as QTransform composes it: a point (x, y) maps to (m11 x + m21 y + dx, m12 x + m22 y + dy). */
struct ReferenceTransform
{
    double m11 = 1;
    double m12 = 0;
    double m21 = 0;
    double m22 = 1;
    double dx = 0;
    double dy = 0;

    /** Applies the given transform to a point before this one, as QTransform::translate(), rotate() and scale() do. */
    void prepend(double a11, double a12, double a21, double a22, double adx, double ady)
    {
        const ReferenceTransform old = *this;
        m11 = a11 * old.m11 + a12 * old.m21;
        m12 = a11 * old.m12 + a12 * old.m22;
        m21 = a21 * old.m11 + a22 * old.m21;
        m22 = a21 * old.m12 + a22 * old.m22;
        dx = adx * old.m11 + ady * old.m21 + old.dx;
        dy = adx * old.m12 + ady * old.m22 + old.dy;
    }

    void translate(double x, double y)
    {
        prepend(1, 0, 0, 1, x, y);
    }

    void rotate(double degrees)
    {
        const double a = degrees * std::numbers::pi / 180.0;
        prepend(std::cos(a), std::sin(a), -std::sin(a), std::cos(a), 0, 0);
    }

    void scale(double sx, double sy)
    {
        prepend(sx, 0, 0, sy, 0, 0);
    }

    [[nodiscard]] Point map(Point p) const
    {
        return {(m11 * p.x) + (m21 * p.y) + dx, (m12 * p.x) + (m22 * p.y) + dy};
    }
};

} // namespace

//=============================================================================================================
/**
 * @brief Tests mne_scene's canvas and renderers.
 */
class TestVizRender
{
public:
    void transformsComposeLikeQTransform();
    void canvasRecordsStateWithEachCommand();
    void invisibleDrawingRecordsNothing();
    void gradientInterpolatesBetweenStops();
    void approximateMetricsScaleWithTheFont();
    void ticksFallOnRoundNumbers();
    void svgMatchesGoldenFile();
    void svgEscapesTextAndWritesFiles();
    void rasterMatchesGoldenFile();
    void rasterFillsWholePixelsOfAlignedRects();
    void rasterClipsShapesAndText();
    void rasterScalesTheFigure();
    void cubicPathsFlattenAndExport();
    void colormapsMatchTheirDefinition();
    void plotsMatchGoldenFiles_data();
    void plotsMatchGoldenFiles();
    void linePlotPicksUnusedPaletteColors();
    void filterResponseIsRelativeToItsMaximum();
    void filterResponseDrawsItsPhaseBesideTheMagnitude();
    void filterResponseDrawsDelayAndImpulseBelow();
    void butterflyAxesMapTimeAndValue();
    void rectsContainIntersectAndUnite();
    void sensorLayoutSelectsLikeAGraphicsScene();
    void averageLayoutPlacesTilesOnTheLayout();
    void splinePlotMapsPixelsAndData();
    void splinePlotPlacesAndMovesThresholds();
    void roundedImagesKeepTheirCornersAndFrames();
};

//=============================================================================================================

void TestVizRender::roundedImagesKeepTheirCornersAndFrames()
{
    // A square application icon: white, a frame of 2 pixels at its edge, a dark block in the middle
    auto square = std::make_shared<Image>(Image::transparent(64, 64));
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            const bool frame = x < 2 || y < 2 || x >= 62 || y >= 62;
            const bool block = x >= 24 && x < 40 && y >= 24 && y < 40;
            square->set_pixel(x, y, frame ? Color{31, 101, 176} : (block ? Color{20, 20, 20} : Color{255, 255, 255}));
        }
    }
    const ApplicationIcon framed = ApplicationIcon::of(square);
    MNE_VERIFY(framed.frame && *framed.frame == (Color{31, 101, 176}));
    MNE_COMPARE(framed.frame_width, 2.0 / 64.0);
    MNE_COMPARE(framed.artwork->width, 60);
    MNE_VERIFY(framed.artwork->pixel(0, 0) == (Color{255, 255, 255}) && !framed.shaped);
    // Without a frame (white to the edge) and with transparent corners (its own outline): as it is
    auto plain = std::make_shared<Image>(*square);
    auto shaped = std::make_shared<Image>(*square);
    for (int y = 0; y < 64; ++y) {
        for (int x = 0; x < 64; ++x) {
            if (x < 2 || y < 2 || x >= 62 || y >= 62) {
                plain->set_pixel(x, y, Color{255, 255, 255});
            }
            if (std::hypot(std::max({8.0 - x, x - 55.0, 0.0}), std::max({8.0 - y, y - 55.0, 0.0})) > 8.0) {
                shaped->set_pixel(x, y, Color{0, 0, 0, 0});
            }
        }
    }
    MNE_VERIFY(!ApplicationIcon::of(plain).frame && ApplicationIcon::of(plain).artwork == plain);
    MNE_VERIFY(ApplicationIcon::of(shaped).shaped);
    MNE_VERIFY(!ApplicationIcon::of(nullptr).artwork);

    // The image clipped to arcs of 22.5 % of its side; the application icons with their frame along the outline
    const ApproximateTextMetrics metrics;
    const Theme theme = Theme::light();
    Canvas canvas(328, 80, Color{200, 200, 200});
    canvas.draw_image({8, 8, 64, 64}, square, true, 14.4);
    canvas.draw_image({8, 8, 0, 0}, square, true, 4.0);
    const ChromePainter painter(canvas, theme, metrics);
    painter.application_icon({88, 8, 64, 64}, framed);
    painter.application_icon({168, 8, 64, 64}, ApplicationIcon::of(plain));
    painter.application_icon({248, 8, 64, 64}, ApplicationIcon::of(shaped));
    const std::size_t drawn = canvas.display_list().commands.size();
    painter.application_icon({0, 0, 64, 64}, ApplicationIcon{});
    MNE_COMPARE(canvas.display_list().commands.size(), drawn);
    const auto* image = std::get_if<ImageShape>(&canvas.display_list().commands.front().shape);
    MNE_VERIFY(image != nullptr && image->radius == 14.4);
    // A radius beyond half the side is half the side
    MNE_COMPARE(std::get<ImageShape>(canvas.display_list().commands[1].shape).radius, 0.0);

    const RasterImage once = to_raster(canvas.display_list());
    // The corners show the background, the middle the icon; the frame follows the rounded corner
    MNE_COMPARE(once.pixel(8, 8), (RGB{200, 200, 200}));
    MNE_COMPARE(once.pixel(40, 40), (RGB{20, 20, 20}));
    MNE_COMPARE(once.pixel(88, 8), (RGB{200, 200, 200}));
    const RGB arc = once.pixel(92, 13);
    MNE_VERIFY(arc.b > arc.r + 40);
    MNE_COMPARE(once.pixel(248, 8), (RGB{200, 200, 200}));
    MNE_VERIFY2(golden::matches_png(once, GOLDEN_DIR "/rounded_icons.png"), golden::last_message());
    RasterOptions twice;
    twice.scale = 2.0;
    MNE_VERIFY2(golden::matches_png(to_raster(canvas.display_list(), twice), GOLDEN_DIR "/rounded_icons@2x.png"), golden::last_message());
    // In SVG the rounded corners are a clip path of the image
    const std::string svg = to_svg(canvas.display_list());
    MNE_VERIFY(svg.find("<clipPath id=\"r0\"><rect x=\"8\" y=\"8\" width=\"64\" height=\"64\" rx=\"14.4\"/></clipPath>") != std::string::npos);
    MNE_VERIFY(svg.find("clip-path=\"url(#r0)\"") != std::string::npos);
}

//=============================================================================================================

void TestVizRender::transformsComposeLikeQTransform()
{
    Canvas canvas(10, 10);
    canvas.translate(5, 7);
    canvas.rotate(30);
    canvas.scale(2, 0.5);
    canvas.translate(-1, 3);

    ReferenceTransform expected;
    expected.translate(5, 7);
    expected.rotate(30);
    expected.scale(2, 0.5);
    expected.translate(-1, 3);

    const Affine2D t = canvas.transform();
    MNE_COMPARE(t.m11, expected.m11);
    MNE_VERIFY(mne::test::fuzzy_compare(t.m12, expected.m12));
    MNE_VERIFY(mne::test::fuzzy_compare(t.m21, expected.m21));
    MNE_VERIFY(mne::test::fuzzy_compare(t.m22, expected.m22));
    MNE_VERIFY(mne::test::fuzzy_compare(t.dx, expected.dx));
    MNE_VERIFY(mne::test::fuzzy_compare(t.dy, expected.dy));

    const Point p = t.map({3, 4});
    const Point q = expected.map(Point{3, 4});
    MNE_VERIFY(std::abs(p.x - q.x) < 1e-12 && std::abs(p.y - q.y) < 1e-12);
    const Point back = t.inverted().map(p);
    MNE_VERIFY(std::abs(back.x - 3) < 1e-12 && std::abs(back.y - 4) < 1e-12);

    // Quarter turns are exact
    MNE_COMPARE(Affine2D::rotation(-90).map({1, 0}), (Point{0, -1}));
    MNE_COMPARE(Affine2D::rotation(180).map({1, 2}), (Point{-1, -2}));
}

//=============================================================================================================

void TestVizRender::canvasRecordsStateWithEachCommand()
{
    Canvas canvas(100, 50);
    canvas.set_pen(Color{1, 2, 3});
    canvas.save();
    canvas.translate(10, 20);
    canvas.clip_rect({0, 0, 5, 5});
    canvas.set_antialiasing(true);
    canvas.set_pen(Pen{{9, 9, 9}, 3.0});
    canvas.draw_line({0, 0}, {1, 1});
    canvas.restore();
    canvas.draw_text(Rect{0, 0, 10, 10}, Align::Right | Align::VCenter, "t");

    const DisplayList list = canvas.take();
    MNE_COMPARE(list.width, 100.0);
    MNE_COMPARE(list.commands.size(), std::size_t(2));

    const Command& line = list.commands[0];
    MNE_COMPARE(line.transform, Affine2D::translation(10, 20));
    MNE_COMPARE(line.clips.size(), std::size_t(1));
    MNE_COMPARE(line.clips[0].transform, Affine2D::translation(10, 20));
    MNE_VERIFY(line.antialias);
    MNE_COMPARE(std::get<LineShape>(line.shape).pen.width, 3.0);

    const Command& text = list.commands[1];
    MNE_VERIFY(text.transform.identity());
    MNE_VERIFY(text.clips.empty());
    MNE_VERIFY(!text.antialias);
    const TextShape& shape = std::get<TextShape>(text.shape);
    MNE_COMPARE(shape.color, (Color{1, 2, 3}));
    MNE_VERIFY(has_flag(shape.align, Align::Right));
    MNE_VERIFY(!has_flag(shape.align, Align::HCenter));

    // take() leaves an empty canvas of the same size
    MNE_VERIFY(canvas.display_list().commands.empty());
    MNE_COMPARE(canvas.width(), 100.0);
}

//=============================================================================================================

void TestVizRender::invisibleDrawingRecordsNothing()
{
    Canvas canvas(10, 10);
    canvas.set_pen(Pen::none());
    canvas.draw_line({0, 0}, {5, 5});
    canvas.draw_rect({0, 0, 5, 5});
    canvas.fill_rect({0, 0, 5, 5}, Brush{});
    canvas.draw_text(Rect{0, 0, 5, 5}, Align::Left, "");
    canvas.draw_image({0, 0, 5, 5}, nullptr);
    MNE_VERIFY(canvas.display_list().commands.empty());
}

//=============================================================================================================

void TestVizRender::gradientInterpolatesBetweenStops()
{
    const Brush brush = Brush::linear_gradient({0, 0}, {1, 0}, {{0.25, {0, 0, 0}}, {0.75, {200, 100, 50, 0}}});
    MNE_COMPARE(brush.color_at(0.0), (Color{0, 0, 0}));
    MNE_COMPARE(brush.color_at(0.5), (Color{100, 50, 25, 128}));
    MNE_COMPARE(brush.color_at(2.0), (Color{200, 100, 50, 0}));
}

//=============================================================================================================

void TestVizRender::approximateMetricsScaleWithTheFont()
{
    const ApproximateTextMetrics metrics;
    MNE_COMPARE(metrics.pixel_size(Font{}), 13.0);
    MNE_COMPARE(metrics.pixel_size(Font{"", 9.0}), 12.0);
    MNE_COMPARE(metrics.advance(Font{"", 0.0, 10.0}, "abcd"), 24.0);
    MNE_COMPARE(metrics.advance(Font{"", 0.0, 10.0}, "äö"), 12.0);
    MNE_COMPARE(metrics.ascent(Font{"", 0.0, 10.0}), 8.0);
    MNE_COMPARE(metrics.height(Font{"", 0.0, 10.0}), 10.0);
}

//=============================================================================================================

void TestVizRender::ticksFallOnRoundNumbers()
{
    MNE_COMPARE(nice_ticks(0.0, 1.0, 5), (std::vector<double>{0.0, 0.2, 0.4, 0.6, 0.8, 1.0}));
    MNE_COMPARE(nice_ticks(-200.0, 500.0, 8), (std::vector<double>{-200.0, -100.0, 0.0, 100.0, 200.0, 300.0, 400.0, 500.0}));
    MNE_COMPARE(nice_ticks(-3.0, 17.0, 4), (std::vector<double>{0.0, 5.0, 10.0, 15.0}));
    // Index axes of a 3 x 3 image span [-0.5, 2.5]: whole numbers only
    MNE_COMPARE(nice_ticks(-0.5, 2.5, 8, 1.0), (std::vector<double>{0.0, 1.0, 2.0}));
    MNE_COMPARE(nice_ticks(0.0, 3.0, 10, 1.0), (std::vector<double>{0.0, 1.0, 2.0, 3.0}));
    // A step of 1 would put ticks closer than minStep: the next nice step up
    MNE_COMPARE(nice_ticks(0.0, 10.0, 20, 1.43), (std::vector<double>{0.0, 2.0, 4.0, 6.0, 8.0, 10.0}));
    MNE_VERIFY(nice_ticks(1.0, 1.0, 5).empty());
    MNE_COMPARE(tick_label(0.6), std::string("0.6"));
    MNE_COMPARE(tick_label(1234567.0), std::string("1.23457e+06"));
}

//=============================================================================================================

void TestVizRender::svgMatchesGoldenFile()
{
    SVGOptions options;
    options.title = "Scene sample";
    MNE_VERIFY2(golden::matches_svg(to_svg(sampleFigure(), options), GOLDEN_DIR "/sample.svg"), golden::last_message());
}

//=============================================================================================================

void TestVizRender::svgEscapesTextAndWritesFiles()
{
    Canvas canvas(10, 10);
    canvas.draw_text(Point{0, 5}, "<&\">");
    const std::string svg = to_svg(canvas.display_list());
    MNE_VERIFY(svg.find("&lt;&amp;&quot;&gt;") != std::string::npos);

    mne::TemporaryDirectory dir;
    const std::filesystem::path path = dir.file_path("figure.svg");
    MNE_VERIFY(write_svg(canvas.display_list(), path));
    const mne::Expected<std::string> written = mne::read_text_file(dir.file_path("figure.svg"));
    MNE_VERIFY(written.has_value());
    MNE_COMPARE(*written, svg);
    MNE_VERIFY(!write_svg(canvas.display_list(), std::filesystem::path(dir.path()) / "missing" / "figure.svg"));
}

//=============================================================================================================

void TestVizRender::rasterMatchesGoldenFile()
{
    MNE_VERIFY2(golden::matches_png(to_raster(sampleFigure()), GOLDEN_DIR "/sample.png"), golden::last_message());
}

//=============================================================================================================

void TestVizRender::rasterFillsWholePixelsOfAlignedRects()
{
    Canvas canvas(8, 8, Color::black());
    canvas.fill_rect({2, 3, 4, 2}, Brush::solid({255, 255, 255}));
    canvas.fill_rect({0, 0, 2, 2}, Brush::solid({255, 0, 0, 128}));
    const RasterImage image = to_raster(canvas.display_list());
    for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
            const bool white = x >= 2 && x < 6 && y >= 3 && y < 5;
            const bool red = x < 2 && y < 2;
            MNE_COMPARE(image.pixel(x, y), (white ? RGB{255, 255, 255} : red ? RGB{128, 0, 0}
                                                                             : RGB{}));
        }
    }
}

//=============================================================================================================

void TestVizRender::rasterClipsShapesAndText()
{
    Canvas canvas(20, 20, Color::white());
    canvas.clip_rect({0, 0, 10, 20});
    canvas.fill_rect({0, 0, 20, 20}, Brush::solid({0, 0, 0}));
    canvas.set_font(Font{"", 0.0, 24.0});
    canvas.draw_text(Rect{0, 0, 20, 20}, Align::Left | Align::Top, "WW");
    const RasterImage image = to_raster(canvas.display_list());
    for (int y = 0; y < 20; ++y) {
        MNE_COMPARE(image.pixel(5, y), (RGB{0, 0, 0}));
        MNE_COMPARE(image.pixel(15, y), (RGB{255, 255, 255}));
    }
}

//=============================================================================================================

void TestVizRender::rasterScalesTheFigure()
{
    Canvas canvas(4, 3, Color{10, 20, 30});
    canvas.fill_rect({1, 1, 1, 1}, Brush::solid({255, 255, 255}));
    RasterOptions options;
    options.scale = 2.0;
    const RasterImage image = to_raster(canvas.display_list(), options);
    MNE_COMPARE(image.width(), 8);
    MNE_COMPARE(image.height(), 6);
    MNE_COMPARE(image.pixel(2, 2), (RGB{255, 255, 255}));
    MNE_COMPARE(image.pixel(3, 3), (RGB{255, 255, 255}));
    MNE_COMPARE(image.pixel(4, 4), (RGB{10, 20, 30}));
}

//=============================================================================================================

void TestVizRender::cubicPathsFlattenAndExport()
{
    Canvas canvas(40, 20, Color::white());
    canvas.set_pen(Pen{Color::black(), 2});
    const std::array<Point, 4> curve = {{{2, 18}, {12, -10}, {28, 30}, {38, 2}}};
    canvas.draw_bezier(curve);
    // Not 3 n + 1 points: nothing drawn
    canvas.draw_bezier(std::span(curve).first(3));
    MNE_COMPARE(canvas.display_list().commands.size(), std::size_t(1));
    MNE_VERIFY(to_svg(canvas.display_list()).find("<path d=\"M2,18 C12,-10 28,30 38,2\"") != std::string::npos);

    // The curve passes through its midpoint B(0.5) = (20, 10)
    const RasterImage image = to_raster(canvas.display_list());
    MNE_VERIFY(image.pixel(20, 9).r < 128);
    MNE_COMPARE(image.pixel(20, 18), (RGB{255, 255, 255}));
}

//=============================================================================================================

void TestVizRender::colormapsMatchTheirDefinition()
{
    // matplotlib's jet: colours 127 and 128 of its table at 0.5, interpolated
    MNE_COMPARE(map_color(Colormap::Jet, 0.5), (Color{123, 255, 123}));
    MNE_COMPARE(map_color(Colormap::Jet, 0.0), (Color{0, 0, 127}));
    MNE_COMPARE(map_color(Colormap::Hot, 1.0), (Color{255, 255, 255}));
    MNE_COMPARE(map_color(Colormap::RedBlue, 0.0), (Color{255, 255, 255}));
    MNE_COMPARE(map_color(Colormap::Viridis, 0.0), (Color{68, 1, 84}));
    MNE_COMPARE(map_color(Colormap::ViridisR, 0.0), (Color{253, 231, 36}));
    MNE_COMPARE(map_color(Colormap::Viridis, 1.5), Color::transparent());
    // MNE's diverging field map: cyan, blue, grey around zero, red, yellow (matplotlib's bytes, 0.5 * 255 rounded down)
    MNE_COMPARE(map_color("mne", 0.5), (Color{127, 127, 127}));
    MNE_COMPARE(map_color("mne", 0.0), (Color{0, 255, 255}));
    MNE_COMPARE(map_color("mne", 1.0), (Color{255, 255, 0}));
    // By name: red_blue takes [0, 1] like the others, unknown names are jet
    MNE_COMPARE(map_color("red_blue", 0.5), (Color{255, 255, 255}));
    MNE_COMPARE(map_color("Unknown", 0.5), map_color(Colormap::Jet, 0.5));
    MNE_VERIFY(!colormap_from_name("Jet"));
}

//=============================================================================================================

void TestVizRender::plotsMatchGoldenFiles_data()
{
    mne::test::add_column<std::string>("name");
    for (const char* name : {"line_chart", "bar_chart", "spline_plot", "image_plot", "vector_plot", "butterfly_plot", "average_tile", "filter_response_plot", "sensor_layout", "average_layout"}) {
        mne::test::new_row(name) << std::string(name);
    }
}

//=============================================================================================================

void TestVizRender::plotsMatchGoldenFiles()
{
    MNE_FETCH(std::string, name);
    const DisplayList figure = plotFigure(name);
    MNE_VERIFY(!figure.commands.empty());
    MNE_VERIFY2(golden::matches_svg(to_svg(figure), std::string(GOLDEN_DIR "/") + name + ".svg"), golden::last_message());
    MNE_VERIFY2(golden::matches_png(to_raster(figure), std::string(GOLDEN_DIR "/") + name + ".png"), golden::last_message());
}

//=============================================================================================================

void TestVizRender::linePlotPicksUnusedPaletteColors()
{
    LineChart plot;
    plot.add_series({0, 1}, {0, 1}, "a", Color{70, 130, 180});
    plot.add_series({0, 1}, {1, 0}, "b");
    plot.add_series({0, 1, 2}, {1, 2});
    MNE_COMPARE(plot.series().size(), std::size_t(3));
    MNE_COMPARE(plot.series()[1].color, (Color{221, 132, 82}));
    // The shorter of x and y sets the length
    MNE_COMPARE(plot.series()[2].x.size(), std::size_t(2));
    plot.set_data({4, 5, 6});
    MNE_COMPARE(plot.series().size(), std::size_t(1));
    MNE_COMPARE(plot.series()[0].x, (std::vector<double>{0, 1, 2}));
}

//=============================================================================================================

void TestVizRender::filterResponseIsRelativeToItsMaximum()
{
    FilterResponsePlot plot;
    plot.set_response({2.0, 1.0, 0.02, 0.0}, 50.0);
    const std::vector<double> db = plot.magnitude_db();
    MNE_COMPARE(db.size(), std::size_t{4});
    MNE_COMPARE(db[0], 0.0);
    MNE_VERIFY(std::abs(db[1] + 20.0 * std::log10(2.0)) < 1e-12);
    MNE_VERIFY(std::abs(db[2] + 40.0) < 1e-9);
    MNE_COMPARE(db[3], -100.0);
    plot.set_floor_db(-30.0);
    MNE_COMPARE(plot.magnitude_db()[2], -30.0);
    MNE_VERIFY(FilterResponsePlot{}.magnitude_db().empty());
}

//=============================================================================================================

void TestVizRender::filterResponseDrawsItsPhaseBesideTheMagnitude()
{
    const ApproximateTextMetrics metrics;
    const Font font{"", 10.0};
    const auto textsOf = [](const DisplayList& list) {
        std::vector<std::string> result;
        for (const Command& command : list.commands) {
            if (const auto* text = std::get_if<TextShape>(&command.shape)) {
                result.push_back(text->text);
            }
        }
        return result;
    };
    const auto has = [](const std::vector<std::string>& list, const std::string& text) {
        return std::ranges::find(list, text) != list.end();
    };
    FilterResponsePlot plot;
    plot.set_title("Low pass 10 Hz");
    plot.set_response({1.0, 1.0, 0.5, 0.01, 0.001}, 50.0);
    plot.set_cutoffs({10.0});

    // The magnitude alone fills the plot
    const DisplayList magnitude = plot.render(600, 300, metrics, font);
    std::vector<std::string> labels = textsOf(magnitude);
    MNE_VERIFY(has(labels, "Low pass 10 Hz") && has(labels, "0 dB") && !has(labels, "Phase") && !has(labels, "180°"));

    // With the phase a second panel from -180 to 180 degrees appears on the right, with the same cut-off
    plot.set_phase({0.0, -45.0, -90.0, -135.0, 170.0});
    plot.set_phase_color({0, 0, 255});
    MNE_COMPARE(plot.phase().size(), std::size_t{5});
    const DisplayList both = plot.render(600, 300, metrics, font);
    labels = textsOf(both);
    MNE_VERIFY(has(labels, "Magnitude") && has(labels, "Phase") && has(labels, "-180°") && has(labels, "90°"));
    MNE_VERIFY(has(labels, "Low pass 10 Hz") && has(labels, "0 dB"));
    int phaseLines = 0;
    int cutoffs = 0;
    for (const Command& command : both.commands) {
        if (const auto* path = std::get_if<PathShape>(&command.shape)) {
            if (path->pen.color == Color{0, 0, 255}) {
                ++phaseLines;
                // Drawn in the right half
                MNE_VERIFY(command.clips.size() == 1 && command.clips[0].rect.x > 300.0);
            }
        } else if (const auto* line = std::get_if<LineShape>(&command.shape); line && line->pen.color == Color{220, 0, 0}) {
            ++cutoffs;
        }
    }
    MNE_COMPARE(phaseLines, 1);
    MNE_COMPARE(cutoffs, 2);

    // No phase again: the magnitude plot as before
    plot.set_phase({});
    MNE_COMPARE(plot.render(600, 300, metrics, font).commands.size(), magnitude.commands.size());
}

//=============================================================================================================

void TestVizRender::filterResponseDrawsDelayAndImpulseBelow()
{
    const ApproximateTextMetrics metrics;
    const Font font{"", 10.0};
    const auto textsOf = [](const DisplayList& list) {
        std::vector<std::string> result;
        for (const Command& command : list.commands) {
            if (const auto* text = std::get_if<TextShape>(&command.shape)) {
                result.push_back(text->text);
            }
        }
        return result;
    };
    const auto has = [](const std::vector<std::string>& list, const std::string& text) {
        return std::ranges::find(list, text) != list.end();
    };
    FilterResponsePlot plot;
    plot.set_response({1.0, 1.0, 0.5, 0.01, 0.0001}, 50.0);
    plot.set_cutoffs({10.0});
    plot.set_stop_edges({20.0});
    plot.set_reference_levels({-6.0, -3.0, -6.0, std::numeric_limits<double>::quiet_NaN()});
    plot.set_normalized(false);
    // The delay is undefined where the gain vanishes: NaN, not drawn
    plot.set_group_delay({2.0, 2.5, 4.0, 6.0, std::numeric_limits<double>::quiet_NaN()});
    plot.set_impulse_response({-0.01, 0.0, 0.01}, {0.25, 0.5, 0.25});
    plot.set_phase_color({0, 0, 255});
    const DisplayList list = plot.render(800, 600, metrics, font);
    const std::vector<std::string> labels = textsOf(list);
    MNE_VERIFY(has(labels, "Magnitude (dB re 1)") && has(labels, "Group delay") && has(labels, "Impulse response"));
    MNE_VERIFY(has(labels, "-3 dB") && has(labels, "-6 dB") && has(labels, "0 ms"));
    // Reference labels must be legible even when the two guides are closer than a line of type.
    for (const auto& frame : {list, plot.render(420, 400, metrics, font)}) {
        std::vector<Rect> boxes;
        std::vector<LineShape> guides;
        for (const auto& command : frame.commands) {
            if (const auto* text = std::get_if<TextShape>(&command.shape); text && (text->text == "-3 dB" || text->text == "-6 dB")) {
                boxes.push_back(text->box);
            }
            if (const auto* stroke = std::get_if<LineShape>(&command.shape); stroke && stroke->pen.style == LineStyle::Dash && stroke->from.y == stroke->to.y) {
                guides.push_back(*stroke);
            }
        }
        MNE_COMPARE(boxes.size(), std::size_t{2});
        MNE_COMPARE(guides.size(), std::size_t{2});
        MNE_VERIFY(boxes[0].bottom() < boxes[1].top());
        for (const Rect& box : boxes) {
            MNE_VERIFY(box.left() > guides[0].to.x && box.left() > guides[1].to.x);
        }
    }
    int solid = 0;
    int dashed = 0;
    int delayLines = 0;
    for (const Command& command : list.commands) {
        if (const auto* line = std::get_if<LineShape>(&command.shape); line && line->pen.color == Color{220, 0, 0}) {
            (line->pen.style == LineStyle::Dash ? dashed : solid) += 1;
        } else if (const auto* path = std::get_if<PathShape>(&command.shape); path && path->pen.color == Color{0, 0, 255}) {
            ++delayLines;
            // Below the magnitude, left of the impulse response
            MNE_VERIFY(command.clips.size() == 1 && command.clips[0].rect.y > 300.0 && command.clips[0].rect.right() < 400.0);
        }
    }
    // The pass-band edge solid and the stop-band edge dashed in both frequency panels; the impulse marks t = 0 dashed
    MNE_COMPARE(solid, 2);
    MNE_COMPARE(dashed, 3);
    MNE_COMPARE(delayLines, 1);
    MNE_COMPARE(plot.magnitude_db()[2], 20.0 * std::log10(0.5));

    // A title wider than the figure is cut with an ellipsis
    plot.set_title(std::string(200, 'x'));
    bool cut = false;
    for (const std::string& text : textsOf(plot.render(300, 400, metrics, font))) {
        cut = cut || text.ends_with("\xE2\x80\xA6");
    }
    MNE_VERIFY(cut);
}

//=============================================================================================================

void TestVizRender::butterflyAxesMapTimeAndValue()
{
    ButterflyPlot plot;
    plot.set_timing(101, 20, 1000.0f);
    ButterflyPlot::Channel channel;
    channel.max_value = 2e-12;
    channel.traces.push_back({std::vector<double>(101, 1e-12), Color{0, 128, 0}});
    plot.set_channels({channel});

    // Without axes the traces fill the plot, scaled like the first channel
    MNE_COMPARE(plot.plot_area(400, 300), (Rect{0, 0, 400, 300}));
    MNE_VERIFY(std::abs(plot.value_at(150, 400, 300)) < 1e-24);
    MNE_VERIFY(std::abs(plot.value_at(0, 400, 300) - 2e-12) < 1e-24);

    // With axes they leave room for the labels; time and value map back from the plot
    ButterflyPlot::Axes axes;
    axes.title = "aud";
    axes.unit = "fT";
    axes.unit_factor = 1e15;
    axes.max_value = 4e-12;
    plot.set_axes(axes);
    const Rect area = plot.plot_area(400, 300);
    MNE_VERIFY(area.x > 0 && area.y > 0 && area.right() < 400 && area.bottom() < 300);
    MNE_VERIFY(std::abs(plot.time_at(area.x + 1.0, 400, 300) + 0.020) < 1e-9);
    MNE_VERIFY(std::abs(plot.time_at(area.right() - 1.0, 400, 300) - 0.080) < 1e-9);
    const int zeroRow = static_cast<int>(area.height) / 2;
    const double zeroY = area.y + zeroRow;
    MNE_VERIFY(std::abs(plot.value_at(zeroY, 400, 300)) < 1e-24);
    MNE_VERIFY(std::abs(plot.value_at(zeroY - static_cast<int>(area.height) / 4.0, 400, 300) - 2e-12) < 1e-20);

    const Font font{"", 9.0};
    DisplayList list = plot.render(400, 300, font);
    std::vector<std::string> labels;
    for (const Command& command : list.commands) {
        if (const auto* text = std::get_if<TextShape>(&command.shape)) {
            labels.push_back(text->text);
        }
    }
    for (const char* expected : {"aud", "fT", "Time (ms)", "0", "-20", "80", "4000", "-4000"}) {
        MNE_VERIFY2(std::ranges::find(labels, expected) != labels.end(), expected);
    }

    // The global field power is a filled band and two outlines in its colour
    plot.set_gfp({{std::vector<double>(101, 1e-12), Color{108, 92, 231}}});
    list = plot.render(400, 300, font);
    int bands = 0;
    int outlines = 0;
    for (const Command& command : list.commands) {
        if (const auto* path = std::get_if<PathShape>(&command.shape)) {
            if (path->brush.color == Color{108, 92, 231, 35}) {
                ++bands;
            } else if (path->pen.color == Color{108, 92, 231, 180}) {
                ++outlines;
            }
        }
    }
    MNE_COMPARE(bands, 1);
    MNE_COMPARE(outlines, 2);
}

//=============================================================================================================

void TestVizRender::rectsContainIntersectAndUnite()
{
    const Rect a{0, 0, 10, 10};
    MNE_VERIFY(a.contains({10, 10}) && !a.contains({10.5, 5}));
    MNE_VERIFY(a.intersects({10, 10, 5, 5}) && !a.intersects({11, 0, 5, 5}) && !a.intersects(Rect{}));
    MNE_COMPARE(a.united({20, -5, 5, 5}), (Rect{0, -5, 25, 15}));
    MNE_COMPARE(Rect{}.united(a), a);
    MNE_COMPARE(a.united(Rect{}), a);
}

//=============================================================================================================

void TestVizRender::sensorLayoutSelectsLikeAGraphicsScene()
{
    SensorLayout layout;
    std::vector<SensorLayout::Sensor> sensors(4);
    for (int i = 0; i < 4; ++i) {
        sensors[i].name = "S" + std::to_string(i);
        sensors[i].position = {i * 10.0, 0.0};
    }
    sensors[3].selectable = false;
    layout.set_sensors(sensors);
    MNE_COMPARE(layout.scene_position(2), (Point{200, 0}));
    MNE_COMPARE(layout.sensor_rect(0), (Rect{-25, -30, 50, 50}));
    MNE_COMPARE(layout.bounds(), (Rect{-25, -30, 350, 50}));

    // A click selects one sensor, Ctrl+click toggles, a click beside the sensors clears
    MNE_VERIFY(layout.click({100, 0}, false));
    MNE_COMPARE(layout.selected(), std::vector<std::size_t>({1}));
    MNE_VERIFY(layout.click({0, 0}, true));
    MNE_COMPARE(layout.selected(), std::vector<std::size_t>({0, 1}));
    MNE_VERIFY(layout.click({0, 0}, true));
    MNE_COMPARE(layout.selected(), std::vector<std::size_t>({1}));
    MNE_VERIFY(!layout.click({100, 0}, false));
    MNE_COMPARE(layout.sensor_at({300, 0}), -1); // not selectable
    MNE_VERIFY(layout.click({300, 0}, false));
    MNE_VERIFY(layout.selected().empty());

    // A band replaces the selection, with Ctrl it adds; hidden and unselectable sensors stay out
    MNE_VERIFY(layout.select_in({90, -5, 200, 10}, false));
    MNE_COMPARE(layout.selected(), std::vector<std::size_t>({1, 2}));
    layout.sensors()[1].visible = false;
    MNE_VERIFY(layout.select_in({-10, -5, 20, 10}, true));
    MNE_COMPARE(layout.selected(), std::vector<std::size_t>({0, 1, 2}));
    MNE_VERIFY(layout.select_in({-10, -5, 400, 10}, false));
    MNE_COMPARE(layout.selected(), std::vector<std::size_t>({0, 2}));
    MNE_COMPARE(layout.bounds(), (Rect{-25, -30, 350, 50}));

    MNE_VERIFY(layout.select_names({"S3", "S1"}));
    MNE_COMPARE(layout.selected(), std::vector<std::size_t>({1, 3}));
    MNE_VERIFY(!layout.select_names({"S3", "S1"}));
}

//=============================================================================================================

void TestVizRender::averageLayoutPlacesTilesOnTheLayout()
{
    MNE_COMPARE(AverageLayout::box_at({1.0, 0.5}), (Rect{100, -110, 120, 60}));
    AverageLayout layout;
    MNE_VERIFY(layout.bounds().empty());
    std::vector<AverageTile> tiles(2);
    tiles[0].box = AverageLayout::box_at({0, 0});
    tiles[1].box = AverageLayout::box_at({0.25, 0});
    layout.set_tiles(tiles);
    MNE_COMPARE(layout.tile_at({-40, 0}), 0);
    MNE_COMPARE(layout.tile_at({0, 0}), 1); // the later tile lies on top
    MNE_COMPARE(layout.tile_at({0, 40}), -1);
    MNE_COMPARE(layout.bounds(), (Rect{-60, -33, 160, 63}));
}

//=============================================================================================================

void TestVizRender::splinePlotMapsPixelsAndData()
{
    SplinePlot plot;
    plot.set_classes({{1, 4}, {3, 8}}, 0.0, 4.0);
    MNE_VERIFY(!plot.has_thresholds());
    MNE_COMPARE(plot.middle_threshold(), 4.0);
    // 400 pixels wide: the axis spans 60 to 380
    MNE_COMPARE(plot.data_to_pixel_x(2.0, 400), 220.0);
    MNE_COMPARE(plot.pixel_to_data_x(220.0, 400), 2.0);
    // 300 pixels high: 210 pixels of plot below a margin of 30, the largest count at 1 / 1.1 of it
    MNE_COMPARE(plot.data_to_pixel_y(0.0, 300), 240.0);
    MNE_VERIFY(std::abs(plot.data_to_pixel_y(8.8, 300) - 30.0) < 1e-9);
}

//=============================================================================================================

void TestVizRender::splinePlotPlacesAndMovesThresholds()
{
    SplinePlot plot;
    // No classes yet: thresholds are ignored
    plot.place_thresholds(1.0, 2.0, 3.0);
    MNE_VERIFY(!plot.has_thresholds());
    MNE_VERIFY(!plot.move_threshold(SplineThreshold::Left, 1.0));

    // Class limits 0..4: in-range thresholds are sorted into left <= middle <= right
    plot.set_classes({{0.5, 10}, {1.5, 25}, {2.5, 15}, {3.5, 30}}, 0.0, 4.0);
    plot.place_thresholds(3.0, 1.0, 2.0);
    MNE_VERIFY(plot.has_thresholds());
    MNE_COMPARE(plot.left_threshold(), 1.0);
    MNE_COMPARE(plot.middle_threshold(), 2.0);
    MNE_COMPARE(plot.right_threshold(), 3.0);

    // Out of range: 1 %, 50 % and 99 % of the axis span
    plot.place_thresholds(-5.0, 2.0, 3.0);
    MNE_COMPARE(plot.left_threshold(), 0.04);
    MNE_COMPARE(plot.middle_threshold(), 2.0);
    MNE_COMPARE(plot.right_threshold(), 3.96);

    // Negative limits: the fallback stays inside [-4, -1]
    SplinePlot negative;
    negative.set_classes({{-3.5, 1}, {-2.5, 2}, {-1.5, 3}}, -4.0, -1.0);
    negative.place_thresholds(10.0, 20.0, 30.0);
    MNE_VERIFY(negative.left_threshold() >= -4.0 && negative.left_threshold() < negative.middle_threshold() && negative.middle_threshold() < negative.right_threshold() && negative.right_threshold() <= -1.0);

    // A pick moves one threshold only where it keeps the order, and never outside the axis
    plot.place_thresholds(1.0, 2.0, 3.0);
    MNE_VERIFY(plot.move_threshold(SplineThreshold::Left, plot.pixel_to_data_x(60 + 320 / 4.0 * 0.5, 400)));
    MNE_COMPARE(plot.left_threshold(), 0.5);
    MNE_VERIFY(!plot.move_threshold(SplineThreshold::Left, 2.5));
    MNE_VERIFY(plot.move_threshold(SplineThreshold::Middle, 2.5));
    MNE_VERIFY(!plot.move_threshold(SplineThreshold::Middle, 3.5));
    MNE_VERIFY(plot.move_threshold(SplineThreshold::Right, 3.5));
    MNE_VERIFY(!plot.move_threshold(SplineThreshold::Right, 4.5));
    MNE_COMPARE(plot.right_threshold(), 3.5);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestVizRender, MNE_TEST(transformsComposeLikeQTransform), MNE_TEST(canvasRecordsStateWithEachCommand), MNE_TEST(invisibleDrawingRecordsNothing), MNE_TEST(gradientInterpolatesBetweenStops), MNE_TEST(approximateMetricsScaleWithTheFont), MNE_TEST(ticksFallOnRoundNumbers), MNE_TEST(svgMatchesGoldenFile), MNE_TEST(svgEscapesTextAndWritesFiles), MNE_TEST(rasterMatchesGoldenFile), MNE_TEST(rasterFillsWholePixelsOfAlignedRects), MNE_TEST(rasterClipsShapesAndText), MNE_TEST(rasterScalesTheFigure), MNE_TEST(cubicPathsFlattenAndExport), MNE_TEST(colormapsMatchTheirDefinition), MNE_TEST_DATA(plotsMatchGoldenFiles), MNE_TEST(linePlotPicksUnusedPaletteColors), MNE_TEST(filterResponseIsRelativeToItsMaximum), MNE_TEST(filterResponseDrawsItsPhaseBesideTheMagnitude), MNE_TEST(filterResponseDrawsDelayAndImpulseBelow), MNE_TEST(butterflyAxesMapTimeAndValue), MNE_TEST(rectsContainIntersectAndUnite), MNE_TEST(sensorLayoutSelectsLikeAGraphicsScene), MNE_TEST(averageLayoutPlacesTilesOnTheLayout), MNE_TEST(splinePlotMapsPixelsAndData), MNE_TEST(splinePlotPlacesAndMovesThresholds), MNE_TEST(roundedImagesKeepTheirCornersAndFrames))
