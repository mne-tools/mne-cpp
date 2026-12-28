//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_api.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of the Engine API, the NodeRegistry and MNA graphs on the block executor.
 *
 * The engine holds data, runs commands and replays its history as an MNA graph; streaming MNA graphs compile to the
 * same nodes as graphs built in code and give the same results; the stream nodes that still allocate per block
 * (connectivity, head position, source estimate) run in graphs and give what their own update() gives.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/allocation_counter.h"
#include <mne/acq/fiff/stream_info_conversion.h>
#include <mne/connectivity/connectivity.h>
#include <mne/core/constants.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/info.h>
#include <mne/dsp/filter/iir_design.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/engine_api.h>
#include <mne/engine/engine_error.h>
#include <mne/engine/graph_executor.h>
#include <mne/engine/node_registry.h>
#include <mne/engine/nodes/connectivity_stream.h>
#include <mne/engine/nodes/covariance_stream.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/filter_stream.h>
#include <mne/engine/nodes/head_position_stream.h>
#include <mne/engine/nodes/recording_source.h>
#include <mne/engine/nodes/source_estimate_stream.h>
#include <mne/engine/nodes/stream_source.h>
#include <mne/engine/operation_registry.h>
#include <mne/fwd/forward.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/mna/pipeline_graph.h>
#include <mne/base/string_utils.h>
#include <mne/base/json.h>
#include <mne/base/log.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <any>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <algorithm>
#include <filesystem>
#include <utility>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;
using namespace std::chrono_literals;

//=============================================================================================================
// HELPERS
//=============================================================================================================

namespace
{

PipelinePort port(std::string name, PortDirection direction, std::string from = {}, std::string fromPort = {})
{
    PipelinePort p;
    p.name = std::move(name);
    p.direction = direction;
    p.data_kind = PortDataKind::RealTimeStream;
    p.source_node_id = std::move(from);
    p.source_port_name = std::move(fromPort);
    return p;
}

/** A stream node of an MNA graph reading the output @p fromPort of @p from (none for a source). */
PipelineNode stream_node(std::string id, std::string type, JSONObject attributes, std::string from = {}, std::string inputName = "in",
                         std::string fromPort = "out", bool output = true)
{
    PipelineNode node;
    node.id = std::move(id);
    node.op_type = std::move(type);
    node.attributes = std::move(attributes);
    node.exec_mode = ExecutionMode::Stream;
    if (!from.empty()) {
        node.inputs.push_back(port(std::move(inputName), PortDirection::Input, std::move(from), std::move(fromPort)));
    }
    if (output) {
        node.outputs.push_back(port("out", PortDirection::Output));
    }
    return node;
}

/** Whether @p a and @p b hold the same doubles bit for bit. */
bool same_bits(const Eigen::Ref<const Eigen::MatrixXd>& a, const Eigen::Ref<const Eigen::MatrixXd>& b)
{
    if (a.rows() != b.rows() || a.cols() != b.cols()) {
        return false;
    }
    for (Eigen::Index c = 0; c < a.cols(); ++c) {
        for (Eigen::Index r = 0; r < a.rows(); ++r) {
            if (std::bit_cast<std::uint64_t>(a(r, c)) != std::bit_cast<std::uint64_t>(b(r, c))) {
                return false;
            }
        }
    }
    return true;
}

/** Whether two evoked sets hold the same responses bit for bit. */
bool bit_identical(const EvokedSet& a, const EvokedSet& b)
{
    if (a.evoked.size() != b.evoked.size() || a.evoked.empty()) {
        return false;
    }
    for (std::size_t i = 0; i < a.evoked.size(); ++i) {
        const Evoked& x = a.evoked[i];
        const Evoked& y = b.evoked[i];
        if (x.comment != y.comment || x.nave != y.nave || x.data.size() != y.data.size() ||
            !same_bits(x.data, y.data)) {
            return false;
        }
    }
    return true;
}

/** A sink that keeps the last block it saw. */
class LastBlock : public Node
{
public:
    NodeSpec spec() const override
    {
        return {.type = "test_last", .inputs = {"in"}, .outputs = {}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Index max_samples) override
    {
        last = MatrixXd::Zero(inputs.front().channels, max_samples);
        return std::vector<SignalInfo>{};
    }
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept override
    {
        samples = inputs.front().samples();
        last.leftCols(samples) = inputs.front().data();
        return {};
    }
    void reset() noexcept override
    {
    }
    MatrixXd last;
    Index samples = 0;
};

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineApi
 *
 * @brief The Engine API, the NodeRegistry and the stream nodes that run in graphs.
 */
class TestEngineApi
{
public:
    void initTestCase();
    void holdsAndDescribesData();
    void dispatchesCommandsAndReplaysTheHistory();
    void registryCreatesTheBuiltInNodes();
    void mnaGraphEqualsCodeGraph();
    void mnaGraphRecompilesOnlyChangedNodes();
    void instantiateRejectsBrokenGraphs();
    void connectivityNode();
    void headPositionNode();
    void headPositionNodeFitsAsynchronously();
    void sourceEstimateNode();
    void streamSourceErrors();
    void errorCodesHaveDistinctNames();

private:
    std::string m_data;
    std::string m_raw;
};

//=============================================================================================================

void TestEngineApi::initTestCase()
{
    mne_test::install_malloc_hook();
    m_data = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data";
    m_raw = (m_data + "/MEG/sample/sample_audvis_trunc_raw.fif");
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(m_raw)));

