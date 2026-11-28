//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     realtimemultisamplearraywidget.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Definition of the RealTimeMultiSampleArrayWidget Class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include "realtimemultisamplearraywidget.h"

#include <mne/viz/backends/qt/kit/panelwidget.h>
#include <mne/viz/panels/channel_selection_panel.h>
#include <mne/viz/panels/raw_view_panel.h>
#include <mne/viz/panels/scaling_panel.h>
#include <mne/viz/backends/qt/kit/surfaceview.h>
#include <mne/viz/backends/qt/plots/helpers/scenepainter.h>
#include <mne/viz/backends/qt/qtconversions.h>
#include <mne/viz/backends/qt/viewers/helpers/channelinfomodel.h>
#include <mne/viz/figures/svg_renderer.h>
#include <mne/viz/host/rt_raw_browser.h>
#include <mne/viz/panels/trigger_detection_panel.h>
#include <scMeas/realtimemultisamplearray.h>
#include <mne/dsp/filterkernel.h>
#include <mne/fiff/fiff_info.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAction>
#include <QColor>
#include <QDate>
#include <QVBoxLayout>
#include <QCheckBox>
#include <QCoreApplication>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QSettings>
#include <QToolBar>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <map>
#include <memory>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::scan;
using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

RealTimeMultiSampleArrayWidget::RealTimeMultiSampleArrayWidget(QSharedPointer<QTime>& pTime,
                                                               QWidget* parent)
: MeasurementWidget(parent)
, m_iMaxFilterTapSize(-1)
{
    Q_UNUSED(pTime)

    qRegisterMetaType<QMap<int, QList<QPair<int, double>>>>();
}

//=============================================================================================================

RealTimeMultiSampleArrayWidget::~RealTimeMultiSampleArrayWidget()
{
    QSettings settings("MNECPP");

    if (m_pRawBrowser && m_pRTMSA) {
        settings.setValue(QString("RTMSAW/showHideBad"), m_pRawBrowser->bad_channels_hidden());
    }

    // The view outlives the browser it shows as a child widget
    if (m_pChannelDataView) {
        m_pChannelDataView->setClient(nullptr);
    }
}

//=============================================================================================================

void RealTimeMultiSampleArrayWidget::update(mne::scan::Measurement::SPtr pMeasurement)
{
    if (!m_pRTMSA) {
        m_pRTMSA = qSharedPointerDynamicCast<RealTimeMultiSampleArray>(pMeasurement);
    }

    if (m_pRTMSA) {
        if (m_pRTMSA->isChInit() && !m_pFiffInfo) {
            m_pFiffInfo = m_pRTMSA->info();
            m_iMaxFilterTapSize = m_pRTMSA->getMultiSampleArray().first().cols();

            if (!m_bDisplayWidgetsInitialized) {
                initDisplayControllWidgets();
            }
        }
        if (!m_pRTMSA->getMultiSampleArray().isEmpty()) {
            m_pRawBrowser->add_data(m_pRTMSA->getMultiSampleArray());
        }
    }
}

//=============================================================================================================

