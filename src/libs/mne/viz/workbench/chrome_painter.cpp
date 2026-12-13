//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     chrome_painter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the ChromePainter.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "chrome_painter.h"
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/text_metrics.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

constexpr int kShadowSteps = 8;
constexpr double kIconCorner = 0.225; // the corner radius of application icons, a fraction of the side

/** Whether a pixel is blank: transparent or nearly white. */
bool blank(const Color& c)
{
    return c.a < 128 || std::min({c.r, c.g, c.b}) > 200;
}

std::array<Point, 8> octagon(Point c, double r)
{
    std::array<Point, 8> points{};
    for (std::size_t i = 0; i < points.size(); ++i) {
        const double a = (22.5 + 45.0 * static_cast<double>(i)) * std::numbers::pi / 180.0;
        points[i] = Point{c.x + r * std::cos(a), c.y + r * std::sin(a)};
    }
    return points;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Color mne::viz::severity_color(const Theme& theme, StatusSeverity severity)
{
    switch (severity) {
        case StatusSeverity::Neutral:
            return theme.muted_text;
        case StatusSeverity::Info:
            return theme.info;
        case StatusSeverity::Positive:
            return theme.positive;
        case StatusSeverity::Warning:
            return theme.warning;
        case StatusSeverity::Negative:
            return theme.negative;
        case StatusSeverity::AlarmLow:
            return theme.alarm_low;
        case StatusSeverity::AlarmMedium:
            return theme.alarm_medium;
        case StatusSeverity::AlarmHigh:
            return theme.alarm_high;
    }
    return theme.text;
}

//=============================================================================================================

Icon mne::viz::severity_icon(StatusSeverity severity)
{
    switch (severity) {
        case StatusSeverity::Positive:
            return Icon::CheckCircle;
        case StatusSeverity::Warning:
        case StatusSeverity::AlarmMedium:
            return Icon::AlertTriangle;
        case StatusSeverity::Negative:
        case StatusSeverity::AlarmHigh:
            return Icon::AlertOctagon;
        case StatusSeverity::Neutral:
        case StatusSeverity::Info:
        case StatusSeverity::AlarmLow:
            break;
    }
    return Icon::Info;
}

//=============================================================================================================

std::string_view mne::viz::severity_name(StatusSeverity severity)
{
    switch (severity) {
        case StatusSeverity::Neutral:
            return "neutral";
        case StatusSeverity::Info:
            return "info";
        case StatusSeverity::Positive:
            return "positive";
        case StatusSeverity::Warning:
            return "warning";
        case StatusSeverity::Negative:
            return "negative";
        case StatusSeverity::AlarmLow:
            return "alarm_low";
        case StatusSeverity::AlarmMedium:
            return "alarm_medium";
        case StatusSeverity::AlarmHigh:
            return "alarm_high";
    }
    return {};
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ChromePainter::ChromePainter(Canvas& canvas, const Theme& theme, const TextMetrics& metrics)
: m_canvas(canvas)
, m_theme(theme)
, m_metrics(metrics)
{
}

//=============================================================================================================

double ChromePainter::text_width(const Font& font, std::string_view text) const
{
    return m_metrics.advance(font, text);
}

//=============================================================================================================

std::string ChromePainter::elided(std::string_view text, const Font& font, double width) const
{
    if (width <= 0.0) {
        return {};
    }
    if (m_metrics.advance(font, text) <= width) {
        return std::string(text);
    }
    constexpr std::string_view kEllipsis = "\xE2\x80\xA6";
    std::string result(text);
    while (!result.empty()) {
        // Drop one UTF-8 code point from the end
        do {
            result.pop_back();
        } while (!result.empty() && (static_cast<unsigned char>(result.back()) & 0xC0) == 0x80);
        while (!result.empty() && result.back() == ' ') {
            result.pop_back();
        }
        if (m_metrics.advance(font, result + std::string(kEllipsis)) <= width) {
            return result + std::string(kEllipsis);
        }
    }
    return {};
}

//=============================================================================================================

void ChromePainter::text(const Rect& box, std::string_view text, const Font& font, Color color, Align align) const
{
    if (text.empty() || box.width <= 0.0) {
        return;
    }
    m_canvas.set_font(font);
    m_canvas.set_pen(color);
    m_canvas.draw_text(box, align, elided(text, font, box.width + 0.5));
}

//=============================================================================================================

std::vector<std::string> ChromePainter::wrapped(std::string_view text, const Font& font, double width, int max_lines) const
{
    std::vector<std::string> lines;
    std::string line;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find(' ', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        const std::string_view word = text.substr(start, end - start);
        const std::string candidate = line.empty() ? std::string(word) : line + " " + std::string(word);
        if (!line.empty() && m_metrics.advance(font, candidate) > width) {
            lines.push_back(line);
            line = std::string(word);
        } else {
            line = candidate;
        }
        start = end + 1;
    }
    if (!line.empty()) {
        lines.push_back(line);
    }
    if (max_lines > 0 && static_cast<int>(lines.size()) > max_lines) {
        std::string last = lines[static_cast<std::size_t>(max_lines - 1)] + " " + lines[static_cast<std::size_t>(max_lines)];
        lines.resize(static_cast<std::size_t>(max_lines));
        lines.back() = elided(last + "\xE2\x80\xA6", font, width);
    }
    return lines;
}

//=============================================================================================================

double ChromePainter::text_block(const Rect& box, std::string_view text, const Font& font, Color color, double line_height, int max_lines) const
{
    const std::vector<std::string> lines = wrapped(text, font, box.width, max_lines);
    double y = box.y;
    for (const std::string& l : lines) {
        this->text(Rect{box.x, y, box.width, line_height}, l, font, color);
        y += line_height;
    }
    return y - box.y;
}

//=============================================================================================================

void ChromePainter::shadow(const Rect& rect, double radius, const ThemeShadow& shadow) const
{
    if (shadow.blur <= 0.0 || shadow.color.a == 0) {
        return;
    }
    // Rings of falling opacity approximate a Gaussian blur; the innermost ring is the densest
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    m_canvas.set_pen(Pen::none());
    for (int i = kShadowSteps; i >= 1; --i) {
        const double t = static_cast<double>(i) / kShadowSteps;
        const double spread = shadow.blur * t * 0.6;
        const double weight = (1.0 - t) * (1.0 - t) + 0.08;
        const double alpha = shadow.color.a * weight * 2.2 / kShadowSteps;
        m_canvas.set_brush(Brush::solid(with_alpha(shadow.color, static_cast<std::uint8_t>(std::clamp(std::lround(alpha), 0L, 255L)))));
        const Rect r = rect.adjusted(-spread, -spread + shadow.offset_y * t, spread, spread + shadow.offset_y * t);
        m_canvas.draw_rounded_rect(r, radius + spread, radius + spread);
    }
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::surface(const Rect& rect, double radius, Color fill, Color outline, Theme::Elevation elevation) const
{
    shadow(rect, radius, m_theme.shadow(elevation));
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    m_canvas.set_pen(outline.a > 0 ? Pen{outline, 1.0} : Pen::none());
    m_canvas.set_brush(Brush::solid(fill));
    m_canvas.draw_rounded_rect(outline.a > 0 ? rect.adjusted(0.5, 0.5, -0.5, -0.5) : rect, radius, radius);
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::focus_ring(const Rect& rect, double radius) const
{
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    m_canvas.set_brush(Brush{});
    m_canvas.set_pen(Pen{with_alpha(m_theme.focus_ring, 150), 3.0});
    m_canvas.draw_rounded_rect(rect.adjusted(-2.0, -2.0, 2.0, 2.0), radius + 2.0, radius + 2.0);
    m_canvas.set_pen(Pen{m_theme.accent_foreground, 1.0});
    m_canvas.draw_rounded_rect(rect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::icon(Icon icon, const Rect& box, Color color) const
{
    const double width = m_theme.icon_stroke * std::min(box.width, box.height) / m_theme.icon_size;
    draw_icon(m_canvas, icon, box, color, std::clamp(width, 1.1, 2.4));
}

//=============================================================================================================

void ChromePainter::icon_button(const Rect& rect, Icon glyph, const ControlState& state) const
{
    const Theme& t = m_theme;
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    if (!state.enabled) {
        m_canvas.set_opacity(0.4);
    }
    if (state.active || state.pressed || state.hovered) {
        m_canvas.set_pen(Pen::none());
        m_canvas.set_brush(Brush::solid(state.active ? t.accent_subtle : (state.pressed ? t.pressed : t.hover)));
        m_canvas.draw_rounded_rect(rect, t.radius_medium, t.radius_medium);
    }
    const double size = std::min(t.icon_size, std::min(rect.width, rect.height) - 8.0);
    const Point c = rect.center();
    icon(glyph, Rect{c.x - size / 2.0, c.y - size / 2.0, size, size}, state.active ? t.accent_foreground : (state.hovered ? t.text : t.muted_text));
    if (state.focused) {
        focus_ring(rect, t.radius_medium);
    }
    m_canvas.restore();
}

//=============================================================================================================

double ChromePainter::button_width(std::string_view label, bool has_icon) const
{
    const Font font = m_theme.font(m_theme.label_font_size, true);
    double width = text_width(font, label) + 2.0 * m_theme.space(3);
    if (has_icon) {
        width += m_theme.icon_size + m_theme.space(2);
    }
    return std::ceil(width);
}

//=============================================================================================================

void ChromePainter::button(const Rect& rect, std::string_view label, ButtonKind kind, const ControlState& state, std::optional<Icon> glyph) const
{
    const Theme& t = m_theme;
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    if (!state.enabled) {
        m_canvas.set_opacity(0.45);
    }
    Color fill = Color::transparent();
    Color outline = Color::transparent();
    Color ink = t.text;
    switch (kind) {
        case ButtonKind::Primary:
            fill = state.pressed ? t.accent_pressed : (state.hovered ? t.accent_hover : t.accent);
            ink = t.accent_text;
            break;
        case ButtonKind::Danger:
            fill = state.pressed || state.hovered ? blend_over(t.alarm_high, with_alpha(Color::black(), 30)) : t.alarm_high;
            ink = t.alarm_high_text;
            break;
        case ButtonKind::Secondary:
            fill = state.pressed ? blend_over(t.surface, t.pressed) : (state.hovered ? blend_over(t.surface, t.hover) : t.surface);
            outline = state.hovered ? t.border_strong : t.field_border;
            break;
        case ButtonKind::Ghost:
            fill = state.pressed ? t.pressed : (state.hovered ? t.hover : Color::transparent());
            ink = state.active ? t.accent_foreground : t.text;
            break;
    }
    if (fill.a > 0 || outline.a > 0) {
        m_canvas.set_pen(outline.a > 0 ? Pen{outline, 1.0} : Pen::none());
        m_canvas.set_brush(Brush::solid(fill));
        m_canvas.draw_rounded_rect(outline.a > 0 ? rect.adjusted(0.5, 0.5, -0.5, -0.5) : rect, t.radius_medium, t.radius_medium);
    }
    const Font font = t.font(t.label_font_size, true);
    const double labelWidth = text_width(font, label);
    const double iconWidth = glyph ? t.icon_size + (label.empty() ? 0.0 : t.space(2)) : 0.0;
    const double contentWidth = std::min(labelWidth + iconWidth, rect.width - 2.0 * t.space(2));
    double x = std::round(rect.center().x - contentWidth / 2.0);
    if (glyph) {
        icon(*glyph, Rect{x, rect.center().y - t.icon_size / 2.0, t.icon_size, t.icon_size}, ink);
        x += iconWidth;
    }
    text(Rect{x, rect.y, rect.right() - x - t.space(2), rect.height}, label, font, ink);
    if (state.focused) {
        focus_ring(rect, t.radius_medium);
    }
    m_canvas.restore();
}

//=============================================================================================================

double ChromePainter::chip_width(std::string_view label, bool has_mark) const
{
    const Font font = m_theme.font(m_theme.caption_font_size + 0.5, true);
    return std::ceil(text_width(font, label) + 2.0 * m_theme.space(2) + (has_mark ? 8.0 + m_theme.space(1) + 2.0 : 0.0));
}

//=============================================================================================================

void ChromePainter::chip(const Rect& rect, std::string_view label, StatusSeverity severity, bool has_mark) const
{
    const Theme& t = m_theme;
    const Color color = severity_color(t, severity);
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    m_canvas.set_pen(Pen{with_alpha(color, t.is_dark ? 70 : 60), 1.0});
    m_canvas.set_brush(Brush::solid(with_alpha(color, t.is_dark ? 34 : 22)));
    m_canvas.draw_rounded_rect(rect.adjusted(0.5, 0.5, -0.5, -0.5), rect.height / 2.0, rect.height / 2.0);
    double x = rect.x + t.space(2);
    if (has_mark) {
        status_mark({x + 4.0, rect.center().y}, 8.0, severity);
        x += 8.0 + t.space(1) + 2.0;
    }
    const Color ink = severity == StatusSeverity::AlarmMedium && !t.is_dark ? t.warning : (severity == StatusSeverity::Neutral ? t.muted_text : color);
    text(Rect{x, rect.y, rect.right() - x - t.space(2) + 2.0, rect.height}, label, t.font(t.caption_font_size + 0.5, true), ink);
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::status_mark(Point center, double size, StatusSeverity severity) const
{
    const Color color = severity_color(m_theme, severity);
    const double r = size / 2.0;
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    m_canvas.set_pen(Pen::none());
    m_canvas.set_brush(Brush::solid(color));
    switch (severity) {
        case StatusSeverity::Warning:
        case StatusSeverity::AlarmMedium: {
            const std::array<Point, 3> triangle = {Point{center.x, center.y - r * 1.05}, Point{center.x + r * 1.05, center.y + r * 0.8},
                                                   Point{center.x - r * 1.05, center.y + r * 0.8}};
            m_canvas.draw_polygon(triangle);
            break;
        }
        case StatusSeverity::Negative:
        case StatusSeverity::AlarmHigh:
            m_canvas.draw_polygon(octagon(center, r * 1.05));
            break;
        case StatusSeverity::Info:
        case StatusSeverity::AlarmLow:
            m_canvas.set_brush(Brush{});
            m_canvas.set_pen(Pen{color, std::max(1.5, size * 0.22)});
            m_canvas.draw_ellipse(center, r * 0.8, r * 0.8);
            break;
        case StatusSeverity::Neutral:
        case StatusSeverity::Positive:
            m_canvas.draw_ellipse(center, r * 0.85, r * 0.85);
            break;
    }
    m_canvas.restore();
}

//=============================================================================================================

double ChromePainter::keycap_width(std::string_view key) const
{
    return std::ceil(std::max(18.0, text_width(m_theme.font(m_theme.caption_font_size, true), key) + 10.0));
}

//=============================================================================================================

void ChromePainter::keycap(const Rect& rect, std::string_view key) const
{
    const Theme& t = m_theme;
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    m_canvas.set_pen(Pen{t.border_strong, 1.0});
    m_canvas.set_brush(Brush::solid(t.surface_sunken));
    m_canvas.draw_rounded_rect(rect.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_small, t.radius_small);
    text(rect, key, t.font(t.caption_font_size, true), t.muted_text, Align::Center);
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::switch_control(const Rect& rect, bool on, const ControlState& state) const
{
    const Theme& t = m_theme;
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    if (!state.enabled) {
        m_canvas.set_opacity(0.45);
    }
    const double r = rect.height / 2.0;
    const Color track = on ? (state.hovered ? t.accent_hover : t.accent) : (state.hovered ? t.border_strong : t.field_border);
    m_canvas.set_pen(Pen::none());
    m_canvas.set_brush(Brush::solid(track));
    m_canvas.draw_rounded_rect(rect, r, r);
    const double knob = r - 2.5;
    const double cx = on ? rect.right() - r : rect.x + r;
    m_canvas.set_brush(Brush::solid(with_alpha(Color::black(), 40)));
    m_canvas.draw_ellipse({cx, rect.center().y + 0.75}, knob + 0.5, knob + 0.5);
    m_canvas.set_brush(Brush::solid(t.is_dark ? Color{236, 240, 245} : Color::white()));
    m_canvas.draw_ellipse({cx, rect.center().y}, knob, knob);
    if (state.focused) {
        focus_ring(rect, r);
    }
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::segmented(const Rect& rect, std::span<const std::string> options, int selected, int hovered, const ControlState& state) const
{
    const Theme& t = m_theme;
    if (options.empty()) {
        return;
    }
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    if (!state.enabled) {
        m_canvas.set_opacity(0.45);
    }
    m_canvas.set_pen(Pen::none());
    m_canvas.set_brush(Brush::solid(t.is_dark ? t.surface_sunken : blend_over(t.surface_sunken, with_alpha(t.border, 120))));
    m_canvas.draw_rounded_rect(rect, t.radius_medium, t.radius_medium);
    const double w = rect.width / static_cast<double>(options.size());
    const Font font = t.font(t.font_size, true);
    for (std::size_t i = 0; i < options.size(); ++i) {
        const Rect cell{rect.x + w * static_cast<double>(i), rect.y, w, rect.height};
        const bool isSelected = static_cast<int>(i) == selected;
        if (isSelected) {
            const Rect pill = cell.adjusted(2.0, 2.0, -2.0, -2.0);
            shadow(pill, t.radius_small, t.shadow_raised);
            m_canvas.set_pen(Pen::none());
            m_canvas.set_brush(Brush::solid(t.is_dark ? t.surface_raised : t.surface));
            m_canvas.draw_rounded_rect(pill, t.radius_small, t.radius_small);
        } else if (static_cast<int>(i) == hovered) {
            m_canvas.set_pen(Pen::none());
            m_canvas.set_brush(Brush::solid(t.hover));
            m_canvas.draw_rounded_rect(cell.adjusted(2.0, 2.0, -2.0, -2.0), t.radius_small, t.radius_small);
        }
        text(cell.adjusted(4.0, 0.0, -4.0, 0.0), options[i], font, isSelected ? t.text : t.muted_text, Align::Center);
    }
    if (state.focused) {
        focus_ring(rect, t.radius_medium);
    }
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::slider(const Rect& rect, double fraction, const ControlState& state) const
{
    const Theme& t = m_theme;
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    if (!state.enabled) {
        m_canvas.set_opacity(0.45);
    }
    const double f = std::clamp(fraction, 0.0, 1.0);
    const double knob = 7.0;
    const double left = rect.x + knob;
    const double right = rect.right() - knob;
    const double cy = rect.center().y;
    const double x = left + (right - left) * f;
    m_canvas.set_pen(Pen::none());
    m_canvas.set_brush(Brush::solid(t.is_dark ? t.border_strong : t.field_border));
    m_canvas.draw_rounded_rect(Rect{left, cy - 2.0, right - left, 4.0}, 2.0, 2.0);
    m_canvas.set_brush(Brush::solid(state.hovered ? t.accent_hover : t.accent));
    m_canvas.draw_rounded_rect(Rect{left, cy - 2.0, x - left, 4.0}, 2.0, 2.0);
    m_canvas.set_brush(Brush::solid(with_alpha(Color::black(), 36)));
    m_canvas.draw_ellipse({x, cy + 1.0}, knob + 0.5, knob + 0.5);
    m_canvas.set_pen(Pen{state.hovered || state.pressed ? t.accent_hover : t.accent, 1.5});
    m_canvas.set_brush(Brush::solid(t.is_dark ? Color{236, 240, 245} : Color::white()));
    m_canvas.draw_ellipse({x, cy}, knob - 0.5, knob - 0.5);
    if (state.focused) {
        focus_ring(Rect{x - knob, cy - knob, 2.0 * knob, 2.0 * knob}, knob);
    }
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::select_box(const Rect& rect, std::string_view value, const ControlState& state, std::span<const Color> swatch) const
{
    const Theme& t = m_theme;
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    if (!state.enabled) {
        m_canvas.set_opacity(0.45);
    }
    m_canvas.set_pen(Pen{state.hovered || state.active ? t.border_strong : t.field_border, 1.0});
    m_canvas.set_brush(Brush::solid(t.field));
    m_canvas.draw_rounded_rect(rect.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_medium, t.radius_medium);
    const double chevron = t.icon_size_small;
    double left = rect.x + t.space(3);
    if (!swatch.empty()) {
        // The swatch before the name: what is chosen is seen before it is read
        const double width = std::min(40.0, std::round(rect.width * 0.3));
        gradient_swatch(Rect{rect.x + t.space(2), rect.center().y - 6.0, width, 12.0}, swatch);
        left = rect.x + t.space(2) + width + t.space(2);
    }
    text(Rect{left, rect.y, rect.right() - t.space(2) - chevron - left, rect.height}, value, t.font(t.font_size), t.text);
    icon(Icon::ChevronDown, Rect{rect.right() - t.space(2) - chevron, rect.center().y - chevron / 2.0, chevron, chevron}, t.muted_text);
    if (state.focused) {
        focus_ring(rect, t.radius_medium);
    }
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::empty_state(const Rect& rect, Icon icon, std::string_view title, std::string_view hint) const
{
    const Theme& t = m_theme;
    const double width = std::max(rect.width - 2.0 * t.space(4), 40.0);
    const Font titleFont = t.font(t.title_font_size, true);
    const Font hintFont = t.font(t.font_size);
    const std::vector<std::string> lines = hint.empty() ? std::vector<std::string>() : wrapped(hint, hintFont, std::min(width, 320.0), 3);
    constexpr double kCircle = 52.0;
    constexpr double kLine = 19.0;
    const double height = kCircle + 16.0 + 24.0 + (lines.empty() ? 0.0 : 6.0 + kLine * static_cast<double>(lines.size()));
    // Centred a little above the middle, where the eye rests
    double y = std::round(rect.y + std::max((rect.height - height) * 0.45, 8.0));
    const double cx = rect.center().x;
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    m_canvas.set_pen(Pen::none());
    m_canvas.set_brush(Brush::solid(t.accent_subtle));
    m_canvas.draw_ellipse({cx, y + kCircle / 2.0}, kCircle / 2.0, kCircle / 2.0);
    this->icon(icon, Rect{cx - 12.0, y + kCircle / 2.0 - 12.0, 24.0, 24.0}, t.accent_foreground);
    y += kCircle + 16.0;
    text(Rect{rect.x + t.space(2), y, rect.width - t.space(4), 24.0}, title, titleFont, t.text, Align::Center);
    y += 30.0;
    for (const std::string& line : lines) {
        text(Rect{rect.x + t.space(2), y, rect.width - t.space(4), kLine}, line, hintFont, t.muted_text, Align::Center);
        y += kLine;
    }
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::gradient_swatch(const Rect& rect, std::span<const Color> colors) const
{
    if (colors.empty()) {
        return;
    }
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    Brush brush;
    brush.style = Brush::Style::LinearGradient;
    brush.start = Point{rect.x, rect.center().y};
    brush.end = Point{rect.right(), rect.center().y};
    const std::size_t last = std::max<std::size_t>(colors.size(), 2) - 1;
    for (std::size_t i = 0; i < colors.size(); ++i) {
        brush.stops.push_back(GradientStop{static_cast<double>(i) / static_cast<double>(last), colors[i]});
    }
    if (colors.size() == 1) {
        brush.stops.push_back(GradientStop{1.0, colors.front()});
    }
    const double radius = std::min(m_theme.radius_small, rect.height / 2.0);
    m_canvas.set_pen(Pen::none());
    m_canvas.set_brush(brush);
    m_canvas.draw_rounded_rect(rect, radius, radius);
    // A hairline edge in the ink of the text at low opacity: white ends on a light surface and black ends on a dark one
    Color edge = m_theme.text;
    edge.a = m_theme.is_dark ? 70 : 50;
    m_canvas.set_pen(Pen{edge, 1.0});
    m_canvas.set_brush(Brush());
    m_canvas.draw_rounded_rect(rect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    m_canvas.restore();
}

//=============================================================================================================

void ChromePainter::level_bar(const Rect& rect, double fraction, Color color) const
{
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    m_canvas.set_pen(Pen::none());
    const double r = rect.height / 2.0;
    m_canvas.set_brush(Brush::solid(m_theme.is_dark ? m_theme.border : m_theme.separator));
    m_canvas.draw_rounded_rect(rect, r, r);
    const double f = std::clamp(fraction, 0.0, 1.0);
    if (f > 0.0) {
        m_canvas.set_brush(Brush::solid(color));
        m_canvas.draw_rounded_rect(Rect{rect.x, rect.y, std::max(rect.height, rect.width * f), rect.height}, r, r);
    }
    m_canvas.restore();
}

//=============================================================================================================

ApplicationIcon ApplicationIcon::of(std::shared_ptr<const Image> icon)
{
    ApplicationIcon prepared;
    if (!icon || icon->width <= 0 || icon->height <= 0) {
        return prepared;
    }
    const Image& image = *icon;
    prepared.shaped = image.pixel(0, 0).a == 0 && image.pixel(image.width - 1, image.height - 1).a == 0;
    // The frame on the middle row from the left edge: a thin margin, the frame, white inside it (the letters of the
    // icons begin further in)
    const int row = image.height / 2;
    int x = 0;
    while (x < image.width / 4 && blank(image.pixel(x, row))) {
        ++x;
    }
    const int start = x;
    while (x < image.width / 4 && !blank(image.pixel(x, row))) {
        ++x;
    }
    if (prepared.shaped || start > image.width / 32 || x >= image.width / 4) {
        prepared.artwork = std::move(icon);
        return prepared;
    }
    prepared.frame = image.pixel(start, row);
    prepared.frame_width = static_cast<double>(x - start) / image.width;
    auto inner = std::make_shared<Image>(Image::transparent(image.width - 2 * x, image.height - 2 * x));
    for (int y = 0; y < inner->height; ++y) {
        for (int u = 0; u < inner->width; ++u) {
            inner->set_pixel(u, y, image.pixel(u + x, y + x));
        }
    }
    prepared.artwork = std::move(inner);
    return prepared;
}

//=============================================================================================================

void ChromePainter::application_icon(const Rect& box, const ApplicationIcon& icon) const
{
    if (!icon.artwork) {
        return;
    }
    if (icon.shaped) {
        m_canvas.draw_image(box, icon.artwork, true);
        return;
    }
    const double radius = box.width * kIconCorner;
    if (!icon.frame) {
        m_canvas.draw_image(box, icon.artwork, true, radius);
        return;
    }
    // The frame fills the rounded square, the drawing lies on it: no background shows between them
    const double border = std::max(1.0, box.width * icon.frame_width);
    m_canvas.save();
    m_canvas.set_antialiasing(true);
    m_canvas.set_pen(Pen::none());
    m_canvas.set_brush(Brush::solid(*icon.frame));
    m_canvas.draw_rounded_rect(box, radius, radius);
    m_canvas.draw_image(box.adjusted(border, border, -border, -border), icon.artwork, true, std::max(0.0, radius - border));
    m_canvas.restore();
}
