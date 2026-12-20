//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_scan_nodes.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The engine nodes of MNE Scan on synthetic data: registration, live parameters, published results.
 *
 * Every node that replaces a 2.x Scan plugin (T4.2, D39) is registered in NodeRegistry with the descriptions of its
 * live parameters, whose ids are the attributes it is created from; its parameters change live and its results are
 * published into latest-value slots. Qt-free; the Realtime CI job runs it under RealtimeSanitizer. The parity with
 * the 2.x plugins is checked by test_engine_scan2x_equivalence.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/allocation_counter.h"
#include <mne/core/channel_info.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/dsp/filter/fir_stream_filter.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>
#include <mne/engine/node_registry.h>
#include <mne/engine/nodes/connectivity_stream.h>
#include <mne/engine/nodes/covariance_stream.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/forward_stream.h>
#include <mne/engine/nodes/head_position_stream.h>
#include <mne/engine/nodes/noise_reduction_stream.h>
#include <mne/engine/nodes/source_estimate_stream.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <format>
#include <memory>
#include <print>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0;

bool check(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    if (!condition) {
        ++g_failures;
    }
    return condition;
}

/** @p eeg EEG channels and one stimulus channel at @p sfreq. */
std::shared_ptr<Info> synthetic_info(int eeg, double sfreq)
{
    auto info = std::make_shared<Info>();
    info->sfreq = sfreq;
    for (int i = 0; i <= eeg; ++i) {
        ChannelInfo ch;
        ch.kind = i < eeg ? FIFFV_EEG_CH : FIFFV_STIM_CH;
        ch.unit = FIFF_UNIT_V;
        ch.ch_name = i < eeg ? std::format("EEG {:03}", i + 1) : std::string("STI 014");
        ch.range = 1.0f;
        ch.cal = 1.0f;
        ch.chpos.coil_type = i < eeg ? FIFFV_COIL_EEG : FIFFV_COIL_NONE;
        ch.coord_frame = FIFFV_COORD_HEAD;
        ch.chpos.r0 << 0.05f * std::cos(static_cast<float>(i)), 0.05f * std::sin(static_cast<float>(i)), 0.04f;
        info->chs.push_back(ch);
        info->ch_names.push_back(ch.ch_name);
    }
    info->nchan = static_cast<int>(info->chs.size());
    return info;
}

MatrixXd signal(Index rows, Index samples)
{
    MatrixXd data(rows, samples);
    for (Index row = 0; row < rows; ++row) {
        for (Index t = 0; t < samples; ++t) {
            data(row, t) = std::sin(0.11 * static_cast<double>((row + 1) * t)) + 0.3 * std::cos(0.023 * static_cast<double>(t + 7 * row));
        }
    }
    return data;
}

EngineExpected<std::vector<SignalInfo>> prepare(Node& node, const std::shared_ptr<Info>& info, Index block)
{
    const std::array inputs{SignalInfo{.channels = info->nchan, .sfreq = info->sfreq, .info = info, .geometry = {}}};
    return node.prepare(inputs, block);
}

//=============================================================================================================

