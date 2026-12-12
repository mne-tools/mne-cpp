//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     popup_menu.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the PopupMenu.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "popup_menu.h"
#include "chrome_painter.h"
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/text_metrics.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

constexpr double kItemHeight = 30.0;
constexpr double kSeparatorHeight = 9.0;
constexpr double kPadding = 6.0;
constexpr double kSwatchWidth = 112.0;
// Lists of swatches (every colour map) are long: their entries are a little denser
constexpr double kSwatchItemHeight = 26.0;
constexpr double kShadowMargin = 28.0;

void flatten(const std::vector<MenuItemDescription>& items, std::vector<MenuItemDescription>& out)
{
    for (const MenuItemDescription& item : items) {
        if (!item.children.empty()) {
            if (!out.empty() && !out.back().separator) {
                MenuItemDescription separator;
                separator.separator = true;
                out.push_back(separator);
            }
            flatten(item.children, out);
            continue;
        }
        out.push_back(item);
    }
}

bool selectable(const MenuItemDescription& item)
{
    return !item.separator && item.enabled && !item.id.empty();
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void PopupMenu::open(const std::vector<MenuItemDescription>& items, const Rect& anchor, const Rect& bounds, const Theme& theme, const TextMetrics& metrics,
                     double min_width)
{
    m_items.clear();
    flatten(items, m_items);
    const Font font = theme.font(theme.font_size);
    const Font shortcutFont = theme.font(theme.caption_font_size + 0.5);
    bool icons = false;
    bool checks = false;
    double labels = 0.0;
    double shortcuts = 0.0;
    bool swatches = false;
    for (const MenuItemDescription& item : m_items) {
        icons = icons || item.icon.has_value();
        checks = checks || item.checkable;
        swatches = swatches || !item.swatch.empty();
        labels = std::max(labels, metrics.advance(font, item.label));
        shortcuts = std::max(shortcuts, metrics.advance(shortcutFont, item.shortcut));
    }
    const double itemHeight = swatches ? kSwatchItemHeight : kItemHeight;
    double height = 2.0 * kPadding;
    for (const MenuItemDescription& item : m_items) {
        height += item.separator ? kSeparatorHeight : itemHeight;
    }
    const double lead = (icons || checks) ? 30.0 : 12.0;
    const double width = std::ceil(std::max({min_width, 180.0, lead + labels + (shortcuts > 0.0 ? 28.0 + shortcuts : 0.0) + (swatches ? kSwatchWidth + 20.0 : 0.0) + 16.0}));
    double x = std::clamp(anchor.x, bounds.x + 4.0, std::max(bounds.x + 4.0, bounds.right() - width - 4.0));
    if (anchor.right() - width >= bounds.x && anchor.x + width > bounds.right() - 4.0) {
        x = anchor.right() - width;
    }
    // Below the anchor, else above it; a list that fits on neither side takes the larger one and scrolls
    const double below = bounds.bottom() - 4.0 - (anchor.bottom() + 4.0);
    const double above = anchor.y - 4.0 - (bounds.y + 4.0);
    double shown = height;
    double y = anchor.bottom() + 4.0;
    if (height > below && height <= above) {
        y = anchor.y - height - 4.0;
    } else if (height > below) {
        // At least a few entries, even where the anchor leaves less room on both sides
        const double least = std::min(height, 2.0 * kPadding + 4.0 * itemHeight);
        shown = std::min(height, std::max({below, above, least}));
        y = above > below ? anchor.y - shown - 4.0 : anchor.bottom() + 4.0;
        y = std::clamp(y, bounds.y + 4.0, std::max(bounds.y + 4.0, bounds.bottom() - shown - 4.0));
    }
    m_rect = Rect{std::round(x), std::round(y), width, std::floor(shown)};
    m_contentHeight = height;
    m_scroll = 0.0;
    m_itemRects.clear();
    double top = m_rect.y + kPadding;
    for (const MenuItemDescription& item : m_items) {
        const double h = item.separator ? kSeparatorHeight : itemHeight;
        m_itemRects.push_back(Rect{m_rect.x + kPadding, top, m_rect.width - 2.0 * kPadding, h});
        top += h;
    }
    m_open = true;
    m_highlighted = -1;
    // The checked entry, e.g. the current colour map, is in view
    if (const auto checked = std::ranges::find_if(m_items, [](const MenuItemDescription& item) { return item.checkable && item.checked; }); checked != m_items.end()) {
        const Rect& r = m_itemRects[static_cast<std::size_t>(checked - m_items.begin())];
        scroll_to(r.center().y - m_rect.y - m_rect.height / 2.0);
    }
    ++m_revision;
}

//=============================================================================================================

double PopupMenu::scroll_offset() const
{
    return m_scroll;
}

//=============================================================================================================

void PopupMenu::scroll_to(double offset)
{
    const double scroll = std::clamp(offset, 0.0, std::max(0.0, m_contentHeight - m_rect.height));
    if (scroll != m_scroll) {
        m_scroll = scroll;
        ++m_revision;
    }
}

//=============================================================================================================

bool PopupMenu::is_open() const
{
    return m_open;
}

//=============================================================================================================

const Rect& PopupMenu::rect() const
{
    return m_rect;
}

//=============================================================================================================

const std::vector<MenuItemDescription>& PopupMenu::items() const
{
    return m_items;
}

//=============================================================================================================

int PopupMenu::highlighted() const
{
    return m_highlighted;
}

//=============================================================================================================

std::uint64_t PopupMenu::revision() const
{
    return m_revision;
}

//=============================================================================================================

void PopupMenu::close()
{
    if (m_open) {
        m_open = false;
        m_highlighted = -1;
        ++m_revision;
    }
}

//=============================================================================================================

Rect PopupMenu::layer_rect() const
{
    return m_rect.adjusted(-kShadowMargin, -kShadowMargin, kShadowMargin, kShadowMargin);
}

//=============================================================================================================

DisplayList PopupMenu::draw(const Theme& theme, const TextMetrics& metrics) const
{
    const Rect layer = layer_rect();
    Canvas canvas(layer.width, layer.height);
    canvas.translate(-layer.x, -layer.y);
    paint(canvas, theme, metrics);
    return canvas.take();
}

//=============================================================================================================

void PopupMenu::paint(Canvas& canvas, const Theme& theme, const TextMetrics& metrics) const
{
    canvas.save();
    canvas.set_antialiasing(true);
    const ChromePainter painter(canvas, theme, metrics);
    painter.surface(m_rect, theme.radius_large - 2.0, theme.surface_raised, theme.border, Theme::Elevation::Overlay);

    bool icons = false;
    bool checks = false;
    for (const MenuItemDescription& item : m_items) {
        icons = icons || item.icon.has_value();
        checks = checks || item.checkable;
    }
    const double lead = (icons || checks) ? 30.0 : 12.0;
    const Font font = theme.font(theme.font_size);
    const Font shortcutFont = theme.font(theme.caption_font_size + 0.5);
    const bool scrolls = m_contentHeight > m_rect.height + 0.5;
    if (scrolls) {
        canvas.clip_rect(m_rect.adjusted(1.0, 1.0, -1.0, -1.0));
    }
    for (std::size_t i = 0; i < m_items.size(); ++i) {
        const MenuItemDescription& item = m_items[i];
        const Rect r{m_itemRects[i].x, m_itemRects[i].y - m_scroll, m_itemRects[i].width - (scrolls ? 6.0 : 0.0), m_itemRects[i].height};
        if (r.bottom() < m_rect.y || r.y > m_rect.bottom()) {
            continue;
        }
        if (item.separator) {
            canvas.set_pen(Pen{theme.separator, 1.0});
            canvas.draw_line({r.x + 6.0, r.center().y}, {r.right() - 6.0, r.center().y});
            continue;
        }
        canvas.save();
        if (!item.enabled) {
            canvas.set_opacity(0.45);
        }
        const bool highlighted = static_cast<int>(i) == m_highlighted && item.enabled;
        if (highlighted) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(theme.accent_subtle));
            canvas.draw_rounded_rect(r, theme.radius_small + 1.0, theme.radius_small + 1.0);
        }
        const Color ink = item.destructive ? theme.negative : (highlighted ? theme.accent_foreground : theme.text);
        const double iconSize = theme.icon_size;
        if (item.checkable && item.checked) {
            painter.icon(Icon::Check, Rect{r.x + 7.0, r.center().y - iconSize / 2.0, iconSize, iconSize}, theme.accent_foreground);
        } else if (item.icon) {
            painter.icon(*item.icon, Rect{r.x + 7.0, r.center().y - iconSize / 2.0, iconSize, iconSize}, item.destructive ? theme.negative : theme.muted_text);
        }
        const double shortcutWidth = item.shortcut.empty() ? 0.0 : metrics.advance(shortcutFont, item.shortcut) + 16.0;
        // A gradient swatch at the end of the entry, as wide in every entry so the maps compare at a glance
        const double swatchWidth = item.swatch.empty() ? 0.0 : kSwatchWidth + 12.0;
        if (!item.swatch.empty()) {
            painter.gradient_swatch(Rect{r.right() - shortcutWidth - kSwatchWidth - 8.0, r.center().y - 7.0, kSwatchWidth, 14.0}, item.swatch);
        }
        painter.text(Rect{r.x + lead, r.y, r.width - lead - shortcutWidth - swatchWidth - 8.0, r.height}, item.label, font, ink);
        if (!item.shortcut.empty()) {
            painter.text(Rect{r.right() - shortcutWidth, r.y, shortcutWidth - 10.0, r.height}, item.shortcut, shortcutFont, theme.subtle_text,
                         Align::Right | Align::VCenter);
        }
        canvas.restore();
    }
    if (scrolls) {
        // Where the visible part lies in the whole list
        const double track = m_rect.height - 2.0 * kPadding;
        const double thumb = std::max(24.0, track * m_rect.height / m_contentHeight);
        const double travel = std::max(1.0, m_contentHeight - m_rect.height);
        const Rect bar{m_rect.right() - 6.0, m_rect.y + kPadding + (track - thumb) * m_scroll / travel, 3.0, thumb};
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(theme.subtle_text));
        canvas.draw_rounded_rect(bar, 1.5, 1.5);
    }
    canvas.restore();
}

