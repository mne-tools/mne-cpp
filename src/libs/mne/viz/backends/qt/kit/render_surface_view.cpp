//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     render_surface_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Definition of RenderSurfaceView.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "render_surface_view.h"

#include <mne/viz/backends/qt/plots/helpers/rhiframerenderer.h>
#include <mne/viz/backends/qt/plots/helpers/sceneinput.h>
#include <mne/viz/backends/qt/plots/helpers/scenepainter.h>
#include <mne/viz/host/render_surface.h>
#include <rhi/qrhi.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QClipboard>
#include <QFileDialog>
#include <QGuiApplication>
#include <QHelpEvent>
#include <QInputMethod>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QToolTip>
#include <QWheelEvent>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <memory>
#include <string>
#include <vector>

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
struct RenderSurfaceView::Impl : public viz::RenderSurface
{
    explicit Impl(RenderSurfaceView& view)
    : widget(view)
    {
    }

    void request_update() override
    {
        widget.update();
    }

    void set_cursor(CursorShape shape) override
    {
        if (shape == CursorShape::Default) {
            widget.unsetCursor();
        } else {
            widget.setCursor(to_qt_cursor(shape));
        }
    }

    std::int64_t now_ms() const override
    {
        return scene_timestamp_ms();
    }

    bool show_file_dialog(const FileDialogRequest& request, FileDialogCallback done) override
    {
        // A window-modal dialog that does not block the drawing, native where the platform has one
        auto* dialog = new QFileDialog(&widget, QString::fromStdString(request.title), QString::fromStdString(request.location));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        switch (request.kind) {
            case FileDialogRequest::Kind::Open:
                dialog->setAcceptMode(QFileDialog::AcceptOpen);
                dialog->setFileMode(request.many ? QFileDialog::ExistingFiles : QFileDialog::ExistingFile);
                break;
            case FileDialogRequest::Kind::Save:
                dialog->setAcceptMode(QFileDialog::AcceptSave);
                dialog->setFileMode(QFileDialog::AnyFile);
                break;
            case FileDialogRequest::Kind::Folder:
                dialog->setAcceptMode(QFileDialog::AcceptOpen);
                dialog->setFileMode(QFileDialog::Directory);
                dialog->setOption(QFileDialog::ShowDirsOnly);
                break;
        }
        QStringList filters;
        for (const FileDialogFilter& filter : request.filters) {
            QStringList patterns;
            for (const QString& extension : QString::fromStdString(filter.pattern).split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
                patterns << (extension == QLatin1String("*") ? QStringLiteral("*") : QStringLiteral("*.") + extension);
            }
            filters << QStringLiteral("%1 (%2)").arg(QString::fromStdString(filter.name), patterns.join(QLatin1Char(' ')));
        }
        if (!filters.isEmpty()) {
            dialog->setNameFilters(filters);
        }
        auto shared = std::make_shared<FileDialogCallback>(std::move(done));
        QObject::connect(dialog, &QFileDialog::filesSelected, dialog, [shared](const QStringList& files) {
            std::vector<std::string> paths;
            paths.reserve(static_cast<std::size_t>(files.size()));
            for (const QString& file : files) {
                paths.push_back(file.toStdString());
            }
            (*shared)(paths);
        });
        QObject::connect(dialog, &QFileDialog::rejected, dialog, [shared]() {
            (*shared)({});
        });
        dialog->open();
        return true;
    }

    void set_clipboard_text(const std::string& text) override
    {
        QGuiApplication::clipboard()->setText(QString::fromStdString(text));
    }

    std::string clipboard_text() const override
    {
        return QGuiApplication::clipboard()->text().toStdString();
    }

    void set_text_input(bool active, const Rect& caret) override
    {
        textInput = active;
        caretRect = QRect(static_cast<int>(std::lround(caret.x)), static_cast<int>(std::lround(caret.y)), static_cast<int>(std::lround(caret.width)),
                          static_cast<int>(std::lround(caret.height)));
        widget.setAttribute(Qt::WA_InputMethodEnabled, active);
        QGuiApplication::inputMethod()->update(Qt::ImEnabled | Qt::ImCursorRectangle);
    }

    RenderSurfaceView& widget;
    bool textInput = false;
    QRect caretRect;
    viz::RenderSurfaceClient* client = nullptr;
    RhiFrameRenderer renderer;
    std::unique_ptr<QtTextMetrics> metrics;
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RenderSurfaceView::RenderSurfaceView(QWidget* parent)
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
    // The trace shaders and those of the brain view, whose screen_overlay also draws composed layers
    m_impl->renderer.addShaderPrefix(":/disp/shaders/viewers/helpers/shaders/");
    m_impl->renderer.addShaderPrefix(":/");
    updateFont();
}

//=============================================================================================================

RenderSurfaceView::~RenderSurfaceView()
{
    setClient(nullptr);
}

//=============================================================================================================

void RenderSurfaceView::setClient(viz::RenderSurfaceClient* client)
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

mne::viz::RenderSurfaceClient* RenderSurfaceView::client() const
{
    return m_impl->client;
}

//=============================================================================================================

