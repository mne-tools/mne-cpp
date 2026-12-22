//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_qt_render_surface_view.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests RenderSurfaceView, the QRhiWidget host of any viz::RenderSurfaceClient, with the raw-data browser on the
 *           QRhi Null backend: size, mouse, wheel, key and tooltip forwarding, frames and their shaders, the host
 *           services (clipboard, cursors, input methods, file dialogs through a hook); and
 *           WorkbenchWindow: native menus from menu descriptions and windows of detached tiles with the surface of their
 *           graphics API; QtWorkbenchHost: the event loop with its close request, menus and windows behind
 *           viz::WorkbenchHost; the brain scene (viz::BrainSceneView) in the view, and every brain shader against the
 *           draws of BrainFrameBuilder.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/host/qt_workbench_host.h>
#include <mne/viz/backends/qt/host/render_surface_view.h>
#include <mne/viz/backends/qt/host/workbench_window.h>
#include <mne/viz/backends/qt/renderer/rhiframerenderer.h>
#include <mne/viz/backends/qt/services/qt_tray.h>
#include <mne/viz/brain/brain_scene_view.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/gpu/brain_frame.h>
#include <mne/viz/gpu/software_renderer.h>
#include <mne/viz/host/trace_browser_client.h>
#include <mne/viz/views/trace_buffer.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/workbench_host.h>
#include <mne/viz/workbench/workbench_shell.h>

#include <rhi/qrhi.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileOpenEvent>
#include <QFontDatabase>
#include <QFileDialog>
#include <QHelpEvent>
#include <QInputMethodEvent>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QToolTip>
#include <QUrl>
#include <QWheelEvent>
#include <QWindow>
#include <QtTest>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;

namespace
{

/** The brain scene, remembering its last frame. */
class CountingBrainScene : public BrainSceneView
{
public:
    int frames = 0;
    GPUFrame last;

    GPUFrame frame(const GPUFrameTarget& target) override
    {
        ++frames;
        last = BrainSceneView::frame(target);
        return last;
    }
};

/** The browser, counting its frames and remembering the last one. */
class CountingBrowser : public TraceBrowserClient
{
public:
    int frames = 0;
    GPUFrame last;

    GPUFrame frame(const GPUFrameTarget& target) override
    {
        ++frames;
        last = TraceBrowserClient::frame(target);
        return last;
    }
};

/** The browser, recording the typed characters and compositions instead of handling them. */
class TypingBrowser : public TraceBrowserClient
{
public:
    std::u32string typed;
    std::vector<TextEditingEvent> editing;

    bool handle_key(const KeyEvent& event) override
    {
        if (event.key == Key::Character) {
            typed += event.character;
        }
        return true;
    }

    bool handle_text_editing(const TextEditingEvent& event) override
    {
        editing.push_back(event);
        return true;
    }
};

void fillBuffer(TraceBuffer& buffer)
{
    std::vector<TraceBuffer::ChannelSpec> specs;
    specs.reserve(8);
    for (int ch = 0; ch < 8; ++ch) {
        TraceBuffer::ChannelSpec spec;
        spec.name = "C" + std::to_string(ch);
        spec.type_label = "EEG";
        spec.default_scale = 1.f;
        specs.push_back(std::move(spec));
    }
    buffer.set_channels(std::move(specs));
    buffer.set_capacity(5000);
    Eigen::MatrixXd data(8, 5000);
    for (int ch = 0; ch < 8; ++ch) {
        for (int s = 0; s < 5000; ++s) {
            data(ch, s) = 0.3 * std::sin(0.01 * (ch + 1) * s);
        }
    }
    buffer.set_data(data, 0);
}

/** Offscreen QRhi::Null target the view records frames into; the offscreen platform has no QRhi for widgets. */
struct NullTarget
{
    std::unique_ptr<QRhi> rhi;
    std::unique_ptr<QRhiTexture> color;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;

    explicit NullTarget(const QSize& size)
    {
        QRhiNullInitParams params;
        rhi.reset(QRhi::create(QRhi::Null, &params));
        color.reset(rhi->newTexture(QRhiTexture::RGBA8, size, 1, QRhiTexture::RenderTarget));
        color->create();
        target.reset(rhi->newTextureRenderTarget({QRhiColorAttachment(color.get())}));
        pass.reset(target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(pass.get());
        target->create();
    }

    bool frame(RenderSurfaceView& view)
    {
        QRhiCommandBuffer* cb = nullptr;
        if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess) {
            return false;
        }
        view.renderFrame(rhi.get(), target.get(), cb);
        return rhi->endOffscreenFrame() == QRhi::FrameOpSuccess;
    }
};

/** An offscreen QRhi target of a real graphics API where the platform has one without a window (Metal). */
struct PixelTarget
{
    std::unique_ptr<QRhi> rhi;
    std::unique_ptr<QRhiTexture> color;
    std::unique_ptr<QRhiTextureRenderTarget> target;
    std::unique_ptr<QRhiRenderPassDescriptor> pass;

