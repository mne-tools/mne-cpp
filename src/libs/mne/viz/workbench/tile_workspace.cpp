//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     tile_workspace.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the TileWorkspace and the DetachedTileView.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "tile_workspace.h"
#include <mne/viz/figures/canvas.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <limits>
#include <numbers>
#include <tuple>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

namespace
{

constexpr double kPadding = 8.0;       // Around the tiles
constexpr double kGap = 8.0;           // Between tiles; the dividers
constexpr double kHeader = 38.0;       // Tile header
constexpr double kHeaderButton = 28.0; // Icon buttons of the header
constexpr double kDragThreshold = 5.0;
constexpr double kQuickHeight = 30.0;
constexpr double kQuickMargin = 16.0; // Room for the shadow around a quick-control group

bool starts_with(const std::string& text, std::string_view prefix)
{
    return text.size() >= prefix.size() && std::string_view(text).substr(0, prefix.size()) == prefix;
}

/** Splits "a:b:c" at its colons. */
std::vector<std::string> parts_of(const std::string& id)
{
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t colon = id.find(':', start);
        parts.push_back(id.substr(start, colon == std::string::npos ? std::string::npos : colon - start));
        if (colon == std::string::npos) {
            break;
        }
        start = colon + 1;
    }
    return parts;
}

MenuItemDescription menu_item(std::string id, std::string label, Icon icon, bool destructive = false)
{
    MenuItemDescription item;
    item.id = std::move(id);
    item.label = std::move(label);
    item.icon = icon;
    item.destructive = destructive;
    return item;
}

MenuItemDescription menu_separator()
{
    MenuItemDescription item;
    item.separator = true;
    return item;
}

PointerEvent translated(const PointerEvent& event, const Rect& rect)
{
    PointerEvent result = event;
    result.x -= rect.x;
    result.y -= rect.y;
    return result;
}

RenderSurfaceSize size_of(const Rect& rect, double ratio)
{
    RenderSurfaceSize size;
    size.width = static_cast<int>(std::lround(rect.width));
    size.height = static_cast<int>(std::lround(rect.height));
    const GPURect pixels = SurfaceCompositor::pixel_rect(rect, ratio);
    size.pixel_width = pixels.width;
    size.pixel_height = pixels.height;
    size.device_pixel_ratio = ratio;
    return size;
}

double quick_control_width(const ChromePainter& painter, const QuickControl& control)
{
    const Theme& t = painter.theme();
    switch (control.kind) {
        case QuickControl::Kind::Toggle:
            return std::ceil((control.icon ? t.icon_size_small + 6.0 : 0.0) + painter.text_width(t.font(t.caption_font_size + 1.0, true), control.label) + 20.0);
        case QuickControl::Kind::Stepper:
            return std::ceil(painter.text_width(t.font(t.caption_font_size), control.label) + 8.0 + 2.0 * 24.0 +
                             std::max(44.0, painter.text_width(t.mono_font(t.caption_font_size + 1.0), control.value) + 10.0) + 10.0);
        case QuickControl::Kind::Choice: {
            double width = 0.0;
            for (const std::string& option : control.options) {
                width = std::max(width, painter.text_width(t.font(t.font_size, true), option) + 18.0);
            }
            return std::ceil(width * static_cast<double>(control.options.size()) + 4.0);
        }
        case QuickControl::Kind::Action:
            return 28.0;
    }
    return 0.0;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TileWorkspace::TileWorkspace(Theme theme)
: m_theme(std::move(theme))
{
}

//=============================================================================================================

TileWorkspace::~TileWorkspace()
{
    for (auto& [id, s] : m_tiles) {
        s.detached.reset();
        detach_child(s);
    }
}

//=============================================================================================================

void TileWorkspace::set_theme(Theme theme)
{
    m_theme = std::move(theme);
    invalidate();
}

//=============================================================================================================

void TileWorkspace::set_callbacks(Callbacks callbacks)
{
    m_callbacks = std::move(callbacks);
}

//=============================================================================================================

const Theme& TileWorkspace::theme() const
{
    return m_theme;
}

//=============================================================================================================

const TileWorkspace::Callbacks& TileWorkspace::callbacks() const
{
    return m_callbacks;
}

//=============================================================================================================

const TileLayout& TileWorkspace::layout() const
{
    return m_layout;
}

//=============================================================================================================

void TileWorkspace::invalidate()
{
    ++m_revision;
    m_laidOut = false;
    if (RenderSurface* s = surface()) {
        s->request_update();
    }
    // The windows of detached tiles show the headers in the workspace's theme
    for (auto& [id, s] : m_tiles) {
        if (RenderSurface* window = s.detached ? s.detached->surface() : nullptr) {
            window->request_update();
        }
    }
}

//=============================================================================================================

TileWorkspace::TileState* TileWorkspace::state(const std::string& id)
{
    const auto it = m_tiles.find(id);
    return it == m_tiles.end() ? nullptr : &it->second;
}

//=============================================================================================================

const TileWorkspace::TileState* TileWorkspace::state(const std::string& id) const
{
    const auto it = m_tiles.find(id);
    return it == m_tiles.end() ? nullptr : &it->second;
}

//=============================================================================================================

void TileWorkspace::attach_child(TileState& s)
{
    if (!s.tile.client) {
        return;
    }
    if (!s.surface) {
        s.surface = std::make_unique<EmbeddedSurface>(*this);
    }
    s.tile.client->set_text_metrics(m_metrics == &m_approximateMetrics ? nullptr : m_metrics);
    s.tile.client->attach(surface() ? s.surface.get() : nullptr);
    s.size = RenderSurfaceSize{};
}

//=============================================================================================================

void TileWorkspace::detach_child(TileState& s)
{
    if (s.tile.client) {
        m_compositor.forget(*s.tile.client);
        if (s.tile.client->surface() == s.surface.get()) {
            s.tile.client->attach(nullptr);
        }
    }
}

//=============================================================================================================

bool TileWorkspace::add_tile(WorkbenchTile tile, const std::string& target, DockSide side)
{
    if (tile.id.empty() || m_tiles.contains(tile.id)) {
        return false;
    }
    const std::string id = tile.id;
    if (!m_layout.add_tile(id, target, side)) {
        return false;
    }
    TileState& s = m_tiles[id];
    s.tile = std::move(tile);
    m_order.push_back(id);
    attach_child(s);
    changed_layout();
    return true;
}

//=============================================================================================================

bool TileWorkspace::remove_tile(const std::string& id)
{
    TileState* s = state(id);
    if (!s) {
        return false;
    }
    close_window(*s);
    detach_child(*s);
    m_compositor.forget_layer("qc:" + id);
    m_compositor.forget_layer("corner:" + id);
    m_layout.remove_tile(id);
    m_tiles.erase(id);
    std::erase(m_order, id);
    changed_layout();
    return true;
}

//=============================================================================================================

const WorkbenchTile* TileWorkspace::tile(const std::string& id) const
{
    const TileState* s = state(id);
    return s ? &s->tile : nullptr;
}

//=============================================================================================================

bool TileWorkspace::update_tile(WorkbenchTile tile)
{
    TileState* s = state(tile.id);
    if (!s) {
        return false;
    }
    const bool clientChanged = s->tile.client != tile.client;
    // The window of an undocked tile lets go of the old view and shows the new one
    RenderSurface* window = s->detached ? s->detached->surface() : nullptr;
    if (clientChanged && s->detached) {
        s->detached->attach(nullptr);
    } else if (clientChanged) {
        detach_child(*s);
    }
    s->tile = std::move(tile);
    if (clientChanged && s->detached) {
        s->detached->attach(window);
    } else if (clientChanged) {
        attach_child(*s);
    }
    invalidate();
    return true;
}

//=============================================================================================================

void TileWorkspace::close_window(TileState& s)
{
    if (!s.detached) {
        return;
    }
    // The host closes the window that shows the view before it goes
    if (m_callbacks.redock_requested) {
        m_callbacks.redock_requested(s.tile.id);
    }
    s.detached.reset();
}

//=============================================================================================================

bool TileWorkspace::set_layout(TileLayout layout)
{
    for (const std::string& id : layout.tiles()) {
        if (!m_tiles.contains(id)) {
            return false;
        }
    }
    for (const TileLayout::ParkedTile& hidden : layout.hidden()) {
        if (!m_tiles.contains(hidden.tile)) {
            return false;
        }
    }
    // Detached tiles are those with windows: a layout that docks one closes its window, one that names a tile
    // without a window as detached docks it
    for (auto& [id, s] : m_tiles) {
        const bool detached = std::ranges::any_of(layout.detached(), [&id](const TileLayout::ParkedTile& d) { return d.tile == id; });
        if (s.detached && !detached) {
            close_window(s);
            attach_child(s);
        } else if (!s.detached && detached) {
            layout.redock(id);
        }
    }
    m_layout = std::move(layout);
    changed_layout();
    return true;
}

//=============================================================================================================

void TileWorkspace::changed_layout()
{
    invalidate();
    if (m_callbacks.layout_changed) {
        m_callbacks.layout_changed();
    }
    if (m_byUser && m_callbacks.arranged) {
        m_callbacks.arranged();
    }
}

//=============================================================================================================

bool TileWorkspace::move_tile(const std::string& id, const std::string& target, DockSide side, int index)
{
    if (!m_layout.move_tile(id, target, side, index)) {
        return false;
    }
    changed_layout();
    return true;
}

//=============================================================================================================

bool TileWorkspace::focus_tile(const std::string& id)
{
    if (m_layout.focused_tile() == id) {
        return m_layout.contains(id);
    }
    if (!m_layout.activate(id)) {
        return false;
    }
    invalidate();
    return true;
}

//=============================================================================================================

bool TileWorkspace::toggle_maximised(const std::string& id)
{
    if (!m_layout.contains(id)) {
        return false;
    }
    if (m_layout.maximised() == id) {
        m_layout.restore();
    } else {
        m_layout.maximise(id);
    }
    changed_layout();
    return true;
}

//=============================================================================================================

bool TileWorkspace::hide_tile(const std::string& id)
{
    TileState* s = state(id);
    if (!s || !m_layout.hide(id)) {
        return false;
    }
    m_compositor.forget_layer("qc:" + id);
    m_compositor.forget_layer("corner:" + id);
    if (m_pointerChild == id) {
        m_pointerChild.clear();
    }
    changed_layout();
    return true;
}

//=============================================================================================================

bool TileWorkspace::show_tile(const std::string& id)
{
    if (!state(id) || !m_layout.show(id)) {
        return false;
    }
    changed_layout();
    return true;
}

//=============================================================================================================

bool TileWorkspace::is_hidden(const std::string& id) const
{
    return m_layout.is_hidden(id);
}

//=============================================================================================================

bool TileWorkspace::detach(const std::string& id)
{
    TileState* s = state(id);
    if (!s || !m_layout.detach(id)) {
        return false;
    }
    detach_child(*s);
    m_compositor.forget_layer("qc:" + id);
    m_compositor.forget_layer("corner:" + id);
    s->detached = std::make_unique<DetachedTileView>(*this, id);
    changed_layout();
    if (m_callbacks.detach_requested) {
        m_callbacks.detach_requested(id);
    }
    return true;
}

//=============================================================================================================

bool TileWorkspace::redock(const std::string& id)
{
    TileState* s = state(id);
    if (!s || !m_layout.redock(id)) {
        return false;
    }
    s->detached.reset();
    attach_child(*s);
    changed_layout();
    return true;
}

//=============================================================================================================

RenderSurfaceClient* TileWorkspace::detached_view(const std::string& id)
{
    TileState* s = state(id);
    return s ? s->detached.get() : nullptr;
}

//=============================================================================================================

void TileWorkspace::request_dock(const std::string& id)
{
    const TileState* s = state(id);
    if (!s || !s->detached) {
        return;
    }
    // The callbacks may destroy the detached view that asks: nothing of it is used afterwards
    if (m_callbacks.dock_requested) {
        m_callbacks.dock_requested(id);
    } else if (m_callbacks.redock_requested) {
        m_callbacks.redock_requested(id);
    } else {
        redock(id);
    }
}

//=============================================================================================================

void TileWorkspace::request_undock(const std::string& id)
{
    if (m_callbacks.undock_requested) {
        m_callbacks.undock_requested(id);
    } else {
        detach(id);
    }
}

//=============================================================================================================

bool TileWorkspace::close_tile(const std::string& id)
{
    const TileState* s = state(id);
    if (!s || !s->tile.closable) {
        return false;
    }
    remove_tile(id);
    if (m_callbacks.tile_closed) {
        m_callbacks.tile_closed(id);
    }
    return true;
}

//=============================================================================================================

void TileWorkspace::set_view_size(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        invalidate();
    }
}

