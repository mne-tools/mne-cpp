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

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include "../common/test_files.h"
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
#include <mne/engine/agent_grant.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/control_channel.h>
#include <mne/engine/nodes/display_output.h>
#include <mne/engine/user_settings.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/dicom/dicom_file.h>
#include <mne/mna/project.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#include <cmath>
#include <cstdint>
#include <string_view>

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
class TestScanSession
{
public:
    void initTestCase();
    void readsAndExpandsPresets();
    void opensPresetsThroughMneAcq();
    void keepsAnEventLog();
    void runsTheAuditorySetup();
    void savesSetupsWithTheirWorkspace();
    void recordsMarkersAndClientChanges();
    void recordsReplayFromTheFirstBlock();
    void selectsDisplayChannelsAndRejectsInvalidSources();
    void recordsDeviceSession();
    void logsTheTaskBlocksOfStreamsWithoutAStimulusChannel();
    void servesAWindowFromAnotherProcess();
    void exportsASimulatedFMRIRun();
    void runsRealTimeFMRIFromTheSimulatedExport();
    void refusesAnUnreadableForwardSolution();
    void letsGrantedAgentsOpenRealDevices();
    void loadsTheHeadPositionExample();
    void measuresTheImpedancesOfADevice();

private:
    std::filesystem::path resources() const;
    std::string replay_uri() const;

    mne::TemporaryDirectory m_dir;
    mne::TemporaryDirectory m_settings;
    std::filesystem::path m_raw;
};

//=============================================================================================================

std::filesystem::path TestScanSession::resources() const
{
    return mne::executable_dir() / ".." / "resources";
}

//=============================================================================================================

std::string TestScanSession::replay_uri() const
{
    return "fiff://" + std::filesystem::absolute(m_raw).lexically_normal().generic_string() + "?realtime=0";
}

//=============================================================================================================

void TestScanSession::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    MNE_VERIFY(m_settings.is_valid());
    static_cast<void>(mne::test::set_environment("MNE_CPP_SETTINGS_DIR", mne::utf8_from_path(m_settings.path())));
    m_raw = resources() / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
}

//=============================================================================================================