    explicit PixelTarget(const QSize& size)
    {
#if defined(Q_OS_MACOS)
        QRhiMetalInitParams params;
        rhi.reset(QRhi::create(QRhi::Metal, &params));
#endif
        if (!rhi) {
            return;
        }
        color.reset(rhi->newTexture(QRhiTexture::RGBA8, size, 1, QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        color->create();
        target.reset(rhi->newTextureRenderTarget({QRhiColorAttachment(color.get())}));
        pass.reset(target->newCompatibleRenderPassDescriptor());
        target->setRenderPassDescriptor(pass.get());
        target->create();
    }

    /** Draws a frame with @p renderer and reads the target back. */
    Image frame(RhiFrameRenderer& renderer, RenderSurfaceClient& client)
    {
        QRhiCommandBuffer* cb = nullptr;
        if (rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess) {
            return {};
        }
        const GPUFrame frame = client.frame(RhiFrameRenderer::frameTarget(rhi.get(), target.get(), 2.0));
        renderer.render(rhi.get(), target.get(), cb, frame, client.resources());
        QRhiReadbackResult result;
        QRhiResourceUpdateBatch* batch = rhi->nextResourceUpdateBatch();
        batch->readBackTexture(QRhiReadbackDescription(color.get()), &result);
        cb->resourceUpdate(batch);
        if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess) {
            return {};
        }
        Image image = Image::transparent(result.pixelSize.width(), result.pixelSize.height());
        if (static_cast<std::size_t>(result.data.size()) == image.rgba.size()) {
            std::memcpy(image.rgba.data(), result.data.constData(), image.rgba.size());
        }
        return image;
    }
};

/** A workbench with one tile, the chrome of the new MNE Scan, at 640 x 400 logical pixels. */
struct Workbench
{
    TileWorkspace workspace;
    WorkbenchShell shell{workspace};
    TraceBrowserClient browser;

    explicit Workbench(TraceBuffer& buffer)
    {
        browser.set_source(&buffer);
        WorkbenchTile tile;
        tile.id = "raw";
        tile.title = "Raw data";
        tile.client = &browser;
        workspace.add_tile(tile);
        shell.set_identity("MNE Scan", "sub-01", "Oddball");
        shell.set_view_size(640.0, 400.0);
    }
};

/** Share of pixels whose channels differ by more than @p tolerance. */
double differing(const Image& a, const Image& b, int tolerance)
{
    if (a.width != b.width || a.height != b.height || a.rgba.empty()) {
        return 1.0;
    }
    std::size_t count = 0;
    for (std::size_t i = 0; i < a.rgba.size(); i += 4) {
        for (std::size_t c = 0; c < 3; ++c) {
            if (std::abs(static_cast<int>(a.rgba[i + c]) - static_cast<int>(b.rgba[i + c])) > tolerance) {
                ++count;
                break;
            }
        }
    }
    return 4.0 * static_cast<double>(count) / static_cast<double>(a.rgba.size());
}

/** Sets MNE_CPP_OPEN_URLS, which says whether the hosts may show dialogs of the system. */
void set_open_urls(const char* value)
{
#if defined(_WIN32)
    static_cast<void>(_putenv_s("MNE_CPP_OPEN_URLS", value));
#else
    static_cast<void>(setenv("MNE_CPP_OPEN_URLS", value, 1)); // NOLINT(concurrency-mt-unsafe): the test's own thread
#endif
}

/** Sets MNE_CPP_OPEN_URLS back to 0, as mne_add_test sets it, when it goes. */
struct OpenUrlsOff
{
    OpenUrlsOff() = default;
    OpenUrlsOff(const OpenUrlsOff&) = delete;
    OpenUrlsOff& operator=(const OpenUrlsOff&) = delete;
    ~OpenUrlsOff()
    {
        set_open_urls("0");
    }
};

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestVizQtSurfaceView
 *
 * @brief Tests RenderSurfaceView hosting a TraceBrowserClient offscreen.
 */
class TestVizQtSurfaceView : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void view_forwardsSizeAndInput();
    void view_rendersFrames();
    void view_knowsTheThemeFonts();
    void view_offersHostServices();
    void window_buildsNativeMenus();
    void window_hostsDetachedTiles();
    void window_givesDetachedTilesTheSurfaceOfTheirGraphicsApi();
    void window_takesDroppedFiles();
    void host_runsTheWindow();
    void renderer_drawsOnlyDamage();
    void renderer_matchesSoftware();
    void brainScene_rendersInTheView();
    void brainFrames_matchTheirShaders();
    void cleanupTestCase();

private:
    TraceBuffer m_buffer;
};

//=============================================================================================================

void TestVizQtSurfaceView::initTestCase()
{
    fillBuffer(m_buffer);
}

//=============================================================================================================

void TestVizQtSurfaceView::view_forwardsSizeAndInput()
{
    CountingBrowser browser;
    browser.set_source(&m_buffer);
    browser.set_sfreq(1000.0);
    browser.set_window_seconds(2.0);
    browser.set_rows_per_page(4);
    std::vector<std::pair<int, bool>> toggled;
    TraceBrowserClient::Callbacks callbacks;
    callbacks.channel_bad_toggled = [&](int channel, bool bad) {
        toggled.emplace_back(channel, bad);
    };
    browser.set_callbacks(std::move(callbacks));

    RenderSurfaceView view;
    view.setApi(QRhiWidget::Api::Null);
    view.setClient(&browser);
    QCOMPARE(view.client(), &browser);
    QVERIFY(browser.surface() != nullptr);
    view.resize(800, 600);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    // The size reaches the client: the traces fill what the labels, ruler and bars leave (the channel column fits the
    // short names, at its least 64 points)
    QCOMPARE(browser.view().view_width(), 722);
    QCOMPARE(browser.view().view_height(), 494);

    // A click on a label row asks to toggle its channel
    const double lane = browser.layout().labels.height / 4.0;
    const int column = static_cast<int>(browser.layout().labels.x + browser.layout().labels.width / 2.0);
    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, QPoint(column, static_cast<int>(browser.layout().labels.y + lane * 1.5)));
    QCOMPARE(toggled.size(), std::size_t{1});
    QVERIFY(toggled.front() == std::make_pair(1, true));

