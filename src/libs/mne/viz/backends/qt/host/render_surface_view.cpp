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

#include <mne/base/process.h>
#include <mne/viz/backends/qt/renderer/rhiframerenderer.h>
#include "sceneinput.h"
#include <mne/viz/backends/qt/renderer/scenepainter.h>
#include <mne/viz/backends/qt/services/qttheme.h>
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

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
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
            widget.setCursor(cursor_of(shape));
        }
    }

    static Qt::CursorShape cursor_of(CursorShape shape)
    {
        switch (shape) {
            case CursorShape::SizeHorizontal:
                return Qt::SizeHorCursor;
            case CursorShape::SizeVertical:
                return Qt::SizeVerCursor;
            case CursorShape::SizeAll:
                return Qt::SizeAllCursor;
            case CursorShape::Text:
                return Qt::IBeamCursor;
            case CursorShape::Pointer:
                return Qt::PointingHandCursor;
            case CursorShape::Crosshair:
                return Qt::CrossCursor;
            case CursorShape::Wait:
                return Qt::WaitCursor;
            case CursorShape::Busy:
                return Qt::BusyCursor;
            case CursorShape::Forbidden:
                return Qt::ForbiddenCursor;
            case CursorShape::SizeDiagonalDown:
                return Qt::SizeFDiagCursor;
            case CursorShape::SizeDiagonalUp:
                return Qt::SizeBDiagCursor;
            case CursorShape::Default:
                break;
        }
        return Qt::ArrowCursor;
    }

    std::int64_t now_ms() const override
    {
        return scene_timestamp_ms();
    }

    bool show_file_dialog(const FileDialogRequest& request, FileDialogCallback done) override
    {
        // No dialog of the system for a test or a workflow run: the application asks in its own form instead
        if (!may_open_externally()) {
            return false;
        }
        // Window-modal, so the views keep drawing; native where the platform has a native dialog
        auto* parent = &widget;
        auto* dialog = new QFileDialog(parent, QString::fromStdString(request.title), QString::fromStdString(request.location));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        if (request.kind == FileDialogRequest::Kind::Save) {
            dialog->setAcceptMode(QFileDialog::AcceptSave);
        } else if (request.kind == FileDialogRequest::Kind::Folder) {
            dialog->setFileMode(QFileDialog::Directory);
        } else {
            dialog->setFileMode(request.many ? QFileDialog::ExistingFiles : QFileDialog::ExistingFile);
        }
        // "EEG files" with "fif;edf" filters as "EEG files (*.fif *.edf)", "*" as all files
        QStringList filters;
        for (const FileDialogFilter& filter : request.filters) {
            std::string patterns;
            std::size_t begin = 0;
            while (begin <= filter.pattern.size()) {
                const std::size_t end = std::min(filter.pattern.find(';', begin), filter.pattern.size());
                const std::string extension = filter.pattern.substr(begin, end - begin);
                if (!extension.empty()) {
                    patterns += (patterns.empty() ? "" : " ") + (extension == "*" ? extension : "*." + extension);
                }
                begin = end + 1;
            }
            filters << QString::fromStdString(filter.name + " (" + patterns + ")");
        }
        dialog->setNameFilters(filters);
        // filesSelected comes before the dialog closes; the callback runs once
        auto pending = std::make_shared<FileDialogCallback>(std::move(done));
        QObject::connect(dialog, &QFileDialog::filesSelected, dialog, [pending](const QStringList& files) {
            std::vector<std::string> paths;
            for (const QString& file : files) {
                paths.push_back(file.toStdString());
            }
            if (*pending) {
                std::exchange(*pending, nullptr)(paths);
            }
        });
        QObject::connect(dialog, &QFileDialog::finished, dialog, [pending]() {
            if (*pending) {
                std::exchange(*pending, nullptr)({});
            }
        });
        if (fileDialogHook) {
            fileDialogHook(*dialog);
        } else {
            dialog->open();
        }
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
        caretRect = QRectF(caret.x, caret.y, caret.width, caret.height).toAlignedRect();
        widget.setAttribute(Qt::WA_InputMethodEnabled, active);
        QGuiApplication::inputMethod()->update(Qt::ImEnabled | Qt::ImCursorRectangle);
    }

    RenderSurfaceView& widget;
    FileDialogHook fileDialogHook;
    bool textInput = false;
    QRect caretRect;
    viz::RenderSurfaceClient* client = nullptr;
    RhiFrameRenderer renderer;
    double lastFrameMs = 0.0;
    std::int64_t frameCount = 0;
    std::unique_ptr<QtTextMetrics> metrics;
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RenderSurfaceView::RenderSurfaceView(QWidget* parent)
: QRhiWidget(nullptr)
, m_impl(std::make_unique<Impl>(*this))
{
    // Parented once configured: a window with native children (any window showing a RenderSurfaceView) gives a new
    // child its native window at once, and the window keeps that surface (raster before setApi()) when the view becomes
    // a window of its own, e.g. a detached tile. A Metal swap chain on a raster window fails and leaves the QRhi a swap
    // chain without semaphores, on which the next frame of every view crashes.
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    setContextMenuPolicy(Qt::PreventContextMenu);
#if defined(Q_OS_MACOS) || defined(Q_OS_IOS)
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
    if (parent) {
        setParent(parent);
    }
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

void RenderSurfaceView::setFileDialogHook(FileDialogHook hook)
{
    m_impl->fileDialogHook = std::move(hook);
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
    const auto start = std::chrono::steady_clock::now();
    const bool animating = client->tick(scene_timestamp_ms());
    const qreal ratio = width() > 0 ? static_cast<qreal>(target->pixelSize().width()) / width() : devicePixelRatioF();
    const viz::GPUFrame frame = client->frame(RhiFrameRenderer::frameTarget(rhi, target, ratio));
    m_impl->renderer.render(rhi, target, cb, frame, client->resources());
    m_impl->lastFrameMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    ++m_impl->frameCount;
    if (animating) {
        update();
    }
}

//=============================================================================================================

double RenderSurfaceView::lastFrameMs() const
{
    return m_impl->lastFrameMs;
}

//=============================================================================================================

std::int64_t RenderSurfaceView::frameCount() const
{
    return m_impl->frameCount;
}

//=============================================================================================================

std::string RenderSurfaceView::rendererName() const
{
    const QRhi* graphics = rhi();
    return graphics ? std::string("QRhi ") + graphics->backendName() : std::string("QRhi");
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
    // The families of the themes (Source Sans 3, Source Code Pro) are measured in the bundled fonts
    register_bundled_fonts();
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
    // As in the SDL host: committed text arrives as characters, then the composition as text editing
    const std::int64_t now = scene_timestamp_ms();
    for (const char32_t c : event->commitString().toStdU32String()) {
        viz::KeyEvent key;
        key.key = viz::Key::Character;
        key.character = c;
        key.timestamp_ms = now;
        client->handle_key(key);
    }
    const QString preedit = event->preeditString();
    viz::TextEditingEvent editing;
    editing.text = preedit.toStdString();
    editing.cursor = static_cast<int>(preedit.toStdU32String().size());
    for (const QInputMethodEvent::Attribute& attribute : event->attributes()) {
        if (attribute.type == QInputMethodEvent::Cursor) {
            // Qt counts UTF-16 units, the event code points
            editing.cursor = static_cast<int>(preedit.left(attribute.start).toStdU32String().size());
        }
    }
    editing.timestamp_ms = now;
    client->handle_text_editing(editing);
    event->accept();
}

//=============================================================================================================

QVariant RenderSurfaceView::inputMethodQuery(Qt::InputMethodQuery query) const
{
    if (query == Qt::ImEnabled) {
        return m_impl->textInput;
    }
    if (query == Qt::ImCursorRectangle) {
        return m_impl->caretRect;
    }
    return QRhiWidget::inputMethodQuery(query);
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