void TestScanSession::readsAndExpandsPresets()
{
    const auto table = ScanPresetTable::read();
    MNE_VERIFY2(table, table ? "" : table.error().message.c_str());
    MNE_COMPARE(ScanPresetTable::default_file().filename().string(), std::string("presets.json"));
    MNE_COMPARE(table->presets().size(), std::size_t{17});
    for (const char* id : {"synthetic", "fiff_replay", "synthetic_fnirs", "synthetic_fus", "blochsim", "lsl", "ftbuffer", "brainflow", "brainamp", "gusbamp", "tmsi", "eego", "babymeg", "natus", "neuromag", "rtserver"}) {
        MNE_VERIFY2(table->find(id) != nullptr, id);
    }
    MNE_VERIFY(table->find("nothing") == nullptr);
    MNE_COMPARE(table->find("neuromag")->name, std::string("MEGIN TRIUX / Vectorview (DACQ)"));

    const ScanPreset& replay = *table->find("fiff_replay");
    MNE_COMPARE(replay.expand(JSONObject{{"file", "/data/my raw.fif"}, {"realtime", false}}).value(),
                std::string("fiff:///data/my%20raw.fif?realtime=0&speed=1&loop=0"));
    MNE_COMPARE(replay.expand(JSONObject()).error().code, EngineErrorCode::InvalidParameter); // the file is missing
    MNE_COMPARE(replay.expand(JSONObject{{"file", "/x.fif"}, {"colour", "red"}}).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(table->find("synthetic")->expand(JSONObject{{"eeg", 8}, {"sfreq", 250.5}}).value(),
                std::string("synthetic://?eeg=8&meg=0&sfreq=250.5&realtime=1&duration=0&seed=0"));
    MNE_COMPARE(table->find("blochsim")->expand(JSONObject()).value(), std::string("blochsim://?matrix=64&tr=20&flip=15&pacing=realtime&seed=0"));
    // An empty name resolves by type; empty query values are left out
    MNE_COMPARE(table->find("lsl")->expand(JSONObject{{"type", ""}}).value(), std::string("lsl://?timeout=5&simulate=0"));
    MNE_COMPARE(table->find("brainamp")->expand(JSONObject{{"resolution", "1V"}}).error().code, EngineErrorCode::InvalidParameter);
    MNE_VERIFY(table->find("brainamp")->expand(JSONObject{{"resolution", "10uV"}, {"simulate", true}}).value().find("resolution=10uV") != std::string::npos);

    const auto copy = ScanPresetTable::from_json(table->to_json());
    MNE_VERIFY(copy);
    MNE_COMPARE(copy->presets().size(), table->presets().size());
    MNE_COMPARE(copy->presets().front().to_json(), table->presets().front().to_json());
    MNE_COMPARE(ScanPresetTable::from_json(JSONObject{{"schema", "other"}}).error().code, EngineErrorCode::InvalidParameter);
    JSONObject twice = table->to_json();
    JSONArray presets = twice["presets"].to_array();
    presets.append(presets[0]);
    twice["presets"] = presets;
    MNE_COMPARE(ScanPresetTable::from_json(twice).error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(ScanPresetTable::read(m_dir.path() / "none.json").error().code, EngineErrorCode::Source);
    ScanPreset broken = replay;
    broken.uri = "fiff://{file";
    MNE_COMPARE(broken.expand(JSONObject{{"file", "/x.fif"}}).error().code, EngineErrorCode::InvalidParameter);
    broken.uri = "fiff://{misspelled}";
    MNE_COMPARE(broken.expand(JSONObject{{"file", "/x.fif"}}).error().code, EngineErrorCode::InvalidParameter);
    JSONObject incomplete = table->to_json();
    incomplete["presets"] = JSONArray{JSONObject{{"id", "empty"}}};
    MNE_COMPARE(ScanPresetTable::from_json(incomplete).error().code, EngineErrorCode::InvalidParameter);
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
            MNE_VERIFY2(std::filesystem::exists(resources() / "mne_scan" / "setups" / (preset.setup + ".mna")), preset.setup.c_str());
            MNE_COMPARE(session.open_preset(preset.id, {}).error().code, EngineErrorCode::InvalidParameter);
            continue;
        }
        MNE_VERIFY2(std::ranges::find(schemes, preset.scheme) != schemes.end(), preset.scheme.c_str());
        MNE_VERIFY2(preset.uri.starts_with(preset.scheme + "://"), preset.uri.c_str());
    }
    // The presets that open in a simulated mode without network or hardware
    for (const char* id : {"synthetic", "brainamp", "gusbamp", "tmsi", "eego"}) {
        const auto opened = session.open_preset(id, std::string_view(id) == "synthetic" ? JSONObject() : JSONObject{{"simulate", true}});
        MNE_VERIFY2(opened, opened ? id : opened.error().message.c_str());
        MNE_COMPARE((*opened)["preset"].to_std_string(), std::string(id));
        MNE_VERIFY2(std::string_view(id) != "synthetic" || !session.registry().list("devices/synthetic/").empty(), dump(session).c_str());
    }
    if (std::filesystem::exists(m_raw)) {
        MNE_VERIFY(session.open_preset("fiff_replay", JSONObject{{"file", m_raw.string()}}, "replay"));
    }
    MNE_COMPARE(session.open_preset("nothing", {}).error().code, EngineErrorCode::UnknownType);
    MNE_COMPARE(session.open_preset("synthetic", {}).error().code, EngineErrorCode::InvalidParameter); // the name is taken
    MNE_COMPARE(session.open_device("bad name", "synthetic://").error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(session.open_device("broken", "nosuchscheme://").error().code, EngineErrorCode::Source);
    MNE_VERIFY(session.close_device("brainamp"));
    MNE_VERIFY(session.registry().list("devices/brainamp/").empty());
    MNE_COMPARE(session.close_device("brainamp").error().code, EngineErrorCode::UnknownData);
    const CommandOutcome listed = session.registry().invoke("device.list");
    MNE_VERIFY(listed);
    MNE_VERIFY(listed->to_object()["devices"].to_array().size() >= std::size_t{4});
    MNE_COMPARE(session.registry().invoke("preset.list")->to_object()["presets"].to_array().size(), std::size_t{17});
    MNE_COMPARE(session.registry().invoke("device.open", JSONObject{{"name", "x"}}).error().code, std::string("invalid_params"));
    MNE_VERIFY(session.registry().invoke("device.open", JSONObject{{"name", "direct"}, {"uri", "synthetic://?eeg=4"}}));
    MNE_VERIFY(session.registry().invoke("device.open", JSONObject{{"preset", "synthetic"}, {"name", "viapreset"}, {"values", JSONObject{{"eeg", 2}}}}));
    MNE_VERIFY(session.registry().invoke("device.close", JSONObject{{"name", "direct"}}));
    // A device that is not open, and a recording that does not run: errors that say what to do
    for (const char* id : {"device.close", "device.impedances"}) {
        const CommandOutcome unknown = session.registry().invoke(id, JSONObject{{"name", "direct"}});
        MNE_VERIFY(!unknown && unknown.error().hint.find("device.list") != std::string::npos);
    }
    for (const char* id : {"recording.pause", "recording.resume", "recording.stop"}) {
        const CommandOutcome idle = session.registry().invoke(id);
        MNE_VERIFY(!idle && idle.error().hint.find("recording.status") != std::string::npos);
    }
    MNE_COMPARE(session.state(), std::string("idle"));
    MNE_COMPARE(session.start().error().code, EngineErrorCode::NotReady);
    MNE_COMPARE(session.stop().error().code, EngineErrorCode::InvalidParameter);
}

//=============================================================================================================

void TestScanSession::keepsAnEventLog()
{
    ScanEventLog log(3);
    std::vector<std::uint64_t> heard;
    log.set_listener([&](const ScanEvent& event) { heard.push_back(event.sequence); });
    MNE_COMPARE(log.last(), std::uint64_t{0});
    for (int i = 0; i < 5; ++i) {
        MNE_COMPARE(log.append(ScanEvent{.sequence = 0, .time = {}, .kind = i % 2 == 0 ? "marker" : "alert", .severity = "info", .text = std::to_string(i), .sample = i, .data = {}}),
                    static_cast<std::uint64_t>(i + 1));
    }
    MNE_COMPARE(heard.size(), std::size_t{5});
    MNE_COMPARE(log.last(), std::uint64_t{5});
    const auto kept = log.since(0);
    MNE_COMPARE(kept.size(), std::size_t{3}); // the capacity
    MNE_COMPARE(kept.front().sequence, std::uint64_t{3});
    MNE_VERIFY(!kept.front().time.empty());
    MNE_COMPARE(log.since(3).size(), std::size_t{2});
    MNE_COMPARE(log.since(0, 1).size(), std::size_t{1});
    MNE_COMPARE(log.since(0, 0, "alert").size(), std::size_t{1});
    MNE_COMPARE(kept.back().to_json()["text"].to_std_string(), std::string("4"));
    MNE_COMPARE(kept.back().to_json()["sample"].to_integer(), std::int64_t{4});
    log.set_listener(nullptr);
    log.append(ScanEvent{});
    MNE_COMPARE(heard.size(), std::size_t{5});
}

//=============================================================================================================

void TestScanSession::runsTheAuditorySetup()
{
    if (!std::filesystem::exists(m_raw)) {
        MNE_SKIP("mne-cpp-test-data is missing");
    }
    const std::filesystem::path output = m_dir.path() / "auditory";
    ScanSession session(ScanSession::Options{.application = "test_scan", .version = "3.0.0", .output_dir = output, .presets_file = {}, .shared_displays = true, .timing = true, .agents_act = false});
    Poller poller(session);
    const std::filesystem::path project = resources() / "mne_scan" / "setups" / "mna_scan_auditory.mna";
    MNE_COMPARE(session.load(project, "no such setup").error().code, EngineErrorCode::UnknownData);
    MNE_COMPARE(session.load(output / "none.mna").error().code, EngineErrorCode::Source);
    const auto loaded = session.load(project, "mna_scan_auditory", replay_uri());
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    MNE_COMPARE((*loaded)["nodes"].to_array().size(), std::size_t{6}); // the source and five nodes
    MNE_COMPARE(session.state(), std::string("ready"));
    MNE_VERIFY(session.registry().find("pipeline/filter/h_freq"));
    MNE_VERIFY(session.registry().find("pipeline/average/results/evoked"));
    MNE_COMPARE(session.devices().size(), std::size_t{1}); // the source's device, opened by the session
    MNE_COMPARE(session.devices()[0]["name"].to_std_string(), std::string("meg"));
    const CommandOutcome setups = session.registry().invoke("setup.list", JSONObject{{"file", project.string()}});
    MNE_VERIFY(setups);
    MNE_COMPARE(setups->to_object()["setups"].to_array().size(), std::size_t{1});
    MNE_COMPARE(session.registry().invoke("setup.list")->to_object()["loaded"].to_std_string(), std::string("mna_scan_auditory"));
    MNE_COMPARE(session.close_device("meg").error().code, EngineErrorCode::Busy); // the setup reads from it

    MNE_VERIFY(session.registry().invoke("scan.start"));
    MNE_COMPARE(session.start().error().code, EngineErrorCode::Busy);
    MNE_COMPARE(session.load(project).error().code, EngineErrorCode::Busy);
    MNE_COMPARE(session.open_device("late", "synthetic://").error().code, EngineErrorCode::Busy);
    MNE_TRY_VERIFY_WITH_TIMEOUT(session.finished(), 120000);
    MNE_COMPARE(session.state(), std::string("stopped"));
    MNE_VERIFY(session.run_error().empty());

    const JSONObject status = session.status();
    MNE_VERIFY(status["run"]["samples"].to_integer() > 5000);
    MNE_COMPARE(status["run"]["lost"].to_integer(), std::int64_t{0});
    MNE_VERIFY(status["latency"]["count"].to_integer() > 0);
    MNE_COMPARE(status["devices"].to_array().size(), std::size_t{1});
    const CommandOutcome latency = session.registry().invoke("observe.latency");
    MNE_VERIFY(latency->to_object()["nodes"].to_object().contains("average"));
    MNE_VERIFY(session.registry().invoke("observe.buffers")->to_object()["sources"].to_object().contains("meg"));
    const JSONArray streams = session.streams();
    MNE_COMPARE(streams.size(), std::size_t{1});
    MNE_COMPARE(streams[0]["node"].to_std_string(), std::string("raw_view"));
    MNE_VERIFY(streams[0]["shared"].to_bool());
    MNE_COMPARE(streams[0]["names"].to_array().size(), std::size_t{376});

    const JSONObject results = session.results();
    MNE_VERIFY(results.contains("average"));
    MNE_VERIFY(results.contains("covariance"));
    MNE_COMPARE(session.results("covariance").size(), std::size_t{1});
    const auto summary = session.result("average", "evoked", "json");
    MNE_VERIFY(summary);
    const auto binary = session.result("average", "evoked", "cbor");
    MNE_VERIFY2(binary, binary ? "" : binary.error().message.c_str());
    const auto bytes = from_base64((*binary)["data"].to_string());
    MNE_VERIFY(bytes);
    const CBORValue decoded = CBORValue::from_cbor(*bytes);
    MNE_COMPARE(decoded.to_map()["kind"].to_string(), std::string("evoked"));
    MNE_COMPARE(decoded.to_map()["channels"].to_array().size(), std::size_t{376});
    const CBORMap& first = decoded.to_map()["evoked"].to_array()[0].to_map();
    MNE_COMPARE(first["rows"].to_integer(), std::int64_t{376});
    MNE_COMPARE(first["data"].to_byte_array().size(), static_cast<std::size_t>(376 * first["cols"].to_integer() * 8));
    MNE_VERIFY(session.result("covariance", "covariance", "cbor"));
    MNE_COMPARE(session.result("raw_view", "anything", "cbor").error().code, EngineErrorCode::InvalidParameter);
    MNE_COMPARE(session.result("nobody", "evoked", "json").error().code, EngineErrorCode::UnknownData);
    MNE_VERIFY(session.registry().invoke("observe.result", JSONObject{{"node", "average"}, {"name", "evoked"}}));

    const auto files = status["result_files"].to_array().to_string_list();
    MNE_COMPARE(files.size(), std::size_t{2});
    const auto average = std::ranges::find_if(files, [](const std::string& name) { return name.ends_with("_average-ave.fif"); });
    MNE_VERIFY(average != files.end());
    const auto path = path_from_utf8(*average);
    MNE_COMPARE(path.parent_path(), output);
    MNE_VERIFY(utf8_from_path(path.filename()).starts_with("mna_scan_auditory_"));
    const auto evoked = read_evokeds(path);
    MNE_VERIFY(evoked);
    MNE_VERIFY(!evoked->evoked.empty());
    MNE_COMPARE(evoked->evoked.front().data.rows(), Eigen::Index{376});

    // A finished run starts again from the beginning
    const auto restarted = session.start();
    MNE_VERIFY2(restarted, restarted ? "" : restarted.error().message.c_str());
    MNE_VERIFY((*restarted)["result_files"].to_array().empty());
    MNE_TRY_VERIFY_WITH_TIMEOUT(session.finished(), 120000);
    const auto second = session.status()["result_files"].to_array().to_string_list();
    MNE_COMPARE(second.size(), files.size());
    for (const auto& file : files) {
        MNE_VERIFY(std::filesystem::exists(path_from_utf8(file)));
        MNE_VERIFY(std::ranges::find(second, file) == second.end());
    }
    MNE_VERIFY(session.start());
    MNE_VERIFY(session.stop());
    MNE_COMPARE(session.state(), std::string("stopped"));
    const auto ended = session.events().since(0, 0, "session");
    MNE_VERIFY(std::ranges::any_of(ended, [](const ScanEvent& event) { return event.text.find("Acquisition ended") != std::string::npos; }));
}

//=============================================================================================================

void TestScanSession::savesSetupsWithTheirWorkspace()
{
    if (!std::filesystem::exists(m_raw)) {
        MNE_SKIP("mne-cpp-test-data is missing");
    }
    const std::filesystem::path dir = m_dir.path() / "saved";
    std::filesystem::create_directories(dir);
    ScanSession session(ScanSession::Options{});
    MNE_COMPARE(session.save().error().code, EngineErrorCode::InvalidParameter);
    MNE_VERIFY(session.load(resources() / "mne_scan" / "setups" / "mna_scan_auditory.mna", {}, replay_uri()));
    MNE_COMPARE(session.workspace()["layout"].to_std_string(), std::string("meg"));
    // A parameter changed live is saved into the setup's parameter tree
    MNE_VERIFY(session.registry().invoke("pipeline/filter/h_freq", JSONObject{{"value", 30.0}}));
    MNE_VERIFY(session.registry().invoke("workspace.set", JSONObject{{"workspace", JSONObject{{"layout", "meg"}, {"tiles", JSONArray{"butterfly"}}}}}));
    MNE_COMPARE(session.registry().invoke("workspace.get")->to_object()["workspace"]["tiles"].to_array().size(), std::size_t{1});
    MNE_COMPARE(session.registry().invoke("setup.get")->to_object()["setup"]["name"].to_std_string(), std::string("mna_scan_auditory"));

    for (const char* name : {"auditory.mna", "auditory.mnx"}) {
        const std::filesystem::path file = dir / name;
        const CommandOutcome saved = session.registry().invoke("setup.save", JSONObject{{"file", file.string()}});
        MNE_VERIFY2(saved, saved ? "" : saved.error().message.c_str());
        const auto project = Project::read(file);
        MNE_VERIFY2(project, name);
        MNE_COMPARE(project->setups.size(), std::size_t{1});
        const EngineSetup& setup = project->setups.front();
        MNE_COMPARE(setup.name, std::string("mna_scan_auditory"));
        MNE_COMPARE(setup.sources.front().attributes["uri"].to_std_string(), replay_uri());
        MNE_COMPARE(project->extras["applications"]["mne_scan"]["workspace"]["tiles"].to_array().size(), std::size_t{1});
        // The saved project loads again and has the changed parameter
        ScanSession again(ScanSession::Options{});
        const auto reloaded = again.load(file);
        MNE_VERIFY2(reloaded, reloaded ? name : reloaded.error().message.c_str());
        MNE_COMPARE(again.setup().graph.param_tree.to_json(), setup.graph.param_tree.to_json());
        MNE_COMPARE(again.registry().invoke("pipeline/filter/h_freq")->to_object()["value"].to_double(), 30.0);
        MNE_COMPARE(again.workspace(), session.workspace());
    }
    // Without a file name the project is saved where it was read from
    MNE_VERIFY(session.save());
}

//=============================================================================================================

void TestScanSession::recordsReplayFromTheFirstBlock()
{
    if (!std::filesystem::exists(m_raw)) {
        MNE_SKIP("mne-cpp-test-data is missing");
    }
    const auto original = read_raw_fif(m_raw);
    MNE_VERIFY(original);
    ScanSession::Options options;
    options.output_dir = m_dir.path() / "replay";
    ScanSession session(options);
    Poller poller(session);
    auto project = Project::read(resources() / "mne_scan" / "setups" / "scan_default.mna");
    MNE_VERIFY(project);
    EngineSetup setup = project->setups.front();
    setup.sources.front().attributes["uri"] = replay_uri();
    setup.execution.max_blocks = 4;
    MNE_VERIFY(session.load_setup(setup));
    for (const char* name : {"ready_raw.fif", "restart_raw.fif"}) {
        const auto started = session.registry().invoke("recording.start", JSONObject{{"file", name}});
        MNE_VERIFY2(started, started ? "" : started.error().message.c_str());
        MNE_COMPARE(started->to_object()["first_sample"].to_integer(), std::int64_t{0});
        MNE_TRY_VERIFY_WITH_TIMEOUT(session.finished(), 20000);
        const auto recorded = read_raw_fif(options.output_dir / name);
        MNE_VERIFY(recorded);
        MNE_COMPARE(recorded->first_samp, original->first_samp);
        MNE_COMPARE(recorded->last_samp, original->first_samp + 199);
        MNE_COMPARE(recorded->info.meas_date[0], original->info.meas_date[0]);
        MNE_COMPARE(recorded->info.meas_date[1], original->info.meas_date[1]);
    }
}

//=============================================================================================================

void TestScanSession::selectsDisplayChannelsAndRejectsInvalidSources()
{
    ScanSession::Options options;
    options.output_dir = m_dir.path() / "selected";
    options.shared_displays = false;
    ScanSession session(options);
    MNE_COMPARE(session.stream_info("raw_view").error().code, EngineErrorCode::UnknownData);
    MNE_COMPARE(session.source_space("sources").error().code, EngineErrorCode::UnknownData);
    MNE_COMPARE(session.start_recording().error().code, EngineErrorCode::NotReady);
    MNE_COMPARE(session.add_marker("").error().code, EngineErrorCode::InvalidParameter);
    const auto latency = session.registry().invoke("observe.latency");
    MNE_VERIFY(latency && latency->to_object()["nodes"].to_object().empty());

    const auto project = Project::read(resources() / "mne_scan" / "setups" / "scan_default.mna");
    MNE_VERIFY(project && !project->setups.empty());
    EngineSetup setup = project->setups.front();
    auto& attributes = setup.sources.front().attributes;
    attributes = JSONObject{};
    MNE_VERIFY(!session.load_setup(setup));
    attributes["uri"] = "nosuchscheme://";
    MNE_VERIFY(!session.load_setup(setup));
    const std::string uri = "synthetic://?eeg=4&sfreq=1000&seed=7";
    attributes["uri"] = uri;
    attributes["stream"] = "absent";
    const auto missing = session.load_setup(setup);
    MNE_VERIFY(!missing && missing.error().message.find("absent") != std::string::npos);
    attributes.remove("stream");
    for (PipelineNode& node : setup.graph.nodes()) {
        if (node.op_type == "display_output") {
            node.attributes["picks"] = JSONArray{2, 0};
            node.attributes["decimation"] = 2;
        }
    }
    MNE_VERIFY2(session.load_setup(setup), dump(session).c_str());
    MNE_COMPARE(session.stream_info("absent").error().code, EngineErrorCode::UnknownData);
    const auto source = session.stream_info("source");
    const auto display = session.stream_info("raw_view");
    MNE_VERIFY(source && display);
    MNE_COMPARE((*source)["sfreq"].to_double(), 1000.0);
    MNE_COMPARE((*display)["sfreq"].to_double(), 500.0);
    const JSONArray channels = (*source)["channels"].to_array();
    const JSONArray picked = (*display)["channels"].to_array();
    const JSONArray streams = session.streams();
    MNE_VERIFY(channels.size() >= 4 && picked.size() == 2 && streams.size() == 1);
    const JSONArray names = streams[0].to_object()["names"].to_array();
    MNE_COMPARE(names.size(), std::size_t{2});
    for (std::size_t i = 0; i < 2; ++i) {
        const std::size_t index = i == 0 ? 2 : 0;
        const std::string expected = channels[index].to_object()["name"].to_std_string();
        MNE_VERIFY(!expected.empty());
        MNE_COMPARE(picked[i].to_object()["index"].to_integer(), static_cast<std::int64_t>(index));
        MNE_COMPARE(picked[i].to_object()["name"].to_std_string(), expected);
        MNE_COMPARE(names[i].to_std_string(), expected);
    }
    const auto refused = session.start_recording("bad.raw", 0.0, JSONObject{{"format", "unsupported"}});
    MNE_VERIFY(!refused && refused.error().code == EngineErrorCode::InvalidParameter);
    MNE_COMPARE(session.state(), std::string("ready"));
    MNE_VERIFY(!std::filesystem::exists(options.output_dir / "bad.raw"));

    setup.graph.remove_node("record");
    MNE_VERIFY2(session.load_setup(setup), dump(session).c_str());
    const auto unavailable = session.start_recording("missing_raw.fif");
    MNE_VERIFY(!unavailable && unavailable.error().code == EngineErrorCode::NotReady);
    MNE_COMPARE(session.state(), std::string("ready"));
    MNE_VERIFY(!std::filesystem::exists(options.output_dir / "missing_raw.fif"));
}

//=============================================================================================================

void TestScanSession::recordsDeviceSession()
{
    ScanSession::Options options;
    options.output_dir = m_dir.path() / "session";
    ScanSession session(options);
    Poller poller(session);
    MNE_VERIFY(session.load(resources() / "mne_scan" / "setups" / "scan_default.mna", {}, "synthetic://?eeg=4&fnirs=2&realtime=1&speed=2"));
    auto& registry = session.registry();
    const JSONObject params{{"format", "bids-brainvision"}, {"file", "run"}, {"subject", "12"}, {"task", "rest"}};
    const auto started = registry.invoke("recording.start", params);
    MNE_VERIFY2(started, started ? "" : started.error().message.c_str());
    MNE_COMPARE(started->to_object()["first_sample"].to_integer(), std::int64_t{0});
    MNE_VERIFY(!session.pause_recording());
    MNE_VERIFY(session.add_marker("baseline"));
    MNE_TRY_VERIFY_WITH_TIMEOUT(session.recording_status()["samples"].to_integer() > 0, 20000);
    const auto stopped = session.stop_recording();
    MNE_VERIFY2(stopped, stopped ? "" : stopped.error().message.c_str());
    const auto folder = options.output_dir / "run/sub-12/ses-01";
    MNE_VERIFY(std::filesystem::exists(folder / "eeg/sub-12_ses-01_task-rest_eeg.vhdr"));
    MNE_VERIFY(std::filesystem::exists(folder / "nirs/sub-12_ses-01_task-rest_nirs.snirf"));
    for (const char* modality : {"eeg", "nirs"}) {
        const auto events = mne::test::read_file(utf8_from_path(folder / modality / "sub-12_ses-01_task-rest_events.tsv"));
        MNE_VERIFY(events && events->contains("baseline"));
    }
    MNE_VERIFY(!registry.invoke("recording.start", params));
    MNE_VERIFY(session.stop());
}

//=============================================================================================================

void TestScanSession::recordsMarkersAndClientChanges()
{
    const std::filesystem::path output = m_dir.path() / "recording";
    ScanSession session(ScanSession::Options{.application = "mne_scan", .version = "3.0.0", .output_dir = output, .presets_file = {}, .shared_displays = true, .timing = true, .agents_act = false});
    Poller poller(session);
    MNE_VERIFY(session.load(resources() / "mne_scan" / "setups" / "scan_default.mna"));
    const auto instance = session.open_control_channel();
    MNE_VERIFY2(instance, instance ? "" : instance.error().message.c_str());
    MNE_VERIFY(std::filesystem::exists(instance->file));
    MNE_COMPARE(session.open_control_channel()->port, instance->port);
    MNE_VERIFY(session.control_server());

    const std::vector<ApplicationInstance> services = ScanClient::find_services();
    MNE_COMPARE(services.size(), std::size_t{1});
    MNE_COMPARE(services.front().setup, std::string("default"));
    MNE_COMPARE(services.front().devices, std::vector<std::string>{"source"});
    auto window = ScanClient::connect(services.front(), ScanClient::Options{.name = "window", .kind = ControlClientKind::Operator, .timeout = 5s});
    auto agent = ScanClient::connect(services.front(), ScanClient::Options{.name = "assistant", .kind = ControlClientKind::Agent, .timeout = 5s});
    MNE_VERIFY(window && agent);
    MNE_COMPARE((*agent)->instance().port, instance->port);
    std::atomic<int> appended{0};
    (*window)->set_notification_handler([&](std::string_view method, const JSONObject&) {
        if (method == "events.appended") {
            appended.fetch_add(1);
        }
    });
    MNE_VERIFY((*window)->subscribe({"events.appended", "observe.status"}));

    MNE_COMPARE((*agent)->call("scan.start").error().code, std::string("forbidden"));
    MNE_VERIFY((*window)->call("scan.start"));
    MNE_COMPARE(session.state(), std::string("running"));
    const std::filesystem::path file = output / "markers_raw.fif";
    MNE_COMPARE((*window)->call("recording.start", JSONObject{{"file", "markers_raw.fif"}})->to_object()["state"].to_std_string(), std::string("recording"));
    MNE_TRY_VERIFY_WITH_TIMEOUT((*window)->call("recording.status")->to_object()["samples"].to_integer() > 0, 20000);
    MNE_VERIFY((*window)->call("marker.add", JSONObject{{"label", "eyes closed"}, {"code", 3}}));
    MNE_COMPARE((*agent)->call("marker.add", JSONObject{{"label", "agent says"}}).error().code, std::string("forbidden"));
    MNE_VERIFY((*window)->call("control.grant"));
    MNE_VERIFY((*agent)->call("marker.add", JSONObject{{"label", "agent says"}}));
    MNE_VERIFY((*window)->call("recording.pause"));
    MNE_COMPARE(session.recording_status()["state"].to_std_string(), std::string("paused"));
    MNE_VERIFY((*window)->call("recording.resume"));

    // Observation, also for agents
    MNE_COMPARE((*agent)->call("observe.status")->to_object()["state"].to_std_string(), std::string("running"));
    MNE_VERIFY((*agent)->call("observe.events", JSONObject{{"after", 0}, {"limit", 5}})->to_object()["events"].to_array().size() <= std::size_t{5});
    MNE_VERIFY((*agent)->call("observe.alerts"));
    MNE_VERIFY((*agent)->call("observe.results"));
    MNE_COMPARE((*agent)->call("stream.list")->to_object()["streams"].to_array().size(), std::size_t{1});
    auto ring = (*agent)->attach_stream("raw_view");
    MNE_VERIFY2(ring, ring ? "" : ring.error().message.c_str());
    MNE_COMPARE((*ring)->channels(), Eigen::Index{33}); // 32 EEG channels and the trigger channel
    Eigen::MatrixXd frames;
    std::vector<std::uint64_t> samples;
    Eigen::Index read = 0; // QTRY evaluates its expression once more after the wait: count what was read
    const auto readMore = [&] {
        return read += (*ring)->read(frames, samples);
    };
    MNE_TRY_VERIFY_WITH_TIMEOUT(readMore() > 0, 10000);
    MNE_COMPARE((*agent)->attach_stream("nothing").error().code, EngineErrorCode::UnknownData);

    const CommandOutcome stopped = (*window)->call("recording.stop");
    MNE_VERIFY2(stopped, stopped ? "" : stopped.error().message.c_str());
    MNE_COMPARE(stopped->to_object()["file"].to_std_string(), file.string());
    MNE_VERIFY((*window)->call("scan.stop"));
    MNE_TRY_VERIFY_WITH_TIMEOUT(appended.load() > 5, 5000);

    // The event log keeps the client commands; the file gets only one readable annotation per marker.
    const auto changes = session.events().since(0, 0, "change");
    MNE_VERIFY(std::ranges::any_of(changes, [](const ScanEvent& event) {
        return event.data["client"]["kind"].to_string() == "agent" && event.data["method"].to_string() == "marker.add";
    }));
    MNE_VERIFY(!session.events().since(0, 0, "client").empty());
    MNE_COMPARE(session.events().since(0, 0, "marker").size(), std::size_t{2});
    // The synthetic stream has a stimulus channel: its triggers stay in the samples
    MNE_VERIFY(session.events().since(0, 0, "trigger").empty());
    FIFFStream stream(file.u16string());
    MNE_VERIFY(stream.open());
    Annotations annotations;
    fiff_int_t origin[2] = {0, 0};
    MNE_VERIFY(stream.read_annotations(stream.dirtree(), annotations, origin));
    MNE_COMPARE(std::ranges::count_if(annotations, [](const Annotation& note) { return note.description.find("marker.add") != std::string::npos; }), 1);
    MNE_VERIFY(annotated(annotations, "operator 'window': recording.pause"));
    MNE_VERIFY(annotated(annotations, "recording paused"));
    const auto raw = read_raw_fif(file);
    MNE_VERIFY(raw);
    for (const auto& marker : session.events().since(0, 0, "marker")) {
        const std::string label = marker.text == "eyes closed" ? "eyes closed (3)" : "agent says [agent 'assistant': marker.add]";
        MNE_COMPARE(std::ranges::count(annotations, label, &Annotation::description), 1);
        const auto note = std::ranges::find(annotations, label, &Annotation::description);
        MNE_VERIFY(note != annotations.end());
        MNE_COMPARE(std::llround(note->onset * raw->info.sfreq), marker.sample);
    }

    session.close_control_channel();
    session.close_control_channel();
    MNE_VERIFY(!std::filesystem::exists(instance->file));
    MNE_VERIFY(ScanClient::find_services().empty());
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
        const std::optional<std::string> original = mne::test::read_file(mne::utf8_from_path(resources() / "mne_scan" / "setups" / c.setup));
        MNE_VERIFY(original.has_value());
        std::string text = *original;
        const std::size_t at = text.find(c.from);
        MNE_VERIFY2(at != std::string::npos, c.setup.c_str());
        text.replace(at, c.from.size(), c.to);
        const std::filesystem::path setup = m_dir.path() / ("blocks_" + c.setup);
        MNE_VERIFY(mne::test::write_file(mne::utf8_from_path(setup), text));

        const std::filesystem::path output = m_dir.path() / ("blocks_" + c.setup.substr(0, c.setup.size() - 4));
        ScanSession session(ScanSession::Options{.application = "mne_scan", .version = "3.0.0", .output_dir = output, .presets_file = {}, .shared_displays = false, .timing = false, .agents_act = false});
        Poller poller(session);
        const auto loaded = session.load(setup);
        MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
        MNE_VERIFY(session.start());
        MNE_VERIFY(session.start_recording("blocks_raw.fif"));
        // Two task blocks: at 2 s and 6 s of the stream, in under 3 s
        MNE_TRY_VERIFY2_WITH_TIMEOUT(session.events().since(0, 0, "trigger").size() >= 2, dump(session).c_str(), 20000);
        MNE_VERIFY(session.stop());
        const std::vector<ScanEvent> triggers = session.events().since(0, 0, "trigger");
        for (std::size_t i = 0; i < 2; ++i) {
            const ScanEvent& task = triggers[i];
            MNE_COMPARE(task.data["code"].to_integer(), std::int64_t{3});
            MNE_COMPARE(task.data["label"].to_std_string(), std::string("task"));
            MNE_COMPARE(task.data["duration"].to_double(), 2.0);
            MNE_COMPARE(task.data["duration_samples"].to_integer(), std::llround(2.0 * c.sfreq));
            MNE_COMPARE(task.data["source"].to_std_string(), c.setup == "scan_fnirs.mna" ? std::string("fnirs") : std::string("fus"));
            // Samples of the reference source, here the stream itself
            MNE_COMPARE(task.sample, std::llround((2.0 + 4.0 * static_cast<double>(i)) * c.sfreq));
            MNE_COMPARE(task.text, std::string("Task (2 s)"));
        }
        // The recording keeps them as annotations with their length
        FIFFStream stream((output / "blocks_raw.fif").u16string());
        MNE_VERIFY(stream.open());
        Annotations annotations;
        fiff_int_t origin[2] = {0, 0};
        MNE_VERIFY(stream.read_annotations(stream.dirtree(), annotations, origin));
        const auto task = std::ranges::find_if(annotations, [](const Annotation& annotation) { return annotation.description == "task"; });
        MNE_VERIFY2(task != annotations.end(), c.setup.c_str());
        MNE_VERIFY(std::abs(task->duration - 2.0) < 1e-6);
    }
}

