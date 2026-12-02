//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_topomap_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests TopoInterpolator against the grids of mne.viz.plot_topomap and TopoMapFigure against a golden image.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/scene_golden.h"
#include <mne/base/json.h>
#include <mne/viz/figures/raster_renderer.h>
#include <mne/viz/figures/text_metrics.h>
#include <mne/viz/figures/topo_interpolator.h>
#include <mne/viz/figures/topo_map_figure.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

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

struct Oracle
{
    std::vector<Point> positions;
    std::vector<double> values;
    Point origin;
    double radius = 0.0;
    int resolution = 0;
    mne::JSONArray cases;
};

Oracle read_oracle()
{
    std::ifstream in(DATA_DIR "/topomap_oracle.json");
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const mne::JSONDocument doc = mne::JSONDocument::from_json(text);
    Oracle oracle;
    for (const mne::JSONValue& p : doc["positions"].to_array()) {
        oracle.positions.push_back({p.to_array()[0].to_double(), p.to_array()[1].to_double()});
    }
    for (const mne::JSONValue& v : doc["values"].to_array()) {
        oracle.values.push_back(v.to_double());
    }
    oracle.origin = {doc["clip_origin"].to_array()[0].to_double(), doc["clip_origin"].to_array()[1].to_double()};
    oracle.radius = doc["clip_radius"].to_double();
    oracle.resolution = doc["resolution"].to_int();
    oracle.cases = doc["cases"].to_array();
    return oracle;
}

TopoExtrapolation extrapolation(const std::string& name)
{
    return name == "local" ? TopoExtrapolation::Local : name == "box" ? TopoExtrapolation::Box
                                                                      : TopoExtrapolation::Head;
}

//=============================================================================================================
// Every grid of plot_topomap's interpolation is reproduced, with MNE's spacing of the extra points
void test_against_mne()
{
    const Oracle oracle = read_oracle();
    CHECK(oracle.positions.size() == 64 && oracle.values.size() == 64 && oracle.cases.size() == 6);
    for (const mne::JSONValue& item : oracle.cases) {
        const std::string mode(item["extrapolate"].to_string());
        const std::string interp(item["interpolation"].to_string());
        TopoInterpolatorOptions options;
        options.extrapolation = extrapolation(mode);
        options.interpolation = interp == "linear" ? TopoInterpolation::Linear : TopoInterpolation::Cubic;
        options.spacing = item["spacing"].to_double();
        TopoInterpolator topo(oracle.positions, oracle.origin, oracle.radius, options);
        topo.set_values(oracle.values);
        CHECK(topo.valid());
        CHECK(static_cast<int>(topo.extra_points().size()) == item["extra_points"].to_int());

        const mne::JSONArray extent = item["extent"].to_array();
        const std::vector<double> grid = topo.grid(extent[0].to_double(), extent[1].to_double(), extent[2].to_double(),
                                                   extent[3].to_double(), oracle.resolution, oracle.resolution);
        const mne::JSONArray expected = item["grid"].to_array();
        double lo = std::numeric_limits<double>::infinity();
        double hi = -lo;
        for (const mne::JSONValue& v : expected) {
            if (!v.is_null()) {
                lo = std::min(lo, v.to_double());
                hi = std::max(hi, v.to_double());
            }
        }
        double worst = 0.0;
        int nanMismatch = 0;
        for (std::size_t i = 0; i < grid.size(); ++i) {
            if (expected[i].is_null() || std::isnan(grid[i])) {
                nanMismatch += expected[i].is_null() != std::isnan(grid[i]) ? 1 : 0;
                continue;
            }
            worst = std::max(worst, std::abs(grid[i] - expected[i].to_double()));
        }
        const double relative = worst / (hi - lo);
        std::printf("%-5s %-6s %zu extra points, max |C++ - MNE| = %.3g of the range, %d NaN mismatch(es)\n",
                    mode.c_str(), interp.c_str(), topo.extra_points().size(), relative, nanMismatch);
        CHECK(grid.size() == expected.size());
        CHECK(relative < 1e-9);
        CHECK(nanMismatch == 0);
    }
}

//=============================================================================================================
// Without MNE's spacing the computed one is close to it, and the field inside the head nearly the same
void test_own_spacing()
{
    const Oracle oracle = read_oracle();
    const mne::JSONValue& head = oracle.cases[0];
    TopoInterpolator topo(oracle.positions, oracle.origin, oracle.radius);
    CHECK(std::abs(topo.spacing() / head["spacing"].to_double() - 1.0) < 0.01);
}