//=============================================================================================================

void TileWorkspace::set_empty_text(std::string title, std::string hint)
{
    m_emptyTitle = std::move(title);
    m_emptyHint = std::move(hint);
    invalidate();
}

//=============================================================================================================

TileArrangement TileWorkspace::arrangement() const
{
    return m_layout.arrange(Rect{kPadding, kPadding, std::max(0.0, m_width - 2.0 * kPadding), std::max(0.0, m_height - 2.0 * kPadding)}, kGap);
}

//=============================================================================================================

std::optional<Rect> TileWorkspace::content_rect(const std::string& id) const
{
    for (const TileStackSlot& stack : arrangement().stacks) {
        if (!stack.tiles.empty() && stack.tiles[static_cast<std::size_t>(stack.active)] == id) {
            return Rect{stack.rect.x + 1.0, stack.rect.y + kHeader, std::max(0.0, stack.rect.width - 2.0), std::max(0.0, stack.rect.height - kHeader - 1.0)};
        }
    }
    return std::nullopt;
}

//=============================================================================================================

std::optional<Rect> TileWorkspace::region_rect(const std::string& id)
{
    layout_children();
    if (const HitRegion* r = m_overlayRegions.find(id)) {
        return r->rect;
    }
    if (const HitRegion* r = m_regions.find(id)) {
        return r->rect;
    }
    return std::nullopt;
}

//=============================================================================================================

void TileWorkspace::layout_children()
{
    if (m_laidOut) {
        return;
    }
    m_laidOut = true;
    for (auto& [id, s] : m_tiles) {
        s.content = Rect{};
    }
    for (const TileStackSlot& stack : arrangement().stacks) {
        if (stack.tiles.empty()) {
            continue;
        }
        TileState* s = state(stack.tiles[static_cast<std::size_t>(stack.active)]);
        if (s) {
            s->content = *content_rect(s->tile.id);
        }
    }
    // Regions of the chrome, recorded by drawing it
    Canvas scratch(std::max(1.0, m_width), std::max(1.0, m_height));
    draw_base(scratch);
}

//=============================================================================================================

ControlState TileWorkspace::control_state(const std::string& id, bool enabled) const
{
    ControlState s;
    s.hovered = m_hovered == id;
    s.pressed = m_pressed == id;
    s.focused = m_focusRegion == id;
    s.enabled = enabled;
    return s;
}

//=============================================================================================================

void TileWorkspace::draw_base(Canvas& canvas)
{
    m_regions.clear();
    m_overlayRegions.clear();
    const Theme& t = m_theme;
    const ChromePainter painter(canvas, t, *m_metrics);
    canvas.set_antialiasing(true);

    const TileArrangement arranged = arrangement();
    if (arranged.stacks.empty()) {
        // Empty state: a calm card in the middle
        const double w = std::min(420.0, m_width - 64.0);
        const Rect card{std::round((m_width - w) / 2.0), std::round(m_height / 2.0 - 90.0), w, 160.0};
        painter.surface(card, t.radius_large, t.surface, t.border);
        const double icon = 36.0;
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(t.accent_subtle));
        canvas.draw_ellipse({card.center().x, card.y + 44.0}, icon / 2.0 + 8.0, icon / 2.0 + 8.0);
        // Views that are only hidden come back from the layout button of the top bar
        const bool hidden = !m_layout.hidden().empty();
        painter.icon(hidden ? Icon::EyeOff : Icon::Grid, Rect{card.center().x - 12.0, card.y + 32.0, 24.0, 24.0}, t.accent_foreground);
        painter.text(Rect{card.x, card.y + 78.0, card.width, 24.0}, hidden ? std::string("Every view is hidden") : m_emptyTitle, t.font(t.title_font_size, true), t.text,
                     Align::Center);
        painter.text(Rect{card.x + 24.0, card.y + 104.0, card.width - 48.0, 20.0}, hidden ? std::string("Show them with the layout button next to the search.") : m_emptyHint,
                     t.font(t.font_size), t.muted_text, Align::Center);
        return;
    }

    for (const TileStackSlot& stack : arranged.stacks) {
        if (stack.tiles.empty()) {
            continue;
        }
        const std::string& active = stack.tiles[static_cast<std::size_t>(stack.active)];
        const bool focused = m_layout.focused_tile() == active;
        const Rect& r = stack.rect;
        painter.surface(r, t.corner_radius, t.surface, Color::transparent(), Theme::Elevation::Raised);
        canvas.set_brush(Brush{});
        canvas.set_pen(Pen{focused ? with_alpha(t.accent_foreground, t.is_dark ? 150 : 120) : t.border, 1.0});
        canvas.draw_rounded_rect(r.adjusted(0.5, 0.5, -0.5, -0.5), t.corner_radius, t.corner_radius);
        draw_header(painter, stack, focused);
        const TileState* s = state(active);
        if (s && !s->tile.client) {
            const Rect content = *content_rect(active);
            painter.text(content, "No content", t.font(t.font_size), t.subtle_text, Align::Center);
        }
        if (s) {
            record_quick_controls(*s);
        }
    }

    for (std::size_t i = 0; i < arranged.dividers.size(); ++i) {
        const TileDividerSlot& d = arranged.dividers[i];
        const std::string id = "divider:" + std::to_string(i);
        const bool horizontal = d.orientation == SplitOrientation::Horizontal;
        const bool active = m_hovered == id || (m_drag.kind == Drag::Kind::Divider && m_drag.divider.path == d.path && m_drag.divider.index == d.index);
        if (active) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(with_alpha(t.accent_foreground, 200)));
            const Point c = d.rect.center();
            const Rect line = horizontal ? Rect{c.x - 1.0, d.rect.y + 6.0, 2.0, d.rect.height - 12.0} : Rect{d.rect.x + 6.0, c.y - 1.0, d.rect.width - 12.0, 2.0};
            canvas.draw_rounded_rect(line, 1.0, 1.0);
        }
        m_regions.add(HitRegion{d.rect, id, "Drag to resize", false, horizontal ? CursorShape::SizeHorizontal : CursorShape::SizeVertical});
    }
}

//=============================================================================================================

