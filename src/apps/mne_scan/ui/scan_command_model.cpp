//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_command_model.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanCommandModel: MNE Scan's menus, icons and live entries on the frame's viz::CommandModel.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_command_model.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <map>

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

/** @return Whether an id is a live entry the panels show rather than the palette. */
bool is_live(const RegistryCommand& command)
{
    return command.id.starts_with("pipeline/") || command.id.starts_with("devices/");
}

/** @return An icon for a service command by its group. */
Icon icon_of(const RegistryCommand& command)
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

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ScanCommandModel::ScanCommandModel()
{
    set_menu_order({"File", "Edit", "View", "Go", "Acquisition", "Recording", "Devices", "Digitizer", "Digitization", "Pipeline", "*", "Observe", "Window", "Help"});
    set_menu_layout("File", {"session.replay", "Examples", "-", "file.open", "setup.save", "file.save_as", "-", "digitize.load", "digitize.save", "digitize.save_bids", "-", "window.close", "service.quit"});
    set_menu_layout("Recording", {"record.toggle", "record.stop", "-", "marker.add.M"});
    set_menu_layout("Digitization", {"digitize.take", "-", "digitize.clear"});
    set_menu_layout("Help", {"app.help", "-", "agent.grant", "agent.revoke", "-", "help.about"});
    set_menu_layout("Window", {"arrange.next", "arrange.previous", "-", "Arrange", "-", "Layout"});
    set_menu_layout("Window/Arrange", {"arrange.tabs", "-", "arrange.columns", "arrange.rows", "arrange.grid", "-", "arrange.float_all", "arrange.dock_all", "-", "dock.reset"});
    set_menu_layout("View", {"Add View", "-", "Tools", "-", "Panels", "panel.side_panel", "panel.inspector", "panel.dock", "-", "digitize.view", "-", "theme.toggle"});
    // The digitization's own save gives Ctrl+S to the setup's here, as the frame's commands give theirs to the application's
    set_yielding_shortcuts({"app.", "edit.", "view.", "ui.", "digitize."});
    set_palette_filter([](const RegistryCommand& command) { return !is_live(command) && command.kind != "status"; });
    set_icon_resolver(icon_of);
}

//=============================================================================================================

std::vector<std::string> ScanCommandModel::live_entries(std::string_view prefix) const
{
    std::vector<std::string> ids;
    for (const RegistryCommand& command : registry_commands()) {
        if (command.id.starts_with(prefix) && command.id.find("/results/") == std::string::npos) {
            ids.push_back(command.id);
        }
    }
    return ids;
}

//=============================================================================================================

std::vector<std::string> ScanCommandModel::parameter_nodes() const
{
    std::vector<std::string> nodes;
    for (const RegistryCommand& command : registry_commands()) {
        if (command.id.starts_with("pipeline/") && command.kind == "parameter") {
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
    for (const RegistryCommand& command : registry_commands()) {
        if (command.id.starts_with("devices/")) {
            const std::string device = owner_of(command.id);
            if (std::ranges::find(devices, device) == devices.end()) {
                devices.push_back(device);
            }
        }
    }
    return devices;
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
