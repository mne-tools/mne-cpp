//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     theme.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Theme: the design tokens (colours, type, metrics, elevation, motion) of the toolkit-free views of all backends.
 */

#ifndef VIZ_THEME_H
#define VIZ_THEME_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../viz_global.h"
#include "style.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

//=============================================================================================================
/**
 * @brief Shadow of a raised surface: a soft blur below its outline.
 *
 * @since 3.0.0
 */
struct ThemeShadow
{
    Color color = Color::transparent(); /**< Colour at the outline; it fades out over the blur. */
    double offset_y = 0.0;              /**< Downward offset of the shadow. */
    double blur = 0.0;                  /**< Width over which the shadow fades out; 0 for no shadow. */
};

//=============================================================================================================
/**
 * @brief The interactive colour of the Clinical Calm themes: the hue of an application's icon.
 *
 * @since 3.0.0
 */
enum class ThemeAccent
{
    Blue,    /**< MNE blue with brand ice and lime, the colours of MNE Scan and of the toolkit-free views. */
    Magenta, /**< The colours of the MNE Analyze icon: Pantone 218 C to 222 C and Rubine Red, with 347 C green. */
    Green,   /**< The green of the MNE Browse icon (88, 186, 71), darkened to a text-safe accent. @since 3.0.0 */
    Violet,  /**< The violet of the MNE Anonymize icon (94, 53, 177) with its lavender (168, 136, 230). @since 3.0.0 */
    Gold,    /**< The gold of the MNE Inspect icon (219, 170, 0), darkened to a text-safe ochre in the Light theme. @since 3.0.0 */
    Teal,    /**< The teal of the MNE Digitize icon (0, 122, 116) with its light teal (64, 184, 170), greener than the low-priority alarm teal. @since 3.0.0 */
    Logo     /**< The colours of the MNE-CPP logo, of MNE Launcher's window: the dark blue-teal of the wordmark (3, 48, 69) brightened to a text-safe accent (0, 100, 140), the sky blue (28, 172, 227) and green (89, 186, 72) of the brain for the brand waves, the halo and lime. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief The look of toolkit-free views: the "Clinical Calm" design tokens of MNE Scan and MNE Analyze.
 *
 * One interactive accent (MNE blue), brand ice for selection and focus, lime for ready and good signal quality,
 * cool neutral greys and alarm colours after IEC 60601-1-8 (red high, amber medium, teal low). Light (light(), the
 * default) and Dark (dark(), for dim MEG and MR rooms) share hues and metrics; every application calls its themes Light
 * and Dark and keeps the accent of its icon (ThemeAccent). All lengths are in logical units on a 4 px grid. Backends draw the same Theme, so a panel looks alike in every window.
 *
 * @since 3.0.0
 */
struct VIZSHARED_EXPORT Theme
{
    /** Kinds of traces with their own colour, readable on the surfaces of both themes. */
    enum class TraceType
    {
        MEGMagnetometer, /**< MEG magnetometers. */
        MEGGradiometer,  /**< MEG planar gradiometers. */
        EEG,             /**< EEG electrodes. */
        EOG,             /**< Electro-oculogram. */
        ECG,             /**< Electrocardiogram. */
        EMG,             /**< Electromyogram. */
        Stimulus,        /**< Trigger and stimulus channels. */
        Misc,            /**< Anything else. */
        HbO,             /**< fNIRS oxygenated haemoglobin. */
        HbR              /**< fNIRS deoxygenated haemoglobin. */
    };

    /** Raised levels of surfaces, each with its shadow. */
    enum class Elevation
    {
        Flat,    /**< On the canvas: tiles, cards. */
        Raised,  /**< Floating controls, menus. */
        Overlay, /**< Popovers, toasts, the palette. */
        Modal    /**< Dialogs over a dimmed window. */
    };

    std::string name = "Light"; /**< Name shown in menus and the status bar: "Light" or "Dark". */
    bool is_dark = false;       /**< Whether the surfaces are dark. */

    // Surfaces
    Color background{236, 240, 244};     /**< Behind everything: the canvas between tiles. */
    Color surface{255, 255, 255};        /**< Cards, tiles and panels. */
    Color surface_sunken{245, 247, 250}; /**< Wells inside surfaces: tile headers, rails, tracks. */
    Color surface_raised{255, 255, 255}; /**< Menus, popovers, toasts and dialogs. */
    Color chrome{255, 255, 255};         /**< Top bar and status bar. */
    Color scrim{12, 22, 36, 92};         /**< Dims the window behind a modal dialog. */
    Color field{255, 255, 255};          /**< Fill of text fields, steppers and other controls. */
    Color field_border{196, 204, 214};   /**< Outline of controls. */
    Color hover{16, 40, 72, 14};         /**< Laid over a hovered element. */
    Color pressed{16, 40, 72, 28};       /**< Laid over a pressed element. */

