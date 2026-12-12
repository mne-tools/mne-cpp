//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_colormap_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the colour maps of mne_viz that matplotlib and MNE-Python have against matplotlib's colours.
 *
 * The expected values were generated with MNE-Python 1.11 and matplotlib 3.10 (data/make_colormap_oracle.py):
 * cmap(x, bytes=True) of matplotlib's hot, viridis, RdBu_r, coolwarm, magma, inferno, plasma, cividis, Reds, Blues, jet,
 * bone, cool and viridis_r and of mne.viz.utils.mne_analyze_colormap((0.3, 0.9, 1.0)), at the 256 colours of each
 * table and at 1013 further points.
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
#include <array>
#include <cstdlib>
#include <format>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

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
    // Each map gives the 256 colours of matplotlib's table exactly at k / 255 and interpolates between two of them
    // elsewhere; matplotlib's own colour at x, colour min(int(256 x), 255), is always one of the two x lies between
    const JSONArray tablePoints = m_oracle["table_x"].to_array(JSONArray());
    const JSONArray points = m_oracle["x"].to_array(JSONArray());
    MNE_COMPARE(tablePoints.size(), std::size_t(256));
    MNE_VERIFY(points.size() > 1000);
    const JSONObject maps = m_oracle["maps"].to_object(JSONObject());
    MNE_COMPARE(maps.size(), std::size_t(15));
    const auto channels = [](const std::string& hex) {
        const auto rgb = static_cast<std::uint32_t>(std::strtoul(hex.c_str(), nullptr, 16));
        return std::array<int, 3>{static_cast<int>((rgb >> 16) & 0xff), static_cast<int>((rgb >> 8) & 0xff), static_cast<int>(rgb & 0xff)};
    };
    for (const auto& [name, map] : maps) {
        MNE_VERIFY2(colormap_from_name(name).has_value(), std::format("mne_viz has no map {}", name).c_str());
        const JSONArray table = map["table"].to_array(JSONArray());
        const JSONArray colors = map["rgb"].to_array(JSONArray());
        MNE_COMPARE(table.size(), tablePoints.size());
        MNE_COMPARE(colors.size(), points.size());
        int tableMismatches = 0;
        for (std::size_t k = 0; k < table.size(); ++k) {
            const Color color = map_color(name, tablePoints.at(k).to_double());
            tableMismatches += std::array<int, 3>{color.r, color.g, color.b} != channels(table.at(k).to_std_string()) ? 1 : 0;
        }
        MNE_VERIFY2(tableMismatches == 0, std::format("{}: {} of the 256 colours of matplotlib's table differ", name, tableMismatches).c_str());
        int outside = 0;
        int notNeighbour = 0;
        for (std::size_t i = 0; i < points.size(); ++i) {
            const std::string expected = colors.at(i).to_std_string();
            if (expected.empty()) {
                continue;
            }
            const double x = points.at(i).to_double();
            const Color color = map_color(name, x);
            MNE_CHECK(color.a == 255);
            const double position = std::clamp(x, 0.0, 1.0) * 255.0;
            const std::size_t low = std::min<std::size_t>(static_cast<std::size_t>(position), 254);
            const std::array<int, 3> a = channels(table.at(low).to_std_string());
            const std::array<int, 3> b = channels(table.at(low + 1).to_std_string());
            const std::array<int, 3> ours{color.r, color.g, color.b};
            for (std::size_t c = 0; c < 3; ++c) {
                outside += ours[c] < std::min(a[c], b[c]) || ours[c] > std::max(a[c], b[c]) ? 1 : 0;
            }
            const std::array<int, 3> theirs = channels(expected);
            // At the ends and at the table points the colours are matplotlib's
            if (x <= 0.0 || x >= 1.0) {
                MNE_CHECK(ours == theirs);
            }
            notNeighbour += theirs != a && theirs != b ? 1 : 0;
        }
        MNE_VERIFY2(outside == 0, std::format("{}: {} channels outside the two table colours around their value", name, outside).c_str());
        MNE_VERIFY2(notNeighbour == 0, std::format("{}: matplotlib's colour is not next to the value at {} points", name, notNeighbour).c_str());
    }
}

//=============================================================================================================

void TestVizColormapPython::testEveryMapHasOneName()
{
    // One list names every map once, those of MNE-Python first; the names go both ways
    const std::vector<std::string>& names = colormap_names();
    MNE_COMPARE(names.size(), std::size_t(18));
    // The names MNE-Python users know: matplotlib's, MNE's "mne", snake_case for the maps of MNE-C
    const std::vector<std::string> expected{"hot", "mne", "RdBu_r", "coolwarm", "viridis", "magma", "inferno", "plasma", "cividis", "Reds", "Blues",
                                            "jet", "bone", "cool", "viridis_r", "red_blue", "hot_negative_1", "hot_negative_2"};
    MNE_COMPARE(names, expected);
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
        MNE_VERIFY(std::ranges::find(names, name) < names.begin() + 15);
    }
    MNE_VERIFY(!colormap_from_name("Hot").has_value());
}

//=============================================================================================================

void TestVizColormapPython::testViridisIsTransparentOutside()
{
    MNE_COMPARE(map_color(Colormap::Viridis, -0.25), Color::transparent());
    MNE_COMPARE(map_color(Colormap::Viridis, 1.25), Color::transparent());
    MNE_COMPARE(map_color(Colormap::ViridisR, -0.25), Color::transparent());
    MNE_COMPARE(map_color(Colormap::Viridis, 0.0), map_color(Colormap::ViridisR, 1.0));
    MNE_COMPARE(map_color(Colormap::Viridis, 1.0), map_color(Colormap::ViridisR, 0.0));
}

//=============================================================================================================

void TestVizColormapPython::testStopsSpanTheMap()
{
    const std::vector<Color> stops = colormap_stops("RdBu_r", 5);
    MNE_COMPARE(stops.size(), std::size_t(5));
    MNE_COMPARE(stops.front(), map_color("RdBu_r", 0.0));
    MNE_COMPARE(stops[2], map_color("RdBu_r", 0.5));
    MNE_COMPARE(stops.back(), map_color("RdBu_r", 1.0));
    MNE_COMPARE(colormap_stops("hot", 1).size(), std::size_t(2));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestVizColormapPython, MNE_TEST(testMapsGiveMatplotlibColours), MNE_TEST(testEveryMapHasOneName), MNE_TEST(testViridisIsTransparentOutside),
              MNE_TEST(testStopsSpanTheMap))
