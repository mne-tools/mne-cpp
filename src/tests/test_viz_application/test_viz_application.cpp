//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_application.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The shared application frame of mne_viz (viz/app, D49, D50) without a toolkit: the window's command line
 *           and run loop, CommandModel, CommandHistory, the session document, the common commands of an Application
 *           with undo and redo, its frame, the registry export and the ui.* control endpoint over a loopback
 *           ControlClient, in a window and headless.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/fake_window_host.h"
#include <mne/base/json.h>
#include <mne/base/process.h>
#include <mne/base/raster_image.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/agent_grant.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>
#include <mne/engine/project_links.h>
#include <mne/engine/update_check.h>
#include <mne/engine/user_settings.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/app/application_session.h>
#include <mne/viz/app/application_window.h>
#include <mne/viz/app/command_history.h>
#include <mne/viz/app/command_model.h>
#include <mne/viz/app/window_endpoint.h>
#include <mne/viz/app/window_runner.h>
#include <mne/viz/app/workbench_root.h>
#include <mne/viz/forms/settings_form.h>
#include <mne/viz/gpu/gpu_frame.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/panels/form_view.h>
#include <mne/viz/workbench/panel_dock.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/tool_registry.h>
#include <mne/viz/workbench/window_layout.h>
#include <mne/viz/workbench/workbench_host.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

std::int64_t steady_now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** A surface of a window: counts frame requests and answers file dialogs with a fixed file, if it has one. */
class FakeSurface : public RenderSurface
{
public:
    void request_update() override
    {
        ++updates;
    }

    std::int64_t now_ms() const override
    {
        return 0;
    }

    bool show_file_dialog(const FileDialogRequest& request, FileDialogCallback done) override
    {
        if (file.empty()) {
            return false;
        }
        dialogs.push_back(request);
        done({file});
        return true;
    }

    int updates = 0;
    std::string file;
    std::vector<FileDialogRequest> dialogs;
};

/** A window host without a toolkit: runs the frame loop a number of times, records the menus. */
class FakeHost : public WorkbenchHost
{
public:
    explicit FakeHost(bool native = true)
    : m_native(native)
    {
    }

    bool is_open() const override
    {
        return open;
    }

    const std::string& error() const override
    {
        return m_error;
    }

    std::string renderer_name() const override
    {
        return "fake renderer";
    }

    bool native_menus() const override
    {
        return m_native;
    }

    void set_menus(const std::vector<MenuItemDescription>& items) override
    {
        menus = items;
    }

    int run(RenderSurfaceClient& root, const std::function<void(std::int64_t)>& tick) override
    {
        root.attach(&surface);
        root.resize(RenderSurfaceSize{1024, 640, 1024, 640, 1.0});
        int drawn = 0;
        while (!m_closed && drawn < 500) {
            if (before_tick) {
                before_tick(drawn);
            }
            tick(steady_now_ms());
            static_cast<void>(root.frame(GPUFrameTarget{1024, 640, 1.0}));
            ++drawn;
            ++frames;
            if (drawn == ask_close_after && may_close()) {
                break;
            }
        }
        m_closed = false;
        root.attach(nullptr);
        return drawn;
    }

    void close() override
    {
        m_closed = true;
    }

    int open_window(RenderSurfaceClient& /*client*/, const std::string& /*title*/, int /*width*/, int /*height*/) override
    {
        return ++windows;
    }

    void close_window(int /*id*/) override
    {
    }

    void post(std::function<void()> task) override
    {
        task();
    }

    double last_frame_ms() const override
    {
        return 2.0;
    }

    std::int64_t frame_count() const override
    {
        return frames;
    }

    /** Runs a command as a native menu would. */
    void choose(const std::string& id)
    {
        run_command(id);
    }

    /** Drops files on the main window as the file manager would. */
    void drop(const std::vector<std::filesystem::path>& files)
    {
        files_dropped(files);
    }

    FakeSurface surface;
    std::vector<MenuItemDescription> menus;
    std::function<void(int)> before_tick;
    int ask_close_after = -1;
    int windows = 0;
    std::int64_t frames = 0;
    bool open = true;

private:
    bool m_native;
    bool m_closed = false;
    std::string m_error;
};

/** The fake hosts the backends of the tests made. */
int g_hostsMade = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): a backend's make is a plain function

std::unique_ptr<WorkbenchHost> make_fake_host(const WorkbenchHostOptions& /*options*/)
{
    auto host = std::make_unique<FakeHost>(false);
    host->ask_close_after = 4;
    ++g_hostsMade;
    return host;
}

std::unique_ptr<WorkbenchHost> make_no_host(const WorkbenchHostOptions& /*options*/)
{
    return nullptr;
}

std::unique_ptr<WorkbenchHost> make_closed_host(const WorkbenchHostOptions& /*options*/)
{
    auto host = std::make_unique<FakeHost>();
    host->open = false;
    return host;
}

/** @return argv of @p words, which outlive it. */
std::vector<char*> argv_of(std::vector<std::string>& words)
{
    std::vector<char*> argv;
    argv.reserve(words.size());
    for (std::string& word : words) {
        argv.push_back(word.data());
    }
    return argv;
}

/** @return Whether @p menus has a top-level menu @p label. */
bool has_menu(const std::vector<MenuItemDescription>& menus, const std::string& label)
{
    return std::ranges::any_of(menus, [&](const MenuItemDescription& m) { return m.label == label; });
}

/** @return The item @p id anywhere in @p menus. */
const MenuItemDescription* find_item(const std::vector<MenuItemDescription>& menus, const std::string& id)
{
    for (const MenuItemDescription& item : menus) {
        if (item.id == id) {
            return &item;
        }
        if (const MenuItemDescription* child = find_item(item.children, id)) {
            return child;
        }
    }
    return nullptr;
}

/** An application with a counter: example.add and example.set (undoable) and example.count (status), two tiles. */
struct CounterApplication
{
    explicit CounterApplication(const std::filesystem::path& settings, std::string program = "test_viz_application")
    : application(description(std::move(program)), settings)
    {
        const auto change = [this](int to) {
            const int before = count;
            count = to;
            return UndoableChange{.label = "Count " + std::to_string(to), .undo = [this, before]() { count = before; }, .redo = [this, to]() { count = to; }};
        };
        CHECK(application
                  .add_undoable_command(
                      CommandEntry{.id = "example.add",
                                   .label = "Add",
                                   .group = "Example",
                                   .menu_path = "Example/Add",
                                   .default_shortcut = "Ctrl+D",
                                   .kind = CommandKind::Command,
                                   .params = JSONObject{{"type", "object"},
                                                        {"properties", JSONObject{{"by", JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 100}, {"default", 1}}}}},
                                                        {"additionalProperties", false}},
                                   .effects = EffectConfigure},
                      [this, change](const JSONObject& params) -> std::expected<UndoableChange, CommandError> { return change(count + static_cast<int>(params["by"].to_integer(1))); })
                  .has_value());
        CHECK(application
                  .add_undoable_command(CommandEntry{.id = "example.set",
                                                     .label = "Set",
                                                     .group = "Example",
                                                     .menu_path = "Example/Set",
                                                     .kind = CommandKind::Dialog,
                                                     .params = JSONObject{{"type", "object"},
                                                                          {"properties", JSONObject{{"value", JSONObject{{"type", "integer"}, {"minimum", -1000}, {"maximum", 1000}}}}},
                                                                          {"required", JSONArray{"value"}},
                                                                          {"additionalProperties", false}},
                                                     .effects = EffectConfigure},
                                        [change](const JSONObject& params) -> std::expected<UndoableChange, CommandError> {
                                            if (params["value"].to_integer() == 13) {
                                                return std::unexpected(CommandError{"invalid_params", "13 is not allowed", {}});
                                            }
                                            return change(static_cast<int>(params["value"].to_integer()));
                                        })
                  .has_value());
        CHECK(application
                  .add_command(CommandEntry{.id = "example.count",
                                            .label = "Count",
                                            .group = "Example",
                                            .menu_path = "Example/Count",
                                            .kind = CommandKind::Status,
                                            .params = JSONObject{{"type", "object"}, {"properties", JSONObject()}, {"additionalProperties", false}},
                                            .effects = EffectObserve,
                                            .handler = [this](const JSONObject&) -> CommandOutcome { return JSONValue(JSONObject{{"count", count}}); }})
                  .has_value());
        application.set_session_handlers([this](ApplicationSession& session) { session.set_section("example", JSONObject{{"count", count}}); },
                                         [this](ApplicationSession& session) { count = static_cast<int>(session.section("example")["count"].to_integer(0)); });
    }

    static ApplicationDescription description(std::string program)
    {
        ApplicationDescription d;
        d.program = std::move(program);
        d.title = "Counter";
        d.summary = "  A counter.\n";
        d.project_argument = "session.json";
        return d;
    }

    /** Two views in tiles side by side. */
    void setup(ApplicationFrame& frame)
    {
        WorkbenchTile a;
        a.id = "a";
        a.title = "First";
        a.client = &view_a;
        frame.add_view(a);
        WorkbenchTile b;
        b.id = "b";
        b.title = "Second";
        b.client = &view_b;
        frame.add_view(b, "a", DockSide::Right);
    }

    TileWorkspace view_a;
    TileWorkspace view_b;
    Application application;
    int count = 0;
};

/** Pumps @p frame while @p call runs on another thread; @return its outcome. */
CommandOutcome call_while_pumping(ApplicationFrame& frame, const std::function<CommandOutcome()>& call)
{
    auto future = std::async(std::launch::async, call);
    while (future.wait_for(5ms) != std::future_status::ready) {
        frame.update(steady_now_ms());
    }
    return future.get();
}

/** @return The instance of this process's application @p program, waiting for its file. */
std::optional<ApplicationInstance> own_instance(const std::string& program)
{
    for (int i = 0; i < 500; ++i) {
        for (const ApplicationInstance& instance : find_instances(program)) {
            if (instance.pid == current_process_id()) {
                return instance;
            }
        }
        std::this_thread::sleep_for(10ms);
    }
    return std::nullopt;
}

//=============================================================================================================
// Tests
//=============================================================================================================

void test_window_arguments()
{
    ApplicationDescription description = CounterApplication::description("app");
    description.options_synopsis = "[--level N]";
    description.options_help = "  --level N       a level\n";
    int level = 0;
    const WindowOptionHandler handler = [&level](std::string_view option, std::span<char* const> following) -> std::size_t {
        if (option == "--level" && !following.empty()) {
            level = std::stoi(following.front());
            return 2;
        }
        return 0;
    };
    std::vector<std::string> words{"app", "s.json", "--backend", "sdl", "--dark", "--control", "--size", "800x600", "--frames", "7", "--stats", "--level", "3"};
    std::vector<char*> argv = argv_of(words);
    const WindowArguments arguments = parse_window_arguments(static_cast<int>(argv.size()), argv.data(), description, handler);
    CHECK(arguments.error.empty());
    CHECK(arguments.project == "s.json");
    CHECK(arguments.backend == "sdl");
    CHECK(arguments.dark && arguments.control && arguments.stats);
    CHECK(arguments.width == 800 && arguments.height == 600);
    CHECK(arguments.frames == 7);
    CHECK(level == 3);

    // Control by default or not; errors
    description.control_by_default = true;
    words = {"app", "--no-control", "--help"};
    argv = argv_of(words);
    const WindowArguments off = parse_window_arguments(static_cast<int>(argv.size()), argv.data(), description);
    CHECK(!off.control && off.help);
    words = {"app"};
    argv = argv_of(words);
    CHECK(parse_window_arguments(static_cast<int>(argv.size()), argv.data(), description).control);
    words = {"app", "--size", "100x50"};
    argv = argv_of(words);
    CHECK(parse_window_arguments(static_cast<int>(argv.size()), argv.data(), description).error.find("--size") != std::string::npos);
    words = {"app", "a", "b"};
    argv = argv_of(words);
    CHECK(parse_window_arguments(static_cast<int>(argv.size()), argv.data(), description).error == "unknown option 'b'");

    // The usage: synopsis, the application's options, the backends built and the control switch
    const std::array<ApplicationBackend, 1> backends{ApplicationBackend{"sdl", &make_fake_host}};
    const std::string usage = window_usage(description, backends);
    CHECK(usage.starts_with("app [<session.json>] [--backend qt|sdl] [--dark] [--level N] [--no-control]"));
    CHECK(usage.find("  <session.json>  open this file\n") != std::string::npos);
    CHECK(usage.find("--level N       a level") != std::string::npos);
    CHECK(usage.find("built: sdl; default sdl") != std::string::npos);
    description.control_by_default = false;
    CHECK(window_usage(description, {}).find("--control       open the control endpoint") != std::string::npos);
    CHECK(window_usage(description, {}).find("built: none") != std::string::npos);

    // Frame statistics: the kinds in their order, an unknown one after them
    FrameStatistics statistics({"unchanged", "live", "other"});
    for (int i = 1; i <= 100; ++i) {
        statistics.add(i, "live");
    }
    statistics.add(3.0, "surprise");
    CHECK(statistics.count("live") == 100);
    CHECK(statistics.count("unchanged") == 0);
    const std::string summary = statistics.summary("Counter", "fake host, fake renderer");
    CHECK(summary.starts_with("Counter frame times, fake host, fake renderer:\n"));
    CHECK(summary.find("unchanged                  no frames") != std::string::npos);
    CHECK(summary.find("p50   51.00 ms") != std::string::npos);
    CHECK(summary.find("surprise") > summary.find("other"));
}

//=============================================================================================================

