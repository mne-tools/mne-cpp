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
#include <string_view>
#include <utility>
#include <variant>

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

/** The reject key of a live parameter, e.g. "grad" of "reject_grad"; empty if it is none. */
std::string_view reject_parameter_key(std::string_view id)
{
    constexpr std::string_view prefix = "reject_";
    if (!id.starts_with(prefix)) {
        return {};
    }
    const std::string_view key = id.substr(prefix.size());
    return key == "grad" || key == "mag" || key == "eeg" || key == "eog" ? key : std::string_view();
}

/** The event codes of a list value. */
std::vector<int> codes_of(const std::vector<double>& list)
{
    std::vector<int> codes;
    codes.reserve(list.size());
    for (const double code : list) {
        codes.push_back(static_cast<int>(std::lround(code)));
    }
    return codes;
}

} // namespace

//=============================================================================================================

/** New rings for another number of averages; the commit moves the newest epochs into them and sums them up. */
class EvokedStream::AveragesChange final : public ParameterChange
{
public:
    AveragesChange(EvokedStream& node, std::vector<Average> averages, Eigen::Index count)
    : m_node(&node)
    , m_averages(std::move(averages))
    , m_count(count)
    {
    }

    MNE_NONBLOCKING_UNCHECKED_BEGIN
    void commit() noexcept MNE_NONBLOCKING override
    {
        // Every matrix has the shape of the node's epochs, so the copies allocate nothing
        std::vector<Average>& current = m_node->m_averages;
        for (std::size_t i = 0; i < m_averages.size() && i < current.size(); ++i) {
            const Average& from = current[i];
            Average& to = m_averages[i];
            const auto capacity = std::ssize(from.epochs);
            const Index keep = std::min(from.count, std::ssize(to.epochs));
            for (Index j = 0; j < keep; ++j) {
                to.epochs[static_cast<std::size_t>(j)] = from.epochs[static_cast<std::size_t>((from.head + from.count - keep + j) % capacity)];
            }
            to.code = from.code;
            to.head = 0;
            to.count = keep;
            to.changed = from.changed || keep != from.count;
            to.dirty = true;
            if (keep > 0) {
                m_node->sum_up(to);
            } else {
                to.removed = 0;
            }
        }
        current.swap(m_averages);
        std::swap(m_node->m_run.averages, m_count);
        m_node->m_fresh = true;
    }
    MNE_NONBLOCKING_UNCHECKED_END

private:
    EvokedStream* m_node;
    std::vector<Average> m_averages;
    Eigen::Index m_count;
};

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
    if (m_fresh) {
        publish_latest();
    }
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
    m_run.averages = m_settings.averages;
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
        m_run.baseline = run_baseline(m_settings.baseline);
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
    m_fresh = false;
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
    m_run.pre = pre;
    m_run.trigger = m_settings.trigger_channel;
    m_run.threshold = m_settings.trigger_threshold;
    m_run.averages = m_settings.averages;
    m_run.declared = !m_settings.event_codes.empty();
    m_run.baseline = run_baseline(m_settings.baseline);
    m_published.reset();
    if (everything) {
        Published initial;
        initial.codes.reserve(m_averages.size());
        for (const Average& average : m_averages) {
            initial.codes.push_back(average.code);
        }
        initial.nave.assign(m_averages.size(), 0);
        initial.data.assign(m_averages.size(), MatrixXd::Zero(channels, length));
        m_published = std::make_unique<LatestValue<Published>>(initial);
    }
    m_allocated = true;
    m_prepared = everything;
    reset();
}

//=============================================================================================================

void EvokedStream::select_reject_rows()
{
    m_rejectRows = reject_rows(m_settings.reject);
}

//=============================================================================================================

std::vector<std::pair<Index, double>> EvokedStream::reject_rows(const std::map<std::string, double>& reject) const
{
    // The channels Epochs::checkForArtifact checks: a type with a limit, not bad, no BabyMEG reference
    std::vector<std::pair<Index, double>> rows;
    for (Index row = 0; row < std::ssize(m_info->chs); ++row) {
        const ChannelInfo& ch = m_info->chs[static_cast<std::size_t>(row)];
        const char* key = reject_key(ch);
        const auto limit = key ? reject.find(key) : reject.end();
        if (limit == reject.end() || mne::has_channel(m_info->bads, ch.ch_name) || ch.chpos.coil_type == FIFFV_COIL_BABY_REF_MAG ||
            ch.chpos.coil_type == FIFFV_COIL_BABY_REF_MAG2) {
            continue;
        }
        rows.emplace_back(row, limit->second);
    }
    return rows;
}

