//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_live.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of the live engine: parameters staged, committed at a block boundary and retired, the mailbox, the
 *           restart swap, DisplayOutput, the published results of EvokedStream and CovarianceStream, stream geometry.
 *
 * The graphs read a synthetic source (sines and a stimulus channel with an onset every 100 samples), so the tests
 * need no data and stay small. The commits run inside CompiledGraph::process(), which RealtimeSanitizer checks in
 * the Realtime CI job.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/sample_stream.h>
#include <mne/acq/stream_error.h>
#include <mne/acq/stream_info.h>
#include <mne/core/constants.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked_set.h>
#include <mne/core/info.h>
#include <mne/dsp/filter/iir_filter.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/engine_api.h>
#include <mne/engine/execution_event.h>
#include <mne/engine/node.h>
#include <mne/engine/node_parameter.h>
#include <mne/engine/node_registry.h>
#include <mne/engine/nodes/covariance_stream.h>
#include <mne/engine/nodes/display_output.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/filter_stream.h>
#include <mne/engine/nodes/noise_psd_stream.h>
#include <mne/engine/nodes/stream_source.h>
#include <mne/engine/operation_registry.h>
#include <mne/mna/engine_setup.h>
#include <mne/mna/parameter_tree.h>
#include <mne/mna/pipeline_node.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest/QtTest>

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
#include <optional>
#include <string>
#include <thread>
#include <vector>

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

constexpr double kSfreq = 1000.0;
constexpr Index kMeg = 3;

/** A measurement info of kMeg magnetometers and a stimulus channel. */
std::shared_ptr<const Info> synthetic_info()
{
    auto info = std::make_shared<Info>();
    info->sfreq = static_cast<float>(kSfreq);
    for (Index i = 0; i <= kMeg; ++i) {
        ChannelInfo ch;
        const bool stim = i == kMeg;
        ch.ch_name = stim ? "STI 014" : "MEG " + std::to_string(i + 1);
        ch.kind = stim ? FIFFV_STIM_CH : FIFFV_MEG_CH;
        ch.unit = stim ? FIFF_UNIT_NONE : FIFF_UNIT_T;
        ch.cal = 1.0f;
        ch.range = 1.0f;
        if (!stim) {
            ch.chpos.coil_type = FIFFV_COIL_VV_MAG_T3;
        }
        info->chs.push_back(ch);
        info->ch_names.push_back(ch.ch_name);
    }
    info->nchan = static_cast<int>(info->chs.size());
    return info;
}

/** Channel @p c at sample @p s: a sine per MEG channel plus a response after each onset; the stimulus channel is 1 for samples 20 to 24 of every 100. */
double synthetic_value(Index c, std::uint64_t s)
{
    const auto phase = static_cast<double>(s % 100U);
    if (c == kMeg) {
        return phase >= 20.0 && phase < 25.0 ? 1.0 : 0.0;
    }
    const double response = phase >= 20.0 && phase < 60.0 ? 1e-12 * static_cast<double>(c + 1) : 0.0;
    return 1e-12 * std::sin(0.05 * static_cast<double>(c + 1) * static_cast<double>(s)) + response;
}

