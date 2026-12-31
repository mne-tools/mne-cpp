//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_response_plot.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of FilterResponsePlot.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "filter_response_plot.h"
#include "text_metrics.h"
#include "ticks.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void FilterResponsePlot::set_response(std::vector<double> magnitude, double nyquist)
{
    m_magnitude = std::move(magnitude);
    m_nyquist = nyquist;
}

//=============================================================================================================

void FilterResponsePlot::set_phase(std::vector<double> degrees)
{
    m_phase = std::move(degrees);
}

//=============================================================================================================

void FilterResponsePlot::set_phase_color(Color color)
{
    m_phaseColor = color;
}

//=============================================================================================================

void FilterResponsePlot::set_cutoffs(std::vector<double> frequencies)
{
    m_cutoffs = std::move(frequencies);
}

//=============================================================================================================

void FilterResponsePlot::set_stop_edges(std::vector<double> frequencies)
{
    m_stopEdges = std::move(frequencies);
}

//=============================================================================================================

void FilterResponsePlot::set_reference_levels(std::vector<double> decibels)
{
    m_levels = std::move(decibels);
}

//=============================================================================================================

void FilterResponsePlot::set_normalized(bool normalized)
{
    m_normalized = normalized;
}

//=============================================================================================================

void FilterResponsePlot::set_group_delay(std::vector<double> milliseconds)
{
    m_delay = std::move(milliseconds);
}

//=============================================================================================================

void FilterResponsePlot::set_impulse_response(std::vector<double> times, std::vector<double> values)
{
    if (times.size() != values.size()) {
        times.clear();
        values.clear();
    }
    m_impulseTimes = std::move(times);
    m_impulse = std::move(values);
}

//=============================================================================================================

void FilterResponsePlot::set_title(std::string title)
{
    m_title = std::move(title);
}

//=============================================================================================================

void FilterResponsePlot::set_floor_db(double db)
{
    m_floorDb = std::min(db, -1.0);
}

//=============================================================================================================

void FilterResponsePlot::set_colors(Color foreground, Color cutoff)
{
    m_foreground = foreground;
    m_cutoff = cutoff;
}

//=============================================================================================================

std::vector<double> FilterResponsePlot::magnitude_db() const
{
    double largest = m_normalized ? 0.0 : 1.0;
    if (m_normalized) {
        for (double value : m_magnitude) {
            largest = std::max(largest, std::abs(value));
        }
    }
    std::vector<double> db;
    db.reserve(m_magnitude.size());
    for (double value : m_magnitude) {
        const double relative = largest > 0.0 ? std::abs(value) / largest : 0.0;
        db.push_back(relative > 0.0 ? std::max(20.0 * std::log10(relative), m_floorDb) : m_floorDb);
    }
    return db;
}

//=============================================================================================================

