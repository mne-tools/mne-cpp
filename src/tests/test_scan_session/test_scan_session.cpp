//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan_session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the core of MNE Scan 3.0 (D37, D40-D42): presets, the event log, the session with setups (.mna and
 *           .mnx round trip with the workspace), runs, results, recording with annotations of markers and client
 *           changes, the control channel with an operator and an agent, ScanClient, and the service process
 *           (mne_scan --headless --control) whose display ring this process reads from shared memory.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_client.h"
#include "scan_event_log.h"
#include "scan_preset.h"
#include "scan_session.h"
#include "scan_simulated_export.h"
#include <mne/acq/device_registry.h>
#include <mne/base/cbor.h>
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/core/annotations.h>
#include <mne/core/evoked_set.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/control_channel.h>
#include <mne/engine/nodes/display_output.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/dicom/dicom_file.h>
#include <mne/mna/project.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QTemporaryDir>
#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Calls poll() of a session every 20 ms while it lives, as the service's main loop does. */
class Poller
{
public:
    explicit Poller(ScanSession& session)
    : m_thread([this, &session] {
        while (!m_stop.load()) {
            session.poll();
            std::this_thread::sleep_for(20ms);
        }
    })
    {
    }
    ~Poller()
    {
        m_stop.store(true);
        m_thread.join();
    }
    Poller(const Poller&) = delete;
    Poller& operator=(const Poller&) = delete;
    Poller(Poller&&) = delete;
    Poller& operator=(Poller&&) = delete;

private:
    std::atomic<bool> m_stop{false};
    std::thread m_thread;
};

/** @return The event log of a session as text, for failure messages. */
std::string dump(ScanSession& session)
{
    std::string text;
    for (const ScanEvent& event : session.events().since(0)) {
        text += event.kind + ": " + event.text + "\n";
    }
    return text;
}

/** @return Whether an annotation of the file contains @p text. */
bool annotated(const Annotations& annotations, std::string_view text)
{
    return std::ranges::any_of(annotations, [&](const Annotation& annotation) { return annotation.description.find(text) != std::string::npos; });
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests the MNE Scan core and service.
 */
class TestScanSession : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void readsAndExpandsPresets();
    void opensPresetsThroughMneAcq();
    void keepsAnEventLog();
    void runsTheAuditorySetup();
    void savesSetupsWithTheirWorkspace();
    void recordsMarkersAndClientChanges();
    void logsTheTaskBlocksOfStreamsWithoutAStimulusChannel();
    void servesAWindowFromAnotherProcess();
    void exportsASimulatedFMRIRun();
    void runsRealTimeFMRIFromTheSimulatedExport();
    void refusesAnUnreadableForwardSolution();
    void loadsTheHeadPositionExample();

private:
    std::filesystem::path resources() const;
    std::string replay_uri() const;

    QTemporaryDir m_dir;
    QTemporaryDir m_settings;
    std::filesystem::path m_raw;
};

//=============================================================================================================

std::filesystem::path TestScanSession::resources() const
{
    return path_from_utf8(QCoreApplication::applicationDirPath().toStdString()) / ".." / "resources";
}

//=============================================================================================================

std::string TestScanSession::replay_uri() const
{
    return "fiff://" + std::filesystem::absolute(m_raw).lexically_normal().generic_string() + "?realtime=0";
}

//=============================================================================================================

void TestScanSession::initTestCase()
{
    QVERIFY(m_dir.isValid());
    QVERIFY(m_settings.isValid());
    qputenv("MNE_CPP_SETTINGS_DIR", m_settings.path().toUtf8());
    m_raw = resources() / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
}

//=============================================================================================================