void TileWorkspace::draw_header(const ChromePainter& painter, const TileStackSlot& stack, bool focused)
{
    const Theme& t = m_theme;
    Canvas& canvas = painter.canvas();
    const Rect& r = stack.rect;
    const Rect header{r.x, r.y, r.width, kHeader};
    const std::string& activeId = stack.tiles[static_cast<std::size_t>(stack.active)];
    TileState* active = state(activeId);
    if (!active) {
        return;
    }
    const WorkbenchTile& tile = active->tile;

    canvas.set_pen(Pen{t.separator, 1.0});
    canvas.draw_line({r.x + 1.0, header.bottom() - 0.5}, {r.right() - 1.0, header.bottom() - 0.5});

    // The overflow menu is always there; undock, hide, maximise and the view kinds only with room
    const double by = header.center().y - kHeaderButton / 2.0;
    const Rect menu{header.right() - 6.0 - kHeaderButton, by, kHeaderButton, kHeaderButton};
    painter.icon_button(menu, Icon::More, control_state("tile:" + activeId + ":menu"));
    m_regions.add(HitRegion{menu, "tile:" + activeId + ":menu", "More", true});
    const bool maximised = m_layout.maximised() == activeId;
    const Font titleFont = t.font(t.label_font_size, true);
    const Font badgeFont = t.mono_font(t.caption_font_size);
    const Font kindFont = t.font(t.font_size, true);
    double kindCell = 0.0;
    for (const std::string& kind : tile.view_kinds) {
        kindCell = std::max(kindCell, painter.text_width(kindFont, kind) + 20.0);
    }
    const double kindsWidth = std::ceil(kindCell * static_cast<double>(tile.view_kinds.size()) + 4.0);
    const bool kindsFit = tile.view_kinds.size() > 1 && kindsWidth < r.width * 0.45;
    // Buttons: 3 for undock, hide and maximise, 2 for hide and maximise, 1 for maximise alone, 0 for none
    const auto furniture_right = [&](int buttons, bool withKinds) {
        const double room = buttons > 0 ? menu.x - 2.0 - buttons * kHeaderButton - (buttons - 1) * 2.0 - 8.0 : menu.x - 6.0;
        return room - (withKinds ? kindsWidth + 10.0 : 0.0);
    };

    const double left = header.x + 12.0;
    const double iconRoom = t.icon_size + 8.0;
    // The tabs of a stack, if all fit beside the furniture with the shortest badge and the status of the shown tile
    double tabsWidth = 0.0;
    for (const std::string& id : stack.tiles) {
        if (const TileState* s = state(id)) {
            tabsWidth += std::min(220.0, t.icon_size_small + 8.0 + painter.text_width(titleFont, s->tile.title) + 20.0 + (s->tile.closable ? 20.0 : 0.0)) + 4.0;
        }
    }
    const std::string& shortestBadge = tile.short_badge.empty() ? tile.badge : tile.short_badge;
    const double tabsRoom = tabsWidth + 6.0 + (shortestBadge.empty() ? 0.0 : painter.text_width(badgeFont, shortestBadge) + 14.0 + 8.0) +
        (tile.status_text.empty() ? 0.0 : painter.chip_width(tile.status_text) + 1.0);
    const bool tabs = stack.tiles.size() > 1 && left + tabsRoom <= furniture_right(2, kindsFit);

    // The header that keeps the most, by the cost of what it gives up: the undock button first (the overflow menu
    // undocks too), the hide button, the maximise button, then the title
    // (to its first part, its short title, a few letters, nothing), the badge (to its short form, then nothing) and
    // the view kinds
    struct Level
    {
        std::string text;
        double cost = 0.0;
        bool elide = false;
    };
    std::vector<Level> titles{{tile.title, 0.0, false}};
    std::vector<Level> badges{{tile.badge, 0.0, false}};
    if (!tabs) {
        if (const std::size_t part = tile.title.find(" \xC2\xB7 "); part != std::string::npos) {
            titles.push_back({tile.title.substr(0, part), 1.0, false});
        }
        if (!tile.short_title.empty() && tile.short_title != tile.title) {
            titles.push_back({tile.short_title, 2.0, false});
        }
        titles.push_back({tile.title, 4.0, true});
        titles.push_back({std::string(), 6.0, false});
        if (!tile.badge.empty()) {
            if (!tile.short_badge.empty() && tile.short_badge != tile.badge) {
                badges.push_back({tile.short_badge, 1.0, false});
            }
            if (const std::size_t part = tile.badge.find(" \xC2\xB7 "); part != std::string::npos) {
                badges.push_back({tile.badge.substr(0, part), 2.0, false});
            }
            // A tile with a short badge (e.g. the number of averages) keeps it before its title, others drop it first
            badges.push_back({std::string(), tile.short_badge.empty() ? 4.5 : 7.0, false});
        }
    } else if (!tile.short_badge.empty() && tile.short_badge != tile.badge) {
        badges.push_back({tile.short_badge, 1.0, false});
    }
    std::vector<Level> chips{{tile.status_text, 0.0, false}};
    if (!tile.status_text.empty()) {
        chips.push_back({std::string(), 5.0, false});
    }
    struct Furniture
    {
        int buttons = 2;
        bool kinds = false;
        double cost = 0.0;
    };
    // A maximised tile keeps its restore button
    const int least = maximised ? 1 : 0;
    std::vector<Furniture> furnitures{{3, kindsFit, 0.0}, {2, kindsFit, 0.15}, {1, kindsFit, 0.25}};
    furnitures.push_back({least, kindsFit, 0.5});
    if (kindsFit) {
        furnitures.push_back({least, false, 7.0});
    }
    // A stack whose tabs do not fit shows its active tile with a switcher of the others
    const std::string stackText = tabs || stack.tiles.size() < 2 ? std::string() : std::format("{}/{}", stack.active + 1, stack.tiles.size());
    const Font stackFont = t.font(t.caption_font_size, true);
    const double switcherWidth = stackText.empty() ? 0.0 : painter.text_width(stackFont, stackText) + t.icon_size_small + 20.0;
    const double minElided = painter.text_width(titleFont, "Abcd\xE2\x80\xA6") + 1.0;
    const auto width_of = [&](const Font& font, const std::string& text) {
        return text.empty() ? 0.0 : painter.text_width(font, text) + 1.0;
    };
    double best = std::numeric_limits<double>::infinity();
    Furniture chosenFurniture{3, kindsFit, 0.0};
    std::string shown;
    std::string badge;
    std::string chip;
    for (const Furniture& f : furnitures) {
        const double room = furniture_right(f.buttons, f.kinds) - left - (tabs ? 0.0 : iconRoom);
        for (const Level& title : titles) {
            for (const Level& b : badges) {
                for (const Level& c : chips) {
                    const double cost = f.cost + title.cost + b.cost + c.cost;
                    if (cost >= best) {
                        continue;
                    }
                    const double others = (switcherWidth > 0.0 ? switcherWidth + 8.0 : 0.0) + (b.text.empty() ? 0.0 : width_of(badgeFont, b.text) + 13.0 + 8.0) +
                        (c.text.empty() ? 0.0 : painter.chip_width(c.text) + 1.0);
                    double titleWidth = 0.0;
                    if (tabs) {
                        titleWidth = tabsWidth - 4.0;
                    } else if (title.elide) {
                        titleWidth = room - others - 10.0;
                        if (titleWidth < minElided || titleWidth >= width_of(titleFont, title.text)) {
                            continue; // too narrow, or not shortened at all
                        }
                    } else if (!title.text.empty()) {
                        titleWidth = width_of(titleFont, title.text);
                    }
                    const double used = (titleWidth > 0.0 ? titleWidth + 10.0 : 0.0) + others;
                    if (used > room) {
                        continue;
                    }
                    best = cost;
                    chosenFurniture = f;
                    shown = title.elide ? painter.elided(title.text, titleFont, titleWidth) : title.text;
                    badge = b.text;
                    chip = c.text;
                }
            }
        }
    }
    if (!std::isfinite(best)) {
        // Not even the icon has room beside the overflow menu
        chosenFurniture = Furniture{least, false, 0.0};
        shown.clear();
        badge.clear();
        chip.clear();
    }

    // Right side: undock, hide, maximise, view kinds
    double right = menu.x - 2.0;
    if (chosenFurniture.buttons > 0) {
        const Rect maximise{right - kHeaderButton, by, kHeaderButton, kHeaderButton};
        painter.icon_button(maximise, maximised ? Icon::Restore : Icon::Maximize, control_state("tile:" + activeId + ":maximise"));
        m_regions.add(HitRegion{maximise, "tile:" + activeId + ":maximise", maximised ? "Restore" : "Maximise", true});
        right = maximise.x - 8.0;
        if (chosenFurniture.buttons > 1) {
            const Rect hide{maximise.x - 2.0 - kHeaderButton, by, kHeaderButton, kHeaderButton};
            painter.icon_button(hide, Icon::EyeOff, control_state("tile:" + activeId + ":hide"));
            m_regions.add(HitRegion{hide, "tile:" + activeId + ":hide", "Hide", true});
            right = hide.x - 8.0;
            if (chosenFurniture.buttons > 2) {
                const Rect undock{hide.x - 2.0 - kHeaderButton, by, kHeaderButton, kHeaderButton};
                painter.icon_button(undock, Icon::Detach, control_state("tile:" + activeId + ":undock"));
                m_regions.add(HitRegion{undock, "tile:" + activeId + ":undock", "Undock into a window of its own, e.g. on another screen", true});
                right = undock.x - 8.0;
            }
        }
    } else {
        right = menu.x - 6.0;
    }
    active->kinds_in_menu = tile.view_kinds.size() > 1 && !chosenFurniture.kinds;
    if (chosenFurniture.kinds) {
        const Rect seg{right - kindsWidth, header.center().y - 13.0, kindsWidth, 26.0};
        int hovered = -1;
        for (std::size_t i = 0; i < tile.view_kinds.size(); ++i) {
            const std::string id = "tile:" + activeId + ":kind:" + std::to_string(i);
            const Rect cellRect{seg.x + kindCell * static_cast<double>(i) + 2.0, seg.y, kindCell, seg.height};
            if (m_hovered == id) {
                hovered = static_cast<int>(i);
            }
            m_regions.add(HitRegion{cellRect, id, tile.view_kinds[i], true});
        }
        painter.segmented(seg, tile.view_kinds, tile.view_kind, hovered, ControlState{});
        right = seg.x - 10.0;
    }

    // Left side: the tabs, or the icon and title of the shown tile (with the stack's switcher), then badge and status
    double x = left;
    if (!tabs) {
        const std::string id = "tab:" + activeId;
        painter.icon(tile.icon, Rect{x, header.center().y - t.icon_size / 2.0, t.icon_size, t.icon_size}, focused ? t.accent_foreground : t.muted_text);
        x += iconRoom;
        const double titleWidth = width_of(titleFont, shown);
        if (!shown.empty()) {
            painter.text(Rect{x, header.y, titleWidth, header.height}, shown, titleFont, t.text);
        }
        m_regions.add(HitRegion{Rect{header.x, header.y, std::max(x - header.x, x + titleWidth - header.x), header.height}, id,
                                shown == tile.title && stackText.empty() ? std::string("Drag to move") : tile.title + " \xC2\xB7 drag to move", false});
        x += titleWidth > 0.0 ? titleWidth + 10.0 : 0.0;
        if (!stackText.empty()) {
            const std::string switcherId = "tile:" + activeId + ":stack";
            const Rect switcher{x, header.center().y - 11.0, switcherWidth, 22.0};
            const ControlState s = control_state(switcherId);
            canvas.set_pen(Pen{t.border, 1.0});
            canvas.set_brush(Brush::solid(s.hovered ? t.hover : t.surface));
            canvas.draw_rounded_rect(switcher.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_small, t.radius_small);
            painter.text(Rect{switcher.x + 8.0, switcher.y, switcher.width - 12.0 - t.icon_size_small, switcher.height}, stackText, stackFont, t.muted_text);
            painter.icon(Icon::ChevronDown, Rect{switcher.right() - 6.0 - t.icon_size_small, header.center().y - t.icon_size_small / 2.0, t.icon_size_small, t.icon_size_small},
                         t.muted_text);
            if (s.focused) {
                painter.focus_ring(switcher, t.radius_small);
            }
            m_regions.add(HitRegion{switcher, switcherId, std::format("{} views here: choose one", stack.tiles.size()), true});
            x = switcher.right() + 8.0;
        }
    } else {
        for (std::size_t i = 0; i < stack.tiles.size(); ++i) {
            const TileState* s = state(stack.tiles[i]);
            if (!s) {
                continue;
            }
            const bool isActive = static_cast<int>(i) == stack.active;
            const std::string id = "tab:" + s->tile.id;
            const double textWidth = painter.text_width(titleFont, s->tile.title);
            const double closeRoom = s->tile.closable ? 20.0 : 0.0;
            const double w = std::min(220.0, t.icon_size_small + 8.0 + textWidth + 20.0 + closeRoom);
            const Rect tab{x - 6.0, header.y + 5.0, w, header.height - 10.0};
            if (isActive) {
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(t.accent_subtle));
                canvas.draw_rounded_rect(tab, t.radius_medium, t.radius_medium);
            } else if (m_hovered == id || starts_with(m_hovered, id + ":")) {
                canvas.set_pen(Pen::none());
                canvas.set_brush(Brush::solid(t.hover));
                canvas.draw_rounded_rect(tab, t.radius_medium, t.radius_medium);
            }
            const Color ink = isActive ? (focused ? t.accent_foreground : t.text) : t.muted_text;
            painter.icon(s->tile.icon, Rect{tab.x + 8.0, tab.center().y - t.icon_size_small / 2.0, t.icon_size_small, t.icon_size_small}, ink);
            painter.text(Rect{tab.x + 8.0 + t.icon_size_small + 6.0, tab.y, textWidth + 1.0, tab.height}, s->tile.title, titleFont,
                         isActive ? t.text : t.muted_text);
            m_regions.add(HitRegion{tab, id, s->tile.title, true});
            if (s->tile.closable && (isActive || m_hovered == id || starts_with(m_hovered, id + ":"))) {
                const Rect close{tab.right() - 22.0, tab.center().y - 9.0, 18.0, 18.0};
                const std::string closeId = id + ":close";
                if (m_hovered == closeId) {
                    canvas.set_pen(Pen::none());
                    canvas.set_brush(Brush::solid(t.pressed));
                    canvas.draw_rounded_rect(close, t.radius_small, t.radius_small);
                }
                painter.icon(Icon::Close, close.adjusted(3.0, 3.0, -3.0, -3.0), t.muted_text);
                m_regions.add(HitRegion{close, closeId, "Close", false});
            }
            x = tab.right() + 10.0;
        }
    }

    // Stream badge and status of the shown tile; beside tabs each only if it fits whole
    if (!badge.empty()) {
        const double w = width_of(badgeFont, badge) + 13.0;
        if (x + w <= right) {
            const Rect box{x, header.center().y - 10.0, w, 20.0};
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(t.surface_sunken));
            canvas.draw_rounded_rect(box, t.radius_small, t.radius_small);
            canvas.set_pen(Pen{t.separator, 1.0});
            canvas.set_brush(Brush{});
            canvas.draw_rounded_rect(box.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_small, t.radius_small);
            painter.text(box.adjusted(6.0, 0.0, -6.0, 0.0), badge, badgeFont, t.muted_text, Align::Center);
            m_regions.add(HitRegion{box, "badge:" + activeId, tile.badge, false});
            x = box.right() + 8.0;
        }
    }
    if (!chip.empty()) {
        const double w = painter.chip_width(chip);
        if (x + w <= right + 1e-9) {
            painter.chip(Rect{x, header.center().y - 10.0, w, 20.0}, chip, tile.status);
        }
    }
}

