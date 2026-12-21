//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_launcher_background.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests MNE Launcher's background process (T28.4): update checks at most once a day with a back-off, offline
 *           and metered connections, downloads staged and installed only when nothing runs, the launcher's side of the
 *           MCP gateway that follows the agent consent, its menu, one process at a time, and the program
 *           mne_launcher_gui --background, which uses no CPU while it waits and stops cleanly - on a local catalog,
 *           in folders of the test, without a tray icon and without touching the computer's login items.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/launcher_repository.h"
#include "../common/mne_test.h"
#include <launcher_environment.h>
#include <launcher_service.h>
#include <mne/base/process.h>
#include <mne/base/running_process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/control_channel.h>
#include <mne/engine/launcher/launcher.h>
#include <mne/engine/launcher/launcher_background.h>
#include <mne/engine/mcp_clients.h>
#include <mne/engine/user_settings.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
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
using mne::test::FakeComponent;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kSleepChild = "--sleep-child";

#if defined(_WIN32)
constexpr const char* kSelf = "test_launcher_background.exe";
constexpr const char* kProgram = "mne_launcher_gui.exe";
#else
constexpr const char* kSelf = "test_launcher_background";
constexpr const char* kProgram = "mne_launcher_gui";
#endif

std::filesystem::path bin_dir()
{
#if defined(_WIN32)
    return executable_dir();
#else
    return executable_dir() / ".." / "bin";
#endif
}

FakeComponent runtime(const std::string& version)
{
    return FakeComponent{.id = "runtime", .version = version, .kind = "runtime", .files = {{"lib/libfake.so", "library " + version}}, .exports = {"lib"}};
}

FakeComponent tools(const std::string& version)
{
    return FakeComponent{.id = "tools",
                         .version = version,
                         .kind = "tool",
                         .files = {{"bin/mne_fake_tool", "tool " + version}},
                         .dependencies = {{"runtime", version}},
                         .executables = {"mne_fake_tool"},
                         .suite = true};
}

FakeComponent viewer(const std::string& version)
{
    return FakeComponent{.id = "viewer",
                         .version = version,
                         .kind = "application",
                         .files = {{"bin/mne_fake_viewer", "viewer " + version}},
                         .dependencies = {{"runtime", version}},
                         .executables = {"mne_fake_viewer"}};
}

/** MNE Launcher itself, the component "launcher" with its window. */
FakeComponent self(const std::string& version)
{
    return FakeComponent{.id = "launcher",
                         .version = version,
                         .kind = "application",
                         .files = {{"bin/" + std::string(kProgram), "launcher " + version}},
                         .dependencies = {{"runtime", version}},
                         .executables = {"mne_launcher", "mne_launcher_gui"}};
}

/** A clock the test moves. */
struct FakeClock
{
    UpdateSchedule::Clock::time_point now = UpdateSchedule::Clock::time_point(std::chrono::seconds(1765584000));
};

/** The environment of a test: everything below @p root, the catalog of @p manifest trusted by @p seed. */
LauncherEnvironment environment_of(const std::filesystem::path& root, const std::filesystem::path& manifest, const Ed25519Seed& seed)
{
    LauncherEnvironment environment = LauncherEnvironment::detect(root / "components", utf8_from_path(manifest));
    environment.launcher.settings_file = root / "settings.json";
    environment.launcher.use_policy_files = false;
    environment.launcher.trusted_keys = {mne::test::trusted(seed)};
    environment.launcher.launcher_version = "3.0.0";
    return environment;
}

/**
 * A program the test runs on a thread of its own: the destructor kills a program still running and waits for the
 * thread, so a check that fails on the way ends the test, not the process.
 */
