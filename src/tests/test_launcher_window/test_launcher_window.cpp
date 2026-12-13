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
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/launcher/launcher.h>
#include <mne/engine/launcher/launcher_background.h>
#include <mne/engine/mcp_clients.h>
#include <mne/engine/user_settings.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/workbench/tray_icon.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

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

constexpr const char* kExitChild = "--exit-child";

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

/** An application whose program is this test (it ends at once with --exit-child). */
FakeComponent app_component(const std::string& id, const std::string& version, const std::string& program)
{
    return FakeComponent{.id = id,
                         .version = version,
                         .kind = "application",
                         .files = {{"bin/" + std::string(kSelf), program}},
                         .dependencies = {{"runtime", version}},
                         .executables = {"test_launcher_window"}};
}

std::string program_bytes()
{
    return read_file_bytes(self())
        .transform([](const std::vector<std::byte>& bytes) {
            return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size()); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): bytes
        })
        .value_or(std::string());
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
        g_tray.icons += icon.width == 64 ? 1 : 0;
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
    void drawsIconsAndTheTrayImage();
    void runsTheBackgroundWithATrayIcon();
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
    // Installed: the applications (the launcher after them), the tools, the runtime last
    std::vector<std::string> installed;
    for (const LauncherCard* card : catalog.installed()) {
        installed.push_back(card->id);
    }
    MNE_COMPARE(installed, (std::vector<std::string>{"analyze", "launcher", "tools", "runtime"}));
    std::vector<std::string> available;
    for (const LauncherCard* card : catalog.available()) {
        available.push_back(card->id);
    }
    MNE_COMPARE(available, (std::vector<std::string>{"scan", "sample-data", "models"}));
    MNE_COMPARE(catalog.updates(), (std::vector<std::string>{"runtime", "tools", "analyze"}));
    // What each card offers
    MNE_COMPARE(catalog.find("analyze")->primary(), std::string("update"));
    MNE_COMPARE(catalog.find("launcher")->primary(), std::string("installed"));
    MNE_COMPARE(catalog.find("scan")->primary(), std::string("install"));
    MNE_COMPARE(catalog.find("models")->primary(), std::string("unavailable"));
    MNE_VERIFY(catalog.find("analyze")->opens() && !catalog.find("launcher")->opens() && !catalog.find("tools")->opens());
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
    // A new status keeps the progress
    catalog.set_status(status_of(JSONArray{row_of("analyze", "application", "3.0.1", "3.0.0", true)}));
    MNE_COMPARE(catalog.find("analyze")->stage, std::string("download"));
    MNE_VERIFY(catalog.selected().empty());
    const JSONObject json = catalog.to_json();
    MNE_COMPARE(json["busy"].to_array().size(), std::size_t{1});
    MNE_COMPARE(json["layout"].to_std_string(), std::string("list"));
    catalog.end("launcher-1");
    MNE_VERIFY(!catalog.busy());
    MNE_COMPARE(catalog.find("analyze")->to_json()["primary"].to_std_string(), std::string("update"));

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
        MNE_COMPARE(application.description().accent, viz::ThemeAccent::Orange);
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
        // Open it: its program starts (and ends at once)
        window->act("open", "mne_analyze", {});
        MNE_VERIFY(window->inspect()["catalog"]["busy"].to_array().empty());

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
        MNE_COMPARE(items, (std::vector<std::string>{"details", "notes", "repair", "rollback", "remove"}));
        MNE_COMPARE(window->inspect()["menu"]["owner"].to_std_string(), std::string("tools"));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        window->catalog().close_menu();
        window->act("menu.notes", "tools", {});
        MNE_COMPARE(opened, std::vector<std::string>{"https://mne-cpp.github.io/release-notes"});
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
        // A failing command says so in a toast; cancel of a job that ran is nothing
        window->act("menu.install_all", "mne_analyze", {});
        MNE_VERIFY(pump(frame, [&]() { return !session.catalog().busy() && !session.refreshing(); }));
        window->act("cancel", "tools", "launcher-999");

        // The channel and the palette
        MNE_VERIFY(application.run("launcher.channel", JSONObject{{"value", "nightly"}}).has_value());
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().channel() == "nightly" && !session.refreshing(); }));
        window->act("channel", {}, "stable");
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().channel() == "stable" && !session.refreshing(); }));
        const std::vector<viz::PaletteEntry>& palette = frame.shell().palette().entries();
        MNE_VERIFY(std::ranges::any_of(palette, [](const viz::PaletteEntry& entry) { return entry.id == "component.show.mne_analyze"; }));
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
        settings->set_value("agents", true);
        MNE_VERIFY(pump(frame, [&]() { return session.agents().allowed.value_or(false); }));
        MNE_VERIFY(window->settings_form()->is_enabled("client.claude-desktop"));
        window->settings_form()->trigger("client.claude-desktop");
        MNE_VERIFY(pump(frame, [&]() { return mcp_client_state(McpClient::ClaudeDesktop, session.environment().clients).has_entry; }));
        MNE_VERIFY(window->settings_form()->field("client.claude-desktop")->label.starts_with("Remove from"));
        window->settings_form()->trigger("client.claude-desktop");
        MNE_VERIFY(pump(frame, [&]() { return !mcp_client_state(McpClient::ClaudeDesktop, session.environment().clients).has_entry; }));
        window->settings_form()->set_value("scope", std::string("all"));
        MNE_VERIFY(pump(frame, [&]() { return session.catalog().default_scope() == "all" && !session.refreshing(); }));
        window->settings_form()->set_value("channel", std::string("beta"));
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
        settings->set_value("agents", false);
        MNE_VERIFY(pump(frame, [&]() { return !session.agents().allowed.value_or(true); }));
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_COMPARE(window->inspect()["side_panel"].to_std_string(), std::string("settings"));
        MNE_VERIFY(window->chrome_command("status.agents"));
        MNE_VERIFY(window->chrome_command("rail.about"));
        MNE_VERIFY(window->settings_form() == nullptr);
        MNE_VERIFY(frame.screenshot({}, 1440, 900, 1.0).has_value());
        MNE_VERIFY(window->chrome_command("rail.apps"));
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
    // The orange of MNE Launcher: text on the accent and the accent as text are readable (WCAG AA, 4.5:1) in both
    // themes, the brand orange is the icon's
    const viz::Theme light = viz::Theme::light(viz::ThemeAccent::Orange);
    const viz::Theme dark = viz::Theme::dark(viz::ThemeAccent::Orange);
    MNE_VERIFY(viz::contrast_ratio(light.accent_text, light.accent) >= 4.5);
    MNE_VERIFY(viz::contrast_ratio(light.accent_foreground, light.surface) >= 4.5);
    MNE_VERIFY(viz::contrast_ratio(light.text, light.background) >= 7.0);
    MNE_VERIFY(viz::contrast_ratio(dark.accent_text, dark.accent) >= 4.5);
    MNE_VERIFY(viz::contrast_ratio(dark.accent_foreground, dark.surface) >= 4.5);
    MNE_VERIFY(viz::contrast_ratio(dark.text, dark.background) >= 7.0);
    MNE_VERIFY(light.ice == (viz::Color{232, 100, 26}) && dark.ice == light.ice);
    MNE_VERIFY(dark.is_dark && !light.is_dark);

    // The tray image: transparent corners, the orange square, the white trail, the blue badge
    const viz::Image plain = launcher_tray_image(false);
    MNE_COMPARE(plain.width, 64);
    MNE_COMPARE(plain.height, 64);
    const auto pixel = [](const viz::Image& image, int x, int y) {
        const std::size_t at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 4U;
        return viz::Color{image.rgba[at], image.rgba[at + 1], image.rgba[at + 2], image.rgba[at + 3]};
    };
    MNE_COMPARE(pixel(plain, 0, 0).a, std::uint8_t{0});
    const viz::Color square = pixel(plain, 20, 20);
    MNE_VERIFY(square.a == 255 && square.r == 232 && square.g == 100 && square.b == 26);
    const viz::Color point = pixel(plain, 46, 24);
    MNE_VERIFY(point.r == 255 && point.g == 255 && point.b == 255);
    const viz::Color badge = pixel(launcher_tray_image(true), 53, 11);
    MNE_VERIFY(badge.b > 150 && badge.r < 60);
    MNE_COMPARE(pixel(plain, 53, 11).g, std::uint8_t{100});

    // The icon of the window with rounded, transparent corners; nothing for a PNG that is none
    const std::shared_ptr<const viz::Image> icon = launcher_rounded_icon(launcher_icon_png(), 64, 14.0);
    MNE_VERIFY(icon != nullptr);
    MNE_COMPARE(pixel(*icon, 0, 0).a, std::uint8_t{0});
    MNE_COMPARE(pixel(*icon, 32, 32).a, std::uint8_t{255});
    MNE_VERIFY(launcher_rounded_icon(std::span<const std::uint8_t>(), 64, 12.0) == nullptr);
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
    MNE_COMPARE(g_tray.menus.front().front().label, std::string("Open MNE Launcher"));
    MNE_COMPARE(g_tray.tooltips.front(), std::string("MNE Launcher"));
    MNE_COMPARE(g_tray.tooltips.back(), std::string("MNE Launcher: MNE-CPP is up to date"));
    MNE_VERIFY(g_tray.icons > 0);
    MNE_COMPARE(LauncherBackgroundState::read(LauncherBackgroundState::file_of(options.environment.launcher.user_layout)).pid, std::int64_t{0});

    // Without a tray icon it sleeps on a timer until it is interrupted
    const std::atomic<bool> interrupted{true};
    MNE_COMPARE(run_launcher_background(options, {}, interrupted), 0);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (argc > 1 && std::strcmp(argv[1], kExitChild) == 0) {
        // A stand-in for an application that is opened
        return 0;
    }
    mne::test::let_children_find_the_libraries();
    using MneTestSuite = TestLauncherWindow;
    return mne::test::run<TestLauncherWindow>("TestLauncherWindow",
                                              {MNE_TEST(catalogOrdersFiltersAndTracksProgress), MNE_TEST(sessionRefreshesAndReportsJobs),
                                               MNE_TEST(windowDrivesTheCatalogWithCommandsAndClicks), MNE_TEST(drawsIconsAndTheTrayImage),
                                               MNE_TEST(runsTheBackgroundWithATrayIcon)},
                                              argc, argv);
}
