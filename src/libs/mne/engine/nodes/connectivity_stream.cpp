//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     connectivity_stream.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     July, 2018
 * @brief    Definition of the ConnectivityStream Class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "connectivity_stream.h"

#include <mne/base/log.h>
#include <mne/base/realtime.h>
#include <mne/base/string_utils.h>
#include <mne/connectivity/compute_connectivity.h>
#include <mne/core/channel_name.h>
#include <mne/core/info.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <exception>
#include <format>
#include <mutex>
#include <thread>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

namespace
{

constexpr std::array<const char*, 9> kMetrics{"COR", "COH", "IMAGCOH", "XCOR", "PLI", "DSWPLI", "USPLI", "WPLI", "PLV"};

/** The rows of @p info that are the nodes of @p channels, as the 2.x plugin picked them; bad channels left out. */
std::vector<int> node_rows(const Info& info, const std::string& channels)
{
    StringList exclude = info.bads;
    for (const std::string& name : info.ch_names) {
        if (name.find("EOG") != std::string::npos) {
            exclude.push_back(name);
        }
    }
    RowVectorXi picks;
    if (channels == "grad") {
        // The first gradiometer of each pair (consecutive channels) whose first channel is not bad
        const RowVectorXi grads = info.pick_types("grad", false, false);
        std::vector<int> rows;
        rows.reserve(static_cast<std::size_t>(grads.size() / 2 + 1));
        for (Index i = 0; i + 1 < grads.size(); i += 2) {
            if (!has_channel(info.bads, info.ch_names[static_cast<std::size_t>(grads(i))])) {
                rows.push_back(grads(i));
            }
        }
        return rows;
    }
    if (channels == "mag") {
        picks = info.pick_types("mag", false, false, {}, exclude);
    } else if (channels == "eeg") {
        picks = info.pick_types(false, true, false, {}, exclude);
    } else {
        picks = info.pick_types(true, true, false, {}, exclude);
    }
    return {picks.data(), picks.data() + picks.size()};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/**
 * The worker thread of a node: the ring of completed trials the real-time thread swaps trials into, and the lock of the
 * estimate. The real-time thread owns the slots from the tail on, the worker those from the head to the tail; the
 * worker polls, so handing over a trial is one atomic store and wakes nobody.
 */
struct ConnectivityStream::Worker
{
    static constexpr std::uint64_t kSlots = 8;
    static constexpr std::chrono::microseconds kPoll{500};

    mutable std::mutex lock; /**< The estimate (ConnectivityData, trial count, band, metric) and the publication. */
    std::thread thread;
    std::array<Eigen::MatrixXd, kSlots> slots; /**< Completed trials. */
    std::array<std::uint64_t, kSlots> ends{};  /**< Sample after each trial. */
    std::atomic<std::uint64_t> head{0};        /**< Next trial the worker estimates. */
    std::atomic<std::uint64_t> tail{0};        /**< Next slot the real-time thread fills. */
    std::atomic<std::uint64_t> busy{0};        /**< The worker estimates a trial. */
    std::atomic<bool> stop{false};
    std::atomic<bool> republish{false}; /**< A new metric: publish the window again. */
    std::atomic<bool> clear{false};     /**< reset(): forget the window before the next trial. */
    std::atomic<std::uint64_t> dropped{0};
    std::uint64_t estimated = 0; /**< Trials estimated; worker side. */
};

//=============================================================================================================

ConnectivityStream::ConnectivityStream(ConnectivityData settings, int trials)
: m_settings(std::move(settings))
, m_trials(trials)
, m_worker(std::make_unique<Worker>())
{
    m_settings.set_keep_trial_data(true);
    trim();
}

//=============================================================================================================

ConnectivityStream::ConnectivityStream(Settings settings)
: m_trials(settings.trials)
, m_node(std::move(settings))
, m_fromSettings(true)
, m_worker(std::make_unique<Worker>())
{
    m_settings.set_keep_trial_data(true);
    m_settings.setConnectivityMethods({m_node.metric});
    m_settings.setWindowType(m_node.window);
}

//=============================================================================================================

ConnectivityStream::~ConnectivityStream()
{
    m_worker->stop.store(true, std::memory_order_release);
    if (m_worker->thread.joinable()) {
        m_worker->thread.join();
    }
}

//=============================================================================================================

std::vector<ConnectivityNetwork> ConnectivityStream::update(const MatrixXd& trial)
{
    if (!m_settings.empty() && (trial.rows() != m_settings.at(0).matData.rows() || trial.cols() != m_settings.at(0).matData.cols())) {
        m_settings.clearAllData();
    }
    m_settings.append(trial);
    trim();
    return compute_connectivity(m_settings);
}

//=============================================================================================================

std::vector<ConnectivityNetwork> ConnectivityStream::networks()
{
    if (m_settings.empty()) {
        return {};
    }
    return compute_connectivity(m_settings);
}

//=============================================================================================================

void ConnectivityStream::set_trial_count(int trials)
{
    m_trials = trials;
    trim();
}

//=============================================================================================================

ConnectivityData& ConnectivityStream::settings()
{
    return m_settings;
}

//=============================================================================================================

void ConnectivityStream::reset() noexcept
{
    // The worker's window is cleared on the worker; the real-time side starts a new trial
    m_filled = 0;
    m_received = 0;
    if (m_published) {
        m_worker->clear.store(true, std::memory_order_release);
    } else {
        m_settings.clearAllData();
    }
}

//=============================================================================================================

void ConnectivityStream::trim()
{
    if (m_trials > 0 && m_settings.size() > m_trials) {
        m_settings.removeFirst(m_settings.size() - m_trials);
    }
}

//=============================================================================================================

NodeSpec ConnectivityStream::spec() const
{
    return {.type = "connectivity_stream", .inputs = {"in"}, .outputs = {}, .delay = 0, .allocation_free = true};
}

//=============================================================================================================

EngineExpected<std::vector<SignalInfo>> ConnectivityStream::prepare(std::span<const SignalInfo> inputs, Eigen::Index /*max_samples*/)
{
    if (inputs.size() != 1) {
        return engine_error(EngineErrorCode::ShapeMismatch, std::format("connectivity has one input, not {}", inputs.size()));
    }
    Worker& worker = *m_worker;
    if (!wait_for_trials(std::chrono::seconds(30))) {
        return engine_error(EngineErrorCode::Failed, "the connectivity worker is still estimating");
    }
    const std::scoped_lock lock(worker.lock);
    Index samples = 0;
    if (m_fromSettings) {
        const std::shared_ptr<const Info>& info = inputs.front().info;
        if (!info) {
            return engine_error(EngineErrorCode::ShapeMismatch, "connectivity needs the measurement info of its input");
        }
        m_picks = node_rows(*info, m_node.channels);
        if (m_picks.size() < 2) {
            return engine_error(EngineErrorCode::ShapeMismatch, std::format("the input has fewer than two {} channels for nodes", m_node.channels));
        }
        RowVectorXi picks(std::ssize(m_picks));
        std::ranges::copy(m_picks, picks.begin());
        m_settings.clearAllData();
        // The 2.x plugin: the sampling rate as an integer, the spectral metrics on the first 100 bins
        m_settings.setSamplingFrequency(static_cast<int>(info->sfreq));
        m_settings.set_frequency_bins(0, 100);
        m_settings.setNodePositions(*info, picks);
        m_settings.setConnectivityMethods({m_node.metric});
        m_settings.setWindowType(m_node.window);
        samples = static_cast<Index>(m_node.trial_length * info->sfreq);
    } else {
        // A node built from ConnectivityData: every channel is a node, a block is a trial
        m_picks.resize(static_cast<std::size_t>(inputs.front().channels));
        std::ranges::generate(m_picks, [row = 0]() mutable { return row++; });
        samples = !m_settings.empty() ? m_settings.at(0).matData.cols() : static_cast<Index>(inputs.front().sfreq);
    }
    if (samples < 2) {
        return engine_error(EngineErrorCode::ShapeMismatch, "a trial needs at least two samples");
    }
    for (const int row : m_picks) {
        if (row < 0 || row >= inputs.front().channels) {
            return engine_error(EngineErrorCode::ShapeMismatch, std::format("node row {} is not in the input of {} channels", row, inputs.front().channels));
        }
    }
    const auto nodes = std::ssize(m_picks);
    m_filling = MatrixXd::Zero(nodes, samples);
    for (MatrixXd& slot : worker.slots) {
        slot = MatrixXd::Zero(nodes, samples);
    }
    m_filled = 0;
    m_received = 0;
    worker.estimated = 0;
    m_published = std::make_unique<LatestValue<Published>>(Published{.matrix = MatrixXd::Zero(nodes, nodes), .used_freq_bins = 0, .trial = 0});
    if (!worker.thread.joinable()) {
        worker.thread = std::thread([this, &worker] {
            while (!worker.stop.load(std::memory_order_acquire)) {
                const std::uint64_t head = worker.head.load(std::memory_order_relaxed);
                const bool trial = head != worker.tail.load(std::memory_order_acquire);
                if (!trial && !worker.republish.load(std::memory_order_acquire) && !worker.clear.load(std::memory_order_acquire)) {
                    std::this_thread::sleep_for(Worker::kPoll);
                    continue;
                }
                worker.busy.store(1, std::memory_order_release);
                {
                    const std::scoped_lock estimate(worker.lock);
                    try {
                        if (worker.clear.exchange(false)) {
                            m_settings.clearAllData();
                        }
                        if (trial) {
                            const std::uint64_t slot = head % Worker::kSlots;
                            ++worker.estimated;
                            worker.republish.store(false, std::memory_order_release);
                            publish_network(update(worker.slots[slot]), worker.ends[slot]);
                        } else if (worker.republish.exchange(false) && !m_settings.empty()) {
                            publish_network(networks(), worker.ends[(head + Worker::kSlots - 1) % Worker::kSlots]);
                        }
                    } catch (const std::exception& e) {
                        Log::warning("[ConnectivityStream] The network could not be estimated: {}", e.what());
                    }
                }
                if (trial) {
                    worker.head.store(head + 1, std::memory_order_release);
                }
                worker.busy.store(0, std::memory_order_release);
            }
        });
    }
    return std::vector<SignalInfo>{};
}

//=============================================================================================================

void ConnectivityStream::publish_network(std::vector<ConnectivityNetwork> estimated, std::uint64_t sample)
{
    // The network of the metric, restricted to the band if it is spectral and normalized, as 2.x emitted it
    if (estimated.empty() || !m_published) {
        return;
    }
    ConnectivityNetwork& network = estimated.front();
    if (network.used_freq_bins() > 0) {
        network.set_frequency_range(static_cast<float>(m_node.l_freq), static_cast<float>(m_node.h_freq));
    }
    network.normalize();
    Published& back = m_published->back();
    back.matrix = network.connectivity_matrix();
    back.used_freq_bins = network.used_freq_bins();
    back.trial = m_worker->estimated;
    m_published->publish(sample);
}

//=============================================================================================================

BlockResult ConnectivityStream::process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept MNE_NONBLOCKING
{
    if (!m_published) {
        return std::unexpected(EngineErrorCode::NotPrepared);
    }
    if (inputs.size() != 1) {
        return std::unexpected(EngineErrorCode::ShapeMismatch);
    }
    for (const int row : m_picks) {
        if (row >= inputs.front().channels()) {
            return std::unexpected(EngineErrorCode::ShapeMismatch);
        }
    }
    add_block(inputs.front());
    return {};
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void ConnectivityStream::add_block(const BlockView& block) noexcept MNE_NONBLOCKING
{
    // Copies into memory prepare() allocated; a full trial is swapped (pointers only) into a free slot of the ring
    const auto data = block.data();
    const Index length = m_filling.cols();
    Worker& worker = *m_worker;
    for (Index done = 0; done < data.cols();) {
        const Index chunk = std::min(length - m_filled, data.cols() - done);
        for (std::size_t node = 0; node < m_picks.size(); ++node) {
            m_filling.row(static_cast<Index>(node)).segment(m_filled, chunk) = data.row(m_picks[node]).segment(done, chunk);
        }
        m_filled += chunk;
        done += chunk;
        m_received += static_cast<std::uint64_t>(chunk);
        if (m_filled < length) {
            continue;
        }
        m_filled = 0;
        const std::uint64_t tail = worker.tail.load(std::memory_order_relaxed);
        if (tail - worker.head.load(std::memory_order_acquire) >= Worker::kSlots) {
            worker.dropped.fetch_add(1, std::memory_order_relaxed);
            continue;
        }
        const std::uint64_t slot = tail % Worker::kSlots;
        worker.slots[slot].swap(m_filling);
        worker.ends[slot] = m_received;
        worker.tail.store(tail + 1, std::memory_order_release);
    }
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

bool ConnectivityStream::wait_for_trials(std::chrono::nanoseconds timeout) const
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    const Worker& worker = *m_worker;
    while (worker.head.load(std::memory_order_acquire) != worker.tail.load(std::memory_order_acquire) || worker.busy.load(std::memory_order_acquire) != 0 ||
           worker.republish.load(std::memory_order_acquire) || worker.clear.load(std::memory_order_acquire)) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(Worker::kPoll);
    }
    return true;
}

//=============================================================================================================

std::uint64_t ConnectivityStream::dropped_trials() const noexcept
{
    return m_worker->dropped.load(std::memory_order_relaxed);
}

//=============================================================================================================

const std::vector<int>& ConnectivityStream::picks() const noexcept
{
    return m_picks;
}

//=============================================================================================================

std::vector<NodeParameterInfo> ConnectivityStream::parameter_infos()
{
    std::vector<NodeParameterInfo> infos;
    infos.reserve(7);
    infos.push_back({.id = "metric",
                     .label = "Metric",
                     .group = "Connectivity",
                     .description = "Connectivity metric; a change republishes the trials of the window.",
                     .type = NodeParameterType::Choice,
                     .options = {kMetrics.begin(), kMetrics.end()},
                     .default_value = std::string("COR"),
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "trials",
                     .label = "Trials",
                     .group = "Connectivity",
                     .description = "Newest trials a network is estimated from.",
                     .type = NodeParameterType::Int,
                     .minimum = 1.0,
                     .maximum = 1000.0,
                     .step = 1.0,
                     .default_value = std::int64_t{10},
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "l_freq",
                     .label = "Lower frequency",
                     .group = "Connectivity",
                     .description = "Lower edge of the band a spectral metric is averaged over.",
                     .type = NodeParameterType::Double,
                     .unit = "Hz",
                     .minimum = 0.0,
                     .step = 1.0,
                     .default_value = 7.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "h_freq",
                     .label = "Upper frequency",
                     .group = "Connectivity",
                     .description = "Upper edge of the band a spectral metric is averaged over.",
                     .type = NodeParameterType::Double,
                     .unit = "Hz",
                     .minimum = 0.0,
                     .step = 1.0,
                     .default_value = 13.0,
                     .apply = ParameterApply::Immediate});
    infos.push_back({.id = "window",
                     .label = "Window",
                     .group = "Connectivity",
                     .description = "Taper of the spectral metrics.",
                     .type = NodeParameterType::Choice,
                     .options = {"Hanning", "Ones"},
                     .default_value = std::string("Hanning"),
                     .apply = ParameterApply::Restart});
    infos.push_back({.id = "trial_length",
                     .label = "Trial length",
                     .group = "Connectivity",
                     .description = "Seconds per trial, whatever the block size.",
                     .type = NodeParameterType::Double,
                     .unit = "s",
                     .minimum = 0.01,
                     .maximum = 60.0,
                     .step = 0.1,
                     .default_value = 1.0,
                     .apply = ParameterApply::Restart});
    infos.push_back({.id = "channels",
                     .label = "Nodes",
                     .group = "Connectivity",
                     .description = "Channels that are the nodes: the first gradiometer of each pair, magnetometers, EEG or MEG and EEG; bad channels left out.",
                     .type = NodeParameterType::Choice,
                     .options = {"grad", "mag", "eeg", "meeg"},
                     .default_value = std::string("grad"),
                     .apply = ParameterApply::Restart});
    return infos;
}

//=============================================================================================================

std::vector<NodeParameterInfo> ConnectivityStream::parameters() const
{
    return parameter_infos();
}

//=============================================================================================================

EngineExpected<NodeParameterValue> ConnectivityStream::parameter(std::string_view id) const
{
    const std::scoped_lock lock(m_worker->lock);
    if (id == "metric") {
        return NodeParameterValue(m_node.metric);
    }
    if (id == "trials") {
        return NodeParameterValue(std::int64_t{m_trials});
    }
    if (id == "l_freq") {
        return NodeParameterValue(m_node.l_freq);
    }
    if (id == "h_freq") {
        return NodeParameterValue(m_node.h_freq);
    }
    if (id == "window") {
        return NodeParameterValue(m_node.window);
    }
    if (id == "trial_length") {
        return NodeParameterValue(m_node.trial_length);
    }
    if (id == "channels") {
        return NodeParameterValue(m_node.channels);
    }
    return engine_error(EngineErrorCode::InvalidParameter, std::format("connectivity has no parameter '{}'", id));
}

//=============================================================================================================

EngineExpected<std::unique_ptr<ParameterChange>> ConnectivityStream::stage_parameter(std::string_view id, const NodeParameterValue& value)
{
    // Read by the worker only: set under its lock, they apply from the next network on
    const std::scoped_lock lock(m_worker->lock);
    if (id == "metric") {
        m_node.metric = std::get<std::string>(value);
        m_settings.setConnectivityMethods({m_node.metric});
        m_worker->republish.store(m_published != nullptr, std::memory_order_release);
    } else if (id == "trials") {
        m_node.trials = static_cast<int>(std::get<std::int64_t>(value));
        set_trial_count(m_node.trials);
    } else if (id == "l_freq") {
        m_node.l_freq = std::get<double>(value);
    } else if (id == "h_freq") {
        m_node.h_freq = std::get<double>(value);
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("connectivity has no parameter '{}' that changes while it runs", id));
    }
    return std::unique_ptr<ParameterChange>();
}

//=============================================================================================================

EngineExpected<std::shared_ptr<Node>> ConnectivityStream::replacement(std::string_view id, const NodeParameterValue& value) const
{
    const std::scoped_lock lock(m_worker->lock);
    Settings settings = m_node;
    settings.trials = m_trials;
    if (id == "window") {
        settings.window = std::get<std::string>(value);
    } else if (id == "trial_length") {
        settings.trial_length = std::get<double>(value);
    } else if (id == "channels") {
        settings.channels = std::get<std::string>(value);
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("connectivity has no parameter '{}' that needs a restart", id));
    }
    return std::shared_ptr<Node>(std::make_shared<ConnectivityStream>(std::move(settings)));
}

