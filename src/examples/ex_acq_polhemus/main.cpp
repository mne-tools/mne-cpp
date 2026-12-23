//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Polhemus digitiser: stream stylus poses, register fiducials captured with the button, collect points.
 *
 * Streams a simulated Fastrak through polhemus:// (no hardware needed), captures three fiducials at stylus
 * button presses, registers them onto known model positions, receives the poses through the callbacks of
 * PolhemusDigitizer, and keeps a list of digitised points. Every step checks its result and the example exits
 * non-zero on a mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/acq/devices/polhemus/digitized_point_set.h>
#include <mne/acq/devices/polhemus/polhemus_coregistration.h>
#include <mne/acq/devices/polhemus/polhemus_digitizer.h>
#include <mne/core/core.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

bool expect(bool condition, const char* what)
{
    std::printf("%s %s\n", condition ? "  ok  " : "  FAIL", what);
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
    bool ok = true;

    //! [polhemus_stream_usage]
    register_polhemus_scheme();
    // Stylus on station 1, head tracker on station 2; the simulated stylus button is pressed every 0.4 s.
    // A Fastrak on a serial port: "polhemus:///dev/cu.usbserial-1?stations=1,2"
    auto device = AcquisitionDevice::open("polhemus://?simulate=1&stations=1,2&button=0.4");
    if (!device) {
        std::fprintf(stderr, "Cannot open the digitizer: %s\n", device.error().text().c_str());
        return EXIT_FAILURE;
    }
    auto reader = device->stream().reader(StreamReader::ReadMode::Lossless); // 14 channels: per station X Y Z (m), QW QX QY QZ
    if (!reader || !device->start().ok()) {
        return EXIT_FAILURE;
    }
    //! [polhemus_stream_usage]

    //! [polhemus_coregistration_usage]
    PolhemusCoregistration coreg; // station 1 = pen, station 2 = head tracker
    // Model fiducials are the pen fiducials turned 90 deg about z and moved 5 cm in x; the registration must find that transform
    const Eigen::Affine3f truth = Eigen::Translation3f(0.05f, 0.0f, 0.0f) * Eigen::AngleAxisf(0.5f * static_cast<float>(EIGEN_PI), Eigen::Vector3f::UnitZ());
    const FiducialId fiducials[] = {FiducialId::NAS, FiducialId::LPA, FiducialId::RPA};
    std::vector<Eigen::Vector3f> penAt;
    std::vector<Eigen::Vector2d> penTrack; // x, y of the stylus, for the figure
    constexpr std::size_t kWidth = 14;
    while (penAt.size() < 3) {
        auto view = reader->lease(1, 2s);
        if (!view) {
            break;
        }
        const SampleBlock& block = **view;
        std::vector<float> frames(kWidth * block.sampleCount());
        if (!decode(block, StridedMatrixRef<float>::columnMajor(frames.data(), kWidth, block.sampleCount())).ok()) {
            break;
        }
        for (std::size_t i = 0; i < block.sampleCount(); ++i) {
            const float* f = &frames[i * kWidth];
            for (int station : {1, 2}) {
                const float* p = f + (station - 1) * 7;
                coreg.on_pose(station, {p[0], p[1], p[2]}, {p[3], p[4], p[5], p[6]}); // x, y, z and w, x, y, z
            }
            penTrack.emplace_back(1000.0 * static_cast<double>(f[0]), 1000.0 * static_cast<double>(f[1]));
            for (std::size_t e = 0; e < block.events().size(); ++e) {
                if (block.events()[e].sample == block.firstSample() + i && penAt.size() < 3) { // a stylus button press
                    const FiducialId id = fiducials[penAt.size()];
                    coreg.capture_current_pen_position_as_fiducial(id);
                    const auto pen = coreg.pen_position();
                    penAt.emplace_back(pen[0], pen[1], pen[2]);
                    const Eigen::Vector3f target = truth * penAt.back();
                    coreg.set_model_fiducial(id, {target.x(), target.y(), target.z()});
                }
            }
        }
    }
    device->close();
    const bool registered = penAt.size() == 3 && coreg.compute_registration();
    //! [polhemus_coregistration_usage]
    std::array<Eigen::Vector3f, 3> mapped;
    if (registered) {
        const auto worldToModel = coreg.world_to_model();
        const MatrixView<const float> transform(worldToModel.data(), 4, 4);
        for (std::size_t i = 0; i < penAt.size(); ++i) {
            const auto& pen = penAt[i];
            for (std::size_t axis = 0; axis < 3; ++axis) {
                mapped[i][axis] = transform[axis, 0] * pen.x() + transform[axis, 1] * pen.y() + transform[axis, 2] * pen.z() + transform[axis, 3];
            }
        }
    }
    ok &= expect(registered && coreg.acquired_points().has_all_fiducials() && coreg.acquired_points().count_of(DigitizedPointKind::Fiducial) == 3 &&
                     (mapped[1] - truth * penAt[1]).norm() < 1e-5f,
                 "PolhemusCoregistration maps the LPA captured at a stylus button press onto its model position");

    //! [polhemus_figure]
    // The stylus path and the fiducials captured at its button presses (device frame), and their model positions
    // next to where the computed registration maps them (model frame), seen from above in mm
    if (registered) {
        const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
        const viz::Font font{"", 0.0, 13.0};
        const std::vector<std::string> names = {"NAS", "LPA", "RPA"};
        const auto topView = [](const Eigen::Vector3f& p) {
            return Eigen::Vector2d(1000.0 * static_cast<double>(p.x()), 1000.0 * static_cast<double>(p.y()));
        };
        Markers captured{"captured at a button press", viz::Color{70, 130, 180}, {}, 5.0, names};
        Markers model{"model fiducials (truth)", viz::Color{160, 160, 160}, {}, 7.0, names};
        Markers mappedPoints{"registered pen fiducials", viz::Color{200, 60, 40}, {}, 4.0};
        for (std::size_t i = 0; i < penAt.size(); ++i) {
            captured.points.push_back(topView(penAt[i]));
            model.points.push_back(topView(truth * penAt[i]));
            mappedPoints.points.push_back(topView(mapped[i]));
        }
        viz::DisplayList figure;
        place(figure,
              scatter_panel("Stylus (station 1), device frame", "x (mm)", "y (mm)", {{"stylus path", viz::Color{150, 150, 150}, penTrack}}, {captured}, 560,
                            520, metrics, font),
              0.0, 0.0);
        place(figure, scatter_panel("Fiducials, model frame", "x (mm)", "y (mm)", {}, {model, mappedPoints}, 560, 520, metrics, font), 560.0, 0.0);
        // Where the figure puts the fiducials in the model frame: the true ones and the registered pen positions
        viz::FigurePlacement placement(FIFFV_COORD_HEAD);
        for (std::size_t f = 0; f < penAt.size(); ++f) {
            placement.add("model_fiducial").at(Position(Eigen::Vector3f(truth * penAt[f]), FIFFV_COORD_HEAD)).with_name(names[f]);
            placement.add("registered").at(Position(mapped[f], FIFFV_COORD_HEAD)).with_name(names[f]);
        }
        placement.save(viz::FigureWriter::save(figure, "fiducials",
                                               std::format("The simulated stylus path with the three fiducials captured at button presses (left), and the "
                                                           "model fiducials (grey) with the captured ones mapped by the registration (red) on top "
                                                           "(right); top view, {} poses.",
                                                           penTrack.size())));
    }
    //! [polhemus_figure]

    //! [polhemus_digitizer_usage]
    // PolhemusDigitizer wraps the device for an application: poses and stylus presses arrive through callbacks from
    // poll(), which the application calls every PolhemusDigitizer::poll_interval; an empty port simulates a Fastrak.
    PolhemusDigitizer digitizer;
    int poses = 0;
    std::vector<bool> connections;
    digitizer.set_listener({.point_received = [&poses](int, const std::array<float, 3>&, const std::array<float, 4>&) { ++poses; },
                            .pen_button_pressed = {},
                            .connected_changed = [&connections](bool is_connected) { connections.push_back(is_connected); },
                            .error_occurred = [](const std::string& message) { std::fprintf(stderr, "%s\n", message.c_str()); }});
    if (digitizer.open("")) {
        for (int i = 0; i < 200 && poses < 20; ++i) {
            std::this_thread::sleep_for(PolhemusDigitizer::poll_interval);
            digitizer.poll();
        }
        digitizer.close();
    }
    //! [polhemus_digitizer_usage]
    ok &= expect(poses >= 20 && connections == std::vector<bool>{true, false}, "PolhemusDigitizer reports the poses of a simulated Fastrak between open and close");

    //! [digitized_point_set_usage]
    DigitizedPointSet points;
    int changes = 0;
    points.set_on_changed([&changes] { ++changes; }); // a Qt application emits a signal here
    points.append({DigitizedPointKind::HeadShape, "HSP-1", 1, {0.0f, 0.08f, 0.05f}});
    points.append({DigitizedPointKind::Eeg, "Cz", 1, {0.0f, 0.0f, 0.09f}});
    points.undo_last(DigitizedPointKind::HeadShape);
    const DigitizedPoint& kept = points.points().front(); // kind, label, FIFF ident, position x, y, z (m)
    //! [digitized_point_set_usage]
    ok &= expect(points.points().size() == 1 && kept.label == "Cz" && kept.position[2] == 0.09f && points.count_of(DigitizedPointKind::Eeg) == 1 && !points.has_all_fiducials() && changes == 3,
                 "DigitizedPointSet keeps Cz after undoing the head-shape point");

    std::printf("%s\n", ok ? "All Polhemus checks passed." : "Polhemus checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
