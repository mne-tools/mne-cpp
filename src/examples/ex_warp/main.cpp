//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     May 2026
 * @brief    Example demonstrating thin-plate-spline (TPS) warping with mne::Warp.
 *
 * This example shows how to non-rigidly register one 3-D geometry onto another
 * using a set of landmark correspondences. It defines a small set of source
 * landmarks (the corners of a unit cube), a matching set of destination
 * landmarks (an affine stretch plus a non-linear bump), warps a regular grid of
 * source vertices onto the destination geometry, and verifies that the warp maps
 * the source landmarks exactly onto the destination landmarks - the defining
 * property of Bookstein's thin-plate spline.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/math/warp.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/ticks.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <format>
#include <limits>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

/** One point set of the figure: markers at its points, optionally joined by edges. */
struct PointLayer
{
    const MatrixXf* points = nullptr;             /**< One point per row. */
    std::vector<std::pair<int, int>> edges;       /**< Rows joined by a line. */
    viz::Color color;                             /**< Colour of markers and lines. */
    double radius = 3.0;                          /**< Marker radius in pixels. */
    bool ring = false;                            /**< A ring instead of a disc. */
    viz::LineStyle style = viz::LineStyle::Solid; /**< Style of the edges. */
};

//=============================================================================================================
/**
 * Draws the point sets projected onto two coordinate axes, with the same scale on both, into @p box.
 *
 * @param[in, out] canvas    Canvas.
 * @param[in]      box       Rectangle of the panel.
 * @param[in]      across    Coordinate along the horizontal axis (0 = x, 1 = y, 2 = z).
 * @param[in]      up        Coordinate along the vertical axis.
 * @param[in]      title     Title above the axes.
 * @param[in]      layers    The point sets, drawn in order.
 * @param[in]      metrics   Measures the text.
 * @param[in]      font      Font of ticks and labels.
 */
void draw_projection(viz::Canvas& canvas, const viz::Rect& box, int across, int up, const std::string& title, const std::vector<PointLayer>& layers,
                     const viz::TextMetrics& metrics, const viz::Font& font)
{
    constexpr std::array<const char*, 3> names{"x", "y", "z"};
    const double line = metrics.height(font);
    const viz::Rect area{box.x + 3.0 * line, box.y + 2.0 * line, box.width - 3.0 * line - 12.0, box.height - 5.0 * line};

    // Data range, padded and widened so that one unit is as long on both axes
    double minX = std::numeric_limits<double>::max();
    double maxX = std::numeric_limits<double>::lowest();
    double minY = minX;
    double maxY = maxX;
    for (const PointLayer& layer : layers) {
        minX = std::min(minX, static_cast<double>(layer.points->col(across).minCoeff()));
        maxX = std::max(maxX, static_cast<double>(layer.points->col(across).maxCoeff()));
        minY = std::min(minY, static_cast<double>(layer.points->col(up).minCoeff()));
        maxY = std::max(maxY, static_cast<double>(layer.points->col(up).maxCoeff()));
    }
    const double pad = 0.1 * std::max(maxX - minX, maxY - minY);
    const double scale = std::min(area.width / (maxX - minX + 2.0 * pad), area.height / (maxY - minY + 2.0 * pad));
    const double centerX = 0.5 * (minX + maxX);
    const double centerY = 0.5 * (minY + maxY);
    const auto toPixel = [&](double x, double y) {
        return viz::Point{area.center().x + (x - centerX) * scale, area.center().y - (y - centerY) * scale};
    };

    canvas.save();
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    const viz::Color text{51, 51, 51};
    const viz::Color grid{230, 230, 230};
    for (const double v : viz::nice_ticks(centerX - 0.5 * area.width / scale, centerX + 0.5 * area.width / scale, 6)) {
        const double px = toPixel(v, 0.0).x;
        canvas.set_pen(viz::Pen{grid, 1.0});
        canvas.draw_line({px, area.top()}, {px, area.bottom()});
        canvas.set_pen(text);
        canvas.draw_text(viz::Rect{px - 40.0, area.bottom() + 4.0, 80.0, line}, viz::Align::HCenter | viz::Align::Top, viz::tick_label(v));
    }
    for (const double v : viz::nice_ticks(centerY - 0.5 * area.height / scale, centerY + 0.5 * area.height / scale, 6)) {
        const double py = toPixel(0.0, v).y;
        canvas.set_pen(viz::Pen{grid, 1.0});
        canvas.draw_line({area.left(), py}, {area.right(), py});
        canvas.set_pen(text);
        canvas.draw_text(viz::Rect{box.x, py - line, area.left() - box.x - 6.0, 2.0 * line}, viz::Align::Right | viz::Align::VCenter, viz::tick_label(v));
    }
    canvas.draw_text(viz::Rect{area.left(), area.bottom() + line + 6.0, area.width, line}, viz::Align::Center, names[static_cast<std::size_t>(across)]);
    canvas.draw_text(viz::Rect{box.x, area.top() - line - 4.0, 2.0 * line, line}, viz::Align::Left | viz::Align::VCenter, names[static_cast<std::size_t>(up)]);
    viz::Font titleFont = font;
    titleFont.bold = true;
    canvas.set_font(titleFont);
    canvas.draw_text(viz::Rect{area.left(), box.y, area.width, 1.6 * line}, viz::Align::Center, title);

    canvas.save();
    canvas.clip_rect(area);
    for (const PointLayer& layer : layers) {
        const MatrixXf& points = *layer.points;
        canvas.set_pen(viz::Pen{layer.color, 1.5, layer.style});
        for (const auto& [a, b] : layer.edges) {
            canvas.draw_line(toPixel(points(a, across), points(a, up)), toPixel(points(b, across), points(b, up)));
        }
        canvas.set_pen(viz::Pen{layer.color, 2.0});
        canvas.set_brush(layer.ring ? viz::Brush{} : viz::Brush::solid(layer.color));
        for (Index i = 0; i < points.rows(); ++i) {
            canvas.draw_ellipse(toPixel(points(i, across), points(i, up)), layer.radius, layer.radius);
        }
    }
    canvas.restore();
    canvas.set_pen(viz::Pen{{136, 136, 136}, 1.0});
    canvas.set_brush(viz::Brush{});
    canvas.draw_rect(area);
    canvas.restore();
}