//=============================================================================================================

int PopupMenu::item_at(Point p) const
{
    if (!m_rect.contains(p)) {
        return -1;
    }
    const Point content{p.x, p.y + m_scroll};
    for (std::size_t i = 0; i < m_itemRects.size(); ++i) {
        if (m_itemRects[i].contains(content) && !m_items[i].separator) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

//=============================================================================================================

std::string PopupMenu::choose(int index)
{
    if (index < 0 || index >= static_cast<int>(m_items.size()) || !selectable(m_items[static_cast<std::size_t>(index)])) {
        return {};
    }
    std::string id = m_items[static_cast<std::size_t>(index)].id;
    close();
    return id;
}

//=============================================================================================================

std::string PopupMenu::handle_pointer(const PointerEvent& event)
{
    if (!m_open) {
        return {};
    }
    const Point p{event.x, event.y};
    const int index = item_at(p);
    switch (event.type) {
        case PointerEvent::Type::Move:
            if (index != m_highlighted && (index < 0 || m_items[static_cast<std::size_t>(index)].enabled)) {
                m_highlighted = index;
                ++m_revision;
            }
            return {};
        case PointerEvent::Type::Press:
        case PointerEvent::Type::DoubleClick:
            if (!m_rect.contains(p)) {
                close();
            }
            return {};
        case PointerEvent::Type::Release:
            return m_rect.contains(p) ? choose(index) : std::string();
    }
    return {};
}

//=============================================================================================================

void PopupMenu::move_highlight(int step)
{
    const auto n = static_cast<int>(m_items.size());
    int index = m_highlighted;
    for (int k = 0; k < n; ++k) {
        index = index < 0 ? (step > 0 ? 0 : n - 1) : ((index + step) % n + n) % n;
        if (selectable(m_items[static_cast<std::size_t>(index)])) {
            m_highlighted = index;
            // The highlighted entry comes into view
            const Rect& r = m_itemRects[static_cast<std::size_t>(index)];
            const double top = r.y - m_rect.y - kPadding;
            const double bottom = r.bottom() - m_rect.y + kPadding;
            if (top < m_scroll) {
                scroll_to(top);
            } else if (bottom > m_scroll + m_rect.height) {
                scroll_to(bottom - m_rect.height);
            }
            ++m_revision;
            return;
        }
    }
}

//=============================================================================================================

bool PopupMenu::handle_wheel(const WheelEvent& event)
{
    if (!m_open || !m_rect.contains(Point{event.x, event.y})) {
        return false;
    }
    // A notch (120 eighths of a degree) scrolls three entries
    scroll_to(m_scroll - event.angle_delta_y / 120.0 * 3.0 * kItemHeight);
    return true;
}

//=============================================================================================================

std::string PopupMenu::handle_key(const KeyEvent& event)
{
    if (!m_open) {
        return {};
    }
    switch (event.key) {
        case Key::Down:
            move_highlight(1);
            break;
        case Key::Up:
            move_highlight(-1);
            break;
        case Key::Home:
            m_highlighted = -1;
            move_highlight(1);
            break;
        case Key::End:
            m_highlighted = -1;
            move_highlight(-1);
            break;
        case Key::Return:
            return choose(m_highlighted);
        case Key::Escape:
            close();
            break;
        default:
            break;
    }
    return {};
}