    OperationRegistry& registry = OperationRegistry::instance();
    OperationSchema make;
    make.op_type = "test_engine_make";
    make.output_ports = {{"matrix", PortDataKind::Matrix, true, ""}};
    make.attributes = {{"value", OperationAttributeType::Double, false, JSONValue(2.0), ""}, {"label", OperationAttributeType::String, true, JSONValue(JSONValue::Undefined), ""}};
    registry.register_op(make);
    registry.register_op_func("test_engine_make", [](const PortValues&, const JSONObject& attributes) -> PortValues {
        return {{"matrix", MatrixXd(MatrixXd::Constant(2, 3, attributes["value"].to_double()))}};
    });
    OperationSchema scale;
    scale.op_type = "test_engine_scale";
    scale.input_ports = {{"matrix", PortDataKind::Matrix, true, ""}};
    scale.output_ports = {{"scaled", PortDataKind::Matrix, true, ""}};
    scale.attributes = {{"factor", OperationAttributeType::Double, true, JSONValue(JSONValue::Undefined), ""}};
    registry.register_op(scale);
    registry.register_op_func("test_engine_scale", [](const PortValues& inputs, const JSONObject& attributes) -> PortValues {
        const auto factor = attributes["factor"].to_double();
        if (factor < 0.0) {
            throw std::runtime_error("a negative factor");
        }
        return {{"scaled", MatrixXd(std::any_cast<MatrixXd>(inputs.at("matrix")) * factor)}};
    });
    OperationSchema unimplemented;
    unimplemented.op_type = "test_engine_unimplemented";
    registry.register_op(unimplemented);
}

//=============================================================================================================

void TestEngineApi::holdsAndDescribesData()
{
    Engine engine;
    MNE_COMPARE(&engine.operations(), &OperationRegistry::instance());
    MNE_COMPARE(&engine.nodes(), &NodeRegistry::instance());
    const DataHandle number = engine.put("number", 2.5);
    MNE_VERIFY(number.valid());
    MNE_VERIFY(!DataHandle().valid());
    MNE_COMPARE(*engine.get_as<double>(number), 2.5);
    MNE_VERIFY(!engine.get_as<int>(number));
    MNE_VERIFY(!engine.get({"missing"}));

    auto info = std::make_shared<Info>();
    info->sfreq = 250.0;
    info->chs.resize(3);
    auto evoked = std::make_shared<Evoked>();
    evoked->data = MatrixXd::Zero(3, 7);
    evoked->nave = 4;
    evoked->comment = "aud";
    EvokedSet set;
    set.evoked.resize(2);
    Covariance cov;
    cov.dim = 5;
    engine.put("count", 3);
    engine.put("flag", true);
    engine.put("text", std::string("hello"));
    engine.put("matrix", MatrixXd(MatrixXd::Zero(4, 6)));
    engine.put("info", info);
    engine.put("evoked", evoked);
    engine.put("set", set);
    engine.put("cov", std::make_shared<const Covariance>(cov));
    engine.put("other", std::vector<int>{1, 2});
    MNE_COMPARE(engine.handles().size(), std::size_t{10});

    const auto field = [&engine](const char* name, const char* key) {
        return (*engine.inspect({name}))[key];
    };
    MNE_COMPARE(field("number", "type").to_std_string(), std::string("double"));
    MNE_COMPARE(field("count", "value").to_int(), 3);
    MNE_COMPARE(field("flag", "value").to_bool(), true);
    MNE_COMPARE(field("text", "value").to_std_string(), std::string("hello"));
    MNE_COMPARE(field("matrix", "cols").to_int(), 6);
    MNE_COMPARE(field("info", "channels").to_int(), 3);
    MNE_COMPARE(field("info", "sfreq").to_double(), 250.0);
    MNE_COMPARE(field("evoked", "nave").to_int(), 4);
    MNE_COMPARE(field("evoked", "samples").to_int(), 7);
    MNE_COMPARE(field("set", "conditions").to_int(), 2);
    MNE_COMPARE(field("cov", "dim").to_int(), 5);
    MNE_COMPARE(field("other", "type").to_std_string(), std::string("other"));
    MNE_COMPARE(engine.inspect({"missing"}).error().code, EngineErrorCode::UnknownData);

    MNE_VERIFY(engine.release(number));
    MNE_VERIFY(!engine.release(number));
    MNE_COMPARE(engine.handles().size(), std::size_t{9});
}

//=============================================================================================================

