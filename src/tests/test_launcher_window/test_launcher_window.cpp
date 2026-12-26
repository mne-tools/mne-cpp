//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_launcher_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests MNE Launcher's window without a toolkit (T28.3): the catalog (order, search, kinds, progress), the
 *           session (refresh on its thread, the progress of jobs, cancel, the agent consent and the MCP clients, the
 *           background settings), the window on the shared frame driven by its commands and by clicks (install,
 *           update, open, the "..." menu, the channel, the settings), the palette, the icons and the tray image -
 *           against a local catalog signed with a key made at test time; no network, no real home folder.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/launcher_repository.h"
#include "../common/mne_test.h"
#include "../common/windows_children.h"
#include <launcher_catalog.h>
#include <launcher_catalog_figure.h>
#include <launcher_environment.h>
#include <launcher_service.h>
#include <launcher_session.h>
#include <launcher_window.h>
#include <mne/base/byte_stream.h>
#include <mne/base/process.h>
#include <mne/base/running_process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/agent_grant.h>
#include <mne/engine/launcher/launcher.h>
#include <mne/engine/launcher/launcher_background.h>
#include <mne/engine/mcp_clients.h>
#include <mne/engine/user_settings.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/workbench/panel_dock.h>
#include <mne/viz/workbench/tray_icon.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using mne::test::FakeComponent;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace mne
{
std::span<const std::uint8_t> launcher_icon_png();
} // namespace mne

