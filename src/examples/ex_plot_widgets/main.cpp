//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Plot types of mne_viz: colour maps, bar and spline histograms, line plots, image and time-frequency maps,
 *           filter responses, shown in any backend.
 *
 * Colour maps are compared with matplotlib 3.10; every chart is drawn into a display list, rendered in software and
 * its pixels are checked against the data it was given. Exits non-zero on any mismatch. With --show qt|sdl the
 * charts are shown as the tiles of one workbench (ChartFigure in a FigureView) in a Qt or SDL window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/dsp/dsp.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <memory>
#include <numbers>
#include <print>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

bool close(RGB a, RGB b, int tol)
{
    return std::abs(a.r - b.r) <= tol && std::abs(a.g - b.g) <= tol && std::abs(a.b - b.b) <= tol;
}

RGB rgb(Color color)
{
    return RGB{color.r, color.g, color.b};
}

/** Number of pixels in @p image within @p tol of @p color. */
int count_color(const RasterImage& image, RGB color, int tol)
{
    int n = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            n += close(image.pixel(x, y), color, tol);
        }
    }
    return n;
}

/** Draws @p figure into a 400 x 300 display list with the bundled fonts. */
template<typename Figure>
DisplayList picture(const Figure& figure)
{
    const FontTextMetrics metrics(FontLibrary::shared());
    Canvas canvas(400, 300);
    figure.draw(canvas, metrics, Font{});
    return canvas.take();
}

