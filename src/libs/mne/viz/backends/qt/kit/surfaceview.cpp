//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     surfaceview.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of SurfaceView.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "surfaceview.h"

#include "../plots/helpers/rhiframerenderer.h"
#include "../plots/helpers/sceneinput.h"
#include "../plots/helpers/scenepainter.h"
#include <mne/viz/host/render_surface.h>
#include <rhi/qrhi.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QHelpEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QToolTip>
#include <QWheelEvent>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE PRIVATE TYPES
//=============================================================================================================

/**
 * The widget as the client's viz::RenderSurface, its frame renderer and the metrics of its font.
 */
struct SurfaceView::Impl : public viz::RenderSurface
{
    explicit Impl(SurfaceView& view)
    : widget(view)
    {
    }

    void request_update() override
    {
        widget.update();
    }

    void set_cursor(CursorShape shape) override
    {
        switch (shape) {
            case CursorShape::SizeHorizontal:
                widget.setCursor(Qt::SizeHorCursor);
                break;
            case CursorShape::SizeVertical:
                widget.setCursor(Qt::SizeVerCursor);
                break;
            case CursorShape::SizeAll:
                widget.setCursor(Qt::SizeAllCursor);
                break;
            case CursorShape::Default:
                widget.unsetCursor();
                break;
        }
    }

    std::int64_t now_ms() const override
    {
        return sceneTimestampMs();
    }

