//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     averaging.cpp
 * @author   Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.3
 * @date     May, 2020
 * @brief    Averaging class defintion.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include "averaging.h"

#include <anShared/Management/communicator.h>
#include <anShared/Management/analyzedata.h>
#include <anShared/Model/fiffrawviewmodel.h>
#include <anShared/Model/eventmodel.h>
#include <anShared/Model/averagingdatamodel.h>
#include <mne/viz/backends/qt/viewers/helpers/channelinfomodel.h>
#include <mne/viz/backends/qt/viewers/helpers/evokedsetmodel.h>
#include <mne/viz/panels/averaging_panel.h>
#include <mne/viz/backends/qt/kit/panelwidget.h>
#include <mne/viz/backends/qt/kit/sceneviewport.h>
#include <mne/viz/backends/qt/qtconversions.h>
#include <mne/viz/panels/average_layout_panel.h>
#include <mne/viz/panels/average_selection_panel.h>
#include <mne/viz/panels/butterfly_panel.h>
#include <mne/viz/figures/svg_renderer.h>
#include <mne/viz/panels/modality_selection_panel.h>
#include <mne/viz/panels/raw_view_panel.h>
#include <mne/viz/backends/qt/viewers/helpers/selectionitem.h>
#include <mne/dsp/filterkernel.h>
#include <mne/dsp/rt/rt_filter.h>
#include <mne/mne/mne_epoch_data_list.h>
#include <mne/fiff/fiff_evoked_set.h>
#include <mne/fiff/fiff_evoked.h>
#include <mne/fiff/fiff_info.h>
#include <events/eventmanager.h>
#include <mne/base/thread_pool.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QDebug>
#include <QTabWidget>
#include <QPointer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace AVERAGINGPLUGIN;
using namespace mne::analyze;
using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Averaging::Averaging()
: m_pFiffRawModel(nullptr)
, m_pTriggerList(nullptr)
, m_pFiffInfo(nullptr)
, m_pCommu(nullptr)
, m_fBaselineFromS(0)
, m_fBaselineToS(0)
, m_fPreStim(0)
, m_fPostStim(0)
, m_fTriggerThreshold(0.5)
, m_bBaseline(0)
, m_bRejection(0)
, m_bLoaded(0)
, m_bPerformFiltering(false)
, m_bAutoRecompute(false)
, m_bSavingAverage(false)
{
    m_pEvokedModel = std::make_shared<mne::viz::qt::EvokedSetModel>();
}

//=============================================================================================================

Averaging::~Averaging()
{
    if (m_Future.valid()) {
        m_Future.wait();
    }
}

//=============================================================================================================

QSharedPointer<AbstractPlugin> Averaging::clone() const
{
    return QSharedPointer<AbstractPlugin>(new Averaging);
}

//=============================================================================================================

void Averaging::init()
{
    m_pCommu = new Communicator(this);
}

//=============================================================================================================

void Averaging::unload()
{
}

//=============================================================================================================

QString Averaging::getName() const
{
    return "Averaging";
}

//=============================================================================================================

QMenu* Averaging::getMenu()
{
    return nullptr;
}

//=============================================================================================================

QWidget* Averaging::getView()
{
    auto pAveragingViewWidget = std::make_unique<QWidget>();
    QTabWidget* pTabView = new QTabWidget(pAveragingViewWidget.get());
    QVBoxLayout* pAveragingViewLayout = new QVBoxLayout(pAveragingViewWidget.get());

    m_pButterfly = std::make_shared<mne::viz::ButterflyPanel>();
    m_pButterflyView = new mne::viz::qt::PanelWidget(m_pButterfly, "", pTabView);
    m_pAverageLayout = std::make_shared<mne::viz::AverageLayoutPanel>();
    m_pAverageLayoutView = new mne::viz::qt::PanelWidget(m_pAverageLayout, "", pTabView);

    connect(this, &Averaging::showSelectedChannels,
            this, [this](const std::vector<int>& rows) {
                m_pButterfly->set_selected_channels(rows);
            });

    connect(this, &Averaging::showAllChannels,
            this, [this]() {
                m_pButterfly->show_all_channels();
            });

    connect(this, &Averaging::channelSelectionManagerChanged,
            this, [this](const QVariant& selectionData) {
                if (const auto* selection = selectionData.value<mne::viz::qt::SelectionItem*>()) {
                    m_pAverageLayout->set_selection(selection->averageChannels());
                }
            });

    m_pButterflyView->setObjectName("butterflyview");
    m_pAverageLayoutView->setObjectName("layoutview");
    pAveragingViewWidget->setObjectName("AvgView");

    pTabView->addTab(m_pButterflyView, "Butterfly View");
    pTabView->addTab(m_pAverageLayoutView, "2D Layout View");

    pAveragingViewLayout->addWidget(pTabView);

    pAveragingViewWidget->setMinimumSize(256, 256);
    pAveragingViewWidget->setFocusPolicy(Qt::TabFocus);
    pAveragingViewWidget->setAttribute(Qt::WA_DeleteOnClose, false);

    return pAveragingViewWidget.release();
}

