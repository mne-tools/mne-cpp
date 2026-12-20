//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     panel_dock.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    PanelDock definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "panel_dock.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void PanelDock::set_default(std::vector<DockGroup> groups)
{
    m_default = std::move(groups);
    if (m_groups.empty()) {
        m_groups = m_default;
        tidy();
    }
}

//=============================================================================================================

void PanelDock::reset()
{
    m_groups = m_default;
    m_width = default_width;
    m_strip = false;
    tidy();
}

//=============================================================================================================

int PanelDock::group_of(const std::string& panel) const
{
    for (std::size_t g = 0; g < m_groups.size(); ++g) {
        if (std::ranges::find(m_groups[g].panels, panel) != m_groups[g].panels.end()) {
            return static_cast<int>(g);
        }
    }
    return -1;
}

//=============================================================================================================

bool PanelDock::add(const std::string& panel, int group)
{
    if (panel.empty() || group_of(panel) >= 0) {
        return false;
    }
    group = std::clamp(group, 0, static_cast<int>(m_groups.size()));
    if (group == static_cast<int>(m_groups.size())) {
        m_groups.push_back(DockGroup{{panel}, panel, false, 1.0});
    } else {
        m_groups[static_cast<std::size_t>(group)].panels.push_back(panel);
    }
    return true;
}

//=============================================================================================================

bool PanelDock::remove(const std::string& panel)
{
    const int group = group_of(panel);
    if (group < 0) {
        return false;
    }
    DockGroup& g = m_groups[static_cast<std::size_t>(group)];
    std::erase(g.panels, panel);
    if (g.active == panel) {
        g.active = g.panels.empty() ? std::string() : g.panels.front();
    }
    tidy();
    return true;
}

//=============================================================================================================

bool PanelDock::show(const std::string& panel)
{
    const int group = group_of(panel);
    if (group < 0) {
        return false;
    }
    DockGroup& g = m_groups[static_cast<std::size_t>(group)];
    const bool changed = g.active != panel || g.collapsed || m_strip;
    g.active = panel;
    g.collapsed = false;
    m_strip = false;
    return changed;
}

//=============================================================================================================

bool PanelDock::move(const std::string& panel, int group, int index, bool own_group)
{
    const int from = group_of(panel);
    if (from < 0) {
        return false;
    }
    // Into its own group again, alone there: nothing to do
    if (m_groups[static_cast<std::size_t>(from)].panels.size() == 1 && ((!own_group && group == from) || (own_group && (group == from || group == from + 1)))) {
        return false;
    }
    const std::vector<DockGroup> before = m_groups;
    // Out of its group first; a group left empty goes, which moves the groups below it up
    DockGroup& source = m_groups[static_cast<std::size_t>(from)];
    const auto at = std::ranges::find(source.panels, panel);
    const int oldIndex = static_cast<int>(at - source.panels.begin());
    source.panels.erase(at);
    if (source.active == panel) {
        source.active = source.panels.empty() ? std::string() : source.panels.front();
    }
    const bool sourceGone = source.panels.empty();
    if (own_group) {
        if (sourceGone && group > from) {
            --group;
        }
        if (sourceGone) {
            m_groups.erase(m_groups.begin() + from);
        }
        group = std::clamp(group, 0, static_cast<int>(m_groups.size()));
        m_groups.insert(m_groups.begin() + group, DockGroup{{panel}, panel, false, 1.0});
    } else {
        if (sourceGone && group > from) {
            --group;
        }
        if (sourceGone) {
            m_groups.erase(m_groups.begin() + from);
        }
        if (m_groups.empty()) {
            m_groups.push_back(DockGroup{});
        }
        group = std::clamp(group, 0, static_cast<int>(m_groups.size()) - 1);
        DockGroup& target = m_groups[static_cast<std::size_t>(group)];
        // Within its own group a tab dropped behind itself keeps its place
        if (group == from && !sourceGone && index > oldIndex) {
            --index;
        }
        const int count = static_cast<int>(target.panels.size());
        const int position = index < 0 || index > count ? count : index;
        target.panels.insert(target.panels.begin() + position, panel);
        target.active = panel;
        target.collapsed = false;
    }
    tidy();
    return m_groups != before;
}

//=============================================================================================================

bool PanelDock::set_collapsed(int group, bool collapsed)
{
    if (group < 0 || group >= static_cast<int>(m_groups.size()) || m_groups[static_cast<std::size_t>(group)].collapsed == collapsed) {
        return false;
    }
    m_groups[static_cast<std::size_t>(group)].collapsed = collapsed;
    return true;
}

//=============================================================================================================

bool PanelDock::set_weight(int group, double weight)
{
    if (group < 0 || group >= static_cast<int>(m_groups.size())) {
        return false;
    }
    weight = std::clamp(weight, 0.1, 10.0);
    double& current = m_groups[static_cast<std::size_t>(group)].weight;
    if (std::abs(current - weight) < 1e-9) {
        return false;
    }
    current = weight;
    return true;
}

