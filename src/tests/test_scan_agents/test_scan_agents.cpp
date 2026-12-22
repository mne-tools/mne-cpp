//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_scan_agents.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests what agents may do in MNE Scan (D67): the precedence of the administrator's policy, the consent
 *           switch, the remembered and the session grant; recording below the operator's folder, never over a file,
 *           with the disk checked before and during it and every file logged; stimulation protocols the operator
 *           confirms with limits; the operator's decisions refused to agents. Devices are simulated.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "scan_agent_safety.h"
#include "scan_client.h"
#include "scan_session.h"
#include <mne/base/process.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/raw.h>
#include <mne/engine/agent_grant.h>
#include <mne/engine/control_channel.h>
#include <mne/engine/user_settings.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/mna/project.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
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

/** @return The code of a refused call; empty if it succeeded. */
std::string code_of(const CommandOutcome& outcome)
{
    return outcome ? std::string() : outcome.error().code;
}

/** @return The events of a kind as JSON. */
std::vector<JSONObject> events_of(ScanSession& session, std::string_view kind)
{
    std::vector<JSONObject> found;
    for (const ScanEvent& event : session.events().since(0, 0, kind)) {
        found.push_back(event.to_json());
    }
    return found;
}

/** Leaves the policy, the consent switch and the remembered grant of an application as they were, however a check ends. */
class GrantReset
{
public:
    explicit GrantReset(std::string application)
    : m_application(std::move(application))
    {
    }

    ~GrantReset()
    {
        static_cast<void>(mne::test::unset_environment("MNE_CPP_POLICY"));
        static_cast<void>(write_setting(user_settings_file(), "agents", "allowed", JSONValue(nullptr)));
        static_cast<void>(write_remembered_grant(user_settings_file(), m_application, false));
    }

    GrantReset(const GrantReset&) = delete;
    GrantReset& operator=(const GrantReset&) = delete;
    GrantReset(GrantReset&&) = delete;
    GrantReset& operator=(GrantReset&&) = delete;

private:
    std::string m_application;
};

/** Writes a file. */
void write_file(const std::filesystem::path& file, std::string_view text)
{
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out << text;
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests the rules for agents in MNE Scan.
 */
class TestScanAgents
{
public:
    void initTestCase();
    void budgetsTheDisk();
    void keepsWritesBelowTheFolder();
    void choosesNewNamesAndHashesFiles();
    void limitsAStimulationProtocol();
    void appliesThePrecedenceOfTheGrants();
    void refusesTheOperatorsDecisionsToAgents();
    void recordsForAgentsBelowTheFolder();
    void stopsARecordingBeforeTheDiskIsFull();
    void stimulatesWithinTheConfirmedLimits();
    void gatesWhatStimulatesAlready();
    void cleanupTestCase();

private:
    [[nodiscard]] std::filesystem::path resources() const;
    [[nodiscard]] std::filesystem::path default_setup() const;

    mne::TemporaryDirectory m_dir;
    mne::TemporaryDirectory m_settings;
};

//=============================================================================================================

std::filesystem::path TestScanAgents::resources() const
{
    return mne::executable_dir() / ".." / "resources";
}

//=============================================================================================================

std::filesystem::path TestScanAgents::default_setup() const
{
    return resources() / "mne_scan" / "setups" / "scan_default.mna";
}

//=============================================================================================================

void TestScanAgents::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    MNE_VERIFY(m_settings.is_valid());
    static_cast<void>(mne::test::set_environment("MNE_CPP_SETTINGS_DIR", mne::utf8_from_path(m_settings.path())));
    static_cast<void>(mne::test::unset_environment("MNE_CPP_POLICY"));
}

//=============================================================================================================

void TestScanAgents::cleanupTestCase()
{
    static_cast<void>(mne::test::unset_environment("MNE_CPP_POLICY"));
}

//=============================================================================================================

void TestScanAgents::budgetsTheDisk()
{
    // The reserve is 64 MiB or 30 s of data, the larger; the time left counts down to it
    constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    const double rate = 1.0 * static_cast<double>(kMiB); // 1 MiB/s
    const ScanDiskBudget ok = scan_disk_budget(64 * kMiB + 1000 * kMiB, rate);
    MNE_COMPARE(ok.reserve_bytes, 64 * kMiB);
    MNE_COMPARE(ok.state, std::string("ok"));
    MNE_VERIFY(std::abs(ok.seconds_left.value() - 1000.0) < 1e-9);
    const ScanDiskBudget fast = scan_disk_budget(10000 * kMiB, 4.0 * rate);
    MNE_COMPARE(fast.reserve_bytes, 120 * kMiB); // 30 s at 4 MiB/s
    MNE_COMPARE(scan_disk_budget(64 * kMiB + 299 * kMiB, rate).state, std::string("low"));
    MNE_COMPARE(scan_disk_budget(64 * kMiB, rate).state, std::string("full"));
    MNE_COMPARE(scan_disk_budget(std::nullopt, rate).state, std::string("unknown"));
    MNE_COMPARE(scan_disk_budget(1000 * kMiB, 0.0).state, std::string("ok"));

    // A stated duration needs its data with a margin of 25 % and the reserve
    MNE_COMPARE(scan_bytes_needed(ok, 100.0), 64 * kMiB + 125 * kMiB);
    MNE_VERIFY(!scan_check_disk(ok, 100.0));
    MNE_VERIFY(!scan_check_disk(ok, 800.0));                              // 1000 MiB hold 800 s with the margin
    const std::optional<CommandError> tight = scan_check_disk(ok, 801.0); // but not 801 s
    MNE_VERIFY(tight.has_value());
    MNE_COMPARE(tight->code, std::string("disk_space"));
    MNE_VERIFY2(tight->message.contains("800 s"), tight->message.c_str());
    MNE_VERIFY(tight->hint.contains("duration_s"));
    MNE_VERIFY(!scan_check_disk(scan_disk_budget(std::nullopt, rate), 1e9)); // unknown space refuses nothing
}