//=============================================================================================================

std::vector<PublishedResultInfo> ConnectivityStream::published_results() const
{
    return {{.name = "network", .kind = ResultKind::Connectivity, .description = "Normalized connectivity of the nodes over the newest trials."}};
}

//=============================================================================================================

EngineExpected<JSONObject> ConnectivityStream::result_summary(std::string_view name) const
{
    if (name != "network") {
        return engine_error(EngineErrorCode::UnknownData, std::format("connectivity publishes no result '{}'", name));
    }
    JSONObject summary{{"name", "network"}, {"kind", std::string(to_string(ResultKind::Connectivity))}, {"version", 0}, {"sample", 0}};
    {
        const std::scoped_lock lock(m_worker->lock);
        summary.insert("metric", m_node.metric);
    }
    if (!m_published) {
        return summary;
    }
    m_published->visit([&summary](const Published& published, std::uint64_t version, std::uint64_t sample) {
        summary.insert("version", static_cast<std::int64_t>(version));
        summary.insert("sample", static_cast<std::int64_t>(sample));
        summary.insert("nodes", static_cast<std::int64_t>(published.matrix.rows()));
        summary.insert("used_freq_bins", published.used_freq_bins);
        summary.insert("trial", static_cast<std::int64_t>(published.trial));
    });
    return summary;
}

//=============================================================================================================

std::uint64_t ConnectivityStream::latest(Published& network) const
{
    return m_published ? m_published->read(network) : 0;
}