//=============================================================================================================

QDockWidget* Averaging::getControl()
{
    auto pControl = std::make_unique<QDockWidget>(getName());
    QScrollArea* pWidget = new QScrollArea(pControl.get());

    m_pLayout = new QVBoxLayout(pWidget);
    m_pTabView = new QTabWidget(pWidget);

    //Average Settings View
    m_pAveragingPanel = std::make_shared<mne::viz::AveragingPanel>();
    mne::viz::AveragingPanel::Callbacks callbacks;
    callbacks.num_averages_changed = [this](int value) {
        onChangeNumAverages(value);
    };
    callbacks.baseline_from_changed = [this](int value) {
        onChangeBaselineFrom(value);
    };
    callbacks.baseline_to_changed = [this](int value) {
        onChangeBaselineTo(value);
    };
    callbacks.post_stim_changed = [this](int value) {
        onChangePostStim(value);
    };
    callbacks.pre_stim_changed = [this](int value) {
        onChangePreStim(value);
    };
    callbacks.baseline_active_changed = [this](bool active) {
        onChangeBaselineActive(active);
    };
    callbacks.reset = [this] {
        onResetAverage(false);
    };
    callbacks.compute = [this] {
        onComputeButtonClicked(false);
    };
    callbacks.drop_rejected_changed = [this](bool drop) {
        onRejectionChecked(drop);
    };
    callbacks.auto_compute_changed = [this](bool live) {
        setAutoCompute(live);
    };
    m_pAveragingPanel->set_callbacks(std::move(callbacks));
    auto* pAveragingSettingsView = new mne::viz::qt::PanelWidget(m_pAveragingPanel, QString("MNEANALYZE/%1").arg(this->getName()), m_pTabView);

    pAveragingSettingsView->setProcessingMode(mne::viz::qt::AbstractView::ProcessingMode::Offline);
    pAveragingSettingsView->setSizePolicy(QSizePolicy::Expanding,
                                          QSizePolicy::Fixed);

    pWidget->setSizePolicy(QSizePolicy::Expanding,
                           QSizePolicy::Preferred);
    m_pTabView->setSizePolicy(QSizePolicy::Expanding,
                              QSizePolicy::Preferred);

    m_pTabView->addTab(pAveragingSettingsView, "Parameters");

    m_pLayout->addWidget(m_pTabView);
    m_pLayout->addStretch();

    pControl->setWidget(pWidget);
    pControl->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    pControl->setObjectName("Averaging");
    pControl->setSizePolicy(QSizePolicy(QSizePolicy::Expanding,
                                        QSizePolicy::Preferred));
    return pControl.release();
}

//=============================================================================================================

void Averaging::handleEvent(QSharedPointer<Event> e)
{
    switch (e->getType()) {
        case EVENT_TYPE::SELECTED_MODEL_CHANGED:
            onModelChanged(e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>());
            break;
        case EVENT_TYPE::FILTER_ACTIVE_CHANGED:
            m_bPerformFiltering = e->getData().toBool();
            break;
        case EVENT_TYPE::FILTER_DESIGN_CHANGED:
            m_filterKernel = e->getData().value<FilterKernel>();
            break;
        case EVENT_TYPE::EVENTS_UPDATED:
            if (m_bAutoRecompute) {
                computeAverage();
            }
            break;
        case EVENT_TYPE::CHANNEL_SELECTION_ITEMS:
            setChannelSelection(e->getData());
            break;
        case EVENT_TYPE::SCALING_MAP_CHANGED:
            setScalingMap(e->getData());
            break;
        case EVENT_TYPE::VIEW_SETTINGS_CHANGED:
            setViewSettings(e->getData().value<mne::analyze::ViewParameters>());
            break;
        case EVENT_TYPE::MODEL_REMOVED:
            onModelRemoved(e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>());
            break;
        default:
            Log::warning("[Averaging::handleEvent] Received an Event that is not handled by switch cases.");
    }
}

