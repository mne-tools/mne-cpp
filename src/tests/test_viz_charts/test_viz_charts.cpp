//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_charts.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the charts of mne_viz without Qt - colour maps, LineChart, ImagePlot with time-frequency maps,
 *           VectorPlot, BarChart and SplinePlot - drawn into display lists and rendered in software. Ported from
 *           test_viz_qt_plots, which tested them through the retired Qt plot widgets.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/raster_image.h>
#include <mne/viz/figures/bar_chart.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/colormap.h>
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/image_plot.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/viz/figures/raster_renderer.h>
#include <mne/viz/figures/spline_plot.h>
#include <mne/viz/figures/vector_plot.h>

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
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using mne::RasterImage;
using mne::RGB;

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

RGB rgb(Color color)
{
    return RGB{color.r, color.g, color.b};
}

bool near(RGB a, RGB b, int tolerance)
{
    return std::abs(a.r - b.r) <= tolerance && std::abs(a.g - b.g) <= tolerance && std::abs(a.b - b.b) <= tolerance;
}

int brightness(Color color)
{
    return (color.r + color.g + color.b) / 3;
}

/** Draws @p chart at @p width x @p height with the bundled fonts and renders it on white. */
template<typename Chart>
RasterImage render(const Chart& chart, int width = 400, int height = 300)
{
    const FontTextMetrics metrics(FontLibrary::shared());
    Canvas canvas(width, height);
    chart.draw(canvas, metrics, Font{});
    RasterOptions options;
    options.fonts = FontLibrary::shared().get();
    return to_raster(canvas.take(), options);
}

int count(const RasterImage& image, RGB color, int tolerance)
{
    int n = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            n += near(image.pixel(x, y), color, tolerance);
        }
    }
    return n;
}

bool same(const RasterImage& a, const RasterImage& b)
{
    if (a.width() != b.width() || a.height() != b.height()) {
        return false;
    }
    for (int y = 0; y < a.height(); ++y) {
        for (int x = 0; x < a.width(); ++x) {
            if (!(a.pixel(x, y) == b.pixel(x, y))) {
                return false;
            }
        }
    }
    return true;
}

//=============================================================================================================

void test_colormaps()
{
    // Jet's red rises from 0.375 to 0.875 (small dips from the interpolation allowed); green peaks at the centre
    int previous = 0;
    bool rising = true;
    for (int step = 0; step <= 10; ++step) {
        const int red = map_color(Colormap::Jet, 0.375 + 0.05 * step).r;
        rising = rising && red >= previous - 10;
        previous = red;
    }
    CHECK(rising && map_color(Colormap::Jet, 0.5).g >= 200);

    // Hot and bone brighten from 0 to 1
    for (const Colormap map : {Colormap::Hot, Colormap::Bone}) {
        int last = 0;
        bool brighter = true;
        for (int step = 0; step <= 10; ++step) {
            const int now = brightness(map_color(map, 0.1 * step));
            brighter = brighter && now >= last - 5;
            last = now;
        }
        CHECK(brighter);
    }

    // Cool runs from cyan to magenta; viridis from dark purple to bright yellow
    CHECK(map_color(Colormap::Cool, 0.0).b >= map_color(Colormap::Cool, 0.0).r);
    CHECK(map_color(Colormap::Cool, 1.0).r >= map_color(Colormap::Cool, 1.0).b - 50);
    const Color dark = map_color(Colormap::Viridis, 0.0);
    const Color bright = map_color(Colormap::Viridis, 1.0);
    CHECK(brightness(bright) > brightness(dark) && bright.r > 200 && bright.g > 200);

    // Negated viridis reverses the table: equal at the ends, within one entry elsewhere
    CHECK(rgb(map_color(Colormap::Viridis, 0.0)) == rgb(map_color(Colormap::ViridisNegated, 1.0)));
    CHECK(rgb(map_color(Colormap::Viridis, 1.0)) == rgb(map_color(Colormap::ViridisNegated, 0.0)));
    for (int step = 1; step < 10; ++step) {
        CHECK(near(rgb(map_color(Colormap::Viridis, 0.1 * step)), rgb(map_color(Colormap::ViridisNegated, 1.0 - 0.1 * step)), 3));
    }

    // Every named map gives a colour; an unknown name falls back to jet; extreme values give colours
    for (const char* name : {"Jet", "Hot", "HotNegative1", "HotNegative2", "Bone", "RedBlue", "Cool", "Viridis"}) {
        const Color color = map_color(name, 0.5);
        CHECK(color.a == 255);
    }
    CHECK(rgb(map_color("NonExistentMap", 0.5)) == rgb(map_color(Colormap::Jet, 0.5)));
    for (const double v : {-100.0, -1.0, 0.0, 1.0, 100.0}) {
        CHECK(map_color(Colormap::Jet, v).a == 255 && map_color(Colormap::Hot, v).a == 255 && map_color(Colormap::Bone, v).a == 255);
    }

    // RedBlue: red above, blue below zero; by name it runs over [0, 1] from blue through white to red
    CHECK(map_color(Colormap::RedBlue, 0.8).r > map_color(Colormap::RedBlue, 0.8).b);
    CHECK(map_color(Colormap::RedBlue, -0.8).b > map_color(Colormap::RedBlue, -0.8).r);
    CHECK(rgb(map_color("RedBlue", 0.0)) == rgb(map_color(Colormap::RedBlue, -1.0)));
    CHECK(rgb(map_color("RedBlue", 0.5)) == (RGB{255, 255, 255}));
    CHECK(rgb(map_color("RedBlue", 1.0)) == rgb(map_color(Colormap::RedBlue, 1.0)));
}

