//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Channels library: montages, layouts and selections.
 *
 * Every step checks its result (round trips, known electrode positions) and the
 * example exits non-zero on a mismatch.
 * All files are written to a temporary directory.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/channels/channels.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <format>
#include <limits>
#include <numbers>
#include <optional>
#include <print>
#include <random>
#include <string>
#include <string_view>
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

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

//=============================================================================================================
/** Draws @p panel into @p figure with its top-left corner at (@p x, @p y); the figure grows to hold it. */
void place(viz::DisplayList& figure, const viz::DisplayList& panel, double x, double y)
{
    figure.width = std::max(figure.width, x + panel.width);
    figure.height = std::max(figure.height, y + panel.height);
    figure.background = figure.background ? figure.background : panel.background;
    const viz::Affine2D shift = viz::Affine2D::translation(x, y);
    figure.commands.reserve(figure.commands.size() + panel.commands.size());
    for (viz::Command command : panel.commands) {
        command.transform = command.transform * shift;
        for (viz::Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        figure.commands.push_back(std::move(command));
    }
}

//=============================================================================================================
/** Points drawn as dots, optionally named. */
struct Markers
{
    std::string label;                   /**< Legend entry. */
    viz::Color color;                    /**< Fill colour. */
    std::vector<Eigen::Vector2d> points; /**< Positions in data units. */
    double radius = 4.0;                 /**< Dot radius in pixels. */
    std::vector<std::string> names = {}; /**< Text next to each point, none if empty. */
};

//=============================================================================================================
/** A polyline in data units. */
struct Curve
{
    std::string label;                            /**< Legend entry, none if empty. */
    viz::Color color;                             /**< Line colour. */
    std::vector<Eigen::Vector2d> points;          /**< Vertices in data units. */
    viz::LineStyle style = viz::LineStyle::Solid; /**< Dash pattern. */
};

//=============================================================================================================
/** A scatter plot with equal scales on both axes, ticks, axis labels and a legend row below the axes. */
viz::DisplayList scatter_panel(const std::string& title, const std::string& xLabel, const std::string& yLabel, const std::vector<Curve>& curves,
                               const std::vector<Markers>& markers, double width, double height, const viz::TextMetrics& metrics, const viz::Font& font)
{
    const double line = metrics.height(font);
    const double left = 64.0;
    const double top = 2.0 * line + 12.0;
    const double plotWidth = width - left - 16.0;
    const double plotHeight = height - top - 5.0 * line - 34.0; // two legend rows below
    Eigen::Vector2d lo = Eigen::Vector2d::Constant(std::numeric_limits<double>::max());
    Eigen::Vector2d hi = Eigen::Vector2d::Constant(std::numeric_limits<double>::lowest());
    for (const Curve& c : curves) {
        for (const Eigen::Vector2d& p : c.points) {
            lo = lo.cwiseMin(p);
            hi = hi.cwiseMax(p);
        }
    }
    for (const Markers& m : markers) {
        for (const Eigen::Vector2d& p : m.points) {
            lo = lo.cwiseMin(p);
            hi = hi.cwiseMax(p);
        }
    }
    const Eigen::Vector2d centre = 0.5 * (lo + hi);
    const Eigen::Vector2d span = (hi - lo).cwiseMax(1e-12) * 1.15;
    const double scale = std::min(plotWidth / span.x(), plotHeight / span.y()); // pixels per data unit, equal on both axes
    const auto toPixel = [&](const Eigen::Vector2d& p) {
        return viz::Point{left + 0.5 * plotWidth + (p.x() - centre.x()) * scale, top + 0.5 * plotHeight - (p.y() - centre.y()) * scale};
    };
    const double xMin = centre.x() - 0.5 * plotWidth / scale;
    const double xMax = centre.x() + 0.5 * plotWidth / scale;
    const double yMin = centre.y() - 0.5 * plotHeight / scale;
    const double yMax = centre.y() + 0.5 * plotHeight / scale;

    viz::Canvas canvas(width, height, viz::Color::white());
    canvas.set_antialiasing(true);
    viz::Font titleFont = font;
    titleFont.pixel_size *= 1.25;
    titleFont.bold = true;
    canvas.set_font(titleFont);
    canvas.set_pen(viz::Color{51, 51, 51});
    canvas.draw_text(viz::Rect{0, 4, width, 1.5 * line}, viz::Align::Center, title);
    canvas.set_font(font);
    for (const double t : viz::nice_ticks(xMin, xMax, 8)) {
        const double x = toPixel({t, 0.0}).x;
        canvas.set_pen(viz::Pen{{230, 230, 230}, 1});
        canvas.draw_line({x, top}, {x, top + plotHeight});
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{x - 40, top + plotHeight + 4, 80, line}, viz::Align::HCenter | viz::Align::Top, viz::tick_label(t));
    }
    for (const double t : viz::nice_ticks(yMin, yMax, 6)) {
        const double y = toPixel({0.0, t}).y;
        canvas.set_pen(viz::Pen{{230, 230, 230}, 1});
        canvas.draw_line({left, y}, {left + plotWidth, y});
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{0, y - line, left - 8, 2 * line}, viz::Align::Right | viz::Align::VCenter, viz::tick_label(t));
    }
    canvas.draw_text(viz::Rect{left, top + plotHeight + line + 6, plotWidth, line}, viz::Align::Center, xLabel);
    canvas.save();
    canvas.translate(14.0, top + 0.5 * plotHeight);
    canvas.rotate(-90.0);
    canvas.draw_text(viz::Rect{-0.5 * plotHeight, -line, plotHeight, 2 * line}, viz::Align::Center, yLabel);
    canvas.restore();

    canvas.save();
    canvas.clip_rect(viz::Rect{left, top, plotWidth, plotHeight});
    for (const Curve& c : curves) {
        std::vector<viz::Point> pixels;
        pixels.reserve(c.points.size());
        for (const Eigen::Vector2d& p : c.points) {
            pixels.push_back(toPixel(p));
        }
        canvas.set_pen(viz::Pen{c.color, 1.5, c.style});
        canvas.draw_polyline(pixels);
    }
    for (const Markers& m : markers) {
        canvas.set_pen(viz::Pen{viz::Color{255, 255, 255}, 0.8});
        canvas.set_brush(viz::Brush::solid(m.color));
        for (std::size_t i = 0; i < m.points.size(); ++i) {
            const viz::Point p = toPixel(m.points[i]);
            canvas.draw_ellipse(p, m.radius, m.radius);
            if (i < m.names.size()) {
                canvas.set_pen(viz::Color{51, 51, 51});
                canvas.draw_text(viz::Rect{p.x + m.radius + 2, p.y - line, 80, 2 * line}, viz::Align::Left | viz::Align::VCenter, m.names[i]);
                canvas.set_pen(viz::Pen{viz::Color{255, 255, 255}, 0.8});
            }
        }
    }
    canvas.restore();
    canvas.set_brush(viz::Brush{});
    canvas.set_pen(viz::Pen{{136, 136, 136}, 1});
    canvas.draw_rect(viz::Rect{left, top, plotWidth, plotHeight});

    // Legend below the axis label, wrapped onto a second row when it does not fit
    double x = left;
    double y = top + plotHeight + 2.0 * line + 14.0;
    const auto next = [&](double itemWidth) {
        if (x > left && x + itemWidth > width - 8.0) {
            x = left;
            y += line + 6.0;
        }
    };
    for (const Curve& c : curves) {
        if (c.label.empty()) {
            continue;
        }
        next(30 + metrics.advance(font, c.label));
        canvas.set_pen(viz::Pen{c.color, 1.5, c.style});
        canvas.draw_line({x, y + 0.5 * line}, {x + 24, y + 0.5 * line});
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{x + 30, y, 400, line}, viz::Align::Left | viz::Align::VCenter, c.label);
        x += 30 + metrics.advance(font, c.label) + 20;
    }
    for (const Markers& m : markers) {
        next(16 + metrics.advance(font, m.label));
        canvas.set_pen(viz::Pen{viz::Color{255, 255, 255}, 0.8});
        canvas.set_brush(viz::Brush::solid(m.color));
        canvas.draw_ellipse({x + 6, y + 0.5 * line}, m.radius, m.radius);
        canvas.set_brush(viz::Brush{});
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{x + 16, y, 400, line}, viz::Align::Left | viz::Align::VCenter, m.label);
        x += 16 + metrics.advance(font, m.label) + 20;
    }
    return canvas.take();
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / std::format("mne_cpp_ex_channels_{}", std::random_device{}());
    std::filesystem::create_directories(dir);
    bool ok = true;

    //! [channel_selection_file_usage]
    // MNE .sel: one "name:ch1|ch2|..." group per line, read back in file order
    const std::vector<ChannelSelection> selections{{"Left-temporal", {"MEG 0111", "MEG 0112", "MEG 0113"}}, {"Vertex", {"MEG 0711"}}};
    ChannelSelectionFile::write_sel(dir / "groups.sel", selections);
    const auto reread = ChannelSelectionFile::read_sel(dir / "groups.sel");
    //! [channel_selection_file_usage]
    ok &= expect(reread && *reread == selections, "ChannelSelectionFile .sel round trip");

    //! [standard_montage_usage]
    const DigMontage montage1020 = make_standard_montage("standard_1020").value(); // mne's standard_1005 positions, metres, MNI frame
    const std::vector<Vector3d> positions = electrode_positions(montage1020);      // one per name of montage1020.ch_names
    //! [standard_montage_usage]
    const Vector3d cz = positions[static_cast<std::size_t>(index_of(montage1020.ch_names, "Cz"))];
    ok &= expect(montage1020.ch_names.size() == 21 && montage1020.dig.size() == 24 && (cz - Vector3d(0.0004009, -0.009167, 0.100244)).norm() < 1e-7,
                 std::format("10-20 montage: {} electrodes and 3 fiducials, Cz at (0.4, -9.2, 100.2) mm", montage1020.ch_names.size()));

    //! [layout_maker_usage]
    // Azimuthal equidistant projection around the fitted sphere: Cz lands near the centre, the nose points up
    const StringList& names = montage1020.ch_names;
    const LayoutOptions options{.radius = 20.0, .box_width = 5.0, .box_height = 4.0};
    const auto layout = LayoutMaker::make_layout(positions, options);
    if (layout)
        LayoutMaker::write_lout(dir / "1020.lout", *layout, names, options);
    //! [layout_maker_usage]
    if (layout) {
        const auto box = [&](std::string_view name) {
            return (*layout)[static_cast<std::size_t>(index_of(names, name))];
        };
        // Box corners: the box of an electrode at (x, y) starts at (x - w/2, y - h/2)
        const Vector2d czCentre = box("Cz") + Vector2d(2.5, 2.0);
        ok &= expect(czCentre.norm() < 1.0 && box("Fp1").y() > box("Cz").y() && box("O1").y() < box("Cz").y() && box("Fp1").x() < box("Cz").x() && box("T8").x() > box("Cz").x(),
                     std::format("LayoutMaker: Cz at ({:g}, {:g}), Fp1 front-left, O1 back, T8 right", czCentre.x(), czCentre.y()));

        //! [channels_layout_figure]
        // The montage seen from above (input) and the 2-D layout LayoutMaker projected from it (output)
        const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
        const viz::Font font{"", 0.0, 13.0};
        Markers electrodes{"electrodes", viz::Color{70, 130, 180}, {}};
        Markers boxes{"box centres", viz::Color{200, 60, 40}, {}};
        electrodes.points.reserve(positions.size());
        boxes.points.reserve(layout->size());
        for (std::size_t i = 0; i < positions.size(); ++i) {
            electrodes.points.emplace_back(1000.0 * positions[i].x(), 1000.0 * positions[i].y());
        }
        for (const Vector2d& corner : *layout) {
            boxes.points.push_back(corner + Vector2d(0.5 * options.box_width, 0.5 * options.box_height));
        }
        electrodes.names = names;
        boxes.names = names;
        std::vector<Vector2d> rim;
        rim.reserve(121);
        for (int i = 0; i <= 120; ++i) {
            const double angle = 2.0 * std::numbers::pi * i / 120.0;
            rim.emplace_back(options.radius * std::cos(angle), options.radius * std::sin(angle));
        }
        viz::DisplayList figure;
        place(figure, scatter_panel("Standard 10-20 montage, top view", "x (mm), right", "y (mm), nose", {}, {electrodes}, 560, 560, metrics, font), 0.0, 0.0);
        place(figure,
              scatter_panel("LayoutMaker::make_layout", "x (layout units)", "y (layout units)", {{"layout radius", viz::Color{150, 150, 150}, rim, viz::LineStyle::Dash}},
                            {boxes}, 560, 560, metrics, font),
              560.0, 0.0);
        // Where the figure puts the electrodes: on the top view (mm) and on the layout (layout units), named
        viz::FigurePlacement placement;
        for (std::size_t i = 0; i < names.size() && i < electrodes.points.size() && i < boxes.points.size(); ++i) {
            placement.add("electrode").on_layout(electrodes.points[i].x(), electrodes.points[i].y()).with_name(names[i]);
            placement.add("box").on_layout(boxes.points[i].x(), boxes.points[i].y()).with_name(names[i]);
        }
        placement.save(viz::FigureWriter::save(figure, "layout",
                                               std::format("The {} electrodes of the 10-20 montage seen from above (left) and the layout LayoutMaker projects "
                                                           "from them (right, box centres): Cz in the middle, the nose up, the left hemisphere on the left.",
                                                           montage1020.ch_names.size())));
        //! [channels_layout_figure]
    } else {
        ok &= expect(false, "LayoutMaker projects the 10-20 montage");
    }

    std::ofstream(dir / "cap.elc") << "NumberPositions=\t2\nUnitPosition\tmm\nPositions\nFp1 :\t-29.4\t83.9\t-7.0\nCz :\t0.0\t0.0\t87.0\n"
                                      "Labels\nFp1\tCz\n";
    //! [asa_electrode_reader_usage]
    // ANT .elc electrode file: names and 3-D positions, converted from the file's unit to metres
    const std::optional<DigMontage> cap = ASAElectrodeReader::read_elc(dir / "cap.elc");
    //! [asa_electrode_reader_usage]
    ok &= expect(cap && cap->ch_names == StringList({"Fp1", "Cz"}) && electrode_positions(*cap).size() == 2 &&
                     (electrode_positions(*cap)[1] - Vector3d(0.0, 0.0, 0.087)).norm() < 1e-7,
                 "ASAElectrodeReader reads the electrode names and positions of an .elc file in metres");

    std::filesystem::remove_all(dir);
    std::println("{}", ok ? "All channels checks passed." : "channels checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
