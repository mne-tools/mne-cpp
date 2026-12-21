//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_background.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The settings, schedule, state and commands of MNE Launcher's background process.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_background.h"

#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/engine/user_settings.h>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <format>
#include <span>
#include <string>
#include <system_error>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::string_view kSection = "launcher";
constexpr std::string_view kSchema = "mne-cpp.launcher-background/1";
constexpr std::chrono::hours kInterval{24};     // between two checks that worked
constexpr std::chrono::minutes kFirstRetry{15}; // after the first failure

/** The settings file of a control: its own, else the person's. */
std::filesystem::path settings_of(const LauncherBackgroundControl& control)
{
    return control.settings_file.empty() ? user_settings_file() : control.settings_file;
}

NetworkState network_of(const JSONObject& json)
{
    NetworkState state;
    state.online = json["online"].to_bool(true);
    state.metered = json["metered"].to_bool(false);
    state.source = json["source"].to_string("unknown");
    return state;
}

JSONObject settings_json(const LauncherBackgroundSettings& settings)
{
    return JSONObject{{"enabled", settings.enabled}, {"managed", settings.managed}, {"downloads", settings.downloads}, {"install", settings.install}};
}

std::string time_text(UpdateSchedule::Clock::time_point time)
{
    if (time == UpdateSchedule::Clock::time_point{}) {
        return {};
    }
    return format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(time));
}

UpdateSchedule::Clock::time_point time_of(std::string_view text)
{
    const std::optional<UtcTime> parsed = parse_iso8601(text);
    return parsed ? UpdateSchedule::Clock::time_point(std::chrono::duration_cast<UpdateSchedule::Clock::duration>(parsed->time_since_epoch()))
                  : UpdateSchedule::Clock::time_point{};
}

std::unexpected<LauncherError> refuse(std::string code, std::string message, std::string hint = {})
{
    return std::unexpected(LauncherError{.code = std::move(code), .message = std::move(message), .hint = std::move(hint), .details = {}});
}

#if defined(_WIN32)
/** NL_NETWORK_CONNECTIVITY_HINT of netioapi.h (Windows 10 2004), declared here so older SDKs build. */
struct ConnectivityHint
{
    int level;
    int cost;
    BOOLEAN approaching_limit;
    BOOLEAN over_limit;
    BOOLEAN roaming;
};

NetworkState windows_network()
{
    NetworkState state;
    HMODULE library = LoadLibraryW(L"iphlpapi.dll");
    if (library == nullptr) {
        return state;
    }
    using Query = DWORD(WINAPI*)(ConnectivityHint*);
    const FARPROC address = GetProcAddress(library, "GetNetworkConnectivityHint");
    if (address != nullptr) {
        const auto query = reinterpret_cast<Query>(reinterpret_cast<void*>(address)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): GetProcAddress
        ConnectivityHint hint{};
        if (query(&hint) == NO_ERROR) {
            state.source = "windows";
            // None (1) and local access (2) reach no internet; cost fixed (2) or variable (3) is metered
            state.online = hint.level != 1 && hint.level != 2;
            state.metered = hint.cost == 2 || hint.cost == 3 || hint.over_limit != 0 || hint.roaming != 0;
        }
    }
    FreeLibrary(library);
    return state;
}
#else
/** NetworkManager's view through nmcli, if it is there (Linux). */
NetworkState networkmanager_network()
{
    NetworkState state;
    std::error_code ec;
    std::filesystem::path nmcli;
    for (const char* candidate : {"/usr/bin/nmcli", "/bin/nmcli", "/usr/local/bin/nmcli"}) {
        if (std::filesystem::is_regular_file(candidate, ec)) {
            nmcli = candidate;
            break;
        }
    }
    if (nmcli.empty()) {
        return state;
    }
    ProcessOptions options;
    options.timeout = std::chrono::seconds(5);
    const std::array<std::string, 3> connectivity{"networking", "connectivity", "check"};
    const ProcessResult checked = run_process(nmcli, connectivity, options);
    if (!checked.ok()) {
        return state;
    }
    state.source = "networkmanager";
    state.online = trimmed(checked.std_out) != "none";
    const std::array<std::string, 5> devices{"-t", "-f", "GENERAL.METERED", "device", "show"};
    const ProcessResult metered = run_process(nmcli, devices, options);
    // "GENERAL.METERED:yes" or "yes (guessed)" on a device that is connected
    for (const std::string& line : split(metered.std_out, '\n')) {
        if (line.find(":yes") != std::string::npos) {
            state.metered = true;
        }
    }
    return state;
}
#endif

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

NetworkState mne::probe_network_state()
{
#if defined(_WIN32)
    return windows_network();
#else
    // NetworkManager on Linux; elsewhere nmcli is not there and the state unknown
    return networkmanager_network();
#endif
}