//=============================================================================================================

void test_line_chart()
{
    // y = x^2 in pure red: it rises from the bottom left to the top right of its extent
    LineChart chart;
    chart.set_data({1.0, 2.0, 3.0});
    chart.set_data({0.0, 1.0, 2.0, 3.0}, {0.0, 1.0, 4.0, 9.0});
    CHECK(chart.series().size() == 1);
    chart.clear();
    chart.add_series({0.0, 1.0, 2.0, 3.0}, {0.0, 1.0, 4.0, 9.0}, {}, Color{255, 0, 0});
    const RasterImage image = render(chart);
    const auto isCurve = [&image](int x, int y) {
        const RGB c = image.pixel(x, y);
        return c.r > 200 && c.g < 90 && c.b < 90;
    };
    int left = image.width();
    int right = -1;
    int top = image.height();
    int bottom = -1;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (isCurve(x, y)) {
                left = std::min(left, x);
                right = std::max(right, x);
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
    }
    CHECK(right - left > 250 && bottom - top > 150);
    // Mean row of the curve in column x
    const auto curveY = [&](int x) {
        double sum = 0.0;
        int n = 0;
        for (int y = top; y <= bottom; ++y) {
            if (isCurve(x, y)) {
                sum += y;
                ++n;
            }
        }
        return n > 0 ? sum / n : -1.0;
    };
    CHECK(curveY(left + 2) > bottom - 6);
    const double last = curveY(right - 2);
    CHECK(last >= 0 && last < top + 6);
    // At x = 2 the curve is at 4/9 of the height
    CHECK(std::abs(bottom - curveY(left + (right - left) * 2 / 3) - (bottom - top) * 4.0 / 9.0) <= 6);

    // Title and labels change the drawing; a constant series is drawn without dividing by a zero range
    const RasterImage plain = render(chart);
    chart.set_title("My Title");
    chart.set_x_label("X Axis");
    chart.set_y_label("Y Axis");
    CHECK(chart.title() == "My Title" && !same(render(chart), plain));
    LineChart constant;
    constant.set_data({5.0, 5.0, 5.0});
    CHECK(render(constant).width() == 400);
}

//=============================================================================================================