void RealTimeMultiSampleArrayWidget::initDisplayControllWidgets()
{
    if (m_pFiffInfo) {
        //Create the sweep view and set layout
        m_pRawBrowser = std::make_unique<viz::RtRawBrowser>();
        m_pChannelDataView = new SurfaceView(this);
        m_pChannelDataView->setClient(&m_pRawBrowser->client());
        m_pChannelDataView->hide();

        QVBoxLayout* rtmsaLayout = new QVBoxLayout(this);
        rtmsaLayout->setContentsMargins(0, 0, 0, 0);
        this->setLayout(rtmsaLayout);
        this->setMinimumSize(300, 50);

        // Prepare actions
        QToolBar* pToolBar = new QToolBar(this);

        QAction* pActionSelectSensors = new QAction(QIcon(":/images/selectSensors.png"), tr("Show the channel selection view"), this);
        pActionSelectSensors->setToolTip(tr("Show the channel selection view"));
        connect(pActionSelectSensors, &QAction::triggered,
                this, &RealTimeMultiSampleArrayWidget::showSensorSelectionWidget);
        pActionSelectSensors->setVisible(true);
        pToolBar->addAction(pActionSelectSensors);

        m_pActionHideBad = new QAction(QIcon(":/images/hideBad.png"), tr("Toggle bad channel visibility"), this);
        m_pActionHideBad->setStatusTip(tr("Toggle bad channel visibility"));
        connect(m_pActionHideBad.data(), &QAction::triggered,
                this, &RealTimeMultiSampleArrayWidget::onHideBadChannels);
        m_pActionHideBad->setVisible(true);
        pToolBar->addAction(m_pActionHideBad);

        // Add toolbar and channel data view
        rtmsaLayout->addWidget(pToolBar);
        rtmsaLayout->addWidget(m_pChannelDataView);

        // Init channel view
        QSettings settings("MNECPP");
        QString sRTMSAWName = m_pRTMSA->getName();

        m_pChannelDataView->show();
        m_pRawBrowser->init(m_pFiffInfo);
        m_pRawBrowser->source().load_sphara((QCoreApplication::applicationDirPath() + QString("/../resources/mne_scan/plugins/noisereduction/SPHARA")).toStdString());

        if (settings.value(QString("RTMSAW/showHideBad"), false).toBool()) {
            this->onHideBadChannels();
        }

        //Init channel selection manager
        m_pChannelInfoModel = std::make_shared<ChannelInfoModel>(m_pFiffInfo,
                                                                 this);

        // The panel reports to the views and the channel info model before its window restores the stored files
        m_pChannelSelection = std::make_shared<viz::ChannelSelectionPanel>();
        m_pChannelSelection->set_channel_table(ChannelInfoModel::sharedTable(m_pChannelInfoModel));
        viz::ChannelSelectionPanel::Callbacks callbacks;
        callbacks.layout_loaded = [this](const std::map<std::string, viz::Point>& layout) {
            m_pChannelInfoModel->setLayout(layout);
        };
        callbacks.channels_shown = [this](const std::vector<std::string>& channels) {
            m_pRawBrowser->show_channels(channels);
        };
        m_pChannelSelection->set_callbacks(std::move(callbacks));
        m_pChannelSelectionView = std::make_shared<PanelWidget>(m_pChannelSelection, QString("MNESCAN/RTMSAW"), this);
        m_pChannelSelectionView->setWindowFlag(Qt::Window);
        m_pChannelSelectionView->setWindowTitle(tr(QString("%1: Channel Selection Window").arg(sRTMSAWName).toUtf8()));

        connect(m_pChannelInfoModel.get(), &ChannelInfoModel::channelsMappedToLayout,
                this, [this](const std::vector<std::string>& names) {
                    m_pChannelSelection->set_mapped_channels(names);
                });

        m_pChannelInfoModel->setLayout(m_pChannelSelection->layout_map());

        //Init control widgets
        QList<QWidget*> lControlWidgets;


        // The control widgets may outlive this widget in the quick control view
        const QPointer<RealTimeMultiSampleArrayWidget> self(this);

        viz::RtRawBrowser::Callbacks browserCallbacks;
        browserCallbacks.channel_marking_changed = [self]() {
            if (self) {
                self->m_pChannelSelection->update_bad_channels();
            }
        };

        // Quick control scaling
        auto pScaling = std::make_shared<viz::ScalingPanel>(m_pFiffInfo->get_channel_types());
        pScaling->set_callback([self](const std::map<int, float>& scaleMap) {
            if (self) {
                self->m_pRawBrowser->set_scale_map(scaleMap);
            }
        });
        auto* pScalingView = new PanelWidget(pScaling, QString("MNESCAN/RTMSAW"), this);
        pScalingView->setObjectName("group_tab_View_Scaling");
        lControlWidgets.append(pScalingView);

        m_pRawBrowser->set_scale_map(pScaling->scale_map());

        // Quick control channel data settings
        auto pChannelDataSettings = std::make_shared<viz::RawViewPanel>();
        viz::RawViewPanel::Callbacks viewCallbacks;
        viewCallbacks.signal_color_changed = [self](const viz::Color& color) {
            if (self) {
                self->m_pRawBrowser->set_signal_color(color);
            }
        };
        viewCallbacks.background_color_changed = [self](const viz::Color& color) {
            if (self) {
                self->m_pRawBrowser->set_background_color(color);
            }
        };
        viewCallbacks.zoom_changed = [self](double zoom) {
            if (self) {
                self->m_pRawBrowser->set_zoom(zoom);
            }
        };
        viewCallbacks.window_size_changed = [self](int seconds) {
            if (self) {
                self->m_pRawBrowser->set_window_size(seconds);
            }
        };
        viewCallbacks.time_spacer_changed = [self](int milliseconds) {
            if (self) {
                self->m_pRawBrowser->set_time_spacer(milliseconds);
            }
        };
        viewCallbacks.screenshot_wanted = [self](const std::string& imageType) {
            if (self) {
                self->onMakeScreenshot(QString::fromStdString(imageType));
            }
        };
        pChannelDataSettings->set_callbacks(std::move(viewCallbacks));
        auto* pChannelDataSettingsView = new PanelWidget(pChannelDataSettings, QString("MNESCAN/RTMSAW"), this);
        pChannelDataSettingsView->setObjectName("group_tab_View_General");
        lControlWidgets.append(pChannelDataSettingsView);

        m_pRawBrowser->set_zoom(pChannelDataSettings->zoom());
        m_pRawBrowser->set_window_size(pChannelDataSettings->window_size());
        m_pRawBrowser->set_time_spacer(pChannelDataSettings->time_spacer());
        m_pRawBrowser->set_background_color(pChannelDataSettings->background_color());
        m_pRawBrowser->set_signal_color(pChannelDataSettings->signal_color());

        // Quick control trigger detection settings
        auto triggers = std::make_shared<TriggerDetectionPanel>();
        TriggerDetectionPanel::Callbacks triggerCallbacks;
        triggerCallbacks.trigger_info_changed = [self](const std::map<double, std::string>& colors, bool active,
                                                       const std::string& channel, double threshold) {
            if (self) {
                std::map<double, viz::Color> lineColors;
                for (const auto& [type, color] : colors) {
                    lineColors[type] = toColor(QColor(QString::fromStdString(color.substr(0, 7))));
                }
                self->m_pRawBrowser->set_trigger_info(std::move(lineColors), active, channel, threshold);
            }
        };
        triggerCallbacks.reset_trigger_counter = [self] {
            if (self) {
                self->m_pRawBrowser->reset_trigger_counter();
            }
        };
        triggers->set_callbacks(std::move(triggerCallbacks));
        auto* pTriggerDetectionView = new PanelWidget(triggers, QString("MNESCAN/RTMSAW"), this);
        pTriggerDetectionView->setObjectName("group_tab_View_Triggers");
        lControlWidgets.append(pTriggerDetectionView);

        browserCallbacks.triggers_detected = [triggers](int total, const std::map<int, std::vector<std::pair<int, double>>>& detected) {
            triggers->set_detected_triggers(total, detected);
        };
        m_pRawBrowser->set_callbacks(std::move(browserCallbacks));

        if (m_pFiffInfo) {
            triggers->init(*m_pFiffInfo);
        }

        emit displayControlWidgetsChanged(lControlWidgets, sRTMSAWName);

        //Initialized
        m_bDisplayWidgetsInitialized = true;
    }
}

