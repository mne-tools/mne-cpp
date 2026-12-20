//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     trace_browser.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of TraceBrowserLayout, TraceScrollBar, the time ruler ticks and TraceChannelOrder.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "trace_browser.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <numeric>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATIC HELPERS
//=============================================================================================================

namespace
{

// The same intervals as the time ticks of the traces' grid, so the ruler and the grid line up
constexpr std::array<double, 10> kNiceIntervals = {0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0};
constexpr double kMinMajorPx = 80.0;
constexpr int kMinorPerMajor = 5;

// Canonical order of sort_by_type(); other types follow
constexpr std::array<std::string_view, 8> kTypeOrder = {"MEG grad", "MEG mag", "EEG", "EOG", "ECG", "EMG", "STIM", "MISC"};

// Half-open containment, so that a point on a shared edge belongs to one part only
bool inside(const Rect& rect, double x, double y)
{
    return !rect.empty() && x >= rect.x && x < rect.right() && y >= rect.y && y < rect.bottom();
}

Rect make_rect(double x, double y, double width, double height)
{
    return {x, y, std::max(width, 0.0), std::max(height, 0.0)};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TraceBrowserLayout TraceBrowserLayout::compute(double width, double height, const TraceBrowserMetrics& metrics, bool overview_visible)
{
    TraceBrowserLayout layout;
    width = std::max(width, 0.0);
    height = std::max(height, 0.0);
    const double label = std::min(metrics.label_width, width);
    const double bar = metrics.scrollbar_thickness;
    const double ruler = std::min(metrics.ruler_height(), height);
    const double overview = overview_visible ? metrics.overview_height : 0.0;
    const double traceWidth = std::max(width - label - bar, 0.0);
    const double traceHeight = std::max(height - ruler - overview - bar, 0.0);
    const double bottom = ruler + traceHeight;

    layout.header = make_rect(0.0, 0.0, label, ruler);
    layout.ruler = make_rect(label, 0.0, traceWidth, ruler);
    layout.corner = make_rect(label + traceWidth, 0.0, width - label - traceWidth, ruler);
    layout.labels = make_rect(0.0, ruler, label, traceHeight);
    layout.traces = make_rect(label, ruler, traceWidth, traceHeight);
    layout.channel_scrollbar = make_rect(label + traceWidth, ruler, width - label - traceWidth, traceHeight);
    layout.overview = make_rect(0.0, bottom, width, std::min(overview, height - bottom));
    const double barTop = bottom + layout.overview.height;
    const double button = std::min(metrics.mode_button_width, width);
    layout.time_scrollbar = make_rect(0.0, barTop, width - button, height - barTop);
    layout.scroll_mode_button = make_rect(width - button, barTop, button, height - barTop);
    return layout;
}

//=============================================================================================================

TraceBrowserPart TraceBrowserLayout::hit_test(double x, double y) const
{
    constexpr std::array<TraceBrowserPart, 9> kParts = {
        TraceBrowserPart::Traces, TraceBrowserPart::Labels, TraceBrowserPart::Ruler, TraceBrowserPart::Header,
        TraceBrowserPart::Corner, TraceBrowserPart::ChannelScrollBar, TraceBrowserPart::Overview,
        TraceBrowserPart::TimeScrollBar, TraceBrowserPart::ScrollModeButton};
    for (const TraceBrowserPart part : kParts) {
        if (inside(rect_of(part), x, y)) {
            return part;
        }
    }
    return TraceBrowserPart::None;
}

//=============================================================================================================

Rect TraceBrowserLayout::rect_of(TraceBrowserPart part) const
{
    switch (part) {
        case TraceBrowserPart::Header:
            return header;
        case TraceBrowserPart::Labels:
            return labels;
        case TraceBrowserPart::Ruler:
            return ruler;
        case TraceBrowserPart::Corner:
            return corner;
        case TraceBrowserPart::Traces:
            return traces;
        case TraceBrowserPart::ChannelScrollBar:
            return channel_scrollbar;
        case TraceBrowserPart::Overview:
            return overview;
        case TraceBrowserPart::TimeScrollBar:
            return time_scrollbar;
        case TraceBrowserPart::ScrollModeButton:
            return scroll_mode_button;
        case TraceBrowserPart::None:
            break;
    }
    return {};
}

//=============================================================================================================

double TraceScrollBar::clamp(double v) const
{
    return std::clamp(v, minimum, std::max(minimum, maximum));
}

//=============================================================================================================

Rect TraceScrollBar::thumb(const Rect& track) const
{
    const double length = vertical ? track.height : track.width;
    const double range = std::max(maximum - minimum, 0.0);
    const double share = (range + page) > 0.0 ? std::max(page, 0.0) / (range + page) : 1.0;
    const double thumbLength = std::min(length, std::max(kMinThumb, length * share));
    const double offset = range > 0.0 ? (clamp(value) - minimum) / range * (length - thumbLength) : 0.0;
    if (vertical) {
        return {track.x, track.y + offset, track.width, thumbLength};
    }
    return {track.x + offset, track.y, thumbLength, track.height};
}

//=============================================================================================================

double TraceScrollBar::value_at(const Rect& track, double thumb_start) const
{
    const Rect current = thumb(track);
    const double free = vertical ? track.height - current.height : track.width - current.width;
    if (free <= 0.0) {
        return minimum;
    }
    const double offset = thumb_start - (vertical ? track.y : track.x);
    return clamp(minimum + offset / free * (maximum - minimum));
}

//=============================================================================================================

TraceScrollBar::Hit TraceScrollBar::hit(const Rect& track, double x, double y) const
{
    if (!inside(track, x, y)) {
        return Hit::None;
    }
    const Rect current = thumb(track);
    const double position = vertical ? y : x;
    const double start = vertical ? current.y : current.x;
    const double end = vertical ? current.bottom() : current.right();
    if (position < start) {
        return Hit::Before;
    }
    return position < end ? Hit::Thumb : Hit::After;
}

//=============================================================================================================

double mne::viz::trace_ruler_interval(double samples_per_pixel, double sfreq)
{
    if (samples_per_pixel <= 0.0 || sfreq <= 0.0) {
        return 0.0;
    }
    const double pixelsPerSecond = sfreq / samples_per_pixel;
    for (const double interval : kNiceIntervals) {
        if (interval * pixelsPerSecond >= kMinMajorPx) {
            return interval;
        }
    }
    return kNiceIntervals.back();
}

//=============================================================================================================

std::vector<TraceRulerTick> mne::viz::trace_ruler_ticks(double scroll_sample, double samples_per_pixel, double sfreq,
                                                        int first_file_sample, double width, TraceTimeFormat format)
{
    std::vector<TraceRulerTick> ticks;
    const double interval = trace_ruler_interval(samples_per_pixel, sfreq);
    if (interval <= 0.0 || width <= 0.0) {
        return ticks;
    }
    const double minorSamples = interval * sfreq / kMinorPerMajor;
    const double origin = first_file_sample;
    // Counting ticks from the origin keeps their positions exact however far the view scrolled
    const auto firstIndex = static_cast<long long>(std::floor((scroll_sample - origin) / minorSamples)) - 1;
    const auto lastIndex = static_cast<long long>(std::ceil((scroll_sample + (width + 2.0) * samples_per_pixel - origin) / minorSamples));
    ticks.reserve(static_cast<std::size_t>(std::max(lastIndex - firstIndex + 1, 0LL)));
    for (long long index = firstIndex; index <= lastIndex; ++index) {
        const double sample = origin + static_cast<double>(index) * minorSamples;
        const double x = (sample - scroll_sample) / samples_per_pixel;
        if (x < -2.0 || x > width + 2.0) {
            continue;
        }
        TraceRulerTick tick;
        tick.x = x;
        tick.sample = sample;
        tick.major = index % kMinorPerMajor == 0;
        const double elapsed = (sample - origin) / sfreq;
        if (tick.major && elapsed >= -interval * 0.5) {
            if (format == TraceTimeFormat::Samples) {
                tick.label = std::to_string(std::llround(sample));
            } else {
                tick.label = format_trace_time(elapsed, format);
            }
        }
        ticks.push_back(std::move(tick));
    }
    return ticks;
}

//=============================================================================================================

std::string mne::viz::format_trace_time(double seconds, TraceTimeFormat format)
{
    if (format == TraceTimeFormat::Clock && seconds >= 0.0) {
        const auto totalMs = std::llround(seconds * 1000.0);
        return std::format("{:02}:{:02}.{:03}", totalMs / 60000, (totalMs % 60000) / 1000, totalMs % 1000);
    }
    seconds = std::max(seconds, 0.0);
    if (seconds < 0.5e-5) {
        // The origin of the axis, which the neighbouring labels give in seconds
        return "0 s";
    }
    if (seconds >= 3600.0) {
        const auto whole = static_cast<long long>(seconds);
        return std::format("{}:{:02}:{:02}", whole / 3600, (whole % 3600) / 60, whole % 60);
    }
    if (seconds >= 60.0) {
        const auto minutes = static_cast<long long>(seconds) / 60;
        return std::format("{}:{:04.1f}", minutes, seconds - static_cast<double>(minutes) * 60.0);
    }
    if (seconds >= 10.0) {
        return std::format("{} s", std::llround(seconds));
    }
    if (seconds >= 1.0) {
        return std::format("{:.1f} s", seconds);
    }
    if (seconds >= 0.1) {
        return std::format("{:.2f} s", seconds);
    }
    if (seconds >= 0.001) {
        return std::format("{:.1f} ms", seconds * 1e3);
    }
    return std::format("{:.2f} ms", seconds * 1e3);
}

//=============================================================================================================

void TraceChannelOrder::set_source(const TraceSource* source)
{
    m_source = source;
    refresh();
}

//=============================================================================================================

void TraceChannelOrder::set_order(std::vector<int> order)
{
    m_order = std::move(order);
    refresh();
}

//=============================================================================================================

void TraceChannelOrder::set_filter(std::vector<std::string> names)
{
    m_filter = std::move(names);
    refresh();
}

//=============================================================================================================

void TraceChannelOrder::set_hide_bad(bool hide)
{
    m_hideBad = hide;
    refresh();
}

//=============================================================================================================

bool TraceChannelOrder::refresh()
{
    std::vector<int> rows = compute_rows();
    if (rows == m_rows) {
        return false;
    }
    m_rows = std::move(rows);
    return true;
}

//=============================================================================================================

std::vector<int> TraceChannelOrder::compute_rows() const
{
    std::vector<int> rows;
    if (!m_source) {
        return rows;
    }
    const int count = m_source->channel_count();
    std::vector<int> candidates = m_order;
    if (candidates.empty()) {
        candidates.resize(static_cast<std::size_t>(std::max(count, 0)));
        std::iota(candidates.begin(), candidates.end(), 0);
    }
    rows.reserve(candidates.size());
    for (const int channel : candidates) {
        if (channel < 0 || channel >= count) {
            continue;
        }
        const std::optional<Channel> info = m_source->channel(channel);
        if (!info || (m_hideBad && info->bad)) {
            continue;
        }
        if (!m_filter.empty() && !m_source->is_virtual(channel) && std::ranges::find(m_filter, info->name) == m_filter.end()) {
            continue;
        }
        rows.push_back(channel);
    }
    return rows;
}

//=============================================================================================================

int TraceChannelOrder::actual(int row) const
{
    return row >= 0 && row < std::ssize(m_rows) ? m_rows[static_cast<std::size_t>(row)] : -1;
}

//=============================================================================================================

int TraceChannelOrder::row_of(int channel) const
{
    const auto it = std::ranges::find(m_rows, channel);
    return it == m_rows.end() ? -1 : static_cast<int>(it - m_rows.begin());
}

//=============================================================================================================

bool TraceChannelOrder::move(int from_row, int to_row)
{
    const int moved = actual(from_row);
    const int target = actual(to_row);
    if (moved < 0 || target < 0 || moved == target || !m_source) {
        return false;
    }
    std::vector<int> order = m_order;
    if (order.empty()) {
        order.resize(static_cast<std::size_t>(m_source->channel_count()));
        std::iota(order.begin(), order.end(), 0);
    }
    order.erase(std::ranges::find(order, moved));
    auto at = std::ranges::find(order, target);
    if (at == order.end()) {
        return false;
    }
    // Moving down puts the channel after the target, moving up before it, as a list view drops
    if (to_row > from_row) {
        ++at;
    }
    order.insert(at, moved);
    set_order(std::move(order));
    return true;
}

//=============================================================================================================

void TraceChannelOrder::sort_by_type()
{
    if (!m_source) {
        return;
    }
    const auto rank = [this](int channel) {
        const std::optional<Channel> info = m_source->channel(channel);
        return info ? static_cast<int>(std::ranges::find(kTypeOrder, info->type_label) - kTypeOrder.begin())
                    : static_cast<int>(kTypeOrder.size());
    };
    std::vector<int> order(static_cast<std::size_t>(std::max(m_source->channel_count(), 0)));
    std::iota(order.begin(), order.end(), 0);
    std::ranges::stable_sort(order, {}, rank);
    set_order(std::move(order));
}

//=============================================================================================================

int TraceChannelOrder::channel_count() const
{
    return static_cast<int>(m_rows.size());
}

//=============================================================================================================

std::optional<TraceSource::Channel> TraceChannelOrder::channel(int index) const
{
    const int ch = actual(index);
    return m_source && ch >= 0 ? m_source->channel(ch) : std::nullopt;
}

//=============================================================================================================

float TraceChannelOrder::value_at(int index, int sample) const
{
    const int ch = actual(index);
    return m_source && ch >= 0 ? m_source->value_at(ch, sample) : 0.f;
}

//=============================================================================================================

int TraceChannelOrder::first_sample() const
{
    return m_source ? m_source->first_sample() : 0;
}

//=============================================================================================================

int TraceChannelOrder::sample_count() const
{
    return m_source ? m_source->sample_count() : 0;
}

//=============================================================================================================

TraceVertices TraceChannelOrder::vertices(int index, int first, int last, int pixel_width) const
{
    const int ch = actual(index);
    if (!m_source || ch < 0) {
        return {first, {}};
    }
    return m_source->vertices(ch, first, last, pixel_width);
}

//=============================================================================================================

float TraceChannelOrder::rms(int index, int first, int last) const
{
    const int ch = actual(index);
    return m_source && ch >= 0 ? m_source->rms(ch, first, last) : 0.f;
}

//=============================================================================================================

bool TraceChannelOrder::is_virtual(int index) const
{
    const int ch = actual(index);
    return m_source && ch >= 0 && m_source->is_virtual(ch);
}