    // The wheel over the channel scroll bar scrolls one row
    const QPointF bar(790, 300);
    QWheelEvent wheel(bar, view.mapToGlobal(bar), QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(&view, &wheel);
    QCOMPARE(browser.view().first_visible_channel(), 1);

    // Keys reach the client
    QTest::keyClick(&view, Qt::Key_B);
    QVERIFY(browser.butterfly_mode());
    QTest::keyClick(&view, Qt::Key_B);
    QVERIFY(!browser.butterfly_mode());

    // The tooltip of a label comes from the client
    const QPoint labelPoint(column, static_cast<int>(browser.layout().labels.y + lane * 0.5));
    QHelpEvent help(QEvent::ToolTip, labelPoint, view.mapToGlobal(labelPoint));
    QVERIFY(QApplication::sendEvent(&view, &help));
    QVERIFY2(QToolTip::text().startsWith(QStringLiteral("C1\nType: EEG")), qPrintable(QToolTip::text()));

    // Detaching leaves the client without a surface
    view.setClient(nullptr);
    QVERIFY(browser.surface() == nullptr);
}

//=============================================================================================================

void TestVizQtSurfaceView::view_knowsTheThemeFonts()
{
    // The families of the themes are the bundled fonts once a view exists, so Qt neither searches its aliases for
    // them (a log line and 100-200 ms at start) nor measures text in another font
    const RenderSurfaceView view;
    const QStringList families = QFontDatabase::families();
    const Theme theme = Theme::light();
    QVERIFY(families.contains(QString::fromStdString(theme.font_family)));
    QVERIFY(families.contains(QString::fromStdString(theme.mono_font_family)));
}

//=============================================================================================================

void TestVizQtSurfaceView::view_rendersFrames()
{
    CountingBrowser browser;
    browser.set_source(&m_buffer);
    browser.set_sfreq(1000.0);
    browser.set_window_seconds(2.0);
    browser.set_scalebars_visible(true);

    RenderSurfaceView view;
    view.resize(640, 400);
    view.setClient(&browser);

    // Rendering a frame asks the client for one at the target's pixel size: traces, overlays and the four
    // figures around them, at twice the density of the widget
    NullTarget target(QSize(1280, 800));
    QVERIFY(target.frame(view));
    QCOMPARE(browser.frames, 1);
    QCOMPARE(browser.last.pixel_width, 1280);
    QCOMPARE(browser.last.passes.size(), std::size_t{1});
    QVERIFY(browser.last.passes[0].draws.size() >= 5);
    QVERIFY(browser.last.passes[0].draws.back().viewport == (GPURect{0, 2 * 338, 1280, 2 * 62}));
    QVERIFY(target.frame(view));
    QCOMPARE(browser.frames, 2);

    // Every draw fits the uniform blocks, samplers and inputs of the .qsb shaders
    RhiFrameRenderer renderer;
    renderer.addShaderPrefix(":/disp/shaders/viewers/helpers/shaders/");
    const std::vector<std::string> mismatches = renderer.checkShaders(browser.last, browser.resources());
    QVERIFY2(mismatches.empty(), mismatches.empty() ? "" : mismatches.front().c_str());

    view.setClient(nullptr);
    QVERIFY(target.frame(view));
    QCOMPARE(browser.frames, 2);
}

//=============================================================================================================

void TestVizQtSurfaceView::view_offersHostServices()
{
    TypingBrowser browser;
    browser.set_source(&m_buffer);
    WorkbenchWindow window;
    RenderSurfaceView& view = *window.view();
    view.setApi(QRhiWidget::Api::Null);
    view.setClient(&browser);
    RenderSurface* surface = browser.surface();
    QVERIFY(surface != nullptr);

    // The clipboard round trip, in UTF-8
    const std::string text = "Fp1 \u2013 Fz \u2713";
    surface->set_clipboard_text(text);
    QCOMPARE(QGuiApplication::clipboard()->text(), QString::fromStdString(text));
    QGuiApplication::clipboard()->setText(QStringLiteral("C3 \u00b5V"));
    QCOMPARE(surface->clipboard_text(), std::string("C3 \u00b5V"));

    // Pointer shapes, including those the Qt host did not show before
    surface->set_cursor(CursorShape::Text);
    QCOMPARE(view.cursor().shape(), Qt::IBeamCursor);
    surface->set_cursor(CursorShape::Pointer);
    QCOMPARE(view.cursor().shape(), Qt::PointingHandCursor);
    surface->set_cursor(CursorShape::SizeDiagonalUp);
    QCOMPARE(view.cursor().shape(), Qt::SizeBDiagCursor);
    surface->set_cursor(CursorShape::Default);
    QVERIFY(!view.testAttribute(Qt::WA_SetCursor));

    // Text input: the input method learns about the field and its caret
    QWidget& widget = view;
    QVERIFY(!widget.inputMethodQuery(Qt::ImEnabled).toBool());
    surface->set_text_input(true, Rect{10.0, 20.0, 2.0, 16.0});
    QVERIFY(view.testAttribute(Qt::WA_InputMethodEnabled));
    QVERIFY(widget.inputMethodQuery(Qt::ImEnabled).toBool());
    QCOMPARE(widget.inputMethodQuery(Qt::ImCursorRectangle).toRect(), QRect(10, 20, 2, 16));

    // A composition reaches the client as text editing, its cursor in code points (the clef is two UTF-16 units)
    const QString preedit = QString::fromStdU32String(U"\U0001D11Ex");
    QInputMethodEvent composing(preedit, {QInputMethodEvent::Attribute(QInputMethodEvent::Cursor, 2, 1)});
    QApplication::sendEvent(&view, &composing);
    QCOMPARE(browser.editing.size(), std::size_t{1});
    QCOMPARE(browser.editing.back().text, preedit.toStdString());
    QCOMPARE(browser.editing.back().cursor, 1);
    QVERIFY(browser.typed.empty());

    // The commit arrives as characters and ends the composition
    QInputMethodEvent commit;
    commit.setCommitString(QString::fromStdU32String(U"\u65e5\u672c"));
    QApplication::sendEvent(&view, &commit);
    QVERIFY(browser.typed == U"\u65e5\u672c");
    QCOMPARE(browser.editing.size(), std::size_t{2});
    QVERIFY(browser.editing.back().text.empty());

    surface->set_text_input(false, Rect{});
    QVERIFY(!widget.inputMethodQuery(Qt::ImEnabled).toBool());

    // File dialogs go to the hook instead of being opened; filters and modes follow the request
    QStringList nameFilters;
    QFileDialog::FileMode fileMode = QFileDialog::AnyFile;
    QFileDialog::AcceptMode acceptMode = QFileDialog::AcceptOpen;
    QString title;
    bool select = true;
    view.setFileDialogHook([&](QFileDialog& dialog) {
        nameFilters = dialog.nameFilters();
        fileMode = dialog.fileMode();
        acceptMode = dialog.acceptMode();
        title = dialog.windowTitle();
        if (select) {
            Q_EMIT dialog.filesSelected({QStringLiteral("/data/a.fif"), QStringLiteral("/data/b.edf")});
            static_cast<QDialog&>(dialog).done(QDialog::Accepted);
        } else {
            dialog.reject();
        }
    });
    int calls = 0;
    std::vector<std::string> chosen;
    const auto done = [&](const std::vector<std::string>& paths) {
        ++calls;
        chosen = paths;
    };

    FileDialogRequest open;
    open.title = "Open raw data";
    open.many = true;
    open.filters = {{"Raw files", "fif;edf"}, {"All files", "*"}};
    // A test shows no dialog of the system (MNE_CPP_OPEN_URLS=0, as mne_add_test sets): the application asks in its form
    set_open_urls("0");
    const bool refused = !surface->show_file_dialog(open, done) && calls == 0;
    // The dialogs here are answered by the test as they open, offscreen; the later tests show none, also after a failure
    set_open_urls("1");
    const OpenUrlsOff off;
    QVERIFY(refused && surface->show_file_dialog(open, done));
    QCOMPARE(title, QStringLiteral("Open raw data"));
    QCOMPARE(nameFilters, QStringList({QStringLiteral("Raw files (*.fif *.edf)"), QStringLiteral("All files (*)")}));
    QCOMPARE(fileMode, QFileDialog::ExistingFiles);
    QCOMPARE(calls, 1);
    QVERIFY(chosen == std::vector<std::string>({"/data/a.fif", "/data/b.edf"}));

    FileDialogRequest save;
    save.kind = FileDialogRequest::Kind::Save;
    select = false;
    QVERIFY(surface->show_file_dialog(save, done));
    QCOMPARE(acceptMode, QFileDialog::AcceptSave);
    QCOMPARE(calls, 2);
    QVERIFY(chosen.empty());

    view.setClient(nullptr);
}

//=============================================================================================================

void TestVizQtSurfaceView::renderer_drawsOnlyDamage()
{
    // A composed frame knows its damage: the renderer draws the first frame whole, then only what changed
    Workbench bench(m_buffer);
    NullTarget target(QSize(1280, 800));
    RhiFrameRenderer renderer;
    renderer.addShaderPrefix(":/disp/shaders/viewers/helpers/shaders/");
    renderer.addShaderPrefix(":/");
    const auto draw = [&]() {
        QRhiCommandBuffer* cb = nullptr;
        QVERIFY(target.rhi->beginOffscreenFrame(&cb) == QRhi::FrameOpSuccess);
        const GPUFrame frame = bench.shell.frame(RhiFrameRenderer::frameTarget(target.rhi.get(), target.target.get(), 2.0));
        renderer.render(target.rhi.get(), target.target.get(), cb, frame, bench.shell.resources());
        QVERIFY(target.rhi->endOffscreenFrame() == QRhi::FrameOpSuccess);
    };
    draw();
    QVERIFY(renderer.redrawnRegions() == std::vector<GPURect>{GPURect(0, 0, 1280, 800)});
    draw();
    draw();
    QVERIFY(renderer.redrawnRegions().empty());
    PointerEvent hover;
    hover.x = bench.shell.region_rect("palette.open")->center().x;
    hover.y = bench.shell.region_rect("palette.open")->center().y;
    bench.shell.handle_pointer(hover);
    draw();
    QVERIFY(!renderer.redrawnRegions().empty());
    QVERIFY(renderer.redrawnRegions().front().width * renderer.redrawnRegions().front().height < 1280 * 800 / 4);
}

//=============================================================================================================

void TestVizQtSurfaceView::renderer_matchesSoftware()
{
    PixelTarget target(QSize(1280, 800));
    if (!target.rhi) {
        QSKIP("No QRhi with pixels on this platform without a window");
    }
    Workbench bench(m_buffer);
    RhiFrameRenderer renderer;
    renderer.addShaderPrefix(":/disp/shaders/viewers/helpers/shaders/");
    renderer.addShaderPrefix(":/");
    SoftwareRenderer software;
    // The whole frame, then one drawn into the kept frame after a hover: both look like the software renderer's,
    // up to the rasterization of one-pixel lines and the font QPainter draws with
    for (int step = 0; step < 2; ++step) {
        if (step == 1) {
            PointerEvent hover;
            hover.x = bench.shell.region_rect("palette.open")->center().x;
            hover.y = bench.shell.region_rect("palette.open")->center().y;
            bench.shell.handle_pointer(hover);
        }
        const Image gpu = target.frame(renderer, bench.shell);
        GPUFrameTarget plain;
        plain.pixel_width = 1280;
        plain.pixel_height = 800;
        plain.device_pixel_ratio = 2.0;
        const Image reference = software.render(bench.shell.frame(plain), bench.shell.resources());
        const double share = differing(gpu, reference, 48);
        qInfo("QRhi frame %d: %.3f %% of the pixels differ from the software renderer's", step, 100.0 * share);
        QVERIFY2(share < 0.04, qPrintable(QString::number(share)));
    }
}

//=============================================================================================================

void TestVizQtSurfaceView::window_buildsNativeMenus()
{
    MenuItemDescription open;
    open.id = "file.open";
    open.label = "Open\u2026";
    open.shortcut = "Ctrl+O";
    MenuItemDescription separator;
    separator.separator = true;
    MenuItemDescription recent;
    recent.label = "Open recent";
    MenuItemDescription first;
    first.id = "recent.1";
    first.label = "sample_audvis_raw.fif";
    recent.children = {first};
    MenuItemDescription file;
    file.label = "File";
    file.children = {open, separator, recent};
    MenuItemDescription dark;
    dark.id = "view.dark";
    dark.label = "Dark";
    dark.checkable = true;
    dark.checked = true;
    MenuItemDescription inspector;
    inspector.id = "view.inspector";
    inspector.label = "Inspector";
    inspector.enabled = false;
    MenuItemDescription view;
    view.label = "View";
    view.children = {dark, inspector};

    WorkbenchWindow window;
    std::vector<std::string> commands;
    window.setCommandHandler([&](const std::string& id) {
        commands.push_back(id);
    });
    window.setMenus({file, view});

    // One native menu per description, with separators, submenus, shortcuts, check marks and enabled states
    const QList<QAction*> menus = window.menuBar()->actions();
    QCOMPARE(menus.size(), 2);
    QCOMPARE(menus[0]->text(), QStringLiteral("File"));
    QCOMPARE(menus[0]->menu()->actions().size(), 3);
    QVERIFY(menus[0]->menu()->actions()[1]->isSeparator());
    QVERIFY(window.menuAction("recent.1") != nullptr);
    QCOMPARE(window.menuAction("file.open")->shortcut(), QKeySequence(Qt::CTRL | Qt::Key_O));
    QVERIFY(window.menuAction("view.dark")->isCheckable() && window.menuAction("view.dark")->isChecked());
    QVERIFY(!window.menuAction("view.inspector")->isEnabled());
    QVERIFY(window.menuAction("missing") == nullptr);

    // Choosing an entry runs its command
    window.menuAction("file.open")->trigger();
    window.menuAction("recent.1")->trigger();
    QVERIFY((commands == std::vector<std::string>{"file.open", "recent.1"}));

    // New descriptions replace the menus
    window.setMenus({view});
    QCOMPARE(window.menuBar()->actions().size(), 1);
    QVERIFY(window.menuAction("file.open") == nullptr);
}

//=============================================================================================================

void TestVizQtSurfaceView::window_takesDroppedFiles()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
    const QPointF dragPosition(10, 10); // Qt 6.12 added the constructor taking QPointF; the one taking QPoint is deprecated
#else
    const QPoint dragPosition(10, 10);
#endif
    // Without a drop handler the window refuses a drag of files; with one it takes it and hands the local files over
    WorkbenchWindow window;
    QMimeData files;
    files.setUrls({QUrl::fromLocalFile(QStringLiteral("/data/sample_audvis-ave.fif")), QUrl(QStringLiteral("https://mne.tools/x.fif"))});
    QDragEnterEvent refused(dragPosition, Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &refused);
    QVERIFY(!refused.isAccepted());
    std::vector<std::filesystem::path> dropped;
    bool accepts = true;
    window.setDropHandler([&dropped](const std::vector<std::filesystem::path>& paths) { dropped.insert(dropped.end(), paths.begin(), paths.end()); },
                          [&accepts]() { return accepts; });
    QVERIFY(window.acceptDrops());
    QDragEnterEvent taken(dragPosition, Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &taken);
    QVERIFY(taken.isAccepted());
    QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &drop);
    QVERIFY((dropped == std::vector<std::filesystem::path>{"/data/sample_audvis-ave.fif"}));
    // A file the desktop opens with the application (a double click in Finder) arrives the same way
    QFileOpenEvent opened(QStringLiteral("/data/T1.mgz"));
    QApplication::sendEvent(QApplication::instance(), &opened);
    QCOMPARE(dropped.size(), std::size_t(2));
    QVERIFY(dropped.back() == std::filesystem::path("/data/T1.mgz"));
    // The handler says when it takes none
    accepts = false;
    QDragEnterEvent later(dragPosition, Qt::CopyAction, &files, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&window, &later);
    QVERIFY(!later.isAccepted());
}