class ProgramRun
{
public:
    ProgramRun(const std::filesystem::path& program, std::vector<std::string> args, ProcessOptions given)
    {
        given.on_started = [this](std::int64_t started) {
            m_pid.store(started);
        };
        given.cancelled = [this]() {
            return m_abandoned.load();
        };
        m_thread = std::thread([this, program, arguments = std::move(args), options = std::move(given)]() { m_result = run_process(program, arguments, options); });
    }
    ~ProgramRun()
    {
        m_abandoned.store(true);
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }
    ProgramRun(const ProgramRun&) = delete;
    ProgramRun& operator=(const ProgramRun&) = delete;
    ProgramRun(ProgramRun&&) = delete;
    ProgramRun& operator=(ProgramRun&&) = delete;

    /** @return Its process id once it runs; 0 before. */
    [[nodiscard]] std::int64_t pid() const noexcept
    {
        return m_pid.load();
    }

    /** Ends it (as on cancellation) and waits for it. @return How it ended, with its output. */
    const ProcessResult& stop()
    {
        m_abandoned.store(true);
        return wait();
    }

    /** Waits until it ends by itself. @return How it ended. */
    const ProcessResult& wait()
    {
        if (m_thread.joinable()) {
            m_thread.join();
        }
        return m_result;
    }

private:
    std::atomic<std::int64_t> m_pid{0};
    std::atomic<bool> m_abandoned{false};
    ProcessResult m_result;
    std::thread m_thread;
};

} // namespace

//=============================================================================================================
/**
 * @brief Tests the background process of MNE Launcher.
 */
class TestLauncherBackground
{
public:
    void checksDownloadsAndInstallsOnItsSchedule();
    void hostsTheGatewayWhileAgentsAreAllowed();
    void offersItsMenuAndRunsOneAtATime();
    void opensApplicationsAndUpdatesFromItsMenu();
    void sleepsWithoutCpuAndStopsCleanly();
};

//=============================================================================================================

