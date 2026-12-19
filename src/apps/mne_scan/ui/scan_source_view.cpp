//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_source_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanSourceView: the live source estimate on the cortex.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_source_view.h"

#include <mne/fs/fs.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The well of images and volumes in the MNE Scan views, in both themes. */
constexpr Color kWell{8, 11, 15};
constexpr Color kWellInk{196, 210, 224};
constexpr double kInset = 10.0;
constexpr double kRadius = 8.0;
/** Wheel notches the brain is zoomed out of the fitted distance, so both hemispheres fit a narrow tile. */
constexpr float kZoom = -2.0f;

/** @return The value at a fraction of the sorted values. */
double percentile(std::vector<double>& sorted, double fraction)
{
    if (sorted.empty()) {
        return 0.0;
    }
    const auto index = static_cast<std::size_t>(std::clamp(fraction, 0.0, 1.0) * static_cast<double>(sorted.size() - 1));
    return sorted[index];
}

/** @return A packed colour of the source estimate (red in the low byte). */
std::uint32_t packed(Color c, std::uint8_t alpha)
{
    return std::uint32_t{c.r} | (std::uint32_t{c.g} << 8) | (std::uint32_t{c.b} << 16) | (std::uint32_t{alpha} << 24);
}

/** @return The colour of a magnitude between the limits: dark red to yellow and white, as the hot scale of MNE. */
Color hot(double t)
{
    return map_color(Colormap::Hot, 0.3 + 0.7 * std::clamp(t, 0.0, 1.0));
}