void FilterResponsePlot::draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const
{
    const double width = canvas.width();
    const double height = canvas.height();
    const double line = metrics.height(font);
    const std::vector<double> magnitude = magnitude_db();
    const double top = m_normalized || magnitude.empty() ? 0.0 : std::max(0.0, *std::ranges::max_element(magnitude)) + 1.0;
    const std::vector<double> dbTicks = nice_ticks(m_floorDb, top, 6);
    const std::vector<double> degreeTicks{-180.0, -90.0, 0.0, 90.0, 180.0};
    const double nyquist = m_nyquist > 0.0 ? m_nyquist : 1.0;
    const std::vector<double> xTicks = nice_ticks(0.0, nyquist, 6);
    const bool withDelay = !m_delay.empty();
    const bool withImpulse = !m_impulse.empty();
    const bool withPhase = !m_phase.empty() && !withDelay;
    const bool stacked = withDelay || withImpulse;

    // The range of the delay panel: its values with a margin, at least 1 ms around a constant
    double delayLow = 0.0;
    double delayHigh = 0.0;
    if (withDelay) {
        delayLow = std::numeric_limits<double>::infinity();
        delayHigh = -std::numeric_limits<double>::infinity();
        for (double v : m_delay) {
            if (!std::isnan(v)) {
                delayLow = std::min(delayLow, v);
                delayHigh = std::max(delayHigh, v);
            }
        }
        if (!std::isfinite(delayLow)) {
            delayLow = delayHigh = 0.0;
        }
        const bool flat = delayHigh - delayLow < 1.0;
        const double span = std::max(delayHigh - delayLow, 1.0);
        delayLow -= 0.05 * span + (flat ? 0.5 : 0.0);
        delayHigh += 0.05 * span + (flat ? 0.5 : 0.0);
    }
    const std::vector<double> delayTicks = withDelay ? nice_ticks(delayLow, delayHigh, 5) : std::vector<double>{};

    // The margins of a panel: its tick labels on the left, the last frequency label half outside on the right
    const auto leftMargin = [&](const std::vector<double>& ticks, const std::string& unit) {
        double tickWidth = 0.0;
        for (double v : ticks) {
            tickWidth = std::max(tickWidth, metrics.advance(font, tick_label(v) + unit));
        }
        return tickWidth + 14;
    };
    const double lastLabel = xTicks.empty() ? 0.0 : metrics.advance(font, tick_label(xTicks.back()) + " Hz") / 2.0;
    const double mRight = std::max(16.0, lastLabel + 4);
    // Put the level labels outside the data rectangle. Near 0 dB the gap between
    // references can be much smaller than one line of text.
    std::vector<double> levels;
    double levelMargin = mRight;
    for (double db : m_levels) {
        if (db > m_floorDb && db < top) {
            levels.push_back(db);
            levelMargin = std::max(levelMargin, metrics.advance(font, tick_label(db) + " dB") + 22.0);
        }
    }
    std::ranges::sort(levels);
    levels.erase(std::unique(levels.begin(), levels.end()), levels.end());
    const double mTitle = m_title.empty() ? line : 2 * line + 8;
    const double heading = line + 6;
    const double mBottom = line + 14;
    Font headingFont = font;
    headingFont.bold = true;
    const auto headingOver = [&](const Rect& area, const std::string& text) {
        canvas.set_font(headingFont);
        canvas.set_pen(m_foreground);
        canvas.draw_text(Rect{area.left(), area.top() - heading, area.width, line + 2}, Align::Center, text);
    };

    canvas.save();
    canvas.set_antialiasing(true);
    if (!m_title.empty()) {
        // Larger and bold; in a narrow figure at the size of the tick labels, cut with an ellipsis if it still does not fit
        Font titleFont = scaled_font(font, 1.25, metrics);
        titleFont.bold = true;
        if (metrics.advance(titleFont, m_title) > width - 8.0) {
            titleFont = font;
            titleFont.bold = true;
        }
        std::string title = m_title;
        while (title.size() > 1 && metrics.advance(titleFont, title + "\xE2\x80\xA6") > width - 8.0) {
            title.pop_back();
            while (!title.empty() && (static_cast<unsigned char>(title.back()) & 0xC0) == 0x80) {
                title.pop_back(); // a continuation byte of UTF-8
            }
            if (!title.empty() && (static_cast<unsigned char>(title.back()) & 0x80) != 0) {
                title.pop_back(); // the lead byte
            }
        }
        canvas.set_font(titleFont);
        canvas.set_pen(m_foreground);
        canvas.draw_text(Rect{0, 4, width, mTitle - 4}, Align::Center, title == m_title ? title : title + "\xE2\x80\xA6");
    }
    const auto drawLevels = [&](const Rect& area) {
        if (levels.empty()) {
            return;
        }
        const double spacing = line + 2.0;
        const bool fit = area.height >= spacing * static_cast<double>(levels.size());
        double next = area.top() + spacing / 2.0;
        Color reference = m_foreground;
        reference.a = 170;
        for (auto i = levels.size(); i > 0; --i) {
            const double db = levels[i - 1];
            const double y = area.top() + (top - db) / (top - m_floorDb) * area.height;
            canvas.set_pen(Pen{reference, 1, LineStyle::Dash, LineCap::Flat});
            canvas.draw_line({area.left(), y}, {area.right(), y});
            if (fit) {
                const double bottom = area.bottom() - (static_cast<double>(i) - 0.5) * spacing;
                const double middle = std::max(next, std::min(y, bottom));
                canvas.set_pen(Pen{reference, 1, LineStyle::Solid, LineCap::Flat});
                canvas.draw_line({area.right(), y}, {area.right() + 10, middle});
                canvas.set_pen(m_foreground);
                canvas.draw_text(Rect{area.right() + 14, middle - line / 2.0, levelMargin - 18, line},
                                 Align::Left | Align::VCenter, tick_label(db) + " dB");
                next = middle + spacing;
            }
        }
    };
    if (!stacked) {
        const double mTop = withPhase ? mTitle + heading : mTitle;
        const double panelWidth = withPhase ? width / 2.0 : width;
        const auto panelArea = [&](double left, double margin) {
            return Rect{left + margin, mTop, panelWidth - margin - mRight, height - mTop - mBottom};
        };
        auto magnitudeArea = panelArea(0.0, leftMargin(dbTicks, " dB"));
        magnitudeArea.width -= levelMargin - mRight;
        const Rect phaseArea = panelArea(panelWidth, leftMargin(degreeTicks, "°"));
        if (magnitudeArea.empty() || (withPhase && phaseArea.empty())) {
            canvas.restore();
            return;
        }
        if (withPhase) {
            headingOver(magnitudeArea, "Magnitude");
            headingOver(phaseArea, "Phase");
        }
        drawPanel(canvas, 0.0, magnitudeArea, magnitude, m_floorDb, top, dbTicks, " dB", m_foreground, metrics, font);
        drawLevels(magnitudeArea);
        if (withPhase) {
            drawPanel(canvas, panelWidth, phaseArea, m_phase, -180.0, 180.0, degreeTicks, "°", m_phaseColor, metrics, font);
        }
        canvas.restore();
        return;
    }
    // Magnitude across the top, the phase or group delay and the impulse response side by side below
    const bool lower = withDelay || withPhase;
    const double rowHeight = (height - mTitle - 2 * heading - 2 * mBottom) / 2.0;
    const double magnitudeHeight = rowHeight * 1.25;
    const double bottomHeight = rowHeight * 0.75;
    const Rect magnitudeArea{leftMargin(dbTicks, " dB"), mTitle + heading, width - leftMargin(dbTicks, " dB") - levelMargin, magnitudeHeight};
    const double rowTop = magnitudeArea.bottom() + mBottom + heading;
    const double half = lower && withImpulse ? width / 2.0 : width;
    const Rect lowerArea = lower ? Rect{leftMargin(withDelay ? delayTicks : degreeTicks, withDelay ? " ms" : "°"), rowTop,
                                        half - leftMargin(withDelay ? delayTicks : degreeTicks, withDelay ? " ms" : "°") - mRight, bottomHeight}
                                 : Rect{};
    const double impulseLeft = lower ? half : 0.0;
    const Rect impulseArea{impulseLeft + leftMargin(nice_ticks(-1.0, 1.0, 4), ""), rowTop, width - impulseLeft - leftMargin(nice_ticks(-1.0, 1.0, 4), "") - mRight,
                           bottomHeight};
    if (magnitudeArea.empty() || magnitudeHeight < 4 * line || (lower && lowerArea.empty()) || (withImpulse && impulseArea.empty())) {
        canvas.restore();
        return;
    }
    headingOver(magnitudeArea, m_normalized ? "Magnitude (dB re maximum)" : "Magnitude (dB re 1)");
    drawPanel(canvas, 0.0, magnitudeArea, magnitude, m_floorDb, top, dbTicks, " dB", m_foreground, metrics, font);
    drawLevels(magnitudeArea);
    if (withDelay) {
        headingOver(lowerArea, "Group delay");
        drawPanel(canvas, 0.0, lowerArea, m_delay, delayLow, delayHigh, delayTicks, " ms", m_phaseColor, metrics, font);
    } else if (withPhase) {
        headingOver(lowerArea, "Phase");
        drawPanel(canvas, 0.0, lowerArea, m_phase, -180.0, 180.0, degreeTicks, "°", m_phaseColor, metrics, font);
    }
    if (withImpulse) {
        headingOver(impulseArea, "Impulse response");
        drawImpulse(canvas, impulseLeft, impulseArea, metrics, font);
    }
    canvas.restore();
}