//=============================================================================================================

void TestVizQtSurfaceView::window_hostsDetachedTiles()
{
    CountingBrowser browser;
    browser.set_source(&m_buffer);
    browser.set_sfreq(1000.0);
    TileWorkspace workspace;
    WorkbenchTile raw;
    raw.id = "raw";
    raw.title = "Raw data";
    raw.client = &browser;
    QVERIFY(workspace.add_tile(raw));
    int detachRequests = 0;
    TileWorkspace::Callbacks callbacks;
    callbacks.detach_requested = [&](const std::string&) {
        ++detachRequests;
    };
    workspace.set_callbacks(callbacks);

    WorkbenchWindow window;
    window.view()->setApi(QRhiWidget::Api::Null);
    window.setClient(&workspace);
    QCOMPARE(window.view()->client(), static_cast<RenderSurfaceClient*>(&workspace));
    window.setWorkspace(&workspace);

    // A detached tile gets a top-level window of its own showing the tile; the application's callback still runs
    QVERIFY(workspace.detach("raw"));
    QCOMPARE(window.detachedTileCount(), 1);
    QCOMPARE(detachRequests, 1);
    RenderSurfaceView* detached = window.detachedTileView("raw");
    QVERIFY(detached != nullptr && detached->isWindow());
    QCOMPARE(detached->windowTitle(), QStringLiteral("Raw data"));
    QCOMPARE(detached->client(), workspace.detached_view("raw"));

    // Closing the window docks the tile again
    detached->close();
    QCOMPARE(window.detachedTileCount(), 0);
    QVERIFY(workspace.detached_view("raw") == nullptr);
    QVERIFY(workspace.layout().contains("raw"));

    // The Dock button of the detached tile closes its window, and the tile is docked once the event is handled
    QVERIFY(workspace.detach("raw"));
    QCOMPARE(window.detachedTileCount(), 1);
    workspace.callbacks().redock_requested("raw");
    QCOMPARE(window.detachedTileCount(), 0);
    QTRY_VERIFY(workspace.detached_view("raw") == nullptr);

    // Disconnecting gives the workspace its own callbacks back
    window.setWorkspace(nullptr);
    QVERIFY(workspace.detach("raw"));
    QCOMPARE(window.detachedTileCount(), 0);
    QCOMPARE(detachRequests, 3);
    QVERIFY(workspace.redock("raw"));
    window.setClient(nullptr);
}

