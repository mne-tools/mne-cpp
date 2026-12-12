//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     command_palette.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the CommandPalette.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "command_palette.h"
#include "chrome_painter.h"
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/text_metrics.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numeric>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

constexpr double kSearchHeight = 54.0;
constexpr double kRowHeight = 40.0;
constexpr double kHeadingHeight = 28.0;
constexpr double kFooterHeight = 34.0;
constexpr int kVisibleRows = 9;
constexpr std::size_t kMaxRecent = 6;

char lower(char c)
{
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

bool word_start(std::string_view text, std::size_t i)
{
    if (i == 0) {
        return true;
    }
    const char before = text[i - 1];
    return before == ' ' || before == '-' || before == '_' || before == '.' || before == '/' ||
        (std::isupper(static_cast<unsigned char>(text[i])) != 0 && std::islower(static_cast<unsigned char>(before)) != 0);
}

std::vector<std::string> shortcut_keys(std::string_view shortcut)
{
    std::vector<std::string> keys;
    std::size_t start = 0;
    while (start < shortcut.size()) {
        std::size_t plus = shortcut.find('+', start + 1);
        if (plus == std::string_view::npos) {
            plus = shortcut.size();
        }
        keys.emplace_back(shortcut.substr(start, plus - start));
        start = plus + 1;
    }
    return keys;
}

void pop_code_point(std::string& text)
{
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) {
        text.pop_back();
    }
    if (!text.empty()) {
        text.pop_back();
    }
}

