//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     evoked_stream.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Felix Arndt <Felix.Arndt@tu-ilmenau.de>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Limin Sun <limin.sun@childrens.harvard.edu>
 * @since    0.1.3
 * @date     July, 2012
 * @brief    Definition of the EvokedStream class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "evoked_stream.h"

#include <mne/base/log.h>
#include <mne/base/realtime.h>
#include <mne/core/channel_name.h>
#include <mne/core/constants.h>
#include <mne/math/numerics.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** The reject key of a channel, as Epochs::checkForArtifact uses it; nullptr for channels without a limit. */
const char* reject_key(const ChannelInfo& ch)
{
    if (ch.kind == FIFFV_MEG_CH && ch.unit == FIFF_UNIT_T) {
        return "mag";
    }
    if (ch.kind == FIFFV_MEG_CH && ch.unit == FIFF_UNIT_T_M) {
        return "grad";
    }
    if (ch.kind == FIFFV_EEG_CH) {
        return "eeg";
    }
    if (ch.kind == FIFFV_EOG_CH) {
        return "eog";
    }
    return nullptr;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

EvokedStream::EvokedStream(std::shared_ptr<const Info> info, Settings settings)
: m_info(std::move(info))
, m_settings(normalized(std::move(settings)))
{
    if (m_info) {
        m_evoked.info = *m_info;
    }
}

//=============================================================================================================

EvokedStream::EvokedStream(Settings settings)
: m_settings(normalized(std::move(settings)))
{
}

//=============================================================================================================

EvokedStream::Settings EvokedStream::normalized(Settings settings)
{
    settings.post_stim = std::max(settings.post_stim, 1);
    settings.pre_stim = std::max(settings.pre_stim, 0);
    settings.averages = std::max(settings.averages, 1);
    return settings;
}

//=============================================================================================================

NodeSpec EvokedStream::spec() const
{
    return {.type = "evoked_stream", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> EvokedStream::prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("averaging has one input, not {}", inputs.size()));
    }
    if (!m_info) {
        m_info = inputs.front().info;
    }
    if (!m_info) {
        return engine_error(EngineErrorCode::ShapeMismatch, "averaging needs the measurement info of its input");
    }
    if (inputs.front().channels != std::ssize(m_info->chs)) {
        return engine_error(EngineErrorCode::ShapeMismatch,
                            std::format("the input has {} channels, the measurement info {}", inputs.front().channels, m_info->chs.size()));
    }
    allocate(true);
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

BlockResult EvokedStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (!m_prepared) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1 || inputs.front().channels() != m_ring.rows()) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    consume(inputs.front());
    return {};
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void EvokedStream::consume(const BlockView& block) noexcept MNE_NONBLOCKING
{
    // After prepare() nothing grows: an unknown code is dropped, not given a new average (m_growing is false)
    consume(block.data());
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

std::vector<int> EvokedStream::update(const Ref<const MatrixXd>& block)
{
    if (!m_info || block.rows() != std::ssize(m_info->chs)) {
        Log::warning("[EvokedStream::update] Ignoring a block of {} channels; the measurement info has {}.", block.rows(), m_info ? m_info->chs.size() : 0);
        return {};
    }
    if (!m_allocated) {
        allocate(false);
    }
    m_growing = true;
    consume(block);
    m_growing = false;

    std::vector<int> changed;
    for (Average& average : m_averages) {
        if (average.changed) {
            changed.push_back(average.code);
            average.changed = false;
        }
    }
    std::ranges::sort(changed);
    return changed;
}

//=============================================================================================================

const EvokedSet& EvokedStream::evoked() const
{
    publish();
    return m_evoked;
}

//=============================================================================================================

const EvokedStream::Settings& EvokedStream::settings() const
{
    return m_settings;
}

//=============================================================================================================

void EvokedStream::set_settings(Settings settings)
{
    settings = normalized(std::move(settings));
    const bool redefined = settings.pre_stim != m_settings.pre_stim || settings.post_stim != m_settings.post_stim || settings.trigger_channel != m_settings.trigger_channel ||
        settings.trigger_threshold != m_settings.trigger_threshold || settings.event_codes != m_settings.event_codes;
    m_settings = std::move(settings);
    if (redefined) {
        if (m_allocated) {
            allocate(m_prepared);
        }
        return;
    }
    // Another window length keeps the newest epochs, as if they had been trimmed one by one
    const auto capacity = static_cast<std::size_t>(m_settings.averages);
    for (Average& average : m_averages) {
        trim(average);
        if (average.epochs.size() != capacity) {
            std::vector<MatrixXd> epochs(capacity);
            for (Index i = 0; i < average.count; ++i) {
                epochs[static_cast<std::size_t>(i)] = std::move(average.epochs[static_cast<std::size_t>((average.head + i) % std::ssize(average.epochs))]);
            }
            for (std::size_t i = static_cast<std::size_t>(average.count); m_prepared && i < capacity; ++i) {
                epochs[i] = MatrixXd::Zero(m_ring.rows(), m_epoch.cols());
            }
            average.epochs = std::move(epochs);
            average.head = 0;
        }
        average.dirty = true;
    }
    if (m_allocated) {
        select_reject_rows();
    }
}

//=============================================================================================================

void EvokedStream::reset() noexcept
{
    for (Average& average : m_averages) {
        average.head = 0;
        average.count = 0;
        average.removed = 0;
        average.changed = false;
        average.dirty = false;
    }
    m_evoked.evoked.clear();
    m_onsetHead = 0;
    m_onsetCount = 0;
    m_samples = 0;
    m_lastTrigger = 0.0;
    m_dropped = 0;
    m_rejected = 0;
}

//=============================================================================================================

std::uint64_t EvokedStream::dropped() const noexcept
{
    return m_dropped;
}

//=============================================================================================================

std::uint64_t EvokedStream::rejected() const noexcept
{
    return m_rejected;
}

//=============================================================================================================

void EvokedStream::allocate(bool everything)
{
    const Index pre = m_settings.pre_stim;
    const Index length = pre + m_settings.post_stim;
    const auto channels = std::ssize(m_info->chs);
    m_times = RowVectorXf::LinSpaced(length, static_cast<float>(-pre), static_cast<float>(length - pre - 1)) / m_info->sfreq;
    m_evoked.evoked.clear();
    m_evoked.info = *m_info;
    // An epoch completes at most one block chunk (at most an epoch long) after its first sample left the newest
    // epoch length, so a ring of two epoch lengths holds it; onsets are at least two samples apart
    m_ring = MatrixXd::Zero(channels, 2 * length);
    m_epoch = MatrixXd::Zero(channels, length);
    m_onsets.assign(static_cast<std::size_t>(2 * length + 2), Onset{});
    m_averages.clear();
    for (const int code : m_settings.event_codes) {
        if (find_average(code) == m_averages.size()) {
            add_average(code, everything);
        }
    }
    select_reject_rows();
    m_allocated = true;
    m_prepared = everything;
    reset();
}

//=============================================================================================================

void EvokedStream::select_reject_rows()
{
    // The channels Epochs::checkForArtifact checks: a type with a limit, not bad, no BabyMEG reference
    m_rejectRows.clear();
    for (Index row = 0; row < std::ssize(m_info->chs); ++row) {
        const ChannelInfo& ch = m_info->chs[static_cast<std::size_t>(row)];
        const char* key = reject_key(ch);
        const auto limit = key ? m_settings.reject.find(key) : m_settings.reject.end();
        if (limit == m_settings.reject.end() || mne::has_channel(m_info->bads, ch.ch_name) || ch.chpos.coil_type == FIFFV_COIL_BABY_REF_MAG ||
            ch.chpos.coil_type == FIFFV_COIL_BABY_REF_MAG2) {
            continue;
        }
        m_rejectRows.emplace_back(row, limit->second);
    }
}

//=============================================================================================================

std::size_t EvokedStream::add_average(int code, bool everything)
{
    Average& average = m_averages.emplace_back();
    average.code = code;
    average.epochs.resize(static_cast<std::size_t>(m_settings.averages));
    if (everything) {
        average.sum = MatrixXd::Zero(m_epoch.rows(), m_epoch.cols());
        for (MatrixXd& epoch : average.epochs) {
            epoch = MatrixXd::Zero(m_epoch.rows(), m_epoch.cols());
        }
    }
    return m_averages.size() - 1;
}

//=============================================================================================================

std::size_t EvokedStream::find_average(int code)
{
    const auto it = std::ranges::find(m_averages, code, &Average::code);
    return static_cast<std::size_t>(std::distance(m_averages.begin(), it));
}

//=============================================================================================================

void EvokedStream::consume(const Ref<const MatrixXd>& block)
{
    const Index n = block.cols();
    const Index pre = m_settings.pre_stim;
    const Index length = m_epoch.cols();
    const Index ringLength = m_ring.cols();
    const int trigger = m_settings.trigger_channel;
    const bool triggered = trigger >= 0 && trigger < block.rows();
    if (triggered && n > 0 && m_samples == 0) {
        m_lastTrigger = block(trigger, 0); // like mne.find_events, a level at the first sample is no onset
    }
    // Chunks of at most one epoch length keep every epoch in the ring until it completes
    for (Index done = 0; done < n;) {
        const Index chunk = std::min(n - done, length);
        if (triggered) {
            for (Index j = 0; j < chunk; ++j) {
                const double value = block(trigger, done + j);
                const bool onset = m_lastTrigger < m_settings.trigger_threshold && value >= m_settings.trigger_threshold;
                m_lastTrigger = value;
                const std::int64_t sample = m_samples + j;
                if (!onset || sample < pre) {
                    continue;
                }
                const int code = static_cast<int>(std::lround(value));
                std::size_t average = find_average(code);
                if (average == m_averages.size()) {
                    if (!m_growing || !m_settings.event_codes.empty()) {
                        m_dropped += m_settings.event_codes.empty() ? 1 : 0;
                        continue;
                    }
                    average = add_average(code, false);
                }
                if (m_onsetCount == m_onsets.size()) {
                    ++m_dropped;
                    continue;
                }
                m_onsets[(m_onsetHead + m_onsetCount) % m_onsets.size()] = {sample - pre, average};
                ++m_onsetCount;
            }
        }

        const auto column = static_cast<Index>(m_samples % ringLength);
        const Index first = std::min(chunk, ringLength - column);
        m_ring.middleCols(column, first) = block.middleCols(done, first);
        if (chunk > first) {
            m_ring.leftCols(chunk - first) = block.middleCols(done + first, chunk - first);
        }
        m_samples += chunk;
        done += chunk;

        while (m_onsetCount > 0 && m_onsets[m_onsetHead].start + length <= m_samples) {
            const Onset onset = m_onsets[m_onsetHead];
            m_onsetHead = (m_onsetHead + 1) % m_onsets.size();
            --m_onsetCount;
            const auto start = static_cast<Index>(onset.start % ringLength);
            const Index head = std::min(length, ringLength - start);
            m_epoch.leftCols(head) = m_ring.middleCols(start, head);
            if (length > head) {
                m_epoch.rightCols(length - head) = m_ring.leftCols(length - head);
            }
            add_epoch(m_averages[onset.average]);
        }
    }
}

//=============================================================================================================

bool EvokedStream::rejects(const MatrixXd& epoch) const noexcept
{
    for (const auto& [row, limit] : m_rejectRows) {
        const double peakToPeak = epoch.row(row).maxCoeff() - epoch.row(row).minCoeff();
        if (std::fabs(peakToPeak) > limit) {
            return true;
        }
    }
    return false;
}

//=============================================================================================================

void EvokedStream::add_epoch(Average& average)
{
    if (rejects(m_epoch)) {
        ++m_rejected;
        return;
    }
    const auto capacity = std::ssize(average.epochs);
    // The sum is formed in the order of the 2.x averaging: add the new epoch, then subtract the oldest
    if (average.count == 0) {
        average.sum = m_epoch;
    } else {
        average.sum += m_epoch;
    }
    if (average.count < capacity) {
        average.epochs[static_cast<std::size_t>((average.head + average.count) % capacity)] = m_epoch;
        ++average.count;
    } else {
        MatrixXd& oldest = average.epochs[static_cast<std::size_t>(average.head)];
        average.sum -= oldest;
        oldest = m_epoch;
        average.head = (average.head + 1) % capacity;
        ++average.removed;
    }
    trim(average);
    average.changed = true;
    average.dirty = true;
}

//=============================================================================================================

void EvokedStream::trim(Average& average)
{
    while (average.count > m_settings.averages) {
        const auto capacity = std::ssize(average.epochs);
        average.sum -= average.epochs[static_cast<std::size_t>(average.head)];
        average.head = (average.head + 1) % capacity;
        --average.count;
        ++average.removed;
    }
    // Summing up afresh once per window keeps the moving sum from drifting
    if (average.count > 0 && average.removed >= m_settings.averages) {
        sum_up(average);
    }
}

//=============================================================================================================

void EvokedStream::sum_up(Average& average)
{
    const auto capacity = std::ssize(average.epochs);
    average.sum = average.epochs[static_cast<std::size_t>(average.head)];
    for (Index i = 1; i < average.count; ++i) {
        average.sum += average.epochs[static_cast<std::size_t>((average.head + i) % capacity)];
    }
    average.removed = 0;
}

//=============================================================================================================

void EvokedStream::publish() const
{
    // The evoked responses in ascending order of their code, computed when they are read
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < m_averages.size(); ++i) {
        if (m_averages[i].count > 0) {
            order.push_back(i);
        }
    }
    std::ranges::sort(order, {}, [this](std::size_t i) { return m_averages[i].code; });
    bool rebuild = order.size() != m_evoked.evoked.size();
    for (std::size_t k = 0; k < order.size() && !rebuild; ++k) {
        rebuild = m_evoked.evoked[k].comment != std::to_string(m_averages[order[k]].code);
    }
    if (rebuild) {
        m_evoked.evoked.clear();
        for (const std::size_t i : order) {
            Evoked created;
            created.setInfo(*m_info);
            created.times = m_times;
            created.first = -m_settings.pre_stim;
            created.last = m_settings.post_stim - 1;
            created.comment = std::to_string(m_averages[i].code);
            m_evoked.evoked.push_back(std::move(created));
            m_averages[i].dirty = true;
        }
    }
    for (std::size_t k = 0; k < order.size(); ++k) {
        Average& average = m_averages[order[k]];
        if (!average.dirty) {
            continue;
        }
        Evoked& evoked = m_evoked.evoked[k];
        evoked.nave = static_cast<int>(average.count);
        evoked.data = average.sum / static_cast<double>(average.count);
        const auto& baseline = m_settings.baseline;
        evoked.baseline = baseline.value_or(std::pair(-1.0f, -1.0f));
        if (baseline && baseline->first != baseline->second) {
            evoked.data = Numerics::rescale(evoked.data, evoked.times, *baseline, "mean");
        }
        average.dirty = false;
    }
}