//=============================================================================================================

void TestVizQtSurfaceView::window_givesDetachedTilesTheSurfaceOfTheirGraphicsApi()
{
    // The main view's native window makes Qt give every later child of the window a native window as soon as it is
    // parented. The window of a detached tile is such a child first: it must get the surface of its graphics API, as
    // the main view (Metal on macOS). A raster surface made the backing store's Metal swap chain fail, and the next
    // frame of any view of the window crashed in QRhiMetal::beginOffscreenFrame on the swap chain left without its
    // semaphores.
    CountingBrowser browser;
    browser.set_source(&m_buffer);
    browser.set_sfreq(1000.0);
    TileWorkspace workspace;
    WorkbenchTile raw;
    raw.id = "raw";
    raw.title = "Raw data";
    raw.client = &browser;
    QVERIFY(workspace.add_tile(raw));

    WorkbenchWindow window;
    window.setClient(&workspace);
    window.setWorkspace(&workspace);
    const bool undocked = workspace.detach("raw");
    const auto* main = window.view()->windowHandle();
    const RenderSurfaceView* detached = window.detachedTileView("raw");
    // So does a view made a child of the window directly
    const RenderSurfaceView child(&window);
    QVERIFY(undocked && main != nullptr && detached != nullptr && detached->windowHandle() != nullptr && child.windowHandle() != nullptr);
    QVERIFY2(main->surfaceType() != QSurface::RasterSurface && detached->windowHandle()->surfaceType() == main->surfaceType() && child.windowHandle()->surfaceType() == main->surfaceType(),
             "every view's window has the surface of the graphics API of the platform");

    window.setWorkspace(nullptr);
    window.setClient(nullptr);
}