void scan_nodes_are_registered()
{
    std::println("registration");
    const NodeRegistry& registry = NodeRegistry::instance();
    const std::vector<std::pair<const char*, std::vector<NodeParameterInfo>>> nodes{{"evoked_stream", EvokedStream::parameter_infos()},
                                                                                    {"covariance_stream", CovarianceStream::parameter_infos()},
                                                                                    {"head_position_stream", HeadPositionStream::parameter_infos()},
                                                                                    {"connectivity_stream", ConnectivityStream::parameter_infos()},
                                                                                    {"noise_reduction_stream", NoiseReductionStream::parameter_infos()},
                                                                                    {"forward_stream", ForwardStream::parameter_infos()},
                                                                                    {"source_estimate_stream", SourceEstimateStream::parameter_infos()}};
    for (const auto& [type, infos] : nodes) {
        const std::vector<NodeParameterInfo> registered = registry.parameters(type);
        bool same = registry.has_node(type) && registered.size() == infos.size() && !infos.empty();
        for (std::size_t i = 0; same && i < infos.size(); ++i) {
            same = registered[i].id == infos[i].id && registered[i].apply == infos[i].apply && registered[i].default_value == infos[i].default_value;
        }
        check(same, std::format("{} is registered with the descriptions of its {} live parameters", type, infos.size()));
        // A node created without attributes has every parameter at its default
        auto node = registry.create(type, {});
        bool defaults = node.has_value();
        for (const NodeParameterInfo& info : infos) {
            const auto value = node ? (*node)->parameter(info.id) : EngineExpected<NodeParameterValue>();
            defaults = defaults && value && *value == info.default_value;
        }
        check(defaults, std::format("{} created without attributes has the default of every parameter", type));
    }
    auto bad = registry.create("noise_reduction_stream", JSONObject{{"filter_type", "comb"}});
    check(!bad && bad.error().code == EngineErrorCode::InvalidParameter, "an attribute that is not a valid parameter value is refused");
    auto hpi = registry.create("head_position_stream", JSONObject{{"max_error", 4.0}, {"coil_frequencies", JSONArray{166, 154, 161, 158}}});
    check(hpi && *(*hpi)->parameter("max_error") == NodeParameterValue(4.0) &&
              *(*hpi)->parameter("coil_frequencies") == NodeParameterValue(std::vector<double>{166.0, 154.0, 161.0, 158.0}),
          "attributes set the parameters of the same name");
}

//=============================================================================================================

void noise_reduction_filters_from_a_block_boundary()
{
    std::println("noise_reduction_stream");
    const auto info = synthetic_info(3, 250.0);
    const Index block = 50;
    const int blocks = 10;
    const MatrixXd data = signal(info->nchan, block * blocks);
    auto created = NodeRegistry::instance().create("noise_reduction_stream", JSONObject{{"taps", 64}});
    auto node = std::dynamic_pointer_cast<NoiseReductionStream>(*created);
    if (!check(node && prepare(*node, info, block).has_value(), "the node prepares")) {
        return;
    }
    MatrixXd output(data.rows(), data.cols());
    std::uint64_t allocations = 0;
    bool processed = true;
    for (int index = 0; index < blocks; ++index) {
        if (index == 4) {
            // Staged on the control side, committed between two blocks as the compiled graph does
            auto change = node->stage_parameter("filter", true);
            if (change && *change) {
                (*change)->commit();
            }
        }
        const auto in = data.middleCols(index * block, block);
        auto out = output.middleCols(index * block, block);
        const std::array inputs{BlockView(in.data(), in.rows(), block, static_cast<std::uint64_t>(index * block), 250.0)};
        const std::array outputs{BlockWriteView(out.data(), out.rows(), block, static_cast<std::uint64_t>(index * block), 250.0)};
        mne_test::AllocationScope scope;
        processed = node->process(inputs, outputs).has_value() && processed;
        allocations += scope.stop();
    }
    check(processed, "every block is processed");
    check(allocations == 0, std::format("process() allocates nothing ({} allocations)", allocations));
    check(output.leftCols(4 * block) == data.leftCols(4 * block), "before the switch the output is the input");
    // From the switch: the EEG channels filtered causally from rest, the stimulus channel delayed by half the order
    const double nyquist = 125.0;
    const FilterKernel kernel("NoiseReductionStream", FilterKernel::filter_type_index("BPF"), 64, 20.5 / nyquist, 39.0 / nyquist, 0.1 / nyquist, 250.0,
                              FilterKernel::design_method_index("Cosine"));
    const MatrixXd after = data.rightCols(6 * block);
    const MatrixXd expected = fir_filter_causal(after.topRows(3), kernel.coefficients());
    const double error = (output.rightCols(6 * block).topRows(3) - expected).cwiseAbs().maxCoeff();
    check(error < 1e-10 * expected.cwiseAbs().maxCoeff(), std::format("the EEG channels equal a causal FIR filter from the switch on (error {:.1e})", error));
    const Index delay = kernel.filter_order() / 2;
    RowVectorXd delayed = RowVectorXd::Zero(after.cols());
    delayed.tail(after.cols() - delay) = after.row(3).head(after.cols() - delay);
    check(output.rightCols(6 * block).row(3) == delayed, std::format("the stimulus channel is delayed by the group delay of {} samples", delay));
}

