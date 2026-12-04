//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_setup.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests of engine setups as MNA documents: round trip through .mna and .mnx, loaded and run by the Engine.
 *
 * A setup with two sources (the sample recording and a synthetic stream at 250 Hz), a streaming graph with a
 * parameter tree, node policies, outputs and execution settings is stored with a project and read back
 * unchanged; the Engine compiles it from the file and runs it, sequentially and on a thread pool, with the results
 * of the same graph built in code.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/info.h>
#include <mne/dsp/filter/iir_filter.h>
#include <mne/engine/block_executor.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/engine_api.h>
#include <mne/engine/nodes/evoked_stream.h>
#include <mne/engine/nodes/filter_stream.h>
#include <mne/engine/nodes/recording_source.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/mna/engine_setup.h>
#include <mne/mna/mna_file.h>
#include <mne/mna/project.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QTemporaryDir>
#include <QtTest/QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <bit>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// HELPERS
//=============================================================================================================

namespace
{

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
        if (a.evoked[i].nave != b.evoked[i].nave || !same_bits(a.evoked[i].data, b.evoked[i].data)) {
            return false;
        }
    }
    return true;
}

PipelinePort stream_port(std::string name, PortDirection direction, std::string from = {}, std::string fromPort = {})
{
    PipelinePort port;
    port.name = std::move(name);
    port.direction = direction;
    port.data_kind = PortDataKind::RealTimeStream;
    port.source_node_id = std::move(from);
    port.source_port_name = std::move(fromPort);
    return port;
}

PipelineNode stream_node(std::string id, std::string type, JSONObject attributes, std::string from, std::string fromPort, bool output = true)
{
    PipelineNode node;
    node.id = std::move(id);
    node.op_type = std::move(type);
    node.attributes = std::move(attributes);
    node.exec_mode = ExecutionMode::Stream;
    node.inputs.push_back(stream_port("in", PortDirection::Input, std::move(from), std::move(fromPort)));
    if (output) {
        node.outputs.push_back(stream_port("out", PortDirection::Output));
    }
    return node;
}

JSONArray int_array(const std::vector<int>& values)
{
    JSONArray array;
    for (const int value : values) {
        array.push_back(value);
    }
    return array;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestEngineSetup
 *
 * @brief Engine setups: the document, its round trip through .mna and .mnx, and the Engine that runs it.
 */
class TestEngineSetup : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void acceptance_setupRoundTrips();
    void projectWithoutSetupsIsUnchanged();
    void acceptance_engineLoadsAndRunsSetup();
    void setupClocksAlignSourcesExactly();
    void setupErrorsNameTheirCause();

private:
    /** Two sources, a band-pass into an average on the recording, a low-pass on the synthetic stream. */
    EngineSetup two_streams() const;

    std::string m_path;
    std::vector<int> m_codes;
    int m_trigger = -1;
    std::uint64_t m_samples = 0;
};

//=============================================================================================================