//=============================================================================================================

void TestVizQtSurfaceView::host_runsTheWindow()
{
    CountingBrowser browser;
    browser.set_source(&m_buffer);
    browser.set_sfreq(1000.0);
    TileWorkspace workspace;
    WorkbenchTile raw;
    raw.id = "raw";
    raw.title = "Raw data";
    raw.client = &browser;
    QVERIFY(workspace.add_tile(raw));

    WorkbenchHostOptions options;
    options.title = "Host";
    options.width = 640;
    options.height = 400;
    QtWorkbenchHost host(options);
    host.window().view()->setApi(QRhiWidget::Api::Null);
    QVERIFY(host.is_open() && host.error().empty() && host.renderer_name().starts_with("QRhi"));
    QCOMPARE(host.window().windowTitle(), QStringLiteral("Host"));

    // Qt provides native window menus, but no tray menu even with a running host.
    TrayIconOptions tray;
    tray.tooltip = options.title;
    tray.icon = Image::transparent(2, 2);
    tray.menu = {{"open", "Open"}, {}, {"quit", "Quit"}};
    QVERIFY(host.native_menus() && !make_tray_icon(tray));

    // Choosing a window menu entry reaches the command handler
    MenuItemDescription dark;
    dark.id = "view.dark";
    dark.label = "Dark";
    MenuItemDescription view;
    view.label = "View";
    view.children = {dark};
    host.set_menus({view});
    std::vector<std::string> commands;
    host.set_command_handler([&](const std::string& id) {
        commands.push_back(id);
    });
    host.window().menuAction("view.dark")->trigger();
    QVERIFY((commands == std::vector<std::string>{"view.dark"}));

    const auto topLevel = [](const QString& title) -> QWidget* {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            if (widget->windowTitle() == title && widget->isVisible()) {
                return widget;
            }
        }
        return nullptr;
    };
    // A detached tile gets a window; the user closing it docks the tile
    host.show_detached_tiles(&workspace);
    QVERIFY(workspace.detach("raw"));
    QVERIFY(host.detached_tile_window("raw") > 0);
    QWidget* tileWindow = topLevel(QStringLiteral("Raw data"));
    QVERIFY(tileWindow != nullptr);
    tileWindow->close();
    QVERIFY(workspace.layout().contains("raw") && host.detached_tile_window("raw") == 0);
    // Other windows go to the window closed handler
    CountingBrowser other;
    other.set_source(&m_buffer);
    std::vector<int> closed;
    host.set_window_closed_handler([&](int id) {
        closed.push_back(id);
    });
    const int extra = host.open_window(other, "Other", 300, 200);
    QWidget* otherWindow = topLevel(QStringLiteral("Other"));
    QVERIFY(otherWindow != nullptr);
    otherWindow->close();
    QVERIFY((closed == std::vector<int>{extra}));

    // The close handler refuses the first close request; posted tasks run in the loop
    int asked = 0;
    host.set_close_handler([&]() {
        return ++asked >= 2;
    });
    bool posted = false;
    host.post([&]() {
        posted = true;
    });
    int ticks = 0;
    host.run(workspace, [&](std::int64_t) {
        ++ticks;
        if (ticks == 3 || ticks == 6) {
            host.window().close();
        }
    });
    QCOMPARE(asked, 2);
    QVERIFY(posted && ticks >= 6);
    QVERIFY(host.frame_count() >= 0 && host.last_frame_ms() >= 0.0);
    // close() ends the loop without asking
    asked = 0;
    host.run(workspace, [&](std::int64_t) {
        host.close();
    });
    QCOMPARE(asked, 0);
    host.close();
    QCOMPARE(host.run(workspace, {}), 0);
    host.show_detached_tiles(nullptr);
}

