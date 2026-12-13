//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_viz_qt_viewers2.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Tests of the Qt host with the trace browser and of the QPainter path of the figures:
 *           TraceBrowserClient in a RenderSurfaceView on a RawTraceBuffer, draw_trace_figure() and
 *           AverageLayoutFigure painted with paint_scene() and QtTextMetrics.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/host/render_surface_view.h>
#include <mne/viz/backends/qt/host/sceneinput.h>
#include <mne/viz/backends/qt/renderer/scenepainter.h>
#include <mne/viz/host/trace_browser_client.h>
#include <mne/viz/figures/average_layout_figure.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/panels/figure_view.h>
#include <mne/viz/views/input_event.h>
#include <mne/viz/views/raw_trace_buffer.h>
#include <mne/viz/views/trace_geometry.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QRhiWidget>
#include <QtTest>
#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QStringList>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;
using namespace mne;
using Eigen::MatrixXd;

namespace
{

std::shared_ptr<Info> createBrowserTestInfo()
{
    std::shared_ptr<Info> info(new Info);
    info->sfreq = 1000.0f;
    info->nchan = 4;
    info->ch_names = {"MEG 0111", "MEG 0112", "MEG 0113", "STI 014"};

    info->chs.clear();
    info->chs.resize(info->nchan);

    for (int i = 0; i < info->nchan; ++i) {
        ChannelInfo channelInfo;
        channelInfo.ch_name = info->ch_names.at(i);
        channelInfo.scanNo = i + 1;
        channelInfo.logNo = i + 1;
        channelInfo.chpos.coil_type = FIFFV_COIL_VV_MAG_T3;
        channelInfo.coord_frame = FIFFV_COORD_DEVICE;
        channelInfo.cal = 1.0f;
        channelInfo.range = 1.0f;
        channelInfo.unit_mul = 0;
        channelInfo.kind = (i == info->nchan - 1) ? FIFFV_STIM_CH : FIFFV_MEG_CH;
        channelInfo.unit = (i == info->nchan - 1) ? FIFF_UNIT_NONE : FIFF_UNIT_T;
        info->chs[i] = channelInfo;
    }

    info->bads = {"MEG 0112"};
    return info;
}

Eigen::MatrixXd createBrowserTestData()
{
    Eigen::MatrixXd data(4, 200);
    data.setZero();
    for (int sample = 0; sample < data.cols(); ++sample) {
        data(0, sample) = std::sin(static_cast<double>(sample) * 0.05);
        data(1, sample) = std::cos(static_cast<double>(sample) * 0.08);
        data(2, sample) = (sample % 25 == 0) ? 1.0 : 0.0;
        data(3, sample) = (sample % 50 == 0) ? 3.0 : 0.0;
    }
    return data;
}

/** The vertices of a channel and the first sample they start at, as the trace view uploads them. */
std::vector<float> vertices_of(const TraceBuffer& buffer, int channel, int first, int last, int pixelWidth, int& firstSample)
{
    TraceVertices vertices = buffer.vertices(channel, first, last, pixelWidth);
    firstSample = vertices.first_sample;
    return std::move(vertices.xy);
}

/** A TraceBrowserClient on a RawTraceBuffer in a RenderSurfaceView, wired as the applications wire them. */
struct BrowserHost
{
    RawTraceBuffer model;
    TraceBrowserClient browser;
    RenderSurfaceView view;
    std::vector<std::pair<int, bool>> badToggles;
    std::vector<std::pair<TraceBrowserClient::Toggle, bool>> toggles;
    std::vector<double> speeds;

    BrowserHost()
    {
        browser.set_source(&model);
        model.add_listener([this](TraceBuffer::Change) {
            browser.data_changed();
        });
        TraceBrowserClient::Callbacks callbacks;
        callbacks.channel_bad_toggled = [this](int channel, bool bad) {
            badToggles.emplace_back(channel, bad);
            model.mark_bad(channel, bad);
        };
        callbacks.toggled = [this](TraceBrowserClient::Toggle toggle, bool on) {
            toggles.emplace_back(toggle, on);
        };
        callbacks.scroll_speed_changed = [this](double factor) {
            speeds.push_back(factor);
        };
        callbacks.detrend_cycle_requested = [this] {
            const Detrend mode = model.detrend();
            model.set_detrend(mode == Detrend::None ? Detrend::Mean : mode == Detrend::Mean ? Detrend::Linear
                                                                                            : Detrend::None);
        };
        browser.set_callbacks(std::move(callbacks));
        view.setApi(QRhiWidget::Api::Null);
        view.setClient(&browser);
    }

    ~BrowserHost()
    {
        view.setClient(nullptr);
    }

    BrowserHost(const BrowserHost&) = delete;
    BrowserHost& operator=(const BrowserHost&) = delete;