//=============================================================================================================

Rect TileWorkspace::quick_controls_rect(const TileState& s) const
{
    if (s.tile.quick_controls.empty() || s.content.empty()) {
        return Rect{};
    }
    Canvas scratch(1.0, 1.0);
    const ChromePainter painter(scratch, m_theme, *m_metrics);
    // The group holds the controls that fit whole, from the first; none in a tile too narrow for the first
    double w = 8.0;
    for (const QuickControl& control : s.tile.quick_controls) {
        const double next = w + quick_control_width(painter, control) + 9.0;
        if (next > s.content.width - 20.0) {
            break;
        }
        w = next;
    }
    if (w <= 8.0) {
        return Rect{};
    }
    return Rect{std::round(s.content.right() - w - 10.0), s.content.y + 10.0, w, kQuickHeight + 8.0};
}

//=============================================================================================================

void TileWorkspace::record_quick_controls(const TileState& s)
{
    const Rect group = quick_controls_rect(s);
    if (group.empty()) {
        return;
    }
    // The group lies below the controls and swallows clicks between them, so they do not reach the view
    m_overlayRegions.add(HitRegion{group, "qcgroup:" + s.tile.id, {}, false});
    Canvas scratch(1.0, 1.0);
    const ChromePainter painter(scratch, m_theme, *m_metrics);
    double x = group.x + 4.0;
    const double y = group.y + 4.0;
    for (const QuickControl& control : s.tile.quick_controls) {
        const double w = quick_control_width(painter, control);
        if (x + w > group.right()) {
            break;
        }
        const std::string id = "qc:" + s.tile.id + ":" + control.id;
        // A disabled control tells why under the pointer
        const std::string tip = !control.enabled && !control.reason.empty() ? control.reason : control.tooltip.empty() ? control.label
                                                                                                                       : control.tooltip;
        switch (control.kind) {
            case QuickControl::Kind::Toggle:
            case QuickControl::Kind::Action:
                m_overlayRegions.add(HitRegion{Rect{x, y, w, kQuickHeight}, id, tip, true});
                break;
            case QuickControl::Kind::Stepper: {
                const double valueWidth = w - painter.text_width(m_theme.font(m_theme.caption_font_size), control.label) - 8.0 - 2.0 * 24.0 - 10.0;
                const double minus = x + w - 2.0 * 24.0 - valueWidth - 4.0;
                m_overlayRegions.add(HitRegion{Rect{minus, y + 3.0, 24.0, kQuickHeight - 6.0}, id + ":dec", "Decrease " + control.label, true});
                m_overlayRegions.add(HitRegion{Rect{minus + 24.0 + valueWidth, y + 3.0, 24.0, kQuickHeight - 6.0}, id + ":inc", "Increase " + control.label, true});
                break;
            }
            case QuickControl::Kind::Choice: {
                const double cell = (w - 4.0) / static_cast<double>(std::max<std::size_t>(1, control.options.size()));
                for (std::size_t i = 0; i < control.options.size(); ++i) {
                    m_overlayRegions.add(HitRegion{Rect{x + 2.0 + cell * static_cast<double>(i), y + 2.0, cell, kQuickHeight - 4.0}, id + ":opt:" + std::to_string(i),
                                                   control.options[i], true});
                }
                break;
            }
        }
        x += w + 9.0;
    }
}

//=============================================================================================================

