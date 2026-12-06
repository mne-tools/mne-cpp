//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_command_model.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanCommandModel: palette, menus and generated controls from the service's registry.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_command_model.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <map>
#include <set>
#include <utility>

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

constexpr std::array kMenuOrder = {"File", "Acquisition", "Recording", "Devices", "Pipeline", "Observe", "View", "Window", "Help"};

bool starts_with(std::string_view text, std::string_view prefix)
{
    return text.substr(0, prefix.size()) == prefix;
}

/** @return Whether an id is a live entry the panels show rather than the palette. */
bool is_live(const ScanCommand& command)
{
    return starts_with(command.id, "pipeline/") || starts_with(command.id, "devices/");
}

/** @return An icon for a service command by its group. */
Icon icon_of(const ScanCommand& command)
{
    static const std::map<std::string, Icon, std::less<>> kIcons = {
        {"Acquisition", Icon::Play},
        {"Recording", Icon::Record},
        {"Devices", Icon::Plug},
        {"Setup", Icon::Pipeline},
        {"Workspace", Icon::Grid},
        {"Observe", Icon::Eye},
        {"Events", Icon::Flag},
        {"Markers", Icon::Flag},
        {"Project", Icon::Folder},
    };
    if (command.id == "scan.stop" || command.id == "recording.stop") {
        return Icon::Stop;
    }
    if (command.id == "recording.pause") {
        return Icon::Pause;
    }
    if (command.id == "marker.add") {
        return Icon::Flag;
    }
    const auto it = kIcons.find(command.group);
    return it != kIcons.end() ? it->second : Icon::Command;
}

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

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

bool ScanCommand::observe_only() const
{
    return effects.empty() || (effects.size() == 1 && effects.front() == "observe");
}

//=============================================================================================================

bool ScanCommand::needs_arguments() const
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

JSONObject ScanCommand::value_schema() const
{
    return params["properties"]["value"].to_object(JSONObject());
}

//=============================================================================================================