void test_command_model()
{
    const auto entry = [](std::string id, std::string kind, JSONObject value, std::string menu = {}, JSONArray effects = JSONArray{"configure"}) {
        return JSONObject{{"id", id},
                          {"label", id.substr(id.rfind('.') + 1)},
                          {"group", "Group"},
                          {"kind", kind},
                          {"params", value.empty() ? JSONObject{{"type", "object"}} : JSONObject{{"type", "object"}, {"properties", JSONObject{{"value", value}}}}},
                          {"effects", effects},
                          {"enabled", true},
                          {"menu_path", menu},
                          {"default_shortcut", ""}};
    };
    JSONArray commands{entry("app.gain", "parameter", JSONObject{{"type", "number"}, {"minimum", 0}, {"maximum", 2e-6}, {"x-unit", "V"}}),
                       entry("app.tags", "parameter", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "number"}}}, {"x-unit", "T"}}),
                       entry("app.labels", "parameter", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}}),
                       entry("app.mode", "parameter", JSONObject{{"type", "string"}, {"enum", JSONArray{"fast", "exact"}}, {"default", "fast"}}),
                       entry("app.name", "parameter", JSONObject{{"type", "string"}, {"default", "x"}}),
                       entry("app.on", "parameter", JSONObject{{"type", "boolean"}, {"default", true}}),
                       entry("app.steps", "parameter", JSONObject{{"type", "integer"}, {"minimum", 1}}),
                       entry("app.state", "status", {}),
                       entry("app.run", "instant", {}, "Run/Go"),
                       entry("app.stop", "command", {}, "Run/Stop", JSONArray{"record"}),
                       entry("app.about", "status", {}, "Help", JSONArray{"observe"}),
                       JSONObject{{"id", "file.open"},
                                  {"label", "Open"},
                                  {"kind", "dialog"},
                                  {"menu_path", "File/Open"},
                                  {"default_shortcut", "Ctrl+D"},
                                  {"effects", JSONArray{"configure"}},
                                  {"enabled", false},
                                  {"params",
                                   JSONObject{{"type", "object"},
                                              {"properties", JSONObject{{"file", JSONObject{{"type", "string"}}}, {"level", JSONObject{{"type", "integer"}, {"default", 2}}}}},
                                              {"required", JSONArray{"file", "level"}}}}},
                       JSONObject{{"label", "no id"}}};
    CommandModel model;
    model.set_registry(JSONObject{{"version", 3}, {"commands", commands}});
    CHECK(model.version() == 3);
    CHECK(model.registry_commands().size() == 12);
    CHECK(model.find("app.run") != nullptr && model.find("app.nothing") == nullptr);
    CHECK(model.find("file.open")->needs_arguments());
    CHECK(!model.find("app.run")->needs_arguments());
    CHECK(!model.find("app.state")->observe_only() && model.find("app.about")->observe_only());
    CHECK(model.find("app.gain")->value_schema()["x-unit"].to_string() == "V");

    // Window commands come first and replace registry entries of the same id in the menus; check marks
    WindowCommand dark;
    dark.entry.id = "theme.dark";
    dark.entry.label = "Dark";
    dark.menu_path = "View/Theme/Dark";
    dark.checkable = true;
    dark.checked = true;
    dark.entry.shortcut = "Ctrl+D";
    WindowCommand run;
    run.entry.id = "app.run";
    run.entry.label = "Run now";
    run.menu_path = "Run/Now";
    model.set_window_commands({dark, run});
    CHECK(model.window_commands().size() == 2);
    CHECK(model.find_window_command("theme.dark") != nullptr && model.find_window_command("x") == nullptr);
    const std::vector<PaletteEntry> palette = model.palette_entries();
    CHECK(palette.front().id == "theme.dark");
    CHECK(std::ranges::none_of(palette, [](const PaletteEntry& e) { return e.id == "app.state" || e.id == "app.gain"; }));
    CHECK(std::ranges::count_if(palette, [](const PaletteEntry& e) { return e.id == "app.run"; }) == 1);
    CHECK(std::ranges::any_of(palette, [](const PaletteEntry& e) { return e.id == "file.open" && e.label.ends_with("\xE2\x80\xA6") && !e.enabled; }));
    std::vector<MenuItemDescription> menus = model.menus();
    // File and View, then the others (Run), then Help, as on every desktop
    CHECK(menus.size() == 4);
    CHECK(menus.size() == 4 && menus[0].label == "File" && menus[1].label == "View" && menus[2].label == "Run" && menus[3].label == "Help");
    const MenuItemDescription* checked = find_item(menus, "theme.dark");
    CHECK(checked != nullptr && checked->checkable && checked->checked);
    CHECK(find_item(menus, "app.run") != nullptr && find_item(menus, "app.run")->label == "Now");
    CHECK(find_item(menus, "app.stop") != nullptr && find_item(menus, "app.stop")->destructive);
    CHECK(find_item(menus, "app.about") != nullptr && find_item(menus, "app.about")->label == "about");
    // The window's command keeps its key; the registry entry of the same key gives it up (it never ran by it)
    CHECK(find_item(menus, "theme.dark")->shortcut == "Ctrl+D" && find_item(menus, "file.open") != nullptr && find_item(menus, "file.open")->shortcut.empty());
    CHECK(std::ranges::any_of(palette, [](const PaletteEntry& e) { return e.id == "file.open" && e.shortcut.empty(); }));

    // The entries of a menu in the order of its layout, "-" separators, "*" the others; never a doubled separator
    const auto labels_of = [](const std::vector<MenuItemDescription>& items) {
        std::vector<std::string> labels;
        for (const MenuItemDescription& item : items) {
            labels.push_back(item.separator ? std::string("-") : item.label);
        }
        return labels;
    };
    CHECK((labels_of(model.menus()[2].children) == std::vector<std::string>{"Now", "Stop"}));
    model.set_menu_layout("Run", {"app.stop", "-", "-", "*"});
    CHECK((labels_of(model.menus()[2].children) == std::vector<std::string>{"Stop", "-", "Now"}));
    model.set_menu_layout("Run", {"-", "app.stop", "app.missing", "-"});
    CHECK((labels_of(model.menus()[2].children) == std::vector<std::string>{"Stop", "-", "Now"}));
    model.set_menu_layout("View", {"Theme"});
    model.set_menu_layout("View/Theme", {"theme.dark"});
    CHECK(model.menus()[1].children.size() == 1 && model.menus()[1].children[0].label == "Theme");
    CHECK((model.menu_layout("Run") == std::vector<std::string>{"-", "app.stop", "app.missing", "-"}) && model.menu_layout("Edit").empty());

    // A shortcut of the application wins over one of the frame's commands ("app.", "edit.", "view.", "ui.")
    JSONArray clashing{JSONObject{{"id", "app.open"}, {"label", "Open session"}, {"kind", "dialog"}, {"default_shortcut", "Ctrl+O"}, {"menu_path", "File/Open Session"}},
                       JSONObject{{"id", "app.save"}, {"label", "Save session"}, {"kind", "command"}, {"default_shortcut", "Ctrl+S"}, {"menu_path", "File/Save Session"}},
                       JSONObject{{"id", "browse.open"}, {"label", "Open raw"}, {"kind", "dialog"}, {"default_shortcut", "Ctrl+O"}, {"menu_path", "File/Open Raw"}},
                       JSONObject{{"id", "digitize.save"}, {"label", "Save points"}, {"kind", "command"}, {"default_shortcut", "Ctrl+S"}, {"menu_path", "File/Save Points"}}};
    CommandModel shortcuts;
    shortcuts.set_registry(JSONObject{{"version", 1}, {"commands", clashing}});
    CHECK(shortcuts.find("app.open")->shortcut.empty() && shortcuts.find("browse.open")->shortcut == "Ctrl+O");
    CHECK(shortcuts.find("app.save")->shortcut.empty() && shortcuts.find("digitize.save")->shortcut == "Ctrl+S");
    // A window's own command takes a shortcut as well; another application may let its commands yield
    WindowCommand save;
    save.entry.id = "setup.save";
    save.entry.shortcut = "Ctrl+S";
    shortcuts.set_yielding_shortcuts({"digitize."});
    shortcuts.set_window_commands({save});
    CHECK(shortcuts.find("digitize.save")->shortcut.empty());

    // A menu order, a palette filter and icons of the application
    model.set_menu_order({"Help", "*", "File"});
    model.set_palette_filter([](const RegistryCommand& c) { return c.kind == "status"; });
    model.set_icon_resolver([](const RegistryCommand&) { return Icon::Flag; });
    menus = model.menus();
    CHECK(menus.front().label == "Help" && menus.back().label == "File");
    const std::vector<PaletteEntry> statuses = model.palette_entries();
    CHECK(std::ranges::any_of(statuses, [](const PaletteEntry& e) { return e.id == "app.state" && e.icon == Icon::Flag; }));

    // Controls of generated panels from the value schemas, in display units, and back
    const ControlDescription gain = CommandModel::control_of(*model.find("app.gain"), JSONValue(1e-6));
    CHECK(gain.kind == ControlDescription::Kind::Double && gain.unit == "\xC2\xB5V");
    CHECK(std::abs(std::get<double>(gain.value) - 1.0) < 1e-9 && std::abs(gain.maximum - 2.0) < 1e-9);
    CHECK(std::abs(CommandModel::json_of(*model.find("app.gain"), SettingValue(0.5)).to_double() - 5e-7) < 1e-15);
    const ControlDescription tags = CommandModel::control_of(*model.find("app.tags"), JSONValue(JSONArray{1e-15, 2e-15}));
    CHECK(tags.kind == ControlDescription::Kind::Text && std::get<std::string>(tags.value) == "1, 2" && tags.unit == "fT");
    CHECK(CommandModel::json_of(*model.find("app.tags"), SettingValue(std::string("3; 4"))).to_array().size() == 2);
    // A list of names is edited as names, separated by commas or semicolons
    const ControlDescription labels = CommandModel::control_of(*model.find("app.labels"), JSONValue(JSONArray{"superiortemporal-lh", "mean flip"}));
    CHECK(labels.kind == ControlDescription::Kind::Text && std::get<std::string>(labels.value) == "superiortemporal-lh, mean flip");
    const JSONArray names = CommandModel::json_of(*model.find("app.labels"), SettingValue(std::string(" bankssts-lh ; mean flip,,x "))).to_array();
    CHECK(names.size() == 3 && names.at(0).to_string() == "bankssts-lh" && names.at(1).to_string() == "mean flip" && names.at(2).to_string() == "x");
    CHECK(CommandModel::control_of(*model.find("app.mode"), JSONValue()).kind == ControlDescription::Kind::Choice);
    CHECK(std::get<std::string>(CommandModel::control_of(*model.find("app.name"), JSONValue()).value) == "x");
    CHECK(CommandModel::json_of(*model.find("app.name"), SettingValue(std::string("y"))).to_string() == "y");
    CHECK(std::get<bool>(CommandModel::control_of(*model.find("app.on"), JSONValue()).value));
    CHECK(!CommandModel::json_of(*model.find("app.on"), SettingValue(false)).to_bool(true));
    const ControlDescription steps = CommandModel::control_of(*model.find("app.steps"), JSONValue(5));
    CHECK(steps.kind == ControlDescription::Kind::Int && std::get<int>(steps.value) == 5 && steps.maximum >= 20.0);
    CHECK(CommandModel::json_of(*model.find("app.steps"), SettingValue(7.6)).to_integer() == 8);
    CHECK(CommandModel::control_of(*model.find("app.run"), JSONValue()).kind == ControlDescription::Kind::Command);
    for (const auto& [value, text] : std::vector<std::pair<JSONValue, std::string>>{{JSONValue("busy"), "busy"},
                                                                                    {JSONValue(true), "on"},
                                                                                    {JSONValue(42), "42"},
                                                                                    {JSONValue(0.125), "0.125"},
                                                                                    {JSONValue(nullptr), "\xE2\x80\x94"},
                                                                                    {JSONValue(JSONObject{{"a", 1}}), "{\"a\":1}"}}) {
        const ControlDescription status = CommandModel::control_of(*model.find("app.state"), value);
        CHECK(status.kind == ControlDescription::Kind::Status && std::get<std::string>(status.value) == text);
    }
    CHECK(CommandModel::display_unit("M").second == "\xC2\xB5M" && CommandModel::display_unit("T/m").first == 1e13 && CommandModel::display_unit("s").first == 1.0);
    CHECK(CommandModel::value_of_result(JSONValue(JSONObject{{"value", 5}})).to_integer() == 5);
    CHECK(CommandModel::value_of_result(JSONValue(6)).to_integer() == 6);

    // A form that asks for a command's arguments, and the arguments it gives
    const std::vector<ControlDescription> arguments = CommandModel::argument_controls(*model.find("file.open"));
    CHECK(arguments.size() == 2);
    CHECK(std::ranges::any_of(arguments, [](const ControlDescription& c) { return c.id == "file" && c.kind == ControlDescription::Kind::Text; }));
    const JSONObject params = CommandModel::arguments_of(*model.find("file.open"), {{"file", std::string("a.json")}, {"level", 3}, {"other", 1}});
    CHECK(params["file"].to_string() == "a.json" && params["level"].to_integer() == 3 && !params.contains("other"));
    CHECK(!CommandModel::arguments_of(*model.find("file.open"), {{"file", std::string()}}).contains("file"));
}

//=============================================================================================================

void test_command_history()
{
    CommandHistory history(2);
    int value = 0;
    int notified = 0;
    history.set_listener([&notified]() { ++notified; });
    CHECK(!history.undo() && !history.redo());
    for (int i = 1; i <= 3; ++i) {
        const int before = value;
        value = i;
        history.push(UndoableChange{.command = "test.set", .label = std::to_string(i), .undo = [&value, before]() { value = before; }, .redo = [&value, i]() { value = i; }});
    }
    // The oldest change went: two undos take 3 and 2 back
    CHECK(history.can_undo() && !history.can_redo());
    CHECK(history.undo_label() == "3" && history.redo_label().empty());
    CHECK(history.to_json()["undo"].to_array().size() == 2);
    CHECK(history.undo() == std::optional<std::string>("3") && value == 2);
    CHECK(history.undo() == std::optional<std::string>("2") && value == 1);
    CHECK(!history.can_undo() && history.redo_label() == "2");
    CHECK(history.redo() == std::optional<std::string>("2") && value == 2);
    CHECK(history.to_json()["redo"].to_array().at(0).to_string() == "3");
    // A new change drops what could be redone
    history.push(UndoableChange{.label = "9", .undo = [&value]() { value = 2; }, .redo = [&value]() { value = 9; }});
    CHECK(!history.can_redo());
    history.clear();
    CHECK(!history.can_undo() && !history.can_redo());
    CHECK(notified == 8);
    history.set_listener({});
}

//=============================================================================================================

void test_session(const std::filesystem::path& dir)
{
    ApplicationSession session("test_viz_application", dir / "settings");
    CHECK(session.application() == "test_viz_application");
    CHECK(session.file().empty() && !session.dirty() && session.theme() == "light");
    CHECK(session.write().error().code == "invalid_params");
    session.set_theme("dark");
    session.set_workspace(JSONObject{{"layout", JSONObject{{"a", 1}}}});
    session.set_section("example", JSONObject{{"count", 4}});
    CHECK(session.dirty());
    const std::filesystem::path file = dir / "session.json";
    CHECK(session.write(file).has_value());
    CHECK(!session.dirty() && session.file() == file);
    CHECK(session.to_json()["schema"].to_string() == ApplicationSession::kSchema);

    ApplicationSession other("test_viz_application", dir / "settings");
    CHECK(other.read(file).has_value());
    CHECK(other.theme() == "dark" && other.section("example")["count"].to_integer() == 4 && other.section("none").empty());
    CHECK(other.workspace()["layout"]["a"].to_integer() == 1);
    CHECK(!other.recent_files().empty() && std::filesystem::equivalent(other.recent_files().front(), file));
    other.reset();
    CHECK(other.file().empty() && other.theme() == "light" && other.workspace().empty());

    // Wrong files are refused with a reason
    CHECK(other.read(dir / "missing.json").error().code == "not_found");
    {
        std::ofstream(dir / "broken.json") << "{ nope";
        std::ofstream(dir / "foreign.json") << R"({"schema": "mne-cpp.application-session/1", "application": "mne_browse"})";
        std::ofstream(dir / "other.json") << R"({"schema": "something/1"})";
    }
    CHECK(other.read(dir / "broken.json").error().code == "invalid_document");
    CHECK(other.read(dir / "foreign.json").error().message.find("mne_browse") != std::string::npos);
    CHECK(other.read(dir / "other.json").error().code == "invalid_document");
    CHECK(other.write(dir / "no" / "such" / "folder" / "s.json").error().code == "failed");

    // Recent files: the last used first, each once, at most ten, only existing ones
    for (int i = 0; i < 12; ++i) {
        CHECK(session.write(dir / ("s" + std::to_string(i) + ".json")).has_value());
    }
    CHECK(session.write(dir / "s3.json").has_value());
    std::vector<std::filesystem::path> recent = session.recent_files();
    CHECK(recent.size() == ApplicationSession::kRecentFiles);
    CHECK(!recent.empty() && recent.front().filename() == "s3.json");
    CHECK(std::ranges::count_if(recent, [](const std::filesystem::path& p) { return p.filename() == "s3.json"; }) == 1);
    std::filesystem::remove(dir / "s11.json");
    recent = session.recent_files();
    CHECK(std::ranges::none_of(recent, [](const std::filesystem::path& p) { return p.filename() == "s11.json"; }));
}

//=============================================================================================================

void test_application(const std::filesystem::path& dir)
{
    CounterApplication counter(dir / "settings");
    Application& application = counter.application;
    CHECK(application.description().title == "Counter");
    CHECK(application.frame() == nullptr);
    for (const char* id : {"app.open", "app.save", "app.project", "app.quit", "app.about", "app.grant_agents", "app.revoke_agents", "edit.undo", "edit.redo", "view.theme",
                           "view.palette", "view.focus", "view.maximise", "view.layout"}) {
        CHECK(application.registry().find(id).has_value());
    }

    // The registry as JSON with the ui.* entries of a frame that is never shown; without a frame they are gone again
    const JSONObject exported = application.registry_json();
    CHECK(exported["schema"].to_string() == "mne-cpp.command-registry/1");
    const JSONArray& entries = exported["commands"].to_array();
    CHECK(std::ranges::any_of(entries, [](const JSONValue& e) { return e["id"].to_string() == "ui.screenshot"; }));
    CHECK(std::ranges::any_of(entries, [](const JSONValue& e) { return e["id"].to_string() == "example.add" && e["source"].to_string() == "application"; }));
    CHECK(!application.registry().find("ui.screenshot").has_value());

    // Undoable commands through the registry, edit.undo and edit.redo, and whether they apply
    CHECK(application.run("example.add", JSONObject{{"by", 5}}).has_value() && counter.count == 5);
    CHECK(application.run("example.add").has_value() && counter.count == 6);
    CHECK(application.run("example.set", JSONObject{{"value", 13}}).error().message == "13 is not allowed");
    CHECK(application.session().dirty());
    const auto enabled = [&](const char* id) {
        const JSONObject registry = application.registry().to_json();
        for (const JSONValue& e : registry["commands"].to_array()) {
            if (e["id"].to_string() == id) {
                return e["enabled"].to_bool();
            }
        }
        return false;
    };
    CHECK(enabled("edit.undo") && !enabled("edit.redo"));
    CHECK(application.run("edit.undo")->to_object()["undone"].to_string() == "Count 6" && counter.count == 5);
    CHECK(application.run("edit.undo").has_value() && counter.count == 0);
    CHECK(application.run("edit.undo").error().code == "disabled");
    CHECK(application.run("edit.redo")->to_object()["redone"].to_string() == "Count 5" && counter.count == 5);
    CHECK(enabled("edit.redo"));

    // The session: save needs a file first, open restores the application's state and forgets the history
    CHECK(application.run("app.save").error().code == "invalid_params");
    const std::string file = utf8_from_path(dir / "counter.json");
    CHECK(application.run("app.save", JSONObject{{"file", file}})->to_object()["file"].to_string() == file);
    CHECK(!application.session().dirty());
    CHECK(application.run("app.save").has_value());
    CHECK(application.run("example.add", JSONObject{{"by", 10}}).has_value() && counter.count == 15);
    CHECK(application.run("app.open", JSONObject{{"file", file}}).has_value() && counter.count == 5);
    CHECK(!application.history().can_undo());
    CHECK(application.run("app.open", JSONObject{{"file", "missing.json"}}).error().code == "not_found");
    const JSONObject project = application.run("app.project")->to_object();
    CHECK(project["file"].to_string() == file && !project["dirty"].to_bool(true));
    CHECK(project["document"]["sections"]["example"]["count"].to_integer() == 5);
    CHECK(!project["recent"].to_array().empty());
    CHECK(application.run("app.about")->to_object()["title"].to_string() == "Counter");

    // Version, build and the links of MNE-CPP, the same in every application; without a window nothing opens
    const JSONObject about = application.run("app.about")->to_object();
    CHECK(!about["commit"].to_string().empty() && !about["platform"].to_string().empty() && about["backend"].to_string() == "headless");
    CHECK(about["channel"].to_string() == "stable" && !about["location"].to_string().empty());
    CHECK(about["links"].to_array().size() == project_links().size());
    for (const ProjectLink& link : project_links()) {
        const auto opened = application.run(std::format("app.link.{}", link.id), JSONObject{{"open", true}});
        CHECK(opened.has_value() && !(*opened)["opened"].to_bool(true) && (*opened)["url"].to_string().starts_with(link.url));
    }
    // The issue is prefilled with the version and the commit, but not the folder
    const std::string issue = application.run("app.link.report_issue")->to_object()["url"].to_std_string();
    CHECK(issue.starts_with("https://github.com/mne-tools/mne-cpp/issues/new?body=") && issue.contains("Version%3A%203.0.0") && issue.contains("Commit%3A%20"));
    CHECK(!issue.contains("Location"));
    const JSONObject diagnostics = application.run("app.diagnostics")->to_object();
    CHECK(!diagnostics["copied"].to_bool(true) && diagnostics["text"].to_string().contains("Application: Counter\nVersion: 3.0.0\n"));
    CHECK(diagnostics["text"].to_string().contains("Location: "));
    CHECK(!application.run("app.reveal_installation")->to_object()["opened"].to_bool(true));
    // Help of an application opens the manual of its component, kept with the other links
    CHECK(!application.registry().find("app.help").has_value());
    CHECK(find_component_links("mne_browse") != nullptr && find_component_links("mne_browse")->manual == "https://mne-cpp.github.io/docs/manual/browse-raw");

    // Without a frame the view commands and the control channel are not there
    CHECK(application.run("view.theme").error().code == "no_window");
    CHECK(application.run("view.palette").error().code == "no_window");
    CHECK(application.run("view.focus", JSONObject{{"tile", "a"}}).error().code == "no_window");
    CHECK(application.run("view.maximise", JSONObject{{"tile", "a"}}).error().code == "no_window");
    CHECK(application.run("view.layout", JSONObject{{"layout", JSONObject()}}).error().code == "no_window");
    CHECK(application.run("app.grant_agents").error().code == "disabled");
    CHECK(application.run("app.revoke_agents").has_value());
    CHECK(!application.open_control().has_value());
    CHECK(application.control_server() == nullptr);

    // The command line of an Application
    const auto parse = [&application](std::vector<std::string> words) {
        std::vector<char*> argv = argv_of(words);
        return application.parse_arguments(static_cast<int>(argv.size()), argv.data());
    };
    const ApplicationArguments headless = parse({"counter", "--headless", "--control", "--grant-agents", "--frames", "3"});
    CHECK(headless.headless && headless.grant_agents && headless.window.control && headless.window.frames == 3 && headless.window.error.empty());
    CHECK(parse({"counter", "--registry-json"}).registry_json);
    CHECK(parse({"counter", "--headless"}).window.error.find("--control") != std::string::npos);
    CHECK(parse({"counter", "--grant-agents"}).window.error.find("--headless") != std::string::npos);
    CHECK(application.usage({}).find("--registry-json print the command registry") != std::string::npos);

    // Commands from another thread run on the application's thread, once it processes its posted tasks
    auto later = std::async(std::launch::async, [&application]() { return application.run("example.count"); });
    while (later.wait_for(5ms) != std::future_status::ready) {
        application.process_posted();
    }
    CHECK(later.get()->to_object()["count"].to_integer() == 5);
    const CommandOutcome late =
        std::async(std::launch::async, [&application]() { return application.on_application_thread([]() -> CommandOutcome { return JSONValue(1); }, 20ms); }).get();
    CHECK(!late && late.error().code == "timeout");
    application.process_posted();
}

