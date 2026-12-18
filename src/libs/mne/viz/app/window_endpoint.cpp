//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     window_endpoint.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    WindowEndpoint: ui.inspect, ui.screenshot, ui.invoke, ui.commands, ui.menus, ui.tiles.*, ui.layout.reset,
 *           ui.inspector.mode, ui.inspector.toggle and ui.sidebar.toggle of an application window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "window_endpoint.h"

#include "application_window.h"

#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>

#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/window_layout.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <format>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kIds[] = {"ui.inspect", "ui.screenshot", "ui.invoke", "ui.commands", "ui.menus", "ui.tiles.list", "ui.tiles.show",
                                "ui.tiles.hide", "ui.tiles.undock", "ui.tiles.dock", "ui.layout.reset", "ui.inspector.mode", "ui.inspector.toggle", "ui.sidebar.toggle",
                                "ui.drop"};

JSONObject object_schema(JSONObject properties, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

JSONObject result_schema(std::string_view description)
{
    return JSONObject{{"type", "object"}, {"description", std::string(description)}};
}

/** @return The schema of a command with one tile. */
JSONObject tile_params()
{
    return object_schema(JSONObject{{"tile", JSONObject{{"type", "string"}, {"description", "The tile's id (ui.tiles.list)."}}}}, {"tile"});
}

/** @return Nothing if the window has the tile, else why a tile command cannot show or hide it. */
std::optional<CommandError> tile_error(const TileWorkspace& workspace, const std::string& tile)
{
    if (workspace.tile(tile) == nullptr) {
        return CommandError{"unknown_tile", std::format("the window has no tile '{}'", tile), "ui.tiles.list lists the tiles of the window"};
    }
    if (std::ranges::any_of(workspace.layout().detached(), [&tile](const TileLayout::ParkedTile& d) { return d.tile == tile; })) {
        return CommandError{"undocked", std::format("the tile '{}' is undocked, in a window of its own", tile), "dock it first: ui.tiles.dock or the Dock button of its window"};
    }
    return std::nullopt;
}

/** @return The result of ui.tiles.undock and ui.tiles.dock: the tile, whether it is undocked, its window and the step. */
JSONValue dock_result(const WindowLayout& layout, const std::string& tile)
{
    JSONObject result{{"tile", tile}, {"undocked", layout.is_undocked(tile)}, {"step", layout.step()}};
    const JSONObject listed = layout.to_json();
    const JSONArray tiles = listed["tiles"].to_array();
    for (const JSONValue& entry : tiles) {
        if (entry["id"].to_string() == tile && entry["window"].is_object()) {
            result.insert("window", entry["window"]);
        }
    }
    return JSONValue(result);
}

/** @return The menu bar as JSON. */
JSONArray menus_json(const std::vector<MenuItemDescription>& menus)
{
    JSONArray list;
    for (const MenuItemDescription& item : menus) {
        if (item.separator) {
            list.append(JSONObject{{"separator", true}});
            continue;
        }
        JSONObject entry{{"label", item.label}, {"enabled", item.enabled}};
        if (!item.id.empty()) {
            entry.insert("id", item.id);
        }
        if (!item.shortcut.empty()) {
            entry.insert("shortcut", item.shortcut);
        }
        if (item.checkable) {
            entry.insert("checked", item.checked);
        }
        if (!item.children.empty()) {
            entry.insert("children", menus_json(item.children));
        }
        list.append(entry);
    }
    return list;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

WindowEndpoint::WindowEndpoint(ApplicationWindow& window, std::string application)
: m_window(window)
, m_ownRegistry(std::make_unique<CommandRegistry>())
, m_registry(*m_ownRegistry)
, m_application(std::move(application))
, m_windowThread(std::this_thread::get_id())
, m_instance(std::make_unique<ApplicationInstance>())
{
    register_commands();
}

//=============================================================================================================

WindowEndpoint::WindowEndpoint(ApplicationWindow& window, CommandRegistry& registry, std::string application)
: m_window(window)
, m_registry(registry)
, m_application(std::move(application))
, m_windowThread(std::this_thread::get_id())
, m_instance(std::make_unique<ApplicationInstance>())
{
    register_commands();
}

//=============================================================================================================

WindowEndpoint::~WindowEndpoint()
{
    close();
    if (!m_ownRegistry) {
        for (const char* id : kIds) {
            m_registry.remove(id);
        }
    }
}

//=============================================================================================================

CommandRegistry& WindowEndpoint::registry() noexcept
{
    return m_registry;
}

//=============================================================================================================

const std::string& WindowEndpoint::application() const noexcept
{
    return m_application;
}

//=============================================================================================================

const ApplicationInstance& WindowEndpoint::instance() const noexcept
{
    return *m_instance;
}

//=============================================================================================================

ControlServer* WindowEndpoint::server() noexcept
{
    return m_server.get();
}

//=============================================================================================================

EngineExpected<ApplicationInstance> WindowEndpoint::open(const std::string& version, bool agents_may_act)
{
    if (m_server) {
        return *m_instance;
    }
    ControlServer::Options options;
    options.application = m_application;
    options.version = version;
    options.agents_may_act = agents_may_act;
    auto started = ControlServer::start(m_registry, std::move(options));
    if (!started) {
        return std::unexpected(started.error());
    }
    m_server = std::move(*started);
    ApplicationInstance& instance = *m_instance;
    instance = ApplicationInstance{};
    instance.application = m_application;
    instance.version = version;
    instance.pid = current_process_id();
    instance.host = m_server->address();
    instance.port = m_server->port();
    instance.token = m_server->token();
    instance.started = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()), true);
    if (auto written = write_instance_file(instance); !written) {
        m_server->stop();
        m_server.reset();
        return std::unexpected(written.error());
    }
    return instance;
}