/** A source of @p blocks blocks of synthetic data, optionally paced. */
class SyntheticSource : public SourceNode
{
public:
    explicit SyntheticSource(std::uint64_t blocks, std::chrono::microseconds pause = 0us)
    : m_blocks(blocks)
    , m_pause(pause)
    {
    }
    NodeSpec spec() const override
    {
        return {.type = "test_synthetic", .inputs = {}, .outputs = {"out"}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> /*inputs*/, Index max_samples) override
    {
        m_max = max_samples;
        return std::vector<SignalInfo>{{.channels = kMeg + 1, .sfreq = kSfreq, .info = synthetic_info(), .geometry = {}}};
    }
    BlockResult acquire(std::chrono::nanoseconds /*timeout*/) noexcept override
    {
        if (m_next >= m_blocks * static_cast<std::uint64_t>(m_max)) {
            return std::unexpected(EngineErrorCode::EndOfStream);
        }
        if (m_pause.count() > 0) {
            std::this_thread::sleep_for(m_pause);
        }
        m_first = m_next;
        m_next += static_cast<std::uint64_t>(m_max);
        return {};
    }
    BlockResult process(std::span<const BlockView> /*inputs*/, std::span<const BlockWriteView> outputs) noexcept override
    {
        auto out = outputs.front().data();
        for (Index s = 0; s < out.cols(); ++s) {
            for (Index c = 0; c < out.rows(); ++c) {
                out(c, s) = synthetic_value(c, m_first + static_cast<std::uint64_t>(s));
            }
        }
        return {};
    }
    void reset() noexcept override
    {
    }
    Index acquired_samples() const noexcept override
    {
        return m_max;
    }
    std::uint64_t acquired_first_sample() const noexcept override
    {
        return m_first;
    }

private:
    std::uint64_t m_blocks;
    std::chrono::microseconds m_pause;
    Index m_max = 0;
    std::uint64_t m_first = 0;
    std::uint64_t m_next = 0;
};

/** Records the first sample of every block and every sample of its input by its index. */
class Probe : public Node
{
public:
    NodeSpec spec() const override
    {
        return {.type = "test_probe", .inputs = {"in"}, .outputs = {}};
    }
    EngineExpected<std::vector<SignalInfo>> prepare(std::span<const SignalInfo> inputs, Index /*max_samples*/) override
    {
        firsts.assign(4096, 0);
        count = 0;
        history = MatrixXd::Zero(inputs.front().channels, 8192);
        return std::vector<SignalInfo>{};
    }
    BlockResult process(std::span<const BlockView> inputs, std::span<const BlockWriteView> /*outputs*/) noexcept override
    {
        const BlockView& in = inputs.front();
        if (count < firsts.size()) {
            firsts[count++] = in.first_sample();
        }
        const auto column = static_cast<Index>(in.first_sample());
        if (column + in.samples() <= history.cols()) {
            history.middleCols(column, in.samples()) = in.data();
        }
        return {};
    }
    void reset() noexcept override
    {
    }
    std::vector<std::uint64_t> firsts;
    std::size_t count = 0;
    MatrixXd history;
};

/** The synthetic data filtered with @p before up to sample @p at and with @p after from there, the state carried. */
MatrixXd reference_filter(const FilterStream::Settings& before, const FilterStream::Settings& after, std::uint64_t at, std::uint64_t samples)
{
    MatrixXd data(kMeg + 1, static_cast<Index>(samples));
    for (Index s = 0; s < data.cols(); ++s) {
        for (Index c = 0; c < data.rows(); ++c) {
            data(c, s) = synthetic_value(c, static_cast<std::uint64_t>(s));
        }
    }
    const auto design = [](const FilterStream::Settings& settings) {
        return settings.type == IIRFilter::LowPass ? IIRFilter::designButterworth(settings.order, settings.type, settings.h_freq, 0.0, kSfreq)
                                                   : IIRFilter::designButterworth(settings.order, settings.type, settings.l_freq, settings.h_freq, kSfreq);
    };
    const std::vector<IIRBiquad> first = design(before);
    const std::vector<IIRBiquad> second = design(after);
    const auto head = static_cast<Index>(at);
    for (Index c = 0; c < kMeg; ++c) {
        std::vector<double> state(2 * std::max(first.size(), second.size()), 0.0);
        for (std::size_t k = 0; k < first.size(); ++k) {
            IIRFilter::runSection(first[k], &data(c, 0), head, data.outerStride(), state[2 * k], state[2 * k + 1]);
        }
        if (second.size() != first.size()) {
            std::ranges::fill(state, 0.0);
        }
        for (std::size_t k = 0; k < second.size(); ++k) {
            IIRFilter::runSection(second[k], &data(c, head), data.cols() - head, data.outerStride(), state[2 * k], state[2 * k + 1]);
        }
    }
    return data;
}

/** Runs @p blocks blocks of a compiled graph on the calling thread; false if one fails. */
bool run_blocks(CompiledGraph& graph, int blocks)
{
    for (int b = 0; b < blocks; ++b) {
        if (!graph.acquire(1s) || !graph.process()) {
            return false;
        }
    }
    return true;
}

/** A stream node of an MNA graph that reads port "out" of @p from. */
PipelineNode stream_node(const std::string& id, const std::string& type, JSONObject attributes, const std::string& from)
{
    PipelineNode node;
    node.id = id;
    node.op_type = type;
    node.attributes = std::move(attributes);
    node.exec_mode = ExecutionMode::Stream;
    PipelinePort input;
    input.name = "in";
    input.data_kind = PortDataKind::RealTimeStream;
    input.source_node_id = from;
    input.source_port_name = "out";
    node.inputs.push_back(std::move(input));
    PipelinePort out;
    out.name = "out";
    out.direction = PortDirection::Output;
    out.data_kind = PortDataKind::RealTimeStream;
    node.outputs.push_back(std::move(out));
    return node;
}

/** The evoked settings of the tests: 10 samples before and 30 after an onset on the stimulus channel. */
EvokedStream::Settings evoked_settings(int averages, std::vector<int> codes)
{
    EvokedStream::Settings settings;
    settings.pre_stim = 10;
    settings.post_stim = 30;
    settings.trigger_channel = static_cast<int>(kMeg);
    settings.averages = averages;
    settings.event_codes = std::move(codes);
    return settings;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineLive
 */
class TestEngineLive : public QObject
{
    Q_OBJECT

private slots:
    void parameterValues();
    void filterChangeAtSample();
    void mailboxOverflow();
    void concurrentChanges();
    void restartLosesNoSample();
    void evokedLiveParameters();
    void parametersPersist();
    void displayOutput();
    void displayOutputConcurrentReader();
    void publishedResults();
    void geometry();
};

//=============================================================================================================

void TestEngineLive::parameterValues()
{
    const std::vector<NodeParameterInfo> infos = FilterStream::parameter_infos();
    const auto order = std::ranges::find(infos, "order", &NodeParameterInfo::id);
    QVERIFY(order != infos.end());
    // An integer-valued double becomes an integer; a fraction or a value out of range is refused
    QCOMPARE(std::get<std::int64_t>(*check_parameter_value(*order, 6.0)), std::int64_t{6});
    QVERIFY(!check_parameter_value(*order, 2.5));
    QCOMPARE(check_parameter_value(*order, std::int64_t{40}).error().code, EngineErrorCode::InvalidParameter);
    const auto type = std::ranges::find(infos, "type", &NodeParameterInfo::id);
    QVERIFY(check_parameter_value(*type, std::string("highpass")));
    QVERIFY(!check_parameter_value(*type, std::string("comb")));
    QVERIFY(!check_parameter_value(*type, 1.0));
    // JSON round trip, also of lists
    const std::vector<NodeParameterInfo> evoked = EvokedStream::parameter_infos();
    const auto codes = std::ranges::find(evoked, "event_codes", &NodeParameterInfo::id);
    QVERIFY(codes != evoked.end());
    const NodeParameterValue list = std::vector<double>{1.0, 2.0};
    QCOMPARE(std::get<std::vector<double>>(*parameter_from_json(*codes, parameter_to_json(list))), (std::vector<double>{1.0, 2.0}));
    QVERIFY(!parameter_from_json(*codes, JSONValue("1,2")));
    QCOMPARE(to_string(ParameterApply::Restart), std::string_view("restart_required"));
    QCOMPARE(to_string(NodeParameterType::List), std::string_view("list"));
    // The registry knows the parameters before a node exists
    QCOMPARE(NodeRegistry::instance().parameters("filter_stream").size(), infos.size());
    QVERIFY(!NodeRegistry::instance().parameters("evoked_stream").empty());
    QVERIFY(!NodeRegistry::instance().parameters("display_output").empty());
    QVERIFY(NodeRegistry::instance().parameters("stream_source").empty());
    // The other types, ranges and conversions
    const NodeParameterInfo flag{.id = "flag", .type = NodeParameterType::Bool};
    QVERIFY(check_parameter_value(flag, true));
    QVERIFY(!check_parameter_value(flag, 1.0));
    QVERIFY(std::get<bool>(*parameter_from_json(flag, JSONValue(true))));
    const NodeParameterInfo text{.id = "text", .type = NodeParameterType::Text};
    QCOMPARE(std::get<std::string>(*parameter_from_json(text, JSONValue("abc"))), std::string("abc"));
    QVERIFY(!check_parameter_value(text, true));
    const NodeParameterInfo level{.id = "level", .type = NodeParameterType::Double, .minimum = 0.0, .maximum = 1.0};
    QCOMPARE(std::get<double>(*check_parameter_value(level, std::int64_t{1})), 1.0);
    QVERIFY(!check_parameter_value(level, 2.0));
    QVERIFY(!check_parameter_value(level, std::string("x")));
    const NodeParameterInfo bounded{.id = "bounded", .type = NodeParameterType::List, .minimum = 0.0, .maximum = 1.0};
    QVERIFY(!check_parameter_value(bounded, std::vector<double>{0.5, 2.0}));
    QVERIFY(!parameter_from_json(bounded, JSONValue(JSONArray{0.5, "x"})));
    QVERIFY(parameter_to_json(NodeParameterValue{}).is_null());
    QVERIFY(!check_parameter_value(level, NodeParameterValue{}));
    for (const NodeParameterType kind : {NodeParameterType::Bool, NodeParameterType::Int, NodeParameterType::Double, NodeParameterType::Choice, NodeParameterType::Text}) {
        QVERIFY(!to_string(kind).empty());
    }
    QCOMPARE(to_string(ParameterApply::Immediate), std::string_view("immediate"));
    QCOMPARE(to_string(ParameterApply::BlockBoundary), std::string_view("block_boundary"));

    // A filter that is not prepared takes a value at once
    FilterStream unprepared(FilterStream::Settings{});
    for (const char* name : {"lowpass", "highpass", "bandstop", "bandpass"}) {
        QVERIFY(unprepared.stage_parameter("type", std::string(name)).value() == nullptr);
        QCOMPARE(std::get<std::string>(*unprepared.parameter("type")), std::string(name));
    }
    QVERIFY(!unprepared.stage_parameter("nope", 1.0));
    QVERIFY(!unprepared.parameter("nope"));

    // The noise spectrum changes by restart
    NoisePSDStream psd(128, 1000.0, 4);
    QCOMPARE(psd.parameters().size(), std::size_t{2});
    QCOMPARE(std::get<std::int64_t>(*psd.parameter("fft_length")), std::int64_t{128});
    QVERIFY(!psd.parameter("nope"));
    auto fewer = psd.replacement("blocks", std::int64_t{8});
    QVERIFY(fewer);
    QCOMPARE(std::get<std::int64_t>(*(*fewer)->parameter("blocks")), std::int64_t{8});
    QVERIFY(psd.replacement("fft_length", std::int64_t{256}));
    QVERIFY(!psd.replacement("nope", std::int64_t{1}));
    QVERIFY(!psd.stage_parameter("blocks", std::int64_t{2}));

    // A node without parameters refuses every one
    Probe probe;
    QVERIFY(probe.parameters().empty());
    QVERIFY(!probe.parameter("x"));
    QVERIFY(!probe.stage_parameter("x", 1.0));
    QCOMPARE(probe.replacement("x", 1.0).error().code, EngineErrorCode::Failed);
    QVERIFY(probe.published_results().empty());
    QCOMPARE(probe.result_summary("x").error().code, EngineErrorCode::UnknownData);
}

//=============================================================================================================

void TestEngineLive::filterChangeAtSample()
{
    const FilterStream::Settings before{.type = IIRFilter::LowPass, .order = 4, .l_freq = 1.0, .h_freq = 100.0, .picks = {}};
    auto filter = std::make_shared<FilterStream>(before);
    auto probe = std::make_shared<Probe>();
    NodeGraph graph;
    graph.add("source", std::make_shared<SyntheticSource>(21)).add("filter", filter).add("probe", probe);
    graph.connect("source", "filter").connect("filter", "probe");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 50});
    QVERIFY(compiled);
    CompiledGraph& g = **compiled;

