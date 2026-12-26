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

#include <mne/engine/agent_grant.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>
#include <mne/engine/user_settings.h>

#include <mne/base/log.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>
#include <mne/viz/figures/geometry.h>
#include <mne/viz/forms/settings_form.h>
#include <mne/viz/host/render_surface.h>
#include <mne/viz/views/input_event.h>
#include <mne/viz/workbench/panel_dock.h>
#include <mne/viz/workbench/popup_menu.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/tool_registry.h>
#include <mne/viz/workbench/window_layout.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <format>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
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

/** The commands of the tool palette, which a window without tools does not have. */
constexpr std::array<std::string_view, 4> kToolIds = {"ui.tool.select", "ui.tool.options", "ui.tool.readout", "ui.tool.apply"};

constexpr const char* kIds[] = {"ui.inspect", "ui.screenshot", "ui.invoke", "ui.commands", "ui.menus", "ui.tiles.list", "ui.tiles.show",
                                "ui.tiles.hide", "ui.tiles.undock", "ui.tiles.dock", "ui.layout.reset", "ui.inspector.mode", "ui.inspector.toggle", "ui.sidebar.toggle",
                                "ui.drop", "ui.controls.list", "ui.controls.set", "ui.wheel", "ui.layout.tabs", "ui.layout.columns", "ui.layout.rows",
                                "ui.layout.grid", "ui.layout.float", "ui.layout.dock", "ui.layout.move", "ui.layout.next", "ui.layout.previous", "ui.tool.list",
                                "ui.tool.select", "ui.tool.options", "ui.tool.readout", "ui.tool.apply", "view.zoom_in", "view.zoom_out", "view.zoom_fit",
                                "ui.dock.list", "ui.dock.show", "ui.dock.close", "ui.dock.move", "ui.dock.collapse", "ui.dock.toggle", "ui.dock.resize", "ui.dock.reset"};

/** The cycle through the views: Control-Tab on macOS, where Command-Tab switches applications, Ctrl+Tab elsewhere. */
#if defined(__APPLE__)
constexpr std::string_view kNextView = "Meta+Tab";
constexpr std::string_view kPreviousView = "Meta+Shift+Tab";
#else
constexpr std::string_view kNextView = "Ctrl+Tab";
constexpr std::string_view kPreviousView = "Ctrl+Shift+Tab";
#endif

/** @return The side of a drop by its name: "left", "right", "top", "bottom" or "center". */
std::optional<DockSide> dock_side_of(std::string_view name)
{
    if (name == "left") {
        return DockSide::Left;
    }
    if (name == "right") {
        return DockSide::Right;
    }
    if (name == "top") {
        return DockSide::Top;
    }
    if (name == "bottom") {
        return DockSide::Bottom;
    }
    if (name == "center") {
        return DockSide::Center;
    }
    return std::nullopt;
}

/** The window's own commands by which the person grants, revokes or remembers what agents may do (EffectConsent). */
constexpr std::array<std::string_view, 3> kConsentTriggers = {"status.agent_grant", "agent.grant", "agent.revoke"};

/** The dialogs in which the person decides what agents may do: granting, revoking, confirming a stimulation protocol (D67). */
constexpr std::array<std::string_view, 3> kConsentDialogs = {"grant", "revoke", "stimulation"};

/** @return Whether a window command is the person's decision about what agents may do: one of kConsentTriggers or a button of a dialog of kConsentDialogs. */
bool consent_trigger(std::string_view command)
{
    if (std::ranges::any_of(kConsentTriggers, [command](std::string_view consent) { return command == consent; })) {
        return true;
    }
    for (const std::string_view verb : {"dialog.confirm.", "dialog.alternative.", "dialog.acknowledge.", "dialog.cancel."}) {
        if (command.starts_with(verb)) {
            const std::string_view dialog = command.substr(verb.size());
            return std::ranges::any_of(kConsentDialogs, [dialog](std::string_view consent) { return dialog == consent; });
        }
    }
    return false;
}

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

/** @return The name of a field's kind in ui.controls.list. */
std::string_view field_kind_name(SettingField::Kind kind)
{
    switch (kind) {
        case SettingField::Kind::Bool:
            return "bool";
        case SettingField::Kind::Int:
            return "int";
        case SettingField::Kind::Double:
            return "double";
        case SettingField::Kind::Choice:
            return "choice";
        case SettingField::Kind::Text:
            return "text";
        case SettingField::Kind::Path:
            return "path";
        case SettingField::Kind::Action:
            return "action";
        case SettingField::Kind::Custom:
            return "custom";
        case SettingField::Kind::Info:
            return "info";
        case SettingField::Kind::Directory:
            return "directory";
        case SettingField::Kind::Color:
            return "color";
    }
    return "custom";
}

/** @return A value of a form as JSON. */
JSONValue setting_json(const SettingValue& value)
{
    return std::visit([](const auto& v) { return JSONValue(v); }, value);
}

/** @return The fields of a form as ui.controls.list reports them: what the person sees and can change. */
JSONArray form_controls(const SettingsForm& form)
{
    JSONArray controls;
    for (const SettingField& field : form.fields()) {
        if (field.hidden) {
            continue;
        }
        JSONObject control{{"key", field.key},
                           {"kind", std::string(field_kind_name(field.kind))},
                           {"label", field.label},
                           {"group", field.group},
                           {"enabled", form.is_enabled(field.key)},
                           {"visible", form.is_visible(field.key)}};
        if (const std::optional<SettingValue> value = form.value(field.key)) {
            control.insert("value", setting_json(*value));
        }
        if (const std::string reason = form.disabled_reason(field.key); !reason.empty()) {
            control.insert("reason", reason);
        }
        if (!field.tooltip.empty()) {
            control.insert("tooltip", field.tooltip);
        }
        if (field.kind == SettingField::Kind::Int || field.kind == SettingField::Kind::Double) {
            control.insert("minimum", field.minimum);
            control.insert("maximum", field.maximum);
            control.insert("step", field.step);
        }
        if (field.kind == SettingField::Kind::Choice) {
            JSONArray choices;
            for (const SettingChoice& choice : field.choices) {
                choices.append(JSONObject{{"value", choice.value}, {"label", choice.label}});
            }
            control.insert("choices", choices);
        }
        controls.append(control);
    }
    return controls;
}

/** Appends the entries of a tile's overflow menu, submenus flattened, as controls "menu:<tile>:<entry>". */
void append_menu_controls(JSONArray& controls, const std::string& tile, const std::vector<MenuItemDescription>& items)
{
    for (const MenuItemDescription& item : items) {
        if (item.separator) {
            continue;
        }
        if (!item.children.empty()) {
            append_menu_controls(controls, tile, item.children);
            continue;
        }
        if (item.id.empty()) {
            continue;
        }
        JSONObject control{{"key", "menu:" + tile + ":" + item.id}, {"kind", "menu"}, {"label", item.label}, {"enabled", item.enabled}, {"visible", true}};
        if (item.checkable) {
            control.insert("value", item.checked);
        }
        controls.append(control);
    }
}

/** @return The controls of a tile: its view kinds, quick controls and overflow menu entries. */
JSONArray tile_controls(const WorkbenchTile& tile)
{
    JSONArray controls;
    if (tile.view_kinds.size() > 1) {
        JSONArray choices;
        for (std::size_t i = 0; i < tile.view_kinds.size(); ++i) {
            choices.append(JSONObject{{"value", static_cast<std::int64_t>(i)}, {"label", tile.view_kinds[i]}});
        }
        controls.append(JSONObject{{"key", "tile:" + tile.id + ":kind"}, {"kind", "view_kind"}, {"label", "View"}, {"enabled", true}, {"visible", true}, {"value", tile.view_kind}, {"choices", choices}});
    }
    for (const QuickControl& quick : tile.quick_controls) {
        JSONObject control{{"key", "qc:" + tile.id + ":" + quick.id}, {"label", quick.label}, {"enabled", quick.enabled}, {"visible", true}};
        if (!quick.tooltip.empty()) {
            control.insert("tooltip", quick.tooltip);
        }
        if (!quick.enabled && !quick.reason.empty()) {
            control.insert("reason", quick.reason);
        }
        switch (quick.kind) {
            case QuickControl::Kind::Toggle:
                control.insert("kind", "toggle");
                control.insert("value", quick.on);
                break;
            case QuickControl::Kind::Stepper:
                control.insert("kind", "stepper");
                control.insert("value", quick.value);
                break;
            case QuickControl::Kind::Choice: {
                control.insert("kind", "quick_choice");
                control.insert("value", quick.selected);
                JSONArray choices;
                for (std::size_t i = 0; i < quick.options.size(); ++i) {
                    choices.append(JSONObject{{"value", static_cast<std::int64_t>(i)}, {"label", quick.options[i]}});
                }
                control.insert("choices", choices);
                break;
            }
            case QuickControl::Kind::Action:
                control.insert("kind", "quick_action");
                break;
        }
        controls.append(control);
    }
    append_menu_controls(controls, tile.id, tile.menu);
    return controls;
}

/** A form the person reaches in the window: the side panel's or an inspector section's. */
struct FormSurface
{
    std::string id;               /**< "side" or "inspector:<section>". */
    std::string title;            /**< Its heading. */
    bool shown = false;           /**< Whether the person sees it now. */
    SettingsForm* form = nullptr; /**< The form; nullptr for a section that shows a view without controls, e.g. a figure. */
};

