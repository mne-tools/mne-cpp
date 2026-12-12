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
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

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
    m_drawnMenus = drawn;
    if (!drawn && m_menu.is_open()) {
        m_menu.close();
        request();
    }
}

//=============================================================================================================

void WorkbenchRoot::open_menu()
{
    const std::vector<MenuItemDescription> menus = m_callbacks.menus ? m_callbacks.menus() : std::vector<MenuItemDescription>();
    // The menu bar as one drawn menu: every top-level menu a heading with its entries below
    std::vector<MenuItemDescription> flat;
    for (const MenuItemDescription& menu : menus) {
        if (!flat.empty()) {
            MenuItemDescription separator;
            separator.separator = true;
            flat.push_back(separator);
        }
        MenuItemDescription heading;
        heading.label = menu.label;
        heading.enabled = false;
        flat.push_back(heading);
        for (const MenuItemDescription& item : menu.children) {
            if (item.children.empty()) {
                flat.push_back(item);
            } else {
                for (MenuItemDescription child : item.children) {
                    child.label = item.label + " \xE2\x80\xBA " + child.label;
                    flat.push_back(std::move(child));
                }
            }
        }
    }
    m_menu.open(flat, brand_rect(), Rect{0.0, 0.0, m_width, m_height}, m_shell.theme(), *m_metrics, 260.0);
    request();
}

//=============================================================================================================

Rect WorkbenchRoot::brand_rect() const
{
    return Rect{10.0, 12.0, 150.0, 46.0};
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
    m_shell.attach(surface ? &m_embedded : nullptr);
}

//=============================================================================================================

void WorkbenchRoot::resize(const RenderSurfaceSize& size)
{
    if (m_callbacks.resized) {
        m_callbacks.resized(size);
    }
    m_width = size.width;
    m_height = size.height;
    m_shell.resize(size);
}

//=============================================================================================================

bool WorkbenchRoot::handle_pointer(const PointerEvent& event)
{
    if (m_menu.is_open()) {
        const std::string chosen = m_menu.handle_pointer(event);
        request();
        if (!chosen.empty()) {
            m_menu.close();
            if (m_callbacks.trigger) {
                m_callbacks.trigger(chosen);
            }
        }
        if (m_menu.is_open() || !chosen.empty() || event.type != PointerEvent::Type::Press) {
            return true;
        }
    }
    if (m_drawnMenus && event.type == PointerEvent::Type::Press && event.button == MouseButton::Left && brand_rect().contains({event.x, event.y}) &&
        m_shell.dialog() == nullptr) {
        open_menu();
        return true;
    }
    return m_shell.handle_pointer(event);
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
    return m_shell.handle_wheel(event);
}

//=============================================================================================================

bool WorkbenchRoot::handle_text_editing(const TextEditingEvent& event)
{
    return m_shell.handle_text_editing(event);
}

//=============================================================================================================

bool WorkbenchRoot::handle_key(const KeyEvent& event)
{
    if (m_menu.is_open()) {
        const std::string chosen = m_menu.handle_key(event);
        if (event.key == Key::Escape) {
            m_menu.close();
        }
        request();
        if (!chosen.empty()) {
            m_menu.close();
            if (m_callbacks.trigger) {
                m_callbacks.trigger(chosen);
            }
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
    return m_menu.is_open() ? std::string() : m_shell.tooltip(x, y);
}

//=============================================================================================================

GPUFrame WorkbenchRoot::frame(const GPUFrameTarget& target)
{
    const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
    if (m_width <= 0.0) {
        m_width = target.pixel_width / ratio;
        m_height = target.pixel_height / ratio;
        RenderSurfaceSize size;
        size.width = static_cast<int>(m_width);
        size.height = static_cast<int>(m_height);
        size.pixel_width = target.pixel_width;
        size.pixel_height = target.pixel_height;
        size.device_pixel_ratio = ratio;
        m_shell.resize(size);
    }
    const Theme& theme = m_shell.theme();
    m_compositor.begin(target, theme.background);
    m_compositor.add_client(m_shell, Rect{0.0, 0.0, m_width, m_height});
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