//=============================================================================================================

void FilterResponsePlot::drawPanel(Canvas& canvas, double frameLeft, const Rect& area, const std::vector<double>& values,
                                   double low, double high, const std::vector<double>& yTicks, const std::string& unit, Color line,
                                   const TextMetrics& metrics, const Font& font) const
{
    const double lineHeight = metrics.height(font);
    const double nyquist = m_nyquist > 0.0 ? m_nyquist : 1.0;
    // As many frequency labels as fit side by side, at most six
    const double labelWidth = metrics.advance(font, tick_label(nyquist) + " Hz") + 16.0;
    const int fitting = labelWidth > 0.0 ? static_cast<int>(area.width / labelWidth) : 6;
    const std::vector<double> xTicks = nice_ticks(0.0, nyquist, std::clamp(fitting, 2, 6));
    const auto toPixelX = [&](double hz) {
        return area.left() + hz / nyquist * area.width;
    };
    const auto toPixelY = [&](double v) {
        return area.top() + (high - v) / (high - low) * area.height;
    };

    Color grid = m_foreground;
    grid.a = 90;
    canvas.set_font(font);
    for (double v : yTicks) {
        const double py = toPixelY(v);
        canvas.set_pen(Pen{grid, 1, LineStyle::Dot, LineCap::Flat});
        canvas.draw_line({area.left(), py}, {area.right(), py});
        canvas.set_pen(m_foreground);
        canvas.draw_text(Rect{frameLeft, py - lineHeight, area.left() - 8 - frameLeft, 2 * lineHeight},
                         Align::Right | Align::VCenter, tick_label(v) + unit);
    }
    for (double v : xTicks) {
        const double px = toPixelX(v);
        canvas.set_pen(Pen{grid, 1, LineStyle::Dot, LineCap::Flat});
        canvas.draw_line({px, area.top()}, {px, area.bottom()});
        canvas.set_pen(m_foreground);
        canvas.draw_text(Rect{px - 60, area.bottom() + 6, 120, lineHeight}, Align::HCenter | Align::Top,
                         tick_label(v) + " Hz");
    }

    canvas.save();
    canvas.clip_rect(area);
    if (values.size() >= 2) {
        // Undefined values (NaN, e.g. a group delay where the gain vanishes) break the line
        const double last = static_cast<double>(values.size() - 1);
        std::vector<Point> points;
        canvas.set_pen(Pen{line, 2, LineStyle::Solid, LineCap::Round, LineJoin::Round});
        const auto flush = [&]() {
            if (points.size() >= 2) {
                canvas.draw_polyline(points);
            }
            points.clear();
        };
        if (values.size() <= static_cast<std::size_t>(2 * area.width)) {
            for (std::size_t i = 0; i < values.size(); ++i) {
                if (std::isnan(values[i])) {
                    flush();
                    continue;
                }
                points.push_back({toPixelX(static_cast<double>(i) / last * nyquist), toPixelY(values[i])});
            }
        } else {
            // One pixel column per step: its lowest and highest value, in the order they occur
            const int columns = std::max(1, static_cast<int>(area.width));
            for (int c = 0; c < columns; ++c) {
                const auto from = static_cast<std::size_t>(static_cast<double>(c) / columns * last);
                const auto to = std::min(values.size(), std::max(from + 1, static_cast<std::size_t>(static_cast<double>(c + 1) / columns * last)));
                std::size_t lowest = to;
                std::size_t highest = to;
                for (std::size_t i = from; i < to; ++i) {
                    if (!std::isnan(values[i])) {
                        lowest = lowest == to || values[i] < values[lowest] ? i : lowest;
                        highest = highest == to || values[i] >= values[highest] ? i : highest; // the last largest, as std::minmax_element
                    }
                }
                if (lowest == to) {
                    flush();
                    continue;
                }
                const double px = area.left() + (c + 0.5);
                const bool lowFirst = lowest < highest;
                points.push_back({px, toPixelY(values[lowFirst ? lowest : highest])});
                points.push_back({px, toPixelY(values[lowFirst ? highest : lowest])});
            }
        }
        flush();
    }
    canvas.set_pen(Pen{m_cutoff, 2, LineStyle::Solid, LineCap::Flat});
    for (double hz : m_cutoffs) {
        if (hz >= 0.0 && hz <= nyquist) {
            canvas.draw_line({toPixelX(hz), area.top()}, {toPixelX(hz), area.bottom()});
        }
    }
    canvas.set_pen(Pen{m_cutoff, 1.5, LineStyle::Dash, LineCap::Flat});
    for (double hz : m_stopEdges) {
        if (hz >= 0.0 && hz <= nyquist) {
            canvas.draw_line({toPixelX(hz), area.top()}, {toPixelX(hz), area.bottom()});
        }
    }
    canvas.restore();

    canvas.set_pen(Pen{m_foreground, 1});
    canvas.set_brush(Brush{});
    canvas.draw_rect(area);
}