void test_line_chart_series()
{
    const RGB blue{0, 0, 255};
    const RGB red{255, 0, 0};
    LineChart chart;
    chart.add_series({0.0, 0.5}, {0.0, 0.5}, {}, Color{255, 0, 0});
    chart.add_series({0.0, 1.0}, {1.0, 0.0}, "falling", Color{0, 0, 255});
    CHECK(chart.series().size() == 2);
    const RasterImage image = render(chart);
    CHECK(count(image, blue, 60) > 250 && count(image, red, 60) > 120);
    // Only the labelled series gets a legend swatch
    LineChart unlabelled;
    unlabelled.add_series({0.0, 0.5}, {0.0, 0.5}, {}, Color{255, 0, 0});
    unlabelled.add_series({0.0, 1.0}, {1.0, 0.0}, {}, Color{0, 0, 255});
    CHECK(count(image, blue, 60) > count(render(unlabelled), blue, 60) + 10);

    // A series that crosses every corner pushes the legend out to the right of the axes
    const auto frameRight = [](const RasterImage& frame) {
        for (int x = frame.width() - 1; x >= 0; --x) {
            int run = 0;
            for (int y = 0; y < frame.height(); ++y) {
                const RGB c = frame.pixel(x, y);
                run += c.r == c.g && c.g == c.b && c.r < 200;
            }
            if (run > frame.height() / 2) {
                return x;
            }
        }
        return -1;
    };
    std::vector<double> x(200);
    std::vector<double> zigzag(200);
    for (int i = 0; i < 200; ++i) {
        x[static_cast<std::size_t>(i)] = i;
        zigzag[static_cast<std::size_t>(i)] = i % 2;
    }
    LineChart crowded;
    crowded.add_series(x, zigzag);
    const int inside = frameRight(render(crowded));
    crowded.add_series(x, zigzag, "zigzag");
    CHECK(frameRight(render(crowded)) < inside - 40);

    // A default colour skips the palette colours in use; a dashed line leaves gaps
    const RGB steelBlue{70, 130, 180};
    LineChart palette;
    palette.add_series({0.0, 1.0}, {0.0, 0.0}, {}, Color{221, 132, 82});
    palette.add_series({0.0, 1.0}, {1.0, 1.0});
    const int solidPixels = count(render(palette), steelBlue, 60);
    CHECK(solidPixels > 100);
    LineChart dashed;
    dashed.add_series({0.0, 1.0}, {0.0, 0.0}, {}, Color{70, 130, 180});
    dashed.add_series({0.0, 1.0}, {1.0, 1.0}, {}, Color{70, 130, 180}, LineStyle::Dash);
    CHECK(count(render(dashed), steelBlue, 60) < 1.8 * solidPixels);
}

//=============================================================================================================