    // Set before the run, to apply from sample 520: the first block that starts at or after it starts at 550
    auto ticket = g.set_parameter("filter", "h_freq", 40.0, 520);
    QVERIFY(ticket);
    QCOMPARE(std::get<double>(*g.parameter("filter", "h_freq")), 40.0);
    QCOMPARE(g.pending_parameters(), std::size_t{1});
    QVERIFY(run_blocks(g, 20));
    const std::vector<ParameterCommit> commits = g.retire_parameters();
    QCOMPARE(commits.size(), std::size_t{1});
    QCOMPARE(commits.front().ticket, *ticket);
    QCOMPARE(commits.front().node, std::string("filter"));
    QCOMPARE(commits.front().parameter, std::string("h_freq"));
    QCOMPARE(commits.front().sample, std::uint64_t{550});
    QCOMPARE(commits.front().block, std::uint64_t{11});
    QVERIFY(!commits.front().restarted);
    QCOMPARE(g.pending_parameters(), std::size_t{0});

    const std::vector<ExecutionEvent> events = g.take_events();
    const auto committed = std::ranges::find(events, ExecutionEventKind::ParameterCommitted, &ExecutionEvent::kind);
    QVERIFY(committed != events.end());
    QCOMPARE(committed->value, std::int64_t{550});
    QCOMPARE(to_string(ExecutionEventKind::ParameterCommitted), std::string_view("ParameterCommitted"));

