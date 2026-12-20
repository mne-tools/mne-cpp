//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     workbench_root.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    WorkbenchRoot: the shell of an application window with its drawn menu bar.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "workbench_root.h"

#include <mne/viz/figures/canvas.h>
#include <mne/viz/workbench/chrome_painter.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <cmath>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr double kTitlePadding = 10.0; // Left and right of a title
constexpr double kBarInset = 8.0;      // Before the first title

/** The entries of a top-level menu as one drawn list: a submenu is a heading with its entries below; without icons, as menu bars have them. */
std::vector<MenuItemDescription> flat_entries(const std::vector<MenuItemDescription>& children)
{
    std::vector<MenuItemDescription> flat;
    for (const MenuItemDescription& item : children) {
        if (item.children.empty()) {
            flat.push_back(item);
            flat.back().icon.reset();
            continue;
        }
        if (!flat.empty() && !flat.back().separator) {
            MenuItemDescription separator;
            separator.separator = true;
            flat.push_back(separator);
        }
        MenuItemDescription heading;
        heading.label = item.label;
        heading.enabled = false;
        flat.push_back(heading);
        for (const MenuItemDescription& child : flat_entries(item.children)) {
            flat.push_back(child);
        }
        MenuItemDescription separator;
        separator.separator = true;
        flat.push_back(separator);
    }
    while (!flat.empty() && flat.back().separator) {
        flat.pop_back();
    }
    return flat;
}

