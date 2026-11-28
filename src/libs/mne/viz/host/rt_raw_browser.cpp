//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     rt_raw_browser.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of RtRawBrowser.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "rt_raw_browser.h"
#include "../figures/canvas.h"
#include "../views/trace_geometry.h"
#include <mne/fiff/fiff_info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RtRawBrowser::RtRawBrowser()
{
    m_client.set_overview_visible(false);
    m_client.set_time_locked(true);

    TraceBrowserClient::Callbacks callbacks;
    callbacks.trace_double_clicked = [this](int /*row*/) {
        set_frozen(!frozen());
        if (m_callbacks.frozen_changed) {
            m_callbacks.frozen_changed(frozen());
        }
    };
    callbacks.channel_bad_toggled = [this](int channel, bool bad) {
        set_channel_bad(channel, bad);
    };
    m_client.set_callbacks(std::move(callbacks));

    m_source.set_trigger_callback([this](int count, const SweepTraceSource::TriggerMap& triggers) {
        if (m_callbacks.triggers_detected) {
            m_callbacks.triggers_detected(count, triggers);
        }
    });
}

//=============================================================================================================

void RtRawBrowser::set_callbacks(Callbacks callbacks)
{
    m_callbacks = std::move(callbacks);
}

//=============================================================================================================

void RtRawBrowser::init(std::shared_ptr<FiffInfo> info)
{
    const double sfreq = info ? info->sfreq : 0.0;
    m_source.set_info(std::move(info));
    m_source.set_sampling(sfreq > 0.0 ? sfreq : m_source.sfreq(), m_source.window_seconds(), true);
    m_client.set_source(&m_source);
    m_client.set_sfreq(m_source.sfreq());
    apply_window();
}

//=============================================================================================================

bool RtRawBrowser::add_data(std::span<const Eigen::MatrixXd> blocks)
{
    if (!m_source.add_data(blocks)) {
        return false;
    }
    refresh();
    return true;
}

//=============================================================================================================

void RtRawBrowser::refresh()
{
    update_markers();
    m_client.data_changed();
}

//=============================================================================================================

void RtRawBrowser::update_markers()
{
    std::vector<TraceMarkers::Event> events;
    const std::vector<std::pair<int, double>> triggers = m_source.visible_triggers();
    events.reserve(triggers.size());
    for (const auto& [column, value] : triggers) {
        const auto color = m_triggerColors.find(value);
        events.push_back({column, static_cast<int>(value), color != m_triggerColors.end() ? color->second : Color::black(), std::format("{:g}", value)});
    }
    m_client.set_events(std::move(events));
    m_client.set_sweep_cursor(m_source.cursor());
}

//=============================================================================================================

void RtRawBrowser::apply_window()
{
    const int window = m_source.window();
    m_client.set_file_bounds(0, std::max(window - 1, 0));
    m_client.set_window_seconds(m_source.sfreq() > 0.0 ? window / m_source.sfreq() : 0.0);
    m_client.scroll_to_sample(0, false);
    set_time_spacer(m_spacerMs);
    apply_rows();
    refresh();
}

//=============================================================================================================

void RtRawBrowser::apply_rows()
{
    // The rows shown follow bad markings, hiding and the filter
    m_client.data_changed();
    const int channels = std::max(m_client.channels().channel_count(), 1);
    m_client.view().set_visible_channel_count(std::clamp(static_cast<int>(std::lround(m_zoom)), 1, channels));
    m_client.data_changed();
}

//=============================================================================================================

void RtRawBrowser::set_window_size(int seconds)
{
    m_source.set_sampling(m_source.sfreq(), std::max(seconds, 1));
    apply_window();
}

//=============================================================================================================

void RtRawBrowser::set_zoom(double channels)
{
    m_zoom = std::max(channels, 1.0);
    apply_rows();
}

//=============================================================================================================

void RtRawBrowser::set_time_spacer(int milliseconds)
{
    m_spacerMs = milliseconds;
    const int perSecond = milliseconds > 0 ? std::max(1000 / milliseconds, 1) : 1;
    m_client.set_time_spacing(m_source.sfreq() / perSecond);
}

//=============================================================================================================

void RtRawBrowser::set_background_color(Color color)
{
    m_client.set_background_color(color);
}

//=============================================================================================================

void RtRawBrowser::set_signal_color(Color color)
{
    m_source.set_signal_color(color);
    m_client.data_changed();
}

//=============================================================================================================

void RtRawBrowser::set_scale_map(std::map<int, float> scale_map)
{
    m_source.set_scale_map(std::move(scale_map));
    m_client.data_changed();
}

//=============================================================================================================

void RtRawBrowser::set_hide_bad_channels(bool hide)
{
    m_client.set_hide_bad_channels(hide);
    apply_rows();
}

//=============================================================================================================

void RtRawBrowser::show_channels(std::vector<std::string> names)
{
    m_client.set_channel_filter(std::move(names));
    apply_rows();
}

//=============================================================================================================

void RtRawBrowser::set_channel_bad(int channel, bool bad)
{
    if (!m_source.set_channel_bad(channel, bad)) {
        return;
    }
    apply_rows();
    if (m_callbacks.channel_marking_changed) {
        m_callbacks.channel_marking_changed();
    }
}

//=============================================================================================================

void RtRawBrowser::set_trigger_info(std::map<double, Color> colors, bool active, const std::string& channel, double threshold)
{
    m_triggerColors = std::move(colors);
    m_source.set_trigger_detection(active, channel, threshold);
    update_markers();
}

//=============================================================================================================

void RtRawBrowser::set_frozen(bool frozen)
{
    m_source.set_frozen(frozen);
    refresh();
}

//=============================================================================================================

DisplayList RtRawBrowser::figure(int width, int height, const TextMetrics& metrics)
{
    Canvas canvas(width, height, m_client.background_color());
    draw_trace_figure(canvas, metrics, Font{}, m_client.view(), m_client.channels(), m_client.markers(), m_client.traces().style());
    return canvas.take();
}