DisplayList TileWorkspace::draw_quick_controls(const std::string& id, const Rect& layer) const
{
    const TileState* s = state(id);
    Canvas canvas(layer.width, layer.height);
    if (!s) {
        return canvas.take();
    }
    canvas.set_antialiasing(true);
    canvas.translate(-layer.x, -layer.y);
    const Theme& t = m_theme;
    const ChromePainter painter(canvas, t, *m_metrics);
    const Rect group = quick_controls_rect(*s);
    painter.surface(group, t.radius_medium + 3.0, with_alpha(t.surface_raised, 246), t.border, Theme::Elevation::Raised);
    double x = group.x + 4.0;
    const double y = group.y + 4.0;
    bool first = true;
    for (const QuickControl& control : s->tile.quick_controls) {
        const double w = quick_control_width(painter, control);
        if (x + w > group.right()) {
            break;
        }
        if (!first) {
            canvas.set_pen(Pen{t.separator, 1.0});
            canvas.draw_line({x - 4.5, y + 7.0}, {x - 4.5, y + kQuickHeight - 7.0});
        }
        first = false;
        const std::string cid = "qc:" + id + ":" + control.id;
        const Rect cell{x, y, w, kQuickHeight};
        canvas.save();
        if (!control.enabled) {
            canvas.set_opacity(0.45);
        }
        switch (control.kind) {
            case QuickControl::Kind::Toggle: {
                const ControlState cs = control_state(cid, control.enabled);
                if (control.on || cs.hovered) {
                    canvas.set_pen(Pen::none());
                    canvas.set_brush(Brush::solid(control.on ? t.accent_subtle : t.hover));
                    canvas.draw_rounded_rect(cell, t.radius_medium, t.radius_medium);
                }
                const Color ink = control.on ? t.accent_foreground : t.muted_text;
                double tx = x + 10.0;
                if (control.icon) {
                    painter.icon(*control.icon, Rect{tx, cell.center().y - t.icon_size_small / 2.0, t.icon_size_small, t.icon_size_small}, ink);
                    tx += t.icon_size_small + 6.0;
                }
                painter.text(Rect{tx, cell.y, cell.right() - tx, cell.height}, control.label, t.font(t.caption_font_size + 1.0, true), control.on ? t.accent_foreground : t.text);
                if (cs.focused) {
                    painter.focus_ring(cell, t.radius_medium);
                }
                break;
            }
            case QuickControl::Kind::Action:
                painter.icon_button(cell, control.icon.value_or(Icon::More), control_state(cid, control.enabled));
                break;
            case QuickControl::Kind::Stepper: {
                const Font labelFont = t.font(t.caption_font_size);
                const double labelWidth = painter.text_width(labelFont, control.label);
                painter.text(Rect{x + 6.0, cell.y, labelWidth + 1.0, cell.height}, control.label, labelFont, t.muted_text);
                const double valueWidth = w - labelWidth - 8.0 - 2.0 * 24.0 - 10.0;
                const double minus = x + w - 2.0 * 24.0 - valueWidth - 4.0;
                const Rect dec{minus, y + 3.0, 24.0, kQuickHeight - 6.0};
                const Rect inc{minus + 24.0 + valueWidth, y + 3.0, 24.0, kQuickHeight - 6.0};
                for (const auto& [rect, suffix, glyph] : {std::tuple{dec, ":dec", Icon::Minus}, std::tuple{inc, ":inc", Icon::Plus}}) {
                    const ControlState cs = control_state(cid + suffix, control.enabled);
                    if (cs.hovered || cs.pressed) {
                        canvas.set_pen(Pen::none());
                        canvas.set_brush(Brush::solid(cs.pressed ? t.pressed : t.hover));
                        canvas.draw_rounded_rect(rect, t.radius_small, t.radius_small);
                    }
                    painter.icon(glyph, Rect{rect.center().x - 6.5, rect.center().y - 6.5, 13.0, 13.0}, cs.hovered ? t.text : t.muted_text);
                    if (cs.focused) {
                        painter.focus_ring(rect, t.radius_small);
                    }
                }
                painter.text(Rect{dec.right(), cell.y, valueWidth, cell.height}, control.value, t.mono_font(t.caption_font_size + 1.0), t.text, Align::Center);
                break;
            }
            case QuickControl::Kind::Choice: {
                int hovered = -1;
                for (std::size_t i = 0; i < control.options.size(); ++i) {
                    if (m_hovered == cid + ":opt:" + std::to_string(i)) {
                        hovered = static_cast<int>(i);
                    }
                }
                painter.segmented(cell.adjusted(0.0, 1.0, 0.0, -1.0), control.options, control.selected, hovered, ControlState{});
                break;
            }
        }
        canvas.restore();
        x += w + 9.0;
    }
    return canvas.take();
}

//=============================================================================================================

DisplayList TileWorkspace::draw_corners(const Rect& content) const
{
    // Masks the content's square corners at the bottom of the rounded tile
    const Theme& t = m_theme;
    const double r = t.corner_radius;
    Canvas canvas(content.width, r);
    canvas.set_antialiasing(true);
    for (const bool left : {true, false}) {
        const double x0 = left ? 0.0 : content.width - r;
        const double cx = left ? r - 1.0 : content.width - r + 1.0;
        const double cy = -1.0;
        // The corner outside the arc, then the arc of the border
        std::vector<Point> outside;
        outside.reserve(12);
        outside.push_back(left ? Point{x0 - 1.0, 0.0} : Point{x0 + r + 1.0, 0.0});
        for (int k = 0; k <= 8; ++k) {
            const double a = (left ? 180.0 - 90.0 * k / 8.0 : 90.0 * k / 8.0) * std::numbers::pi / 180.0;
            outside.push_back({cx + r * std::cos(a), cy + r * std::sin(a)});
        }
        outside.push_back(left ? Point{x0 - 1.0, r + 1.0} : Point{x0 + r + 1.0, r + 1.0});
        canvas.set_pen(Pen::none());
        canvas.set_brush(Brush::solid(t.background));
        canvas.draw_polygon(outside);
    }
    canvas.set_brush(Brush{});
    canvas.set_pen(Pen{t.border, 1.0});
    canvas.draw_rounded_rect(Rect{-0.5, -r - 1.0, content.width + 1.0, 2.0 * r + 0.5}, r, r);
    return canvas.take();
}

//=============================================================================================================

DisplayList TileWorkspace::draw_drag_overlay(const Rect& layer) const
{
    const Theme& t = m_theme;
    Canvas canvas(layer.width, layer.height);
    canvas.set_antialiasing(true);
    canvas.translate(-layer.x, -layer.y);
    const ChromePainter painter(canvas, t, *m_metrics);
    if (!m_drag.indicator.empty()) {
        canvas.set_pen(Pen{with_alpha(t.accent_foreground, 210), 2.0});
        canvas.set_brush(Brush::solid(with_alpha(t.ice, t.is_dark ? 50 : 70)));
        canvas.draw_rounded_rect(m_drag.indicator.adjusted(1.0, 1.0, -1.0, -1.0), t.radius_medium, t.radius_medium);
    }
    if (const TileState* s = state(m_drag.tile)) {
        const Font font = t.font(t.label_font_size, true);
        const double w = std::min(260.0, painter.text_width(font, s->tile.title) + 48.0);
        const Rect ghost{m_drag.current.x + 12.0, m_drag.current.y + 10.0, w, 32.0};
        painter.surface(ghost, t.radius_medium, t.surface_raised, t.border, Theme::Elevation::Overlay);
        painter.icon(s->tile.icon, Rect{ghost.x + 10.0, ghost.center().y - 8.0, 16.0, 16.0}, t.accent_foreground);
        painter.text(Rect{ghost.x + 34.0, ghost.y, ghost.width - 42.0, ghost.height}, s->tile.title, font, t.text);
    }
    return canvas.take();
}

//=============================================================================================================

void TileWorkspace::attach(RenderSurface* s)
{
    RenderSurfaceClient::attach(s);
    for (auto& [id, st] : m_tiles) {
        if (st.tile.client && !st.detached) {
            st.tile.client->attach(s ? st.surface.get() : nullptr);
        }
    }
}

//=============================================================================================================

void TileWorkspace::resize(const RenderSurfaceSize& size)
{
    set_view_size(size.width, size.height);
}

//=============================================================================================================

void TileWorkspace::set_text_metrics(const TextMetrics* metrics)
{
    // Hosts pass the same metrics before every frame; only a change lays the text out again
    if ((metrics ? metrics : &m_approximateMetrics) == m_metrics) {
        return;
    }
    m_metrics = metrics ? metrics : &m_approximateMetrics;
    for (auto& [id, s] : m_tiles) {
        if (s.tile.client) {
            s.tile.client->set_text_metrics(metrics);
        }
    }
    invalidate();
}

//=============================================================================================================

std::string TileWorkspace::child_at(Point p) const
{
    for (const auto& [id, s] : m_tiles) {
        if (s.tile.client && !s.detached && !s.content.empty() && s.content.contains(p)) {
            return id;
        }
    }
    return {};
}

//=============================================================================================================

void TileWorkspace::forward_pointer(const std::string& id, const PointerEvent& event)
{
    TileState* s = state(id);
    if (s && s->tile.client) {
        // What the view does with the event is no arrangement by the person
        const bool byUser = std::exchange(m_byUser, false);
        s->tile.client->handle_pointer(translated(event, s->content));
        m_byUser = byUser;
    }
}

//=============================================================================================================

void TileWorkspace::update_drop_target(Point p)
{
    m_drag.target.clear();
    m_drag.indicator = Rect{};
    m_drag.index = -1;
    for (const TileStackSlot& stack : arrangement().stacks) {
        if (stack.tiles.empty() || !stack.rect.contains(p)) {
            continue;
        }
        const std::string& active = stack.tiles[static_cast<std::size_t>(stack.active)];
        const Rect& r = stack.rect;
        if (p.y < r.y + kHeader) {
            // Over the header: a tab of this stack
            m_drag.target = active;
            m_drag.side = DockSide::Center;
            m_drag.indicator = Rect{r.x + 4.0, r.y + 4.0, r.width - 8.0, kHeader - 8.0};
            for (std::size_t i = 0; i < stack.tiles.size(); ++i) {
                if (const HitRegion* tab = m_regions.find("tab:" + stack.tiles[i]); tab && p.x < tab->rect.center().x) {
                    m_drag.index = static_cast<int>(i);
                    break;
                }
            }
            return;
        }
        const double fx = (p.x - r.x) / r.width;
        const double fy = (p.y - r.y) / r.height;
        m_drag.target = active;
        if (fx < 0.25) {
            m_drag.side = DockSide::Left;
            m_drag.indicator = Rect{r.x, r.y, r.width / 2.0, r.height};
        } else if (fx > 0.75) {
            m_drag.side = DockSide::Right;
            m_drag.indicator = Rect{r.center().x, r.y, r.width / 2.0, r.height};
        } else if (fy < 0.3) {
            m_drag.side = DockSide::Top;
            m_drag.indicator = Rect{r.x, r.y, r.width, r.height / 2.0};
        } else if (fy > 0.7) {
            m_drag.side = DockSide::Bottom;
            m_drag.indicator = Rect{r.x, r.center().y, r.width, r.height / 2.0};
        } else {
            m_drag.side = DockSide::Center;
            m_drag.indicator = r;
        }
        return;
    }
}

//=============================================================================================================

