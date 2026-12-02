//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     rawview.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @date     March, 2026
 * @version  2.1.0
 * @brief    Definition of the RawView class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "rawview.h"

#include <mne/core/info.h>
#include <mne/viz/backends/qt/kit/render_surface_view.h>
#include <mne/viz/backends/qt/plots/helpers/scenepainter.h>
#include <mne/viz/backends/qt/viewers/helpers/channeldatamodel.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/views/trace_geometry.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QMenu>
#include <QPainter>
#include <QSettings>
#include <QVBoxLayout>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEBROWSE;
using namespace mne::viz;
using mne::viz::qt::ChannelDataModel;
using mne::viz::qt::DetrendMode;
using mne::viz::qt::RenderSurfaceView;
using mne::viz::qt::toSceneColor;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RawView::RawView(const QString& sSettingsPath, QWidget* parent)
: QWidget(parent)
, m_sSettingsPath(sSettingsPath)
, m_pModel(std::make_unique<ChannelDataModel>())
, m_browser(std::make_unique<TraceBrowserClient>())
{
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    m_pSurfaceView = new RenderSurfaceView(this);
    m_pSurfaceView->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    layout->addWidget(m_pSurfaceView);
    setFocusProxy(m_pSurfaceView);
    setFocusPolicy(Qt::StrongFocus);

    m_browser->set_source(&m_pModel->buffer());
    // The buffer may change on a loader thread; the browser is told on the GUI thread
    connect(m_pModel.get(), &ChannelDataModel::dataChanged, this, [this] { m_browser->data_changed(); });
    connect(m_pModel.get(), &ChannelDataModel::metaChanged, this, [this] { m_browser->data_changed(); });
    setupCallbacks();

    loadSettings();
    m_pSurfaceView->setClient(m_browser.get());
}

//=============================================================================================================

RawView::~RawView()
{
    saveSettings();
    m_pSurfaceView->setClient(nullptr);
}

//=============================================================================================================

void RawView::setupCallbacks()
{
    TraceBrowserClient::Callbacks callbacks;
    callbacks.scroll_changed = [this](int sample) {
        emit scrollPositionChanged(sample);
    };
    callbacks.range_selected = [this](int first, int last) {
        emit sampleRangeSelected(first, last);
    };
    callbacks.annotation_boundary_moved = [this](int index, bool start, int sample) {
        emit annotationBoundaryMoved(index, start, sample);
    };
    callbacks.cursor_data_changed = [this](const TraceView::CursorData& cursor) {
        emit cursorDataChanged(cursor.time_sec, cursor.amplitude, QString::fromStdString(cursor.channel_name),
                               QString::fromStdString(cursor.unit_label));
    };
    callbacks.channel_bad_toggled = [this](int channel, bool bad) {
        m_pModel->setChannelBad(channel, bad);
    };
    callbacks.ruler_menu_requested = [this](const TraceBrowserClient::RulerMenu& request) {
        showRulerMenu(request);
    };
    callbacks.toggled = [this](TraceBrowserClient::Toggle toggle, bool on) {
        emit settingToggled(toggle, on);
    };
    callbacks.scroll_speed_changed = [this](double factor) {
        emit scrollSpeedChanged(factor);
    };
    callbacks.detrend_cycle_requested = [this] {
        cycleDetrendMode();
    };
    m_browser->set_callbacks(std::move(callbacks));
}

//=============================================================================================================

void RawView::showRulerMenu(const TraceBrowserClient::RulerMenu& request)
{
    // A popup, not exec(): the request arrives inside the browser's pointer handling
    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    const int sample = request.sample;
    connect(menu->addAction(tr("Add Marker Here")), &QAction::triggered, this, [this, sample] {
        emit referenceMarkerAddRequested(sample);
    });
    if (request.nearest_marker >= 0) {
        connect(menu->addAction(tr("Remove Nearest Marker")), &QAction::triggered, this, [this, sample] {
            emit referenceMarkerRemoveRequested(sample);
        });
    }
    if (request.marker_count > 0) {
        menu->addSeparator();
        connect(menu->addAction(tr("Clear All Markers")), &QAction::triggered, this, [this] {
            emit referenceMarkersClearRequested();
        });
    }
    menu->popup(m_pSurfaceView->mapToGlobal(QPoint(static_cast<int>(std::lround(request.x)), static_cast<int>(std::lround(request.y)))));
}