    // Bit-identical to filtering with the old sections up to sample 550 and the new ones from there, state carried
    FilterStream::Settings after = before;
    after.h_freq = 40.0;
    QVERIFY(probe->history.leftCols(1000) == reference_filter(before, after, 550, 1000));

    // Errors: unknown node or parameter, a value out of range, a cut-off above Nyquist
    QCOMPARE(g.set_parameter("nope", "h_freq", 1.0).error().code, EngineErrorCode::UnknownData);
    QCOMPARE(g.set_parameter("filter", "nope", 1.0).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(g.set_parameter("filter", "order", std::int64_t{0}).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(g.set_parameter("filter", "h_freq", 600.0).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(std::get<double>(*g.parameter("filter", "h_freq")), 40.0);
    QCOMPARE(g.parameter("nope", "h_freq").error().code, EngineErrorCode::UnknownData);
    QCOMPARE(g.parameter("filter", "nope").error().code, EngineErrorCode::InvalidParameter);
    QVERIFY(g.parameters("nope").empty());
    // Another type with another number of sections starts the sections from zero
    QVERIFY(g.set_parameter("filter", "type", std::string("bandstop")));
    QVERIFY(g.set_parameter("filter", "order", std::int64_t{2}));
    QVERIFY(run_blocks(g, 1));
    QCOMPARE(filter->sections().size(), IIRFilter::designButterworth(2, IIRFilter::BandStop, 1.0, 40.0, kSfreq).size());
    QCOMPARE(filter->settings().order, 2);
    QVERIFY(probe->history.middleCols(1000, 50).allFinite());
    QCOMPARE(to_string(EngineErrorCode::Busy), std::string_view("Busy"));
}

//=============================================================================================================

void TestEngineLive::mailboxOverflow()
{
    auto filter = std::make_shared<FilterStream>(FilterStream::Settings{.type = IIRFilter::LowPass, .order = 2, .l_freq = 1.0, .h_freq = 100.0, .picks = {}});
    NodeGraph graph;
    graph.add("source", std::make_shared<SyntheticSource>(4)).add("filter", filter);
    graph.connect("source", "filter");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
    QVERIFY(compiled);
    CompiledGraph& g = **compiled;
    // Nothing runs: the mailbox fills up, and the next change is refused without waiting
    for (std::size_t k = 0; k < CompiledGraph::kParameterCapacity; ++k) {
        QVERIFY(g.set_parameter("filter", "h_freq", 50.0 + static_cast<double>(k)));
    }
    QCOMPARE(g.set_parameter("filter", "h_freq", 10.0).error().code, EngineErrorCode::Busy);
    QCOMPARE(g.pending_parameters(), CompiledGraph::kParameterCapacity);
    // One block commits them all in order; set_parameter() retires them itself when the mailbox is full
    QVERIFY(run_blocks(g, 1));
    QVERIFY(g.set_parameter("filter", "h_freq", 10.0));
    QVERIFY(run_blocks(g, 1));
    const std::vector<ParameterCommit> commits = g.retire_parameters();
    QCOMPARE(commits.size(), CompiledGraph::kParameterCapacity + 1);
    QCOMPARE(std::get<double>(commits[CompiledGraph::kParameterCapacity - 1].value), 50.0 + static_cast<double>(CompiledGraph::kParameterCapacity - 1));
    QCOMPARE(commits.front().sample, std::uint64_t{0});
    QCOMPARE(commits.back().sample, std::uint64_t{10});
    QCOMPARE(filter->settings().h_freq, 10.0);
    // Changes never committed are released with their graph
    QVERIFY(g.set_parameter("filter", "h_freq", 20.0));
}

//=============================================================================================================

void TestEngineLive::concurrentChanges()
{
    auto filter = std::make_shared<FilterStream>(FilterStream::Settings{.type = IIRFilter::BandPass, .order = 2, .l_freq = 1.0, .h_freq = 100.0, .picks = {}});
    auto probe = std::make_shared<Probe>();
    NodeGraph graph;
    graph.add("source", std::make_shared<SyntheticSource>(400, 200us)).add("filter", filter).add("probe", probe);
    graph.connect("source", "filter").connect("filter", "probe");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
    QVERIFY(compiled);
    BlockExecutor executor(*compiled);
    std::atomic<bool> done{false};
    bool ran = false;
    std::thread runner([&] {
        ran = executor.run().has_value();
        done.store(true);
    });
    std::vector<ParameterCommit> commits;
    std::size_t set = 0;
    for (int k = 0; !done.load(); ++k) {
        // Another number of sections and other cut-offs while the graph runs
        const auto result = k % 2 == 0 ? executor.set_parameter("filter", "order", std::int64_t{2 + (k / 2) % 3})
                                       : executor.set_parameter("filter", "l_freq", 1.0 + static_cast<double>(k % 7));
        set += result ? 1 : 0;
        std::vector<ParameterCommit> retired = executor.retire_parameters();
        commits.insert(commits.end(), retired.begin(), retired.end());
        std::this_thread::sleep_for(100us);
    }
    runner.join();
    QVERIFY(ran);
    std::vector<ParameterCommit> rest = executor.retire_parameters();
    commits.insert(commits.end(), rest.begin(), rest.end());
    QVERIFY(set > 0);
    QCOMPARE(commits.size() + executor.graph()->pending_parameters(), set);
    for (std::size_t k = 1; k < commits.size(); ++k) {
        QVERIFY(commits[k].sample >= commits[k - 1].sample);
        QVERIFY(commits[k].ticket > commits[k - 1].ticket);
    }
    const RunStats stats = executor.stats();
    QCOMPARE(stats.errors, std::uint64_t{0});
    QCOMPARE(stats.gaps, std::uint64_t{0});
    QCOMPARE(probe->count, std::size_t{400});
}

//=============================================================================================================

void TestEngineLive::restartLosesNoSample()
{
    auto evoked = std::make_shared<EvokedStream>(evoked_settings(5, {1}));
    auto probe = std::make_shared<Probe>();
    NodeGraph graph;
    graph.add("source", std::make_shared<SyntheticSource>(300, 300us)).add("average", evoked).add("probe", probe);
    graph.connect("source", "average").connect("source", "probe");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 20});
    QVERIFY(compiled);
    BlockExecutor executor(*compiled);
    bool ran = false;
    std::thread runner([&executor, &ran] { ran = executor.run().has_value(); });
    while (executor.stats().blocks < 5) {
        std::this_thread::sleep_for(100us);
    }
    // The epoch length needs a new prepare(): a rebuilt graph is swapped in at a block boundary
    auto ticket = executor.set_parameter("average", "post_stim", std::int64_t{50});
    QVERIFY2(ticket, ticket ? "" : ticket.error().message.c_str());
    std::vector<ParameterCommit> commits;
    while (commits.empty() && executor.running()) {
        commits = executor.retire_parameters();
        std::this_thread::sleep_for(100us);
    }
    runner.join();
    QVERIFY(ran);
    if (commits.empty()) {
        commits = executor.retire_parameters();
    }
    QCOMPARE(commits.size(), std::size_t{1});
    QVERIFY(commits.front().restarted);
    QCOMPARE(commits.front().ticket, *ticket);
    QCOMPARE(commits.front().sample % 20, std::uint64_t{0});
    QVERIFY(commits.front().sample >= 100);

    const RunStats stats = executor.stats();
    QCOMPARE(stats.swaps, std::uint64_t{1});
    QCOMPARE(stats.gaps, std::uint64_t{0});
    QCOMPARE(stats.errors, std::uint64_t{0});
    // The probe belongs to both graphs: it saw every block once, in order
    QCOMPARE(probe->count, std::size_t{300});
    for (std::size_t k = 0; k < probe->count; ++k) {
        QCOMPARE(probe->firsts[k], static_cast<std::uint64_t>(k) * 20U);
    }
    const auto replaced = executor.graph()->node_as<EvokedStream>("average");
    QVERIFY(replaced && replaced != evoked);
    QCOMPARE(replaced->settings().post_stim, 50);
    QCOMPARE(std::get<std::int64_t>(*executor.parameter("average", "post_stim")), std::int64_t{50});
    QCOMPARE(executor.graph()->node("probe"), std::shared_ptr<Node>(probe));
    // The rebuilt graph keeps what was changed live, so a saved setup reloads with it
    ParameterTree tree;
    QCOMPARE(executor.graph()->store_parameters(tree), std::size_t{1});
    QCOMPARE(tree.param("average/post_stim").to_int(), 50);
    // A node that cannot be replaced refuses a restart
    QCOMPARE(executor.set_parameter("probe", "x", 1.0).error().code, EngineErrorCode::InvalidParameter);
}

//=============================================================================================================

void TestEngineLive::evokedLiveParameters()
{
    auto evoked = std::make_shared<EvokedStream>(evoked_settings(4, {1}));
    NodeGraph graph;
    graph.add("source", std::make_shared<SyntheticSource>(100)).add("average", evoked);
    graph.connect("source", "average");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 25});
    QVERIFY(compiled);
    CompiledGraph& g = **compiled;
    QVERIFY(run_blocks(g, 30)); // 750 samples: 8 onsets, the newest 4 averaged
    EvokedSet set;
    QVERIFY(evoked->latest(set) > 0);
    QCOMPARE(set.evoked.size(), std::size_t{1});
    QCOMPARE(set.evoked.front().nave, 4);

    // Fewer averages keep the newest epochs at once; more keep them and grow with the next onsets
    QVERIFY(g.set_parameter("average", "averages", std::int64_t{2}));
    QVERIFY(run_blocks(g, 1));
    QVERIFY(evoked->latest(set) > 0);
    QCOMPARE(set.evoked.front().nave, 2);
    QVERIFY(g.set_parameter("average", "averages", std::int64_t{6}));
    QVERIFY(run_blocks(g, 29));
    QVERIFY(evoked->latest(set) > 0);
    QCOMPARE(set.evoked.front().nave, 6);
    QCOMPARE(evoked->settings().averages, 6);

    // A threshold above the pulses stops the averaging; a baseline and a limit are swapped in
    QVERIFY(g.set_parameter("average", "trigger_threshold", 2.0));
    QVERIFY(g.set_parameter("average", "baseline", std::vector<double>{-0.01, 0.0}));
    QVERIFY(g.set_parameter("average", "reject_mag", 1e-9));
    QCOMPARE(g.set_parameter("average", "baseline", std::vector<double>{0.0}).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(g.set_parameter("average", "pre_stim", std::int64_t{5}).error().code, EngineErrorCode::InvalidParameter); // needs a restart
    const std::uint64_t version = evoked->latest(set);
    QVERIFY(run_blocks(g, 4));
    QCOMPARE(evoked->latest(set), version);
    QCOMPARE(g.retire_parameters().size(), std::size_t{5});
    QCOMPARE(std::get<double>(*evoked->parameter("reject_mag")), 1e-9);
    QCOMPARE(std::get<std::vector<double>>(*evoked->parameter("baseline")).size(), std::size_t{2});
    QCOMPARE(std::get<double>(*evoked->parameter("trigger_threshold")), 2.0);
    QCOMPARE(std::get<std::vector<double>>(*evoked->parameter("event_codes")), std::vector<double>{1.0});
    auto replacement = evoked->replacement("event_codes", std::vector<double>{1.0, 2.0});
    QVERIFY(replacement);
    QCOMPARE(std::dynamic_pointer_cast<EvokedStream>(*replacement)->settings().event_codes, (std::vector<int>{1, 2}));
}