//=============================================================================================================

void TestScanAgents::keepsWritesBelowTheFolder()
{
    const std::filesystem::path folder = m_dir.path() / "records";
    std::filesystem::create_directories(folder / "sub-01");
    MNE_VERIFY(scan_path_inside(folder, folder / "a_raw.fif"));
    MNE_VERIFY(scan_path_inside(folder, folder / "sub-01" / "a_raw.fif"));
    MNE_VERIFY(scan_path_inside(folder, folder / "new" / "deeper" / "a_raw.fif")); // not created yet
    MNE_VERIFY(!scan_path_inside(folder, folder));                                 // the folder itself is no file in it
    MNE_VERIFY(!scan_path_inside(folder, folder / ".." / "a_raw.fif"));
    MNE_VERIFY(!scan_path_inside(folder, folder / "sub-01" / ".." / ".." / "a_raw.fif"));
    MNE_VERIFY(!scan_path_inside(folder, m_dir.path() / "records-other" / "a_raw.fif")); // a name that begins alike
    MNE_VERIFY(!scan_path_inside(folder, "/etc/passwd"));
    MNE_VERIFY(!scan_path_inside({}, folder / "a_raw.fif"));
#if !defined(_WIN32)
    // A link inside that leads outside is outside
    std::error_code error;
    std::filesystem::create_directory_symlink(m_dir.path(), folder / "escape", error);
    if (!error) {
        MNE_VERIFY(!scan_path_inside(folder, folder / "escape" / "a_raw.fif"));
    }
#endif
}

//=============================================================================================================