//=============================================================================================================
/**
 * Writes the source grid, the landmarks and the warped grid seen from the front and from above as a figure.
 *
 * @param[in] sourceLm     Source landmarks, the corners of the unit cube (row = x + 2 y + 4 z).
 * @param[in] destLm       Destination landmarks.
 * @param[in] sourceVert   The n x n x n source grid, z fastest.
 * @param[in] warpedVert   The warped grid.
 * @param[in] n            Points per grid edge.
 * @param[in] error        Largest landmark interpolation error.
 */
void write_warp_figure(const MatrixXf& sourceLm, const MatrixXf& destLm, const MatrixXf& sourceVert, const MatrixXf& warpedVert, int n, float error)
{
    // Grid lines between neighbouring grid points, and the edges of the landmark cube
    std::vector<std::pair<int, int>> gridEdges;
    const auto points = static_cast<std::size_t>(n);
    gridEdges.reserve(3 * points * points * points);
    for (int ix = 0; ix < n; ++ix) {
        for (int iy = 0; iy < n; ++iy) {
            for (int iz = 0; iz < n; ++iz) {
                const int row = (ix * n + iy) * n + iz;
                if (ix + 1 < n) {
                    gridEdges.emplace_back(row, row + n * n);
                }
                if (iy + 1 < n) {
                    gridEdges.emplace_back(row, row + n);
                }
                if (iz + 1 < n) {
                    gridEdges.emplace_back(row, row + 1);
                }
            }
        }
    }
    std::vector<std::pair<int, int>> cubeEdges;
    cubeEdges.reserve(12);
    for (int a = 0; a < 8; ++a) {
        for (const int bit : {1, 2, 4}) {
            if ((a & bit) == 0) {
                cubeEdges.emplace_back(a, a | bit);
            }
        }
    }

    const viz::Color grey{150, 150, 150};
    const viz::Color blue{30, 100, 200};
    const viz::Color red{210, 40, 40};
    const std::vector<PointLayer> layers{{&sourceVert, gridEdges, grey, 2.5, false, viz::LineStyle::Dash},
                                         {&sourceLm, {}, {70, 70, 70}, 6.0, true, viz::LineStyle::Solid},
                                         {&warpedVert, gridEdges, blue, 2.5, false, viz::LineStyle::Solid},
                                         {&destLm, cubeEdges, red, 7.0, true, viz::LineStyle::Dot}};

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    constexpr double kPanel = 480.0;
    constexpr double kLegend = 34.0;
    viz::Canvas canvas(2.0 * kPanel, kLegend + kPanel, viz::Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    // The legend shows each set as its markers are drawn
    const std::array<std::pair<std::size_t, std::string>, 4> legend{{{0, std::format("source grid ({} points)", sourceVert.rows())},
                                                                     {1, "source landmarks"},
                                                                     {3, "destination landmarks"},
                                                                     {2, "warped grid"}}};
    double x = 16.0;
    for (const auto& [index, label] : legend) {
        const PointLayer& layer = layers[index];
        const double radius = layer.ring ? 6.0 : 4.0;
        canvas.set_pen(viz::Pen{layer.color, 2.0});
        canvas.set_brush(layer.ring ? viz::Brush{} : viz::Brush::solid(layer.color));
        canvas.draw_ellipse({x + 7.0, kLegend / 2.0}, radius, radius);
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{x + 18.0, 0.0, 240.0, kLegend}, viz::Align::Left | viz::Align::VCenter, label);
        x += 42.0 + metrics.advance(font, label);
    }
    draw_projection(canvas, viz::Rect{0.0, kLegend, kPanel, kPanel}, 0, 2, "from the front (x, z)", layers, metrics, font);
    draw_projection(canvas, viz::Rect{kPanel, kLegend, kPanel, kPanel}, 0, 1, "from above (x, y)", layers, metrics, font);
    viz::FigureWriter::save(canvas.take(), "warp",
                            std::format("Thin-plate-spline warp of a {0} x {0} x {0} grid on the unit cube (grey): the {1} source landmarks at the "
                                        "cube corners map onto the stretched and lifted destination landmarks (red), and the warped grid (blue) "
                                        "passes through every one of them, largest error {2:.1e}.",
                                        n, sourceLm.rows(), error));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

//=============================================================================================================
/**
 * The function main marks the entry point of the program.
 * By default, main starts the warp example.
 *
 * @param[in] argc  (argument count) is an integer that indicates how many arguments were entered on the
 *                  command line when the program was started.
 * @param[in] argv  (argument vector) is an array of pointers to arrays of character objects.
 *
 * @return the value that was set to exit() (which is 0 if exit() is called via quit()).
 */
int main(int argc, char* argv[])
{
    QCoreApplication a(argc, argv);

    //
    // Source landmarks: the eight corners of a unit cube.
    //
    MatrixXf sourceLm(8, 3);
    sourceLm << 0.f, 0.f, 0.f,
        1.f, 0.f, 0.f,
        0.f, 1.f, 0.f,
        1.f, 1.f, 0.f,
        0.f, 0.f, 1.f,
        1.f, 0.f, 1.f,
        0.f, 1.f, 1.f,
        1.f, 1.f, 1.f;

    //
    // Destination landmarks: an affine stretch (x2 along x, x1.5 along y) plus a
    // non-linear bump that lifts the cube's top face. This is the kind of
    // template-to-subject deformation TPS is designed to capture.
    //
    MatrixXf destLm = sourceLm;
    destLm.col(0) *= 2.0f;
    destLm.col(1) *= 1.5f;
    for (int i = 0; i < destLm.rows(); ++i) {
        destLm(i, 2) += 0.25f * sourceLm(i, 2); // lift proportional to height
    }

    //
    // Source vertices: a regular 3x3x3 grid spanning the source cube. These stand
    // in for the vertices of a template mesh (e.g. a scalp or cortex surface).
    //
    const int iN = 3;
    MatrixXf sourceVert(iN * iN * iN, 3);
    int iRow = 0;
    for (int ix = 0; ix < iN; ++ix) {
        for (int iy = 0; iy < iN; ++iy) {
            for (int iz = 0; iz < iN; ++iz) {
                sourceVert.row(iRow++) << ix / float(iN - 1),
                    iy / float(iN - 1),
                    iz / float(iN - 1);
            }
        }
    }

    //
    // Fit the thin-plate spline from the landmark correspondences and apply it to
    // the source vertices in one call.
    //
    Warp warp;
    MatrixXf warpedVert = warp.calculate(sourceLm, destLm, sourceVert);

    //
    // Verify the defining TPS property: the source landmarks map exactly onto the
    // destination landmarks. We warp the landmarks themselves and compare.
    //
    MatrixXf warpedLm = warp.calculate(sourceLm, destLm, sourceLm);
    const float fMaxLmError = (warpedLm - destLm).cwiseAbs().maxCoeff();

    Log::info("Thin-plate-spline warp example");
    Log::info("  source landmarks : {}", sourceLm.rows());
    Log::info("  warped vertices  : {}", warpedVert.rows());
    Log::info("  max landmark interpolation error : {}", fMaxLmError);

    if (fMaxLmError < 1e-3f) {
        Log::info("  -> landmarks reproduced exactly (TPS interpolation property holds).");
    } else {
        Log::warning("  -> unexpected landmark error; the warp did not interpolate the landmarks.");
        return 1;
    }

    Log::info("First warped vertex : {} {} {}", warpedVert(0, 0), warpedVert(0, 1), warpedVert(0, 2));
    Log::info("Last warped vertex  : {} {} {}", warpedVert(warpedVert.rows() - 1, 0), warpedVert(warpedVert.rows() - 1, 1), warpedVert(warpedVert.rows() - 1, 2));

    write_warp_figure(sourceLm, destLm, sourceVert, warpedVert, iN, fMaxLmError);

    return 0;
}
