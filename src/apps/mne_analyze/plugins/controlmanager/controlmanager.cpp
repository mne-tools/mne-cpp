//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     controlmanager.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.5
 * @date     August, 2020
 * @brief    Definition of the ControlManager class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "controlmanager.h"

#include <mne/base/base.h>
#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>
#include <anShared/Management/analyzedata.h>
#include <anShared/Management/communicator.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAction>
#include <QLayout>
#include <QListWidgetItem>
#include <QMenu>
#include <QMessageBox>
#include <QStandardItemModel>
#include <QTimer>
#include <QTreeView>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace CONTROLMANAGERPLUGIN;
using namespace mne::analyze;
using namespace mne::viz;
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ControlManager::ControlManager()
{
}

//=============================================================================================================

ControlManager::~ControlManager()
{
    if (m_pSceneTree) {
        m_pSceneTree->removeListener(m_iSceneTreeListener);
    }
}

//=============================================================================================================

QSharedPointer<AbstractPlugin> ControlManager::clone() const
{
    QSharedPointer<ControlManager> pControlManagerClone = QSharedPointer<ControlManager>::create();
    return pControlManagerClone;
}

//=============================================================================================================

void ControlManager::init()
{
    m_pCommu = new Communicator(this);
}

//=============================================================================================================

void ControlManager::unload()
{
}

//=============================================================================================================

QString ControlManager::getName() const
{
    return "Settings";
}

//=============================================================================================================

QMenu* ControlManager::getMenu()
{
    return nullptr;
}

//=============================================================================================================

QDockWidget* ControlManager::getControl()
{
    auto pControlDock = std::make_unique<QDockWidget>(getName());
    pControlDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    pControlDock->setObjectName(getName());

    QScrollArea* wrappedScrollArea = new QScrollArea(pControlDock.get());
    QVBoxLayout* pLayout = new QVBoxLayout(wrappedScrollArea);
    QTabWidget* pTabWidget = new QTabWidget(wrappedScrollArea);

    const std::vector<std::string> slControlFlags{"Data", "View", "Light"};

    // The panels outlive the plugin when the dock does
    const QPointer<ControlManager> self(this);

    //Scaling
    auto pScaling = std::make_shared<ScalingPanel>();
    pScaling->set_callback([self](const std::map<int, float>& scaleMap) {
        if (self) {
            self->onScalingChanged(scaleMap);
        }
    });
    auto* pScalingWidget = new PanelWidget(pScaling, "MNEANALYZE", wrappedScrollArea);
    pTabWidget->addTab(pScalingWidget, "Scaling");

    m_ScalingParameters.m_mScalingMap = pScaling->scale_map();

    //View Settings
    auto pRawView = std::make_shared<RawViewPanel>();
    RawViewPanel::Callbacks rawViewCallbacks;
    rawViewCallbacks.signal_color_changed = [self](const Color& color) {
        if (self) {
            self->onSignalColorChanged(to_qcolor(color));
        }
    };
    rawViewCallbacks.background_color_changed = [self](const Color& color) {
        if (self) {
            self->onBackgroundColorChanged(to_qcolor(color));
        }
    };
    rawViewCallbacks.zoom_changed = [self](double zoom) {
        if (self) {
            self->onZoomChanged(zoom);
        }
    };
    rawViewCallbacks.window_size_changed = [self](int seconds) {
        if (self) {
            self->onTimeWindowChanged(seconds);
        }
    };
    rawViewCallbacks.time_spacer_changed = [self](int milliseconds) {
        if (self) {
            self->onDistanceTimeSpacerChanged(milliseconds);
        }
    };
    rawViewCallbacks.screenshot_wanted = [self](const std::string& imageType) {
        if (self) {
            self->onMakeScreenshot(QString::fromStdString(imageType));
        }
    };
    pRawView->set_callbacks(std::move(rawViewCallbacks));
    auto* pFiffViewSettings = new PanelWidget(pRawView, "MNEANALYZE", wrappedScrollArea);

    pTabWidget->addTab(pFiffViewSettings, "Controls");

    m_ViewParameters.m_colorSignal = to_qcolor(pRawView->signal_color());
    m_ViewParameters.m_colorBackground = to_qcolor(pRawView->background_color());
    m_ViewParameters.m_dZoomValue = pRawView->zoom();
    m_ViewParameters.m_iTimeWindow = pRawView->window_size();
    m_ViewParameters.m_iTimeSpacers = pRawView->time_spacer();
    m_ViewParameters.m_sImageType = "";

    //View3D Settings
    auto pControl3D = std::make_shared<Control3DPanel>(slControlFlags);
    Control3DPanel::Callbacks control3DCallbacks;
    control3DCallbacks.scene_color_changed = [self](const Color& color) {
        if (self) {
            self->onSceneColorChange(to_qcolor(color));
        }
    };
    control3DCallbacks.rotation_changed = [self](bool on) {
        if (self) {
            self->onRotationChanged(on);
        }
    };
    control3DCallbacks.coord_axis_changed = [self](bool on) {
        if (self) {
            self->onShowCoordAxis(on);
        }
    };
    control3DCallbacks.full_screen_changed = [self](bool on) {
        if (self) {
            self->onShowFullScreen(on);
        }
    };
    control3DCallbacks.light_color_changed = [self](const Color& color) {
        if (self) {
            self->onLightColorChanged(to_qcolor(color));
        }
    };
    control3DCallbacks.light_intensity_changed = [self](double value) {
        if (self) {
            self->onLightIntensityChanged(value);
        }
    };
    control3DCallbacks.screenshot_wanted = [self]() {
        if (self) {
            self->onTakeScreenshotChanged();
        }
    };
    pControl3D->set_callbacks(std::move(control3DCallbacks));
    auto* pControl3DView = new PanelWidget(pControl3D, QString("MNEANALYZE/%1").arg(this->getName()), pTabWidget);
    if (QWidget* pDataContainer = pControl3DView->formPanel()->customWidget(Control3DPanel::data_key)) {
        m_pDataTreeView = createDataTreeView(pDataContainer);
        pDataContainer->layout()->addWidget(m_pDataTreeView);
        if (m_pDataTreeModel) {
            m_pDataTreeView->setModel(m_pDataTreeModel);
        }
    }

    pTabWidget->addTab(pControl3DView, "3D");

    m_pApplyTo = std::make_shared<ApplyToPanel>();
    m_pApplyToView = new PanelWidget(m_pApplyTo, "", wrappedScrollArea);
    pLayout->addWidget(pTabWidget);
    pLayout->addWidget(m_pApplyToView);
    pLayout->addStretch();
    pControlDock->setWidget(wrappedScrollArea);

    return pControlDock.release();
}