void TestLauncherBackground::checksDownloadsAndInstallsOnItsSchedule()
{
    const TemporaryDirectory dir("test_launcher_background");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path manifest = mne::test::publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0"), viewer("1.0.0")}, 1, seed);
    const LauncherEnvironment environment = environment_of(dir.path(), manifest, seed);
    auto launcher = std::make_shared<Launcher>(environment.launcher);
    MNE_VERIFY(launcher->install({"tools", "viewer"}, std::nullopt).has_value());

    FakeClock clock;
    NetworkState network;
    LauncherBackgroundService::Options options;
    options.environment = environment;
    options.launcher = launcher;
    options.network = [&network]() {
        return network;
    };
    options.now = [&clock]() {
        return clock.now;
    };
    options.heartbeat = std::chrono::seconds(5);
    options.version = "3.0.0";
    LauncherBackgroundService service(options);
    MNE_VERIFY(service.start().has_value());
    MNE_COMPARE(service.state().pid, current_process_id());

    // The first step checks at once; nothing to update; the next check in a day, the sleep at most a heartbeat
    MNE_COMPARE(service.step(), std::chrono::milliseconds(std::chrono::seconds(5)));
    LauncherBackgroundState state = service.state();
    MNE_VERIFY(state.updates.empty());
    MNE_COMPARE(state.schedule.last_check, clock.now);
    MNE_COMPARE(state.schedule.next_check - clock.now, UpdateSchedule::Clock::duration(std::chrono::hours(24)));
    MNE_COMPARE(service.tooltip(), std::string("MNE-CPP: up to date"));

    // A new version: not before the day is over
    mne::test::publish(dir.path() / "repo", {runtime("2.0.0"), tools("2.0.0"), viewer("2.0.0")}, 2, seed);
    clock.now += std::chrono::hours(12);
    service.step();
    MNE_VERIFY(service.state().updates.empty());
    // Offline after a day: a failure, the next try after the back-off
    clock.now += std::chrono::hours(12);
    network.online = false;
    service.step();
    MNE_COMPARE(service.state().schedule.failures, 1);
    MNE_COMPARE(service.state().schedule.last_error, std::string("offline"));
    MNE_COMPARE(service.state().schedule.next_check - clock.now, UpdateSchedule::Clock::duration(std::chrono::minutes(15)));
    // Metered: the updates are known but not downloaded
    network = NetworkState{.online = true, .metered = true, .source = "windows"};
    clock.now += std::chrono::minutes(15);
    service.step();
    state = service.state();
    MNE_COMPARE(state.schedule.failures, 0);
    MNE_COMPARE(state.updates, (std::vector<std::string>{"runtime", "tools", "viewer"}));
    MNE_VERIFY(state.downloaded.empty());
    MNE_VERIFY(state.network.metered);
    MNE_COMPARE(service.tooltip(), std::string("MNE-CPP: 3 updates available"));
    MNE_VERIFY(std::ranges::any_of(service.menu(), [](const BackgroundMenuItem& item) { return item.label == "Updates available (3)"; }));
    // Allowed on metered connections: downloaded with the runtime, not installed
    MNE_VERIFY(write_setting(environment.settings(), "launcher", "background_downloads", "always").has_value());
    service.check_now();
    service.step();
    state = service.state();
    MNE_COMPARE(state.downloaded, (std::vector<std::string>{"runtime", "tools", "viewer"}));
    MNE_VERIFY(state.installed.empty());
    MNE_VERIFY(std::ranges::any_of(service.menu(), [](const BackgroundMenuItem& item) { return item.label == "Updates ready to install (3)"; }));
    MNE_COMPARE(launcher->find_installed("tools")->current, std::string("1.0.0"));
    const LauncherBackgroundState written = LauncherBackgroundState::read(LauncherBackgroundState::file_of(environment.launcher.user_layout));
    MNE_COMPARE(written.downloaded, state.downloaded);

    // Installed when nothing runs: the viewer runs (its instance file), so it stays staged
    const auto sleeper = start_detached_process(executable_dir() / kSelf, std::vector<std::string>{kSleepChild});
    MNE_VERIFY(sleeper.has_value());
    ApplicationInstance running;
    running.application = "mne_fake_viewer";
    running.version = "1.0.0";
    running.pid = *sleeper;
    running.port = 1;
    MNE_VERIFY(write_instance_file(running).has_value());
    MNE_VERIFY(write_setting(environment.settings(), "launcher", "background_install", true).has_value());
    service.check_now();
    service.step();
    state = service.state();
    MNE_COMPARE(state.installed, (std::vector<std::string>{"runtime", "tools"}));
    MNE_COMPARE(state.updates, std::vector<std::string>{"viewer"});
    MNE_COMPARE(launcher->find_installed("tools")->current, std::string("2.0.0"));
    MNE_COMPARE(launcher->find_installed("viewer")->current, std::string("1.0.0"));
    remove_instance_file(running);
    terminate_process(*sleeper, true);
    MNE_TRY_VERIFY_WITH_TIMEOUT(!process_running(*sleeper), 20000);
    service.check_now();
    service.step();
    MNE_COMPARE(launcher->find_installed("viewer")->current, std::string("2.0.0"));
    MNE_VERIFY(service.state().updates.empty());

    // A catalog that cannot be read is a failure too
    std::filesystem::remove(manifest);
    service.check_now();
    service.step();
    MNE_COMPARE(service.state().schedule.failures, 1);
    MNE_VERIFY(!service.state().schedule.last_error.empty());
    service.stop();
    MNE_COMPARE(LauncherBackgroundState::read(LauncherBackgroundState::file_of(environment.launcher.user_layout)).pid, std::int64_t{0});
}

//=============================================================================================================