//=============================================================================================================

JSONObject mne::background_status(const LauncherBackgroundControl& control)
{
    const LauncherBackgroundState state = LauncherBackgroundState::read(control.state_file);
    const LauncherBackgroundSettings settings = LauncherBackgroundSettings::read(settings_of(control), control.policy_files);
    const bool running = state.running();
    return JSONObject{{"enabled", settings.enabled},
                      {"managed", settings.managed},
                      {"running", running},
                      {"pid", running ? state.pid : std::int64_t{0}},
                      {"started", running ? state.started : std::string()},
                      {"autostart", LauncherAutostart(control.autostart).state().to_json()},
                      {"program", utf8_from_path(control.program)},
                      {"settings", settings_json(settings)},
                      {"schedule", state.schedule.to_json()},
                      {"updates", JSONArray::from_string_list(state.updates)},
                      {"downloaded", JSONArray::from_string_list(state.downloaded)},
                      {"installed", JSONArray::from_string_list(state.installed)},
                      {"network", state.network.to_json()},
                      {"gateway", JSONObject{{"open", running && state.gateway}, {"port", running ? static_cast<std::int64_t>(state.gateway_port) : std::int64_t{0}}}}};
}

//=============================================================================================================

LauncherExpected<JSONObject> mne::enable_background(const LauncherBackgroundControl& control, bool start_now)
{
    if (const LauncherBackgroundSettings settings = LauncherBackgroundSettings::read(settings_of(control), control.policy_files); settings.managed && !settings.enabled) {
        return refuse("managed", "the administrator's policy keeps the background process of MNE Launcher off", "The policy file decides it (launcher.background).");
    }
    std::error_code ec;
    if (control.program.empty() || !std::filesystem::is_regular_file(control.program, ec)) {
        return refuse("no_program", std::format("the program of the background process is not there ({})", utf8_from_path(control.program)),
                      "Install MNE Launcher's window: mne_launcher install launcher.");
    }
    if (Expected<void> written = control.autostart.dry_run ? Expected<void>{} : write_setting(settings_of(control), kSection, "background", true); !written) {
        return refuse("failed", std::format("cannot write the setting: {}", written.error().what()));
    }
    LauncherAutostart autostart(control.autostart);
    auto registered = autostart.enable(control.program, control.arguments);
    if (!registered) {
        return refuse("failed", std::format("cannot register the background process at login: {}", registered.error().what()));
    }
    std::int64_t started = 0;
    if (start_now && !LauncherBackgroundState::read(control.state_file).running() && !control.autostart.dry_run) {
        auto pid = control.start ? control.start(control.program, control.arguments) : start_detached_process(control.program, control.arguments);
        if (!pid) {
            return refuse("failed", std::format("cannot start the background process: {}", pid.error().what()));
        }
        started = *pid;
    }
    JSONObject status = background_status(control);
    status.insert("autostart", registered->to_json());
    status.insert("started", started);
    return status;
}

//=============================================================================================================

LauncherExpected<JSONObject> mne::disable_background(const LauncherBackgroundControl& control)
{
    if (const LauncherBackgroundSettings settings = LauncherBackgroundSettings::read(settings_of(control), control.policy_files); settings.managed && settings.enabled) {
        return refuse("managed", "the administrator's policy keeps the background process of MNE Launcher on", "The policy file decides it (launcher.background).");
    }
    if (Expected<void> written = control.autostart.dry_run ? Expected<void>{} : write_setting(settings_of(control), kSection, "background", false); !written) {
        return refuse("failed", std::format("cannot write the setting: {}", written.error().what()));
    }
    LauncherAutostart autostart(control.autostart);
    auto unregistered = autostart.disable();
    if (!unregistered) {
        return refuse("failed", std::format("cannot remove the background process from the login: {}", unregistered.error().what()));
    }
    const LauncherBackgroundState state = LauncherBackgroundState::read(control.state_file);
    std::int64_t stopped = 0;
    if (state.running() && !control.autostart.dry_run) {
        // SIGTERM (POSIX) ends it cleanly; it also ends by itself once it reads the setting
        if (control.stop ? control.stop(state.pid) : terminate_process(state.pid, false)) {
            stopped = state.pid;
        }
    }
    JSONObject status = background_status(control);
    status.insert("autostart", unregistered->to_json());
    status.insert("stopped", stopped);
    return status;
}

//=============================================================================================================