namespace
{

constexpr const char* kSleepChild = "--sleep-child";
/** Set for the programs the test starts: a copy of it that the window opens (without arguments) ends at once. */
constexpr const char* kChildVariable = "MNE_CPP_TEST_LAUNCHER_WINDOW_CHILD";

#if defined(__APPLE__)
constexpr bool kMacOS = true;
#else
constexpr bool kMacOS = false;
#endif

#if defined(_WIN32)
constexpr const char* kSelf = "test_launcher_window.exe";
#else
constexpr const char* kSelf = "test_launcher_window";
#endif

std::filesystem::path self()
{
    return executable_dir() / kSelf;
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

/** An application whose program is @p program (program_bytes(): opened by the test, it ends at once). */
FakeComponent app_component(const std::string& id, const std::string& version, const std::string& program)
{
    return FakeComponent{.id = id,
                         .version = version,
                         .kind = "application",
                         .files = {{"bin/" + std::string(kSelf), program}},
                         .dependencies = {{"runtime", version}},
                         .executables = {"test_launcher_window"}};
}

/**
 * @return The program of an application component: on Windows this test (kChildVariable ends it at once), elsewhere
 *         a script that ends at once: what is opened does not matter, and a script spares copying and launching an
 *         executable of the build from a temporary folder.
 */
std::string program_bytes()
{
#if defined(_WIN32)
    return read_file_bytes(self())
        .transform([](const std::vector<std::byte>& bytes) {
            return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
        })
        .value_or(std::string());
#else
    return "#!/bin/sh\nexit 0\n";
#endif
}

/** The environment of a test: everything in @p root, the catalog of @p manifest trusted by @p seed. */
LauncherEnvironment environment_of(const std::filesystem::path& root, const std::filesystem::path& manifest, const Ed25519Seed& seed, std::vector<std::string>* opened = nullptr)
{
    LauncherEnvironment environment = LauncherEnvironment::detect(root / "components", utf8_from_path(manifest));
    environment.launcher.settings_file = root / "settings.json";
    environment.launcher.use_policy_files = false;
    environment.launcher.trusted_keys = {mne::test::trusted(seed)};
    environment.launcher.launcher_version = "3.0.0";
    environment.gateway = root / "bin" / "mne_mcp";
    environment.program = root / "bin" / "mne_launcher_gui";
    environment.open_url = [opened](const std::string& url) {
        if (opened != nullptr) {
            opened->push_back(url);
        }
    };
    return environment;
}

/** Hands what the session posts to an application while it lives; nothing afterwards. */
class SessionPosting
{
public:
    SessionPosting(LauncherSession& session, viz::Application& application)
    : m_session(session)
    {
        session.set_post([&application](std::function<void()> task) { application.post(std::move(task)); });
    }
    ~SessionPosting()
    {
        m_session.close();
    }
    SessionPosting(const SessionPosting&) = delete;
    SessionPosting& operator=(const SessionPosting&) = delete;
    SessionPosting(SessionPosting&&) = delete;
    SessionPosting& operator=(SessionPosting&&) = delete;

private:
    LauncherSession& m_session;
};

/** Turns the background process on or off in the settings of @p environment. */
void set_background(const LauncherEnvironment& environment, bool on)
{
    std::ignore = write_setting(environment.settings(), "launcher", "background", on);
}

/** A status as Launcher::status() reports it. */
JSONObject status_of(const JSONArray& components)
{
    return JSONObject{{"channel", "beta"},
                      {"channel_managed", false},
                      {"default_scope", "user"},
                      {"layouts", JSONArray{JSONObject{{"scope", "user"}, {"components", "/home/me/MNE-CPP"}}}},
                      {"launcher_version", "3.0.0"},
                      {"manifest", JSONObject{{"serial", 2}, {"published", "2026-12-12T06:00:00Z"}, {"url", "x"}}},
                      {"locked_out", ""},
                      {"components", components}};
}

JSONObject row_of(const std::string& id, const std::string& kind, const std::string& available, const std::string& installed, bool update = false)
{
    JSONObject row{{"id", id},
                   {"name", id == "runtime" ? std::string("MNE-CPP runtime") : "MNE " + id},
                   {"kind", kind},
                   {"description", "The " + id + "."},
                   {"available", available.empty() ? JSONValue(nullptr) : JSONValue(available)},
                   {"download_size", std::int64_t{2500000}},
                   {"for_this_computer", true},
                   {"release_notes_url", "https://example.org/notes"},
                   {"installed", nullptr},
                   {"update_available", update},
                   {"update_downloaded", update},
                   {"running", JSONArray{}}};
    if (!installed.empty()) {
        row.insert("installed", JSONObject{{"current", installed}, {"previous", "0.9.0"}, {"origin", "launcher"}, {"scope", "user"}});
    }
    return row;
}

/** Runs what was posted until @p done holds or 20 s are over. */
bool drain(std::vector<std::function<void()>>& posted, std::mutex& mutex, const std::function<bool()>& done)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < until) {
        std::vector<std::function<void()>> tasks;
        {
            const std::lock_guard lock(mutex);
            tasks.swap(posted);
        }
        for (const std::function<void()>& task : tasks) {
            task();
        }
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

/** Runs the frame until @p done holds or 30 s are over. */
bool pump(viz::ApplicationFrame& frame, const std::function<bool()>& done)
{
    static std::int64_t now = 1000;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < until) {
        now += 50;
        frame.update(now);
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

/** @return Whether a program of @p folder runs. */
bool runs_from(const std::filesystem::path& folder)
{
    std::error_code ec;
    const std::string prefix = utf8_from_path(std::filesystem::weakly_canonical(folder, ec));
    return std::ranges::any_of(running_processes(), [&prefix](const RunningProcess& process) { return utf8_from_path(process.executable.lexically_normal()).starts_with(prefix); });
}

/** Waits for a job of the application to end. @return Its status. */
std::optional<viz::JobStatus> finish(viz::Application& application, viz::ApplicationFrame& frame, const CommandOutcome& started)
{
    if (!started || !(*started)["job"].is_string()) {
        return std::nullopt;
    }
    const std::string job = (*started)["job"].to_std_string();
    pump(frame, [&]() {
        const std::optional<viz::JobStatus> status = application.job(job);
        return !status || status->state != viz::JobState::Running;
    });
    return application.job(job);
}

/** What the fake tray icon was given and what it answers. */
struct FakeTrayLog
{
    std::vector<std::vector<viz::TrayMenuItem>> menus;
    std::vector<std::string> tooltips;
    int icons = 0;
    int waits = 0;
};

FakeTrayLog g_tray;

/** A tray icon that records and chooses Check for updates, then Quit. */
class FakeTray final : public viz::TrayIcon
{
public:
    void set_menu(const std::vector<viz::TrayMenuItem>& items) override
    {
        g_tray.menus.push_back(items);
    }
    void set_tooltip(const std::string& tooltip) override
    {
        g_tray.tooltips.push_back(tooltip);
    }
    void set_icon(const viz::Image& icon) override
    {
        g_tray.icons += icon.width > 0 ? 1 : 0;
    }
    std::optional<std::string> wait(std::chrono::milliseconds timeout) override
    {
        ++g_tray.waits;
        std::this_thread::sleep_for(std::min(timeout, std::chrono::milliseconds(5)));
        if (g_tray.waits == 2) {
            return std::string("check");
        }
        return g_tray.waits >= 4 ? std::optional<std::string>("quit") : std::nullopt;
    }
};

std::unique_ptr<viz::TrayIcon> make_no_tray(const viz::TrayIconOptions& /*options*/)
{
    return nullptr;
}

std::unique_ptr<viz::TrayIcon> make_fake_tray(const viz::TrayIconOptions& options)
{
    g_tray.tooltips.push_back(options.tooltip);
    return std::make_unique<FakeTray>();
}

/** What the window's fake tray icon was given, and the entries the test chooses. */
struct WindowTrayLog
{
    std::vector<std::vector<viz::TrayMenuItem>> menus;
    std::vector<std::string> tooltips;
    std::vector<std::string> choices;
    int shown = 0;
    int made = 0;
};

WindowTrayLog g_window;

/** A tray icon of the window: hands out the entries the test chose, one a frame. */
class WindowTray final : public viz::TrayIcon
{
public:
    void set_menu(const std::vector<viz::TrayMenuItem>& items) override
    {
        g_window.menus.push_back(items);
    }
    void set_tooltip(const std::string& tooltip) override
    {
        g_window.tooltips.push_back(tooltip);
    }
    void set_icon(const viz::Image& /*icon*/) override
    {
    }
    std::optional<std::string> wait(std::chrono::milliseconds timeout) override
    {
        if (timeout.count() != 0 || g_window.choices.empty()) {
            return std::nullopt;
        }
        std::string chosen = g_window.choices.front();
        g_window.choices.erase(g_window.choices.begin());
        return chosen;
    }
    void show_windows() override
    {
        ++g_window.shown;
    }
};

std::unique_ptr<viz::TrayIcon> make_window_tray(const viz::TrayIconOptions& options)
{
    ++g_window.made;
    g_window.menus.push_back(options.menu);
    g_window.tooltips.push_back(options.tooltip);
    return std::make_unique<WindowTray>();
}

/** @return Whether the last menu has an entry @p id saying @p label (any label if empty). */
bool has_entry(std::string_view id, std::string_view label = {})
{
    return !g_window.menus.empty() &&
        std::ranges::any_of(g_window.menus.back(), [&](const viz::TrayMenuItem& item) { return item.id == id && (label.empty() || item.label == label); });
}

/** A click on a control of the catalog figure, where it was drawn last. */
bool click(LauncherCatalogFigure& figure, std::string_view action, std::string_view id = {})
{
    const std::optional<viz::Rect> target = figure.target(action, id);
    if (!target) {
        return false;
    }
    const viz::Point centre{target->x + target->width / 2.0, target->y + target->height / 2.0};
    figure.hover(centre);
    figure.press(centre, viz::Modifier::None);
    figure.release(centre);
    return true;
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests the catalog, the session and the window of MNE Launcher.
 */
class TestLauncherWindow
{
public:
    void catalogOrdersFiltersAndTracksProgress();
    void sessionRefreshesAndReportsJobs();
    void windowDrivesTheCatalogWithCommandsAndClicks();
    void reviewsModelInSettings();
    void drawsIconsAndTheTrayImage();
    void runsTheBackgroundWithATrayIcon();
    void managesItselfFromTheMenuBar();
};

//=============================================================================================================

void TestLauncherWindow::catalogOrdersFiltersAndTracksProgress()
{
    LauncherCatalog catalog;
    catalog.set_status(status_of(JSONArray{row_of("runtime", "runtime", "3.0.1", "3.0.0", true), row_of("tools", "tool", "3.0.1", "3.0.0", true),
                                           row_of("scan", "application", "3.0.1", ""), row_of("analyze", "application", "3.0.1", "3.0.0", true),
                                           row_of("launcher", "application", "3.0.1", "3.0.1"), row_of("sample-data", "data", "3.0.1", ""),
                                           row_of("models", "model", "", "")}));
    MNE_COMPARE(catalog.channel(), std::string("beta"));
    MNE_COMPARE(catalog.components_folder(), std::string("/home/me/MNE-CPP"));
    MNE_COMPARE(catalog.published(), std::string("2026-12-12T06:00:00Z"));
    MNE_COMPARE(catalog.launcher_version(), std::string("3.0.0"));
    MNE_VERIFY(catalog.manifest_error().empty() && catalog.locked_out().empty() && !catalog.channel_managed());
    MNE_COMPARE(catalog.default_scope(), std::string("user"));
    // Installed: the applications, the tools, the runtime last; MNE Launcher itself is not among them
    std::vector<std::string> installed;
    for (const LauncherCard* card : catalog.installed()) {
        installed.push_back(card->id);
    }
    MNE_COMPARE(installed, (std::vector<std::string>{"analyze", "tools", "runtime"}));
    MNE_VERIFY(catalog.find("launcher") == nullptr);
    MNE_VERIFY(catalog.self() != nullptr && catalog.self()->installed == "3.0.1");
    MNE_VERIFY(catalog.self_update().empty());
    MNE_COMPARE(catalog.to_json()["self"]["installed"].to_std_string(), std::string("3.0.1"));
    std::vector<std::string> available;
    for (const LauncherCard* card : catalog.available()) {
        available.push_back(card->id);
    }
    MNE_COMPARE(available, (std::vector<std::string>{"scan", "sample-data", "models"}));
    MNE_COMPARE(catalog.updates(), (std::vector<std::string>{"runtime", "tools", "analyze"}));
    // What each card offers
    MNE_COMPARE(catalog.find("analyze")->primary(), std::string("update"));
    MNE_COMPARE(catalog.find("tools")->primary(), std::string("update"));
    MNE_COMPARE(catalog.find("scan")->primary(), std::string("install"));
    MNE_COMPARE(catalog.find("models")->primary(), std::string("unavailable"));
    MNE_VERIFY(catalog.find("analyze")->opens() && !catalog.find("tools")->opens());
    MNE_COMPARE(catalog.find("analyze")->previous, std::string("0.9.0"));
    MNE_VERIFY(catalog.find("nothing") == nullptr);
    // A search keeps what contains every word; kinds narrow it
    catalog.set_query("MNE ANALYZE");
    MNE_COMPARE(catalog.installed().size(), std::size_t{1});
    catalog.set_query("");
    catalog.set_show("tools");
    MNE_COMPARE(catalog.installed().size(), std::size_t{2});
    catalog.set_show("data");
    MNE_COMPARE(catalog.available().size(), std::size_t{2});
    catalog.set_show("applications");
    MNE_COMPARE(catalog.available().size(), std::size_t{1});
    catalog.set_show("whatever");
    MNE_COMPARE(catalog.show(), std::string("all"));
    catalog.set_layout(CatalogLayout::List);
    MNE_COMPARE(std::string(catalog_layout_name(catalog.layout())), std::string("list"));
    MNE_COMPARE(parse_catalog_layout("grid").value_or(CatalogLayout::List), CatalogLayout::Grid);
    MNE_VERIFY(!parse_catalog_layout("table").has_value());
    catalog.set_selected("nothing");
    MNE_VERIFY(catalog.selected().empty());
    catalog.set_selected("scan");
    MNE_COMPARE(catalog.selected(), std::string("scan"));

    // Progress of a job: queued, a stage, a dependency done when the next reports, the end
    catalog.begin({"analyze"}, "launcher-1");
    MNE_VERIFY(catalog.busy() && catalog.find("analyze")->stage == "queued");
    catalog.progress("runtime", "switch", -1.0, "switching");
    MNE_COMPARE(catalog.find("runtime")->job, std::string("dependency"));
    catalog.progress("analyze", "download", 2.0, "downloading");
    MNE_VERIFY(!catalog.find("runtime")->busy());
    MNE_COMPARE(catalog.find("analyze")->fraction, 1.0);
    // A new status keeps the progress; a newer launcher is its own update, not one of the catalog's
    catalog.set_status(status_of(JSONArray{row_of("analyze", "application", "3.0.1", "3.0.0", true), row_of("launcher", "application", "3.0.2", "3.0.1", true)}));
    MNE_COMPARE(catalog.find("analyze")->stage, std::string("download"));
    MNE_COMPARE(catalog.self_update(), std::string("3.0.2"));
    MNE_COMPARE(catalog.updates(), std::vector<std::string>{"analyze"});
    MNE_VERIFY(catalog.selected().empty());
    const JSONObject json = catalog.to_json();
    MNE_COMPARE(json["busy"].to_array().size(), std::size_t{1});
    MNE_COMPARE(json["layout"].to_std_string(), std::string("list"));
    catalog.end("launcher-1");
    MNE_VERIFY(!catalog.busy());
    MNE_COMPARE(catalog.find("analyze")->to_json()["primary"].to_std_string(), std::string("update"));

    // Only a check online claims anything of the catalog (LA-003): unchecked, current, stale, unavailable
    LauncherCatalog checked;
    checked.set_status(status_of(JSONArray{}));
    MNE_COMPARE(checked.state(), CatalogState::Unchecked);
    JSONObject online = status_of(JSONArray{});
    online.insert("online", true);
    checked.set_status(online);
    MNE_COMPARE(checked.state(), CatalogState::Current);
    MNE_COMPARE(checked.to_json()["catalog"].to_std_string(), std::string("current"));
    online.insert("manifest_error", JSONObject{{"message", "the beta channel has no catalog at x"}, {"hint", "Choose another channel"}, {"details", JSONObject{{"reason", "not_published"}}}});
    checked.set_status(online);
    MNE_COMPARE(checked.state(), CatalogState::Stale);
    MNE_VERIFY(checked.manifest_unpublished() && checked.manifest_hint() == "Choose another channel");
    online.remove("manifest");
    checked.set_status(online);
    MNE_COMPARE(checked.state(), CatalogState::Unavailable);
    // Another channel starts unchecked
    online.insert("channel", "nightly");
    online.insert("online", false);
    checked.set_status(online);
    MNE_COMPARE(checked.state(), CatalogState::Unchecked);
    MNE_VERIFY(checked.manifest_error().empty() && !checked.manifest_unpublished());

    // Sizes for people
    MNE_COMPARE(launcher_size_text(512), std::string("512 B"));
    MNE_COMPARE(launcher_size_text(820000), std::string("820 KB"));
    MNE_COMPARE(launcher_size_text(48200000), std::string("48.2 MB"));
    MNE_COMPARE(launcher_size_text(1650000000), std::string("1.6 GB"));
}

//=============================================================================================================

void TestLauncherWindow::sessionRefreshesAndReportsJobs()
{
    const TemporaryDirectory dir("test_launcher_window");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path manifest = mne::test::publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0")}, 1, seed);
    std::mutex mutex;
    std::vector<std::function<void()>> posted;
    LauncherSession session(environment_of(dir.path(), manifest, seed));
    session.set_post([&](std::function<void()> task) {
        const std::lock_guard lock(mutex);
        posted.push_back(std::move(task));
    });
    std::vector<LauncherSession::Change> changes;
    const int listener = session.add_listener([&changes](LauncherSession::Change change) { changes.push_back(change); });

    // The status is read on the session's thread and handed over through the post function
    session.refresh(true);
    MNE_VERIFY(drain(posted, mutex, [&]() { return !session.refreshing() && session.catalog().cards().size() == 2; }));
    MNE_VERIFY(std::ranges::find(changes, LauncherSession::Change::Catalog) != changes.end());
    MNE_COMPARE(session.catalog().find("tools")->primary(), std::string("install"));

    // A job's task: its progress reaches the catalog on the window's thread, its end the listener
    const std::string job = session.next_job();
    MNE_VERIFY(job != session.next_job());
    LauncherTask task = session.task_for(job, {"tools"});
    std::string ended;
    session.set_job_listener([&ended](const std::string& command, const CommandOutcome& outcome) { ended = command + (outcome ? ":ok" : ":failed"); });
    MNE_VERIFY(drain(posted, mutex, [&]() { return session.catalog().find("tools")->busy(); }));
    const LauncherExpected<JSONObject> installed = session.launcher()->install({"tools"}, std::nullopt, task);
    MNE_VERIFY2(installed, installed ? "" : installed.error().message.c_str());
    MNE_VERIFY(drain(posted, mutex, [&]() { return !session.catalog().find("tools")->stage.empty() && session.catalog().find("tools")->stage != "queued"; }));
    session.job_ended(job, "launcher.install", CommandOutcome(JSONValue(*installed)));
    MNE_VERIFY(drain(posted, mutex, [&]() { return ended == "launcher.install:ok" && !session.refreshing() && session.catalog().find("tools")->is_installed(); }));
    MNE_VERIFY(!session.catalog().busy());
    // A cancelled job stops at its next step
    const std::string second = session.next_job();
    const LauncherTask cancelled = session.task_for(second, {"tools"});
    MNE_VERIFY(!cancelled.cancelled());
    session.cancel(second);
    MNE_VERIFY(cancelled.cancelled());
    session.cancel("unknown");
    session.refresh_now(false);
    MNE_VERIFY(session.catalog().find("runtime")->is_installed());

    // The agent consent and the MCP clients, in the root's home
    MNE_VERIFY(!session.agents().allowed.value_or(false));
    MNE_VERIFY(!session.add_to_client(McpClient::ClaudeDesktop).has_value());
    MNE_VERIFY(session.set_agents(true).has_value());
    MNE_VERIFY(session.agents().allowed.value_or(false));
    const Expected<McpClientEdit> added = session.add_to_client(McpClient::ClaudeDesktop);
    MNE_VERIFY2(added, added ? "" : added.error().what());
    MNE_VERIFY(utf8_from_path(added->config_file).starts_with(utf8_from_path(dir.path() / "components" / "home")));
    MNE_VERIFY(std::ranges::any_of(session.clients(), [](const McpClientState& state) { return state.client == McpClient::ClaudeDesktop && state.has_entry; }));
    MNE_VERIFY(session.remove_from_client(McpClient::ClaudeDesktop).has_value());
    MNE_VERIFY(session.add_to_client(McpClient::VSCode).has_value());
    // Agents off takes the entries out again
    MNE_VERIFY(session.set_agents(false).has_value());
    MNE_VERIFY(std::ranges::none_of(session.clients(), [](const McpClientState& state) { return state.has_entry; }));
    MNE_VERIFY(std::ranges::find(changes, LauncherSession::Change::Consent) != changes.end());

    // The background process: its settings in settings.json, its files in the root
    MNE_VERIFY(session.set_background_setting("background_downloads", "always").has_value());
    MNE_VERIFY(session.set_background_setting("background_install", true).has_value());
    MNE_VERIFY(!session.set_background_setting("colour", true).has_value());
    const JSONObject background = session.background_status();
    MNE_COMPARE(background["settings"]["downloads"].to_std_string(), std::string("always"));
    MNE_VERIFY(background["settings"]["install"].to_bool());
    MNE_VERIFY(utf8_from_path(session.background()->state_file).find("launcher-state") != std::string::npos);
    MNE_COMPARE(session.background()->arguments.size(), std::size_t{3});
    session.changed(LauncherSession::Change::Background);
    MNE_VERIFY(std::ranges::find(changes, LauncherSession::Change::Background) != changes.end());
    MNE_COMPARE(session.environment().launcher.user_layout.components, dir.path() / "components");

    // After close nothing posted runs
    session.remove_listener(listener);
    session.close();
    session.refresh(false);
    MNE_VERIFY(drain(posted, mutex, [&]() { return !session.refreshing(); }));
    MNE_VERIFY(posted.empty());

    // A root from the environment variable, as the gateway starts the program
#if defined(_WIN32)
    _putenv_s("MNE_LAUNCHER_ROOT", utf8_from_path(dir.path() / "elsewhere").c_str());
#else
    setenv("MNE_LAUNCHER_ROOT", utf8_from_path(dir.path() / "elsewhere").c_str(), 1);
#endif
    const LauncherEnvironment fromVariable = LauncherEnvironment::detect();
    MNE_COMPARE(fromVariable.launcher.user_layout.components, dir.path() / "elsewhere");
    MNE_COMPARE(fromVariable.autostart.root, dir.path() / "elsewhere" / "home");
#if defined(_WIN32)
    _putenv_s("MNE_LAUNCHER_ROOT", "");
#else
    unsetenv("MNE_LAUNCHER_ROOT");
#endif
    const LauncherEnvironment own = LauncherEnvironment::detect();
    MNE_VERIFY(own.autostart.root.empty());
    MNE_VERIFY(own.background().arguments == std::vector<std::string>{"--background"});
    MNE_VERIFY(!own.policies().empty());
    MNE_COMPARE(own.settings(), user_settings_file());
    // In an app bundle of macOS the other programs lie beside the bundle
    const std::filesystem::path bin = dir.path() / "bin";
    MNE_COMPARE(launcher_programs_dir(bin / "mne_launcher_gui.app" / "Contents" / "MacOS"), bin);
    MNE_COMPARE(launcher_programs_dir(bin), bin);
    MNE_COMPARE(launcher_programs_dir(bin / "Contents" / "MacOS"), bin / "Contents" / "MacOS");
}

//=============================================================================================================

void TestLauncherWindow::reviewsModelInSettings()
{
    const TemporaryDirectory dir("test_launcher_ubm_window");
    MNE_VERIFY(dir.is_valid());
    const auto seed = mne::test::make_test_key();
    const auto manifest = mne::test::publish(dir.path() / "repo", {runtime("1.0.0")}, 1, seed);
    LauncherSession session(environment_of(dir.path(), manifest, seed));
    viz::Application application(launcher_application_description(), dir.path() / "window");
    SessionPosting post(session, application);
    MNE_VERIFY(register_launcher_commands(application, session));
    std::unique_ptr<LauncherWindow> owner;
    viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
    owner = std::make_unique<LauncherWindow>(frame, application, session);
    frame.start();
    MNE_VERIFY(pump(frame, [&]() { return !session.refreshing() && !session.catalog().cards().empty(); }));
    const std::string config = R"({"test":true})";
    const std::string payload = "synthetic checkpoint";
    session.launcher()->set_text_fetcher([config, payload](const std::string& url, auto, const auto&) -> Expected<std::string> {
        if (url.ends_with("config.json"))
            return config;
        return JSONDocument(mne::test::ubm_metadata("tiny", std::string(40, 'c'), config, payload)).to_json();
    });
    session.launcher()->set_file_fetcher([config, payload](const std::string& url, const std::filesystem::path& part, const auto& progress, const auto&) -> Expected<void> {
        const auto& contents = url.ends_with("config.json") ? config : payload;
        progress(contents.size());
        return write_text_file(part, contents);
    });
    MNE_VERIFY(owner->chrome_command("rail.settings"));
    auto* settings = owner->settings_form();
    MNE_VERIFY(settings);
    settings->set_value("ubm_size", std::string("tiny"));
    const auto review = [&]() {
        settings->trigger("ubm_download");
        return pump(frame, [&]() { return frame.shell().dialog() && frame.shell().dialog()->id == "launcher.ubm"; });
    };
    MNE_VERIFY(review());
    MNE_VERIFY(frame.shell().dialog()->acknowledgement.contains("CC BY-NC 4.0"));
    const auto target = session.launcher()->layout(InstallScope::User).state / "models" / ("universal-brain-tiny-" + std::string(40, 'c')) / "model.safetensors";
    frame.shell().trigger("dialog.confirm.launcher.ubm");
    MNE_VERIFY(frame.shell().dialog() && !std::filesystem::exists(target));
    if (const char* output = std::getenv("MNE_CPP_FIGURE_DIR"); output && *output) {
        const auto file = path_from_utf8(output) / "ubm-review.png";
        MNE_VERIFY(application.run("ui.screenshot", JSONObject{{"file", utf8_from_path(file)}, {"width", 1440}, {"height", 900}}));
    }
    frame.shell().trigger("dialog.cancel.launcher.ubm");
    MNE_VERIFY(!std::filesystem::exists(target) && !frame.shell().dialog());
    MNE_VERIFY(review());
    frame.shell().trigger("dialog.acknowledge.launcher.ubm");
    frame.shell().trigger("dialog.confirm.launcher.ubm");
    MNE_VERIFY(pump(frame, [&]() { return settings->is_enabled("ubm_size") && std::filesystem::exists(target); }));
    MNE_COMPARE(read_text_file(target).value_or(""), payload);
}

//=============================================================================================================

void TestLauncherWindow::windowDrivesTheCatalogWithCommandsAndClicks()
{
    const TemporaryDirectory dir("test_launcher_window");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::string program = program_bytes();
    MNE_VERIFY(!program.empty());
    const std::filesystem::path manifest = mne::test::publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0"), app_component("mne_analyze", "1.0.0", program)}, 1, seed);
    std::vector<std::string> opened;
    LauncherSession session(environment_of(dir.path(), manifest, seed, &opened));
    {
        viz::Application application(launcher_application_description(), dir.path() / "window");
        session.set_post([&application](std::function<void()> task) { application.post(std::move(task)); });
        MNE_VERIFY(register_launcher_commands(application, session).has_value());
        MNE_COMPARE(application.description().accent, viz::ThemeAccent::Logo);
        MNE_COMPARE(application.description().title, std::string("MNE-CPP"));
        MNE_COMPARE(application.description().program, std::string("mne_launcher"));
        // Every command is there, the long ones as jobs
        const JSONObject registry = application.registry_json();
        std::vector<std::string> ids;
        for (const JSONValue& entry : registry["commands"].to_array()) {
            ids.push_back(entry["id"].to_std_string());
        }
        for (const char* id : {"launcher.install", "launcher.update_all", "launcher.open", "launcher.view", "launcher.background.status", "launcher.channel"}) {
            MNE_VERIFY2(std::ranges::find(ids, id) != ids.end(), id);
        }

        std::unique_ptr<LauncherWindow> window;
        viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
        window = std::make_unique<LauncherWindow>(frame, application, session);
        frame.start();
        MNE_VERIFY(pump(frame, [&]() { return !session.refreshing() && session.catalog().cards().size() == 3; }));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_COMPARE(window->catalog().drawn().size(), std::size_t{3});
        MNE_COMPARE(window->inspect()["cards"].to_integer(), std::int64_t{3});

        // A component the channel does not offer, or one not installed, is refused before a job starts
        MNE_COMPARE(application.run("launcher.install", JSONObject{{"components", JSONArray{"nothing"}}}).error().code, std::string("not_found"));
        const CommandOutcome notInstalled = application.run("launcher.repair", JSONObject{{"components", JSONArray{"mne_analyze"}}});
        MNE_VERIFY(!notInstalled && notInstalled.error().code == "not_installed" && notInstalled.error().hint.contains("launcher.install"));
        MNE_VERIFY(application.jobs().empty());

        // Install by the command, as an agent: a job with progress, then the toast
        const std::optional<viz::JobStatus> installed = finish(application, frame, application.run("launcher.install", JSONObject{{"components", JSONArray{"tools"}}}));
        MNE_VERIFY(installed && installed->state == viz::JobState::Done);
        MNE_COMPARE(installed->label, std::string("Install Fake tools"));
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().find("tools")->is_installed() && !session.refreshing(); }));
        MNE_VERIFY(!frame.shell().toasts().empty());

        // Install by a click on the card's button
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_VERIFY(click(window->catalog(), "primary", "mne_analyze"));
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().find("mne_analyze")->is_installed() && !session.catalog().busy() && !session.refreshing(); }));
        // Open it: its program starts (and ends at once, before it is updated below)
        window->act("open", "mne_analyze", {});
        MNE_VERIFY(window->inspect()["catalog"]["busy"].to_array().empty());
        MNE_TRY_VERIFY_WITH_TIMEOUT(!runs_from(session.environment().launcher.user_layout.component_dir("mne_analyze")), 30000);

        // The view: grid or list, kinds, a search, the inspector
        MNE_VERIFY(application.run("launcher.view", JSONObject{{"layout", "list"}}).has_value());
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_VERIFY(click(window->catalog(), "layout", "grid"));
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().layout() == CatalogLayout::Grid; }));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_VERIFY(click(window->catalog(), "show", "tools"));
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().show() == "tools"; }));
        MNE_VERIFY(application.run("launcher.view", JSONObject{{"show", "all"}, {"query", "fake tools"}}).has_value());
        MNE_COMPARE(session.catalog().installed().size(), std::size_t{1});
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_VERIFY(click(window->catalog(), "clear_search"));
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().query().empty(); }));
        MNE_COMPARE(application.run("launcher.view", JSONObject{{"selected", "nothing"}}).error().code, std::string("not_found"));
        MNE_VERIFY(application.run("launcher.view", JSONObject{{"selected", "mne_analyze"}}).has_value());
        MNE_VERIFY(frame.shell().inspector_shown());
        MNE_COMPARE(window->details_form().field("primary")->label, std::string("Open"));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_VERIFY(click(window->catalog(), "select", "mne_analyze"));
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().selected().empty(); }));

        // The "..." menu: release notes, repair, rollback, remove
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_VERIFY(click(window->catalog(), "menu", "tools"));
        MNE_COMPARE(window->catalog().menu_owner(), std::string("tools"));
        std::vector<std::string> items;
        for (const viz::MenuItemDescription& item : window->catalog().menu_items()) {
            if (!item.separator) {
                items.push_back(item.id);
            }
        }
        MNE_COMPARE(items, (std::vector<std::string>{"details", "manual", "notes", "source", "repair", "rollback", "remove"}));
        MNE_COMPARE(window->inspect()["menu"]["owner"].to_std_string(), std::string("tools"));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        window->catalog().close_menu();
        window->act("menu.notes", "tools", {});
        MNE_COMPARE(opened, std::vector<std::string>{"https://mne-cpp.github.io/release-notes"});
        // Its manual and source, kept with the other links of MNE-CPP (project_links of mne_engine)
        window->act("menu.manual", "mne_analyze", {});
        window->act("menu.source", "mne_analyze", {});
        MNE_COMPARE(opened, (std::vector<std::string>{"https://mne-cpp.github.io/release-notes", "https://mne-cpp.github.io/docs/manual/analyze", "https://github.com/mne-tools/mne-cpp/tree/staging/src/apps/mne_analyze"}));
        MNE_VERIFY(window->details_form().field("manual") != nullptr && window->details_form().field("manual")->link);
        window->act("menu.repair", "tools", {});
        MNE_VERIFY(pump(frame, [&]() { return !session.catalog().busy() && !session.refreshing(); }));
        MNE_VERIFY(window->catalog().open_menu("channel"));
        MNE_COMPARE(window->catalog().menu_items().size(), std::size_t{3});
        window->catalog().close_menu();
        MNE_VERIFY(!window->catalog().open_menu("mne_scan"));

        // An update in the next catalog: update all, rollback, remove
        mne::test::publish(dir.path() / "repo", {runtime("2.0.0"), tools("2.0.0"), app_component("mne_analyze", "2.0.0", program)}, 2, seed);
        window->act("refresh", {}, {});
        MNE_VERIFY(pump(frame, [&]() { return !session.refreshing() && session.catalog().updates().size() == 3; }));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_VERIFY(click(window->catalog(), "update_all"));
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().updates().empty() && !session.catalog().busy() && !session.refreshing(); }));
        MNE_COMPARE(session.catalog().find("mne_analyze")->installed, std::string("2.0.0"));
        window->act("menu.rollback", "tools", {});
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().find("tools")->installed == "1.0.0" && !session.catalog().busy() && !session.refreshing(); }));
        window->act("menu.remove", "mne_analyze", {});
        MNE_VERIFY(pump(frame, [&]() { return !session.catalog().find("mne_analyze")->is_installed() && !session.catalog().busy() && !session.refreshing(); }));
        window->act("menu.install_user", "mne_analyze", {});
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().find("mne_analyze")->is_installed() && !session.catalog().busy() && !session.refreshing(); }));
        window->act("menu.install_all", "mne_analyze", {});
        MNE_VERIFY(pump(frame, [&]() { return !session.catalog().busy() && !session.refreshing(); }));
        // A failing command says so in a toast, and the alert centre keeps it (LA-005, FR-008); cancel of a job that
        // ran is nothing
        MNE_VERIFY(frame.shell().alerts().empty());
        window->act("menu.install_user", "nothing", {});
        MNE_COMPARE(frame.shell().alerts().size(), std::size_t{1});
        MNE_COMPARE(frame.shell().alerts().back().priority, viz::StatusSeverity::Negative);
        MNE_COMPARE(frame.shell().alerts().back().title, frame.shell().toast_titles().back());
        window->act("cancel", "tools", "launcher-999");

        // The channel and the palette
        MNE_VERIFY(application.run("launcher.channel", JSONObject{{"value", "nightly"}}).has_value());
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().channel() == "nightly" && !session.refreshing(); }));
        window->act("channel", {}, "stable");
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().channel() == "stable" && !session.refreshing(); }));
        const std::vector<viz::PaletteEntry>& palette = frame.shell().palette().entries();
        MNE_VERIFY(std::ranges::any_of(palette, [](const viz::PaletteEntry& entry) { return entry.id == "component.show.mne_analyze"; }));
        MNE_VERIFY(window->chrome_command("component.menu.tools") && window->catalog().menu_owner() == "tools");
        window->catalog().close_menu();
        MNE_VERIFY(!window->chrome_command("component.menu.nothing"));
        MNE_VERIFY(window->chrome_command("component.show.tools"));
        MNE_COMPARE(session.catalog().selected(), std::string("tools"));
        MNE_VERIFY(window->chrome_command("component.open.mne_analyze"));
        MNE_VERIFY(window->chrome_command("component.update.tools"));
        MNE_VERIFY(!window->chrome_command("component.nothing"));
        MNE_VERIFY(!window->chrome_command("nothing"));
        MNE_VERIFY(window->chrome_command("status.updates"));
        MNE_VERIFY(window->chrome_command("status.theme"));
        MNE_VERIFY(pump(frame, [&]() { return frame.theme().is_dark; }));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());

        // The settings: channel, scope, background, agents and the MCP clients
        MNE_VERIFY(window->settings_form() == nullptr);
