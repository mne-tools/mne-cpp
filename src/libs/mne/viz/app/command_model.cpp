//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     command_model.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    CommandModel: palette, menus and generated controls from a command registry.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "command_model.h"
#include <mne/viz/figures/colormap.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <optional>
#include <map>
#include <cmath>
#include <cstdlib>
#include <format>
#include <iterator>
#include <set>
#include <type_traits>
#include <utility>
#include <variant>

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

/** The colours of a colour map's swatch: enough for the bends of every map at the width of a swatch. */
constexpr int kSwatchStops = 32;

/** @return The value of a JSON number as a double, also for integers. */
double number_of(const JSONValue& value, double fallback)
{
    return value.is_number() ? value.to_double(fallback) : fallback;
}

/** Adds an entry to the menu tree under its path. */
void add_to_menus(std::vector<MenuItemDescription>& menus, std::string_view path, MenuItemDescription item)
{
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= path.size()) {
        const std::size_t slash = path.find('/', start);
        parts.emplace_back(path.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start));
        if (slash == std::string_view::npos) {
            break;
        }
        start = slash + 1;
    }
    if (parts.size() < 2) {
        // A path with one part names the menu; the entry keeps its label
        parts.insert(parts.begin(), parts.empty() ? std::string("Help") : parts.front());
        parts.back() = item.label;
    }
    std::vector<MenuItemDescription>* level = &menus;
    for (std::size_t i = 0; i + 1 < parts.size(); ++i) {
        auto it = std::ranges::find_if(*level, [&](const MenuItemDescription& m) { return m.id.empty() && !m.separator && m.label == parts[i]; });
        if (it == level->end()) {
            MenuItemDescription submenu;
            submenu.label = parts[i];
            level->push_back(std::move(submenu));
            it = std::prev(level->end());
        }
        level = &it->children;
    }
    item.label = parts.back();
    level->push_back(std::move(item));
}

