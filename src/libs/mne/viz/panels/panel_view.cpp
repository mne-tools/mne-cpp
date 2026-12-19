//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     panel_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    PanelView class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "panel_view.h"
#include "panel.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

RenderSurfaceSize size_of_rect(const Rect& rect, double ratio)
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

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

PanelView::PanelView(std::shared_ptr<Panel> panel, Theme theme)
: m_panel(std::move(panel))
, m_theme(std::move(theme))
, m_formView(*m_panel, m_theme)
, m_formSurface(*this)
, m_figureSurface(*this)
{
    if (m_panel->figure()) {
        m_figureView = std::make_unique<FigureView>(*m_panel->figure(), m_theme);
        m_figureView->set_background(m_theme.surface);
    }
}

//=============================================================================================================

PanelView::~PanelView()
{
    m_formView.attach(nullptr);
    if (m_figureView) {
        m_figureView->attach(nullptr);
    }
}

//=============================================================================================================

void PanelView::set_theme(const Theme& theme)
{
    m_theme = theme;
    m_formView.set_theme(theme);
    if (m_figureView) {
        m_figureView->set_theme(theme);
        m_figureView->set_background(theme.surface);
    }
    if (RenderSurface* s = surface()) {
        s->request_update();
    }
}

//=============================================================================================================

Rect PanelView::form_rect() const
{
    return m_formRect;
}

//=============================================================================================================

Rect PanelView::figure_rect() const
{
    return m_figureRect;
}

//=============================================================================================================

void PanelView::attach(RenderSurface* s)
{
    RenderSurfaceClient::attach(s);
    m_formView.attach(s ? &m_formSurface : nullptr);
    if (m_figureView) {
        m_figureView->attach(s ? &m_figureSurface : nullptr);
    }
}

//=============================================================================================================

void PanelView::resize(const RenderSurfaceSize& size)
{
    m_width = size.width;
    m_height = size.height;
    m_ratio = size.device_pixel_ratio > 0.0 ? size.device_pixel_ratio : 1.0;
    layout();
}

//=============================================================================================================

void PanelView::layout()
{
    Rect form{0.0, 0.0, m_width, m_height};
    Rect figure;
    if (m_figureView) {
        double formHeight = 0.0;
        if (!m_panel->form().fields().empty()) {
            // The rows depend on the width only; the form keeps their height up to its share of the view
            if (m_formRect.width != m_width) {
                m_formView.resize(size_of_rect(Rect{0.0, 0.0, m_width, m_height}, m_ratio));
            }
            formHeight = std::min(std::ceil(m_formView.content_height()), std::floor(m_height * max_form_share));
        }
        form = Rect{0.0, 0.0, m_width, std::max(0.0, formHeight)};
        figure = Rect{0.0, form.height, m_width, std::max(0.0, m_height - form.height)};
        if (figure != m_figureRect) {
            m_figureView->resize(size_of_rect(figure, m_ratio));
        }
        m_figureSurface.set_offset({figure.x, figure.y});
    }
    if (form != m_formRect) {
        m_formView.resize(size_of_rect(form, m_ratio));
    }
    m_formRect = form;
    m_figureRect = figure;
}

//=============================================================================================================

PanelView::Part PanelView::part_at(double x, double y) const
{
    const Point point{x, y};
    if (!m_formRect.empty() && m_formRect.contains(point)) {
        return Part::Form;
    }
    if (m_figureView && !m_figureRect.empty() && m_figureRect.contains(point)) {
        return Part::Figure;
    }
    return Part::None;
}

//=============================================================================================================

RenderSurfaceClient* PanelView::client_of(Part part)
{
    switch (part) {
        case Part::Form:
            return &m_formView;
        case Part::Figure:
            return m_figureView.get();
        case Part::None:
            break;
    }
    return nullptr;
}

//=============================================================================================================

Rect PanelView::rect_of(Part part) const
{
    return part == Part::Figure ? m_figureRect : m_formRect;
}

//=============================================================================================================

bool PanelView::handle_pointer(const PointerEvent& event)
{
    Part part = m_pressed != Part::None ? m_pressed : part_at(event.x, event.y);
    // An open select list of the form takes the pointer wherever it is
    if (!m_formView.open_select().empty()) {
        part = Part::Form;
    }
    if (event.type == PointerEvent::Type::Press) {
        m_pressed = part;
    } else if (event.type == PointerEvent::Type::Release && event.buttons == MouseButtons::None) {
        m_pressed = Part::None;
    }
    if (event.type == PointerEvent::Type::Move) {
        // The part the pointer left forgets its hover
        if (part != Part::Figure && m_figureView) {
            m_figureView->leave();
        }
        if (part != Part::Form) {
            PointerEvent away = event;
            away.x = -1.0;
            away.y = -1.0;
            m_formView.handle_pointer(away);
        }
    }
    RenderSurfaceClient* client = client_of(part);
    if (!client) {
        return false;
    }
    const Rect rect = rect_of(part);
    PointerEvent local = event;
    local.x -= rect.x;
    local.y -= rect.y;
    return client->handle_pointer(local);
}

//=============================================================================================================

bool PanelView::handle_wheel(const WheelEvent& event)
{
    const Part part = part_at(event.x, event.y);
    RenderSurfaceClient* client = client_of(part);
    if (!client) {
        return false;
    }
    const Rect rect = rect_of(part);
    WheelEvent local = event;
    local.x -= rect.x;
    local.y -= rect.y;
    return client->handle_wheel(local);
}

//=============================================================================================================

bool PanelView::handle_key(const KeyEvent& event)
{
    return m_formView.handle_key(event);
}

//=============================================================================================================

bool PanelView::handle_text_editing(const TextEditingEvent& event)
{
    return m_formView.handle_text_editing(event);
}

//=============================================================================================================

bool PanelView::tick(std::int64_t now_ms)
{
    bool animating = m_formView.tick(now_ms);
    if (m_figureView) {
        animating = m_figureView->tick(now_ms) || animating;
    }
    return animating;
}

//=============================================================================================================

void PanelView::set_text_metrics(const TextMetrics* metrics)
{
    RenderSurfaceClient::set_text_metrics(metrics);
    m_formView.set_text_metrics(metrics);
    if (m_figureView) {
        m_figureView->set_text_metrics(metrics);
    }
}

//=============================================================================================================

std::string PanelView::tooltip(double x, double y) const
{
    switch (part_at(x, y)) {
        case Part::Form:
            return m_formView.tooltip(x - m_formRect.x, y - m_formRect.y);
        case Part::Figure:
            return m_figureView->tooltip(x - m_figureRect.x, y - m_figureRect.y);
        case Part::None:
            break;
    }
    return {};
}

//=============================================================================================================

GPUFrame PanelView::frame(const GPUFrameTarget& target)
{
    const double ratio = target.device_pixel_ratio > 0.0 ? target.device_pixel_ratio : 1.0;
    m_width = target.pixel_width / ratio;
    m_height = target.pixel_height / ratio;
    m_ratio = ratio;
    // The form's rows may have changed with its values or structure
    layout();
    m_compositor.begin(target, m_theme.surface);
    if (!m_formRect.empty()) {
        m_compositor.add_client(m_formView, m_formRect);
    }
    if (m_figureView && !m_figureRect.empty()) {
        m_compositor.add_client(*m_figureView, m_figureRect);
    }
    return m_compositor.finish();
}

//=============================================================================================================

const GPUResources& PanelView::resources() const
{
    return m_compositor.resources();
}

//=============================================================================================================

SettingsForm* PanelView::settings_form()
{
    return &panel().form();
}