//=============================================================================================================

QVector<EVENT_TYPE> Averaging::getEventSubscriptions(void) const
{
    QVector<EVENT_TYPE> temp;
    temp.push_back(SELECTED_MODEL_CHANGED);
    temp.push_back(FILTER_ACTIVE_CHANGED);
    temp.push_back(FILTER_DESIGN_CHANGED);
    temp.push_back(EVENTS_UPDATED);
    temp.push_back(CHANNEL_SELECTION_ITEMS);
    temp.push_back(SCALING_MAP_CHANGED);
    temp.push_back(VIEW_SETTINGS_CHANGED);
    temp.push_back(MODEL_REMOVED);

    return temp;
}

//=============================================================================================================

void Averaging::onModelChanged(QSharedPointer<mne::analyze::AbstractModel> pNewModel)
{
    if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_FIFFRAW_MODEL) {
        if (m_pFiffRawModel) {
            if (m_pFiffRawModel == pNewModel) {
                Log::info("[Averaging::onModelChanged] New model is the same as old model");
                return;
            }
        }
        auto pModel = qSharedPointerCast<FiffRawViewModel>(pNewModel);
        if (auto info = pModel->getFiffInfo()) {
            m_pFiffRawModel = pModel;
            loadFullGui(info);
        }
    } else if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_AVERAGING_MODEL) {
        loadFullGui(qSharedPointerCast<AveragingDataModel>(pNewModel)->getFiffInfo());
        onNewAveragingModel(qSharedPointerCast<AveragingDataModel>(pNewModel));
    }
}

//=============================================================================================================

void Averaging::onChangeNumAverages(qint32 numAve)
{
    Q_UNUSED(numAve)
}

//=============================================================================================================

void Averaging::onChangeBaselineFrom(qint32 fromMS)
{
    QMutexLocker lock(&m_ParameterMutex);
    m_fBaselineFromS = static_cast<float>(fromMS) / 1000.f;
}

//=============================================================================================================

void Averaging::onChangeBaselineTo(qint32 toMS)
{
    QMutexLocker lock(&m_ParameterMutex);
    m_fBaselineToS = static_cast<float>(toMS) / 1000.f;
}

//=============================================================================================================

void Averaging::onChangePreStim(qint32 mseconds)
{
    QMutexLocker lock(&m_ParameterMutex);
    m_fPreStim = -(static_cast<float>(mseconds) / 1000);
}

//=============================================================================================================

void Averaging::onChangePostStim(qint32 mseconds)
{
    QMutexLocker lock(&m_ParameterMutex);
    m_fPostStim = (static_cast<float>(mseconds) / 1000);
}

//=============================================================================================================

void Averaging::onChangeBaselineActive(bool state)
{
    QMutexLocker lock(&m_ParameterMutex);
    m_bBaseline = state;
}

//=============================================================================================================

void Averaging::onResetAverage(bool state)
{
    Q_UNUSED(state)
}

//=============================================================================================================

void Averaging::onComputeButtonClicked(bool bChecked)
{
    Q_UNUSED(bChecked);
    m_bSavingAverage = true;
    computeAverage();
}

//=============================================================================================================

