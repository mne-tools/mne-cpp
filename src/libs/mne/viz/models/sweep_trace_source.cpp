//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sweep_trace_source.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of SweepTraceSource.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sweep_trace_source.h"
#include "../views/trace_geometry.h"
#include <mne/base/log.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne;

namespace
{

std::string type_label(const ChannelInfo& info)
{
    switch (info.kind) {
        case FIFFV_MEG_CH:
            return info.unit == FIFF_UNIT_T_M ? "MEG grad" : "MEG mag";
        case FIFFV_REF_MEG_CH:
            return "MEG mag";
        case FIFFV_EEG_CH:
            return "EEG";
        case FIFFV_EOG_CH:
            return "EOG";
        case FIFFV_ECG_CH:
            return "ECG";
        case FIFFV_EMG_CH:
            return "EMG";
        case FIFFV_STIM_CH:
            return "STIM";
        default:
            return "MISC";
    }
}

std::vector<std::pair<int, double>> triggers_of(const SweepTraceSource::TriggerMap& map, int channel)
{
    const auto it = map.find(channel);
    return it != map.end() ? it->second : std::vector<std::pair<int, double>>{};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SweepTraceSource::SweepTraceSource()
: m_info(std::make_shared<Info>())
{
}

//=============================================================================================================

void SweepTraceSource::set_info(std::shared_ptr<Info> info)
{
    m_info = info ? std::move(info) : std::make_shared<Info>();
    m_sweep.resize(static_cast<int>(m_info->chs.size()), m_sweep.window(), true);
    m_display.set_info(m_info);
    m_triggerChannel.clear();
    m_triggers.clear();
    m_previousTriggers.clear();
}

//=============================================================================================================

void SweepTraceSource::load_sphara(const std::string& directory)
{
    m_display.load_sphara_bases(directory);
    update_sphara_options("BabyMEG", 270, 105);
}

//=============================================================================================================

void SweepTraceSource::set_sampling(double sfreq, int seconds, bool zero)
{
    m_sfreq = sfreq;
    m_seconds = seconds;
    m_sweep.resize(static_cast<int>(m_info->chs.size()), static_cast<int>(std::ceil(sfreq * seconds)), zero);
}

//=============================================================================================================

bool SweepTraceSource::add_data(std::span<const Eigen::MatrixXd> blocks)
{
    SweepBuffer::Matrix& raw = m_sweep.raw();
    SweepBuffer::Matrix& filtered = m_sweep.filtered();
    if (raw.cols() == 0) {
        return false;
    }

    const bool doSphara = m_display.applies_sphara(raw.rows());
    const bool doFilter = m_display.filtering();
    const int triggerChannel = m_display.trigger_channel();

    bool written = false;
    // Stream sample s goes to column s mod window
    for (const Eigen::MatrixXd& block : blocks) {
        if (block.rows() != raw.rows()) {
            mne::Log::debug("[SweepTraceSource::add_data] The block does not match the channels.");
            break;
        }

        const int count = static_cast<int>(block.cols());
        const RawDisplayBuffer::Corrected corrected = m_display.correct(block);

        m_sweep.write(count, [this] { start_sweep(); }, [&](int column, int offset, int length) {
            raw.middleCols(column, length) = corrected.data.middleCols(offset, length);
            if (!doFilter) {
                filtered.middleCols(column, length).setZero();
                if (doSphara) {
                    m_display.apply_sphara(raw, column, length);
                }
            }
            for (const TriggerEdge& trigger : corrected.triggers) {
                if (trigger.sample >= offset && trigger.sample < offset + length) {
                    m_triggers[triggerChannel].emplace_back(column + trigger.sample - offset, trigger.value);
                }
            } });
        written = true;

        if (!corrected.triggers.empty()) {
            m_detectedCount += static_cast<int>(corrected.triggers.size());
            if (m_triggerCallback) {
                m_triggerCallback(m_detectedCount, m_triggers);
            }
        }

        // The whole block is filtered at once so that the overlap-add stays continuous across the wrap
        if (doFilter) {
            const int blockStart = m_sweep.write_position() - count;
            if (const std::optional<RawDisplayBuffer::Filtered> output = m_display.filter(corrected.data)) {
                m_display.write_filtered(*output, filtered, blockStart);
            }
            // SPHARA works best on filtered data
            if (doSphara) {
                m_display.apply_sphara(filtered, blockStart - m_display.filter_delay(), count);
            }
        }
    }
    return written;
}

//=============================================================================================================

void SweepTraceSource::start_sweep()
{
    m_previousTriggers = m_triggers;
    if (m_display.trigger_detection_active()) {
        for (auto& [channel, triggers] : m_triggers) {
            triggers.clear();
        }
    }
}

//=============================================================================================================

const SweepBuffer::Matrix& SweepTraceSource::layer() const
{
    return m_sweep.layer(m_display.filtering());
}

//=============================================================================================================

Eigen::MatrixXd SweepTraceSource::last_block() const
{
    return m_sweep.last_block(m_display.filtering());
}

//=============================================================================================================

int SweepTraceSource::cursor() const
{
    if (m_sweep.frozen()) {
        return m_sweep.frozen_write_position();
    }
    if (m_display.filtering()) {
        return m_sweep.write_position() - m_display.filter_delay();
    }
    return m_sweep.write_position();
}

//=============================================================================================================

double SweepTraceSource::value(int channel, int column) const
{
    const SweepBuffer::Matrix& data = layer();
    if (channel < 0 || channel >= data.rows() || column < 0 || column >= data.cols()) {
        return 0.0;
    }
    return data(channel, column);
}

//=============================================================================================================

void SweepTraceSource::set_frozen(bool frozen)
{
    m_sweep.set_frozen(frozen);
    if (frozen) {
        m_frozenTriggers = m_triggers;
        m_frozenPreviousTriggers = m_previousTriggers;
    }
}

//=============================================================================================================

void SweepTraceSource::set_scale_map(std::map<int, float> scale_map)
{
    m_scaleMap = std::move(scale_map);
}

//=============================================================================================================

double SweepTraceSource::amplitude_max(int channel) const
{
    if (channel < 0 || channel >= std::ssize(m_info->chs)) {
        return 1e-9;
    }
    const ChannelInfo& info = m_info->chs[static_cast<std::size_t>(channel)];
    const auto scaled = [this](int key, double fallback) {
        const auto it = m_scaleMap.find(key);
        return it != m_scaleMap.end() ? static_cast<double>(it->second) : fallback;
    };
    switch (info.kind) {
        case FIFFV_MEG_CH:
            if (info.unit == FIFF_UNIT_T_M) {
                return scaled(FIFF_UNIT_T_M, 1e-10);
            }
            return info.unit == FIFF_UNIT_T ? scaled(FIFF_UNIT_T, 1e-11) : 1e-11;
        case FIFFV_REF_MEG_CH:
            return scaled(FIFF_UNIT_T, 1e-11);
        case FIFFV_EEG_CH:
            return scaled(FIFFV_EEG_CH, 1e-4);
        case FIFFV_EOG_CH:
            return scaled(FIFFV_EOG_CH, 1e-3);
        case FIFFV_STIM_CH:
            return scaled(FIFFV_STIM_CH, 5.0);
        case FIFFV_MISC_CH:
            return scaled(FIFFV_MISC_CH, 1e-3);
        default:
            return scaled(info.kind, 1e-9);
    }
}

//=============================================================================================================

bool SweepTraceSource::set_channel_bad(int channel, bool bad)
{
    if (channel < 0 || channel >= std::ssize(m_info->chs)) {
        return false;
    }
    const std::string& name = m_info->chs[static_cast<std::size_t>(channel)].ch_name;
    const auto it = std::ranges::find(m_info->bads, name);
    if (bad == (it != m_info->bads.end())) {
        return false;
    }
    if (bad) {
        m_info->bads.push_back(name);
    } else {
        m_info->bads.erase(it);
    }
    m_display.update_projection();
    return true;
}

//=============================================================================================================

void SweepTraceSource::update_projection(const std::vector<Projection>& projs)
{
    m_info->projs = projs;
    m_display.update_projection();
}

//=============================================================================================================

void SweepTraceSource::update_compensator(int to)
{
    m_display.update_compensator(to);
}

//=============================================================================================================

void SweepTraceSource::set_sphara_active(bool active)
{
    m_display.set_sphara_active(active);
}

//=============================================================================================================

void SweepTraceSource::update_sphara_options(const std::string& system, int first, int second)
{
    m_display.update_sphara_options(system, first, second);
}

//=============================================================================================================

void SweepTraceSource::set_filters(std::vector<FilterKernel> kernels)
{
    m_display.set_filters(std::move(kernels));
}

//=============================================================================================================

void SweepTraceSource::set_filter_active(bool active)
{
    m_display.set_filter_active(active);
}

//=============================================================================================================

void SweepTraceSource::set_filter_channel_type(const std::string& type)
{
    m_display.set_filter_channel_type(type);
}

//=============================================================================================================

void SweepTraceSource::set_trigger_detection(bool active, const std::string& channel, double threshold)
{
    int index = m_display.trigger_channel();
    if (m_triggerChannel != channel) {
        m_triggerChannel = channel;
        m_triggers.clear();
        for (int i = 0; i < std::ssize(m_info->chs); ++i) {
            if (m_info->chs[static_cast<std::size_t>(i)].ch_name == channel) {
                index = i;
                m_triggers.insert_or_assign(i, std::vector<std::pair<int, double>>());
                break;
            }
        }
    }
    m_display.set_trigger_detection(active, index, threshold);
}

//=============================================================================================================

std::vector<std::pair<int, double>> SweepTraceSource::detected_triggers() const
{
    if (m_sweep.frozen()) {
        return triggers_of(m_frozenTriggers, m_display.trigger_channel());
    }
    return m_display.trigger_detection_active() ? triggers_of(m_triggers, m_display.trigger_channel()) : std::vector<std::pair<int, double>>{};
}

//=============================================================================================================

std::vector<std::pair<int, double>> SweepTraceSource::previous_triggers() const
{
    if (m_sweep.frozen()) {
        return triggers_of(m_frozenPreviousTriggers, m_display.trigger_channel());
    }
    return m_display.trigger_detection_active() ? triggers_of(m_previousTriggers, m_display.trigger_channel()) : std::vector<std::pair<int, double>>{};
}

//=============================================================================================================

std::vector<std::pair<int, double>> SweepTraceSource::visible_triggers() const
{
    // The filtered layer lags the write position by the filter delay, its triggers do not
    const int edge = cursor() + (m_display.filters().empty() ? 0 : m_display.filter_delay());
    std::vector<std::pair<int, double>> visible;
    const std::vector<std::pair<int, double>> current = detected_triggers();
    const std::vector<std::pair<int, double>> previous = previous_triggers();
    visible.reserve(current.size() + previous.size());
    std::ranges::copy_if(current, std::back_inserter(visible), [edge](const auto& trigger) { return trigger.first <= edge; });
    std::ranges::copy_if(previous, std::back_inserter(visible), [edge](const auto& trigger) { return trigger.first >= edge; });
    return visible;
}

//=============================================================================================================

void SweepTraceSource::clear()
{
    m_sweep.clear();
    m_display.clear_filter_state();
}

//=============================================================================================================

int SweepTraceSource::channel_count() const
{
    return static_cast<int>(m_info->chs.size());
}

//=============================================================================================================

std::optional<TraceSource::Channel> SweepTraceSource::channel(int index) const
{
    if (index < 0 || index >= channel_count()) {
        return std::nullopt;
    }
    const ChannelInfo& info = m_info->chs[static_cast<std::size_t>(index)];
    Channel channel;
    channel.name = info.ch_name;
    channel.type_label = type_label(info);
    channel.amplitude_max = static_cast<float>(amplitude_max(index));
    channel.color = m_sweep.frozen() ? frozen_color() : (std::cmp_less(index, m_channelColors.size()) ? m_channelColors[static_cast<std::size_t>(index)] : m_signalColor);
    channel.bad = std::ranges::contains(m_info->bads, info.ch_name);
    return channel;
}

//=============================================================================================================

float SweepTraceSource::value_at(int index, int sample) const
{
    return static_cast<float>(value(index, sample));
}

//=============================================================================================================

int SweepTraceSource::sample_count() const
{
    return m_sweep.window();
}

//=============================================================================================================

TraceVertices SweepTraceSource::vertices(int index, int first, int last, int pixel_width) const
{
    TraceVertices result{first, {}};
    const SweepBuffer::Matrix& data = layer();
    if (index < 0 || index >= data.rows() || pixel_width <= 0 || first >= last) {
        return result;
    }
    const int from = std::clamp(first, 0, static_cast<int>(data.cols()));
    const int to = std::clamp(last, 0, static_cast<int>(data.cols()));
    result.first_sample = from;
    if (to <= from) {
        return result;
    }
    std::vector<float> samples(static_cast<std::size_t>(to - from));
    for (int column = from; column < to; ++column) {
        samples[static_cast<std::size_t>(column - from)] = static_cast<float>(data(index, column));
    }
    result.xy = decimate_trace(samples, pixel_width);
    return result;
}
