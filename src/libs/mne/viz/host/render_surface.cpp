//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     render_surface.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Default implementations of RenderSurface and RenderSurfaceClient.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "render_surface.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RenderSurface::~RenderSurface() = default;

//=============================================================================================================

void RenderSurface::set_cursor(CursorShape /*shape*/)
{
}

//=============================================================================================================

bool RenderSurface::show_file_dialog(const FileDialogRequest& /*request*/, FileDialogCallback /*done*/) // NOLINT(performance-unnecessary-value-param): hosts keep the callback until the dialog closes
{
    return false;
}

//=============================================================================================================

void RenderSurface::set_clipboard_text(const std::string& /*text*/)
{
}

//=============================================================================================================

std::string RenderSurface::clipboard_text() const
{
    return {};
}

//=============================================================================================================

void RenderSurface::set_text_input(bool /*active*/, const Rect& /*caret*/)
{
}

//=============================================================================================================

RenderSurfaceClient::~RenderSurfaceClient() = default;

//=============================================================================================================

void RenderSurfaceClient::attach(RenderSurface* surface)
{
    m_surface = surface;
}

//=============================================================================================================

void RenderSurfaceClient::resize(const RenderSurfaceSize& /*size*/)
{
}

//=============================================================================================================

bool RenderSurfaceClient::handle_pointer(const PointerEvent& /*event*/)
{
    return false;
}

//=============================================================================================================

bool RenderSurfaceClient::handle_wheel(const WheelEvent& /*event*/)
{
    return false;
}

//=============================================================================================================

bool RenderSurfaceClient::handle_key(const KeyEvent& /*event*/)
{
    return false;
}

//=============================================================================================================

bool RenderSurfaceClient::handle_text_editing(const TextEditingEvent& /*event*/)
{
    return false;
}

//=============================================================================================================

bool RenderSurfaceClient::tick(std::int64_t /*now_ms*/)
{
    return false;
}

//=============================================================================================================

void RenderSurfaceClient::set_text_metrics(const TextMetrics* /*metrics*/)
{
}

//=============================================================================================================

std::string RenderSurfaceClient::tooltip(double /*x*/, double /*y*/) const
{
    return {};
}

//=============================================================================================================

SettingsForm* RenderSurfaceClient::settings_form()
{
    return nullptr;
}

//=============================================================================================================

double RenderSurfaceClient::preferred_height(double /*width*/)
{
    return 0.0;
}

//=============================================================================================================

void RenderSurfaceClient::set_visible_rect(const Rect& /*visible*/)
{
}