#if !defined(_WIN32)
        // The folder of the components is written from the home folder on
        const char* realHome = std::getenv("HOME"); // NOLINT(concurrency-mt-unsafe): the test runs alone
        const std::string ownHome = realHome != nullptr ? realHome : "";
        setenv("HOME", (utf8_from_path(dir.path()) + "/").c_str(), 1);
#endif
        MNE_VERIFY(window->chrome_command("rail.settings"));
        viz::SettingsForm* settings = window->settings_form();
        MNE_VERIFY(settings != nullptr);
        const std::string folder = std::get<std::string>(settings->value("folder").value_or(viz::SettingValue(std::string())));
#if !defined(_WIN32)
        setenv("HOME", ownHome.c_str(), 1);
        MNE_VERIFY(folder.starts_with("~/"));
#else
        MNE_COMPARE(folder, session.catalog().components_folder());
#endif
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_COMPARE(std::get<std::string>(settings->value("channel").value_or(viz::SettingValue(std::string()))), std::string("stable"));
        MNE_VERIFY(!settings->is_enabled("client.claude-desktop"));
        // The status bar says what applies: unset, agents of a client set up by hand may use the apps
        const auto agents_status = [&frame]() {
            const std::vector<viz::StatusItem> status = frame.shell().status_items();
            const auto item = std::ranges::find(status, std::string("agents"), &viz::StatusItem::id);
            return item != status.end() ? item->text : std::string();
        };
        MNE_COMPARE(agents_status(), std::string("Agents: allowed"));
        settings->set_value("agents", true);
        MNE_VERIFY(pump(frame, [&]() { return session.agents().allowed.value_or(false); }));
        MNE_VERIFY(pump(frame, [&]() { return agents_status() == "Agents: on"; }));
        MNE_VERIFY(window->settings_form()->is_enabled("client.claude-desktop"));
        window->settings_form()->trigger("client.claude-desktop");
        MNE_VERIFY(pump(frame, [&]() { return mcp_client_state(McpClient::ClaudeDesktop, session.environment().clients).has_entry; }));
        MNE_VERIFY(window->settings_form()->field("client.claude-desktop")->label.starts_with("Remove from"));
        window->settings_form()->trigger("client.claude-desktop");
        MNE_VERIFY(pump(frame, [&]() { return !mcp_client_state(McpClient::ClaudeDesktop, session.environment().clients).has_entry; }));
        window->settings_form()->set_value("scope", std::string("all"));
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().default_scope() == "all" && !session.refreshing(); }));
        // A pre-release channel is followed only after the person confirmed it (LA-008)
        window->settings_form()->set_value("channel", std::string("beta"));
        MNE_VERIFY(pump(frame, [&]() { return frame.shell().dialog() != nullptr && frame.shell().dialog()->id == "launcher.channel"; }));
        frame.trigger("dialog.cancel.launcher.channel");
        MNE_COMPARE(session.catalog().channel(), std::string("stable"));
        MNE_COMPARE(std::get<std::string>(window->settings_form()->value("channel").value_or(viz::SettingValue(std::string()))), std::string("stable"));
        window->settings_form()->set_value("channel", std::string("beta"));
        MNE_VERIFY(pump(frame, [&]() { return frame.shell().dialog() != nullptr; }));
        frame.trigger("dialog.confirm.launcher.channel");
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().channel() == "beta" && !session.refreshing(); }));
        window->settings_form()->set_value("metered", true);
        MNE_VERIFY(pump(frame, [&]() { return session.background_status()["settings"]["downloads"].to_string() == "always"; }));
        window->settings_form()->set_value("install", true);
        MNE_VERIFY(pump(frame, [&]() { return session.background_status()["settings"]["install"].to_bool(); }));
        // Off works without the program; on needs it next to the window
        window->settings_form()->set_value("background", false);
        MNE_VERIFY(pump(frame, [&]() { return !session.background_status()["enabled"].to_bool(); }));
        for (const std::string& toast : frame.shell().toasts()) {
            frame.shell().dismiss_toast(toast);
        }
        window->settings_form()->set_value("background", true);
        MNE_VERIFY(pump(frame, [&]() { return !frame.shell().toasts().empty(); }));
        window->settings_form()->trigger("check");
        MNE_VERIFY(pump(frame, [&]() { return !session.refreshing(); }));
        // The operator always lets agents act in an application, and asks again
        MNE_VERIFY(settings->is_enabled("act.mne_browse"));
        settings->set_value("act.mne_browse", true);
        MNE_VERIFY(pump(frame, [&]() { return session.remembered_grant("mne_browse"); }));
        MNE_VERIFY(read_remembered_grant(session.environment().settings(), "mne_browse"));
        MNE_VERIFY(!session.remembered_grant("mne_scan"));
        settings->set_value("act.mne_browse", false);
        MNE_VERIFY(pump(frame, [&]() { return !session.remembered_grant("mne_browse"); }));
        settings->set_value("agents", false);
        MNE_VERIFY(pump(frame, [&]() { return !session.agents().allowed.value_or(true); }));
        MNE_VERIFY(pump(frame, [&]() { return agents_status() == "Agents: off"; }));
        MNE_VERIFY(!settings->is_enabled("act.mne_browse"));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_COMPARE(window->inspect()["side_panel"].to_std_string(), std::string("settings"));
        MNE_VERIFY(window->chrome_command("status.agents"));
        // About opens as another tab of the dock, in front of the settings
        MNE_VERIFY(window->chrome_command("rail.about"));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_VERIFY(window->settings_form() != nullptr && frame.shell().panel_shown("about") && !frame.shell().panel_shown("settings"));
        // The applications: the dock goes
        MNE_VERIFY(window->chrome_command("rail.apps"));
        MNE_VERIFY(window->settings_form() == nullptr && frame.shell().dock().group_of("settings") < 0 && frame.shell().dock().group_of("about") < 0);
        MNE_VERIFY(window->chrome_command("rail.nothing"));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        // The search opens the palette
        window->act("search", {}, {});
        MNE_VERIFY(frame.shell().palette().is_open());
        session.close();
    }
}

