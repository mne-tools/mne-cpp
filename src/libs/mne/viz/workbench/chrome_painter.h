//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     chrome_painter.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ChromePainter: draws the controls of the workbench (buttons, chips, switches, sliders, shadows) from the
 *           theme's tokens.
 */

#ifndef VIZ_CHROME_PAINTER_H
#define VIZ_CHROME_PAINTER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "icons.h"
#include <mne/viz/figures/display_list.h>
#include <mne/viz/figures/geometry.h>
#include <mne/viz/figures/style.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class Canvas;
class TextMetrics;

//=============================================================================================================
/**
 * @brief How urgent a status, a chip, a toast or an alarm is. Alarm priorities follow IEC 60601-1-8 and are shown by
 * colour, shape and text together.
 *
 * @since 3.0.0
 */
enum class StatusSeverity
{
    Neutral,     /**< No emphasis. */
    Info,        /**< Neutral information. */
    Positive,    /**< Ready, healthy, good. */
    Warning,     /**< Needs attention. */
    Negative,    /**< Failed. */
    AlarmLow,    /**< Low-priority alarm (teal, a circle). */
    AlarmMedium, /**< Medium-priority alarm (amber, a triangle). */
    AlarmHigh    /**< High-priority alarm (red, an octagon). */
};

//=============================================================================================================
/**
 * @param[in] theme     The theme.
 * @param[in] severity  A severity.
 *
 * @return The colour of @p severity: text-safe for the semantic levels, the alarm colours for alarms.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT Color severity_color(const Theme& theme, StatusSeverity severity);

//=============================================================================================================
/**
 * @param[in] severity  A severity.
 *
 * @return The icon whose shape shows @p severity without colour.
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT Icon severity_icon(StatusSeverity severity);

//=============================================================================================================
/**
 * @param[in] severity  A severity.
 *
 * @return Its name in snake case, e.g. "alarm_high".
 *
 * @since 3.0.0
 */
VIZSHARED_EXPORT std::string_view severity_name(StatusSeverity severity);

//=============================================================================================================
/**
 * @brief The interaction state of a control while it is drawn.
 *
 * @snippet ex_viz_workbench/mockups.cpp chrome_painter_usage
 *
 * @since 3.0.0
 */
struct ControlState
{
    bool hovered = false; /**< The pointer is over it. */
    bool pressed = false; /**< A button is held on it. */
    bool focused = false; /**< It has the keyboard focus (a halo is drawn). */
    bool enabled = true;  /**< It reacts to input. */
    bool active = false;  /**< It is on, selected or the current item. */
};

//=============================================================================================================
/**
 * @brief Emphasis of a button.
 *
 * @since 3.0.0
 */
enum class ButtonKind
{
    Primary,   /**< Filled with the accent: the one main action of a view. */
    Secondary, /**< Outlined on the surface. */
    Ghost,     /**< No outline until hovered: toolbars, headers. */
    Danger     /**< Filled red: destructive, safety-critical confirmations. */
};

//=============================================================================================================
/**
 * @brief An application icon prepared to be drawn as a rounded square, as the Dock of macOS shows icons.
 *
 * The icons of the MNE-CPP applications are white squares with a thin frame of their colour at the edge; clipped to
 * a rounded square their frame would be cut off at the corners. of() keeps the drawing inside the frame, and
 * ChromePainter::application_icon() draws the frame again along the rounded outline (as
 * scripts/packaging/make_macos_app_icon.py does for the Dock). An icon with transparent corners (it has its own
 * outline) is drawn as it is.
 *
 * @since 3.0.0
 */
struct VIZSHARED_EXPORT ApplicationIcon
{
    std::shared_ptr<const Image> artwork{}; /**< The drawing inside the frame, or the whole icon. */
    std::optional<Color> frame{};           /**< The colour of its frame; none without one. */
    double frame_width = 0.0;               /**< The width of the frame, a fraction of the side. */
    bool shaped = false;                    /**< Its corners are transparent: drawn as it is, not clipped. */