//=============================================================================================================

void TestScanSession::servesAWindowFromAnotherProcess()
{
#if defined(_WIN32)
    const std::filesystem::path executable = mne::test::sibling_executable("mne_scan");
#else
    const std::filesystem::path executable = mne::executable_dir() / ".." / "bin" / "mne_scan";
#endif
    if (!std::filesystem::exists(executable)) {
        MNE_SKIP("mne_scan is not built");
    }
    MNE_VERIFY(ScanClient::find_services().empty());
    const std::filesystem::path output = m_dir.path() / "service";
    auto client = ScanClient::connect_or_start(ScanClient::Options{.name = "window", .kind = ControlClientKind::Operator, .timeout = 5s}, executable,
                                               {"--output", output.string()}, 60s);
    MNE_VERIFY2(client, client ? "" : client.error().message.c_str());
    const std::int64_t pid = (*client)->instance().pid;
    MNE_VERIFY(pid != current_process_id());
    MNE_COMPARE((*client)->instance().application, std::string("mne_scan"));
    // A second window finds the same service
    auto second = ScanClient::connect_or_start(ScanClient::Options{}, executable);
    MNE_VERIFY(second);
    MNE_COMPARE((*second)->instance().pid, pid);

    const CommandOutcome loaded = (*client)->call("setup.load", JSONObject{{"file", (resources() / "mne_scan" / "setups" / "scan_default.mna").string()}});
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    MNE_VERIFY((*client)->call("scan.start"));
    // The live traces of the service, read from its shared memory without copying them over the channel
    auto ring = (*client)->attach_stream("raw_view");
    MNE_VERIFY2(ring, ring ? "" : ring.error().message.c_str());
    Eigen::MatrixXd frames;
    std::vector<std::uint64_t> samples;
    Eigen::Index read = 0;
    const auto readMore = [&] {
        return read += (*ring)->read(frames, samples);
    };
    MNE_TRY_VERIFY_WITH_TIMEOUT(readMore() > 100, 20000);
    MNE_VERIFY(std::ranges::is_sorted(samples));
    MNE_VERIFY((*client)->call("scan.stop"));
    MNE_COMPARE((*client)->channel().call("scan.status")->to_object()["state"].to_std_string(), std::string("stopped"));
    MNE_VERIFY((*client)->call("scan.quit"));
    MNE_TRY_VERIFY_WITH_TIMEOUT(!process_running(pid), 20000);
    MNE_VERIFY(ScanClient::find_services().empty());
}

