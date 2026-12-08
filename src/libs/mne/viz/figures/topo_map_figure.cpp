//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     topo_map_figure.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    TopoMapFigure definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "topo_map_figure.h"
#include "canvas.h"
#include "colormap.h"
#include "text_metrics.h"
#include "ticks.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Ears of _make_head_outlines, in head diameters from the centre
constexpr std::array<double, 10> kEarX = {0.497, 0.510, 0.518, 0.5299, 0.5419, 0.54, 0.547, 0.532, 0.510, 0.489};
constexpr std::array<double, 10> kEarY = {0.0555, 0.0775, 0.0783, 0.0746, 0.0555, -0.0055, -0.0932, -0.1313, -0.1384, -0.1199};

constexpr int kColorbarSteps = 256;
constexpr double kColorbarWidth = 14.0;

bool in_polygon(const std::vector<Point>& polygon, Point p)
{
    bool inside = false;
    for (std::size_t i = 0, j = polygon.size() - 1; i < polygon.size(); j = i++) {
        const Point a = polygon[i];
        const Point b = polygon[j];
        if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) {
            inside = !inside;
        }
    }
    return inside;
}

// Index of grid point (r, c) in a grid of n columns, row by row
std::size_t cell(int r, int c, int n)
{
    return static_cast<std::size_t>(r) * static_cast<std::size_t>(n) + static_cast<std::size_t>(c);
}

// The polygon with each vertex moved by distance away from the centroid of the vertices
std::vector<Point> pushed_out(const std::vector<Point>& polygon, double distance)
{
    Point center{0.0, 0.0};
    for (const Point& p : polygon) {
        center = center + p;
    }
    center = center * (1.0 / static_cast<double>(std::max<std::size_t>(polygon.size(), 1)));
    std::vector<Point> out;
    out.reserve(polygon.size());
    for (const Point& p : polygon) {
        const double r = std::hypot(p.x - center.x, p.y - center.y);
        out.push_back(r > 0.0 ? p + (p - center) * (distance / r) : p);
    }
    return out;
}