void TestEngineSetup::initTestCase()
{
    m_path = (QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif").toStdString();
    auto raw = read_raw_fif(m_path);
    QVERIFY2(raw, "the sample data is missing");
    MatrixXd data;
    MatrixXd times;
    QVERIFY(raw->read_raw_segment(data, times));
    m_trigger = static_cast<int>(std::distance(raw->info.ch_names.begin(), std::ranges::find(raw->info.ch_names, "STI 014")));
    std::set<int> codes;
    for (Index t = 1; t < data.cols(); ++t) {
        if (data(m_trigger, t - 1) < 0.5 && data(m_trigger, t) >= 0.5) {
            codes.insert(static_cast<int>(std::lround(data(m_trigger, t))));
        }
    }
    m_codes.assign(codes.begin(), codes.end());
    m_samples = static_cast<std::uint64_t>(data.cols());
    QVERIFY(m_codes.size() >= 2);
}

//=============================================================================================================

EngineSetup TestEngineSetup::two_streams() const
{
    EngineSetup setup;
    setup.name = "two_streams";
    setup.description = "MEG/EEG averaged per event code, and a synthetic stream at 250 Hz low-passed.";
    SetupSource meg;
    meg.id = "meg";
    meg.type = "recording_source";
    meg.attributes = JSONObject{{"path", m_path}};
    meg.reference = true;
    SetupSource aux;
    aux.id = "aux";
    aux.attributes = JSONObject{{"uri", "synthetic://?eeg=4&stim=0&sfreq=250&realtime=0&duration=60&seed=3"}, {"gating", true}};
    setup.sources = {meg, aux};

    PipelineNode filter = stream_node("filter", "filter_bandpass", JSONObject{{"l_freq", 1.0}, {"h_freq", 40.0}}, "meg", "out");
    PipelineNode average = stream_node("average", "evoked_stream",
                                       JSONObject{{"pre_stim", 60},
                                                  {"post_stim", 180},
                                                  {"trigger_channel", m_trigger},
                                                  {"averages", 30},
                                                  {"event_codes", int_array(m_codes)}},
                                       "filter", "out", false);
    PipelineNode lowpass = stream_node("aux_filter", "filter_stream", JSONObject{{"type", "lowpass"}, {"h_freq", 20.0}}, "aux", "out");
    setup.graph.add_node(filter);
    setup.graph.add_node(average);
    setup.graph.add_node(lowpass);
    setup.graph.param_tree.set_param("filter/h_freq", 35.0);
    setup.policies.insert("average", JSONObject{{"degradation_level", 1}});
    setup.policies.insert("aux_filter", JSONObject{{"budget_us", 5000.0}, {"overrun", "bypass"}});
    SetupOutput filtered;
    filtered.name = "filtered";
    filtered.node = "filter";
    SetupOutput auxiliary;
    auxiliary.name = "aux";
    auxiliary.node = "aux_filter";
    auxiliary.port = "out";
    setup.outputs = {filtered, auxiliary};
    setup.execution.block_size = 64;
    return setup;
}

//=============================================================================================================

void TestEngineSetup::acceptance_setupRoundTrips()
{
    EngineSetup setup = two_streams();
    setup.sources[1].clock_domain = "lab-clock";
    setup.sources[1].ticks_per_second = 1000000;
    setup.sources[1].ticks_per_sample = 4000;
    setup.sources[1].origin_tick = -12000;
    setup.execution.parallel = true;
    setup.execution.threads = 3;
    setup.execution.block_budget_us = 2500.0;
    setup.extras.insert("x-lab", "unchanged");

    // The document alone: JSON and CBOR give the same setup
    const JSONObject json = setup.to_json();
    QCOMPARE(EngineSetup::from_json(json).to_json(), json);
    QCOMPARE(EngineSetup::from_cbor(setup.to_cbor()).to_json(), json);
    QCOMPARE(json["sources"][1]["clock"]["domain"].to_std_string(), std::string("lab-clock"));
    QVERIFY(!json["sources"][0].to_object().contains("clock"));
    const SetupSource source = SetupSource::from_json(json["sources"][1].to_object());
    QVERIFY(source == setup.sources[1]);
    QVERIFY(SetupExecution::from_json(JSONObject()) == SetupExecution());
    QVERIFY(SetupOutput::from_json(setup.outputs[1].to_json()) == setup.outputs[1]);

    // With a project, through .mna and .mnx files
    Project project;
    project.name = "engine setups";
    project.setups = {setup, two_streams()};
    project.setups[1].name = "sequential";
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    for (const char* name : {"setups.mna", "setups.mnx"}) {
        const std::filesystem::path file = std::filesystem::path(dir.path().toStdString()) / name;
        QVERIFY(MnaFile::write(project, file));
        auto read = MnaFile::read(file);
        QVERIFY2(read, name);
        QCOMPARE(read->setups.size(), std::size_t{2});
        QCOMPARE(read->to_json(), project.to_json());
        QCOMPARE(read->setups[0].graph.param_tree.param("filter/h_freq").to_double(), 35.0);
        QCOMPARE(read->setups[0].policies["aux_filter"]["overrun"].to_std_string(), std::string("bypass"));
        QCOMPARE(read->setups[0].extras["x-lab"].to_std_string(), std::string("unchanged"));
    }
}

//=============================================================================================================

void TestEngineSetup::projectWithoutSetupsIsUnchanged()
{
    Project project;
    project.name = "no setups";
    QVERIFY(!project.to_json().contains("setups"));
    QVERIFY(!project.to_cbor().contains("setups"));
    QVERIFY(Project::from_json(project.to_json()).setups.empty());
    QVERIFY(Project::from_json(project.to_json()).extras.empty());
}

//=============================================================================================================

void TestEngineSetup::acceptance_engineLoadsAndRunsSetup()
{
    // The same graph built in code, on the recording alone
    EvokedStream::Settings settings;
    settings.pre_stim = 60;
    settings.post_stim = 180;
    settings.trigger_channel = m_trigger;
    settings.averages = 30;
    settings.event_codes = m_codes;
    auto reference = std::make_shared<EvokedStream>(settings);
    auto filter = std::make_shared<FilterStream>(FilterStream::Settings{.type = IIRFilter::BandPass, .order = 4, .l_freq = 1.0, .h_freq = 35.0});
    NodeGraph graph;
    graph.add("meg", *RecordingSource::open(m_path)).add("filter", filter).add("average", reference);
    graph.connect("meg", "filter").connect("filter", "average");
    CompileOptions blocks;
    blocks.block_size = 64;
    QVERIFY(BlockExecutor(*CompiledGraph::compile(graph, blocks)).run());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path file = std::filesystem::path(dir.path().toStdString()) / "experiment.mna";
    Project project;
    project.setups = {two_streams(), two_streams()};
    project.setups[1].name = "parallel";
    project.setups[1].execution.parallel = true;
    project.setups[1].execution.threads = 3;
    QVERIFY(project.write(file));

    Engine engine;
    std::vector<MatrixXd> auxBlocks;
    for (const char* name : {"two_streams", "parallel"}) {
        auto setup = engine.load_setup(file, name);
        QVERIFY2(setup, setup ? "" : setup.error().message.c_str());
        QCOMPARE(setup->name, std::string(name));
        QCOMPARE(setup->graph->source_ids(), (StringList{"meg", "aux"}));
        QCOMPARE(setup->graph->attributes("filter")["h_freq"].to_double(), 35.0); // the parameter tree
        QCOMPARE(setup->graph->policy("average").degradation_level, 1);
        QCOMPARE(setup->graph->policy("aux_filter").overrun, OverrunAction::Bypass);
        QCOMPARE(setup->graph->lanes() > 1, std::string(name) == "parallel");
        QVERIFY(setup->output("filtered").samples() == 0); // no block yet
        const auto stats = setup->run();
        QVERIFY2(stats, stats ? "" : stats.error().message.c_str());
        QCOMPARE(stats->samples, m_samples);
        QCOMPARE(stats->gaps, std::uint64_t{0});
        QCOMPARE(stats->errors, std::uint64_t{0});
        const SourceStats aux = setup->graph->source_stats("aux");
        QVERIFY(!aux.exact);
        // Nominal alignment: the samples of the synthetic stream in the span of the recording
        const double ratio = 250.0 / setup->graph->signal("meg").sfreq;
        QCOMPARE(aux.samples, static_cast<std::uint64_t>(std::ceil(static_cast<double>(m_samples) * ratio - 1e-9)));
        QVERIFY(setup->output("filtered").samples() > 0);
        QCOMPARE(setup->output("aux").channels(), Index{4});
        QVERIFY(setup->output("nothing").samples() == 0);
        auxBlocks.emplace_back(setup->output("aux").data());
        const auto average = setup->graph->node_as<EvokedStream>("average");
        QVERIFY(average);
        QVERIFY2(bit_identical(average->evoked(), reference->evoked()), name);
    }
    QVERIFY(same_bits(auxBlocks[0], auxBlocks[1]));

    // The first setup when no name is given
    auto first = engine.load_setup(file);
    QVERIFY(first);
    QCOMPARE(first->name, std::string("two_streams"));
}

//=============================================================================================================

void TestEngineSetup::setupClocksAlignSourcesExactly()
{
    // The recording twice, on one declared clock: the second copy starts 10 samples later and follows sample-exactly
    EngineSetup setup;
    setup.name = "one clock";
    for (const char* id : {"a", "b"}) {
        SetupSource source;
        source.id = id;
        source.type = "recording_source";
        source.attributes = JSONObject{{"path", m_path}};
        source.clock_domain = "lab-clock";
        source.ticks_per_second = 1000000;
        source.ticks_per_sample = 1665;
        source.origin_tick = std::string(id) == "b" ? 16650 : 0;
        setup.sources.push_back(source);
    }
    setup.graph.add_node(stream_node("fa", "filter_stream", JSONObject{{"type", "lowpass"}, {"h_freq", 40.0}}, "a", "out"));
    setup.graph.add_node(stream_node("fb", "filter_stream", JSONObject{{"type", "lowpass"}, {"h_freq", 40.0}}, "b", "out"));
    setup.outputs = {SetupOutput{"a", "fa", ""}, SetupOutput{"b", "fb", ""}};
    setup.execution.block_size = 50;
    setup.execution.max_blocks = 7;
    auto compiled = Engine().load_setup(setup);
    QVERIFY2(compiled, compiled ? "" : compiled.error().message.c_str());
    QVERIFY(compiled->run());
    QVERIFY(compiled->graph->source_stats("b").exact);
    const BlockView a = compiled->output("a");
    const BlockView b = compiled->output("b");
    QCOMPARE(a.first_sample(), std::uint64_t{300});
    QCOMPARE(b.first_sample(), std::uint64_t{290});
    QCOMPARE(b.samples(), Index{50});
    QCOMPARE(compiled->graph->source_stats("b").samples, std::uint64_t{340});
}

//=============================================================================================================

void TestEngineSetup::setupErrorsNameTheirCause()
{
    Engine engine;
    const auto code = [&engine](const EngineSetup& setup) {
        auto compiled = engine.load_setup(setup);
        return compiled ? std::optional<EngineErrorCode>() : std::optional(compiled.error().code);
    };
    QVERIFY(!code(two_streams()));

    EngineSetup unknownPolicy = two_streams();
    unknownPolicy.policies.insert("nobody", JSONObject{{"essential", true}});
    QCOMPARE(code(unknownPolicy), EngineErrorCode::InvalidGraph);
    EngineSetup badPolicy = two_streams();
    badPolicy.policies.insert("average", JSONObject{{"overload", "explode"}});
    QCOMPARE(code(badPolicy), EngineErrorCode::InvalidParameter);
    EngineSetup twoReferences = two_streams();
    twoReferences.sources[1].reference = true;
    QCOMPARE(code(twoReferences), EngineErrorCode::InvalidGraph);
    EngineSetup duplicate = two_streams();
    duplicate.sources[1].id = "filter";
    QCOMPARE(code(duplicate), EngineErrorCode::InvalidGraph);
    EngineSetup noBlocks = two_streams();
    noBlocks.execution.block_size = 0;
    QCOMPARE(code(noBlocks), EngineErrorCode::InvalidParameter);
    EngineSetup unknownOutput = two_streams();
    unknownOutput.outputs.push_back(SetupOutput{"ghost", "nobody", ""});
    QCOMPARE(code(unknownOutput), EngineErrorCode::InvalidGraph);
    EngineSetup unknownType = two_streams();
    unknownType.sources[1].type = "no_such_source";
    QCOMPARE(code(unknownType), EngineErrorCode::UnknownType);
    EngineSetup essentialAfterDegradable = two_streams();
    essentialAfterDegradable.policies.insert("filter", JSONObject{{"degradation_level", 1}});
    essentialAfterDegradable.policies.insert("average", JSONObject{{"essential", true}});
    auto refused = engine.load_setup(essentialAfterDegradable);
    QVERIFY(!refused);
    QVERIFY(refused.error().message.find("two_streams") != std::string::npos);

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const std::filesystem::path file = std::filesystem::path(dir.path().toStdString()) / "empty.mnx";
    QVERIFY(Project().write(file));
    QCOMPARE(engine.load_setup(file).error().code, EngineErrorCode::UnknownData);
    QCOMPARE(engine.load_setup(file, "nope").error().code, EngineErrorCode::UnknownData);
    QCOMPARE(engine.load_setup(std::filesystem::path(dir.path().toStdString()) / "missing.mna").error().code, EngineErrorCode::Source);
    QVERIFY(!CompiledSetup().run());
    QVERIFY(CompiledSetup().output("x").samples() == 0);
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestEngineSetup)

#include "test_engine_setup.moc"