//=============================================================================================================

EvokedStream::RunBaseline EvokedStream::run_baseline(const Evoked::Baseline& baseline) const
{
    // The columns Numerics::rescale averages for a baseline, empty when evoked() corrects none
    const std::pair<float, float> seconds = baseline.value_or(std::pair(-1.0f, -1.0f));
    if (!baseline || baseline->first == baseline->second || m_times.size() == 0) {
        return {.columns = {0, 0}, .seconds = seconds};
    }
    Index first = 0;
    for (Index i = 0; i < m_times.size(); ++i) {
        if (m_times[i] >= baseline->first) {
            first = i;
            break;
        }
    }
    Index end = m_times.size();
    for (Index i = m_times.size() - 1; i >= 0; --i) {
        if (m_times[i] <= baseline->second) {
            end = i + 1;
            break;
        }
    }
    return {.columns = end <= first ? std::array<Index, 2>{0, 0} : std::array<Index, 2>{first, end}, .seconds = seconds};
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
    const Index pre = m_run.pre;
    const Index length = m_epoch.cols();
    const Index ringLength = m_ring.cols();
    const int trigger = m_run.trigger;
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
                const bool onset = m_lastTrigger < m_run.threshold && value >= m_run.threshold;
                m_lastTrigger = value;
                const std::int64_t sample = m_samples + j;
                if (!onset || sample < pre) {
                    continue;
                }
                const int code = static_cast<int>(std::lround(value));
                std::size_t average = find_average(code);
                if (average == m_averages.size()) {
                    if (!m_growing || m_run.declared) {
                        m_dropped += m_run.declared ? 0 : 1;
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
    m_fresh = true;
}

//=============================================================================================================

void EvokedStream::trim(Average& average)
{
    while (average.count > m_run.averages) {
        const auto capacity = std::ssize(average.epochs);
        average.sum -= average.epochs[static_cast<std::size_t>(average.head)];
        average.head = (average.head + 1) % capacity;
        --average.count;
        ++average.removed;
    }
    // Summing up afresh once per window keeps the moving sum from drifting
    if (average.count > 0 && average.removed >= m_run.averages) {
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
            static_assert(!decltype(evoked.data)::IsRowMajor);
            Numerics::rescale(MatrixView<double>(evoked.data.data(), evoked.data.rows(), evoked.data.cols()), {evoked.times.data(), static_cast<std::size_t>(evoked.times.size())}, *baseline, "mean");
        }
        average.dirty = false;
    }
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void EvokedStream::publish_latest() noexcept MNE_NONBLOCKING
{
    // Writes into the storage prepare() allocated: averages of the node's epoch shape, a baseline per row
    m_fresh = false;
    if (!m_published) {
        return;
    }
    Published& back = m_published->back();
    const auto [first, end] = m_run.baseline.columns;
    back.baseline = m_run.baseline.seconds;
    for (std::size_t i = 0; i < m_averages.size() && i < back.data.size(); ++i) {
        const Average& average = m_averages[i];
        back.nave[i] = static_cast<int>(average.count);
        MatrixXd& data = back.data[i];
        if (average.count == 0) {
            data.setZero();
            continue;
        }
        data.noalias() = average.sum / static_cast<double>(average.count);
        if (end > first) {
            const auto columns = static_cast<double>(end - first);
            for (Index row = 0; row < data.rows(); ++row) {
                data.row(row).array() -= data.row(row).segment(first, end - first).sum() / columns;
            }
        }
    }
    m_published->publish(static_cast<std::uint64_t>(m_samples));
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

std::vector<NodeParameterInfo> EvokedStream::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(11);
    infos.push_back({.id = "trigger_threshold",
                     .label = "Trigger threshold",
                     .group = "Trigger",
                     .description = "Value the stim channel reaches at an onset.",
                     .type = NodeParameterType::Double,
                     .step = 0.1,
                     .default_value = 0.5,
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "averages",
                     .label = "Averages",
                     .group = "Averaging",
                     .description = "Newest epochs averaged per event code; a change keeps the newest epochs.",
                     .type = NodeParameterType::Int,
                     .minimum = 1.0,
                     .maximum = 10000.0,
                     .step = 1.0,
                     .default_value = std::int64_t{1},
                     .apply = ParameterApply::BlockBoundary});
    infos.push_back({.id = "baseline",
                     .label = "Baseline",
                     .group = "Averaging",
                     .description = "Interval [from, to] around the onset whose mean is subtracted; empty for none.",
                     .type = NodeParameterType::List,
                     .unit = "s",
                     .default_value = std::vector<double>{},
                     .apply = ParameterApply::BlockBoundary});
    for (const auto& [key, unit] : std::array<std::pair<const char*, const char*>, 4>{{{"grad", "T/m"}, {"mag", "T"}, {"eeg", "V"}, {"eog", "V"}}}) {
        infos.push_back({.id = std::string("reject_") + key,
                         .label = std::string("Reject ") + key,
                         .group = "Rejection",
                         .description = std::string("Peak-to-peak limit of the ") + key + " channels of an epoch; 0 for none.",
                         .type = NodeParameterType::Double,
                         .unit = unit,
                         .minimum = 0.0,
                         .default_value = 0.0,
                         .apply = ParameterApply::BlockBoundary});
    }
    infos.push_back({.id = "pre_stim",
                     .label = "Pre-stimulus",
                     .group = "Epoch",
                     .description = "Samples before the onset.",
                     .type = NodeParameterType::Int,
                     .unit = "samples",
                     .minimum = 0.0,
                     .step = 1.0,
                     .default_value = std::int64_t{0},
                     .apply = ParameterApply::Restart});
    infos.push_back({.id = "post_stim",
                     .label = "Post-stimulus",
                     .group = "Epoch",
                     .description = "Samples from the onset on.",
                     .type = NodeParameterType::Int,
                     .unit = "samples",
                     .minimum = 1.0,
                     .step = 1.0,
                     .default_value = std::int64_t{1},
                     .apply = ParameterApply::Restart});
    infos.push_back({.id = "trigger_channel",
                     .label = "Trigger channel",
                     .group = "Trigger",
                     .description = "Row of the stim channel in the data.",
                     .type = NodeParameterType::Int,
                     .minimum = -1.0,
                     .step = 1.0,
                     .default_value = std::int64_t{-1},
                     .apply = ParameterApply::Restart});
    infos.push_back({.id = "event_codes",
                     .label = "Event codes",
                     .group = "Trigger",
                     .description = "Event codes averaged, as mne.Epochs' event_id.",
                     .type = NodeParameterType::List,
                     .default_value = std::vector<double>{},
                     .apply = ParameterApply::Restart});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> EvokedStream::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> EvokedStream::parameter(std::string_view id) const
{
    if (id == "trigger_threshold") {
        return NodeParameterValue(m_settings.trigger_threshold);
    }
    if (id == "averages") {
        return NodeParameterValue(std::int64_t{m_settings.averages});
    }
    if (id == "baseline") {
        return m_settings.baseline ? NodeParameterValue(std::vector<double>{m_settings.baseline->first, m_settings.baseline->second})
                                   : NodeParameterValue(std::vector<double>{});
    }
    if (const std::string_view key = reject_parameter_key(id); !key.empty()) {
        const auto it = m_settings.reject.find(std::string(key));
        return NodeParameterValue(it == m_settings.reject.end() ? 0.0 : it->second);
    }
    if (id == "pre_stim") {
        return NodeParameterValue(std::int64_t{m_settings.pre_stim});
    }
    if (id == "post_stim") {
        return NodeParameterValue(std::int64_t{m_settings.post_stim});
    }
    if (id == "trigger_channel") {
        return NodeParameterValue(std::int64_t{m_settings.trigger_channel});
    }
    if (id == "event_codes") {
        return NodeParameterValue(std::vector<double>(m_settings.event_codes.begin(), m_settings.event_codes.end()));
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("averaging has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> EvokedStream::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    Settings settings = m_settings;
    if (id == "trigger_threshold") {
        settings.trigger_threshold = std::get<double>(value);
    } else if (id == "averages") {
        settings.averages = static_cast<int>(std::get<std::int64_t>(value));
    } else if (id == "baseline") {
        const auto& interval = std::get<std::vector<double>>(value);
        if (!interval.empty() && interval.size() != 2) {
            return engine_error(EngineErrorCode::InvalidParameter, "a baseline is [from, to] in seconds, or empty");
        }
        settings.baseline = interval.empty() ? Evoked::Baseline() : Evoked::Baseline(std::pair(static_cast<float>(interval[0]), static_cast<float>(interval[1])));
    } else if (const std::string_view key = reject_parameter_key(id); !key.empty()) {
        const double limit = std::get<double>(value);
        if (limit > 0.0) {
            settings.reject[std::string(key)] = limit;
        } else {
            settings.reject.erase(std::string(key));
        }
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("averaging has no parameter '{}' that changes at a block boundary", id));
    }
    if (!m_prepared) {
        set_settings(std::move(settings));
        return std::unique_ptr<ParameterChange>();
    }

    std::unique_ptr<ParameterChange> change;
    if (id == "trigger_threshold") {
        change = std::make_unique<ParameterSwap<double>>(m_run.threshold, settings.trigger_threshold);
    } else if (id == "baseline") {
        change = std::make_unique<ParameterSwap<RunBaseline>>(m_run.baseline, run_baseline(settings.baseline));
    } else if (id == "averages") {
        // New rings of the declared codes, in the order prepare() gave them, of the node's epoch shape
        std::vector<Average> averages;
        for (const int code : settings.event_codes) {
            if (std::ranges::find(averages, code, &Average::code) != averages.end()) {
                continue;
            }
            Average& average = averages.emplace_back();
            average.code = code;
            average.sum = MatrixXd::Zero(m_epoch.rows(), m_epoch.cols());
            average.epochs.assign(static_cast<std::size_t>(settings.averages), MatrixXd::Zero(m_epoch.rows(), m_epoch.cols()));
        }
        change = std::make_unique<AveragesChange>(*this, std::move(averages), settings.averages);
    } else {
        change = std::make_unique<ParameterSwap<std::vector<std::pair<Index, double>>>>(m_rejectRows, reject_rows(settings.reject));
    }
    m_settings = std::move(settings);
    return change;
}

//=============================================================================================================

EngineExpected<std::shared_ptr<Node>> EvokedStream::replacement(std::string_view id, const NodeParameterValue& value) const
{
    Settings settings = m_settings;
    if (id == "pre_stim") {
        settings.pre_stim = static_cast<int>(std::get<std::int64_t>(value));
    } else if (id == "post_stim") {
        settings.post_stim = static_cast<int>(std::get<std::int64_t>(value));
    } else if (id == "trigger_channel") {
        settings.trigger_channel = static_cast<int>(std::get<std::int64_t>(value));
    } else if (id == "event_codes") {
        settings.event_codes = codes_of(std::get<std::vector<double>>(value));
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("averaging has no parameter '{}' that needs a restart", id));
    }
    return std::shared_ptr<Node>(std::make_shared<EvokedStream>(m_info, std::move(settings)));
}

//=============================================================================================================

std::vector<PublishedResultInfo> EvokedStream::published_results() const
{
    return {{.name = "evoked", .kind = ResultKind::Evoked, .description = "Moving average of the newest epochs per declared event code."}};
}

//=============================================================================================================

EngineExpected<JSONObject> EvokedStream::result_summary(std::string_view name) const
{
    if (name != "evoked") {
        return engine_error(EngineErrorCode::UnknownData, std::format("averaging publishes no result '{}'", name));
    }
    JSONObject summary{{"name", "evoked"}, {"kind", std::string(to_string(ResultKind::Evoked))}, {"version", 0}, {"sample", 0}};
    if (!m_published) {
        return summary;
    }
    m_published->visit([&summary](const Published& published, std::uint64_t version, std::uint64_t sample) {
        JSONArray codes;
        JSONArray nave;
        for (std::size_t i = 0; i < published.codes.size(); ++i) {
            // Named values: moving a JSONValue temporary into the array trips GCC 14's -Wmaybe-uninitialized at -O1
            const JSONValue code(published.codes[i]);
            const JSONValue count(published.nave[i]);
            codes.append(code);
            nave.append(count);
        }
        summary.insert("version", static_cast<std::int64_t>(version));
        summary.insert("sample", static_cast<std::int64_t>(sample));
        summary.insert("codes", std::move(codes));
        summary.insert("nave", std::move(nave));
        summary.insert("channels", published.data.empty() ? std::int64_t{0} : static_cast<std::int64_t>(published.data.front().rows()));
        summary.insert("samples", published.data.empty() ? std::int64_t{0} : static_cast<std::int64_t>(published.data.front().cols()));
    });
    return summary;
}

//=============================================================================================================

std::uint64_t EvokedStream::latest(EvokedSet& evoked) const
{
    if (!m_published || !m_info) {
        return 0;
    }
    Published published;
    const std::uint64_t version = m_published->read(published);
    if (version == 0) {
        return 0;
    }
    evoked.info = *m_info;
    evoked.evoked.clear();
    for (std::size_t i = 0; i < published.codes.size(); ++i) {
        if (published.nave[i] == 0) {
            continue;
        }
        Evoked response;
        response.setInfo(*m_info);
        response.times = m_times;
        response.first = -m_settings.pre_stim;
        response.last = m_settings.post_stim - 1;
        response.comment = std::to_string(published.codes[i]);
        response.nave = published.nave[i];
        response.baseline = published.baseline;
        response.data = std::move(published.data[i]);
        evoked.evoked.push_back(std::move(response));
    }
    return version;
}