/** @return The forms of the side panel and of the inspector's sections. */
std::vector<FormSurface> form_surfaces(WorkbenchShell& shell)
{
    std::vector<FormSurface> surfaces;
    if (RenderSurfaceClient* side = shell.side_panel_client(); side != nullptr) {
        surfaces.push_back(FormSurface{"side", shell.side_panel_title(), shell.side_panel_shown(), side->settings_form()});
    }
    for (const InspectorSection& section : shell.inspector_sections()) {
        if (section.client != nullptr) {
            surfaces.push_back(FormSurface{"inspector:" + section.id, section.title, shell.inspector_shown() && section.expanded, section.client->settings_form()});
        }
    }
    // The application's panels in the dock: files, sources, events, Help, a command's form
    for (const DockGroup& group : shell.dock().groups()) {
        for (const std::string& panel : group.panels) {
            if (panel == "step" || panel == "inspector") {
                continue;
            }
            if (RenderSurfaceClient* client = shell.panel_client(panel)) {
                surfaces.push_back(FormSurface{"panel:" + panel, shell.panel_title(panel), shell.panel_shown(panel), client->settings_form()});
            }
        }
    }
    // The options of the active tool in the context bar
    if (const ToolDescription* tool = shell.tools().find(shell.tools().active())) {
        if (SettingsForm* options = shell.tools().options(tool->id); options != nullptr && !options->fields().empty()) {
            surfaces.push_back(FormSurface{"context", tool->label, true, options});
        }
    }
    return surfaces;
}

/** @return The value of @p json for a field, as its editor hands it to the form; none if it does not fit. */
std::optional<SettingValue> setting_of_json(const SettingField& field, const JSONValue& json)
{
    switch (field.kind) {
        case SettingField::Kind::Bool:
            return json.is_bool() ? std::optional<SettingValue>(json.to_bool()) : std::nullopt;
        case SettingField::Kind::Int:
            return json.is_number() ? std::optional<SettingValue>(static_cast<int>(std::lround(json.to_double()))) : std::nullopt;
        case SettingField::Kind::Double:
            return json.is_number() ? std::optional<SettingValue>(json.to_double()) : std::nullopt;
        case SettingField::Kind::Choice:
        case SettingField::Kind::Text:
        case SettingField::Kind::Path:
        case SettingField::Kind::Directory:
        case SettingField::Kind::Color:
            return json.is_string() ? std::optional<SettingValue>(json.to_std_string()) : std::nullopt;
        case SettingField::Kind::Action:
        case SettingField::Kind::Custom:
        case SettingField::Kind::Info:
            return std::nullopt;
    }
    return std::nullopt;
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
    m_toolsListener = m_window.window_layout().shell().tools().subscribe([this]() { register_tool_commands(); });
    register_tool_commands();
    m_panelsListener = m_window.window_layout().shell().subscribe_panels([this]() { register_panel_commands(); });
    register_panel_commands();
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
    m_toolsListener = m_window.window_layout().shell().tools().subscribe([this]() { register_tool_commands(); });
    register_tool_commands();
    m_panelsListener = m_window.window_layout().shell().subscribe_panels([this]() { register_panel_commands(); });
    register_panel_commands();
}

//=============================================================================================================

WindowEndpoint::~WindowEndpoint()
{
    close();
    m_window.window_layout().shell().tools().unsubscribe(m_toolsListener);
    m_window.window_layout().shell().unsubscribe_panels(m_panelsListener);
    if (!m_ownRegistry) {
        for (const char* id : kIds) {
            m_registry.remove(id);
        }
        for (const std::string& id : m_toolCommands) {
            m_registry.remove(id);
        }
        for (const std::string& id : m_panelCommands) {
            m_registry.remove(id);
        }
    }
}

//=============================================================================================================

void WindowEndpoint::register_panel_commands()
{
    // A command per panel of the dock, in View › Panels with Ctrl+1 to Ctrl+9 in the dock's order
    const WorkbenchShell& shell = m_window.window_layout().shell();
    std::vector<std::pair<std::string, std::string>> panels;
    for (const DockGroup& group : shell.dock().groups()) {
        for (const std::string& panel : group.panels) {
            const std::string label = panel == "step" ? std::string("Step Panel") : panel == "command" ? std::string()
                                                                                                       : shell.panel_title(panel);
            if (!label.empty() && std::ranges::find(panels, panel, &std::pair<std::string, std::string>::first) == panels.end()) {
                panels.emplace_back(panel, label);
            }
        }
    }
    std::string signature;
    for (const auto& [panel, label] : panels) {
        signature += panel + "|" + label + ";";
    }
    if (signature == m_panelSignature) {
        return;
    }
    m_panelSignature = signature;
    for (const std::string& id : m_panelCommands) {
        m_registry.remove(id);
    }
    m_panelCommands.clear();
    std::vector<CommandEntry> entries;
    int number = 1;
    for (const auto& [panel, label] : panels) {
        CommandEntry entry{
            .id = "dock.show." + panel,
            .label = label,
            .group = "Panels",
            .menu_path = "View/Panels/" + label,
            .description = std::format("Shows the panel {} in the dock at the right, in front of its group; the same as ui.dock.show.", label),
            .kind = CommandKind::Instant,
            .params = object_schema(JSONObject()),
            .result = result_schema("{\"panel\", \"shown\", \"reason\" (why nothing shows)}"),
            .ui_hints = JSONObject{{"palette", true}},
            .effects = EffectConfigure,
            .examples = {JSONObject()},
            .source = "application",
            .handler = [this, id = panel](const JSONObject&) -> CommandOutcome {
                return on_window([this, id]() -> CommandOutcome {
                    WorkbenchShell& dock = m_window.window_layout().shell();
                    // The step's panel in a step without one: nothing to show, which the result says
                    if (!dock.show_panel(id)) {
                        return JSONValue(JSONObject{{"panel", id}, {"shown", false}, {"reason", "the step shows no panel"}});
                    }
                    return JSONValue(JSONObject{{"panel", id}, {"shown", dock.panel_shown(id)}});
                });
            },
        };
        if (number <= 9) {
            entry.default_shortcut = std::format("Ctrl+{}", number++);
        }
        entries.push_back(std::move(entry));
        m_panelCommands.push_back("dock.show." + panel);
    }
    if (const EngineExpected<void> added = m_registry.add_all(std::move(entries)); !added) {
        std::fputs(std::format("{}: the panels' commands clash with the registry: {}\n", m_application, added.error().message).c_str(), stderr);
    }
}

//=============================================================================================================

void WindowEndpoint::register_tool_commands()
{
    // The listener hears every option too: the commands change only with the tools
    const ToolRegistry& tools = m_window.window_layout().shell().tools();
    std::string signature;
    for (const ToolDescription& tool : tools.tools()) {
        signature += tool.id + "|" + tool.label + "|" + tool.help + "|" + std::to_string(static_cast<std::uint32_t>(tool.key));
        // Its options, which the example of ui.tool.options names
        if (const SettingsForm* options = tools.options(tool.id)) {
            for (const SettingField& field : options->fields()) {
                signature += "|" + field.key;
            }
        }
        signature += ";";
    }
    if (signature == m_toolSignature && m_toolSignatureSet) {
        return;
    }
    m_toolSignature = signature;
    m_toolSignatureSet = true;
    for (const std::string& id : m_toolCommands) {
        m_registry.remove(id);
    }
    m_toolCommands.clear();
    std::vector<CommandEntry> entries;
    for (const ToolDescription& tool : tools.tools()) {
        const std::string key = tool.key != 0 ? std::string(1, static_cast<char>(tool.key)) : std::string();
        entries.push_back(CommandEntry{
            .id = "tool." + tool.id,
            .label = tool.label,
            .group = "Tools",
            .menu_path = "View/Tools/" + tool.label,
            .description = tool.help + (key.empty() ? std::string() : std::format(" Chosen with the key {}.", key)) + " The same as ui.tool.select.",
            .kind = CommandKind::Instant,
            .params = object_schema(JSONObject()),
            .result = result_schema("{\"active\"}"),
            .ui_hints = JSONObject{{"palette", true}},
            .effects = EffectConfigure,
            .examples = {JSONObject()},
            .source = "application",
            .handler = [this, id = tool.id](const JSONObject&) -> CommandOutcome {
                return on_window([this, id]() -> CommandOutcome {
                    // Not through the shell's trigger, which reports the tool's command to the window and so back here
                    ToolRegistry& registry = m_window.window_layout().shell().tools();
                    registry.activate(id);
                    return JSONValue(JSONObject{{"active", registry.active()}});
                });
            },
        });
        m_toolCommands.push_back("tool." + tool.id);
    }
    if (const EngineExpected<void> added = m_registry.add_all(std::move(entries)); !added) {
        std::fputs(std::format("{}: the tools' commands clash with the registry: {}\n", m_application, added.error().message).c_str(), stderr);
    }
    adapt_tool_commands();
}

//=============================================================================================================