//=============================================================================================================

void TestScanSession::exportsASimulatedFMRIRun()
{
    // A short TR and blocks, a small volume: the run is written into a folder of the test
    const std::filesystem::path folder = m_dir.path() / "export";
    ScanSimulatedExport::Settings settings;
    settings.repetition_time = 0.05;
    settings.task_block = 0.5;
    settings.shape = {16, 20, 8};
    settings.volumes = 4;
    // A conflicting directory must not be overwritten or mistaken for a successfully published volume.
    settings.folder = m_dir.path() / "blocked-export";
    const auto conflict = settings.folder / "bold_00001.dcm";
    MNE_VERIFY(std::filesystem::create_directories(conflict));
    const auto failed = ScanSimulatedExport::start(settings);
    MNE_VERIFY(!failed && failed.error().code == EngineErrorCode::Source);
    MNE_VERIFY(std::filesystem::is_directory(conflict));
    MNE_VERIFY(!std::filesystem::exists(settings.folder / "bold_00001.dcm.part"));

    settings.folder = folder;
    auto exported = ScanSimulatedExport::start(settings);
    MNE_VERIFY2(exported, exported ? "" : exported.error().message.c_str());
    // The first volume is there at once, as a Siemens mosaic of the slices
    MNE_COMPARE((*exported)->written(), std::uint64_t{1});
    const Expected<DICOMImage> first = read_dicom(folder / "bold_00001.dcm");
    MNE_VERIFY(first.has_value());
    MNE_VERIFY(first->is_mosaic());
    MNE_COMPARE(first->slice_count(), std::uint32_t{8});
    MNE_COMPARE(first->slice_columns(), std::uint32_t{16});
    MNE_COMPARE(first->repetition_time, 50.0);
    MNE_COMPARE(first->voxels().size(), std::size_t{16 * 20 * 8});
    // Nothing more until it runs, then a volume per TR up to the end of the run
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    MNE_COMPARE((*exported)->written(), std::uint64_t{1});
    (*exported)->resume();
    MNE_TRY_COMPARE_WITH_TIMEOUT((*exported)->written(), std::uint64_t{4}, 10000);
    (*exported)->pause();
    MNE_VERIFY(std::filesystem::exists(folder / "bold_00004.dcm"));
    MNE_VERIFY(!std::filesystem::exists(folder / "bold_00004.dcm.part"));

    // The motor cortices answer the task blocks with a delayed BOLD response, the rest of the brain does not
    MNE_VERIFY((*exported)->response(0.4) < 1e-6);
    MNE_VERIFY((*exported)->response(20.0) > 0.3);
    int active = 0;
    for (int z = 0; z < 8; ++z) {
        for (int y = 0; y < 20; ++y) {
            for (int x = 0; x < 16; ++x) {
                active += (*exported)->active(x, y, z) ? 1 : 0;
            }
        }
    }
    MNE_VERIFY(active > 0);
    MNE_VERIFY(!(*exported)->active(-1, 0, 0));
    exported->reset();
    MNE_VERIFY(std::filesystem::exists(folder)); // a folder it was given stays

    // Without a folder it makes a temporary one and removes it afterwards
    settings.folder.clear();
    auto temporary = ScanSimulatedExport::start(settings);
    MNE_VERIFY(temporary.has_value());
    const std::filesystem::path made = (*temporary)->folder();
    MNE_VERIFY(std::filesystem::exists(made / "bold_00001.dcm"));
    temporary->reset();
    MNE_VERIFY(!std::filesystem::exists(made));
}

