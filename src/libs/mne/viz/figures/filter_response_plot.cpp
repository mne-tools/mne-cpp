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
    double largest = 0.0;
    for (double value : m_magnitude) {
        largest = std::max(largest, std::abs(value));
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
    const std::vector<double> dbTicks = nice_ticks(m_floorDb, 0.0, 6);
    const std::vector<double> degreeTicks{-180.0, -90.0, 0.0, 90.0, 180.0};
    const double nyquist = m_nyquist > 0.0 ? m_nyquist : 1.0;
    const std::vector<double> xTicks = nice_ticks(0.0, nyquist, 6);
    const bool withPhase = !m_phase.empty();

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
    const double mTitle = m_title.empty() ? line : 2 * line + 8;
    const double mTop = withPhase ? mTitle + line + 6 : mTitle;
    const double mBottom = line + 14;
    const double panelWidth = withPhase ? width / 2.0 : width;
    const auto panelArea = [&](double left, double margin) {
        return Rect{left + margin, mTop, panelWidth - margin - mRight, height - mTop - mBottom};
    };
    const Rect magnitudeArea = panelArea(0.0, leftMargin(dbTicks, " dB"));
    const Rect phaseArea = panelArea(panelWidth, leftMargin(degreeTicks, "°"));
    if (magnitudeArea.empty() || (withPhase && phaseArea.empty())) {
        return;
    }

    canvas.save();
    canvas.set_antialiasing(true);
    if (!m_title.empty()) {
        Font titleFont = scaled_font(font, 1.25, metrics);
        titleFont.bold = true;
        canvas.set_font(titleFont);
        canvas.set_pen(m_foreground);
        canvas.draw_text(Rect{0, 4, width, mTitle - 4}, Align::Center, m_title);
    }
    if (withPhase) {
        Font headingFont = font;
        headingFont.bold = true;
        canvas.set_font(headingFont);
        canvas.set_pen(m_foreground);
        canvas.draw_text(Rect{magnitudeArea.left(), mTitle, magnitudeArea.width, line + 2}, Align::Center, "Magnitude");
        canvas.draw_text(Rect{phaseArea.left(), mTitle, phaseArea.width, line + 2}, Align::Center, "Phase");
    }
    drawPanel(canvas, 0.0, magnitudeArea, magnitude_db(), m_floorDb, 0.0, dbTicks, " dB", m_foreground, metrics, font);
    if (withPhase) {
        drawPanel(canvas, panelWidth, phaseArea, m_phase, -180.0, 180.0, degreeTicks, "°", m_phaseColor, metrics, font);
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
    const std::vector<double> xTicks = nice_ticks(0.0, nyquist, 6);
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
        const double last = static_cast<double>(values.size() - 1);
        std::vector<Point> points;
        if (values.size() <= static_cast<std::size_t>(2 * area.width)) {
            points.reserve(values.size());
            for (std::size_t i = 0; i < values.size(); ++i) {
                points.push_back({toPixelX(static_cast<double>(i) / last * nyquist), toPixelY(values[i])});
            }
        } else {
            // One pixel column per step: its lowest and highest value, in the order they occur
            const int columns = std::max(1, static_cast<int>(area.width));
            points.reserve(2 * static_cast<std::size_t>(columns));
            for (int c = 0; c < columns; ++c) {
                const auto from = static_cast<std::size_t>(static_cast<double>(c) / columns * last);
                const auto to = std::max(from + 1, static_cast<std::size_t>(static_cast<double>(c + 1) / columns * last));
                const auto [lowest, highest] = std::minmax_element(values.begin() + static_cast<std::ptrdiff_t>(from),
                                                                   values.begin() + static_cast<std::ptrdiff_t>(std::min(to, values.size())));
                const double px = area.left() + (c + 0.5);
                const bool lowFirst = lowest < highest;
                points.push_back({px, toPixelY(lowFirst ? *lowest : *highest)});
                points.push_back({px, toPixelY(lowFirst ? *highest : *lowest)});
            }
        }
        canvas.set_pen(Pen{line, 2, LineStyle::Solid, LineCap::Round, LineJoin::Round});
        canvas.draw_polyline(points);
    }
    canvas.set_pen(Pen{m_cutoff, 2, LineStyle::Solid, LineCap::Flat});
    for (double hz : m_cutoffs) {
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

DisplayList FilterResponsePlot::render(double width, double height, const TextMetrics& metrics, const Font& font) const
{
    Canvas canvas(width, height, Color::white());
    draw(canvas, metrics, font);
    return canvas.take();
}