//=============================================================================================================

void TestEngineLive::parametersPersist()
{
    // A registry with the synthetic source, so a setup document can name it
    NodeRegistry registry;
    registry.register_node("test_synthetic", "Synthetic data", [](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
        return std::shared_ptr<Node>(std::make_shared<SyntheticSource>(static_cast<std::uint64_t>(attributes["blocks"].to_int(10))));
    });
    registry.register_node(
        "filter_stream", "Filter", [](const JSONObject& attributes) { return NodeRegistry::instance().create("filter_stream", attributes); },
        FilterStream::parameter_infos());
    EngineSetup setup;
    setup.name = "live";
    SetupSource source;
    source.id = "source";
    source.type = "test_synthetic";
    source.attributes = JSONObject{{"blocks", 10}};
    source.reference = true;
    setup.sources.push_back(source);
    setup.graph.add_node(stream_node("filter", "filter_stream", JSONObject{{"type", "lowpass"}, {"h_freq", 100.0}}, "source"));
    setup.execution.block_size = 20;
    const Engine engine(OperationRegistry::instance(), registry);
    auto compiled = engine.load_setup(setup);
    QVERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    QVERIFY(compiled->graph->set_parameter("filter", "h_freq", 30.0));
    QVERIFY(compiled->graph->set_parameter("filter", "order", std::int64_t{6}));
    QCOMPARE(compiled->graph->attributes("filter")["h_freq"].to_double(), 30.0);

    // Saved into the setup's parameter tree, a reloaded setup creates the node with the values in effect
    QCOMPARE(compiled->graph->store_parameters(setup.graph.param_tree), std::size_t{2});
    const EngineSetup reread = EngineSetup::from_json(setup.to_json());
    auto reloaded = engine.load_setup(reread);
    QVERIFY(reloaded);
    const auto filter = reloaded->graph->node_as<FilterStream>("filter");
    QCOMPARE(filter->settings().h_freq, 30.0);
    QCOMPARE(filter->settings().order, 6);
    // Compiled against the running graph, the node changed live is taken over with its state
    auto takeover = engine.load_setup(reread, compiled->graph.get());
    QVERIFY(takeover);
    QCOMPARE(takeover->graph->node("filter"), compiled->graph->node("filter"));
}

