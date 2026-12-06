//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_engine_recording_output.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests RecordingOutput (D39): the file holds exactly the samples of its input, without a pause, with the
 *           markers and the pause as annotations at their samples; parameters, status and errors.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/core/annotations.h>
#include <mne/core/raw.h>
#include <mne/engine/compiled_graph.h>
#include <mne/engine/node_registry.h>
#include <mne/engine/nodes/recording_output.h>
#include <mne/engine/nodes/recording_source.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/fiff/fiff_stream.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
/**
 * @brief Tests RecordingOutput.
 */
class TestEngineRecordingOutput : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void recordsTheInputWithAPauseAndAnnotations();
    void startsFromItsSettingsAndItsParameter();
    void refusesWhatItCannotDo();

private:
    /** Compiles the recording source into @p recorder and returns the graph. */
    std::shared_ptr<CompiledGraph> graph(const std::shared_ptr<RecordingOutput>& recorder) const;

    /** Runs @p blocks blocks through @p compiled. */
    static void run(CompiledGraph& compiled, int blocks);

    std::filesystem::path m_raw;
    QTemporaryDir m_dir;
};

//=============================================================================================================

void TestEngineRecordingOutput::initTestCase()
{
    m_raw = std::filesystem::path(QCoreApplication::applicationDirPath().toStdString()) / ".." / "resources" / "data" / "mne-cpp-test-data" / "MEG" /
        "sample" / "sample_audvis_trunc_raw.fif";
    if (!std::filesystem::exists(m_raw)) {
        QSKIP("mne-cpp-test-data is missing");
    }
    QVERIFY(m_dir.isValid());
}

//=============================================================================================================

std::shared_ptr<CompiledGraph> TestEngineRecordingOutput::graph(const std::shared_ptr<RecordingOutput>& recorder) const
{
    auto source = RecordingSource::open(m_raw);
    if (!source) {
        return nullptr;
    }
    NodeGraph nodes;
    nodes.add("raw", *source).add("record", recorder);
    nodes.connect("raw", "record");
    CompileOptions options;
    options.block_size = 100;
    auto compiled = CompiledGraph::compile(nodes, options);
    return compiled ? *compiled : nullptr;
}

//=============================================================================================================

void TestEngineRecordingOutput::run(CompiledGraph& compiled, int blocks)
{
    for (int b = 0; b < blocks; ++b) {
        QVERIFY(compiled.acquire(1s));
        QVERIFY(compiled.process());
    }
}

//=============================================================================================================

