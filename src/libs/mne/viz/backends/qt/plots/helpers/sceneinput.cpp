//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sceneinput.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of the Qt to mne_scene input event translation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sceneinput.h"

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;

namespace
{

mne::viz::Modifier toSceneModifiers(Qt::KeyboardModifiers modifiers)
{
    viz::Modifier result = viz::Modifier::None;
    if (modifiers & Qt::ShiftModifier)
        result = result | viz::Modifier::Shift;
    if (modifiers & Qt::ControlModifier)
        result = result | viz::Modifier::Ctrl;
    if (modifiers & Qt::AltModifier)
        result = result | viz::Modifier::Alt;
    if (modifiers & Qt::MetaModifier)
        result = result | viz::Modifier::Meta;
    return result;
}

// Qt's mouse buttons and their scene counterparts
constexpr std::array<std::pair<int, viz::Key>, 14> kKeys = {{
    {Qt::Key_Escape, viz::Key::Escape},
    {Qt::Key_Return, viz::Key::Return},
    {Qt::Key_Enter, viz::Key::Return},
    {Qt::Key_Tab, viz::Key::Tab},
    {Qt::Key_Backspace, viz::Key::Backspace},
    {Qt::Key_Delete, viz::Key::Delete},
    {Qt::Key_Left, viz::Key::Left},
    {Qt::Key_Right, viz::Key::Right},
    {Qt::Key_Up, viz::Key::Up},
    {Qt::Key_Down, viz::Key::Down},
    {Qt::Key_Home, viz::Key::Home},
    {Qt::Key_End, viz::Key::End},
    {Qt::Key_PageUp, viz::Key::PageUp},
    {Qt::Key_PageDown, viz::Key::PageDown},
}};

constexpr std::array<std::pair<Qt::MouseButton, viz::MouseButton>, 3> kButtons = {{
    {Qt::LeftButton, viz::MouseButton::Left},
    {Qt::RightButton, viz::MouseButton::Right},
    {Qt::MiddleButton, viz::MouseButton::Middle},
}};

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::int64_t mne::viz::qt::scene_timestamp_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

//=============================================================================================================

mne::viz::PointerEvent mne::viz::qt::to_scene_pointer_event(const QMouseEvent& event, viz::PointerEvent::Type type)
{
    viz::PointerEvent pointer;
    pointer.type = type;
    pointer.x = event.position().x();
    pointer.y = event.position().y();
    for (const auto& [qtButton, button] : kButtons) {
        if (event.button() == qtButton) {
            pointer.button = button;
        }
        if (event.buttons() & qtButton) {
            pointer.buttons = pointer.buttons | viz::button_flag(button);
        }
    }
    pointer.modifiers = toSceneModifiers(event.modifiers());
    pointer.timestamp_ms = scene_timestamp_ms();
    return pointer;
}

//=============================================================================================================

mne::viz::WheelEvent mne::viz::qt::to_scene_wheel_event(const QWheelEvent& event)
{
    viz::WheelEvent wheel;
    wheel.x = event.position().x();
    wheel.y = event.position().y();
    wheel.angle_delta_x = event.angleDelta().x();
    wheel.angle_delta_y = event.angleDelta().y();
    wheel.modifiers = toSceneModifiers(event.modifiers());
    wheel.timestamp_ms = scene_timestamp_ms();
    return wheel;
}

//=============================================================================================================

mne::viz::KeyEvent mne::viz::qt::to_scene_key_event(const QKeyEvent& event)
{
    viz::KeyEvent key;
    key.modifiers = toSceneModifiers(event.modifiers());
    key.timestamp_ms = scene_timestamp_ms();
    for (const auto& [qtKey, sceneKey] : kKeys) {
        if (event.key() == qtKey) {
            key.key = sceneKey;
            return key;
        }
    }
    // Printable keys: the typed character, or Qt's code of the key, which is its upper-case Latin-1 character
    const QString typed = event.text();
    if (typed.size() == 1 && typed.at(0).isPrint()) {
        key.key = viz::Key::Character;
        key.character = typed.at(0).unicode();
    } else if (event.key() >= Qt::Key_Space && event.key() <= Qt::Key_ydiaeresis) {
        key.key = viz::Key::Character;
        key.character = static_cast<char32_t>(event.key());
    }
    return key;
}

//=============================================================================================================

Qt::CursorShape mne::viz::qt::to_qt_cursor(viz::CursorShape shape)
{
    switch (shape) {
        case viz::CursorShape::SizeHorizontal:
            return Qt::SizeHorCursor;
        case viz::CursorShape::SizeVertical:
            return Qt::SizeVerCursor;
        case viz::CursorShape::SizeAll:
            return Qt::SizeAllCursor;
        case viz::CursorShape::Text:
            return Qt::IBeamCursor;
        case viz::CursorShape::Pointer:
            return Qt::PointingHandCursor;
        case viz::CursorShape::Crosshair:
            return Qt::CrossCursor;
        case viz::CursorShape::Wait:
            return Qt::WaitCursor;
        case viz::CursorShape::Busy:
            return Qt::BusyCursor;
        case viz::CursorShape::Forbidden:
            return Qt::ForbiddenCursor;
        case viz::CursorShape::SizeDiagonalDown:
            return Qt::SizeFDiagCursor;
        case viz::CursorShape::SizeDiagonalUp:
            return Qt::SizeBDiagCursor;
        case viz::CursorShape::Default:
            break;
    }
    return Qt::ArrowCursor;
}