//=============================================================================================================

void TestLauncherWindow::drawsIconsAndTheTrayImage()
{
    // The colours of the MNE-CPP logo: text on the accent and the accent as text are readable (WCAG AA, 4.5:1) in
    // both themes; the brand waves are the brain's sky blue
    const viz::Theme light = viz::Theme::light(viz::ThemeAccent::Logo);
    const viz::Theme dark = viz::Theme::dark(viz::ThemeAccent::Logo);
    MNE_VERIFY(viz::contrast_ratio(light.accent_text, light.accent) >= 4.5);
    MNE_VERIFY(viz::contrast_ratio(light.accent_foreground, light.surface) >= 4.5);
    MNE_VERIFY(viz::contrast_ratio(light.accent_foreground, light.background) >= 4.5);
    MNE_VERIFY(viz::contrast_ratio(light.text, light.background) >= 7.0);
    MNE_VERIFY(viz::contrast_ratio(dark.accent_text, dark.accent) >= 4.5);
    MNE_VERIFY(viz::contrast_ratio(dark.accent_foreground, dark.surface) >= 4.5);
    MNE_VERIFY(viz::contrast_ratio(dark.accent_foreground, dark.background) >= 4.5);
    MNE_VERIFY(viz::contrast_ratio(dark.text, dark.background) >= 7.0);
    MNE_VERIFY(light.ice == (viz::Color{28, 172, 227}) && dark.ice == light.ice);
    MNE_VERIFY(dark.is_dark && !light.is_dark);

    const auto pixel = [](const viz::Image& image, int x, int y) {
        const std::size_t at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4U;
        return viz::Color{image.rgba[at], image.rgba[at + 1], image.rgba[at + 2], image.rgba[at + 3]};
    };
    const auto covered = [&pixel](const viz::Image& image) {
        int count = 0;
        for (int y = 0; y < image.height; ++y) {
            for (int x = 0; x < image.width; ++x) {
                count += pixel(image, x, y).a > 128 ? 1 : 0;
            }
        }
        return count;
    };
    // The menu bar of macOS: a black template image of 44 x 44 (22 points), transparent around the outline of the brain
    const viz::Image menuBar = launcher_tray_image(false, true);
    MNE_COMPARE(menuBar.width, 44);
    MNE_COMPARE(pixel(menuBar, 0, 0).a, std::uint8_t{0});
    MNE_VERIFY(covered(menuBar) > 150 && covered(menuBar) < 44 * 44 / 2);
    for (int y = 0; y < menuBar.height; ++y) {
        for (int x = 0; x < menuBar.width; ++x) {
            MNE_VERIFY(pixel(menuBar, x, y).r == 0 && pixel(menuBar, x, y).g == 0 && pixel(menuBar, x, y).b == 0);
        }
    }
    // Its badge: a dot in the upper right corner, cut out of the outline by a ring
    const viz::Image badged = launcher_tray_image(true, true);
    MNE_COMPARE(pixel(badged, 36, 8).a, std::uint8_t{255});
    MNE_COMPARE(pixel(badged, 36, 1).a, std::uint8_t{0});
    // The tray of Windows and Linux: the brain in its colours, 64 x 64, with the badge in the logo's accent
    const viz::Image tray = launcher_tray_image(false, false);
    MNE_COMPARE(tray.width, 64);
    MNE_COMPARE(pixel(tray, 0, 0).a, std::uint8_t{0});
    bool magenta = false;
    bool yellow = false;
    for (int y = 0; y < tray.height; ++y) {
        for (int x = 0; x < tray.width; ++x) {
            const viz::Color c = pixel(tray, x, y);
            magenta = magenta || (c.a == 255 && c.r > 200 && c.g < 60 && c.b > 100);
            yellow = yellow || (c.a == 255 && c.r > 230 && c.g > 200 && c.b < 80);
        }
    }
    MNE_VERIFY(magenta && yellow);
    const viz::Color dot = pixel(launcher_tray_image(true, false), 52, 11);
    MNE_VERIFY(dot.r == 0 && dot.g == 100 && dot.b == 140 && dot.a == 255);
    MNE_COMPARE(launcher_tray_monochrome(), kMacOS);
    // The options of the icon follow the menu: the tooltip, the badge with updates, the entries
    LauncherMenuState state;
    state.version = "3.0.0";
    state.self_update = "3.0.1";
    const viz::TrayIconOptions options = launcher_tray_options(state);
    MNE_COMPARE(options.tooltip, std::string("MNE-CPP: MNE-CPP 3.0.1 is available"));
    MNE_COMPARE(options.menu.front().label, std::string("MNE-CPP 3.0.0"));
    // Not checked: no "up to date"; the links of MNE-CPP are in the menu
    MNE_VERIFY(std::ranges::any_of(options.menu, [](const viz::TrayMenuItem& item) { return item.label == "Updates not checked yet"; }));
    MNE_VERIFY(std::ranges::any_of(options.menu, [](const viz::TrayMenuItem& item) { return item.id == "link.report_issue"; }));
    state.checked = true;
    state.self_update.clear();
    MNE_VERIFY(std::ranges::any_of(launcher_tray_options(state).menu, [](const viz::TrayMenuItem& item) { return item.label == "MNE-CPP is up to date"; }));
    MNE_VERIFY(options.icon == launcher_tray_image(true, launcher_tray_monochrome()));

    // The icons of the catalog: a framed application icon keeps its drawing and frame colour, the window's icon (the
    // brain on white) has no frame
    const std::shared_ptr<const viz::Image> icon = launcher_icon_image(launcher_icon_png(), 64);
    MNE_VERIFY(icon != nullptr);
    MNE_COMPARE(icon->width, 64);
    MNE_VERIFY(pixel(*icon, 0, 0) == (viz::Color{255, 255, 255, 255}));
    const viz::ApplicationIcon brain = viz::ApplicationIcon::of(icon);
    MNE_VERIFY(!brain.frame && !brain.shaped && brain.artwork == icon);
    MNE_VERIFY(launcher_icon_image(std::span<const std::uint8_t>(), 64) == nullptr);
}

