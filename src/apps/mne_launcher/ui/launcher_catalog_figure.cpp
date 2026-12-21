//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_catalog_figure.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherCatalogFigure: the cards and rows of MNE Launcher's catalog.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_catalog_figure.h"

#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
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

constexpr double kPad = 28.0;           // around the content
constexpr double kGap = 16.0;           // between cards
constexpr double kToolbar = 68.0;       // the toolbar
constexpr double kToolbarRow = 44.0;    // its second row, when the kinds and the controls do not fit beside each other
constexpr double kControl = 34.0;       // the height of the toolbar's controls
constexpr double kLayoutSwitch = 132.0; // the switch between grid and list
constexpr double kSection = 52.0;       // the title of a section
constexpr double kCard = 184.0;         // a card
constexpr double kRow = 68.0;           // a row of the list
constexpr double kListHead = 34.0;      // the column titles of the list
constexpr double kBanner = 52.0;        // a banner under the toolbar
constexpr const char* kDot = " \xC2\xB7 ";
constexpr const char* kArrow = " \xE2\x86\x92 ";

/** The two letters of a component without an icon of its own, in the style of the icons: its name after "MNE ". */
std::string monogram_of(const LauncherCard& card)
{
    const std::string name = card.name.starts_with("MNE ") ? card.name.substr(4) : card.name;
    std::string letters = name.substr(0, std::min<std::size_t>(2, name.size()));
    if (letters.size() == 2) {
        letters[1] = static_cast<char>(std::tolower(static_cast<unsigned char>(letters[1])));
    }
    return letters;
}

std::string kind_label(std::string_view kind)
{
    if (kind == "application") {
        return "Application";
    }
    if (kind == "tool") {
        return "Command-line tools";
    }
    if (kind == "sdk") {
        return "C++ SDK";
    }
    if (kind == "data") {
        return "Data";
    }
    if (kind == "model") {
        return "AI models";
    }
    if (kind == "python-env") {
        return "Python environment";
    }
    if (kind == "runtime") {
        return "Shared runtime";
    }
    return std::string(kind);
}

std::string stage_label(std::string_view stage)
{
    if (stage == "download") {
        return "Downloading";
    }
    if (stage == "verify") {
        return "Checking";
    }
    if (stage == "unpack") {
        return "Unpacking";
    }
    if (stage == "switch") {
        return "Switching";
    }
    if (stage == "remove") {
        return "Removing";
    }
    if (stage == "wait") {
        return "Waiting for programs to close";
    }
    return "Waiting";
}

std::string capital(std::string text)
{
    if (!text.empty()) {
        text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    }
    return text;
}

Font semibold(const Theme& theme, double size)
{
    return theme.font(size, true);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::shared_ptr<const Image> mne::launcher_icon_image(std::span<const std::uint8_t> png, int side)
{
    const Expected<RasterImage> raster = RasterImage::decode_png(png);
    if (!raster || side <= 0) {
        return nullptr;
    }
    auto image = std::make_shared<Image>(Image::transparent(side, side));
    const double scale = static_cast<double>(raster->width()) / side;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            double r = 0.0;
            double g = 0.0;
            double b = 0.0;
            double n = 0.0;
            for (int v = static_cast<int>(y * scale); v < std::min(raster->height(), static_cast<int>(std::ceil((y + 1) * scale))); ++v) {
                for (int u = static_cast<int>(x * scale); u < std::min(raster->width(), static_cast<int>(std::ceil((x + 1) * scale))); ++u) {
                    const RGB c = raster->pixel(u, v);
                    r += c.r;
                    g += c.g;
                    b += c.b;
                    n += 1.0;
                }
            }
            if (n > 0.0) {
                image->set_pixel(x, y, Color{static_cast<std::uint8_t>(std::lround(r / n)), static_cast<std::uint8_t>(std::lround(g / n)), static_cast<std::uint8_t>(std::lround(b / n)), 255});
            }
        }
    }
    return image;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

LauncherCatalogFigure::LauncherCatalogFigure(const LauncherCatalog& catalog, Action act)
: m_catalog(catalog)
, m_act(std::move(act))
, m_theme(Theme::light(ThemeAccent::Logo))
{
}

//=============================================================================================================

void LauncherCatalogFigure::set_theme(const Theme& theme)
{
    m_theme = theme;
    changed(Change::Appearance);
}

//=============================================================================================================

void LauncherCatalogFigure::set_text_metrics(const TextMetrics* metrics)
{
    m_metrics = metrics;
}

//=============================================================================================================

void LauncherCatalogFigure::refresh()
{
    changed(Change::Bounds);
}

//=============================================================================================================

void LauncherCatalogFigure::set_icon(const std::string& id, std::span<const std::uint8_t> png)
{
    if (std::shared_ptr<const Image> icon = launcher_icon_image(png, 128)) {
        m_icons[id] = ApplicationIcon::of(std::move(icon));
    }
}

//=============================================================================================================

const ApplicationIcon* LauncherCatalogFigure::icon(std::string_view id) const
{
    const auto found = m_icons.find(id);
    return found == m_icons.end() ? nullptr : &found->second;
}

//=============================================================================================================

Rect LauncherCatalogFigure::bounds() const
{
    return {0.0, 0.0, m_width, std::max(m_height, content_height())};
}

//=============================================================================================================

bool LauncherCatalogFigure::zoomable() const
{
    // Laid out to the view, scrolled when it is longer
    return false;
}

//=============================================================================================================