//=============================================================================================================

void RealTimeMultiSampleArrayWidget::showSensorSelectionWidget()
{
    if (m_pChannelSelectionView->isActiveWindow()) {
        m_pChannelSelectionView->hide();
    } else {
        m_pChannelSelectionView->activateWindow();
        m_pChannelSelectionView->show();
    }
}

//=============================================================================================================

void RealTimeMultiSampleArrayWidget::onMakeScreenshot(const QString& imageType)
{
    // Create file name
    QString sDate = QDate::currentDate().toString("yyyy_MM_dd");
    QString sTime = QTime::currentTime().toString("hh_mm_ss");

    if (!QDir("./Screenshots").exists()) {
        QDir().mkdir("./Screenshots");
    }

    //
    // Only PNG and SVG can be written; any other value would leave the file
    // name empty and be passed on to the view regardless.
    //
    QString sSuffix;
    if (imageType.contains("SVG")) {
        sSuffix = "svg";
    } else if (imageType.contains("PNG")) {
        sSuffix = "png";
    } else {
        mne::Log::warning("[RealTimeMultiSampleArrayWidget::onMakeScreenshot] Unsupported image type {} - no screenshot was taken.", imageType.toStdString());
        return;
    }

    if (!m_pRawBrowser || m_pChannelDataView.isNull()) {
        mne::Log::warning("[RealTimeMultiSampleArrayWidget::onMakeScreenshot] No data view - no screenshot was taken.");
        return;
    }

    // The traces as the view shows them, drawn at the size of their area
    const viz::Rect traces = m_pRawBrowser->client().trace_rect();
    const int width = std::max(static_cast<int>(traces.width), 1);
    const int height = std::max(static_cast<int>(traces.height), 1);
    const QtTextMetrics metrics(m_pChannelDataView->font());
    const viz::DisplayList figure = m_pRawBrowser->figure(width, height, metrics);
    const QString fileName = QString("./Screenshots/%1-%2-DataView.%3").arg(sDate, sTime, sSuffix);

    if (sSuffix == "svg") {
        viz::SvgOptions options;
        options.metrics = &metrics;
        if (const mne::Expected<void> written = viz::write_svg(figure, fileName.toStdString(), options); !written) {
            mne::Log::warning("[RealTimeMultiSampleArrayWidget::onMakeScreenshot] Could not write {}.", fileName.toStdString());
        }
        return;
    }

    QImage image(width, height, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    {
        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        paintScene(painter, figure, m_pChannelDataView->font());
    }
    image.save(fileName);
}

//=============================================================================================================

void RealTimeMultiSampleArrayWidget::onHideBadChannels()
{
    m_pRawBrowser->set_hide_bad_channels(!m_pRawBrowser->bad_channels_hidden());

    if (m_pActionHideBad->toolTip() == "Show all bad channels") {
        m_pActionHideBad->setIcon(QIcon(":/images/hideBad.png"));
        m_pActionHideBad->setToolTip("Hide all bad channels");
        m_pActionHideBad->setStatusTip(tr("Hide all bad channels"));
    } else {
        m_pActionHideBad->setIcon(QIcon(":/images/showBad.png"));
        m_pActionHideBad->setToolTip("Show all bad channels");
        m_pActionHideBad->setStatusTip(tr("Show all bad channels"));
    }
}

//=============================================================================================================

void RealTimeMultiSampleArrayWidget::updateViewport()
{
    if (m_pChannelDataView) {
        m_pChannelDataView->update();
    }
}