//=============================================================================================================

void TestScanSession::refusesAnUnreadableForwardSolution()
{
    // A forward solution that cannot be read fails setup.load with its file named; the session goes on
    ScanSession session(ScanSession::Options{.application = "test_scan", .version = "3.0.0", .output_dir = m_dir.path() / "forward", .presets_file = {}, .shared_displays = true, .timing = false, .agents_act = false});
    auto project = Project::read(resources() / "mne_scan" / "setups" / "scan_dspm.mna");
    MNE_VERIFY(project.has_value());
    EngineSetup setup = project->setups.front();
    setup.sources.front().attributes["uri"] = "synthetic://?eeg=8&sfreq=1000";
    bool inverse = false;
    for (PipelineNode& node : setup.graph.nodes()) {
        if (node.op_type == "source_estimate_stream") {
            node.attributes["forward"] = "no-such-folder/missing-fwd.fif";
            inverse = true;
        }
    }
    MNE_VERIFY(inverse);
    const auto loaded = session.load_setup(setup);
    MNE_VERIFY(!loaded);
    MNE_VERIFY2(loaded.error().message.find("missing-fwd.fif") != std::string::npos, loaded.error().message.c_str());
    MNE_VERIFY(std::ranges::any_of(session.events().since(0, 0, "session"), [](const ScanEvent& event) { return event.text.find("missing-fwd.fif") != std::string::npos; }));
    const auto other = session.load(resources() / "mne_scan" / "setups" / "scan_default.mna");
    MNE_VERIFY2(other, other ? "" : other.error().message.c_str());
    MNE_COMPARE(session.state(), std::string("ready"));
}