void LauncherCatalogFigure::resize(double width, double height)
{
    if (width != m_width || height != m_height) {
        m_width = width;
        m_height = height;
        changed(Change::Bounds);
    }
}

//=============================================================================================================

int LauncherCatalogFigure::columns() const
{
    const double inner = m_width - 2.0 * kPad;
    if (inner >= 1120.0) {
        return 3;
    }
    return inner >= 700.0 ? 2 : 1;
}

//=============================================================================================================

double LauncherCatalogFigure::section_height(std::size_t count) const
{
    if (count == 0) {
        return 0.0;
    }
    if (m_catalog.layout() == CatalogLayout::List) {
        return kSection + kListHead + kRow * static_cast<double>(count) + kGap;
    }
    const auto cols = static_cast<std::size_t>(columns());
    const auto rows = static_cast<double>((count + cols - 1) / cols);
    return kSection + rows * kCard + (rows - 1.0) * kGap + kGap;
}

//=============================================================================================================

double LauncherCatalogFigure::content_height() const
{
    double height = toolbar_height();
    if (m_catalog.state() == CatalogState::Stale || m_catalog.state() == CatalogState::Unavailable || !m_catalog.locked_out().empty()) {
        height += kBanner + 8.0;
    }
    return height + section_height(m_catalog.installed().size()) + section_height(m_catalog.available().size()) + kPad;
}

//=============================================================================================================

void LauncherCatalogFigure::button(const ChromePainter& painter, const Rect& rect, const std::string& label, ButtonKind kind, const std::string& action, const std::string& id,
                                   std::optional<Icon> icon, bool enabled) const
{
    ControlState state;
    state.enabled = enabled;
    const Hit hit{rect, action, id, {}};
    state.hovered = enabled && m_hovered == hit_key(hit);
    state.pressed = enabled && m_pressed == hit_key(hit);
    painter.button(rect, label, kind, state, icon);
    if (enabled) {
        m_hits.push_back(hit);
    }
}

//=============================================================================================================

std::string LauncherCatalogFigure::hit_key(const Hit& hit) const
{
    return hit.action + "/" + hit.id;
}

//=============================================================================================================

void LauncherCatalogFigure::draw(Canvas& canvas, const TextMetrics& metrics, const Font& /*font*/) const
{
    canvas.set_antialiasing(true);
    const double height = std::max(m_height, content_height());
    canvas.fill_rect(Rect{0.0, 0.0, m_width, height}, Brush::solid(m_theme.background));
    m_hits.clear();
    m_drawn.clear();
    const ChromePainter painter(canvas, m_theme, metrics);
    draw_toolbar(canvas, painter);
    double y = draw_banner(canvas, painter, toolbar_height());
    const std::vector<const LauncherCard*> installed = m_catalog.installed();
    const std::vector<const LauncherCard*> available = m_catalog.available();
    if (installed.empty() && available.empty()) {
        const Rect rest{0.0, y, m_width, std::max(240.0, m_height - y)};
        if (!m_catalog.query().empty()) {
            painter.empty_state(rest, Icon::Search, std::format("Nothing matches \xE2\x80\x9C{}\xE2\x80\x9D", m_catalog.query()), "Try another word, or clear the search");
        } else if (m_catalog.state() == CatalogState::Unavailable) {
            // Why there is nothing to install, and what helps (LA-001)
            const std::string channel = capital(m_catalog.channel());
            painter.empty_state(rest, Icon::Download, m_catalog.manifest_unpublished() ? "The " + channel + " channel is not published" : std::string("The catalog cannot be read"),
                                m_catalog.manifest_hint());
        } else {
            painter.empty_state(rest, Icon::Download, "Reading the catalog", "MNE-CPP reads the catalog of the " + m_catalog.channel() + " channel (\xE2\x86\xBB checks again)");
        }
    } else {
        const std::size_t updates = m_catalog.updates().size();
        y = draw_section(canvas, painter, y, "Installed", updates == 0 ? std::string("Up to date") : std::format("{} update{} available", updates, updates == 1 ? "" : "s"),
                         installed);
        y = draw_section(canvas, painter, y, "Available", available.empty() ? std::string() : std::format("{} to install", available.size()), available);
    }
    if (m_menu.is_open()) {
        m_menu.paint(canvas, m_theme, metrics);
    }
}

//=============================================================================================================

LauncherCatalogFigure::ToolbarWidths LauncherCatalogFigure::toolbar_widths(const ChromePainter& painter) const
{
    ToolbarWidths widths;
    const Font body = m_theme.font(m_theme.font_size);
    double widest = 0.0;
    for (const char* kind : {"All", "Applications", "Tools & SDK", "Data & models"}) {
        widest = std::max(widest, painter.text_width(body, kind));
    }
    widths.tabs = 4.0 * (widest + 32.0);
    widths.left = widths.tabs;
    if (!m_catalog.query().empty()) {
        widths.left += 12.0 + painter.chip_width("\xE2\x80\x9C" + m_catalog.query() + "\xE2\x80\x9D", false) + 24.0;
    }
    widths.channel = std::max(150.0, painter.text_width(body, channel_label()) + 48.0);
    widths.update = painter.button_width(update_label(), true) + 8.0;
    widths.right = kLayoutSwitch + 10.0 + kControl + 10.0 + widths.update + 10.0 + widths.channel;
    return widths;
}

//=============================================================================================================