void TestEngineRecordingOutput::recordsTheInputWithAPauseAndAnnotations()
{
    const std::filesystem::path file = std::filesystem::path(m_dir.path().toStdString()) / "session" / "paused_raw.fif";
    auto recorder = std::make_shared<RecordingOutput>(RecordingOutput::Settings{.file = {}, .split_size = 2048.0, .recording = false, .ring_seconds = 60.0});
    QCOMPARE(recorder->spec().type, std::string("recording_output"));
    QCOMPARE(recorder->status().state, RecordingOutputState::Idle);
    const auto compiled = graph(recorder);
    QVERIFY(compiled);

    QVERIFY(recorder->start(file.string()));
    QCOMPARE(recorder->status().state, RecordingOutputState::Recording);
    run(*compiled, 10); // samples 0-999 recorded
    QVERIFY(recorder->annotate("marker one", 250));
    QVERIFY(recorder->pause());
    QCOMPARE(recorder->status().state, RecordingOutputState::Paused);
    QCOMPARE(recorder->result_summary("status")->value("state").to_std_string(), std::string("paused"));
    run(*compiled, 5); // samples 1000-1499 not recorded
    QVERIFY(recorder->annotate("during the pause", 1200));
    QVERIFY(recorder->resume());
    run(*compiled, 5); // samples 1500-1999 recorded
    QVERIFY(recorder->annotate("now"));
    QVERIFY(recorder->status().elapsed >= 0.0);
    const auto finished = recorder->stop();
    QVERIFY2(finished, finished ? "" : finished.error().message.c_str());
    QCOMPARE(finished->state, RecordingOutputState::Idle);
    QCOMPARE(finished->samples, std::uint64_t{1500});
    QCOMPARE(finished->lost, std::uint64_t{0});
    QCOMPARE(finished->annotations, std::uint64_t{5}); // the three above, the pause and the resumption
    QCOMPARE(finished->files.size(), std::size_t{1});
    QVERIFY(finished->free_bytes > 0);
    QVERIFY(finished->to_json()["bytes"].to_integer() > 0);
    QCOMPARE(recorder->status().file, file.string());

    // The file holds exactly the samples of the input, without the pause
    auto recorded = read_raw_fif(file);
    QVERIFY2(recorded, recorded ? "" : recorded.error().what());
    auto original = read_raw_fif(m_raw);
    QVERIFY(original);
    QCOMPARE(recorded->info.nchan, original->info.nchan);
    QCOMPARE(recorded->info.ch_names, original->info.ch_names);
    QCOMPARE(recorded->first_samp, 0);
    QCOMPARE(recorded->last_samp, 1499);
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    QVERIFY(recorded->read_raw_segment(data, times, 0, 1499));
    Eigen::MatrixXd before;
    Eigen::MatrixXd after;
    QVERIFY(original->read_raw_segment(before, times, original->first_samp, original->first_samp + 999));
    QVERIFY(original->read_raw_segment(after, times, original->first_samp + 1500, original->first_samp + 1999));
    QVERIFY(data.leftCols(1000) == before);
    QVERIFY(data.rightCols(500) == after);

    // The annotations at their samples of the file
    FIFFStream stream(file.u16string());
    QVERIFY(stream.open());
    Annotations annotations;
    fiff_int_t origin[2] = {0, 0};
    QVERIFY(stream.read_annotations(stream.dirtree(), annotations, origin));
    QCOMPARE(annotations.size(), std::size_t{5});
    const double sfreq = recorded->info.sfreq;
    const auto sample_of = [&](const std::string& text) {
        for (const auto& annotation : annotations) {
            if (annotation.description == text) {
                return static_cast<int>(std::lround(annotation.onset * sfreq));
            }
        }
        return -1;
    };
    QCOMPARE(sample_of("marker one"), 250);
    QCOMPARE(sample_of("recording paused"), 1000);
    QCOMPARE(sample_of("during the pause"), 1000);
    QCOMPARE(sample_of("recording resumed"), 1000);
    QCOMPARE(sample_of("now"), 1500);
}

//=============================================================================================================

void TestEngineRecordingOutput::startsFromItsSettingsAndItsParameter()
{
    const std::filesystem::path first = std::filesystem::path(m_dir.path().toStdString()) / "settings_raw.fif";
    JSONObject attributes{{"file", first.string()}, {"recording", true}, {"split_size", 512.0}, {"ring_seconds", 60.0}};
    auto created = NodeRegistry::instance().create("recording_output", attributes);
    QVERIFY(created);
    auto recorder = std::dynamic_pointer_cast<RecordingOutput>(*created);
    QVERIFY(recorder);
    QCOMPARE(recorder->settings().split_size, 512.0);
    QCOMPARE(NodeRegistry::instance().parameters("recording_output").size(), std::size_t{3});
    const auto compiled = graph(recorder);
    QVERIFY(compiled);
    QCOMPARE(recorder->status().state, RecordingOutputState::Recording); // prepare() started it
    QCOMPARE(std::get<bool>(*recorder->parameter("recording")), true);
    run(*compiled, 3);
    // Switching the parameter off stops the recording on the control path
    QVERIFY(compiled->set_parameter("record", "recording", false));
    QCOMPARE(recorder->status().state, RecordingOutputState::Idle);
    QCOMPARE(recorder->status().samples, std::uint64_t{300});

    // File and split size apply to the next recording, which the parameter starts
    const std::filesystem::path second = std::filesystem::path(m_dir.path().toStdString()) / "parameter_raw.fif";
    QVERIFY(compiled->set_parameter("record", "file", second.string()));
    QVERIFY(compiled->set_parameter("record", "split_size", 100.0));
    QCOMPARE(std::get<std::string>(*recorder->parameter("file")), second.string());
    QCOMPARE(std::get<double>(*recorder->parameter("split_size")), 100.0);
    QVERIFY(compiled->set_parameter("record", "recording", true));
    run(*compiled, 2);
    QCOMPARE(recorder->published_results().size(), std::size_t{1});
    const auto status = recorder->result_summary("status");
    QVERIFY(status);
    QCOMPARE((*status)["file"].to_std_string(), second.string());
    QVERIFY(!recorder->result_summary("nothing"));
    const auto stopped = recorder->stop();
    QVERIFY(stopped);
    QCOMPARE(stopped->first_sample, std::uint64_t{300});
    QCOMPARE(stopped->samples, std::uint64_t{200});
    auto recorded = read_raw_fif(second);
    QVERIFY(recorded);
    QCOMPARE(recorded->first_samp, 300);
}