void TestLauncherBackground::hostsTheGatewayWhileAgentsAreAllowed()
{
    const TemporaryDirectory dir("test_launcher_background");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path manifest = mne::test::publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0")}, 1, seed);
    const LauncherEnvironment environment = environment_of(dir.path(), manifest, seed);
    LauncherBackgroundService::Options options;
    options.environment = environment;
    options.network = []() {
        return NetworkState{};
    };
    options.version = "3.0.0";
    LauncherBackgroundService service(options);
    MNE_VERIFY(service.start().has_value());
    const auto ours = []() {
        std::vector<ApplicationInstance> found;
        for (const ApplicationInstance& instance : find_instances("mne_launcher")) {
            if (instance.pid == current_process_id()) {
                found.push_back(instance);
            }
        }
        return found;
    };

    // Agents not allowed (nobody switched them on): no channel, no instance file
    service.step();
    MNE_VERIFY(!service.gateway_open());
    MNE_VERIFY(ours().empty());

    // Allowed: agents reach the launcher's commands with the window closed, and may act
    const std::vector<std::filesystem::path> none;
    MNE_VERIFY(write_agent_consent(true, environment.settings(), none).has_value());
    service.step();
    MNE_VERIFY(service.gateway_open());
    MNE_VERIFY(service.state().gateway && service.state().gateway_port > 0);
    const std::vector<ApplicationInstance> instances = ours();
    MNE_COMPARE(instances.size(), std::size_t{1});
    auto client = ControlClient::connect(instances.front(), "test agent", ControlClientKind::Agent);
    MNE_VERIFY2(client, client ? "" : client.error().message.c_str());
    const CommandOutcome listed = (*client)->call("launcher.list", JSONObject{{"available", true}});
    MNE_VERIFY2(listed, listed ? "" : listed.error().message.c_str());
    MNE_COMPARE(listed->to_object()["components"].to_array().size(), std::size_t{2});
    const CommandOutcome installed = (*client)->call("launcher.install", JSONObject{{"components", JSONArray{"tools"}}});
    MNE_VERIFY2(installed, installed ? "" : installed.error().message.c_str());
    MNE_VERIFY((*client)->call("launcher.background.status").has_value());
    MNE_VERIFY(service.registry().find("launcher.open").has_value());
    MNE_VERIFY(std::ranges::any_of(service.menu(), [](const BackgroundMenuItem& item) { return item.id == "agents"; }));
    (*client)->close();

    // Switched off again: the channel closes and the instance file goes
    MNE_VERIFY(write_agent_consent(false, environment.settings(), none).has_value());
    service.step();
    MNE_VERIFY(!service.gateway_open());
    MNE_VERIFY(ours().empty());
    MNE_VERIFY(!service.state().gateway);

    // launcher.background.disable through the gateway ends the process itself
    MNE_VERIFY(write_agent_consent(true, environment.settings(), none).has_value());
    service.step();
    auto again = ControlClient::connect(ours().front(), "test agent", ControlClientKind::Agent);
    MNE_VERIFY(again.has_value());
    MNE_VERIFY((*again)->call("launcher.background.disable").has_value());
    MNE_VERIFY(service.quit_requested());
    (*again)->close();
    service.stop();
    MNE_VERIFY(ours().empty());
}

//=============================================================================================================