//=============================================================================================================

void test_frame(const std::filesystem::path& dir)
{
    CounterApplication counter(dir / "settings");
    Application& application = counter.application;
    ApplicationFrame frame(application, ApplicationFrame::Options{});
    counter.setup(frame);
    CHECK(application.frame() == &frame);
    CHECK(&frame.application() == &application);
    CHECK(frame.title() == "Counter");
    CHECK(frame.endpoint().application() == "test_viz_application");
    CHECK(&frame.shell().workspace() == &frame.workspace());
    CHECK(frame.text_metrics().advance(Font{}, "MNE") > 0.0);
    Theme listened = Theme::light();
    frame.set_theme_listener([&listened](const Theme& theme) { listened = theme; });
    frame.start();
    frame.start();

    // Palette and menus generated from the registry: the application's and the common commands, of ui.* only the
    // layout's (Window › Arrange) and the panel toggles, not statuses
    const std::vector<PaletteEntry> palette = frame.palette_entries();
    CHECK(std::ranges::any_of(palette, [](const PaletteEntry& e) { return e.id == "example.add"; }));
    CHECK(std::ranges::none_of(palette, [](const PaletteEntry& e) {
        return (e.id.starts_with("ui.") && !e.id.starts_with("ui.layout.") && e.id != "ui.sidebar.toggle" && e.id != "ui.inspector.toggle" && e.id != "ui.dock.toggle" &&
                e.id != "ui.dock.reset") ||
            e.id == "example.count";
    }));
    // The panel toggles carry their shortcuts into the palette and the View menu
    const auto toggle = std::ranges::find(palette, std::string("ui.inspector.toggle"), &PaletteEntry::id);
    CHECK(toggle != palette.end() && toggle->shortcut == "Ctrl+Alt+I");
    CHECK(std::ranges::any_of(palette, [](const PaletteEntry& e) { return e.id == "ui.layout.reset"; }));
    const std::vector<MenuItemDescription> menus = frame.menus();
    CHECK(has_menu(menus, "File") && has_menu(menus, "Edit") && has_menu(menus, "View") && has_menu(menus, "Example") && has_menu(menus, "Help"));
    CHECK(menus.front().label == "File" && menus[1].label == "Edit" && menus.back().label == "Help");
    CHECK(find_item(menus, "edit.undo") != nullptr && !find_item(menus, "edit.undo")->enabled);
    CHECK(find_item(menus, "ui.layout.reset") != nullptr && find_item(menus, "ui.sidebar.toggle") != nullptr);
    CHECK(find_item(menus, "ui.inspector.toggle") != nullptr && find_item(menus, "ui.inspector.toggle")->shortcut == "Ctrl+Alt+I");
    CHECK(find_item(menus, "ui.sidebar.toggle")->shortcut == "Ctrl+Alt+S");

    // A command that shows something (ui_hints "reveals") brings its tile back and to the front; a refused one does not
    for (const bool succeeds : {false, true}) {
        CommandEntry show;
        show.id = succeeds ? "example.show" : "example.show_nothing";
        show.label = "Show second";
        show.description = "Shows the second tile.";
        show.ui_hints = JSONObject{{"reveals", "b"}};
        show.handler = [succeeds](const JSONObject&) -> CommandOutcome {
            if (!succeeds) {
                return std::unexpected(CommandError{"invalid_params", "nothing", "something"});
            }
            return JSONValue(JSONObject{});
        };
        CHECK(application.add_command(std::move(show)).has_value());
    }
    CHECK(frame.workspace().hide_tile("b") && frame.workspace().is_hidden("b"));
    CHECK(!application.run("example.show_nothing").has_value() && frame.workspace().is_hidden("b"));
    CHECK(application.run("example.show").has_value());
    CHECK(!frame.workspace().is_hidden("b") && frame.workspace().layout().focused_tile() == "b");
    CHECK(frame.workspace().focus_tile("a") && application.run("example.show").has_value() && frame.workspace().layout().focused_tile() == "b");

    // Every action dispatches through the registry; the history updates the menus at the next update
    frame.trigger("example.add");
    CHECK(counter.count == 1);
    frame.update(steady_now_ms());
    CHECK(find_item(frame.menus(), "edit.undo") != nullptr && find_item(frame.menus(), "edit.undo")->enabled);
    frame.trigger("edit.undo");
    CHECK(counter.count == 0);
    frame.trigger("edit.redo");
    CHECK(counter.count == 1);
    frame.trigger("no.such.command");
    // An observing command shows its result, a failing one its error
    frame.trigger("app.project");
    CHECK(!frame.inspect()["toasts"].to_array().empty());
    // About, without a Help panel of the application: the frame's, with the build, the installation and the links (FR-003)
    frame.trigger("app.about");
    CHECK(frame.shell().panel_shown("about"));
    CHECK(frame.shell().version_card().version == "3.0.0" && frame.shell().version_card().channel == "Stable");
    frame.trigger("version.open");
    CHECK(frame.shell().version_popover_open());
    frame.trigger("version.close");
    CHECK(!frame.shell().version_popover_open());
    frame.trigger("view.palette");
    CHECK(frame.inspect()["palette_open"].to_bool());
    frame.shell().palette().close();

    // A command with arguments asks for them in a form generated from its schema, then runs from the form's button
    frame.trigger("example.set");
    CHECK(frame.form_command() == "example.set");
    CHECK(frame.command_form() != nullptr);
    if (frame.command_form() != nullptr) {
        frame.command_form()->set_value("value", 42);
        frame.command_form()->trigger("__run");
    }
    frame.update(steady_now_ms());
    CHECK(counter.count == 42 && frame.command_form() == nullptr);
    frame.trigger("example.set");
    frame.trigger("dock.close.command");
    CHECK(frame.command_form() == nullptr);
    // app.save without a file asks for one: by the host's file dialog, else in the form
    frame.trigger("app.save");
    CHECK(frame.form_command() == "app.save");
    if (frame.command_form() != nullptr) {
        frame.command_form()->set_value("file", utf8_from_path(dir / "frame.json"));
        frame.command_form()->trigger("__run");
    }
    frame.update(steady_now_ms());
    CHECK(application.session().file() == dir / "frame.json");
    CHECK(std::filesystem::exists(dir / "frame.json"));

    // Theme and layout through the view commands, kept in the session
    CHECK(application.run("view.theme", JSONObject{{"theme", "dark"}})->to_object()["theme"].to_string() == "dark");
    CHECK(frame.theme().is_dark && listened.is_dark && frame.inspect()["theme"].to_string() == "dark");
    CHECK(application.run("view.theme").has_value() && !frame.theme().is_dark);
    const JSONObject layout = frame.layout_json();
    CHECK(application.run("view.maximise", JSONObject{{"tile", "b"}}).has_value());
    CHECK(application.run("view.focus", JSONObject{{"tile", "a"}}).has_value());
    CHECK(application.run("view.focus", JSONObject{{"tile", "zz"}}).error().code == "unknown_tile");
    CHECK(application.run("view.maximise", JSONObject{{"tile", "zz"}}).error().code == "unknown_tile");
    CHECK(application.run("view.layout", JSONObject{{"layout", JSONObject{{"nonsense", 1}}}}).error().code == "invalid_params");
    CHECK(application.run("view.layout", JSONObject{{"layout", layout}}).has_value());
    CHECK(application.run("ui.layout.reset").has_value());
    CHECK(!frame.apply_layout(JSONObject()));
    CHECK(application.run("view.theme", JSONObject{{"theme", "dark"}}).has_value());
    CHECK(application.run("app.save").has_value());
    CHECK(application.run("view.theme", JSONObject{{"theme", "light"}}).has_value());
    CHECK(application.run("app.open", JSONObject{{"file", utf8_from_path(dir / "frame.json")}}).has_value());
    CHECK(frame.theme().is_dark);

    // ui.inspect material and screenshots of the window and of a tile, drawn offscreen
    const JSONObject inspected = frame.inspect();
    CHECK(inspected["application"].to_string() == "test_viz_application" && inspected["host"].to_string() == "headless");
    CHECK(inspected["tiles"].to_array().size() == 2);
    // The tile with the focus, e.g. the view of the file just opened
    CHECK(inspected["focused"].to_std_string() == frame.workspace().layout().focused_tile());
    CHECK(!inspected["control"]["open"].to_bool(true));
    const std::optional<Image> window = frame.screenshot({}, 640, 400, 1.0);
    CHECK(window && window->width == 640 && window->height == 400);
    const std::optional<Image> tile = frame.screenshot("a", 0, 0, 2.0);
    CHECK(tile && tile->width > 0);
    CHECK(!frame.screenshot("zz"));
    if (window) {
        CHECK(png_of(*window, "Counter").size() > 100);
    }

    // Granting agents asks first; without a control channel the grant fails and says so
    frame.trigger("app.grant_agents");
    CHECK(frame.inspect()["dialog"]["id"].to_string() == "grant");
    frame.trigger("dialog.confirm.grant");
    // A command that does not apply says so instead of running
    application.history().clear();
    frame.update(steady_now_ms());
    frame.trigger("edit.undo");
    CHECK(counter.count == 42);

    // Registry changes reach the palette at the next update
    CHECK(application
              .add_command(CommandEntry{.id = "example.later",
                                        .label = "Later",
                                        .group = "Example",
                                        .kind = CommandKind::Instant,
                                        .effects = EffectObserve,
                                        .handler = [](const JSONObject&) -> CommandOutcome { return JSONValue(JSONObject()); }})
              .has_value());
    frame.update(steady_now_ms());
    CHECK(std::ranges::any_of(frame.palette_entries(), [](const PaletteEntry& e) { return e.id == "example.later"; }));
    frame.refresh_commands();
    CHECK(frame.commands().find("example.later") != nullptr);
    frame.notify("Hello", std::string(300, 'x'), StatusSeverity::Positive);

    // A guard of the application stops the commands the window starts, e.g. to ask first
    const int counted = counter.count;
    frame.set_command_guard([](const std::string& id, const JSONObject&) { return id != "example.add"; });
    frame.trigger("example.add");
    frame.update(steady_now_ms());
    CHECK(counter.count == counted);
    frame.set_command_guard({});

    // Closing with unsaved changes asks first, names what is not saved and offers to save it
    CHECK(application.run("example.add").has_value());
    bool saved = false;
    frame.set_unsaved_handler([] { return std::vector<InspectorRow>{InspectorRow{.label = "Averages", .value = "4", .severity = StatusSeverity::Warning, .mono = false, .level = -1.0}}; });
    frame.set_save_handler([&saved] { saved = true; });
    CHECK(!frame.request_close());
    const JSONValue asked = frame.inspect()["dialog"];
    CHECK(asked["buttons"]["alternative"].to_std_string() == "Save\xE2\x80\xA6" && asked["buttons"]["confirm"].to_std_string() == "Quit without saving");
    CHECK(asked["details"].to_array(JSONArray()).size() == 2 && asked["details"].to_array(JSONArray()).at(0)["label"].to_std_string() == "Averages");
    CHECK(asked["message"].to_std_string().find("app.save") == std::string::npos);
    frame.trigger("dialog.alternative.close");
    CHECK(saved && !application.quit_requested() && frame.inspect()["dialog"].is_null());
    frame.set_unsaved_handler({});
    frame.set_save_handler({});

    // Without unsaved work of the application only the session is asked about; without a host the frame's runner ends
    CHECK(!frame.request_close());
    CHECK(frame.inspect()["dialog"]["id"].to_string() == "close");
    frame.trigger("dialog.confirm.close");
    CHECK(application.quit_requested());
    CHECK(frame.request_close());
}

//=============================================================================================================

/** A view the tools work on: the measure tool reads a value, the zoom tool does not work in it. */
class ToolView : public ToolTarget
{
public:
    std::string tool;
    std::vector<JSONObject> applied;

    std::string tool_unavailable(const std::string& id) const override
    {
        return id == "zoom" ? std::string("Zoom needs a recording") : std::string();
    }
    void set_tool(const std::string& id, SettingsForm*) override
    {
        tool = id;
    }
    std::vector<ToolReadout> tool_readout() const override
    {
        return {ToolReadout{"dt", tool == "measure" ? "120.0 ms" : "-", "Time between the cursors"}};
    }
    std::expected<JSONValue, std::string> apply_tool(const std::string& id, const JSONObject& params) override
    {
        if (!params.contains("t0")) {
            return std::unexpected("needs t0");
        }
        applied.push_back(params);
        return JSONValue(JSONObject{{"tool", id}, {"t0", params["t0"]}});
    }
};

void test_window_tools(const std::filesystem::path& dir)
{
    // The tools of the palette as commands: a command per tool in View › Tools and the palette, ui.tool.* for agents
    CounterApplication counter(dir / "tool_settings");
    Application& application = counter.application;
    ApplicationFrame frame(application, ApplicationFrame::Options{});
    counter.setup(frame);
    ToolView view;
    WorkbenchTile a = *frame.workspace().tile("a");
    a.tools = &view;
    frame.workspace().update_tile(a);
    frame.workspace().focus_tile("a");
    // Without tools a window offers no commands of the palette to choose one, only the empty list
    CHECK(application.run("ui.tool.list").has_value() && !application.registry().find("ui.tool.select") && !application.registry().find("ui.tool.apply"));
    ToolRegistry& tools = frame.shell().tools();
    tools.set_tools({ToolDescription{"navigate", "Navigate", Icon::Pointer, U'V', CursorShape::Default, {}, "Scroll and zoom the view."},
                     ToolDescription{"zoom", "Zoom", Icon::ZoomIn, U'Z', CursorShape::Crosshair, {}, "Zoom into a box."},
                     ToolDescription{"measure", "Measure", Icon::Ruler, U'M', CursorShape::Crosshair, {}, "Two cursors."}});
    tools.options("measure")->add_bool("snap", "Snap to peaks", true);
    frame.start();
    // With tools they are there, their examples naming this window's tools and the options added after them
    const std::optional<CommandEntry> select = application.registry().find("ui.tool.select");
    CHECK(select && select->examples.size() == 1 && select->examples.front()["tool"].to_std_string() == "navigate");
    const std::optional<CommandEntry> options = application.registry().find("ui.tool.options");
    CHECK(options && options->examples.front()["tool"].to_std_string() == "measure" && options->examples.front()["values"]["snap"].to_bool(false));
    // An option set to the value it has is no error
    CHECK(application.run("ui.tool.options", JSONObject{{"tool", "measure"}, {"values", JSONObject{{"snap", true}}}}).has_value());
    frame.update(steady_now_ms());
    CHECK(application.registry().find("tool.measure").has_value());
    const std::vector<MenuItemDescription> menus = frame.menus();
    const MenuItemDescription* item = find_item(menus, "tool.measure");
    CHECK(item != nullptr && item->label == "Measure");
    CHECK(std::ranges::any_of(frame.palette_entries(), [](const PaletteEntry& e) { return e.id == "tool.zoom"; }));

    // Which tools there are and which works in the focused view
    const JSONObject listed = application.run("ui.tool.list")->to_object();
    const JSONArray list = listed["tools"].to_array();
    CHECK(listed["active"].to_string() == "navigate" && listed["tile"].to_string() == "a" && list.size() == 3);
    CHECK(list[1]["available"].to_bool() == false && list[1]["reason"].to_string() == "Zoom needs a recording" && list[2]["key"].to_string() == "M");
    CHECK(list[2]["options"].to_array().size() == 1 && list[2]["options"][0]["key"].to_string() == "snap");
    // Chosen by command, as by the person; every view takes it
    CHECK(application.run("tool.measure").has_value() && tools.active() == "measure");
    frame.update(steady_now_ms());
    CHECK(view.tool == "measure");
    const JSONObject zoomed = application.run("ui.tool.select", JSONObject{{"tool", "zoom"}})->to_object();
    CHECK(zoomed["active"].to_string() == "zoom" && !zoomed["available"].to_bool() && zoomed["reason"].to_string() == "Zoom needs a recording");
    CHECK(application.run("ui.tool.select", JSONObject{{"tool", "lasso"}}).error().code == "unknown_tool");
    CHECK(application.run("ui.tool.readout")->to_object()["reason"].to_string() == "Zoom needs a recording");
    CHECK(application.run("ui.tool.select", JSONObject{{"tool", "measure"}}).has_value());
    frame.update(steady_now_ms());
    const JSONArray readout = application.run("ui.tool.readout")->to_object()["readout"].to_array();
    CHECK(readout.size() == 1 && readout[0]["value"].to_string() == "120.0 ms");
    // Options, checked against their fields
    CHECK(application.run("ui.tool.options", JSONObject{{"values", JSONObject{{"snap", false}}}}).has_value() && !tools.options("measure")->get<bool>("snap"));
    CHECK(application.run("ui.tool.options", JSONObject{{"values", JSONObject{{"snap", "yes"}}}}).error().code == "invalid_params");
    CHECK(application.run("ui.tool.options", JSONObject{{"tool", "lasso"}, {"values", JSONObject()}}).error().code == "unknown_tool");
    // What a person does with a tool, with its parameters
    const CommandOutcome applied = application.run("ui.tool.apply", JSONObject{{"tool", "measure"}, {"params", JSONObject{{"t0", 1.5}}}});
    CHECK(applied.has_value() && (*applied)["t0"].to_double() == 1.5 && view.applied.size() == 1);
    CHECK(application.run("ui.tool.apply", JSONObject{{"params", JSONObject()}}).error().code == "tool_failed");
    CHECK(application.run("ui.tool.apply", JSONObject{{"tool", "zoom"}, {"params", JSONObject{{"t0", 1.0}}}}).error().code == "tool_unavailable");
    CHECK(application.run("ui.tool.apply", JSONObject{{"tool", "measure"}, {"tile", "b"}, {"params", JSONObject{{"t0", 1.0}}}}).error().code == "tool_unavailable");
    // Other tools: the commands follow
    tools.set_tools({ToolDescription{"navigate", "Navigate", Icon::Pointer, U'V', CursorShape::Default, {}, "Scroll."}});
    CHECK(!application.registry().find("tool.measure").has_value() && application.registry().find("tool.navigate").has_value());
}