void TileWorkspace::activate_region(const std::string& id)
{
    const std::vector<std::string> parts = parts_of(id);
    if (parts.size() >= 2 && parts[0] == "tab") {
        if (parts.size() == 3 && parts[2] == "close") {
            close_tile(parts[1]);
        } else {
            focus_tile(parts[1]);
        }
        return;
    }
    if (parts.size() >= 3 && parts[0] == "tile") {
        const std::string& tile = parts[1];
        if (parts[2] == "maximise") {
            toggle_maximised(tile);
        } else if (parts[2] == "undock") {
            request_undock(tile);
        } else if (parts[2] == "hide") {
            request_hide(tile);
        } else if (parts[2] == "menu") {
            if (const HitRegion* r = m_regions.find(id)) {
                open_tile_menu(tile, r->rect);
            }
        } else if (parts[2] == "stack") {
            if (const HitRegion* r = m_regions.find(id)) {
                open_stack_menu(tile, r->rect);
            }
        } else if (parts[2] == "kind" && parts.size() == 4) {
            TileState* s = state(tile);
            const int kind = std::stoi(parts[3]);
            if (s && kind != s->tile.view_kind) {
                s->tile.view_kind = kind;
                invalidate();
                if (m_callbacks.view_kind_changed) {
                    m_callbacks.view_kind_changed(tile, kind);
                }
            }
        }
        return;
    }
    if (parts.size() >= 3 && parts[0] == "qc") {
        TileState* s = state(parts[1]);
        if (!s) {
            return;
        }
        const auto it = std::ranges::find(s->tile.quick_controls, parts[2], &QuickControl::id);
        if (it == s->tile.quick_controls.end() || !it->enabled) {
            return;
        }
        QuickControlAction action = QuickControlAction::Trigger;
        int value = 0;
        if (it->kind == QuickControl::Kind::Toggle) {
            it->on = !it->on;
            action = QuickControlAction::Toggle;
            value = it->on ? 1 : 0;
        } else if (it->kind == QuickControl::Kind::Stepper && parts.size() == 4) {
            action = parts[3] == "dec" ? QuickControlAction::Decrement : QuickControlAction::Increment;
        } else if (it->kind == QuickControl::Kind::Choice && parts.size() == 5) {
            it->selected = std::stoi(parts[4]);
            action = QuickControlAction::Select;
            value = it->selected;
        } else if (it->kind != QuickControl::Kind::Action) {
            return;
        }
        invalidate();
        if (m_callbacks.quick_control) {
            m_callbacks.quick_control(parts[1], parts[2], action, value);
        }
    }
}

//=============================================================================================================

bool TileWorkspace::use_control(const std::string& region)
{
    const std::vector<std::string> parts = parts_of(region);
    if (parts.size() < 3) {
        return false;
    }
    const TileState* s = state(parts[1]);
    if (!s) {
        return false;
    }
    if (parts[0] == "menu") {
        // The entry's id may hold colons, e.g. "@kind:1"
        const std::string entry = region.substr(parts[0].size() + parts[1].size() + 2);
        const auto custom = std::ranges::find(s->tile.menu, entry, &MenuItemDescription::id);
        if (custom != s->tile.menu.end() && !custom->enabled) {
            return false;
        }
        m_menuTile = parts[1];
        choose_menu_item(entry);
        return true;
    }
    if (parts[0] == "tile" && parts.size() == 4 && parts[2] == "kind") {
        const int kind = std::atoi(parts[3].c_str());
        if (kind < 0 || kind >= static_cast<int>(s->tile.view_kinds.size())) {
            return false;
        }
        activate_region(region);
        return true;
    }
    if (parts[0] == "qc") {
        const auto control = std::ranges::find(s->tile.quick_controls, parts[2], &QuickControl::id);
        if (control == s->tile.quick_controls.end() || !control->enabled) {
            return false;
        }
        if (control->kind == QuickControl::Kind::Choice &&
            (parts.size() != 5 || std::atoi(parts[4].c_str()) < 0 || std::atoi(parts[4].c_str()) >= static_cast<int>(control->options.size()))) {
            return false;
        }
        activate_region(region);
        return true;
    }
    return false;
}

//=============================================================================================================

void TileWorkspace::request_hide(const std::string& id)
{
    if (m_callbacks.hide_requested) {
        m_callbacks.hide_requested(id);
    } else {
        hide_tile(id);
    }
}

//=============================================================================================================

void TileWorkspace::open_tile_menu(const std::string& id, const Rect& anchor)
{
    const TileState* s = state(id);
    if (!s) {
        return;
    }
    std::vector<MenuItemDescription> items = s->tile.menu;
    if (!items.empty()) {
        items.push_back(menu_separator());
    }
    if (s->kinds_in_menu) {
        // The header had no room for the view-kind switcher
        for (std::size_t i = 0; i < s->tile.view_kinds.size(); ++i) {
            MenuItemDescription kind;
            kind.id = "@kind:" + std::to_string(i);
            kind.label = s->tile.view_kinds[i];
            kind.checkable = true;
            kind.checked = static_cast<int>(i) == s->tile.view_kind;
            items.push_back(std::move(kind));
        }
        items.push_back(menu_separator());
    }
    const bool maximised = m_layout.maximised() == id;
    items.push_back(menu_item("@hide", "Hide", Icon::EyeOff));
    items.push_back(menu_item("@maximise", maximised ? "Restore" : "Maximise", maximised ? Icon::Restore : Icon::Maximize));
    items.push_back(menu_item("@undock", "Undock into a window", Icon::Detach));
    items.push_back(menu_item("@split_right", "Move to the right", Icon::SplitHorizontal));
    items.push_back(menu_item("@split_down", "Move down", Icon::SplitVertical));
    if (s->tile.closable) {
        items.push_back(menu_separator());
        items.push_back(menu_item("@close", "Close view", Icon::Close, true));
    }
    m_menuTile = id;
    m_menu.open(items, anchor, Rect{0.0, 0.0, m_width, m_height}, m_theme, *m_metrics);
    invalidate();
}

//=============================================================================================================

void TileWorkspace::open_stack_menu(const std::string& id, const Rect& anchor)
{
    const TileArrangement arranged = arrangement();
    const auto stack = std::ranges::find_if(arranged.stacks, [&](const TileStackSlot& slot) { return std::ranges::find(slot.tiles, id) != slot.tiles.end(); });
    if (stack == arranged.stacks.end()) {
        return;
    }
    std::vector<MenuItemDescription> items;
    items.reserve(stack->tiles.size());
    for (const std::string& other : stack->tiles) {
        if (const TileState* s = state(other)) {
            MenuItemDescription item = menu_item("@tab:" + other, s->tile.title, s->tile.icon);
            item.checkable = true;
            item.checked = other == id;
            items.push_back(std::move(item));
        }
    }
    m_menuTile = id;
    m_menu.open(items, anchor, Rect{0.0, 0.0, m_width, m_height}, m_theme, *m_metrics);
    invalidate();
}

//=============================================================================================================

void TileWorkspace::choose_menu_item(const std::string& chosen)
{
    const std::string tile = m_menuTile;
    if (chosen == "@maximise") {
        toggle_maximised(tile);
    } else if (chosen == "@hide") {
        request_hide(tile);
    } else if (chosen == "@undock") {
        request_undock(tile);
    } else if (chosen == "@close") {
        close_tile(tile);
    } else if (chosen == "@split_right" || chosen == "@split_down") {
        // Beside the neighbouring tile, or the tile's own stack
        for (const std::string& other : m_layout.tiles()) {
            if (other != tile) {
                move_tile(tile, other, chosen == "@split_right" ? DockSide::Right : DockSide::Bottom);
                break;
            }
        }
    } else if (starts_with(chosen, "@kind:")) {
        activate_region("tile:" + tile + ":kind:" + chosen.substr(6));
    } else if (starts_with(chosen, "@tab:")) {
        focus_tile(chosen.substr(5));
    } else if (m_callbacks.menu_item) {
        m_callbacks.menu_item(tile, chosen);
    }
}

//=============================================================================================================

bool TileWorkspace::handle_pointer(const PointerEvent& event)
{
    // Layout changes while the workspace handles the person's input are arrangements by the person
    const bool byUser = std::exchange(m_byUser, true);
    const bool handled = handle_pointer_event(event);
    m_byUser = byUser;
    return handled;
}

//=============================================================================================================