//=============================================================================================================

void connectivity_estimates_on_its_worker()
{
    std::println("connectivity_stream");
    const auto info = synthetic_info(4, 100.0);
    auto created = NodeRegistry::instance().create("connectivity_stream", JSONObject{{"channels", "eeg"}, {"trials", 3}, {"trial_length", 0.5}});
    auto node = std::dynamic_pointer_cast<ConnectivityStream>(*created);
    const Index block = 20;
    if (!check(node && prepare(*node, info, block).has_value() && node->picks().size() == 4, "the node prepares with the EEG channels as nodes")) {
        return;
    }
    const MatrixXd data = signal(info->nchan, 10 * block);
    std::uint64_t allocations = 0;
    bool processed = true;
    for (Index index = 0; index < 10; ++index) {
        const auto in = data.middleCols(index * block, block);
        const std::array inputs{BlockView(in.data(), in.rows(), block, static_cast<std::uint64_t>(index * block), 100.0)};
        mne_test::AllocationScope scope;
        processed = node->process(inputs, {}).has_value() && processed;
        allocations += scope.stop();
        static_cast<void>(node->wait_for_trials(std::chrono::seconds(30)));
    }
    check(processed, "every block is processed");
    check(allocations == 0, std::format("process() allocates nothing ({} allocations)", allocations));
    ConnectivityStream::Published network;
    check(node->latest(network) == 4 && network.trial == 4 && network.matrix.rows() == 4 && std::abs(network.matrix.cwiseAbs().maxCoeff() - 1.0) < 1e-12 &&
              node->dropped_trials() == 0,
          "four trials of 50 samples give four normalized networks of four nodes");
    check(node->stage_parameter("metric", std::string("COH")).has_value(), "the metric is changed while the worker runs");
    static_cast<void>(node->wait_for_trials(std::chrono::seconds(30)));
    check(node->latest(network) == 5 && network.used_freq_bins > 0 && (*node->result_summary("network"))["metric"].to_std_string() == "COH",
          "a new metric republishes the trials of the window");
}

//=============================================================================================================

void head_position_parameters()
{
    std::println("head_position_stream");
    auto created = NodeRegistry::instance().create("head_position_stream", JSONObject{{"window", 400}, {"hop", 200}});
    auto node = std::dynamic_pointer_cast<HeadPositionStream>(*created);
    if (!check(node != nullptr, "the node is created without measurement info")) {
        return;
    }
    check(!node->stage_parameter("hop", std::int64_t{500}), "a hop longer than the window is refused");
    check(node->stage_parameter("movement_threshold", 2.5).has_value() && *node->parameter("movement_threshold") == NodeParameterValue(2.5),
          "the movement threshold is given and read in mm");
    auto restarted = node->replacement("window", std::int64_t{100});
    check(restarted && *(*restarted)->parameter("window") == NodeParameterValue(std::int64_t{100}) && *(*restarted)->parameter("hop") == NodeParameterValue(std::int64_t{100}) &&
              *(*restarted)->parameter("movement_threshold") == NodeParameterValue(2.5),
          "a new window restarts the node with the other settings, the hop at most the window");
    check(node->published_results().front().name == "head_position" && (*node->result_summary("head_position"))["version"].to_integer() == 0,
          "the published result is head_position, empty before the first fit");
}

//=============================================================================================================

