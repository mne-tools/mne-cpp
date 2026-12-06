//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanView and the shared painting helpers of the MNE Scan views.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_view.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ScanView::ScanView(const Theme& theme)
: m_theme(theme)
, m_dark(theme.is_dark)
{
}

//=============================================================================================================

ScanView::~ScanView() = default;

//=============================================================================================================

void ScanView::changed()
{
    ++m_revision;
    if (RenderSurface* s = surface()) {
        s->request_update();
    }
}

//=============================================================================================================

JSONObject ScanView::inspect() const
{
    return JSONObject{{"kind", kind()}, {"width", m_width}, {"height", m_height}, {"paints", static_cast<std::int64_t>(m_paints)}};
}

//=============================================================================================================

void ScanView::set_text_metrics(const TextMetrics* metrics)
{
    m_metrics = metrics ? metrics : &m_approximate;
    ++m_revision;
}

//=============================================================================================================

void ScanView::resize(const RenderSurfaceSize& size)
{
    if (size.width != m_width || size.height != m_height) {
        m_width = size.width;
        m_height = size.height;
        ++m_revision;
    }
}

//=============================================================================================================

GPUFrame ScanView::frame(const GPUFrameTarget& target)
{
    const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
    if (m_width <= 0.0) {
        m_width = target.pixel_width / ratio;
        m_height = target.pixel_height / ratio;
    }
    if (m_theme.is_dark != m_dark) {
        m_dark = m_theme.is_dark;
        ++m_revision;
    }
    m_compositor.begin(target, m_theme.surface);
    m_compositor.add_layer("content", Rect{0.0, 0.0, m_width, m_height}, m_revision, [this]() {
        Canvas canvas(std::max(1.0, m_width), std::max(1.0, m_height), m_theme.surface);
        canvas.set_antialiasing(true);
        const ChromePainter painter(canvas, m_theme, *m_metrics);
        paint(canvas, Rect{0.0, 0.0, m_width, m_height}, painter);
        ++m_paints;
        return canvas.take();
    });
    return m_compositor.finish();
}

//=============================================================================================================

const GPUResources& ScanView::resources() const
{
    return m_compositor.resources();
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Color mne::scan_diverging_color(double v, bool dark)
{
    const std::array<double, 3> centre = dark ? std::array<double, 3>{58.0, 64.0, 74.0} : std::array<double, 3>{240.0, 242.0, 245.0};
    const std::array<std::array<double, 3>, 5> stops = {std::array<double, 3>{33.0, 102.0, 172.0}, std::array<double, 3>{103.0, 169.0, 207.0}, centre,
                                                        std::array<double, 3>{239.0, 138.0, 98.0}, std::array<double, 3>{178.0, 24.0, 43.0}};
    const double x = (std::clamp(std::isfinite(v) ? v : 0.0, -1.0, 1.0) + 1.0) * 2.0;
    const auto i = static_cast<std::size_t>(std::min(3.0, std::floor(x)));
    const double f = x - static_cast<double>(i);
    const auto mix = [&](std::size_t c) {
        return static_cast<std::uint8_t>(std::lround(stops.at(i).at(c) + (stops.at(i + 1).at(c) - stops.at(i).at(c)) * f));
    };
    return Color{mix(0), mix(1), mix(2), 255};
}

//=============================================================================================================

Pen mne::scan_round_pen(Color color, double width)
{
    Pen pen{color, width};
    pen.cap = LineCap::Round;
    pen.join = LineJoin::Round;
    return pen;
}

//=============================================================================================================

void mne::scan_draw_head(Canvas& canvas, Point center, double radius, Color ink, Color fill)
{
    const Point c = center;
    const double r = radius;
    canvas.set_pen(scan_round_pen(ink, 1.6));
    canvas.set_brush(fill.a > 0 ? Brush::solid(fill) : Brush{});
    canvas.draw_ellipse(c, r, r);
    canvas.set_brush(Brush{});
    const std::array<Point, 3> nose = {Point{c.x - r * 0.1, c.y - r * 0.995}, Point{c.x, c.y - r * 1.11}, Point{c.x + r * 0.1, c.y - r * 0.995}};
    canvas.draw_polyline(nose);
    for (const double side : {-1.0, 1.0}) {
        const std::array<Point, 4> ear = {Point{c.x + side * r * 0.995, c.y - r * 0.12}, Point{c.x + side * r * 1.07, c.y - r * 0.16},
                                          Point{c.x + side * r * 1.07, c.y + r * 0.16}, Point{c.x + side * r * 0.995, c.y + r * 0.12}};
        canvas.draw_bezier(ear);
    }
}

//=============================================================================================================

void mne::scan_draw_empty(const ChromePainter& painter, const Rect& area, Icon icon, std::string_view title, std::string_view hint)
{
    const Theme& t = painter.theme();
    Canvas& canvas = painter.canvas();
    const Point c = area.center();
    const Rect badge{c.x - 22.0, c.y - 58.0, 44.0, 44.0};
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(t.accent_subtle));
    canvas.draw_rounded_rect(badge, 12.0, 12.0);
    painter.icon(icon, badge.adjusted(12.0, 12.0, -12.0, -12.0), t.accent_foreground);
    painter.text(Rect{area.x + 16.0, c.y - 4.0, area.width - 32.0, 22.0}, title, t.font(t.title_font_size - 1.0, true), t.text, Align::Center);
    const Font font = t.font(t.font_size);
    double y = c.y + 22.0;
    for (const std::string& line : painter.wrapped(hint, font, std::min(420.0, area.width - 64.0), 3)) {
        painter.text(Rect{area.x + 16.0, y, area.width - 32.0, 18.0}, line, font, t.muted_text, Align::Center);
        y += 19.0;
    }
}