    /** Loads the four test channels, samples 100 to 299 at 1 kHz, with @p rows rows on screen. */
    void load(int rows)
    {
        model.set_info(createBrowserTestInfo());
        browser.set_sfreq(1000.0);
        browser.set_file_bounds(100, 299);
        model.set_data(createBrowserTestData(), 100);
        browser.view().set_visible_channel_count(rows);
    }

    /** Ends the running scroll and zoom animations. */
    void settle()
    {
        browser.tick(std::numeric_limits<std::int64_t>::max() / 4);
    }
};

/** The image path of a raw browser: the traces as shown, drawn with draw_trace_figure() and paint_scene(). */
QImage renderBrowserImage(TraceBrowserClient& browser, const QSize& size)
{
    if (size.isEmpty()) {
        return QImage();
    }
    const QFont font = QGuiApplication::font();
    const QtTextMetrics metrics(font);
    Canvas canvas(size.width(), size.height());
    draw_trace_figure(canvas, metrics, Font{}, browser.view(), browser.channels(), browser.markers(), browser.traces().style());
    QImage image(size, QImage::Format_RGB32);
    const Color background = browser.background_color();
    image.fill(QColor(background.r, background.g, background.b));
    QPainter painter(&image);
    paint_scene(painter, canvas.display_list(), font);
    return image;
}

}

//=============================================================================================================
/**
 * DECLARE CLASS TestVizQtViewers2
 *
 * @brief The TestVizQtViewers2 class tests the trace browser in the Qt host and the QPainter path of the figures
 *        under an offscreen platform.
 *
 */
class TestVizQtViewers2 : public QObject
{
    Q_OBJECT

private slots:

    //=========================================================================================================
    /**
     * Called once before any test function.
     */
    void initTestCase();

    //=========================================================================================================
    /**
     * Called once after all test functions have run (no-op).
     */
    void cleanupTestCase();

    //=========================================================================================================
    /**
     * Verifies a TraceBrowserClient in a RenderSurfaceView on a RawTraceBuffer: bad channels hidden and toggled from a
     * label, the channel filter and the sample/x mapping.
     */
    void traceBrowser_hidesFiltersAndMapsChannelData();

    //=========================================================================================================
    /**
     * Verifies the keyboard shortcuts of the browser through the RenderSurfaceView: toggles, detrend cycling, scroll
     * speed, time format, navigation and zoom.
     */
    void traceBrowser_keyboardShortcuts();

    //=========================================================================================================
    /**
     * Verifies the image path of the browser, draw_trace_figure() with paint_scene(): rows, scales, clipping,
     * butterfly and z-score as on screen.
     */
    void traceBrowser_renderToImage();

    //=========================================================================================================
    /**
     * Verifies RawTraceBuffer: the buffer, detrending and decimation of the trace browsers.
     */
    void rawTraceBuffer_bufferDetrendAndDecimation();

    //=========================================================================================================
    /**
     * Verifies AverageLayoutFigure drawing with paint_scene(): stim and zero line, scaling and clamping, per-average
     * color and activation, bad-channel opacity and the press/release label size in a FigureView.
     */
    void averageLayoutFigure_paintsScaledClampedCurves();

    //=========================================================================================================
    /**
     * Verifies the conversions of the Qt host: dashed pens painted by paint_scene(), pixel-sized fonts and the
     * modifiers of Qt's input events.
     */
    void scenePainter_dashesFontsAndModifiers();
};

//=============================================================================================================

void TestVizQtViewers2::initTestCase()
{
    QApplication::processEvents();
}

//=============================================================================================================

void TestVizQtViewers2::cleanupTestCase()
{
}

//=============================================================================================================


void TestVizQtViewers2::traceBrowser_hidesFiltersAndMapsChannelData()
{
    BrowserHost host;
    host.load(3);
    host.browser.set_window_seconds(0.2);
    host.browser.scroll_to_sample(100, false);
    host.view.resize(900, 500);
    host.view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host.view));
    TraceBrowserClient& browser = host.browser;
    QCOMPARE(browser.channels().channel_count(), 4);

    browser.set_hide_bad_channels(true);
    QVERIFY(browser.bad_channels_hidden());
    QCOMPARE(browser.channels().channel_count(), 3);
    browser.set_channel_filter({"MEG 0111", "MEG 0113"});
    QCOMPARE(browser.channels().channel_count(), 2);
    browser.set_channel_filter({});
    QCOMPARE(browser.channels().channel_count(), 3);

    // A click on the first label marks MEG 0111 bad in the model, so its row is hidden as well
    const Rect labels = browser.layout().labels;
    const double lane = labels.height / 3.0;
    QTest::mouseClick(&host.view, Qt::LeftButton, Qt::NoModifier, QPoint(static_cast<int>(labels.x + 60.0), static_cast<int>(labels.y + lane * 0.5)));
    QCOMPARE(host.badToggles.size(), std::size_t{1});
    QVERIFY(host.badToggles.front() == std::make_pair(0, true));
    QVERIFY(host.model.channel(0)->bad);
    QCOMPARE(browser.channels().channel_count(), 2);
    browser.set_hide_bad_channels(false);
    QCOMPARE(browser.channels().channel_count(), 4);

    // Samples map onto the traces and back
    QVERIFY(browser.trace_rect().width > 0.0);
    QCOMPARE(browser.first_visible_sample(), 100);
    QVERIFY(qAbs(browser.visible_sample_count() - 200) <= 2);
    const int x = browser.sample_to_x(150);
    QVERIFY(x > browser.trace_rect().x && x < browser.trace_rect().x + browser.trace_rect().width);
    QVERIFY(qAbs(browser.x_to_sample(x) - 150) <= 2);
}