Color opaque(Color c)
{
    c.a = 255;
    return c;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TopoMapFigure::TopoMapFigure()
{
    update();
}

//=============================================================================================================

void TopoMapFigure::set_sensors(std::vector<SensorLayout::Sensor> sensors)
{
    m_sensors = std::move(sensors);
    m_values.clear();
    rebuild();
}

//=============================================================================================================

void TopoMapFigure::set_head(Point origin, double radius)
{
    m_origin = origin;
    m_radius = radius;
    m_headSet = radius > 0.0;
    rebuild();
}

//=============================================================================================================

void TopoMapFigure::fit_head()
{
    m_headSet = false;
    rebuild();
}

//=============================================================================================================

void TopoMapFigure::set_options(TopoInterpolatorOptions options)
{
    m_options = options;
    rebuild();
}

//=============================================================================================================

void TopoMapFigure::set_values(std::vector<double> values)
{
    m_values = std::move(values);
    update();
}

//=============================================================================================================

void TopoMapFigure::set_norm(bool norm)
{
    m_norm = norm;
    update();
}

//=============================================================================================================

void TopoMapFigure::set_color_range(double min, double max)
{
    m_min = min;
    m_max = max;
    m_rangeSet = true;
    update();
}

//=============================================================================================================

void TopoMapFigure::reset_color_range()
{
    m_rangeSet = false;
    update();
}

//=============================================================================================================

void TopoMapFigure::set_colormap(std::string name)
{
    m_colormap = std::move(name);
    update();
}

//=============================================================================================================

void TopoMapFigure::set_contours(int count)
{
    m_contours = std::max(count, 0);
    changed();
}

//=============================================================================================================

std::vector<double> TopoMapFigure::contour_levels() const
{
    std::vector<double> levels;
    if (m_contours <= 0 || !(m_max > m_min)) {
        return levels;
    }
    for (const double v : nice_ticks(m_min, m_max, m_contours + 1)) {
        if (v > m_min && v < m_max) {
            levels.push_back(v);
        }
    }
    return levels;
}

//=============================================================================================================

void TopoMapFigure::set_resolution(int cells)
{
    m_resolution = std::max(cells, 2);
    rebuild();
}

//=============================================================================================================

void TopoMapFigure::set_title(std::string title)
{
    m_title = std::move(title);
    changed();
}

//=============================================================================================================

void TopoMapFigure::set_colorbar_label(std::string label)
{
    m_colorbarLabel = std::move(label);
    changed();
}

//=============================================================================================================

void TopoMapFigure::set_show_names(bool show)
{
    m_showNames = show;
    changed();
}

//=============================================================================================================

void TopoMapFigure::set_background(Color color)
{
    m_background = color;
    changed();
}

//=============================================================================================================

void TopoMapFigure::rebuild()
{
    m_used.clear();
    std::vector<Point> positions;
    for (std::size_t i = 0; i < m_sensors.size(); ++i) {
        if (m_sensors[i].visible && !m_sensors[i].bad) {
            m_used.push_back(i);
            positions.push_back(m_sensors[i].position);
        }
    }
    if (!m_headSet && !positions.empty()) {
        // The smallest circle around the centre of the bounding box that holds every sensor
        Point lo = positions.front();
        Point hi = positions.front();
        for (const Point& p : positions) {
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
        }
        m_origin = (lo + hi) * 0.5;
        m_radius = 0.0;
        for (const Point& p : positions) {
            m_radius = std::max(m_radius, std::hypot(p.x - m_origin.x, p.y - m_origin.y));
        }
        if (m_radius <= 0.0) {
            m_radius = 1.0;
        }
    }
    // As _make_head_outlines: the map reaches 1% beyond the farthest sensor when that lies outside the head
    double farthest = 0.0;
    for (const Point& p : positions) {
        farthest = std::max(farthest, std::hypot(p.x - m_origin.x, p.y - m_origin.y));
    }
    m_clipRadius = m_radius * std::max(1.0, farthest * 1.01 / m_radius);

    m_interpolator.emplace(std::move(positions), m_origin, m_clipRadius, m_options);
    m_locations.clear();
    if (m_interpolator->valid()) {
        const int n = m_resolution;
        const double step = 2.0 * m_clipRadius / (n - 1);
        m_locations.reserve(static_cast<std::size_t>(n) * static_cast<std::size_t>(n));
        for (int r = 0; r < n; ++r) {
            for (int c = 0; c < n; ++c) {
                m_locations.push_back(m_interpolator->locate({m_origin.x - m_clipRadius + c * step, m_origin.y + m_clipRadius - r * step}));
            }
        }
    }
    update();
    changed(Change::Bounds);
}

//=============================================================================================================

bool TopoMapFigure::inside_clip(Point point) const
{
    if (m_options.extrapolation == TopoExtrapolation::Local && m_interpolator && !m_interpolator->mask().empty()) {
        return in_polygon(m_interpolator->mask(), point);
    }
    return std::hypot(point.x - m_origin.x, point.y - m_origin.y) <= m_clipRadius;
}

//=============================================================================================================

void TopoMapFigure::update()
{
    std::vector<double> used;
    if (m_values.size() == m_sensors.size()) {
        used.reserve(m_used.size());
        for (const std::size_t i : m_used) {
            used.push_back(m_values[i]);
        }
    }
    if (!m_rangeSet) {
        double peak = 0.0;
        for (const double v : used) {
            peak = std::max(peak, std::abs(v));
        }
        m_max = peak > 0.0 ? peak : 1.0;
        m_min = m_norm ? 0.0 : -m_max;
    }

    m_field.clear();
    m_image.reset();
    if (m_interpolator && m_interpolator->valid() && !used.empty() && !m_locations.empty()) {
        m_interpolator->set_values(used);
        const int n = m_resolution;
        const double step = 2.0 * m_clipRadius / (n - 1);
        const bool local = m_options.extrapolation == TopoExtrapolation::Local && !m_interpolator->mask().empty();
        // A rim of one and a half cells beyond the mask keeps its edge smooth; paint() covers it
        const std::vector<Point> rim = local ? pushed_out(m_interpolator->mask(), 1.5 * step) : std::vector<Point>{};
        auto image = std::make_shared<Image>(Image::transparent(n, n));
        m_field.reserve(m_locations.size());
        for (int r = 0; r < n; ++r) {
            for (int c = 0; c < n; ++c) {
                const Point p{m_origin.x - m_clipRadius + c * step, m_origin.y + m_clipRadius - r * step};
                // A rim of one and a half cells beyond the clip circle keeps its edge smooth; paint() covers it
                const bool shown = local ? in_polygon(rim, p)
                                         : std::hypot(p.x - m_origin.x, p.y - m_origin.y) <= m_clipRadius + 1.5 * step;
                const double v = shown ? m_interpolator->value(m_locations[cell(r, c, n)]) : kNaN;
                m_field.push_back(v);
                if (!std::isnan(v)) {
                    const double t = m_max > m_min ? std::clamp((v - m_min) / (m_max - m_min), 0.0, 1.0) : 0.5;
                    image->set_pixel(c, r, opaque(map_color(m_colormap, t)));
                }
            }
        }
        m_image = std::move(image);
    }
    auto colorbar = std::make_shared<Image>(Image::transparent(1, kColorbarSteps));
    for (int j = 0; j < kColorbarSteps; ++j) {
        colorbar->set_pixel(0, j, opaque(map_color(m_colormap, static_cast<double>(kColorbarSteps - 1 - j) / (kColorbarSteps - 1))));
    }
    m_colorbar = std::move(colorbar);
    changed();
}

//=============================================================================================================

DisplayList TopoMapFigure::picture(double width, double height, const TextMetrics& metrics, const Font& font) const
{
    Canvas canvas(width, height, m_background);
    paint(canvas, width, height, metrics, font);
    return canvas.take();
}

//=============================================================================================================

Rect TopoMapFigure::bounds() const
{
    return {0.0, 0.0, m_width, m_height};
}

//=============================================================================================================

void TopoMapFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const
{
    canvas.fill_rect(bounds(), Brush::solid(m_background));
    paint(canvas, m_width, m_height, metrics, font);
}

//=============================================================================================================

bool TopoMapFigure::zoomable() const
{
    return false;
}

//=============================================================================================================

void TopoMapFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

void TopoMapFigure::paint(Canvas& canvas, double width, double height, const TextMetrics& metrics, const Font& font) const
{
    const Color text{51, 51, 51};
    const double line = metrics.height(font);
    const std::vector<double> cTicks = m_max > m_min ? nice_ticks(m_min, m_max, 6) : std::vector<double>{};
    double cTickWidth = 0.0;
    for (const double v : cTicks) {
        cTickWidth = std::max(cTickWidth, metrics.advance(font, tick_label(v)));
    }
    const double mTop = m_title.empty() ? 8.0 : 2 * line + 8;
    const double mRight = 16 + kColorbarWidth + 8 + cTickWidth + (m_colorbarLabel.empty() ? 0.0 : line + 6) + 8;
    const double availW = width - mRight - 8;
    const double availH = height - mTop - 8;
    const double side = std::floor(std::min(availW, availH));
    if (side <= 20) {
        return;
    }
    const Rect area{8 + std::floor((availW - side) / 2), mTop + std::floor((availH - side) / 2), side, side};
    const Point center = area.center();
    // Room for the nose (1.15 radii) and the ears (1.09 radii)
    const double half = std::max(m_clipRadius, 1.17 * m_radius);
    const double scale = side / (2.0 * half);
    const auto map = [&](Point p) {
        return Point{center.x + (p.x - m_origin.x) * scale, center.y - (p.y - m_origin.y) * scale};
    };

    canvas.save();
    canvas.set_font(font);
    canvas.set_antialiasing(true);
    const double step = 2.0 * m_clipRadius / (m_resolution - 1);
    const bool local = m_options.extrapolation == TopoExtrapolation::Local && m_interpolator && !m_interpolator->mask().empty();
    if (m_image) {
        // Pixels centred on the grid points
        const Point topLeft = map({m_origin.x - m_clipRadius - step / 2, m_origin.y + m_clipRadius + step / 2});
        const double size = (2.0 * m_clipRadius + step) * scale;
        canvas.draw_image(Rect{topLeft.x, topLeft.y, size, size}, m_image, true);

        // Contour lines by marching squares, inside the clip area only
        const int n = m_resolution;
        const auto gridPoint = [&](double r, double c) {
            return Point{m_origin.x - m_clipRadius + c * step, m_origin.y + m_clipRadius - r * step};
        };
        canvas.set_pen(Pen{Color{0, 0, 0, 200}, 0.6});
        canvas.set_brush(Brush{});
        for (const double level : contour_levels()) {
            for (int r = 0; r + 1 < n; ++r) {
                for (int c = 0; c + 1 < n; ++c) {
                    const std::array<double, 4> v = {m_field[cell(r, c, n)],
                                                     m_field[cell(r, c + 1, n)],
                                                     m_field[cell(r + 1, c + 1, n)],
                                                     m_field[cell(r + 1, c, n)]};
                    if (std::any_of(v.begin(), v.end(), [](double x) { return std::isnan(x); })) {
                        continue;
                    }
                    // Corners top-left, top-right, bottom-right, bottom-left; edge k runs from corner k to k + 1
                    const std::array<std::array<double, 2>, 4> corner = {{{0, 0}, {0, 1}, {1, 1}, {1, 0}}};
                    std::array<std::optional<Point>, 4> cut;
                    int cuts = 0;
                    for (std::size_t k = 0; k < 4; ++k) {
                        const std::size_t l = (k + 1) % 4;
                        if ((v[k] >= level) != (v[l] >= level)) {
                            const double t = (level - v[k]) / (v[l] - v[k]);
                            cut[k] = gridPoint(r + corner[k][0] + t * (corner[l][0] - corner[k][0]), c + corner[k][1] + t * (corner[l][1] - corner[k][1]));
                            ++cuts;
                        }
                    }
                    std::array<std::pair<std::size_t, std::size_t>, 2> segments{};
                    std::size_t count = 0;
                    if (cuts == 2) {
                        std::array<std::size_t, 2> edges{};
                        std::size_t e = 0;
                        for (std::size_t k = 0; k < 4; ++k) {
                            if (cut[k]) {
                                edges[e++] = k;
                            }
                        }
                        segments[count++] = {edges[0], edges[1]};
                    } else if (cuts == 4) {
                        // A saddle: the centre decides which corners are joined
                        const bool centerHigh = (v[0] + v[1] + v[2] + v[3]) / 4 >= level;
                        if (centerHigh == (v[0] >= level)) {
                            segments[count++] = {0, 1};
                            segments[count++] = {2, 3};
                        } else {
                            segments[count++] = {3, 0};
                            segments[count++] = {1, 2};
                        }
                    }
                    for (std::size_t s = 0; s < count; ++s) {
                        const Point a = *cut[segments[s].first];
                        const Point b = *cut[segments[s].second];
                        if (inside_clip(a) && inside_clip(b)) {
                            canvas.draw_line(map(a), map(b));
                        }
                    }
                }
            }
        }
        // Cover the rim beyond the clip circle or the mask
        const double rim = 2.5 * step * scale + 2;
        canvas.set_pen(Pen{m_background, rim, LineStyle::Solid, LineCap::Round, LineJoin::Round});
        if (local) {
            std::vector<Point> edge;
            edge.reserve(m_interpolator->mask().size());
            for (const Point& p : pushed_out(m_interpolator->mask(), rim / 2 / scale)) {
                edge.push_back(map(p));
            }
            canvas.draw_polygon(edge);
        } else {
            canvas.draw_ellipse(map(m_origin), m_clipRadius * scale + rim / 2, m_clipRadius * scale + rim / 2);
        }
    }

    // Head, nose and ears as _make_head_outlines draws them
    canvas.set_pen(Pen{text, 1.2});
    canvas.set_brush(Brush{});
    canvas.draw_ellipse(map(m_origin), m_radius * scale, m_radius * scale);
    const double noseAngle = std::acos(12.0 * std::numbers::pi / 180.0);
    const double dx = std::cos(noseAngle);
    const double dy = std::sin(noseAngle);
    const std::array<Point, 3> nose = {map({m_origin.x - dx * m_radius, m_origin.y + dy * m_radius}),
                                       map({m_origin.x, m_origin.y + 1.15 * m_radius}),
                                       map({m_origin.x + dx * m_radius, m_origin.y + dy * m_radius})};
    canvas.draw_polyline(nose);
    for (const double sideSign : {-1.0, 1.0}) {
        std::array<Point, kEarX.size()> ear{};
        for (std::size_t i = 0; i < kEarX.size(); ++i) {
            ear[i] = map({m_origin.x + sideSign * kEarX[i] * 2 * m_radius, m_origin.y + kEarY[i] * 2 * m_radius});
        }
        canvas.draw_polyline(ear);
    }

    // Sensors
    canvas.set_pen(Pen::none(text));
    for (const SensorLayout::Sensor& sensor : m_sensors) {
        if (!sensor.visible) {
            continue;
        }
        const Point p = map(sensor.position);
        canvas.set_brush(Brush::solid(sensor.bad ? Color{220, 30, 30} : Color{0, 0, 0}));
        canvas.draw_ellipse(p, 1.8, 1.8);
        if (m_showNames) {
            canvas.draw_text(Rect{p.x - 40, p.y - line - 2, 80, line}, Align::HCenter | Align::Bottom, sensor.name);
        }
    }

    // Colour bar
    const Rect bar{area.right() + 16, area.y + std::floor(side * 0.1), kColorbarWidth, std::floor(side * 0.8)};
    const double barRight = bar.x + bar.width - 1;
    const double barBottom = bar.y + bar.height - 1;
    canvas.set_antialiasing(false);
    canvas.draw_image(bar, m_colorbar);
    canvas.set_pen(Pen{{136, 136, 136}, 1});
    canvas.set_brush(Brush{});
    canvas.draw_rect(bar.adjusted(0, 0, -1, -1));
    canvas.set_pen(text);
    for (const double v : cTicks) {
        const double py = barBottom - (v - m_min) / (m_max - m_min) * bar.height;
        canvas.draw_line({barRight, py}, {barRight + 4, py});
        canvas.draw_text(Rect{barRight + 7, py - line, cTickWidth + 4, 2 * line}, Align::Left | Align::VCenter, tick_label(v));
    }
    if (!m_colorbarLabel.empty()) {
        canvas.save();
        canvas.translate(barRight + 13 + cTickWidth, std::floor((bar.y + barBottom) / 2));
        canvas.rotate(-90);
        canvas.draw_text(Rect{-bar.height / 2.0, 0, bar.height, line}, Align::Center, m_colorbarLabel);
        canvas.restore();
    }
    if (!m_title.empty()) {
        Font titleFont = scaled_font(font, 1.25, metrics);
        titleFont.bold = true;
        canvas.set_font(titleFont);
        canvas.draw_text(Rect{0, 4, width, mTop - 4}, Align::Center, m_title);
    }
    canvas.restore();
}

//=============================================================================================================

Point mne::viz::topomap_position(const Eigen::Vector3d& position, Point center)
{
    const double polar = std::acos(std::clamp(position.z() / position.norm(), -1.0, 1.0));
    const double azimuth = std::atan2(position.y(), position.x());
    const double distance = polar * position.norm() / (std::numbers::pi / 2.0);
    return {center.x + distance * std::cos(azimuth), center.y + distance * std::sin(azimuth)};
}