//=============================================================================================================

void FilterResponsePlot::drawImpulse(Canvas& canvas, double frameLeft, const Rect& area, const TextMetrics& metrics, const Font& font) const
{
    const double lineHeight = metrics.height(font);
    const double first = m_impulseTimes.front() * 1000.0;
    const double last = std::max(m_impulseTimes.back() * 1000.0, first + 1e-6);
    double largest = 0.0;
    for (double v : m_impulse) {
        largest = std::max(largest, std::abs(v));
    }
    largest = largest > 0.0 ? largest * 1.1 : 1.0;
    const std::vector<double> yTicks = nice_ticks(-largest, largest, 4);
    const double labelWidth = std::max(metrics.advance(font, tick_label(last) + " ms"), metrics.advance(font, tick_label(first) + " ms")) + 24.0;
    const int fitting = labelWidth > 0.0 ? static_cast<int>(area.width / labelWidth) : 5;
    const std::vector<double> xTicks = nice_ticks(first, last, std::clamp(fitting, 2, 5));
    const auto toPixelX = [&](double ms) {
        return area.left() + (ms - first) / (last - first) * area.width;
    };
    const auto toPixelY = [&](double v) {
        return area.top() + (largest - v) / (2.0 * largest) * area.height;
    };
    Color grid = m_foreground;
    grid.a = 90;
    canvas.set_font(font);
    for (double v : yTicks) {
        const double py = toPixelY(v);
        canvas.set_pen(Pen{grid, 1, LineStyle::Dot, LineCap::Flat});
        canvas.draw_line({area.left(), py}, {area.right(), py});
        canvas.set_pen(m_foreground);
        canvas.draw_text(Rect{frameLeft, py - lineHeight, area.left() - 8 - frameLeft, 2 * lineHeight}, Align::Right | Align::VCenter, tick_label(v));
    }
    // Labels that would overlap the one before are left out; their grid lines stay
    double labelsEnd = -1e9;
    for (double v : xTicks) {
        const double px = toPixelX(v);
        canvas.set_pen(Pen{grid, 1, LineStyle::Dot, LineCap::Flat});
        canvas.draw_line({px, area.top()}, {px, area.bottom()});
        const std::string label = tick_label(v) + " ms";
        const double width = metrics.advance(font, label);
        if (px - width / 2.0 >= labelsEnd + 6.0) {
            canvas.set_pen(m_foreground);
            canvas.draw_text(Rect{px - width / 2.0 - 2.0, area.bottom() + 6, width + 4.0, lineHeight}, Align::HCenter | Align::Top, label);
            labelsEnd = px + width / 2.0;
        }
    }
    canvas.save();
    canvas.clip_rect(area);
    // The impulse at t = 0
    if (first <= 0.0 && last >= 0.0) {
        canvas.set_pen(Pen{m_cutoff, 1, LineStyle::Dash, LineCap::Flat});
        canvas.draw_line({toPixelX(0.0), area.top()}, {toPixelX(0.0), area.bottom()});
    }
    std::vector<Point> points;
    const auto columns = static_cast<std::size_t>(std::max(1.0, area.width));
    if (m_impulse.size() <= 2 * columns) {
        for (std::size_t i = 0; i < m_impulse.size(); ++i) {
            points.push_back({toPixelX(m_impulseTimes[i] * 1000.0), toPixelY(m_impulse[i])});
        }
    } else {
        // One pixel column per step: its lowest and highest value, in the order they occur
        for (std::size_t c = 0; c < columns; ++c) {
            const std::size_t from = c * m_impulse.size() / columns;
            const std::size_t to = std::max(from + 1, (c + 1) * m_impulse.size() / columns);
            const auto [lowest, highest] = std::minmax_element(m_impulse.begin() + static_cast<std::ptrdiff_t>(from), m_impulse.begin() + static_cast<std::ptrdiff_t>(to));
            const double px = area.left() + static_cast<double>(c) + 0.5;
            const bool lowFirst = lowest < highest;
            points.push_back({px, toPixelY(lowFirst ? *lowest : *highest)});
            points.push_back({px, toPixelY(lowFirst ? *highest : *lowest)});
        }
    }
    canvas.set_pen(Pen{m_foreground, 1.5, LineStyle::Solid, LineCap::Round, LineJoin::Round});
    canvas.draw_polyline(points);
    canvas.restore();
    canvas.set_pen(Pen{m_foreground, 1});
    canvas.set_brush(Brush{});
    canvas.draw_rect(area);
}

//=============================================================================================================

DisplayList FilterResponsePlot::render(double width, double height, const TextMetrics& metrics, const Font& font) const
{
    Canvas canvas(width, height, Color::white());
    draw(canvas, metrics, font);
    return canvas.take();
}
