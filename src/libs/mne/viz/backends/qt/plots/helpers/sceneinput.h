//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     sceneinput.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Translation of Qt mouse and wheel events to the toolkit-neutral input events of mne_scene.
 *
 * The interactive scene views (viz::TraceView, viz::BrainViewInteraction) take viz::PointerEvent and
 * viz::WheelEvent; their Qt hosts translate QMouseEvent and QWheelEvent with these functions.
 */

#ifndef DISP_SCENEINPUT_H
#define DISP_SCENEINPUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../../viz_qt_global.h"
#include <mne/viz/views/input_event.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/qnamespace.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>

class QKeyEvent;
class QMouseEvent;
class QWheelEvent;

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

/**
 * @return Monotonic time in milliseconds, the clock of the timestamps of the translated events.
 *
 * @since 3.0.0
 */
VIZQTSHARED_EXPORT std::int64_t scene_timestamp_ms();

/**
 * @param[in] event   Mouse event in logical coordinates of the view.
 * @param[in] type    Kind of pointer event.
 *
 * @return The position, buttons and modifiers of @p event, stamped with scene_timestamp_ms().
 *
 * @since 3.0.0
 */
VIZQTSHARED_EXPORT viz::PointerEvent to_scene_pointer_event(const QMouseEvent& event, viz::PointerEvent::Type type);

/**
 * @param[in] event   Wheel event in logical coordinates of the view.
 *
 * @return The position, angle deltas and modifiers of @p event, stamped with scene_timestamp_ms().
 *
 * @since 3.0.0
 */
VIZQTSHARED_EXPORT viz::WheelEvent to_scene_wheel_event(const QWheelEvent& event);

//=============================================================================================================
/**
 * @param[in] event   Key press.
 *
 * @return The key, its character for printable keys (typed text, or the key's letter in upper case) and the
 *         modifiers of @p event, stamped with scene_timestamp_ms().
 *
 * @since 3.0.0
 */
VIZQTSHARED_EXPORT viz::KeyEvent to_scene_key_event(const QKeyEvent& event);

//=============================================================================================================
/**
 * @param[in] shape   Pointer shape a view asks for.
 *
 * @return The Qt cursor of the shape.
 *
 * @since 3.0.0
 */
VIZQTSHARED_EXPORT Qt::CursorShape to_qt_cursor(viz::CursorShape shape);

} // namespace mne::viz::qt

#endif // DISP_SCENEINPUT_H
