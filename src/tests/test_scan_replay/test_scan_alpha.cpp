//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan_alpha.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Scan alpha observations on a replayed recording and the synthetic device.
 *
 * The expected values were generated with MNE-Python 1.13.2 for the second channel x of recording():
 * w = np.lib.stride_tricks.sliding_window_view(x, 100)[::25]
 * psd, f = mne.time_frequency.psd_array_welch(w, 100, fmin=8, fmax=13, n_fft=100, window="boxcar")
 * p = psd.sum(-1)  # df = 1 Hz
 * z = (p[7:] - p[:4].mean()) / p[:4].std()  # window 7 is the first disjoint from all four
 * Compare power to relative 1e-10 and z to absolute 1e-10 for FFT vs direct projection roundoff.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "scan_alpha.h"
#include "scan_session.h"
#include <mne/base/cycle_clock.h>
#include <mne/base/json.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/node_registry.h>
#include <mne/engine/nodes/recording_source.h>
#include <mne/mna/engine_setup.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <memory>
#include <numbers>

using namespace mne;
using namespace std::chrono_literals;

namespace
{

std::uint64_t ticks = 0;

std::uint64_t fake_ticks() noexcept MNE_NONBLOCKING
{
    return ticks;
}

std::shared_ptr<Info> eeg_info()
{
    auto info = std::make_shared<Info>();
    info->sfreq = 100.0f;
    info->nchan = 2;
    info->ch_names = {"Fp1", "Oz"};
    for (const auto& name : info->ch_names) {
        auto& channel = info->chs.emplace_back();
        channel.ch_name = name;
        channel.kind = FIFFV_EEG_CH;
        channel.unit = FIFF_UNIT_V;
    }
    return info;
}

Eigen::MatrixXd recording()
{
    constexpr std::array amplitude{2.0, 4.0, 8.0, 1.0};
    Eigen::MatrixXd data(2, 400);
    data.row(0).setConstant(1.0); // An artifact on the unselected channel must not blank Oz.
    for (int i = 0; i < 400; ++i) {
        const double phase = 2.0 * std::numbers::pi * 10 * (i / 100.0);
        data(1, i) = 1e-6 * (amplitude[i / 100] * std::sin(phase) + 5.0 * std::cos(2.0 * phase));
    }
    return data;
}

} // namespace

class TestScanAlpha
{
public:
    void replaysEveryHop();
    void timesBlockUpdates();
    void blanksAndRecalibrates();
    void observesSyntheticSession();
};

//=============================================================================================================

void TestScanAlpha::replaysEveryHop()
{
    constexpr std::array power{2.0e-12, 3.442148278858983e-12, 4.925943576335313e-12, 6.442148278858972e-12,
                               8.0e-12, 1.376859311543591e-11, 1.970377430534123e-11, 2.576859311543598e-11,
                               3.2e-11, 2.341631641602263e-11, 1.534280881010751e-11, 7.666316416022589e-12, 5.0e-13};
    constexpr std::array scores{13.02344650020257, 16.78651195938241, 11.6029372376919, 6.72745114457494, 2.091717367120121, -2.235927781761058};
    const std::atomic<bool> ended{false};
    NodeRegistry nodes;
    register_scan_alpha(nodes, ended, fake_ticks);
    for (int block : {1, 17, 128}) {
        const auto sink = nodes.create("alpha_feedback", JSONObject{{"channel", "Oz"}});
        MNE_VERIFY(sink);
        NodeGraph graph;
        graph.add("source", std::make_shared<RecordingSource>(recording(), eeg_info())).add("meter", *sink).connect("source", "meter");
        CompileOptions options;
        options.block_size = block;
        const auto compiled = CompiledGraph::compile(graph, options);
        MNE_VERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
        for (int first = 0; first < 400; first += block) {
            MNE_VERIFY((*compiled)->acquire(0ns));
            MNE_VERIFY((*compiled)->process());
            const auto result = (*sink)->result_summary("alpha");
            MNE_VERIFY(result);
            const int count = std::min(400, first + block);
            if (count < 100) {
                MNE_COMPARE((*result)["version"].to_integer(), 0);
                MNE_VERIFY((*result)["z_score"].is_null());
                continue;
            }
            const int hop = (count - 100) / 25;
            // Each update's own completing block determines the tail, even on subsequent reads.
            const int end = 99 + hop * 25;
            const int blockEnd = std::min(400, (end / block + 1) * block) - 1;
            MNE_COMPARE((*result)["block_tail_samples"].to_integer(-1), blockEnd - end);
            MNE_COMPARE((*result)["block_to_update_ns"].to_integer(-1), 0);
            MNE_COMPARE((*result)["age_ns"].to_integer(-1), 0);
            MNE_COMPARE((*result)["window_span_ns"].to_integer(), 990000000);
            MNE_COMPARE((*result)["version"].to_integer(), hop + 1);
            MNE_COMPARE((*result)["sample"].to_integer(), 99 + hop * 25);
            MNE_VERIFY(std::abs((*result)["power_v2"].to_double() / power[hop] - 1.0) < 1e-10);
            if (hop < 7) {
                MNE_COMPARE((*result)["status"].to_string(), "calibrating");
                MNE_VERIFY((*result)["z_score"].is_null());
            } else {
                MNE_COMPARE((*result)["status"].to_string(), "feedback");
                MNE_VERIFY(std::abs((*result)["z_score"].to_double() - scores[hop - 7]) < 1e-10);
            }
        }
    }
}

