//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     topo_interpolator.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    TopoInterpolator definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "topo_interpolator.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>
#include <set>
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

// The vertex at infinity of the triangles outside the convex hull
constexpr int kGhost = -1;

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

// Twice the signed area of (a, b, c): positive when c lies left of a -> b
double orient(Point a, Point b, Point c)
{
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

// Whether d lies strictly inside the circumcircle of the counter-clockwise triangle (a, b, c)
bool in_circle(Point a, Point b, Point c, Point d)
{
    const double adx = a.x - d.x;
    const double ady = a.y - d.y;
    const double bdx = b.x - d.x;
    const double bdy = b.y - d.y;
    const double cdx = c.x - d.x;
    const double cdy = c.y - d.y;
    const double det = (adx * adx + ady * ady) * (bdx * cdy - cdx * bdy) - (bdx * bdx + bdy * bdy) * (adx * cdy - cdx * ady) +
        (cdx * cdx + cdy * cdy) * (adx * bdy - bdx * ady);
    return det > 0.0;
}

// Whether p lies strictly between a and b on their line
bool between(Point a, Point b, Point p)
{
    const double t = (p.x - a.x) * (b.x - a.x) + (p.y - a.y) * (b.y - a.y);
    const double length = (b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y);
    return t > 0.0 && t < length;
}

double distance(Point a, Point b)
{
    return std::hypot(b.x - a.x, b.y - a.y);
}

double median(std::vector<double> values)
{
    if (values.empty()) {
        return 0.0;
    }
    std::sort(values.begin(), values.end());
    const std::size_t half = values.size() / 2;
    return values.size() % 2 == 1 ? values[half] : (values[half - 1] + values[half]) / 2.0;
}

// The Delaunay triangulation of the points, counter-clockwise, and the edges of the convex hull (outside on the
// left, so the hull runs clockwise): Bowyer-Watson with a vertex at infinity, so the hull needs no super triangle.
// Duplicate points are left out; empty when the points do not span an area.
struct Triangulation
{
    std::vector<std::array<int, 3>> triangles;
    std::vector<std::array<int, 2>> hull;
};

Triangulation delaunay(const std::vector<Point>& points)
{
    const int n = static_cast<int>(points.size());
    // A first triangle of three points that are not on one line
    int a = 0;
    int b = -1;
    int c = -1;
    for (int i = 1; i < n && b < 0; ++i) {
        if (points[static_cast<std::size_t>(i)] != points[0]) {
            b = i;
        }
    }
    for (int i = b + 1; b >= 0 && i < n && c < 0; ++i) {
        if (orient(points[0], points[static_cast<std::size_t>(b)], points[static_cast<std::size_t>(i)]) != 0.0) {
            c = i;
        }
    }
    if (c < 0) {
        return {};
    }
    const auto at = [&points](int i) {
        return points[static_cast<std::size_t>(i)];
    };
    if (orient(at(a), at(b), at(c)) < 0.0) {
        std::swap(b, c);
    }
    // A triangle (u, v, kGhost) stands for the outside beyond the hull edge u -> v, which lies on its left
    std::vector<std::array<int, 3>> triangles = {{a, b, c}, {b, a, kGhost}, {c, b, kGhost}, {a, c, kGhost}};
    std::vector<Point> inserted = {at(a), at(b), at(c)};
    std::vector<char> bad;
    std::vector<std::array<int, 2>> boundary;
    for (int i = 0; i < n; ++i) {
        const Point p = at(i);
        if (i == a || i == b || i == c || std::find(inserted.begin(), inserted.end(), p) != inserted.end()) {
            continue;
        }
        inserted.push_back(p);
        bad.assign(triangles.size(), 0);
        for (std::size_t t = 0; t < triangles.size(); ++t) {
            const std::array<int, 3>& v = triangles[t];
            if (v[2] == kGhost) {
                const double o = orient(at(v[0]), at(v[1]), p);
                bad[t] = static_cast<char>(o > 0.0 || (o == 0.0 && between(at(v[0]), at(v[1]), p)));
            } else {
                bad[t] = static_cast<char>(in_circle(at(v[0]), at(v[1]), at(v[2]), p));
            }
        }
        // The edges of the cavity: edges of bad triangles whose reverse belongs to no other bad triangle
        std::set<std::pair<int, int>> edges;
        for (std::size_t t = 0; t < triangles.size(); ++t) {
            if (bad[t]) {
                for (int k = 0; k < 3; ++k) {
                    edges.emplace(triangles[t][static_cast<std::size_t>(k)], triangles[t][static_cast<std::size_t>((k + 1) % 3)]);
                }
            }
        }
        boundary.clear();
        for (const auto& [u, w] : edges) {
            if (!edges.contains({w, u})) {
                boundary.push_back({u, w});
            }
        }
        std::vector<std::array<int, 3>> kept;
        kept.reserve(triangles.size() + boundary.size());
        for (std::size_t t = 0; t < triangles.size(); ++t) {
            if (!bad[t]) {
                kept.push_back(triangles[t]);
            }
        }
        for (const auto& [u, w] : boundary) {
            if (u == kGhost) {
                kept.push_back({w, i, kGhost});
            } else if (w == kGhost) {
                kept.push_back({i, u, kGhost});
            } else {
                kept.push_back({u, w, i});
            }
        }
        triangles = std::move(kept);
    }
    Triangulation result;
    for (const std::array<int, 3>& v : triangles) {
        if (v[2] == kGhost) {
            result.hull.push_back({v[0], v[1]});
        } else {
            result.triangles.push_back(v);
        }
    }
    return result;
}

// Barycentric coordinates of p in the triangle (r0, r1, r2), as scipy.spatial.Delaunay computes them
std::array<double, 3> barycentric(Point r0, Point r1, Point r2, Point p)
{
    const double t00 = r0.x - r2.x;
    const double t01 = r1.x - r2.x;
    const double t10 = r0.y - r2.y;
    const double t11 = r1.y - r2.y;
    const double det = t00 * t11 - t01 * t10;
    const double dx = p.x - r2.x;
    const double dy = p.y - r2.y;
    const double c0 = (t11 * dx - t01 * dy) / det;
    const double c1 = (-t10 * dx + t00 * dy) / det;
    return {c0, c1, 1.0 - c0 - c1};
}

// Unique points in lexicographic order, as numpy.unique(points, axis=0)
std::vector<Point> unique_sorted(std::vector<Point> points)
{
    std::sort(points.begin(), points.end(), [](Point l, Point r) {
        return l.x != r.x ? l.x < r.x : l.y < r.y;
    });
    points.erase(std::unique(points.begin(), points.end()), points.end());
    return points;
}

// Points sorted counter-clockwise by their angle around their mean
std::vector<Point> by_angle(std::vector<Point> points)
{
    if (points.empty()) {
        return points;
    }
    Point center{0.0, 0.0};
    for (const Point& p : points) {
        center = center + p;
    }
    center = center * (1.0 / static_cast<double>(points.size()));
    std::stable_sort(points.begin(), points.end(), [center](Point l, Point r) {
        return std::atan2(l.y - center.y, l.x - center.x) < std::atan2(r.y - center.y, r.x - center.x);
    });
    return points;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TopoInterpolator::TopoInterpolator(std::vector<Point> positions, Point origin, double radius, TopoInterpolatorOptions options)
: m_options(options)
, m_sensors(positions.size())
, m_points(std::move(positions))
{
    if (m_sensors < 3) {
        return;
    }
    place_extra_points(origin, radius);
    m_points.insert(m_points.end(), m_extra.begin(), m_extra.end());
    m_triangles = delaunay(m_points).triangles;
    connect();
}

//=============================================================================================================

void TopoInterpolator::place_extra_points(Point origin, double radius)
{
    const std::vector<Point> pos(m_points.begin(), m_points.begin() + static_cast<std::ptrdiff_t>(m_sensors));
    const std::size_t n = pos.size();

    // On one line when every step between consecutive sensors has the same slope, as _get_extra_points checks
    std::vector<double> slopes;
    slopes.reserve(n - 1);
    double sumDx = 0.0;
    double sumDy = 0.0;
    for (std::size_t i = 1; i < n; ++i) {
        const double dx = pos[i].x - pos[i - 1].x;
        const double dy = pos[i].y - pos[i - 1].y;
        sumDx += dx;
        sumDy += dy;
        slopes.push_back(dy / dx);
    }
    const bool colinear = std::all_of(slopes.begin(), slopes.end(), [&](double s) { return s == slopes.front(); }) ||
        std::all_of(slopes.begin(), slopes.end(), [](double s) { return std::isinf(s); });

    // The spacing: the median step along the line, or the median edge of the triangulation of the sensors
    std::vector<std::size_t> sorting(n);
    std::iota(sorting.begin(), sorting.end(), std::size_t{0});
    Triangulation sensors;
    double spacing = 0.0;
    if (colinear || n < 4) {
        const bool alongY = sumDy > sumDx;
        std::stable_sort(sorting.begin(), sorting.end(), [&](std::size_t l, std::size_t r) {
            return alongY ? pos[l].y < pos[r].y : pos[l].x < pos[r].x;
        });
        std::vector<double> steps;
        steps.reserve(n - 1);
        for (std::size_t i = 1; i < n; ++i) {
            steps.push_back(distance(pos[sorting[i - 1]], pos[sorting[i]]));
        }
        spacing = median(std::move(steps));
    } else {
        sensors = delaunay(pos);
        std::vector<double> edges;
        edges.reserve(3 * sensors.triangles.size());
        for (const std::array<int, 3>& t : sensors.triangles) {
            for (std::size_t k = 0; k < 3; ++k) {
                edges.push_back(distance(pos[static_cast<std::size_t>(t[k])], pos[static_cast<std::size_t>(t[(k + 1) % 3])]));
            }
        }
        spacing = median(std::move(edges));
    }
    m_spacing = m_options.spacing.value_or(spacing);
    const double d = m_spacing;

    switch (m_options.extrapolation) {
        case TopoExtrapolation::Box: {
            Point lo = pos.front();
            Point hi = pos.front();
            for (const Point& p : pos) {
                lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
                hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
            }
            const Point size = hi - lo;
            lo = lo - size;
            hi = hi + size;
            m_extra = {{lo.x, lo.y}, {lo.x, hi.y}, {hi.x, lo.y}, {hi.x, hi.y}};
            break;
        }
        case TopoExtrapolation::Local: {
            if (colinear || n < 4) {
                // Rows of points beside the line and one beyond each end
                const Point first = pos[sorting.front()];
                const Point last = pos[sorting.back()];
                const double length = distance(first, last);
                const Point along = (last - first) * (d / length);
                const Point across{-along.y, along.x};
                std::vector<Point> candidates;
                candidates.reserve(2 * n + 2);
                for (const Point& p : pos) {
                    candidates.push_back(p + across);
                }
                for (const Point& p : pos) {
                    candidates.push_back(p - across);
                }
                candidates.push_back(first - along);
                candidates.push_back(last + along);
                for (const Point& q : candidates) {
                    const bool clear = n != 3 || std::all_of(pos.begin(), pos.end(), [&](Point p) { return distance(p, q) > 0.5 * d; });
                    if (clear) {
                        m_extra.push_back(q);
                    }
                }
                m_mask = by_angle(m_extra);
                break;
            }
            // Just outside the convex hull: each hull corner moved out by the spacing, more points along long
            // edges, and the mask half way out
            Point center{0.0, 0.0};
            for (const Point& p : pos) {
                center = center + p;
            }
            center = center * (1.0 / static_cast<double>(n));
            const auto outward = [&](Point p, double by) {
                const double r = distance(center, p);
                return p + (p - center) * (by / r);
            };
            std::vector<Point> corners;
            std::vector<Point> mask;
            corners.reserve(2 * sensors.hull.size());
            mask.reserve(2 * sensors.hull.size());
            int most = 0;
            for (const std::array<int, 2>& edge : sensors.hull) {
                for (const int v : edge) {
                    corners.push_back(outward(pos[static_cast<std::size_t>(v)], d));
                    mask.push_back(outward(pos[static_cast<std::size_t>(v)], 0.5 * d));
                }
                const double length = distance(pos[static_cast<std::size_t>(edge[0])], pos[static_cast<std::size_t>(edge[1])]);
                most = std::max(most, static_cast<int>(std::llrint(0.25 * length / d)));
            }
            m_extra = unique_sorted(std::move(corners));
            for (int parts = 2; parts <= most; ++parts) {
                const double step = 1.0 / parts;
                for (int k = 0; k + 1 < parts; ++k) {
                    for (const std::array<int, 2>& edge : sensors.hull) {
                        const Point p0 = pos[static_cast<std::size_t>(edge[0])];
                        const Point p1 = pos[static_cast<std::size_t>(edge[1])];
                        if (std::llrint(0.25 * distance(p0, p1) / d) == parts) {
                            m_extra.push_back(outward(p0, d) + (p1 - p0) * (step + k * step));
                        }
                    }
                }
            }
            m_mask = by_angle(unique_sorted(std::move(mask)));
            break;
        }
        case TopoExtrapolation::Head: {
            // On a circle around the head, about one spacing apart
            const double angle = std::asin(std::min(d / radius, 1.0));
            const auto count = std::max<long long>(12, std::llrint(2.0 * std::numbers::pi / angle));
            const double step = 2.0 * std::numbers::pi / static_cast<double>(count);
            const double r = radius * 1.1 + d;
            m_extra.reserve(static_cast<std::size_t>(count));
            for (long long k = 0; k < count; ++k) {
                const double a = static_cast<double>(k) * step;
                m_extra.push_back({std::cos(a) * r + origin.x, std::sin(a) * r + origin.y});
            }
            break;
        }
    }
}

//=============================================================================================================

void TopoInterpolator::connect()
{
    std::map<std::pair<int, int>, int> edgeOf;
    for (std::size_t t = 0; t < m_triangles.size(); ++t) {
        for (std::size_t k = 0; k < 3; ++k) {
            edgeOf[{m_triangles[t][k], m_triangles[t][(k + 1) % 3]}] = static_cast<int>(t);
        }
    }
    m_neighbors.assign(m_triangles.size(), {-1, -1, -1});
    std::vector<std::set<int>> adjacent(m_points.size());
    for (std::size_t t = 0; t < m_triangles.size(); ++t) {
        const std::array<int, 3>& v = m_triangles[t];
        for (std::size_t k = 0; k < 3; ++k) {
            // The neighbour opposite vertex k shares the edge v[k + 1] -> v[k + 2] in reverse
            const auto other = edgeOf.find({v[(k + 2) % 3], v[(k + 1) % 3]});
            if (other != edgeOf.end()) {
                m_neighbors[t][k] = other->second;
            }
            adjacent[static_cast<std::size_t>(v[k])].insert(v[(k + 1) % 3]);
            adjacent[static_cast<std::size_t>(v[(k + 1) % 3])].insert(v[k]);
        }
    }
    m_adjacent.resize(m_points.size());
    for (std::size_t i = 0; i < m_points.size(); ++i) {
        m_adjacent[i].assign(adjacent[i].begin(), adjacent[i].end());
    }
}

//=============================================================================================================

void TopoInterpolator::set_values(std::span<const double> values)
{
    if (values.size() != m_sensors || !valid()) {
        return;
    }
    m_values.assign(values.begin(), values.end());
    std::vector<double> extra(m_extra.size(), m_options.border.value_or(0.0));
    if (!m_options.border) {
        // Each extra point takes the mean of the sensors it is connected to; one without any takes the mean of
        // the others, as _GridData.set_values does
        std::vector<char> used(m_extra.size(), 0);
        double sum = 0.0;
        int count = 0;
        for (std::size_t j = 0; j < m_extra.size(); ++j) {
            double total = 0.0;
            int sensors = 0;
            for (const int k : m_adjacent[m_sensors + j]) {
                if (static_cast<std::size_t>(k) < m_sensors) {
                    total += values[static_cast<std::size_t>(k)];
                    ++sensors;
                }
            }
            if (sensors > 0) {
                extra[j] = total / sensors;
                used[j] = 1;
                sum += extra[j];
                ++count;
            }
        }
        if (count > 0 && count < static_cast<int>(m_extra.size())) {
            for (std::size_t j = 0; j < m_extra.size(); ++j) {
                if (!used[j]) {
                    extra[j] = sum / count;
                }
            }
        }
    }
    m_values.insert(m_values.end(), extra.begin(), extra.end());
    if (m_options.interpolation == TopoInterpolation::Cubic) {
        estimate_gradients();
    }
}

//=============================================================================================================

void TopoInterpolator::estimate_gradients()
{
    // Gauss-Seidel on the curvature minimisation of Nielson and Renka, as scipy's estimate_gradients_2d_global
    constexpr int kMaxIterations = 400;
    constexpr double kTolerance = 1e-6;
    m_gradients.assign(m_points.size(), {0.0, 0.0});
    for (int iteration = 0; iteration < kMaxIterations; ++iteration) {
        double error = 0.0;
        for (std::size_t i = 0; i < m_points.size(); ++i) {
            std::array<double, 4> q = {0.0, 0.0, 0.0, 0.0};
            std::array<double, 2> s = {0.0, 0.0};
            for (const int j : m_adjacent[i]) {
                const auto k = static_cast<std::size_t>(j);
                const double ex = m_points[k].x - m_points[i].x;
                const double ey = m_points[k].y - m_points[i].y;
                const double length = std::sqrt(ex * ex + ey * ey);
                const double l3 = length * length * length;
                const double f1 = m_values[i];
                const double f2 = m_values[k];
                const double df2 = -ex * m_gradients[k][0] - ey * m_gradients[k][1];
                q[0] += 4 * ex * ex / l3;
                q[1] += 4 * ex * ey / l3;
                q[3] += 4 * ey * ey / l3;
                s[0] += (6 * (f1 - f2) - 2 * df2) * ex / l3;
                s[1] += (6 * (f1 - f2) - 2 * df2) * ey / l3;
            }
            q[2] = q[1];
            const double det = q[0] * q[3] - q[1] * q[2];
            const double r0 = (q[3] * s[0] - q[1] * s[1]) / det;
            const double r1 = (-q[2] * s[0] + q[0] * s[1]) / det;
            double change = std::max(std::fabs(m_gradients[i][0] + r0), std::fabs(m_gradients[i][1] + r1));
            m_gradients[i] = {-r0, -r1};
            change /= std::max(1.0, std::max(std::fabs(r0), std::fabs(r1)));
            error = std::max(error, change);
        }
        if (error < kTolerance) {
            return;
        }
    }
}

//=============================================================================================================

TopoInterpolator::Location TopoInterpolator::locate(Point point) const
{
    Location location;
    if (!valid()) {
        return location;
    }
    if (m_options.interpolation == TopoInterpolation::Nearest) {
        double best = std::numeric_limits<double>::infinity();
        for (std::size_t i = 0; i < m_points.size(); ++i) {
            const double d = distance(m_points[i], point);
            if (d < best) {
                best = d;
                location.nearest = static_cast<int>(i);
            }
        }
        return location;
    }
    // The tolerance of scipy's find_simplex, so points on an edge of the hull are inside
    constexpr double kEps = 100 * DBL_EPSILON;
    for (std::size_t t = 0; t < m_triangles.size(); ++t) {
        const std::array<int, 3>& v = m_triangles[t];
        const std::array<double, 3> b = barycentric(m_points[static_cast<std::size_t>(v[0])],
                                                    m_points[static_cast<std::size_t>(v[1])],
                                                    m_points[static_cast<std::size_t>(v[2])],
                                                    point);
        if (b[0] >= -kEps && b[1] >= -kEps && b[2] >= -kEps) {
            location.triangle = static_cast<int>(t);
            location.barycentric = b;
            return location;
        }
    }
    return location;
}

//=============================================================================================================

double TopoInterpolator::value(const Location& location) const
{
    if (m_values.empty()) {
        return kNaN;
    }
    if (m_options.interpolation == TopoInterpolation::Nearest) {
        return location.nearest >= 0 ? m_values[static_cast<std::size_t>(location.nearest)] : kNaN;
    }
    if (location.triangle < 0) {
        return kNaN;
    }
    if (m_options.interpolation == TopoInterpolation::Linear) {
        const std::array<int, 3>& v = m_triangles[static_cast<std::size_t>(location.triangle)];
        double sum = 0.0;
        for (std::size_t k = 0; k < 3; ++k) {
            sum += location.barycentric[k] * m_values[static_cast<std::size_t>(v[k])];
        }
        return sum;
    }
    return clough_tocher(location.triangle, location.barycentric);
}

//=============================================================================================================

std::vector<double> TopoInterpolator::grid(double x0, double x1, double y0, double y1, int columns, int rows) const
{
    std::vector<double> values;
    if (columns < 2 || rows < 2) {
        return values;
    }
    values.reserve(static_cast<std::size_t>(columns) * static_cast<std::size_t>(rows));
    // numpy.linspace: start + i * step, with the last value exactly the stop
    const double stepX = (x1 - x0) / (columns - 1);
    const double stepY = (y1 - y0) / (rows - 1);
    for (int r = 0; r < rows; ++r) {
        const double y = r == rows - 1 ? y1 : y0 + r * stepY;
        for (int c = 0; c < columns; ++c) {
            const double x = c == columns - 1 ? x1 : x0 + c * stepX;
            values.push_back(value_at({x, y}));
        }
    }
    return values;
}

//=============================================================================================================

double TopoInterpolator::clough_tocher(int triangle, const std::array<double, 3>& b) const
{
    // scipy's _clough_tocher_2d_single: a cubic Bezier patch on each third of the triangle, with the normal
    // derivative along each edge pointing to the centroid of the neighbour, so the interpolant is affine-invariant
    const auto t = static_cast<std::size_t>(triangle);
    const std::array<int, 3>& v = m_triangles[t];
    const Point p1 = m_points[static_cast<std::size_t>(v[0])];
    const Point p2 = m_points[static_cast<std::size_t>(v[1])];
    const Point p3 = m_points[static_cast<std::size_t>(v[2])];
    const double e12x = p2.x - p1.x;
    const double e12y = p2.y - p1.y;
    const double e23x = p3.x - p2.x;
    const double e23y = p3.y - p2.y;
    const double e31x = p1.x - p3.x;
    const double e31y = p1.y - p3.y;

    const double f1 = m_values[static_cast<std::size_t>(v[0])];
    const double f2 = m_values[static_cast<std::size_t>(v[1])];
    const double f3 = m_values[static_cast<std::size_t>(v[2])];
    const std::array<double, 2>& g1 = m_gradients[static_cast<std::size_t>(v[0])];
    const std::array<double, 2>& g2 = m_gradients[static_cast<std::size_t>(v[1])];
    const std::array<double, 2>& g3 = m_gradients[static_cast<std::size_t>(v[2])];

    const double df12 = +(g1[0] * e12x + g1[1] * e12y);
    const double df21 = -(g2[0] * e12x + g2[1] * e12y);
    const double df23 = +(g2[0] * e23x + g2[1] * e23y);
    const double df32 = -(g3[0] * e23x + g3[1] * e23y);
    const double df31 = +(g3[0] * e31x + g3[1] * e31y);
    const double df13 = -(g1[0] * e31x + g1[1] * e31y);

    const double c3000 = f1;
    const double c2100 = (df12 + 3 * c3000) / 3;
    const double c2010 = (df13 + 3 * c3000) / 3;
    const double c0300 = f2;
    const double c1200 = (df21 + 3 * c0300) / 3;
    const double c0210 = (df23 + 3 * c0300) / 3;
    const double c0030 = f3;
    const double c1020 = (df31 + 3 * c0030) / 3;
    const double c0120 = (df32 + 3 * c0030) / 3;

    const double c2001 = (c2100 + c2010 + c3000) / 3;
    const double c0201 = (c1200 + c0300 + c0210) / 3;
    const double c0021 = (c1020 + c0120 + c0030) / 3;

    std::array<double, 3> g = {};
    for (std::size_t k = 0; k < 3; ++k) {
        const int other = m_neighbors[t][k];
        if (other < 0) {
            // No neighbour: the derivative towards the centroid direction
            g[k] = -0.5;
            continue;
        }
        const std::array<int, 3>& w = m_triangles[static_cast<std::size_t>(other)];
        const Point centroid = (m_points[static_cast<std::size_t>(w[0])] + m_points[static_cast<std::size_t>(w[1])] +
                                m_points[static_cast<std::size_t>(w[2])]) *
            (1.0 / 3.0);
        const std::array<double, 3> c = barycentric(p1, p2, p3, centroid);
        if (k == 0) {
            g[k] = (2 * c[2] + c[1] - 1) / (2 - 3 * c[2] - 3 * c[1]);
        } else if (k == 1) {
            g[k] = (2 * c[0] + c[2] - 1) / (2 - 3 * c[0] - 3 * c[2]);
        } else {
            g[k] = (2 * c[1] + c[0] - 1) / (2 - 3 * c[1] - 3 * c[0]);
        }
    }

    const double c0111 = (g[0] * (-c0300 + 3 * c0210 - 3 * c0120 + c0030) + (-c0300 + 2 * c0210 - c0120 + c0021 + c0201)) / 2;
    const double c1011 = (g[1] * (-c0030 + 3 * c1020 - 3 * c2010 + c3000) + (-c0030 + 2 * c1020 - c2010 + c2001 + c0021)) / 2;
    const double c1101 = (g[2] * (-c3000 + 3 * c2100 - 3 * c1200 + c0300) + (-c3000 + 2 * c2100 - c1200 + c2001 + c0201)) / 2;

    const double c1002 = (c1101 + c1011 + c2001) / 3;
    const double c0102 = (c1101 + c0111 + c0201) / 3;
    const double c0012 = (c1011 + c0111 + c0021) / 3;
    const double c0003 = (c1002 + c0102 + c0012) / 3;

    // Extended barycentric coordinates: the subtriangle that holds the point is the one whose coordinate is 0
    const double minval = std::min({b[0], b[1], b[2]});
    const double b1 = b[0] - minval;
    const double b2 = b[1] - minval;
    const double b3 = b[2] - minval;
    const double b4 = 3 * minval;

    return b1 * b1 * b1 * c3000 + 3 * b1 * b1 * b2 * c2100 + 3 * b1 * b1 * b3 * c2010 + 3 * b1 * b1 * b4 * c2001 +
        3 * b1 * b2 * b2 * c1200 + 6 * b1 * b2 * b4 * c1101 + 3 * b1 * b3 * b3 * c1020 + 6 * b1 * b3 * b4 * c1011 +
        3 * b1 * b4 * b4 * c1002 + b2 * b2 * b2 * c0300 + 3 * b2 * b2 * b3 * c0210 + 3 * b2 * b2 * b4 * c0201 +
        3 * b2 * b3 * b3 * c0120 + 6 * b2 * b3 * b4 * c0111 + 3 * b2 * b4 * b4 * c0102 + b3 * b3 * b3 * c0030 +
        3 * b3 * b3 * b4 * c0021 + 3 * b3 * b4 * b4 * c0012 + b4 * b4 * b4 * c0003;
}