void RenderSurfaceView::addShaderPrefix(const std::string& prefix)
{
    m_impl->renderer.addShaderPrefix(prefix);
}

//=============================================================================================================

void RenderSurfaceView::initialize(QRhiCommandBuffer* /*cb*/)
{
    resizeClient();
}

//=============================================================================================================

void RenderSurfaceView::render(QRhiCommandBuffer* cb)
{
    renderFrame(rhi(), renderTarget(), cb);
}

//=============================================================================================================

void RenderSurfaceView::renderFrame(QRhi* rhi, QRhiRenderTarget* target, QRhiCommandBuffer* cb)
{
    viz::RenderSurfaceClient* client = m_impl->client;
    if (!client) {
        return;
    }
    const bool animating = client->tick(scene_timestamp_ms());
    const qreal ratio = width() > 0 ? static_cast<qreal>(target->pixelSize().width()) / width() : devicePixelRatioF();
    const viz::GPUFrame frame = client->frame(RhiFrameRenderer::frameTarget(rhi, target, ratio));
    m_impl->renderer.render(rhi, target, cb, frame, client->resources());
    if (animating) {
        update();
    }
}

//=============================================================================================================

void RenderSurfaceView::releaseResources()
{
    m_impl->renderer.releaseResources();
}

//=============================================================================================================

void RenderSurfaceView::resizeEvent(QResizeEvent* event)
{
    QRhiWidget::resizeEvent(event);
    resizeClient();
}

//=============================================================================================================

void RenderSurfaceView::resizeClient()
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

void RenderSurfaceView::updateFont()
{
    m_impl->metrics = std::make_unique<QtTextMetrics>(font());
    m_impl->renderer.setFont(font());
    if (m_impl->client) {
        m_impl->client->set_text_metrics(m_impl->metrics.get());
    }
}

//=============================================================================================================

bool RenderSurfaceView::forwardPointer(QMouseEvent* event, viz::PointerEvent::Type type)
{
    if (!m_impl->client || !m_impl->client->handle_pointer(to_scene_pointer_event(*event, type))) {
        return false;
    }
    event->accept();
    return true;
}

//=============================================================================================================

void RenderSurfaceView::mousePressEvent(QMouseEvent* event)
{
    if (!forwardPointer(event, viz::PointerEvent::Type::Press)) {
        QRhiWidget::mousePressEvent(event);
    }
}

//=============================================================================================================

void RenderSurfaceView::mouseMoveEvent(QMouseEvent* event)
{
    if (!forwardPointer(event, viz::PointerEvent::Type::Move)) {
        QRhiWidget::mouseMoveEvent(event);
    }
}

//=============================================================================================================

void RenderSurfaceView::mouseReleaseEvent(QMouseEvent* event)
{
    if (!forwardPointer(event, viz::PointerEvent::Type::Release)) {
        QRhiWidget::mouseReleaseEvent(event);
    }
}

//=============================================================================================================

void RenderSurfaceView::mouseDoubleClickEvent(QMouseEvent* event)
{
    if (!forwardPointer(event, viz::PointerEvent::Type::DoubleClick)) {
        QRhiWidget::mouseDoubleClickEvent(event);
    }
}

//=============================================================================================================

void RenderSurfaceView::wheelEvent(QWheelEvent* event)
{
    if (m_impl->client && m_impl->client->handle_wheel(to_scene_wheel_event(*event))) {
        event->accept();
        return;
    }
    QRhiWidget::wheelEvent(event);
}

//=============================================================================================================

void RenderSurfaceView::keyPressEvent(QKeyEvent* event)
{
    if (m_impl->client && m_impl->client->handle_key(to_scene_key_event(*event))) {
        event->accept();
        return;
    }
    QRhiWidget::keyPressEvent(event);
}

//=============================================================================================================

void RenderSurfaceView::inputMethodEvent(QInputMethodEvent* event)
{
    viz::RenderSurfaceClient* client = m_impl->client;
    if (!client) {
        QRhiWidget::inputMethodEvent(event);
        return;
    }
    // Committed text arrives as characters, the composition as text editing
    for (const char32_t c : event->commitString().toStdU32String()) {
        viz::KeyEvent key;
        key.key = viz::Key::Character;
        key.character = c;
        key.timestamp_ms = scene_timestamp_ms();
        client->handle_key(key);
    }
    viz::TextEditingEvent editing;
    editing.text = event->preeditString().toStdString();
    for (const QInputMethodEvent::Attribute& attribute : event->attributes()) {
        if (attribute.type == QInputMethodEvent::Cursor) {
            editing.cursor = static_cast<int>(event->preeditString().left(attribute.start).toStdU32String().size());
        }
    }
    editing.timestamp_ms = scene_timestamp_ms();
    client->handle_text_editing(editing);
    event->accept();
}

//=============================================================================================================

QVariant RenderSurfaceView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    switch (query) {
        case Qt::ImEnabled:
            return m_impl->textInput;
        case Qt::ImCursorRectangle:
            return m_impl->caretRect;
        default:
            return QRhiWidget::inputMethodQuery(query);
    }
}

//=============================================================================================================

bool RenderSurfaceView::event(QEvent* event)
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