bool LauncherCatalogFigure::toolbar_wraps() const
{
    if (m_metrics == nullptr) {
        return false;
    }
    Canvas scratch(1.0, 1.0);
    const ChromePainter painter(scratch, m_theme, *m_metrics);
    const ToolbarWidths widths = toolbar_widths(painter);
    return widths.left + 24.0 + widths.right > m_width - 2.0 * kPad;
}

//=============================================================================================================

double LauncherCatalogFigure::toolbar_height() const
{
    return toolbar_wraps() ? kToolbar + kToolbarRow : kToolbar;
}

//=============================================================================================================

std::string LauncherCatalogFigure::channel_label() const
{
    return capital(m_catalog.channel().empty() ? std::string("stable") : m_catalog.channel()) + " channel";
}

//=============================================================================================================

std::string LauncherCatalogFigure::update_label() const
{
    const std::size_t updates = m_catalog.updates().size();
    return updates == 0 ? std::string("Update all") : std::format("Update all ({})", updates);
}

//=============================================================================================================

void LauncherCatalogFigure::draw_toolbar(Canvas& canvas, const ChromePainter& painter) const
{
    const double y = 18.0;
    const double h = kControl;
    const ToolbarWidths widths = toolbar_widths(painter);
    // The kinds shown, as tabs; a search (the palette, Ctrl+K, or launcher.view) as a chip after them
    const std::array<std::string, 4> kinds{"All", "Applications", "Tools & SDK", "Data & models"};
    const std::array<const char*, 4> shows{"all", "applications", "tools", "data"};
    const Rect tabs{kPad, y, widths.tabs, h};
    ControlState tabsState;
    int selected = 0;
    int hoveredTab = -1;
    for (int i = 0; i < 4; ++i) {
        selected = m_catalog.show() == shows[static_cast<std::size_t>(i)] ? i : selected;
        hoveredTab = m_hovered == std::string("show/") + shows[static_cast<std::size_t>(i)] ? i : hoveredTab;
    }
    painter.segmented(tabs, kinds, selected, hoveredTab, tabsState);
    // segmented() gives every option the same width
    for (int i = 0; i < 4; ++i) {
        const double width = tabs.width / 4.0;
        m_hits.push_back(Hit{Rect{tabs.x + width * i, y, width, h}, "show", shows[static_cast<std::size_t>(i)], {}});
    }
    if (!m_catalog.query().empty()) {
        const std::string label = "\xE2\x80\x9C" + m_catalog.query() + "\xE2\x80\x9D";
        const double width = painter.chip_width(label, false) + 24.0;
        const Rect chip{tabs.right() + 12.0, y + 6.0, width, h - 12.0};
        painter.chip(Rect{chip.x, chip.y, width - 20.0, chip.height}, label, StatusSeverity::Info, false);
        ControlState clearState;
        clearState.hovered = m_hovered == "clear_search/";
        painter.icon_button(Rect{chip.right() - 20.0, chip.y + 1.0, 20.0, 20.0}, Icon::Close, clearState);
        m_hits.push_back(Hit{chip, "clear_search", {}, {}});
    }

    // On the right: grid or list, refresh, Update all and the channel; in a row of their own when the kinds and they
    // do not fit beside each other, so that nothing covers the kinds (LA-007)
    const bool wraps = widths.left + 24.0 + widths.right > m_width - 2.0 * kPad;
    const double rowY = wraps ? y + kToolbarRow : y;
    double x = m_width - kPad;
    const std::array<std::string, 2> layouts{"Grid", "List"};
    x -= kLayoutSwitch;
    const Rect segmented{x, rowY, kLayoutSwitch, h};
    ControlState segmentedState;
    const int hovered = m_hovered == "layout/grid" ? 0 : (m_hovered == "layout/list" ? 1 : -1);
    painter.segmented(segmented, layouts, m_catalog.layout() == CatalogLayout::List ? 1 : 0, hovered, segmentedState);
    m_hits.push_back(Hit{Rect{segmented.x, segmented.y, segmented.width / 2.0, h}, "layout", "grid", {}});
    m_hits.push_back(Hit{Rect{segmented.x + segmented.width / 2.0, segmented.y, segmented.width / 2.0, h}, "layout", "list", {}});

    x -= 10.0 + h;
    const Rect refresh{x, rowY, h, h};
    ControlState refreshState;
    refreshState.hovered = m_hovered == "refresh/";
    painter.surface(refresh, m_theme.radius_medium, m_theme.surface, m_theme.border);
    painter.icon_button(Rect{refresh.x + 3.0, refresh.y + 3.0, h - 6.0, h - 6.0}, Icon::Refresh, refreshState);
    m_hits.push_back(Hit{refresh, "refresh", {}, {}});

    const std::size_t updates = m_catalog.updates().size();
    x -= 10.0 + widths.update;
    button(painter, Rect{x, rowY, widths.update, h}, update_label(), updates == 0 ? ButtonKind::Secondary : ButtonKind::Primary, "update_all", {}, Icon::Download,
           updates > 0 && !m_catalog.busy());

    // The channel, a select box opening its menu
    x -= 10.0 + widths.channel;
    const Rect channelBox{x, rowY, widths.channel, h};
    ControlState channelState;
    channelState.enabled = !m_catalog.channel_managed();
    channelState.hovered = m_hovered == "channel/";
    channelState.active = m_menuOwner == "channel";
    painter.select_box(channelBox, channel_label(), channelState);
    if (channelState.enabled) {
        m_hits.push_back(Hit{channelBox, "channel", {}, {}});
    }
    const double line = (wraps ? kToolbar + kToolbarRow : kToolbar) - 0.5;
    canvas.set_pen(m_theme.separator);
    canvas.draw_line(Point{kPad, line}, Point{m_width - kPad, line});
}