//=============================================================================================================

void WindowEndpoint::close()
{
    if (!m_server) {
        return;
    }
    remove_instance_file(*m_instance);
    m_server->stop();
    m_server.reset();
}

//=============================================================================================================

CommandOutcome WindowEndpoint::on_window(const std::function<CommandOutcome()>& task, std::chrono::milliseconds timeout)
{
    if (std::this_thread::get_id() == m_windowThread) {
        return task();
    }
    auto promise = std::make_shared<std::promise<CommandOutcome>>();
    std::future<CommandOutcome> future = promise->get_future();
    // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): the window owns the task until it ran
    m_window.post([promise, task]() { promise->set_value(task()); });
    if (future.wait_for(timeout) != std::future_status::ready) {
        return std::unexpected(CommandError{"timeout", "the window did not answer in time", "the window updates while its host runs; is it frozen or closed?"});
    }
    return future.get();
}

//=============================================================================================================

void WindowEndpoint::register_commands()
{
    const std::string title = m_window.title();
    std::vector<CommandEntry> entries;
    entries.push_back(CommandEntry{
        .id = "ui.inspect",
        .label = "Inspect the window",
        .group = "Window",
        .description = std::format("The {} window as JSON: theme, tiles with what their views show, dialog, toasts, the layout (\"layout\": the step, every "
                                   "tile shown or hidden, the side panel and the inspector with its mode, as ui.tiles.list) and what the application adds (in "
                                   "MNE Scan the connection, workflow step, setup, side panel, inspector, alerts, recording and agent access).",
                                   title),
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject{{"tile", JSONObject{{"type", "string"}, {"description", "Only this tile; empty for the whole window."}}}}),
        .result = result_schema("{\"tiles\": [...], ...}"),
        .effects = EffectObserve,
        .examples = {JSONObject{}, JSONObject{{"tile", "raw"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string tile(params["tile"].to_string());
            return on_window([this, tile]() -> CommandOutcome {
                JSONObject all = m_window.inspect();
                if (tile.empty()) {
                    // Which tiles are shown and hidden, the side panel and the inspector
                    all.insert("layout", m_window.window_layout().to_json());
                    return JSONValue(all);
                }
                for (const JSONValue& t : all["tiles"].to_array()) {
                    if (t["id"].to_string() == tile) {
                        return t;
                    }
                }
                return std::unexpected(CommandError{"unknown_tile", std::format("the window has no tile '{}'", tile), "ui.inspect lists the tiles"});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.screenshot",
        .label = "Screenshot",
        .group = "Window",
        .description = "Draws the window or one of its tiles offscreen through mne_viz and returns it as PNG (base64), or writes it to a file; an undocked tile "
                       "is drawn as its window, with its title bar.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"tile", JSONObject{{"type", "string"}, {"description", "A tile; empty for the whole window."}}},
                                           {"width", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 8192}, {"default", 0}}},
                                           {"height", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 8192}, {"default", 0}}},
                                           {"scale", JSONObject{{"type", "number"}, {"minimum", 0.5}, {"maximum", 4.0}, {"default", 1.0}}},
                                           {"theme", JSONObject{{"type", "string"}, {"enum", JSONArray{"", "light", "dark"}}, {"default", ""}}},
                                           {"file", JSONObject{{"type", "string"}, {"description", "A PNG file to write; empty returns the image as base64."}}}}),
        .result = result_schema("{\"width\", \"height\", \"png\" (base64) or \"file\"}"),
        .effects = EffectObserve,
        .examples = {JSONObject{{"tile", "raw"}, {"width", 800}, {"height", 600}}},
        .handler = [this, title](const JSONObject& params) -> CommandOutcome {
            // A whole window drawn in software takes long on a loaded machine
            constexpr auto kScreenshotTimeout = std::chrono::seconds(120);
            return on_window(
                [this, params, title]() -> CommandOutcome {
                    const std::string theme(params["theme"].to_string());
                    const bool dark = m_window.theme().is_dark;
                    if (!theme.empty()) {
                        m_window.set_dark(theme == "dark");
                    }
                    const std::optional<Image> image =
                        m_window.screenshot(std::string(params["tile"].to_string()), params["width"].to_int(0), params["height"].to_int(0), params["scale"].to_double(1.0));
                    if (!theme.empty()) {
                        m_window.set_dark(dark);
                    }
                    if (!image) {
                        return std::unexpected(CommandError{"unknown_tile", std::format("the window has no tile '{}'", params["tile"].to_string()), "ui.inspect lists the tiles"});
                    }
                    const std::vector<std::uint8_t> png = png_of(*image, title);
                    JSONObject result{{"width", image->width}, {"height", image->height}, {"bytes", static_cast<std::int64_t>(png.size())}};
                    const std::string file(params["file"].to_string());
                    if (!file.empty()) {
                        std::FILE* out = std::fopen(file.c_str(), "wb"); // NOLINT(cppcoreguidelines-owning-memory): closed below
                        if (out == nullptr || std::fwrite(png.data(), 1, png.size(), out) != png.size()) {
                            if (out != nullptr) {
                                std::fclose(out);
                            }
                            return std::unexpected(CommandError{"failed", std::format("cannot write {}", file), "choose a folder the window may write to"});
                        }
                        std::fclose(out);
                        result.insert("file", file);
                    } else {
                        result.insert("png", to_base64(std::as_bytes(std::span(png))));
                    }
                    return JSONValue(result);
                },
                kScreenshotTimeout);
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.invoke",
        .label = "Run a window command",
        .group = "Window",
        .description = "Runs a command of the window, the palette or a menu as the user would (ui.commands lists them), e.g. \"theme.toggle\" or \"edit.undo\"; "
                       "the window confirms where it would ask the user. A command that computes in the background, as the window runs it, is waited for "
                       "up to wait_s seconds while the window keeps updating; its job is reported under \"jobs\".",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"command", JSONObject{{"type", "string"}, {"description", "The command id (ui.commands)."}}},
                                           {"wait_s", JSONObject{{"type", "number"}, {"minimum", 0}, {"maximum", 3600}, {"default", 600}, {"description", "How long to wait for a command that computes in the background, in seconds; 0 "
                                                                                                                                                          "answers at once (app.job follows it)."}}}},
                                {"command"}),
        .result = result_schema("{\"command\", \"dialog\", ..., \"jobs\": [{\"job\", \"state\", \"result\" | \"error\"}] of a command that computed in the background}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"command", "palette.open"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string command(params["command"].to_string());
            const auto state_of = [this, command]() {
                const JSONObject state = m_window.inspect();
                JSONObject result{{"command", command}, {"dialog", state["dialog"]}};
                if (state.contains("step")) {
                    result.insert("step", state["step"]);
                }
                return result;
            };
            auto started = std::make_shared<std::vector<std::string>>();
            const CommandOutcome triggered = on_window([this, command, started, state_of]() -> CommandOutcome {
                m_window.trigger(command);
                *started = m_window.take_started_jobs();
                return JSONValue(state_of());
            });
            if (!triggered || started->empty()) {
                return triggered;
            }
            // Waited for here, off the window's thread, whose updates compute and commit them
            const auto wait = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::duration<double>(params["wait_s"].to_double(600.0)));
            const JSONArray jobs = m_window.wait_for_jobs(*started, wait);
            return on_window([state_of, jobs]() -> CommandOutcome {
                JSONObject result = state_of();
                result.insert("jobs", jobs);
                return JSONValue(result);
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.commands",
        .label = "Window commands",
        .group = "Window",
        .description = "The commands ui.invoke runs: the entries of the window's palette, with labels, groups and shortcuts.",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject()),
        .result = result_schema("{\"commands\": [{\"id\", \"label\", \"group\", \"shortcut\", \"enabled\"}]}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            return on_window([this]() -> CommandOutcome {
                JSONArray list;
                for (const PaletteEntry& entry : m_window.palette_entries()) {
                    list.append(JSONObject{{"id", entry.id}, {"label", entry.label}, {"group", entry.group}, {"shortcut", entry.shortcut}, {"enabled", entry.enabled}});
                }
                return JSONValue(JSONObject{{"commands", list}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.menus",
        .label = "Window menus",
        .group = "Window",
        .description = "The menu bar of the window: menus, submenus and entries with their command ids, shortcuts, check marks and whether they apply now.",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject()),
        .result = result_schema("{\"menus\": [{\"label\", \"children\": [{\"id\", \"label\", \"shortcut\", \"enabled\"}]}]}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            return on_window([this]() -> CommandOutcome { return JSONValue(JSONObject{{"menus", menus_json(m_window.menus())}}); });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.tiles.list",
        .label = "Window tiles",
        .group = "Window",
        .description = "Every tile of the window - shown, hidden by the step or the person, or undocked in a window of its own (with its screen, position "
                       "and size) - with the step, the side panel, the inspector and its mode, and the layout (stacks, splits, the focused and the maximised tile).",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject()),
        .result = result_schema("{\"step\", \"tiles\": [{\"id\", \"title\", \"visible\", \"front\", \"hidden\", \"undocked\", \"window\", \"focused\", \"maximised\", "
                                "\"in_step\"}], \"can_undock\", \"side_panel\": {\"available\", \"shown\", \"title\"}, \"inspector\": {\"mode\", \"shown\", \"closed\", \"unseen\", "
                                "\"title\"}, \"changed\", "
                                "\"layout\"}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            return on_window([this]() -> CommandOutcome { return JSONValue(m_window.window_layout().to_json()); });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.tiles.hide",
        .label = "Hide a view",
        .group = "Layout",
        .description = "Hides a tile in the current step, as its hide button does; the step keeps it hidden until it is shown again (ui.tiles.show, the layout "
                       "popover) or the layout is reset. Undoable.",
        .kind = CommandKind::Command,
        .params = tile_params(),
        .result = result_schema("{\"tile\", \"visible\": false, \"changed\", \"step\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"tile", "raw"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string tile = params["tile"].to_std_string();
            return on_window([this, tile]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                if (const std::optional<CommandError> error = tile_error(layout.shell().workspace(), tile)) {
                    return std::unexpected(*error);
                }
                const bool changed = layout.hide(tile);
                return JSONValue(JSONObject{{"tile", tile}, {"visible", false}, {"changed", changed}, {"step", layout.step()}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.tiles.show",
        .label = "Show a view",
        .group = "Layout",
        .description = "Shows a hidden tile in the current step where it was and brings it forward; the step keeps it shown. Undoable.",
        .kind = CommandKind::Command,
        .params = tile_params(),
        .result = result_schema("{\"tile\", \"visible\": true, \"changed\", \"step\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"tile", "raw"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string tile = params["tile"].to_std_string();
            return on_window([this, tile]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                if (const std::optional<CommandError> error = tile_error(layout.shell().workspace(), tile)) {
                    return std::unexpected(*error);
                }
                const bool changed = layout.show(tile);
                if (!changed) {
                    layout.shell().workspace().focus_tile(tile);
                }
                return JSONValue(JSONObject{{"tile", tile}, {"visible", true}, {"changed", changed}, {"step", layout.step()}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.tiles.undock",
        .label = "Undock a view",
        .group = "Layout",
        .description = "Undocks a tile into a window of its own, as its Undock button does: the same view, live, with the tile's title bar, that can be moved "
                       "to another screen; the step remembers its screen, position and size and closing the window docks it where it was. Needs a window "
                       "(the Qt or SDL host); in WebAssembly maximise the tile instead. Undoable.",
        .kind = CommandKind::Command,
        .params = tile_params(),
        .result = result_schema("{\"tile\", \"undocked\": true, \"window\": {\"screen\", \"x\", \"y\", \"width\", \"height\"}, \"step\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"tile", "brain"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string tile = params["tile"].to_std_string();
            return on_window([this, tile]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                const TileWorkspace& workspace = layout.shell().workspace();
                if (workspace.tile(tile) != nullptr && layout.is_undocked(tile)) {
                    return std::unexpected(CommandError{"already_undocked", std::format("the tile '{}' is already in a window of its own", tile), "ui.tiles.dock docks it"});
                }
                if (const std::optional<CommandError> error = tile_error(workspace, tile)) {
                    return std::unexpected(*error);
                }
                if (!layout.can_undock()) {
                    return std::unexpected(CommandError{"no_window_support", "this window cannot open windows of its own (headless)",
                                                        "run the application with a window (--backend qt or sdl), or maximise the tile instead"});
                }
                if (workspace.is_hidden(tile)) {
                    return std::unexpected(CommandError{"hidden", std::format("the tile '{}' is hidden in this step", tile), "show it first: ui.tiles.show"});
                }
                if (!layout.undock(tile)) {
                    return std::unexpected(CommandError{"failed", std::format("the host opened no window for the tile '{}'", tile), "maximise the tile instead"});
                }
                return dock_result(layout, tile);
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.tiles.dock",
        .label = "Dock a view",
        .group = "Layout",
        .description = "Docks an undocked tile back where it was, as the Dock button of its window or closing the window does; the step remembers where the "
                       "window was for the next time. Undoable.",
        .kind = CommandKind::Command,
        .params = tile_params(),
        .result = result_schema("{\"tile\", \"undocked\": false, \"step\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"tile", "brain"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string tile = params["tile"].to_std_string();
            return on_window([this, tile]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                if (layout.shell().workspace().tile(tile) == nullptr) {
                    return std::unexpected(CommandError{"unknown_tile", std::format("the window has no tile '{}'", tile), "ui.tiles.list lists the tiles of the window"});
                }
                if (!layout.dock(tile)) {
                    return std::unexpected(CommandError{"not_undocked", std::format("the tile '{}' is not undocked", tile), "ui.tiles.list reports \"undocked\" per tile"});
                }
                return dock_result(layout, tile);
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.layout.reset",
        .label = "Reset layout",
        .group = "Layout",
        .menu_path = "View/Reset Layout",
        .description = "Shows the tiles of the current step as the application first arranges them and opens its side panel: forgets what the person hid, showed, "
                       "moved and resized in this step. Undoable.",
        .kind = CommandKind::Instant,
        .params = object_schema(JSONObject()),
        .result = result_schema("{\"step\", \"layout\"}"),
        .ui_hints = JSONObject{{"palette", true}},
        .effects = EffectConfigure,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            return on_window([this]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                layout.reset();
                return JSONValue(JSONObject{{"step", layout.step()}, {"layout", JSONDocument::from_json(layout.shell().workspace().layout().to_json()).object()}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.inspector.mode",
        .label = "Inspector mode",
        .group = "Layout",
        .description = "When the inspector at the right opens: \"automatic\" (when something is picked or the step shows details, the default), \"always\" or "
                       "\"hidden\"; kept in the person's settings. Undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"mode", JSONObject{{"type", "string"}, {"enum", JSONArray{"automatic", "always", "hidden"}}, {"description", "When the inspector opens."}}}},
                                {"mode"}),
        .result = result_schema("{\"mode\", \"shown\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"mode", "always"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::optional<InspectorMode> mode = inspector_mode_from_name(params["mode"].to_string());
            if (!mode) {
                return std::unexpected(CommandError{"invalid_params", std::format("no inspector mode '{}'", params["mode"].to_string()), "automatic, always or hidden"});
            }
            return on_window([this, mode = *mode]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                layout.set_inspector_mode(mode);
                return JSONValue(JSONObject{{"mode", std::string(inspector_mode_name(mode))}, {"shown", layout.shell().inspector_shown()}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.inspector.toggle",
        .label = "Toggle inspector",
        .group = "Layout",
        .menu_path = "View/Toggle Inspector",
        .default_shortcut = std::string(WorkbenchShell::inspector_shortcut),
        .description = "Closes the inspector at the right or opens it again, as its toggle in the title bar does; with \"shown\" sets it. Closed, it stays "
                       "closed in every step and mode until opened again, also when something is picked; kept in the person's settings. Undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"shown", JSONObject{{"type", "boolean"}, {"description", "Whether it is shown; left out to toggle."}}}}),
        .result = result_schema("{\"shown\", \"closed\", \"mode\", \"title\"}"),
        .ui_hints = JSONObject{{"palette", true}},
        .effects = EffectConfigure,
        .examples = {JSONObject{}, JSONObject{{"shown", false}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const bool toggle = !params["shown"].is_bool();
            const bool wanted = params["shown"].to_bool(false);
            return on_window([this, toggle, wanted]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                WorkbenchShell& shell = layout.shell();
                layout.set_inspector_shown(toggle ? !shell.inspector_shown() : wanted);
                return JSONValue(JSONObject{{"shown", shell.inspector_shown()},
                                            {"closed", shell.inspector_closed()},
                                            {"mode", std::string(inspector_mode_name(shell.inspector_mode()))},
                                            {"title", shell.inspector_title()}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.sidebar.toggle",
        .label = "Toggle side panel",
        .group = "Layout",
        .menu_path = "View/Toggle Side Panel",
        .default_shortcut = std::string(WorkbenchShell::side_panel_shortcut),
        .description = "Collapses the side panel at the left or opens it again, as its toggle in the title bar or a click on its active rail entry does; with "
                       "\"shown\" sets it. The step keeps it so. Undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"shown", JSONObject{{"type", "boolean"}, {"description", "Whether it is shown; left out to toggle."}}}}),
        .result = result_schema("{\"shown\", \"title\"}"),
        .ui_hints = JSONObject{{"palette", true}},
        .effects = EffectConfigure,
        .examples = {JSONObject{}, JSONObject{{"shown", false}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            // Two flags, not an optional: GCC 14 takes the optional in the task for uninitialized at -O3
            const bool toggle = !params["shown"].is_bool();
            const bool wanted = params["shown"].to_bool(false);
            return on_window([this, toggle, wanted]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                WorkbenchShell& shell = layout.shell();
                if (!layout.set_side_panel_shown(toggle ? shell.side_collapsed() : wanted)) {
                    return std::unexpected(CommandError{"no_side_panel", "the step shows no side panel",
                                                        "a rail entry opens one (ui.invoke \"rail.<id>\"); ui.tiles.list reports the side panel"});
                }
                return JSONValue(JSONObject{{"shown", shell.side_panel_shown()}, {"title", shell.side_panel_title()}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.drop",
        .label = "Drop files",
        .group = "Window",
        .description = "Drops files on the window as the user drags them from the file manager onto it; the application opens them as it opens files "
                       "dropped by hand, in the order given.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"files", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"minItems", 1}, {"description", "The files."}}}},
                                {"files"}),
        .result = result_schema("{\"files\"}: the files dropped"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"files", JSONArray{"sample_audvis-ave.fif"}}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            std::vector<std::filesystem::path> files;
            for (const JSONValue& file : params["files"].to_array()) {
                files.push_back(path_from_utf8(file.to_std_string()));
            }
            return on_window([this, files]() -> CommandOutcome {
                if (!m_window.drop_files(files)) {
                    return std::unexpected(CommandError{"no_drops", "the window takes no dropped files", "open them with the application's open command"});
                }
                JSONArray dropped;
                for (const std::filesystem::path& file : files) {
                    dropped.append(utf8_from_path(file));
                }
                return JSONValue(JSONObject{{"files", dropped}});
            });
        },
    });
    for (CommandEntry& entry : entries) {
        entry.source = "application";
    }
    if (const EngineExpected<void> added = m_registry.add_all(std::move(entries)); !added) {
        std::fputs(std::format("{}: the window's commands clash with the registry: {}\n", m_application, added.error().message).c_str(), stderr);
    }
}