/** Renders a display list in software on white. */
RasterImage render(const DisplayList& list)
{
    RasterOptions options;
    options.fonts = FontLibrary::shared().get();
    return to_raster(list, options);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    // --show qt|sdl shows the charts in a window, --frames n closes it after n frames
    std::string show;
    int frames = -1;
    for (int i = 1; i + 1 < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--show") {
            show = argv[++i];
        } else if (arg == "--frames") {
            frames = std::atoi(argv[++i]);
        }
    }
    bool ok = true;
    const RGB steelBlue{70, 130, 180};

    //! [colormap_usage]
    const RGB low = rgb(map_color("Viridis", 0.0)); // v in [0, 1]
    const RGB mid = rgb(map_color("Viridis", 0.5));
    const RGB jet = rgb(map_color(Colormap::Jet, 0.25));
    //! [colormap_usage]
    // matplotlib.colormaps["viridis"](0, 0.5, 1) and ["jet"](0.25, 0.5), ["cool"](0.5); bone is MNE-C's piecewise ramp, not matplotlib's
    ok &= expect(close(low, RGB{68, 1, 84}, 1) && close(mid, RGB{33, 145, 140}, 1) && close(rgb(map_color("Viridis", 1.0)), RGB{253, 231, 37}, 1) && close(jet, RGB{0, 128, 255}, 1) && close(rgb(map_color(Colormap::Jet, 0.5)), RGB{125, 255, 122}, 5) && close(rgb(map_color(Colormap::Cool, 0.5)), RGB{128, 127, 255}, 1),
                 "Colormap viridis, jet and cool match matplotlib to 1-5 levels");

    //! [bar_usage]
    // The counts of four amplitude classes with edges 0, 1, 2, 3, 4
    BarChart bar;
    bar.set_title("Amplitude histogram");
    bar.set_bars({"0 to 1", "1 to 2", "2 to 3", "3 to 4"}, {5, 20, 10, 15});
    bar.set_x_label("Amplitude");
    bar.set_y_label("Count");
    //! [bar_usage]
    const RasterImage barImage = render(picture(bar));
    // Plot height 300 - 40 - 100 = 160 px and the tallest bar (20 counts) fills it, so heights follow the counts
    std::vector<int> heights;
    for (int b = 0; b < 4; ++b) {
        int h = 0;
        for (int py = 0; py < barImage.height(); ++py) {
            h += close(barImage.pixel(60 + 80 * b + 40, py), steelBlue, 2);
        }
        heights.push_back(h);
    }
    ok &= expect(std::abs(heights[1] - 160) <= 2 && std::abs(heights[0] - 40) <= 2 && std::abs(heights[2] - 80) <= 2 && std::abs(heights[3] - 120) <= 2,
                 std::format("BarChart heights {}, {}, {}, {} px for counts 5, 20, 10, 15", heights[0], heights[1], heights[2], heights[3]));

    //! [spline_usage]
    // The same histogram through its class marks (centre, count), three vertical marker lines
    SplinePlot spline;
    spline.set_title("Amplitude spline");
    spline.set_classes({{0.5, 5}, {1.5, 20}, {2.5, 10}, {3.5, 15}}, 0.0, 4.0);
    spline.place_thresholds(1.0, 2.0, 3.0);
    spline.set_x_label("Amplitude");
    spline.set_y_label("Count");
    //! [spline_usage]
    ok &= expect(count_color(render(picture(spline)), steelBlue, 30) > 50, "SplinePlot draws its curve");

    //! [line_plot_usage]
    std::vector<double> x;
    std::vector<double> y;
    for (int i = 0; i <= 100; ++i) {
        x.push_back(i / 100.0);
        y.push_back(std::sin(2.0 * std::numbers::pi * x.back()));
    }
    LineChart line;
    line.set_title("sin(2 pi t)");
    line.set_data(x, y);
    line.set_x_label("t [s]");
    line.set_y_label("amplitude");
    //! [line_plot_usage]
    const RasterImage lineImage = render(picture(line));
    int top = lineImage.height();
    int bottom = 0;
    for (int py = 0; py < lineImage.height(); ++py) {
        for (int px = 0; px < lineImage.width(); ++px) {
            if (close(lineImage.pixel(px, py), steelBlue, 40)) {
                top = std::min(top, py);
                bottom = std::max(bottom, py);
            }
        }
    }
    ok &= expect(bottom > top + 100, std::format("LineChart spans {} px vertically for a full sine period", bottom - top));

    //! [image_sc_usage]
    MatrixXd ramp(4, 8);
    for (int r = 0; r < ramp.rows(); ++r) {
        for (int c = 0; c < ramp.cols(); ++c) {
            ramp(r, c) = c; // rises left to right
        }
    }
    ImagePlot image; // min..max mapped to 0..1, "Hot" by default
    image.set_data(ramp);
    image.set_colormap("Viridis");
    image.set_title("ramp");
    image.set_extent(0.0, 0.7, 4.0, 1.0); // columns at 0 .. 0.7 s, rows 1 .. 4 from the top
    image.set_x_label("Time [s]");
    image.set_y_label("Trial");
    image.set_colorbar_label("Value");
    //! [image_sc_usage]
    const RasterImage scImage = render(picture(image));
    // Along the middle row the first viridis-dark pixel sits left of the first viridis-yellow pixel
    int darkX = -1;
    int brightX = -1;
    for (int px = 0; px < scImage.width(); ++px) {
        if (darkX < 0 && close(scImage.pixel(px, 150), RGB{68, 1, 84}, 4)) {
            darkX = px;
        }
        if (brightX < 0 && close(scImage.pixel(px, 150), RGB{253, 231, 37}, 4)) {
            brightX = px;
        }
    }
    ok &= expect(darkX >= 0 && brightX > darkX + 150, std::format("ImagePlot maps the first and last columns to the ends of viridis (x {} and {})", darkX, brightX));

    //! [plot_usage]
    const VectorXd samples = VectorXd::LinSpaced(50, -1.0, 1.0);
    VectorPlot plot; // a vector over its index, as MATLAB's plot(v)
    plot.set_data(std::vector<double>(samples.data(), samples.data() + samples.size()));
    plot.set_title("ramp");
    plot.set_x_label("sample");
    plot.set_y_label("value");
    //! [plot_usage]
    const FontTextMetrics metrics(FontLibrary::shared());
    ok &= expect(count_color(render(plot.render(400, 300, metrics)), RGB{255, 255, 255}, 0) < 400 * 300, "VectorPlot renders axes and data");

    //! [tf_plot_usage]
    MatrixXd tf = MatrixXd::Zero(50, 100);  // 100 samples at 100 Hz: 50 frequency rows of 1 Hz x 100 times
    tf.middleRows(20, 10).setConstant(1.0); // power in the 20-29 Hz bins
    ImagePlot tfPlot;
    tfPlot.set_colormap("Jet");
    tfPlot.set_time_frequency(tf, 100.0, 0.0, 50.0);
    //! [tf_plot_usage]
    const RasterImage tfImage = render(picture(tfPlot));
    const RGB jetTop = rgb(map_color(Colormap::Jet, 1.0));
    const RGB jetBottom = rgb(map_color(Colormap::Jet, 0.0));
    ok &= expect(count_color(tfImage, jetTop, 10) > 100 && count_color(tfImage, jetBottom, 10) > count_color(tfImage, jetTop, 10),
                 "ImagePlot::set_time_frequency draws the 20-30 Hz band in the top colour over a bottom-colour background");

    //! [filter_plot_usage]
    // Band pass 1-40 Hz at 250 Hz, 256 taps; frequencies are normed to the Nyquist frequency of 125 Hz
    const FilterKernel bandPass("BPF_1_40", FilterKernel::filter_type_index("BPF"), 256, 20.5 / 125.0, 39.0 / 125.0,
                                5.0 / 125.0, 250.0, FilterKernel::design_method_index("Cosine"));
    FilterResponseFigure filterFigure;
    filterFigure.set_filter(bandPass);
    //! [filter_plot_usage]
    filterFigure.resize(400, 300);
    ok &= expect(filterFigure.plot().cutoffs().size() == 2 && filterFigure.plot().nyquist() == 125.0 && count_color(render(picture(filterFigure)), RGB{220, 0, 0}, 30) > 100,
                 "FilterResponseFigure marks the two edges of the band pass in red");

    //! [figure_export]
    // Written only when MNE_CPP_FIGURE_DIR names a directory
    FigureWriter::save(picture(line), "line_plot", "LineChart: one period of a sine wave.");
    //! [figure_export]
    FigureWriter::save(picture(bar), "bar", "BarChart: counts of four amplitude classes.");
    FigureWriter::save(picture(spline), "spline", "SplinePlot: the same histogram as a smooth curve with three threshold markers.");
    FigureWriter::save(picture(image), "image_sc", "ImagePlot: a left-to-right ramp in the viridis colour map.");
    FigureWriter::save(picture(tfPlot), "tf_plot", "ImagePlot::set_time_frequency: power confined to the 20-29 Hz bins.");
    FigureWriter::save(picture(filterFigure), "filter_plot", "FilterResponseFigure: magnitude response of a 1-40 Hz band pass.");

    //! [svg_export]
    SVGOptions svgOptions;
    svgOptions.title = "LineChart";
    svgOptions.metrics = &metrics;
    const std::string svg = to_svg(picture(line), svgOptions); // or write_svg(list, "line_plot.svg", options)
    //! [svg_export]
    ok &= expect(svg.starts_with("<svg") && svg.contains("<polyline") && svg.contains("</svg>"), "to_svg writes the line chart as an SVG document with polylines");

    if (!show.empty()) {
        //! [chart_figure_usage]
        // A chart drawn to the view size as a SceneFigure, shown by a FigureView in any backend
        ChartFigure lineFigure([&line](Canvas& canvas, const TextMetrics& textMetrics, const Font& font) {
            line.draw(canvas, textMetrics, font);
        });
        FigureView lineView(lineFigure);
        //! [chart_figure_usage]
        ChartFigure imageFigure([&image](Canvas& canvas, const TextMetrics& textMetrics, const Font& font) {
            image.draw(canvas, textMetrics, font);
        });
        FigureView imageView(imageFigure);
        ChartFigure tfFigure([&tfPlot](Canvas& canvas, const TextMetrics& textMetrics, const Font& font) {
            tfPlot.draw(canvas, textMetrics, font);
        });
        FigureView tfView(tfFigure);
        FigureView filterView(filterFigure);
        const int shown = show_tiles(show.c_str(), {{"Line chart", &lineView}, {"Image", &imageView}, {"Time-frequency", &tfView}, {"Filter response", &filterView}},
                                     "MNE-CPP plot types", frames);
        ok &= expect(shown == 0, std::format("the charts are shown in a {} window", show));
    }

    std::println("{}", ok ? "All plot checks passed." : "plot checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
