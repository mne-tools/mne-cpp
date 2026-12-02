//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Disp plots: colour maps, bar and spline histograms, line plots, image and time-frequency maps.
 *
 * Colour maps are compared with matplotlib 3.10; every widget is rendered
 * offscreen with QWidget::grab() and its pixels are checked against the data
 * it was given. Exits non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/plots/filterplot.h>
#include <mne/viz/backends/qt/plots/axes_widget.h>
#include <mne/viz/backends/qt/qtconversions.h>
#include <mne/viz/figures/bar_chart.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/colormap.h>
#include <mne/viz/figures/spline_plot.h>
#include <mne/viz/backends/qt/plots/helpers/figureexporter.h>
#include <mne/viz/backends/qt/plots/helpers/scenepainter.h>
#include <mne/viz/backends/qt/plots/helpers/svg_writer.h>
#include <mne/viz/backends/qt/plots/heatmap_plot.h>
#include <mne/viz/backends/qt/plots/lineplot.h>
#include <mne/viz/backends/qt/plots/plot.h>
#include <mne/viz/backends/qt/plots/time_frequency_plot.h>
#include <mne/dsp/filter/filter_kernel.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QBuffer>
#include <QFont>
#include <QImage>
#include <QPainter>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <print>
#include <string_view>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;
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

bool close(QRgb a, QRgb b, int tol)
{
    return std::abs(qRed(a) - qRed(b)) <= tol && std::abs(qGreen(a) - qGreen(b)) <= tol && std::abs(qBlue(a) - qBlue(b)) <= tol;
}

/** Number of pixels in @p image within @p tol of @p color. */
int countColor(const QImage& image, QRgb color, int tol)
{
    int n = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            n += close(image.pixel(x, y), color, tol);
        }
    }
    return n;
}

/** Renders @p widget at 400 x 300 without showing it on screen. */
QImage render(QWidget& widget)
{
    widget.resize(400, 300);
    widget.setAttribute(Qt::WA_DontShowOnScreen);
    widget.show();
    QApplication::processEvents();
    return widget.grab().toImage();
}