//=============================================================================================================

void TestScanAlpha::timesBlockUpdates()
{
    const std::atomic<bool> ended{false};
    NodeRegistry nodes;
    // One block start, two publications, then three reads. The last read regresses behind publication.
    static constexpr std::array<std::uint64_t, 6> times{1000, 1300, 2000, 2500, 3000, 1900};
    static std::size_t next = 0;
    next = 0;
    register_scan_alpha(nodes, ended, []() noexcept MNE_NONBLOCKING { return next < times.size() ? times[next++] : 0; });
    const auto sink = nodes.create("alpha_feedback", JSONObject{{"channel", "Oz"}});
    MNE_VERIFY(sink);
    const std::array inputs{SignalInfo{.channels = 2, .sfreq = 100.0, .info = eeg_info()}};
    MNE_VERIFY((*sink)->prepare(inputs, 130));
    const auto data = recording();
    const std::array block{BlockView(data.data(), 2, 130, 0, 100.0)};
    MNE_VERIFY((*sink)->process(block, {}));
    for (const int age : {500, 1000}) {
        const auto result = (*sink)->result_summary("alpha").value();
        MNE_COMPARE(result["sample"].to_integer(), 124);
        MNE_COMPARE(result["block_tail_samples"].to_integer(), 5);
        MNE_COMPARE(result["block_to_update_ns"].to_integer(), std::llround(1000 * CycleClock::ns_per_tick()));
        MNE_COMPARE(result["age_ns"].to_integer(), std::llround(age * CycleClock::ns_per_tick()));
    }
    const auto invalid = (*sink)->result_summary("alpha").value();
    MNE_VERIFY(invalid["status"].to_string() == "stale" && !invalid.contains("age_ns"));
}

//=============================================================================================================