std::vector<CommandEntry> mne::background_commands(std::shared_ptr<const LauncherBackgroundControl> control)
{
    const auto entry_of = [](std::string id, std::string label, std::string description, CommandKind kind, std::uint32_t effects, JSONObject properties) {
        CommandEntry entry;
        entry.id = std::move(id);
        entry.label = std::move(label);
        entry.group = "Launcher";
        entry.description = std::move(description);
        entry.kind = kind;
        entry.effects = effects;
        entry.params = JSONObject{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
        entry.result = JSONObject{{"type", "object"}};
        entry.source = "application";
        return entry;
    };
    const auto outcome_of = [](const LauncherExpected<JSONObject>& result) -> CommandOutcome {
        if (!result) {
            return std::unexpected(CommandError{.code = result.error().code, .message = result.error().message, .hint = result.error().hint});
        }
        return JSONValue(*result);
    };
    std::vector<CommandEntry> entries;
    CommandEntry status = entry_of("launcher.background.status", "Background process",
                                   "Whether the background process of MNE Launcher is on, runs and starts at login; its last and next update check, the "
                                   "updates it found and downloaded, the network and whether agents reach the launcher through it.",
                                   CommandKind::Status, EffectObserve, JSONObject{});
    status.examples = {JSONObject{}};
    status.handler = [control](const JSONObject&) -> CommandOutcome {
        return JSONValue(background_status(*control));
    };
    entries.push_back(std::move(status));

    CommandEntry enable = entry_of("launcher.background.enable", "Turn the background process on",
                                   "Turns the background process on (the default): it starts at login, checks for updates once a day, downloads them and "
                                   "hosts the launcher's side of the MCP gateway while agents are allowed. start: start it now.",
                                   CommandKind::Command, EffectConfigure,
                                   JSONObject{{"start", JSONObject{{"type", "boolean"}, {"default", true}, {"description", "Start it now unless it runs."}}}});
    enable.examples = {JSONObject{}, JSONObject{{"start", false}}};
    enable.handler = [control, outcome_of](const JSONObject& params) -> CommandOutcome {
        return outcome_of(enable_background(*control, params["start"].to_bool(true)));
    };
    entries.push_back(std::move(enable));

    CommandEntry disable = entry_of("launcher.background.disable", "Turn the background process off",
                                    "Turns the background process off: it no longer starts at login and the running one ends; updates are checked only "
                                    "when the launcher's window is open.",
                                    CommandKind::Command, EffectConfigure, JSONObject{});
    disable.examples = {JSONObject{}};
    disable.handler = [control, outcome_of](const JSONObject&) -> CommandOutcome {
        return outcome_of(disable_background(*control));
    };
    entries.push_back(std::move(disable));
    return entries;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject NetworkState::to_json() const
{
    return JSONObject{{"online", online}, {"metered", metered}, {"source", source}};
}

//=============================================================================================================

bool UpdateSchedule::due(Clock::time_point now) const noexcept
{
    return now >= next_check || next_check - now > kInterval;
}

//=============================================================================================================

std::chrono::milliseconds UpdateSchedule::wait(Clock::time_point now) const noexcept
{
    if (due(now)) {
        return std::chrono::milliseconds{0};
    }
    return std::chrono::duration_cast<std::chrono::milliseconds>(next_check - now);
}

//=============================================================================================================

void UpdateSchedule::checked(Clock::time_point now) noexcept
{
    last_check = now;
    next_check = now + kInterval;
    failures = 0;
    last_error.clear();
}

//=============================================================================================================

void UpdateSchedule::failed(Clock::time_point now, std::string reason)
{
    ++failures;
    // 15 min, 30 min, 1 h, ... at most a day
    const int doublings = std::min(failures - 1, 16);
    const auto retry = std::min<Clock::duration>(std::chrono::duration_cast<Clock::duration>(kFirstRetry) * (std::int64_t{1} << doublings), kInterval);
    next_check = now + retry;
    last_error = std::move(reason);
}

//=============================================================================================================

JSONObject UpdateSchedule::to_json() const
{
    return JSONObject{{"last_check", time_text(last_check)}, {"next_check", time_text(next_check)}, {"failures", failures}, {"last_error", last_error}};
}

//=============================================================================================================

UpdateSchedule UpdateSchedule::from_json(const JSONObject& json)
{
    UpdateSchedule schedule;
    schedule.last_check = time_of(json["last_check"].to_string());
    schedule.next_check = time_of(json["next_check"].to_string());
    schedule.failures = std::max(0, json["failures"].to_int(0));
    schedule.last_error = json["last_error"].to_std_string();
    return schedule;
}

//=============================================================================================================

LauncherBackgroundSettings LauncherBackgroundSettings::read(const std::filesystem::path& settings, std::span<const std::filesystem::path> policies)
{
    LauncherBackgroundSettings out;
    if (const std::optional<JSONValue> enabled = read_setting(settings, kSection, "background"); enabled && enabled->is_bool()) {
        out.enabled = enabled->to_bool();
    }
    if (const std::optional<PolicyValue> policy = read_policy(policies, kSection, "background"); policy && policy->value.is_bool()) {
        out.enabled = policy->value.to_bool();
        out.managed = true;
    }
    if (const std::optional<JSONValue> downloads = read_setting(settings, kSection, "background_downloads"); downloads && (downloads->to_string() == "always")) {
        out.downloads = "always";
    }
    if (const std::optional<JSONValue> install = read_setting(settings, kSection, "background_install"); install && install->is_bool()) {
        out.install = install->to_bool();
    }
    return out;
}

//=============================================================================================================

bool LauncherBackgroundSettings::may_download(const NetworkState& network) const noexcept
{
    return network.online && (!network.metered || downloads == "always");
}

//=============================================================================================================

std::filesystem::path LauncherBackgroundState::file_of(const InstallLayout& layout)
{
    return layout.state / "background.json";
}

//=============================================================================================================

std::filesystem::path LauncherBackgroundLock::file_of(const InstallLayout& layout)
{
    return layout.state / "background.lock";
}

//=============================================================================================================

std::unique_ptr<LauncherBackgroundLock> LauncherBackgroundLock::acquire(const std::filesystem::path& file)
{
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
#if defined(_WIN32)
    // Opened without sharing: a second opener gets ERROR_SHARING_VIOLATION; the handle is not inherited
    HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    return std::unique_ptr<LauncherBackgroundLock>(new LauncherBackgroundLock(reinterpret_cast<std::intptr_t>(handle))); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): a HANDLE kept as an integer
#elif defined(__EMSCRIPTEN__)
    return std::unique_ptr<LauncherBackgroundLock>(new LauncherBackgroundLock(-1));
#else
    const int fd = ::open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600); // NOLINT(cppcoreguidelines-pro-type-vararg): POSIX
    if (fd < 0) {
        return nullptr;
    }
    if (::flock(fd, LOCK_EX | LOCK_NB) != 0) {
        ::close(fd);
        return nullptr;
    }
    return std::unique_ptr<LauncherBackgroundLock>(new LauncherBackgroundLock(fd));
#endif
}

