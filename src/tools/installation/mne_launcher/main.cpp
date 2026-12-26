//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    mne_launcher, MNE Launcher without a window: installs, updates, removes, repairs and rolls back the
 *           components of MNE-CPP from the signed manifest of a channel, and switches agent access, for servers,
 *           clusters, CI and scripts (T28.2).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/engine/mcp_clients.h>
#include <mne/ml/model_store.h>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <expected>
#include <filesystem>
#include <format>
#include <iostream>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kName = "mne_launcher";

/** The exit codes (documented in the manual and in --help). */
enum ExitCode : int
{
    kExitOk = 0,          /**< Done. */
    kExitFailed = 1,      /**< Failed otherwise (e.g. required_by, launcher_too_old, a client's file). */
    kExitUsage = 2,       /**< Wrong arguments, or a change that needs --yes without a terminal. */
    kExitNotFound = 3,    /**< No such component, not installed, no archive for this computer, nothing to roll back, no program. */
    kExitRefused = 4,     /**< A signature, checksum or manifest that is not trusted: nothing was changed. */
    kExitBusy = 5,        /**< A program of the component runs, MNE Scan acquires, or another launcher works. */
    kExitElevation = 6,   /**< For everyone needs administrator rights. */
    kExitUnavailable = 7, /**< The manifest or an archive cannot be downloaded. */
    kExitCancelled = 8    /**< Interrupted (Ctrl+C); a download resumes next time. */
};

std::atomic<bool> g_interrupted{false};

extern "C" void on_interrupt(int /*signal*/)
{
    g_interrupted.store(true);
}

int exit_code_of(std::string_view code)
{
    static constexpr std::array<std::string_view, 6> kNotFound{"not_found", "not_installed", "no_archive", "nothing_to_roll_back", "not_managed", "no_program"};
    static constexpr std::array<std::string_view, 4> kRefused{"signature_invalid", "checksum_mismatch", "stale_manifest", "manifest_invalid"};
    static constexpr std::array<std::string_view, 3> kBusy{"application_running", "locked_out", "busy"};
    if (std::ranges::find(kNotFound, code) != kNotFound.end()) {
        return kExitNotFound;
    }
    if (std::ranges::find(kRefused, code) != kRefused.end()) {
        return kExitRefused;
    }
    if (std::ranges::find(kBusy, code) != kBusy.end()) {
        return kExitBusy;
    }
    if (code == "elevation_required") {
        return kExitElevation;
    }
    if (code == "manifest_unavailable" || code == "download_failed") {
        return kExitUnavailable;
    }
    if (code == "cancelled") {
        return kExitCancelled;
    }
    return kExitFailed;
}

int report(const CommandLineParser& parser, const LauncherError& error)
{
    return parser.fail(error.code, error.message, error.hint, exit_code_of(error.code));
}

int usage(const CommandLineParser& parser, const std::string& message)
{
    return parser.fail("usage", message, std::format("{} --help lists the commands and options.", kName), kExitUsage);
}

void print(const std::string& text)
{
    std::fputs(text.c_str(), stdout);
}

bool interactive()
{
#if defined(_WIN32)
    // A console, not the NUL device or a pipe: _isatty() is true for NUL, which a child without input gets
    DWORD mode = 0;
    const HANDLE input = GetStdHandle(STD_INPUT_HANDLE);
    return input != nullptr && input != INVALID_HANDLE_VALUE && GetFileType(input) == FILE_TYPE_CHAR && GetConsoleMode(input, &mode) != 0;
#else
    return isatty(fileno(stdin)) != 0;
#endif
}

/** Asks on a terminal; --yes agrees; without a terminal and without --yes nothing is changed. */
std::optional<int> confirm(const CommandLineParser& parser, const std::string& question)
{
    if (parser.is_set("yes")) {
        return std::nullopt;
    }
    if (!interactive()) {
        return usage(parser, question + " Nobody can confirm without a terminal: add --yes.");
    }
    std::fputs(std::format("{} [y/N] ", question).c_str(), stdout);
    std::fflush(stdout);
    std::string answer;
    std::getline(std::cin, answer);
    const std::string reply = to_lower(trimmed(answer));
    if (reply == "y" || reply == "yes") {
        return std::nullopt;
    }
    print("Nothing was changed.\n");
    return kExitOk;
}