void observers_are_bound()
{
    std::println("observation");
    const NodeRegistry& registry = NodeRegistry::instance();
    auto forward = registry.create("forward_stream", {});
    check(forward && !prepare(**forward, synthetic_info(3, 250.0), 50), "a forward solution without model files is refused when prepared");
    auto inverse = registry.create("source_estimate_stream", {});
    check(inverse && prepare(**inverse, synthetic_info(3, 250.0), 50).error().code == EngineErrorCode::NotReady, "a source estimate without a forward solution is not ready");
    const auto unreadable = registry.create("source_estimate_stream", JSONObject{{"forward", "no-such-folder/missing-fwd.fif"}});
    check(!unreadable && unreadable.error().code == EngineErrorCode::InvalidParameter && unreadable.error().message.find("missing-fwd.fif") != std::string::npos,
          "a forward solution that cannot be read is an error, not an exception");

    NodeGraph graph;
    graph.add("cov", *registry.create("covariance_stream", {}), {}, "covariance_stream");
    graph.add("inv", *inverse, JSONObject{{"covariance_from", "cov"}}, "source_estimate_stream");
    check(NodeRegistry::bind_observers(graph).has_value(), "covariance_from binds the source estimate to the covariance node");
    NodeGraph wrong;
    wrong.add("cov", *registry.create("covariance_stream", {}), JSONObject{{"head_position_from", "inv"}}, "covariance_stream");
    wrong.add("inv", *inverse, JSONObject{{"forward_from", "cov"}}, "source_estimate_stream");
    const auto refused = NodeRegistry::bind_observers(wrong);
    check(!refused && refused.error().code == EngineErrorCode::InvalidParameter, "a node that does not publish the observed result is refused");
    NodeGraph unknown;
    unknown.add("inv", *inverse, JSONObject{{"covariance_from", "nowhere"}}, "source_estimate_stream");
    const auto missing = NodeRegistry::bind_observers(unknown);
    check(!missing && missing.error().code == EngineErrorCode::InvalidGraph, "an unknown node is refused");
}

//=============================================================================================================

void scan_nodes_refuse_what_they_do_not_have()
{
    std::println("refusals");
    const NodeRegistry& registry = NodeRegistry::instance();
    const auto info = synthetic_info(3, 250.0);
    const std::array two{SignalInfo{.channels = info->nchan, .sfreq = info->sfreq, .info = info, .geometry = {}},
                         SignalInfo{.channels = info->nchan, .sfreq = info->sfreq, .info = info, .geometry = {}}};
    for (const char* type : {"evoked_stream", "covariance_stream", "head_position_stream", "connectivity_stream", "noise_reduction_stream", "forward_stream",
                             "source_estimate_stream"}) {
        auto node = registry.create(type, {});
        if (!check(node.has_value(), std::format("{} is created", type))) {
            continue;
        }
        Node& n = **node;
        check(n.parameter("no_such").error().code == EngineErrorCode::InvalidParameter, std::format("{} has no parameter no_such", type));
        check(n.stage_parameter("no_such", 1.0).error().code == EngineErrorCode::InvalidParameter, std::format("{} stages no parameter no_such", type));
        check(n.result_summary("no_such").error().code == EngineErrorCode::UnknownData, std::format("{} publishes no result no_such", type));
        check(n.prepare(two, 50).error().code == EngineErrorCode::ShapeMismatch, std::format("{} refuses two inputs", type));
        std::array<double, 4 * 50> block{};
        check(n.process(std::array{BlockView(block.data(), 4, 50, 0, 250.0)}, {}).error() == EngineErrorCode::NotPrepared, std::format("{} processes nothing before it is prepared", type));
        for (const PublishedResultInfo& result : n.published_results()) {
            check(n.result_summary(result.name).has_value(), std::format("{} summarises its result {}", type, result.name));
        }
    }
    // Connectivity restarts for a new window, trial length or channel type, with the other settings
    auto connectivity = std::dynamic_pointer_cast<ConnectivityStream>(*registry.create("connectivity_stream", JSONObject{{"trials", 3}}));
    for (const auto& [id, value] : {std::pair<const char*, NodeParameterValue>{"window", std::string("Ones")},
                                    std::pair<const char*, NodeParameterValue>{"trial_length", 0.5},
                                    std::pair<const char*, NodeParameterValue>{"channels", std::string("eeg")}}) {
        auto restarted = connectivity->replacement(id, value);
        check(restarted && *(*restarted)->parameter(id) == value && *(*restarted)->parameter("trials") == NodeParameterValue(std::int64_t{3}),
              std::format("connectivity restarts with {} and keeps its trials", id));
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    mne_test::install_malloc_hook();
    scan_nodes_are_registered();
    noise_reduction_filters_from_a_block_boundary();
    connectivity_estimates_on_its_worker();
    head_position_parameters();
    observers_are_bound();
    scan_nodes_refuse_what_they_do_not_have();
    std::println("{} failure(s)", g_failures);
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