//=============================================================================================================

double LauncherCatalogFigure::draw_banner(Canvas& canvas, const ChromePainter& painter, double y) const
{
    std::string text;
    StatusSeverity severity = StatusSeverity::Warning;
    if (!m_catalog.locked_out().empty()) {
        text = "Changes wait while MNE Scan acquires: " + m_catalog.locked_out();
        severity = StatusSeverity::Info;
    } else if (m_catalog.state() == CatalogState::Stale) {
        text = "The catalog of " + m_catalog.published().substr(0, 10) + " is shown: " + m_catalog.manifest_error();
    } else if (m_catalog.state() == CatalogState::Unavailable) {
        text = capital(m_catalog.manifest_error());
    } else {
        return y;
    }
    const Rect banner{kPad, y + 12.0, m_width - 2.0 * kPad, kBanner - 8.0};
    const Color tone = severity_color(m_theme, severity);
    painter.surface(banner, m_theme.radius_medium, blend_over(m_theme.surface, with_alpha(tone, 24)), with_alpha(tone, 90));
    painter.icon(severity_icon(severity), Rect{banner.x + 14.0, banner.y + (banner.height - 18.0) / 2.0, 18.0, 18.0}, tone);
    painter.text(Rect{banner.x + 42.0, banner.y, banner.width - 150.0, banner.height}, painter.elided(text, m_theme.font(m_theme.font_size), banner.width - 150.0),
                 m_theme.font(m_theme.font_size), m_theme.text);
    if (severity == StatusSeverity::Warning) {
        const double width = painter.button_width("Try again");
        button(painter, Rect{banner.right() - width - 8.0, banner.y + 6.0, width, banner.height - 12.0}, "Try again", ButtonKind::Ghost, "refresh", {});
    }
    static_cast<void>(canvas);
    return y + kBanner + 8.0;
}

//=============================================================================================================

double LauncherCatalogFigure::draw_section(Canvas& canvas, const ChromePainter& painter, double y, const std::string& title, const std::string& note,
                                           const std::vector<const LauncherCard*>& cards) const
{
    if (cards.empty()) {
        return y;
    }
    const Font heading = semibold(m_theme, m_theme.title_font_size + 2.0);
    painter.text(Rect{kPad, y + 14.0, 300.0, 30.0}, title, heading, m_theme.text);
    const double titleWidth = painter.text_width(heading, title);
    painter.text(Rect{kPad + titleWidth + 12.0, y + 14.0, 400.0, 30.0}, note, m_theme.font(m_theme.font_size), m_theme.muted_text);
    y += kSection;
    if (m_catalog.layout() == CatalogLayout::List) {
        const double width = m_width - 2.0 * kPad;
        const Rect table{kPad, y, width, kListHead + kRow * static_cast<double>(cards.size())};
        painter.surface(table, m_theme.corner_radius, m_theme.surface, m_theme.border, Theme::Elevation::Raised);
        // The column titles
        const Font caption = semibold(m_theme, m_theme.caption_font_size);
        const double nameWidth = std::max(220.0, width * 0.26);
        const double descriptionWidth = std::max(160.0, width - nameWidth - 600.0);
        const std::array<std::pair<double, const char*>, 4> columns{
            {{20.0, "COMPONENT"}, {20.0 + nameWidth, "DESCRIPTION"}, {20.0 + nameWidth + descriptionWidth + 24.0, "VERSION"}, {width - 300.0, "ACTIONS"}}};
        for (const auto& [x, label] : columns) {
            painter.text(Rect{table.x + x, y, 200.0, kListHead}, label, caption, m_theme.muted_text);
        }
        canvas.set_pen(m_theme.separator);
        canvas.draw_line(Point{table.x, y + kListHead - 0.5}, Point{table.right(), y + kListHead - 0.5});
        double rowY = y + kListHead;
        for (std::size_t i = 0; i < cards.size(); ++i) {
            const Rect row{table.x, rowY, width, kRow};
            draw_row(canvas, painter, *cards[i], row);
            if (i + 1 < cards.size()) {
                canvas.set_pen(m_theme.separator);
                canvas.draw_line(Point{row.x + 16.0, row.bottom() - 0.5}, Point{row.right() - 16.0, row.bottom() - 0.5});
            }
            rowY += kRow;
        }
        return y + table.height + kGap;
    }
    const int count = columns();
    const double cardWidth = (m_width - 2.0 * kPad - kGap * static_cast<double>(count - 1)) / static_cast<double>(count);
    for (std::size_t i = 0; i < cards.size(); ++i) {
        const auto column = static_cast<double>(i % static_cast<std::size_t>(count));
        const auto row = static_cast<double>(i / static_cast<std::size_t>(count));
        draw_card(canvas, painter, *cards[i], Rect{kPad + column * (cardWidth + kGap), y + row * (kCard + kGap), cardWidth, kCard});
    }
    const auto rows = static_cast<double>((cards.size() + static_cast<std::size_t>(count) - 1) / static_cast<std::size_t>(count));
    return y + rows * kCard + (rows - 1.0) * kGap + kGap;
}

//=============================================================================================================