//=============================================================================================================

void TestScanSession::letsGrantedAgentsOpenRealDevices()
{
    // mne_scan --grant-agents: the operator's grant from the start (D67); agents open simulations and real devices alike
    ScanSession session(ScanSession::Options{.application = "test_scan_granted", .version = "3.0.0", .output_dir = m_dir.path() / "granted", .presets_file = {}, .shared_displays = false, .timing = false, .agents_act = true});
    const auto instance = session.open_control_channel();
    MNE_VERIFY2(instance, instance ? "" : instance.error().message.c_str());
    auto agent = ScanClient::connect(*instance, ScanClient::Options{.name = "replay", .kind = ControlClientKind::Agent, .timeout = 5s});
    MNE_VERIFY(agent);
    const CommandOutcome synthetic = (*agent)->call("device.open", JSONObject{{"name", "eeg"}, {"uri", "synthetic://?eeg=4&sfreq=250"}});
    MNE_VERIFY2(synthetic, synthetic ? "" : synthetic.error().message.c_str());
    MNE_VERIFY((*agent)->call("device.close", JSONObject{{"name", "eeg"}}));
    const CommandOutcome simulated = (*agent)->call("digitize.connect", JSONObject{{"device", "simulated"}});
    MNE_VERIFY2(simulated, simulated ? "" : simulated.error().message.c_str());

    // A real device is opened as the operator would open it: without an amplifier the device itself answers, not the grant
    const auto reached = [](const CommandOutcome& outcome) {
        return !outcome && outcome.error().code != "forbidden" && outcome.error().code != "simulation_only";
    };
    const CommandOutcome amplifier = (*agent)->call("device.open", JSONObject{{"name", "amp"}, {"uri", "brainflow://cyton?serial_port=/no/such/port"}});
    MNE_VERIFY2(reached(amplifier), amplifier ? "opened" : (amplifier.error().code + ": " + amplifier.error().message).c_str());
    const CommandOutcome digitizer = (*agent)->call("digitize.connect", JSONObject{{"device", "polhemus:///no/such/port"}});
    MNE_VERIFY2(reached(digitizer), digitizer ? "connected" : (digitizer.error().code + ": " + digitizer.error().message).c_str());
    MNE_VERIFY(session.devices().empty());

    // A setup loads as before
    auto project = Project::read(resources() / "mne_scan" / "setups" / "scan_default.mna");
    MNE_VERIFY(project.has_value());
    EngineSetup setup = project->setups.front();
    MNE_VERIFY2(session.load_setup(setup), dump(session).c_str());
    MNE_COMPARE(session.state(), std::string("ready"));

    // Without the grant at the start agents observe
    ScanSession observed(ScanSession::Options{.application = "test_scan_observed", .version = "3.0.0", .output_dir = m_dir.path() / "observed", .presets_file = {}, .shared_displays = false, .timing = false, .agents_act = false});
    const auto other = observed.open_control_channel();
    MNE_VERIFY(other);
    auto observer = ScanClient::connect(*other, ScanClient::Options{.name = "agent", .kind = ControlClientKind::Agent, .timeout = 5s});
    MNE_VERIFY(observer);
    MNE_COMPARE((*observer)->call("device.open", JSONObject{{"name", "eeg"}, {"uri", "synthetic://?eeg=4"}}).error().code, std::string("forbidden"));

    // The grant the operator remembered for the application (D67): a new session starts with agents acting, but never
    // stimulating (measuring impedances drives a test current) and never changing their own rights
    MNE_VERIFY(write_remembered_grant(user_settings_file(), "test_scan_remembered", true).has_value());
    ScanSession remembered(ScanSession::Options{.application = "test_scan_remembered", .version = "3.0.0", .output_dir = m_dir.path() / "remembered", .presets_file = {}, .shared_displays = false, .timing = false, .agents_act = false});
    const auto third = remembered.open_control_channel();
    MNE_VERIFY(third);
    auto actor = ScanClient::connect(*third, ScanClient::Options{.name = "agent", .kind = ControlClientKind::Agent, .timeout = 5s});
    MNE_VERIFY(actor);
    MNE_COMPARE((*actor)->call("scan.status")->to_object()["agent_grant"]["level"].to_std_string(), std::string("remembered"));
    MNE_VERIFY((*actor)->call("device.open", JSONObject{{"name", "eeg"}, {"uri", "synthetic://?eeg=4"}}));
    const CommandOutcome stimulation = (*actor)->call("device.impedances", JSONObject{{"name", "eeg"}});
    MNE_VERIFY2(!stimulation && stimulation.error().code == "forbidden" && stimulation.error().message.contains("remembered grant never covers"),
                stimulation ? "measured" : stimulation.error().message.c_str());
    MNE_COMPARE((*actor)->call("control.grant", JSONObject{{"always", false}}).error().code, std::string("forbidden"));
    MNE_VERIFY(write_remembered_grant(user_settings_file(), "test_scan_remembered", false).has_value());
}