//=============================================================================================================

void RawView::init(const std::shared_ptr<mne::Info>& pInfo)
{
    m_pModel->init(pInfo);
    if (pInfo) {
        m_browser->set_sfreq(pInfo->sfreq);
    }
    m_browser->data_changed();
}

//=============================================================================================================

void RawView::setData(const Eigen::MatrixXd& matData, int firstSample)
{
    m_pModel->setData(matData, firstSample);
}

//=============================================================================================================

void RawView::addData(const Eigen::MatrixXd& matData)
{
    m_pModel->appendData(matData);
}

//=============================================================================================================

void RawView::clearView()
{
    m_pModel->clearData();
    m_browser->data_changed();
    m_browser->view().set_scroll_sample(0.0);
    m_browser->set_reference_markers({});
}

//=============================================================================================================

void RawView::setScalingMap(const std::map<int, float>& scaleMap)
{
    m_pModel->setScaleMap(scaleMap);
}

//=============================================================================================================

void RawView::setEvents(const std::vector<EventMarker>& events)
{
    std::vector<TraceMarkers::Event> sceneEvents;
    sceneEvents.reserve(events.size());
    for (const EventMarker& event : events) {
        sceneEvents.push_back({event.sample, event.type, toSceneColor(event.color), event.label});
    }
    m_browser->set_events(std::move(sceneEvents));
}

//=============================================================================================================

void RawView::setAnnotations(const std::vector<AnnotationSpan>& annotations)
{
    std::vector<TraceView::Annotation> spans;
    spans.reserve(annotations.size());
    for (const AnnotationSpan& span : annotations) {
        spans.push_back({span.startSample, span.endSample, toSceneColor(span.color), span.label});
    }
    m_browser->set_annotations(std::move(spans));
}

//=============================================================================================================

void RawView::setReferenceMarkers(const std::vector<ReferenceMark>& marks)
{
    std::vector<TraceBrowserClient::ReferenceMark> sceneMarks;
    sceneMarks.reserve(marks.size());
    for (const ReferenceMark& mark : marks) {
        sceneMarks.push_back({mark.sample, toSceneColor(mark.color), mark.label});
    }
    m_browser->set_reference_markers(std::move(sceneMarks));
}

//=============================================================================================================

void RawView::setWindowSize(float seconds)
{
    m_windowSizeSeconds = std::max(seconds, 0.01f);
    applyWindow();
    saveSettings();
}

//=============================================================================================================

void RawView::setZoom(double factor)
{
    m_zoomFactor = std::max(factor, 0.001);
    applyWindow();
    saveSettings();
}

//=============================================================================================================

void RawView::applyWindow()
{
    m_browser->set_window_seconds(m_windowSizeSeconds);
    m_browser->set_zoom(m_zoomFactor);
}

//=============================================================================================================

void RawView::setBackgroundColor(const QColor& color)
{
    m_bgColor = color;
    m_browser->set_background_color(toSceneColor(color));
    saveSettings();
}

//=============================================================================================================

void RawView::setSignalColor(const QColor& color)
{
    m_signalColor = color;
    m_pModel->setSignalColor(color);
    saveSettings();
}

//=============================================================================================================

void RawView::cycleDetrendMode()
{
    switch (m_pModel->detrendMode()) {
        case DetrendMode::None:
            m_pModel->setDetrendMode(DetrendMode::Mean);
            break;
        case DetrendMode::Mean:
            m_pModel->setDetrendMode(DetrendMode::Linear);
            break;
        case DetrendMode::Linear:
            m_pModel->setDetrendMode(DetrendMode::None);
            break;
    }
}