//=============================================================================================================

void TestVizQtViewers2::traceBrowser_keyboardShortcuts()
{
    BrowserHost host;
    host.load(4);
    host.browser.set_window_seconds(0.05);
    host.browser.scroll_to_sample(100, false);
    host.view.resize(800, 400);
    host.view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&host.view));
    TraceBrowserClient& browser = host.browser;
    using Toggle = TraceBrowserClient::Toggle;

    // Each toggle key flips its state and reports the new state
    struct KeyToggle
    {
        char key;
        Qt::KeyboardModifiers modifiers;
        Toggle toggle;
        std::function<bool()> state;
    };
    const QList<KeyToggle> keyToggles = {
        {'b', Qt::NoModifier, Toggle::Butterfly, [&browser] { return browser.butterfly_mode(); }},
        {'s', Qt::NoModifier, Toggle::Scalebars, [&browser] { return browser.scalebars_visible(); }},
        {'x', Qt::NoModifier, Toggle::Crosshair, [&browser] { return browser.crosshair_enabled(); }},
        {'e', Qt::NoModifier, Toggle::Events, [&browser] { return browser.events_visible(); }},
        {'g', Qt::NoModifier, Toggle::EpochMarkers, [&browser] { return browser.epoch_markers_visible(); }},
        {'c', Qt::NoModifier, Toggle::Clipping, [&browser] { return browser.clipping_visible(); }},
        {'z', Qt::NoModifier, Toggle::ZScore, [&browser] { return browser.z_score_mode(); }},
        {'A', Qt::ShiftModifier, Toggle::Annotations, [&browser] { return browser.annotations_visible(); }},
        {'o', Qt::NoModifier, Toggle::OverviewBar, [&browser] { return browser.overview_visible(); }},
    };
    for (const KeyToggle& keyToggle : keyToggles) {
        for (int press = 0; press < 2; ++press) {
            const bool before = keyToggle.state();
            QTest::keyClick(&host.view, keyToggle.key, keyToggle.modifiers);
            QCOMPARE(keyToggle.state(), !before);
            QVERIFY(!host.toggles.empty() && host.toggles.back() == std::make_pair(keyToggle.toggle, !before));
        }
    }

    // Plain a is not a shortcut
    const std::size_t reported = host.toggles.size();
    const bool annotationsVisible = browser.annotations_visible();
    QTest::keyClick(&host.view, 'a');
    QCOMPARE(browser.annotations_visible(), annotationsVisible);
    QCOMPARE(host.toggles.size(), reported);

    // D cycles the detrending of the model: none, mean, linear, none
    host.model.set_detrend(Detrend::None);
    for (const Detrend mode : {Detrend::Mean, Detrend::Linear, Detrend::None}) {
        QTest::keyClick(&host.view, 'd');
        QCOMPARE(host.model.detrend(), mode);
    }

    // ] and [ change the scroll speed by a factor of 1.5
    const double speed = browser.scroll_speed_factor();
    QTest::keyClick(&host.view, ']');
    QCOMPARE(browser.scroll_speed_factor(), speed * 1.5);
    QTest::keyClick(&host.view, '[');
    QCOMPARE(browser.scroll_speed_factor(), speed);
    QCOMPARE(host.speeds.size(), std::size_t{2});

    // T switches between seconds and clock time
    QCOMPARE(browser.time_format(), TraceTimeFormat::Seconds);
    QTest::keyClick(&host.view, 't');
    QCOMPARE(browser.time_format(), TraceTimeFormat::Clock);
    QTest::keyClick(&host.view, 't');
    QCOMPARE(browser.time_format(), TraceTimeFormat::Seconds);

    // Navigation: arrows step 10 %, page keys 90 % of the visible window; Home/End go to the file bounds
    const int visible = browser.visible_sample_count();
    QVERIFY(visible > 0 && visible < 100);
    const auto scrollsTo = [&host, &browser](Qt::Key key, double expected) {
        QTest::keyClick(&host.view, key);
        host.settle();
        return std::fabs(browser.view().scroll_sample() - expected) < 1.0;
    };
    QVERIFY(scrollsTo(Qt::Key_End, 300.0 - visible));
    QVERIFY(scrollsTo(Qt::Key_Home, 100.0));
    QVERIFY(scrollsTo(Qt::Key_Right, 100.0 + 0.1 * visible));
    QVERIFY(scrollsTo(Qt::Key_Left, 100.0));
    QVERIFY(scrollsTo(Qt::Key_PageDown, 100.0 + 0.9 * visible));
    QVERIFY(scrollsTo(Qt::Key_PageUp, 100.0));
    // A key pressed while the previous scroll is still animating continues from its target
    QTest::keyClick(&host.view, Qt::Key_Right);
    QVERIFY(scrollsTo(Qt::Key_Right, 100.0 + 0.2 * visible));
    QVERIFY(scrollsTo(Qt::Key_Home, 100.0));

    // + and = zoom in to 75 %, - zooms out by 1.33
    const auto zoomsTo = [&host, &browser](char key, double expected) {
        QTest::keyClick(&host.view, key);
        host.settle();
        return std::fabs(browser.view().samples_per_pixel() / expected - 1.0) < 1e-4;
    };
    const double spp = browser.view().samples_per_pixel();
    QVERIFY(zoomsTo('+', spp * 0.75));
    QVERIFY(zoomsTo('-', spp * 0.75 * 1.33));
    QVERIFY(zoomsTo('=', spp * 0.75 * 1.33 * 0.75));
}

