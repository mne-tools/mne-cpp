//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     acq_latency.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Engine latency runs of mne_acq_bench: the graph on synthetic://?trigger_out=1, its output recorded back.
 *
 * Pairing: the triggers come from the events of the device's input stream, the pulses from the rising edges of
 * the captured output channel. Each pulse belongs to the latest trigger at or before it if that trigger has no
 * pulse yet, however late it is (a late pulse is a long latency); anything else is a spurious pulse. A trigger the
 * graph processed (before the executor's last block) without a pulse is missed: its pulse could not be written in
 * time or the device had passed its first sample when it was committed. Missed and spurious pulses are deadline
 * misses that a loaded machine produces, so they are counted, not violations; check_latency_budget.py gates them.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_latency.h"

#include <mne/acq/acq.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace acqbench
{
namespace
{

constexpr std::size_t kEeg = 8;        // EEG channels; STI 014 follows them
constexpr int kPulseSamples = 5;       // samples of each output pulse
constexpr double kNodeBudget = 0.25;   // NodePolicy::budget of each node, as a fraction of the block period
constexpr double kBlockBudget = 0.5;   // RunOptions::block_budget, as a fraction of the block period
constexpr std::size_t kMaxView = 4096; // samples per view of the collector's readers

/** The trial triggers of the input and the pulse onsets of the captured output, read on a thread of their own. */
class Collector
{
public:
    Collector(StreamReader triggers, StreamReader capture)
    : m_triggers(std::move(triggers))
    , m_capture(std::move(capture))
    , m_values(kMaxView)
    {
    }

    /** Reads until stop() and then until both streams are drained. */
    void run()
    {
        while (true) {
            const bool triggers = poll_triggers();
            const bool capture = poll_capture();
            if (!triggers && !capture && m_stop.load(std::memory_order_acquire)) {
                return;
            }
        }
    }

    void stop() noexcept
    {
        m_stop.store(true, std::memory_order_release);
    }

    [[nodiscard]] const std::vector<std::uint64_t>& triggers() const noexcept
    {
        return m_triggerSamples;
    }

    [[nodiscard]] const std::vector<std::uint64_t>& pulses() const noexcept
    {
        return m_pulseSamples;
    }

    [[nodiscard]] std::uint64_t lost() const noexcept
    {
        return m_lost;
    }

private:
    bool poll_triggers()
    {
        auto view = m_triggers.acquire(1, 10ms, kMaxView);
        if (!view) {
            return false;
        }
        m_lost += view->lost();
        const auto& events = view->events();
        for (std::size_t e = 0; e < events.size(); ++e) {
            if (events[e].code > 0) {
                m_triggerSamples.push_back(events[e].sample);
            }
        }
        static_cast<void>(m_triggers.release(*view));
        return true;
    }

    bool poll_capture()
    {
        auto view = m_capture.acquire(1, 10ms, kMaxView);
        if (!view) {
            return false;
        }
        m_lost += view->lost();
        const std::size_t samples = view->sampleCount();
        const StreamError decoded = decode(*view, StridedMatrixRef<float>::columnMajor(m_values.data(), 1, samples));
        const std::uint64_t first = view->firstSample();
        static_cast<void>(m_capture.release(*view));
        if (!decoded.ok()) {
            return true;
        }
        for (std::size_t i = 0; i < samples; ++i) {
            const bool high = m_values[i] >= 0.5F;
            if (high && !m_high) {
                m_pulseSamples.push_back(first + i);
            }
            m_high = high;
        }
        return true;
    }

    StreamReader m_triggers;
    StreamReader m_capture;
    std::vector<float> m_values;
    std::vector<std::uint64_t> m_triggerSamples;
    std::vector<std::uint64_t> m_pulseSamples;
    std::uint64_t m_lost = 0;
    bool m_high = false;
    std::atomic<bool> m_stop{false};
};

/** Pairs every pulse with its trigger and records the latencies. */
void pair_pulses(LatencyResult& result, const std::vector<std::uint64_t>& triggers, const std::vector<std::uint64_t>& pulses,
                 std::uint64_t processedEnd)
{
    DurationHistogram latency;
    std::vector<bool> answered(triggers.size(), false);
    std::size_t t = 0;
    for (const std::uint64_t pulse : pulses) {
        while (t + 1 < triggers.size() && triggers[t + 1] <= pulse) {
            ++t;
        }
        if (t < triggers.size() && triggers[t] <= pulse && !answered[t]) {
            answered[t] = true;
            ++result.matched;
            latency.record(std::chrono::nanoseconds(std::llround(1e9 * static_cast<double>(pulse - triggers[t]) / result.sfreq)));
        } else {
            ++result.spurious;
        }
    }
    for (std::size_t k = 0; k < triggers.size(); ++k) {
        if (triggers[k] < processedEnd) {
            ++result.triggers;
            if (!answered[k]) {
                ++result.missed;
            }
        }
    }
    result.pulses = pulses.size();
    result.endToEnd = latency.summary();
}

JSONObject summary_json(const DurationSummary& summary)
{
    const auto us = [](std::chrono::nanoseconds ns) {
        return static_cast<double>(ns.count()) / 1e3;
    };
    return JSONObject{{"count", static_cast<double>(summary.count)}, {"min_us", us(summary.min)}, {"p50_us", us(summary.p50)}, {"p99_us", us(summary.p99)}, {"p999_us", us(summary.p999)}, {"max_us", us(summary.max)}, {"mean_us", us(summary.mean)}};
}

} // namespace

//=============================================================================================================

std::string latencyUnavailable(std::string_view source)
{
    if (source == "synthetic") {
        return {};
    }
    return std::format("source '{}' does not record its output back; the latency run supports synthetic", source);
}

//=============================================================================================================

LatencyResult runLatency(const LatencySettings& settings)
{
    LatencyResult result;
    result.source = settings.source;
    result.sfreq = settings.sfreq;
    result.block = settings.block;
    result.uri = std::format("synthetic://?eeg={}&sfreq={}&block={}&interval={}&seed=1&trigger_out=1", kEeg, settings.sfreq, settings.block,
                             settings.interval);
    const auto fail = [&result](std::string why) {
        result.violations.push_back(std::move(why));
        return result;
    };

    auto device = AcquisitionDevice::open(result.uri);
    if (!device) {
        return fail(std::format("cannot open {}: {}", result.uri, device.error().text()));
    }
    const SampleStream input = device->stream(0);
    const SampleStream output = device->findStream("trigger_out");
    const SampleStream capture = device->findStream("trigger_out_capture");
    if (!output.isValid() || !capture.isValid()) {
        return fail("the device has no trigger_out and trigger_out_capture streams");
    }
    auto triggerReader = input.reader(StreamReader::ReadMode::Lossless);
    auto captureReader = capture.reader(StreamReader::ReadMode::Lossless);
    if (!triggerReader || !captureReader) {
        return fail("cannot read the input or the captured output");
    }

    // replay -> filter -> trigger, timed, with budgets per node and per block
    const auto period = std::chrono::nanoseconds(std::llround(1e9 * static_cast<double>(settings.block) / settings.sfreq));
    StreamSource::Settings sourceSettings;
    sourceSettings.low_latency = true;
    TriggerOutput::Settings triggerSettings;
    triggerSettings.channel = static_cast<int>(kEeg);
    triggerSettings.pulse_samples = kPulseSamples;
    auto trigger = std::make_shared<TriggerOutput>(output, triggerSettings);
    NodeGraph graph;
    graph.add("source", std::make_shared<StreamSource>(input, nullptr, sourceSettings))
        .add("filter", std::make_shared<FilterStream>(FilterStream::Settings{}))
        .add("trigger", trigger)
        .connect("source", "filter")
        .connect("filter", "trigger");
    NodePolicy budgeted;
    budgeted.budget = std::chrono::nanoseconds(std::llround(kNodeBudget * static_cast<double>(period.count())));
    for (const char* id : {"source", "filter", "trigger"}) {
        graph.set_policy(id, budgeted);
    }
    CompileOptions compileOptions;
    compileOptions.block_size = static_cast<Eigen::Index>(settings.block);
    compileOptions.timing = true;
    auto compiled = CompiledGraph::compile(graph, compileOptions);
    if (!compiled) {
        return fail(std::format("cannot compile the graph: {}", compiled.error().message));
    }
    BlockExecutor executor(*compiled);

    Collector collector(std::move(*triggerReader), std::move(*captureReader));
    if (const StreamError started = device->start(); !started.ok()) {
        return fail(std::format("cannot start {}: {}", result.uri, started.text()));
    }
    std::thread collecting([&collector] { collector.run(); });
    RunOptions runOptions;
    runOptions.max_blocks = static_cast<std::uint64_t>(std::llround(settings.seconds * settings.sfreq / static_cast<double>(settings.block)));
    runOptions.block_budget = std::chrono::nanoseconds(std::llround(kBlockBudget * static_cast<double>(period.count())));
    const auto started = std::chrono::steady_clock::now();
    const auto stats = executor.run(runOptions);
    result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::this_thread::sleep_for(4 * period + 50ms); // the device emits the last pulses, written up to two blocks ahead
    static_cast<void>(device->stop());
    collector.stop();
    collecting.join();
    if (!stats) {
        return fail(std::format("the run failed: {}", stats.error().message));
    }

    result.blocks = stats->blocks;
    result.overloads = stats->overloads;
    result.lostSamples = stats->lost + collector.lost();
    result.blockBudgetNs = runOptions.block_budget.count();
    result.lateWrites = trigger->missed();
    result.lateCommits = output.stats().lateCommits;
    const std::shared_ptr<CompiledGraph> ran = executor.graph();
    result.graph = ran->block_timing();
    result.lostTimings = ran->lost_timings();
    for (const std::string& id : ran->order()) {
        const NodeStats node = ran->node_stats(id);
        result.nodes.push_back({id, node.timing, node.calls, node.overruns, ran->policy(id).budget.count()});
    }
    pair_pulses(result, collector.triggers(), collector.pulses(), stats->next_sample);

    if (result.matched == 0) {
        result.violations.push_back("no pulse was paired with a trigger");
    }
    if (result.lostSamples > 0) {
        result.violations.push_back(std::format("{} samples were lost", result.lostSamples));
    }
    return result;
}

//=============================================================================================================

JSONObject latencyJson(const LatencyResult& result)
{
    JSONObject nodes;
    for (const LatencyNodeTiming& node : result.nodes) {
        JSONObject entry = summary_json(node.timing);
        entry.insert("calls", static_cast<double>(node.calls));
        entry.insert("overruns", static_cast<double>(node.overruns));
        entry.insert("budget_us", static_cast<double>(node.budgetNs) / 1e3);
        nodes.insert(node.id, entry);
    }
    JSONArray violations;
    for (const std::string& violation : result.violations) {
        violations.append(violation);
    }
    return JSONObject{{"source", result.source},
                      {"uri", result.uri},
                      {"sfreq", result.sfreq},
                      {"block", static_cast<double>(result.block)},
                      {"block_us", 1e6 * static_cast<double>(result.block) / result.sfreq},
                      {"seconds", result.seconds},
                      {"triggers", static_cast<double>(result.triggers)},
                      {"pulses", static_cast<double>(result.pulses)},
                      {"matched", static_cast<double>(result.matched)},
                      {"missed", static_cast<double>(result.missed)},
                      {"spurious", static_cast<double>(result.spurious)},
                      {"missed_percent", result.triggers > 0 ? 100.0 * static_cast<double>(result.missed) / static_cast<double>(result.triggers) : 0.0},
                      {"spurious_percent", result.pulses > 0 ? 100.0 * static_cast<double>(result.spurious) / static_cast<double>(result.pulses) : 0.0},
                      {"late_writes", static_cast<double>(result.lateWrites)},
                      {"late_commits", static_cast<double>(result.lateCommits)},
                      {"blocks", static_cast<double>(result.blocks)},
                      {"overloads", static_cast<double>(result.overloads)},
                      {"block_budget_us", static_cast<double>(result.blockBudgetNs) / 1e3},
                      {"lost_samples", static_cast<double>(result.lostSamples)},
                      {"lost_timings", static_cast<double>(result.lostTimings)},
                      {"cycle_counter", CycleClock::hardware()},
                      {"end_to_end", summary_json(result.endToEnd)},
                      {"graph", summary_json(result.graph)},
                      {"nodes", nodes},
                      {"passed", result.violations.empty()},
                      {"violations", violations}};
}

} // namespace acqbench