void LauncherCatalogFigure::draw_component_icon(Canvas& canvas, const ChromePainter& painter, const LauncherCard& card, const Rect& box) const
{
    if (const ApplicationIcon* known = icon(card.id)) {
        painter.application_icon(box, *known);
        return;
    }
    // A monogram in the style of the icons: white, the frame along the rounded outline and two letters of the accent
    const double radius = box.width * 0.225;
    const double border = std::max(1.0, box.width * 0.016);
    canvas.save();
    canvas.set_antialiasing(true);
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(m_theme.accent));
    canvas.draw_rounded_rect(box, radius, radius);
    canvas.set_brush(Brush::solid(Color{255, 255, 255}));
    canvas.draw_rounded_rect(box.adjusted(border, border, -border, -border), radius - border, radius - border);
    canvas.restore();
    painter.text(Rect{box.x + box.width * 0.12, box.y + box.height * 0.08, box.width * 0.8, box.height * 0.5}, monogram_of(card), m_theme.font(box.height * 0.40),
                 m_theme.accent);
}

//=============================================================================================================

void LauncherCatalogFigure::draw_card(Canvas& canvas, const ChromePainter& painter, const LauncherCard& card, const Rect& rect) const
{
    const bool selected = m_catalog.selected() == card.id;
    const bool hovered = m_hovered == "select/" + card.id;
    painter.surface(rect, m_theme.radius_large, m_theme.surface, selected ? m_theme.accent : (hovered ? m_theme.border_strong : m_theme.border), Theme::Elevation::Raised);
    if (selected) {
        Pen outline;
        outline.color = m_theme.accent;
        outline.width = 2.0;
        canvas.set_pen(outline);
        canvas.set_brush(Brush());
        canvas.draw_rounded_rect(rect, m_theme.radius_large, m_theme.radius_large);
    }
    m_drawn.emplace_back(card.id, rect);
    m_hits.push_back(Hit{rect, "select", card.id, {}});

    const Rect icon{rect.x + 20.0, rect.y + 20.0, 60.0, 60.0};
    draw_component_icon(canvas, painter, card, icon);
    const double textX = rect.x + 96.0;
    const double textWidth = rect.right() - textX - 52.0;
    const Font name = semibold(m_theme, m_theme.title_font_size + 1.0);
    painter.text(Rect{textX, rect.y + 20.0, textWidth, 24.0}, painter.elided(card.name, name, textWidth), name, m_theme.text);
    double chipX = textX + std::min(textWidth, painter.text_width(name, card.name)) + 10.0;
    if (!card.running.empty() && chipX + 80.0 < rect.right() - 48.0) {
        const double width = painter.chip_width("Running");
        painter.chip(Rect{chipX, rect.y + 23.0, width, 20.0}, "Running", StatusSeverity::Positive);
        chipX += width + 6.0;
    }
    if (card.update && card.downloaded && chipX + 90.0 < rect.right() - 48.0) {
        painter.chip(Rect{chipX, rect.y + 23.0, painter.chip_width("Downloaded"), 20.0}, "Downloaded", StatusSeverity::Info);
    }
    painter.text_block(Rect{textX, rect.y + 48.0, rect.right() - textX - 20.0, 40.0}, card.description, m_theme.font(m_theme.font_size), m_theme.muted_text, 19.0, 2);

    // Publisher and kind on the left, the version on the right
    const double metaY = rect.y + 94.0;
    const Font small = m_theme.font(m_theme.small_font_size);
    const Font smallBold = semibold(m_theme, m_theme.small_font_size);
    painter.text(Rect{rect.x + 20.0, metaY, 40.0, 20.0}, "By", small, m_theme.muted_text);
    const double byWidth = painter.text_width(small, "By ");
    painter.text(Rect{rect.x + 20.0 + byWidth, metaY, 90.0, 20.0}, "MNE-CPP", smallBold, m_theme.text);
    painter.text(Rect{rect.x + 20.0 + byWidth + painter.text_width(smallBold, "MNE-CPP"), metaY, 200.0, 20.0}, std::string(kDot) + kind_label(card.kind), small,
                 m_theme.muted_text);
    std::string version;
    Color versionColor = m_theme.muted_text;
    if (card.is_installed()) {
        version = card.update ? card.installed + kArrow + card.available : "Version " + card.installed;
        versionColor = card.update ? m_theme.accent_foreground : m_theme.muted_text;
    } else if (!card.available.empty()) {
        version = "Version " + card.available;
    }
    painter.text(Rect{rect.right() - 220.0, metaY, 200.0, 20.0}, version, card.update ? smallBold : small, versionColor, Align::Right | Align::VCenter);

    // The "..." menu
    const Rect more{rect.right() - 44.0, rect.y + 14.0, 30.0, 30.0};
    ControlState moreState;
    moreState.hovered = m_hovered == "menu/" + card.id;
    moreState.active = m_menuOwner == card.id;
    painter.icon_button(more, Icon::More, moreState);
    m_hits.push_back(Hit{more, "menu", card.id, {}});

    // The buttons, or the progress of a job
    const Rect area{rect.x + 20.0, rect.bottom() - 20.0 - 36.0, rect.width - 40.0, 36.0};
    if (card.busy()) {
        draw_progress(canvas, painter, card, area);
    } else {
        draw_actions(canvas, painter, card, area, false);
    }
}

//=============================================================================================================