//=============================================================================================================

void TestVizQtViewers2::traceBrowser_renderToImage()
{
    RawTraceBuffer model;
    TraceBrowserClient browser;
    browser.set_source(&model);
    browser.set_background_color(Color::white());
    const QImage blank = renderBrowserImage(browser, QSize(20, 10));
    QCOMPARE(blank.size(), QSize(20, 10));
    QCOMPARE(blank.pixelColor(10, 5), QColor(Qt::white));

    model.set_info(createBrowserTestInfo());
    const float amplitudeMax = model.channel(0)->amplitude_max;
    QVERIFY(amplitudeMax > 0.f);

    // Flat traces at known fractions of the row scale; MEG 0112 is bad, STI 014 stays at zero
    Eigen::MatrixXd data = Eigen::MatrixXd::Zero(4, 200);
    data.row(0).setConstant(0.5 * amplitudeMax);
    data.row(1).setConstant(0.5 * amplitudeMax);
    data.row(2).setConstant(-3.0 * amplitudeMax);
    browser.set_file_bounds(100, 299);
    model.set_data(data, 100);
    browser.data_changed();
    // The traces as shown on a 400 x 200 surface: 200 samples across, four rows
    browser.view().set_view_size(400, 200);
    browser.view().set_visible_channel_count(4);
    browser.view().set_samples_per_pixel(200.0 / 400.0);
    browser.view().set_scroll_sample(100.0);
    browser.traces().style().grid = false;

    // Rows of the drawn pixels in one column, with their colours
    const auto traceRows = [](const QImage& image, int x) {
        QList<QPair<int, QColor>> rows;
        for (int y = 0; y < image.height(); ++y) {
            const QColor color = image.pixelColor(x, y);
            if (color != QColor(Qt::white)) {
                rows.append({y, color});
            }
        }
        return rows;
    };
    const auto isClipRed = [](const QColor& color) {
        return color.red() > 240 && color.green() < 30 && color.blue() < 30;
    };
    const auto hasRowNear = [](const QList<QPair<int, QColor>>& rows, float y) {
        return std::any_of(rows.cbegin(), rows.cend(), [y](const auto& row) { return qAbs(row.first - y) <= 1.f; });
    };

    // Four 50 px rows; +0.5 maps to 45 % of the half row, -3 is clamped to -2, which is clipped
    QImage image = renderBrowserImage(browser, QSize(400, 200));
    QCOMPARE(image.size(), QSize(400, 200));
    auto rows = traceRows(image, 200);
    QVERIFY2(hasRowNear(rows, 25.f - 0.5f * 22.5f), "positive trace above its row centre");
    QVERIFY2(hasRowNear(rows, 75.f - 0.5f * 22.5f), "bad channel drawn at its scale");
    QVERIFY2(hasRowNear(rows, 125.f + 2.f * 22.5f), "amplitude clamped to two row scales");
    QVERIFY(hasRowNear(rows, 175.f));
    for (const auto& [y, color] : rows) {
        QCOMPARE(isClipRed(color), qAbs(y - 170) <= 1);
        QVERIFY2(y < 190, "trace overflows into the next row");
    }

    // The time span is kept at any output size
    image = renderBrowserImage(browser, QSize(800, 100));
    QCOMPARE(image.size(), QSize(800, 100));
    rows = traceRows(image, 790);
    QVERIFY(hasRowNear(rows, 12.5f - 0.5f * 11.25f));

    // Butterfly: one row per channel type, bad channels hidden like on screen
    browser.set_hide_bad_channels(true);
    browser.set_butterfly_mode(true);
    rows = traceRows(renderBrowserImage(browser, QSize(400, 200)), 200);
    QVERIFY(hasRowNear(rows, 50.f - 0.5f * 45.f));
    QVERIFY(hasRowNear(rows, 50.f + 2.f * 45.f));
    QVERIFY(hasRowNear(rows, 150.f));
    for (const auto& [y, color] : rows) {
        QVERIFY(qAbs(y - 27.5f) <= 1.f || qAbs(y - 140.f) <= 1.f || qAbs(y - 150.f) <= 1.f);
    }

    // Z-score: a flat trace has zero deviation and sits on the row centre, no clipping highlight
    browser.set_butterfly_mode(false);
    browser.set_z_score_mode(true);
    rows = traceRows(renderBrowserImage(browser, QSize(400, 150)), 200);
    QVERIFY(!rows.isEmpty());
    for (const auto& [y, color] : rows) {
        QVERIFY(qAbs(y - 25) <= 1 || qAbs(y - 75) <= 1 || qAbs(y - 125) <= 1);
        QVERIFY(!isClipRed(color));
    }

    // The grid marks the time with tick lines and has no per-second bands, like the overlay shader
    browser.set_z_score_mode(false);
    browser.view().set_sfreq(100.0);
    QCOMPARE(renderBrowserImage(browser, QSize(400, 200)).pixelColor(300, 10), QColor(Qt::white));
    browser.traces().style().grid = true;
    image = renderBrowserImage(browser, QSize(400, 200));
    QCOMPARE(image.pixelColor(150, 10), QColor(Qt::white));
    QCOMPARE(image.pixelColor(350, 10), QColor(Qt::white));
    QCOMPARE(image.pixelColor(300, 10), QColor(205, 205, 210));

    QVERIFY(renderBrowserImage(browser, QSize(0, 10)).isNull());
}