    // Lines
    Color border{218, 224, 231};        /**< Outline of cards and tiles. */
    Color border_strong{190, 199, 210}; /**< Outline that must be seen, e.g. of a tile being dragged. */
    Color separator{232, 236, 241};     /**< Hairlines between rows. */

    // Text
    Color text{20, 32, 46};           /**< Labels and values. */
    Color muted_text{84, 97, 114};    /**< Section titles, units and secondary text. */
    Color subtle_text{126, 138, 153}; /**< Hints, placeholders and disabled labels; not for essential text. */

    // Accent: MNE blue, the one interactive colour
    Color accent{1, 76, 163};            /**< Fill of primary buttons, checked switches and the selection. */
    Color accent_hover{40, 104, 177};    /**< Accent under the pointer. */
    Color accent_pressed{14, 84, 168};   /**< Accent while pressed. */
    Color accent_text{255, 255, 255};    /**< Text on the accent colour. */
    Color accent_foreground{1, 76, 163}; /**< Accent-coloured text and icons on surfaces. */
    Color accent_subtle{230, 238, 248};  /**< Tint behind selected rows, active tabs and chips. */

    // Brand
    Color ice{168, 227, 245};       /**< Brand waves, selection tint and the focus halo. */
    Color lime{141, 198, 63};       /**< Ready, healthy, good signal quality. */
    Color lime_light{160, 207, 90}; /**< Lighter lime, e.g. for fills behind lime outlines. */

    // Semantic colours, text-safe on surfaces
    Color positive{46, 122, 22}; /**< Success, e.g. "Ready". */
    Color warning{150, 86, 0};   /**< Needs attention. */
    Color negative{194, 40, 29}; /**< Failure. */
    Color info{11, 104, 153};    /**< Neutral information. */

    // Alarms after IEC 60601-1-8; colour is never the only cue (shape and text)
    Color alarm_high{212, 38, 28};        /**< High priority: red. */
    Color alarm_medium{240, 165, 0};      /**< Medium priority: amber. */
    Color alarm_low{15, 118, 128};        /**< Low priority: teal, distinct from ice. */
    Color alarm_high_text{255, 255, 255}; /**< Text on alarm_high. */
    Color alarm_medium_text{38, 26, 0};   /**< Text on alarm_medium. */
    Color alarm_low_text{255, 255, 255};  /**< Text on alarm_low. */

    // Selection and focus
    Color selection{221, 242, 250};  /**< Fill of selected rows and ranges (ice tint). */
    Color focus_ring{120, 205, 235}; /**< Halo around the focused control (ice). */
    Color recording{212, 38, 28};    /**< The record control while recording. */

    // Shadows of the elevation levels
    ThemeShadow shadow_raised{{16, 32, 56, 26}, 1.0, 4.0};   /**< Shadow of Elevation::Raised. */
    ThemeShadow shadow_overlay{{16, 32, 56, 34}, 6.0, 18.0}; /**< Shadow of Elevation::Overlay. */
    ThemeShadow shadow_modal{{16, 32, 56, 46}, 12.0, 32.0};  /**< Shadow of Elevation::Modal. */

    // Typography: Source Sans 3 and Source Code Pro (tabular numbers)
    std::string font_family = "Source Sans 3";        /**< Font family of text; empty for the backend's default. */
    std::string mono_font_family = "Source Code Pro"; /**< Font family of numbers and codes; empty for monospace. */
    double caption_font_size = 11.0;                  /**< Captions, badges, axis labels. */
    double font_size = 13.0;                          /**< Body: labels and values. */
    double label_font_size = 13.0;                    /**< Semibold labels of buttons and tabs. */
    double title_font_size = 16.0;                    /**< Titles of panels and dialogs. */
    double display_font_size = 24.0;                  /**< Large numbers and welcome headings. */
    double small_font_size = 11.5;                    /**< Section titles and status chips. */

