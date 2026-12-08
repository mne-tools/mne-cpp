//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     butterfly_plot.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of ButterflyPlot.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "butterfly_plot.h"
#include "ticks.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATIC MEMBERS
//=============================================================================================================

namespace
{

// Margins of the axes: tick labels and the unit on the left, the time labels below, the title above
constexpr double kAxesLeft = 70.0;
constexpr double kAxesRight = 20.0;
constexpr double kAxesTop = 30.0;
constexpr double kAxesBottom = 40.0;

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void ButterflyPlot::set_timing(int samples, int preStimSamples, float sfreq)
{
    m_samples = samples;
    m_preStimSamples = preStimSamples;
    m_sfreq = sfreq;
}

//=============================================================================================================

void ButterflyPlot::set_baseline(float from, float to)
{
    m_baselineFrom = from;
    m_baselineTo = to;
}

//=============================================================================================================

void ButterflyPlot::set_time_spacers(bool on)
{
    m_timeSpacers = on;
}

//=============================================================================================================

void ButterflyPlot::set_background(Color color)
{
    m_background = color;
}

//=============================================================================================================

void ButterflyPlot::set_foreground(Color color)
{
    m_foreground = color;
}

//=============================================================================================================

void ButterflyPlot::set_frozen(bool frozen)
{
    m_frozen = frozen;
}

//=============================================================================================================

void ButterflyPlot::set_channels(std::vector<Channel> channels)
{
    m_channels = std::move(channels);
}

//=============================================================================================================

void ButterflyPlot::set_axes(std::optional<Axes> axes)
{
    m_axes = std::move(axes);
}

//=============================================================================================================

void ButterflyPlot::set_gfp(std::vector<Trace> traces)
{
    m_gfp = std::move(traces);
}

//=============================================================================================================

Rect ButterflyPlot::plot_area(double width, double height) const
{
    if (!m_axes) {
        return {0.0, 0.0, width, height};
    }
    return {kAxesLeft, kAxesTop, std::max(0.0, width - kAxesLeft - kAxesRight),
            std::max(0.0, height - kAxesTop - kAxesBottom)};
}

//=============================================================================================================

double ButterflyPlot::time_at(double x, double width, double height) const
{
    const Rect area = plot_area(width, height);
    const double w = static_cast<int>(area.width);
    if (m_samples < 2 || m_sfreq <= 0.0f || w <= 2.0) {
        return 0.0;
    }
    const double sample = (x - area.left() - 1.0) * (m_samples - 1) / (w - 2.0);
    return (sample - m_preStimSamples) / static_cast<double>(m_sfreq);
}

//=============================================================================================================

double ButterflyPlot::value_at(double y, double width, double height) const
{
    const Rect area = plot_area(width, height);
    const int h = static_cast<int>(area.height);
    if (h <= 0) {
        return 0.0;
    }
    const int zeroY = h / 2;
    return (area.top() + zeroY - y) * 2.0 * amplitudeScale() / h;
}

//=============================================================================================================

double ButterflyPlot::amplitudeScale() const
{
    if (m_axes) {
        return m_axes->max_value;
    }
    return m_channels.empty() ? 1.0 : m_channels.front().max_value;
}

//=============================================================================================================

void ButterflyPlot::drawGFP(Canvas& canvas, int width, int height) const
{
    // Like the traces: scaled to the amplitude axis, cut at the edges, at most one point per pixel
    const double maxValue = amplitudeScale();
    if (m_samples < 2 || maxValue <= 0.0) {
        return;
    }
    const double scaleY = height / (2.0 * maxValue);
    const double edge = (height - 2) / 2.0;
    const double dx = (width - 2) / (static_cast<double>(m_samples) - 1.0);
    for (const Trace& trace : m_gfp) {
        const int cols = std::min(static_cast<int>(trace.samples.size()), m_samples);
        if (cols < 2) {
            continue;
        }
        const int step = std::max(1, cols / std::max(1, width));
        std::vector<Point> upper;
        upper.reserve(static_cast<std::size_t>(cols / step + 1));
        for (int i = 0; i < cols; i += step) {
            const double value = std::min(std::abs(trace.samples[static_cast<std::size_t>(i)]) * scaleY, edge);
            upper.push_back({1.0 + dx * i, -value});
        }
        std::vector<Point> lower;
        lower.reserve(upper.size());
        for (const Point& point : upper) {
            lower.push_back({point.x, -point.y});
        }
        std::vector<Point> band = upper;
        band.reserve(2 * upper.size());
        for (auto it = lower.rbegin(); it != lower.rend(); ++it) {
            band.push_back(*it);
        }

        canvas.save();
        Color fill = trace.color;
        fill.a = 35;
        canvas.set_pen(Pen{fill, 0, LineStyle::None});
        canvas.set_brush(Brush::solid(fill));
        canvas.draw_polygon(band);
        Color outline = trace.color;
        outline.a = 180;
        canvas.set_brush(Brush{});
        canvas.set_pen(Pen{outline, 1.5, LineStyle::Solid, LineCap::Round, LineJoin::Round});
        canvas.draw_polyline(upper);
        canvas.draw_polyline(lower);
        canvas.restore();
    }
}

//=============================================================================================================

void ButterflyPlot::drawAxes(Canvas& canvas, const Font& font, const Rect& area) const
{
    const int w = static_cast<int>(area.width);
    const int h = static_cast<int>(area.height);
    Color grid = m_foreground;
    grid.a = 70;
    const Pen gridPen{grid, 1, LineStyle::Dot, LineCap::Flat};
    const Pen axisPen{m_foreground, 1};

    canvas.save();
    canvas.set_antialiasing(true);
    canvas.set_font(font);

    // Time axis in ms, at the positions of the samples
    if (m_samples >= 2 && m_sfreq > 0.0f) {
        const double dx = (w - 2) / (static_cast<double>(m_samples) - 1.0);
        const double msPerSample = 1000.0 / static_cast<double>(m_sfreq);
        const double from = -m_preStimSamples * msPerSample;
        const double to = (m_samples - 1 - m_preStimSamples) * msPerSample;
        for (double ms : nice_ticks(from, to, 10)) {
            const double x = area.left() + 1.0 + dx * (ms / msPerSample + m_preStimSamples);
            canvas.set_pen(gridPen);
            canvas.draw_line({x, area.top()}, {x, area.bottom()});
            canvas.set_pen(axisPen);
            canvas.draw_line({x, area.bottom()}, {x, area.bottom() + 4});
            canvas.draw_text(Rect{x - 30, area.bottom() + 5, 60, 15}, Align::HCenter | Align::Top, tick_label(ms));
        }
    }
    canvas.set_pen(axisPen);
    canvas.draw_text(Rect{area.left(), area.bottom() + 20, area.width, 18}, Align::HCenter | Align::Top, "Time (ms)");

    // Amplitude axis in the unit of the axes; the zero line is drawn with the traces
    const double maxValue = m_axes->max_value;
    const double factor = m_axes->unit_factor;
    if (maxValue > 0.0 && factor > 0.0 && h > 0) {
        const int zeroRow = h / 2;
        const double zeroY = area.top() + zeroRow;
        const double scaleY = h / (2.0 * maxValue);
        for (double v : nice_ticks(-maxValue * factor, maxValue * factor, 8)) {
            const double y = zeroY - v / factor * scaleY;
            if (v != 0.0) {
                canvas.set_pen(gridPen);
                canvas.draw_line({area.left(), y}, {area.right(), y});
            }
            canvas.set_pen(axisPen);
            canvas.draw_line({area.left() - 4, y}, {area.left(), y});
            canvas.draw_text(Rect{0, y - 8, area.left() - 8, 16}, Align::Right | Align::VCenter, tick_label(v));
        }
    }
    if (!m_axes->unit.empty()) {
        canvas.save();
        canvas.translate(12, area.top() + area.height / 2.0);
        canvas.rotate(-90);
        canvas.draw_text(Rect{-area.height / 2.0, -8, area.height, 16}, Align::Center, m_axes->unit);
        canvas.restore();
    }

    if (!m_axes->title.empty()) {
        Font titleFont = font;
        titleFont.bold = true;
        canvas.set_font(titleFont);
        canvas.draw_text(Rect{area.left(), 2, area.width, kAxesTop - 4}, Align::HCenter | Align::Top, m_axes->title);
    }
    canvas.restore();
}

//=============================================================================================================

DisplayList ButterflyPlot::render(double width, double height, const Font& font) const
{
    Canvas canvas(width, height);
    draw(canvas, font);
    return canvas.take();
}

//=============================================================================================================

void ButterflyPlot::draw(Canvas& canvas, const Font& font) const
{
    if (!m_axes) {
        drawArea(canvas, font, static_cast<int>(canvas.width()), static_cast<int>(canvas.height()));
        return;
    }
    const Rect area = plot_area(canvas.width(), canvas.height());
    if (area.empty()) {
        return;
    }
    canvas.save();
    canvas.translate(area.left(), area.top());
    drawArea(canvas, font, static_cast<int>(area.width), static_cast<int>(area.height));
    canvas.restore();
    drawAxes(canvas, font, area);
}

//=============================================================================================================

void ButterflyPlot::drawArea(Canvas& canvas, const Font& font, int w, int h) const
{
    canvas.save();
    canvas.set_font(font);

    // Background, its outline just outside the figure
    canvas.set_pen(m_foreground);
    canvas.set_brush(Brush::solid(m_background));
    canvas.draw_rect({-1, -1, static_cast<double>(w + 2), static_cast<double>(h + 2)});
    canvas.set_brush(Brush{});
    canvas.set_antialiasing(true);
    if (m_samples == 0) {
        canvas.restore();
        return;
    }
    const float fDx = static_cast<float>(w) / static_cast<float>(m_samples);
    const Pen dashedRed{{255, 0, 0}, 1, LineStyle::Dash};

    // Baseline interval
    {
        canvas.save();
        canvas.set_pen(dashedRed);
        canvas.set_brush(Brush::solid({255, 0, 0}));
        canvas.set_opacity(0.1);
        const float fromSample = m_baselineFrom * m_sfreq + static_cast<float>(m_preStimSamples);
        const float toSample = m_baselineTo * m_sfreq + static_cast<float>(m_preStimSamples);
        canvas.draw_rect({static_cast<double>(static_cast<int>(fDx * fromSample)), 0,
                          static_cast<double>(static_cast<int>(fDx * (toSample - fromSample))), static_cast<double>(h)});
        canvas.restore();
    }

    // Stimulus
    {
        canvas.save();
        canvas.set_pen(dashedRed);
        const float posX = fDx * static_cast<float>(m_preStimSamples);
        const double x = static_cast<int>(posX);
        canvas.draw_line({x, 1}, {x, static_cast<double>(h)});
        canvas.draw_text(Point{posX + 5.0f, static_cast<double>(h - 1 - 5)}, "0ms / Stimulus");
        canvas.restore();
    }

    // A dashed line every 50 ms
    if (m_timeSpacers) {
        canvas.save();
        Color spacerColor = m_foreground;
        spacerColor.a = 128;
        canvas.set_pen(Pen{spacerColor, 1, LineStyle::Dash});
        const double yEnd = h - 1;
        const float timeDistanceMSec = 50.0f;
        const float timeDistanceSamples = (timeDistanceMSec / 1000.0f) * m_sfreq;
        const auto spacer = [&](float sampleCounter, const std::string& label) {
            const float x = fDx * sampleCounter;
            const double xi = static_cast<int>(x);
            canvas.draw_line({xi, 0}, {xi, static_cast<double>(static_cast<int>(yEnd))});
            canvas.draw_text(Point{x + 5.0f, yEnd - 5}, label);
        };
        float sampleCounter = static_cast<float>(m_preStimSamples);
        for (int counter = 1; sampleCounter - timeDistanceSamples > 0; ++counter) {
            sampleCounter -= timeDistanceSamples;
            spacer(sampleCounter, std::format("-{}ms", timeDistanceMSec * static_cast<float>(counter)));
        }
        sampleCounter = static_cast<float>(m_preStimSamples);
        for (int counter = 1; sampleCounter + timeDistanceSamples < static_cast<float>(m_samples); ++counter) {
            sampleCounter += timeDistanceSamples;
            spacer(sampleCounter, std::format("{}ms", timeDistanceMSec * static_cast<float>(counter)));
        }
        canvas.restore();
    }

    // Zero line
    canvas.save();
    canvas.set_pen(Pen{m_foreground, 1, LineStyle::Dash});
    // The zero line sits on a whole pixel
    const int zeroY = h / 2;
    canvas.draw_line({0, static_cast<double>(zeroY)}, {static_cast<double>(w), static_cast<double>(zeroY)});
    canvas.restore();

    canvas.translate(0, zeroY);
    for (const Channel& channel : m_channels) {
        canvas.save();
        drawChannel(canvas, channel, w, h);
        canvas.restore();
    }
    if (!m_gfp.empty()) {
        drawGFP(canvas, w, h);
    }
    canvas.restore();
}

//=============================================================================================================

void ButterflyPlot::drawChannel(Canvas& canvas, const Channel& channel, int width, int height) const
{
    canvas.set_opacity(channel.bad ? 0.20 : 0.75);
    const auto fMaxValue = static_cast<float>(channel.max_value);
    const float fScaleY = static_cast<float>(height) / (2 * fMaxValue);
    const float fWinMaxVal = (static_cast<float>(height) - 2) / 2.0f;
    const float fDx = static_cast<float>(width - 2) / (static_cast<float>(m_samples) - 1.0f);

    for (const Trace& trace : channel.traces) {
        Color color = trace.color;
        if (m_frozen) {
            color.a = 128;
        }
        canvas.set_pen(Pen{color, 1});

        const int cols = static_cast<int>(trace.samples.size());
        const int dsFactor = std::max(1, cols / width);
        std::vector<Point> path{{1, 0}};
        if (cols > 0) {
            const float fValue = static_cast<float>(trace.samples[0]) * fScaleY;
            path[0] = {1, -static_cast<double>(fValue)};
        }
        // At most `width` segments, as many as the widget has pixels
        for (int i = 1; i < cols && static_cast<int>(path.size()) <= width; i += dsFactor) {
            float fValue = static_cast<float>(trace.samples[static_cast<std::size_t>(i)]) * fScaleY;
            // Cut at the edges of the figure
            fValue = fValue > fWinMaxVal ? fWinMaxVal : fValue < -fWinMaxVal ? -fWinMaxVal
                                                                             : fValue;
            path.push_back({1.0 + static_cast<double>(fDx * static_cast<float>(i)), -static_cast<double>(fValue)});
        }
        canvas.draw_polyline(path);
    }
}