//=============================================================================================================

QWidget* ControlManager::getView()
{
    return nullptr;
}

//=============================================================================================================

void ControlManager::handleEvent(QSharedPointer<Event> e)
{
    switch (e->getType()) {
        case EVENT_TYPE::SELECTED_MODEL_CHANGED:
            if (m_pApplyToView && e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>()->getType() != ANSHAREDLIB_BEMDATA_MODEL) {
                onScalingChanged(m_ScalingParameters.m_mScalingMap);
                m_ViewParameters.m_sViewsToApply = selectedViews();
                m_ViewParameters.m_sSettingsToApply = mne::analyze::ViewParameters::ViewSetting::all;
                m_pCommu->publishEvent(EVENT_TYPE::VIEW_SETTINGS_CHANGED, QVariant::fromValue(m_ViewParameters));
            }
            break;

        case EVENT_TYPE::SET_DATA3D_TREE_MODEL:
            init3DGui(e->getData().value<QSharedPointer<BrainSceneTree>>());
            break;
        default:
            mne::Log::warning("[ControlManager::handleEvent] received an Event that is not handled by switch-cases");
            break;
    }
}

//=============================================================================================================

QVector<EVENT_TYPE> ControlManager::getEventSubscriptions(void) const
{
    QVector<EVENT_TYPE> temp;
    temp.push_back(SELECTED_MODEL_CHANGED);
    temp.push_back(SET_DATA3D_TREE_MODEL);

    return temp;
}

//=============================================================================================================

std::vector<std::string> ControlManager::selectedViews() const
{
    return m_pApplyToView && m_pApplyTo ? m_pApplyTo->selected_views() : std::vector<std::string>{};
}

//=============================================================================================================

void ControlManager::onScalingChanged(const std::map<int, float>& scalingMap)
{
    m_ScalingParameters.m_sViewsToApply = selectedViews();

    m_ScalingParameters.m_mScalingMap = scalingMap;

    m_pCommu->publishEvent(EVENT_TYPE::SCALING_MAP_CHANGED, QVariant::fromValue(m_ScalingParameters));
}

//=============================================================================================================

void ControlManager::onSignalColorChanged(const QColor& signalColor)
{
    m_ViewParameters.m_sViewsToApply = selectedViews();
    m_ViewParameters.m_sSettingsToApply = mne::analyze::ViewParameters::ViewSetting::signal;
    m_ViewParameters.m_colorSignal = signalColor;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW_SETTINGS_CHANGED, QVariant::fromValue(m_ViewParameters));
}

//=============================================================================================================

