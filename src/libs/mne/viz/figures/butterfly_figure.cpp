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
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstddef>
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
            const auto color = m_colors.find(average.comment);
            trace.color = color != m_colors.end() ? color->second : m_signalColor;
            drawn.traces.push_back(std::move(trace));
        }
        channels.push_back(std::move(drawn));
    }
    plot.set_channels(std::move(channels));
    return plot;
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

void ButterflyFigure::draw(Canvas& canvas, const TextMetrics& /*metrics*/, const Font& font) const
{
    plot().draw(canvas, font);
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

bool ButterflyFigure::double_click(Point /*point*/)
{
    if (!m_doubleClick) {
        return false;
    }
    m_doubleClick();
    return true;
}