//=============================================================================================================

void test_window_layout(const std::filesystem::path& dir)
{
    // The steps of the window, what a person changes in them, kept in the application's settings
    const std::filesystem::path settings = dir / "layout_settings";
    TileWorkspace view_c;
    const auto open = [&view_c](CounterApplication& counter, ApplicationFrame& frame) {
        counter.setup(frame);
        WorkbenchTile c;
        c.id = "c";
        c.title = "Third";
        c.client = &view_c;
        frame.add_view(c, "b", DockSide::Bottom);
        WindowLayout& layout = frame.window_layout();
        layout.set_base(frame.workspace().layout());
        StepLayout one;
        one.step = "one";
        one.tiles = {"a", "b"};
        StepLayout two;
        two.step = "two";
        two.tiles = {"c"};
        layout.set_steps({one, two});
        frame.start();
        layout.enter("one");
    };
    {
        CounterApplication counter(settings);
        Application& application = counter.application;
        ApplicationFrame frame(application, ApplicationFrame::Options{});
        open(counter, frame);
        TileWorkspace& workspace = frame.workspace();
        WindowLayout& layout = frame.window_layout();
        CHECK(layout.file() == settings / "layout.json");
        CHECK(workspace.layout().tiles() == (std::vector<std::string>{"a", "b"}) && workspace.is_hidden("c"));

        // ui.tiles.hide hides a tile in the step, undoably; another step and back keep it hidden
        const CommandOutcome hidden = application.run("ui.tiles.hide", JSONObject{{"tile", "b"}});
        CHECK(hidden && (*hidden)["changed"].to_bool() && (*hidden)["step"].to_string() == "one" && workspace.is_hidden("b"));
        CHECK(!(*application.run("ui.tiles.hide", JSONObject{{"tile", "b"}}))["changed"].to_bool());
        layout.enter("two");
        CHECK(workspace.layout().tiles() == std::vector<std::string>{"c"});
        layout.enter("one");
        CHECK(workspace.is_hidden("b") && !workspace.is_hidden("a"));
        CHECK(application.history().undo_label() == "Hide Second");
        CHECK(application.run("edit.undo").has_value() && !workspace.is_hidden("b"));
        CHECK(application.run("edit.redo").has_value() && workspace.is_hidden("b"));
        // Structured errors with hints
        const CommandOutcome unknown = application.run("ui.tiles.show", JSONObject{{"tile", "zz"}});
        CHECK(!unknown && unknown.error().code == "unknown_tile" && unknown.error().hint.find("ui.tiles.list") != std::string::npos);
        CHECK(application.run("ui.tiles.hide", JSONObject()).error().code == "invalid_params");
        const CommandOutcome focus = application.run("view.focus", JSONObject{{"tile", "b"}});
        CHECK(!focus && focus.error().code == "hidden" && focus.error().hint == "ui.tiles.show shows it");
        CHECK(application.run("view.maximise", JSONObject{{"tile", "b"}}).error().code == "hidden");
        CHECK(application.run("ui.sidebar.toggle").error().code == "no_side_panel");
        CHECK(application.run("ui.inspector.mode", JSONObject{{"mode", "sometimes"}}).error().code == "invalid_params");
        // A detached tile is shown and hidden in its own window
        CHECK(workspace.detach("a"));
        CHECK(application.run("ui.tiles.hide", JSONObject{{"tile", "a"}}).error().code == "undocked");
        CHECK(workspace.redock("a"));
        // ui.tiles.show brings a tile of another step into this one
        const CommandOutcome shown = application.run("ui.tiles.show", JSONObject{{"tile", "c"}});
        CHECK(shown && (*shown)["visible"].to_bool() && !workspace.is_hidden("c") && workspace.layout().focused_tile() == "c");

        // ui.tiles.undock needs windows of a host: headless it says so
        const CommandOutcome headless = application.run("ui.tiles.undock", JSONObject{{"tile", "a"}});
        CHECK(!headless && headless.error().code == "no_window_support" && headless.error().hint.find("maximise") != std::string::npos);
        CHECK(application.run("ui.tiles.dock", JSONObject{{"tile", "a"}}).error().code == "not_undocked");
        {
            mne::test::FakeWindowHost host;
            const mne::test::HostConnection connection(layout, host);
            CHECK(application.run("ui.tiles.undock", JSONObject{{"tile", "zz"}}).error().code == "unknown_tile");
            CHECK(application.run("ui.tiles.undock", JSONObject{{"tile", "b"}}).error().code == "hidden");
            const CommandOutcome undocked = application.run("ui.tiles.undock", JSONObject{{"tile", "a"}});
            CHECK(undocked && (*undocked)["undocked"].to_bool() && (*undocked)["window"]["screen"].to_string() == "Built-in Display" && host.windows.size() == 1);
            CHECK(application.run("ui.tiles.undock", JSONObject{{"tile", "a"}}).error().code == "already_undocked");
            CHECK(application.history().undo_label() == "Undock First");
            // ui.inspect reports the undocked tile with its window
            const JSONObject undockedTile = application.run("ui.inspect")->to_object()["layout"]["tiles"].to_array()[0].to_object();
            CHECK(undockedTile["undocked"].to_bool() && undockedTile["window"]["width"].to_int() > 0 && !undockedTile["visible"].to_bool());
            // The layout popover docks it, undoably
            frame.trigger("arrange.open");
            frame.trigger("arrange.dock.a");
            host.run_posted();
            CHECK(!layout.is_undocked("a") && host.windows.empty() && application.history().undo_label() == "Dock First");
            CHECK(application.run("edit.undo").has_value() && layout.is_undocked("a"));
            frame.trigger("arrange.close");
            const CommandOutcome docked = application.run("ui.tiles.dock", JSONObject{{"tile", "a"}});
            CHECK(docked && !(*docked)["undocked"].to_bool() && host.windows.empty() && workspace.layout().contains("a"));
            CHECK(application.run("ui.tiles.dock", JSONObject{{"tile", "zz"}}).error().code == "unknown_tile");
        }

        // ui.inspect and ui.tiles.list report every tile shown or hidden, the side panel and the inspector
        const JSONObject inspected = application.run("ui.inspect")->to_object();
        const JSONObject& listed = inspected["layout"].to_object();
        CHECK(listed["step"].to_string() == "one" && listed["changed"].to_bool() && listed["inspector"]["mode"].to_string() == "automatic");
        CHECK(listed["tiles"].to_array().size() == 3 && listed["tiles"].to_array()[1]["hidden"].to_bool() && !listed["side_panel"]["available"].to_bool());
        CHECK(application.run("ui.tiles.list")->to_object()["tiles"].to_array().size() == 3);

        // The popover's eye and reset, undoable as the commands
        frame.trigger("arrange.open");
        CHECK(frame.shell().layout_popover_open());
        frame.trigger("arrange.tile.c");
        CHECK(workspace.is_hidden("c") && application.history().undo_label() == "Hide Third");
        frame.trigger("arrange.reset");
        CHECK(!workspace.is_hidden("b") && workspace.is_hidden("c") && !layout.to_json()["changed"].to_bool());
        CHECK(application.run("edit.undo").has_value() && workspace.is_hidden("b"));
        frame.trigger("arrange.close");
        CHECK(!frame.shell().layout_popover_open());

        // The inspector mode, kept in the settings
        InspectorSection section;
        section.id = "pick";
        section.title = "Pick";
        frame.shell().set_inspector("Pick", {section}, false);
        CHECK(!frame.shell().inspector_shown());
        const CommandOutcome always = application.run("ui.inspector.mode", JSONObject{{"mode", "always"}});
        CHECK(always && (*always)["shown"].to_bool() && frame.shell().inspector_mode() == InspectorMode::Always);
        CHECK(application.run("edit.undo").has_value() && frame.shell().inspector_mode() == InspectorMode::Automatic);
        CHECK(application.run("edit.redo").has_value() && frame.shell().inspector_mode() == InspectorMode::Always);
        // ui.inspector.toggle closes it: it stays closed when something is picked, until it is opened again
        const CommandOutcome closed = application.run("ui.inspector.toggle");
        CHECK(closed && !(*closed)["shown"].to_bool(true) && (*closed)["closed"].to_bool() && application.history().undo_label() == "Close the inspector");
        frame.shell().set_inspector("Pick 2", {section}, true);
        CHECK(!frame.shell().inspector_shown() && frame.shell().inspector_has_unseen_content());
        CHECK(application.run("ui.tiles.list")->to_object()["inspector"]["unseen"].to_bool());
        CHECK(application.run("edit.undo").has_value() && frame.shell().inspector_shown());
        CHECK(application.run("edit.redo").has_value() && !frame.shell().inspector_shown());
        // its toggle in the title bar opens it again, undoably, as does ui.inspector.toggle with "shown"
        frame.trigger("panel.inspector");
        CHECK(frame.shell().inspector_shown() && application.history().undo_label() == "Open the inspector");
        frame.trigger("panel.inspector");
        const CommandOutcome opened = application.run("ui.inspector.toggle", JSONObject{{"shown", true}});
        CHECK(opened && (*opened)["shown"].to_bool() && !(*opened)["closed"].to_bool(true) && (*opened)["mode"].to_string() == "always");
        // Closed, the inspector comes back by each of its ways: its toggle in the title bar, its shortcut and its entry
        // in the View menu, whose check mark follows it (the host is asked for new menus when it changes)
        int menusChanged = 0;
        frame.set_host(ApplicationHostHooks{.menus_changed = [&menusChanged]() { ++menusChanged; }, .close = {}});
        const auto inspector_checked = [&frame]() {
            const std::vector<MenuItemDescription> menus = frame.menus();
            const MenuItemDescription* item = find_item(menus, "ui.inspector.toggle");
            CHECK(item != nullptr && item->checkable && item->label == "Inspector" && item->shortcut == "Ctrl+Alt+I");
            return item != nullptr && item->checked;
        };
        for (int way = 0; way < 3; ++way) {
            CHECK(application.run("ui.inspector.toggle", JSONObject{{"shown", false}}).has_value() && !frame.shell().inspector_shown());
            const int before = menusChanged;
            frame.update(steady_now_ms());
            CHECK(menusChanged == before + 1 && !inspector_checked());
            if (way == 0) {
                frame.trigger("panel.inspector");
            } else if (way == 1) {
                frame.shell().handle_key(KeyEvent{.key = Key::Character, .character = U'I', .modifiers = Modifier::Ctrl | Modifier::Alt});
            } else {
                frame.trigger("ui.inspector.toggle");
            }
            CHECK(frame.shell().inspector_shown() && !frame.shell().inspector_closed());
            frame.update(steady_now_ms());
            CHECK(menusChanged == before + 2 && inspector_checked());
        }
        frame.trigger("arrange.inspector_mode.hidden");
        frame.shell().set_inspector("Pick", {section}, true);
        CHECK(!frame.shell().inspector_shown() && application.history().undo_label() == "Inspector hidden");

        // The step's panel collapses by the close button of its tab and ui.sidebar.toggle, per step
        TileWorkspace panel;
        frame.shell().set_side_panel("Step one", &panel, false);
        frame.trigger("dock.close.step");
        CHECK(frame.shell().side_collapsed() && application.history().undo_label() == "Collapse the step panel");
        const CommandOutcome toggled = application.run("ui.sidebar.toggle");
        CHECK(toggled && (*toggled)["shown"].to_bool() && (*toggled)["title"].to_string() == "Step one");
        // its toggle, undoably
        frame.trigger("panel.side_panel");
        CHECK(frame.shell().side_collapsed() && application.history().undo_label() == "Collapse the step panel");
        CHECK(application.run("edit.undo").has_value() && !frame.shell().side_collapsed());
        CHECK(application.run("ui.sidebar.toggle", JSONObject{{"shown", false}}).has_value() && frame.shell().side_collapsed());
        // Collapsed, it comes back by its toggle, its shortcut and its View menu entry, which is checked while it is open
        const auto side_checked = [&frame]() {
            const std::vector<MenuItemDescription> menus = frame.menus();
            const MenuItemDescription* item = find_item(menus, "ui.sidebar.toggle");
            CHECK(item != nullptr && item->checkable && item->enabled && item->label == "Step Panel" && item->shortcut == "Ctrl+Alt+S");
            return item != nullptr && item->checked;
        };
        for (int way = 0; way < 3; ++way) {
            CHECK(frame.shell().side_collapsed() && !side_checked());
            if (way == 0) {
                frame.trigger("panel.side_panel");
            } else if (way == 1) {
                frame.shell().handle_key(KeyEvent{.key = Key::Character, .character = U'S', .modifiers = Modifier::Ctrl | Modifier::Alt});
            } else {
                frame.trigger("ui.sidebar.toggle");
            }
            CHECK(!frame.shell().side_collapsed() && side_checked());
            CHECK(application.run("ui.sidebar.toggle", JSONObject{{"shown", false}}).has_value());
        }
        frame.set_host({});
        layout.enter("two");
        CHECK(!frame.shell().side_collapsed());
        layout.enter("one");
        CHECK(frame.shell().side_collapsed());

        // The dock for agents: listed, a panel moved and shown, undoably; collapsed to its icons and reset
        CHECK(application.run("ui.sidebar.toggle", JSONObject{{"shown", true}}).has_value());
        frame.shell().set_inspector_shown(true);
        const CommandOutcome docked = application.run("ui.dock.list");
        CHECK(docked && (*docked)["groups"].to_array().size() == 2 && (*docked)["groups"][0]["panels"][0]["id"].to_string() == "step" &&
              (*docked)["groups"][1]["panels"][0]["id"].to_string() == "inspector" && (*docked)["shown"].to_array().size() == 2);
        const CommandOutcome moved = application.run("ui.dock.move", JSONObject{{"panel", "inspector"}, {"group", 0}});
        CHECK(moved && (*moved)["groups"].to_array().size() == 1 && application.history().undo_label() == "Arrange the panels");
        CHECK(frame.shell().panel_shown("inspector") && !frame.shell().panel_shown("step"));
        CHECK(application.run("dock.show.step").has_value() && frame.shell().panel_shown("step") && !frame.shell().panel_shown("inspector"));
        CHECK(application.run("edit.undo").has_value() && frame.shell().dock().groups().size() == 2);
        CHECK(application.run("ui.dock.move", JSONObject{{"panel", "nothing"}, {"group", 0}}).error().code == "unknown_panel");
        const CommandOutcome collapsed = application.run("ui.dock.toggle");
        CHECK(collapsed && frame.shell().dock().strip() && !frame.shell().panel_shown("step"));
        CHECK(application.run("ui.dock.show", JSONObject{{"panel", "step"}}).has_value() && !frame.shell().dock().strip() && frame.shell().panel_shown("step"));
        CHECK(application.run("ui.dock.resize", JSONObject{{"width", 400.0}}).has_value() && frame.shell().dock().width() == 400.0);
        CHECK(application.run("ui.dock.reset").has_value() && frame.shell().dock().width() == PanelDock::default_width);
        // View › Panels lists them with Ctrl+1 and on
        {
            const std::vector<MenuItemDescription> menus = frame.menus();
            const MenuItemDescription* step = find_item(menus, "dock.show.step");
            const MenuItemDescription* inspector = find_item(menus, "dock.show.inspector");
            CHECK(step != nullptr && step->label == "Step Panel" && step->shortcut == "Ctrl+1");
            CHECK(inspector != nullptr && inspector->label == "Inspector" && inspector->shortcut == "Ctrl+2");
        }
        frame.shell().set_side_panel({}, nullptr, false);
    }
    {
        // The next window of the application shows the step as the person left it
        CounterApplication counter(settings);
        ApplicationFrame frame(counter.application, ApplicationFrame::Options{});
        open(counter, frame);
        CHECK(frame.workspace().is_hidden("b") && frame.shell().inspector_mode() == InspectorMode::Hidden);
        frame.reset_layout();
        CHECK(!frame.workspace().is_hidden("b"));
    }
}

//=============================================================================================================

