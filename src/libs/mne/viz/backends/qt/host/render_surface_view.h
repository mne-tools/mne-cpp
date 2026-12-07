//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     render_surface_view.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    RenderSurfaceView shows any toolkit-free viz::RenderSurfaceClient in a QRhiWidget.
 *
 * The widget is the viz::RenderSurface of its client: it forwards its size, mouse, wheel and key events and tooltip
 * requests, ticks the client's animations and renders the client's GPUFrame with RhiFrameRenderer. Like the SDL host it
 * offers the client the host services: the clipboard, input methods (compositions as viz::TextEditingEvent), every
 * viz::CursorShape and window-modal file dialogs.
 */

#ifndef VIZ_QT_RENDER_SURFACE_VIEW_H
#define VIZ_QT_RENDER_SURFACE_VIEW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/viz_qt_global.h>
#include <mne/viz/views/input_event.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QRhiWidget>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class QFileDialog;
class QInputMethodEvent;
class QRhi;
class QRhiCommandBuffer;
class QRhiRenderTarget;

namespace mne::viz
{
class RenderSurfaceClient;
} // namespace mne::viz

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

//=============================================================================================================
/**
 * @brief A QRhiWidget that hosts any viz::RenderSurfaceClient, e.g. a viz::TraceBrowserClient.
 *
 * @since 3.0.0
 */
class VIZQTSHARED_EXPORT RenderSurfaceView : public QRhiWidget
{
    Q_OBJECT

public:
    /** Receives a file dialog instead of it being opened, see setFileDialogHook(). */
    using FileDialogHook = std::function<void(QFileDialog& dialog)>;

    //=========================================================================================================
    /**
     * Creates the view without a client, with the graphics API of the platform.
     *
     * @param[in] parent    Parent widget.
     *
     * @since 3.0.0
     */
    explicit RenderSurfaceView(QWidget* parent = nullptr);

    //=========================================================================================================
    /**
     * Detaches the client and releases the GPU resources.
     *
     * @since 3.0.0
     */
    ~RenderSurfaceView() override;

    //=========================================================================================================
    /**
     * Shows a client; the previous one is detached.
     *
     * @param[in] client    The client, not owned; it outlives the view or is replaced first. nullptr shows nothing.
     *
     * @since 3.0.0
     */
    void setClient(viz::RenderSurfaceClient* client);

    //=========================================================================================================
    /**
     * @return The client, or nullptr.
     *
     * @since 3.0.0
     */
    viz::RenderSurfaceClient* client() const;

    //=========================================================================================================
    /**
     * Adds a resource directory where the shaders of the client's pipelines are looked up; the trace shaders are
     * found without one.
     *
     * @param[in] prefix    Resource path ending with '/'.
     *
     * @since 3.0.0
     */
    void addShaderPrefix(const std::string& prefix);

    //=========================================================================================================
    /**
     * Ticks the client's animations and records its frame into a render target; render() does so for the widget's
     * own target.
     *
     * @param[in] rhi       The QRhi of the target.
     * @param[in] target    The render target.
     * @param[in] cb        The command buffer of the frame.
     *
     * @since 3.0.0
     */
    void renderFrame(QRhi* rhi, QRhiRenderTarget* target, QRhiCommandBuffer* cb);

    //=========================================================================================================
    /**
     * @return Milliseconds the last renderFrame() took on the CPU: ticking the client, its frame and recording the
     *         frame's damage for the GPU, e.g. for frame time measurements of an application.
     *
     * @since 3.0.0
     */
    double lastFrameMs() const;

    //=========================================================================================================
    /**
     * @return The number of frames renderFrame() has drawn since the view was made.
     *
     * @since 3.0.0
     */
    std::int64_t frameCount() const;

    //=========================================================================================================
    /**
     * @return What draws the frames: "QRhi" and its graphics API once the view drew, e.g. "QRhi Metal".
     *
     * @since 3.0.0
     */
    std::string rendererName() const;

    //=========================================================================================================
    /**
     * Replaces showing the file dialogs the client asks for, e.g. in tests: the hook receives each dialog, set up
     * from the request and connected to the client's callback, instead of the dialog being opened. The dialog is a
     * child of the view and deletes itself when it is finished.
     *
     * @param[in] hook      The hook; an empty one opens the dialogs again.
     *
     * @since 3.0.0
     */
    void setFileDialogHook(FileDialogHook hook);

protected:
    //=========================================================================================================
    /**
     * Prepares the frame renderer for a new QRhi.
     *
     * @param[in] cb    The command buffer.
     */
    void initialize(QRhiCommandBuffer* cb) override;

    //=========================================================================================================
    /**
     * Ticks the client's animations and renders its frame.
     *
     * @param[in] cb    The command buffer of the frame.
     */
    void render(QRhiCommandBuffer* cb) override;

    //=========================================================================================================
    /**
     * Releases the GPU objects of the frame renderer.
     */
    void releaseResources() override;

    //=========================================================================================================
    /**
     * Tells the client the new size.
     *
     * @param[in] event     The resize event.
     */
    void resizeEvent(QResizeEvent* event) override;

    //=========================================================================================================
    /**
     * Forwards a button press.
     *
     * @param[in] event     The mouse event.
     */
    void mousePressEvent(QMouseEvent* event) override;

    //=========================================================================================================
    /**
     * Forwards a pointer move.
     *
     * @param[in] event     The mouse event.
     */
    void mouseMoveEvent(QMouseEvent* event) override;

    //=========================================================================================================
    /**
     * Forwards a button release.
     *
     * @param[in] event     The mouse event.
     */
    void mouseReleaseEvent(QMouseEvent* event) override;

    //=========================================================================================================
    /**
     * Forwards a double click.
     *
     * @param[in] event     The mouse event.
     */
    void mouseDoubleClickEvent(QMouseEvent* event) override;

    //=========================================================================================================
    /**
     * Forwards a wheel turn.
     *
     * @param[in] event     The wheel event.
     */
    void wheelEvent(QWheelEvent* event) override;

    //=========================================================================================================
    /**
     * Forwards a key press.
     *
     * @param[in] event     The key event.
     */
    void keyPressEvent(QKeyEvent* event) override;

    //=========================================================================================================
    /**
     * Shows the client's tooltips and passes font changes on as text metrics.
     *
     * @param[in] event     The event.
     *
     * @return Whether the event was handled.
     */
    bool event(QEvent* event) override;

    //=========================================================================================================
    /**
     * Hands text committed by an input method to the client as characters and the composition as text editing.
     *
     * @param[in] event     The input method event.
     */
    void inputMethodEvent(QInputMethodEvent* event) override;

    //=========================================================================================================
    /**
     * Answers the input method: whether a text field of the client has the focus and where its caret is.
     *
     * @param[in] query     What the input method asks.
     *
     * @return The answer.
     */
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;

private:
    struct Impl;

    void resizeClient();
    void updateFont();
    bool forwardPointer(QMouseEvent* event, viz::PointerEvent::Type type);

    std::unique_ptr<Impl> m_impl;
};

} // namespace mne::viz::qt

#endif // VIZ_QT_RENDER_SURFACE_VIEW_H