void WindowEndpoint::adapt_tool_commands()
{
    // ui.tool.select, .options, .readout and .apply only where there are tools, with examples of this window's tools
    // and their options (which an application may add after the tools)
    const ToolRegistry& tools = m_window.window_layout().shell().tools();
    if (tools.tools().empty()) {
        for (const CommandEntry& entry : m_toolEntries) {
            m_registry.remove(entry.id);
        }
        return;
    }
    const ToolDescription& first = tools.tools().front();
    std::optional<JSONObject> option;
    for (const ToolDescription& tool : tools.tools()) {
        const SettingsForm* form = tools.options(tool.id);
        if (form == nullptr) {
            continue;
        }
        for (const SettingField& field : form->fields()) {
            const std::optional<SettingValue> value = form->value(field.key);
            if (!option && !field.hidden && field.kind != SettingField::Kind::Action && value && form->is_enabled(field.key) && form->is_visible(field.key)) {
                option = JSONObject{{"tool", tool.id}, {"values", JSONObject{{field.key, setting_json(*value)}}}};
            }
        }
    }
    for (CommandEntry entry : m_toolEntries) {
        if (const auto own = m_ownExamples.find(entry.id); own != m_ownExamples.end()) {
            entry.examples = own->second;
        } else if (entry.id == "ui.tool.select") {
            entry.examples = {JSONObject{{"tool", first.id}}};
        } else if (entry.id == "ui.tool.options" && option) {
            entry.examples = {*option};
        } else if (entry.id == "ui.tool.readout") {
            entry.examples = {JSONObject{}};
        }
        static_cast<void>(m_registry.add(std::move(entry), true));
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
    // What agents may do: the policy and the consent switch, and the grant the operator remembered for the application
    const std::string program = m_grantProgram.empty() ? m_application : m_grantProgram;
    const AgentGrant grant = read_agent_grant(user_settings_file(), policy_files(), program);
    options.refused = grant.refused;
    options.remembered = grant.remembered;
    auto started = ControlServer::start(m_registry, std::move(options));
    if (!started) {
        return std::unexpected(started.error());
    }
    m_server = std::move(*started);
    if (!m_examplesAdapted) {
        // A window no application adapts the examples of, e.g. MNE Scan's drawn for its service
        set_control_examples();
    }
    m_server->set_remember_listener([program](bool always) {
        if (Expected<void> written = write_remembered_grant(user_settings_file(), program, always); !written) {
            Log::warning("the grant of agents cannot be remembered: {}", written.error().what());
        }
    });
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

void WindowEndpoint::set_example_tile(const std::string& tile)
{
    m_exampleTile = tile;
    const std::vector<std::pair<const char*, std::vector<JSONObject>>> examples{
        {"ui.inspect", {JSONObject{}, JSONObject{{"tile", tile}}}},
        {"ui.screenshot", {JSONObject{{"tile", tile}, {"width", 800}, {"height", 600}}}},
        {"ui.tiles.hide", {JSONObject{{"tile", tile}}}},
        {"ui.tiles.show", {JSONObject{{"tile", tile}}}},
        {"ui.tiles.undock", {JSONObject{{"tile", tile}}}},
        {"ui.tiles.dock", {JSONObject{{"tile", tile}}}},
        {"ui.controls.list", {JSONObject{}, JSONObject{{"surface", "tile:" + tile}}}},
        {"ui.layout.tabs", {JSONObject{}, JSONObject{{"tile", tile}}}},
        // Behind itself: nothing moves, as dragging a tab onto its own stack; the tile is one every step shows
        {"ui.layout.move", {JSONObject{{"tile", tile}, {"target", tile}, {"side", "center"}}}}};
    for (const auto& [id, list] : examples) {
        if (std::optional<CommandEntry> entry = m_registry.find(id)) {
            entry->examples = list;
            static_cast<void>(m_registry.add(std::move(*entry), true));
        }
    }
    set_control_examples();
}

//=============================================================================================================

void WindowEndpoint::set_control_examples()
{
    // A window no application named a tile of (set_example_tile()): moving a view behind itself, which every window can
    if (m_exampleTile.empty()) {
        TileWorkspace& workspace = m_window.workspace();
        for (const std::string& id : workspace.tile_ids()) {
            if (!workspace.is_hidden(id)) {
                set_examples("ui.layout.move", {JSONObject{{"tile", id}, {"target", id}, {"side", "center"}}});
                set_examples("ui.layout.tabs", {JSONObject{}, JSONObject{{"tile", id}}});
                break;
            }
        }
    }
    adapt_tool_commands();
    // A control every window has: its first rail entry, else its first workflow step
    const WorkbenchShell& shell = m_window.window_layout().shell();
    if (!shell.rail_entries().empty()) {
        set_examples("ui.controls.set", {JSONObject{{"surface", "rail"}, {"control", "rail." + shell.rail_entries().front().id}}});
    } else if (!shell.steps().empty()) {
        set_examples("ui.controls.set", {JSONObject{{"surface", "steps"}, {"control", "step." + shell.steps().front().id}}});
    }
}

//=============================================================================================================

void WindowEndpoint::set_grant_program(std::string program)
{
    m_grantProgram = std::move(program);
}

//=============================================================================================================

void WindowEndpoint::set_examples(const std::string& id, std::vector<JSONObject> examples)
{
    m_examplesAdapted = true;
    m_ownExamples.insert_or_assign(id, examples);
    if (std::optional<CommandEntry> entry = m_registry.find(id)) {
        entry->examples = std::move(examples);
        static_cast<void>(m_registry.add(std::move(*entry), true));
    }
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
            if (command.starts_with("dialog.") && command.ends_with(".launcher.ubm")) {
                return std::unexpected(CommandError{"forbidden", "Only the person at the window can review a model licence.", "Use the licence dialog in MNE Launcher."});
            }
            // An agent runs what the grant lets it run, also through the window: a registry command by its effects;
            // the dialogs and the badge by which the person grants or revokes are theirs alone
            if (const std::optional<ControlCaller> caller = ControlServer::calling_client(); caller && caller->client.kind == ControlClientKind::Agent) {
                std::uint32_t effects = EffectConfigure;
                if (consent_trigger(command)) {
                    effects = EffectConsent;
                } else if (const std::optional<CommandEntry> entry = m_registry.find(command)) {
                    effects = entry->effects;
                } else if (const CommandOutcome known = on_window([this, command]() -> CommandOutcome {
                               // Asked on the window's thread, which owns what the window knows of the service
                               const std::optional<std::uint32_t> own = m_window.command_effects(command);
                               if (!own) {
                                   return JSONValue(nullptr);
                               }
                               return JSONValue(static_cast<std::int64_t>(*own));
                           });
                           known && known->is_number()) {
                    effects = static_cast<std::uint32_t>(known->to_integer(EffectConfigure));
                }
                if (std::optional<CommandError> refused = agent_refusal(command, effects, caller->grant)) {
                    return std::unexpected(*refused);
                }
            }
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
                if (!m_window.trigger(command)) {
                    return std::unexpected(CommandError{"unknown_command", std::format("the window has no command '{}'", command),
                                                        "ui.commands lists the commands of the window and ui.menus those of its menus"});
                }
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
        .description = "The commands ui.invoke runs: the entries of the window's palette and the entries of its menus that are no registry command "
                       "(e.g. View > Tiles), with labels, groups (a menu entry's menu path) and shortcuts.",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject()),
        .result = result_schema("{\"commands\": [{\"id\", \"label\", \"group\", \"shortcut\", \"enabled\"}]}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            return on_window([this]() -> CommandOutcome {
                JSONArray list;
                std::set<std::string> listed;
                for (const PaletteEntry& entry : m_window.palette_entries()) {
                    list.append(JSONObject{{"id", entry.id}, {"label", entry.label}, {"group", entry.group}, {"shortcut", entry.shortcut}, {"enabled", entry.enabled}});
                    listed.insert(entry.id);
                }
                // What a person reaches in the menus only (e.g. View > Tiles > <tile>) an agent runs with ui.invoke as well
                const std::function<void(const std::vector<MenuItemDescription>&, const std::string&)> add_menu = [&](const std::vector<MenuItemDescription>& items, const std::string& path) {
                    for (const MenuItemDescription& item : items) {
                        if (item.separator) {
                            continue;
                        }
                        const std::string here = path.empty() ? item.label : path + "/" + item.label;
                        if (!item.children.empty()) {
                            add_menu(item.children, here);
                        } else if (!item.id.empty() && !listed.contains(item.id) && !m_registry.find(item.id)) {
                            list.append(JSONObject{{"id", item.id}, {"label", item.label}, {"group", path}, {"shortcut", item.shortcut}, {"enabled", item.enabled}});
                            listed.insert(item.id);
                        }
                    }
                };
                add_menu(m_window.menus(), {});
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
        .menu_path = "Window/Reset Layout",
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
    // Window › Arrange: every view of the layout in tabs, columns, rows, a grid or windows of their own
    const auto layout_result = [this]() {
        WindowLayout& layout = m_window.window_layout();
        return JSONValue(JSONObject{{"step", layout.step()}, {"layout", JSONDocument::from_json(layout.shell().workspace().layout().to_json()).object()}});
    };
    entries.push_back(CommandEntry{
        .id = "ui.layout.tabs",
        .label = "Consolidate All to Tabs",
        .group = "Layout",
        .menu_path = "Window/Arrange/Consolidate All to Tabs",
        .description = "Gathers every view of the layout as tabs into one stack: the stack of the given tile, else of the focused one; the tile shown keeps the "
                       "focus. Hidden and undocked views stay where they are. Undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"tile", JSONObject{{"type", "string"}, {"description", "A tile of the stack that takes the others; empty for the focused tile."}}}}),
        .result = result_schema("{\"step\", \"layout\"}"),
        .ui_hints = JSONObject{{"palette", true}},
        .effects = EffectConfigure,
        .examples = {JSONObject{}, JSONObject{{"tile", "raw"}}},
        .handler = [this, layout_result](const JSONObject& params) -> CommandOutcome {
            const std::string tile = params["tile"].to_std_string();
            return on_window([this, tile, layout_result]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                if (!tile.empty()) {
                    if (const std::optional<CommandError> error = tile_error(layout.shell().workspace(), tile)) {
                        return std::unexpected(*error);
                    }
                }
                layout.consolidate(tile);
                return layout_result();
            });
        },
    });
    for (const auto& [id, label, grid, description] :
         {std::tuple{"ui.layout.columns", "Tile All in Columns", TileGrid::Columns, "side by side, of equal width"},
          std::tuple{"ui.layout.rows", "Tile All in Rows", TileGrid::Rows, "one above the other, of equal height"},
          std::tuple{"ui.layout.grid", "Tile All in a Grid", TileGrid::Grid, "in a grid of rows of ceil(sqrt(n)) views"}}) {
        entries.push_back(CommandEntry{
            .id = id,
            .label = label,
            .group = "Layout",
            .menu_path = std::string("Window/Arrange/") + label,
            .description = std::format("Places every view of the layout in a stack of its own, {}, in tab order. Hidden and undocked views stay where they are. "
                                       "Undoable.",
                                       description),
            .kind = CommandKind::Instant,
            .params = object_schema(JSONObject()),
            .result = result_schema("{\"step\", \"layout\"}"),
            .ui_hints = JSONObject{{"palette", true}},
            .effects = EffectConfigure,
            .handler = [this, layout_result, grid](const JSONObject&) -> CommandOutcome {
                return on_window([this, layout_result, grid]() -> CommandOutcome {
                    m_window.window_layout().tile_all(grid);
                    return layout_result();
                });
            },
        });
    }
    entries.push_back(CommandEntry{
        .id = "ui.layout.float",
        .label = "Float All in Windows",
        .group = "Layout",
        .menu_path = "Window/Arrange/Float All in Windows",
        .description = "Undocks every view of the layout into a window of its own, e.g. to spread them over several screens; closing a window docks its view "
                       "again. Needs a window (the Qt or SDL host). One undoable change.",
        .kind = CommandKind::Instant,
        .params = object_schema(JSONObject()),
        .result = result_schema("{\"undocked\": [tiles], \"step\"}"),
        .ui_hints = JSONObject{{"palette", true}},
        .effects = EffectConfigure,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            return on_window([this]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                if (!layout.can_undock()) {
                    return std::unexpected(CommandError{"no_window_support", "this window cannot open windows of its own (headless)",
                                                        "run the application with a window (--backend qt or sdl)"});
                }
                return JSONValue(JSONObject{{"undocked", JSONArray::from_string_list(layout.float_all())}, {"step", layout.step()}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.layout.dock",
        .label = "Dock All",
        .group = "Layout",
        .menu_path = "Window/Arrange/Dock All",
        .description = "Docks every undocked view back where it was. One undoable change.",
        .kind = CommandKind::Instant,
        .params = object_schema(JSONObject()),
        .result = result_schema("{\"docked\": [tiles], \"step\"}"),
        .ui_hints = JSONObject{{"palette", true}},
        .effects = EffectConfigure,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            return on_window([this]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                return JSONValue(JSONObject{{"docked", JSONArray::from_string_list(layout.dock_all())}, {"step", layout.step()}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.layout.move",
        .label = "Move a view",
        .group = "Layout",
        .description = "Moves a view as dragging its tab does: beside another view (\"left\", \"right\", \"top\", \"bottom\"), splitting its place, or "
                       "behind it as a tab (\"center\", at the tab position \"index\"); a view moved beside a tab of its own stack splits off. Undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"tile", JSONObject{{"type", "string"}, {"description", "The view to move (ui.tiles.list)."}}},
                                           {"target", JSONObject{{"type", "string"}, {"description", "The view it goes beside or behind."}}},
                                           {"side", JSONObject{{"type", "string"}, {"enum", JSONArray{"left", "right", "top", "bottom", "center"}}, {"default", "center"}}},
                                           {"index", JSONObject{{"type", "integer"}, {"minimum", -1}, {"default", -1}, {"description", "For \"center\": the tab position, -1 for the end."}}}},
                                {"tile", "target"}),
        .result = result_schema("{\"tile\", \"changed\", \"step\", \"layout\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"tile", "evoked"}, {"target", "raw"}, {"side", "right"}}, JSONObject{{"tile", "psd"}, {"target", "raw"}, {"side", "center"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string tile = params["tile"].to_std_string();
            const std::string target = params["target"].to_std_string();
            const std::optional<DockSide> requestedSide = dock_side_of(params["side"].to_string("center"));
            const int index = params["index"].to_int(-1);
            if (!requestedSide) {
                return std::unexpected(CommandError{"invalid_params", std::format("no side '{}'", params["side"].to_string()), "left, right, top, bottom or center"});
            }
            return on_window([this, tile, target, side = *requestedSide, index]() -> CommandOutcome {
                WindowLayout& layout = m_window.window_layout();
                const TileWorkspace& workspace = layout.shell().workspace();
                for (const std::string& id : {tile, target}) {
                    if (const std::optional<CommandError> error = tile_error(workspace, id)) {
                        return std::unexpected(*error);
                    }
                    if (workspace.is_hidden(id)) {
                        return std::unexpected(CommandError{"hidden", std::format("the tile '{}' is hidden in this step", id), "show it first: ui.tiles.show"});
                    }
                }
                const bool changed = layout.move(tile, target, side, index);
                return JSONValue(JSONObject{{"tile", tile},
                                            {"changed", changed},
                                            {"step", layout.step()},
                                            {"layout", JSONDocument::from_json(workspace.layout().to_json()).object()}});
            });
        },
    });
    for (const auto& [id, label, shortcut, step] : {std::tuple{"ui.layout.next", "Next View", kNextView, 1}, std::tuple{"ui.layout.previous", "Previous View", kPreviousView, -1}}) {
        entries.push_back(CommandEntry{
            .id = id,
            .label = label,
            .group = "Layout",
            .menu_path = std::string("Window/") + label,
            .default_shortcut = std::string(shortcut),
            .description = step > 0 ? "Gives the focus to the next view in tab order - every tab of a stack in turn - and shows it."
                                    : "Gives the focus to the previous view in tab order and shows it.",
            .kind = CommandKind::Instant,
            .params = object_schema(JSONObject()),
            .result = result_schema("{\"tile\"}"),
            .ui_hints = JSONObject{{"palette", true}},
            .effects = EffectConfigure,
            .handler = [this, step](const JSONObject&) -> CommandOutcome {
                return on_window([this, step]() -> CommandOutcome { return JSONValue(JSONObject{{"tile", m_window.window_layout().shell().workspace().cycle_focus(step)}}); });
            },
        });
    }
    // Zoom In, Zoom Out and Fit of the focused view in any tool, as in an image editor
    for (const auto& [id, label, shortcut, action, description] :
         {std::tuple{"view.zoom_in", "Zoom In", "Ctrl+=", "in", "Zooms the focused view in: half the time of traces, about the middle."},
          std::tuple{"view.zoom_out", "Zoom Out", "Ctrl+-", "out", "Zooms the focused view out: twice the time of traces, about the middle."},
          std::tuple{"view.zoom_fit", "Fit", "Ctrl+0", "fit", "Shows the focused view as it first was: for traces their first time, as many channels as fit and the amplitudes of "
                                                              "their scales."}}) {
        entries.push_back(CommandEntry{
            .id = id,
            .label = label,
            .group = "View",
            .menu_path = std::string("View/") + label,
            .default_shortcut = shortcut,
            .description = std::string(description) + " Back of the Zoom tool returns; ui.tool.apply with the Zoom tool sets the time, channels and amplitude.",
            .kind = CommandKind::Instant,
            .params = object_schema(JSONObject()),
            .result = result_schema("{\"tile\", \"view\"}"),
            .ui_hints = JSONObject{{"palette", true}},
            .effects = EffectConfigure,
            .examples = {JSONObject()},
            .handler = [this, action](const JSONObject&) -> CommandOutcome {
                return on_window([this, action]() -> CommandOutcome {
                    WorkbenchShell& shell = m_window.window_layout().shell();
                    const std::string focused = shell.workspace().layout().focused_tile();
                    const WorkbenchTile* tile = shell.workspace().tile(focused);
                    if (tile == nullptr || tile->tools == nullptr || !tile->tools->tool_action("zoom", action)) {
                        return std::unexpected(CommandError{"not_zoomable", std::format("{} does not zoom this way", tile != nullptr ? tile->title : std::string("No view")),
                                                            "focus a view of traces (ui.tiles.show); the wheel zooms the 3-D views"});
                    }
                    JSONObject result{{"tile", focused}};
                    for (const ToolReadout& value : tile->tools->tool_readout()) {
                        if (value.label == "View") {
                            result.insert("view", value.value);
                        }
                    }
                    return JSONValue(result);
                });
            },
        });
    }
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
            const auto requestedMode = inspector_mode_from_name(params["mode"].to_string());
            if (!requestedMode) {
                return std::unexpected(CommandError{"invalid_params", std::format("no inspector mode '{}'", params["mode"].to_string()), "automatic, always or hidden"});
            }
            return on_window([this, mode = *requestedMode]() -> CommandOutcome {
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
        .menu_path = "View/Inspector",
        .default_shortcut = std::string(WorkbenchShell::inspector_shortcut),
        .description = "Closes the inspector in the dock at the right or opens it again, as its shortcut does; with \"shown\" sets it. Closed, it stays "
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
        .label = "Toggle step panel",
        .group = "Layout",
        .menu_path = "View/Step Panel",
        .default_shortcut = std::string(WorkbenchShell::side_panel_shortcut),
        .description = "Hides the panel of the step in the dock at the right or shows it again, as a click on the current step does; with \"shown\" sets "
                       "it. The step keeps it so. Undoable.",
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
                    return std::unexpected(CommandError{"no_side_panel", "the step has no panel",
                                                        "the steps with settings have one (ui.controls.list: steps); ui.dock.list lists the panels"});
                }
                return JSONValue(JSONObject{{"shown", shell.side_panel_shown()}, {"title", shell.side_panel_title()}});
            });
        },
    });
    // The dock at the right: every panel as a tab of a group, the groups stacked; arranged as the person drags them
    const auto dock_json = [this]() {
        const WorkbenchShell& shell = m_window.window_layout().shell();
        JSONArray groups;
        int index = 0;
        const std::vector<std::string> there = shell.dock_panels();
        for (const DockGroup& group : shell.dock().groups()) {
            JSONArray panels;
            for (const std::string& panel : group.panels) {
                const std::string panelTitle = shell.panel_title(panel);
                if (panelTitle.empty()) {
                    continue;
                }
                panels.append(JSONObject{{"id", panel}, {"title", panelTitle}, {"available", std::ranges::find(there, panel) != there.end()}, {"shown", shell.panel_shown(panel)}});
            }
            groups.append(JSONObject{{"index", index++}, {"panels", panels}, {"active", group.active}, {"collapsed", group.collapsed}, {"weight", group.weight}});
        }
        JSONArray shown;
        for (const std::string& panel : shell.dock_panels()) {
            if (shell.panel_shown(panel)) {
                shown.append(panel);
            }
        }
        return JSONValue(JSONObject{{"groups", groups}, {"width", shell.dock().width()}, {"collapsed", shell.dock().strip()}, {"shown", shown}});
    };
    const auto panel_param = JSONObject{{"type", "string"}, {"description", "A panel: \"step\", \"inspector\" or one of the application's (ui.dock.list)."}};
    const auto group_param = JSONObject{{"type", "integer"}, {"minimum", 0}, {"description", "A group, from the top (ui.dock.list)."}};
    const auto unknown_panel = [this](const std::string& panel) -> std::optional<CommandError> {
        if (m_window.window_layout().shell().panel_title(panel).empty()) {
            return CommandError{"unknown_panel", std::format("the window has no panel '{}'", panel), "ui.dock.list lists the panels"};
        }
        return std::nullopt;
    };
    entries.push_back(CommandEntry{
        .id = "ui.dock.list",
        .label = "List the panels",
        .group = "Layout",
        .description = "The dock at the right: its groups from the top, each with its panels in tab order (whether each is there now, e.g. the step's only "
                       "with a panel, and shown), the panel in front, whether it is collapsed and its share of the height; the dock's width and whether it is "
                       "collapsed to the strip of the panels' icons.",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject()),
        .result = result_schema("{\"groups\", \"width\", \"collapsed\", \"shown\"}"),
        .effects = EffectObserve,
        .examples = {JSONObject()},
        .handler = [this, dock_json](const JSONObject&) -> CommandOutcome { return on_window([dock_json]() -> CommandOutcome { return dock_json(); }); },
    });
    entries.push_back(CommandEntry{
        .id = "ui.dock.show",
        .label = "Show a panel",
        .group = "Layout",
        .description = "Shows a panel as a click on its tab does: in front of its group, the group open, the dock open; the step's panel and the inspector "
                       "open if they were closed.",
        .kind = CommandKind::Instant,
        .params = object_schema(JSONObject{{"panel", panel_param}}, {"panel"}),
        .result = result_schema("ui.dock.list"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"panel", "inspector"}}},
        .handler = [this, dock_json, unknown_panel](const JSONObject& params) -> CommandOutcome {
            const std::string panel = params["panel"].to_std_string();
            return on_window([this, panel, dock_json, unknown_panel]() -> CommandOutcome {
                if (const std::optional<CommandError> error = unknown_panel(panel)) {
                    return std::unexpected(*error);
                }
                if (!m_window.window_layout().shell().show_panel(panel)) {
                    return std::unexpected(CommandError{"no_panel", std::format("'{}' has nothing to show now", panel), "the step's panel comes with a step that has settings"});
                }
                return dock_json();
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.dock.close",
        .label = "Close a panel",
        .group = "Layout",
        .description = "Closes a panel as its tab's close button does; the step's panel and the inspector hide until shown again (ui.dock.show), the "
                       "panels of the rail stay in the dock.",
        .kind = CommandKind::Instant,
        .params = object_schema(JSONObject{{"panel", panel_param}}, {"panel"}),
        .result = result_schema("ui.dock.list"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"panel", "inspector"}}},
        .handler = [this, dock_json, unknown_panel](const JSONObject& params) -> CommandOutcome {
            const std::string panel = params["panel"].to_std_string();
            return on_window([this, panel, dock_json, unknown_panel]() -> CommandOutcome {
                if (const std::optional<CommandError> error = unknown_panel(panel)) {
                    return std::unexpected(*error);
                }
                static_cast<void>(m_window.trigger("dock.close." + panel));
                return dock_json();
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.dock.move",
        .label = "Move a panel",
        .group = "Layout",
        .description = "Moves a panel as dragging its tab does: into a group at a tab position (\"index\", -1 for the last), or into a group of its own "
                       "above the group (\"own_group\"; the number of groups for the bottom). Undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"panel", panel_param},
                                           {"group", group_param},
                                           {"index", JSONObject{{"type", "integer"}, {"minimum", -1}, {"default", -1}}},
                                           {"own_group", JSONObject{{"type", "boolean"}, {"default", false}}}},
                                {"panel", "group"}),
        .result = result_schema("ui.dock.list"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"panel", "inspector"}, {"group", 0}}, JSONObject{{"panel", "step"}, {"group", 2}, {"own_group", true}}},
        .handler = [this, dock_json, unknown_panel](const JSONObject& params) -> CommandOutcome {
            const std::string panel = params["panel"].to_std_string();
            const int group = params["group"].to_int(0);
            const int index = params["index"].to_int(-1);
            const bool own = params["own_group"].to_bool(false);
            return on_window([this, panel, group, index, own, dock_json, unknown_panel]() -> CommandOutcome {
                if (const std::optional<CommandError> error = unknown_panel(panel)) {
                    return std::unexpected(*error);
                }
                m_window.window_layout().shell().arrange_dock([&](PanelDock& dock) { return dock.move(panel, group, index, own); });
                return dock_json();
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.dock.collapse",
        .label = "Collapse a group of panels",
        .group = "Layout",
        .description = "Collapses a group of the dock to its tabs or opens it, as its button does; left out, \"collapsed\" toggles it. Undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"group", group_param}, {"collapsed", JSONObject{{"type", "boolean"}, {"description", "Left out to toggle."}}}}, {"group"}),
        .result = result_schema("ui.dock.list"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"group", 1}, {"collapsed", true}}},
        .handler = [this, dock_json](const JSONObject& params) -> CommandOutcome {
            const int group = params["group"].to_int(-1);
            const bool toggle = !params["collapsed"].is_bool();
            const bool wanted = params["collapsed"].to_bool(false);
            return on_window([this, group, toggle, wanted, dock_json]() -> CommandOutcome {
                WorkbenchShell& shell = m_window.window_layout().shell();
                if (group < 0 || group >= static_cast<int>(shell.dock().groups().size())) {
                    return std::unexpected(CommandError{"unknown_group", std::format("the dock has no group {}", group), "ui.dock.list lists its groups"});
                }
                const bool collapsed = toggle ? !shell.dock().groups()[static_cast<std::size_t>(group)].collapsed : wanted;
                shell.arrange_dock([group, collapsed](PanelDock& dock) { return dock.set_collapsed(group, collapsed); });
                return dock_json();
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.dock.toggle",
        .label = "Collapse Panels",
        .group = "Layout",
        .menu_path = "View/Collapse Panels",
        .default_shortcut = std::string(WorkbenchShell::dock_shortcut),
        .description = "Collapses the dock to the strip of its panels' icons, which leaves the views the room, or opens it again, as the toggle in the "
                       "title bar does; with \"collapsed\" sets it. Undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"collapsed", JSONObject{{"type", "boolean"}, {"description", "Left out to toggle."}}}}),
        .result = result_schema("ui.dock.list"),
        .ui_hints = JSONObject{{"palette", true}},
        .effects = EffectConfigure,
        .examples = {JSONObject(), JSONObject{{"collapsed", false}}},
        .handler = [this, dock_json](const JSONObject& params) -> CommandOutcome {
            const bool toggle = !params["collapsed"].is_bool();
            const bool wanted = params["collapsed"].to_bool(false);
            return on_window([this, toggle, wanted, dock_json]() -> CommandOutcome {
                WorkbenchShell& shell = m_window.window_layout().shell();
                const bool strip = toggle ? !shell.dock().strip() : wanted;
                shell.arrange_dock([strip](PanelDock& dock) { return dock.set_strip(strip); });
                return dock_json();
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.dock.resize",
        .label = "Resize the panels",
        .group = "Layout",
        .description = "Sets the width of the open dock (240 to 640) and the share of the height of a group, as dragging their edges does. Undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"width", JSONObject{{"type", "number"}, {"minimum", PanelDock::minimum_width}, {"maximum", PanelDock::maximum_width}}},
                                           {"group", group_param},
                                           {"weight", JSONObject{{"type", "number"}, {"minimum", 0.1}, {"maximum", 10.0}, {"description", "The group's share against the others' (1 each at first)."}}}}),
        .result = result_schema("ui.dock.list"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"width", 360.0}}, JSONObject{{"group", 0}, {"weight", 2.0}}},
        .handler = [this, dock_json](const JSONObject& params) -> CommandOutcome {
            const double width = params["width"].to_double(0.0);
            const int group = params["group"].to_int(-1);
            const double weight = params["weight"].to_double(0.0);
            return on_window([this, width, group, weight, dock_json]() -> CommandOutcome {
                WorkbenchShell& shell = m_window.window_layout().shell();
                if (weight > 0.0 && (group < 0 || group >= static_cast<int>(shell.dock().groups().size()))) {
                    return std::unexpected(CommandError{"unknown_group", std::format("the dock has no group {}", group), "ui.dock.list lists its groups"});
                }
                shell.arrange_dock([&](PanelDock& dock) {
                    bool changed = width > 0.0 && dock.set_width(width);
                    changed = (weight > 0.0 && dock.set_weight(group, weight)) || changed;
                    return changed;
                });
                return dock_json();
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.dock.reset",
        .label = "Reset Panels",
        .group = "Layout",
        .menu_path = "Window/Arrange/Reset Panels",
        .description = "Arranges the dock as the window first does: the step's panel with the application's panels above the inspector, open at its "
                       "first width. Undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject()),
        .result = result_schema("ui.dock.list"),
        .ui_hints = JSONObject{{"palette", true}},
        .effects = EffectConfigure,
        .examples = {JSONObject()},
        .handler = [this, dock_json](const JSONObject&) -> CommandOutcome {
            return on_window([this, dock_json]() -> CommandOutcome {
                static_cast<void>(m_window.trigger("dock.reset"));
                return dock_json();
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
    entries.push_back(CommandEntry{
        .id = "ui.controls.list",
        .label = "List controls",
        .group = "Window",
        .description = "Every control the person can use in the window: the forms of the side panel (\"side\") and of the inspector's sections "
                       "(\"inspector:<section>\", e.g. a view's layers, surfaces and colour map) with their fields, and per tile (\"tile:<id>\") its view "
                       "kinds, quick controls and overflow menu, where the person goes: the workflow steps (\"steps\") and the rail (\"rail\"), "
                       "the tools of the palette (\"tools\") and the options of the active one in the context bar (\"context\"). "
                       "Each control has its key, kind, label, group, value, range or choices, whether it is "
                       "enabled and visible and, while disabled, the reason the window shows for it. ui.controls.set changes one as the person does.",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject{{"surface", JSONObject{{"type", "string"}, {"description", "Only this surface (\"side\", \"inspector:<section>\", \"tile:<id>\"); empty for all."}}}}),
        .result = result_schema("{\"surfaces\": [{\"id\", \"kind\" (form|tile), \"title\", \"shown\", \"controls\": [{\"key\", \"kind\", \"label\", \"value\", "
                                "\"enabled\", \"visible\", \"reason\", ...}]}]}"),
        .effects = EffectObserve,
        .examples = {JSONObject{}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string only(params["surface"].to_string());
            return on_window([this, only]() -> CommandOutcome {
                JSONArray surfaces;
                WorkbenchShell& shell = m_window.window_layout().shell();
                // Where the person goes: the workflow steps of the top bar and the entries of the rail, each opening its side panel
                JSONArray steps;
                for (const WorkflowStep& step : shell.steps()) {
                    steps.append(JSONObject{{"key", "step." + step.id}, {"kind", "navigation"}, {"label", step.label}, {"enabled", step.state != WorkflowStep::State::Blocked}, {"visible", true}, {"value", step.state == WorkflowStep::State::Current}});
                }
                // The rail shows the tools and at its foot Help and the like; the panels of its other entries are tabs of the dock
                JSONArray rail;
                for (const RailEntry& entry : shell.rail_entries()) {
                    if (entry.bottom) {
                        rail.append(JSONObject{{"key", "rail." + entry.id}, {"kind", "navigation"}, {"label", entry.label}, {"enabled", true}, {"visible", true}, {"value", shell.panel_shown(entry.id)}});
                    }
                }
                // The tool palette: each tool, active or not; one that does not work in the focused view says why
                JSONArray tools;
                const std::string focused = shell.workspace().layout().focused_tile();
                for (const ToolDescription& tool : shell.tools().tools()) {
                    const std::string reason = shell.tool_unavailable(focused, tool.id);
                    JSONObject control{{"key", "tool." + tool.id}, {"kind", "tool"}, {"label", tool.label}, {"enabled", true}, {"visible", true}, {"value", tool.id == shell.tools().active()}};
                    if (!reason.empty()) {
                        control.insert("reason", reason);
                    }
                    tools.append(control);
                }
                // The tabs of the dock: every panel there now, shown or behind another tab
                JSONArray dock;
                for (const std::string& panel : shell.dock_panels()) {
                    dock.append(JSONObject{{"key", "dock.tab." + panel}, {"kind", "navigation"}, {"label", shell.panel_title(panel)}, {"enabled", true}, {"visible", true}, {"value", shell.panel_shown(panel)}});
                }
                for (const auto& [surfaceId, heading, listed] : {std::tuple<const char*, const char*, const JSONArray&>{"steps", "Workflow steps", steps},
                                                                 std::tuple<const char*, const char*, const JSONArray&>{"rail", "Rail", rail},
                                                                 std::tuple<const char*, const char*, const JSONArray&>{"tools", "Tools", tools},
                                                                 std::tuple<const char*, const char*, const JSONArray&>{"dock", "Panels", dock}}) {
                    if (!listed.empty() && (only.empty() || only == surfaceId)) {
                        surfaces.append(JSONObject{{"id", surfaceId}, {"kind", "navigation"}, {"title", heading}, {"shown", true}, {"controls", listed}});
                    }
                }
                for (const FormSurface& surface : form_surfaces(shell)) {
                    if (only.empty() || only == surface.id) {
                        surfaces.append(JSONObject{{"id", surface.id},
                                                   {"kind", surface.form != nullptr ? "form" : "view"},
                                                   {"title", surface.title},
                                                   {"shown", surface.shown},
                                                   {"controls", surface.form != nullptr ? form_controls(*surface.form) : JSONArray()}});
                    }
                }
                TileWorkspace& workspace = m_window.workspace();
                for (const std::string& id : workspace.tile_ids()) {
                    const WorkbenchTile* tile = workspace.tile(id);
                    if (tile == nullptr || (!only.empty() && only != "tile:" + id)) {
                        continue;
                    }
                    surfaces.append(JSONObject{{"id", "tile:" + id}, {"kind", "tile"}, {"title", tile->title}, {"shown", !workspace.is_hidden(id)}, {"controls", tile_controls(*tile)}});
                }
                if (!only.empty() && surfaces.empty()) {
                    return std::unexpected(CommandError{"unknown_surface", std::format("the window shows no controls '{}'", only), "ui.controls.list without a surface lists them"});
                }
                return JSONValue(JSONObject{{"surfaces", surfaces}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.controls.set",
        .label = "Use a control",
        .group = "Window",
        .description = "Uses a control of ui.controls.list as the person does: sets a field of a form (a bool, a number, a choice's value, a text) or "
                       "presses its button; on a tile toggles a quick control, steps it (\"inc\", \"dec\"), picks an option or view kind by index, "
                       "or chooses an overflow menu entry. A disabled control is refused with the reason the window shows.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"surface", JSONObject{{"type", "string"}, {"description", "The surface (ui.controls.list)."}}},
                                           {"control", JSONObject{{"type", "string"}, {"description", "The control's key (ui.controls.list)."}}},
                                           {"value", JSONObject{{"description", "The new value; for steppers \"inc\" or \"dec\", for options and view kinds the index; "
                                                                                "left out for buttons, toggles of tiles and menu entries."}}}},
                                {"surface", "control"}),
        .result = result_schema("{\"surface\", \"control\", \"value\"}: the control's value afterwards"),
        .effects = EffectConfigure,
        // A control every window has: its first workflow step or rail entry (set_example_tile() names this window's)
        .examples = {JSONObject{{"surface", "rail"}, {"control", "rail.settings"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string surface(params["surface"].to_string());
            const std::string key(params["control"].to_string());
            const JSONValue value = params["value"];
            // The person's decisions about what agents may do are never an agent's, also not through a form
            const std::optional<ControlCaller> caller = ControlServer::calling_client();
            const bool agent = caller && caller->client.kind == ControlClientKind::Agent;
            const AgentGrant grant = caller ? caller->grant : AgentGrant{};
            return on_window([this, surface, key, value, agent, grant]() -> CommandOutcome {
                if (surface == "steps" || surface == "rail" || surface == "tools" || surface == "dock") {
                    if (!key.starts_with(surface == "steps" ? "step." : surface == "rail" ? "rail."
                                             : surface == "dock"                          ? "dock.tab."
                                                                                          : "tool.")) {
                        return std::unexpected(CommandError{"unknown_control", std::format("'{}' has no control '{}'", surface, key), "ui.controls.list lists its controls"});
                    }
                    m_window.trigger(key);
                    return JSONValue(JSONObject{{"surface", surface}, {"control", key}});
                }
                if (surface.starts_with("tile:")) {
                    std::string region = key;
                    const WorkbenchTile* tile = m_window.workspace().tile(surface.substr(5));
                    if (tile != nullptr && key.ends_with(":kind")) {
                        region += ":" + std::to_string(value.to_int(0));
                    } else if (tile != nullptr && key.starts_with("qc:")) {
                        const auto quick = std::ranges::find(tile->quick_controls, key.substr(key.rfind(':') + 1), &QuickControl::id);
                        if (quick != tile->quick_controls.end() && quick->kind == QuickControl::Kind::Stepper) {
                            region += ":" + std::string(value.to_string("inc"));
                        } else if (quick != tile->quick_controls.end() && quick->kind == QuickControl::Kind::Choice) {
                            region += ":opt:" + std::to_string(value.to_int(0));
                        }
                    }
                    if (!m_window.workspace().use_control(region)) {
                        return std::unexpected(CommandError{"unknown_control", std::format("the tile has no enabled control '{}'", key), "ui.controls.list lists the controls of each tile"});
                    }
                    return JSONValue(JSONObject{{"surface", surface}, {"control", key}});
                }
                const std::vector<FormSurface> surfaces = form_surfaces(m_window.window_layout().shell());
                const auto found = std::ranges::find(surfaces, surface, &FormSurface::id);
                if (found == surfaces.end() || found->form == nullptr) {
                    return std::unexpected(CommandError{"unknown_surface", std::format("the window shows no form '{}'", surface), "ui.controls.list lists the surfaces"});
                }
                SettingsForm& form = *found->form;
                const SettingField* field = form.field(key);
                if (field == nullptr || field->hidden) {
                    return std::unexpected(CommandError{"unknown_control", std::format("'{}' has no control '{}'", surface, key), "ui.controls.list lists its controls"});
                }
                if (agent && field->consent) {
                    if (std::optional<CommandError> refused = agent_refusal(std::format("{} {}", surface, key), EffectConsent, grant)) {
                        return std::unexpected(*refused);
                    }
                }
                if (!form.is_visible(key) || !form.is_enabled(key)) {
                    const std::string reason = form.disabled_reason(key);
                    return std::unexpected(CommandError{"disabled", std::format("'{}' takes no input now{}", field->label, reason.empty() ? std::string() : ": " + reason),
                                                        reason.empty() ? std::string("ui.controls.list reports when it is enabled") : reason});
                }
                if (field->kind == SettingField::Kind::Action) {
                    form.trigger(key);
                    return JSONValue(JSONObject{{"surface", surface}, {"control", key}});
                }
                const std::optional<SettingValue> typed = setting_of_json(*field, value);
                if (!typed) {
                    return std::unexpected(CommandError{"invalid_value", std::format("'{}' ({}) takes no such value", field->label, field_kind_name(field->kind)),
                                                        "a bool, a number or a string as the control's kind needs (ui.controls.list)"});
                }
                form.set_value(key, *typed);
                const std::optional<SettingValue> now = form.value(key);
                return JSONValue(JSONObject{{"surface", surface}, {"control", key}, {"value", now ? setting_json(*now) : JSONValue()}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.wheel",
        .label = "Turn the wheel",
        .group = "Window",
        .description = "Turns the mouse wheel (or scrolls the trackpad) over a part of the window as the person does: the side panel (\"side\"), an "
                       "inspector section (\"inspector:<section>\"), a tile (\"tile:<id>\"), each at its centre, or a point (x, y). Negative notches "
                       "scroll down. Tells whether a view took the wheel, so scripts check what scrolls and what keeps its place.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"target", JSONObject{{"type", "string"}, {"description", "\"side\", \"inspector\" (over a heading), \"inspector:<section>\" or \"tile:<id>\"; empty for x and y."}}},
                                           {"x", JSONObject{{"type", "number"}, {"description", "Horizontal position in the window, logical units."}}},
                                           {"y", JSONObject{{"type", "number"}, {"description", "Vertical position in the window, logical units."}}},
                                           {"notches", JSONObject{{"type", "number"}, {"minimum", -20}, {"maximum", 20}, {"default", -1}, {"description", "Wheel notches; negative scrolls down."}}}}),
        .result = result_schema("{\"target\", \"x\", \"y\", \"handled\", \"taken_by\" (container: what holds it scrolled; target: it used the wheel; none), \"rect\", \"rect_after\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"x", 400}, {"y", 300}, {"notches", -1}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string target(params["target"].to_string());
            const double notches = params["notches"].to_double(-1.0);
            const double givenX = params["x"].to_double(0.0);
            const double givenY = params["y"].to_double(0.0);
            return on_window([this, target, notches, givenX, givenY]() -> CommandOutcome {
                WorkbenchShell& shell = m_window.window_layout().shell();
                // The parts in the window's coordinates: the shell lies below a drawn menu bar
                const Point origin = m_window.shell_origin();
                const auto in_shell = [this, &shell, &target]() -> std::optional<Rect> {
                    if (target == "side" || target == "inspector") {
                        return shell.child_rect(target);
                    }
                    if (target.starts_with("inspector:")) {
                        return shell.child_rect("section:" + target.substr(10));
                    }
                    if (target.starts_with("tile:")) {
                        const std::optional<Rect> workspace = shell.child_rect("workspace");
                        const std::optional<Rect> content = m_window.workspace().content_rect(target.substr(5));
                        if (workspace && content) {
                            return Rect{workspace->x + content->x, workspace->y + content->y, content->width, content->height};
                        }
                    }
                    return std::nullopt;
                };
                const auto area_of = [&in_shell, &target, &origin, givenX, givenY]() -> std::optional<Rect> {
                    if (target.empty()) {
                        return Rect{givenX, givenY, 0.0, 0.0};
                    }
                    const std::optional<Rect> part = in_shell();
                    return part ? std::optional<Rect>(Rect{part->x + origin.x, part->y + origin.y, part->width, part->height}) : std::nullopt;
                };
                const std::optional<Rect> area = area_of();
                if (!area) {
                    return std::unexpected(CommandError{"not_shown", std::format("'{}' is not shown in the window", target), "ui.controls.list and ui.tiles.list say what is shown"});
                }
                WheelEvent event;
                event.x = area->x + area->width / 2.0;
                event.y = area->y + area->height / 2.0;
                if (target == "inspector") {
                    // Over a heading or a row of the inspector, not over a section's own view
                    std::vector<Rect> clients;
                    for (const InspectorSection& section : shell.inspector_sections()) {
                        if (const std::optional<Rect> client = shell.child_rect("section:" + section.id)) {
                            clients.push_back(Rect{client->x + origin.x, client->y + origin.y, client->width, client->height});
                        }
                    }
                    for (double y = area->y + 4.0; y < area->bottom(); y += 4.0) {
                        if (std::ranges::none_of(clients, [&](const Rect& client) { return client.contains(Point{event.x, y}); })) {
                            event.y = y;
                            break;
                        }
                    }
                }
                event.angle_delta_y = notches * 120.0;
                const bool handled = m_window.root().handle_wheel(event);
                // Who took the wheel: what holds the target scrolled it away, the target used it, or nothing moved
                const std::optional<Rect> after = area_of();
                const bool moved = !after || after->x != area->x || after->y != area->y;
                const auto rect_json = [](const Rect& r) {
                    return JSONArray{r.x, r.y, r.width, r.height};
                };
                JSONObject result{{"target", target}, {"x", event.x}, {"y", event.y}, {"handled", handled}, {"taken_by", moved ? "container" : handled ? "target"
                                                                                                                                                       : "none"},
                                  {"rect", rect_json(*area)}};
                if (after) {
                    result.insert("rect_after", rect_json(*after));
                }
                return JSONValue(result);
            });
        },
    });
    // The tools of the palette: which there are and which works in the focused view, choosing one, its options, what
    // it reads, and what a person does with it
    const auto tool_json = [this](const std::string& focused) {
        const WorkbenchShell& shell = m_window.window_layout().shell();
        const ToolRegistry& tools = shell.tools();
        JSONArray list;
        for (const ToolDescription& tool : tools.tools()) {
            const std::string reason = shell.tool_unavailable(focused, tool.id);
            JSONObject entry{{"id", tool.id},
                             {"label", tool.label},
                             {"key", tool.key != 0 ? std::string(1, static_cast<char>(tool.key)) : std::string()},
                             {"slot", tool.slot},
                             {"help", tool.help},
                             {"active", tool.id == tools.active()},
                             {"available", reason.empty()}};
            if (!reason.empty()) {
                entry.insert("reason", reason);
            }
            if (const SettingsForm* options = tools.options(tool.id)) {
                entry.insert("options", form_controls(*options));
            }
            list.append(entry);
        }
        return list;
    };
    const auto no_tools = [this]() -> std::optional<CommandError> {
        if (m_window.window_layout().shell().tools().empty()) {
            return CommandError{"no_tools", std::format("{} has no tools", m_window.title()), "its views take the pointer as they are"};
        }
        return std::nullopt;
    };
    entries.push_back(CommandEntry{
        .id = "ui.tool.list",
        .label = "List the tools",
        .group = "Tools",
        .description = "The tools of the palette in its order: id, label, key, slot, what each does, whether it is active and works in the given (else "
                       "the focused) view, else why not, and its options as ui.controls.list reports controls.",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject{{"tile", JSONObject{{"type", "string"}, {"description", "A tile; empty for the focused one."}}}}),
        .result = result_schema("{\"active\", \"tile\", \"tools\": [{\"id\", \"label\", \"key\", \"available\", \"reason\", \"options\"}]}"),
        .effects = EffectObserve,
        .examples = {JSONObject{}},
        .handler = [this, tool_json](const JSONObject& params) -> CommandOutcome {
            const std::string tile = params["tile"].to_std_string();
            return on_window([this, tile, tool_json]() -> CommandOutcome {
                const WorkbenchShell& shell = m_window.window_layout().shell();
                const std::string focused = tile.empty() ? shell.workspace().layout().focused_tile() : tile;
                return JSONValue(JSONObject{{"active", shell.tools().active()}, {"tile", focused}, {"tools", tool_json(focused)}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.tool.select",
        .label = "Choose a tool",
        .group = "Tools",
        .description = "Makes a tool of the palette active, as its button or key does; every view takes it, the context bar shows its options. A tool "
                       "that does not work in the focused view is chosen all the same; the result says why it does not work there.",
        .kind = CommandKind::Instant,
        .params = object_schema(JSONObject{{"tool", JSONObject{{"type", "string"}, {"description", "A tool id (ui.tool.list)."}}}}, {"tool"}),
        .result = result_schema("{\"active\", \"available\", \"reason\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"tool", "measure"}}},
        .handler = [this, no_tools](const JSONObject& params) -> CommandOutcome {
            const std::string tool = params["tool"].to_std_string();
            return on_window([this, tool, no_tools]() -> CommandOutcome {
                if (const std::optional<CommandError> error = no_tools()) {
                    return std::unexpected(*error);
                }
                WorkbenchShell& shell = m_window.window_layout().shell();
                if (shell.tools().find(tool) == nullptr) {
                    return std::unexpected(CommandError{"unknown_tool", std::format("there is no tool '{}'", tool), "ui.tool.list lists the tools"});
                }
                shell.tools().activate(tool);
                const std::string reason = shell.tool_unavailable();
                JSONObject result{{"active", shell.tools().active()}, {"available", reason.empty()}};
                if (!reason.empty()) {
                    result.insert("reason", reason);
                }
                return JSONValue(result);
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.tool.options",
        .label = "Set options of a tool",
        .group = "Tools",
        .description = "Sets options of a tool as its context bar does, e.g. the label and colour of new annotations; values outside a field's range are "
                       "clamped, choices must be one of the field's.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"tool", JSONObject{{"type", "string"}, {"description", "A tool id; empty for the active tool."}}},
                                           {"values", JSONObject{{"type", "object"}, {"description", "Option keys (ui.tool.list) and their values."}}}},
                                {"values"}),
        .result = result_schema("{\"tool\", \"options\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"tool", "annotate"}, {"values", JSONObject{{"label", "BAD_blink"}}}}},
        .handler = [this, no_tools](const JSONObject& params) -> CommandOutcome {
            const std::string tool = params["tool"].to_std_string();
            const JSONObject values = params["values"].to_object(JSONObject());
            return on_window([this, tool, values, no_tools]() -> CommandOutcome {
                if (const std::optional<CommandError> error = no_tools()) {
                    return std::unexpected(*error);
                }
                ToolRegistry& tools = m_window.window_layout().shell().tools();
                const std::string id = tool.empty() ? tools.active() : tool;
                SettingsForm* options = tools.options(id);
                if (options == nullptr) {
                    return std::unexpected(CommandError{"unknown_tool", std::format("there is no tool '{}'", id), "ui.tool.list lists the tools"});
                }
                for (const auto& member : values) {
                    const SettingField* field = options->field(member.key());
                    const std::optional<SettingValue> value = field != nullptr ? setting_of_json(*field, member.value()) : std::nullopt;
                    // A value the option has already is no error: set_value() reports only a change
                    if (!value || (!options->set_value(field->key, *value) && options->value(field->key) != value)) {
                        return std::unexpected(CommandError{"invalid_params", std::format("'{}' is no option of '{}' or takes no such value", member.key(), id),
                                                            "ui.tool.list lists the options with their kinds and choices"});
                    }
                }
                return JSONValue(JSONObject{{"tool", id}, {"options", form_controls(*options)}});
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.tool.readout",
        .label = "Read the active tool",
        .group = "Tools",
        .description = "What the active tool reads in a view now, as the context bar shows it (e.g. the measure tool's time and amplitude differences "
                       "between its cursors), or why it does not work there.",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject{{"tile", JSONObject{{"type", "string"}, {"description", "A tile; empty for the focused one."}}}}),
        .result = result_schema("{\"tool\", \"tile\", \"readout\": [{\"label\", \"value\", \"tooltip\"}], \"reason\"}"),
        .effects = EffectObserve,
        .examples = {JSONObject()},
        .handler = [this, no_tools](const JSONObject& params) -> CommandOutcome {
            const std::string tile = params["tile"].to_std_string();
            return on_window([this, tile, no_tools]() -> CommandOutcome {
                if (const std::optional<CommandError> error = no_tools()) {
                    return std::unexpected(*error);
                }
                const WorkbenchShell& shell = m_window.window_layout().shell();
                const std::string focused = tile.empty() ? shell.workspace().layout().focused_tile() : tile;
                JSONObject result{{"tool", shell.tools().active()}, {"tile", focused}};
                JSONArray readout;
                if (const std::string reason = shell.tool_unavailable(focused); !reason.empty()) {
                    result.insert("reason", reason);
                } else if (const WorkbenchTile* shown = shell.workspace().tile(focused); shown != nullptr && shown->tools != nullptr) {
                    for (const ToolReadout& value : shown->tools->tool_readout()) {
                        readout.append(JSONObject{{"label", value.label}, {"value", value.value}, {"tooltip", value.tooltip}});
                    }
                }
                result.insert("readout", readout);
                return JSONValue(result);
            });
        },
    });
    entries.push_back(CommandEntry{
        .id = "ui.tool.apply",
        .label = "Use a tool",
        .group = "Tools",
        .description = "Does what a person does with a tool in a view, with the parameters the tool documents (ui.tool.list: help), e.g. measure between "
                       "two times, annotate a span or mark a channel bad. What changes data is one undoable step, as with the pointer.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"tool", JSONObject{{"type", "string"}, {"description", "A tool id; empty for the active tool."}}},
                                           {"tile", JSONObject{{"type", "string"}, {"description", "A tile; empty for the focused one."}}},
                                           {"params", JSONObject{{"type", "object"}, {"description", "What to do; each tool documents its parameters."}}}}),
        .result = result_schema("what the tool did or read"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"tool", "measure"}, {"params", JSONObject{{"t0", 40.1}, {"t1", 40.2}, {"channel", "MEG 0113"}}}}},
        .handler = [this, no_tools](const JSONObject& params) -> CommandOutcome {
            const std::string tool = params["tool"].to_std_string();
            const std::string tile = params["tile"].to_std_string();
            const JSONObject arguments = params["params"].to_object(JSONObject());
            return on_window([this, tool, tile, arguments, no_tools]() -> CommandOutcome {
                if (const std::optional<CommandError> error = no_tools()) {
                    return std::unexpected(*error);
                }
                const WorkbenchShell& shell = m_window.window_layout().shell();
                const std::string id = tool.empty() ? shell.tools().active() : tool;
                if (shell.tools().find(id) == nullptr) {
                    return std::unexpected(CommandError{"unknown_tool", std::format("there is no tool '{}'", id), "ui.tool.list lists the tools"});
                }
                const std::string focused = tile.empty() ? shell.workspace().layout().focused_tile() : tile;
                const WorkbenchTile* shown = shell.workspace().tile(focused);
                if (shown == nullptr) {
                    return std::unexpected(CommandError{"unknown_tile", std::format("the window has no tile '{}'", focused), "ui.tiles.list lists the tiles of the window"});
                }
                if (shown->tools == nullptr || !shown->tools->tool_unavailable(id).empty()) {
                    const std::string reason = shown->tools == nullptr ? std::format("no tool works in {}", shown->title) : shown->tools->tool_unavailable(id);
                    return std::unexpected(CommandError{"tool_unavailable", reason, "ui.tool.list says which tools work in which view"});
                }
                std::expected<JSONValue, std::string> done = shown->tools->apply_tool(id, arguments);
                if (!done) {
                    return std::unexpected(CommandError{"tool_failed", done.error(), "ui.tool.list: the tool's help names its parameters"});
                }
                return *done;
            });
        },
    });
    for (CommandEntry& entry : entries) {
        entry.source = "application";
    }
    // The commands of the tool palette are a window's that has tools (register_tool_commands())
    for (auto entry = entries.begin(); entry != entries.end();) {
        if (std::ranges::find(kToolIds, entry->id) != kToolIds.end()) {
            m_toolEntries.push_back(std::move(*entry));
            entry = entries.erase(entry);
        } else {
            ++entry;
        }
    }
    if (const EngineExpected<void> added = m_registry.add_all(std::move(entries)); !added) {
        std::fputs(std::format("{}: the window's commands clash with the registry: {}\n", m_application, added.error().message).c_str(), stderr);
    }
}