//=============================================================================================================


void TestVizQtViewers2::rawTraceBuffer_bufferDetrendAndDecimation()
{
    std::shared_ptr<Info> info(new Info);
    const QVector<std::pair<int, int>> kinds = {{FIFFV_MEG_CH, FIFF_UNIT_T_M}, {FIFFV_MEG_CH, FIFF_UNIT_T}, {FIFFV_EEG_CH, FIFF_UNIT_V}, {FIFFV_EOG_CH, FIFF_UNIT_V}, {FIFFV_ECG_CH, FIFF_UNIT_V}, {FIFFV_EMG_CH, FIFF_UNIT_V}, {FIFFV_STIM_CH, FIFF_UNIT_NONE}, {FIFFV_MISC_CH, FIFF_UNIT_NONE}};
    info->sfreq = 500.0f;
    info->nchan = kinds.size();
    for (int i = 0; i < kinds.size(); ++i) {
        ChannelInfo ch;
        ch.ch_name = QStringLiteral("CH%1").arg(i).toStdString();
        ch.kind = kinds[i].first;
        ch.unit = kinds[i].second;
        info->chs.push_back(ch);
        info->ch_names.push_back(ch.ch_name);
    }
    info->bads = {"CH2"};

    RawTraceBuffer model;
    int metaChanges = 0;
    model.add_listener([&metaChanges](TraceBuffer::Change change) {
        metaChanges += change == TraceBuffer::Change::Channels ? 1 : 0;
    });
    model.set_info(info);
    QCOMPARE(model.channel_count(), 8);
    QCOMPARE(model.sample_rate(), 500.0f);
    const QStringList labels = {"MEG grad", "MEG mag", "EEG", "EOG", "ECG", "EMG", "STIM", "MISC"};
    const QVector<float> scales = {400e-13f, 1.2e-12f, 30e-6f, 150e-6f, 1e-3f, 1e-3f, 5.0f, 1.0f};
    for (int i = 0; i < 8; ++i) {
        QCOMPARE(QString::fromStdString(model.channel(i)->type_label), labels[i]);
        QCOMPARE(model.channel(i)->name, info->ch_names[i]);
        QCOMPARE(model.channel(i)->bad, i == 2);
        QVERIFY(model.channel(i)->color.a == 255);
    }
    // QCOMPARE takes any two floats below 1e-5 as equal, so tesla scales are compared relatively
    const auto sameScale = [](float a, float b) {
        return std::abs(a - b) <= 1e-6f * std::abs(b);
    };
    for (int i = 0; i < 8; ++i) {
        QVERIFY2(sameScale(model.channel(i)->amplitude_max, scales[i]), qPrintable(labels[i]));
    }
    QVERIFY(!model.channel(99).has_value());

    // The browser's string-keyed scales map onto grad/mag/EEG/... separately
    model.set_scale_map_by_name({{"MEG_grad", 1e-10}, {"MEG_mag", 2e-12}, {"MEG_EEG", 5e-5}, {"MEG_EOG", 2e-4}, {"MEG_EMG", 3e-3}, {"MEG_ECG", 4e-3}, {"MEG_MISC", 2.0}, {"MEG_STIM", 7.0}});
    const QVector<float> userScales = {1e-10f, 2e-12f, 5e-5f, 2e-4f, 4e-3f, 3e-3f, 7.0f, 2.0f};
    for (int i = 0; i < 8; ++i) {
        QVERIFY2(sameScale(model.channel(i)->amplitude_max, userScales[i]), qPrintable(labels[i]));
    }

    // Bad flags round-trip into the Info
    model.mark_bad(2, false);
    model.mark_bad(5, true);
    model.mark_bad(5, true);
    QCOMPARE(info->bads, StringList{"CH5"});
    QVERIFY(model.channel(5)->bad);

    // Virtual channels get defaults for every missing field
    model.set_signal_color(Color{0, 128, 0, 255});
    TraceBuffer::ChannelSpec named;
    named.name = "EOG bipolar";
    named.type_label = "EOG";
    named.color = Color{255, 0, 0, 255};
    named.default_scale = 1e-4f;
    model.set_virtual_channels({named, TraceBuffer::ChannelSpec{}});
    QCOMPARE(model.channel_count(), 10);
    QCOMPARE(model.channel(8)->name, std::string("EOG bipolar"));
    QVERIFY(model.is_virtual(8));
    QCOMPARE(model.channel(9)->name, std::string("Virtual 2"));
    QCOMPARE(model.channel(9)->type_label, std::string("MISC"));
    QVERIFY(model.channel(9)->color == (Color{0, 128, 0, 255}));
    QCOMPARE(model.channel(9)->amplitude_max, 1.0f);
    QVERIFY(metaChanges >= 6);

    // Ring buffer: 3 channels, keep at most 1200 samples
    RawTraceBuffer ring;
    ring.set_capacity(1200);
    MatrixXd block(3, 500);
    for (int b = 0; b < 3; ++b) {
        for (int s = 0; s < 500; ++s) {
            const int t = 500 * b + s;
            block(0, s) = 2.0 + 0.5 * t;
            block(1, s) = std::sin(0.37 * t) + 0.01 * (t % 11);
            block(2, s) = (t % 2) ? 3.0 : -3.0;
        }
        ring.append_data(block);
    }
    ring.append_data(MatrixXd());
    QCOMPARE(ring.sample_count(), 1200);
    QCOMPARE(ring.first_sample(), 300);
    QCOMPARE(ring.value_at(0, 300), 152.0f);
    QCOMPARE(ring.value_at(0, 299), 0.0f);
    QCOMPARE(ring.value_at(7, 400), 0.0f);
    // RMS uses at most the last 1000 samples of the window
    QCOMPARE(ring.rms(2, 0, 5000), 3.0f);
    double sumSq = 0.0;
    for (int t = 500; t < 1500; ++t) {
        sumSq += (2.0 + 0.5 * t) * (2.0 + 0.5 * t);
    }
    QVERIFY(std::fabs(ring.rms(0, 300, 1500) - std::sqrt(sumSq / 1000.0)) < 1e-2f * std::sqrt(sumSq / 1000.0));
    QCOMPARE(ring.rms(0, 900, 900), 0.0f);
    QCOMPARE(ring.rms(-1, 0, 10), 0.0f);

    // Raw path: one vertex per sample, detrended over the window
    int vboFirst = -1;
    ring.set_detrend(Detrend::Linear);
    std::vector<float> v = vertices_of(ring, 0, 400, 450, 100, vboFirst);
    QCOMPARE(vboFirst, 400);
    QCOMPARE(v.size(), 100);
    for (int i = 0; i < 50; ++i) {
        QCOMPARE(v[2 * i], static_cast<float>(i));
        QVERIFY(std::fabs(v[2 * i + 1]) < 1e-3f);
    }
    ring.set_detrend(Detrend::Mean);
    v = vertices_of(ring, 0, 400, 450, 100, vboFirst);
    QVERIFY(std::fabs(v[1] - (-0.5f * 24.5f)) < 1e-3f);
    QVERIFY(std::fabs(v[99] - 0.5f * 24.5f) < 1e-3f);
    ring.set_detrend(Detrend::None);
    v = vertices_of(ring, 0, 100, 310, 400, vboFirst);
    QCOMPARE(vboFirst, 300);
    QCOMPARE(v[1], 152.0f);
    QVERIFY(vertices_of(ring, 0, 450, 400, 10, vboFirst).empty());
    QVERIFY(vertices_of(ring, 9, 400, 450, 10, vboFirst).empty());

    // Decimation path: max then min of each 10-sample bin
    v = vertices_of(ring, 1, 300, 1300, 100, vboFirst);
    QCOMPARE(v.size(), 400);
    for (int px = 0; px < 100; ++px) {
        float mx = -1e9f, mn = 1e9f;
        for (int t = 300 + 10 * px; t < 310 + 10 * px; ++t) {
            const float val = static_cast<float>(std::sin(0.37 * t) + 0.01 * (t % 11));
            mx = std::max(mx, val);
            mn = std::min(mn, val);
        }
        QCOMPARE(v[4 * px], 10.0f * px);
        QCOMPARE(v[4 * px + 1], mx);
        QCOMPARE(v[4 * px + 3], mn);
    }

    ring.set_data(MatrixXd::Ones(2, 4), 10);
    QCOMPARE(ring.first_sample(), 10);
    QCOMPARE(ring.sample_count(), 4);
    ring.clear_data();
    QCOMPARE(ring.sample_count(), 0);
    QCOMPARE(ring.first_sample(), 0);
}