//=============================================================================================================

bool LauncherBackgroundLock::held(const std::filesystem::path& file)
{
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        return false;
    }
    return acquire(file) == nullptr;
}

//=============================================================================================================

LauncherBackgroundLock::LauncherBackgroundLock(std::intptr_t handle) noexcept
: m_handle(handle)
{
}

//=============================================================================================================

LauncherBackgroundLock::~LauncherBackgroundLock()
{
#if defined(_WIN32)
    CloseHandle(reinterpret_cast<HANDLE>(m_handle)); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast, performance-no-int-to-ptr): the HANDLE kept as an integer
#elif !defined(__EMSCRIPTEN__)
    ::close(static_cast<int>(m_handle));
#else
    static_cast<void>(m_handle); // The browser build has no background process and no lock file to close
#endif
}

//=============================================================================================================

LauncherBackgroundState LauncherBackgroundState::read(const std::filesystem::path& file)
{
    return from_json(read_settings_object(file));
}

//=============================================================================================================

Expected<void> LauncherBackgroundState::write(const std::filesystem::path& file) const
{
    std::error_code ec;
    std::filesystem::create_directories(file.parent_path(), ec);
    return write_json_object_file(file, to_json());
}

//=============================================================================================================

bool LauncherBackgroundState::running() const noexcept
{
    return pid > 0 && process_running(pid);
}

//=============================================================================================================

JSONObject LauncherBackgroundState::to_json() const
{
    return JSONObject{{"schema", std::string(kSchema)},
                      {"pid", pid},
                      {"started", started},
                      {"schedule", schedule.to_json()},
                      {"updates", JSONArray::from_string_list(updates)},
                      {"downloaded", JSONArray::from_string_list(downloaded)},
                      {"installed", JSONArray::from_string_list(installed)},
                      {"network", network.to_json()},
                      {"gateway", JSONObject{{"open", gateway}, {"port", static_cast<std::int64_t>(gateway_port)}}}};
}

//=============================================================================================================

LauncherBackgroundState LauncherBackgroundState::from_json(const JSONObject& json)
{
    LauncherBackgroundState state;
    state.pid = json["pid"].to_integer(0);
    state.started = json["started"].to_std_string();
    state.schedule = UpdateSchedule::from_json(json["schedule"].to_object());
    state.updates = json["updates"].to_array().to_string_list();
    state.downloaded = json["downloaded"].to_array().to_string_list();
    state.installed = json["installed"].to_array().to_string_list();
    state.network = network_of(json["network"].to_object());
    state.gateway = json["gateway"]["open"].to_bool(false);
    state.gateway_port = static_cast<std::uint16_t>(std::clamp<std::int64_t>(json["gateway"]["port"].to_integer(0), 0, 65535));
    return state;
}