void Averaging::computeAverage()
{
    if (!m_pFiffRawModel || (m_pFiffRawModel->getEventModel()->rowCount() < 2)) {
        //qWarning() << "No model loaded. Cannot calculate average.";
        return;
    }

    if (m_Future.valid()) {
        // qWarning() << "Averaging computation already taking place.";
        return;
        //m_Future.wait();
    }

    triggerLoadingStart("Calculating average...");

    m_Future = mne::ThreadPool::global().submit([this, pThis = QPointer<Averaging>(this)] {
        std::shared_ptr<mne::FiffEvokedSet> pEvokedSet = this->averageCalculation(*this->m_pFiffRawModel->getFiffIO()->raw.front().get(),
                                                                                  m_pFiffRawModel->getEventModel()->getEventMatrix(),
                                                                                  m_filterKernel,
                                                                                  *m_pFiffRawModel->getFiffInfo());
        if (pThis) {
            QMetaObject::invokeMethod(pThis, &Averaging::createNewAverage, Qt::QueuedConnection);
        }
        return pEvokedSet;
    });
}

//=============================================================================================================

std::shared_ptr<mne::FiffEvokedSet> Averaging::averageCalculation(const mne::FiffRawData& FiffRaw,
                                                                  MatrixXi matEvents,
                                                                  mne::FilterKernel filterKernel,
                                                                  mne::FiffInfo fiffInfo)
{
    std::map<std::string, double> mapReject;
    mapReject.emplace("eog", 300e-06);

    if (matEvents.rows() < 2) {
        return nullptr;
    }

    // One evoked response per trigger code of the selected events, like mne.Epochs per event_id
    QList<int> eventCodes;
    for (Eigen::Index i = 0; i < matEvents.rows(); ++i) {
        if (matEvents(i, 2) != 0 && !eventCodes.contains(matEvents(i, 2)))
            eventCodes.append(matEvents(i, 2));
    }
    std::sort(eventCodes.begin(), eventCodes.end());

    std::shared_ptr<mne::FiffEvokedSet> pFiffEvokedSet = std::make_shared<mne::FiffEvokedSet>();
    pFiffEvokedSet->info = fiffInfo;

    QMutexLocker lock(&m_ParameterMutex);
    for (const int eventCode : eventCodes) {
        mne::FiffEvoked evoked = m_bPerformFiltering
            ? mne::computeFilteredAverage(FiffRaw, matEvents, m_fPreStim, m_fPostStim, eventCode, m_bBaseline,
                                          m_fBaselineFromS, m_fBaselineToS, mapReject, filterKernel)
            : MNEEpochDataList::computeAverage(FiffRaw, matEvents, m_fPreStim, m_fPostStim, eventCode, m_bBaseline,
                                               m_fBaselineFromS, m_fBaselineToS, mapReject);
        if (evoked.empty())
            continue;
        evoked.comment = QString::number(eventCode).toStdString();
        if (m_bBaseline) {
            evoked.baseline.first = m_fBaselineFromS;
            evoked.baseline.second = m_fBaselineToS;
        }
        pFiffEvokedSet->evoked.push_back(evoked);
    }

    if (pFiffEvokedSet->evoked.empty())
        return nullptr;
    return pFiffEvokedSet;
}

//=============================================================================================================

void Averaging::createNewAverage()
{
    std::shared_ptr<mne::FiffEvokedSet> pEvokedSet = m_Future.get();

    if (pEvokedSet) {
        if (m_bSavingAverage) {
            QSharedPointer<mne::analyze::AveragingDataModel> pNewAvgModel = QSharedPointer<mne::analyze::AveragingDataModel>(new mne::analyze::AveragingDataModel(pEvokedSet));

            m_pAnalyzeData->addModel<mne::analyze::AveragingDataModel>(pNewAvgModel,
                                                                       "Average - " + QDateTime::currentDateTime().toString());
        } else if (m_bAutoRecompute) {
            m_pEvokedModel->setEvokedSet(pEvokedSet);
            updateEvokedSetModel();
        }
    } else {
        Log::info("[Averaging::createNewAverage] Unable to compute average.");
    }

    m_bSavingAverage = false;
    triggerLoadingEnd("Calculating average...");
}

//=============================================================================================================