void LauncherCatalogFigure::draw_actions(Canvas& canvas, const ChromePainter& painter, const LauncherCard& card, const Rect& area, bool compact) const
{
    const std::string primary = card.primary();
    const bool free = !m_catalog.busy() && m_catalog.locked_out().empty();
    const Font small = m_theme.font(m_theme.small_font_size);
    if (primary == "update") {
        const std::string label = "Update to " + card.available;
        if (card.opens()) {
            const double openWidth = compact ? 84.0 : (area.width - 12.0) / 2.0;
            const double updateWidth = compact ? std::max(130.0, painter.button_width(label) + 12.0) : area.width - 12.0 - openWidth;
            const double x = compact ? area.right() - openWidth - updateWidth - 8.0 : area.x;
            button(painter, Rect{x, area.y, updateWidth, area.height}, label, ButtonKind::Primary, "primary", card.id, std::nullopt, free);
            button(painter, Rect{x + updateWidth + (compact ? 8.0 : 12.0), area.y, openWidth, area.height}, "Open", ButtonKind::Secondary, "open", card.id);
        } else {
            const double width = compact ? std::max(130.0, painter.button_width(label) + 12.0) : area.width;
            button(painter, Rect{area.right() - width, area.y, width, area.height}, label, ButtonKind::Primary, "primary", card.id, std::nullopt, free);
        }
        return;
    }
    if (primary == "open") {
        const double width = compact ? 84.0 : area.width;
        button(painter, Rect{area.right() - width, area.y, width, area.height}, "Open", ButtonKind::Secondary, "primary", card.id);
        return;
    }
    if (primary == "install") {
        const double width = compact ? 108.0 : 124.0;
        if (!compact) {
            painter.icon(Icon::Download, Rect{area.x, area.y + 10.0, 16.0, 16.0}, m_theme.muted_text);
            painter.text(Rect{area.x + 22.0, area.y, area.width - width - 30.0, area.height}, launcher_size_text(card.size), small, m_theme.muted_text);
        }
        button(painter, Rect{area.right() - width, area.y, width, area.height}, "Install", ButtonKind::Secondary, "primary", card.id, Icon::Download, free);
        return;
    }
    if (primary == "installed") {
        const std::string text = card.origin == "launcher" || card.origin.empty() ? (card.scope == "all" ? "Up to date, for everyone" : "Up to date")
                                                                                  : "Installed by the " + card.origin;
        const double width = painter.chip_width(text);
        painter.chip(Rect{compact ? area.right() - width : area.x, area.y + (area.height - 22.0) / 2.0, width, 22.0}, text, StatusSeverity::Positive);
        return;
    }
    painter.text(Rect{area.x, area.y, area.width, area.height}, "Not offered for this computer", small, m_theme.subtle_text,
                 (compact ? Align::Right : Align::Left) | Align::VCenter);
    static_cast<void>(canvas);
}

//=============================================================================================================

void LauncherCatalogFigure::draw_progress(Canvas& canvas, const ChromePainter& painter, const LauncherCard& card, const Rect& area) const
{
    const Font small = m_theme.font(m_theme.small_font_size);
    const Font smallBold = semibold(m_theme, m_theme.small_font_size);
    std::string label = stage_label(card.stage);
    std::string detail;
    if (card.fraction >= 0.0) {
        detail = std::format("{:.0f}%", card.fraction * 100.0);
        if (card.stage == "download" && card.size > 0) {
            detail += std::format("{}{} of {}", kDot, launcher_size_text(static_cast<std::int64_t>(card.fraction * static_cast<double>(card.size))), launcher_size_text(card.size));
        }
    }
    const double cancelWidth = 30.0;
    const double textWidth = area.width - cancelWidth - 8.0;
    painter.text(Rect{area.x, area.y - 2.0, textWidth, 18.0}, label, smallBold, m_theme.text);
    painter.text(Rect{area.x, area.y - 2.0, textWidth, 18.0}, detail, small, m_theme.muted_text, Align::Right | Align::VCenter);
    const Rect track{area.x, area.y + 24.0, textWidth, 6.0};
    canvas.set_pen(Pen::none());
    canvas.set_brush(Brush::solid(m_theme.surface_sunken));
    canvas.draw_rounded_rect(track, 3.0, 3.0);
    canvas.set_brush(Brush::solid(with_alpha(m_theme.border_strong, 120)));
    canvas.draw_rounded_rect(track, 3.0, 3.0);
    if (card.fraction >= 0.0) {
        canvas.set_brush(Brush::solid(m_theme.accent));
        canvas.draw_rounded_rect(Rect{track.x, track.y, std::max(6.0, track.width * card.fraction), track.height}, 3.0, 3.0);
    } else {
        // Unknown: a third of the track, in the middle
        canvas.set_brush(Brush::solid(with_alpha(m_theme.accent, 160)));
        canvas.draw_rounded_rect(Rect{track.x + track.width / 3.0, track.y, track.width / 3.0, track.height}, 3.0, 3.0);
    }
    canvas.set_brush(Brush());
    if (card.job != "dependency") {
        const Rect cancel{area.right() - cancelWidth, area.y + 6.0, cancelWidth, cancelWidth};
        ControlState state;
        state.hovered = m_hovered == "cancel/" + card.id;
        painter.icon_button(cancel, Icon::Close, state);
        m_hits.push_back(Hit{cancel, "cancel", card.id, card.job});
    }
}

//=============================================================================================================