char32_t upper(char32_t c)
{
    return c >= U'a' && c <= U'z' ? c - U'a' + U'A' : c;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

WorkbenchRoot::WorkbenchRoot(WorkbenchShell& shell, Callbacks callbacks)
: m_shell(shell)
, m_callbacks(std::move(callbacks))
, m_embedded(*this)
{
}

//=============================================================================================================

WorkbenchRoot::~WorkbenchRoot()
{
    m_shell.attach(nullptr);
    m_compositor.forget(m_shell);
}

//=============================================================================================================

void WorkbenchRoot::set_drawn_menus(bool drawn)
{
    if (drawn == m_drawnMenus) {
        return;
    }
    m_drawnMenus = drawn;
    close_menus();
    m_embedded.set_offset(shell_origin());
    if (m_width > 0.0) {
        m_shell.resize(shell_size());
    }
    request();
}

//=============================================================================================================

Point WorkbenchRoot::shell_origin() const
{
    return Point{0.0, bar_height()};
}

//=============================================================================================================

double WorkbenchRoot::bar_height() const
{
    return m_drawnMenus ? menu_bar_height : 0.0;
}

//=============================================================================================================

RenderSurfaceSize WorkbenchRoot::shell_size() const
{
    RenderSurfaceSize size = m_size;
    const double ratio = size.device_pixel_ratio > 0.0 ? size.device_pixel_ratio : 1.0;
    size.width = static_cast<int>(std::lround(m_width));
    size.height = std::max(1, static_cast<int>(std::lround(m_height - bar_height())));
    size.pixel_width = static_cast<int>(std::lround(m_width * ratio));
    size.pixel_height = std::max(1, static_cast<int>(std::lround((m_height - bar_height()) * ratio)));
    size.device_pixel_ratio = ratio;
    return size;
}

//=============================================================================================================

void WorkbenchRoot::lay_out_titles()
{
    const std::vector<MenuItemDescription> menus = m_drawnMenus && m_callbacks.menus ? m_callbacks.menus() : std::vector<MenuItemDescription>();
    const Theme& t = m_shell.theme();
    const Font font = t.font(t.font_size);
    std::vector<Title> titles;
    std::vector<char32_t> taken;
    double x = kBarInset;
    for (const MenuItemDescription& menu : menus) {
        if (menu.separator || menu.children.empty()) {
            continue;
        }
        Title title;
        title.label = menu.label;
        title.entries = flat_entries(menu.children);
        const double width = std::ceil(m_metrics->advance(font, menu.label)) + 2.0 * kTitlePadding;
        title.rect = Rect{x, 2.0, width, menu_bar_height - 4.0};
        x += width;
        // The access key: the first letter or digit of the title that no title before took
        for (std::size_t i = 0; i < menu.label.size(); ++i) {
            const auto c = static_cast<unsigned char>(menu.label[i]);
            if (c < 0x80 && std::isalnum(c) != 0 && std::ranges::find(taken, upper(c)) == taken.end()) {
                title.access = i;
                taken.push_back(upper(c));
                break;
            }
        }
        titles.push_back(std::move(title));
    }
    m_titles = std::move(titles);
    m_laidOut = true;
}

//=============================================================================================================

void WorkbenchRoot::refresh_menus()
{
    m_laidOut = false;
    request();
}

//=============================================================================================================

bool WorkbenchRoot::open_menu(const std::string& title)
{
    if (!m_drawnMenus) {
        return false;
    }
    if (!m_laidOut) {
        lay_out_titles();
    }
    for (std::size_t i = 0; i < m_titles.size(); ++i) {
        if (title.empty() || m_titles[i].label == title) {
            open_index(static_cast<int>(i));
            return true;
        }
    }
    return false;
}

//=============================================================================================================

void WorkbenchRoot::open_index(int index)
{
    // The entries as they are now: their check marks and whether they apply follow the window's state
    lay_out_titles();
    if (index < 0 || index >= static_cast<int>(m_titles.size())) {
        return;
    }
    const Title& title = m_titles[static_cast<std::size_t>(index)];
    // Before the first frame the root has no size yet: the menu opens below its title all the same
    const Rect bounds = m_width > 0.0 && m_height > 0.0 ? Rect{0.0, 0.0, m_width, m_height} : Rect{0.0, 0.0, 4096.0, 4096.0};
    m_menu.open(title.entries, title.rect, bounds, m_shell.theme(), *m_metrics, 220.0);
    m_open = index;
    m_selected = index;
    request();
}

//=============================================================================================================

void WorkbenchRoot::close_menus()
{
    if (m_menu.is_open()) {
        m_menu.close();
    }
    m_open = -1;
    m_selected = -1;
    m_keyboard = false;
    request();
}

//=============================================================================================================

std::string WorkbenchRoot::active_menu() const
{
    const int index = m_open >= 0 ? m_open : m_selected;
    return index >= 0 && index < static_cast<int>(m_titles.size()) ? m_titles[static_cast<std::size_t>(index)].label : std::string();
}

//=============================================================================================================

std::optional<Rect> WorkbenchRoot::menu_title_rect(const std::string& title) const
{
    for (const Title& entry : m_titles) {
        if (entry.label == title) {
            return entry.rect;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

char32_t WorkbenchRoot::access_key(const std::string& title) const
{
    for (const Title& entry : m_titles) {
        if (entry.label == title && entry.access != std::string::npos) {
            return upper(static_cast<unsigned char>(entry.label[entry.access]));
        }
    }
    return 0;
}

//=============================================================================================================

int WorkbenchRoot::title_at(Point p) const
{
    if (!m_drawnMenus || p.y < 0.0 || p.y >= menu_bar_height) {
        return -1;
    }
    for (std::size_t i = 0; i < m_titles.size(); ++i) {
        if (p.x >= m_titles[i].rect.x && p.x < m_titles[i].rect.right()) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

//=============================================================================================================

void WorkbenchRoot::request()
{
    ++m_revision;
    if (RenderSurface* s = surface()) {
        s->request_update();
    }
}

//=============================================================================================================

void WorkbenchRoot::attach(RenderSurface* surface)
{
    RenderSurfaceClient::attach(surface);
    m_embedded.set_offset(shell_origin());
    m_shell.attach(surface ? &m_embedded : nullptr);
}

//=============================================================================================================

void WorkbenchRoot::resize(const RenderSurfaceSize& size)
{
    if (m_callbacks.resized) {
        m_callbacks.resized(size);
    }
    m_size = size;
    m_width = size.width;
    m_height = size.height;
    m_shell.resize(shell_size());
    request();
}

//=============================================================================================================

bool WorkbenchRoot::handle_pointer(const PointerEvent& event)
{
    const Point p{event.x, event.y};
    const int over = title_at(p);
    if (over != m_hovered && m_drawnMenus) {
        m_hovered = over;
        request();
    }
    if (m_menu.is_open()) {
        // The pointer over another title opens that menu; a press on the open title closes it
        if (over >= 0 && event.type == PointerEvent::Type::Move && over != m_open) {
            open_index(over);
            return true;
        }
        if (over >= 0 && event.type == PointerEvent::Type::Press) {
            if (over == m_open) {
                close_menus();
            } else {
                open_index(over);
            }
            return true;
        }
        const std::string chosen = m_menu.handle_pointer(event);
        request();
        if (!chosen.empty()) {
            close_menus();
            if (m_callbacks.trigger) {
                m_callbacks.trigger(chosen);
            }
            return true;
        }
        if (!m_menu.is_open()) {
            close_menus();
        }
        if (m_menu.is_open() || event.type != PointerEvent::Type::Press) {
            return true;
        }
    }
    if (m_drawnMenus && p.y < menu_bar_height) {
        if (!m_laidOut) {
            lay_out_titles();
        }
        if (event.type == PointerEvent::Type::Press && event.button == MouseButton::Left && over >= 0 && m_shell.dialog() == nullptr) {
            m_keyboard = false;
            open_index(over);
        } else if (event.type == PointerEvent::Type::Press && m_selected >= 0) {
            close_menus();
        }
        if (RenderSurface* s = surface(); s != nullptr && event.type == PointerEvent::Type::Move) {
            s->set_cursor(CursorShape::Default);
        }
        return true;
    }
    if (event.type == PointerEvent::Type::Press && m_selected >= 0) {
        close_menus();
    }
    PointerEvent local = event;
    local.y -= bar_height();
    return m_shell.handle_pointer(local);
}

//=============================================================================================================

bool WorkbenchRoot::handle_wheel(const WheelEvent& event)
{
    if (m_menu.is_open()) {
        if (m_menu.handle_wheel(event)) {
            request();
        }
        return false;
    }
    if (event.y < bar_height()) {
        return false;
    }
    WheelEvent local = event;
    local.y -= bar_height();
    return m_shell.handle_wheel(local);
}

//=============================================================================================================

bool WorkbenchRoot::handle_text_editing(const TextEditingEvent& event)
{
    return m_shell.handle_text_editing(event);
}

//=============================================================================================================

bool WorkbenchRoot::handle_key(const KeyEvent& event)
{
    if (m_drawnMenus && m_shell.dialog() == nullptr) {
        const bool alt = has_flag(event.modifiers, Modifier::Alt);
        const bool command = has_flag(event.modifiers, Modifier::Ctrl) || has_flag(event.modifiers, Modifier::Meta);
        if (!m_laidOut) {
            lay_out_titles();
        }
        const int count = static_cast<int>(m_titles.size());
        // Alt alone or F10 selects the first title, or steps out of the bar
        if (event.key == Key::Menu || (event.key == Key::F10 && !alt && !command)) {
            if (m_open >= 0 || m_selected >= 0) {
                close_menus();
            } else if (count > 0) {
                m_selected = 0;
                m_keyboard = true;
                request();
            }
            return true;
        }
        // An access key: with Alt, or alone while the bar is selected
        const bool selected = m_open >= 0 || m_selected >= 0;
        if (event.key == Key::Character && !command && (alt || (selected && m_open < 0))) {
            for (int i = 0; i < count; ++i) {
                const Title& title = m_titles[static_cast<std::size_t>(i)];
                if (title.access != std::string::npos && upper(static_cast<unsigned char>(title.label[title.access])) == upper(event.character)) {
                    m_keyboard = true;
                    open_index(i);
                    return true;
                }
            }
        }
        if (selected && count > 0) {
            const int current = m_open >= 0 ? m_open : m_selected;
            switch (event.key) {
                case Key::Left:
                case Key::Right: {
                    const int next = ((current + (event.key == Key::Right ? 1 : -1)) % count + count) % count;
                    if (m_open >= 0) {
                        open_index(next);
                    } else {
                        m_selected = next;
                        request();
                    }
                    return true;
                }
                case Key::Escape:
                    if (m_open >= 0 && m_keyboard) {
                        // Back to the selected title, as on Windows
                        m_menu.close();
                        m_open = -1;
                        m_selected = current;
                        request();
                    } else {
                        close_menus();
                    }
                    return true;
                default:
                    break;
            }
            if (m_open < 0) {
                if (event.key == Key::Down || event.key == Key::Return || event.is_character(U' ')) {
                    open_index(current);
                    return true;
                }
                if (event.key != Key::Tab) {
                    // Any other key leaves the bar and goes where it would have gone
                    close_menus();
                }
            }
        }
    }
    if (m_menu.is_open()) {
        const std::string chosen = m_menu.handle_key(event);
        request();
        if (!chosen.empty()) {
            close_menus();
            if (m_callbacks.trigger) {
                m_callbacks.trigger(chosen);
            }
        } else if (!m_menu.is_open()) {
            close_menus();
        }
        return true;
    }
    // Escape never closes the window: hosts close it on an unused Escape
    return m_shell.handle_key(event) || event.key == Key::Escape;
}

//=============================================================================================================

bool WorkbenchRoot::tick(std::int64_t now_ms)
{
    const bool animating = m_shell.tick(now_ms);
    return animating || m_embedded.take_update();
}

//=============================================================================================================

void WorkbenchRoot::set_text_metrics(const TextMetrics* metrics)
{
    m_metrics = metrics ? metrics : &m_approximate;
    m_shell.set_text_metrics(metrics);
    ++m_revision;
}

//=============================================================================================================

std::string WorkbenchRoot::tooltip(double x, double y) const
{
    if (m_menu.is_open() || y < bar_height()) {
        return {};
    }
    return m_shell.tooltip(x, y - bar_height());
}

//=============================================================================================================

DisplayList WorkbenchRoot::draw_bar() const
{
    const Theme& t = m_shell.theme();
    Canvas canvas(std::max(1.0, m_width), menu_bar_height, t.chrome);
    canvas.set_antialiasing(true);
    const ChromePainter painter(canvas, t, *m_metrics);
    const Font font = t.font(t.font_size);
    for (std::size_t i = 0; i < m_titles.size(); ++i) {
        const Title& title = m_titles[i];
        const int index = static_cast<int>(i);
        const bool open = index == m_open;
        const bool selected = index == m_selected && m_open < 0;
        if (open || selected || index == m_hovered) {
            canvas.set_pen(Pen::none());
            canvas.set_brush(Brush::solid(open ? t.pressed : t.hover));
            canvas.draw_rounded_rect(title.rect, t.radius_small, t.radius_small);
        }
        if (selected && m_keyboard) {
            painter.focus_ring(title.rect, t.radius_small);
        }
        const Rect text{title.rect.x + kTitlePadding, title.rect.y, title.rect.width - 2.0 * kTitlePadding, title.rect.height};
        painter.text(text, title.label, font, t.text);
        // The access keys are underlined while the bar is used with the keyboard, as on Windows
        if (m_keyboard && title.access != std::string::npos) {
            const double before = m_metrics->advance(font, title.label.substr(0, title.access));
            const double letter = m_metrics->advance(font, title.label.substr(title.access, 1));
            const double y = std::round(text.center().y + t.font_size * 0.5) + 1.5;
            canvas.set_pen(Pen{t.text, 1.0});
            canvas.draw_line({text.x + before, y}, {text.x + before + letter, y});
        }
    }
    return canvas.take();
}

//=============================================================================================================

GPUFrame WorkbenchRoot::frame(const GPUFrameTarget& target)
{
    const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
    if (m_width <= 0.0) {
        m_width = target.pixel_width / ratio;
        m_height = target.pixel_height / ratio;
        m_size.width = static_cast<int>(m_width);
        m_size.height = static_cast<int>(m_height);
        m_size.pixel_width = target.pixel_width;
        m_size.pixel_height = target.pixel_height;
        m_size.device_pixel_ratio = ratio;
        m_shell.resize(shell_size());
    }
    const Theme& theme = m_shell.theme();
    m_compositor.begin(target, theme.background);
    if (m_drawnMenus) {
        // The titles follow the window's menus (refresh_menus())
        if (!m_laidOut) {
            lay_out_titles();
        }
        std::uint64_t key = m_revision;
        for (const Title& title : m_titles) {
            key = key * 1000003ULL + std::hash<std::string>{}(title.label);
        }
        key = key * 31ULL + static_cast<std::uint64_t>(theme.is_dark);
        m_compositor.add_layer("menubar", Rect{0.0, 0.0, m_width, menu_bar_height}, key, [this]() { return draw_bar(); });
    }
    m_compositor.add_client(m_shell, Rect{0.0, bar_height(), m_width, std::max(1.0, m_height - bar_height())});
    if (m_menu.is_open()) {
        const Rect layer = m_menu.layer_rect();
        m_compositor.add_layer("menu", layer, m_menu.revision() * 1000003ULL + m_revision, [this, layer]() {
            Canvas canvas(std::max(1.0, layer.width), std::max(1.0, layer.height), Color::transparent());
            canvas.set_antialiasing(true);
            canvas.translate(-layer.x, -layer.y);
            m_menu.paint(canvas, m_shell.theme(), *m_metrics);
            return canvas.take();
        });
    }
    GPUFrame composed = m_compositor.finish();
    m_unchanged = composed.damage.has_value() && composed.damage->empty();
    return composed;
}

//=============================================================================================================

const GPUResources& WorkbenchRoot::resources() const
{
    return m_compositor.resources();
}