    SurfaceView& widget;
    viz::RenderSurfaceClient* client = nullptr;
    RhiFrameRenderer renderer;
    std::unique_ptr<QtTextMetrics> metrics;
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SurfaceView::SurfaceView(QWidget* parent)
: QRhiWidget(parent)
, m_impl(std::make_unique<Impl>(*this))
{
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setContextMenuPolicy(Qt::PreventContextMenu);
#if defined(WASMBUILD) || defined(__EMSCRIPTEN__)
    setApi(QRhiWidget::Api::OpenGL);
#elif defined(Q_OS_MACOS) || defined(Q_OS_IOS)
    setApi(QRhiWidget::Api::Metal);
#elif defined(Q_OS_WIN)
    setApi(QRhiWidget::Api::Direct3D11);
#else
    setApi(QRhiWidget::Api::OpenGL);
#endif
    setSampleCount(1);
    // A native window lets Metal and OpenGL create their backing surface, as for ChannelRhiView
    setAttribute(Qt::WA_NativeWindow);
    m_impl->renderer.addShaderPrefix(":/disp/shaders/viewers/helpers/shaders/");
    updateFont();
}

//=============================================================================================================

SurfaceView::~SurfaceView()
{
    setClient(nullptr);
}

//=============================================================================================================

void SurfaceView::setClient(viz::RenderSurfaceClient* client)
{
    if (m_impl->client == client) {
        return;
    }
    if (m_impl->client) {
        m_impl->client->set_text_metrics(nullptr);
        m_impl->client->attach(nullptr);
    }
    m_impl->client = client;
    if (client) {
        client->attach(m_impl.get());
        client->set_text_metrics(m_impl->metrics.get());
        resizeClient();
    }
    update();
}

//=============================================================================================================

mne::viz::RenderSurfaceClient* SurfaceView::client() const
{
    return m_impl->client;
}

//=============================================================================================================

void SurfaceView::addShaderPrefix(const std::string& prefix)
{
    m_impl->renderer.addShaderPrefix(prefix);
}

//=============================================================================================================

void SurfaceView::initialize(QRhiCommandBuffer* /*cb*/)
{
    resizeClient();
}

//=============================================================================================================

void SurfaceView::render(QRhiCommandBuffer* cb)
{
    renderFrame(rhi(), renderTarget(), cb);
}

//=============================================================================================================

void SurfaceView::renderFrame(QRhi* rhi, QRhiRenderTarget* target, QRhiCommandBuffer* cb)
{
    viz::RenderSurfaceClient* client = m_impl->client;
    if (!client) {
        return;
    }
    const bool animating = client->tick(sceneTimestampMs());
    const qreal ratio = width() > 0 ? static_cast<qreal>(target->pixelSize().width()) / width() : devicePixelRatioF();
    const viz::GpuFrame frame = client->frame(RhiFrameRenderer::frameTarget(rhi, target, ratio));
    m_impl->renderer.render(rhi, target, cb, frame, client->resources());
    if (animating) {
        update();
    }
}

//=============================================================================================================

void SurfaceView::releaseResources()
{
    m_impl->renderer.releaseResources();
}

//=============================================================================================================

void SurfaceView::resizeEvent(QResizeEvent* event)
{
    QRhiWidget::resizeEvent(event);
    resizeClient();
}

//=============================================================================================================

void SurfaceView::resizeClient()
{
    if (!m_impl->client) {
        return;
    }
    viz::RenderSurfaceSize size;
    size.width = width();
    size.height = height();
    size.device_pixel_ratio = devicePixelRatioF();
    size.pixel_width = static_cast<int>(std::lround(width() * size.device_pixel_ratio));
    size.pixel_height = static_cast<int>(std::lround(height() * size.device_pixel_ratio));
    m_impl->client->resize(size);
}

//=============================================================================================================

void SurfaceView::updateFont()
{
    m_impl->metrics = std::make_unique<QtTextMetrics>(font());
    m_impl->renderer.setFont(font());
    if (m_impl->client) {
        m_impl->client->set_text_metrics(m_impl->metrics.get());
    }
}

//=============================================================================================================

bool SurfaceView::forwardPointer(QMouseEvent* event, viz::PointerEvent::Type type)
{
    if (!m_impl->client || !m_impl->client->handle_pointer(toScenePointerEvent(*event, type))) {
        return false;
    }
    event->accept();
    return true;
}

//=============================================================================================================

void SurfaceView::mousePressEvent(QMouseEvent* event)
{
    if (!forwardPointer(event, viz::PointerEvent::Type::Press)) {
        QRhiWidget::mousePressEvent(event);
    }
}

//=============================================================================================================

void SurfaceView::mouseMoveEvent(QMouseEvent* event)
{
    if (!forwardPointer(event, viz::PointerEvent::Type::Move)) {
        QRhiWidget::mouseMoveEvent(event);
    }
}

//=============================================================================================================

void SurfaceView::mouseReleaseEvent(QMouseEvent* event)
{
    if (!forwardPointer(event, viz::PointerEvent::Type::Release)) {
        QRhiWidget::mouseReleaseEvent(event);
    }
}

//=============================================================================================================

void SurfaceView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (!forwardPointer(event, viz::PointerEvent::Type::DoubleClick)) {
        QRhiWidget::mouseDoubleClickEvent(event);
    }
}

//=============================================================================================================

void SurfaceView::wheelEvent(QWheelEvent* event)
{
    if (m_impl->client && m_impl->client->handle_wheel(toSceneWheelEvent(*event))) {
        event->accept();
        return;
    }
    QRhiWidget::wheelEvent(event);
}

//=============================================================================================================

void SurfaceView::keyPressEvent(QKeyEvent* event)
{
    if (m_impl->client && m_impl->client->handle_key(toSceneKeyEvent(*event))) {
        event->accept();
        return;
    }
    QRhiWidget::keyPressEvent(event);
}

//=============================================================================================================

bool SurfaceView::event(QEvent* event)
{
    if (event->type() == QEvent::ToolTip && m_impl->client) {
        const auto* help = static_cast<QHelpEvent*>(event);
        const std::string tip = m_impl->client->tooltip(help->pos().x(), help->pos().y());
        if (tip.empty()) {
            QToolTip::hideText();
            event->ignore();
        } else {
            QToolTip::showText(help->globalPos(), QString::fromStdString(tip), this);
        }
        return true;
    }
    if (event->type() == QEvent::FontChange) {
        updateFont();
    }
    return QRhiWidget::event(event);
}