//=============================================================================================================

void RawView::scrollToSample(int sample, bool animate)
{
    m_browser->scroll_to_sample(sample, animate);
}

//=============================================================================================================

int RawView::firstVisibleSample() const
{
    return m_browser->first_visible_sample();
}

//=============================================================================================================

int RawView::visibleSampleCount() const
{
    return m_browser->visible_sample_count();
}

//=============================================================================================================

QRect RawView::signalViewportRect() const
{
    const Rect traces = m_browser->trace_rect();
    const QPoint origin = m_pSurfaceView->mapTo(this, QPoint(static_cast<int>(std::lround(traces.x)), static_cast<int>(std::lround(traces.y))));
    return QRect(origin, QSize(static_cast<int>(std::lround(traces.width)), static_cast<int>(std::lround(traces.height))));
}

//=============================================================================================================

int RawView::sampleToViewportX(int sample) const
{
    return m_pSurfaceView->mapTo(this, QPoint(m_browser->sample_to_x(sample), 0)).x();
}

//=============================================================================================================

int RawView::viewportXToSample(int x) const
{
    return m_browser->x_to_sample(m_pSurfaceView->mapFrom(this, QPoint(x, 0)).x());
}

//=============================================================================================================

QImage RawView::renderToImage(const QSize& size) const
{
    const Rect traces = m_browser->trace_rect();
    const int width = size.isValid() ? size.width() : static_cast<int>(traces.width);
    const int height = size.isValid() ? size.height() : static_cast<int>(traces.height);
    if (width <= 0 || height <= 0 || m_browser->source() == nullptr) {
        return QImage();
    }

    const qt::QtTextMetrics metrics(font());
    Canvas canvas(width, height);
    draw_trace_figure(canvas, metrics, Font{}, m_browser->view(), m_browser->channels(), m_browser->markers(),
                      m_browser->traces().style());

    QImage image(width, height, QImage::Format_RGB32);
    image.fill(m_bgColor.rgb());
    QPainter painter(&image);
    qt::paintScene(painter, canvas.display_list(), font());
    return image;
}

//=============================================================================================================

void RawView::saveSettings() const
{
    if (m_sSettingsPath.isEmpty()) {
        return;
    }
    QSettings settings;
    settings.setValue(m_sSettingsPath + "/windowSizeSeconds", m_windowSizeSeconds);
    settings.setValue(m_sSettingsPath + "/zoomFactor", m_zoomFactor);
    settings.setValue(m_sSettingsPath + "/backgroundColor", m_bgColor);
    settings.setValue(m_sSettingsPath + "/signalColor", m_signalColor);
}

//=============================================================================================================

void RawView::loadSettings()
{
    if (!m_sSettingsPath.isEmpty()) {
        QSettings settings;
        const float rawWindowSec = settings.value(m_sSettingsPath + "/windowSizeSeconds", 10.f).toFloat();
        m_windowSizeSeconds = std::clamp(rawWindowSec, 0.5f, 120.f);
        // An out-of-range value is dropped so the next session starts clean
        if (rawWindowSec != m_windowSizeSeconds) {
            settings.remove(m_sSettingsPath + "/windowSizeSeconds");
        }
        m_zoomFactor = settings.value(m_sSettingsPath + "/zoomFactor", 1.0).toDouble();
        m_bgColor = settings.value(m_sSettingsPath + "/backgroundColor", QColor(250, 250, 250)).value<QColor>();
        m_signalColor = settings.value(m_sSettingsPath + "/signalColor", QColor(Qt::darkGreen)).value<QColor>();
    }
    applyWindow();
    m_browser->set_background_color(toSceneColor(m_bgColor));
    m_pModel->setSignalColor(m_signalColor);
}