//=============================================================================================================

void TestEngineRecordingOutput::refusesWhatItCannotDo()
{
    auto recorder = std::make_shared<RecordingOutput>(RecordingOutput::Settings{});
    QCOMPARE(recorder->start("x_raw.fif").error().code, EngineErrorCode::NotPrepared);
    QCOMPARE(recorder->pause().error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(recorder->resume().error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(recorder->stop().error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(recorder->annotate("nothing").error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(recorder->parameter("speed").error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(recorder->stage_parameter("speed", 1.0).error().code, EngineErrorCode::InvalidParameter);
    const std::vector<SignalInfo> two{{.channels = 2, .sfreq = 100.0, .info = nullptr, .geometry = {}}, {.channels = 2, .sfreq = 100.0, .info = nullptr, .geometry = {}}};
    QCOMPARE(recorder->prepare(two, 10).error().code, EngineErrorCode::ShapeMismatch);
    const std::vector<SignalInfo> rateless{{.channels = 2, .sfreq = 0.0, .info = nullptr, .geometry = {}}};
    QCOMPARE(recorder->prepare(rateless, 10).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(recorder->process({}, {}).error(), EngineErrorCode::NotPrepared);

    // Channels without measurement info are recorded as channels of unknown kind
    const std::vector<SignalInfo> plain{{.channels = 2, .sfreq = 100.0, .info = nullptr, .geometry = {}}};
    QVERIFY(recorder->prepare(plain, 10));
    QCOMPARE(recorder->start().error().code, EngineErrorCode::InvalidParameter); // no file
    const std::filesystem::path file = std::filesystem::path(m_dir.path().toStdString()) / "plain_raw.fif";
    QVERIFY(recorder->start(file.string()));
    QCOMPARE(recorder->start(file.string()).error().code, EngineErrorCode::Busy);
    QCOMPARE(recorder->prepare(std::vector<SignalInfo>{{.channels = 3, .sfreq = 100.0, .info = nullptr, .geometry = {}}}, 10).error().code,
             EngineErrorCode::Busy);
    Eigen::MatrixXd block = Eigen::MatrixXd::Constant(2, 10, 1.5);
    const std::vector<BlockView> views{BlockView(block.data(), 2, 10, 0, 100.0)};
    QVERIFY(recorder->process(views, {}));
    recorder->reset();
    QVERIFY(recorder->stop());
    auto recorded = read_raw_fif(file);
    QVERIFY(recorded);
    QCOMPARE(recorded->info.ch_names.front(), std::string("CH 001"));
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    QVERIFY(recorded->read_raw_segment(data, times));
    QCOMPARE(data.cols(), Eigen::Index{10});
    QCOMPARE(data(1, 9), 1.5);
}

QTEST_GUILESS_MAIN(TestEngineRecordingOutput)

#include "test_engine_recording_output.moc"
