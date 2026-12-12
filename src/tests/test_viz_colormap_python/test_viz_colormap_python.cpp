//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_colormap_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the colour maps of mne_viz that MNE-Python's figures use against matplotlib's colours.
 *
 * The expected values were generated with MNE-Python 1.11 and matplotlib 3.10 (data/make_colormap_oracle.py):
 * cmap(x, bytes=True) of matplotlib's hot, viridis, RdBu_r, coolwarm, magma, inferno, plasma, cividis, Reds and Blues
 * and of mne.viz.utils.mne_analyze_colormap((0.3, 0.9, 1.0)), at 1013 points of each.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/json.h>
#include <mne/viz/figures/colormap.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
/**
 * @brief Tests the colour maps of mne_viz against matplotlib.
 */
class TestVizColormapPython
{
public:
    void initTestCase();
    void testMapsGiveMatplotlibColours();
    void testEveryMapHasOneName();
    void testViridisIsTransparentOutside();
    void testStopsSpanTheMap();

private:
    JSONDocument m_oracle;
};

//=============================================================================================================

void TestVizColormapPython::initTestCase()
{
    std::ifstream in(DATA_DIR "/colormap_oracle.json");
    MNE_VERIFY2(in.good(), "data/colormap_oracle.json is missing");
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    m_oracle = JSONDocument::from_json(text);
    MNE_VERIFY(!m_oracle["maps"].to_object(JSONObject()).empty());
}

//=============================================================================================================

void TestVizColormapPython::testMapsGiveMatplotlibColours()
{
    // Every point of every map gives matplotlib's bytes exactly: the tables and the lookup at min(int(256 x), 255)
    const JSONArray points = m_oracle["x"].to_array(JSONArray());
    MNE_VERIFY(points.size() > 1000);
    const JSONObject maps = m_oracle["maps"].to_object(JSONObject());
    MNE_COMPARE(maps.size(), std::size_t(11));
    for (const auto& [name, map] : maps) {
        MNE_VERIFY2(colormap_from_name(name).has_value(), std::format("mne_viz has no map {}", name).c_str());
        const JSONArray colors = map["rgb"].to_array(JSONArray());
        MNE_COMPARE(colors.size(), points.size());
        int mismatches = 0;
        int largest = 0;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const std::string expected = colors.at(i).to_std_string();
            if (expected.empty()) {
                continue;
            }
            const auto rgb = static_cast<std::uint32_t>(std::strtoul(expected.c_str(), nullptr, 16));
            const Color color = map_color(name, points.at(i).to_double());
            const int difference = std::max({std::abs(color.r - static_cast<int>((rgb >> 16) & 0xff)), std::abs(color.g - static_cast<int>((rgb >> 8) & 0xff)),
                                             std::abs(color.b - static_cast<int>(rgb & 0xff))});
            mismatches += difference > 0 ? 1 : 0;
            largest = std::max(largest, difference);
            MNE_CHECK(color.a == 255);
        }
        MNE_VERIFY2(mismatches == 0, std::format("{} ({}): {} colours differ, by up to {}", name, map["matplotlib"].to_std_string(), mismatches, largest).c_str());
    }
}

//=============================================================================================================

void TestVizColormapPython::testEveryMapHasOneName()
{
    // One list names every map once, those of MNE-Python first; the names go both ways
    const std::vector<std::string>& names = colormap_names();
    MNE_COMPARE(names.size(), std::size_t(18));
    MNE_COMPARE(std::set<std::string>(names.begin(), names.end()).size(), names.size());
    std::set<Colormap> maps;
    for (const std::string& name : names) {
        const std::optional<Colormap> map = colormap_from_name(name);
        MNE_VERIFY(map.has_value());
        MNE_COMPARE(std::string(colormap_name(*map)), name);
        maps.insert(*map);
    }
    MNE_COMPARE(maps.size(), names.size());
    for (const auto& [name, map] : m_oracle["maps"].to_object(JSONObject())) {
        MNE_VERIFY(std::ranges::find(names, name) < names.begin() + 11);
    }
    MNE_VERIFY(!colormap_from_name("hot").has_value());
}

//=============================================================================================================

void TestVizColormapPython::testViridisIsTransparentOutside()
{
    MNE_COMPARE(map_color(Colormap::Viridis, -0.25), Color::transparent());
    MNE_COMPARE(map_color(Colormap::Viridis, 1.25), Color::transparent());
    MNE_COMPARE(map_color(Colormap::Viridis, 0.0), map_color(Colormap::ViridisNegated, 1.0));
    MNE_COMPARE(map_color(Colormap::Viridis, 1.0), map_color(Colormap::ViridisNegated, 0.0));
}

//=============================================================================================================

void TestVizColormapPython::testStopsSpanTheMap()
{
    const std::vector<Color> stops = colormap_stops("RdBu_r", 5);
    MNE_COMPARE(stops.size(), std::size_t(5));
    MNE_COMPARE(stops.front(), map_color("RdBu_r", 0.0));
    MNE_COMPARE(stops[2], map_color("RdBu_r", 0.5));
    MNE_COMPARE(stops.back(), map_color("RdBu_r", 1.0));
    MNE_COMPARE(colormap_stops("Hot", 1).size(), std::size_t(2));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestVizColormapPython, MNE_TEST(testMapsGiveMatplotlibColours), MNE_TEST(testEveryMapHasOneName), MNE_TEST(testViridisIsTransparentOutside),
              MNE_TEST(testStopsSpanTheMap))