    // Metrics: 4 px grid
    double grid = 4.0;             /**< Base unit of all spacing. */
    double padding = 16.0;         /**< Margin around the content and inside cards. */
    double spacing = 8.0;          /**< Gap between related elements. */
    double corner_radius = 8.0;    /**< Corner radius of cards. */
    double radius_small = 4.0;     /**< Corner radius of chips and small controls. */
    double radius_medium = 6.0;    /**< Corner radius of controls and tiles. */
    double radius_large = 12.0;    /**< Corner radius of dialogs, popovers and the palette. */
    double row_height = 40.0;      /**< Height of one row of a card. */
    double control_height = 28.0;  /**< Height of controls in a row. */
    double editor_width = 200.0;   /**< Preferred width of the editors on the right of rows. */
    double icon_size = 16.0;       /**< Icons in buttons and rows. */
    double icon_size_small = 14.0; /**< Icons in chips and dense rows. */
    double icon_size_large = 20.0; /**< Icons of the rail and empty states. */
    double icon_stroke = 1.6;      /**< Stroke width of icons at icon_size. */

    // Motion
    int motion_fast_ms = 120;   /**< Hover and press feedback. */
    int motion_normal_ms = 200; /**< Panels, toasts and menus opening. */
    int motion_slow_ms = 320;   /**< Larger layout transitions. */

    //=========================================================================================================
    /**
     * @param[in] accent  The interactive colour; MNE blue by default.
     *
     * @return Light, the default theme: white surfaces on a cool grey canvas; with ThemeAccent::Magenta the same
     *         surfaces faintly warmed towards the magenta of MNE Analyze, with ThemeAccent::Green faintly tinted
     *         towards the green of MNE Browse, with ThemeAccent::Violet towards the violet of MNE Anonymize.
     *
     * @since 3.0.0
     */
    static Theme light(ThemeAccent accent = ThemeAccent::Blue);

    //=========================================================================================================
    /**
     * @return Dark: the hues of Light on low-glare dark surfaces for dim MEG and MR rooms; no pure white text; with
     *         ThemeAccent::Magenta on plum-tinted surfaces, with ThemeAccent::Green on green-tinted ones, with
     *         ThemeAccent::Violet on violet-tinted ones.
     *
     * @param[in] accent  The interactive colour; MNE blue by default.
     *
     * @since 3.0.0
     */
    static Theme dark(ThemeAccent accent = ThemeAccent::Blue);

    //=========================================================================================================
    /**
     * @param[in] pixel_size    Pixel size of the font.
     * @param[in] bold          Whether the font is bold.
     *
     * @return A font of the theme's family.
     *
     * @since 3.0.0
     */
    Font font(double pixel_size, bool bold = false) const;

    //=========================================================================================================
    /**
     * @param[in] pixel_size    Pixel size of the font.
     *
     * @return A font of the theme's monospace family.
     *
     * @since 3.0.0
     */
    Font mono_font(double pixel_size) const;

    //=========================================================================================================
    /**
     * @param[in] steps     Number of grid units.
     *
     * @return The length of @p steps grid units (4 px each).
     *
     * @since 3.0.0
     */
    double space(int steps) const
    {
        return grid * steps;
    }

    //=========================================================================================================
    /**
     * @param[in] level     The elevation.
     *
     * @return The shadow of surfaces at @p level; none for Elevation::Flat.
     *
     * @since 3.0.0
     */
    ThemeShadow shadow(Elevation level) const;

    //=========================================================================================================
    /**
     * @param[in] type  The kind of trace.
     *
     * @return The colour of traces of @p type, readable on the surfaces of this theme.
     *
     * @since 3.0.0
     */
    Color trace_color(TraceType type) const;
};

//=============================================================================================================
/**
 * Relative luminance of a colour after WCAG 2.1, ignoring its opacity.
 *
 * @param[in] color     An sRGB colour.
 *
 * @return The luminance, 0 (black) to 1 (white).
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT double relative_luminance(Color color);

//=============================================================================================================
/**
 * Contrast ratio of two colours after WCAG 2.1 (4.5:1 is level AA for body text, 3:1 for large text and graphics).
 *
 * @param[in] foreground    The colour of text or a graphic.
 * @param[in] background    The colour behind it.
 *
 * @return The ratio, 1 to 21.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT double contrast_ratio(Color foreground, Color background);

//=============================================================================================================
/**
 * Lays one colour over another.
 *
 * @param[in] base      The opaque colour below.
 * @param[in] overlay   The colour on top, with its opacity.
 *
 * @return The opaque result.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT Color blend_over(Color base, Color overlay);

//=============================================================================================================
/**
 * @param[in] color     A colour.
 * @param[in] alpha     The new opacity, 0 to 255.
 *
 * @return @p color with opacity @p alpha.
 *
 * @since 3.0.0
 */
constexpr Color with_alpha(Color color, std::uint8_t alpha)
{
    return Color{color.r, color.g, color.b, alpha};
}

} // namespace mne::viz

#endif // VIZ_THEME_H