/** Fills a corner of @p rect outside its rounded corner of radius @p r. */
void mask_corner(Canvas& canvas, const Rect& rect, double r, bool right, bool bottom)
{
    const double cx = right ? rect.right() - r : rect.x + r;
    const double cy = bottom ? rect.bottom() - r : rect.y + r;
    const Point corner{right ? rect.right() : rect.x, bottom ? rect.bottom() : rect.y};
    std::vector<Point> points{corner};
    constexpr int kSteps = 8;
    points.reserve(kSteps + 2);
    const double start = right ? (bottom ? 0.0 : -std::numbers::pi / 2.0) : (bottom ? std::numbers::pi / 2.0 : std::numbers::pi);
    for (int i = 0; i <= kSteps; ++i) {
        const double angle = start + (std::numbers::pi / 2.0) * i / kSteps;
        points.push_back({cx + r * std::cos(angle), cy + r * std::sin(angle)});
    }
    canvas.draw_polygon(points);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ScanSourceView::ScanSourceView(const Theme& theme)
: ScanView(theme)
{
    m_view.surfaceType = "white";
    m_view.overlayMode = ModeSourceEstimate;
    m_view.preset = static_cast<int>(ViewPreset::Left);
    m_view.zoom = kZoom;
}

//=============================================================================================================

ScanSourceView::~ScanSourceView() = default;

//=============================================================================================================

void ScanSourceView::set_source_space(std::shared_ptr<const ScanSourceSpace> space, const std::filesystem::path& subjects_dir)
{
    m_surfaces.clear();
    m_space = std::move(space);
    m_inflated = false;
    m_values.resize(0);
    m_averages = 0;
    m_peak = 0.0;
    m_active = 0;
    m_course.resize(0);
    m_largest.resize(0);
    if (!m_space || volume()) {
        // A volume is drawn as its projections, without surfaces
        m_subject = m_space ? m_space->subject : std::string();
        changed();
        return;
    }
    // The inflated surfaces of the subject, if they belong to the source space; a source space without the name of its
    // subject takes the first subject whose surfaces have its vertices
    std::vector<std::string> candidates;
    std::error_code error;
    if (!m_space->subject.empty()) {
        candidates.push_back(m_space->subject);
    } else if (!subjects_dir.empty()) {
        for (const auto& entry : std::filesystem::directory_iterator(subjects_dir, error)) {
            if (std::filesystem::exists(entry.path() / "surf" / "lh.inflated", error)) {
                candidates.push_back(entry.path().filename().string());
            }
        }
        std::ranges::sort(candidates);
    }
    std::vector<FreeSurferSurface> inflated(m_space->hemispheres.size());
    bool found = false;
    m_subject = m_space->subject;
    for (const std::string& subject : candidates) {
        found = !subjects_dir.empty();
        for (std::size_t h = 0; found && h < m_space->hemispheres.size(); ++h) {
            const ScanSourceSpace::Hemisphere& hemisphere = m_space->hemispheres[h];
            found = std::filesystem::exists(subjects_dir / subject / "surf" / (hemisphere.hemi == 0 ? "lh.inflated" : "rh.inflated"), error) &&
                FreeSurferSurface::read(subject, hemisphere.hemi, "inflated", subjects_dir, inflated[h], true) && inflated[h].rr().rows() == hemisphere.np;
        }
        if (found) {
            m_subject = subject;
            break;
        }
    }
    m_inflated = found;
    m_view.surfaceType = found ? "inflated" : "white";

    Eigen::Vector3f low = Eigen::Vector3f::Constant(std::numeric_limits<float>::max());
    Eigen::Vector3f high = Eigen::Vector3f::Constant(std::numeric_limits<float>::lowest());
    for (std::size_t h = 0; h < m_space->hemispheres.size(); ++h) {
        const ScanSourceSpace::Hemisphere& hemisphere = m_space->hemispheres[h];
        Eigen::MatrixX3f positions = hemisphere.positions;
        Eigen::VectorXf curvature;
        if (found) {
            curvature.resize(hemisphere.vertices.size());
            for (Eigen::Index v = 0; v < hemisphere.vertices.size(); ++v) {
                positions.row(v) = inflated[h].rr().row(hemisphere.vertices(v));
                curvature(v) = inflated[h].curv().size() == hemisphere.np ? inflated[h].curv()(hemisphere.vertices(v)) : 0.f;
            }
            // Inflated hemispheres overlap: they are moved apart, a few millimetres between them, as MNE shows them
            const float shift = hemisphere.hemi == 0 ? -positions.col(0).maxCoeff() - 0.004f : -positions.col(0).minCoeff() + 0.004f;
            positions.col(0).array() += shift;
        }
        auto surface = std::make_shared<BrainSurface>();
        surface->createFromData(positions, hemisphere.triangles, Color{200, 200, 200});
        surface->setHemi(hemisphere.hemi);
        if (curvature.size() > 0) {
            // The curvature of single vertices of the full surface is noisy on the coarse mesh: smoothed over the
            // neighbours of the mesh, gyri and sulci become coherent patches
            std::vector<std::vector<int>> neighbours(static_cast<std::size_t>(curvature.size()));
            for (Eigen::Index t = 0; t < hemisphere.triangles.rows(); ++t) {
                for (int a = 0; a < 3; ++a) {
                    neighbours[static_cast<std::size_t>(hemisphere.triangles(t, a))].push_back(hemisphere.triangles(t, (a + 1) % 3));
                }
            }
            for (int iteration = 0; iteration < 3; ++iteration) {
                Eigen::VectorXf smoothed = curvature;
                for (Eigen::Index v = 0; v < curvature.size(); ++v) {
                    for (const int n : neighbours[static_cast<std::size_t>(v)]) {
                        smoothed(v) += curvature(n);
                    }
                    smoothed(v) /= static_cast<float>(neighbours[static_cast<std::size_t>(v)].size() + 1);
                }
                curvature = std::move(smoothed);
            }
            surface->setCurvature(curvature);
        }
        low = low.cwiseMin(positions.colwise().minCoeff().transpose());
        high = high.cwiseMax(positions.colwise().maxCoeff().transpose());
        m_surfaces[std::format("{}_{}", hemisphere.hemi == 0 ? "lh" : "rh", m_view.surfaceType)] = std::move(surface);
    }
    m_center = (low + high) * 0.5f;
    m_size = (high - low).maxCoeff();
    changed();
}

//=============================================================================================================

void ScanSourceView::set_estimate(const ScanResultData& estimate, std::string method, std::string condition)
{
    if (!m_space || estimate.matrix.rows() != m_space->sources() || estimate.matrix.cols() < 1) {
        return;
    }
    m_values = estimate.matrix.col(0).cwiseAbs();
    m_method = std::move(method);
    m_condition = std::move(condition);
    m_averages = static_cast<int>(estimate.scalars["nave"].to_integer(1));
    m_time = estimate.scalars["time"].to_double(0.0);
    m_tmin = estimate.scalars["tmin"].to_double(0.0);
    m_sfreq = estimate.scalars["sfreq"].to_double(0.0);
    const bool course = m_sfreq > 0.0 && estimate.course.size() > 1 && estimate.largest.size() == estimate.course.size();
    m_course = course ? estimate.course.cwiseAbs() : Eigen::VectorXd();
    m_largest = course ? estimate.largest : Eigen::VectorXd();
    m_peak = m_values.size() > 0 ? m_values.maxCoeff() : 0.0;
    // The limits of MNE's automatic scale: 96th, 97.5th and 99.95th percentile
    std::vector<double> sorted(m_values.data(), m_values.data() + m_values.size());
    std::ranges::sort(sorted);
    m_limits = {percentile(sorted, 0.96), percentile(sorted, 0.975), percentile(sorted, 0.9995)};
    if (m_limits[2] <= m_limits[0]) {
        m_limits[2] = m_limits[0] + 1e-12;
    }
    color_estimate();
    changed();
}

//=============================================================================================================

void ScanSourceView::color_estimate()
{
    m_active = 0;
    Eigen::Index offset = 0;
    for (const ScanSourceSpace::Hemisphere& hemisphere : m_space->hemispheres) {
        const auto key = std::format("{}_{}", hemisphere.hemi == 0 ? "lh" : "rh", m_view.surfaceType);
        const auto it = m_surfaces.find(key);
        const Eigen::Index count = hemisphere.nuse;
        if (it == m_surfaces.end() || offset + count > m_values.size()) {
            break;
        }
        // The vertices after the sources (left out of the forward solution) keep the cortex colour
        std::vector<std::uint32_t> colors(static_cast<std::size_t>(hemisphere.vertices.size()), 0u);
        for (Eigen::Index v = 0; v < count; ++v) {
            const double value = m_values(offset + v);
            if (value < m_limits[0]) {
                continue;
            }
            // Faded in from the lowest limit, opaque from the middle one
            const double fade = m_limits[1] > m_limits[0] ? std::clamp((value - m_limits[0]) / (m_limits[1] - m_limits[0]), 0.0, 1.0) : 1.0;
            colors[static_cast<std::size_t>(v)] = packed(hot((value - m_limits[0]) / (m_limits[2] - m_limits[0])), static_cast<std::uint8_t>(std::lround(255.0 * fade)));
            ++m_active;
        }
        it->second->applySourceEstimateColors(colors);
        offset += count;
    }
}

//=============================================================================================================

void ScanSourceView::set_side(Side side)
{
    m_side = side;
    static constexpr std::array<ViewPreset, 4> kPresets = {ViewPreset::Left, ViewPreset::Right, ViewPreset::Top, ViewPreset::Perspective};
    m_view.preset = static_cast<int>(kPresets.at(static_cast<std::size_t>(side)));
    m_view.rotation = Eigen::Quaternionf::Identity();
    m_view.zoom = kZoom;
    m_view.pan = Eigen::Vector2f::Zero();
    changed();
}

//=============================================================================================================

std::string ScanSourceView::kind() const
{
    return "sources";
}

//=============================================================================================================

JSONObject ScanSourceView::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("sources", static_cast<std::int64_t>(m_space ? m_space->sources() : 0));
    json.insert("subject", m_subject);
    json.insert("inflated", m_inflated);
    json.insert("averages", m_averages);
    json.insert("peak", m_peak);
    json.insert("active", m_active);
    json.insert("method", m_method);
    json.insert("condition", m_condition);
    json.insert("time", m_time);
    json.insert("volume", volume());
    json.insert("time_course", static_cast<std::int64_t>(m_course.size()));
    static constexpr std::array<const char*, 4> kSides = {"left", "right", "top", "free"};
    json.insert("side", kSides.at(static_cast<std::size_t>(m_side)));
    return json;
}