//=============================================================================================================

void TestVizQtSurfaceView::brainScene_rendersInTheView()
{
    // The brain scene is a client like any other: the view sizes it, forwards input and records its frames
    CountingBrainScene scene;
    scene.setViewCount(1);
    scene.showMultiView();
    scene.setViewCount(4);
    scene.setLiveMarkers({BrainMarker{Eigen::Vector3f(0.0f, 0.0f, 0.05f), Color{255, 0, 0, 255}, 0.01f, false}});
    {
        RenderSurfaceView view;
        view.setApi(QRhiWidget::Api::Null);
        view.resize(640, 400);
        view.setClient(&scene);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));

        // A click in the bottom-right pane makes it the edited one
        QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, QPoint(480, 300));
        QCOMPARE(scene.visualizationEditTarget(), 3);

        NullTarget target(QSize(1280, 800));
        QVERIFY(target.frame(view));
        QVERIFY(scene.frames >= 1);
        QCOMPARE(scene.last.pixel_width, 1280);
        QVERIFY(!scene.last.passes.empty());

        // Every draw of the scene fits the uniform blocks, samplers and inputs of the .qsb shaders
        RhiFrameRenderer renderer;
        renderer.addShaderPrefix(":/");
        const std::vector<std::string> mismatches = renderer.checkShaders(scene.last, scene.resources());
        QVERIFY2(mismatches.empty(), mismatches.empty() ? "" : mismatches.front().c_str());
        view.setClient(nullptr);
    }
    scene.showSingleView();
}