/** The brand mark: the application's icon from embedded PNG bytes or a file, resampled by area to twice the mark. */
void test_update_check(const std::filesystem::path& dir)
{
    CounterApplication counter(dir / "updates");
    Application& application = counter.application;
    for (const char* id : {"app.update.status", "app.update.check", "app.update.settings"}) {
        CHECK(application.registry().find(id).has_value());
    }
    UpdateChecker& checker = application.update_checker();
    std::atomic<int> fetched{0};
    checker.set_fetcher([&fetched](const std::string&, std::chrono::milliseconds, const std::function<bool()>&) -> Expected<std::string> {
        ++fetched;
        // The catalog of MNE Launcher's channel, whose runtime is the version of MNE-CPP (LA-006)
        return std::string(R"({"schema": "mne-cpp.launcher-manifest/1", "channel": "stable", "serial": 1, "published": "2026-12-20T06:00:00Z",
                               "components": [{"id": "runtime", "name": "MNE-CPP runtime", "kind": "runtime", "version": "99.0.0",
                                               "archives": [{"platform": "linux", "arch": "x86_64", "url": "https://example.invalid/r.tar.gz", "size": 1,
                                                             "sha256": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"}]}]})");
    });
    std::atomic<bool> recording{true};
    checker.set_lockout([&recording]() { return recording ? std::string("a recording runs") : std::string(); });

    ApplicationFrame frame(application, ApplicationFrame::Options{});
    counter.setup(frame);
    frame.start();
    CHECK(find_item(frame.menus(), "app.update.check") != nullptr);
    // The links of MNE-CPP in the Help menu, the less used ones under MNE-CPP on the Web
    CHECK(find_item(frame.menus(), "app.link.report_issue") != nullptr && find_item(frame.menus(), "app.link.third_party") != nullptr);
    CHECK(find_item(frame.menus(), "app.diagnostics") != nullptr);
    const auto toast_shown = [&frame](std::string_view id) {
        const std::vector<std::string> shown = frame.shell().toasts();
        return std::ranges::find(shown, id) != shown.end();
    };

    // During a recording Help > Check for Updates is refused with a notice and reads nothing
    frame.trigger("app.update.check");
    CHECK(fetched == 0 && toast_shown("notice") && !toast_shown("app.update"));

    // Afterwards the check runs in the background; a newer version shows as a toast at the next update
    recording = false;
    frame.trigger("app.update.check");
    CHECK(checker.wait(std::chrono::seconds(10)) && fetched == 1);
    CHECK(checker.status().state == UpdateState::Available && checker.status().available_version == "99.0.0");
    frame.update(steady_now_ms());
    CHECK(toast_shown("app.update"));
    const auto status = application.run("app.update.status");
    CHECK(status.has_value() && (*status)["show_notice"].to_bool());

    // A newer version found while a recording starts is not shown
    recording = true;
    CHECK(!(*application.run("app.update.status"))["show_notice"].to_bool());
}

void test_brand_mark(const std::filesystem::path& dir)
{
    // Red left, blue right of x = 128; green above y = 100
    RasterImage icon(256, 256);
    for (int y = 0; y < 256; ++y) {
        for (int x = 0; x < 256; ++x) {
            icon.set_pixel(x, y, RGB{static_cast<std::uint8_t>(x < 128 ? 200 : 0), static_cast<std::uint8_t>(y < 100 ? 255 : 0), static_cast<std::uint8_t>(x < 128 ? 0 : 200)});
        }
    }
    const std::vector<std::uint8_t> png = icon.encode_png();
    ApplicationDescription description = CounterApplication::description("test_viz_application");
    description.icon_png = png;
    {
        Application application(description, dir / "brand");
        ApplicationFrame frame(application, ApplicationFrame::Options{});
        const std::shared_ptr<const Image>& mark = frame.shell().brand_image();
        const int side = static_cast<int>(2.0 * WorkbenchShell::brand_mark_size);
        CHECK(mark && mark->width == side && mark->height == side);
        if (mark && mark->width == side) {
            // Pixel 29 covers source columns 123.7 to 128, pixel 30 columns 128 to 132.3: the edge stays sharp
            CHECK(mark->pixel(29, 0).r == 200 && mark->pixel(29, 0).b == 0);
            CHECK(mark->pixel(30, 0).r == 0 && mark->pixel(30, 0).b == 200);
            // Row 23 covers source rows 98.13 to 102.4, 1.87 of them green: 255 * 1.8667 / 4.2667 = 111.6
            CHECK(mark->pixel(0, 23).g == 112);
            CHECK(mark->pixel(0, 22).g == 255 && mark->pixel(0, 24).g == 0 && mark->pixel(0, 0).a == 255);
        }
    }
    // A file serves as well; without an icon the drawn mark stays
    CHECK(icon.save_png(dir / "icon.png").has_value());
    description.icon_png = {};
    description.icon = dir / "icon.png";
    {
        Application application(description, dir / "brand_file");
        ApplicationFrame frame(application, ApplicationFrame::Options{});
        CHECK(frame.shell().brand_image() != nullptr);
    }
    description.icon.clear();
    {
        Application application(description, dir / "brand_none");
        ApplicationFrame frame(application, ApplicationFrame::Options{});
        CHECK(frame.shell().brand_image() == nullptr);
    }
}

void test_root()
{
    // The root of a window: the shell, and the drawn menu bar for hosts without native menus
    TileWorkspace workspace;
    WorkbenchShell shell(workspace);
    std::vector<std::string> chosen;
    RenderSurfaceSize resized;
    WorkbenchRoot::Callbacks callbacks;
    callbacks.menus = []() {
        const auto item = [](std::string id, std::string label) {
            MenuItemDescription entry;
            entry.id = std::move(id);
            entry.label = std::move(label);
            return entry;
        };
        MenuItemDescription file = item({}, "File");
        file.children.push_back(item("app.quit", "Quit"));
        MenuItemDescription recent = item({}, "Recent");
        recent.children.push_back(item("recent.0", "a.json"));
        file.children.push_back(recent);
        MenuItemDescription help = item({}, "Help");
        help.children.push_back(item("app.about", "About"));
        return std::vector<MenuItemDescription>{file, help};
    };
    callbacks.trigger = [&chosen](const std::string& id) {
        chosen.push_back(id);
    };
    callbacks.resized = [&resized](const RenderSurfaceSize& size) {
        resized = size;
    };
    WorkbenchRoot root(shell, callbacks);
    FakeSurface surface;
    root.attach(&surface);
    // Hosts with native menus draw none: the shell fills the window
    CHECK(!root.drawn_menus());
    CHECK(root.shell_origin().y == 0.0);
    CHECK(!root.open_menu());
    root.set_drawn_menus(true);
    CHECK(root.shell_origin().y == WorkbenchRoot::menu_bar_height);
    // The first frame sizes the shell when no size was given yet
    static_cast<void>(root.frame(GPUFrameTarget{800, 500, 1.0}));
    root.resize(RenderSurfaceSize{800, 500, 800, 500, 1.0});
    CHECK(resized.width == 800);
    static_cast<void>(root.frame(GPUFrameTarget{800, 500, 1.0}));
    static_cast<void>(root.resources());
    // The shell lies below the menu bar
    CHECK(shell.workspace_rect().bottom() <= 500.0 - WorkbenchRoot::menu_bar_height + 1e-9);

    // The titles of the menu bar, each with its access key
    const std::optional<Rect> fileTitle = root.menu_title_rect("File");
    const std::optional<Rect> helpTitle = root.menu_title_rect("Help");
    CHECK(fileTitle && helpTitle && fileTitle->right() <= helpTitle->x + 1e-9 && fileTitle->bottom() <= WorkbenchRoot::menu_bar_height);
    CHECK(root.access_key("File") == U'F' && root.access_key("Help") == U'H');
    CHECK(!root.menu_title_rect("Edit"));

    // A click on a title opens its menu; the pointer over another title opens that one; Escape closes it
    const PointerEvent press{.type = PointerEvent::Type::Press, .x = fileTitle->center().x, .y = fileTitle->center().y, .button = MouseButton::Left};
    CHECK(root.handle_pointer(press));
    CHECK(root.menu_open() && root.active_menu() == "File");
    CHECK(root.tooltip(40.0, 300.0).empty());
    CHECK(!root.handle_wheel(WheelEvent{}));
    static_cast<void>(root.frame(GPUFrameTarget{800, 500, 1.0}));
    CHECK(!root.unchanged());
    root.handle_pointer(PointerEvent{.type = PointerEvent::Type::Move, .x = helpTitle->center().x, .y = helpTitle->center().y});
    CHECK(root.menu_open() && root.active_menu() == "Help");
    const KeyEvent escape{.key = Key::Escape};
    CHECK(root.handle_key(escape));
    CHECK(!root.menu_open() && root.active_menu().empty());
    // A press on the open title closes its menu
    root.handle_pointer(press);
    root.handle_pointer(press);
    CHECK(!root.menu_open());

    // With the keyboard: Alt alone (Key::Menu) or F10 selects the first title, Right the next, Down opens it,
    // Return chooses; Escape steps back to the title, then out of the bar
    CHECK(root.handle_key(KeyEvent{.key = Key::Menu}));
    CHECK(!root.menu_open() && root.active_menu() == "File");
    CHECK(root.handle_key(KeyEvent{.key = Key::Right}));
    CHECK(root.active_menu() == "Help");
    CHECK(root.handle_key(KeyEvent{.key = Key::Right}));
    CHECK(root.active_menu() == "File");
    CHECK(root.handle_key(KeyEvent{.key = Key::Down}));
    CHECK(root.menu_open() && root.active_menu() == "File");
    CHECK(root.handle_key(KeyEvent{.key = Key::Left}));
    CHECK(root.menu_open() && root.active_menu() == "Help");
    CHECK(root.handle_key(escape));
    CHECK(!root.menu_open() && root.active_menu() == "Help");
    CHECK(root.handle_key(escape));
    CHECK(root.active_menu().empty());
    CHECK(root.handle_key(KeyEvent{.key = Key::F10}));
    CHECK(root.active_menu() == "File");
    CHECK(root.handle_key(KeyEvent{.key = Key::Menu}));
    CHECK(root.active_menu().empty());
    // Alt and an access key opens that menu; Down and Return choose its first entry
    CHECK(root.handle_key(KeyEvent{.key = Key::Character, .character = U'h', .modifiers = Modifier::Alt}));
    CHECK(root.menu_open() && root.active_menu() == "Help");
    CHECK(root.handle_key(KeyEvent{.key = Key::Down}));
    CHECK(root.handle_key(KeyEvent{.key = Key::Return}));
    CHECK(!chosen.empty() && chosen.back() == "app.about");
    CHECK(!root.menu_open());
    // A submenu is a heading with its entries in the drawn menu
    CHECK(root.open_menu("File"));
    root.handle_pointer(PointerEvent{.type = PointerEvent::Type::Press, .x = 700.0, .y = 450.0, .button = MouseButton::Left});
    CHECK(!root.menu_open());
    // Below the bar the pointer reaches the shell in its own coordinates
    root.handle_pointer(PointerEvent{.type = PointerEvent::Type::Move, .x = 400.0, .y = 300.0});

    // Without drawn menus the window is the shell's; an unused Escape stays with the window
    root.open_menu();
    root.set_drawn_menus(false);
    CHECK(!root.menu_open());
    CHECK(root.shell_origin().y == 0.0);
    root.handle_pointer(press);
    CHECK(!root.menu_open());
    root.handle_key(KeyEvent{.key = Key::Menu});
    CHECK(root.active_menu().empty());
    CHECK(root.handle_key(escape));
    root.handle_text_editing(TextEditingEvent{});
    root.tick(1000);
    root.set_text_metrics(nullptr);
    root.attach(nullptr);
}

//=============================================================================================================

void test_run_window(const std::filesystem::path& dir)
{
    CounterApplication counter(dir / "settings");
    Application& application = counter.application;

    // In a host with native menus: the host gets the menus and runs commands, --frames ends the loop, --stats reports
    {
        ApplicationFrame frame(application, ApplicationFrame::Options{.drawn_menus = false});
        counter.setup(frame);
        FakeHost host(true);
        host.before_tick = [&host](int tick) {
            if (tick == 1) {
                host.choose("example.add");
            }
        };
        WindowArguments arguments;
        arguments.frames = 6;
        arguments.stats = true;
        arguments.backend = "fake";
        CHECK(run_application_window(host, frame, arguments) == ApplicationExitSuccess);
        CHECK(host.frames == 6);
        CHECK(has_menu(host.menus, "Example"));
        CHECK(counter.count == 1);
        CHECK(host.surface.updates > 0);
    }
    // Closing with unsaved changes asks; the host closes once the user confirmed
    {
        ApplicationFrame frame(application, ApplicationFrame::Options{});
        FakeHost host(false);
        host.ask_close_after = 2;
        host.before_tick = [&frame](int tick) {
            if (tick == 4) {
                frame.trigger("dialog.confirm.close");
            }
        };
        CHECK(application.session().dirty());
        CHECK(run_application_window(host, frame, WindowArguments{}) == ApplicationExitSuccess);
        CHECK(host.frames == 5);
    }
    // A session opened at the start; app.open asks the host's file dialog; app.quit closes the window through its host
    {
        CHECK(application.run("app.save", JSONObject{{"file", utf8_from_path(dir / "run.json")}}).has_value());
        CHECK(application.run("example.add").has_value());
        ApplicationFrame frame(application, ApplicationFrame::Options{.project = utf8_from_path(dir / "run.json")});
        FakeHost host(true);
        host.surface.file = utf8_from_path(dir / "run.json");
        host.before_tick = [&host, &counter](int tick) {
            if (tick == 1) {
                CHECK(counter.count == 1);
                host.choose("example.add");
            }
            if (tick == 2) {
                host.choose("app.open");
            }
            if (tick == 3) {
                CHECK(counter.count == 1);
                host.choose("app.quit");
            }
        };
        CHECK(run_application_window(host, frame, WindowArguments{}) == ApplicationExitSuccess);
        CHECK(host.frames == 4);
        CHECK(host.surface.dialogs.size() == 1);
    }
    // A command whose one parameter without a default is a folder asks the host's folder dialog for it
    {
        std::string chosen;
        CommandEntry folder;
        folder.id = "example.folder";
        folder.label = "Open folder";
        folder.group = "Example";
        folder.kind = CommandKind::Dialog;
        folder.params = JSONObject{{"type", "object"},
                                   {"properties", JSONObject{{"folder", JSONObject{{"type", "string"}}}, {"deep", JSONObject{{"type", "boolean"}, {"default", false}}}}},
                                   {"required", JSONArray{"folder"}}};
        folder.effects = EffectConfigure;
        folder.handler = [&chosen](const JSONObject& params) -> CommandOutcome {
            chosen = params["folder"].to_std_string();
            return JSONValue(JSONObject());
        };
        CHECK(application.add_command(std::move(folder)).has_value());
        ApplicationFrame frame(application, ApplicationFrame::Options{});
        FakeHost host(true);
        host.surface.file = utf8_from_path(dir);
        host.before_tick = [&host](int tick) {
            if (tick == 1) {
                host.choose("example.folder");
            }
            if (tick == 2) {
                host.choose("app.quit");
            }
        };
        CHECK(run_application_window(host, frame, WindowArguments{}) == ApplicationExitSuccess);
        CHECK(host.surface.dialogs.size() == 1);
        CHECK(host.surface.dialogs.front().kind == FileDialogRequest::Kind::Folder);
        CHECK(host.surface.dialogs.front().filters.empty());
        CHECK(path_from_utf8(chosen) == dir);
        CHECK(application.registry().remove("example.folder"));
    }

    // Files dropped on the window reach the application's drop handler, in their order, while the window runs; a
    // window without one takes no drops, and ui.drop says so
    {
        ApplicationFrame frame(application, ApplicationFrame::Options{});
        FakeHost host(true);
        CHECK(!frame.accepts_drops() && !frame.drop_files({dir / "a.fif"}));
        CHECK(application.run("ui.drop", JSONObject{{"files", JSONArray{"a.fif"}}}).error().code == "no_drops");
        std::vector<std::filesystem::path> dropped;
        frame.set_drop_handler([&dropped](const std::vector<std::filesystem::path>& files) { dropped.insert(dropped.end(), files.begin(), files.end()); });
        host.before_tick = [&host, &dir](int tick) {
            if (tick == 1) {
                CHECK(host.accepts_drops());
                host.drop({dir / "a.fif", dir / "b.stc"});
                host.choose("app.quit");
            }
        };
        CHECK(run_application_window(host, frame, WindowArguments{}) == ApplicationExitSuccess);
        CHECK(!host.accepts_drops());
        const CommandOutcome viaCommand = application.run("ui.drop", JSONObject{{"files", JSONArray{utf8_from_path(dir / "c.mgz")}}});
        CHECK(viaCommand && (*viaCommand)["files"].to_array().size() == 1);
        CHECK(dropped == (std::vector<std::filesystem::path>{dir / "a.fif", dir / "b.stc", dir / "c.mgz"}));
    }

    // The frame's choice of the backend and the host, by the command line
    const ApplicationDescription description = application.description();
    const std::array<ApplicationBackend, 1> fake{ApplicationBackend{"sdl", &make_fake_host}};
    const std::array<ApplicationBackend, 1> none{ApplicationBackend{"sdl", &make_no_host}};
    const std::array<ApplicationBackend, 1> closed{ApplicationBackend{"qt", &make_closed_host}};
    const auto factory = [&application](WorkbenchHost& host, const WindowArguments& chosen) -> std::unique_ptr<ApplicationWindow> {
        CHECK(!host.native_menus());
        return std::make_unique<ApplicationFrame>(application, ApplicationFrame::Options{.drawn_menus = !host.native_menus(), .host = chosen.backend});
    };
    WindowArguments arguments;
    const int made = g_hostsMade;
    CHECK(run_application_window(description, arguments, fake, factory) == ApplicationExitSuccess);
    CHECK(g_hostsMade == made + 1);
    arguments.help = true;
    CHECK(run_application_window(description, arguments, fake, factory) == ApplicationExitSuccess);
    arguments.help = false;
    arguments.backend = "gtk";
    CHECK(run_application_window(description, arguments, fake, factory) == ApplicationExitUsage);
    arguments.backend = "qt";
    CHECK(run_application_window(description, arguments, fake, factory) == ApplicationExitUsage);
    arguments.backend.clear();
    ApplicationDescription headlessOnly = description;
    headlessOnly.without_window = "run it with --headless";
    CHECK(run_application_window(headlessOnly, arguments, {}, factory) == ApplicationExitUsage);
    arguments.error = "wrong";
    CHECK(run_application_window(description, arguments, fake, factory) == ApplicationExitUsage);
    arguments.error.clear();
    CHECK(run_application_window(description, arguments, none, factory) == ApplicationExitFailure);
    CHECK(run_application_window(description, arguments, closed, factory) == ApplicationExitFailure);
    CHECK(run_application_window(description, arguments, fake, {}) == ApplicationExitFailure);

    // Application::run: usage, a wrong command line, the registry, the window in the chosen backend
    const auto run = [&counter](std::vector<std::string> words, std::span<const ApplicationBackend> backends) {
        std::vector<char*> argv = argv_of(words);
        return counter.application.run(static_cast<int>(argv.size()), argv.data(), backends, [&counter](ApplicationFrame& frame) { counter.setup(frame); });
    };
    CHECK(run({"counter", "--help"}, fake) == ApplicationExitSuccess);
    CHECK(run({"counter", "--bogus"}, fake) == ApplicationExitUsage);
    CHECK(run({"counter", "--registry-json"}, fake) == ApplicationExitSuccess);
    CHECK(run({"counter", "--dark", "--frames", "3"}, fake) == ApplicationExitSuccess);
}

//=============================================================================================================

/** The grant the operator remembers for the application (D67): settings.json, new instances, the badge, revoking always. */
void test_remembered_grant(Application& application, ApplicationFrame& frame)
{
    const std::filesystem::path settings = user_settings_file();
    CHECK(write_remembered_grant(settings, "test_viz_application", false).has_value());
    CHECK(application.open_control().has_value());
    CHECK(application.control_server() != nullptr && application.control_server()->agent_grant().level() == AgentGrantLevel::Observe);

    // The grant dialog offers "Always"; it remembers the grant in settings.json, the badge shows it
    frame.trigger("app.grant_agents");
    CHECK(frame.inspect()["dialog"]["id"].to_string() == "grant" && frame.inspect()["dialog"]["buttons"].to_object().contains("alternative"));
    frame.trigger("dialog.alternative.grant");
    CHECK(read_remembered_grant(settings, "test_viz_application"));
    frame.update(steady_now_ms());
    CHECK(frame.inspect()["control"]["badge"].to_std_string().starts_with("Agents may act"));
    CHECK(frame.inspect()["control"]["grant"]["remembered"].to_bool());

    // A new instance starts with agents allowed to act, but not to stimulate; the settings form shows the toggle on
    application.close_control();
    CHECK(application.open_control().has_value());
    const AgentGrant remembered = application.control_server()->agent_grant();
    CHECK(remembered.level() == AgentGrantLevel::Remembered && remembered.allows(EffectConfigure) && !remembered.allows(EffectStimulate));
    // ui.inspect tells it at once, before the status bar's next update
    CHECK(frame.inspect()["control"]["badge"].to_std_string() == "Agents may act (always, no stimulation)");
    frame.update(steady_now_ms());
    frame.trigger("app.agents");
    CHECK(frame.command_form() != nullptr && frame.inspect()["form"].to_std_string() == "app.agents");

    // Revoked for this session it stays remembered; revoked always it is forgotten
    frame.trigger("app.revoke_agents");
    CHECK(frame.inspect()["dialog"]["id"].to_string() == "revoke");
    frame.trigger("dialog.confirm.revoke");
    CHECK(!application.control_server()->agents_may_act() && read_remembered_grant(settings, "test_viz_application"));
    frame.trigger("app.revoke_agents");
    frame.trigger("dialog.alternative.revoke");
    CHECK(!read_remembered_grant(settings, "test_viz_application") && !application.control_server()->agent_grant().remembered);
    frame.update(steady_now_ms());
    CHECK(frame.inspect()["control"]["badge"].to_std_string().empty());

    // The settings toggle remembers it without granting this session anything else; the consent switch off refuses
    // agents, so nothing grants or remembers
    CHECK(application.run("app.agents", JSONObject{{"remember", true}}).has_value() && read_remembered_grant(settings, "test_viz_application"));
    CHECK(application.run("app.agents", JSONObject{{"remember", false}}).has_value() && !read_remembered_grant(settings, "test_viz_application"));
    CHECK(write_setting(settings, "agents", "allowed", JSONValue(false)).has_value());
    application.close_control();
    CHECK(application.open_control().has_value());
    CHECK(application.control_server()->agent_grant().level() == AgentGrantLevel::Refused);
    CHECK(application.run("app.grant_agents").error().code == "refused");
    CHECK(application.run("app.agents", JSONObject{{"remember", true}}).error().code == "refused");
    CHECK(!read_remembered_grant(settings, "test_viz_application"));
    CHECK(write_setting(settings, "agents", "allowed", JSONValue(nullptr)).has_value());
    application.close_control();
}

//=============================================================================================================

void test_control_channel(const std::filesystem::path& dir)
{
    // The ui.* endpoint and the common commands over a loopback ControlClient, the window's thread pumped meanwhile
    CounterApplication counter(dir / "settings");
    Application& application = counter.application;
    ApplicationFrame frame(application, ApplicationFrame::Options{.control = true});
    counter.setup(frame);
    frame.start();
    CHECK(application.control_server() != nullptr);
    CHECK(application.open_control().has_value());
    const std::optional<ApplicationInstance> instance = own_instance("test_viz_application");
    CHECK(instance.has_value());
    if (!instance) {
        return;
    }
    auto agent = ControlClient::connect(*instance, "test agent", ControlClientKind::Agent);
    auto person = ControlClient::connect(*instance, "test operator", ControlClientKind::Operator);
    CHECK(agent.has_value() && person.has_value());
    if (!agent || !person) {
        return;
    }
    ControlClient& a = **agent;
    ControlClient& o = **person;

    // Agents observe: ui.inspect, ui.tiles.list, ui.menus and ui.commands, not ui.invoke or the application's commands
    const CommandOutcome inspected = call_while_pumping(frame, [&]() { return a.call("ui.inspect"); });
    CHECK(inspected && (*inspected)["control"]["open"].to_bool());
    const CommandOutcome second = call_while_pumping(frame, [&]() { return a.call("ui.inspect", JSONObject{{"tile", "b"}}); });
    CHECK(second && (*second)["title"].to_string() == "Second");
    CHECK(call_while_pumping(frame, [&]() { return a.call("ui.inspect", JSONObject{{"tile", "zz"}}); }).error().code == "unknown_tile");
    const CommandOutcome tiles = call_while_pumping(frame, [&]() { return a.call("ui.tiles.list"); });
    CHECK(tiles && (*tiles)["tiles"].to_array().size() == 2);
    CHECK(call_while_pumping(frame, [&]() { return a.call("ui.tiles.hide", JSONObject{{"tile", "a"}}); }).error().code == "forbidden");
    const CommandOutcome menus = call_while_pumping(frame, [&]() { return a.call("ui.menus"); });
    CHECK(menus && (*menus)["menus"].to_array().size() >= 4);
    const CommandOutcome commands = call_while_pumping(frame, [&]() { return a.call("ui.commands"); });
    CHECK(commands && (*commands)["commands"].to_array().size() > 5);
    CHECK(call_while_pumping(frame, [&]() { return a.call("ui.invoke", JSONObject{{"command", "example.add"}}); }).error().code == "forbidden");
    CHECK(call_while_pumping(frame, [&]() { return a.call("example.add"); }).error().code == "forbidden");
    CHECK(counter.count == 0);

    // The operator acts: ui.invoke runs a command as the user would, edit.undo takes it back
    const CommandOutcome invoked = call_while_pumping(frame, [&]() { return o.call("ui.invoke", JSONObject{{"command", "example.add"}}); });
    CHECK(invoked && (*invoked)["command"].to_string() == "example.add");
    CHECK(counter.count == 1);
    CHECK(call_while_pumping(frame, [&]() { return o.call("example.add", JSONObject{{"by", 4}}); }).has_value() && counter.count == 5);
    const CommandOutcome undone = call_while_pumping(frame, [&]() { return o.call("edit.undo"); });
    CHECK(undone && (*undone)["undone"].to_string() == "Count 5");
    CHECK(counter.count == 1);
    CHECK(call_while_pumping(frame, [&]() { return o.call("ui.invoke", JSONObject{{"command", "edit.redo"}}); }).has_value() && counter.count == 5);
    // A command the window does not know is refused with where the commands are (it was reported as run), the shell's
    // own are run
    const CommandOutcome unknown = call_while_pumping(frame, [&]() { return o.call("ui.invoke", JSONObject{{"command", "example.ad"}}); });
    CHECK(!unknown && unknown.error().code == "unknown_command" && unknown.error().hint.contains("ui.commands") && counter.count == 5);
    CHECK(call_while_pumping(frame, [&]() { return o.call("ui.invoke", JSONObject{{"command", "palette.open"}}); }).has_value());
    CHECK(call_while_pumping(frame, [&]() { return o.call("ui.invoke", JSONObject{{"command", "toast.close.none"}}); }).has_value());

    // Screenshots as base64 or into a file, in a theme of their own
    const CommandOutcome shot = call_while_pumping(frame, [&]() { return a.call("ui.screenshot", JSONObject{{"width", 400}, {"height", 300}, {"theme", "dark"}}); });
    CHECK(shot && (*shot)["width"].to_integer() == 400 && (*shot)["png"].to_string().size() > 100);
    CHECK(!frame.theme().is_dark);
    const std::string png = utf8_from_path(dir / "tile.png");
    CHECK(call_while_pumping(frame, [&]() { return a.call("ui.screenshot", JSONObject{{"tile", "a"}, {"file", png}}); }).has_value());
    CHECK(std::filesystem::exists(dir / "tile.png") && std::filesystem::file_size(dir / "tile.png") > 100);
    CHECK(call_while_pumping(frame, [&]() { return a.call("ui.screenshot", JSONObject{{"tile", "zz"}}); }).error().code == "unknown_tile");
    CHECK(call_while_pumping(frame, [&]() { return a.call("ui.screenshot", JSONObject{{"file", utf8_from_path(dir / "no" / "dir" / "x.png")}}); }).error().code == "failed");

    // The operator grants acting for the session; then agents may act, until it is revoked
    CHECK(call_while_pumping(frame, [&]() { return o.call("app.grant_agents"); }).has_value());
    CHECK(frame.inspect()["control"]["agents_may_act"].to_bool());
    CHECK(call_while_pumping(frame, [&]() { return a.call("example.add"); }).has_value() && counter.count == 6);
    // What agents may do is the person's only: an agent can neither revoke nor grant nor remember it
    for (const char* consent : {"app.revoke_agents", "app.grant_agents", "app.agents"}) {
        const CommandOutcome refused = call_while_pumping(frame, [&]() { return a.call(consent, JSONObject{{"always", true}}); });
        CHECK(!refused && refused.error().code == "forbidden" && !refused.error().hint.empty());
    }
    // Model acceptance is local to the window even for operator control clients.
    for (const char* button : {"dialog.acknowledge.launcher.ubm", "dialog.confirm.launcher.ubm"}) {
        const auto denied = call_while_pumping(frame, [&]() { return a.call("ui.invoke", JSONObject{{"command", button}}); });
        CHECK(!denied && denied.error().code == "forbidden");
        const auto remote = call_while_pumping(frame, [&]() { return o.call("ui.invoke", JSONObject{{"command", button}}); });
        CHECK(!remote && remote.error().code == "forbidden");
    }
    // Nor through the window: ui.invoke refuses it the commands, dialogs and badge of consent, also while the
    // operator's grant dialog is open
    CHECK(write_remembered_grant(user_settings_file(), "test_viz_application", false).has_value());
    CHECK(call_while_pumping(frame, [&]() { return o.call("ui.invoke", JSONObject{{"command", "app.grant_agents"}}); }).has_value());
    CHECK(frame.inspect()["dialog"]["id"].to_string() == "grant");
    for (const char* consent : {"dialog.alternative.grant", "dialog.confirm.grant", "app.grant_agents", "app.agents", "status.agent_grant", "dialog.alternative.revoke"}) {
        const CommandOutcome refused = call_while_pumping(frame, [&]() { return a.call("ui.invoke", JSONObject{{"command", consent}}); });
        CHECK(!refused && refused.error().code == "forbidden" && refused.error().message.contains("only the person"));
    }
    CHECK(!read_remembered_grant(user_settings_file(), "test_viz_application") && !application.control_server()->agent_grant().remembered);
    CHECK(frame.inspect()["dialog"]["id"].to_string() == "grant");
    CHECK(call_while_pumping(frame, [&]() { return o.call("ui.invoke", JSONObject{{"command", "dialog.cancel.grant"}}); }).has_value());
    // What the grant allows an agent runs through the window as well
    CHECK(call_while_pumping(frame, [&]() { return a.call("ui.invoke", JSONObject{{"command", "example.add"}}); }).has_value() && counter.count == 7);
    CHECK(call_while_pumping(frame, [&]() { return o.call("app.revoke_agents"); }).has_value());
    CHECK(call_while_pumping(frame, [&]() { return a.call("example.add"); }).error().code == "forbidden");

    // A window that does not update does not answer
    CHECK(frame.endpoint().on_window([]() -> CommandOutcome { return JSONValue(1); }).value().to_integer() == 1);
    const CommandOutcome frozen =
        std::async(std::launch::async, [&frame]() { return frame.endpoint().on_window([]() -> CommandOutcome { return JSONValue(1); }, 20ms); }).get();
    CHECK(!frozen && frozen.error().code == "timeout");
    frame.update(steady_now_ms());
    a.close();
    o.close();
    application.close_control();
    CHECK(application.control_server() == nullptr);
    CHECK(std::ranges::none_of(find_instances("test_viz_application"), [](const ApplicationInstance& i) { return i.pid == current_process_id(); }));

    test_remembered_grant(application, frame);

    // An endpoint with a registry of its own, as MNE Scan's window has
    WindowEndpoint own(frame, "test_viz_application_window");
    CHECK(own.registry().find("ui.inspect").has_value() && !own.registry().find("app.open").has_value());
    CHECK(own.server() == nullptr && own.instance().port == 0);
    CHECK(own.open("3.0.0").has_value() && own.open("3.0.0").has_value());
    CHECK(own.server() != nullptr && own.instance().application == "test_viz_application_window");
    own.close();
    own.close();
}

//=============================================================================================================

void test_ui_controls(const std::filesystem::path& dir)
{
    // ui.controls.list and ui.controls.set reach every control a person uses - the fields of the side panel and of the
    // inspector's forms, the steps and the rail, each tile's view kinds, quick controls and overflow menu - and ui.wheel
    // says who takes a notch of the wheel (MNE-CPP's UI effect sweep drives the applications through them)
    CounterApplication counter(dir / "controls");
    Application& application = counter.application;
    ApplicationFrame frame(application, ApplicationFrame::Options{});
    counter.setup(frame);
    WorkbenchTile a = *frame.workspace().tile("a");
    a.view_kinds = {"Traces", "Spectrum"};
    const auto quick = [](std::string id, QuickControl::Kind kind) {
        QuickControl control;
        control.id = std::move(id);
        control.kind = kind;
        control.label = control.id;
        return control;
    };
    QuickControl grid = quick("grid", QuickControl::Kind::Toggle);
    grid.on = true;
    grid.tooltip = "Grid lines";
    QuickControl scale = quick("scale", QuickControl::Kind::Stepper);
    scale.value = "50 fT";
    QuickControl order = quick("order", QuickControl::Kind::Choice);
    order.options = {"Default", "Selection"};
    order.selected = 1;
    QuickControl locked = quick("locked", QuickControl::Kind::Action);
    locked.enabled = false;
    locked.reason = "Open a recording first";
    a.quick_controls = {grid, scale, order, quick("fit", QuickControl::Kind::Action), locked};
    MenuItemDescription add;
    add.id = "example.add";
    add.label = "Add one";
    MenuItemDescription off;
    off.id = "example.off";
    off.label = "Unavailable";
    off.enabled = false;
    MenuItemDescription mark;
    mark.id = "example.mark";
    mark.label = "Marked";
    mark.checkable = true;
    mark.checked = true;
    MenuItemDescription line;
    line.separator = true;
    MenuItemDescription more;
    more.label = "More";
    more.children = {mark};
    a.menu = {add, line, off, more};
    CHECK(frame.workspace().update_tile(a));

    // A side panel of a field of every kind, one disabled with its reason; an inspector section with a form of its own
    SettingsForm form;
    form.add_bool("show", "Show", true);
    form.add_int("count", "Count", 3, 0, 10);
    form.add_double("gain", "Gain", 1.5, 0.0, 10.0, 0.5, 1);
    form.add_choice("mode", "Mode", {SettingChoice{"fast", "Fast"}, SettingChoice{"exact", "Exact"}}, "fast");
    form.add_text("name", "Name", "sample");
    form.add_path("file", "File", "raw.fif", "FIFF files (*.fif)");
    form.add_directory("folder", "Folder", "data");
    form.add_color("color", "Colour", "#ff0000");
    form.add_custom("preview", "Preview");
    form.add_info("status", "Status", "ready");
    form.add_flag("mode_flag", true);
    form.add_action("apply", "Apply");
    form.add_int("frozen", "Frozen", 1, 0, 5);
    form.set_enabled("frozen", false, "Needs a recording");
    int applied = 0;
    form.add_listener([&applied](const std::string& key, const std::optional<SettingValue>&) { applied += key == "apply" ? 1 : 0; });
    FormView side(form);
    frame.shell().set_side_panel("Settings", &side, false);
    SettingsForm details;
    details.add_double("threshold", "Threshold", 0.5, 0.0, 1.0, 0.1, 2);
    FormView detailsView(details);
    InspectorSection section;
    section.id = "details";
    section.title = "Details";
    section.client = &detailsView;
    frame.shell().set_inspector("Inspector", {section}, true);
    WorkflowStep first;
    first.id = "first";
    first.label = "First";
    first.state = WorkflowStep::State::Current;
    WorkflowStep blocked;
    blocked.id = "blocked";
    blocked.label = "Blocked";
    blocked.state = WorkflowStep::State::Blocked;
    frame.shell().set_steps({first, blocked});
    RailEntry settings;
    settings.id = "settings";
    settings.label = "Settings";
    frame.shell().set_rail({settings}, "settings");
    frame.start();
    std::vector<std::string> used;
    TileWorkspace::Callbacks callbacks = frame.workspace().callbacks();
    callbacks.quick_control = [&used, previous = callbacks.quick_control](const std::string& tile, const std::string& control, QuickControlAction action, int value) {
        used.push_back(std::format("{}:{}:{}:{}", tile, control, static_cast<int>(action), value));
        if (previous) {
            previous(tile, control, action, value);
        }
    };
    callbacks.menu_item = [&used](const std::string& tile, const std::string& item) {
        used.push_back(std::format("{}:menu:{}", tile, item));
    };
    frame.workspace().set_callbacks(callbacks);
    frame.root().resize(RenderSurfaceSize{1280, 800, 1280, 800, 1.0});
    static_cast<void>(frame.root().frame(GPUFrameTarget{1280, 800, 1.0}));

    // The list: every surface with its controls, their kinds, values, ranges, choices and why they are disabled
    const CommandOutcome listed = application.run("ui.controls.list");
    CHECK(listed.has_value());
    if (!listed) {
        return;
    }
    const auto surface_of = [&listed](std::string_view id) {
        for (const JSONValue& surface : (*listed)["surfaces"].to_array()) {
            if (surface["id"].to_string() == id) {
                return surface.to_object();
            }
        }
        return JSONObject();
    };
    const auto control_of = [](const JSONObject& surface, std::string_view key) {
        for (const JSONValue& control : surface["controls"].to_array()) {
            if (control["key"].to_string() == key) {
                return control.to_object();
            }
        }
        return JSONObject();
    };
    const JSONObject sidePanel = surface_of("side");
    CHECK(sidePanel["kind"].to_string() == "form" && sidePanel["title"].to_string() == "Settings");
    const std::array<std::pair<const char*, const char*>, 12> kinds{{{"show", "bool"}, {"count", "int"}, {"gain", "double"}, {"mode", "choice"}, {"name", "text"}, {"file", "path"}, {"folder", "directory"}, {"color", "color"}, {"preview", "custom"}, {"status", "info"}, {"apply", "action"}, {"frozen", "int"}}};
    for (const auto& [key, kind] : kinds) {
        CHECK(control_of(sidePanel, key)["kind"].to_string() == kind);
    }
    CHECK(control_of(sidePanel, "mode_flag").empty()); // hidden
    CHECK(control_of(sidePanel, "gain")["value"].to_double() == 1.5 && control_of(sidePanel, "gain")["maximum"].to_double() == 10.0);
    CHECK(control_of(sidePanel, "mode")["choices"].to_array().size() == 2);
    CHECK(!control_of(sidePanel, "frozen")["enabled"].to_bool(true) && control_of(sidePanel, "frozen")["reason"].to_string() == "Needs a recording");
    CHECK(control_of(surface_of("inspector:details"), "threshold")["value"].to_double() == 0.5);
    CHECK(control_of(surface_of("steps"), "step.blocked")["enabled"].to_bool(true) == false && control_of(surface_of("steps"), "step.first")["value"].to_bool());
    // The rail's panels are tabs of the dock: the one the application names active in front of the step's
    CHECK(control_of(surface_of("dock"), "dock.tab.settings")["value"].to_bool() && !control_of(surface_of("dock"), "dock.tab.step")["value"].to_bool(true));
    CHECK(control_of(surface_of("rail"), "rail.settings").empty());
    const JSONObject tile = surface_of("tile:a");
    CHECK(control_of(tile, "tile:a:kind")["choices"].to_array().size() == 2);
    CHECK(control_of(tile, "qc:a:grid")["kind"].to_string() == "toggle" && control_of(tile, "qc:a:grid")["value"].to_bool());
    CHECK(control_of(tile, "qc:a:scale")["kind"].to_string() == "stepper" && control_of(tile, "qc:a:scale")["value"].to_string() == "50 fT");
    CHECK(control_of(tile, "qc:a:order")["kind"].to_string() == "quick_choice" && control_of(tile, "qc:a:order")["value"].to_integer() == 1);
    CHECK(control_of(tile, "qc:a:locked")["reason"].to_string() == "Open a recording first");
    CHECK(control_of(tile, "menu:a:example.add")["kind"].to_string() == "menu" && control_of(tile, "menu:a:example.mark")["value"].to_bool());
    const CommandOutcome onlyTile = application.run("ui.controls.list", JSONObject{{"surface", "tile:b"}});
    CHECK(onlyTile && (*onlyTile)["surfaces"].to_array().size() == 1);
    CHECK(application.run("ui.controls.list", JSONObject{{"surface", "nowhere"}}).error().code == "unknown_surface");

    // Setting: a field takes a value of its kind (an int rounded), an action runs, a disabled field says why
    const auto set = [&application](std::string surface, std::string key, JSONValue value = JSONValue()) {
        JSONObject params{{"surface", std::move(surface)}, {"control", std::move(key)}};
        if (!value.is_null()) {
            params.insert("value", std::move(value));
        }
        return application.run("ui.controls.set", params);
    };
    CHECK(set("side", "count", 7.4).has_value() && form.get<int>("count") == 7);
    const CommandOutcome gain = set("side", "gain", 2.5);
    CHECK(gain && (*gain)["value"].to_double() == 2.5 && form.get<double>("gain") == 2.5);
    CHECK(set("side", "show", false).has_value() && !form.get<bool>("show", true));
    CHECK(set("side", "mode", "exact").has_value() && form.get<std::string>("mode") == "exact");
    CHECK(set("side", "name", "other").has_value() && form.get<std::string>("name") == "other");
    CHECK(set("side", "apply").has_value() && applied == 1);
    CHECK(set("inspector:details", "threshold", 0.8).has_value() && details.get<double>("threshold") == 0.8);
    CHECK(set("side", "count", "seven").error().code == "invalid_value");
    CHECK(set("side", "show", 1).error().code == "invalid_value");
    CHECK(set("side", "frozen", 2).error().code == "disabled");
    CHECK(set("side", "mode_flag", false).error().code == "unknown_control");
    CHECK(set("nowhere", "count", 1).error().code == "unknown_surface");
    // Steps and the rail are commands of the window; tiles are used as a click does
    CHECK(set("steps", "rail.settings").error().code == "unknown_control");
    CHECK(set("steps", "step.first").has_value() && set("rail", "rail.settings").has_value());
    // The rail's panel came in front of the step's in the dock; the step panel's toggle brings it back
    frame.trigger("panel.side_panel");
    CHECK(!frame.shell().side_collapsed() && frame.shell().panel_shown("step"));
    CHECK(set("tile:a", "tile:a:kind", 1).has_value() && frame.workspace().tile("a")->view_kind == 1);
    CHECK(set("tile:a", "qc:a:grid").has_value() && set("tile:a", "qc:a:scale", "dec").has_value() && set("tile:a", "qc:a:order", 0).has_value());
    CHECK(used.size() == 3 && used[0].starts_with("a:grid:") && used[1].starts_with("a:scale:") && used[2] == std::format("a:order:{}:0", static_cast<int>(QuickControlAction::Select)));
    CHECK(set("tile:a", "qc:a:locked").error().code == "unknown_control");
    // An entry of the overflow menu goes to the application's handler of the tile's menu, not a disabled one
    CHECK(set("tile:a", "menu:a:example.add").has_value() && used.back() == "a:menu:example.add");
    CHECK(set("tile:a", "menu:a:example.off").error().code == "unknown_control");

    // The wheel over a target: where it went and whether the target moved
    for (const char* target : {"side", "inspector", "inspector:details", "tile:a"}) {
        const CommandOutcome wheel = application.run("ui.wheel", JSONObject{{"target", target}, {"notches", -1}});
        CHECK(wheel && (*wheel)["target"].to_string() == target && (*wheel)["rect"].to_array().size() == 4 && (*wheel)["rect"][2].to_double() > 0.0);
        CHECK(wheel && !(*wheel)["taken_by"].to_string().empty());
    }
    const CommandOutcome atPoint = application.run("ui.wheel", JSONObject{{"x", 640}, {"y", 400}, {"notches", 0}});
    CHECK(atPoint && (*atPoint)["x"].to_double() == 640.0 && (*atPoint)["y"].to_double() == 400.0);
    CHECK(application.run("ui.wheel", JSONObject{{"target", "tile:zz"}, {"notches", 1}}).error().code == "not_shown");
    frame.shell().set_side_panel({}, nullptr, false);
    frame.shell().set_inspector({}, {}, false);
}

//=============================================================================================================

void test_jobs(const std::filesystem::path& dir)
{
    // A long command plans on the application's thread, works on its own and applies its result on the application's thread.
    // The state the work reads is declared before the application, so it outlives the job the application joins at the end.
    std::atomic<bool> release{false};
    std::atomic<std::thread::id> workedOn;
    std::thread::id finishedOn;
    CounterApplication counter(dir / "jobs");
    Application& application = counter.application;
    CommandEntry entry;
    entry.id = "example.count_slowly";
    entry.label = "Count slowly";
    entry.description = "Counts to the given number on a thread of its own.";
    entry.params = JSONObject{{"type", "object"},
                              {"properties", JSONObject{{"to", JSONObject{{"type", "integer"}, {"minimum", 0}}}}},
                              {"required", JSONArray::from_string_list(std::vector<std::string>{"to"})},
                              {"additionalProperties", false}};
    entry.examples = {JSONObject{{"to", 3}}};
    entry.effects = EffectConfigure;
    CHECK(application
              .add_job_command(std::move(entry),
                               [&](const JSONObject& params) -> std::expected<JobPlan, CommandError> {
                                   const auto to = params["to"].to_integer();
                                   if (to == 13) {
                                       return std::unexpected(CommandError{"invalid_params", "13 is unlucky", ""});
                                   }
                                   JobPlan plan;
                                   plan.label = std::format("Counting to {}", to);
                                   plan.work = [&, to](const JobContext& job) -> CommandOutcome {
                                       workedOn = std::this_thread::get_id();
                                       if (to == 11) {
                                           // Work that ends what it does although it is cancelled meanwhile
                                           while (!job.cancelled()) {
                                               std::this_thread::sleep_for(1ms);
                                           }
                                           return JSONValue(JSONObject{{"counted", to}});
                                       }
                                       for (std::int64_t i = 0; i < to; ++i) {
                                           while (!release.load() && !job.cancelled()) {
                                               std::this_thread::sleep_for(1ms);
                                           }
                                           if (!job.reporter()(static_cast<double>(i + 1) / static_cast<double>(to), std::format("{}", i + 1))) {
                                               return std::unexpected(CommandError{"cancelled", "cancelled", ""});
                                           }
                                       }
                                       if (to == 7) {
                                           return std::unexpected(CommandError{"failed", "seven ate nine", "count to another number"});
                                       }
                                       return JSONValue(JSONObject{{"counted", to}});
                                   };
                                   plan.finish = [&](const JSONValue& result) -> CommandOutcome {
                                       finishedOn = std::this_thread::get_id();
                                       counter.count += static_cast<int>(result["counted"].to_integer());
                                       return JSONValue(JSONObject{{"count", counter.count}});
                                   };
                                   return plan;
                               })
              .has_value());
    CHECK(application.registry().find("example.count_slowly")->kind == CommandKind::Job);
    const auto wait_for = [&](const std::string& id) {
        for (int i = 0; i < 5000; ++i) {
            application.process_posted();
            if (application.job(id) && application.job(id)->state != JobState::Running) {
                return *application.job(id);
            }
            std::this_thread::sleep_for(1ms);
        }
        return application.job(id).value_or(JobStatus{});
    };

    // Listeners hear of every job on the application's thread
    std::vector<std::string> heard;
    const int listener = application.add_job_listener([&](const JobStatus& status) {
        CHECK(std::this_thread::get_id() == finishedOn || finishedOn == std::thread::id());
        heard.push_back(std::format("{}:{}", status.id, job_state_name(status.state)));
    });

    // Started, it reports progress; done, its result is applied
    const std::uint64_t version = application.jobs_version();
    const CommandOutcome started = application.run("example.count_slowly", JSONObject{{"to", 3}});
    CHECK(started && (*started)["label"].to_string() == "Counting to 3");
    const std::string id = started ? (*started)["job"].to_std_string() : std::string();
    CHECK(application.job(id) && application.job(id)->state == JobState::Running && application.jobs_version() > version);
    CHECK(counter.count == 0);
    release.store(true);
    const JobStatus done = wait_for(id);
    CHECK(done.state == JobState::Done && done.fraction == 1.0 && done.message == "3" && done.result["count"].to_integer() == 3);
    CHECK(counter.count == 3 && workedOn != std::this_thread::get_id() && finishedOn == std::this_thread::get_id());
    CHECK(!heard.empty() && heard.front() == id + ":running" && heard.back() == id + ":done");
    application.remove_job_listener(listener);
    const JSONObject json = done.to_json();
    CHECK(json["state"].to_string() == "done" && json["result"]["count"].to_integer() == 3 && json["command"].to_string() == "example.count_slowly");
    const CommandOutcome listed = application.run("app.jobs");
    CHECK(listed && (*listed)["jobs"].to_array().size() == 1);
    const CommandOutcome one = application.run("app.job", JSONObject{{"job", id}});
    CHECK(one && (*one)["state"].to_string() == "done");
    CHECK(application.run("app.job", JSONObject{{"job", "99"}}).error().code == "not_found");

    // A plan may refuse; work may fail
    CHECK(application.run("example.count_slowly", JSONObject{{"to", 13}}).error().code == "invalid_params");
    const CommandOutcome seven = application.run("example.count_slowly", JSONObject{{"to", 7}});
    const JobStatus failed = wait_for(seven ? (*seven)["job"].to_std_string() : std::string());
    CHECK(failed.state == JobState::Failed && failed.error == "failed" && failed.error_message == "seven ate nine" && counter.count == 3);
    CHECK(failed.to_json()["error"]["code"].to_string() == "failed");
    // The hint of the failure reaches the agent that polls the job
    CHECK(failed.error_hint == "count to another number" && failed.to_json()["error"]["hint"].to_string() == "count to another number");

    // Cancelled, its result is not applied
    release.store(false);
    const CommandOutcome slow = application.run("example.count_slowly", JSONObject{{"to", 5}});
    const std::string slowId = slow ? (*slow)["job"].to_std_string() : std::string();
    CHECK(application.run("app.cancel", JSONObject{{"job", "1"}}).error().code == "not_running");
    const CommandOutcome cancelled = application.run("app.cancel", JSONObject{{"job", slowId}});
    CHECK(cancelled && (*cancelled)["cancelled"].to_array().size() == 1);
    const JobStatus stopped = wait_for(slowId);
    CHECK(stopped.state == JobState::Cancelled && stopped.to_json()["error"]["code"].to_string() == "cancelled" && counter.count == 3);
    CHECK(!stopped.to_json()["error"]["hint"].to_std_string().empty());
    CHECK(!application.cancel_job(slowId));
    // Cancelled after its work has ended what it did, it is done and its result applied (it reported cancelled with
    // its effects in place: MNE Launcher installed a component it reported as cancelled)
    const CommandOutcome late = application.run("example.count_slowly", JSONObject{{"to", 11}});
    const std::string lateId = late ? (*late)["job"].to_std_string() : std::string();
    CHECK(application.cancel_job(lateId));
    const JobStatus ended = wait_for(lateId);
    CHECK(ended.state == JobState::Done && ended.result["count"].to_integer() == 14 && counter.count == 14);
    counter.count = 3;

    // app.job waits from another thread while the application's thread applies the result
    release.store(true);
    const CommandOutcome last = application.run("example.count_slowly", JSONObject{{"to", 2}});
    const std::string lastId = last ? (*last)["job"].to_std_string() : std::string();
    auto waited = std::async(std::launch::async, [&]() { return application.registry().invoke("app.job", JSONObject{{"job", lastId}, {"wait_s", 30}}); });
    while (waited.wait_for(1ms) != std::future_status::ready) {
        application.process_posted();
    }
    const CommandOutcome lastDone = waited.get();
    CHECK(lastDone && (*lastDone)["state"].to_string() == "done" && counter.count == 5);
    CHECK(job_state_name(JobState::Running) == "running");

    // A job still running when the application ends is cancelled and joined
    release.store(false);
    CHECK(application.run("example.count_slowly", JSONObject{{"to", 4}}).has_value());
}

//=============================================================================================================

void test_compute(const std::filesystem::path& dir)
{
    // A command that computes long answers with its result: planned and committed on the application's thread,
    // computed off it, so the frame keeps updating and answers other commands however long the computation takes -
    // here ten times as long as a command may wait for the application's thread (wait_limit(), lowered from 30 s to
    // stand for a slow machine)
    CounterApplication counter(dir / "compute");
    Application& application = counter.application;
    CHECK(application.wait_limit() == 30s);
    application.set_wait_limit(100ms);
    CHECK(application.wait_limit() == 100ms);
    const std::thread::id main = std::this_thread::get_id();
    std::thread::id plannedOn;
    std::thread::id computedOn;
    std::thread::id committedOn;
    std::atomic<bool> computing{false};
    std::atomic<int> pause{0};
    CommandEntry entry;
    entry.id = "example.count_heavily";
    entry.label = "Count heavily";
    entry.group = "Example";
    entry.description = "Adds to the count after a long computation.";
    entry.params = JSONObject{{"type", "object"},
                              {"properties", JSONObject{{"by", JSONObject{{"type", "integer"}, {"minimum", 1}}}}},
                              {"required", JSONArray::from_string_list(std::vector<std::string>{"by"})},
                              {"additionalProperties", false}};
    entry.effects = EffectConfigure;
    CHECK(application
              .add_compute_command(std::move(entry),
                                   [&](const JSONObject& params) -> std::expected<ComputePlan, CommandError> {
                                       plannedOn = std::this_thread::get_id();
                                       const int by = static_cast<int>(params["by"].to_integer());
                                       if (by == 13) {
                                           return std::unexpected(CommandError{"invalid_params", "13 is unlucky", ""});
                                       }
                                       auto counted = std::make_shared<int>(0);
                                       ComputePlan plan;
                                       plan.compute = [&, by, counted]() -> std::expected<void, CommandError> {
                                           computedOn = std::this_thread::get_id();
                                           computing.store(true);
                                           std::this_thread::sleep_for(std::chrono::milliseconds(pause.load()));
                                           computing.store(false);
                                           if (by == 7) {
                                               return std::unexpected(CommandError{"failed", "seven ate nine", ""});
                                           }
                                           *counted = by;
                                           return {};
                                       };
                                       plan.commit = [&, counted]() -> CommandOutcome {
                                           committedOn = std::this_thread::get_id();
                                           counter.count += *counted;
                                           return JSONValue(JSONObject{{"count", counter.count}});
                                       };
                                       return plan;
                                   })
              .has_value());
    CHECK(application.registry().find("example.count_heavily")->kind == CommandKind::Command);

    // On the application's thread (a menu, Application::run()) all three parts run there at once
    const CommandOutcome direct = application.run("example.count_heavily", JSONObject{{"by", 2}});
    CHECK(direct && (*direct)["count"].to_integer() == 2 && counter.count == 2);
    CHECK(plannedOn == main && computedOn == main && committedOn == main);
    CHECK(application.run("example.count_heavily", JSONObject{{"by", 13}}).error().code == "invalid_params");
    CHECK(application.run("example.count_heavily", JSONObject{{"by", 7}}).error().code == "failed" && counter.count == 2);

    // From another thread the computation runs there, longer than the wait limit; the application's thread keeps
    // processing and answers another command meanwhile
    pause.store(1000);
    const auto started = std::chrono::steady_clock::now();
    auto heavy = std::async(std::launch::async, [&]() { return application.registry().invoke("example.count_heavily", JSONObject{{"by", 3}}); });
    int updates = 0;
    int countDuring = -1;
    while (heavy.wait_for(5ms) != std::future_status::ready) {
        application.process_posted();
        ++updates;
        if (computing.load() && countDuring < 0) {
            auto quick = std::async(std::launch::async, [&]() { return application.registry().invoke("example.count"); });
            while (quick.wait_for(1ms) != std::future_status::ready) {
                application.process_posted();
            }
            const CommandOutcome answered = quick.get();
            countDuring = answered ? static_cast<int>((*answered)["count"].to_integer()) : -2;
        }
    }
    const CommandOutcome computed = heavy.get();
    CHECK(std::chrono::steady_clock::now() - started >= 1s);
    CHECK(computed && (*computed)["count"].to_integer() == 5 && counter.count == 5);
    CHECK(plannedOn == main && computedOn != main && committedOn == main);
    CHECK(countDuring == 2);
    // The application's thread kept processing (it answered another command meanwhile, above); timers of a loaded
    // runner coarsen the 5 ms waits, so only several rounds are required
    CHECK(updates >= 3);

    // A refused plan and a failed computation answer as errors and change nothing
    pause.store(0);
    const auto invoke_pumping = [&](const JSONObject& params) {
        auto call = std::async(std::launch::async, [&application, params]() { return application.registry().invoke("example.count_heavily", params); });
        while (call.wait_for(1ms) != std::future_status::ready) {
            application.process_posted();
        }
        return call.get();
    };
    CHECK(invoke_pumping(JSONObject{{"by", 13}}).error().code == "invalid_params");
    CHECK(invoke_pumping(JSONObject{{"by", 7}}).error().code == "failed" && counter.count == 5);

    // An ordinary command waits for the application's thread only as long as the limit; one that timed out never runs
    const CommandOutcome late = std::async(std::launch::async, [&application]() { return application.registry().invoke("example.add"); }).get();
    CHECK(!late && late.error().code == "timeout");
    application.process_posted();
    CHECK(counter.count == 5);

    // Over the control channel, the frame updating: the client waits as long as its own call allows
    application.set_wait_limit(30s);
    ApplicationFrame frame(application, ApplicationFrame::Options{.control = true});
    counter.setup(frame);
    frame.start();
    const std::optional<ApplicationInstance> instance = own_instance("test_viz_application");
    CHECK(instance.has_value());
    if (!instance) {
        return;
    }
    auto person = ControlClient::connect(*instance, "test operator", ControlClientKind::Operator);
    CHECK(person.has_value());
    if (!person) {
        return;
    }
    pause.store(500);
    auto remote = std::async(std::launch::async, [&]() { return (*person)->call("example.count_heavily", JSONObject{{"by", 4}}, 10s); });
    int frames = 0;
    while (remote.wait_for(5ms) != std::future_status::ready) {
        frame.update(steady_now_ms());
        ++frames;
    }
    const CommandOutcome answer = remote.get();
    CHECK(answer && (*answer)["count"].to_integer() == 9 && counter.count == 9);
    // Computed on the application's thread, the first update would hold it for the whole 500 ms and the loop would
    // run once or twice; frames that take long on a slow machine still leave several updates
    CHECK(frames >= 3);

    // While the channel closes, a computation under way does not wait for the application's thread, which waits for it
    pause.store(300);
    auto closing = std::async(std::launch::async, [&]() { return (*person)->call("example.count_heavily", JSONObject{{"by", 1}}, 10s); });
    for (int i = 0; i < 5000 && !computing.load(); ++i) {
        frame.update(steady_now_ms());
        std::this_thread::sleep_for(1ms);
    }
    CHECK(computing.load());
    const auto closed = std::chrono::steady_clock::now();
    application.close_control();
    CHECK(std::chrono::steady_clock::now() - closed < 5s);
    CHECK(!closing.get().has_value());
    frame.update(steady_now_ms());
    CHECK(counter.count == 9);
}

//=============================================================================================================

void test_compute_started(const std::filesystem::path& dir)
{
    // A computing command the window starts (a form's button, the palette, ui.invoke) computes on a thread of its own as
    // a job: the application's thread keeps updating the frame, the commit comes at a later update, one run at a time
    CounterApplication counter(dir / "started");
    Application& application = counter.application;
    const std::thread::id main = std::this_thread::get_id();
    std::atomic<bool> release{false};
    std::atomic<bool> computing{false};
    std::atomic<std::thread::id> computedOn{};
    std::thread::id committedOn;
    const auto add_gated = [&](const std::string& id, const std::string& label, bool required) {
        CommandEntry entry;
        entry.id = id;
        entry.label = label;
        entry.group = "Example";
        entry.description = "Adds to the count once its gate opens.";
        JSONObject byProperty{{"type", "integer"}, {"minimum", 1}, {"maximum", 100}};
        if (!required) {
            byProperty.insert("default", 1);
        }
        entry.params = JSONObject{{"type", "object"}, {"properties", JSONObject{{"by", byProperty}}}, {"additionalProperties", false}};
        if (required) {
            entry.params.insert("required", JSONArray::from_string_list(std::vector<std::string>{"by"}));
        }
        entry.effects = EffectConfigure;
        return application.add_compute_command(std::move(entry), [&](const JSONObject& params) -> std::expected<ComputePlan, CommandError> {
            const int by = static_cast<int>(params["by"].to_integer(1));
            if (by == 13) {
                return std::unexpected(CommandError{"invalid_params", "13 is unlucky", ""});
            }
            ComputePlan plan;
            plan.compute = [&, by]() -> std::expected<void, CommandError> {
                computedOn.store(std::this_thread::get_id());
                computing.store(true);
                while (!release.load()) {
                    std::this_thread::sleep_for(1ms);
                }
                computing.store(false);
                if (by == 7) {
                    return std::unexpected(CommandError{"failed", "seven ate nine", ""});
                }
                return {};
            };
            // The commit pushes the undo entry on the application's thread
            plan.commit = [&, by]() -> CommandOutcome {
                committedOn = std::this_thread::get_id();
                const int before = counter.count;
                counter.count += by;
                application.history().push(UndoableChange{.command = "example.count_gated",
                                                          .label = std::format("Count by {}", by),
                                                          .undo = [&counter, before]() { counter.count = before; },
                                                          .redo = [&counter, before, by]() { counter.count = before + by; }});
                return JSONValue(JSONObject{{"count", counter.count}});
            };
            return plan;
        });
    };
    CHECK(add_gated("example.count_gated", "Count with a gate", true).has_value());
    CHECK(add_gated("example.count_gated_once", "Count once with a gate", false).has_value());
    CHECK(!add_gated("example.count_gated", "Twice", true).has_value() && application.computes("example.count_gated"));
    CHECK(application.computes("example.count_gated_once") && !application.computes("example.add") && !application.computes("example.none"));

    ApplicationFrame frame(application, ApplicationFrame::Options{.control = true});
    counter.setup(frame);
    frame.start();
    const auto pump_until = [&](const std::function<bool()>& done) {
        for (int i = 0; i < 20000 && !done(); ++i) {
            frame.update(steady_now_ms());
            std::this_thread::sleep_for(1ms);
        }
        return done();
    };

    // The form's button starts it; the form stays, its button busy, while it computes on another thread
    frame.trigger("example.count_gated");
    CHECK(frame.command_form() != nullptr && frame.form_command() == "example.count_gated");
    if (frame.command_form() == nullptr) {
        return;
    }
    frame.command_form()->set_value("by", 4);
    frame.command_form()->trigger("__run");
    CHECK(pump_until([&]() { return computing.load(); }));
    CHECK(frame.command_form() != nullptr && !frame.command_form()->field("__run")->enabled && frame.command_form()->field("__run")->label == "Running\xE2\x80\xA6");
    // The application's thread is free meanwhile: it runs what was posted and other commands while the computation
    // waits at its gate
    bool posted = false;
    application.post([&posted]() { posted = true; });
    frame.update(steady_now_ms());
    CHECK(posted && computing.load() && counter.count == 0);
    CHECK(application.run("example.add").has_value() && counter.count == 1);
    // It runs as a job
    const std::vector<JobStatus> running = application.jobs();
    CHECK(running.size() == 1 && running.front().command == "example.count_gated" && running.front().label == "Count with a gate" &&
          running.front().state == JobState::Running);
    const std::string first = running.empty() ? std::string() : running.front().id;
    // A second run of the same command is refused while it runs, whoever asks
    CHECK(application.run("example.count_gated", JSONObject{{"by", 1}}).error().code == "busy");
    std::optional<CommandOutcome> refused;
    CHECK(!application.start("example.count_gated", JSONObject{{"by", 1}}, [&refused](const CommandOutcome& outcome) { refused = outcome; }));
    CHECK(refused && !*refused && refused->error().code == "busy");
    const CommandOutcome fromChannel = std::async(std::launch::async, [&application]() { return application.registry().invoke("example.count_gated", JSONObject{{"by", 1}}); }).get();
    CHECK(!fromChannel && fromChannel.error().code == "busy");
    // Released, it is committed on the application's thread and the form goes
    release.store(true);
    CHECK(pump_until([&]() { return frame.command_form() == nullptr; }));
    CHECK(counter.count == 5 && computedOn.load() != main && committedOn == main);
    const std::optional<JobStatus> done = application.job(first);
    CHECK(done && done->state == JobState::Done && done->result["count"].to_integer() == 5);
    // Undo takes the commit back, redo makes it again
    CHECK(application.run("edit.undo").has_value() && counter.count == 1);
    CHECK(application.run("edit.redo").has_value() && counter.count == 5);

    // A failed computation leaves the form with its button ready again; a refused plan too
    frame.trigger("example.count_gated");
    if (frame.command_form() != nullptr) {
        frame.command_form()->set_value("by", 7);
        frame.command_form()->trigger("__run");
    }
    CHECK(pump_until([&]() { return frame.command_form() != nullptr && frame.command_form()->field("__run")->enabled; }));
    CHECK(frame.command_form() != nullptr && frame.command_form()->field("__run")->label == "Count with a gate" && counter.count == 5);
    if (frame.command_form() != nullptr) {
        frame.command_form()->set_value("by", 13);
        frame.command_form()->trigger("__run");
    }
    frame.update(steady_now_ms());
    CHECK(frame.command_form() != nullptr && frame.command_form()->field("__run")->enabled && counter.count == 5);
    // The form closed while it computes is not touched by the outcome
    release.store(false);
    if (frame.command_form() != nullptr) {
        frame.command_form()->set_value("by", 2);
        frame.command_form()->trigger("__run");
    }
    CHECK(pump_until([&]() { return computing.load(); }));
    frame.trigger("dock.close.command");
    CHECK(frame.command_form() == nullptr);
    release.store(true);
    CHECK(pump_until([&]() { return counter.count == 7; }));

    // Cancelled, it computes to its end but is not committed; its starter hears "cancelled"
    release.store(false);
    std::optional<CommandOutcome> cancelled;
    const std::optional<std::string> job = application.start("example.count_gated", JSONObject{{"by", 3}}, [&cancelled](const CommandOutcome& outcome) { cancelled = outcome; });
    CHECK(job.has_value() && pump_until([&]() { return computing.load(); }));
    CHECK(application.run("app.cancel", JSONObject{{"job", job.value_or("")}}).has_value());
    release.store(true);
    CHECK(pump_until([&]() { return cancelled.has_value(); }));
    CHECK(cancelled && !*cancelled && cancelled->error().code == "cancelled" && counter.count == 7);
    CHECK(application.job(job.value_or(""))->state == JobState::Cancelled);

    // Other commands end at once; started on another thread a command runs as run() runs it, computing there
    std::optional<CommandOutcome> atOnce;
    CHECK(!application.start("example.add", JSONObject{}, [&atOnce](const CommandOutcome& outcome) { atOnce = outcome; }) && atOnce && *atOnce && counter.count == 8);
    CHECK(!application.start("example.add") && counter.count == 9);
    std::optional<CommandOutcome> fromOther;
    auto other = std::async(std::launch::async, [&]() {
        return application.start("example.count_gated", JSONObject{{"by", 1}}, [&fromOther](const CommandOutcome& outcome) { fromOther = outcome; });
    });
    while (other.wait_for(1ms) != std::future_status::ready) {
        frame.update(steady_now_ms());
    }
    CHECK(!other.get().has_value() && fromOther && *fromOther && (**fromOther)["count"].to_integer() == 10);

    // ui.invoke over the control channel waits for the command it started, the frame updating, and reports its job
    const std::optional<ApplicationInstance> instance = own_instance("test_viz_application");
    CHECK(instance.has_value());
    if (!instance) {
        return;
    }
    auto person = ControlClient::connect(*instance, "test operator", ControlClientKind::Operator);
    CHECK(person.has_value());
    if (!person) {
        return;
    }
    release.store(false);
    auto invoked = std::async(std::launch::async, [&]() { return (*person)->call("ui.invoke", JSONObject{{"command", "example.count_gated_once"}}, 60s); });
    CHECK(pump_until([&]() { return computing.load(); }));
    CHECK(invoked.wait_for(20ms) != std::future_status::ready);
    release.store(true);
    while (invoked.wait_for(1ms) != std::future_status::ready) {
        frame.update(steady_now_ms());
    }
    const CommandOutcome waited = invoked.get();
    CHECK(waited && (*waited)["jobs"].to_array().size() == 1 && (*waited)["jobs"][0]["state"].to_string() == "done" &&
          (*waited)["jobs"][0]["result"]["count"].to_integer() == 11 && counter.count == 11);
    // With wait_s 0 it answers at once with the job running; app.job follows it
    release.store(false);
    auto quick = std::async(std::launch::async, [&]() { return (*person)->call("ui.invoke", JSONObject{{"command", "example.count_gated_once"}, {"wait_s", 0}}, 60s); });
    while (quick.wait_for(1ms) != std::future_status::ready) {
        frame.update(steady_now_ms());
    }
    const CommandOutcome answered = quick.get();
    CHECK(answered && (*answered)["jobs"][0]["state"].to_string() == "running");
    release.store(true);
    const std::string quickJob = answered ? (*answered)["jobs"][0]["job"].to_std_string() : std::string();
    CHECK(pump_until([&]() { return application.job(quickJob) && application.job(quickJob)->state == JobState::Done; }) && counter.count == 12);
    // A command that ends at once reports no job; the window of another kind starts none
    auto plainCall = std::async(std::launch::async, [&]() { return (*person)->call("ui.invoke", JSONObject{{"command", "example.add"}}, 60s); });
    while (plainCall.wait_for(1ms) != std::future_status::ready) {
        frame.update(steady_now_ms());
    }
    const CommandOutcome plain = plainCall.get();
    CHECK(plain && !plain->to_object().contains("jobs") && counter.count == 13);
    CHECK(frame.ApplicationWindow::take_started_jobs().empty() && frame.ApplicationWindow::wait_for_jobs({quickJob}, 0ms).size() == 0);
    // The application's thread never waits for itself
    CHECK(application.wait_job(quickJob, 10s)->state == JobState::Done && !application.wait_job("99", 0ms));
}

//=============================================================================================================

void test_headless(const std::filesystem::path& dir, bool grant)
{
    // --headless --control: the registry served without a window until app.quit; with --grant-agents agents act
    const std::string program = grant ? "test_viz_application_agents" : "test_viz_application_headless";
    CounterApplication counter(dir / "settings", program);
    auto client = std::async(std::launch::async, [&]() -> std::string {
        const std::optional<ApplicationInstance> instance = own_instance(program);
        if (!instance) {
            return "no instance";
        }
        auto agent = ControlClient::connect(*instance, "test agent", ControlClientKind::Agent);
        if (!agent) {
            return "no connection";
        }
        const CommandOutcome shot = (*agent)->call("ui.screenshot", JSONObject{{"width", 320}, {"height", 240}});
        if (!shot || (*shot)["width"].to_integer() != 320) {
            return "no screenshot";
        }
        const CommandOutcome added = (*agent)->call("example.add");
        if (grant != added.has_value()) {
            return "agents act without the grant, or not with it";
        }
        auto person = ControlClient::connect(*instance, "test operator", ControlClientKind::Operator);
        if (!person || !(*person)->call("app.quit")) {
            return "app.quit failed";
        }
        return {};
    });
    std::vector<std::string> words{program, "--headless", "--control"};
    if (grant) {
        words.emplace_back("--grant-agents");
    }
    std::vector<char*> argv = argv_of(words);
    const std::array<ApplicationBackend, 1> backends{ApplicationBackend{"sdl", &make_fake_host}};
    const int result = counter.application.run(static_cast<int>(argv.size()), argv.data(), backends, [&counter](ApplicationFrame& frame) { counter.setup(frame); });
    const std::string problem = client.get();
    if (!problem.empty()) {
        std::fprintf(stderr, "headless: %s\n", problem.c_str());
    }
    CHECK(problem.empty());
    CHECK(result == ApplicationExitSuccess);
    CHECK(counter.count == (grant ? 1 : 0));
    CHECK(counter.application.quit_requested());
    // A headless run also ends after --frames updates
    std::vector<std::string> bounded{program, "--headless", "--control", "--frames", "3"};
    std::vector<char*> boundedArgv = argv_of(bounded);
    CounterApplication again(dir / "settings", program);
    CHECK(again.application.run(static_cast<int>(boundedArgv.size()), boundedArgv.data(), backends) == ApplicationExitSuccess);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const TemporaryDirectory dir("test_viz_application");
    CHECK(dir.is_valid());
    test_window_arguments();
    test_command_model();
    test_command_history();
    test_session(dir.path());
    test_application(dir.path());
    test_frame(dir.path());
    test_window_layout(dir.path());
    test_window_tools(dir.path());
    test_update_check(dir.path());
    test_brand_mark(dir.path());
    test_root();
    test_run_window(dir.path());
    test_control_channel(dir.path());
    test_ui_controls(dir.path());
    test_jobs(dir.path());
    test_compute(dir.path());
    test_compute_started(dir.path());
    test_headless(dir.path(), false);
    test_headless(dir.path(), true);
    if (g_failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::puts("test_viz_application: all checks passed");
    return 0;
}