void ControlManager::onBackgroundColorChanged(const QColor& backgroundColor)
{
    m_ViewParameters.m_sViewsToApply = selectedViews();
    m_ViewParameters.m_sSettingsToApply = mne::analyze::ViewParameters::ViewSetting::background;
    m_ViewParameters.m_colorBackground = backgroundColor;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW_SETTINGS_CHANGED, QVariant::fromValue(m_ViewParameters));
}

//=============================================================================================================

void ControlManager::onZoomChanged(double dZoomValue)
{
    m_ViewParameters.m_sViewsToApply = selectedViews();
    m_ViewParameters.m_sSettingsToApply = mne::analyze::ViewParameters::ViewSetting::zoom;
    m_ViewParameters.m_dZoomValue = dZoomValue;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW_SETTINGS_CHANGED, QVariant::fromValue(m_ViewParameters));
}

//=============================================================================================================

void ControlManager::onTimeWindowChanged(int iTimeWindow)
{
    m_ViewParameters.m_sViewsToApply = selectedViews();
    m_ViewParameters.m_sSettingsToApply = mne::analyze::ViewParameters::ViewSetting::window;
    m_ViewParameters.m_iTimeWindow = iTimeWindow;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW_SETTINGS_CHANGED, QVariant::fromValue(m_ViewParameters));
}

//=============================================================================================================

void ControlManager::onDistanceTimeSpacerChanged(int iSpacerDistance)
{
    m_ViewParameters.m_sViewsToApply = selectedViews();
    m_ViewParameters.m_sSettingsToApply = mne::analyze::ViewParameters::ViewSetting::spacer;
    m_ViewParameters.m_iTimeSpacers = iSpacerDistance;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW_SETTINGS_CHANGED, QVariant::fromValue(m_ViewParameters));
}

//=============================================================================================================

void ControlManager::onMakeScreenshot(const QString& imageType)
{
    m_ViewParameters.m_sViewsToApply = selectedViews();
    m_ViewParameters.m_sSettingsToApply = mne::analyze::ViewParameters::ViewSetting::screenshot;
    m_ViewParameters.m_sImageType = imageType;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW_SETTINGS_CHANGED, QVariant::fromValue(m_ViewParameters));
}

//=============================================================================================================

QTreeView* ControlManager::createDataTreeView(QWidget* parent)
{
    auto* pTreeView = new QTreeView(parent);
    pTreeView->setObjectName(QStringLiteral("m_treeView_loadedData"));
    pTreeView->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    pTreeView->setMinimumHeight(250);
    pTreeView->setSelectionMode(QAbstractItemView::SingleSelection);
    pTreeView->setSelectionBehavior(QAbstractItemView::SelectItems);
    pTreeView->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(pTreeView, &QWidget::customContextMenuRequested, pTreeView, [this, pTreeView](const QPoint& pos) {
        auto* pMenu = new QMenu(pTreeView);
        pMenu->setAttribute(Qt::WA_DeleteOnClose);
        connect(pMenu->addAction(tr("Toggle header")), &QAction::triggered, pTreeView, [pTreeView]() {
            pTreeView->setHeaderHidden(!pTreeView->isHeaderHidden());
        });
        const QPersistentModelIndex index = pTreeView->indexAt(pos);
        connect(pMenu->addAction(tr("Remove")), &QAction::triggered, pTreeView, [this, pTreeView, index]() {
            if (index.isValid() && QMessageBox::question(pTreeView, tr("Remove item"), tr("Are you sure you want to delete the item?")) == QMessageBox::Yes && index.isValid()) {
                // Rows of the 3-D scene go through its tree, which the view follows
                const QVariant node = index.data(Qt::UserRole + 1);
                if (node.isValid() && m_pSceneTree) {
                    m_pSceneTree->remove(node.toInt());
                } else {
                    pTreeView->model()->removeRow(index.row(), index.parent());
                }
            }
        });
        pMenu->popup(pTreeView->viewport()->mapToGlobal(pos));
    });
    return pTreeView;
}

//=============================================================================================================

