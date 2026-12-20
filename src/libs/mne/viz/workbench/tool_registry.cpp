//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tool_registry.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ToolRegistry and ToolTarget definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "tool_registry.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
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

/** @return The slot a tool is in: its own id without one. */
std::string slot_of(const ToolDescription& tool)
{
    return tool.slot.empty() ? "#" + tool.id : tool.slot;
}

char32_t upper(char32_t c)
{
    return c >= U'a' && c <= U'z' ? c - U'a' + U'A' : c;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ToolTarget::~ToolTarget() = default;

//=============================================================================================================

std::vector<ToolReadout> ToolTarget::tool_readout() const
{
    return {};
}

//=============================================================================================================

bool ToolTarget::tool_option_applies(const std::string& /*tool*/, const std::string& /*key*/) const
{
    return true;
}

//=============================================================================================================

bool ToolTarget::tool_action(const std::string& /*tool*/, const std::string& /*action*/)
{
    return false;
}

//=============================================================================================================

void ToolTarget::tool_option_changed(const std::string& /*tool*/, const std::string& /*key*/, SettingsForm& /*options*/)
{
}

//=============================================================================================================

void ToolTarget::sync_tool_options(const std::string& /*tool*/, SettingsForm& /*options*/) const
{
}

//=============================================================================================================

void ToolRegistry::set_option_handler(OptionHandler handler)
{
    m_optionHandler = std::move(handler);
}

//=============================================================================================================

std::expected<JSONValue, std::string> ToolTarget::apply_tool(const std::string& tool, const JSONObject& /*params*/)
{
    return std::unexpected("the tool '" + tool + "' takes no parameters in this view");
}

//=============================================================================================================

void ToolRegistry::set_tools(std::vector<ToolDescription> tools)
{
    m_tools = std::move(tools);
    std::map<std::string, std::unique_ptr<SettingsForm>> options;
    for (const ToolDescription& tool : m_tools) {
        // A tool that stays keeps its options
        if (auto found = m_options.find(tool.id); found != m_options.end()) {
            options.emplace(tool.id, std::move(found->second));
            continue;
        }
        auto form = std::make_unique<SettingsForm>(tool.label);
        form->add_listener([this, id = tool.id](const std::string& key, const std::optional<SettingValue>& value) {
            if (m_optionHandler) {
                m_optionHandler(id, key, value);
            }
            notify();
        });
        options.emplace(tool.id, std::move(form));
    }
    m_options = std::move(options);
    std::erase_if(m_shown, [this](const auto& entry) { return find(entry.second) == nullptr; });
    if (find(m_active) == nullptr) {
        m_active = m_tools.empty() ? std::string() : m_tools.front().id;
    }
    notify();
}

//=============================================================================================================

const ToolDescription* ToolRegistry::find(const std::string& id) const
{
    const auto it = std::ranges::find(m_tools, id, &ToolDescription::id);
    return it != m_tools.end() ? &*it : nullptr;
}

//=============================================================================================================

SettingsForm* ToolRegistry::options(const std::string& id)
{
    const auto it = m_options.find(id);
    return it != m_options.end() ? it->second.get() : nullptr;
}

//=============================================================================================================

const SettingsForm* ToolRegistry::options(const std::string& id) const
{
    const auto it = m_options.find(id);
    return it != m_options.end() ? it->second.get() : nullptr;
}

//=============================================================================================================

bool ToolRegistry::activate(const std::string& id)
{
    const ToolDescription* tool = find(id);
    if (tool == nullptr) {
        return false;
    }
    m_shown[slot_of(*tool)] = id;
    if (m_active != id) {
        m_active = id;
        notify();
    }
    return true;
}

//=============================================================================================================

std::vector<std::vector<const ToolDescription*>> ToolRegistry::tool_slots() const
{
    std::vector<std::vector<const ToolDescription*>> slots;
    std::vector<std::string> names;
    for (const ToolDescription& tool : m_tools) {
        const std::string slot = slot_of(tool);
        const auto it = std::ranges::find(names, slot);
        if (it == names.end()) {
            names.push_back(slot);
            slots.push_back({&tool});
        } else {
            slots[static_cast<std::size_t>(it - names.begin())].push_back(&tool);
        }
    }
    return slots;
}

//=============================================================================================================

std::string ToolRegistry::shown_in_slot(const std::string& tool) const
{
    const ToolDescription* own = find(tool);
    if (own == nullptr) {
        return {};
    }
    const std::string slot = slot_of(*own);
    if (const auto it = m_shown.find(slot); it != m_shown.end()) {
        return it->second;
    }
    const auto first = std::ranges::find_if(m_tools, [&slot](const ToolDescription& t) { return slot_of(t) == slot; });
    return first->id;
}

//=============================================================================================================

std::string ToolRegistry::tool_for_key(char32_t key) const
{
    key = upper(key);
    std::vector<const ToolDescription*> sharing;
    for (const ToolDescription& tool : m_tools) {
        if (tool.key != 0 && upper(tool.key) == key) {
            sharing.push_back(&tool);
        }
    }
    if (sharing.empty()) {
        return {};
    }
    // Pressed again, the key goes on to the next tool that shares it
    const auto active = std::ranges::find(sharing, m_active, &ToolDescription::id);
    if (active != sharing.end()) {
        return (std::next(active) == sharing.end() ? sharing.front() : *std::next(active))->id;
    }
    const std::string shown = shown_in_slot(sharing.front()->id);
    return std::ranges::find(sharing, shown, &ToolDescription::id) != sharing.end() ? shown : sharing.front()->id;
}

//=============================================================================================================

int ToolRegistry::subscribe(Listener listener)
{
    const int handle = m_nextListener++;
    m_listeners.emplace(handle, std::move(listener));
    return handle;
}

//=============================================================================================================

void ToolRegistry::unsubscribe(int handle)
{
    m_listeners.erase(handle);
}

//=============================================================================================================

void ToolRegistry::notify() const
{
    // A listener may unsubscribe while it is called
    const std::map<int, Listener> listeners = m_listeners;
    for (const auto& [handle, listener] : listeners) {
        if (listener) {
            listener();
        }
    }
}