void test_image_plot()
{
    // A 1 x 2 matrix [min, max] fills the left half with the low end and the right half with the high end
    ImagePlot image;
    image.set_colormap("Jet");
    Eigen::MatrixXd gradient(1, 2);
    gradient << -3.0, 5.0;
    image.set_data(gradient);
    CHECK(image.rows() == 1 && image.cols() == 2 && image.has_data());
    RasterImage raster = render(image);
    // The image spans the plot area; find its row of colours in the middle
    const auto runs = [](const RasterImage& picture, int y) {
        std::vector<RGB> colors;
        for (int x = 0; x < picture.width(); ++x) {
            const RGB c = picture.pixel(x, y);
            if (colors.empty() || !(c == colors.back())) {
                colors.push_back(c);
            }
        }
        return colors;
    };
    const std::vector<RGB> row = runs(raster, 150);
    CHECK(std::ranges::find(row, rgb(map_color("Jet", 0.0))) != row.end());
    CHECK(std::ranges::find(row, rgb(map_color("Jet", 1.0))) != row.end());

    // A constant matrix has no range: it maps to the low end instead of NaN
    image.set_data(Eigen::MatrixXd::Constant(2, 2, 7.0));
    raster = render(image);
    const std::vector<RGB> flat = runs(raster, 150);
    CHECK(std::ranges::find(flat, rgb(map_color("Jet", 0.0))) != flat.end());
    CHECK(std::ranges::find(flat, rgb(map_color("Jet", 1.0))) == flat.end());

    // A fixed range maps 0 to the middle of the map and clips 4 to its high end
    ImagePlot ranged;
    ranged.set_colormap("Jet");
    Eigen::MatrixXd values(1, 3);
    values << -1.0, 0.0, 4.0;
    ranged.set_data(values);
    ranged.set_color_range(-1.0, 1.0);
    const std::vector<RGB> colors = runs(render(ranged), 150);
    const auto low = std::ranges::find(colors, rgb(map_color("Jet", 0.0)));
    CHECK(low != colors.end() && low + 2 < colors.end() && *(low + 1) == rgb(map_color("Jet", 0.5)) && *(low + 2) == rgb(map_color("Jet", 1.0)));
    // Axis ticks follow the extent
    const RasterImage indices = render(ranged);
    ranged.set_extent(-200.0, 600.0, 10.0, 1.0);
    CHECK(!same(render(ranged), indices));

    // An empty matrix leaves the plot as it is
    ranged.set_data(Eigen::MatrixXd());
    CHECK(ranged.cols() == 3);
}

//=============================================================================================================

Eigen::MatrixXd matrix_of(const ImagePlot& plot)
{
    Eigen::MatrixXd matrix(plot.rows(), plot.cols());
    for (int r = 0; r < plot.rows(); ++r) {
        for (int c = 0; c < plot.cols(); ++c) {
            matrix(r, c) = plot.values()[static_cast<std::size_t>(r) * static_cast<std::size_t>(plot.cols()) + static_cast<std::size_t>(c)];
        }
    }
    return matrix;
}

void test_time_frequency()
{
    // Spectrogram shape: N/2 frequency rows of an N-point FFT x N time samples
    ImagePlot full;
    full.set_time_frequency(Eigen::MatrixXd::Random(10, 20).cwiseAbs(), 1000.0, 0.0, 500.0);
    CHECK(full.rows() == 10 && full.colorbar_label() == "Power (normalized)");
    CHECK(full.extent() == (std::array<double, 4>{0.0, 19 / 1000.0, 0.0, 9 * 1000.0 / 20}));
    CHECK(render(full).width() == 400);

    // 100 samples at 100 Hz: row k is k Hz; rows 1..40 Hz, highest first, normalised to the maximum
    Eigen::MatrixXd tf = Eigen::MatrixXd::Zero(50, 100);
    tf.row(40).setConstant(2.0);
    ImagePlot ranged;
    ranged.set_time_frequency(tf, 100.0, 1.0, 40.0, -0.2);
    const Eigen::MatrixXd shown = matrix_of(ranged);
    CHECK(shown.rows() == 40 && shown.row(0).minCoeff() == 1.0);
    double rest = 0.0;
    for (Eigen::Index r = 1; r < shown.rows(); ++r) {
        for (Eigen::Index c = 0; c < shown.cols(); ++c) {
            rest = std::max(rest, shown(r, c));
        }
    }
    CHECK(rest == 0.0);
    // Times start at tmin; frequencies are the bin centres, not the requested bounds
    CHECK(ranged.extent() == (std::array<double, 4>{-0.2, -0.2 + 99 / 100.0, 1.0, 40.0}));

    // Odd sample count: bins are sfreq / N apart
    const double sfreq = 600.614990234375;
    ImagePlot odd;
    odd.set_time_frequency(Eigen::MatrixXd::Ones(210, 421), sfreq, 1.0, 50.0);
    CHECK(odd.extent()[2] == sfreq / 421 && odd.extent()[3] == 35 * sfreq / 421);

    // An empty map or no sample rate leaves the plot as it is
    odd.set_time_frequency(Eigen::MatrixXd(), sfreq, 1.0, 50.0);
    odd.set_time_frequency(Eigen::MatrixXd::Ones(4, 4), 0.0, 1.0, 50.0);
    CHECK(odd.extent()[2] == sfreq / 421);
}