//=============================================================================================================

void ScanSourceView::set_text_metrics(const TextMetrics* metrics)
{
    ScanView::set_text_metrics(metrics);
    m_metrics = metrics != nullptr ? metrics : &m_approximate;
}

//=============================================================================================================

bool ScanSourceView::handle_pointer(const PointerEvent& event)
{
    if (m_surfaces.empty()) {
        return false;
    }
    switch (event.type) {
        case PointerEvent::Type::Press:
            m_dragging = event.button == MouseButton::Left;
            m_last = {event.x, event.y};
            return m_dragging;
        case PointerEvent::Type::Move:
            if (!m_dragging) {
                return false;
            }
            m_view.rotation = OrbitCamera::orbit(m_view.rotation, event.x - m_last.x, event.y - m_last.y);
            m_last = {event.x, event.y};
            changed();
            return true;
        case PointerEvent::Type::Release:
            m_dragging = false;
            return true;
        case PointerEvent::Type::DoubleClick:
            set_side(m_side);
            return true;
    }
    return false;
}

//=============================================================================================================

bool ScanSourceView::handle_wheel(const WheelEvent& event)
{
    if (m_surfaces.empty() || event.angle_delta_y == 0.0) {
        return false;
    }
    m_view.zoom = std::clamp(m_view.zoom + static_cast<float>(event.angle_delta_y / 120.0), -6.f, 12.f);
    changed();
    return true;
}