void Averaging::loadFullGui(std::shared_ptr<mne::FiffInfo> pInfo)
{
    m_pFiffInfo = pInfo;
    m_pAverageLayout->set_info(m_pFiffInfo);
    m_pButterfly->set_info(m_pFiffInfo);

    if (m_bLoaded) {
        return;
    }

    //Init Models

    connect(m_pEvokedModel.get(), &mne::viz::qt::EvokedSetModel::dataChanged,
            this, [this]() {
                m_pAverageLayout->set_evoked(m_pEvokedModel->evokedAverages());
                m_pButterfly->set_evoked(m_pEvokedModel->evokedAverages(), m_pEvokedModel->butterflyTiming());
            });
    m_pAverageLayout->set_evoked(m_pEvokedModel->evokedAverages());

    // The panels may outlive the plugin with the tab view
    const QPointer<Averaging> self(this);

    //Modality selection
    auto pModalitySelection = std::make_shared<mne::viz::ModalitySelectionPanel>(m_pFiffInfo->chs);
    pModalitySelection->set_callback([self](const std::map<std::string, bool>& modalities) {
        if (self) {
            self->m_pButterfly->set_modality_map(modalities);
        }
    });
    auto* pModalitySelectionView = new mne::viz::qt::PanelWidget(pModalitySelection, QString("MNEANALYZE/AVERAGING"), m_pTabView);
    pModalitySelectionView->setObjectName("group_tab_View_Modalities");

    m_pButterfly->set_modality_map(pModalitySelection->modality_map());

    // The colours and activations of the averages in the types of the evoked set model
    using AverageColors = decltype(m_pEvokedModel->getAverageColor());
    using AverageActivation = decltype(m_pEvokedModel->getAverageActivation());
    const auto toModelColors = [](const std::map<std::string, mne::viz::Color>& colors) {
        return std::make_shared<AverageColors::element_type>(mne::viz::qt::toQColors(colors));
    };
    const auto toModelActivation = [](const std::map<std::string, bool>& activation) {
        return std::make_shared<AverageActivation::element_type>(activation);
    };
    const auto setViewColors = [this](const AverageColors& colors) {
        const auto viewColors = colors ? mne::viz::qt::toColors(*colors) : std::map<std::string, mne::viz::Color>{};
        m_pAverageLayout->set_average_colors(viewColors);
        m_pButterfly->set_average_colors(viewColors);
    };
    const auto setViewActivation = [this](const AverageActivation& activation) {
        const auto viewActivation = activation ? *activation : std::map<std::string, bool>{};
        m_pAverageLayout->set_average_activation(viewActivation);
        m_pButterfly->set_average_activation(viewActivation);
    };

    // Quick control average selection
    // Never shown: it only holds the average selection, so the plugin keeps it
    m_pAverageSelection = std::make_shared<mne::viz::AverageSelectionPanel>();
    mne::viz::AverageSelectionPanel::Callbacks selectionCallbacks;
    selectionCallbacks.colors_changed = [toModelColors, setViewColors](const std::map<std::string, mne::viz::Color>& colors) {
        setViewColors(toModelColors(colors));
    };
    selectionCallbacks.activation_changed = [toModelActivation, setViewActivation](const std::map<std::string, bool>& activation) {
        setViewActivation(toModelActivation(activation));
    };
    m_pAverageSelection->set_callbacks(std::move(selectionCallbacks));
    m_pAverageSelectionView = std::make_unique<mne::viz::qt::PanelWidget>(m_pAverageSelection, QString("MNEANALYZE/AVERAGING"));
    m_pAverageSelectionView->setObjectName("group_tab_View_Selection");

    connect(m_pEvokedModel.get(), &mne::viz::qt::EvokedSetModel::newAverageActivationMap,
            this, [this](const AverageActivation& activation) {
                m_pAverageSelection->set_average_activation(activation ? *activation : std::map<std::string, bool>{});
            });
    connect(m_pEvokedModel.get(), &mne::viz::qt::EvokedSetModel::newAverageColorMap,
            this, [this](const AverageColors& colors) {
                m_pAverageSelection->set_average_colors(colors ? mne::viz::qt::toColors(*colors) : std::map<std::string, mne::viz::Color>{});
            });

    connect(m_pEvokedModel.get(), &mne::viz::qt::EvokedSetModel::newAverageColorMap, this, setViewColors);
    connect(m_pEvokedModel.get(), &mne::viz::qt::EvokedSetModel::newAverageActivationMap, this, setViewActivation);

    const auto averageColors = toModelColors(m_pAverageSelection->average_colors());
    const auto averageActivation = toModelActivation(m_pAverageSelection->average_activation());
    m_pEvokedModel->setAverageActivation(averageActivation);
    m_pEvokedModel->setAverageColor(averageColors);

    setViewActivation(averageActivation);
    setViewColors(averageColors);

    //Data customization:
    // Never shown: it only provides the view settings, so the plugin keeps it
    m_pChannelDataSettings = std::make_shared<mne::viz::RawViewPanel>(std::vector<std::string>{"screenshot", "backgroundColor"});
    mne::viz::RawViewPanel::Callbacks viewCallbacks;
    viewCallbacks.background_color_changed = [this](const mne::viz::Color& color) {
        m_pAverageLayoutView->figureViewport()->setBackgroundColor(mne::viz::qt::toQColor(color));
        m_pButterflyView->figureViewport()->setBackgroundColor(mne::viz::qt::toQColor(color));
        m_pButterfly->butterfly().set_background(color);
    };
    viewCallbacks.screenshot_wanted = [this](const std::string& imageType) {
        onMakeScreenshot(QString::fromStdString(imageType));
    };
    m_pChannelDataSettings->set_callbacks(std::move(viewCallbacks));
    m_pChannelDataSettingsView = std::make_unique<mne::viz::qt::PanelWidget>(m_pChannelDataSettings, QString("MNESCAN/RTESW"));
    m_pChannelDataSettingsView->setObjectName("group_tab_View_General");

    m_pAverageLayoutView->figureViewport()->setBackgroundColor(mne::viz::qt::toQColor(m_pChannelDataSettings->background_color()));
    m_pButterflyView->figureViewport()->setBackgroundColor(mne::viz::qt::toQColor(m_pChannelDataSettings->background_color()));
    m_pButterfly->butterfly().set_background(m_pChannelDataSettings->background_color());

    m_pTabView->addTab(pModalitySelectionView, "Modality");

    //Update saved params
    m_fBaselineFromS = static_cast<float>(m_pAveragingPanel->baseline_from()) / 1000.f;
    m_fBaselineToS = static_cast<float>(m_pAveragingPanel->baseline_to()) / 1000.f;

    m_fPreStim = -(static_cast<float>(m_pAveragingPanel->pre_stim()) / 1000.f);
    m_fPostStim = static_cast<float>(m_pAveragingPanel->post_stim()) / 1000.f;

    m_bAutoRecompute = m_pAveragingPanel->auto_compute();
    // The panel restores the baseline correction without reporting it
    m_bBaseline = m_pAveragingPanel->baseline_correction();

    m_bLoaded = true;
}