void TestEngineApi::dispatchesCommandsAndReplaysTheHistory()
{
    Engine engine;
    auto made = engine.dispatch({.command = "test_engine_make", .parameters = JSONObject{{"label", "a"}}});
    MNE_VERIFY2(made, made ? "" : made.error().message.c_str());
    MNE_COMPARE(made->id, std::string("test_engine_make#1"));
    const DataHandle matrix = made->outputs.at("matrix");
    MNE_COMPARE(matrix.name, std::string("test_engine_make#1/matrix"));
    MNE_COMPARE((*engine.get_as<MatrixXd>(matrix))(1, 2), 2.0); // the default value

    auto scaled = engine.dispatch({.command = "test_engine_scale", .parameters = JSONObject{{"factor", 3.0}}, .inputs = {{"matrix", matrix}}, .id = "scale"});
    MNE_VERIFY(scaled);
    MNE_COMPARE((*engine.get_as<MatrixXd>(scaled->outputs.at("scaled")))(0, 0), 6.0);
    const DataHandle external = engine.put("external", MatrixXd(MatrixXd::Ones(2, 2)));
    MNE_VERIFY(engine.dispatch({.command = "test_engine_scale", .parameters = JSONObject{{"factor", 5.0}}, .inputs = {{"matrix", external}}, .id = "outside"}));

    // What the engine refuses, and that refused invocations stay out of the history
    MNE_COMPARE(engine.dispatch({.command = "no_such_command"}).error().code, EngineErrorCode::UnknownType);
    MNE_COMPARE(engine.dispatch({.command = "test_engine_unimplemented"}).error().code, EngineErrorCode::UnknownType);
    MNE_COMPARE(engine.dispatch({.command = "test_engine_make"}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(engine.dispatch({.command = "test_engine_scale", .parameters = JSONObject{{"factor", 1.0}}}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(engine.dispatch({.command = "test_engine_scale", .parameters = JSONObject{{"factor", 1.0}}, .inputs = {{"matrix", {"nothing"}}}}).error().code,
                EngineErrorCode::UnknownData);
    const auto thrown = engine.dispatch({.command = "test_engine_scale", .parameters = JSONObject{{"factor", -1.0}}, .inputs = {{"matrix", matrix}}});
    MNE_COMPARE(thrown.error().code, EngineErrorCode::Failed);
    MNE_VERIFY(thrown.error().message.find("negative") != std::string::npos);
    MNE_COMPARE(engine.history().size(), std::size_t{3});
    MNE_COMPARE(engine.history().front().parameters["value"].to_double(), 2.0);

    // The history is an MNA graph that the GraphExecutor replays
    PipelineGraph graph = engine.history_graph();
    MNE_COMPARE(graph.nodes().size(), std::size_t{3});
    MNE_COMPARE(graph.node("scale").inputs.front().source_node_id, std::string("test_engine_make#1"));
    MNE_COMPARE(graph.graph_inputs.size(), std::size_t{1});
    MNE_COMPARE(graph.graph_inputs.front().name, std::string("external"));
    MNE_VERIFY(graph.validate().empty());
    const GraphExecutor::Context replay = GraphExecutor::execute(graph, {{"external", MatrixXd(MatrixXd::Ones(2, 2))}});
    MNE_VERIFY(std::any_cast<MatrixXd>(replay.results.at("scale::scaled")) == *engine.get_as<MatrixXd>(scaled->outputs.at("scaled")));
    MNE_COMPARE(std::any_cast<MatrixXd>(replay.results.at("outside::scaled"))(1, 1), 5.0);
}

//=============================================================================================================

void TestEngineApi::registryCreatesTheBuiltInNodes()
{
    const NodeRegistry& registry = NodeRegistry::instance();
    for (const char* type : {"stream_source", "recording_source", "filter_stream", "filter_bandpass", "evoked_stream", "covariance_stream", "noise_psd_stream",
                             "inference_stream", "signal_output", "trigger_output", "display_output", "recording_output", "mri_reconstruction_stream", "sequence_feedback_output", "volume_folder_source", "head_position_stream", "connectivity_stream", "noise_reduction_stream", "forward_stream", "source_estimate_stream"}) {
        MNE_VERIFY2(registry.has_node(type), type);
        MNE_VERIFY(!registry.description(type).empty());
    }
    MNE_VERIFY(registry.description("none").empty());
    MNE_COMPARE(registry.registered_nodes().size(), std::size_t{20});

    const auto code = [&registry](const char* type, const JSONObject& attributes) {
        auto node = registry.create(type, attributes);
        return node ? std::optional<EngineErrorCode>() : std::optional(node.error().code);
    };
    MNE_COMPARE(code("none", {}), EngineErrorCode::UnknownType);
    MNE_COMPARE(code("stream_source", {}), EngineErrorCode::InvalidParameter);
    MNE_COMPARE(code("stream_source", JSONObject{{"uri", "fiff:///no/such/file.fif"}}), EngineErrorCode::Source);
    MNE_COMPARE(code("recording_source", {}), EngineErrorCode::InvalidParameter);
    MNE_COMPARE(code("recording_source", JSONObject{{"path", "/no/such/file.fif"}}), EngineErrorCode::Source);
    MNE_VERIFY(!code("recording_source", JSONObject{{"path", m_raw}}));
    MNE_VERIFY(!code("stream_source", JSONObject{{"uri", "fiff://" + m_raw + "?realtime=0"}, {"gating", true}}));
    MNE_COMPARE(code("filter_stream", JSONObject{{"type", "comb"}}), EngineErrorCode::InvalidParameter);
    MNE_COMPARE(code("filter_stream", JSONObject{{"type", "lowpass"}, {"family", "unknown"}}), EngineErrorCode::InvalidParameter);
    const auto elliptic = registry.create("filter_stream", JSONObject{{"type", "bandpass"}, {"family", "ellip"}, {"rp", 0.25}, {"rs", 60.0}});
    MNE_VERIFY(elliptic);
    const auto bandpass = std::dynamic_pointer_cast<FilterStream>(*elliptic);
    MNE_VERIFY(bandpass);
    MNE_COMPARE(bandpass->settings().family, IirFamily::Elliptic);
    MNE_COMPARE(bandpass->settings().rp, 0.25);
    MNE_COMPARE(bandpass->settings().rs, 60.0);
    MNE_COMPARE(code("filter_bandpass", {}), EngineErrorCode::InvalidParameter);
    MNE_COMPARE(code("noise_psd_stream", JSONObject{{"fft_length", 0}}), EngineErrorCode::InvalidParameter);
    MNE_VERIFY(!code("noise_psd_stream", JSONObject{{"fft_length", 128}, {"blocks", 4}}));
    MNE_VERIFY(!code("covariance_stream", JSONObject{{"half_life", 2.0}}));
    MNE_VERIFY(!code("covariance_stream", JSONObject{{"half_life", 0.0}, {"publish_interval", 0.5}}));
    MNE_COMPARE(code("covariance_stream", JSONObject{{"publish_interval", -1.0}}), std::optional(EngineErrorCode::InvalidParameter));
    MNE_VERIFY(!code("display_output", JSONObject{{"decimation", 2}, {"picks", JSONArray{0}}, {"seconds", 1.0}}));
    MNE_VERIFY(!code("evoked_stream", JSONObject{{"reject", JSONObject{{"mag", 1e-11}}}, {"reject_grad", 4e-10}, {"reject_mag", 0.0}}));
    MNE_COMPARE(registry.parameters("evoked_stream").size(), EvokedStream::parameter_infos().size());
    MNE_COMPARE(code("inference_stream", {}), EngineErrorCode::InvalidParameter);
    MNE_COMPARE(code("inference_stream", JSONObject{{"model", "/no/such/model.onnx"}}), EngineErrorCode::InvalidParameter);

    const auto filter = [&registry](const JSONObject& attributes) {
        return std::dynamic_pointer_cast<FilterStream>(*registry.create(attributes.contains("type") ? "filter_stream" : "filter_bandpass", attributes));
    };
    for (const auto& [name, type] : {std::pair("lowpass", IIRFilter::LowPass), std::pair("highpass", IIRFilter::HighPass), std::pair("bandpass", IIRFilter::BandPass),
                                     std::pair("bandstop", IIRFilter::BandStop)}) {
        MNE_COMPARE(filter(JSONObject{{"type", name}, {"order", 2}})->settings().type, type);
    }
    MNE_COMPARE(filter(JSONObject{{"type", "lowpass"}, {"picks", JSONArray{0, 1}}})->settings().picks, (std::vector<int>{0, 1}));
    MNE_COMPARE(filter(JSONObject{{"l_freq", 1.0}})->settings().type, IIRFilter::HighPass);
    MNE_COMPARE(filter(JSONObject{{"h_freq", 30.0}})->settings().type, IIRFilter::LowPass);
    MNE_COMPARE(filter(JSONObject{{"l_freq", 1.0}, {"h_freq", 30.0}})->settings().type, IIRFilter::BandPass);

    const JSONArray baseline{-0.1, 0.0};
    const auto evoked = std::dynamic_pointer_cast<EvokedStream>(*registry.create(
        "evoked_stream", JSONObject{{"pre_stim", 10}, {"post_stim", 30}, {"trigger_channel", 2}, {"trigger_threshold", 0.9}, {"averages", 5}, {"event_codes", JSONArray{1, 4}}, {"baseline", baseline}, {"reject", JSONObject{{"grad", 4e-10}}}}));
    MNE_VERIFY(evoked);
    MNE_COMPARE(evoked->settings().post_stim, 30);
    MNE_COMPARE(evoked->settings().event_codes, (std::vector<int>{1, 4}));
    MNE_COMPARE(evoked->settings().baseline->first, -0.1f);
    MNE_COMPARE(evoked->settings().reject.at("grad"), 4e-10);

    NodeRegistry custom;
    custom.register_node("null", "Returns no node.", [](const JSONObject&) -> EngineExpected<std::shared_ptr<Node>> { return std::shared_ptr<Node>(); });
    MNE_COMPARE(custom.create("null", {}).error().code, EngineErrorCode::Failed);
    MNE_VERIFY(!custom.has_node("filter_stream"));
}

//=============================================================================================================

void TestEngineApi::mnaGraphEqualsCodeGraph()
{
    // An MNA graph streaming the recording through the batch operation's streaming form into an averaging
    auto raw = read_raw_fif(m_raw);
    MNE_VERIFY(raw);
    const int trigger = static_cast<int>(std::distance(raw->info.ch_names.begin(), std::ranges::find(raw->info.ch_names, "STI 014")));
    PipelineGraph graph;
    graph.add_node(stream_node("source", "recording_source", JSONObject{{"path", m_raw}}));
    graph.add_node(stream_node("filter", "filter_bandpass", JSONObject{{"l_freq", 1.0}, {"h_freq", 40.0}}, "source", "raw_data", "out"));
    graph.node("filter").outputs.front().name = "filtered";
    graph.add_node(stream_node("average", "evoked_stream", JSONObject{{"pre_stim", 30}, {"post_stim", 90}, {"trigger_channel", trigger}, {"averages", 100}},
                               "filter", "in", "filtered", false));
    graph.param_tree.set_param("average/event_codes", JSONValue(JSONArray{1, 2, 3, 4}));
    Engine engine;
    auto compiled = engine.compile(graph, {.block_size = 64});
    MNE_VERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    MNE_COMPARE((*compiled)->order(), (StringList{"source", "filter", "average"}));
    MNE_VERIFY(BlockExecutor(*compiled).run());
    const auto mna = (*compiled)->node_as<EvokedStream>("average");
    MNE_VERIFY(mna && !mna->evoked().evoked.empty());

    NodeGraph code;
    auto average = std::make_shared<EvokedStream>(EvokedStream::Settings{.pre_stim = 30, .post_stim = 90, .trigger_channel = trigger, .averages = 100, .event_codes = {1, 2, 3, 4}});
    code.add("source", std::make_shared<RecordingSource>(std::move(*raw)))
        .add("filter", std::make_shared<FilterStream>(FilterStream::Settings{.type = IIRFilter::BandPass, .l_freq = 1.0, .h_freq = 40.0}))
        .add("average", average);
    code.connect("source", "filter").connect("filter", "average");
    MNE_VERIFY(BlockExecutor(*CompiledGraph::compile(code, {.block_size = 64})).run());
    MNE_VERIFY(bit_identical(mna->evoked(), average->evoked()));
}

//=============================================================================================================

void TestEngineApi::mnaGraphRecompilesOnlyChangedNodes()
{
    PipelineGraph graph;
    graph.add_node(stream_node("source", "stream_source", JSONObject{{"uri", "fiff://" + m_raw + "?realtime=0"}, {"gating", true}}));
    graph.add_node(stream_node("filter", "filter_stream", JSONObject{{"type", "lowpass"}, {"h_freq", 40.0}}, "source"));
    graph.add_node(stream_node("cov", "covariance_stream", JSONObject{}, "filter", "in", "out", false));
    auto running = GraphExecutor::compile_stream(graph, {.block_size = 50});
    MNE_VERIFY2(running, running ? "" : running.error().message.c_str());
    BlockExecutor executor(*running);
    MNE_VERIFY(executor.run({.max_blocks = 10}));

    // A parameter change replaces the node it touches; the others, the source among them, carry on
    graph.param_tree.set_param("filter/h_freq", 30.0);
    auto changed = GraphExecutor::compile_stream(graph, {.block_size = 50}, running->get());
    MNE_VERIFY2(changed, changed ? "" : changed.error().message.c_str());
    MNE_COMPARE((*changed)->node("source"), (*running)->node("source"));
    MNE_VERIFY((*changed)->node("filter") != (*running)->node("filter"));
    MNE_COMPARE((*changed)->node("cov"), (*running)->node("cov"));
    MNE_VERIFY(executor.swap(*changed));
    const auto stats = executor.run();
    MNE_VERIFY(stats);
    MNE_COMPARE(stats->gaps, std::uint64_t{0});
    MNE_COMPARE(stats->swaps, std::uint64_t{1});
    MNE_VERIFY((*changed)->node_as<CovarianceStream>("cov")->covariance());

    // Another block size would prepare the running nodes again: refused
    MNE_COMPARE(GraphExecutor::compile_stream(graph, {.block_size = 25}, changed->get()).error().code, EngineErrorCode::InvalidGraph);
}

//=============================================================================================================

void TestEngineApi::instantiateRejectsBrokenGraphs()
{
    const NodeRegistry& registry = NodeRegistry::instance();
    PipelineGraph graphInput;
    graphInput.add_node(stream_node("filter", "filter_stream", {}));
    graphInput.node("filter").inputs.push_back(port("in", PortDirection::Input));
    MNE_COMPARE(registry.instantiate(graphInput).error().code, EngineErrorCode::InvalidGraph);

    PipelineGraph unknownSource;
    unknownSource.add_node(stream_node("filter", "filter_stream", {}, "ghost"));
    MNE_COMPARE(registry.instantiate(unknownSource).error().code, EngineErrorCode::InvalidGraph);

    PipelineGraph unknownType;
    unknownType.add_node(stream_node("source", "recording_source", JSONObject{{"path", m_raw}}));
    unknownType.add_node(stream_node("x", "no_such_node", {}, "source"));
    MNE_COMPARE(registry.instantiate(unknownType).error().code, EngineErrorCode::UnknownType);
    MNE_COMPARE(GraphExecutor::compile_stream(unknownType).error().code, EngineErrorCode::UnknownType);

    // A port name the node does not have maps to its only port; with two ports it is an error
    NodeRegistry nodes;
    nodes.register_node("source", "", [this](const JSONObject&) -> EngineExpected<std::shared_ptr<Node>> {
        return std::shared_ptr<Node>(*RecordingSource::open(m_raw));
    });
    nodes.register_node("last", "", [](const JSONObject&) -> EngineExpected<std::shared_ptr<Node>> { return std::make_shared<LastBlock>(); });
    PipelineGraph renamed;
    renamed.add_node(stream_node("source", "source", {}));
    renamed.add_node(stream_node("sink", "last", {}, "source", "data", "samples", false));
    MNE_VERIFY(nodes.instantiate(renamed));
    renamed.node("sink").inputs.front().source_node_id = "sink"; // the sink has no output to read
    MNE_COMPARE(nodes.instantiate(renamed).error().code, EngineErrorCode::InvalidGraph);
}

//=============================================================================================================

void TestEngineApi::connectivityNode()
{
    ConnectivityData settings;
    settings.setSamplingFrequency(256);
    settings.setFFTSize(256);
    settings.setWindowType("hanning");
    settings.setNodePositions(PositionSet(MatrixX3f::Identity(2, 3), FIFFV_COORD_HEAD));
    settings.setConnectivityMethods({"COH"});
    MatrixXd trials(2, 256 * 6);
    for (Index t = 0; t < trials.cols(); ++t) {
        trials(0, t) = std::sin(0.245 * static_cast<double>(t)) + 0.1 * std::sin(1.3 * static_cast<double>(t));
        trials(1, t) = std::sin(0.245 * static_cast<double>(t) + 0.4) + 0.1 * std::cos(0.7 * static_cast<double>(t));
    }
    ConnectivityStream reference(settings, 4);
    std::vector<ConnectivityNetwork> expected;
    for (Index k = 0; k < 6; ++k) {
        expected = reference.update(trials.middleCols(256 * k, 256));
    }
    auto node = std::make_shared<ConnectivityStream>(settings, 4);
    MNE_VERIFY(node->spec().allocation_free); // the networks are estimated on the node's worker thread

    NodeGraph graph;
    graph.add("s", std::make_shared<RecordingSource>(trials, nullptr, 256.0)).add("coh", node).connect("s", "coh");
    MNE_VERIFY(BlockExecutor(*CompiledGraph::compile(graph, {.block_size = 256})).run()); // one block is one trial
    MNE_VERIFY(node->wait_for_trials(std::chrono::seconds(30)));
    const std::vector<ConnectivityNetwork> networks = node->networks();
    MNE_VERIFY(!networks.empty() && !expected.empty());
    MNE_VERIFY(networks.front().connectivity_matrix() == expected.front().connectivity_matrix());
    node->reset();
    MNE_VERIFY(node->wait_for_trials(std::chrono::seconds(30)));
    MNE_VERIFY(node->networks().empty());
    const std::array<SignalInfo, 2> two{};
    MNE_COMPARE(node->prepare(two, 10).error().code, EngineErrorCode::ShapeMismatch);
    MNE_COMPARE(node->process({}, {}).error(), EngineErrorCode::ShapeMismatch);
}

//=============================================================================================================

void TestEngineApi::headPositionNode()
{
    Raw raw = read_raw_fif((m_data + "/MEG/sample/test_hpiFit_raw.fif")).value();
    MatrixXd data;
    MatrixXd times;
    MNE_VERIFY(raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + 1999));
    auto info = std::make_shared<Info>(raw.info);
    // Fitting on the engine's thread, as update() does, so the graph's result equals update()'s exactly
    const HeadPositionStream::Settings settings{.coil_frequencies = {166, 154, 161, 158}, .window = 400, .hop = 200, .asynchronous = false};
    HeadPositionStream reference(info, settings);
    for (Index start = 0; start < data.cols(); start += 100) {
        static_cast<void>(reference.update(data.middleCols(start, 100)));
    }
    // The replay passes through the acquisition metadata bridge, without reopening the file. MNE-Python 1.13.2
    // reports hpi_meas = 154/158/161/166 Hz and hpi_results order = 2/4/3/1 (one-based digitization indices).
    const auto replay = to_info(from_info(*info));
    MNE_VERIFY(replay && replay->hpi_coil_freqs == info->hpi_coil_freqs && !replay->hpi_coil_freqs.empty());
    HeadPositionStream::Settings automatic = settings;
    automatic.coil_frequencies.clear();
    HeadPositionStream measured(std::make_shared<Info>(*replay), automatic);
    for (Index start = 0; start < data.cols(); start += 100) {
        static_cast<void>(measured.update(data.middleCols(start, 100)));
    }
    MNE_VERIFY(measured.coil_frequencies() == settings.coil_frequencies);
    MNE_VERIFY(measured.head_transform().trans.isApprox(reference.head_transform().trans, 1e-6F));
    auto node = std::make_shared<HeadPositionStream>(info, settings);
    NodeGraph graph;
    graph.add("s", std::make_shared<RecordingSource>(data, info)).add("hpi", node).connect("s", "hpi");
    MNE_VERIFY(BlockExecutor(*CompiledGraph::compile(graph, {.block_size = 100})).run());
    MNE_VERIFY(node->head_transform().trans == reference.head_transform().trans);
    MNE_COMPARE(node->spec().type, std::string("head_position_stream"));
    MNE_VERIFY(!node->spec().allocation_free);

    // After reset() the head is where the measurement info puts it, until the next fit
    node->reset();
    MNE_VERIFY(node->head_transform().trans == info->dev_head_t.trans);
    const std::array<SignalInfo, 1> wrong{{{3, 1000.0, nullptr}}};
    MNE_COMPARE(node->prepare(wrong, 10).error().code, EngineErrorCode::ShapeMismatch);
    MNE_COMPARE(node->process({}, {}).error(), EngineErrorCode::ShapeMismatch);
}

//=============================================================================================================

void TestEngineApi::headPositionNodeFitsAsynchronously()
{
    Raw raw = read_raw_fif((m_data + "/MEG/sample/test_hpiFit_raw.fif")).value();
    MatrixXd data;
    MatrixXd times;
    MNE_VERIFY(raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + 1999));
    auto info = std::make_shared<Info>(raw.info);
    const HeadPositionStream::Settings settings{.coil_frequencies = {166, 154, 161, 158}, .window = 400, .hop = 200};
    constexpr Index kBlock = 100;
    HeadPositionStream reference(info, settings);
    std::vector<HPIFit> expected;
    for (Index start = 0; start < data.cols(); start += kBlock) {
        if (std::optional<HPIFit> fit = reference.update(data.middleCols(start, kBlock))) {
            expected.push_back(*fit);
        }
    }

    // Waiting for the fit thread after every block: the same fits as update(), and process() allocates nothing
    auto node = std::make_shared<HeadPositionStream>(info, settings);
    MNE_VERIFY(node->spec().allocation_free);
    const std::array<SignalInfo, 1> in{{{data.rows(), info->sfreq, info}}};
    MatrixXd block(data.rows(), kBlock);
    const BlockView view(block.data(), data.rows(), kBlock, 0, info->sfreq);
    MNE_COMPARE(node->process(std::span(&view, 1), {}).error(), EngineErrorCode::NotPrepared);
    MNE_VERIFY(node->prepare(in, kBlock));
    std::uint64_t allocations = 0;
    for (Index start = 0; start < data.cols(); start += kBlock) {
        block = data.middleCols(start, kBlock);
        mne_test::AllocationScope scope;
        const bool processed = node->process(std::span(&view, 1), {}).has_value();
        allocations += scope.stop();
        MNE_VERIFY(processed);
        MNE_VERIFY(node->wait_for_fits(10s));
    }
    const std::vector<HeadPositionFit> fits = node->take_fits();
    MNE_COMPARE(fits.size(), expected.size());
    for (std::size_t i = 0; i < fits.size(); ++i) {
        MNE_VERIFY(fits[i].fit.devHeadTrans.trans == expected[i].devHeadTrans.trans);
        const auto& fit = fits[i].fit;
        const auto headCoils = info->dig.pick_types({FIFFV_POINT_HPI});
        MNE_COMPARE(fit.fittedCoils.size(), headCoils.size());
        for (std::size_t coil = 0; coil < headCoils.size(); ++coil) {
            const auto& device = fit.fittedCoils[coil];
            const auto& head = headCoils[coil];
            MNE_COMPARE(device.kind, FIFFV_POINT_HPI);
            MNE_COMPARE(device.coord_frame, FIFFV_COORD_DEVICE);
            MNE_COMPARE(head.coord_frame, FIFFV_COORD_HEAD);
            MNE_COMPARE(device.ident, head.ident);
            const Eigen::Vector4f placed = fit.devHeadTrans.trans * Eigen::Vector4f(device.r[0], device.r[1], device.r[2], 1.0F);
            const double distance = (placed.head<3>() - Eigen::Vector3f(head.r[0], head.r[1], head.r[2])).norm();
            MNE_VERIFY(std::abs(distance - fit.errorDistances.at(coil)) < 1e-6);
        }
        MNE_COMPARE(fits[i].accepted, reference.accepted(expected[i]));
        MNE_COMPARE(fits[i].end_sample, static_cast<std::uint64_t>(400 + 200 * i));
    }
    MNE_VERIFY(node->head_transform().trans == reference.head_transform().trans);
    MNE_COMPARE(node->completed_fits(), static_cast<std::uint64_t>(expected.size()));
    MNE_COMPARE(node->skipped_fits(), std::uint64_t{0});
    if constexpr (mne_test::kMallocCounted) {
        MNE_COMPARE(allocations, std::uint64_t{0});
    }
    MNE_VERIFY(node->take_fits().empty());

    // With no wait, account for every scheduled window, not just the first missed hop in a busy period.
    node->reset();
    const auto start = std::chrono::steady_clock::now();
    for (Index first = 0; first < data.cols(); first += kBlock) {
        block = data.middleCols(first, kBlock);
        MNE_VERIFY(node->process(std::span(&view, 1), {}));
    }
    const double processMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    MNE_VERIFY(node->wait_for_fits(10s));
    const std::size_t made = node->take_fits().size();
    mne::Log::info("asynchronous head position: {} fits of {} due, {} waits for the fit thread, {:.2f} ms for 20 blocks", made, expected.size(), static_cast<unsigned long long>(node->skipped_fits()), processMs);
    MNE_VERIFY(made >= 1 && made <= expected.size());
    MNE_COMPARE(made + node->skipped_fits(), expected.size());
    const auto summary = node->result_summary("head_position");
    MNE_VERIFY(summary.has_value());
    MNE_COMPARE((*summary)["skipped_fits"].to_integer(-1), static_cast<std::int64_t>(expected.size() - made));
    MNE_COMPARE((*summary)["movement_threshold_mm"].to_double(), 1000.0 * settings.movement_threshold);
    MNE_COMPARE((*summary)["rotation_threshold_deg"].to_double(), settings.rotation_threshold);

    // The Scan preset uses 100-sample blocks and a 150-sample hop. A hop can end inside a block.
    auto exact = settings;
    exact.window = 300;
    exact.hop = 150;
    exact.asynchronous = false;
    HeadPositionStream synchronous(info, exact);
    MNE_VERIFY(synchronous.prepare(in, kBlock));
    for (Index first = 0; first < 800; first += kBlock) {
        block = data.middleCols(first, kBlock);
        MNE_VERIFY(synchronous.process(std::span(&view, 1), {}));
    }
    const auto scheduled = synchronous.take_fits();
    MNE_COMPARE(scheduled.size(), std::size_t(4));
    for (std::size_t i = 0; i < scheduled.size(); ++i) {
        MNE_COMPARE(scheduled[i].end_sample, std::uint64_t{300} + 150 * i);
    }
}

//=============================================================================================================

void TestEngineApi::sourceEstimateNode()
{
    Raw raw = read_raw_fif(m_raw).value();
    MatrixXd data;
    MatrixXd times;
    MNE_VERIFY(raw.read_raw_segment(data, times, raw.first_samp, raw.first_samp + 1199));
    const Forward fwd = Forward((m_data + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif")).pick_types(true, false);
    auto info = std::make_shared<Info>(raw.info);
    CovarianceStream noise(*info);
    noise.update(data);
    // Negating the entire gain leaves G R Gᵀ and dSPM noise norms unchanged. Every signed
    // cortical normal estimate must reverse, even with identical channel names and dimensions.
    {
        SourceEstimateStream inverse(*info, fwd);
        MNE_VERIFY(inverse.update(*noise.covariance()));
        const auto original = inverse.apply(data.leftCols(2));
        MNE_VERIFY(original.rows() == fwd.nsource && original.norm() > 0.0);
        auto reversed = std::make_shared<Forward>(fwd);
        reversed->sol.data *= -1.0;
        inverse.set_forward(reversed);
        MNE_VERIFY(inverse.update(*noise.covariance()));
        const auto replacement = inverse.apply(data.leftCols(2));
        MNE_VERIFY(replacement.isApprox(-original, 1e-10));
    }

    auto node = std::make_shared<SourceEstimateStream>(*info, fwd);
    const std::array<SignalInfo, 1> in{{{std::ssize(info->chs), info->sfreq, info}}};
    // Doubling noise amplitudes quadruples C. For fixed data, dSPM divides by twice the noise norm,
    // including on the first block after binding a publisher to an already fitted operator.
    {
        SourceEstimateStream fitted(*info, fwd);
        MNE_VERIFY(fitted.update(*noise.covariance()));
        const MatrixXd probe = data.leftCols(2);
        const MatrixXd original = fitted.apply(probe);
        MNE_VERIFY(original.norm() > 0.0);
        const auto publisher = std::make_shared<CovarianceStream>(*info);
        MNE_VERIFY(publisher->prepare(in, data.cols()));
        const MatrixXd doubled = 2.0 * data;
        const std::array<BlockView, 1> calibration{BlockView(doubled.data(), doubled.rows(), doubled.cols(), 0, info->sfreq)};
        MNE_VERIFY(publisher->process(calibration, {}));
        Covariance published;
        MNE_VERIFY(publisher->latest(published) > 0 && published.data.isApprox(4.0 * noise.covariance()->data, 1e-12));
        MNE_VERIFY(fitted.observe("covariance", publisher));
        MNE_VERIFY(fitted.prepare(in, probe.cols()));
        MatrixXd estimate(fwd.nsource, probe.cols());
        const std::array<BlockView, 1> input{BlockView(probe.data(), probe.rows(), probe.cols(), 0, info->sfreq)};
        const std::array<BlockWriteView, 1> output{BlockWriteView(estimate.data(), estimate.rows(), estimate.cols(), 0, info->sfreq)};
        MNE_VERIFY(fitted.process(input, output));
        MNE_VERIFY(estimate.isApprox(0.5 * original, 1e-9));
    }
    // Moving an unused channel to the front preserves the selected MEG names but changes every data row.
    auto shifted = std::make_shared<Info>(*info);
    std::rotate(shifted->chs.begin(), shifted->chs.end() - 1, shifted->chs.end());
    std::rotate(shifted->ch_names.begin(), shifted->ch_names.end() - 1, shifted->ch_names.end());
    const std::array<SignalInfo, 1> reordered{{{std::ssize(shifted->chs), shifted->sfreq, shifted}}};
    const auto mismatch = node->prepare(reordered, 600);
    MNE_VERIFY(!mismatch && mismatch.error().code == EngineErrorCode::ShapeMismatch);
    {
        SourceEstimateStream fromInput(SourceEstimateStream::Settings{});
        fromInput.set_forward(std::make_shared<Forward>(fwd));
        fromInput.set_covariance(*noise.covariance());
        MNE_VERIFY(fromInput.prepare(in, 600));
        const auto original = fromInput.apply(data.leftCols(2));
        MNE_VERIFY(original.rows() == fwd.nsource && original.norm() > 0.0);
        MatrixXd moved(data.rows(), 2);
        moved.topRows(1) = data.bottomLeftCorner(1, 2);
        moved.bottomRows(data.rows() - 1) = data.topLeftCorner(data.rows() - 1, 2);
        MNE_VERIFY(fromInput.prepare(reordered, 600));
        MNE_VERIFY(fromInput.apply(moved).isApprox(original, 1e-10));
    }
    // Without a covariance the node prepares and gives zeros until its side thread has an operator (since 3.0.0)
    MNE_VERIFY(node->prepare(in, 600));
    MNE_VERIFY(!node->ready());
    MNE_VERIFY(node->update(*noise.covariance()));
    auto last = std::make_shared<LastBlock>();
    NodeGraph graph;
    graph.add("s", std::make_shared<RecordingSource>(data, info)).add("inverse", node).add("last", last);
    graph.connect("s", "inverse").connect("inverse", "last");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 600});
    MNE_VERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    MNE_COMPARE((*compiled)->signal("inverse").channels, static_cast<Index>(fwd.nsource));
    MNE_VERIFY(BlockExecutor(*compiled).run());
    MNE_COMPARE(last->samples, Index{600});
    MNE_VERIFY(last->last == node->apply(data.rightCols(600)));
    node->reset();
    MNE_COMPARE(node->process({}, {}).error(), EngineErrorCode::ShapeMismatch);
    const std::array<SignalInfo, 1> wrong{{{3, 1.0, nullptr}}};
    MNE_COMPARE(node->prepare(wrong, 10).error().code, EngineErrorCode::ShapeMismatch);
}

//=============================================================================================================

void TestEngineApi::streamSourceErrors()
{
    auto source = StreamSource::open("fiff://" + m_raw + "?realtime=0", {.gating = true});
    MNE_VERIFY(source);
    MNE_COMPARE((*source)->spec().type, std::string("stream_source"));
    MNE_COMPARE((*source)->acquire(std::chrono::milliseconds(1)).error(), EngineErrorCode::NotPrepared);
    MNE_COMPARE((*source)->process({}, {}).error(), EngineErrorCode::NotPrepared);
    const std::array<SignalInfo, 1> input{};
    MNE_COMPARE((*source)->prepare(input, 10).error().code, EngineErrorCode::ShapeMismatch);
    auto signal = (*source)->prepare({}, 10);
    MNE_VERIFY(signal);
    MNE_VERIFY(signal->front().info);
    MNE_COMPARE(signal->front().channels, std::ssize(signal->front().info->chs));
    MNE_VERIFY((*source)->acquire(std::chrono::seconds(2)));
    MNE_COMPARE((*source)->acquired_samples(), Index{10});
    (*source)->reset(); // a stream keeps its position
    MatrixXd block(signal->front().channels, 10);
    const std::array<BlockWriteView, 1> out{BlockWriteView(block.data(), block.rows(), 10, 0, signal->front().sfreq)};
    MNE_VERIFY((*source)->process({}, out));
    MNE_COMPARE((*source)->lost_samples(), std::uint64_t{0});
    MNE_COMPARE((*source)->process({}, out).error(), EngineErrorCode::NotPrepared); // released
}

//=============================================================================================================

void TestEngineApi::errorCodesHaveDistinctNames()
{
    std::set<std::string_view> names;
    for (int code = 0; code <= static_cast<int>(EngineErrorCode::Failed); ++code) {
        const std::string_view name = to_string(static_cast<EngineErrorCode>(code));
        MNE_VERIFY(name != "Unknown");
        names.insert(name);
    }
    MNE_COMPARE(std::ssize(names), static_cast<std::ptrdiff_t>(EngineErrorCode::Failed) + 1);
    MNE_COMPARE(to_string(static_cast<EngineErrorCode>(200)), std::string_view("Unknown"));

    const EngineExpected<int> failed = engine_error(EngineErrorCode::Timeout, "no block");
    MNE_VERIFY(!failed);
    MNE_COMPARE(failed.error().code, EngineErrorCode::Timeout);
    MNE_COMPARE(failed.error().message, std::string("no block"));
}

//=============================================================================================================

MNE_TEST_MAIN(TestEngineApi, MNE_TEST(holdsAndDescribesData), MNE_TEST(dispatchesCommandsAndReplaysTheHistory), MNE_TEST(registryCreatesTheBuiltInNodes), MNE_TEST(mnaGraphEqualsCodeGraph), MNE_TEST(mnaGraphRecompilesOnlyChangedNodes), MNE_TEST(instantiateRejectsBrokenGraphs), MNE_TEST(connectivityNode), MNE_TEST(headPositionNode), MNE_TEST(headPositionNodeFitsAsynchronously), MNE_TEST(sourceEstimateNode), MNE_TEST(streamSourceErrors), MNE_TEST(errorCodesHaveDistinctNames))