//=============================================================================================================

void TestLauncherWindow::runsTheBackgroundWithATrayIcon()
{
    const TemporaryDirectory dir("test_launcher_window");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::filesystem::path manifest = mne::test::publish(dir.path() / "repo", {runtime("1.0.0"), tools("1.0.0")}, 1, seed);
    LauncherBackgroundService::Options options;
    options.environment = environment_of(dir.path(), manifest, seed);
    options.network = []() {
        return NetworkState{};
    };
    options.heartbeat = std::chrono::milliseconds(20);
    options.version = "3.0.0";

    // The first backend that makes a tray icon gets the menu, the tooltip and the icon; Quit ends the process
    const std::array<viz::TrayBackend, 2> trays{viz::TrayBackend{"qt", &make_no_tray}, viz::TrayBackend{"sdl", &make_fake_tray}};
    const std::atomic<bool> running{false};
    MNE_COMPARE(run_launcher_background(options, trays, running), 0);
    MNE_COMPARE(g_tray.waits, 4);
    MNE_VERIFY(!g_tray.menus.empty());
    MNE_COMPARE(g_tray.menus.front().front().label, std::string("MNE-CPP 3.0.0"));
    MNE_COMPARE(g_tray.tooltips.front(), std::string("MNE-CPP"));
    MNE_COMPARE(g_tray.tooltips.back(), std::string("MNE-CPP: up to date"));
    MNE_VERIFY(g_tray.icons > 0);
    MNE_COMPARE(LauncherBackgroundState::read(LauncherBackgroundState::file_of(options.environment.launcher.user_layout)).pid, std::int64_t{0});

    // A tray icon brings no windows of its own to the front
    FakeTray().show_windows();

    // Without a tray icon it sleeps on a timer until it is interrupted
    const std::atomic<bool> interrupted{true};
    MNE_COMPARE(run_launcher_background(options, {}, interrupted), 0);
}