    /** @param[in] icon A square icon. @return It prepared for drawing; one without artwork for nullptr. @since 3.0.0 */
    [[nodiscard]] static ApplicationIcon of(std::shared_ptr<const Image> icon);
};

//=============================================================================================================
/**
 * @brief Draws the controls of the workbench from the theme's tokens, so every component looks alike: text with
 * elision, surfaces with elevation shadows, buttons, icon buttons, chips, key caps, switches, segmented controls,
 * sliders and focus halos.
 *
 * @snippet ex_viz_workbench/mockups.cpp chrome_painter_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT ChromePainter
{
public:
    //=========================================================================================================
    /**
     * Paints on a canvas.
     *
     * @param[in] canvas    The canvas; it outlives the painter.
     * @param[in] theme     The tokens; they outlive the painter.
     * @param[in] metrics   Metrics of the fonts the host draws with; they outlive the painter.
     *
     * @since 3.0.0
     */
    ChromePainter(Canvas& canvas, const Theme& theme, const TextMetrics& metrics);

    //=========================================================================================================
    /**
     * @return The canvas.
     *
     * @since 3.0.0
     */
    Canvas& canvas() const
    {
        return m_canvas;
    }

    //=========================================================================================================
    /**
     * @return The theme.
     *
     * @since 3.0.0
     */
    const Theme& theme() const
    {
        return m_theme;
    }

    //=========================================================================================================
    /**
     * @return The text metrics.
     *
     * @since 3.0.0
     */
    const TextMetrics& metrics() const
    {
        return m_metrics;
    }

    //=========================================================================================================
    /**
     * @param[in] font  A font.
     * @param[in] text  UTF-8 text.
     *
     * @return The advance of @p text.
     *
     * @since 3.0.0
     */
    double text_width(const Font& font, std::string_view text) const;

    //=========================================================================================================
    /**
     * @param[in] text      UTF-8 text.
     * @param[in] font      Its font.
     * @param[in] width     The room.
     *
     * @return @p text, shortened with an ellipsis to fit @p width.
     *
     * @since 3.0.0
     */
    std::string elided(std::string_view text, const Font& font, double width) const;

    //=========================================================================================================
    /**
     * Draws text, shortened with an ellipsis to fit the box.
     *
     * @param[in] box       The box.
     * @param[in] text      UTF-8 text.
     * @param[in] font      The font.
     * @param[in] color     The colour.
     * @param[in] align     Placement in @p box.
     *
     * @since 3.0.0
     */
    void text(const Rect& box, std::string_view text, const Font& font, Color color, Align align = Align::Left | Align::VCenter) const;

    //=========================================================================================================
    /**
     * Breaks text into lines at spaces so that each fits a width.
     *
     * @param[in] text          UTF-8 text.
     * @param[in] font          Its font.
     * @param[in] width         The width of a line.
     * @param[in] max_lines     Most lines; the last one is shortened with an ellipsis. 0 for no limit.
     *
     * @return The lines.
     *
     * @since 3.0.0
     */
    std::vector<std::string> wrapped(std::string_view text, const Font& font, double width, int max_lines = 0) const;

    //=========================================================================================================
    /**
     * Draws text broken into lines.
     *
     * @param[in] box           Rectangle of the first line's top left and of the width; the height is not limiting.
     * @param[in] text          UTF-8 text.
     * @param[in] font          The font.
     * @param[in] color         The colour.
     * @param[in] line_height   Distance between baselines.
     * @param[in] max_lines     Most lines, 0 for no limit.
     *
     * @return The height of the drawn lines.
     *
     * @since 3.0.0
     */
    double text_block(const Rect& box, std::string_view text, const Font& font, Color color, double line_height, int max_lines = 0) const;

    //=========================================================================================================
    /**
     * Draws a soft shadow below a rounded rectangle.
     *
     * @param[in] rect      The outline of the raised surface.
     * @param[in] radius    Its corner radius.
     * @param[in] shadow    The shadow.
     *
     * @since 3.0.0
     */
    void shadow(const Rect& rect, double radius, const ThemeShadow& shadow) const;

    //=========================================================================================================
    /**
     * Draws a surface: its shadow, fill and hairline outline.
     *
     * @param[in] rect          The outline.
     * @param[in] radius        Corner radius.
     * @param[in] fill          Fill colour.
     * @param[in] outline       Outline colour; transparent for none.
     * @param[in] elevation     Raised level, for the shadow.
     *
     * @since 3.0.0
     */
    void surface(const Rect& rect, double radius, Color fill, Color outline, Theme::Elevation elevation = Theme::Elevation::Flat) const;

    //=========================================================================================================
    /**
     * Draws the focus halo (ice) around a control.
     *
     * @param[in] rect      The control's outline.
     * @param[in] radius    Its corner radius.
     *
     * @since 3.0.0
     */
    void focus_ring(const Rect& rect, double radius) const;

    //=========================================================================================================
    /**
     * Draws an icon with the theme's stroke width.
     *
     * @param[in] icon      The icon.
     * @param[in] box       Its square.
     * @param[in] color     Its colour.
     *
     * @since 3.0.0
     */
    void icon(Icon icon, const Rect& box, Color color) const;

    //=========================================================================================================
    /**
     * Draws a square button with an icon, without outline until hovered.
     *
     * @param[in] rect      The button.
     * @param[in] icon      Its icon.
     * @param[in] state     Its state; active tints it with the accent.
     *
     * @since 3.0.0
     */
    void icon_button(const Rect& rect, Icon icon, const ControlState& state) const;

    //=========================================================================================================
    /**
     * @param[in] label     Text of a button.
     * @param[in] has_icon  Whether it shows an icon before the text.
     *
     * @return The width of a button showing them.
     *
     * @since 3.0.0
     */
    double button_width(std::string_view label, bool has_icon = false) const;

    //=========================================================================================================
    /**
     * Draws a button.
     *
     * @param[in] rect      The button.
     * @param[in] label     Its text.
     * @param[in] kind      Its emphasis.
     * @param[in] state     Its state.
     * @param[in] icon      An icon before the text, if any.
     *
     * @since 3.0.0
     */
    void button(const Rect& rect, std::string_view label, ButtonKind kind, const ControlState& state, std::optional<Icon> icon = std::nullopt) const;

    //=========================================================================================================
    /**
     * @param[in] label     Text of a chip.
     * @param[in] has_mark  Whether it shows a severity mark before the text.
     *
     * @return The width of the chip.
     *
     * @since 3.0.0
     */
    double chip_width(std::string_view label, bool has_mark = true) const;

    //=========================================================================================================
    /**
     * Draws a status chip: a tinted pill with a shape-coded mark and text in the severity's colour.
     *
     * @param[in] rect      The chip.
     * @param[in] label     Its text.
     * @param[in] severity  Its severity.
     * @param[in] has_mark  Whether the severity mark is drawn.
     *
     * @since 3.0.0
     */
    void chip(const Rect& rect, std::string_view label, StatusSeverity severity, bool has_mark = true) const;

    //=========================================================================================================
    /**
     * Draws a small mark whose shape shows the severity: a dot (neutral, positive), a ring (info, low alarm), a
     * triangle (warning, medium alarm) or an octagon (negative, high alarm).
     *
     * @param[in] center    Its centre.
     * @param[in] size      Its diameter.
     * @param[in] severity  The severity.
     *
     * @since 3.0.0
     */
    void status_mark(Point center, double size, StatusSeverity severity) const;

    //=========================================================================================================
    /**
     * @param[in] key   Text of a key, e.g. "⌘K".
     *
     * @return The width of its key cap.
     *
     * @since 3.0.0
     */
    double keycap_width(std::string_view key) const;

    //=========================================================================================================
    /**
     * Draws a key cap for a shortcut.
     *
     * @param[in] rect  The cap.
     * @param[in] key   Its text.
     *
     * @since 3.0.0
     */
    void keycap(const Rect& rect, std::string_view key) const;

    //=========================================================================================================
    /**
     * Draws a switch (36 x 20 at the default size).
     *
     * @param[in] rect      Its track.
     * @param[in] on        Whether it is on.
     * @param[in] state     Its state.
     *
     * @since 3.0.0
     */
    void switch_control(const Rect& rect, bool on, const ControlState& state) const;

    //=========================================================================================================
    /**
     * Draws a segmented control of equally wide options.
     *
     * @param[in] rect          The control.
     * @param[in] options       Text of the options.
     * @param[in] selected      Index of the selected option, -1 for none.
     * @param[in] hovered       Index of the hovered option, -1 for none.
     * @param[in] state         State of the whole control.
     *
     * @since 3.0.0
     */
    void segmented(const Rect& rect, std::span<const std::string> options, int selected, int hovered, const ControlState& state) const;

    //=========================================================================================================
    /**
     * Draws a slider: a track filled to the value and a round thumb.
     *
     * @param[in] rect          The control; the track runs along its vertical centre.
     * @param[in] fraction      Position of the value, 0 to 1.
     * @param[in] state         Its state.
     *
     * @since 3.0.0
     */
    void slider(const Rect& rect, double fraction, const ControlState& state) const;

    //=========================================================================================================
    /**
     * Draws a select box: the value and a chevron, with the gradient swatch of the value before it if it has one.
     *
     * @param[in] rect      The box.
     * @param[in] value     The shown value.
     * @param[in] state     Its state.
     * @param[in] swatch    The colours of the value's swatch, e.g. of a colour map; none if empty.
     *
     * @since 3.0.0
     */
    void select_box(const Rect& rect, std::string_view value, const ControlState& state, std::span<const Color> swatch = {}) const;

    //=========================================================================================================
    /**
     * Draws a gradient swatch, e.g. of a colour map: the colours evenly from left to right in a rounded bar with a
     * hairline edge, so light and dark ends stand out on light and dark surfaces.
     *
     * @param[in] rect      The swatch.
     * @param[in] colors    The colours, at least one.
     *
     * @since 3.0.0
     */
    void gradient_swatch(const Rect& rect, std::span<const Color> colors) const;

    //=========================================================================================================
    /**
     * Draws the empty state of a view: an icon in a soft accent circle, a title and a hint wrapped to the width,
     * centred in the view, so a view without content says what it shows and how to fill it.
     *
     * @param[in] rect      The view.
     * @param[in] icon      What the view shows.
     * @param[in] title     E.g. "No MRI".
     * @param[in] hint      What fills it, e.g. "Open a subject or an MRI volume"; empty for none.
     *
     * @since 3.0.0
     */
    void empty_state(const Rect& rect, Icon icon, std::string_view title, std::string_view hint) const;

    //=========================================================================================================
    /**
     * Draws a thin progress or level bar.
     *
     * @param[in] rect      The bar.
     * @param[in] fraction  Filled part, 0 to 1.
     * @param[in] color     Colour of the filled part.
     *
     * @since 3.0.0
     */
    void level_bar(const Rect& rect, double fraction, Color color) const;

    //=========================================================================================================
    /**
     * Draws an application icon as a rounded square (corners of 22.5 % of the side, as macOS draws icons) without a
     * frame around it: the icon's own frame follows the rounded outline; an icon with transparent corners is drawn
     * as it is.
     *
     * @param[in] box   The square it fills.
     * @param[in] icon  The icon.
     *
     * @since 3.0.0
     */
    void application_icon(const Rect& box, const ApplicationIcon& icon) const;

private:
    Canvas& m_canvas;
    const Theme& m_theme;
    const TextMetrics& m_metrics;
};

} // namespace mne::viz

#endif // VIZ_CHROME_PAINTER_H