/** Orders the entries of the menu at @p path by its layout, and its submenus by theirs. */
void lay_out_menu(std::vector<MenuItemDescription>& entries, const std::string& path, const std::map<std::string, std::vector<std::string>>& layouts)
{
    for (MenuItemDescription& entry : entries) {
        if (!entry.children.empty()) {
            lay_out_menu(entry.children, path + "/" + entry.label, layouts);
        }
    }
    const auto layout = layouts.find(path);
    if (layout == layouts.end()) {
        return;
    }
    std::vector<MenuItemDescription> pool = std::exchange(entries, {});
    std::erase_if(pool, [](const MenuItemDescription& entry) { return entry.separator; });
    std::vector<MenuItemDescription> ordered;
    std::optional<std::size_t> rest;
    for (const std::string& name : layout->second) {
        if (name == "-") {
            MenuItemDescription separator;
            separator.separator = true;
            ordered.push_back(std::move(separator));
        } else if (name == "*") {
            rest = ordered.size();
        } else {
            const auto it = std::ranges::find_if(pool, [&name](const MenuItemDescription& entry) {
                return entry.id.empty() ? entry.label == name : entry.id == name;
            });
            if (it != pool.end()) {
                ordered.push_back(std::move(*it));
                pool.erase(it);
            }
        }
    }
    if (!pool.empty()) {
        if (!rest) {
            MenuItemDescription separator;
            separator.separator = true;
            ordered.push_back(std::move(separator));
            rest = ordered.size();
        }
        ordered.insert(ordered.begin() + static_cast<std::ptrdiff_t>(*rest), std::make_move_iterator(pool.begin()), std::make_move_iterator(pool.end()));
    }
    // No separator first, last or after another
    for (MenuItemDescription& entry : ordered) {
        if (entry.separator && (entries.empty() || entries.back().separator)) {
            continue;
        }
        entries.push_back(std::move(entry));
    }
    while (!entries.empty() && entries.back().separator) {
        entries.pop_back();
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

bool RegistryCommand::observe_only() const
{
    return effects.empty() || (effects.size() == 1 && effects.front() == "observe");
}

//=============================================================================================================

bool RegistryCommand::needs_arguments() const
{
    const JSONObject properties = params["properties"].to_object(JSONObject());
    for (const JSONValue& required : params["required"].to_array(JSONArray())) {
        const std::string key(required.to_string());
        if (!properties[key].to_object(JSONObject()).contains("default")) {
            return true;
        }
    }
    return false;
}

//=============================================================================================================

JSONObject RegistryCommand::value_schema() const
{
    return params["properties"]["value"].to_object(JSONObject());
}

//=============================================================================================================

CommandModel::CommandModel()
: m_menuOrder{"File", "Edit", "View", "*", "Window", "Help"}
, m_yielding{"app.", "edit.", "view.", "ui."}
{
}

//=============================================================================================================

CommandModel::~CommandModel() = default;

//=============================================================================================================

void CommandModel::set_registry(const JSONObject& registry)
{
    m_version = static_cast<std::uint64_t>(registry["version"].to_integer(0));
    m_commands.clear();
    const JSONArray& entries = registry["commands"].to_array();
    m_commands.reserve(entries.size());
    for (const JSONValue& value : entries) {
        const JSONObject& entry = value.to_object();
        RegistryCommand command;
        command.id = std::string(entry["id"].to_string());
        command.label = std::string(entry["label"].to_string());
        command.group = std::string(entry["group"].to_string());
        command.menu_path = std::string(entry["menu_path"].to_string());
        command.shortcut = std::string(entry["default_shortcut"].to_string());
        command.description = std::string(entry["description"].to_string());
        command.kind = std::string(entry["kind"].to_string());
        command.effects = entry["effects"].to_array(JSONArray()).to_string_list();
        command.params = entry["params"].to_object(JSONObject());
        command.ui_hints = entry["ui_hints"].to_object(JSONObject());
        command.when = std::string(entry["when"].to_string());
        command.enabled = entry["enabled"].to_bool(true);
        command.source = std::string(entry["source"].to_string());
        if (!command.id.empty()) {
            m_commands.push_back(std::move(command));
        }
    }
    std::ranges::sort(m_commands, {}, &RegistryCommand::id);
    resolve_shortcuts();
}

//=============================================================================================================

void CommandModel::resolve_shortcuts()
{
    const auto yields = [this](std::string_view id) {
        return std::ranges::any_of(m_yielding, [id](const std::string& prefix) { return id.starts_with(prefix); });
    };
    // The shortcuts of the window's commands and of the application's own commands
    std::vector<std::string> taken;
    for (const WindowCommand& command : m_windowCommands) {
        if (!command.entry.shortcut.empty() && !yields(command.entry.id)) {
            taken.push_back(command.entry.shortcut);
        }
    }
    for (const RegistryCommand& command : m_commands) {
        if (!command.shortcut.empty() && !yields(command.id)) {
            taken.push_back(command.shortcut);
        }
    }
    for (RegistryCommand& command : m_commands) {
        if (!command.shortcut.empty() && yields(command.id) && std::ranges::find(taken, command.shortcut) != taken.end()) {
            command.shortcut.clear();
        }
    }
}

//=============================================================================================================

void CommandModel::set_menu_layout(const std::string& menu, std::vector<std::string> entries)
{
    m_menuLayouts[menu] = std::move(entries);
}

//=============================================================================================================

std::vector<std::string> CommandModel::menu_layout(const std::string& menu) const
{
    const auto it = m_menuLayouts.find(menu);
    return it == m_menuLayouts.end() ? std::vector<std::string>() : it->second;
}

//=============================================================================================================

void CommandModel::set_yielding_shortcuts(std::vector<std::string> prefixes)
{
    m_yielding = std::move(prefixes);
    resolve_shortcuts();
}

//=============================================================================================================

void CommandModel::set_window_commands(std::vector<WindowCommand> commands)
{
    m_windowCommands = std::move(commands);
    resolve_shortcuts();
}

//=============================================================================================================

void CommandModel::set_menu_order(std::vector<std::string> order)
{
    m_menuOrder = std::move(order);
}

//=============================================================================================================

void CommandModel::set_palette_filter(PaletteFilter filter)
{
    m_paletteFilter = std::move(filter);
}

//=============================================================================================================

void CommandModel::set_icon_resolver(IconResolver icons)
{
    m_icons = std::move(icons);
}

//=============================================================================================================

const RegistryCommand* CommandModel::find(std::string_view id) const
{
    const auto it = std::ranges::lower_bound(m_commands, id, {}, [](const RegistryCommand& c) { return std::string_view(c.id); });
    return it != m_commands.end() && it->id == id ? &*it : nullptr;
}

//=============================================================================================================

const WindowCommand* CommandModel::find_window_command(std::string_view id) const
{
    const auto it = std::ranges::find_if(m_windowCommands, [&](const WindowCommand& c) { return c.entry.id == id; });
    return it != m_windowCommands.end() ? &*it : nullptr;
}

//=============================================================================================================

std::set<std::string, std::less<>> CommandModel::window_shortcuts() const
{
    std::set<std::string, std::less<>> shortcuts;
    for (const WindowCommand& command : m_windowCommands) {
        if (!command.entry.shortcut.empty()) {
            shortcuts.insert(command.entry.shortcut);
        }
    }
    return shortcuts;
}

//=============================================================================================================

std::vector<PaletteEntry> CommandModel::palette_entries() const
{
    std::vector<PaletteEntry> entries;
    entries.reserve(m_windowCommands.size() + m_commands.size());
    std::set<std::string, std::less<>> ids;
    for (const WindowCommand& command : m_windowCommands) {
        entries.push_back(command.entry);
        ids.insert(command.entry.id);
    }
    // A key the window's own command has stays its own: two entries of one key, one of them never runs
    const std::set<std::string, std::less<>> taken = window_shortcuts();
    for (const RegistryCommand& command : m_commands) {
        const bool admitted = m_paletteFilter ? m_paletteFilter(command) : command.kind != "status" && command.kind != "parameter";
        if (!admitted || ids.contains(command.id)) {
            continue;
        }
        PaletteEntry entry;
        entry.id = command.id;
        entry.label = command.label.empty() ? command.id : command.label;
        entry.group = command.group;
        entry.shortcut = taken.contains(command.shortcut) ? std::string() : command.shortcut;
        entry.description = command.description;
        entry.enabled = command.enabled;
        entry.icon = m_icons ? m_icons(command) : Icon::Command;
        entry.keywords = {command.id};
        if (command.needs_arguments()) {
            entry.label += "\xE2\x80\xA6";
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

//=============================================================================================================

std::vector<MenuItemDescription> CommandModel::menus() const
{
    std::vector<MenuItemDescription> menus;
    for (const WindowCommand& command : m_windowCommands) {
        if (command.menu_path.empty()) {
            continue;
        }
        MenuItemDescription item;
        item.id = command.entry.id;
        item.label = command.entry.label;
        item.shortcut = command.entry.shortcut;
        item.icon = command.entry.icon;
        item.enabled = command.entry.enabled;
        item.checkable = command.checkable;
        item.checked = command.checked;
        add_to_menus(menus, command.menu_path, std::move(item));
    }
    const std::set<std::string, std::less<>> taken = window_shortcuts();
    for (const RegistryCommand& command : m_commands) {
        if (command.menu_path.empty() || find_window_command(command.id) != nullptr) {
            continue;
        }
        MenuItemDescription item;
        item.id = command.id;
        item.label = command.label + (command.needs_arguments() ? "\xE2\x80\xA6" : "");
        item.shortcut = taken.contains(command.shortcut) ? std::string() : command.shortcut;
        item.enabled = command.enabled;
        item.icon = m_icons ? m_icons(command) : Icon::Command;
        item.destructive = std::ranges::find(command.effects, "record") != command.effects.end() && command.id.find("stop") != std::string::npos;
        add_to_menus(menus, command.menu_path, std::move(item));
    }
    const auto others = std::ranges::find(m_menuOrder, "*");
    const std::ptrdiff_t otherRank = others == m_menuOrder.end() ? std::ssize(m_menuOrder) : std::distance(m_menuOrder.begin(), others);
    std::ranges::stable_sort(menus, {}, [&](const MenuItemDescription& menu) {
        const auto it = std::ranges::find(m_menuOrder, menu.label);
        return it == m_menuOrder.end() ? otherRank : std::distance(m_menuOrder.begin(), it);
    });
    for (MenuItemDescription& menu : menus) {
        lay_out_menu(menu.children, menu.label, m_menuLayouts);
    }
    return menus;
}

//=============================================================================================================

std::pair<double, std::string> CommandModel::display_unit(std::string_view unit)
{
    if (unit == "T/m") {
        return {1e13, "fT/cm"};
    }
    if (unit == "T") {
        return {1e15, "fT"};
    }
    if (unit == "V") {
        return {1e6, "\xC2\xB5V"};
    }
    if (unit == "M") {
        return {1e6, "\xC2\xB5M"};
    }
    return {1.0, std::string(unit)};
}

//=============================================================================================================

ControlDescription CommandModel::control_of(const RegistryCommand& command, const JSONValue& value)
{
    ControlDescription control;
    control.id = command.id;
    control.label = command.label.empty() ? command.id.substr(command.id.rfind('/') + 1) : command.label;
    control.group = command.group;
    control.description = command.description;
    control.enabled = command.enabled;
    if (command.kind == "command" || command.kind == "instant") {
        control.kind = ControlDescription::Kind::Command;
        return control;
    }
    const JSONObject schema = command.kind == "parameter" ? command.value_schema() : JSONObject();
    const std::string type(schema["type"].to_string());
    const auto [factor, unit] = display_unit(schema["x-unit"].to_string());
    if (command.kind != "parameter" || type.empty() || type == "object") {
        control.kind = ControlDescription::Kind::Status;
        if (value.is_string()) {
            control.value = std::string(value.to_string());
        } else if (value.is_bool()) {
            control.value = std::string(value.to_bool() ? "on" : "off");
        } else if (value.is_number()) {
            const double v = value.to_double();
            std::string text = std::abs(v - std::round(v)) < 1e-9 && std::abs(v) < 1e12 ? std::to_string(std::llround(v)) : std::format("{:.4g}", v);
            const std::string statusUnit(command.ui_hints["unit"].to_string());
            control.value = statusUnit.empty() ? text : text + " " + statusUnit;
        } else if (value.is_null() || value.is_undefined()) {
            control.value = std::string("\xE2\x80\x94");
        } else {
            control.value = JSONDocument(value.is_object() ? value.to_object() : JSONObject{{"value", value}}).to_json(JSONDocument::Compact);
        }
        return control;
    }
    control.unit = unit;
    if (type == "array") {
        // A list of numbers or names is edited as text, e.g. "-0.2, 0" or "mean, mean_flip"
        control.kind = ControlDescription::Kind::Text;
        const bool names = schema["items"]["type"].to_string() == "string";
        std::string text;
        for (const JSONValue& item : (value.is_array() ? value : schema["default"]).to_array(JSONArray())) {
            text += (text.empty() ? "" : ", ") + (names ? item.to_std_string() : std::format("{:g}", item.to_double() * factor));
        }
        control.value = text;
    } else if (type == "boolean") {
        control.kind = ControlDescription::Kind::Bool;
        control.value = value.to_bool(schema["default"].to_bool(false));
    } else if (type == "integer" || type == "number") {
        const bool integer = type == "integer";
        control.kind = integer ? ControlDescription::Kind::Int : ControlDescription::Kind::Double;
        const double current = number_of(value, number_of(schema["default"], 0.0)) * factor;
        control.minimum = number_of(schema["minimum"], std::min(0.0, current * 4.0) / factor) * factor;
        // Without a maximum the slider spans a few times the value, so it stays usable
        const double fallback = std::max({control.minimum + (integer ? 10.0 : 1.0), std::abs(current) * 4.0, number_of(schema["default"], 0.0) * factor * 4.0});
        control.maximum = schema.contains("maximum") ? number_of(schema["maximum"], fallback / factor) * factor : fallback;
        control.step = number_of(schema["x-step"], 0.0) * factor;
        if (control.step <= 0.0) {
            const double span = control.maximum - control.minimum;
            control.step = integer ? 1.0 : (span > 0.0 ? std::pow(10.0, std::floor(std::log10(span)) - 2.0) : 0.1);
        }
        control.decimals = integer ? 0 : std::clamp(static_cast<int>(std::ceil(-std::log10(control.step))), 0, 6);
        if (integer) {
            control.value = static_cast<int>(std::llround(current));
        } else {
            control.value = current;
        }
    } else if (schema.contains("enum")) {
        control.kind = ControlDescription::Kind::Choice;
        // The options of a colour map (ui_hints {"widget": "colormap"}) show the gradient of their map
        const bool colormaps = command.ui_hints["widget"].to_string() == "colormap";
        for (const std::string& option : schema["enum"].to_array().to_string_list()) {
            control.choices.push_back(SettingChoice{option, option});
            // An option that names no map, e.g. "auto", has no gradient
            if (colormaps && colormap_from_name(option)) {
                control.swatches[option] = colormap_stops(option, kSwatchStops);
            }
        }
        control.value = std::string(value.to_string(schema["default"].to_string()));
    } else {
        control.kind = ControlDescription::Kind::Text;
        control.value = std::string(value.to_string(schema["default"].to_string()));
    }
    return control;
}

//=============================================================================================================

JSONValue CommandModel::json_of(const RegistryCommand& command, const SettingValue& value)
{
    const JSONObject schema = command.value_schema();
    const std::string type(schema["type"].to_string());
    const double factor = display_unit(schema["x-unit"].to_string()).first;
    return std::visit(
        [&](const auto& v) -> JSONValue {
            using V = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<V, bool>) {
                return JSONValue(v);
            } else if constexpr (std::is_same_v<V, std::string>) {
                if (type != "array") {
                    return JSONValue(v);
                }
                JSONArray list;
                if (schema["items"]["type"].to_string() == "string") {
                    // Names are separated by commas or semicolons, the spaces around them dropped
                    std::size_t from = 0;
                    while (from <= v.size()) {
                        const std::size_t end = v.find_first_of(",;", from);
                        std::string item = v.substr(from, end == std::string::npos ? std::string::npos : end - from);
                        item.erase(0, item.find_first_not_of(" \t"));
                        item.erase(item.find_last_not_of(" \t") + 1);
                        if (!item.empty()) {
                            list.append(item);
                        }
                        if (end == std::string::npos) {
                            break;
                        }
                        from = end + 1;
                    }
                    return JSONValue(list);
                }
                std::size_t start = 0;
                while (start < v.size()) {
                    const std::size_t comma = v.find_first_of(",; ", start);
                    const std::string item = v.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
                    if (!item.empty()) {
                        list.append(std::strtod(item.c_str(), nullptr) / factor);
                    }
                    if (comma == std::string::npos) {
                        break;
                    }
                    start = comma + 1;
                }
                return JSONValue(list);
            } else {
                const double scaled = static_cast<double>(v) / factor;
                if (type == "integer") {
                    return JSONValue(static_cast<std::int64_t>(std::llround(scaled)));
                }
                return JSONValue(scaled);
            }
        },
        value);
}

//=============================================================================================================

JSONValue CommandModel::value_of_result(const JSONValue& result)
{
    if (result.is_object() && result.to_object().contains("value")) {
        return result["value"];
    }
    return result;
}

//=============================================================================================================

std::vector<ControlDescription> CommandModel::argument_controls(const RegistryCommand& command)
{
    std::vector<ControlDescription> controls;
    const JSONObject properties = command.params["properties"].to_object(JSONObject());
    for (const std::string& key : properties.keys()) {
        RegistryCommand parameter;
        parameter.id = key;
        parameter.label = std::string(properties[key]["title"].to_string(key));
        parameter.description = std::string(properties[key]["description"].to_string());
        parameter.kind = "parameter";
        parameter.params = JSONObject{{"properties", JSONObject{{"value", properties[key]}}}};
        parameter.ui_hints = command.ui_hints[key].to_object(JSONObject());
        ControlDescription control = control_of(parameter, JSONValue(nullptr));
        if (control.kind == ControlDescription::Kind::Status) {
            control.kind = ControlDescription::Kind::Text;
            control.value = std::string();
        }
        controls.push_back(std::move(control));
    }
    return controls;
}

//=============================================================================================================

JSONObject CommandModel::arguments_of(const RegistryCommand& command, const std::map<std::string, SettingValue>& values)
{
    JSONObject params;
    const JSONObject properties = command.params["properties"].to_object(JSONObject());
    for (const auto& [name, value] : values) {
        if (!properties.contains(name)) {
            continue;
        }
        RegistryCommand parameter;
        parameter.params = JSONObject{{"properties", JSONObject{{"value", properties[name]}}}};
        const JSONValue json = json_of(parameter, value);
        if (!(json.is_string() && json.to_string().empty())) {
            params.insert(name, json);
        }
    }
    return params;
}