//=============================================================================================================

void Averaging::onRejectionChecked(bool bState)
{
    m_bRejection = bState;
}

//=============================================================================================================

void Averaging::onMakeScreenshot(const QString& imageType)
{
    // Create file name
    QString sDate = QDate::currentDate().toString("yyyy_MM_dd");
    QString sTime = QTime::currentTime().toString("hh_mm_ss");

    if (!QDir("./Screenshots").exists()) {
        QDir().mkdir("./Screenshots");
    }

    QString fileName;

    if (imageType.contains("SVG")) {
        fileName = QString("./Screenshots/%1-%2-ButterflyScreenshot.svg").arg(sDate).arg(sTime);
    } else if (imageType.contains("PNG")) {
        fileName = QString("./Screenshots/%1-%2-ButterflyScreenshot.png").arg(sDate).arg(sTime);
    }

    mne::viz::qt::SceneViewport* viewport = m_pButterflyView->figureViewport();
    if (fileName.endsWith(".svg", Qt::CaseInsensitive)) {
        if (const auto written = mne::viz::write_svg(viewport->picture(viewport->size()), fileName.toStdU16String()); !written) {
            mne::Log::warning("{}", written.error().what());
        }
    } else if (fileName.endsWith(".png", Qt::CaseInsensitive)) {
        viewport->grab().save(fileName);
    }
}

//=============================================================================================================

void Averaging::setChannelSelection(const QVariant& data)
{
    if (std::ranges::contains(data.value<mne::viz::qt::SelectionItem*>()->m_sViewsToApply, "layoutview")) {
        emit channelSelectionManagerChanged(data);
    }
    if (std::ranges::contains(data.value<mne::viz::qt::SelectionItem*>()->m_sViewsToApply, "butterflyview")) {
        if (data.value<mne::viz::qt::SelectionItem*>()->m_bShowAll) {
            emit showAllChannels();
        } else {
            emit showSelectedChannels(data.value<mne::viz::qt::SelectionItem*>()->m_iChannelNumber);
        }
    }
}

