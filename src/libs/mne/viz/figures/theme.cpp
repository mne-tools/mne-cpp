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

Theme Theme::light(ThemeAccent accent)
{
    Theme theme;
    if (accent == ThemeAccent::Magenta) {
        // Pantone Rubine Red C (5.7:1 on white) is the accent, 219 C its hover, 220 C pressed, 218 C the brand
        // waves and the focus halo; 347 C green replaces lime. The greys lean a little towards the magenta.
        theme.background = Color{240, 237, 242};
        theme.surface_sunken = Color{247, 244, 248};
        theme.border = Color{224, 218, 227};
        theme.border_strong = Color{196, 186, 201};
        theme.separator = Color{236, 231, 238};
        theme.field_border = Color{201, 191, 206};
        theme.hover = Color{80, 16, 56, 14};
        theme.pressed = Color{80, 16, 56, 28};
        theme.text = Color{34, 24, 38};
        theme.muted_text = Color{98, 84, 104};
        theme.subtle_text = Color{140, 126, 146};
        theme.accent = Color{206, 0, 88};
        theme.accent_hover = Color{218, 24, 132};
        theme.accent_pressed = Color{165, 0, 80};
        theme.accent_foreground = Color{190, 0, 84};
        theme.accent_subtle = Color{252, 233, 242};
        theme.ice = Color{232, 111, 184};
        theme.lime = Color{0, 154, 68};
        theme.lime_light = Color{70, 186, 118};
        theme.positive = Color{0, 122, 54};
        theme.selection = Color{251, 226, 239};
        theme.focus_ring = Color{232, 111, 184};
        theme.shadow_raised = ThemeShadow{{48, 16, 40, 24}, 1.0, 4.0};
        theme.shadow_overlay = ThemeShadow{{48, 16, 40, 32}, 6.0, 18.0};
        theme.shadow_modal = ThemeShadow{{48, 16, 40, 44}, 12.0, 32.0};
    } else if (accent == ThemeAccent::Green) {
        // The icon's green (88, 186, 71) is the brand waves and the halo; darkened to 5.7:1 on white it is the accent.
        // The greys lean a little towards the green.
        theme.background = Color{236, 241, 237};
        theme.surface_sunken = Color{245, 248, 245};
        theme.border = Color{217, 225, 219};
        theme.border_strong = Color{189, 201, 192};
        theme.separator = Color{231, 237, 232};
        theme.field_border = Color{195, 206, 198};
        theme.hover = Color{16, 56, 24, 14};
        theme.pressed = Color{16, 56, 24, 28};
        theme.text = Color{20, 34, 24};
        theme.muted_text = Color{82, 99, 87};
        theme.subtle_text = Color{124, 140, 129};
        theme.accent = Color{33, 118, 44};
        theme.accent_hover = Color{48, 138, 58};
        theme.accent_pressed = Color{26, 100, 36};
        theme.accent_foreground = Color{33, 118, 44};
        theme.accent_subtle = Color{229, 243, 226};
        theme.ice = Color{88, 186, 71};
        theme.selection = Color{226, 242, 222};
        theme.focus_ring = Color{120, 200, 105};
        theme.shadow_raised = ThemeShadow{{16, 48, 24, 24}, 1.0, 4.0};
        theme.shadow_overlay = ThemeShadow{{16, 48, 24, 32}, 6.0, 18.0};
        theme.shadow_modal = ThemeShadow{{16, 48, 24, 44}, 12.0, 32.0};
    } else if (accent == ThemeAccent::Violet) {
        // The icon's violet (8.3:1 on white) is the accent, its lavender the brand waves and the halo. The greys
        // lean a little towards the violet.
        theme.background = Color{238, 237, 244};
        theme.surface_sunken = Color{246, 245, 250};
        theme.border = Color{222, 220, 231};
        theme.border_strong = Color{194, 190, 208};
        theme.separator = Color{234, 232, 240};
        theme.field_border = Color{199, 195, 212};
        theme.hover = Color{40, 20, 80, 14};
        theme.pressed = Color{40, 20, 80, 28};
        theme.text = Color{26, 24, 42};
        theme.muted_text = Color{90, 86, 110};
        theme.subtle_text = Color{132, 128, 150};
        theme.accent = Color{94, 53, 177};
        theme.accent_hover = Color{113, 72, 196};
        theme.accent_pressed = Color{78, 40, 156};
        theme.accent_foreground = Color{94, 53, 177};
        theme.accent_subtle = Color{240, 235, 250};
        theme.ice = Color{168, 136, 230};
        theme.selection = Color{236, 230, 251};
        theme.focus_ring = Color{168, 136, 230};
        theme.shadow_raised = ThemeShadow{{32, 16, 64, 24}, 1.0, 4.0};
        theme.shadow_overlay = ThemeShadow{{32, 16, 64, 32}, 6.0, 18.0};
        theme.shadow_modal = ThemeShadow{{32, 16, 64, 44}, 12.0, 32.0};
    } else if (accent == ThemeAccent::Gold) {
        // The icon's gold (2.2:1 on white) is the brand waves and the halo; darkened to an ochre of 5.7:1 on white it
        // is the accent. The greys lean a little towards the gold.
        theme.background = Color{242, 240, 233};
        theme.surface_sunken = Color{248, 247, 242};
        theme.border = Color{228, 224, 212};
        theme.border_strong = Color{202, 195, 179};
        theme.separator = Color{237, 234, 225};
        theme.field_border = Color{206, 199, 183};
        theme.hover = Color{64, 48, 0, 14};
        theme.pressed = Color{64, 48, 0, 28};
        theme.text = Color{36, 32, 22};
        theme.muted_text = Color{100, 94, 78};
        theme.subtle_text = Color{142, 136, 118};
        theme.accent = Color{133, 96, 0};
        theme.accent_hover = Color{150, 110, 0};
        theme.accent_pressed = Color{112, 80, 0};
        theme.accent_foreground = Color{133, 96, 0};
        theme.accent_subtle = Color{252, 245, 220};
        theme.ice = Color{219, 170, 0};
        theme.selection = Color{250, 239, 202};
        theme.focus_ring = Color{230, 190, 60};
        theme.shadow_raised = ThemeShadow{{48, 36, 8, 24}, 1.0, 4.0};
        theme.shadow_overlay = ThemeShadow{{48, 36, 8, 32}, 6.0, 18.0};
        theme.shadow_modal = ThemeShadow{{48, 36, 8, 44}, 12.0, 32.0};
    } else if (accent == ThemeAccent::Teal) {
        // The icon's teal (5.2:1 on white) is the accent, its light teal the brand waves and the halo; deeper and
        // greener than the low-priority alarm teal. The greys lean a little towards the teal.
        theme.background = Color{235, 241, 241};
        theme.surface_sunken = Color{244, 248, 248};
        theme.border = Color{215, 226, 226};
        theme.border_strong = Color{186, 202, 202};
        theme.separator = Color{229, 237, 237};
        theme.field_border = Color{192, 207, 207};
        theme.hover = Color{16, 56, 56, 14};
        theme.pressed = Color{16, 56, 56, 28};
        theme.text = Color{20, 34, 34};
        theme.muted_text = Color{80, 100, 100};
        theme.subtle_text = Color{122, 141, 141};
        theme.accent = Color{0, 122, 116};
        theme.accent_hover = Color{0, 139, 132};
        theme.accent_pressed = Color{0, 101, 96};
        theme.accent_foreground = Color{0, 116, 110};
        theme.accent_subtle = Color{224, 244, 243};
        theme.ice = Color{64, 184, 170};
        theme.selection = Color{220, 241, 239};
        theme.focus_ring = Color{64, 184, 170};
        theme.shadow_raised = ThemeShadow{{16, 48, 48, 24}, 1.0, 4.0};
        theme.shadow_overlay = ThemeShadow{{16, 48, 48, 32}, 6.0, 18.0};
        theme.shadow_modal = ThemeShadow{{16, 48, 48, 44}, 12.0, 32.0};
    } else if (accent == ThemeAccent::Logo) {
        // The wordmark's dark blue-teal brightened in its hue to an accent with white text on it (6.6:1) and as
        // text (7.1:1 on white); the brain's sky blue is the brand waves and the halo, its green the lime. The greys
        // lean a little towards the blue-teal.
        theme.background = Color{236, 240, 243};
        theme.surface_sunken = Color{245, 248, 250};
        theme.border = Color{216, 224, 229};
        theme.border_strong = Color{187, 199, 206};
        theme.separator = Color{229, 235, 239};
        theme.field_border = Color{192, 204, 211};
        theme.hover = Color{8, 40, 56, 14};
        theme.pressed = Color{8, 40, 56, 28};
        theme.text = Color{20, 30, 38};
        theme.muted_text = Color{82, 96, 106};
        theme.subtle_text = Color{124, 138, 148};
        theme.accent = Color{0, 100, 140};
        theme.accent_hover = Color{14, 116, 158};
        theme.accent_pressed = Color{0, 84, 118};
        theme.accent_foreground = Color{0, 96, 136};
        theme.accent_subtle = Color{226, 241, 248};
        theme.ice = Color{28, 172, 227};
        theme.lime = Color{89, 186, 72};
        theme.lime_light = Color{123, 194, 78};
        theme.selection = Color{220, 238, 247};
        theme.focus_ring = Color{28, 172, 227};
        theme.shadow_raised = ThemeShadow{{8, 32, 48, 24}, 1.0, 4.0};
        theme.shadow_overlay = ThemeShadow{{8, 32, 48, 32}, 6.0, 18.0};
        theme.shadow_modal = ThemeShadow{{8, 32, 48, 44}, 12.0, 32.0};
    }
    return theme;
}