//=============================================================================================================

void TestScanSession::loadsTheHeadPositionExample()
{
    // The example of the head-position layout: the cHPI recording of the test data, its coils fitted on the raw data
    if (!std::filesystem::exists(resources() / "data" / "mne-cpp-test-data" / "MEG" / "sample" / "test_hpiFit_raw.fif")) {
        MNE_SKIP("mne-cpp-test-data is missing");
    }
    ScanSession session(ScanSession::Options{.application = "test_scan", .version = "3.0.0", .output_dir = m_dir.path() / "hpi", .presets_file = {}, .shared_displays = true, .timing = false, .agents_act = false});
    const auto loaded = session.load(resources() / "mne_scan" / "setups" / "scan_hpi.mna");
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    MNE_COMPARE(session.state(), std::string("ready"));
    MNE_VERIFY(session.registry().find("pipeline/hpi/coil_frequencies"));
    MNE_VERIFY(session.registry().find("pipeline/hpi/results/head_position"));
    MNE_VERIFY(session.registry().find("pipeline/filter/l_freq"));
}

//=============================================================================================================

void TestScanSession::runsRealTimeFMRIFromTheSimulatedExport()
{
    // The rt-fMRI setup out of the box: its folder watch reads the export the session starts for it
    ScanSession session(ScanSession::Options{.application = "test_scan", .version = "3.0.0", .output_dir = m_dir.path() / "rtfmri", .presets_file = {}, .shared_displays = true, .timing = false, .agents_act = false});
    const std::filesystem::path project = resources() / "mne_scan" / "setups" / "scan_rtfmri.mna";
    auto setup = Project::read(project);
    MNE_VERIFY(setup.has_value());
    EngineSetup fast = setup->setups.front();
    // A faster TR and a smaller volume for the test
    JSONObject& attributes = fast.sources.front().attributes;
    JSONObject simulated = attributes["simulated_export"].to_object();
    simulated["repetition_time"] = 0.1;
    simulated["shape"] = JSONArray{16, 16, 6};
    simulated["volumes"] = 6;
    attributes["simulated_export"] = simulated;
    const auto loaded = session.load_setup(fast);
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    const CommandOutcome info = session.registry().invoke("stream.info", JSONObject{{"node", "volume_view"}});
    MNE_VERIFY(info);
    MNE_COMPARE(info->to_object()["geometry"]["kind"].to_std_string(), std::string("volume"));
    MNE_COMPARE(info->to_object()["channels"].to_array().size(), std::size_t{16 * 16 * 6});
    MNE_VERIFY(session.start());
    MNE_TRY_VERIFY_WITH_TIMEOUT(session.status()["run"]["samples"].to_integer() >= 4, 20000);
    MNE_VERIFY(session.stop());
    MNE_VERIFY(session.run_error().empty());
}