std::string utf8(char32_t c)
{
    std::string out;
    if (c < 0x80) {
        out += static_cast<char>(c);
    } else if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (c & 0x3F));
    }
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int mne::viz::fuzzy_match_score(std::string_view query, std::string_view text)
{
    if (query.empty()) {
        return 0;
    }
    int score = 0;
    std::size_t t = 0;
    std::size_t previous = std::string_view::npos;
    for (const char q : query) {
        if (q == ' ') {
            continue;
        }
        while (t < text.size() && lower(text[t]) != lower(q)) {
            ++t;
        }
        if (t >= text.size()) {
            return -1;
        }
        score += 1;
        if (previous != std::string_view::npos && t == previous + 1) {
            score += 5;
        }
        if (word_start(text, t)) {
            score += 8;
        }
        if (t == 0) {
            score += 6;
        }
        previous = t;
        ++t;
    }
    // The query as one piece of the text, best at a word start
    std::string lowerText(text);
    std::string lowerQuery(query);
    std::ranges::transform(lowerText, lowerText.begin(), lower);
    std::ranges::transform(lowerQuery, lowerQuery.begin(), lower);
    if (const std::size_t at = lowerText.find(lowerQuery); at != std::string::npos) {
        score += 30 + (word_start(text, at) ? 15 : 0);
    }
    // Shorter texts match more specifically
    return score * 4 - static_cast<int>(std::min<std::size_t>(text.size(), 40)) / 4;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void CommandPalette::set_entries(std::vector<PaletteEntry> entries)
{
    m_entries = std::move(entries);
    filter();
}

//=============================================================================================================

void CommandPalette::note_used(const std::string& id)
{
    std::erase(m_recent, id);
    m_recent.insert(m_recent.begin(), id);
    if (m_recent.size() > kMaxRecent) {
        m_recent.resize(kMaxRecent);
    }
    filter();
}

//=============================================================================================================

void CommandPalette::open()
{
    m_open = true;
    m_query.clear();
    m_composition.clear();
    filter();
}

//=============================================================================================================

void CommandPalette::set_composition(std::string text)
{
    if (text != m_composition) {
        m_composition = std::move(text);
        ++m_revision;
    }
}

//=============================================================================================================

Rect CommandPalette::search_rect() const
{
    return Rect{m_card.x, m_card.y, m_card.width, kSearchHeight};
}

//=============================================================================================================

void CommandPalette::close()
{
    m_open = false;
    m_composition.clear();
    m_hovered = -1;
    ++m_revision;
}

//=============================================================================================================

void CommandPalette::set_query(std::string query)
{
    m_query = std::move(query);
    filter();
}

//=============================================================================================================

void CommandPalette::filter()
{
    m_results.clear();
    m_headings.clear();
    const auto recency = [this](const std::string& id) {
        const auto it = std::ranges::find(m_recent, id);
        return it == m_recent.end() ? static_cast<int>(kMaxRecent) : static_cast<int>(it - m_recent.begin());
    };
    if (m_query.empty()) {
        for (const std::string& id : m_recent) {
            const auto it = std::ranges::find(m_entries, id, &PaletteEntry::id);
            if (it != m_entries.end()) {
                m_results.push_back(static_cast<int>(it - m_entries.begin()));
                m_headings.emplace_back("Recent");
            }
        }
        // The other entries grouped, groups in order of first appearance
        std::vector<std::string> groups;
        for (const PaletteEntry& entry : m_entries) {
            if (std::ranges::find(groups, entry.group) == groups.end()) {
                groups.push_back(entry.group);
            }
        }
        for (const std::string& group : groups) {
            for (std::size_t i = 0; i < m_entries.size(); ++i) {
                if (m_entries[i].group == group && recency(m_entries[i].id) == static_cast<int>(kMaxRecent)) {
                    m_results.push_back(static_cast<int>(i));
                    m_headings.push_back(group);
                }
            }
        }
    } else {
        std::vector<std::pair<int, int>> scored;
        for (std::size_t i = 0; i < m_entries.size(); ++i) {
            const PaletteEntry& entry = m_entries[i];
            int score = fuzzy_match_score(m_query, entry.label);
            score = score >= 0 ? score + 20 : score;
            score = std::max(score, fuzzy_match_score(m_query, entry.group));
            score = std::max(score, fuzzy_match_score(m_query, entry.group + " " + entry.label));
            for (const std::string& keyword : entry.keywords) {
                score = std::max(score, fuzzy_match_score(m_query, keyword));
            }
            if (score >= 0) {
                scored.emplace_back(score, static_cast<int>(i));
            }
        }
        std::ranges::stable_sort(scored, [&](const auto& a, const auto& b) {
            if (a.first != b.first) {
                return a.first > b.first;
            }
            return recency(m_entries[static_cast<std::size_t>(a.second)].id) < recency(m_entries[static_cast<std::size_t>(b.second)].id);
        });
        for (const auto& [score, index] : scored) {
            m_results.push_back(index);
            m_headings.emplace_back();
        }
    }
    m_selected = m_results.empty() ? -1 : 0;
    m_first = 0;
    m_hovered = -1;
    ++m_revision;
}

//=============================================================================================================

const PaletteEntry* CommandPalette::selected_entry() const
{
    if (m_selected < 0 || m_selected >= static_cast<int>(m_results.size())) {
        return nullptr;
    }
    return &m_entries[static_cast<std::size_t>(m_results[static_cast<std::size_t>(m_selected)])];
}

//=============================================================================================================

void CommandPalette::move_selection(int step)
{
    if (m_results.empty()) {
        return;
    }
    m_selected = std::clamp(m_selected + step, 0, static_cast<int>(m_results.size()) - 1);
    reveal_selection();
    ++m_revision;
}

//=============================================================================================================

void CommandPalette::reveal_selection()
{
    // Rows are results and headings; keep the selected result within the visible window
    std::vector<int> rowOfResult(m_results.size(), 0);
    int row = 0;
    for (std::size_t i = 0; i < m_results.size(); ++i) {
        if (!m_headings[i].empty() && (i == 0 || m_headings[i] != m_headings[i - 1])) {
            ++row;
        }
        rowOfResult[i] = row++;
    }
    if (m_selected < 0) {
        return;
    }
    const int target = rowOfResult[static_cast<std::size_t>(m_selected)];
    if (target < m_first + 1) {
        m_first = std::max(0, target - 1);
    } else if (target >= m_first + kVisibleRows) {
        m_first = target - kVisibleRows + 1;
    }
    if (m_selected == 0) {
        m_first = 0;
    }
}

//=============================================================================================================

std::vector<CommandPalette::Row> CommandPalette::visible_rows() const
{
    std::vector<Row> all;
    for (std::size_t i = 0; i < m_results.size(); ++i) {
        if (!m_headings[i].empty() && (i == 0 || m_headings[i] != m_headings[i - 1])) {
            all.push_back(Row{-1, m_headings[i], {}});
        }
        all.push_back(Row{static_cast<int>(i), {}, {}});
    }
    std::vector<Row> rows;
    double y = m_card.y + kSearchHeight + 6.0;
    for (int r = m_first; r < static_cast<int>(all.size()) && static_cast<int>(rows.size()) < kVisibleRows; ++r) {
        Row row = all[static_cast<std::size_t>(r)];
        const double h = row.result < 0 ? kHeadingHeight : kRowHeight;
        row.rect = Rect{m_card.x + 8.0, y, m_card.width - 16.0, h};
        y += h;
        rows.push_back(std::move(row));
    }
    return rows;
}

//=============================================================================================================

Rect CommandPalette::layout(const Rect& window)
{
    const double width = std::min(660.0, window.width - 64.0);
    // As tall as its rows, at least three
    int rows = 0;
    double list = 0.0;
    for (std::size_t i = 0; i < m_results.size() && rows < kVisibleRows; ++i) {
        if (!m_headings[i].empty() && (i == 0 || m_headings[i] != m_headings[i - 1]) && rows + 1 < kVisibleRows) {
            list += kHeadingHeight;
            ++rows;
        }
        list += kRowHeight;
        ++rows;
    }
    list = std::max(list, 3.0 * kRowHeight);
    const double height = kSearchHeight + 6.0 + list + 6.0 + kFooterHeight;
    m_card = Rect{std::round(window.x + (window.width - width) / 2.0), std::round(window.y + std::max(40.0, window.height * 0.13)), width, height};
    return m_card;
}

//=============================================================================================================

std::string CommandPalette::handle_key(const KeyEvent& event)
{
    if (!m_open) {
        return {};
    }
    switch (event.key) {
        case Key::Escape:
            close();
            return {};
        case Key::Up:
            move_selection(-1);
            return {};
        case Key::Down:
            move_selection(1);
            return {};
        case Key::PageUp:
            move_selection(-kVisibleRows + 1);
            return {};
        case Key::PageDown:
            move_selection(kVisibleRows - 1);
            return {};
        case Key::Home:
            move_selection(-static_cast<int>(m_results.size()));
            return {};
        case Key::End:
            move_selection(static_cast<int>(m_results.size()));
            return {};
        case Key::Backspace:
            pop_code_point(m_query);
            filter();
            return {};
        case Key::Return: {
            const PaletteEntry* entry = selected_entry();
            if (!entry || !entry->enabled) {
                return {};
            }
            std::string id = entry->id;
            note_used(id);
            close();
            return id;
        }
        case Key::Character:
            if (!has_flag(event.modifiers, Modifier::Ctrl) && !has_flag(event.modifiers, Modifier::Meta) && event.character >= 0x20) {
                m_query += utf8(event.character);
                m_composition.clear();
                filter();
            }
            return {};
        default:
            return {};
    }
}

//=============================================================================================================

std::string CommandPalette::handle_pointer(const PointerEvent& event)
{
    if (!m_open) {
        return {};
    }
    const Point p{event.x, event.y};
    int over = -1;
    for (const Row& row : visible_rows()) {
        if (row.result >= 0 && row.rect.contains(p)) {
            over = row.result;
        }
    }
    if (event.type == PointerEvent::Type::Move) {
        if (over != m_hovered) {
            m_hovered = over;
            ++m_revision;
        }
        return {};
    }
    if (event.type == PointerEvent::Type::Press && !m_card.contains(p)) {
        close();
        return {};
    }
    if (event.type == PointerEvent::Type::Release && over >= 0) {
        m_selected = over;
        const PaletteEntry* entry = selected_entry();
        ++m_revision;
        if (entry && entry->enabled) {
            std::string id = entry->id;
            note_used(id);
            close();
            return id;
        }
    }
    return {};
}

//=============================================================================================================

DisplayList CommandPalette::draw(const Rect& layer, const Theme& theme, const TextMetrics& metrics) const
{
    const Theme& t = theme;
    Canvas canvas(layer.width, layer.height);
    canvas.set_antialiasing(true);
    canvas.translate(-layer.x, -layer.y);
    const ChromePainter painter(canvas, t, metrics);
    painter.surface(m_card, t.radius_large, t.surface_raised, t.border, Theme::Elevation::Modal);

    // Search field
    const Rect search{m_card.x, m_card.y, m_card.width, kSearchHeight};
    painter.icon(Icon::Search, Rect{search.x + 20.0, search.center().y - 10.0, 20.0, 20.0}, t.accent_foreground);
    const Font queryFont = t.font(t.title_font_size);
    const double textX = search.x + 54.0;
    if (m_query.empty() && m_composition.empty()) {
        painter.text(Rect{textX, search.y, search.width - 140.0, search.height}, "Type a command or search\xE2\x80\xA6", queryFont, t.subtle_text);
        canvas.set_pen(Pen{t.accent_foreground, 1.5});
        canvas.draw_line({textX - 1.0, search.center().y - 10.0}, {textX - 1.0, search.center().y + 10.0});
    } else {
        painter.text(Rect{textX, search.y, search.width - 140.0, search.height}, m_query + m_composition, queryFont, t.text);
        const double caret = std::min(textX + metrics.advance(queryFont, m_query + m_composition) + 2.0, search.right() - 90.0);
        if (!m_composition.empty()) {
            // The composition of the input method, underlined until it is committed
            const double start = std::min(textX + metrics.advance(queryFont, m_query), caret);
            canvas.set_pen(Pen{t.accent_foreground, 1.0});
            canvas.draw_line({start, search.center().y + 12.0}, {caret - 2.0, search.center().y + 12.0});
        }
        canvas.set_pen(Pen{t.accent_foreground, 1.5});
        canvas.draw_line({caret, search.center().y - 10.0}, {caret, search.center().y + 10.0});
    }
    const double esc = painter.keycap_width("Esc");
    painter.keycap(Rect{search.right() - 20.0 - esc, search.center().y - 10.0, esc, 20.0}, "Esc");
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.draw_line({m_card.x, search.bottom() - 0.5}, {m_card.right(), search.bottom() - 0.5});

    // Results
    const Font labelFont = t.font(t.font_size + 0.5);
    const Font descriptionFont = t.font(t.font_size - 0.5);
    const Font headingFont = t.font(t.caption_font_size, true);
    const std::vector<Row> rows = visible_rows();
    if (rows.empty()) {
        painter.text(Rect{m_card.x, search.bottom() + 40.0, m_card.width, 24.0}, "No matching commands", t.font(t.font_size), t.muted_text, Align::Center);
    }
    for (const Row& row : rows) {
        if (row.result < 0) {
            std::string heading = row.heading;
            std::ranges::transform(heading, heading.begin(), [](char c) {
                return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            });
            painter.text(Rect{row.rect.x + 12.0, row.rect.y + 6.0, row.rect.width - 24.0, row.rect.height - 6.0}, heading, headingFont, t.subtle_text);
            continue;
        }
        const PaletteEntry& entry = m_entries[static_cast<std::size_t>(m_results[static_cast<std::size_t>(row.result)])];
        const bool selected = row.result == m_selected;
        canvas.save();
        if (!entry.enabled) {
            canvas.set_opacity(0.45);
        }
        if (selected || row.result == m_hovered) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(selected ? t.accent_subtle : t.hover));
            canvas.draw_rounded_rect(row.rect, t.radius_medium, t.radius_medium);
        }
        if (selected) {
            canvas.set_brush(Brush::solid(t.accent_foreground));
            canvas.draw_rounded_rect(Rect{row.rect.x, row.rect.y + 9.0, 3.0, row.rect.height - 18.0}, 1.5, 1.5);
        }
        const Rect iconBox{row.rect.x + 14.0, row.rect.center().y - 8.0, 16.0, 16.0};
        painter.icon(entry.icon.value_or(Icon::Command), iconBox, selected ? t.accent_foreground : t.muted_text);
        double right = row.rect.right() - 12.0;
        const std::vector<std::string> keys = shortcut_keys(entry.shortcut);
        for (auto it = keys.rbegin(); it != keys.rend(); ++it) {
            const double w = painter.keycap_width(*it);
            painter.keycap(Rect{right - w, row.rect.center().y - 10.0, w, 20.0}, *it);
            right -= w + 4.0;
        }
        const double labelX = row.rect.x + 44.0;
        const double labelWidth = std::min(metrics.advance(labelFont, entry.label) + 1.0, right - labelX - 12.0);
        painter.text(Rect{labelX, row.rect.y, labelWidth, row.rect.height}, entry.label, labelFont, t.text);
        double x = labelX + labelWidth + 10.0;
        if (!entry.description.empty() && x < right - 60.0) {
            painter.text(Rect{x, row.rect.y, right - x - 12.0, row.rect.height}, entry.description, descriptionFont, t.muted_text);
        } else if (!m_query.empty() && !entry.group.empty() && x < right - 60.0) {
            painter.text(Rect{x, row.rect.y, right - x - 12.0, row.rect.height}, entry.group, descriptionFont, t.subtle_text);
        }
        canvas.restore();
    }

    // Footer with the keys
    const Rect footer{m_card.x, m_card.bottom() - kFooterHeight, m_card.width, kFooterHeight};
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(t.surface_sunken));
    canvas.save();
    canvas.clip_rect(footer);
    canvas.draw_rounded_rect(footer.adjusted(1.0, -t.radius_large, -1.0, -1.0), t.radius_large - 1.0, t.radius_large - 1.0);
    canvas.restore();
    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.draw_line({m_card.x + 1.0, footer.y + 0.5}, {m_card.right() - 1.0, footer.y + 0.5});
    double x = footer.x + 16.0;
    const Font hintFont = t.font(t.caption_font_size + 0.5);
    for (const auto& [key, hint] : {std::pair{"\xE2\x86\x91\xE2\x86\x93", "to move"}, std::pair{"Enter", "to run"}, std::pair{"Esc", "to close"}}) {
        const double w = painter.keycap_width(key);
        painter.keycap(Rect{x, footer.center().y - 9.0, w, 18.0}, key);
        x += w + 6.0;
        const double hw = metrics.advance(hintFont, hint) + 1.0;
        painter.text(Rect{x, footer.y, hw, footer.height}, hint, hintFont, t.muted_text);
        x += hw + 18.0;
    }
    const std::string count = std::to_string(m_results.size()) + (m_results.size() == 1 ? " command" : " commands");
    painter.text(Rect{footer.right() - 200.0, footer.y, 184.0, footer.height}, count, hintFont, t.subtle_text, Align::Right | Align::VCenter);
    return canvas.take();
}

//=============================================================================================================

const std::vector<PaletteEntry>& CommandPalette::entries() const
{
    return m_entries;
}

//=============================================================================================================

const std::vector<std::string>& CommandPalette::recent() const
{
    return m_recent;
}

//=============================================================================================================

bool CommandPalette::is_open() const
{
    return m_open;
}

//=============================================================================================================

const std::string& CommandPalette::query() const
{
    return m_query;
}

//=============================================================================================================

const std::string& CommandPalette::composition() const
{
    return m_composition;
}

//=============================================================================================================

const std::vector<int>& CommandPalette::results() const
{
    return m_results;
}

//=============================================================================================================

int CommandPalette::selected() const
{
    return m_selected;
}

//=============================================================================================================

const Rect& CommandPalette::card_rect() const
{
    return m_card;
}

//=============================================================================================================

std::uint64_t CommandPalette::revision() const
{
    return m_revision;
}