//=============================================================================================================

bool PanelDock::set_width(double width)
{
    width = std::round(std::clamp(width, minimum_width, maximum_width));
    if (width == m_width) {
        return false;
    }
    m_width = width;
    return true;
}

//=============================================================================================================

bool PanelDock::set_strip(bool strip)
{
    if (strip == m_strip) {
        return false;
    }
    m_strip = strip;
    return true;
}

//=============================================================================================================

std::vector<DockGroupSlot> PanelDock::arrange(const Rect& rect, const std::function<bool(const std::string&)>& available) const
{
    std::vector<DockGroupSlot> slots;
    for (std::size_t g = 0; g < m_groups.size(); ++g) {
        DockGroupSlot slot;
        slot.group = static_cast<int>(g);
        for (const std::string& panel : m_groups[g].panels) {
            if (!available || available(panel)) {
                slot.panels.push_back(panel);
            }
        }
        if (slot.panels.empty()) {
            continue;
        }
        const DockGroup& group = m_groups[g];
        slot.active = std::ranges::find(slot.panels, group.active) != slot.panels.end() ? group.active : slot.panels.front();
        slot.collapsed = group.collapsed;
        slots.push_back(std::move(slot));
    }
    if (slots.empty()) {
        return slots;
    }
    // The open groups share what the headers leave by their weights
    double weights = 0.0;
    for (const DockGroupSlot& slot : slots) {
        if (!slot.collapsed) {
            weights += m_groups[static_cast<std::size_t>(slot.group)].weight;
        }
    }
    const double room = std::max(0.0, rect.height - header_height * static_cast<double>(slots.size()));
    double y = rect.y;
    for (std::size_t i = 0; i < slots.size(); ++i) {
        DockGroupSlot& slot = slots[i];
        slot.header = Rect{rect.x, y, rect.width, header_height};
        y += header_height;
        double height = 0.0;
        if (!slot.collapsed && weights > 0.0) {
            height = std::floor(room * m_groups[static_cast<std::size_t>(slot.group)].weight / weights);
        }
        // The last open group takes what rounding left
        const bool lastOpen = !slot.collapsed && std::none_of(slots.begin() + static_cast<std::ptrdiff_t>(i) + 1, slots.end(), [](const DockGroupSlot& s) { return !s.collapsed; });
        if (lastOpen) {
            height = std::max(0.0, rect.bottom() - y - header_height * static_cast<double>(slots.size() - i - 1));
        }
        slot.content = slot.collapsed ? Rect{rect.x, y, rect.width, 0.0} : Rect{rect.x, y, rect.width, height};
        y += slot.content.height;
    }
    return slots;
}

//=============================================================================================================

JSONObject PanelDock::to_json() const
{
    JSONArray groups;
    for (const DockGroup& group : m_groups) {
        JSONArray panels;
        for (const std::string& panel : group.panels) {
            panels.append(panel);
        }
        groups.append(JSONObject{{"panels", panels}, {"active", group.active}, {"collapsed", group.collapsed}, {"weight", group.weight}});
    }
    return JSONObject{{"groups", groups}, {"width", m_width}, {"strip", m_strip}};
}

//=============================================================================================================

bool PanelDock::from_json(const JSONObject& json)
{
    if (!json["groups"].is_array()) {
        return false;
    }
    std::vector<DockGroup> groups;
    std::set<std::string> seen;
    for (const JSONValue& value : json["groups"].to_array()) {
        DockGroup group;
        for (const JSONValue& panel : value["panels"].to_array(JSONArray())) {
            const std::string id = panel.to_std_string();
            if (!id.empty() && seen.insert(id).second) {
                group.panels.push_back(id);
            }
        }
        group.active = value["active"].to_std_string();
        group.collapsed = value["collapsed"].to_bool(false);
        group.weight = std::clamp(value["weight"].to_double(1.0), 0.1, 10.0);
        if (!group.panels.empty()) {
            groups.push_back(std::move(group));
        }
    }
    // A panel of the default the arrangement does not name stays where the default has it
    for (std::size_t g = 0; g < m_default.size(); ++g) {
        for (const std::string& panel : m_default[g].panels) {
            if (!seen.contains(panel)) {
                if (groups.empty()) {
                    groups.push_back(DockGroup{});
                }
                groups[std::min(g, groups.size() - 1)].panels.push_back(panel);
                seen.insert(panel);
            }
        }
    }
    m_groups = std::move(groups);
    m_width = std::clamp(json["width"].to_double(default_width), minimum_width, maximum_width);
    m_strip = json["strip"].to_bool(false);
    tidy();
    return true;
}

//=============================================================================================================

void PanelDock::tidy()
{
    std::erase_if(m_groups, [](const DockGroup& group) { return group.panels.empty(); });
    for (DockGroup& group : m_groups) {
        if (std::ranges::find(group.panels, group.active) == group.panels.end()) {
            group.active = group.panels.front();
        }
    }
}