//=============================================================================================================

void Averaging::setScalingMap(const QVariant& data)
{
    if (!m_bLoaded) {
        return;
    }

    if (std::ranges::contains(data.value<mne::analyze::ScalingParameters>().m_sViewsToApply, "layoutview")) {
        m_pAverageLayout->set_scale_map(data.value<mne::analyze::ScalingParameters>().m_mScalingMap);
    }
    if (std::ranges::contains(data.value<mne::analyze::ScalingParameters>().m_sViewsToApply, "butterflyview")) {
        m_pButterfly->set_scale_map(data.value<mne::analyze::ScalingParameters>().m_mScalingMap);
    }
}

//=============================================================================================================

void Averaging::setViewSettings(mne::analyze::ViewParameters viewParams)
{
    if (std::ranges::contains(viewParams.m_sViewsToApply, "layoutview")) {
        if (viewParams.m_sSettingsToApply == mne::analyze::ViewParameters::all || viewParams.m_sSettingsToApply == mne::analyze::ViewParameters::background) {
            m_pAverageLayoutView->figureViewport()->setBackgroundColor(viewParams.m_colorBackground);
        }
    }

    if (std::ranges::contains(viewParams.m_sViewsToApply, "butterflyview")) {
        if (viewParams.m_sSettingsToApply == mne::analyze::ViewParameters::all || viewParams.m_sSettingsToApply == mne::analyze::ViewParameters::background) {
            m_pButterflyView->figureViewport()->setBackgroundColor(viewParams.m_colorBackground);
            m_pButterfly->butterfly().set_background(mne::viz::qt::toColor(viewParams.m_colorBackground));
        }
        if (viewParams.m_sSettingsToApply == mne::analyze::ViewParameters::all || viewParams.m_sSettingsToApply == mne::analyze::ViewParameters::signal) {
            m_pButterfly->set_single_average_color(mne::viz::qt::toColor(viewParams.m_colorSignal));
        }
    }
}

//=============================================================================================================

void Averaging::onNewAveragingModel(QSharedPointer<mne::analyze::AveragingDataModel> pAveragingModel)
{
    m_pEvokedModel->setEvokedSet(pAveragingModel->data(QModelIndex()).value<std::shared_ptr<mne::FiffEvokedSet>>());

    updateEvokedSetModel();
}

//=============================================================================================================

void Averaging::triggerLoadingStart(QString sMessage)
{
    m_pCommu->publishEvent(LOADING_START, QVariant::fromValue(sMessage));
}

//=============================================================================================================

void Averaging::triggerLoadingEnd(QString sMessage)
{
    m_pCommu->publishEvent(LOADING_END, QVariant::fromValue(sMessage));
}

//=============================================================================================================

void Averaging::onModelRemoved(QSharedPointer<mne::analyze::AbstractModel> pRemovedModel)
{
    //Butterfly view
    if (pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_AVERAGING_MODEL) {
        if (m_pEvokedModel && m_pEvokedModel->getEvokedSet().get() == qSharedPointerCast<AveragingDataModel>(pRemovedModel)->getEvokedSet().get()) {
            m_pButterfly->clear_evoked();
            m_pAverageLayout->clear_evoked();
        }
    }
}

//=============================================================================================================

void Averaging::setAutoCompute(bool bShouldAutoCompute)
{
    m_bAutoRecompute = bShouldAutoCompute;
}

//=============================================================================================================

void Averaging::updateEvokedSetModel()
{
    m_pButterfly->show_all_channels();
    m_pButterfly->set_evoked(m_pEvokedModel->evokedAverages(), m_pEvokedModel->butterflyTiming());
    m_pAverageLayout->set_evoked(m_pEvokedModel->evokedAverages());
}

//=============================================================================================================

QString Averaging::getBuildInfo()
{
    return QString(AVERAGINGPLUGIN::buildDateTime()) + QString(" - ") + QString(AVERAGINGPLUGIN::buildHash());
}