//=============================================================================================================

std::string ScanSourceView::tooltip(double /*x*/, double /*y*/) const
{
    return m_surfaces.empty() ? std::string() : "Drag to turn, scroll to zoom, double-click to return";
}

//=============================================================================================================

DisplayList ScanSourceView::overlay(double width, double height) const
{
    const Theme& t = theme();
    Canvas canvas(std::max(1.0, width), std::max(1.0, height));
    canvas.set_antialiasing(true);
    const ChromePainter painter(canvas, t, *m_metrics);

    // The surface around the well, with rounded corners
    const Rect well = Rect{0.0, 0.0, width, height}.adjusted(kInset, kInset, -kInset, -kInset);
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(t.surface));
    canvas.draw_rect(Rect{0.0, 0.0, width, kInset});
    canvas.draw_rect(Rect{0.0, well.bottom(), width, height - well.bottom()});
    canvas.draw_rect(Rect{0.0, kInset, kInset, well.height});
    canvas.draw_rect(Rect{well.right(), kInset, width - well.right(), well.height});
    for (const bool right : {false, true}) {
        for (const bool bottom : {false, true}) {
            mask_corner(canvas, well, kRadius, right, bottom);
        }
    }

    draw_annotations(canvas, painter, well);
    return canvas.take();
}

//=============================================================================================================

void ScanSourceView::draw_annotations(Canvas& canvas, const ChromePainter& painter, const Rect& well) const
{
    const Theme& t = theme();
    // Captions in the corners of the well, as in the other image views
    const Font font = t.mono_font(t.caption_font_size);
    const std::string method = m_method.empty() ? std::string("source estimate") : m_method;
    const std::array<std::string, 4> captions = {
        method + (m_inflated ? " \xC2\xB7 inflated" : (volume() ? " \xC2\xB7 volume" : "")),
        m_condition.empty() ? (m_averages > 0 ? std::string("live") : std::string()) : m_condition,
        m_averages > 1 ? std::format("{} averages", m_averages) : (m_space ? std::format("{} sources", m_space->sources()) : std::string()),
        m_subject,
    };
    // Each caption in its half of the well, so that two never run into each other
    const double half = std::max(40.0, well.width / 2.0 - 18.0);
    for (std::size_t i = 0; i < captions.size(); ++i) {
        const bool right = i % 2 == 1;
        const bool bottom = i >= 2;
        const Rect box{right ? well.right() - 12.0 - half : well.x + 12.0, bottom ? well.bottom() - 26.0 : well.y + 10.0, half, 16.0};
        painter.text(box, captions.at(i), font, kWellInk, (right ? Align::Right : Align::Left) | Align::VCenter);
    }
    // The time of an average after the stimulus, as MNE-Python's stc.times; of a live estimate since the start
    if (m_values.size() > 0) {
        const std::string when = m_course.size() > 0 ? std::format("{:.1f} ms", m_time * 1000.0) : std::format("{:.2f} s", m_time);
        painter.text(Rect{well.right() - 12.0 - half, well.y + 28.0, half, 16.0}, when, font, kWellInk, Align::Right | Align::VCenter);
    }

    if (m_values.size() == 0) {
        painter.text(Rect{well.x, well.bottom() - 60.0, well.width, 20.0}, "Waiting for the first estimate", t.font(t.font_size), kWellInk, Align::Center);
        return;
    }
    // The time course of an average across the bottom, the colour bar from the lowest to the highest limit above it
    const bool course = m_course.size() > 1;
    const double barWidth = std::min(180.0, well.width * 0.4);
    const Rect bar{well.center().x - barWidth / 2.0, well.bottom() - (course ? 108.0 : 46.0), barWidth, 6.0};
    constexpr int kSteps = 48;
    for (int i = 0; i < kSteps; ++i) {
        canvas.set_brush(Brush::solid(hot((i + 0.5) / kSteps)));
        canvas.draw_rect(Rect{bar.x + bar.width * i / kSteps, bar.y, bar.width / kSteps + 0.5, bar.height});
    }
    const Font small = t.mono_font(t.caption_font_size - 1.0);
    painter.text(Rect{bar.x - 84.0, bar.y - 5.0, 78.0, 16.0}, std::format("{:.3g}", m_limits[0]), small, kWellInk, Align::Right | Align::VCenter);
    painter.text(Rect{bar.right() + 6.0, bar.y - 5.0, 78.0, 16.0}, std::format("{:.3g}", m_limits[2]), small, kWellInk, Align::Left | Align::VCenter);
    painter.text(Rect{bar.x, bar.y - 18.0, bar.width, 14.0}, method + " |value|", small, kWellInk, Align::Center);
    if (course) {
        draw_time_course(canvas, painter, Rect{well.x + 16.0, well.bottom() - 80.0, well.width - 32.0, 34.0});
    }
}