//=============================================================================================================

void TestScanSession::measuresTheImpedancesOfADevice()
{
    ScanSession session(ScanSession::Options{});
    MNE_COMPARE(session.measure_impedances("").error().code, EngineErrorCode::UnknownData); // no device is open
    MNE_VERIFY(session.open_device("amp", "synthetic://?eeg=4&meg=2&realtime=0&seed=7"));
    MNE_COMPARE(session.measure_impedances("other").error().code, EngineErrorCode::UnknownData);
    // The first open device by default; one electrode per EEG channel (MEG has none), named as the stream's channels,
    // in the range the synthetic device seeds wet EEG electrodes with (2 to 20 kOhm)
    const auto measured = session.measure_impedances("");
    MNE_VERIFY2(measured, measured ? "" : measured.error().message.c_str());
    MNE_COMPARE((*measured)["device"].to_std_string(), std::string("amp"));
    const JSONArray electrodes = (*measured)["electrodes"].to_array();
    MNE_COMPARE(electrodes.size(), std::size_t{4});
    for (std::size_t i = 0; i < electrodes.size(); ++i) {
        MNE_COMPARE(electrodes[i]["name"].to_std_string(), std::format("EEG {:03}", i + 1));
        const double ohms = electrodes[i]["ohms"].to_double();
        MNE_VERIFY2(ohms >= 2e3 && ohms <= 20e3, std::format("{} ohm", ohms).c_str());
    }
    // The command answers the same, seeded measurement and logs it
    const CommandOutcome command = session.registry().invoke("device.impedances", JSONObject{{"name", "amp"}});
    MNE_VERIFY(command);
    const JSONArray again = command->to_object()["electrodes"].to_array();
    MNE_COMPARE(again.size(), electrodes.size());
    for (std::size_t i = 0; i < electrodes.size(); ++i) {
        MNE_COMPARE(again[i]["ohms"].to_double(), electrodes[i]["ohms"].to_double());
    }
    MNE_VERIFY(std::ranges::any_of(session.events().since(0), [](const ScanEvent& event) { return event.text.starts_with("Impedances of 'amp' measured: 4 electrodes"); }));
    // A device that cannot measure them says so
    MNE_VERIFY(session.open_preset("brainamp", JSONObject{{"simulate", true}}));
    const auto refused = session.measure_impedances("brainamp");
    MNE_VERIFY(!refused);
    MNE_COMPARE(refused.error().code, EngineErrorCode::Source);
    MNE_VERIFY2(refused.error().message.find("cannot measure impedances") != std::string::npos, refused.error().message.c_str());
}

MNE_TEST_MAIN(TestScanSession, MNE_TEST(readsAndExpandsPresets), MNE_TEST(opensPresetsThroughMneAcq), MNE_TEST(keepsAnEventLog), MNE_TEST(runsTheAuditorySetup), MNE_TEST(savesSetupsWithTheirWorkspace), MNE_TEST(recordsMarkersAndClientChanges), MNE_TEST(recordsReplayFromTheFirstBlock), MNE_TEST(selectsDisplayChannelsAndRejectsInvalidSources), MNE_TEST(recordsDeviceSession), MNE_TEST(logsTheTaskBlocksOfStreamsWithoutAStimulusChannel), MNE_TEST(servesAWindowFromAnotherProcess), MNE_TEST(exportsASimulatedFMRIRun), MNE_TEST(runsRealTimeFMRIFromTheSimulatedExport), MNE_TEST(refusesAnUnreadableForwardSolution), MNE_TEST(letsGrantedAgentsOpenRealDevices), MNE_TEST(loadsTheHeadPositionExample), MNE_TEST(measuresTheImpedancesOfADevice))