void LauncherCatalogFigure::draw_row(Canvas& canvas, const ChromePainter& painter, const LauncherCard& card, const Rect& rect) const
{
    const bool selected = m_catalog.selected() == card.id;
    if (selected) {
        canvas.fill_rect(Rect{rect.x + 1.0, rect.y, rect.width - 2.0, rect.height}, Brush::solid(m_theme.selection));
    } else if (m_hovered == "select/" + card.id) {
        canvas.fill_rect(Rect{rect.x + 1.0, rect.y, rect.width - 2.0, rect.height}, Brush::solid(m_theme.hover));
    }
    m_drawn.emplace_back(card.id, rect);
    m_hits.push_back(Hit{rect, "select", card.id, {}});
    const double width = rect.width;
    const double nameWidth = std::max(220.0, width * 0.26);
    const double descriptionWidth = std::max(160.0, width - nameWidth - 600.0);
    draw_component_icon(canvas, painter, card, Rect{rect.x + 20.0, rect.y + 16.0, 36.0, 36.0});
    const Font name = semibold(m_theme, m_theme.font_size + 1.0);
    painter.text(Rect{rect.x + 68.0, rect.y + 12.0, nameWidth - 56.0, 22.0}, painter.elided(card.name, name, nameWidth - 56.0), name, m_theme.text);
    const Font small = m_theme.font(m_theme.small_font_size);
    painter.text(Rect{rect.x + 68.0, rect.y + 34.0, nameWidth - 56.0, 20.0}, kind_label(card.kind) + (card.running.empty() ? std::string() : std::string(kDot) + "Running"), small,
                 card.running.empty() ? m_theme.muted_text : m_theme.positive);
    const Font body = m_theme.font(m_theme.font_size);
    painter.text(Rect{rect.x + 20.0 + nameWidth, rect.y, descriptionWidth, rect.height}, painter.elided(card.description, body, descriptionWidth), body, m_theme.muted_text);
    // The version: installed, and the update after an arrow; or the download
    const double versionX = rect.x + 20.0 + nameWidth + descriptionWidth + 24.0;
    const double versionWidth = rect.right() - 300.0 - versionX - 8.0;
    if (card.is_installed()) {
        const Font version = semibold(m_theme, m_theme.font_size);
        painter.text(Rect{versionX, rect.y, versionWidth, rect.height}, card.installed, version, card.update ? m_theme.accent_foreground : m_theme.text);
        if (card.update) {
            const double installedWidth = painter.text_width(version, card.installed);
            painter.text(Rect{versionX + installedWidth, rect.y, versionWidth - installedWidth, rect.height}, std::string(kArrow) + card.available, body, m_theme.muted_text);
        }
    } else {
        painter.icon(Icon::Download, Rect{versionX, rect.y + (rect.height - 14.0) / 2.0, 14.0, 14.0}, m_theme.muted_text);
        painter.text(Rect{versionX + 20.0, rect.y, versionWidth - 20.0, rect.height}, card.available + std::string(kDot) + launcher_size_text(card.size), small, m_theme.muted_text);
    }
    // The actions on the right: the main button and the "..." menu
    const Rect more{rect.right() - 48.0, rect.y + (rect.height - 30.0) / 2.0, 30.0, 30.0};
    ControlState moreState;
    moreState.hovered = m_hovered == "menu/" + card.id;
    moreState.active = m_menuOwner == card.id;
    painter.icon_button(more, Icon::More, moreState);
    m_hits.push_back(Hit{more, "menu", card.id, {}});
    const Rect area{rect.right() - 300.0, rect.y + (rect.height - 32.0) / 2.0, 300.0 - 58.0, 32.0};
    if (card.busy()) {
        draw_progress(canvas, painter, card, Rect{area.x, area.y - 2.0, area.width, area.height});
    } else {
        draw_actions(canvas, painter, card, area, true);
    }
}

//=============================================================================================================

const LauncherCatalogFigure::Hit* LauncherCatalogFigure::hit_at(Point point) const
{
    // The last drawn is on top: buttons over their card
    for (auto it = m_hits.rbegin(); it != m_hits.rend(); ++it) {
        if (it->rect.contains(point)) {
            return &*it;
        }
    }
    return nullptr;
}

//=============================================================================================================