void ScanCommandModel::set_service_registry(const JSONObject& registry)
{
    m_version = static_cast<std::uint64_t>(registry["version"].to_integer(0));
    m_commands.clear();
    const JSONArray& entries = registry["commands"].to_array();
    m_commands.reserve(entries.size());
    for (const JSONValue& value : entries) {
        const JSONObject& entry = value.to_object();
        ScanCommand command;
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
    std::ranges::sort(m_commands, {}, &ScanCommand::id);
}

//=============================================================================================================

void ScanCommandModel::set_window_commands(std::vector<ScanWindowCommand> commands)
{
    m_windowCommands = std::move(commands);
}

//=============================================================================================================

const ScanCommand* ScanCommandModel::find(std::string_view id) const
{
    const auto it = std::ranges::lower_bound(m_commands, id, {}, [](const ScanCommand& c) { return std::string_view(c.id); });
    return it != m_commands.end() && it->id == id ? &*it : nullptr;
}

//=============================================================================================================

const ScanWindowCommand* ScanCommandModel::find_window_command(std::string_view id) const
{
    const auto it = std::ranges::find_if(m_windowCommands, [&](const ScanWindowCommand& c) { return c.entry.id == id; });
    return it != m_windowCommands.end() ? &*it : nullptr;
}

//=============================================================================================================

std::vector<PaletteEntry> ScanCommandModel::palette_entries() const
{
    std::vector<PaletteEntry> entries;
    entries.reserve(m_windowCommands.size() + m_commands.size());
    std::set<std::string, std::less<>> ids;
    for (const ScanWindowCommand& command : m_windowCommands) {
        entries.push_back(command.entry);
        ids.insert(command.entry.id);
    }
    for (const ScanCommand& command : m_commands) {
        if (is_live(command) || ids.contains(command.id) || command.kind == "status") {
            continue;
        }
        PaletteEntry entry;
        entry.id = command.id;
        entry.label = command.label.empty() ? command.id : command.label;
        entry.group = command.group;
        entry.shortcut = command.shortcut;
        entry.description = command.description;
        entry.enabled = command.enabled;
        entry.icon = icon_of(command);
        entry.keywords = {command.id};
        if (command.needs_arguments()) {
            entry.label += "\xE2\x80\xA6";
        }
        entries.push_back(std::move(entry));
    }
    return entries;
}

//=============================================================================================================

std::vector<MenuItemDescription> ScanCommandModel::menus() const
{
    std::vector<MenuItemDescription> menus;
    for (const ScanWindowCommand& command : m_windowCommands) {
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
    for (const ScanCommand& command : m_commands) {
        if (command.menu_path.empty() || find_window_command(command.id) != nullptr) {
            continue;
        }
        MenuItemDescription item;
        item.id = command.id;
        item.label = command.label + (command.needs_arguments() ? "\xE2\x80\xA6" : "");
        item.shortcut = command.shortcut;
        item.enabled = command.enabled;
        item.icon = icon_of(command);
        item.destructive = std::ranges::find(command.effects, "record") != command.effects.end() && command.id.find("stop") != std::string::npos;
        add_to_menus(menus, command.menu_path, std::move(item));
    }
    std::ranges::stable_sort(menus, {}, [](const MenuItemDescription& menu) {
        const auto it = std::ranges::find(kMenuOrder, menu.label);
        return it == kMenuOrder.end() ? static_cast<std::ptrdiff_t>(5) : std::distance(kMenuOrder.begin(), it);
    });
    return menus;
}

//=============================================================================================================

std::vector<std::string> ScanCommandModel::live_entries(std::string_view prefix) const
{
    std::vector<std::string> ids;
    for (const ScanCommand& command : m_commands) {
        if (starts_with(command.id, prefix) && command.id.find("/results/") == std::string::npos) {
            ids.push_back(command.id);
        }
    }
    return ids;
}

//=============================================================================================================

std::vector<std::string> ScanCommandModel::parameter_nodes() const
{
    std::vector<std::string> nodes;
    for (const ScanCommand& command : m_commands) {
        if (starts_with(command.id, "pipeline/") && command.kind == "parameter") {
            const std::string node = owner_of(command.id);
            if (std::ranges::find(nodes, node) == nodes.end()) {
                nodes.push_back(node);
            }
        }
    }
    return nodes;
}

//=============================================================================================================

std::vector<std::string> ScanCommandModel::device_names() const
{
    std::vector<std::string> devices;
    for (const ScanCommand& command : m_commands) {
        if (starts_with(command.id, "devices/")) {
            const std::string device = owner_of(command.id);
            if (std::ranges::find(devices, device) == devices.end()) {
                devices.push_back(device);
            }
        }
    }
    return devices;
}

//=============================================================================================================

std::pair<double, std::string> ScanCommandModel::display_unit(std::string_view unit)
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

ControlDescription ScanCommandModel::control_of(const ScanCommand& command, const JSONValue& value)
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
        // A list of numbers is edited as text, e.g. "-0.2, 0"
        control.kind = ControlDescription::Kind::Text;
        std::string text;
        for (const JSONValue& item : value.to_array(JSONArray())) {
            text += (text.empty() ? "" : ", ") + std::format("{:g}", item.to_double() * factor);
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
        for (const std::string& option : schema["enum"].to_array().to_string_list()) {
            control.choices.push_back(SettingChoice{option, option});
        }
        control.value = std::string(value.to_string(schema["default"].to_string()));
    } else {
        control.kind = ControlDescription::Kind::Text;
        control.value = std::string(value.to_string(schema["default"].to_string()));
    }
    return control;
}

//=============================================================================================================

JSONValue ScanCommandModel::json_of(const ScanCommand& command, const SettingValue& value)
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

JSONValue ScanCommandModel::value_of_result(const JSONValue& result)
{
    if (result.is_object() && result.to_object().contains("value")) {
        return result["value"];
    }
    return result;
}

//=============================================================================================================

std::string ScanCommandModel::owner_of(std::string_view id)
{
    const std::size_t first = id.find('/');
    if (first == std::string_view::npos) {
        return {};
    }
    const std::size_t second = id.find('/', first + 1);
    return std::string(id.substr(first + 1, second == std::string_view::npos ? std::string_view::npos : second - first - 1));
}