//=============================================================================================================
// Linear interpolation reproduces a linear field exactly; nearest takes the value of the closest sensor
void test_exact_cases()
{
    const std::vector<Point> square = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}, {0.2, 0.1}};
    std::vector<double> plane;
    plane.reserve(square.size());
    for (const Point& p : square) {
        plane.push_back(2.0 * p.x - 3.0 * p.y + 1.0);
    }
    TopoInterpolatorOptions options;
    options.interpolation = TopoInterpolation::Linear;
    options.border = 7.0;
    TopoInterpolator linear(square, {0, 0}, 1.5, options);
    linear.set_values(plane);
    CHECK(std::abs(linear.value_at({0.5, -0.25}) - (2.0 * 0.5 + 3.0 * 0.25 + 1.0)) < 1e-12);
    CHECK(std::isnan(linear.value_at({100, 0})));
    CHECK(linear.point_values().back() == 7.0);

    options.interpolation = TopoInterpolation::Nearest;
    TopoInterpolator nearest(square, {0, 0}, 1.5, options);
    nearest.set_values(plane);
    CHECK(nearest.value_at({0.3, 0.2}) == plane[4]);

    // Cubic interpolation reproduces the values at the sensors
    TopoInterpolator cubic(square, {0, 0}, 1.5);
    cubic.set_values(plane);
    for (std::size_t i = 0; i < square.size(); ++i) {
        CHECK(std::abs(cubic.value_at(square[i]) - plane[i]) < 1e-12);
    }

    // Sensors on one line still give a map with head or local extrapolation
    const std::vector<Point> line = {{-0.5, 0}, {0, 0}, {0.5, 0}};
    TopoInterpolator onLine(line, {0, 0}, 1.0);
    onLine.set_values(std::vector<double>{1, 2, 3});
    CHECK(onLine.valid() && std::abs(onLine.value_at({0, 0}) - 2.0) < 1e-12);
    options.interpolation = TopoInterpolation::Cubic;
    options.extrapolation = TopoExtrapolation::Local;
    TopoInterpolator local(line, {0, 0}, 1.0, options);
    CHECK(local.valid() && !local.mask().empty());

    // Too few sensors give no map
    TopoInterpolator two({{0, 0}, {1, 0}}, {0, 0}, 1.0);
    two.set_values(std::vector<double>{1, 2});
    CHECK(!two.valid() && std::isnan(two.value_at({0.5, 0})));
}

//=============================================================================================================
// The figure interpolates the good sensors, picks a symmetric colour range and round contour levels
void test_figure()
{
    const Oracle oracle = read_oracle();
    std::vector<SensorLayout::Sensor> sensors;
    for (std::size_t i = 0; i < oracle.positions.size(); ++i) {
        SensorLayout::Sensor sensor;
        sensor.name = "E" + std::to_string(i + 1);
        sensor.position = oracle.positions[i];
        sensors.push_back(sensor);
    }
    TopoMapFigure figure;
    figure.set_sensors(sensors);
    figure.set_head(oracle.origin, 0.095);
    figure.set_values(oracle.values);
    double peak = 0.0;
    for (const double v : oracle.values) {
        peak = std::max(peak, std::abs(v));
    }
    CHECK(figure.color_max() == peak && figure.color_min() == -peak);
    CHECK(std::abs(figure.clip_radius() - oracle.radius) < 1e-12);
    const std::vector<double> levels = figure.contour_levels();
    CHECK(!levels.empty() && levels.front() > -peak && levels.back() < peak);

    // The field is the interpolator's, on the grid over the clip circle from the top row down
    TopoInterpolator topo(oracle.positions, oracle.origin, oracle.radius);
    topo.set_values(oracle.values);
    const int n = figure.resolution();
    const std::vector<double>& field = figure.field();
    CHECK(static_cast<int>(field.size()) == n * n);
    const double step = 2.0 * oracle.radius / (n - 1);
    const int half = n / 2;
    const std::size_t middle = static_cast<std::size_t>(half) * static_cast<std::size_t>(n) + static_cast<std::size_t>(half);
    const double offset = static_cast<double>(half) * step;
    CHECK(std::abs(field[middle] - topo.value_at({-oracle.radius + offset, oracle.radius - offset})) < 1e-12);
    CHECK(std::isnan(field[0]));

    // A bad sensor takes no part: its own value does not change the map
    sensors[10].bad = true;
    figure.set_sensors(sensors);
    std::vector<double> changed = oracle.values;
    changed[10] = 1000.0;
    figure.set_values(changed);
    CHECK(figure.color_max() == peak);

    // Norms start at 0; a fixed range stays
    figure.set_norm(true);
    CHECK(figure.color_min() == 0.0);
    figure.set_color_range(-2.0, 2.0);
    CHECK(figure.color_min() == -2.0 && figure.color_max() == 2.0);

    // Local extrapolation clips the map to the hull of the sensors
    TopoInterpolatorOptions options;
    options.extrapolation = TopoExtrapolation::Local;
    figure.set_options(options);
    CHECK(std::isnan(figure.field()[static_cast<std::size_t>(n)]) && !std::isnan(figure.field()[middle]));
}

//=============================================================================================================
// The rendered figure matches its golden image
void test_golden()
{
    const Oracle oracle = read_oracle();
    std::vector<SensorLayout::Sensor> sensors;
    sensors.reserve(oracle.positions.size());
    for (const Point& p : oracle.positions) {
        sensors.push_back({"", p});
    }
    sensors[5].bad = true;
    TopoMapFigure figure;
    figure.set_sensors(sensors);
    figure.set_head(oracle.origin, 0.095);
    figure.set_values(oracle.values);
    figure.set_title("Topography");
    figure.set_colorbar_label("uV");
    const ApproximateTextMetrics metrics;
    CHECK(scene_golden::matches_png(to_raster(figure.picture(420, 340, metrics, Font{"", 0.0, 12.0})), GOLDEN_DIR "/topo_map.png"));
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    test_against_mne();
    test_own_spacing();
    test_exact_cases();
    test_figure();
    test_golden();
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("All topomap tests passed\n");
    return 0;
}