void TestLauncherBackground::offersItsMenuAndRunsOneAtATime()
{
    const TemporaryDirectory dir("test_launcher_background");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path manifest = mne::test::publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0")}, 1, seed);
    const LauncherEnvironment environment = environment_of(dir.path(), manifest, seed);
    std::vector<std::vector<std::string>> opened;
    LauncherBackgroundService::Options options;
    options.environment = environment;
    options.network = []() {
        return NetworkState{};
    };
    options.open = [&opened](const std::vector<std::string>& arguments) {
        opened.push_back(arguments);
    };
    options.heartbeat = std::chrono::milliseconds(50);
    LauncherBackgroundService service(options);

    // The menu: its version, open, the updates, check, the links of MNE-CPP, the settings, quit
    std::vector<std::string> ids;
    for (const BackgroundMenuItem& item : service.menu()) {
        ids.push_back(item.id);
    }
    MNE_COMPARE(ids, (std::vector<std::string>{"version", "", "open", "", "updates", "check", "", "link.website", "link.documentation", "link.release_notes", "link.github", "link.report_issue", "link.forum", "", "settings", "quit"}));
    service.choose("open");
    service.choose("updates");
    service.choose("settings");
    MNE_COMPARE(opened.size(), std::size_t{3});
    MNE_COMPARE(opened.front(), (std::vector<std::string>{"--root", utf8_from_path(dir.path() / "components")}));
    MNE_COMPARE(opened.back(), (std::vector<std::string>{"--settings", "--root", utf8_from_path(dir.path() / "components")}));
    service.choose("nothing");

    // One process at a time: another one that runs refuses to start
    const auto sleeper = start_detached_process(executable_dir() / kSelf, std::vector<std::string>{kSleepChild});
    MNE_VERIFY(sleeper.has_value());
    LauncherBackgroundState other;
    other.pid = *sleeper;
    const std::filesystem::path stateFile = LauncherBackgroundState::file_of(environment.launcher.user_layout);
    MNE_VERIFY(other.write(stateFile).has_value());
    MNE_COMPARE(service.start().error().code, std::string("running"));
    // Its own run says so and ends without an error
    const std::atomic<bool> interrupted{false};
    MNE_COMPARE(service.run([](std::chrono::milliseconds) { return std::nullopt; }, {}, interrupted), 0);
    terminate_process(*sleeper, true);
    MNE_TRY_VERIFY_WITH_TIMEOUT(!process_running(*sleeper), 20000);
    // The person turned it off: it does not start
    MNE_VERIFY(write_setting(environment.settings(), "launcher", "background", false).has_value());
    MNE_COMPARE(service.start().error().code, std::string("off"));
    MNE_VERIFY(write_setting(environment.settings(), "launcher", "background", true).has_value());

    // It runs until Quit is chosen; the menu is handed to the tray; then its pid is gone from the state
    int waits = 0;
    std::vector<std::string> labels;
    const int code = service.run(
        [&waits](std::chrono::milliseconds timeout) -> std::optional<std::string> {
            ++waits;
            if (timeout > std::chrono::milliseconds(50)) {
                return std::string("bad timeout");
            }
            if (waits == 1) {
                return std::string("check");
            }
            return waits < 3 ? std::nullopt : std::optional<std::string>("quit");
        },
        [&labels](const std::vector<BackgroundMenuItem>& items, const std::string& tooltip) {
            labels.push_back(tooltip);
            static_cast<void>(items);
        },
        interrupted);
    MNE_COMPARE(code, 0);
    MNE_COMPARE(waits, 3);
    MNE_VERIFY(!labels.empty());
    MNE_VERIFY(service.quit_requested());
    MNE_COMPARE(LauncherBackgroundState::read(stateFile).pid, std::int64_t{0});

    // Turned off while it runs: the next step ends it
    LauncherBackgroundService second(options);
    MNE_VERIFY(second.start().has_value());
    // Another one of the same records does not start beside it, though the state file names this process (LA-004)
    LauncherBackgroundService beside(options);
    MNE_COMPARE(beside.start().error().code, std::string("running"));
    MNE_VERIFY(LauncherBackgroundLock::held(LauncherBackgroundLock::file_of(environment.launcher.user_layout)));
    MNE_VERIFY(write_setting(environment.settings(), "launcher", "background", false).has_value());
    MNE_COMPARE(second.step().count(), std::int64_t{0});
    MNE_VERIFY(second.quit_requested());
    MNE_COMPARE(second.step().count(), std::int64_t{0});
    second.stop();
    MNE_VERIFY(!LauncherBackgroundLock::held(LauncherBackgroundLock::file_of(environment.launcher.user_layout)));
    // SIGTERM (the flag of the program) ends the loop too
    MNE_VERIFY(write_setting(environment.settings(), "launcher", "background", true).has_value());
    LauncherBackgroundService third(options);
    const std::atomic<bool> stopped{true};
    MNE_COMPARE(third.run([](std::chrono::milliseconds) { return std::nullopt; }, {}, stopped), 0);
}

//=============================================================================================================