//=============================================================================================================

void ScanSourceView::draw_time_course(Canvas& canvas, const ChromePainter& painter, const Rect& plot) const
{
    // The epoch from tmin, the largest magnitude of every time and the source largest at the shown time
    const Theme& t = theme();
    const auto samples = m_course.size();
    const double tmax = m_tmin + static_cast<double>(samples - 1) / m_sfreq;
    const double top = std::max(m_largest.maxCoeff(), 1e-12);
    const auto x_of = [&](double time) {
        return plot.x + (time - m_tmin) / std::max(tmax - m_tmin, 1e-9) * plot.width;
    };
    const auto y_of = [&](double value) {
        return plot.bottom() - value / top * plot.height;
    };
    canvas.set_pen(Pen{with_alpha(kWellInk, 70), 1.0});
    canvas.draw_line({plot.x, plot.bottom()}, {plot.right(), plot.bottom()});
    if (m_tmin < 0.0 && tmax > 0.0) {
        canvas.draw_line({x_of(0.0), plot.y}, {x_of(0.0), plot.bottom()});
    }
    std::vector<Point> line;
    line.reserve(static_cast<std::size_t>(samples));
    for (const Eigen::VectorXd* values : {&m_largest, &m_course}) {
        line.clear();
        for (Eigen::Index k = 0; k < samples; ++k) {
            line.push_back({x_of(m_tmin + static_cast<double>(k) / m_sfreq), y_of((*values)(k))});
        }
        canvas.set_pen(values == &m_largest ? Pen{with_alpha(kWellInk, 150), 1.0} : Pen{hot(0.75), 1.5});
        canvas.draw_polyline(line);
    }
    Pen cursor{hot(0.95), 1.0};
    cursor.style = LineStyle::Dash;
    canvas.set_pen(cursor);
    canvas.draw_line({x_of(m_time), plot.y - 2.0}, {x_of(m_time), plot.bottom()});
    const Font small = t.mono_font(t.caption_font_size - 1.0);
    painter.text(Rect{plot.x, plot.bottom() + 2.0, 60.0, 12.0}, std::format("{:.0f} ms", m_tmin * 1000.0), small, kWellInk, Align::Left | Align::VCenter);
    painter.text(Rect{plot.right() - 60.0, plot.bottom() + 2.0, 60.0, 12.0}, std::format("{:.0f} ms", tmax * 1000.0), small, kWellInk, Align::Right | Align::VCenter);
    if (m_tmin < 0.0 && tmax > 0.0) {
        painter.text(Rect{x_of(0.0) - 30.0, plot.bottom() + 2.0, 60.0, 12.0}, "0", small, kWellInk, Align::Center);
    }
    painter.text(Rect{plot.x, plot.y - 14.0, plot.width / 2.0, 12.0}, "largest", small, with_alpha(kWellInk, 190), Align::Left | Align::VCenter);
    painter.text(Rect{plot.x + plot.width / 2.0, plot.y - 14.0, plot.width / 2.0, 12.0}, "peak source", small, hot(0.75), Align::Right | Align::VCenter);
}