//=============================================================================================================

double mne::scan_draw_legend(const ChromePainter& painter, Point origin, std::span<const std::pair<std::string, StatusSeverity>> chips)
{
    double x = origin.x;
    for (const auto& [label, severity] : chips) {
        const double w = painter.chip_width(label);
        painter.chip(Rect{x, origin.y, w, 20.0}, label, severity);
        x += w + 8.0;
    }
    return x;
}

//=============================================================================================================

double mne::scan_draw_colour_bar(const ChromePainter& painter, const Rect& area, double longest, std::string_view low, std::string_view high, std::string_view caption)
{
    const Theme& t = painter.theme();
    Canvas& canvas = painter.canvas();
    const Font tickFont = t.mono_font(t.caption_font_size - 0.5);
    const Font captionFont = t.font(t.caption_font_size);
    const double lowWidth = painter.text_width(tickFont, low);
    const double highWidth = painter.text_width(tickFont, high);
    constexpr double kGap = 6.0;
    constexpr double kShortest = 60.0;
    const bool beside = area.width - lowWidth - highWidth - 4.0 * kGap >= kShortest;
    const double width = std::max(0.0, std::min(longest, beside ? area.width - lowWidth - highWidth - 4.0 * kGap : area.width - 2.0 * kGap));
    const Rect bar{area.x + std::round((area.width - width) / 2.0), area.y, width, 8.0};
    constexpr int kSteps = 64;
    canvas.set_pen(Pen::none());
    for (int k = 0; k < kSteps; ++k) {
        canvas.set_brush(Brush::solid(scan_diverging_color(2.0 * static_cast<double>(k) / (kSteps - 1) - 1.0, t.is_dark)));
        canvas.draw_rect(Rect{bar.x + bar.width * k / kSteps, bar.y, bar.width / kSteps + 0.6, bar.height});
    }
    canvas.set_brush(Brush{});
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_rect(bar);
    double bottom = bar.bottom();
    if (beside) {
        painter.text(Rect{bar.x - kGap - lowWidth - 1.0, bar.y - 4.0, lowWidth + 1.0, 16.0}, low, tickFont, t.subtle_text, Align::Right | Align::VCenter);
        painter.text(Rect{bar.right() + kGap, bar.y - 4.0, highWidth + 1.0, 16.0}, high, tickFont, t.subtle_text, Align::Left | Align::VCenter);
        if (!caption.empty() && painter.text_width(captionFont, caption) <= bar.width + lowWidth + highWidth) {
            painter.text(Rect{bar.x - lowWidth, bar.bottom() + 2.0, bar.width + lowWidth + highWidth, 14.0}, caption, captionFont, t.subtle_text, Align::Center);
            bottom = bar.bottom() + 16.0;
        }
        return bottom;
    }
    // Narrow: the values below the ends of the bar, the caption between them where it fits
    const double y = bar.bottom() + 3.0;
    painter.text(Rect{bar.x, y, lowWidth + 1.0, 14.0}, low, tickFont, t.subtle_text, Align::Left | Align::VCenter);
    painter.text(Rect{bar.right() - highWidth - 1.0, y, highWidth + 1.0, 14.0}, high, tickFont, t.subtle_text, Align::Right | Align::VCenter);
    const double room = bar.width - lowWidth - highWidth - 2.0 * kGap;
    if (!caption.empty() && painter.text_width(captionFont, caption) <= room) {
        painter.text(Rect{bar.x + lowWidth + kGap, y, room, 14.0}, caption, captionFont, t.subtle_text, Align::Center);
    }
    return y + 14.0;
}

//=============================================================================================================

std::vector<double> mne::scan_time_ticks(double start, double span, int most)
{
    std::vector<double> ticks;
    if (!(span > 0.0) || most < 2 || !std::isfinite(start)) {
        return ticks;
    }
    static constexpr std::array<double, 12> kSteps = {1.0, 2.0, 5.0, 10.0, 15.0, 20.0, 30.0, 60.0, 120.0, 300.0, 600.0, 1800.0};
    double step = kSteps.back();
    for (const double candidate : kSteps) {
        if (span / candidate <= static_cast<double>(most - 1)) {
            step = candidate;
            break;
        }
    }
    const double end = start + span;
    ticks.reserve(static_cast<std::size_t>(most) + 1);
    const double first = std::ceil(start / step - 1e-9);
    for (int k = 0; k < most; ++k) {
        const double tick = (first + k) * step;
        if (tick > end + 1e-9) {
            break;
        }
        ticks.push_back(tick);
    }
    return ticks;
}