void TestLauncherBackground::opensApplicationsAndUpdatesFromItsMenu()
{
    const TemporaryDirectory dir("test_launcher_background");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path manifest = mne::test::publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0"), viewer("1.0.0"), self("1.0.0")}, 1, seed);
    LauncherEnvironment environment = environment_of(dir.path(), manifest, seed);
    std::vector<std::pair<std::filesystem::path, std::vector<std::string>>> started;
    environment.start = [&started](const std::filesystem::path& program, const std::vector<std::string>& arguments) -> Expected<std::int64_t> {
        started.emplace_back(program, arguments);
        return std::int64_t{4711};
    };
    // This launcher runs from the installed one: its update is staged and switched by the next start
    const InstallLayout layout = environment.launcher.user_layout;
    environment.launcher.self_executable = layout.version_dir("launcher", "1.0.0") / "bin" / kProgram;
    auto launcher = std::make_shared<Launcher>(environment.launcher);
    MNE_VERIFY(launcher->install({"tools", "viewer", "launcher"}, std::nullopt).has_value());

    LauncherBackgroundService::Options options;
    options.environment = environment;
    options.launcher = launcher;
    options.network = []() {
        return NetworkState{};
    };
    options.version = "1.0.0";
    LauncherBackgroundService service(options);
    MNE_VERIFY(service.start().has_value());
    service.step();
    // The applications to open, MNE Launcher not among them; up to date
    LauncherMenuState state = service.menu_state();
    MNE_COMPARE(state.version, std::string("1.0.0"));
    MNE_COMPARE(state.applications, (std::vector<std::pair<std::string, std::string>>{{"viewer", "Fake viewer"}}));
    MNE_COMPARE(state.updates, std::size_t{0});
    MNE_VERIFY(state.self_update.empty());
    std::vector<BackgroundMenuItem> items = service.menu();
    MNE_COMPARE(items.front().label, std::string("MNE-CPP 1.0.0"));
    MNE_VERIFY(!items.front().enabled);
    MNE_VERIFY(std::ranges::any_of(items, [](const BackgroundMenuItem& item) { return item.id == "open.viewer" && item.label == "Fake viewer"; }));
    // Checked, so up to date is claimed; the links of MNE-CPP, which a test never opens (MNE_CPP_OPEN_URLS=0)
    MNE_VERIFY(state.checked);
    MNE_VERIFY(std::ranges::any_of(items, [](const BackgroundMenuItem& item) { return item.label == "MNE-CPP is up to date"; }));
    MNE_VERIFY(std::ranges::any_of(items, [](const BackgroundMenuItem& item) { return item.id == "link.forum"; }));
    service.choose("link.forum");
    service.choose("link.report_issue");
    // Opening an application starts its program (a placeholder here, which does not start) or says why not
    service.choose("open.viewer");
    service.choose("open.nothing");
    // Opening the window starts the installed launcher's
    service.choose("open");
    MNE_COMPARE(started.size(), std::size_t{1});
    MNE_COMPARE(started.back().first, layout.version_dir("launcher", "1.0.0") / "bin" / kProgram);

    // A new version of everything: the updates and, apart, the launcher's own
    mne::test::publish(dir.path() / "repo", {runtime("2.0.0"), tools("2.0.0"), viewer("2.0.0"), self("2.0.0")}, 2, seed);
    service.check_now();
    service.step();
    state = service.menu_state();
    MNE_COMPARE(state.updates, std::size_t{3});
    MNE_COMPARE(state.self_update, std::string("2.0.0"));
    items = service.menu();
    MNE_VERIFY(std::ranges::any_of(items, [](const BackgroundMenuItem& item) { return item.id == "update_all" && item.enabled; }));
    MNE_VERIFY(std::ranges::any_of(items, [](const BackgroundMenuItem& item) { return item.id == "self_update" && item.label == "Update MNE-CPP to 2.0.0 and restart"; }));
    // Update all: everything but the launcher, at the next step
    service.choose("update_all");
    service.step();
    MNE_COMPARE(launcher->find_installed("viewer")->current, std::string("2.0.0"));
    MNE_COMPARE(launcher->find_installed("launcher")->current, std::string("1.0.0"));
    MNE_COMPARE(service.menu_state().updates, std::size_t{0});
    MNE_COMPARE(service.state().updates, std::vector<std::string>{"launcher"});
    MNE_COMPARE(service.tooltip(), std::string("MNE-CPP: MNE-CPP 2.0.0 is available"));
    // Update and restart: staged, the new version's window starts with --restart, this process ends
    service.choose("self_update");
    MNE_COMPARE(service.step().count(), std::int64_t{0});
    MNE_VERIFY(service.quit_requested());
    MNE_COMPARE(launcher->find_installed("launcher")->staged, std::string("2.0.0"));
    MNE_COMPARE(started.size(), std::size_t{2});
    MNE_COMPARE(started.back().first, layout.version_dir("launcher", "2.0.0") / "bin" / kProgram);
    MNE_COMPARE(started.back().second, (std::vector<std::string>{"--restart", "--root", utf8_from_path(dir.path() / "components")}));
    MNE_VERIFY(service.menu_state().self_update.empty());
    service.stop();

    // A launcher that is not installed (a build) opens the window beside it and cannot update itself: it stays
    LauncherBackgroundService::Options build = options;
    build.environment = environment_of(dir.path() / "build", manifest, seed);
    build.environment.start = environment.start;
    build.launcher = nullptr;
    LauncherBackgroundService again(build);
    MNE_VERIFY(again.start().has_value());
    again.choose("open");
    MNE_COMPARE(started.back().first, build.environment.program);
    again.choose("self_update");
    again.step();
    MNE_VERIFY(!again.quit_requested());
    again.stop();
}