void TestScanSession::readsAndExpandsPresets()
{
    const auto table = ScanPresetTable::read();
    QVERIFY2(table, table ? "" : table.error().message.c_str());
    QCOMPARE(ScanPresetTable::default_file().filename().string(), std::string("presets.json"));
    QCOMPARE(table->presets().size(), std::size_t{17});
    for (const char* id : {"synthetic", "fiff_replay", "synthetic_fnirs", "synthetic_fus", "blochsim", "lsl", "ftbuffer", "brainflow", "brainamp", "gusbamp", "tmsi", "eego", "babymeg", "natus", "neuromag", "rtserver"}) {
        QVERIFY2(table->find(id) != nullptr, id);
    }
    QVERIFY(table->find("nothing") == nullptr);
    QCOMPARE(table->find("neuromag")->name, std::string("MEGIN TRIUX / Vectorview (DACQ)"));

    const ScanPreset& replay = *table->find("fiff_replay");
    QCOMPARE(replay.expand(JSONObject{{"file", "/data/my raw.fif"}, {"realtime", false}}).value(),
             std::string("fiff:///data/my%20raw.fif?realtime=0&speed=1&loop=0"));
    QCOMPARE(replay.expand(JSONObject()).error().code, EngineErrorCode::InvalidParameter); // the file is missing
    QCOMPARE(replay.expand(JSONObject{{"file", "/x.fif"}, {"colour", "red"}}).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(table->find("synthetic")->expand(JSONObject{{"eeg", 8}, {"sfreq", 250.5}}).value(),
             std::string("synthetic://?eeg=8&meg=0&sfreq=250.5&realtime=1&duration=0&seed=0"));
    QCOMPARE(table->find("blochsim")->expand(JSONObject()).value(), std::string("blochsim://?matrix=64&tr=20&flip=15&pacing=realtime&seed=0"));
    // An empty name resolves by type; empty query values are left out
    QCOMPARE(table->find("lsl")->expand(JSONObject{{"type", ""}}).value(), std::string("lsl://?timeout=5&simulate=0"));
    QCOMPARE(table->find("brainamp")->expand(JSONObject{{"resolution", "1V"}}).error().code, EngineErrorCode::InvalidParameter);
    QVERIFY(table->find("brainamp")->expand(JSONObject{{"resolution", "10uV"}, {"simulate", true}}).value().find("resolution=10uV") != std::string::npos);

    const auto copy = ScanPresetTable::from_json(table->to_json());
    QVERIFY(copy);
    QCOMPARE(copy->presets().size(), table->presets().size());
    QCOMPARE(copy->presets().front().to_json(), table->presets().front().to_json());
    QCOMPARE(ScanPresetTable::from_json(JSONObject{{"schema", "other"}}).error().code, EngineErrorCode::InvalidParameter);
    JSONObject twice = table->to_json();
    JSONArray presets = twice["presets"].to_array();
    presets.append(presets[0]);
    twice["presets"] = presets;
    QCOMPARE(ScanPresetTable::from_json(twice).error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(ScanPresetTable::read(std::filesystem::path(m_dir.path().toStdString()) / "none.json").error().code, EngineErrorCode::Source);
}

//=============================================================================================================

void TestScanSession::opensPresetsThroughMneAcq()
{
    ScanSession session(ScanSession::Options{});
    // Every preset names a scheme of mne_acq: MNE Scan holds no acquisition code (T4.1)
    std::vector<std::string> schemes;
    for (const DeviceSchemeInfo& info : DeviceRegistry::instance().schemes()) {
        schemes.push_back(info.scheme);
    }
    for (const ScanPreset& preset : session.presets().presets()) {
        if (!preset.opens_device()) {
            // A setup preset opens no device: its setup's source reads the data
            QVERIFY2(std::filesystem::exists(resources() / "mne_scan" / "setups" / (preset.setup + ".mna")), preset.setup.c_str());
            QCOMPARE(session.open_preset(preset.id, {}).error().code, EngineErrorCode::InvalidParameter);
            continue;
        }
        QVERIFY2(std::ranges::find(schemes, preset.scheme) != schemes.end(), preset.scheme.c_str());
        QVERIFY2(preset.uri.starts_with(preset.scheme + "://"), preset.uri.c_str());
    }
    // The presets that open in a simulated mode without network or hardware
    for (const char* id : {"synthetic", "brainamp", "gusbamp", "tmsi", "eego"}) {
        const auto opened = session.open_preset(id, std::string_view(id) == "synthetic" ? JSONObject() : JSONObject{{"simulate", true}});
        QVERIFY2(opened, opened ? id : opened.error().message.c_str());
        QCOMPARE((*opened)["preset"].to_std_string(), std::string(id));
        QVERIFY2(std::string_view(id) != "synthetic" || !session.registry().list("devices/synthetic/").empty(), dump(session).c_str());
    }
    if (std::filesystem::exists(m_raw)) {
        QVERIFY(session.open_preset("fiff_replay", JSONObject{{"file", m_raw.string()}}, "replay"));
    }
    QCOMPARE(session.open_preset("nothing", {}).error().code, EngineErrorCode::UnknownType);
    QCOMPARE(session.open_preset("synthetic", {}).error().code, EngineErrorCode::InvalidParameter); // the name is taken
    QCOMPARE(session.open_device("bad name", "synthetic://").error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(session.open_device("broken", "nosuchscheme://").error().code, EngineErrorCode::Source);
    QVERIFY(session.close_device("brainamp"));
    QVERIFY(session.registry().list("devices/brainamp/").empty());
    QCOMPARE(session.close_device("brainamp").error().code, EngineErrorCode::UnknownData);
    const CommandOutcome listed = session.registry().invoke("device.list");
    QVERIFY(listed);
    QVERIFY(listed->to_object()["devices"].to_array().size() >= std::size_t{4});
    QCOMPARE(session.registry().invoke("preset.list")->to_object()["presets"].to_array().size(), std::size_t{17});
    QCOMPARE(session.registry().invoke("device.open", JSONObject{{"name", "x"}}).error().code, std::string("invalid_params"));
    QVERIFY(session.registry().invoke("device.open", JSONObject{{"name", "direct"}, {"uri", "synthetic://?eeg=4"}}));
    QVERIFY(session.registry().invoke("device.open", JSONObject{{"preset", "synthetic"}, {"name", "viapreset"}, {"values", JSONObject{{"eeg", 2}}}}));
    QVERIFY(session.registry().invoke("device.close", JSONObject{{"name", "direct"}}));
    QCOMPARE(session.state(), std::string("idle"));
    QCOMPARE(session.start().error().code, EngineErrorCode::NotReady);
    QCOMPARE(session.stop().error().code, EngineErrorCode::InvalidParameter);
}

//=============================================================================================================

void TestScanSession::keepsAnEventLog()
{
    ScanEventLog log(3);
    std::vector<std::uint64_t> heard;
    log.set_listener([&](const ScanEvent& event) { heard.push_back(event.sequence); });
    QCOMPARE(log.last(), std::uint64_t{0});
    for (int i = 0; i < 5; ++i) {
        QCOMPARE(log.append(ScanEvent{.sequence = 0, .time = {}, .kind = i % 2 == 0 ? "marker" : "alert", .severity = "info", .text = std::to_string(i), .sample = i, .data = {}}),
                 static_cast<std::uint64_t>(i + 1));
    }
    QCOMPARE(heard.size(), std::size_t{5});
    QCOMPARE(log.last(), std::uint64_t{5});
    const auto kept = log.since(0);
    QCOMPARE(kept.size(), std::size_t{3}); // the capacity
    QCOMPARE(kept.front().sequence, std::uint64_t{3});
    QVERIFY(!kept.front().time.empty());
    QCOMPARE(log.since(3).size(), std::size_t{2});
    QCOMPARE(log.since(0, 1).size(), std::size_t{1});
    QCOMPARE(log.since(0, 0, "alert").size(), std::size_t{1});
    QCOMPARE(kept.back().to_json()["text"].to_std_string(), std::string("4"));
    QCOMPARE(kept.back().to_json()["sample"].to_integer(), std::int64_t{4});
    log.set_listener(nullptr);
    log.append(ScanEvent{});
    QCOMPARE(heard.size(), std::size_t{5});
}

//=============================================================================================================

void TestScanSession::runsTheAuditorySetup()
{
    if (!std::filesystem::exists(m_raw)) {
        QSKIP("mne-cpp-test-data is missing");
    }
    const std::filesystem::path output = std::filesystem::path(m_dir.path().toStdString()) / "auditory";
    ScanSession session(ScanSession::Options{.application = "test_scan", .version = "3.0.0", .output_dir = output, .presets_file = {}, .shared_displays = true, .timing = true});
    Poller poller(session);
    const std::filesystem::path project = resources() / "mne_scan" / "setups" / "mna_scan_auditory.mna";
    QCOMPARE(session.load(project, "no such setup").error().code, EngineErrorCode::UnknownData);
    QCOMPARE(session.load(output / "none.mna").error().code, EngineErrorCode::Source);
    const auto loaded = session.load(project, "mna_scan_auditory", replay_uri());
    QVERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    QCOMPARE((*loaded)["nodes"].to_array().size(), std::size_t{6}); // the source and five nodes
    QCOMPARE(session.state(), std::string("ready"));
    QVERIFY(session.registry().find("pipeline/filter/h_freq"));
    QVERIFY(session.registry().find("pipeline/average/results/evoked"));
    QCOMPARE(session.devices().size(), std::size_t{1}); // the source's device, opened by the session
    QCOMPARE(session.devices()[0]["name"].to_std_string(), std::string("meg"));
    const CommandOutcome setups = session.registry().invoke("setup.list", JSONObject{{"file", project.string()}});
    QVERIFY(setups);
    QCOMPARE(setups->to_object()["setups"].to_array().size(), std::size_t{1});
    QCOMPARE(session.registry().invoke("setup.list")->to_object()["loaded"].to_std_string(), std::string("mna_scan_auditory"));
    QCOMPARE(session.close_device("meg").error().code, EngineErrorCode::Busy); // the setup reads from it

    QVERIFY(session.registry().invoke("scan.start"));
    QCOMPARE(session.start().error().code, EngineErrorCode::Busy);
    QCOMPARE(session.load(project).error().code, EngineErrorCode::Busy);
    QCOMPARE(session.open_device("late", "synthetic://").error().code, EngineErrorCode::Busy);
    QTRY_VERIFY_WITH_TIMEOUT(session.finished(), 120000);
    QCOMPARE(session.state(), std::string("stopped"));
    QVERIFY(session.run_error().empty());

    const JSONObject status = session.status();
    QVERIFY(status["run"]["samples"].to_integer() > 5000);
    QCOMPARE(status["run"]["lost"].to_integer(), std::int64_t{0});
    QVERIFY(status["latency"]["count"].to_integer() > 0);
    QCOMPARE(status["devices"].to_array().size(), std::size_t{1});
    const CommandOutcome latency = session.registry().invoke("observe.latency");
    QVERIFY(latency->to_object()["nodes"].to_object().contains("average"));
    QVERIFY(session.registry().invoke("observe.buffers")->to_object()["sources"].to_object().contains("meg"));
    const JSONArray streams = session.streams();
    QCOMPARE(streams.size(), std::size_t{1});
    QCOMPARE(streams[0]["node"].to_std_string(), std::string("raw_view"));
    QVERIFY(streams[0]["shared"].to_bool());
    QCOMPARE(streams[0]["names"].to_array().size(), std::size_t{376});

    const JSONObject results = session.results();
    QVERIFY(results.contains("average"));
    QVERIFY(results.contains("covariance"));
    QCOMPARE(session.results("covariance").size(), std::size_t{1});
    const auto summary = session.result("average", "evoked", "json");
    QVERIFY(summary);
    const auto binary = session.result("average", "evoked", "cbor");
    QVERIFY2(binary, binary ? "" : binary.error().message.c_str());
    const auto bytes = from_base64((*binary)["data"].to_string());
    QVERIFY(bytes);
    const CBORValue decoded = CBORValue::from_cbor(*bytes);
    QCOMPARE(decoded.to_map()["kind"].to_string(), std::string("evoked"));
    QCOMPARE(decoded.to_map()["channels"].to_array().size(), std::size_t{376});
    const CBORMap& first = decoded.to_map()["evoked"].to_array()[0].to_map();
    QCOMPARE(first["rows"].to_integer(), std::int64_t{376});
    QCOMPARE(first["data"].to_byte_array().size(), static_cast<std::size_t>(376 * first["cols"].to_integer() * 8));
    QVERIFY(session.result("covariance", "covariance", "cbor"));
    QCOMPARE(session.result("raw_view", "anything", "cbor").error().code, EngineErrorCode::InvalidParameter);
    QCOMPARE(session.result("nobody", "evoked", "json").error().code, EngineErrorCode::UnknownData);
    QVERIFY(session.registry().invoke("observe.result", JSONObject{{"node", "average"}, {"name", "evoked"}}));

    const auto files = session.write_results(output);
    QVERIFY2(files, files ? "" : files.error().message.c_str());
    QCOMPARE(files->size(), std::size_t{2});
    const auto evoked = read_evokeds(output / "average-ave.fif");
    QVERIFY(evoked);
    QVERIFY(!evoked->evoked.empty());
    QCOMPARE(evoked->evoked.front().data.rows(), Eigen::Index{376});

    // A finished run starts again from the beginning
    const auto restarted = session.start();
    QVERIFY2(restarted, restarted ? "" : restarted.error().message.c_str());
    QVERIFY(session.stop());
    QCOMPARE(session.state(), std::string("stopped"));
    const auto ended = session.events().since(0, 0, "session");
    QVERIFY(std::ranges::any_of(ended, [](const ScanEvent& event) { return event.text.find("Acquisition ended") != std::string::npos; }));
}

//=============================================================================================================

void TestScanSession::savesSetupsWithTheirWorkspace()
{
    if (!std::filesystem::exists(m_raw)) {
        QSKIP("mne-cpp-test-data is missing");
    }
    const std::filesystem::path dir = std::filesystem::path(m_dir.path().toStdString()) / "saved";
    std::filesystem::create_directories(dir);
    ScanSession session(ScanSession::Options{});
    QCOMPARE(session.save().error().code, EngineErrorCode::InvalidParameter);
    QVERIFY(session.load(resources() / "mne_scan" / "setups" / "mna_scan_auditory.mna", {}, replay_uri()));
    QCOMPARE(session.workspace()["layout"].to_std_string(), std::string("meg"));
    // A parameter changed live is saved into the setup's parameter tree
    QVERIFY(session.registry().invoke("pipeline/filter/h_freq", JSONObject{{"value", 30.0}}));
    QVERIFY(session.registry().invoke("workspace.set", JSONObject{{"workspace", JSONObject{{"layout", "meg"}, {"tiles", JSONArray{"butterfly"}}}}}));
    QCOMPARE(session.registry().invoke("workspace.get")->to_object()["workspace"]["tiles"].to_array().size(), std::size_t{1});
    QCOMPARE(session.registry().invoke("setup.get")->to_object()["setup"]["name"].to_std_string(), std::string("mna_scan_auditory"));

    for (const char* name : {"auditory.mna", "auditory.mnx"}) {
        const std::filesystem::path file = dir / name;
        const CommandOutcome saved = session.registry().invoke("setup.save", JSONObject{{"file", file.string()}});
        QVERIFY2(saved, saved ? "" : saved.error().message.c_str());
        const auto project = Project::read(file);
        QVERIFY2(project, name);
        QCOMPARE(project->setups.size(), std::size_t{1});
        const EngineSetup& setup = project->setups.front();
        QCOMPARE(setup.name, std::string("mna_scan_auditory"));
        QCOMPARE(setup.sources.front().attributes["uri"].to_std_string(), replay_uri());
        QCOMPARE(project->extras["applications"]["mne_scan"]["workspace"]["tiles"].to_array().size(), std::size_t{1});
        // The saved project loads again and has the changed parameter
        ScanSession again(ScanSession::Options{});
        const auto reloaded = again.load(file);
        QVERIFY2(reloaded, reloaded ? name : reloaded.error().message.c_str());
        QCOMPARE(again.setup().graph.param_tree.to_json(), setup.graph.param_tree.to_json());
        QCOMPARE(again.registry().invoke("pipeline/filter/h_freq")->to_object()["value"].to_double(), 30.0);
        QCOMPARE(again.workspace(), session.workspace());
    }
    // Without a file name the project is saved where it was read from
    QVERIFY(session.save());
}

//=============================================================================================================

void TestScanSession::recordsMarkersAndClientChanges()
{
    const std::filesystem::path output = std::filesystem::path(m_dir.path().toStdString()) / "recording";
    ScanSession session(ScanSession::Options{.application = "mne_scan", .version = "3.0.0", .output_dir = output, .presets_file = {}, .shared_displays = true, .timing = true});
    Poller poller(session);
    QVERIFY(session.load(resources() / "mne_scan" / "setups" / "scan_default.mna"));
    const auto instance = session.open_control_channel();
    QVERIFY2(instance, instance ? "" : instance.error().message.c_str());
    QVERIFY(std::filesystem::exists(instance->file));
    QCOMPARE(session.open_control_channel()->port, instance->port);
    QVERIFY(session.control_server());

    const std::vector<ApplicationInstance> services = ScanClient::find_services();
    QCOMPARE(services.size(), std::size_t{1});
    QCOMPARE(services.front().setup, std::string("default"));
    QCOMPARE(services.front().devices, std::vector<std::string>{"source"});
    auto window = ScanClient::connect(services.front(), ScanClient::Options{.name = "window", .kind = ControlClientKind::Operator, .timeout = 5s});
    auto agent = ScanClient::connect(services.front(), ScanClient::Options{.name = "assistant", .kind = ControlClientKind::Agent, .timeout = 5s});
    QVERIFY(window && agent);
    QCOMPARE((*agent)->instance().port, instance->port);
    std::atomic<int> appended{0};
    (*window)->set_notification_handler([&](std::string_view method, const JSONObject&) {
        if (method == "events.appended") {
            appended.fetch_add(1);
        }
    });
    QVERIFY((*window)->subscribe({"events.appended", "observe.status"}));

    QCOMPARE((*agent)->call("scan.start").error().code, std::string("forbidden"));
    QVERIFY((*window)->call("scan.start"));
    QCOMPARE(session.state(), std::string("running"));
    const std::filesystem::path file = output / "markers_raw.fif";
    QCOMPARE((*window)->call("recording.start", JSONObject{{"file", "markers_raw.fif"}})->to_object()["state"].to_std_string(), std::string("recording"));
    QTRY_VERIFY_WITH_TIMEOUT((*window)->call("recording.status")->to_object()["samples"].to_integer() > 0, 20000);
    QVERIFY((*window)->call("marker.add", JSONObject{{"label", "eyes closed"}, {"code", 3}}));
    QCOMPARE((*agent)->call("marker.add", JSONObject{{"label", "agent says"}}).error().code, std::string("forbidden"));
    QVERIFY((*window)->call("control.grant"));
    QVERIFY((*agent)->call("marker.add", JSONObject{{"label", "agent says"}}));
    QVERIFY((*window)->call("recording.pause"));
    QCOMPARE(session.recording_status()["state"].to_std_string(), std::string("paused"));
    QVERIFY((*window)->call("recording.resume"));

    // Observation, also for agents
    QCOMPARE((*agent)->call("observe.status")->to_object()["state"].to_std_string(), std::string("running"));
    QVERIFY((*agent)->call("observe.events", JSONObject{{"after", 0}, {"limit", 5}})->to_object()["events"].to_array().size() <= std::size_t{5});
    QVERIFY((*agent)->call("observe.alerts"));
    QVERIFY((*agent)->call("observe.results"));
    QCOMPARE((*agent)->call("stream.list")->to_object()["streams"].to_array().size(), std::size_t{1});
    auto ring = (*agent)->attach_stream("raw_view");
    QVERIFY2(ring, ring ? "" : ring.error().message.c_str());
    QCOMPARE((*ring)->channels(), Eigen::Index{33}); // 32 EEG channels and the trigger channel
    Eigen::MatrixXd frames;
    std::vector<std::uint64_t> samples;
    Eigen::Index read = 0; // QTRY evaluates its expression once more after the wait: count what was read
    const auto readMore = [&] {
        return read += (*ring)->read(frames, samples);
    };
    QTRY_VERIFY_WITH_TIMEOUT(readMore() > 0, 10000);
    QCOMPARE((*agent)->attach_stream("nothing").error().code, EngineErrorCode::UnknownData);

    const CommandOutcome stopped = (*window)->call("recording.stop");
    QVERIFY2(stopped, stopped ? "" : stopped.error().message.c_str());
    QCOMPARE(stopped->to_object()["file"].to_std_string(), file.string());
    QVERIFY((*window)->call("scan.stop"));
    QTRY_VERIFY_WITH_TIMEOUT(appended.load() > 5, 5000);

    // The markers and every client change are in the event log and in the recording
    const auto changes = session.events().since(0, 0, "change");
    QVERIFY(std::ranges::any_of(changes, [](const ScanEvent& event) { return event.data["client"]["kind"].to_string() == "agent"; }));
    QVERIFY(!session.events().since(0, 0, "client").empty());
    QCOMPARE(session.events().since(0, 0, "marker").size(), std::size_t{2});
    // The synthetic stream has a stimulus channel: its triggers stay in the samples
    QVERIFY(session.events().since(0, 0, "trigger").empty());
    FIFFStream stream(file.u16string());
    QVERIFY(stream.open());
    Annotations annotations;
    fiff_int_t origin[2] = {0, 0};
    QVERIFY(stream.read_annotations(stream.dirtree(), annotations, origin));
    QVERIFY(annotated(annotations, "eyes closed (3)"));
    QVERIFY(annotated(annotations, "agent 'assistant': marker.add"));
    QVERIFY(annotated(annotations, "operator 'window': recording.pause"));
    QVERIFY(annotated(annotations, "recording paused"));
    QVERIFY(read_raw_fif(file));

    session.close_control_channel();
    session.close_control_channel();
    QVERIFY(!std::filesystem::exists(instance->file));
    QVERIFY(ScanClient::find_services().empty());
}

//=============================================================================================================

void TestScanSession::logsTheTaskBlocksOfStreamsWithoutAStimulusChannel()
{
    // The fNIRS and fUS setups with short task blocks at four times real time: rest 2 s, task 2 s, alternating
    struct Case
    {
        std::string setup;
        std::string from;
        std::string to;
        double sfreq = 0.0;
    };
    const std::vector<Case> cases = {{"scan_fnirs.mna", "task_block=15&realtime=1", "task_block=2&realtime=1&speed=4", 10.0},
                                     {"scan_fus.mna", "fus=64&design=blocks&task_block=10&realtime=1", "fus=16&design=blocks&task_block=2&realtime=1&speed=4", 5.0}};
    for (const Case& c : cases) {
        QFile original(QString::fromStdString((resources() / "mne_scan" / "setups" / c.setup).string()));
        QVERIFY(original.open(QIODevice::ReadOnly));
        std::string text = original.readAll().toStdString();
        const std::size_t at = text.find(c.from);
        QVERIFY2(at != std::string::npos, c.setup.c_str());
        text.replace(at, c.from.size(), c.to);
        const std::filesystem::path setup = std::filesystem::path(m_dir.path().toStdString()) / ("blocks_" + c.setup);
        QFile copy(QString::fromStdString(setup.string()));
        QVERIFY(copy.open(QIODevice::WriteOnly));
        copy.write(text.data(), static_cast<qint64>(text.size()));
        copy.close();

        const std::filesystem::path output = std::filesystem::path(m_dir.path().toStdString()) / ("blocks_" + c.setup.substr(0, c.setup.size() - 4));
        ScanSession session(ScanSession::Options{.application = "mne_scan", .version = "3.0.0", .output_dir = output, .presets_file = {}, .shared_displays = false, .timing = false});
        Poller poller(session);
        const auto loaded = session.load(setup);
        QVERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
        QVERIFY(session.start());
        QVERIFY(session.start_recording("blocks_raw.fif"));
        // Two task blocks: at 2 s and 6 s of the stream, in under 3 s
        QTRY_VERIFY2_WITH_TIMEOUT(session.events().since(0, 0, "trigger").size() >= 2, dump(session).c_str(), 20000);
        QVERIFY(session.stop());
        const std::vector<ScanEvent> triggers = session.events().since(0, 0, "trigger");
        for (std::size_t i = 0; i < 2; ++i) {
            const ScanEvent& task = triggers[i];
            QCOMPARE(task.data["code"].to_integer(), std::int64_t{3});
            QCOMPARE(task.data["label"].to_std_string(), std::string("task"));
            QCOMPARE(task.data["duration"].to_double(), 2.0);
            QCOMPARE(task.data["duration_samples"].to_integer(), std::llround(2.0 * c.sfreq));
            QCOMPARE(task.data["source"].to_std_string(), c.setup == "scan_fnirs.mna" ? std::string("fnirs") : std::string("fus"));
            // Samples of the reference source, here the stream itself
            QCOMPARE(task.sample, std::llround((2.0 + 4.0 * static_cast<double>(i)) * c.sfreq));
            QCOMPARE(task.text, std::string("Task (2 s)"));
        }
        // The recording keeps them as annotations with their length
        FIFFStream stream((output / "blocks_raw.fif").u16string());
        QVERIFY(stream.open());
        Annotations annotations;
        fiff_int_t origin[2] = {0, 0};
        QVERIFY(stream.read_annotations(stream.dirtree(), annotations, origin));
        const auto task = std::ranges::find_if(annotations, [](const Annotation& annotation) { return annotation.description == "task"; });
        QVERIFY2(task != annotations.end(), c.setup.c_str());
        QVERIFY(std::abs(task->duration - 2.0) < 1e-6);
    }
}

//=============================================================================================================

void TestScanSession::servesAWindowFromAnotherProcess()
{
#if defined(_WIN32)
    const std::filesystem::path executable = path_from_utf8(QCoreApplication::applicationDirPath().toStdString()) / "mne_scan.exe";
#else
    const std::filesystem::path executable = path_from_utf8(QCoreApplication::applicationDirPath().toStdString()) / ".." / "bin" / "mne_scan";
#endif
    if (!std::filesystem::exists(executable)) {
        QSKIP("mne_scan is not built");
    }
    QVERIFY(ScanClient::find_services().empty());
    const std::filesystem::path output = std::filesystem::path(m_dir.path().toStdString()) / "service";
    auto client = ScanClient::connect_or_start(ScanClient::Options{.name = "window", .kind = ControlClientKind::Operator, .timeout = 5s}, executable,
                                               {"--output", output.string()}, 60s);
    QVERIFY2(client, client ? "" : client.error().message.c_str());
    const std::int64_t pid = (*client)->instance().pid;
    QVERIFY(pid != current_process_id());
    QCOMPARE((*client)->instance().application, std::string("mne_scan"));
    // A second window finds the same service
    auto second = ScanClient::connect_or_start(ScanClient::Options{}, executable);
    QVERIFY(second);
    QCOMPARE((*second)->instance().pid, pid);

    const CommandOutcome loaded = (*client)->call("setup.load", JSONObject{{"file", (resources() / "mne_scan" / "setups" / "scan_default.mna").string()}});
    QVERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    QVERIFY((*client)->call("scan.start"));
    // The live traces of the service, read from its shared memory without copying them over the channel
    auto ring = (*client)->attach_stream("raw_view");
    QVERIFY2(ring, ring ? "" : ring.error().message.c_str());
    Eigen::MatrixXd frames;
    std::vector<std::uint64_t> samples;
    Eigen::Index read = 0;
    const auto readMore = [&] {
        return read += (*ring)->read(frames, samples);
    };
    QTRY_VERIFY_WITH_TIMEOUT(readMore() > 100, 20000);
    QVERIFY(std::ranges::is_sorted(samples));
    QVERIFY((*client)->call("scan.stop"));
    QCOMPARE((*client)->channel().call("scan.status")->to_object()["state"].to_std_string(), std::string("stopped"));
    QVERIFY((*client)->call("scan.quit"));
    QTRY_VERIFY_WITH_TIMEOUT(!process_running(pid), 20000);
    QVERIFY(ScanClient::find_services().empty());
}

//=============================================================================================================

void TestScanSession::exportsASimulatedFMRIRun()
{
    // A short TR and blocks, a small volume: the run is written into a folder of the test
    const std::filesystem::path folder = std::filesystem::path(m_dir.path().toStdString()) / "export";
    ScanSimulatedExport::Settings settings;
    settings.repetition_time = 0.05;
    settings.task_block = 0.5;
    settings.shape = {16, 20, 8};
    settings.volumes = 4;
    settings.folder = folder;
    auto exported = ScanSimulatedExport::start(settings);
    QVERIFY2(exported, exported ? "" : exported.error().message.c_str());
    // The first volume is there at once, as a Siemens mosaic of the slices
    QCOMPARE((*exported)->written(), std::uint64_t{1});
    const Expected<DICOMImage> first = read_dicom(folder / "bold_00001.dcm");
    QVERIFY(first.has_value());
    QVERIFY(first->is_mosaic());
    QCOMPARE(first->slice_count(), std::uint32_t{8});
    QCOMPARE(first->slice_columns(), std::uint32_t{16});
    QCOMPARE(first->repetition_time, 50.0);
    QCOMPARE(first->voxels().size(), std::size_t{16 * 20 * 8});
    // Nothing more until it runs, then a volume per TR up to the end of the run
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    QCOMPARE((*exported)->written(), std::uint64_t{1});
    (*exported)->resume();
    QTRY_COMPARE_WITH_TIMEOUT((*exported)->written(), std::uint64_t{4}, 10000);
    (*exported)->pause();
    QVERIFY(std::filesystem::exists(folder / "bold_00004.dcm"));
    QVERIFY(!std::filesystem::exists(folder / "bold_00004.dcm.part"));

    // The motor cortices answer the task blocks with a delayed BOLD response, the rest of the brain does not
    QVERIFY((*exported)->response(0.4) < 1e-6);
    QVERIFY((*exported)->response(20.0) > 0.3);
    int active = 0;
    for (int z = 0; z < 8; ++z) {
        for (int y = 0; y < 20; ++y) {
            for (int x = 0; x < 16; ++x) {
                active += (*exported)->active(x, y, z) ? 1 : 0;
            }
        }
    }
    QVERIFY(active > 0);
    QVERIFY(!(*exported)->active(-1, 0, 0));
    exported->reset();
    QVERIFY(std::filesystem::exists(folder)); // a folder it was given stays

    // Without a folder it makes a temporary one and removes it afterwards
    settings.folder.clear();
    auto temporary = ScanSimulatedExport::start(settings);
    QVERIFY(temporary.has_value());
    const std::filesystem::path made = (*temporary)->folder();
    QVERIFY(std::filesystem::exists(made / "bold_00001.dcm"));
    temporary->reset();
    QVERIFY(!std::filesystem::exists(made));
}

//=============================================================================================================

void TestScanSession::refusesAnUnreadableForwardSolution()
{
    // A forward solution that cannot be read fails setup.load with its file named; the session goes on
    ScanSession session(ScanSession::Options{.application = "test_scan", .version = "3.0.0", .output_dir = std::filesystem::path(m_dir.path().toStdString()) / "forward", .presets_file = {}, .shared_displays = true, .timing = false});
    auto project = Project::read(resources() / "mne_scan" / "setups" / "scan_dspm.mna");
    QVERIFY(project.has_value());
    EngineSetup setup = project->setups.front();
    setup.sources.front().attributes["uri"] = "synthetic://?eeg=8&sfreq=1000";
    bool inverse = false;
    for (PipelineNode& node : setup.graph.nodes()) {
        if (node.op_type == "source_estimate_stream") {
            node.attributes["forward"] = "no-such-folder/missing-fwd.fif";
            inverse = true;
        }
    }
    QVERIFY(inverse);
    const auto loaded = session.load_setup(setup);
    QVERIFY(!loaded);
    QVERIFY2(loaded.error().message.find("missing-fwd.fif") != std::string::npos, loaded.error().message.c_str());
    QVERIFY(std::ranges::any_of(session.events().since(0, 0, "session"), [](const ScanEvent& event) { return event.text.find("missing-fwd.fif") != std::string::npos; }));
    const auto other = session.load(resources() / "mne_scan" / "setups" / "scan_default.mna");
    QVERIFY2(other, other ? "" : other.error().message.c_str());
    QCOMPARE(session.state(), std::string("ready"));
}

//=============================================================================================================

void TestScanSession::loadsTheHeadPositionExample()
{
    // The example of the head-position layout: the cHPI recording of the test data, its coils fitted on the raw data
    if (!std::filesystem::exists(resources() / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "test_hpiFit_raw.fif")) {
        QSKIP("mne-cpp-test-data is missing");
    }
    ScanSession session(ScanSession::Options{.application = "test_scan", .version = "3.0.0", .output_dir = std::filesystem::path(m_dir.path().toStdString()) / "hpi", .presets_file = {}, .shared_displays = true, .timing = false});
    const auto loaded = session.load(resources() / "mne_scan" / "setups" / "scan_hpi.mna");
    QVERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    QCOMPARE(session.state(), std::string("ready"));
    QVERIFY(session.registry().find("pipeline/hpi/coil_frequencies"));
    QVERIFY(session.registry().find("pipeline/hpi/results/head_position"));
    QVERIFY(session.registry().find("pipeline/filter/l_freq"));
}

//=============================================================================================================

void TestScanSession::runsRealTimeFMRIFromTheSimulatedExport()
{
    // The rt-fMRI setup out of the box: its folder watch reads the export the session starts for it
    ScanSession session(ScanSession::Options{.application = "test_scan", .version = "3.0.0", .output_dir = std::filesystem::path(m_dir.path().toStdString()) / "rtfmri", .presets_file = {}, .shared_displays = true, .timing = false});
    const std::filesystem::path project = resources() / "mne_scan" / "setups" / "scan_rtfmri.mna";
    auto setup = Project::read(project);
    QVERIFY(setup.has_value());
    EngineSetup fast = setup->setups.front();
    // A faster TR and a smaller volume for the test
    JSONObject& attributes = fast.sources.front().attributes;
    JSONObject simulated = attributes["simulated_export"].to_object();
    simulated["repetition_time"] = 0.1;
    simulated["shape"] = JSONArray{16, 16, 6};
    simulated["volumes"] = 6;
    attributes["simulated_export"] = simulated;
    const auto loaded = session.load_setup(fast);
    QVERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    const CommandOutcome info = session.registry().invoke("stream.info", JSONObject{{"node", "volume_view"}});
    QVERIFY(info);
    QCOMPARE(info->to_object()["geometry"]["kind"].to_std_string(), std::string("volume"));
    QCOMPARE(info->to_object()["channels"].to_array().size(), std::size_t{16 * 16 * 6});
    QVERIFY(session.start());
    QTRY_VERIFY_WITH_TIMEOUT(session.status()["run"]["samples"].to_integer() >= 4, 20000);
    QVERIFY(session.stop());
    QVERIFY(session.run_error().empty());
}

QTEST_GUILESS_MAIN(TestScanSession)

#include "test_scan_session.moc"