void TestScanAgents::choosesNewNamesAndHashesFiles()
{
    const std::filesystem::path folder = m_dir.path() / "names";
    const std::filesystem::path raw = folder / "sub-01_raw.fif";
    MNE_COMPARE(scan_unused_file(raw), raw);
    write_file(raw, "x");
    MNE_COMPARE(scan_unused_file(raw), folder / "sub-01_2_raw.fif");
    write_file(folder / "sub-01_2-dig.fif", "x"); // the digitization beside the second name is taken too
    MNE_COMPARE(scan_unused_file(raw), folder / "sub-01_3_raw.fif");
    write_file(folder / "notes.txt", "x");
    MNE_COMPARE(scan_unused_file(folder / "notes.txt"), folder / "notes_2.txt");
    MNE_COMPARE(scan_digitization_file(raw), folder / "sub-01-dig.fif");
    // SHA-256 of "abc" (FIPS 180-2, appendix B.1)
    write_file(folder / "abc.txt", "abc");
    MNE_COMPARE(scan_file_sha256(folder / "abc.txt"), std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    MNE_COMPARE(scan_file_sha256(folder / "none.txt"), std::string());
}

//=============================================================================================================

void TestScanAgents::limitsAStimulationProtocol()
{
    using Clock = ScanStimulation::Clock;
    ScanStimulation stimulation;
    const JSONObject agent{{"kind", "agent"}, {"name", "planner"}};
    const JSONObject operatorClient{{"kind", "operator"}, {"name", "window"}};
    MNE_COMPARE(stimulation.check(1.0, 1.0, 1.0)->code, std::string("no_protocol"));
    MNE_COMPARE(stimulation.confirm(ScanStimulationLimits{.max_rate_hz = 1, .max_duration_s = 1, .max_intensity = 1}, operatorClient)->code, std::string("not_proposed"));
    MNE_COMPARE(ScanStimulationProtocol::from_json(JSONObject{{"name", "x"}, {"rate_hz", 0}}).error().code, std::string("invalid_params"));
    MNE_COMPARE(ScanStimulationProtocol::from_json(JSONObject{{"rate_hz", 1}, {"duration_s", 1}, {"intensity", 1}}).error().code, std::string("invalid_params"));
    MNE_COMPARE(ScanStimulationLimits::from_json(JSONObject{{"max_rate_hz", 5}, {"max_duration_s", 5}}).error().code, std::string("invalid_params"));

    auto protocol = ScanStimulationProtocol::from_json(JSONObject{{"name", "5 Hz train"}, {"rate_hz", 5}, {"duration_s", 2}, {"intensity", 1.5}});
    MNE_VERIFY(protocol.has_value());
    MNE_COMPARE(protocol->target, std::string("simulated"));
    MNE_COMPARE(protocol->to_json()["stimuli"].to_integer(), std::int64_t{10});
    MNE_VERIFY(!stimulation.propose(*protocol, agent));
    MNE_COMPARE(stimulation.check(5.0, 2.0, 1.5)->code, std::string("no_protocol")); // proposed, not confirmed
    MNE_VERIFY(!stimulation.confirm(ScanStimulationLimits{.max_rate_hz = 5, .max_duration_s = 3, .max_intensity = 2}, operatorClient));

    // Above every limit, with what is allowed in the hint
    const std::optional<CommandError> above = stimulation.check(6.0, 4.0, 2.5);
    MNE_VERIFY(above.has_value());
    MNE_COMPARE(above->code, std::string("limit_exceeded"));
    MNE_VERIFY2(above->message.contains("6 Hz") && above->message.contains("2.5 mA") && above->message.contains("4 s"), above->message.c_str());
    MNE_VERIFY2(above->hint.contains("5 Hz") && above->hint.contains("3 s left"), above->hint.c_str());
    MNE_VERIFY(!stimulation.check(5.0, 3.0, 2.0)); // the limits themselves are allowed

    // A run delivers its stimuli at k / rate: 10 in 2 s at 5 Hz, none twice
    const Clock::time_point start = Clock::now();
    MNE_VERIFY(!stimulation.start(5.0, 2.0, 1.5, agent, start));
    MNE_COMPARE(stimulation.state(), ScanStimulation::State::Running);
    MNE_COMPARE(stimulation.start(5.0, 1.0, 1.0, agent, start)->code, std::string("busy"));
    MNE_COMPARE(stimulation.propose(*protocol, agent)->code, std::string("busy"));
    MNE_COMPARE(stimulation.due(start).size(), std::size_t{1}); // the first at once
    MNE_COMPARE(stimulation.due(start + 590ms).size(), std::size_t{2});
    MNE_COMPARE(stimulation.due(start + 590ms).size(), std::size_t{0});
    const std::vector<ScanStimulation::Stimulus> rest = stimulation.due(start + 5s);
    MNE_COMPARE(rest.size(), std::size_t{7});
    MNE_COMPARE(rest.back().index, std::uint64_t{10});
    MNE_VERIFY(std::abs(rest.back().at_s - 1.8) < 1e-12);
    MNE_COMPARE(rest.back().intensity, 1.5);
    MNE_VERIFY(stimulation.finished());
    MNE_VERIFY(!stimulation.finished());
    MNE_COMPARE(stimulation.state(), ScanStimulation::State::Confirmed);

    // The total duration counts every run: 1 s is left of 3 s, and a stop counts the time it ran
    MNE_COMPARE(stimulation.used_seconds(start + 5s), 2.0);
    MNE_COMPARE(stimulation.check(5.0, 1.5, 1.0)->code, std::string("limit_exceeded"));
    const Clock::time_point second = Clock::now();
    MNE_VERIFY(!stimulation.start(2.0, 1.0, 1.0, operatorClient, second));
    MNE_VERIFY(stimulation.stop(second + 400ms));
    MNE_VERIFY(!stimulation.stop(second + 500ms));
    MNE_VERIFY(std::abs(stimulation.used_seconds(second) - 2.4) < 1e-9);
    const JSONObject json = stimulation.to_json(second);
    MNE_COMPARE(json["state"].to_std_string(), std::string("confirmed"));
    MNE_VERIFY(std::abs(json["remaining_s"].to_double() - 0.6) < 1e-9);
    MNE_COMPARE(json["proposed_by"]["name"].to_std_string(), std::string("planner"));
    MNE_COMPARE(json["confirmed_by"]["name"].to_std_string(), std::string("window"));

    // A new proposal needs a new confirmation; declining drops it
    MNE_VERIFY(!stimulation.propose(*protocol, agent));
    MNE_COMPARE(stimulation.check(1.0, 1.0, 1.0)->code, std::string("no_protocol"));
    MNE_VERIFY(stimulation.reject());
    MNE_COMPARE(stimulation.state(), ScanStimulation::State::None);
    MNE_VERIFY(!stimulation.reject());
}

//=============================================================================================================

void TestScanAgents::appliesThePrecedenceOfTheGrants()
{
    // Each case a new service: what an agent may configure and stimulate, first that decides: the policy, the
    // consent switch, the remembered grant, the session grant; stimulation is never remembered
    const std::filesystem::path policy = m_dir.path() / "policy.json";
    struct Case
    {
        std::string name;
        bool policy_refuses = false;
        bool switch_refuses = false;
        bool remembered = false;
        bool session = false;
        std::string level;
        bool configures = false;
        bool stimulates = false;
    };
    const std::vector<Case> cases = {
        {.name = "nothing", .policy_refuses = false, .switch_refuses = false, .remembered = false, .session = false, .level = "observe", .configures = false, .stimulates = false},
        {.name = "remembered", .policy_refuses = false, .switch_refuses = false, .remembered = true, .session = false, .level = "remembered", .configures = true, .stimulates = false},
        {.name = "session", .policy_refuses = false, .switch_refuses = false, .remembered = false, .session = true, .level = "session", .configures = true, .stimulates = true},
        {.name = "both", .policy_refuses = false, .switch_refuses = false, .remembered = true, .session = true, .level = "session", .configures = true, .stimulates = true},
        {.name = "switch", .policy_refuses = false, .switch_refuses = true, .remembered = true, .session = true, .level = "refused", .configures = false, .stimulates = false},
        {.name = "policy", .policy_refuses = true, .switch_refuses = false, .remembered = true, .session = true, .level = "refused", .configures = false, .stimulates = false},
    };
    for (const Case& c : cases) {
        const std::string application = "test_scan_grant_" + c.name;
        const GrantReset reset(application);
        if (c.policy_refuses) {
            write_file(policy, R"({"agents": {"allowed": false}})");
            MNE_VERIFY(mne::test::set_environment("MNE_CPP_POLICY", mne::utf8_from_path(policy)));
        }
        MNE_VERIFY(write_setting(user_settings_file(), "agents", "allowed", c.switch_refuses ? JSONValue(false) : JSONValue(nullptr)).has_value());
        MNE_VERIFY(write_remembered_grant(user_settings_file(), application, c.remembered).has_value());
        ScanSession session(ScanSession::Options{.application = application,
                                                 .version = "3.0.0",
                                                 .output_dir = m_dir.path() / application,
                                                 .presets_file = {},
                                                 .shared_displays = false,
                                                 .timing = false,
                                                 .agents_act = c.session});
        Poller poller(session);
        const auto instance = session.open_control_channel();
        MNE_VERIFY2(instance, c.name.c_str());
        auto agent = ScanClient::connect(*instance, ScanClient::Options{.name = "agent", .kind = ControlClientKind::Agent, .timeout = 5s});
        auto window = ScanClient::connect(*instance, ScanClient::Options{.name = "window", .kind = ControlClientKind::Operator, .timeout = 5s});
        MNE_VERIFY(agent && window);
        MNE_COMPARE(std::string(agent_grant_level_name(session.agent_grant().level())), c.level);
        // Observing is always allowed once agents are allowed at all
        MNE_COMPARE(code_of((*agent)->call("stimulation.status")), std::string(c.level == "refused" ? "forbidden" : ""));
        MNE_COMPARE(code_of((*agent)->call("recording.disk")), std::string(c.level == "refused" ? "forbidden" : ""));
        const CommandOutcome configured = (*agent)->call("device.open", JSONObject{{"name", "eeg"}, {"uri", "synthetic://?eeg=4&sfreq=250"}});
        MNE_VERIFY2(configured.has_value() == c.configures, (c.name + ": " + code_of(configured)).c_str());
        // The operator proposes and confirms a protocol, so only the grant decides whether the agent stimulates
        MNE_VERIFY((*window)->call("stimulation.propose", JSONObject{{"name", "train"}, {"rate_hz", 2}, {"duration_s", 0.5}, {"intensity", 1}}));
        MNE_VERIFY((*window)->call("stimulation.confirm", JSONObject{{"max_rate_hz", 2}, {"max_duration_s", 5}, {"max_intensity", 1}}));
        const CommandOutcome stimulated = (*agent)->call("stimulation.start");
        MNE_VERIFY2(stimulated.has_value() == c.stimulates, (c.name + ": " + code_of(stimulated) + " " + (stimulated ? "" : stimulated.error().message)).c_str());
        if (!stimulated) {
            MNE_COMPARE(stimulated.error().code, std::string("forbidden"));
            MNE_VERIFY2(!c.remembered || c.level != "remembered" || stimulated.error().message.contains("remembered grant never covers"), stimulated.error().message.c_str());
        }
        // The operator revokes for this session: a remembered grant is suspended, observing stays
        if (c.level == "remembered" || c.level == "session") {
            MNE_VERIFY((*window)->call("control.revoke"));
            MNE_COMPARE(code_of((*agent)->call("device.close", JSONObject{{"name", "eeg"}})), std::string("forbidden"));
            MNE_VERIFY((*agent)->call("stimulation.status"));
        }
    }
}

//=============================================================================================================

void TestScanAgents::refusesTheOperatorsDecisionsToAgents()
{
    // With the grant of the session too: the folder, the protocol and its limits, and the grant itself are the operator's
    ScanSession session(ScanSession::Options{.application = "test_scan_decisions",
                                             .version = "3.0.0",
                                             .output_dir = m_dir.path() / "decisions",
                                             .presets_file = {},
                                             .shared_displays = false,
                                             .timing = false,
                                             .agents_act = true});
    Poller poller(session);
    const auto instance = session.open_control_channel();
    MNE_VERIFY(instance);
    auto agent = ScanClient::connect(*instance, ScanClient::Options{.name = "agent", .kind = ControlClientKind::Agent, .timeout = 5s});
    auto window = ScanClient::connect(*instance, ScanClient::Options{.name = "window", .kind = ControlClientKind::Operator, .timeout = 5s});
    MNE_VERIFY(agent && window);
    MNE_VERIFY((*agent)->call("stimulation.propose", JSONObject{{"name", "train"}, {"rate_hz", 2}, {"duration_s", 1}, {"intensity", 1}}));
    for (const auto& [method, params] : std::vector<std::pair<std::string, JSONObject>>{
             {"recording.folder.set", JSONObject{{"folder", mne::utf8_from_path(m_dir.path() / "elsewhere")}}},
             {"stimulation.confirm", JSONObject{{"max_rate_hz", 100}, {"max_duration_s", 100}, {"max_intensity", 100}}},
             {"stimulation.reject", JSONObject()},
             {"control.grant", JSONObject{{"always", true}}},
             {"control.remember", JSONObject{{"always", true}}}}) {
        const CommandOutcome refused = (*agent)->call(method, params);
        MNE_VERIFY2(!refused && refused.error().code == "forbidden" && !refused.error().hint.empty(), method.c_str());
    }
    MNE_COMPARE(session.recording_folder(), (m_dir.path() / "decisions").lexically_normal());
    MNE_COMPARE((*agent)->call("stimulation.status")->to_object()["state"].to_std_string(), std::string("proposed"));
    // Every rule's state is readable by the agent: the folder, whether it may record, the disk, the protocol
    const JSONObject disk = (*agent)->call("recording.disk", JSONObject{{"duration_s", 60}})->to_object();
    MNE_COMPARE(disk["folder"].to_std_string(), mne::utf8_from_path((m_dir.path() / "decisions").lexically_normal()));
    MNE_VERIFY(disk["free_bytes"].is_number());
    MNE_VERIFY(!disk["may_record"].to_bool(true)); // no setup with a recording_output yet
    MNE_VERIFY2(disk["why_not"].to_std_string().contains("recording_output"), disk["why_not"].to_std_string().c_str());
    MNE_COMPARE((*agent)->call("scan.status")->to_object()["agents"]["stimulation"]["protocol"]["name"].to_std_string(), std::string("train"));
    // The operator sets the folder; it is kept for the next service
    const std::filesystem::path chosen = m_dir.path() / "chosen";
    MNE_VERIFY((*window)->call("recording.folder.set", JSONObject{{"folder", mne::utf8_from_path(chosen)}}));
    MNE_COMPARE(session.recording_folder(), chosen.lexically_normal());
    MNE_VERIFY(std::filesystem::is_directory(chosen));
    MNE_COMPARE(read_setting(user_settings_file(), "mne_scan", "recording_folder")->to_std_string(), mne::utf8_from_path(chosen.lexically_normal()));
    MNE_COMPARE(code_of((*window)->call("recording.folder.set", JSONObject{{"folder", "relative/folder"}})), std::string("invalid_parameter"));
    ScanSession next(ScanSession::Options{.application = "test_scan_decisions", .version = "3.0.0", .output_dir = {}, .presets_file = {}, .shared_displays = false, .timing = false, .agents_act = false});
    MNE_COMPARE(next.recording_folder(), chosen.lexically_normal());
    MNE_VERIFY(write_setting(user_settings_file(), "mne_scan", "recording_folder", JSONValue(nullptr)).has_value());
}

//=============================================================================================================

void TestScanAgents::recordsForAgentsBelowTheFolder()
{
    const std::filesystem::path folder = m_dir.path() / "agent_records";
    ScanSession session(ScanSession::Options{.application = "test_scan_records", .version = "3.0.0", .output_dir = folder, .presets_file = {}, .shared_displays = false, .timing = false, .agents_act = true});
    Poller poller(session);
    const auto instance = session.open_control_channel();
    MNE_VERIFY(instance);
    auto agent = ScanClient::connect(*instance, ScanClient::Options{.name = "recorder", .kind = ControlClientKind::Agent, .timeout = 5s});
    MNE_VERIFY(agent);
    MNE_VERIFY((*agent)->call("setup.load", JSONObject{{"file", mne::utf8_from_path(default_setup())}}));
    MNE_VERIFY((*agent)->call("recording.disk")->to_object()["may_record"].to_bool());
    MNE_VERIFY((*agent)->call("scan.start"));

    // Outside the folder, and over a file, is refused with a hint, and nothing records
    for (const std::string& outside : {mne::utf8_from_path(m_dir.path() / "outside_raw.fif"), std::string("../outside_raw.fif"), std::string("sub/../../outside_raw.fif")}) {
        const CommandOutcome refused = (*agent)->call("recording.start", JSONObject{{"file", outside}, {"duration_s", 10}});
        MNE_VERIFY2(code_of(refused) == "outside_recording_folder", outside.c_str());
        MNE_VERIFY(refused.error().hint.contains(mne::utf8_from_path(folder.lexically_normal())));
    }
    write_file(folder / "taken_raw.fif", "earlier recording");
    const CommandOutcome taken = (*agent)->call("recording.start", JSONObject{{"file", "taken_raw.fif"}, {"duration_s", 10}});
    MNE_COMPARE(code_of(taken), std::string("file_exists"));
    MNE_VERIFY(taken.error().hint.contains("another name"));
    MNE_COMPARE(mne::read_text_file(folder / "taken_raw.fif").value_or(""), std::string("earlier recording"));
    // The disk must hold the stated duration
    session.set_free_space_probe([](const std::filesystem::path&) { return std::optional<std::uint64_t>(70ULL * 1024ULL * 1024ULL); });
    const CommandOutcome full = (*agent)->call("recording.start", JSONObject{{"file", "long_raw.fif"}, {"duration_s", 3600}});
    MNE_COMPARE(code_of(full), std::string("disk_space"));
    MNE_COMPARE(session.recording_status()["state"].to_std_string(), std::string("idle"));
    session.set_free_space_probe(nullptr);

    // A name the agent leaves out is chosen anew and said; the banner of the window sees the agent's recording
    const CommandOutcome started = (*agent)->call("recording.start", JSONObject{{"duration_s", 5}});
    MNE_VERIFY2(started, code_of(started).c_str());
    MNE_VERIFY((*started)["chosen"].to_bool());
    MNE_VERIFY((*started)["disk"]["fits"].to_bool());
    MNE_VERIFY((*started)["disk"]["rate_bytes_per_s"].to_double() >= 32.0 * 1000.0 * 4.0); // 32 EEG channels at 1 kHz, 4 bytes a sample
    const std::filesystem::path file = mne::path_from_utf8((*started)["file"].to_std_string());
    MNE_VERIFY(scan_path_inside(folder, file));
    const JSONObject agents = session.status()["agents"].to_object();
    MNE_COMPARE(agents["recording"]["by"]["name"].to_std_string(), std::string("recorder"));
    MNE_COMPARE(agents["recording"]["file"].to_std_string(), mne::utf8_from_path(file));
    MNE_TRY_VERIFY_WITH_TIMEOUT(session.recording_status()["samples"].to_integer(0) > 500, 10000);
    MNE_VERIFY((*agent)->call("recording.stop"));
    MNE_VERIFY(session.status()["agents"]["recording"].is_null());

    // The protocol has the file: who, when, what, size and the hash of the closed file
    const std::vector<JSONObject> files = events_of(session, "file");
    MNE_VERIFY(std::ranges::any_of(files, [](const JSONObject& event) { return event["data"]["state"].to_string() == "open"; }));
    const auto logged = std::ranges::find_if(files, [](const JSONObject& event) { return event["data"]["state"].to_string() == "closed"; });
    MNE_VERIFY(logged != files.end());
    const JSONObject data = (*logged)["data"].to_object();
    MNE_COMPARE(data["by"]["name"].to_std_string(), std::string("recorder"));
    MNE_COMPARE(data["by"]["kind"].to_std_string(), std::string("agent"));
    MNE_COMPARE(data["file"].to_std_string(), mne::utf8_from_path(file));
    MNE_COMPARE(data["kind"].to_std_string(), std::string("recording"));
    MNE_COMPARE(data["bytes"].to_integer(), static_cast<std::int64_t>(std::filesystem::file_size(file)));
    MNE_COMPARE(data["sha256"].to_std_string(), scan_file_sha256(file));
    MNE_VERIFY(!data["started"].to_std_string().empty() && !data["closed"].to_std_string().empty());
    MNE_VERIFY(read_raw_fif(file).has_value());

    // A project an agent saves lies in the folder, never over a file, and is logged too
    MNE_COMPARE(code_of((*agent)->call("setup.save")), std::string("no_file"));
    MNE_COMPARE(code_of((*agent)->call("setup.save", JSONObject{{"file", mne::utf8_from_path(m_dir.path() / "elsewhere.mna")}})), std::string("outside_recording_folder"));
    MNE_VERIFY((*agent)->call("setup.save", JSONObject{{"file", "agent_setup.mna"}}));
    MNE_VERIFY(std::filesystem::exists(folder / "agent_setup.mna"));
    MNE_COMPARE(code_of((*agent)->call("setup.save", JSONObject{{"file", "agent_setup.mna"}})), std::string("file_exists"));
    MNE_VERIFY(std::ranges::any_of(events_of(session, "file"), [&](const JSONObject& event) {
        return event["data"]["kind"].to_string() == "setup.save" && event["data"]["sha256"].to_std_string() == scan_file_sha256(folder / "agent_setup.mna");
    }));
    // The parameters of the recording output are no way around it
    const CommandOutcome direct = (*agent)->call("pipeline/record/recording", JSONObject{{"value", true}});
    MNE_VERIFY2(code_of(direct) == "recording_output" || code_of(direct) == "unknown_command", code_of(direct).c_str());
    MNE_VERIFY((*agent)->call("scan.stop"));
}

//=============================================================================================================

void TestScanAgents::stopsARecordingBeforeTheDiskIsFull()
{
    const std::filesystem::path folder = m_dir.path() / "filling";
    ScanSession session(ScanSession::Options{.application = "test_scan_disk", .version = "3.0.0", .output_dir = folder, .presets_file = {}, .shared_displays = false, .timing = false, .agents_act = true});
    // A disk that fills: plenty, then a few minutes left, then the reserve only
    constexpr std::uint64_t kMiB = 1024ULL * 1024ULL;
    auto free = std::make_shared<std::atomic<std::uint64_t>>(100000 * kMiB);
    session.set_free_space_probe([free](const std::filesystem::path&) { return std::optional<std::uint64_t>(free->load()); });
    Poller poller(session);
    const auto instance = session.open_control_channel();
    MNE_VERIFY(instance);
    auto agent = ScanClient::connect(*instance, ScanClient::Options{.name = "recorder", .kind = ControlClientKind::Agent, .timeout = 5s});
    MNE_VERIFY(agent);
    MNE_VERIFY((*agent)->call("setup.load", JSONObject{{"file", mne::utf8_from_path(default_setup())}}));
    MNE_VERIFY((*agent)->call("scan.start"));
    const CommandOutcome started = (*agent)->call("recording.start", JSONObject{{"file", "filling_raw.fif"}, {"duration_s", 60}});
    MNE_VERIFY2(started, code_of(started).c_str());
    const double rate = (*started)["disk"]["rate_bytes_per_s"].to_double();
    MNE_VERIFY(rate > 0.0);
    MNE_COMPARE((*agent)->call("recording.disk")->to_object()["state"].to_std_string(), std::string("ok"));

    // Warned early, once: under five minutes left before the reserve
    free->store(64 * kMiB + static_cast<std::uint64_t>(120.0 * rate));
    MNE_TRY_VERIFY_WITH_TIMEOUT(std::ranges::any_of(events_of(session, "alert"), [](const JSONObject& event) { return event["text"].to_string().starts_with("The disk fills"); }), 5000);
    MNE_COMPARE((*agent)->call("recording.disk")->to_object()["state"].to_std_string(), std::string("low"));
    MNE_COMPARE(session.recording_status()["state"].to_std_string(), std::string("recording"));
    std::this_thread::sleep_for(200ms);
    MNE_COMPARE(std::ranges::count_if(events_of(session, "alert"), [](const JSONObject& event) { return event["text"].to_string().starts_with("The disk fills"); }), std::ptrdiff_t{1});

    // At the reserve it stops cleanly: the file is closed whole and logged with its hash
    MNE_TRY_VERIFY_WITH_TIMEOUT(session.recording_status()["samples"].to_integer(0) > 300, 10000);
    free->store(60 * kMiB);
    const std::filesystem::path file = folder / "filling_raw.fif";
    // The poll that stops it logs the alert and the closed file after it
    MNE_TRY_VERIFY_WITH_TIMEOUT(std::ranges::any_of(events_of(session, "file"), [](const JSONObject& event) { return event["data"]["state"].to_string() == "closed"; }), 10000);
    MNE_COMPARE(session.recording_status()["state"].to_std_string(), std::string("idle"));
    MNE_VERIFY(std::ranges::any_of(events_of(session, "alert"), [](const JSONObject& event) {
        return event["severity"].to_string() == "high" && event["text"].to_string().starts_with("Recording stopped: the disk is nearly full");
    }));
    const auto raw = read_raw_fif(file);
    MNE_VERIFY2(raw.has_value(), raw ? "" : raw.error().what());
    MNE_COMPARE(static_cast<std::int64_t>(raw->last_samp - raw->first_samp + 1), session.recording_status()["samples"].to_integer());
    MNE_VERIFY(std::ranges::any_of(events_of(session, "file"), [&](const JSONObject& event) {
        return event["data"]["state"].to_string() == "closed" && event["data"]["sha256"].to_std_string() == scan_file_sha256(file);
    }));
    MNE_COMPARE(session.state(), std::string("running")); // the acquisition goes on
    MNE_VERIFY((*agent)->call("scan.stop"));
}

//=============================================================================================================

void TestScanAgents::stimulatesWithinTheConfirmedLimits()
{
    ScanSession session(ScanSession::Options{.application = "test_scan_stimulation",
                                             .version = "3.0.0",
                                             .output_dir = m_dir.path() / "stimulation",
                                             .presets_file = {},
                                             .shared_displays = false,
                                             .timing = false,
                                             .agents_act = true});
    Poller poller(session);
    const auto instance = session.open_control_channel();
    MNE_VERIFY(instance);
    auto agent = ScanClient::connect(*instance, ScanClient::Options{.name = "planner", .kind = ControlClientKind::Agent, .timeout = 5s});
    auto window = ScanClient::connect(*instance, ScanClient::Options{.name = "window", .kind = ControlClientKind::Operator, .timeout = 5s});
    MNE_VERIFY(agent && window);

    // Refused without a confirmed protocol, and not proposed for a target that is not there
    const CommandOutcome early = (*agent)->call("stimulation.start", JSONObject{{"rate_hz", 5}, {"duration_s", 1}, {"intensity", 1}});
    MNE_COMPARE(code_of(early), std::string("no_protocol"));
    MNE_VERIFY(early.error().hint.contains("stimulation.propose"));
    MNE_COMPARE(code_of((*agent)->call("stimulation.propose", JSONObject{{"name", "x"}, {"target", "setup"}, {"rate_hz", 1}, {"duration_s", 1}, {"intensity", 1}})),
                std::string("no_stimulation_output"));
    MNE_COMPARE(code_of((*agent)->call("stimulation.propose", JSONObject{{"name", "x"}, {"target", "tms"}, {"rate_hz", 1}, {"duration_s", 1}, {"intensity", 1}})), std::string("unknown_target"));
    MNE_VERIFY((*agent)->call("stimulation.propose", JSONObject{{"name", "10 Hz train"}, {"rate_hz", 10}, {"duration_s", 1}, {"intensity", 1.5}, {"unit", "mA"}}));
    MNE_COMPARE(code_of((*agent)->call("stimulation.start")), std::string("no_protocol"));
    MNE_VERIFY((*window)->call("stimulation.confirm", JSONObject{{"max_rate_hz", 10}, {"max_duration_s", 3}, {"max_intensity", 2}}));

    // Above the limits is refused with them in the hint
    const CommandOutcome above = (*agent)->call("stimulation.start", JSONObject{{"rate_hz", 20}, {"duration_s", 1}, {"intensity", 1.5}});
    MNE_COMPARE(code_of(above), std::string("limit_exceeded"));
    MNE_VERIFY(above.error().hint.contains("10 Hz"));
    MNE_COMPARE(code_of((*agent)->call("stimulation.start", JSONObject{{"intensity", 2.5}})), std::string("limit_exceeded"));

    // Within them it runs; every stimulus is logged: 10 in 1 s at 10 Hz, at k / 10 s
    const CommandOutcome run = (*agent)->call("stimulation.start");
    MNE_VERIFY2(run, code_of(run).c_str());
    MNE_COMPARE((*run)["state"].to_std_string(), std::string("running"));
    MNE_COMPARE(session.status()["agents"]["stimulation"]["run"]["by"]["name"].to_std_string(), std::string("planner"));
    MNE_TRY_VERIFY_WITH_TIMEOUT((*agent)->call("stimulation.status")->to_object()["state"].to_string() == "confirmed", 5000);
    const std::vector<JSONObject> stimuli = events_of(session, "stimulus");
    MNE_COMPARE(stimuli.size(), std::size_t{10});
    for (std::size_t k = 0; k < stimuli.size(); ++k) {
        MNE_COMPARE(stimuli[k]["data"]["index"].to_integer(), static_cast<std::int64_t>(k + 1));
        MNE_VERIFY(std::abs(stimuli[k]["data"]["at_s"].to_double() - static_cast<double>(k) / 10.0) < 1e-12);
        MNE_COMPARE(stimuli[k]["data"]["intensity"].to_double(), 1.5);
        MNE_COMPARE(stimuli[k]["data"]["by"]["name"].to_std_string(), std::string("planner"));
    }

    // The operator stops a run at once; its time counts against the total
    MNE_VERIFY((*agent)->call("stimulation.start", JSONObject{{"rate_hz", 2}, {"duration_s", 1.9}}));
    std::this_thread::sleep_for(300ms);
    const CommandOutcome stopped = (*window)->call("stimulation.stop");
    MNE_VERIFY2(stopped, code_of(stopped).c_str());
    const double used = (*stopped)["used_s"].to_double();
    MNE_VERIFY2(used > 1.2 && used < 2.9, std::format("{} s", used).c_str());
    MNE_COMPARE(code_of((*window)->call("stimulation.stop")), std::string("not_running"));
    const std::size_t after = events_of(session, "stimulus").size();
    std::this_thread::sleep_for(700ms);
    MNE_COMPARE(events_of(session, "stimulus").size(), after); // nothing after the stop
    MNE_VERIFY(after > 10 && after < 14);
    MNE_COMPARE(code_of((*agent)->call("stimulation.start", JSONObject{{"duration_s", 3}})), std::string("limit_exceeded"));
    MNE_VERIFY(std::ranges::any_of(events_of(session, "stimulation"), [](const JSONObject& event) { return event["text"].to_string() == "Stimulation stopped by 'window'"; }));
}

//=============================================================================================================

void TestScanAgents::gatesWhatStimulatesAlready()
{
    ScanSession session(ScanSession::Options{.application = "test_scan_outputs",
                                             .version = "3.0.0",
                                             .output_dir = m_dir.path() / "outputs",
                                             .presets_file = {},
                                             .shared_displays = false,
                                             .timing = false,
                                             .agents_act = true});
    Poller poller(session);
    const auto instance = session.open_control_channel();
    MNE_VERIFY(instance);
    auto agent = ScanClient::connect(*instance, ScanClient::Options{.name = "planner", .kind = ControlClientKind::Agent, .timeout = 5s});
    auto window = ScanClient::connect(*instance, ScanClient::Options{.name = "window", .kind = ControlClientKind::Operator, .timeout = 5s});
    MNE_VERIFY(agent && window);

    // The test current of an impedance check: an agent measures with a protocol confirmed for the device; logged
    MNE_VERIFY((*agent)->call("device.open", JSONObject{{"name", "amp"}, {"uri", "synthetic://?eeg=4&realtime=0&seed=7"}}));
    MNE_COMPARE(code_of((*agent)->call("device.impedances", JSONObject{{"name", "amp"}})), std::string("no_protocol"));
    MNE_VERIFY((*agent)->call("stimulation.propose", JSONObject{{"name", "impedance check"}, {"target", "amp"}, {"rate_hz", 1}, {"duration_s", 1}, {"intensity", 0.01}, {"unit", "mA"}}));
    MNE_VERIFY((*window)->call("stimulation.confirm", JSONObject{{"max_rate_hz", 1}, {"max_duration_s", 1}, {"max_intensity", 0.01}}));
    MNE_COMPARE(code_of((*agent)->call("stimulation.start")), std::string("impedance_protocol"));
    MNE_VERIFY((*agent)->call("device.impedances", JSONObject{{"name", "amp"}}));
    MNE_VERIFY(std::ranges::any_of(events_of(session, "stimulus"), [](const JSONObject& event) { return event["data"]["kind"].to_string() == "impedance"; }));
    MNE_VERIFY((*window)->call("stimulation.reject"));
    MNE_VERIFY((*agent)->call("device.close", JSONObject{{"name", "amp"}}));

    // A setup whose output stimulates (a simulated output declared as stimulation): an agent runs it only within the
    // run of a protocol confirmed for the setup, and the run's end stops the acquisition
    auto project = Project::read(default_setup());
    MNE_VERIFY(project.has_value());
    EngineSetup setup = project->setups.front();
    setup.sources.front().attributes["uri"] = "synthetic://?eeg=2&sfreq=1000";
    PipelineNode output = setup.graph.nodes().back();
    output.id = "stimulator";
    output.op_type = "signal_output";
    output.attributes = JSONObject{{"uri", "simulated-audio://?channels=2&sfreq=1000"}, {"person_output", "stimulation"}};
    setup.graph.add_node(output);
    const auto loaded = session.load_setup(setup);
    MNE_VERIFY2(loaded, loaded ? "" : loaded.error().message.c_str());
    const CommandOutcome refused = (*agent)->call("scan.start");
    MNE_COMPARE(code_of(refused), std::string("no_protocol"));
    MNE_VERIFY(refused.error().hint.contains("setup"));
    MNE_COMPARE(code_of((*agent)->call("recording.start", JSONObject{{"duration_s", 1}})), std::string("no_protocol"));
    MNE_COMPARE(session.state(), std::string("ready"));
    MNE_VERIFY((*agent)->call("stimulation.propose", JSONObject{{"name", "closed loop"}, {"target", "setup"}, {"rate_hz", 1}, {"duration_s", 1}, {"intensity", 1}}));
    MNE_VERIFY((*window)->call("stimulation.confirm", JSONObject{{"max_rate_hz", 1}, {"max_duration_s", 2}, {"max_intensity", 1}}));
    MNE_VERIFY((*agent)->call("stimulation.start"));
    const CommandOutcome started = (*agent)->call("scan.start");
    MNE_VERIFY2(started, code_of(started).c_str());
    MNE_TRY_VERIFY_WITH_TIMEOUT(session.state() == "stopped", 10000);
    MNE_VERIFY(std::ranges::any_of(events_of(session, "session"), [](const JSONObject& event) { return event["text"].to_string().contains("the stimulation protocol's run ended"); }));
    // The operator starts the setup as before
    MNE_VERIFY((*window)->call("scan.start"));
    MNE_VERIFY((*window)->call("scan.stop"));
}

MNE_TEST_MAIN(TestScanAgents, MNE_TEST(budgetsTheDisk), MNE_TEST(keepsWritesBelowTheFolder), MNE_TEST(choosesNewNamesAndHashesFiles), MNE_TEST(limitsAStimulationProtocol),
              MNE_TEST(appliesThePrecedenceOfTheGrants), MNE_TEST(refusesTheOperatorsDecisionsToAgents), MNE_TEST(recordsForAgentsBelowTheFolder),
              MNE_TEST(stopsARecordingBeforeTheDiskIsFull), MNE_TEST(stimulatesWithinTheConfirmedLimits), MNE_TEST(gatesWhatStimulatesAlready))