//=============================================================================================================

void test_vector_plot()
{
    VectorPlot plot;
    plot.set_data({10.0, 20.0, 30.0, 40.0});
    const FontTextMetrics metrics(FontLibrary::shared());
    RasterOptions options;
    options.fonts = FontLibrary::shared().get();
    RasterImage image = to_raster(plot.render(400, 300, metrics), options);
    // The curve stays inside the 200 x 200 plot area (borders 100/50) and rises to the right
    const auto isCurve = [](RGB c) {
        return c.b > 150 && c.r < 120 && c.g < 120;
    };
    int leftY = -1;
    int rightY = -1;
    int outside = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (!isCurve(image.pixel(x, y))) {
                continue;
            }
            outside += x < 100 || x > 300 || y < 50 || y > 250;
            if (x <= 103) {
                leftY = y;
            }
            if (x >= 297 && rightY < 0) {
                rightY = y;
            }
        }
    }
    CHECK(outside == 0 && leftY > 0 && rightY > 0 && rightY < leftY);
    // The title is drawn above the plot area
    plot.set_title("Ramp");
    image = to_raster(plot.render(400, 300, metrics), options);
    int titlePixels = 0;
    for (int y = 0; y < 45; ++y) {
        for (int x = 150; x < 250; ++x) {
            const RGB c = image.pixel(x, y);
            titlePixels += (c.r + c.g + c.b) / 3 < 100;
        }
    }
    CHECK(titlePixels > 0);
}

//=============================================================================================================

void test_bar_and_spline()
{
    // The spline's title is drawn above its plot area
    SplinePlot titled;
    titled.set_title("Amplitudes");
    titled.set_classes({{0.5, 10}, {1.5, 25}, {2.5, 15}, {3.5, 30}}, 0.0, 4.0);
    const RasterImage spline = render(titled, 320, 250);
    int dark = 0;
    for (int y = 0; y < 24; ++y) {
        for (int x = 80; x < 280; ++x) {
            const RGB c = spline.pixel(x, y);
            dark += (c.r + c.g + c.b) / 3 < 128;
        }
    }
    CHECK(dark > 20);

    // Three classes: plot area x 60..360, y 40..200; bar heights relative to the largest class (15)
    BarChart bar;
    bar.set_title("Histogram");
    bar.set_bars({"0 to 1", "1 to 2", "2 to 3"}, {5, 15, 10});
    const RasterImage image = render(bar, 380, 300);
    const auto isBar = [&](double x, int y) {
        return image.pixel(static_cast<int>(x), y) == (RGB{70, 130, 180});
    };
    const double barWidth = 300.0 / 3;
    const int halfHeight = 40 + 80;
    CHECK(isBar(60 + 0.5 * barWidth, 195) && !isBar(60 + 0.5 * barWidth, halfHeight));
    CHECK(isBar(60 + 1.5 * barWidth, 195) && isBar(60 + 1.5 * barWidth, 45));
    CHECK(isBar(60 + 2.5 * barWidth, 195) && isBar(60 + 2.5 * barWidth, halfHeight));
    CHECK(!isBar(60 + 2.5 * barWidth, 60));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"colormaps", test_colormaps},
        {"line_chart", test_line_chart},
        {"line_chart_series", test_line_chart_series},
        {"image_plot", test_image_plot},
        {"time_frequency", test_time_frequency},
        {"vector_plot", test_vector_plot},
        {"bar_and_spline", test_bar_and_spline},
    };
    for (const auto& [name, test] : tests) {
        const int before = g_failures;
        test();
        std::printf("%s %s\n", g_failures == before ? "PASS" : "FAIL", name);
    }
    std::printf("%d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