//=============================================================================================================

GPUFrame ScanSourceView::frame(const GPUFrameTarget& target)
{
    if (m_surfaces.empty()) {
        return ScanView::frame(target);
    }
    const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
    const double w = width() > 0.0 ? width() : target.pixel_width / ratio;
    const double h = height() > 0.0 ? height() : target.pixel_height / ratio;
    const Rect well = Rect{0.0, 0.0, w, h}.adjusted(kInset, kInset, -kInset, -kInset);
    const GPURect viewport{static_cast<int>(std::lround(well.x * ratio)), static_cast<int>(std::lround(well.y * ratio)),
                           std::max(1, static_cast<int>(std::lround(well.width * ratio))), std::max(1, static_cast<int>(std::lround(well.height * ratio)))};

    OrbitCamera camera;
    camera.set_scene_center(m_center);
    camera.set_scene_size(m_size);
    BrainScene scene;
    scene.surfaces = &m_surfaces;
    const std::array<BrainScenePane, 1> panes = {
        BrainScenePane{viewport, camera.pane_view(m_view, static_cast<float>(viewport.width) / static_cast<float>(viewport.height)), &m_view}};
    m_composer.begin(target, kWell);
    m_composer.draw(scene, panes);
    m_composer.draw_overlay(overlay(w, h), ratio);
    return m_composer.finish();
}

//=============================================================================================================

const GPUResources& ScanSourceView::resources() const
{
    return m_surfaces.empty() ? ScanView::resources() : m_composer.resources();
}

//=============================================================================================================

void ScanSourceView::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    if (!volume()) {
        scan_draw_empty(painter, area, Icon::Brain, "No source space yet", "The cortex appears when the setup's source estimate is ready.");
        return;
    }
    // The well, with rounded corners, as the cortex has it
    const Rect well = area.adjusted(kInset, kInset, -kInset, -kInset);
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(kWell));
    canvas.draw_rect(well);
    canvas.set_brush(Brush::solid(theme().surface));
    for (const bool right : {false, true}) {
        for (const bool bottom : {false, true}) {
            mask_corner(canvas, well, kRadius, right, bottom);
        }
    }
    const bool course = m_course.size() > 1;
    draw_projections(canvas, painter, Rect{well.x + 12.0, well.y + 50.0, well.width - 24.0, well.height - (course ? 200.0 : 140.0)});
    draw_annotations(canvas, painter, well);
}

//=============================================================================================================