std::string human_size(std::int64_t bytes)
{
    if (bytes >= 1024LL * 1024 * 1024) {
        return std::format("{:.1f} GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    }
    if (bytes >= 1024LL * 1024) {
        return std::format("{:.1f} MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    }
    if (bytes >= 1024) {
        return std::format("{:.1f} KB", static_cast<double>(bytes) / 1024.0);
    }
    return std::format("{} B", bytes);
}

/** The task of a change: progress on standard error, Ctrl+C cancels, --wait. */
LauncherTask make_task(const CommandLineParser& parser)
{
    LauncherTask task;
    task.cancelled = []() {
        return g_interrupted.load();
    };
    task.wait = std::chrono::milliseconds(static_cast<std::int64_t>(to_double(parser.value("wait")).value_or(0.0) * 1000.0));
    auto last = std::make_shared<std::pair<std::string, int>>();
    task.progress = [&parser, last](const LauncherProgress& at) {
        const int percent = at.total > 0 ? static_cast<int>((100 * std::min(at.done, at.total)) / at.total) : 0;
        const std::string key = at.component + "/" + at.stage;
        if (key == last->first && percent == last->second) {
            return;
        }
        *last = {key, percent};
        parser.progress(static_cast<double>(percent) / 100.0, std::format("{} {}: {}", at.component, at.stage, at.message));
    };
    return task;
}

int download_ubm(const CommandLineParser& parser, Launcher& launcher, const std::vector<std::string>& args)
{
    if (args.size() != 1 || parser.is_set("yes") || parser.is_set("all") || parser.value("scope") == "all") {
        return usage(parser, "Use ubm list or ubm <xtiny|tiny|small|base> [--dry-run]. This is a personal download; --yes and --all do not apply.");
    }
    if (args.front() == "list") {
        if (parser.is_set("accept-license") || parser.is_set("dry-run")) {
            return usage(parser, "ubm list only checks local files. Omit --accept-license and --dry-run.");
        }
        const auto rows = launcher.local_ubm();
        if (parser.json_output()) {
            parser.print_result(JSONObject{{"checkpoints", rows}});
        } else if (rows.empty()) {
            print("No local UBM checkpoints. Review one with mne_launcher ubm xtiny --dry-run.\n");
        } else {
            for (const auto& row : rows) {
                print(std::format("{} {}  {}  {}\n", row["size"].to_string(), row["revision"].to_string().substr(0, 12), row["status"].to_string(), row["folder"].to_string()));
            }
        }
        return kExitOk;
    }
    if (parser.is_set("offline")) {
        return usage(parser, "Reviewing the latest revision needs network access. Use ubm list to check local files.");
    }
    const bool preview = parser.is_set("dry-run");
    const std::string id = "universal-brain-" + args.front();
    if (!preview && (!interactive() || parser.value("accept-license") != id)) {
        return usage(parser, std::format("Review the model with ubm {} --dry-run, then use --accept-license {} in a terminal.", args.front(), id));
    }
    const auto task = make_task(parser);
    auto release = launcher.latest_ubm(args.front(), task);
    if (!release) {
        return report(parser, release.error());
    }
    const auto details = std::format("Meta FAIR Universal Brain Model {} ({})\n{}\n{}: {}\n{}\nSHA-256: {}\n", args.front(),
                                     human_size((*release)["bytes"].to_integer()), (*release)["source"].to_string(), (*release)["licence"].to_string(),
                                     (*release)["licence_url"].to_string(), (*release)["notice"].to_string(), (*release)["sha256"].to_string());
    if (preview) {
        if (parser.json_output()) {
            parser.print_result(*release);
        } else {
            print(details);
        }
        return kExitOk;
    }
    std::fputs(details.c_str(), stderr);
    std::fputs("Type ACCEPT to agree to these terms and download this revision: ", stderr);
    std::fflush(stderr);
    std::string answer;
    if (!std::getline(std::cin, answer) || answer != "ACCEPT") {
        return parser.fail("cancelled", "No weights downloaded.", "Review the licence before downloading.", kExitCancelled);
    }
    const auto consent = HumanConsent::fromCommandLine((*release)["model_id"].to_std_string(), (*release)["licence"].to_std_string());
    auto installed = launcher.install_ubm(*release, consent, task);
    if (!installed) {
        return report(parser, installed.error());
    }
    if (parser.json_output()) {
        parser.print_result(*installed);
    } else {
        print(std::format("Verified checkpoint: {}\nUse this folder with export_ubm_onnx.py --sizes {} --weights <folder> --out <output>.\n", (*installed)["folder"].to_string(), args.front()));
    }
    return kExitOk;
}

std::string installed_text(const JSONValue& row)
{
    const JSONValue& installed = row["installed"];
    if (installed.is_null() || installed.is_undefined()) {
        return "-";
    }
    std::string text = std::format("{} ({}", installed["current"].to_string(), installed["origin"].to_string() == "launcher" ? installed["scope"].to_string() : installed["origin"].to_string());
    if (!installed["staged"].to_string().empty()) {
        text += ", " + installed["staged"].to_std_string() + " at next start";
    }
    return text + ")";
}

void print_components(const JSONArray& rows, bool available)
{
    print(std::format("{:<20} {:<28} {:<16} {}\n", "component", "installed", available ? "available" : "", available ? "" : ""));
    for (const JSONValue& row : rows) {
        std::string note;
        if (row["update_available"].to_bool()) {
            note = "update available";
        }
        if (!row["running"].to_array().empty()) {
            note += (note.empty() ? "" : "; ") + std::string("running: ") + join(row["running"].to_array().to_string_list(), ", ");
        }
        const std::string offered = available ? std::string(row["available"].is_string() ? row["available"].to_string() : "-") : std::string();
        print(std::format("{:<20} {:<28} {:<16} {}\n", row["id"].to_string(), installed_text(row), offered, note));
    }
}

void print_status(const JSONObject& status)
{
    const JSONValue& manifest = status["manifest"];
    print(std::format("MNE Launcher {} on {} {}, channel {}{}\n", status["launcher_version"].to_string(), status["platform"].to_string(), status["architecture"].to_string(),
                      status["channel"].to_string(), status["channel_managed"].to_bool() ? " (set by the administrator)" : ""));
    if (manifest.is_object()) {
        print(std::format("Manifest {} (serial {}, published {})\n", manifest["url"].to_string(), manifest["serial"].to_integer(), manifest["published"].to_string()));
    } else {
        print(std::format("No verified manifest yet ({})\n", status["manifest_url"].to_string()));
    }
    if (status["manifest_error"].is_object()) {
        print(std::format("Manifest not read now: {}\n", status["manifest_error"]["message"].to_string()));
    }
    for (const JSONValue& layout : status["layouts"].to_array()) {
        print(std::format("Components for {}: {}\n", layout["scope"].to_string() == "all" ? "everyone" : "you", layout["components"].to_string()));
    }
    if (!status["locked_out"].to_string().empty()) {
        print(std::format("Locked out: {}\n", status["locked_out"].to_string()));
    }
    print("\n");
    print_components(status["components"].to_array(), true);
}

void print_change(const JSONObject& result)
{
    for (const JSONValue& done : result["installed"].to_array()) {
        if (done["staged"].to_bool()) {
            print(std::format("staged {} {}: it is used from the next start\n", done["id"].to_string(), done["version"].to_string()));
        } else {
            print(std::format("installed {} {} ({}){}\n", done["id"].to_string(), done["version"].to_string(), done["scope"].to_string(),
                              done["previous"].to_string().empty() ? std::string() : std::format(", {} kept for rollback", done["previous"].to_string())));
        }
    }
    for (const JSONValue& id : result["unchanged"].to_array()) {
        print(std::format("{} is up to date\n", id.to_string()));
    }
    for (const JSONValue& old : result["superseded"].to_array()) {
        print(std::format("{} of the {} at {} is no longer used; remove it with what installed it\n", old["id"].to_string(), old["origin"].to_string(), old["location"].to_string()));
    }
    for (const JSONValue& id : result["removed"].to_array()) {
        print(std::format("removed {}\n", id.to_string()));
    }
    if (result.contains("freed_bytes")) {
        print(std::format("freed {}\n", human_size(result["freed_bytes"].to_integer())));
    }
    for (const JSONValue& done : result["repaired"].to_array()) {
        print(std::format("repaired {} {} ({} damaged files)\n", done["id"].to_string(), done["version"].to_string(), done["damaged"].to_array().size()));
    }
    for (const JSONValue& id : result["intact"].to_array()) {
        print(std::format("{} is intact\n", id.to_string()));
    }
    for (const JSONValue& done : result["rolled_back"].to_array()) {
        print(std::format("rolled {} back to {} ({} kept)\n", done["id"].to_string(), done["version"].to_string(), done["previous"].to_string()));
    }
}

int finish_change(const CommandLineParser& parser, const LauncherExpected<JSONObject>& result)
{
    if (!result) {
        return report(parser, result.error());
    }
    if (parser.json_output()) {
        parser.print_result(*result);
    } else {
        print_change(*result);
    }
    return kExitOk;
}

/** agents on|off|status: the consent switch that mne_mcp and the background process read. */
int agents(const CommandLineParser& parser, const std::vector<std::string>& args)
{
    if (args.size() != 1 || (args[0] != "on" && args[0] != "off" && args[0] != "status")) {
        return usage(parser, "agents takes on, off or status");
    }
    const std::filesystem::path settings = user_settings_file();
    const std::vector<std::filesystem::path> policies = policy_files();
    const McpClientHome home = McpClientHome::detect();
    JSONArray removed;
    if (args[0] != "status") {
        const bool allow = args[0] == "on";
        if (auto written = write_agent_consent(allow, settings, policies); !written) {
            return parser.fail("managed", written.error().what(), "The administrator's policy file decides it (agents.allowed).", kExitFailed);
        }
        if (!allow) {
            // Switching agents off takes the entries MNE-CPP wrote out of every client again
            for (const McpClient client : mcp_clients()) {
                if (auto change = remove_mcp_client_entry(client, home); change && change->change == McpEntryChange::Removed) {
                    removed.append(change->to_json());
                }
            }
        }
    }
    const AgentConsent consent = read_agent_consent(settings, policies);
    JSONArray clients;
    for (const McpClient client : mcp_clients()) {
        clients.append(mcp_client_state(client, home).to_json());
    }
    const bool on = consent.allowed.value_or(false);
    JSONObject result{{"agents", on ? "on" : "off"}, {"consent", consent.to_json()}, {"settings", utf8_from_path(settings)}, {"removed", removed}, {"clients", clients}};
    if (parser.json_output()) {
        parser.print_result(result);
        return kExitOk;
    }
    print(std::format("AI agents may {}use MNE-CPP apps{}.\n", on ? "" : "not ", consent.managed ? " (set by the administrator)" : ""));
    for (const JSONValue& change : removed) {
        print(std::format("removed the server \"mne\" from {}\n", change["config_file"].to_string()));
    }
    if (args[0] == "status") {
        for (const JSONValue& client : clients) {
            print(std::format("{:<16} {}\n", client["client"].to_string(), client["has_entry"].to_bool() ? "has the server \"mne\"" : (client["detected"].to_bool() ? "found" : "not found")));
        }
    }
    return kExitOk;
}

/** add-to and remove-from: the server "mne" (mne_mcp next to mne_launcher) in the configuration files of MCP clients. */
int mcp_clients_command(const CommandLineParser& parser, bool add, const std::vector<std::string>& names)
{
    if (names.empty()) {
        return usage(parser, std::format("{} takes MCP clients: claude-desktop, claude-code, vscode, cursor, lmstudio or all", add ? "add-to" : "remove-from"));
    }
    const McpClientHome home = McpClientHome::detect();
    std::vector<McpClient> clients;
    for (const std::string& name : names) {
        if (name == "all") {
            for (const McpClient client : mcp_clients()) {
                if (mcp_client_state(client, home).detected && std::ranges::find(clients, client) == clients.end()) {
                    clients.push_back(client);
                }
            }
        } else if (const std::optional<McpClient> client = parse_mcp_client(name)) {
            if (std::ranges::find(clients, *client) == clients.end()) {
                clients.push_back(*client);
            }
        } else {
            return usage(parser, std::format("unknown MCP client '{}' (one of claude-desktop, claude-code, vscode, cursor, lmstudio, all)", name));
        }
    }
    if (add) {
        const AgentConsent consent = read_agent_consent(user_settings_file(), policy_files());
        if (!consent.allowed.value_or(false)) {
            return parser.fail("agents_off", "AI agents may not use MNE-CPP apps yet, so no MCP client gets the server \"mne\"",
                               consent.managed ? "The administrator's policy file decides it." : std::format("Switch them on first: {} agents on.", kName), kExitFailed);
        }
    }
#if defined(_WIN32)
    const std::filesystem::path gateway = executable_dir() / "mne_mcp.exe";
#else
    const std::filesystem::path gateway = executable_dir() / "mne_mcp";
#endif
    const McpServerCommand command{.command = utf8_from_path(gateway), .args = {}};
    const bool dryRun = parser.is_set("dry-run");
    JSONArray changes;
    JSONArray errors;
    for (const McpClient client : clients) {
        auto change = add ? add_mcp_client_entry(client, home, command, dryRun) : remove_mcp_client_entry(client, home, dryRun);
        if (change) {
            changes.append(change->to_json());
        } else {
            errors.append(JSONObject{{"client", std::string(mcp_client_id(client))}, {"message", change.error().what()}});
        }
    }
    const JSONObject result{{"dry_run", dryRun}, {"changes", changes}, {"errors", errors}};
    if (parser.json_output()) {
        parser.print_result(result);
    } else {
        for (const JSONValue& change : changes) {
            print(std::format("{}: {} ({}){}\n", change["client"].to_string(), change["change"].to_string(), change["config_file"].to_string(), dryRun ? ", dry run" : ""));
        }
    }
    if (!errors.empty()) {
        return parser.fail("failed", std::format("{} of the clients' files could not be changed: {}", errors.size(), errors[0]["message"].to_string()), "", kExitFailed);
    }
    return kExitOk;
}

/** background on|off|status: the background process of MNE Launcher (mne_launcher_gui --background, T28.4). */
int background(const CommandLineParser& parser, const std::vector<std::string>& args, const Launcher& launcher)
{
    if (args.size() != 1 || (args[0] != "on" && args[0] != "off" && args[0] != "status")) {
        return usage(parser, "background takes on, off or status");
    }
    LauncherBackgroundControl control;
    control.state_file = LauncherBackgroundState::file_of(launcher.layout(InstallScope::User));
#if defined(_WIN32)
    control.program = executable_dir() / "mne_launcher_gui.exe";
#else
    control.program = executable_dir() / "mne_launcher_gui";
#endif
    control.settings_file = user_settings_file();
    control.policy_files = policy_files();
    control.autostart.dry_run = parser.is_set("dry-run");
    JSONObject result;
    if (args[0] == "status") {
        result = background_status(control);
    } else {
        if (args[0] == "off" && !control.autostart.dry_run) {
            if (auto asked = confirm(parser, "Turn the background process off (no update checks without the window, no MCP gateway)?")) {
                return *asked;
            }
        }
        auto changed = args[0] == "on" ? enable_background(control, true) : disable_background(control);
        if (!changed) {
            return report(parser, changed.error());
        }
        result = *changed;
    }
    if (parser.json_output()) {
        parser.print_result(result);
        return kExitOk;
    }
    const JSONValue& autostart = result["autostart"];
    print(std::format("The background process is {}{}; it {}.\n", result["enabled"].to_bool() ? "on" : "off", result["managed"].to_bool() ? " (set by the administrator)" : "",
                      result["running"].to_bool() ? std::format("runs (pid {})", result["pid"].to_integer()) : std::string("does not run")));
    print(std::format("Start at login: {} ({}{})\n", autostart["registered"].to_bool() ? "yes" : "no", autostart["location"].to_string(),
                      autostart["dry_run"].to_bool() && autostart["changed"].to_bool() ? ", dry run: not written" : ""));
    const JSONValue& schedule = result["schedule"];
    if (!schedule["last_check"].to_string().empty()) {
        print(std::format("Last update check {}, next {}\n", schedule["last_check"].to_string(), schedule["next_check"].to_string()));
    }
    if (!result["updates"].to_array().empty()) {
        print(std::format("Updates: {} ({} downloaded)\n", join(result["updates"].to_array().to_string_list(), ", "), result["downloaded"].to_array().size()));
    }
    return kExitOk;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser(
        "MNE Launcher without a window: installs, updates, removes, repairs and rolls back the components of MNE-CPP (applications, "
        "command-line tools, SDK, data, models, the Python environment and the shared runtime) from the signed manifest of a channel, "
        "into a versioned folder per component that is switched at once, for you (default) or for everyone. It never replaces a program "
        "that runs and changes nothing while MNE Scan acquires.\n\n"
        "Commands:\n"
        "  install <id>...          install components with their dependencies\n"
        "  ubm <size>               review (--dry-run) or download Meta FAIR's latest checkpoint (xtiny, tiny, small, base)\n"
        "  ubm list                 verify local checkpoint folders offline against their installation records\n"
        "  update [<id>...|--all]   update components (--all: every installed one)\n"
        "  remove <id>...           remove components the launcher installed\n"
        "  repair [<id>...]         check the files and install damaged components again\n"
        "  rollback <id>...         go back to the version before\n"
        "  status                   the channel, the manifest and every component\n"
        "  list [--available]       the installed components (and those that can be installed)\n"
        "  channel [stable|beta|nightly]   show or set the channel\n"
        "  scope [user|all]         show or set for whom new components are installed\n"
        "  agents on|off|status     let AI agents use MNE-CPP apps (off also removes the MCP client entries)\n"
        "  add-to <client>...       write the server \"mne\" into an MCP client (claude-desktop, claude-code, vscode, cursor, lmstudio, all)\n"
        "  remove-from <client>...  remove it again\n"
        "  background on|off|status the background process: update checks, downloads, the MCP gateway (on by default)\n"
        "  open <id> [args...]      start the program of an installed component\n\n"
        "Exit codes: 0 done, 1 failed, 2 usage (or a change without --yes and without a terminal), 3 not found or not installed, 4 a "
        "signature, checksum or manifest refused, 5 a program runs, MNE Scan acquires or another launcher works, 6 administrator rights "
        "needed, 7 manifest or download unavailable, 8 interrupted. With --json the result is one JSON object on standard output and an "
        "error one JSON object on standard error.");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_json_option();
    parser.add_progress_option();
    parser.add_positional_argument("command", "install, ubm, update, remove, repair, rollback, status, list, channel, scope, agents, add-to, remove-from, background or open.",
                                   CommandLineValueInfo::one_of({"install", "ubm", "update", "remove", "repair", "rollback", "status", "list", "channel", "scope", "agents", "add-to", "remove-from", "background", "open"}));
    parser.add_positional_argument("arguments", "Component ids, a channel, a scope, on|off|status, MCP clients or a component and its arguments.");
    parser.add_option({{"manifest"}, "The manifest: a URL or a file (mirrors, tests); default: the channel's on mne-cpp.github.io or the policy's.", "url|file", ""});
    parser.add_option({{"channel"}, "The channel for this run (stable, beta, nightly); 'channel <name>' keeps it.", "name", "", CommandLineValueInfo::one_of({"stable", "beta", "nightly"})});
    parser.add_option({{"scope"}, "For whom to install: user (default) or all (administrator rights).", "user|all", "", CommandLineValueInfo::one_of({"user", "all"})});
    parser.add_option({{"root"}, "Keep components and records in this folder instead of the scope's (portable installs, clusters, tests).", "dir", "", CommandLineValueInfo::output_file()});
    parser.add_option({{"discover"}, "Look for copies installed by native packages or by hand only in this folder; may be repeated.", "dir", "", CommandLineValueInfo{.type = CommandLineType::Path, .path = CommandLinePathRole::Input, .repeatable = true}});
    parser.add_option({{"wait"}, "Seconds to wait for running programs to close and an acquisition to end (default 0: refuse at once).", "s", "0", CommandLineValueInfo::number(0, 86400)});
    parser.add_option({{"all"}, "With update: every installed component with a newer version.", "", ""});
    parser.add_option({{"available"}, "With list: the components that can be installed too.", "", ""});
    parser.add_option({{"offline"}, "With status: use the last verified manifest; fetch nothing.", "", ""});
    parser.add_option({{"yes"}, "Change without asking (needed without a terminal).", "", ""});
    parser.add_option({{"dry-run"}, "With ubm: review the revision and licence without fetching weights. With add-to, remove-from and background: report what would change and write nothing.", "", ""});
    parser.add_option({{"accept-license"}, "With ubm: model id, e.g. universal-brain-xtiny. Requires personal confirmation in a terminal.", "id", ""});
    parser.add_option({{"registry-json"}, "Write the launcher.* commands of the registry as JSON to this file and exit.", "file", "", CommandLineValueInfo::output_file()});
    parser.set_effects({"observe", "configure", "network", "write_file"});
    if (!parser.parse(argc, argv)) {
        return usage(parser, parser.error_text());
    }
    if (parser.describe_requested()) {
        print(JSONDocument(parser.describe_json(kName, MNE_CPP_VERSION)).to_json() + "\n");
        return kExitOk;
    }
    if (parser.is_set("help")) {
        print(parser.help_text(kName));
        return kExitOk;
    }
    if (parser.is_set("version")) {
        print(std::format("{} {}\n", kName, MNE_CPP_VERSION));
        return kExitOk;
    }

    Launcher::Options options;
    options.manifest_url = parser.value("manifest");
    if (parser.is_set("channel")) {
        options.channel = parse_launcher_channel(parser.value("channel"));
    }
    if (parser.is_set("root")) {
        const std::filesystem::path root = std::filesystem::absolute(path_from_utf8(parser.value("root")));
        options.user_layout = InstallLayout::at_root(root, InstallScope::User);
        options.system_layout = InstallLayout::at_root(root, InstallScope::AllUsers);
        options.discovery_roots = std::vector<std::filesystem::path>{};
    }
    if (parser.is_set("discover")) {
        std::vector<std::filesystem::path> roots;
        for (const std::string& dir : parser.values("discover")) {
            roots.push_back(std::filesystem::absolute(path_from_utf8(dir)));
        }
        options.discovery_roots = roots;
    }
#if defined(_WIN32)
    options.self_executable = executable_dir() / "mne_launcher.exe";
#else
    options.self_executable = executable_dir() / kName;
#endif
    auto launcher = std::make_shared<Launcher>(options);

    if (parser.is_set("registry-json")) {
        CommandRegistry registry;
        if (auto added = add_launcher_commands(registry, launcher); !added) {
            return parser.fail("failed", added.error().message, "", kExitFailed);
        }
        if (auto written = write_text_file(path_from_utf8(parser.value("registry-json")), JSONDocument(registry.to_json()).to_json()); !written) {
            return parser.fail(written.error(), kExitFailed);
        }
        return kExitOk;
    }

    const std::vector<std::string>& positional = parser.positional_arguments();
    if (positional.empty()) {
        return usage(parser, "a command is missing");
    }
    const std::string& command = positional.front();
    const std::vector<std::string> args(positional.begin() + 1, positional.end());
    std::signal(SIGINT, on_interrupt);

    if (command == "ubm") {
        return download_ubm(parser, *launcher, args);
    }
    if (parser.is_set("accept-license")) {
        return usage(parser, "--accept-license is for the ubm command only.");
    }

    // A version of the launcher staged by the last update is switched to now
    if (auto applied = launcher->apply_staged_update(); applied && applied->has_value() && !parser.json_output()) {
        std::fputs(std::format("{}: switched to MNE Launcher {}, staged by the last update\n", kName, **applied).c_str(), stderr);
    }

    if (command == "status" || command == "list") {
        if (!args.empty()) {
            return usage(parser, std::format("{} takes no arguments", command));
        }
        const bool available = command == "status" || parser.is_set("available");
        const bool online = command == "status" ? !parser.is_set("offline") : parser.is_set("available");
        JSONObject status = launcher->status(online, make_task(parser));
        if (command == "list") {
            JSONArray rows;
            for (const JSONValue& row : status["components"].to_array()) {
                if (available || !row["installed"].is_null()) {
                    rows.append(row);
                }
            }
            status = JSONObject{{"channel", status["channel"]}, {"components", rows}};
        }
        if (parser.json_output()) {
            parser.print_result(status);
        } else if (command == "status") {
            print_status(status);
        } else {
            print_components(status["components"].to_array(), available);
        }
        return kExitOk;
    }
    if (command == "channel" || command == "scope") {
        if (args.size() > 1) {
            return usage(parser, std::format("{} takes at most one value", command));
        }
        if (!args.empty()) {
            LauncherExpected<void> set;
            if (command == "channel") {
                const std::optional<LauncherChannel> channel = parse_launcher_channel(args[0]);
                if (!channel) {
                    return usage(parser, std::format("'{}' is none of stable, beta, nightly", args[0]));
                }
                set = launcher->set_channel(*channel);
            } else {
                const std::optional<InstallScope> scope = parse_install_scope(args[0]);
                if (!scope) {
                    return usage(parser, std::format("'{}' is neither user nor all", args[0]));
                }
                set = launcher->set_default_scope(*scope);
            }
            if (!set) {
                return report(parser, set.error());
            }
        }
        const JSONObject result = command == "channel"
            ? JSONObject{{"channel", std::string(launcher_channel_name(launcher->channel()))}, {"managed", launcher->channel_managed()}}
            : JSONObject{{"scope", std::string(install_scope_name(launcher->default_scope()))}};
        if (parser.json_output()) {
            parser.print_result(result);
        } else {
            print(std::format("{}\n", command == "channel" ? result["channel"].to_string() : result["scope"].to_string()));
        }
        return kExitOk;
    }
    if (command == "agents") {
        return agents(parser, args);
    }
    if (command == "add-to" || command == "remove-from") {
        return mcp_clients_command(parser, command == "add-to", args);
    }
    if (command == "background") {
        return background(parser, args, *launcher);
    }
    if (command == "open") {
        if (args.empty()) {
            return usage(parser, "open takes the component to open");
        }
        auto opened = launcher->open(args[0], std::vector<std::string>(args.begin() + 1, args.end()));
        if (!opened) {
            return report(parser, opened.error());
        }
        if (parser.json_output()) {
            parser.print_result(*opened);
        } else {
            print(std::format("started {} (pid {})\n", (*opened)["program"].to_string(), (*opened)["pid"].to_integer()));
        }
        return kExitOk;
    }

    const LauncherTask task = make_task(parser);
    if (command == "install") {
        if (args.empty()) {
            return usage(parser, "install takes the components to install");
        }
        const std::optional<InstallScope> scope = parser.is_set("scope") ? parse_install_scope(parser.value("scope")) : std::nullopt;
        if (auto asked = confirm(parser, std::format("Install {}{}?", join(args, ", "), scope == InstallScope::AllUsers ? " for everyone" : ""))) {
            return *asked;
        }
        return finish_change(parser, launcher->install(args, scope, task));
    }
    if (command == "update") {
        if (args.empty() == !parser.is_set("all")) {
            return usage(parser, "update takes the components to update, or --all");
        }
        if (auto asked = confirm(parser, args.empty() ? std::string("Update every installed component?") : std::format("Update {}?", join(args, ", ")))) {
            return *asked;
        }
        return finish_change(parser, launcher->update(args, task));
    }
    if (command == "remove" || command == "rollback") {
        if (args.empty()) {
            return usage(parser, std::format("{} takes the components", command));
        }
        if (auto asked = confirm(parser, std::format("{} {}?", command == "remove" ? "Remove" : "Roll back", join(args, ", ")))) {
            return *asked;
        }
        return finish_change(parser, command == "remove" ? launcher->remove(args, task) : launcher->rollback(args, task));
    }
    if (command == "repair") {
        if (auto asked = confirm(parser, std::format("Repair {}?", args.empty() ? std::string("every component the launcher installed") : join(args, ", ")))) {
            return *asked;
        }
        return finish_change(parser, launcher->repair(args, task));
    }
    return usage(parser, std::format("unknown command '{}'", command));
}