//=============================================================================================================

void TestVizQtViewers2::averageLayoutFigure_paintsScaledClampedCurves()
{
    // Channel 1 of 2, 120 samples, stimulus at sample 30; "aud" ramps to 2x full scale, "vis" is inactive
    Eigen::MatrixXd aud = Eigen::MatrixXd::Zero(2, 120);
    Eigen::MatrixXd vis = Eigen::MatrixXd::Zero(2, 120);
    for (int s = 0; s < 120; ++s) {
        aud(1, s) = (s < 60) ? 0.5e-12 : 2e-12;
        vis(1, s) = -0.5e-12;
    }
    auto figure = std::make_shared<mne::viz::AverageLayoutFigure>();
    const QFont font = QGuiApplication::font();
    mne::viz::AverageLayoutFigure::Channel channel;
    channel.name = "MEG 0112";
    channel.number = 1;
    channel.kind = FIFFV_MEG_CH;
    channel.unit = FIFF_UNIT_T;
    channel.first_sample = -30;
    channel.averages = {{"aud", aud.data() + 1, 120, 2}, {"vis", vis.data() + 1, 120, 2}};
    figure->set_channels({channel});
    figure->set_signal_color(to_scene_color(Qt::darkGray));
    figure->set_scale_map({{FIFF_UNIT_T, 1e-12f}});
    figure->set_average_colors({{"aud", to_scene_color(Qt::blue)}});
    figure->set_average_activation({{"aud", true}, {"vis", false}});
    QCOMPARE(figure->average_layout().tiles().front().box, (mne::viz::Rect{-60, -30, 120, 60}));

    // Render the 120 x 60 tile 1:1 into an image whose origin is the tile's top-left corner
    auto render = [&font, &figure]() {
        mne::viz::Canvas canvas(120, 60);
        canvas.translate(60, 30);
        figure->average_layout().draw(canvas, to_scene_font(font));
        QImage image(120, 60, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        paint_scene(painter, canvas.display_list(), font);
        return image;
    };
    // Antialiased one-pixel lines fall between pixels and show at half intensity
    auto isBlue = [](QRgb c) {
        return qBlue(c) > 200 && qRed(c) < 160 && qGreen(c) < 160;
    };
    auto isRed = [](QRgb c) {
        return qRed(c) > 200 && qGreen(c) < 160 && qBlue(c) < 160;
    };
    auto rowsWhere = [](const QImage& image, int x, const std::function<bool(QRgb)>& pred) {
        QList<int> rows;
        for (int y = 0; y < image.height(); ++y) {
            if (pred(image.pixel(x, y))) {
                rows << y;
            }
        }
        return rows;
    };

    QImage image = render();
    // Stimulus line at sample 30, i.e. x = 30; zero line at y = 30
    QVERIFY(rowsWhere(image, 30, isRed).size() > 50);
    QVERIFY(rowsWhere(image, 90, isRed).contains(30));
    // Half of full scale is a quarter of the height above the centre; twice full scale is clamped to the top
    QList<int> blue = rowsWhere(image, 45, isBlue);
    QVERIFY2(!blue.isEmpty() && std::abs(blue.first() - 15) <= 1, qPrintable(QString::number(blue.value(0, -1))));
    blue = rowsWhere(image, 100, isBlue);
    QVERIFY2(!blue.isEmpty() && blue.first() <= 1, qPrintable(QString::number(blue.value(0, -1))));
    // The inactive "vis" average (default color, below the centre) is not drawn
    auto isGray = [](QRgb c) {
        return qGray(c) < 220 && std::abs(qRed(c) - qBlue(c)) < 30 && std::abs(qRed(c) - qGreen(c)) < 30;
    };
    QVERIFY(rowsWhere(image, 45, isGray).isEmpty());

    // Activating "vis" draws it in the default color a quarter below the centre
    figure->set_average_activation({{"aud", true}, {"vis", true}});
    image = render();
    const QList<int> gray = rowsWhere(image, 45, isGray);
    QVERIFY2(!gray.isEmpty() && std::abs(gray.first() - 45) <= 1, qPrintable(QString::number(gray.value(0, -1))));
    figure->set_signal_color(to_scene_color(Qt::green));
    image = render();
    QVERIFY(!rowsWhere(image, 45, [](QRgb c) { return qGreen(c) > 100 && qRed(c) < qGreen(c) - 50 && qBlue(c) < qGreen(c) - 50; }).isEmpty());

    // A bad channel is drawn faded
    figure->channels().front().bad = true;
    image = render();
    blue = rowsWhere(image, 45, [](QRgb c) { return qBlue(c) > qRed(c) + 20; });
    QVERIFY(!blue.isEmpty());
    QVERIFY(qRed(image.pixel(45, blue.first())) > 150);
    figure->channels().front().bad = false;

    // Pressing a tile enlarges its label until the button is released
    mne::viz::FigureView view(*figure);
    view.set_view_size(240, 120);
    const mne::viz::Point centre = view.map_from_scene({0, 0});
    mne::viz::PointerEvent press;
    press.type = mne::viz::PointerEvent::Type::Press;
    press.x = centre.x;
    press.y = centre.y;
    press.button = mne::viz::MouseButton::Left;
    press.buttons = mne::viz::MouseButtons::Left;
    view.handle_pointer(press);
    QCOMPARE(figure->average_layout().tiles().front().name_size, 6.0);
    mne::viz::PointerEvent release = press;
    release.type = mne::viz::PointerEvent::Type::Release;
    release.buttons = mne::viz::MouseButtons::None;
    view.handle_pointer(release);
    QCOMPARE(figure->average_layout().tiles().front().name_size, 3.0);

    // Without data nothing but the label is drawn
    figure->channels().front().averages.clear();
    image = render();
    QVERIFY(rowsWhere(image, 90, isRed).isEmpty());
}

//=============================================================================================================


void TestVizQtViewers2::scenePainter_dashesFontsAndModifiers()
{
    // A dashed horizontal line leaves gaps that a solid one does not
    const auto row = [](mne::viz::LineStyle style) {
        mne::viz::Canvas canvas(100, 10);
        canvas.set_pen(mne::viz::Pen{mne::viz::Color::black(), 1, style});
        canvas.draw_line({0, 5}, {100, 5});
        QImage image(100, 10, QImage::Format_RGB32);
        image.fill(Qt::white);
        QPainter painter(&image);
        paint_scene(painter, canvas.display_list(), QGuiApplication::font());
        painter.end();
        int dark = 0;
        for (int x = 0; x < 100; ++x) {
            dark += qGray(image.pixel(x, 5)) < 128 ? 1 : 0;
        }
        return dark;
    };
    const int solid = row(mne::viz::LineStyle::Solid);
    const int dashed = row(mne::viz::LineStyle::Dash);
    QVERIFY(solid > 90);
    QVERIFY2(dashed > 20 && dashed < solid - 10, qPrintable(QString::number(dashed)));

    // A font sized in pixels keeps its pixel size
    QFont font = QGuiApplication::font();
    font.setPixelSize(11);
    QCOMPARE(to_scene_font(font).pixel_size, 11.0);

    // Ctrl and Shift of a mouse event become the modifiers of mne::viz
    const QMouseEvent press(QEvent::MouseButtonPress, QPointF(3, 4), QPointF(3, 4), Qt::LeftButton, Qt::LeftButton,
                            Qt::ControlModifier | Qt::ShiftModifier);
    const mne::viz::PointerEvent event = to_scene_pointer_event(press, mne::viz::PointerEvent::Type::Press);
    QVERIFY(mne::viz::has_flag(event.modifiers, mne::viz::Modifier::Ctrl));
    QVERIFY(mne::viz::has_flag(event.modifiers, mne::viz::Modifier::Shift));
    QCOMPARE(event.x, 3.0);
}

//=============================================================================================================

QTEST_MAIN(TestVizQtViewers2)
#include "test_viz_qt_viewers2.moc"