//=============================================================================================================

void TestLauncherBackground::sleepsWithoutCpuAndStopsCleanly()
{
    const std::filesystem::path program = bin_dir() / kProgram;
    if (!std::filesystem::exists(program)) {
        MNE_SKIP("mne_launcher_gui is not built");
    }
    const TemporaryDirectory dir("test_launcher_background");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path manifest = mne::test::publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0")}, 1, seed);
    MNE_VERIFY(write_text_file(dir.path() / "policy.json", std::format(R"({{"launcher": {{"trusted_keys": ["{}"], "manifest_url": "{}"}}}})", to_hex(ed25519_public_key(seed)), utf8_from_path(manifest).find('\\') == std::string::npos ? utf8_from_path(manifest) : manifest.generic_string()))
                   .has_value());
    const std::filesystem::path root = dir.path() / "components";
    const std::filesystem::path settings = dir.path() / "settings";
    std::filesystem::create_directories(settings);
    const std::vector<std::pair<std::string, std::string>> environment{
        {"MNE_CPP_SETTINGS_DIR", utf8_from_path(settings)}, {"MNE_CPP_POLICY", utf8_from_path(dir.path() / "policy.json")}, {"MNE_CPP_UPDATE_CHECK", "0"}, {"MNE_CPP_LAUNCHER_TRACE", "1"}};

    // The background process without a tray icon, on the root of the test
    ProcessOptions processOptions;
    processOptions.environment = environment;
    processOptions.timeout = std::chrono::minutes(3);
    const std::vector<std::string> arguments{"--background", "--no-tray", "--root", utf8_from_path(root)};
    const std::filesystem::path stateFile = LauncherBackgroundState::file_of(InstallLayout::at_root(root));
    {
        ProgramRun background(program, arguments, processOptions);
        // It takes over and checks for updates at once; a system that reports no internet (as Windows on CI runners
        // can) makes that a failed check, "offline", with its retry: both are a check
        const auto checked = [&stateFile]() {
            const UpdateSchedule schedule = LauncherBackgroundState::read(stateFile).schedule;
            return schedule.last_check != UpdateSchedule::Clock::time_point{} || schedule.last_error == "offline";
        };
        const auto started = [&background, &stateFile]() {
            return background.pid() > 0 && LauncherBackgroundState::read(stateFile).pid == background.pid();
        };
        const auto takenOver = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!started() && std::chrono::steady_clock::now() < takenOver) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!started()) {
            const std::string state = read_text_file(stateFile).value_or("(no state file)");
            const std::int64_t pid = background.pid();
            const ProcessResult& ended = background.stop();
            MNE_FAIL(std::format("the background process (pid {}) did not take over within 30 s; state: {}; output: {}; errors: {}", pid, state, ended.std_out, ended.std_err));
        }
        // A second background process of the same root (a window that closed again, LA-004) ends at once
        {
            ProgramRun another(program, arguments, processOptions);
            const ProcessResult& ended = another.wait();
            MNE_VERIFY2(ended.started && !ended.timed_out && !ended.crashed && ended.exit_code == 0, ended.std_err.c_str());
            MNE_VERIFY2(ended.std_err.find("runs already") != std::string::npos || ended.std_err.find("another background process") != std::string::npos,
                        ended.std_err.c_str());
            MNE_COMPARE(LauncherBackgroundState::read(stateFile).pid, background.pid());
        }
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!checked() && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!checked()) {
            // What it wrote and printed, to tell a slow check from one that never started (seen once on Windows CI)
            const std::string state = read_text_file(stateFile).value_or("(no state file)");
            const ProcessResult& ended = background.stop();
            MNE_FAIL(std::format("no update check within 30 s; state: {}; output: {}; errors: {}", state, ended.std_out, ended.std_err));
        }

        // While nothing is due it sleeps: its CPU time hardly grows over three seconds
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        const std::optional<std::chrono::microseconds> before = process_cpu_time(background.pid());
        std::this_thread::sleep_for(std::chrono::seconds(3));
        const std::optional<std::chrono::microseconds> after = process_cpu_time(background.pid());
        MNE_VERIFY(before.has_value() && after.has_value());
        const auto used = *after - *before;
        std::printf("CPU time of the waiting background process over 3 s: %lld us\n", static_cast<long long>(used.count()));
        MNE_VERIFY2(used < std::chrono::milliseconds(150), "the background process uses the CPU while it waits");

        // Turned off: it ends by itself at its next heartbeat and leaves its state clean
        MNE_VERIFY(write_setting(settings / "settings.json", "launcher", "background", false).has_value());
        const ProcessResult& result = background.wait();
        MNE_VERIFY2(result.started && !result.timed_out && !result.crashed, result.std_err.c_str());
        MNE_COMPARE(result.exit_code, 0);
        MNE_COMPARE(LauncherBackgroundState::read(stateFile).pid, std::int64_t{0});
    }