/** Paints @p figure at 400 x 300 on white with Qt's text, as a widget shows it. */
template<typename Figure>
QImage renderFigure(const Figure& figure)
{
    QImage image(400, 300, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter painter(&image);
    const QFont font;
    const QtTextMetrics metrics(font);
    viz::Canvas canvas(image.width(), image.height());
    figure.draw(canvas, metrics, toSceneFont(font));
    paintScene(painter, canvas.display_list(), font);
    return image;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    bool ok = true;
    const QRgb steelBlue = qRgb(70, 130, 180);

    //! [colormap_usage]
    const QRgb low = toQColor(map_color("Viridis", 0.0)).rgba(); // v in [0, 1]
    const QRgb mid = toQColor(map_color("Viridis", 0.5)).rgba();
    const QRgb jet = toQColor(map_color(Colormap::Jet, 0.25)).rgba();
    //! [colormap_usage]
    // matplotlib.colormaps["viridis"](0, 0.5, 1) and ["jet"](0.25, 0.5), ["cool"](0.5); bone is MNE-C's piecewise ramp, not matplotlib's
    ok &= expect(close(low, qRgb(68, 1, 84), 1) && close(mid, qRgb(33, 145, 140), 1) && close(toQColor(map_color("Viridis", 1.0)).rgba(), qRgb(253, 231, 37), 1) && close(jet, qRgb(0, 128, 255), 1) && close(toQColor(map_color(Colormap::Jet, 0.5)).rgba(), qRgb(125, 255, 122), 5) && close(toQColor(map_color(Colormap::Cool, 0.5)).rgba(), qRgb(128, 127, 255), 1),
                 "Colormap viridis, jet and cool match matplotlib to 1-5 levels");

    //! [bar_usage]
    // The counts of four amplitude classes with edges 0, 1, 2, 3, 4
    BarChart bar;
    bar.set_title("Amplitude histogram");
    bar.set_bars({"0 to 1", "1 to 2", "2 to 3", "3 to 4"}, {5, 20, 10, 15});
    bar.set_x_label("Amplitude");
    bar.set_y_label("Count");
    //! [bar_usage]
    const QImage barImage = renderFigure(bar);
    // Plot height 300 - 40 - 100 = 160 px and the tallest bar (20 counts) fills it, so heights follow the counts
    QList<int> heights;
    for (int b = 0; b < 4; ++b) {
        int h = 0;
        for (int py = 0; py < barImage.height(); ++py) {
            h += close(barImage.pixel(60 + 80 * b + 40, py), steelBlue, 2);
        }
        heights.append(h);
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
    const QImage splineImage = renderFigure(spline);
    ok &= expect(countColor(splineImage, steelBlue, 30) > 50, "SplinePlot draws its curve");

    //! [line_plot_usage]
    std::vector<double> x;
    std::vector<double> y;
    for (int i = 0; i <= 100; ++i) {
        x.push_back(i / 100.0);
        y.push_back(std::sin(2.0 * std::numbers::pi * x.back()));
    }
    LinePlot line(x, y, "sin(2 pi t)");
    line.setXLabel("t [s]");
    line.setYLabel("amplitude");
    //! [line_plot_usage]
    const QImage lineImage = render(line);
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
    ok &= expect(bottom > top + 100, std::format("LinePlot spans {} px vertically for a full sine period", bottom - top));

    //! [image_sc_usage]
    MatrixXd ramp(4, 8);
    for (int r = 0; r < ramp.rows(); ++r) {
        for (int c = 0; c < ramp.cols(); ++c) {
            ramp(r, c) = c; // rises left to right
        }
    }
    HeatmapPlot image(ramp); // min..max mapped to 0..1, "Hot" by default
    image.setColorMap("Viridis");
    image.setTitle("ramp");
    image.setExtent(0.0, 0.7, 4.0, 1.0); // columns at 0 .. 0.7 s, rows 1 .. 4 from the top
    image.setXLabel("Time [s]");
    image.setYLabel("Trial");
    image.setColorbarLabel("Value");
    //! [image_sc_usage]
    const QImage scImage = render(image);
    // Along the middle row the first viridis-dark pixel sits left of the first viridis-yellow pixel
    int darkX = -1;
    int brightX = -1;
    for (int px = 0; px < scImage.width(); ++px) {
        if (darkX < 0 && close(scImage.pixel(px, 150), qRgb(68, 1, 84), 4)) {
            darkX = px;
        }
        if (brightX < 0 && close(scImage.pixel(px, 150), qRgb(253, 231, 37), 4)) {
            brightX = px;
        }
    }
    ok &= expect(darkX >= 0 && brightX > darkX + 150, std::format("HeatmapPlot maps the first and last columns to the ends of viridis (x {} and {})", darkX, brightX));

    //! [plot_usage]
    VectorXd samples = VectorXd::LinSpaced(50, -1.0, 1.0);
    Plot plot(samples); // Plot is an AxesWidget with title and axis labels
    plot.setTitle("ramp");
    plot.setXLabel("sample");
    plot.setYLabel("value");
    //! [plot_usage]
    const QImage plotImage = render(plot);
    ok &= expect(countColor(plotImage, qRgb(255, 255, 255), 0) < plotImage.width() * plotImage.height(), "Plot renders axes and data");

    //! [tf_plot_usage]
    MatrixXd tf = MatrixXd::Zero(50, 100);  // 100 samples at 100 Hz: 50 frequency rows of 1 Hz x 100 times
    tf.middleRows(20, 10).setConstant(1.0); // power in the 20-29 Hz bins
    TimeFrequencyPlot tfPlot(tf, 100.0, 0.0, 50.0, Jet);
    //! [tf_plot_usage]
    const QImage tfImage = render(tfPlot);
    ok &= expect(countColor(tfImage, toQColor(map_color(Colormap::Jet, 1.0)).rgba(), 10) > 100 && countColor(tfImage, toQColor(map_color(Colormap::Jet, 0.0)).rgba(), 10) > countColor(tfImage, toQColor(map_color(Colormap::Jet, 1.0)).rgba(), 10),
                 "TimeFrequencyPlot draws the 20-30 Hz band in the top colour over a bottom-colour background");

    //! [filter_plot_usage]
    // Band pass 1-40 Hz at 250 Hz, 256 taps; frequencies are normed to the Nyquist frequency of 125 Hz
    const FilterKernel bandPass("BPF_1_40", FilterKernel::filter_type_index("BPF"), 256, 20.5 / 125.0, 39.0 / 125.0,
                                5.0 / 125.0, 250.0, FilterKernel::design_method_index("Cosine"));
    FilterPlot filterPlot;
    filterPlot.setFilter(bandPass);
    //! [filter_plot_usage]
    ok &= expect(filterPlot.plot().cutoffs().size() == 2 && filterPlot.plot().nyquist() == 125.0 && countColor(render(filterPlot), qRgb(220, 0, 0), 30) > 100,
                 "FilterPlot marks the two edges of the band pass in red");

    //! [figure_export]
    // Written only when MNE_CPP_FIGURE_DIR names a directory
    FigureExporter::save(line, "line_plot", "LinePlot: one period of a sine wave.");
    //! [figure_export]
    FigureExporter::save(barImage, "bar", "BarChart: counts of four amplitude classes.");
    FigureExporter::save(splineImage, "spline", "SplinePlot: the same histogram as a smooth curve with three threshold markers.");
    FigureExporter::save(image, "image_sc", "HeatmapPlot: a left-to-right ramp in the viridis colour map.");
    FigureExporter::save(tfPlot, "tf_plot", "TimeFrequencyPlot: power confined to the 20-29 Hz bins.");
    FigureExporter::save(filterPlot, "filter_plot", "FilterPlot: magnitude response of a 1-40 Hz band pass.");

    //! [svg_export]
    QBuffer svgBuffer; // or svg.setFileName("line_plot.svg")
    SVGWriter svg;
    svg.setOutputDevice(&svgBuffer);
    svg.setSize(line.size());
    svg.setTitle("LinePlot");
    QPainter svgPainter(&svg);
    line.render(&svgPainter); // render(QPainter*) keeps child widgets in the same document
    svgPainter.end();
    //! [svg_export]
    ok &= expect(svgBuffer.data().startsWith("<?xml") && svgBuffer.data().contains("<path") && svgBuffer.data().trimmed().endsWith("</svg>"),
                 "SVGWriter writes the line plot as an SVG document with paths");

    std::println("{}", ok ? "All disp plot checks passed." : "disp plot checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