//=============================================================================================================

void TestEngineLive::displayOutput()
{
    auto display = std::make_shared<DisplayOutput>(
        DisplayOutput::Settings{.decimation = 2, .picks = {1, static_cast<int>(kMeg)}, .seconds = 0.02, .name = "probe", .memory = nullptr});
    NodeGraph graph;
    graph.add("source", std::make_shared<SyntheticSource>(10)).add("display", display);
    graph.connect("source", "display");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
    QVERIFY(compiled);
    const std::shared_ptr<DisplayRing> ring = display->ring();
    QVERIFY(ring);
    QCOMPARE(ring->channels(), Index{2});
    QCOMPARE(ring->capacity(), Index{10}); // 0.02 s at 500 frames per second
    QCOMPARE(ring->sfreq(), 500.0);
    QCOMPARE(display->spec().person_output, PersonOutput::None);

    // Three blocks without a reader: 15 frames, 10 fit, 5 are dropped and counted
    QVERIFY(run_blocks(**compiled, 3));
    QCOMPARE(ring->available(), Index{10});
    QCOMPARE(display->overruns(), std::uint64_t{5});
    MatrixXd frames;
    std::vector<std::uint64_t> samples;
    QCOMPARE(ring->read(frames, samples, 4), Index{4});
    for (Index k = 0; k < 4; ++k) {
        QCOMPARE(samples[static_cast<std::size_t>(k)], static_cast<std::uint64_t>(2 * k));
        QCOMPARE(frames(0, k), synthetic_value(1, samples[static_cast<std::size_t>(k)]));
        QCOMPARE(frames(1, k), synthetic_value(kMeg, samples[static_cast<std::size_t>(k)]));
    }
    // The reader sees the gap in the sample indices after the overrun
    QVERIFY(run_blocks(**compiled, 1));
    QCOMPARE(display->overruns(), std::uint64_t{6});
    QCOMPARE(ring->read(frames, samples), Index{10});
    QCOMPARE(samples[5], std::uint64_t{18});
    QCOMPARE(samples[6], std::uint64_t{30});
    QCOMPARE(ring->written(), std::uint64_t{14});

    // A second reader attaches to the same memory, as a process that maps it by name would
    auto attached = DisplayRing::attach(ring->memory());
    QVERIFY(attached);
    QCOMPARE((*attached)->channels(), Index{2});
    QCOMPARE((*attached)->written(), ring->written());
    QVERIFY(!DisplayRing::attach(nullptr));
    auto heap = DisplayMemoryProvider::heap()->allocate("x", 512);
    QVERIFY(heap);
    QCOMPARE((*heap)->name(), std::string_view());
    QVERIFY(!DisplayRing::attach(*heap)); // zero-filled: no ring
    QVERIFY(!DisplayRing::create(*heap, 100, 100, 1.0));

    // The ring settings change by restart: a new node with a new ring
    auto replacement = display->replacement("decimation", std::int64_t{5});
    QVERIFY(replacement);
    QCOMPARE(std::dynamic_pointer_cast<DisplayOutput>(*replacement)->settings().decimation, Index{5});
    QCOMPARE(std::get<double>(*display->parameter("seconds")), 0.02);
    QVERIFY(!std::make_shared<DisplayOutput>(DisplayOutput::Settings{.decimation = 1, .picks = {99}, .seconds = 1.0, .name = {}, .memory = nullptr})
                 ->prepare(std::vector<SignalInfo>{{4, 1000.0, nullptr, {}}}, 10));
}