bool TileWorkspace::handle_pointer_event(const PointerEvent& event)
{
    layout_children();
    const Point p{event.x, event.y};

    if (m_menu.is_open()) {
        const std::string chosen = m_menu.handle_pointer(event);
        invalidate();
        if (!chosen.empty()) {
            choose_menu_item(chosen);
            return true;
        }
        if (m_menu.is_open() || event.type != PointerEvent::Type::Move) {
            return true;
        }
    }

    // A child that took a press keeps the pointer until release
    if (m_drag.kind == Drag::Kind::Child) {
        forward_pointer(m_drag.tile, event);
        if (event.type == PointerEvent::Type::Release && event.buttons == MouseButtons::None) {
            m_drag = Drag{};
        }
        return true;
    }

    if (m_drag.kind == Drag::Kind::Divider) {
        const bool horizontal = m_drag.divider.orientation == SplitOrientation::Horizontal;
        if (event.type == PointerEvent::Type::Move) {
            // The arrangement changes while dragging; look the divider up again by its path
            for (const TileDividerSlot& d : arrangement().dividers) {
                if (d.path == m_drag.divider.path && d.index == m_drag.divider.index) {
                    m_drag.divider = d;
                }
            }
            if (m_layout.drag_divider(m_drag.divider, horizontal ? p.x : p.y)) {
                invalidate();
            }
        } else if (event.type == PointerEvent::Type::Release) {
            m_drag = Drag{};
            changed_layout();
        }
        return true;
    }

    if (m_drag.kind == Drag::Kind::Pending || m_drag.kind == Drag::Kind::Tab) {
        m_drag.current = p;
        if (event.type == PointerEvent::Type::Move) {
            if (m_drag.kind == Drag::Kind::Pending && std::hypot(p.x - m_drag.start.x, p.y - m_drag.start.y) > kDragThreshold) {
                m_drag.kind = Drag::Kind::Tab;
            }
            if (m_drag.kind == Drag::Kind::Tab) {
                update_drop_target(p);
                invalidate();
            }
            return true;
        }
        if (event.type == PointerEvent::Type::Release) {
            const Drag drag = std::exchange(m_drag, Drag{});
            if (drag.kind == Drag::Kind::Tab && !drag.target.empty()) {
                move_tile(drag.tile, drag.target, drag.side, drag.index);
            } else if (drag.kind == Drag::Kind::Pending) {
                activate_region(m_pressed);
            }
            m_pressed.clear();
            invalidate();
            return true;
        }
    }

    const HitRegion* overlay = m_overlayRegions.at(p);
    const HitRegion* region = overlay ? overlay : m_regions.at(p);
    const std::string hovered = region ? region->id : std::string();

    if (event.type == PointerEvent::Type::Move) {
        if (hovered != m_hovered) {
            m_hovered = hovered;
            invalidate();
        }
        if (RenderSurface* s = surface()) {
            s->set_cursor(region ? region->cursor : CursorShape::Default);
        }
        if (!region) {
            if (const std::string child = child_at(p); !child.empty()) {
                forward_pointer(child, event);
            }
        }
        return region != nullptr;
    }

    if (event.type == PointerEvent::Type::Press || event.type == PointerEvent::Type::DoubleClick) {
        if (event.button != MouseButton::Left && region) {
            return true;
        }
        if (region) {
            m_pressed = region->id;
            m_focusRegion.clear();
            if (starts_with(region->id, "divider:")) {
                const std::size_t index = std::stoul(region->id.substr(8));
                const TileArrangement arranged = arrangement();
                if (index < arranged.dividers.size()) {
                    m_drag.kind = Drag::Kind::Divider;
                    m_drag.divider = arranged.dividers[index];
                }
            } else if (starts_with(region->id, "tab:") && parts_of(region->id).size() == 2) {
                m_drag.kind = Drag::Kind::Pending;
                m_drag.tile = parts_of(region->id)[1];
                m_drag.start = p;
                m_drag.current = p;
                if (event.type == PointerEvent::Type::DoubleClick) {
                    m_drag = Drag{};
                    toggle_maximised(parts_of(region->id)[1]);
                }
            }
            invalidate();
            return true;
        }
        if (const std::string child = child_at(p); !child.empty()) {
            focus_tile(child);
            m_drag.kind = Drag::Kind::Child;
            m_drag.tile = child;
            forward_pointer(child, event);
            return true;
        }
        return false;
    }

    if (event.type == PointerEvent::Type::Release) {
        const std::string pressed = std::exchange(m_pressed, std::string());
        if (!pressed.empty() && pressed == hovered) {
            activate_region(pressed);
        }
        invalidate();
        return !pressed.empty();
    }
    return false;
}

//=============================================================================================================

bool TileWorkspace::handle_wheel(const WheelEvent& event)
{
    if (m_menu.is_open()) {
        if (m_menu.handle_wheel(event)) {
            invalidate();
        }
        return true;
    }
    layout_children();
    const std::string child = child_at({event.x, event.y});
    TileState* s = state(child);
    if (!s || !s->tile.client) {
        return false;
    }
    WheelEvent local = event;
    local.x -= s->content.x;
    local.y -= s->content.y;
    return s->tile.client->handle_wheel(local);
}

//=============================================================================================================

bool TileWorkspace::handle_text_editing(const TextEditingEvent& event)
{
    // The focused tile's view composes, as it takes the keys
    TileState* s = state(m_layout.focused_tile());
    return s && s->tile.client && !s->detached && s->tile.client->handle_text_editing(event);
}

//=============================================================================================================

bool TileWorkspace::handle_key(const KeyEvent& event)
{
    const bool byUser = std::exchange(m_byUser, true);
    const bool handled = handle_key_event(event);
    m_byUser = byUser;
    return handled;
}

//=============================================================================================================

bool TileWorkspace::handle_key_event(const KeyEvent& event)
{
    layout_children();
    if (m_menu.is_open()) {
        const std::string chosen = m_menu.handle_key(event);
        invalidate();
        if (!chosen.empty()) {
            choose_menu_item(chosen);
        }
        return true;
    }
    if (event.key == Key::Escape && m_drag.kind != Drag::Kind::None) {
        m_drag = Drag{};
        invalidate();
        return true;
    }
    // Ctrl+Tab moves the focus between tiles
    if (event.key == Key::Tab && has_flag(event.modifiers, Modifier::Ctrl)) {
        const std::vector<std::string> order = m_layout.tiles();
        if (!order.empty()) {
            auto it = std::ranges::find(order, m_layout.focused_tile());
            const auto n = static_cast<int>(order.size());
            const int at = it == order.end() ? 0 : static_cast<int>(it - order.begin());
            const int next = ((at + (has_flag(event.modifiers, Modifier::Shift) ? -1 : 1)) % n + n) % n;
            focus_tile(order[static_cast<std::size_t>(next)]);
        }
        return true;
    }
    // Keys go to the focused chrome control, then to the focused tile's view
    if (!m_focusRegion.empty() && (event.key == Key::Return || event.is_character(U' '))) {
        activate_region(m_focusRegion);
        invalidate();
        return true;
    }
    TileState* s = state(m_layout.focused_tile());
    if (m_focusRegion.empty() && s && s->tile.client && !s->detached) {
        const bool byUser = std::exchange(m_byUser, false);
        const bool used = s->tile.client->handle_key(event);
        m_byUser = byUser;
        if (used) {
            return true;
        }
    }
    if (event.key == Key::Tab) {
        m_focusRegion = m_regions.next_focus(m_focusRegion, has_flag(event.modifiers, Modifier::Shift));
        invalidate();
        return !m_focusRegion.empty();
    }
    if (event.key == Key::Escape) {
        if (!m_focusRegion.empty()) {
            m_focusRegion.clear();
            invalidate();
            return true;
        }
        if (!m_layout.maximised().empty()) {
            m_layout.restore();
            changed_layout();
            return true;
        }
    }
    return false;
}

//=============================================================================================================

bool TileWorkspace::tick(std::int64_t now_ms)
{
    bool running = false;
    for (auto& [id, s] : m_tiles) {
        if (s.tile.client && !s.detached && !s.content.empty()) {
            running = s.tile.client->tick(now_ms) || running;
        }
    }
    return running;
}

//=============================================================================================================

std::string TileWorkspace::tooltip(double x, double y) const
{
    const Point p{x, y};
    if (const HitRegion* r = m_overlayRegions.at(p)) {
        return r->tooltip;
    }
    if (const HitRegion* r = m_regions.at(p)) {
        return r->tooltip;
    }
    const std::string child = child_at(p);
    if (const TileState* s = state(child); s && s->tile.client) {
        return s->tile.client->tooltip(x - s->content.x, y - s->content.y);
    }
    return {};
}

//=============================================================================================================

GPUFrame TileWorkspace::frame(const GPUFrameTarget& target)
{
    const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
    if (m_width <= 0.0 || m_height <= 0.0) {
        set_view_size(target.pixel_width / ratio, target.pixel_height / ratio);
    }
    layout_children();
    for (auto& [id, s] : m_tiles) {
        if (s.tile.client && !s.detached && !s.content.empty()) {
            const RenderSurfaceSize size = size_of(s.content, ratio);
            if (size.width != s.size.width || size.height != s.size.height || size.pixel_width != s.size.pixel_width) {
                s.size = size;
                s.tile.client->resize(size);
            }
        }
    }

    m_compositor.begin(target, m_theme.background);
    m_compositor.add_layer("base", Rect{0.0, 0.0, m_width, m_height}, m_revision, [this]() {
        Canvas canvas(m_width, m_height, m_theme.background);
        draw_base(canvas);
        return canvas.take();
    });
    for (auto& [id, s] : m_tiles) {
        if (s.detached || s.content.empty()) {
            continue;
        }
        if (s.tile.client) {
            m_compositor.add_client(*s.tile.client, s.content);
        }
        const double r = m_theme.corner_radius;
        const Rect corners{s.content.x, s.content.bottom() - r + 1.0, s.content.width, r};
        const std::string key = "corner:" + id;
        m_compositor.add_layer(key, corners, m_revision, [this, corners]() {
            return draw_corners(corners);
        });
        const Rect group = quick_controls_rect(s);
        if (!group.empty()) {
            const Rect layer = group.adjusted(-kQuickMargin, -kQuickMargin, kQuickMargin, kQuickMargin);
            m_compositor.add_layer("qc:" + id, layer, m_revision, [this, id, layer]() {
                return draw_quick_controls(id, layer);
            });
        }
    }
    if (m_drag.kind == Drag::Kind::Tab) {
        m_compositor.add_layer("drag", Rect{0.0, 0.0, m_width, m_height}, m_revision, [this]() {
            return draw_drag_overlay(Rect{0.0, 0.0, m_width, m_height});
        });
    }
    if (m_menu.is_open()) {
        const Rect layer = m_menu.layer_rect();
        m_compositor.add_layer("menu", layer, m_menu.revision() + m_revision, [this]() {
            return m_menu.draw(m_theme, *m_metrics);
        });
    }
    return m_compositor.finish();
}

//=============================================================================================================

const GPUResources& TileWorkspace::resources() const
{
    return m_compositor.resources();
}

//=============================================================================================================
// DetachedTileView
//=============================================================================================================

DetachedTileView::DetachedTileView(TileWorkspace& workspace, std::string id)
: m_workspace(workspace)
, m_id(std::move(id))
, m_surface(*this)
{
}

//=============================================================================================================

DetachedTileView::~DetachedTileView()
{
    if (RenderSurfaceClient* c = client()) {
        m_compositor.forget(*c);
        if (c->surface() == &m_surface) {
            c->attach(nullptr);
        }
    }
}

//=============================================================================================================

const std::string& DetachedTileView::id() const
{
    return m_id;
}

//=============================================================================================================

Rect DetachedTileView::dock_button() const
{
    return m_dockButton;
}

//=============================================================================================================

Rect DetachedTileView::menu_button() const
{
    return m_menuButton;
}

//=============================================================================================================

