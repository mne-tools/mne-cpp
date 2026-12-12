//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     colormap.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     March 2013
 * @brief    Definition of the colour maps.
 *
 * The maps of matplotlib are its tables of 256 colours (detail/colormap_tables.h), interpolated linearly; for the others
 * (MNE-C's) each channel is a piecewise linear function of the value, scaled to 0-255 and rounded down.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "colormap.h"
#include "detail/colormap_tables.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

// f(x) = m * x + n scaled to 0-255 and rounded down
int slope(double x, double m, double n)
{
    return static_cast<int>(std::floor((m * x + n) * 255));
}

constexpr int kFull = 255;

// Channels wrap to 8 bits like qRgb
Color rgb(int r, int g, int b)
{
    return {static_cast<std::uint8_t>(r & 0xff), static_cast<std::uint8_t>(g & 0xff), static_cast<std::uint8_t>(b & 0xff)};
}

Color hotNegative1(double x)
{
    const int r = x < 0.2188 ? 0 : x < 0.5781 ? slope(x, 2.7832, -0.6090)
                                              : kFull;
    const int g = x < 0.5781 ? 0 : x < 0.8125 ? slope(x, 4.2662, -2.4663)
                                              : kFull;
    const int b = x < 0.8125 ? 0 : slope(x, 5.3333, -4.3333);
    return rgb(r, g, b);
}

Color hotNegative2(double x)
{
    const int r = x < 0.5625 ? 0 : x < 0.8438 ? slope(x, 3.5549, -1.9996)
                                              : kFull;
    const int g = x < 0.8438 ? 0 : x < 0.9531 ? slope(x, 9.1491, -7.72)
                                              : kFull;
    const int b = x < 0.9531 ? 0 : slope(x, 21.3220, -20.3220);
    return rgb(r, g, b);
}

Color redBlue(double x)
{
    const int r = x < 0 ? slope(x, 1, 1) : kFull;
    const int g = x < 0 ? slope(x, 1, 1) : slope(x, -1, 1);
    const int b = x < 0 ? kFull : slope(x, -1, 1);
    return rgb(r, g, b);
}

// The colour of a matplotlib table at x: colour k at k / 255, linear in between, so that the map is continuous (a value
// that moves a little changes its colour a little); matplotlib's colour, at min(int(256 x), 255), is always one of the two
// x lies between. Outside [0, 1] the colour of the nearer end.
Color table_color(const std::array<std::uint32_t, 256>& table, double x)
{
    if (std::isnan(x)) {
        return Color::transparent();
    }
    const double position = std::clamp(x, 0.0, 1.0) * 255.0;
    const std::size_t index = std::min<std::size_t>(static_cast<std::size_t>(position), 254);
    // The blend is in 16-bit fixed point, so that every platform rounds a channel the same way (a fused multiply-add
    // in floating point rounds half-way colours differently)
    const auto weight = static_cast<std::int64_t>(std::lround((position - static_cast<double>(index)) * 65536.0));
    const auto channel = [&table, index, weight](int shift) {
        const auto low = static_cast<std::int64_t>((table[index] >> shift) & 0xffu);
        const auto high = static_cast<std::int64_t>((table[index + 1] >> shift) & 0xffu);
        return static_cast<std::uint8_t>((low * 65536 + (high - low) * weight + 32768) >> 16);
    };
    return {channel(16), channel(8), channel(0)};
}

// Viridis and viridis_r are transparent outside [0, 1]
Color viridis(double x, bool reversed)
{
    if (!(x >= 0.0 && x <= 1.0)) {
        return Color::transparent();
    }
    return table_color(detail::kViridis, reversed ? 1.0 - x : x);
}

struct Named
{
    Colormap map;
    std::string_view name;
};

// Every map by name, those of MNE-Python's figures first, then the other maps of matplotlib and those of MNE-CPP: the
// order of colormap_names()
constexpr std::array<Named, 18> kNames = {{{Colormap::Hot, "hot"},
                                           {Colormap::Mne, "mne"},
                                           {Colormap::RdBuR, "RdBu_r"},
                                           {Colormap::Coolwarm, "coolwarm"},
                                           {Colormap::Viridis, "viridis"},
                                           {Colormap::Magma, "magma"},
                                           {Colormap::Inferno, "inferno"},
                                           {Colormap::Plasma, "plasma"},
                                           {Colormap::Cividis, "cividis"},
                                           {Colormap::Reds, "Reds"},
                                           {Colormap::Blues, "Blues"},
                                           {Colormap::Jet, "jet"},
                                           {Colormap::Bone, "bone"},
                                           {Colormap::Cool, "cool"},
                                           {Colormap::ViridisR, "viridis_r"},
                                           {Colormap::RedBlue, "red_blue"},
                                           {Colormap::HotNegative1, "hot_negative_1"},
                                           {Colormap::HotNegative2, "hot_negative_2"}}};

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

const std::vector<std::string>& mne::viz::colormap_names()
{
    static const std::vector<std::string> names = [] {
        std::vector<std::string> list;
        list.reserve(kNames.size());
        for (const Named& named : kNames) {
            list.emplace_back(named.name);
        }
        return list;
    }();
    return names;
}

//=============================================================================================================

std::optional<Colormap> mne::viz::colormap_from_name(std::string_view name)
{
    const auto found = std::ranges::find(kNames, name, &Named::name);
    if (found == kNames.end()) {
        return std::nullopt;
    }
    return found->map;
}

//=============================================================================================================

std::string_view mne::viz::colormap_name(Colormap map)
{
    const auto found = std::ranges::find(kNames, map, &Named::map);
    return found == kNames.end() ? std::string_view("jet") : found->name;
}

//=============================================================================================================

std::vector<Color> mne::viz::colormap_stops(std::string_view name, int count)
{
    const int n = std::max(count, 2);
    std::vector<Color> colors;
    colors.reserve(static_cast<std::size_t>(n));
    for (int i = 0; i < n; ++i) {
        colors.push_back(map_color(name, static_cast<double>(i) / (n - 1)));
    }
    return colors;
}

//=============================================================================================================

Color mne::viz::map_color(Colormap map, double value)
{
    switch (map) {
        case Colormap::Hot:
            return table_color(detail::kHot, value);
        case Colormap::HotNegative1:
            return hotNegative1(value);
        case Colormap::HotNegative2:
            return hotNegative2(value);
        case Colormap::Bone:
            return table_color(detail::kBone, value);
        case Colormap::RedBlue:
            return redBlue(value);
        case Colormap::Cool:
            return table_color(detail::kCool, value);
        case Colormap::Viridis:
            return viridis(value, false);
        case Colormap::ViridisR:
            return viridis(value, true);
        case Colormap::Mne:
            return table_color(detail::kMne, value);
        case Colormap::RdBuR:
            return table_color(detail::kRdBuR, value);
        case Colormap::Coolwarm:
            return table_color(detail::kCoolwarm, value);
        case Colormap::Magma:
            return table_color(detail::kMagma, value);
        case Colormap::Inferno:
            return table_color(detail::kInferno, value);
        case Colormap::Plasma:
            return table_color(detail::kPlasma, value);
        case Colormap::Cividis:
            return table_color(detail::kCividis, value);
        case Colormap::Reds:
            return table_color(detail::kReds, value);
        case Colormap::Blues:
            return table_color(detail::kBlues, value);
        default:
            return table_color(detail::kJet, value);
    }
}

//=============================================================================================================

Color mne::viz::map_color(std::string_view name, double value)
{
    const Colormap map = colormap_from_name(name).value_or(Colormap::Jet);
    // RedBlue spans [-1, 1]
    return map_color(map, map == Colormap::RedBlue ? 2.0 * value - 1.0 : value);
}

//=============================================================================================================

Color mne::viz::color_from_hsl(double hue, double saturation, double lightness, double alpha)
{
    const double h = (hue - std::floor(hue)) * 6.0;
    const double s = std::clamp(saturation, 0.0, 1.0);
    const double l = std::clamp(lightness, 0.0, 1.0);
    const double chroma = (1.0 - std::abs(2.0 * l - 1.0)) * s;
    const double x = chroma * (1.0 - std::abs(std::fmod(h, 2.0) - 1.0));
    const double m = l - chroma / 2.0;
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
    if (h < 1.0) {
        r = chroma;
        g = x;
    } else if (h < 2.0) {
        r = x;
        g = chroma;
    } else if (h < 3.0) {
        g = chroma;
        b = x;
    } else if (h < 4.0) {
        g = x;
        b = chroma;
    } else if (h < 5.0) {
        r = x;
        b = chroma;
    } else {
        r = chroma;
        b = x;
    }
    auto byte = [](double v) {
        return static_cast<std::uint8_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
    };
    return {byte(r + m), byte(g + m), byte(b + m), byte(alpha)};
}

//=============================================================================================================

Color mne::viz::darker(Color color, int factor)
{
    if (factor <= 100) {
        return color;
    }
    // Hue and saturation stay, so scaling the value scales every channel alike
    auto scale = [factor](std::uint8_t v) {
        return static_cast<std::uint8_t>(std::lround(static_cast<double>(v) * 100.0 / factor));
    };
    return {scale(color.r), scale(color.g), scale(color.b), color.a};
}