//=============================================================================================================

void TestEngineLive::displayOutputConcurrentReader()
{
    auto display = std::make_shared<DisplayOutput>(DisplayOutput::Settings{.decimation = 1, .picks = {0}, .seconds = 0.5, .name = {}, .memory = nullptr});
    NodeGraph graph;
    graph.add("source", std::make_shared<SyntheticSource>(500, 50us)).add("display", display);
    graph.connect("source", "display");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 20});
    QVERIFY(compiled);
    BlockExecutor executor(*compiled);
    const std::shared_ptr<DisplayRing> ring = display->ring();
    std::atomic<bool> done{false};
    bool ran = false;
    std::thread runner([&] {
        ran = executor.run().has_value();
        done.store(true);
    });
    std::uint64_t read = 0;
    std::uint64_t next = 0;
    bool ordered = true;
    MatrixXd frames;
    std::vector<std::uint64_t> samples;
    while (!done.load() || ring->available() > 0) {
        const Index n = ring->read(frames, samples);
        for (Index k = 0; k < n; ++k) {
            const std::uint64_t sample = samples[static_cast<std::size_t>(k)];
            ordered = ordered && sample >= next && frames(0, k) == synthetic_value(0, sample);
            next = sample + 1;
        }
        read += static_cast<std::uint64_t>(n);
        std::this_thread::sleep_for(200us);
    }
    runner.join();
    QVERIFY(ran);
    QVERIFY(ordered);
    QCOMPARE(read + display->overruns(), std::uint64_t{500 * 20});
}

//=============================================================================================================

