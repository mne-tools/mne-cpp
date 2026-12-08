//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_trace_buffer.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    RawTraceBuffer class definition, ported from the Qt adapter ChannelDataModel.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "raw_trace_buffer.h"

#include <mne/base/string_utils.h>
#include <mne/core/info.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstddef>
#include <optional>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

// Default amplitude scales (physical units) per channel kind
constexpr float scale_meg_grad = 400e-13f; // T/m
constexpr float scale_meg_mag = 1.2e-12f;  // T
constexpr float scale_eeg = 30e-6f;        // V
constexpr float scale_eog = 150e-6f;       // V
constexpr float scale_emg = 1e-3f;         // V
constexpr float scale_ecg = 1e-3f;         // V
constexpr float scale_stim = 5.0f;         // AU
constexpr float scale_misc = 1.0f;         // AU
constexpr float scale_fallback = 1.0f;

// Dark colours readable on a light background; none uses the signal colour
std::optional<Color> color_for_kind(int kind)
{
    switch (kind) {
        case FIFFV_MEG_CH:
            return Color{20, 90, 180, 255};
        case FIFFV_EEG_CH:
            return Color{170, 55, 10, 255};
        case FIFFV_EOG_CH:
            return Color{130, 0, 130, 255};
        case FIFFV_ECG_CH:
            return Color{190, 15, 45, 255};
        case FIFFV_EMG_CH:
            return Color{20, 110, 20, 255};
        case FIFFV_STIM_CH:
            return Color{180, 100, 0, 255};
        default:
            return std::nullopt;
    }
}

std::string type_label_for(const mne::ChannelInfo& channel)
{
    switch (channel.kind) {
        case FIFFV_MEG_CH:
            return channel.unit == FIFF_UNIT_T_M ? "MEG grad" : "MEG mag";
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

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RawTraceBuffer::RawTraceBuffer()
{
    set_scale_map(default_scale_map());
    set_signal_color(Color{0, 128, 0, 255});
    set_spec_provider([this] { return specs(); });
}

//=============================================================================================================

void RawTraceBuffer::set_info(std::shared_ptr<Info> info)
{
    if (info) {
        set_sample_rate(static_cast<float>(info->sfreq));
    }
    {
        const std::scoped_lock lock(m_lock);
        m_info = std::move(info);
    }
    reload_channels(true);
}

//=============================================================================================================

std::shared_ptr<mne::Info> RawTraceBuffer::info() const
{
    const std::scoped_lock lock(m_lock);
    return m_info;
}

//=============================================================================================================

void RawTraceBuffer::set_virtual_channels(std::vector<ChannelSpec> channels)
{
    for (ChannelSpec& channel : channels) {
        channel.is_virtual = true;
    }
    {
        const std::scoped_lock lock(m_lock);
        m_virtual = std::move(channels);
    }
    reload_channels(false);
}

//=============================================================================================================

void RawTraceBuffer::set_scale_map_by_name(const std::map<std::string, double>& scales)
{
    std::map<int, float> keyed;
    const auto copy = [&](const char* name, int key) {
        if (const auto it = scales.find(name); it != scales.end()) {
            keyed[key] = static_cast<float>(it->second);
        }
    };
    copy("MEG_grad", meg_grad_scale_key);
    copy("MEG_mag", meg_mag_scale_key);
    copy("MEG_EEG", FIFFV_EEG_CH);
    copy("MEG_EOG", FIFFV_EOG_CH);
    copy("MEG_EMG", FIFFV_EMG_CH);
    copy("MEG_ECG", FIFFV_ECG_CH);
    copy("MEG_MISC", FIFFV_MISC_CH);
    copy("MEG_STIM", FIFFV_STIM_CH);
    set_scale_map(std::move(keyed));
}

//=============================================================================================================

void RawTraceBuffer::mark_bad(int channel, bool bad)
{
    {
        const std::scoped_lock lock(m_lock);
        if (m_info && channel >= 0 && channel < m_info->nchan) {
            const std::string& name = m_info->ch_names[static_cast<std::size_t>(channel)];
            const int index = mne::index_of(m_info->bads, name);
            if (bad && index < 0) {
                m_info->bads.push_back(name);
            } else if (!bad && index >= 0) {
                m_info->bads.erase(m_info->bads.begin() + index);
            }
        }
    }
    set_channel_bad(channel, bad);
}

//=============================================================================================================

std::map<int, float> RawTraceBuffer::default_scale_map()
{
    return {{meg_grad_scale_key, scale_meg_grad}, {meg_mag_scale_key, scale_meg_mag}, {FIFFV_EEG_CH, scale_eeg}, {FIFFV_EOG_CH, scale_eog}, {FIFFV_EMG_CH, scale_emg}, {FIFFV_ECG_CH, scale_ecg}, {FIFFV_STIM_CH, scale_stim}, {FIFFV_MISC_CH, scale_misc}};
}

//=============================================================================================================

std::vector<TraceBuffer::ChannelSpec> RawTraceBuffer::channel_specs(const Info& info)
{
    std::vector<ChannelSpec> specs;
    const int count = std::min(info.nchan, static_cast<int>(info.chs.size()));
    specs.reserve(static_cast<std::size_t>(std::max(0, count)));
    for (int ch = 0; ch < count; ++ch) {
        const ChannelInfo& channel = info.chs[static_cast<std::size_t>(ch)];
        ChannelSpec spec;
        spec.name = ch < static_cast<int>(info.ch_names.size()) ? info.ch_names[static_cast<std::size_t>(ch)] : channel.ch_name;
        spec.type_label = type_label_for(channel);
        spec.color = color_for_kind(channel.kind);
        // MEG: gradiometer or magnetometer scale by unit, then the common MEG scale
        if (channel.kind == FIFFV_MEG_CH) {
            const bool grad = channel.unit == FIFF_UNIT_T_M;
            spec.scale_keys = {grad ? meg_grad_scale_key : meg_mag_scale_key, FIFFV_MEG_CH};
            spec.default_scale = grad ? scale_meg_grad : scale_meg_mag;
        } else {
            spec.scale_keys = {channel.kind};
            spec.default_scale = scale_fallback;
        }
        spec.bad = std::ranges::contains(info.bads, spec.name);
        specs.push_back(std::move(spec));
    }
    return specs;
}

//=============================================================================================================

std::vector<TraceBuffer::ChannelSpec> RawTraceBuffer::specs() const
{
    const std::scoped_lock lock(m_lock);
    std::vector<ChannelSpec> all = m_info ? channel_specs(*m_info) : std::vector<ChannelSpec>{};
    all.reserve(all.size() + m_virtual.size());
    for (const ChannelSpec& channel : m_virtual) {
        all.push_back(channel);
    }
    return all;
}