//=============================================================================================================

Theme Theme::dark(ThemeAccent accent)
{
    Theme theme;
    theme.name = "Dark";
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
    theme.accent_hover = Color{34, 104, 190};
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
    if (accent == ThemeAccent::Magenta) {
        // The accent of the light theme of MNE Analyze on plum surfaces; 218 C is readable on them (5.8:1), 222 C tints the selection
        theme.background = Color{14, 11, 16};
        theme.surface = Color{25, 20, 28};
        theme.surface_sunken = Color{19, 15, 22};
        theme.surface_raised = Color{34, 28, 38};
        theme.chrome = Color{21, 17, 24};
        theme.field = Color{18, 14, 21};
        theme.field_border = Color{70, 58, 76};
        theme.hover = Color{245, 210, 232, 16};
        theme.pressed = Color{245, 210, 232, 30};
        theme.border = Color{46, 37, 51};
        theme.border_strong = Color{74, 61, 80};
        theme.separator = Color{38, 31, 42};
        theme.text = Color{234, 226, 237};
        theme.muted_text = Color{170, 156, 176};
        theme.subtle_text = Color{122, 109, 128};
        theme.accent = Color{206, 0, 88};
        theme.accent_hover = Color{218, 24, 132};
        theme.accent_pressed = Color{165, 0, 80};
        theme.accent_text = Color{255, 245, 250};
        theme.accent_foreground = Color{238, 128, 192};
        theme.accent_subtle = Color{62, 22, 44};
        theme.ice = Color{232, 111, 184};
        theme.lime = Color{46, 184, 108};
        theme.lime_light = Color{96, 204, 140};
        theme.positive = Color{86, 204, 136};
        theme.selection = Color{74, 26, 54};
        theme.focus_ring = Color{232, 111, 184};
    } else if (accent == ThemeAccent::Green) {
        // The accent of the light theme of MNE Browse on green-tinted surfaces; a light green is readable on them (9:1)
        theme.background = Color{11, 16, 13};
        theme.surface = Color{20, 28, 23};
        theme.surface_sunken = Color{16, 22, 18};
        theme.surface_raised = Color{28, 38, 31};
        theme.chrome = Color{17, 23, 19};
        theme.field = Color{15, 21, 17};
        theme.field_border = Color{58, 78, 64};
        theme.hover = Color{205, 240, 210, 16};
        theme.pressed = Color{205, 240, 210, 30};
        theme.border = Color{38, 51, 42};
        theme.border_strong = Color{62, 82, 68};
        theme.separator = Color{31, 42, 35};
        theme.text = Color{218, 232, 221};
        theme.muted_text = Color{152, 170, 157};
        theme.subtle_text = Color{106, 124, 111};
        theme.accent = Color{33, 118, 44};
        theme.accent_hover = Color{44, 134, 56};
        theme.accent_pressed = Color{26, 100, 36};
        theme.accent_text = Color{240, 250, 240};
        theme.accent_foreground = Color{126, 206, 110};
        theme.accent_subtle = Color{24, 54, 30};
        theme.ice = Color{88, 186, 71};
        theme.selection = Color{26, 60, 34};
        theme.focus_ring = Color{110, 200, 95};
    } else if (accent == ThemeAccent::Violet) {
        // The accent of the light theme of MNE Anonymize, a little lighter, on violet-tinted surfaces; the lavender is readable on them (7:1)
        theme.background = Color{13, 12, 18};
        theme.surface = Color{23, 21, 31};
        theme.surface_sunken = Color{18, 16, 24};
        theme.surface_raised = Color{32, 29, 42};
        theme.chrome = Color{19, 17, 26};
        theme.field = Color{16, 14, 22};
        theme.field_border = Color{64, 58, 82};
        theme.hover = Color{225, 215, 250, 16};
        theme.pressed = Color{225, 215, 250, 30};
        theme.border = Color{42, 38, 55};
        theme.border_strong = Color{68, 62, 88};
        theme.separator = Color{35, 32, 46};
        theme.text = Color{228, 225, 238};
        theme.muted_text = Color{162, 156, 182};
        theme.subtle_text = Color{114, 108, 134};
        theme.accent = Color{111, 72, 204};
        theme.accent_hover = Color{124, 86, 214};
        theme.accent_pressed = Color{92, 56, 176};
        theme.accent_text = Color{248, 245, 255};
        theme.accent_foreground = Color{184, 160, 245};
        theme.accent_subtle = Color{44, 34, 74};
        theme.ice = Color{168, 136, 230};
        theme.selection = Color{50, 38, 86};
        theme.focus_ring = Color{168, 136, 230};
    } else if (accent == ThemeAccent::Gold) {
        // The icon's gold itself fills the accent on warm dark surfaces, with dark text on it (8.3:1); a light gold
        // is readable on the surfaces (10:1)
        theme.background = Color{15, 14, 10};
        theme.surface = Color{27, 25, 19};
        theme.surface_sunken = Color{21, 19, 14};
        theme.surface_raised = Color{36, 33, 25};
        theme.chrome = Color{22, 20, 15};
        theme.field = Color{19, 17, 12};
        theme.field_border = Color{78, 72, 56};
        theme.hover = Color{250, 235, 200, 16};
        theme.pressed = Color{250, 235, 200, 30};
        theme.border = Color{50, 46, 36};
        theme.border_strong = Color{80, 74, 58};
        theme.separator = Color{41, 38, 29};
        theme.text = Color{236, 232, 220};
        theme.muted_text = Color{176, 168, 148};
        theme.subtle_text = Color{128, 121, 104};
        theme.accent = Color{219, 170, 0};
        theme.accent_hover = Color{232, 184, 20};
        theme.accent_pressed = Color{190, 146, 0};
        theme.accent_text = Color{30, 22, 0};
        theme.accent_foreground = Color{236, 196, 64};
        theme.accent_subtle = Color{60, 48, 12};
        theme.ice = Color{219, 170, 0};
        theme.selection = Color{68, 54, 16};
        theme.focus_ring = Color{236, 196, 64};
    } else if (accent == ThemeAccent::Teal) {
        // The accent of the light theme of MNE Digitize on teal-tinted surfaces; a light teal is readable on them (9:1)
        theme.background = Color{10, 16, 16};
        theme.surface = Color{19, 28, 28};
        theme.surface_sunken = Color{15, 22, 22};
        theme.surface_raised = Color{27, 38, 38};
        theme.chrome = Color{16, 23, 23};
        theme.field = Color{14, 21, 21};
        theme.field_border = Color{56, 78, 78};
        theme.hover = Color{200, 240, 238, 16};
        theme.pressed = Color{200, 240, 238, 30};
        theme.border = Color{36, 51, 51};
        theme.border_strong = Color{60, 82, 82};
        theme.separator = Color{30, 42, 42};
        theme.text = Color{216, 232, 231};
        theme.muted_text = Color{150, 170, 169};
        theme.subtle_text = Color{104, 124, 123};
        theme.accent = Color{0, 122, 116};
        theme.accent_hover = Color{0, 138, 131};
        theme.accent_pressed = Color{0, 103, 98};
        theme.accent_text = Color{238, 250, 250};
        theme.accent_foreground = Color{110, 212, 198};
        theme.accent_subtle = Color{16, 52, 54};
        theme.ice = Color{64, 184, 170};
        theme.selection = Color{18, 58, 60};
        theme.focus_ring = Color{100, 205, 196};
    } else if (accent == ThemeAccent::Logo) {
        // A lighter blue-teal of the wordmark's hue fills the accent on cool dark surfaces, with dark text on it
        // (5.6:1); a light sky blue is readable on the surfaces (9:1)
        theme.background = Color{10, 14, 17};
        theme.surface = Color{19, 25, 30};
        theme.surface_sunken = Color{15, 20, 24};
        theme.surface_raised = Color{27, 35, 41};
        theme.chrome = Color{16, 21, 25};
        theme.field = Color{14, 19, 23};
        theme.field_border = Color{56, 72, 82};
        theme.hover = Color{200, 230, 245, 16};
        theme.pressed = Color{200, 230, 245, 30};
        theme.border = Color{36, 46, 53};
        theme.border_strong = Color{60, 76, 86};
        theme.separator = Color{30, 38, 44};
        theme.text = Color{220, 230, 236};
        theme.muted_text = Color{152, 168, 178};
        theme.subtle_text = Color{106, 122, 132};
        theme.accent = Color{28, 150, 200};
        theme.accent_hover = Color{44, 164, 212};
        theme.accent_pressed = Color{20, 130, 176};
        theme.accent_text = Color{0, 20, 30};
        theme.accent_foreground = Color{110, 200, 240};
        theme.accent_subtle = Color{12, 46, 62};
        theme.ice = Color{28, 172, 227};
        theme.lime = Color{89, 186, 72};
        theme.lime_light = Color{123, 194, 78};
        theme.selection = Color{14, 52, 70};
        theme.focus_ring = Color{110, 200, 240};
    }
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