void TestEngineLive::publishedResults()
{
    EvokedStream::Settings settings = evoked_settings(3, {1, 2});
    settings.baseline = std::pair(-0.01f, 0.0f);
    auto evoked = std::make_shared<EvokedStream>(settings);
    auto covariance = std::make_shared<CovarianceStream>(std::numeric_limits<double>::infinity());
    QVERIFY(covariance->stage_parameter("publish_interval", 0.1).value() == nullptr); // not prepared: taken at once
    NodeGraph graph;
    graph.add("source", std::make_shared<SyntheticSource>(100, 20us)).add("average", evoked).add("covariance", covariance);
    graph.connect("source", "average").connect("source", "covariance");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 20});
    QVERIFY(compiled);
    QCOMPARE(evoked->published_results().front().kind, ResultKind::Evoked);
    QCOMPARE(to_string(ResultKind::Covariance), std::string_view("covariance"));
    QCOMPARE(evoked->result_summary("evoked")->value("version").to_int(), 0);
    QVERIFY(!evoked->result_summary("nope"));
    QVERIFY(!covariance->result_summary("nope"));

    // Readers on this thread see complete publications with growing versions while the graph runs on another one
    BlockExecutor executor(*compiled);
    std::atomic<bool> done{false};
    bool ran = false;
    std::thread runner([&] {
        ran = executor.run().has_value();
        done.store(true);
    });
    std::uint64_t lastEvoked = 0;
    std::uint64_t lastCov = 0;
    bool consistent = true;
    while (!done.load()) {
        EvokedSet set;
        const std::uint64_t version = evoked->latest(set);
        consistent = consistent && version >= lastEvoked;
        lastEvoked = version;
        for (const Evoked& response : set.evoked) {
            consistent = consistent && response.nave >= 1 && response.nave <= 3 && response.data.allFinite();
        }
        Covariance cov;
        const std::uint64_t covVersion = covariance->latest(cov);
        consistent = consistent && covVersion >= lastCov && (covVersion == 0 || (cov.data.rows() == kMeg && cov.data.isApprox(cov.data.transpose())));
        lastCov = covVersion;
        std::this_thread::sleep_for(100us);
    }
    runner.join();
    QVERIFY(ran);
    QVERIFY(consistent);

    // After the run the published values are those the node's own accessors compute
    EvokedSet published;
    QVERIFY(evoked->latest(published) > 0);
    const EvokedSet& computed = evoked->evoked();
    QCOMPARE(published.evoked.size(), computed.evoked.size());
    for (std::size_t k = 0; k < computed.evoked.size(); ++k) {
        QCOMPARE(published.evoked[k].comment, computed.evoked[k].comment);
        QCOMPARE(published.evoked[k].nave, computed.evoked[k].nave);
        QVERIFY(published.evoked[k].baseline == computed.evoked[k].baseline);
        QVERIFY((published.evoked[k].data - computed.evoked[k].data).cwiseAbs().maxCoeff() <= 1e-24);
    }
    Covariance cov;
    QCOMPARE(covariance->latest(cov), std::uint64_t{20}); // every 0.1 s of 2 s
    const std::optional<Covariance> direct = covariance->covariance();
    QVERIFY(direct && (cov.data - direct->data).cwiseAbs().maxCoeff() <= 1e-12 * direct->data.cwiseAbs().maxCoeff());
    const auto summary = covariance->result_summary("covariance");
    QVERIFY(summary);
    QCOMPARE(summary->value("version").to_int(), 20);
    QCOMPARE(summary->value("sample").to_int(), 2000);
    QCOMPARE(summary->value("channels").to_int(), static_cast<int>(kMeg));
    const auto evokedSummary = evoked->result_summary("evoked");
    QCOMPARE(evokedSummary->value("codes").to_array().size(), std::size_t{2}); // the declared codes; only code 1 occurs
    QCOMPARE(evokedSummary->value("nave")[0].to_int(), 3);
    QCOMPARE(evokedSummary->value("nave")[1].to_int(), 0);
    QCOMPARE(published.evoked.size(), std::size_t{1});
    // Covariance parameters: the interval at a block boundary, the half-life by restart
    QCOMPARE(std::get<double>(*covariance->parameter("publish_interval")), 0.1);
    QCOMPARE(std::get<double>(*covariance->parameter("half_life")), 0.0);
    QCOMPARE(covariance->parameters().size(), std::size_t{2});
    QVERIFY(!covariance->parameter("nope"));
    QVERIFY(!covariance->stage_parameter("half_life", 1.0));
    QVERIFY(covariance->replacement("half_life", 2.0));
    QVERIFY(!covariance->replacement("publish_interval", 2.0));
}

//=============================================================================================================

void TestEngineLive::geometry()
{
    // A volume of 4 x 3 x 2 voxels: one channel per voxel
    StreamInfo info;
    info.name = "bold";
    info.format = SampleFormat::Float32;
    info.sfreq = 0.5;
    info.channels.resize(24);
    for (std::size_t c = 0; c < info.channels.size(); ++c) {
        info.channels[c].name = "v" + std::to_string(c);
    }
    info.geometry.kind = StreamGeometryKind::Volume;
    info.geometry.shape = {4, 3, 2};
    info.geometry.voxelSize = {3.0, 3.0, 4.0};
    info.geometry.affine[3] = -6.0;
    info.geometry.frame = "scanner";
    QVERIFY(geometry_fits(info));
    QCOMPARE(info.geometry.voxelCount(), std::uint64_t{24});

    StreamInfo wrong = info;
    wrong.geometry.shape = {4, 3, 3};
    QVERIFY(!geometry_fits(wrong));
    QCOMPARE(StreamWriter::create(wrong).error().code(), StreamErrorCode::InvalidParameter);
    StreamInfo image = info;
    image.geometry.kind = StreamGeometryKind::ImageFrame;
    QVERIFY(!geometry_fits(image)); // an image has nz 1
    StreamInfo kspace = info;
    kspace.geometry.kind = StreamGeometryKind::KSpace;
    kspace.geometry.shape = {256, 256, 1};
    kspace.geometry.trajectory = "cartesian";
    QVERIFY(geometry_fits(kspace)); // channels are coils, not voxels

    // The stream source carries the geometry into the engine's signal, and a filter passes it on
    auto writer = StreamWriter::create(info);
    QVERIFY(writer);
    StreamSource source(writer->stream(), nullptr);
    auto outputs = source.prepare({}, 4);
    QVERIFY2(outputs, outputs ? "" : outputs.error().message.c_str());
    const SignalGeometry& geometry = outputs->front().geometry;
    QCOMPARE(geometry.kind, SignalGeometryKind::Volume);
    QVERIFY(geometry.shape == (std::array<std::uint32_t, 3>{4, 3, 2}));
    QVERIFY(geometry.voxel_size == info.geometry.voxelSize);
    QVERIFY(geometry.affine == info.geometry.affine);
    QCOMPARE(geometry.frame, std::string("scanner"));
    QCOMPARE(geometry.voxel_count(), std::uint64_t{24});
    FilterStream filter(FilterStream::Settings{.type = IIRFilter::LowPass, .order = 2, .l_freq = 0.0, .h_freq = 0.1, .picks = {}});
    QVERIFY(filter.prepare(*outputs, 4)->front().geometry == geometry);
    QCOMPARE(SignalInfo{}.geometry.kind, SignalGeometryKind::None);
    QCOMPARE(SignalInfo{}.geometry.voxel_count(), std::uint64_t{0});
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestEngineLive)
#include "test_engine_live.moc"