void ScanSourceView::draw_projections(Canvas& canvas, const ChromePainter& painter, const Rect& area) const
{
    // The maximum intensity projections of the grid (MNE-Python's glass brain), in MRI coordinates: sagittal (y
    // posterior to anterior, z up), coronal (x left to right, z up), axial (x left to right, y up)
    const ScanSourceSpace::Hemisphere& grid = m_space->hemispheres.front();
    const Eigen::Index n = grid.nuse;
    if (n == 0 || grid.positions.rows() < n || area.width <= 0.0 || area.height <= 0.0) {
        return;
    }
    const Eigen::MatrixX3d positions = grid.positions.topRows(n).cast<double>();
    double spacing = std::numeric_limits<double>::max();
    for (Eigen::Index v = 1; v < n; ++v) {
        const double step = std::abs(positions(v, 0) - positions(v - 1, 0));
        if (step > 1e-4) {
            spacing = std::min(spacing, step);
        }
    }
    spacing = spacing < 1.0 ? spacing : 0.005;
    const Eigen::Vector3d low = positions.colwise().minCoeff().transpose().array() - spacing / 2.0;
    const Eigen::Vector3d high = positions.colwise().maxCoeff().transpose().array() + spacing / 2.0;
    const Eigen::Vector3d extent = high - low;
    struct Projection
    {
        int horizontal;
        int vertical;
        const char* name;
        const char* from;
        const char* to;
    };
    constexpr std::array<Projection, 3> kProjections{{{1, 2, "sagittal", "P", "A"}, {0, 2, "coronal", "L", "R"}, {0, 1, "axial", "L", "R"}}};
    // One scale for the three, so a millimetre is as long in each
    const double gap = 16.0;
    const double width = extent.y() + extent.x() + extent.x();
    const double scale = std::min((area.width - 2.0 * gap) / width, (area.height - 16.0) / std::max(extent.z(), extent.y()));
    const bool values = m_values.size() == n;
    const Font small = theme().mono_font(theme().caption_font_size - 1.0);
    double x0 = area.x + (area.width - 2.0 * gap - width * scale) / 2.0;
    // On one baseline; opaque cells, so that neighbours do not add up where they touch
    const double bottom = area.y + (area.height - 16.0 + std::max(extent.z(), extent.y()) * scale) / 2.0;
    const Color support{static_cast<std::uint8_t>((kWell.r * 7 + kWellInk.r) / 8), static_cast<std::uint8_t>((kWell.g * 7 + kWellInk.g) / 8),
                        static_cast<std::uint8_t>((kWell.b * 7 + kWellInk.b) / 8)};
    Eigen::Index peak = 0;
    if (values) {
        m_values.maxCoeff(&peak);
    }
    for (const Projection& projection : kProjections) {
        const double w = extent(projection.horizontal) * scale;
        const double h = extent(projection.vertical) * scale;
        const Rect panel{x0, bottom - h, w, h};
        const auto cols = static_cast<Eigen::Index>(std::lround(extent(projection.horizontal) / spacing));
        const auto rows = static_cast<Eigen::Index>(std::lround(extent(projection.vertical) / spacing));
        Eigen::MatrixXd largest = Eigen::MatrixXd::Constant(std::max<Eigen::Index>(rows, 1), std::max<Eigen::Index>(cols, 1), -1.0);
        for (Eigen::Index v = 0; v < n; ++v) {
            const auto c = std::clamp<Eigen::Index>(static_cast<Eigen::Index>((positions(v, projection.horizontal) - low(projection.horizontal)) / spacing), 0, largest.cols() - 1);
            const auto r = std::clamp<Eigen::Index>(static_cast<Eigen::Index>((positions(v, projection.vertical) - low(projection.vertical)) / spacing), 0, largest.rows() - 1);
            largest(r, c) = std::max(largest(r, c), values ? m_values(v) : 0.0);
        }
        const double cell = spacing * scale;
        canvas.set_pen(Pen::none());
        for (Eigen::Index r = 0; r < largest.rows(); ++r) {
            for (Eigen::Index c = 0; c < largest.cols(); ++c) {
                const double value = largest(r, c);
                if (value < 0.0) {
                    continue;
                }
                const Color color = values && value >= m_limits[0] ? hot((value - m_limits[0]) / (m_limits[2] - m_limits[0])) : support;
                canvas.set_brush(Brush::solid(color));
                canvas.draw_rect(Rect{panel.x + static_cast<double>(c) * cell, panel.bottom() - static_cast<double>(r + 1) * cell, cell + 1.0, cell + 1.0});
            }
        }
        if (values) {
            // The peak, as a cross over the panel
            const double px = panel.x + (positions(peak, projection.horizontal) - low(projection.horizontal)) * scale;
            const double py = panel.bottom() - (positions(peak, projection.vertical) - low(projection.vertical)) * scale;
            Pen cross{with_alpha(kWellInk, 120), 1.0};
            cross.style = LineStyle::Dash;
            canvas.set_pen(cross);
            canvas.draw_line({px, panel.y}, {px, panel.bottom()});
            canvas.draw_line({panel.x, py}, {panel.right(), py});
        }
        painter.text(Rect{panel.x, panel.bottom() + 2.0, panel.width, 12.0}, projection.name, small, kWellInk, Align::Center);
        painter.text(Rect{panel.x, panel.bottom() + 2.0, panel.width, 12.0}, projection.from, small, kWellInk, Align::Left | Align::VCenter);
        painter.text(Rect{panel.x, panel.bottom() + 2.0, panel.width, 12.0}, projection.to, small, kWellInk, Align::Right | Align::VCenter);
        x0 += w + gap;
    }
    if (values) {
        const Eigen::Vector3d at = positions.row(peak).transpose() * 1000.0;
        painter.text(Rect{area.x, area.bottom() + 4.0, area.width, 14.0}, std::format("peak ({:.0f}, {:.0f}, {:.0f}) mm \xC2\xB7 MRI", at.x(), at.y(), at.z()), small, kWellInk,
                     Align::Center);
    }
}