//=============================================================================================================

void TestVizQtSurfaceView::brainFrames_matchTheirShaders()
{
    // One triangle as a surface and as an instanced glyph shape, one glyph instance
    const std::vector<float> geometry = {0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f};
    const std::vector<std::uint32_t> colors = {0xff808080u, 0xff808080u, 0xff808080u};
    const std::vector<std::uint32_t> indices = {0, 1, 2};
    const std::vector<float> instance = {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 1.f, 0.f};
    BrainSurfaceStreams surface;
    surface.geometry = {std::as_bytes(std::span(geometry)), 1};
    surface.colors = {std::as_bytes(std::span(colors)), 1};
    surface.annotations = {std::as_bytes(std::span(colors)), 1};
    surface.indices = {std::as_bytes(std::span(indices)), 1};
    surface.index_count = 3;
    BrainInstancedStreams glyphs;
    glyphs.vertices = surface.geometry;
    glyphs.instances = {std::as_bytes(std::span(instance)), 1};
    glyphs.indices = surface.indices;
    glyphs.index_count = 3;
    glyphs.instance_count = 1;

    BrainFrameBuilder builder;
    GPUFrameTarget target;
    target.pixel_width = 64;
    target.pixel_height = 48;
    const GPURect pane{0, 0, 64, 48};
    builder.begin(target);
    for (const BrainShader shader : {BrainShader::Standard, BrainShader::Holographic, BrainShader::Anatomical,
                                     BrainShader::XRay, BrainShader::ShowNormals}) {
        QVERIFY(builder.draw_surface(1, surface, shader, BrainSurfaceUniforms{}, pane));
    }
    QVERIFY(builder.draw_instanced(2, glyphs, BrainShader::Dipole, BrainInstanceUniforms{}, pane));
    QVERIFY(builder.draw_instanced(2, glyphs, BrainShader::Electrode, BrainInstanceUniforms{}, pane));
    // Textured draws: an MRI slice, the video disk and the video decal, flat and following a depth frame
    Image pixels = Image::transparent(4, 4);
    const std::array<float, 20> quad = {0.f, 0.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 1.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f, 1.f, 0.f, 1.f, 0.f};
    QVERIFY(builder.draw_slice(3, BrainTextureView{&pixels, 1}, quad, BrainSliceUniforms{}, pane));
    QVERIFY(builder.draw_video_billboard(4, 4, BrainTextureView{&pixels, 1}, quad, BrainVideoBillboardUniforms{}, pane));
    QVERIFY(builder.draw_video_decal(1, surface, 5, BrainTextureView{&pixels, 1}, BrainTextureView{}, BrainVideoDecalUniforms{}, pane));
    QVERIFY(builder.draw_video_decal(1, surface, 6, BrainTextureView{&pixels, 1}, BrainTextureView{&pixels, 1}, BrainVideoDecalUniforms{},
                                     pane));
    builder.draw_overlay(Canvas(64, 48).display_list());
    const GPUFrame frame = builder.finish();

    RhiFrameRenderer renderer;
    renderer.addShaderPrefix(":/");
    const std::vector<std::string> problems = renderer.checkShaders(frame, builder.resources());
    for (const std::string& problem : problems) {
        qWarning("%s", problem.c_str());
    }
    QVERIFY(problems.empty());
}

//=============================================================================================================

void TestVizQtSurfaceView::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_MAIN(TestVizQtSurfaceView)

#include "test_viz_qt_render_surface_view.moc"