std::optional<Rect> LauncherCatalogFigure::target(std::string_view action, std::string_view id) const
{
    for (const Hit& hit : m_hits) {
        if (hit.action == action && hit.id == id) {
            return hit.rect;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

const std::vector<std::pair<std::string, Rect>>& LauncherCatalogFigure::drawn() const noexcept
{
    return m_drawn;
}

//=============================================================================================================

std::vector<MenuItemDescription> LauncherCatalogFigure::items_for(const std::string& id) const
{
    std::vector<MenuItemDescription> items;
    const auto item = [](std::string itemId, std::string label, std::optional<Icon> icon, bool enabled = true, bool destructive = false) {
        MenuItemDescription entry;
        entry.id = std::move(itemId);
        entry.label = std::move(label);
        entry.icon = icon;
        entry.enabled = enabled;
        entry.destructive = destructive;
        return entry;
    };
    if (id == "channel") {
        for (const char* channel : {"stable", "beta", "nightly"}) {
            MenuItemDescription entry = item(channel,
                                             std::string(channel) == "stable" ? "Stable: the releases" : (std::string(channel) == "beta" ? "Beta: the next release, to try" : "Nightly: every night's build"),
                                             std::nullopt);
            entry.checkable = true;
            entry.checked = m_catalog.channel() == channel;
            items.push_back(std::move(entry));
        }
        return items;
    }
    const LauncherCard* card = m_catalog.find(id);
    if (card == nullptr) {
        return items;
    }
    const bool free = !m_catalog.busy() && m_catalog.locked_out().empty();
    const bool managed = card->is_installed() && (card->origin == "launcher" || card->origin.empty());
    MenuItemDescription separator;
    separator.separator = true;
    items.push_back(item("details", "Details", Icon::Info));
    items.push_back(separator);
    // Its pages on the web
    items.push_back(item("manual", "Manual \xE2\x86\x97", Icon::Help, !card->manual_url.empty()));
    items.push_back(item("notes", "Release notes \xE2\x86\x97", Icon::Notes, !card->release_notes_url.empty()));
    items.push_back(item("source", "Source \xE2\x86\x97", Icon::Folder, !card->source_url.empty()));
    if (card->is_installed()) {
        items.push_back(separator);
        items.push_back(item("repair", "Repair", Icon::Refresh, managed && free));
        // After a rollback the version kept is the newer one: going back to it is no rollback (LA-008)
        const bool newer = !card->previous.empty() && compare_versions(card->previous, card->installed) > 0;
        items.push_back(item("rollback", card->previous.empty() ? std::string("Roll back") : (newer ? "Switch back to " : "Roll back to ") + card->previous, Icon::ChevronLeft,
                             managed && free && !card->previous.empty()));
        items.push_back(separator);
        items.push_back(item("remove", "Remove", Icon::Trash, managed && free, true));
    } else if (!card->available.empty() && card->for_this_computer) {
        items.push_back(separator);
        items.push_back(item("install_user", "Install for me", Icon::User, free));
        items.push_back(item("install_all", "Install for everyone on this computer", Icon::Lock, free));
    }
    return items;
}

//=============================================================================================================

bool LauncherCatalogFigure::open_menu(const std::string& id)
{
    const std::vector<MenuItemDescription> items = items_for(id);
    if (items.empty() || m_metrics == nullptr) {
        return false;
    }
    std::optional<Rect> anchor = target(id == "channel" ? "channel" : "menu", id == "channel" ? std::string_view() : std::string_view(id));
    if (!anchor) {
        return false;
    }
    m_menu.open(items, *anchor, Rect{0.0, 0.0, m_width, std::max(m_height, content_height())}, m_theme, *m_metrics, id == "channel" ? anchor->width : 220.0);
    m_menuOwner = id;
    changed(Change::Appearance);
    return true;
}

//=============================================================================================================

std::vector<MenuItemDescription> LauncherCatalogFigure::menu_items() const
{
    return m_menu.is_open() ? m_menu.items() : std::vector<MenuItemDescription>{};
}

//=============================================================================================================

const std::string& LauncherCatalogFigure::menu_owner() const noexcept
{
    return m_menuOwner;
}

//=============================================================================================================

void LauncherCatalogFigure::close_menu()
{
    m_menu.close();
    m_menuOwner.clear();
    changed(Change::Appearance);
}

//=============================================================================================================

bool LauncherCatalogFigure::press(Point point, Modifier /*modifiers*/)
{
    if (m_menu.is_open()) {
        PointerEvent event;
        event.type = PointerEvent::Type::Press;
        event.x = point.x;
        event.y = point.y;
        event.button = MouseButton::Left;
        m_menu.handle_pointer(event);
        if (!m_menu.is_open()) {
            m_menuOwner.clear();
        }
        changed(Change::Appearance);
        return true;
    }
    const Hit* hit = hit_at(point);
    if (hit == nullptr) {
        return false;
    }
    m_pressed = hit_key(*hit);
    changed(Change::Appearance);
    return true;
}

//=============================================================================================================

void LauncherCatalogFigure::release(Point point)
{
    if (m_menu.is_open()) {
        PointerEvent event;
        event.type = PointerEvent::Type::Release;
        event.x = point.x;
        event.y = point.y;
        event.button = MouseButton::Left;
        const std::string chosen = m_menu.handle_pointer(event);
        if (!chosen.empty()) {
            const std::string owner = std::exchange(m_menuOwner, {});
            m_menu.close();
            if (m_act) {
                m_act(owner == "channel" ? "channel" : "menu." + chosen, owner == "channel" ? std::string() : owner, chosen);
            }
        }
        changed(Change::Appearance);
        return;
    }
    const std::string pressed = std::exchange(m_pressed, {});
    const Hit* hit = hit_at(point);
    changed(Change::Appearance);
    if (hit == nullptr || hit_key(*hit) != pressed) {
        return;
    }
    if (hit->action == "menu" || hit->action == "channel") {
        open_menu(hit->action == "channel" ? std::string("channel") : hit->id);
        return;
    }
    if (m_act) {
        m_act(hit->action, hit->id, hit->value);
    }
}

//=============================================================================================================

void LauncherCatalogFigure::hover(std::optional<Point> point)
{
    if (m_menu.is_open() && point) {
        PointerEvent event;
        event.type = PointerEvent::Type::Move;
        event.x = point->x;
        event.y = point->y;
        m_menu.handle_pointer(event);
        changed(Change::Appearance);
        return;
    }
    const Hit* hit = point ? hit_at(*point) : nullptr;
    const std::string key = hit != nullptr ? hit_key(*hit) : std::string();
    if (key != m_hovered) {
        m_hovered = key;
        changed(Change::Appearance);
    }
}

//=============================================================================================================

bool LauncherCatalogFigure::double_click(Point point)
{
    const Hit* hit = hit_at(point);
    if (hit == nullptr || hit->action != "select" || !m_act) {
        return false;
    }
    // A double click opens what opens
    if (const LauncherCard* card = m_catalog.find(hit->id); card != nullptr && card->is_installed() && card->opens()) {
        m_act("open", hit->id, {});
        return true;
    }
    return false;
}