//=============================================================================================================

void TestLauncherWindow::managesItselfFromTheMenuBar()
{
    const TemporaryDirectory dir("test_launcher_window");
    MNE_VERIFY(dir.is_valid());
    const Ed25519Seed seed = mne::test::make_test_key();
    const std::string program = program_bytes();
    MNE_VERIFY(!program.empty());
    const auto publish = [&](const std::string& version, std::int64_t serial) {
        return mne::test::publish(dir.path() / "repo", {runtime(version), tools(version), app_component("mne_analyze", version, program), app_component("launcher", version, program)},
                                  serial, seed);
    };
    const std::filesystem::path manifest = publish("1.0.0", 1);
    LauncherEnvironment environment = environment_of(dir.path(), manifest, seed);
    std::vector<std::pair<std::filesystem::path, std::vector<std::string>>> started;
    environment.start = [&started](const std::filesystem::path& file, const std::vector<std::string>& arguments) -> Expected<std::int64_t> {
        started.emplace_back(file, arguments);
        return std::int64_t{4711};
    };
    const std::filesystem::path stateFile = LauncherBackgroundState::file_of(environment.launcher.user_layout);
    const std::vector<std::string> root{"--root", utf8_from_path(dir.path() / "components")};
    LauncherSession session(environment);
    MNE_VERIFY(session.launcher()->install({"mne_analyze", "launcher"}, std::nullopt).has_value());
    const std::array<viz::TrayBackend, 1> trays{viz::TrayBackend{"sdl", &make_window_tray}};
    {
        viz::Application application(launcher_application_description(), dir.path() / "window");
        const SessionPosting posting(session, application);
        MNE_VERIFY(register_launcher_commands(application, session).has_value());
        // The frame goes before the window, whose views it shows
        std::unique_ptr<LauncherWindow> window;
        viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
        window = std::make_unique<LauncherWindow>(frame, application, session, trays);
        frame.start();
        MNE_VERIFY(pump(frame, [&]() { return !session.refreshing() && session.catalog().cards().size() == 3; }));
        // MNE Launcher is not one of the components; no background process runs, so the window shows the icon
        MNE_VERIFY(session.catalog().find("launcher") == nullptr && session.catalog().self() != nullptr);
        MNE_VERIFY(pump(frame, [&]() { return window->menu_bar()->shown(); }));
        MNE_COMPARE(g_window.made, 1);
        MNE_COMPARE(g_window.menus.back().front().label, std::string("MNE-CPP 3.0.0"));
        MNE_VERIFY(has_entry("open.mne_analyze", "Fake mne_analyze"));
        MNE_VERIFY(!has_entry("self_update"));
        MNE_COMPARE(g_window.tooltips.back(), std::string("MNE-CPP: up to date"));
        // Nothing newer: the window says so
        window->update_and_restart();
        MNE_VERIFY(started.empty());

        // The entries reach the window: open, the settings, the updates, check, update all
        g_window.choices = {"open", "settings"};
        MNE_VERIFY(pump(frame, [&]() { return window->settings_form() != nullptr && g_window.shown == 2; }));
        g_window.choices = {"updates", "open.nothing", "check"};
        MNE_VERIFY(pump(frame, [&]() { return g_window.choices.empty() && window->inspect()["side_panel"].to_string().empty() && !session.refreshing(); }));
        g_window.choices = {"update_all"};
        MNE_VERIFY(pump(frame, [&]() { return g_window.choices.empty() && !session.catalog().busy() && !session.refreshing(); }));

        // A background process takes the icon over: the window gives it up within a second, and takes it back
        const auto sleeper = start_detached_process(self(), std::vector<std::string>{kSleepChild});
        MNE_VERIFY(sleeper.has_value());
        LauncherBackgroundState background;
        background.pid = *sleeper;
        MNE_VERIFY(background.write(stateFile).has_value());
        MNE_VERIFY(pump(frame, [&]() { return !window->menu_bar()->shown(); }));
        MNE_VERIFY(!window->leave());
        background.pid = 0;
        MNE_VERIFY(background.write(stateFile).has_value());
        MNE_VERIFY(pump(frame, [&]() { return window->menu_bar()->shown(); }));
        MNE_COMPARE(g_window.made, 2);

        // A newer MNE-CPP: the menu, About and the settings offer to update to it and restart
        publish("2.0.0", 2);
        window->act("refresh", {}, {});
        MNE_VERIFY(pump(frame, [&]() { return !session.refreshing() && session.catalog().self_update() == "2.0.0"; }));
        MNE_VERIFY(pump(frame, [&]() { return has_entry("self_update", "Update MNE-CPP to 2.0.0 and restart"); }));
        MNE_VERIFY(window->chrome_command("rail.about"));
        MNE_COMPARE(window->about_form()->field("self_update")->label, std::string("Update MNE-CPP to 2.0.0 and restart"));
        MNE_VERIFY(window->about_form()->is_enabled("self_update"));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_VERIFY(window->chrome_command("rail.settings"));
        MNE_COMPARE(window->settings_form()->field("self_update")->label, std::string("Update MNE-CPP to 2.0.0 and restart"));
        MNE_COMPARE(window->menu_state().self_update, std::string("2.0.0"));
        MNE_COMPARE(window->menu_state().updates, std::size_t{2});

        // Update and restart while the old background process runs: it is stopped, the new version's window starts
        // with --restart, this one quits and does not hand the icon over
        background.pid = *sleeper;
        MNE_VERIFY(background.write(stateFile).has_value());
        window->settings_form()->trigger("self_update");
        MNE_VERIFY(pump(frame, [&]() { return application.quit_requested(); }));
        MNE_COMPARE(session.launcher()->find_installed("launcher")->current, std::string("2.0.0"));
        MNE_COMPARE(started.size(), std::size_t{1});
        MNE_COMPARE(started.back().first, session.environment().launcher.user_layout.version_dir("launcher", "2.0.0") / "bin" / kSelf);
        std::vector<std::string> restart{"--restart"};
        restart.insert(restart.end(), root.begin(), root.end());
        MNE_COMPARE(started.back().second, restart);
#if !defined(_WIN32)
        MNE_TRY_VERIFY_WITH_TIMEOUT(!process_running(*sleeper), 20000);
#endif
        terminate_process(*sleeper, true);
        MNE_VERIFY(!window->leave());
    }
    // The window closes with the background process on: it starts it, which shows the icon from then on; with it
    // off the window takes the icon with it
    for (const bool on : {true, false}) {
        set_background(environment, on);
        viz::Application application(launcher_application_description(), dir.path() / "window");
        const SessionPosting posting(session, application);
        MNE_VERIFY(register_launcher_commands(application, session).has_value());
        // The frame goes before the window, whose views it shows
        std::unique_ptr<LauncherWindow> window;
        viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
        window = std::make_unique<LauncherWindow>(frame, application, session, trays);
        frame.start();
        MNE_VERIFY(pump(frame, [&]() { return window->menu_bar()->shown() && !session.refreshing(); }));
        g_window.choices = {"quit"};
        MNE_VERIFY(pump(frame, [&]() { return application.quit_requested(); }));
        const std::size_t before = started.size();
        MNE_COMPARE(window->leave(), on);
        MNE_VERIFY(!window->menu_bar()->shown());
        if (on) {
            std::vector<std::string> arguments{"--background"};
            arguments.insert(arguments.end(), root.begin(), root.end());
            MNE_COMPARE(started.back().first, environment.program);
            MNE_COMPARE(started.back().second, arguments);
        } else {
            MNE_COMPARE(started.size(), before);
        }
    }
}

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (argc > 1 && std::strcmp(argv[1], kSleepChild) == 0) {
        // A stand-in for the background process: ended by the test
        std::this_thread::sleep_for(std::chrono::minutes(5));
        return 0;
    }
    if (std::getenv(kChildVariable) != nullptr) { // NOLINT(concurrency-mt-unsafe): before any thread
        // A stand-in for an application that is opened
        return 0;
    }
    mne::test::let_children_find_the_libraries();
#if defined(_WIN32)
    _putenv_s(kChildVariable, "1");
#else
    setenv(kChildVariable, "1", 1); // NOLINT(concurrency-mt-unsafe): before any thread
#endif
    using MneTestSuite = TestLauncherWindow;
    return mne::test::run<TestLauncherWindow>("TestLauncherWindow",
                                              {MNE_TEST(catalogOrdersFiltersAndTracksProgress), MNE_TEST(sessionRefreshesAndReportsJobs),
                                               MNE_TEST(windowDrivesTheCatalogWithCommandsAndClicks), MNE_TEST(reviewsModelInSettings), MNE_TEST(drawsIconsAndTheTrayImage),
                                               MNE_TEST(runsTheBackgroundWithATrayIcon), MNE_TEST(managesItselfFromTheMenuBar)},
                                              argc, argv);
}
