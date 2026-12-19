//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scene_figure.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    SceneFigure class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scene_figure.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SceneFigure::~SceneFigure() = default;

//=============================================================================================================

bool SceneFigure::zoomable() const
{
    // A figure lays itself out to its view unless it says it is zoomed: the wheel over a fixed layout (an inspector
    // section, a panel) then scrolls what holds it instead of shrinking the figure in its place
    return false;
}

//=============================================================================================================

void SceneFigure::resize(double /*width*/, double /*height*/)
{
}

//=============================================================================================================

bool SceneFigure::press(Point /*point*/, Modifier /*modifiers*/)
{
    return false;
}

//=============================================================================================================

void SceneFigure::release(Point /*point*/)
{
}

//=============================================================================================================

void SceneFigure::drag(Point /*point*/)
{
}

//=============================================================================================================

void SceneFigure::hover(std::optional<Point> /*point*/)
{
}

//=============================================================================================================

bool SceneFigure::double_click(Point /*point*/)
{
    return false;
}

//=============================================================================================================

bool SceneFigure::band_selection_enabled() const
{
    return false;
}

//=============================================================================================================

void SceneFigure::band_selected(const Rect& /*band*/, Modifier /*modifiers*/)
{
}

//=============================================================================================================

int SceneFigure::add_listener(std::function<void(Change)> listener)
{
    const int id = m_nextListener++;
    m_listeners.emplace(id, std::move(listener));
    return id;
}

//=============================================================================================================

void SceneFigure::remove_listener(int id)
{
    m_listeners.erase(id);
}

//=============================================================================================================

void SceneFigure::changed(Change change) const
{
    // A listener may remove itself or others
    const auto listeners = m_listeners;
    for (const auto& [id, listener] : listeners) {
        if (listener) {
            listener(change);
        }
    }
}