void TestScanAlpha::blanksAndRecalibrates()
{
    const std::atomic<bool> ended{false};
    NodeRegistry nodes;
    register_scan_alpha(nodes, ended, fake_ticks);
    const auto sink = nodes.create("alpha_feedback", JSONObject{{"channel", "Oz"}});
    MNE_VERIFY(sink);
    auto info = eeg_info();
    const std::array inputs{SignalInfo{.channels = 2, .sfreq = 100.0, .info = info}};
    info->bads = {"Oz"};
    MNE_VERIFY(!(*sink)->prepare(inputs, 400));
    info->bads.clear();
    MNE_VERIFY((*sink)->prepare(inputs, 400));
    auto data = recording();
    const auto feed = [&](std::uint64_t first, int count) {
        const std::array block{BlockView(data.data(), 2, count, first, 100.0)};
        return (*sink)->process(block, {}).has_value();
    };
    const auto summary = [&] {
        return (*sink)->result_summary("alpha").value();
    };
    constexpr std::int64_t start = 5000000007;
    MNE_VERIFY(feed(start, 400));
    MNE_VERIFY(summary()["z_score"].is_number());
    ticks += static_cast<std::uint64_t>(2e9 / CycleClock::ns_per_tick());
    MNE_COMPARE(summary()["status"].to_string(), "stale");
    MNE_VERIFY(std::abs(summary()["age_ns"].to_double() - 2e9) <= CycleClock::ns_per_tick() + 1);
    MNE_VERIFY(summary()["z_score"].is_null() && summary()["power_v2"].is_null());
    MNE_VERIFY(feed(start + 400, 25));
    MNE_VERIFY(summary()["z_score"].is_number());
    data(1, 0) = std::numeric_limits<double>::quiet_NaN();
    MNE_VERIFY(feed(start + 425, 1));
    MNE_COMPARE(summary()["sample"].to_integer(), start + 425);
    MNE_COMPARE(summary()["status"].to_string(), "rejected");
    MNE_VERIFY(summary()["z_score"].is_null());
    data = recording();
    MNE_VERIFY(feed(start + 426, 124));
    MNE_VERIFY(summary()["z_score"].is_number());
    data(1, 0) = 101e-6;
    MNE_VERIFY(feed(start + 550, 1));
    MNE_COMPARE(summary()["status"].to_string(), "rejected");
    MNE_VERIFY(summary()["z_score"].is_null());
    data = recording();
    MNE_VERIFY(feed(start + 551, 124));
    MNE_VERIFY(summary()["z_score"].is_number());
    MNE_VERIFY(feed(start + 700, 1));
    MNE_COMPARE(summary()["sample"].to_integer(), start + 700);
    MNE_COMPARE(summary()["status"].to_string(), "gap");
    MNE_VERIFY(summary()["z_score"].is_null());
    MNE_VERIFY(feed(start + 701, 99));
    MNE_COMPARE(summary()["status"].to_string(), "calibrating");
    MNE_VERIFY(summary()["z_score"].is_null());
    (*sink)->reset();
    for (int i = 0; i < 4; ++i) {
        MNE_VERIFY(feed(100 * i, 100));
    }
    MNE_COMPARE(summary()["status"].to_string(), "zero_variance");
    MNE_VERIFY(summary()["z_score"].is_null());
}

//=============================================================================================================

void TestScanAlpha::observesSyntheticSession()
{
    EngineSetup setup;
    setup.name = "alpha";
    setup.execution.block_size = 17;
    auto& source = setup.sources.emplace_back();
    source.id = "source";
    source.attributes["uri"] = "synthetic://?eeg=2&sfreq=100&seed=7&speed=4";
    PipelineNode meter;
    meter.id = "meter";
    meter.op_type = "alpha_feedback";
    meter.exec_mode = ExecutionMode::Stream;
    meter.attributes["channel"] = "EEG 002";
    auto& input = meter.inputs.emplace_back();
    input.name = "in";
    input.source_node_id = "source";
    input.source_port_name = "out";
    setup.graph.add_node(meter);
    ScanSession session({});
    const auto loaded = session.load_setup(setup);
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    const auto observe = [&] {
        const auto reply = session.registry().invoke("observe.result", JSONObject{{"node", "meter"}, {"name", "alpha"}});
        return reply ? reply->to_object()["summary"].to_object() : JSONObject{};
    };
    MNE_COMPARE(observe()["status"].to_string(), "waiting");
    MNE_VERIFY(session.start());
    MNE_TRY_VERIFY_WITH_TIMEOUT(observe()["z_score"].is_number(), 10000);
    const JSONObject result = observe();
    MNE_COMPARE(result["channel"].to_string(), "EEG 002");
    MNE_COMPARE(result["sample"].to_integer(), 99 + 25 * (result["version"].to_integer() - 1));
    MNE_VERIFY(session.stop());
    MNE_COMPARE(observe()["status"].to_string(), "stopped");
    MNE_VERIFY(observe()["z_score"].is_null());
}

//=============================================================================================================

MNE_TEST_MAIN(TestScanAlpha, MNE_TEST(replaysEveryHop), MNE_TEST(timesBlockUpdates), MNE_TEST(blanksAndRecalibrates), MNE_TEST(observesSyntheticSession))
