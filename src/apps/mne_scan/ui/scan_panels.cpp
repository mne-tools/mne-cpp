//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_panels.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    List panels and the About panel of the MNE Scan window.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_panels.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <format>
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

std::string lower(std::string_view text)
{
    std::string result(text);
    std::ranges::transform(result, result.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

void append_utf8(std::string& text, char32_t c)
{
    if (c < 0x80) {
        text.push_back(static_cast<char>(c));
    } else if (c < 0x800) {
        text.push_back(static_cast<char>(0xC0 | (c >> 6)));
        text.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else if (c < 0x10000) {
        text.push_back(static_cast<char>(0xE0 | (c >> 12)));
        text.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        text.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    } else {
        text.push_back(static_cast<char>(0xF0 | (c >> 18)));
        text.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
        text.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
        text.push_back(static_cast<char>(0x80 | (c & 0x3F)));
    }
}

} // namespace

//=============================================================================================================
// ScanListPanel
//=============================================================================================================

ScanListPanel::ScanListPanel(const Theme& theme, std::string name, std::string placeholder)
: ScanView(theme)
, m_name(std::move(name))
, m_placeholder(std::move(placeholder))
{
}

//=============================================================================================================

void ScanListPanel::set_rows(std::vector<ScanListRow> rows)
{
    m_rows = std::move(rows);
    changed();
}

//=============================================================================================================

void ScanListPanel::set_handler(std::function<void(const std::string& id)> handler)
{
    m_handler = std::move(handler);
}

//=============================================================================================================

void ScanListPanel::set_empty_text(std::string text)
{
    m_empty = std::move(text);
    changed();
}

//=============================================================================================================

bool ScanListPanel::choose(const std::string& id)
{
    const auto it = std::ranges::find(m_rows, id, &ScanListRow::id);
    if (it == m_rows.end()) {
        return false;
    }
    if (m_handler) {
        m_handler(id);
    }
    return true;
}

//=============================================================================================================

bool ScanListPanel::matches(const ScanListRow& row) const
{
    if (m_filter.empty()) {
        return true;
    }
    const std::string needle = lower(m_filter);
    return lower(row.title).find(needle) != std::string::npos || lower(row.detail).find(needle) != std::string::npos ||
        lower(row.group).find(needle) != std::string::npos;
}

//=============================================================================================================

std::string ScanListPanel::kind() const
{
    return m_name;
}

//=============================================================================================================

JSONObject ScanListPanel::inspect() const
{
    JSONObject json = ScanView::inspect();
    JSONArray rows;
    for (const ScanListRow& row : m_rows) {
        rows.append(JSONObject{{"id", row.id}, {"title", row.title}, {"group", row.group}, {"selected", row.selected}});
    }
    json.insert("rows", rows);
    json.insert("filter", m_filter);
    return json;
}

//=============================================================================================================

bool ScanListPanel::handle_pointer(const PointerEvent& event)
{
    std::string hit;
    for (const auto& [rect, id] : m_hits) {
        if (rect.contains({event.x, event.y})) {
            hit = id;
            break;
        }
    }
    if (event.type == PointerEvent::Type::Move) {
        if (hit != m_hovered) {
            m_hovered = hit;
            changed();
        }
        return !hit.empty();
    }
    if (event.type == PointerEvent::Type::Release && event.button == MouseButton::Left && !hit.empty()) {
        choose(hit);
        return true;
    }
    return !hit.empty();
}

//=============================================================================================================

bool ScanListPanel::handle_wheel(const WheelEvent& event)
{
    const double limit = std::max(0.0, m_contentHeight - height());
    const double scroll = std::clamp(m_scroll - event.angle_delta_y / 2.0, 0.0, limit);
    if (scroll == m_scroll) {
        return false;
    }
    m_scroll = scroll;
    changed();
    return true;
}

//=============================================================================================================

bool ScanListPanel::handle_key(const KeyEvent& event)
{
    if (m_placeholder.empty()) {
        return false;
    }
    if (event.key == Key::Character && event.character >= 0x20 && !has_flag(event.modifiers, Modifier::Ctrl) && !has_flag(event.modifiers, Modifier::Meta)) {
        append_utf8(m_filter, event.character);
        changed();
        return true;
    }
    if (event.key == Key::Backspace && !m_filter.empty()) {
        while (!m_filter.empty() && (static_cast<unsigned char>(m_filter.back()) & 0xC0) == 0x80) {
            m_filter.pop_back();
        }
        if (!m_filter.empty()) {
            m_filter.pop_back();
        }
        changed();
        return true;
    }
    if (event.key == Key::Return) {
        for (const ScanListRow& row : m_rows) {
            if (matches(row)) {
                return choose(row.id);
            }
        }
    }
    return false;
}

//=============================================================================================================

std::string ScanListPanel::tooltip(double x, double y) const
{
    for (const auto& [rect, id] : m_hits) {
        if (rect.contains({x, y})) {
            const auto it = std::ranges::find(m_rows, id, &ScanListRow::id);
            return it == m_rows.end() ? std::string() : it->tooltip;
        }
    }
    return {};
}

//=============================================================================================================

void ScanListPanel::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    m_hits.clear();
    double y = area.y + 12.0 - m_scroll;
    if (!m_placeholder.empty()) {
        const Rect search{area.x + 14.0, y, area.width - 28.0, 32.0};
        canvas.set_pen(Pen{t.border, 1.0});
        canvas.set_brush(Brush::solid(t.surface_sunken));
        canvas.draw_rounded_rect(search.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
        painter.icon(Icon::Search, Rect{search.x + 10.0, search.center().y - 7.5, 15.0, 15.0}, t.muted_text);
        painter.text(Rect{search.x + 32.0, search.y, search.width - 40.0, search.height}, m_filter.empty() ? m_placeholder : m_filter, t.font(t.font_size),
                     m_filter.empty() ? t.subtle_text : t.text);
        y = search.bottom() + 14.0;
    }
    std::string group;
    bool any = false;
    for (const ScanListRow& row : m_rows) {
        if (!matches(row)) {
            continue;
        }
        any = true;
        if (row.group != group) {
            if (!group.empty()) {
                y += 10.0;
            }
            group = row.group;
            if (!group.empty()) {
                painter.text(Rect{area.x + 18.0, y, area.width - 36.0, 18.0}, group, t.font(t.caption_font_size, true), t.subtle_text);
                y += 22.0;
            }
        }
        const Rect rect{area.x + 8.0, y, area.width - 16.0, 50.0};
        if (row.selected || row.id == m_hovered) {
            canvas.set_pen(row.selected ? Pen{with_alpha(t.accent_foreground, 90), 1.0} : Pen::none());
            canvas.set_brush(Brush::solid(row.selected ? t.accent_subtle : blend_over(t.surface, t.hover)));
            canvas.draw_rounded_rect(rect.adjusted(0.5, 0.5, -0.5, -0.5), 8.0, 8.0);
        }
        const Rect icon{rect.x + 10.0, rect.center().y - 15.0, 30.0, 30.0};
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(row.selected ? t.accent : t.surface_sunken));
        canvas.draw_rounded_rect(icon, 8.0, 8.0);
        painter.icon(row.icon, icon.adjusted(7.0, 7.0, -7.0, -7.0), row.selected ? t.accent_text : t.muted_text);
        const double right = row.badge.empty() ? 30.0 : painter.text_width(t.mono_font(t.caption_font_size), row.badge) + 26.0;
        const double textWidth = rect.right() - icon.right() - 10.0 - right;
        painter.text(Rect{icon.right() + 10.0, rect.y + 8.0, textWidth, 18.0}, painter.elided(row.title, t.font(t.font_size, true), textWidth), t.font(t.font_size, true), t.text);
        painter.text(Rect{icon.right() + 10.0, rect.y + 26.0, textWidth, 16.0}, painter.elided(row.detail, t.font(t.caption_font_size + 0.5), textWidth),
                     t.font(t.caption_font_size + 0.5), t.muted_text);
        if (!row.badge.empty()) {
            painter.text(Rect{rect.right() - right, rect.y + 8.0, right - 12.0, 18.0}, row.badge, t.mono_font(t.caption_font_size), t.subtle_text, Align::Right | Align::VCenter);
        }
        if (row.status != StatusSeverity::Neutral) {
            painter.status_mark({rect.right() - 16.0, row.badge.empty() ? rect.center().y : rect.y + 34.0}, 8.0, row.status);
        }
        m_hits.emplace_back(rect, row.id);
        y += 52.0;
    }
    if (!any) {
        painter.text(Rect{area.x + 18.0, y + 8.0, area.width - 36.0, 18.0}, m_empty, t.font(t.font_size), t.subtle_text);
        y += 30.0;
    }
    m_contentHeight = y + m_scroll - area.y + 12.0;
}

//=============================================================================================================
// ScanAboutPanel
//=============================================================================================================

ScanAboutPanel::ScanAboutPanel(const Theme& theme, std::shared_ptr<const Image> logo, std::string version)
: ScanView(theme)
, m_logo(std::move(logo))
, m_version(std::move(version))
{
}

//=============================================================================================================

void ScanAboutPanel::set_contributors(const JSONObject& contributors)
{
    m_developers.clear();
    m_scientific.clear();
    for (const JSONValue& person : contributors["contributors"].to_array()) {
        const std::string name(person.is_object() ? person["name"].to_string() : person.to_string());
        if (!name.empty()) {
            m_developers.push_back(name);
        }
    }
    for (const JSONValue& person : contributors["scientific"].to_array()) {
        const std::string name(person.is_object() ? person["name"].to_string() : person.to_string());
        if (!name.empty()) {
            m_scientific.push_back(name);
        }
    }
    changed();
}

//=============================================================================================================

std::vector<std::string> ScanAboutPanel::names() const
{
    std::vector<std::string> all = m_developers;
    all.insert(all.end(), m_scientific.begin(), m_scientific.end());
    return all;
}

//=============================================================================================================

std::string ScanAboutPanel::kind() const
{
    return "about";
}

//=============================================================================================================

JSONObject ScanAboutPanel::inspect() const
{
    JSONObject json = ScanView::inspect();
    json.insert("version", m_version);
    json.insert("contributors", JSONArray::from_string_list(names()));
    return json;
}

//=============================================================================================================

bool ScanAboutPanel::handle_wheel(const WheelEvent& event)
{
    const double limit = std::max(0.0, m_contentHeight - height());
    const double scroll = std::clamp(m_scroll - event.angle_delta_y / 2.0, 0.0, limit);
    if (scroll == m_scroll) {
        return false;
    }
    m_scroll = scroll;
    changed();
    return true;
}

//=============================================================================================================

void ScanAboutPanel::paint(Canvas& canvas, const Rect& area, const ChromePainter& painter)
{
    const Theme& t = theme();
    double y = area.y + 18.0 - m_scroll;
    const double x = area.x + 18.0;
    const double w = area.width - 36.0;
    if (m_logo) {
        const Rect logo{x, y, 56.0, 56.0};
        canvas.save();
        canvas.clip_rect(logo);
        canvas.draw_image(logo, m_logo, true);
        canvas.restore();
        canvas.set_brush(Brush{});
        canvas.set_pen(Pen{t.border, 1.0});
        canvas.draw_rounded_rect(logo.adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);
    }
    painter.text(Rect{x + 70.0, y + 6.0, w - 70.0, 24.0}, "MNE Scan", t.font(t.title_font_size + 2.0, true), t.text);
    painter.text(Rect{x + 70.0, y + 32.0, w - 70.0, 18.0}, "Version " + m_version, t.mono_font(t.caption_font_size + 0.5), t.muted_text);
    y += 74.0;
    const Font body = t.font(t.font_size);
    for (const std::string& line :
         painter.wrapped("Real-time acquisition and processing of MEG, EEG, fNIRS and MRI. The acquisition runs as a service; this window attaches to it. Every action is a "
                         "command of the registry: in the palette, the menus and, when you allow it, for agents.",
                         body, w, 6)) {
        painter.text(Rect{x, y, w, 18.0}, line, body, t.muted_text);
        y += 19.0;
    }
    y += 14.0;
    const auto section = [&](const std::string& title, const std::vector<std::string>& people) {
        if (people.empty()) {
            return;
        }
        painter.text(Rect{x, y, w, 18.0}, title, t.font(t.caption_font_size, true), t.subtle_text);
        y += 24.0;
        for (const std::string& name : people) {
            painter.text(Rect{x, y, w, 18.0}, name, body, t.text);
            y += 21.0;
        }
        y += 12.0;
    };
    section("Keyboard", {"Ctrl/Cmd+K  Command palette", "1\xE2\x80\x93"
                                                        "9  Event markers",
                         "F5  Start acquisition", "Ctrl+R  Record"});
    section("Contributors of MNE Scan", m_developers);
    section("Scientific direction", m_scientific);
    painter.text(Rect{x, y, w, 18.0}, "BSD-3-Clause \xC2\xB7 mne-cpp.org", t.font(t.caption_font_size), t.subtle_text);
    y += 30.0;
    m_contentHeight = y + m_scroll - area.y;
}