#if !defined(_WIN32)
    // SIGTERM ends it cleanly too
    MNE_VERIFY(write_setting(settings / "settings.json", "launcher", "background", true).has_value());
    ProgramRun second(program, arguments, processOptions);
    MNE_TRY_VERIFY_WITH_TIMEOUT(second.pid() > 0 && LauncherBackgroundState::read(stateFile).pid == second.pid(), 30000);
    MNE_VERIFY(terminate_process(second.pid(), false));
    MNE_COMPARE(second.wait().exit_code, 0);
    MNE_COMPARE(LauncherBackgroundState::read(stateFile).pid, std::int64_t{0});
#endif
}

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (argc > 1 && std::strcmp(argv[1], kSleepChild) == 0) {
        // A stand-in for a running application or background process: ended by the test
        std::this_thread::sleep_for(std::chrono::minutes(5));
        return 0;
    }
    using MneTestSuite = TestLauncherBackground;
    return mne::test::run<TestLauncherBackground>("TestLauncherBackground",
                                                  {MNE_TEST(checksDownloadsAndInstallsOnItsSchedule), MNE_TEST(hostsTheGatewayWhileAgentsAreAllowed),
                                                   MNE_TEST(offersItsMenuAndRunsOneAtATime), MNE_TEST(opensApplicationsAndUpdatesFromItsMenu),
                                                   MNE_TEST(sleepsWithoutCpuAndStopsCleanly)},
                                                  argc, argv);
}