void ControlManager::init3DGui(QSharedPointer<BrainSceneTree> pModel)
{
    if (m_pSceneTree != pModel) {
        if (m_pSceneTree) {
            m_pSceneTree->removeListener(m_iSceneTreeListener);
        }
        m_pSceneTree = pModel;
        if (m_pSceneTree) {
            // Rebuild once per burst of changes, e.g. a group hiding all its sensors
            m_iSceneTreeListener = m_pSceneTree->addListener([this](const BrainSceneTree::Change&) {
                if (!m_bDataTreeRefreshPending) {
                    m_bDataTreeRefreshPending = true;
                    QTimer::singleShot(0, this, [this]() {
                        m_bDataTreeRefreshPending = false;
                        refreshDataTree();
                    });
                }
            });
        }
    }
    if (!m_pDataTreeModel) {
        m_pDataTreeModel = new QStandardItemModel(this);
        connect(m_pDataTreeModel, &QStandardItemModel::itemChanged, this, [this](QStandardItem* item) {
            const QVariant node = item->data(Qt::UserRole + 1);
            if (!m_bSyncingDataTree && m_pSceneTree && node.isValid()) {
                m_pSceneTree->setVisible(node.toInt(), item->checkState() == Qt::Checked);
            }
        });
    }
    if (m_pDataTreeView) {
        m_pDataTreeView->setModel(m_pDataTreeModel);
    }
    refreshDataTree();
}

//=============================================================================================================

void ControlManager::refreshDataTree()
{
    if (!m_pDataTreeModel) {
        return;
    }
    m_bSyncingDataTree = true;
    m_pDataTreeModel->clear();
    m_pDataTreeModel->setHorizontalHeaderLabels({QStringLiteral("Data")});
    if (m_pSceneTree) {
        const std::function<void(QStandardItem*, int)> addChildren = [this, &addChildren](QStandardItem* parent, int id) {
            for (const int child : m_pSceneTree->children(id)) {
                auto* item = new QStandardItem(QString::fromStdString(m_pSceneTree->text(child)));
                item->setEditable(false);
                item->setCheckable(true);
                item->setCheckState(m_pSceneTree->node(child).visible ? Qt::Checked : Qt::Unchecked);
                item->setData(child, Qt::UserRole + 1);
                parent->appendRow(item);
                addChildren(item, child);
            }
        };
        addChildren(m_pDataTreeModel->invisibleRootItem(), -1);
    }
    m_bSyncingDataTree = false;
}

//=============================================================================================================

void ControlManager::onSceneColorChange(const QColor& color)
{
    m_View3DParameters.m_settingsToApply = mne::analyze::View3DParameters::View3DSetting::sceneColor;
    m_View3DParameters.m_sceneColor = color;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW3D_SETTINGS_CHANGED, QVariant::fromValue(m_View3DParameters));
}

//=============================================================================================================

void ControlManager::onRotationChanged(bool bRotationChanged)
{
    m_View3DParameters.m_settingsToApply = mne::analyze::View3DParameters::View3DSetting::rotation;
    m_View3DParameters.m_bToggleRotation = bRotationChanged;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW3D_SETTINGS_CHANGED, QVariant::fromValue(m_View3DParameters));
}

//=============================================================================================================

void ControlManager::onShowCoordAxis(bool bShowCoordAxis)
{
    m_View3DParameters.m_settingsToApply = mne::analyze::View3DParameters::View3DSetting::coordAxis;
    m_View3DParameters.m_bToogleCoordAxis = bShowCoordAxis;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW3D_SETTINGS_CHANGED, QVariant::fromValue(m_View3DParameters));
}

//=============================================================================================================

void ControlManager::onShowFullScreen(bool bShowFullScreen)
{
    m_View3DParameters.m_settingsToApply = mne::analyze::View3DParameters::View3DSetting::fullscreen;
    m_View3DParameters.m_bToggleFullscreen = bShowFullScreen;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW3D_SETTINGS_CHANGED, QVariant::fromValue(m_View3DParameters));
}

//=============================================================================================================

void ControlManager::onLightColorChanged(const QColor& color)
{
    m_View3DParameters.m_settingsToApply = mne::analyze::View3DParameters::View3DSetting::lightColor;
    m_View3DParameters.m_lightColor = color;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW3D_SETTINGS_CHANGED, QVariant::fromValue(m_View3DParameters));
}

//=============================================================================================================

void ControlManager::onLightIntensityChanged(double value)
{
    m_View3DParameters.m_settingsToApply = mne::analyze::View3DParameters::View3DSetting::lightIntensity;
    m_View3DParameters.m_dLightIntensity = value;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW3D_SETTINGS_CHANGED, QVariant::fromValue(m_View3DParameters));
}

//=============================================================================================================

void ControlManager::onTakeScreenshotChanged()
{
    m_View3DParameters.m_settingsToApply = mne::analyze::View3DParameters::View3DSetting::screenshot;

    m_pCommu->publishEvent(EVENT_TYPE::VIEW3D_SETTINGS_CHANGED, QVariant::fromValue(m_View3DParameters));
}

//=============================================================================================================

QString ControlManager::getBuildInfo()
{
    return QString(CONTROLMANAGERPLUGIN::buildDateTime()) + QString(" - ") + QString(CONTROLMANAGERPLUGIN::buildHash());
}