RenderSurfaceClient* DetachedTileView::client() const
{
    const WorkbenchTile* tile = m_workspace.tile(m_id);
    return tile ? tile->client : nullptr;
}

//=============================================================================================================

void DetachedTileView::request_frame()
{
    ++m_revision;
    if (RenderSurface* s = surface()) {
        s->request_update();
    }
}

//=============================================================================================================

void DetachedTileView::attach(RenderSurface* s)
{
    RenderSurfaceClient::attach(s);
    if (RenderSurfaceClient* c = client()) {
        if (!s) {
            m_compositor.forget(*c);
        }
        c->attach(s ? &m_surface : nullptr);
    }
    // The view is sized to the window's content in the next frame
    m_content = Rect{};
}

//=============================================================================================================

void DetachedTileView::resize(const RenderSurfaceSize& size)
{
    m_size = size;
    ++m_revision;
}

//=============================================================================================================

void DetachedTileView::open_menu()
{
    const WorkbenchTile* tile = m_workspace.tile(m_id);
    if (!tile) {
        return;
    }
    // The tile's view kinds and own entries, as in its menu in the workspace, then Dock
    std::vector<MenuItemDescription> items;
    if (tile->view_kinds.size() > 1) {
        for (std::size_t i = 0; i < tile->view_kinds.size(); ++i) {
            MenuItemDescription kind;
            kind.id = "@kind:" + std::to_string(i);
            kind.label = tile->view_kinds[i];
            kind.checkable = true;
            kind.checked = static_cast<int>(i) == tile->view_kind;
            items.push_back(std::move(kind));
        }
        items.push_back(menu_separator());
    }
    if (!tile->menu.empty()) {
        items.insert(items.end(), tile->menu.begin(), tile->menu.end());
        items.push_back(menu_separator());
    }
    items.push_back(menu_item("@dock", "Dock into the main window", Icon::Dock));
    const double width = m_size.width > 0 ? static_cast<double>(m_size.width) : m_content.width;
    const double height = m_size.height > 0 ? static_cast<double>(m_size.height) : m_content.bottom();
    m_menu.open(items, m_menuButton, Rect{0.0, 0.0, width, height}, m_workspace.theme(), *m_workspace.m_metrics);
    request_frame();
}

//=============================================================================================================

void DetachedTileView::choose(const std::string& item)
{
    const std::string id = m_id;
    TileWorkspace& workspace = m_workspace;
    if (item == "@dock") {
        // Docking may destroy this view: nothing of it is used afterwards
        workspace.request_dock(id);
    } else if (starts_with(item, "@kind:")) {
        workspace.activate_region("tile:" + id + ":kind:" + item.substr(6));
    } else if (workspace.m_callbacks.menu_item) {
        workspace.m_callbacks.menu_item(id, item);
    }
}

//=============================================================================================================

bool DetachedTileView::handle_pointer(const PointerEvent& event)
{
    const Point p{event.x, event.y};
    if (m_menu.is_open()) {
        const std::string chosen = m_menu.handle_pointer(event);
        request_frame();
        if (!chosen.empty()) {
            choose(chosen);
            return true;
        }
        if (m_menu.is_open() || event.type != PointerEvent::Type::Press) {
            return true;
        }
    }
    if (m_childPressed || m_content.contains(p)) {
        if (event.type == PointerEvent::Type::Press) {
            m_childPressed = true;
        } else if (event.type == PointerEvent::Type::Release && event.buttons == MouseButtons::None) {
            m_childPressed = false;
        }
        if (RenderSurfaceClient* c = client()) {
            return c->handle_pointer(translated(event, m_content));
        }
        return false;
    }
    const bool overDock = m_dockButton.contains(p);
    const bool overMenu = m_menuButton.contains(p);
    if (overDock != m_dockHovered || overMenu != m_menuHovered) {
        m_dockHovered = overDock;
        m_menuHovered = overMenu;
        request_frame();
    }
    if (overMenu && event.type == PointerEvent::Type::Press) {
        open_menu();
        return true;
    }
    if (overDock && event.type == PointerEvent::Type::Release) {
        choose("@dock");
        return true;
    }
    return overDock || overMenu;
}

//=============================================================================================================

bool DetachedTileView::handle_wheel(const WheelEvent& event)
{
    if (m_menu.is_open()) {
        if (m_menu.handle_wheel(event)) {
            request_frame();
        }
        return true;
    }
    RenderSurfaceClient* c = client();
    if (!c || !m_content.contains({event.x, event.y})) {
        return false;
    }
    WheelEvent local = event;
    local.x -= m_content.x;
    local.y -= m_content.y;
    return c->handle_wheel(local);
}

//=============================================================================================================

bool DetachedTileView::handle_key(const KeyEvent& event)
{
    if (m_menu.is_open()) {
        const std::string chosen = m_menu.handle_key(event);
        request_frame();
        if (!chosen.empty()) {
            choose(chosen);
        }
        return true;
    }
    RenderSurfaceClient* c = client();
    return c && c->handle_key(event);
}

//=============================================================================================================

bool DetachedTileView::handle_text_editing(const TextEditingEvent& event)
{
    RenderSurfaceClient* c = client();
    return c && c->handle_text_editing(event);
}

//=============================================================================================================

bool DetachedTileView::tick(std::int64_t now_ms)
{
    RenderSurfaceClient* c = client();
    return c && c->tick(now_ms);
}

//=============================================================================================================

std::string DetachedTileView::tooltip(double x, double y) const
{
    const Point p{x, y};
    if (m_menu.is_open() && m_menu.rect().contains(p)) {
        return {};
    }
    if (m_dockButton.contains(p)) {
        return "Dock: back into the main window where it was";
    }
    if (m_menuButton.contains(p)) {
        return "More";
    }
    RenderSurfaceClient* c = client();
    return c && m_content.contains(p) ? c->tooltip(x - m_content.x, y - m_content.y) : std::string();
}

//=============================================================================================================

GPUFrame DetachedTileView::frame(const GPUFrameTarget& target)
{
    const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
    const double width = target.pixel_width / ratio;
    const double height = target.pixel_height / ratio;
    const Theme& t = m_workspace.theme();
    const double bar = kHeader + 4.0;
    const Rect content{0.0, bar, width, std::max(0.0, height - bar)};
    RenderSurfaceClient* c = client();
    if (c && (content.width != m_content.width || content.height != m_content.height)) {
        c->resize(size_of(content, ratio));
    }
    m_content = content;
    // The title bar of the tile: icon, title, badge and status at the left, Dock and the menu at the right
    m_menuButton = Rect{width - 8.0 - kHeaderButton, bar / 2.0 - kHeaderButton / 2.0, kHeaderButton, kHeaderButton};
    m_dockButton = Rect{m_menuButton.x - 8.0 - 92.0, bar / 2.0 - 14.0, 92.0, 28.0};

    m_compositor.begin(target, t.background);
    m_compositor.add_layer("header", Rect{0.0, 0.0, width, bar}, m_revision + m_workspace.m_revision, [&]() {
        Canvas canvas(width, bar, t.chrome);
        const ChromePainter painter(canvas, t, *m_workspace.m_metrics);
        canvas.set_antialiasing(true);
        canvas.set_pen(Pen{t.border, 1.0});
        canvas.draw_line({0.0, bar - 0.5}, {width, bar - 0.5});
        if (const WorkbenchTile* tile = m_workspace.tile(m_id)) {
            painter.icon(tile->icon, Rect{14.0, bar / 2.0 - t.icon_size / 2.0, t.icon_size, t.icon_size}, t.accent_foreground);
            const Font font = t.font(t.label_font_size, true);
            const double room = std::max(0.0, m_dockButton.x - 10.0 - 40.0);
            const std::string title = painter.elided(tile->title, font, room);
            const double titleWidth = painter.text_width(font, title) + 1.0;
            painter.text(Rect{40.0, 0.0, titleWidth, bar}, title, font, t.text);
            double x = 40.0 + titleWidth + 10.0;
            if (!tile->badge.empty()) {
                const Font badgeFont = t.mono_font(t.caption_font_size);
                const double w = painter.text_width(badgeFont, tile->badge) + 14.0;
                if (x + w <= m_dockButton.x - 10.0) {
                    const Rect box{x, bar / 2.0 - 10.0, w, 20.0};
                    canvas.set_pen(Pen{t.separator, 1.0});
                    canvas.set_brush(Brush::solid(t.surface_sunken));
                    canvas.draw_rounded_rect(box.adjusted(0.5, 0.5, -0.5, -0.5), t.radius_small, t.radius_small);
                    painter.text(box.adjusted(6.0, 0.0, -6.0, 0.0), tile->badge, badgeFont, t.muted_text, Align::Center);
                    x = box.right() + 8.0;
                }
            }
            if (!tile->status_text.empty()) {
                const double w = painter.chip_width(tile->status_text);
                if (x + w <= m_dockButton.x - 10.0) {
                    painter.chip(Rect{x, bar / 2.0 - 11.0, w, 22.0}, tile->status_text, tile->status);
                }
            }
        }
        ControlState dock;
        dock.hovered = m_dockHovered;
        painter.button(m_dockButton, "Dock", ButtonKind::Secondary, dock, Icon::Dock);
        ControlState more;
        more.hovered = m_menuHovered;
        more.pressed = m_menu.is_open();
        painter.icon_button(m_menuButton, Icon::More, more);
        return canvas.take();
    });
    if (c) {
        m_compositor.add_client(*c, content);
    }
    if (m_menu.is_open()) {
        const Rect layer = m_menu.layer_rect();
        m_compositor.add_layer("menu", layer, m_menu.revision() + m_workspace.m_revision, [&]() { return m_menu.draw(t, *m_workspace.m_metrics); });
    }
    return m_compositor.finish();
}

//=============================================================================================================

const GPUResources& DetachedTileView::resources() const
{
    return m_compositor.resources();
}

//=============================================================================================================

const std::vector<std::string>& TileWorkspace::tile_ids() const
{
    return m_order;
}
