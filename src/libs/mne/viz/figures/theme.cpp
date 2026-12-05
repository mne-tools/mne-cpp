//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     theme.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of the Theme.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "theme.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Theme Theme::light()
{
    return Theme{};
}

//=============================================================================================================

Theme Theme::dark()
{
    Theme theme;
    theme.name = "Recording Dark";
    theme.is_dark = true;
    theme.background = Color{11, 15, 20};
    theme.surface = Color{20, 26, 33};
    theme.surface_sunken = Color{16, 21, 27};
    theme.surface_raised = Color{28, 35, 44};
    theme.chrome = Color{17, 22, 28};
    theme.scrim = Color{0, 0, 0, 140};
    theme.field = Color{15, 20, 26};
    theme.field_border = Color{58, 70, 84};
    theme.hover = Color{200, 220, 245, 16};
    theme.pressed = Color{200, 220, 245, 30};
    theme.border = Color{38, 47, 58};
    theme.border_strong = Color{62, 75, 90};
    theme.separator = Color{31, 39, 48};
    theme.text = Color{218, 226, 234};
    theme.muted_text = Color{150, 163, 178};
    theme.subtle_text = Color{105, 118, 133};
    theme.accent = Color{20, 94, 180};
    theme.accent_hover = Color{44, 116, 200};
    theme.accent_pressed = Color{14, 84, 168};
    theme.accent_text = Color{236, 242, 250};
    theme.accent_foreground = Color{110, 168, 236};
    theme.accent_subtle = Color{22, 46, 74};
    theme.positive = Color{141, 198, 63};
    theme.warning = Color{232, 176, 74};
    theme.negative = Color{240, 119, 108};
    theme.info = Color{104, 180, 224};
    theme.alarm_high = Color{200, 48, 40};
    theme.alarm_medium = Color{242, 181, 48};
    theme.alarm_low = Color{43, 179, 188};
    theme.alarm_high_text = Color{250, 240, 238};
    theme.alarm_medium_text = Color{38, 26, 0};
    theme.alarm_low_text = Color{6, 30, 33};
    theme.selection = Color{24, 56, 78};
    theme.focus_ring = Color{120, 205, 235};
    theme.recording = Color{229, 72, 61};
    theme.shadow_raised = ThemeShadow{{0, 0, 0, 90}, 1.0, 4.0};
    theme.shadow_overlay = ThemeShadow{{0, 0, 0, 120}, 6.0, 18.0};
    theme.shadow_modal = ThemeShadow{{0, 0, 0, 150}, 12.0, 32.0};
    return theme;
}

//=============================================================================================================

Font Theme::font(double pixel_size, bool bold) const
{
    Font result;
    result.family = font_family;
    result.pixel_size = pixel_size;
    result.bold = bold;
    return result;
}

//=============================================================================================================

Font Theme::mono_font(double pixel_size) const
{
    Font result;
    result.family = mono_font_family.empty() ? std::string("monospace") : mono_font_family;
    result.pixel_size = pixel_size;
    return result;
}

//=============================================================================================================

ThemeShadow Theme::shadow(Elevation level) const
{
    switch (level) {
        case Elevation::Raised:
            return shadow_raised;
        case Elevation::Overlay:
            return shadow_overlay;
        case Elevation::Modal:
            return shadow_modal;
        case Elevation::Flat:
            break;
    }
    return ThemeShadow{};
}

//=============================================================================================================

Color Theme::trace_color(TraceType type) const
{
    // Luminances between 0.13 and 0.30: at least 3:1 against white and against the dark surfaces
    switch (type) {
        case TraceType::MEGMagnetometer:
            return Color{30, 150, 150};
        case TraceType::MEGGradiometer:
            return Color{58, 118, 200};
        case TraceType::EEG:
            return Color{214, 108, 40};
        case TraceType::EOG:
            return Color{138, 100, 214};
        case TraceType::ECG:
            return Color{214, 72, 110};
        case TraceType::EMG:
            return Color{150, 140, 30};
        case TraceType::Stimulus:
            return Color{120, 130, 145};
        case TraceType::Misc:
            return Color{110, 125, 140};
        case TraceType::HbO:
            return Color{216, 60, 50};
        case TraceType::HbR:
            return Color{50, 110, 220};
    }
    return text;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

double mne::viz::relative_luminance(Color color)
{
    const auto linear = [](std::uint8_t channel) {
        const double c = channel / 255.0;
        return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.r) + 0.7152 * linear(color.g) + 0.0722 * linear(color.b);
}

//=============================================================================================================

double mne::viz::contrast_ratio(Color foreground, Color background)
{
    const double a = relative_luminance(foreground);
    const double b = relative_luminance(background);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

//=============================================================================================================

Color mne::viz::blend_over(Color base, Color overlay)
{
    const double a = overlay.a / 255.0;
    const auto mix = [a](std::uint8_t below, std::uint8_t above) {
        return static_cast<std::uint8_t>(std::lround(below + (above - below) * a));
    };
    return Color{mix(base.r, overlay.r), mix(base.g, overlay.g), mix(base.b, overlay.b), 255};
}
