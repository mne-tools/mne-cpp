//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     workbench_shell_dock.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The dock of WorkbenchShell: every panel of the window at its right, as tabs of groups stacked one above
 *           the other.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "workbench_shell.h"
#include "panel_dock.h"
#include <mne/viz/figures/canvas.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <string_view>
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

constexpr double kDockDrag = 4.0;  // Pixels a press moves before it drags
constexpr double kDropEdge = 22.0; // The top and bottom of a group's content: a tab dropped there takes a group of its own

bool starts_with(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

// Room of a tab's count of news, with its gap; none without news
double badge_width(const ChromePainter& painter, int count)
{
    if (count <= 0) {
        return 0.0;
    }
    const std::string text = count > 99 ? "99+" : std::to_string(count);
    return std::max(15.0, painter.text_width(painter.theme().font(8.5, true), text) + 8.0) + 5.0;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

const PanelDock& WorkbenchShell::dock() const noexcept
{
    return *m_dock;
}

//=============================================================================================================

void WorkbenchShell::set_panel(const std::string& id, std::string title, RenderSurfaceClient* client, std::optional<Icon> icon)
{
    if (id.empty() || id == "step" || id == "inspector") {
        return;
    }
    Panel& panel = m_panels[id];
    panel.title = std::move(title);
    if (icon) {
        panel.icon = *icon;
    } else if (const auto entry = std::ranges::find(m_rail, id, &RailEntry::id); entry != m_rail.end()) {
        panel.icon = entry->icon;
    }
    if (panel.client != client) {
        panel.client = client;
        set_child("panel:" + id, client);
    }
    if (client == nullptr) {
        panel.requested = false;
    }
    // A panel the dock does not have yet comes into its top group and shows, e.g. Help opened from the rail
    if (m_dock->group_of(id) < 0) {
        m_dock->add(id, 0);
        m_dock->show(id);
        dock_changed(false);
        notify_panels();
    }
    invalidate("dock");
    invalidate("rail");
    request_update();
}

//=============================================================================================================

void WorkbenchShell::remove_panel(const std::string& id)
{
    if (id == "step") {
        set_side_collapsed(true);
        report_command("arrange.side_panel");
        return;
    }
    if (id == "inspector") {
        set_inspector_shown(false);
        report_command("arrange.inspector");
        return;
    }
    const auto it = m_panels.find(id);
    if (it == m_panels.end() || it->second.rail) {
        return;
    }
    set_child("panel:" + id, nullptr);
    m_panels.erase(it);
    m_dock->remove(id);
    dock_changed(false);
    notify_panels();
}

//=============================================================================================================

void WorkbenchShell::clear_panels()
{
    for (auto& [id, panel] : m_panels) {
        if (panel.client != nullptr) {
            set_child("panel:" + id, nullptr);
            panel.client = nullptr;
            panel.requested = false;
        }
    }
}

//=============================================================================================================

bool WorkbenchShell::show_panel(const std::string& id)
{
    if (id == "step") {
        if (!m_sideRequested) {
            return false;
        }
        if (m_sideCollapsed) {
            set_side_collapsed(false);
            report_command("arrange.side_panel");
        }
    } else if (id == "inspector") {
        if (!inspector_shown()) {
            set_inspector_shown(true);
            report_command("arrange.inspector");
        }
    } else if (!m_panels.contains(id)) {
        return false;
    }
    if (m_dock->group_of(id) < 0) {
        m_dock->add(id, 0);
    }
    if (m_dock->show(id)) {
        dock_changed(false);
    }
    invalidate("dock");
    request_update();
    return true;
}

//=============================================================================================================

bool WorkbenchShell::arrange_dock(const std::function<bool(PanelDock&)>& change)
{
    if (!change || !change(*m_dock)) {
        return false;
    }
    dock_changed(true);
    return true;
}

//=============================================================================================================

void WorkbenchShell::set_dock_arrangement(const JSONObject& json)
{
    if (m_dock->from_json(json)) {
        // The panels of the rail it does not name come into the top group
        for (const auto& [id, panel] : m_panels) {
            if (panel.rail) {
                m_dock->add(id, 0);
            }
        }
        invalidate_all();
        ++m_overlayRevision;
        request_update();
    }
}

//=============================================================================================================

std::vector<std::string> WorkbenchShell::dock_panels() const
{
    std::vector<std::string> panels;
    for (const DockGroup& group : m_dock->groups()) {
        for (const std::string& panel : group.panels) {
            if (panel_available(panel)) {
                panels.push_back(panel);
            }
        }
    }
    return panels;
}

//=============================================================================================================

std::string WorkbenchShell::panel_title(const std::string& id) const
{
    if (id == "step") {
        return m_sideTitle.empty() ? std::string("Step") : m_sideTitle;
    }
    if (id == "inspector") {
        return "Inspector";
    }
    const auto it = m_panels.find(id);
    return it != m_panels.end() ? it->second.title : std::string();
}

//=============================================================================================================

Icon WorkbenchShell::panel_icon(const std::string& id) const
{
    if (id == "step") {
        return Icon::Sliders;
    }
    if (id == "inspector") {
        return Icon::Info;
    }
    const auto it = m_panels.find(id);
    return it != m_panels.end() ? it->second.icon : Icon::Layers;
}

//=============================================================================================================

RenderSurfaceClient* WorkbenchShell::panel_client(const std::string& id) const
{
    if (id == "step") {
        return m_sideRequested ? m_sideClient : nullptr;
    }
    const auto it = m_panels.find(id);
    return it != m_panels.end() ? it->second.client : nullptr;
}

//=============================================================================================================

bool WorkbenchShell::panel_shown(const std::string& id) const
{
    // In front of its open group, whatever the size of the window
    if (m_dock->strip() || !panel_available(id)) {
        return false;
    }
    const std::vector<DockGroupSlot> slots = m_dock->arrange(Rect{0.0, 0.0, PanelDock::default_width, 1000.0}, [this](const std::string& panel) { return panel_available(panel); });
    return std::ranges::any_of(slots, [&id](const DockGroupSlot& slot) { return slot.active == id && !slot.collapsed; });
}

//=============================================================================================================

int WorkbenchShell::subscribe_panels(std::function<void()> listener)
{
    const int handle = m_nextPanelListener++;
    m_panelListeners.emplace(handle, std::move(listener));
    return handle;
}

//=============================================================================================================

void WorkbenchShell::unsubscribe_panels(int handle)
{
    m_panelListeners.erase(handle);
}

//=============================================================================================================

void WorkbenchShell::notify_panels()
{
    // A copy: a listener may subscribe or unsubscribe
    const std::map<int, std::function<void()>> listeners = m_panelListeners;
    for (const auto& [handle, listener] : listeners) {
        if (listener) {
            listener();
        }
    }
}

//=============================================================================================================

bool WorkbenchShell::panel_closable(const std::string& id) const
{
    // The step's panel collapses (its step brings it back), the inspector closes, a panel of the application goes;
    // the panels of the rail stay
    if (id == "step" || id == "inspector") {
        return true;
    }
    const auto it = m_panels.find(id);
    return it != m_panels.end() && !it->second.rail;
}

//=============================================================================================================

bool WorkbenchShell::panel_available(const std::string& id) const
{
    if (id == "step") {
        return m_sideClient != nullptr && m_sideRequested && !m_sideCollapsed;
    }
    if (id == "inspector") {
        return m_inspectorTarget > 0.0;
    }
    return m_panels.contains(id);
}

//=============================================================================================================

double WorkbenchShell::dock_width() const
{
    const bool any = std::ranges::any_of(m_dock->groups(), [this](const DockGroup& group) {
        return std::ranges::any_of(group.panels, [this](const std::string& panel) { return panel_available(panel); });
    });
    if (!any) {
        return 0.0;
    }
    if (m_dock->strip()) {
        return PanelDock::strip_width;
    }
    // Never more than half the window: the views keep their room
    return std::min(m_dock->width(), std::max(PanelDock::minimum_width, std::floor(m_width * 0.5)));
}

//=============================================================================================================

std::vector<DockGroupSlot> WorkbenchShell::dock_slots(const Rect& dock) const
{
    if (dock.width < 2.0 || m_dock->strip()) {
        return {};
    }
    // Right of the dock's left border
    return m_dock->arrange(Rect{dock.x + 1.0, dock.y, dock.width - 1.0, dock.height}, [this](const std::string& panel) { return panel_available(panel); });
}

//=============================================================================================================

void WorkbenchShell::dock_changed(bool arranged)
{
    invalidate_all();
    ++m_overlayRevision;
    request_update();
    // The owner of the layout remembers the dock; an arrangement can be undone, a tab shown cannot
    report_command(arranged ? "dock.arranged" : "dock.shown");
}

//=============================================================================================================

void WorkbenchShell::request_panels()
{
    if (m_dock->strip()) {
        return;
    }
    // A panel of the rail shown for the first time asks the application for its content, as its entry did; the
    // panels in front, whatever the size of the window
    std::vector<std::string> wanted;
    for (const DockGroupSlot& slot : m_dock->arrange(Rect{0.0, 0.0, PanelDock::default_width, 1000.0}, [this](const std::string& panel) { return panel_available(panel); })) {
        const auto it = m_panels.find(slot.active);
        if (!slot.collapsed && it != m_panels.end() && it->second.rail && it->second.client == nullptr && !it->second.requested) {
            it->second.requested = true;
            wanted.push_back(slot.active);
        }
    }
    // The application may change the panels while it answers
    for (const std::string& panel : wanted) {
        report_command("rail." + panel);
    }
}

//=============================================================================================================

bool WorkbenchShell::drag_dock(const PointerEvent& event)
{
    const Point p{event.x, event.y};
    if (event.type == PointerEvent::Type::Press && event.button == MouseButton::Left) {
        const HitRegion* region = region_at(p);
        if (region == nullptr || layer_of(region->id) != "dock") {
            return false;
        }
        DockDrag drag;
        drag.start = p;
        drag.at = p;
        if (starts_with(region->id, "dock.tab.")) {
            drag.kind = "tab";
            drag.panel = region->id.substr(9);
        } else if (starts_with(region->id, "dock.split.")) {
            drag.kind = "split";
            drag.group = std::atoi(region->id.substr(11).c_str());
            const std::vector<DockGroupSlot> slots = dock_slots(areas().dock);
            const auto upper = std::ranges::find(slots, drag.group, &DockGroupSlot::group);
            const auto lower = upper != slots.end() ? std::find_if(std::next(upper), slots.end(), [](const DockGroupSlot& s) { return !s.collapsed; }) : slots.end();
            if (upper == slots.end() || lower == slots.end()) {
                return false;
            }
            drag.first = upper->content.height;
            drag.second = lower->content.height;
            drag.panel = std::to_string(lower->group);
        } else if (region->id == "dock.edge") {
            drag.kind = "edge";
            drag.first = m_dock->width();
        } else {
            return false;
        }
        m_dockDrag = drag;
        // The press goes on as a click, unless the pointer moves
        return false;
    }
    if (m_dockDrag.kind.empty()) {
        return false;
    }
    if (event.type == PointerEvent::Type::Move) {
        if (event.buttons == MouseButtons::None) {
            m_dockDrag = DockDrag{};
            return false;
        }
        if (!m_dockDrag.active && std::hypot(p.x - m_dockDrag.start.x, p.y - m_dockDrag.start.y) <= kDockDrag) {
            return false;
        }
        m_dockDrag.active = true;
        m_dockDrag.at = p;
        m_pressed.clear();
        if (m_dockDrag.kind == "split") {
            // The edge follows the pointer; the two groups keep their sum
            const double total = m_dockDrag.first + m_dockDrag.second;
            const double upper = std::clamp(m_dockDrag.first + (p.y - m_dockDrag.start.y), PanelDock::minimum_content, std::max(PanelDock::minimum_content, total - PanelDock::minimum_content));
            const int lower = std::atoi(m_dockDrag.panel.c_str());
            const double sum = m_dock->groups()[static_cast<std::size_t>(m_dockDrag.group)].weight + m_dock->groups()[static_cast<std::size_t>(lower)].weight;
            m_dock->set_weight(m_dockDrag.group, sum * upper / total);
            m_dock->set_weight(lower, sum * (total - upper) / total);
            invalidate_all();
        } else if (m_dockDrag.kind == "edge") {
            if (m_dock->set_width(m_dockDrag.first + (m_dockDrag.start.x - p.x))) {
                invalidate_all();
            }
        } else {
            invalidate("dock");
        }
        if (RenderSurface* host = surface()) {
            host->set_cursor(m_dockDrag.kind == "split" ? CursorShape::SizeVertical : m_dockDrag.kind == "edge" ? CursorShape::SizeHorizontal
                                                                                                                : CursorShape::SizeAll);
        }
        request_update();
        return true;
    }
    if (event.type == PointerEvent::Type::Release) {
        const DockDrag drag = std::exchange(m_dockDrag, DockDrag{});
        if (!drag.active) {
            return false;
        }
        m_pressed.clear();
        if (drag.kind == "tab") {
            m_dockDrag = drag;
            finish_dock_drag(p);
            m_dockDrag = DockDrag{};
        } else {
            dock_changed(true);
        }
        if (RenderSurface* host = surface()) {
            host->set_cursor(CursorShape::Default);
        }
        invalidate("dock");
        return true;
    }
    return false;
}

//=============================================================================================================

std::optional<WorkbenchShell::DockDrop> WorkbenchShell::dock_drop_at(Point p) const
{
    const Areas a = areas();
    if (!a.dock.contains(p) || m_dock->strip()) {
        return std::nullopt;
    }
    const std::vector<DockGroupSlot> slots = dock_slots(a.dock);
    for (const DockGroupSlot& slot : slots) {
        const DockGroup& group = m_dock->groups()[static_cast<std::size_t>(slot.group)];
        if (slot.header.contains(p)) {
            // Behind the tabs left of the pointer
            std::size_t shown = 0;
            double x = slot.header.x + 6.0;
            for (const std::string& panel : slot.panels) {
                const auto tab = m_dockTabs.find(panel);
                if (tab == m_dockTabs.end() || tab->second.center().x > p.x) {
                    break;
                }
                x = tab->second.right();
                ++shown;
            }
            int index = static_cast<int>(group.panels.size());
            if (shown < slot.panels.size()) {
                index = static_cast<int>(std::ranges::find(group.panels, slot.panels[shown]) - group.panels.begin());
            }
            return DockDrop{slot.group, index, false, Rect{x - 1.0, slot.header.y + 6.0, 3.0, slot.header.height - 12.0}};
        }
        const Rect content = slot.content;
        if (slot.collapsed || !content.contains(p)) {
            continue;
        }
        if (p.y < content.y + kDropEdge) {
            return DockDrop{slot.group, -1, true, Rect{content.x, slot.header.y - 1.5, content.width, 3.0}};
        }
        if (p.y > content.bottom() - kDropEdge) {
            return DockDrop{slot.group + 1, -1, true, Rect{content.x, content.bottom() - 1.5, content.width, 3.0}};
        }
        return DockDrop{slot.group, -1, false, content.adjusted(3.0, 3.0, -3.0, -3.0)};
    }
    // Below the last group: a group of its own at the bottom
    if (!slots.empty()) {
        const Rect last{slots.back().header.x, slots.back().content.bottom(), slots.back().header.width, a.dock.bottom() - slots.back().content.bottom()};
        if (last.height > 0.0 && last.contains(p)) {
            return DockDrop{static_cast<int>(m_dock->groups().size()), -1, true, Rect{last.x, last.y - 1.5, last.width, 3.0}};
        }
    }
    return std::nullopt;
}

//=============================================================================================================

void WorkbenchShell::finish_dock_drag(Point p)
{
    const std::optional<DockDrop> drop = dock_drop_at(p);
    if (!drop) {
        return;
    }
    const std::string panel = m_dockDrag.panel;
    arrange_dock([&](PanelDock& dock) { return dock.move(panel, drop->group, drop->index, drop->own_group); });
}

//=============================================================================================================

DisplayList WorkbenchShell::draw_dock(const Rect& r)
{
    HitRegions& regions = m_layerRegions["dock"];
    regions.clear();
    m_dockTabs.clear();
    const Theme& t = m_theme;
    Canvas canvas(std::max(1.0, r.width), std::max(1.0, r.height), t.surface_sunken);
    canvas.set_antialiasing(true);
    canvas.translate(-r.x, -r.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_line({r.x + 0.5, r.y}, {r.x + 0.5, r.bottom()});
    // The left edge widens and narrows the open dock
    if (!m_dock->strip()) {
        regions.add(HitRegion{Rect{r.x - 1.0, r.y, 5.0, r.height}, "dock.edge", "Drag to widen or narrow the panels", false, CursorShape::SizeHorizontal});
    }

    if (m_dock->strip()) {
        // Collapsed to the panels' icons; a click opens the dock with that panel
        double y = r.y + 8.0;
        const Rect expand{r.center().x - 15.0, y, 30.0, 30.0};
        painter.icon_button(expand, Icon::ChevronLeft, control_state("dock.toggle"));
        regions.add(HitRegion{expand, "dock.toggle", std::format("Open the panels ({})", shortcut_label(dock_shortcut)), true});
        y += 38.0;
        canvas.set_pen(Pen{t.separator, 1.0});
        canvas.draw_line({r.x + 8.0, y - 4.5}, {r.right() - 8.0, y - 4.5});
        for (const std::string& panel : dock_panels()) {
            const Rect cell{r.center().x - 15.0, y, 30.0, 30.0};
            const std::string id = "dock.strip." + panel;
            const ControlState s = control_state(id);
            if (s.hovered) {
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(t.hover));
                canvas.draw_rounded_rect(cell, t.radius_medium, t.radius_medium);
            }
            painter.icon(panel_icon(panel), Rect{cell.center().x - 9.0, cell.center().y - 9.0, 18.0, 18.0}, s.hovered ? t.text : t.muted_text);
            if (panel == "inspector" && m_inspectorUnseen) {
                canvas.set_pen(Pen{t.surface_sunken, 2.0});
                canvas.set_brush(Brush::solid(t.accent));
                canvas.draw_ellipse({cell.right() - 5.0, cell.y + 5.0}, 3.5, 3.5);
            }
            regions.add(HitRegion{cell, id, panel_title(panel), true});
            y += 34.0;
        }
        return canvas.take();
    }

    const std::vector<DockGroupSlot> slots = dock_slots(r);
    const Font tabFont = t.font(t.caption_font_size + 1.0);
    const Font activeFont = t.font(t.caption_font_size + 1.0, true);
    for (std::size_t i = 0; i < slots.size(); ++i) {
        const DockGroupSlot& slot = slots[i];
        const Rect& h = slot.header;
        if (i > 0) {
            canvas.set_pen(Pen{t.border, 1.0});
            canvas.draw_line({h.x, h.y + 0.5}, {h.right(), h.y + 0.5});
        }
        // At the right: the group's collapse button, and in the top group the dock's
        double right = h.right() - 4.0;
        const Rect chevron{right - 24.0, h.center().y - 12.0, 24.0, 24.0};
        const std::string groupId = "dock.group." + std::to_string(slot.group);
        painter.icon_button(chevron, slot.collapsed ? Icon::ChevronLeft : Icon::ChevronDown, control_state(groupId));
        regions.add(HitRegion{chevron, groupId, slot.collapsed ? "Open this group" : "Collapse this group to its tabs", true});
        right = chevron.x - 2.0;
        if (i == 0) {
            const Rect collapse{right - 24.0, h.center().y - 12.0, 24.0, 24.0};
            painter.icon_button(collapse, Icon::ChevronRight, control_state("dock.toggle"));
            regions.add(HitRegion{collapse, "dock.toggle", std::format("Collapse the panels to their icons ({})", shortcut_label(dock_shortcut)), true});
            right = collapse.x - 2.0;
        }

        // The tabs: icon and title, the shown one raised onto the panel. Too many for the width: the others show their
        // icons alone, named in their tooltips, and the shown one elides its title last
        const double room = std::max(0.0, right - h.x - 8.0);
        std::vector<double> widths;
        double total = 0.0;
        for (const std::string& panel : slot.panels) {
            const bool closable = panel_closable(panel);
            const auto it = m_panels.find(panel);
            const double w = 12.0 + 16.0 + 6.0 + painter.text_width(panel == slot.active ? activeFont : tabFont, panel_title(panel)) + (closable ? 20.0 : 10.0) +
                (it != m_panels.end() ? badge_width(painter, it->second.badge) : 0.0);
            widths.push_back(w);
            total += w + 2.0;
        }
        std::vector<bool> iconOnly(slot.panels.size(), false);
        if (total > room) {
            constexpr double kIconTab = 32.0;
            double others = 0.0;
            for (std::size_t k = 0; k < slot.panels.size(); ++k) {
                if (slot.panels[k] != slot.active) {
                    iconOnly[k] = true;
                    widths[k] = kIconTab;
                    others += kIconTab + 2.0;
                }
            }
            for (std::size_t k = 0; k < slot.panels.size(); ++k) {
                if (slot.panels[k] == slot.active) {
                    widths[k] = std::max(kIconTab, std::min(widths[k], room - others - 2.0));
                    iconOnly[k] = widths[k] < 72.0;
                }
            }
        }
        double x = h.x + 6.0;
        for (std::size_t k = 0; k < slot.panels.size(); ++k) {
            const std::string& panel = slot.panels[k];
            const bool active = panel == slot.active && !slot.collapsed;
            const Rect tab{x, h.y + 5.0, std::min(widths[k], std::max(0.0, right - x)), h.height - 5.0};
            if (tab.width < 24.0) {
                break;
            }
            const std::string id = "dock.tab." + panel;
            const ControlState s = control_state(id);
            const auto it = m_panels.find(panel);
            const bool closable = panel_closable(panel);
            canvas.set_pen(active ? Pen{t.border, 1.0} : Pen::none());
            canvas.set_brush(Brush::solid(active ? t.surface : (s.hovered ? t.hover : Color::transparent())));
            if (active || s.hovered) {
                // Rounded at the top only: the shown tab goes on into its panel
                canvas.draw_rounded_rect(Rect{tab.x + 0.5, tab.y + 0.5, tab.width - 1.0, tab.height + 6.0}, t.radius_medium, t.radius_medium);
            }
            const Color ink = active ? t.text : (s.hovered ? t.text : t.muted_text);
            const int news = it != m_panels.end() ? it->second.badge : 0;
            if (iconOnly[k]) {
                // The icon alone; a dot tells of news
                const Rect glyph{tab.center().x - 8.0, tab.center().y - 8.0, 16.0, 16.0};
                painter.icon(panel_icon(panel), glyph, active ? t.accent_foreground : ink);
                if (news > 0) {
                    canvas.set_pen(Pen{active ? t.surface : t.surface_sunken, 1.5});
                    canvas.set_brush(Brush::solid(t.accent));
                    canvas.draw_ellipse({glyph.right() + 1.0, glyph.y + 1.0}, 3.5, 3.5);
                }
                regions.add(HitRegion{tab, id, panel_title(panel) + (news > 0 ? std::format(" ({})", news) : std::string()) + " \xC2\xB7 drag to another group, or above or below one", true});
                m_dockTabs[panel] = tab;
                x = tab.right() + 2.0;
                continue;
            }
            painter.icon(panel_icon(panel), Rect{tab.x + 9.0, tab.center().y - 7.0, 14.0, 14.0}, active ? t.accent_foreground : ink);
            // The count of the panel's news (e.g. the alerts of a source) after its title
            const double textX = tab.x + 9.0 + 14.0 + 6.0;
            double textRight = tab.right() - (closable ? 20.0 : 8.0);
            if (news > 0 && textRight - badge_width(painter, news) - textX >= 24.0) {
                const std::string count = news > 99 ? "99+" : std::to_string(news);
                const double bw = badge_width(painter, news) - 5.0;
                const Rect badge{textRight - bw, tab.center().y - 7.5, bw, 15.0};
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(active ? t.accent : t.accent_subtle));
                canvas.draw_rounded_rect(badge, 7.5, 7.5);
                painter.text(badge, count, t.font(8.5, true), active ? t.accent_text : t.accent_foreground, Align::Center);
                textRight = badge.x - 5.0;
            }
            const std::string title = panel_title(panel);
            painter.text(Rect{textX, tab.y, std::max(0.0, textRight - textX), tab.height}, painter.elided(title, active ? activeFont : tabFont, std::max(0.0, textRight - textX)),
                         active ? activeFont : tabFont, ink);
            regions.add(HitRegion{tab, id, panel_title(panel) + " \xC2\xB7 drag to another group, or above or below one", true});
            if (closable) {
                const Rect close{tab.right() - 19.0, tab.center().y - 8.0, 16.0, 16.0};
                const ControlState cs = control_state("dock.close." + panel);
                if (cs.hovered) {
                    canvas.set_pen(Pen::none());
                    canvas.set_brush(Brush::solid(t.hover));
                    canvas.draw_rounded_rect(close, 3.0, 3.0);
                }
                painter.icon(Icon::Close, close.adjusted(3.0, 3.0, -3.0, -3.0), cs.hovered ? t.text : t.subtle_text);
                regions.add(HitRegion{close, "dock.close." + panel, "Close " + panel_title(panel), true});
            }
            m_dockTabs[panel] = tab;
            x = tab.right() + 2.0;
        }
        canvas.set_pen(Pen{t.border, 1.0});
        canvas.draw_line({h.x, h.bottom() - 0.5}, {h.right(), h.bottom() - 0.5});

        if (!slot.collapsed && slot.content.height >= 1.0) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.surface));
            canvas.draw_rect(slot.content);
            // A panel of the application before its content arrives
            const auto it = m_panels.find(slot.active);
            if (it != m_panels.end() && it->second.client == nullptr) {
                painter.text(slot.content.adjusted(16.0, 16.0, -16.0, 0.0), "Loading\xE2\x80\xA6", t.font(t.caption_font_size + 1.0), t.subtle_text, Align::Top | Align::HCenter);
            }
            // The edge to the next open group resizes both
            const auto next = std::find_if(slots.begin() + static_cast<std::ptrdiff_t>(i) + 1, slots.end(), [](const DockGroupSlot& s) { return !s.collapsed; });
            if (next != slots.end() && next == slots.begin() + static_cast<std::ptrdiff_t>(i) + 1) {
                regions.add(HitRegion{Rect{h.x, slot.content.bottom() - 3.0, h.width, 6.0}, "dock.split." + std::to_string(slot.group), "Drag to share the height", false, CursorShape::SizeVertical});
            }
        }
    }

    // Where a dragged tab goes: a line between tabs or groups, or the group it joins
    if (m_dockDrag.active && m_dockDrag.kind == "tab") {
        if (const std::optional<DockDrop> drop = dock_drop_at(m_dockDrag.at)) {
            canvas.set_pen(Pen{t.accent, drop->mark.height > 4.0 && drop->mark.width > 4.0 ? 2.0 : 0.0});
            canvas.set_brush(Brush::solid(with_alpha(t.accent, drop->mark.height > 4.0 && drop->mark.width > 4.0 ? 28 : 255)));
            canvas.draw_rounded_rect(drop->mark, 2.0, 2.0);
        }
    }
    return canvas.take();
}
