//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     butterfly_figure.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    ButterflyFigure class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "butterfly_figure.h"
#include "canvas.h"
#include "channel_scale.h"
#include "text_metrics.h"
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

bool value_or_false(const std::map<std::string, bool>& map, const std::string& key)
{
    const auto it = map.find(key);
    return it != map.end() && it->second;
}

// Unit of the amplitude axis of a channel and the factor from its SI values
struct AmplitudeUnit
{
    const char* name;
    double factor;
    int decimals;
};

AmplitudeUnit amplitude_unit(int kind, int unit)
{
    if (kind == FIFFV_MEG_CH) {
        return unit == FIFF_UNIT_T_M ? AmplitudeUnit{"fT/cm", 1e13, 1} : AmplitudeUnit{"fT", 1e15, 1};
    }
    if (kind == FIFFV_EEG_CH || kind == FIFFV_EOG_CH) {
        return {"µV", 1e6, 2};
    }
    return {"", 1.0, 3};
}

// Colour of the global field power of averages without a colour of their own
constexpr Color kGFPColor{108, 92, 231};

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void ButterflyFigure::set_channels(std::vector<Channel> channels)
{
    m_channels = std::move(channels);
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_timing(Timing timing)
{
    m_timing = timing;
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_scale_map(std::map<int, float> scales)
{
    m_scales = std::move(scales);
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_modality_map(std::map<std::string, bool> modalities)
{
    m_modalities = std::move(modalities);
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_selected_channels(std::vector<int> rows)
{
    m_selection = std::move(rows);
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_average_activation(std::map<std::string, bool> activation)
{
    m_activation = std::move(activation);
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_average_colors(std::map<std::string, Color> colors)
{
    m_colors = std::move(colors);
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_signal_color(Color color)
{
    m_signalColor = color;
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_background(Color color)
{
    m_background = color;
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_foreground(Color color)
{
    m_foreground = color;
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_axes(bool shown)
{
    m_axes = shown;
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_title(std::string title)
{
    m_title = std::move(title);
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_gfp(bool shown)
{
    m_gfp = shown;
    changed();
}

//=============================================================================================================

void ButterflyFigure::set_double_click_handler(std::function<void()> handler)
{
    m_doubleClick = std::move(handler);
}

//=============================================================================================================

bool ButterflyFigure::shown(int row) const
{
    if (row < 0 || row >= static_cast<int>(m_channels.size()) || std::ranges::find(m_selection, row) == m_selection.end()) {
        return false;
    }
    const Channel& channel = m_channels[static_cast<std::size_t>(row)];
    switch (channel.kind) {
        case FIFFV_MEG_CH:
            return (channel.unit == FIFF_UNIT_T_M && value_or_false(m_modalities, "GRAD")) ||
                (channel.unit == FIFF_UNIT_T && value_or_false(m_modalities, "MAG"));
        case FIFFV_EEG_CH:
            return value_or_false(m_modalities, "EEG");
        case FIFFV_EOG_CH:
            return value_or_false(m_modalities, "EOG");
        case FIFFV_MISC_CH:
            return value_or_false(m_modalities, "MISC");
        default:
            return false;
    }
}

//=============================================================================================================

ButterflyPlot ButterflyFigure::plot() const
{
    ButterflyPlot plot;
    plot.set_background(m_background);
    plot.set_foreground(m_foreground);
    plot.set_timing(m_timing.samples, m_timing.pre_stim_samples, m_timing.sfreq);
    plot.set_baseline(m_timing.baseline_from, m_timing.baseline_to);
    plot.set_time_spacers(m_timing.time_spacers);
    plot.set_frozen(m_timing.frozen);

    std::vector<ButterflyPlot::Channel> channels;
    channels.reserve(m_selection.size());
    for (int row = 0; row < static_cast<int>(m_channels.size()); ++row) {
        if (!shown(row)) {
            continue;
        }
        const Channel& channel = m_channels[static_cast<std::size_t>(row)];
        ButterflyPlot::Channel drawn;
        drawn.max_value = channel_scale(m_scales, channel.kind, channel.unit);
        drawn.bad = channel.bad;
        drawn.traces.reserve(channel.averages.size());
        for (const Average& average : channel.averages) {
            if (!average.data || !value_or_false(m_activation, average.comment)) {
                continue;
            }
            ButterflyPlot::Trace trace;
            trace.samples.reserve(static_cast<std::size_t>(average.samples));
            for (int sample = 0; sample < average.samples; ++sample) {
                trace.samples.push_back(average.data[static_cast<std::ptrdiff_t>(sample) * average.stride]);
            }
            if (channel.color) {
                trace.color = *channel.color;
            } else {
                const auto color = m_colors.find(average.comment);
                trace.color = color != m_colors.end() ? color->second : m_signalColor;
            }
            drawn.traces.push_back(std::move(trace));
        }
        channels.push_back(std::move(drawn));
    }
    plot.set_channels(std::move(channels));

    // The first shown channel picks the amplitude axis
    if (m_axes) {
        ButterflyPlot::Axes axes;
        axes.title = m_title;
        for (int row = 0; row < static_cast<int>(m_channels.size()); ++row) {
            if (shown(row)) {
                const Channel& channel = m_channels[static_cast<std::size_t>(row)];
                const AmplitudeUnit unit = amplitude_unit(channel.kind, channel.unit);
                axes.unit = unit.name;
                axes.unit_factor = unit.factor;
                axes.max_value = channel_scale(m_scales, channel.kind, channel.unit);
                break;
            }
        }
        plot.set_axes(std::move(axes));
    }
    if (m_gfp) {
        plot.set_gfp(gfp());
    }
    return plot;
}

//=============================================================================================================

std::vector<ButterflyPlot::Trace> ButterflyFigure::gfp() const
{
    // Sums of squares per active average, in the order the averages first appear
    std::vector<std::string> comments;
    std::map<std::string, std::vector<double>> sums;
    std::map<std::string, int> counts;
    for (int row = 0; row < static_cast<int>(m_channels.size()); ++row) {
        const Channel& channel = m_channels[static_cast<std::size_t>(row)];
        if (!shown(row) || channel.bad) {
            continue;
        }
        for (const Average& average : channel.averages) {
            if (!average.data || average.samples <= 0 || !value_or_false(m_activation, average.comment)) {
                continue;
            }
            std::vector<double>& sum = sums[average.comment];
            if (sum.empty()) {
                comments.push_back(average.comment);
                sum.assign(static_cast<std::size_t>(average.samples), 0.0);
            }
            const int samples = std::min(average.samples, static_cast<int>(sum.size()));
            for (int sample = 0; sample < samples; ++sample) {
                const double value = average.data[static_cast<std::ptrdiff_t>(sample) * average.stride];
                sum[static_cast<std::size_t>(sample)] += value * value;
            }
            ++counts[average.comment];
        }
    }

    std::vector<ButterflyPlot::Trace> traces;
    traces.reserve(comments.size());
    for (const std::string& comment : comments) {
        const std::vector<double>& sum = sums[comment];
        const double count = counts[comment];
        ButterflyPlot::Trace trace;
        trace.samples.reserve(sum.size());
        for (const double squares : sum) {
            trace.samples.push_back(std::sqrt(squares / count));
        }
        const auto color = m_colors.find(comment);
        trace.color = color != m_colors.end() ? color->second : kGFPColor;
        traces.push_back(std::move(trace));
    }
    return traces;
}

//=============================================================================================================

DisplayList ButterflyFigure::picture(double width, double height, const Font& font) const
{
    return plot().render(width, height, font);
}

//=============================================================================================================

Rect ButterflyFigure::bounds() const
{
    return {0.0, 0.0, m_width, m_height};
}

//=============================================================================================================

void ButterflyFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& font) const
{
    const ButterflyPlot drawn = plot();
    drawn.draw(canvas, font);
    if (m_axes && m_cursor) {
        drawCursor(canvas, drawn, metrics, font);
    }
}

//=============================================================================================================

void ButterflyFigure::drawCursor(Canvas& canvas, const ButterflyPlot& plot, const TextMetrics& metrics,
                                 const Font& font) const
{
    const double width = canvas.width();
    const double height = canvas.height();
    const Rect area = plot.plot_area(width, height);
    const Point at = *m_cursor;
    if (!area.contains(at) || !plot.axes()) {
        return;
    }
    const ButterflyPlot::Axes& axes = *plot.axes();
    int decimals = 3;
    for (int row = 0; row < static_cast<int>(m_channels.size()); ++row) {
        if (shown(row)) {
            const Channel& channel = m_channels[static_cast<std::size_t>(row)];
            decimals = amplitude_unit(channel.kind, channel.unit).decimals;
            break;
        }
    }
    const double ms = plot.time_at(at.x, width, height) * 1000.0;
    const double value = plot.value_at(at.y, width, height) * axes.unit_factor;
    std::string label = std::format("{:.1f} ms, {:.{}f}", ms, value, decimals);
    if (!axes.unit.empty()) {
        label += " " + axes.unit;
    }

    canvas.save();
    canvas.set_antialiasing(true);
    canvas.set_pen(Pen{Color{0, 0, 0, 150}, 1, LineStyle::Dash, LineCap::Flat});
    canvas.draw_line({at.x, area.top()}, {at.x, area.bottom()});
    canvas.draw_line({area.left(), at.y}, {area.right(), at.y});

    // The label next to the crosshair, kept inside the traces
    const double boxWidth = metrics.advance(font, label) + 8.0;
    const double boxHeight = metrics.height(font) + 4.0;
    double x = at.x + 10.0;
    double y = at.y - 20.0;
    if (x + boxWidth > area.right()) {
        x = at.x - boxWidth - 10.0;
    }
    if (y < area.top()) {
        y = at.y + 5.0;
    }
    const Rect box{x, y, boxWidth, boxHeight};
    canvas.fill_rect(box, Brush::solid(Color{255, 255, 255, 200}));
    canvas.set_font(font);
    canvas.set_pen(Pen{Color::black(), 1});
    canvas.draw_text(box, Align::Center, label);
    canvas.restore();
}

//=============================================================================================================

bool ButterflyFigure::zoomable() const
{
    return false;
}

//=============================================================================================================

void ButterflyFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

void ButterflyFigure::hover(std::optional<Point> point)
{
    if (point == m_cursor) {
        return;
    }
    m_cursor = point;
    if (m_axes) {
        changed();
    }
}

//=============================================================================================================

bool ButterflyFigure::double_click(Point /*point*/)
{
    if (!m_doubleClick) {
        return false;
    }
    m_doubleClick();
    return true;
}
