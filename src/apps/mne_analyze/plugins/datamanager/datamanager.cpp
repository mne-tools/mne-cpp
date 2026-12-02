//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     datamanager.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Simon Heinke <Simon.Heinke@tu-ilmenau.de>
 * @since    0.1.0
 * @date     August, 2018
 * @brief    Definition of the DataManager class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "datamanager.h"

#include <mne/base/log.h>
#include <mne/viz/backends/qt/kit/panelwidget.h>
#include <mne/viz/backends/qt/viewers/helpers/bids_view_model.h>
#include <mne/viz/panels/bids_panel.h>
#include <anShared/Management/analyzedata.h>
#include <anShared/Management/communicator.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QListWidgetItem>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace DATAMANAGERPLUGIN;
using namespace mne::analyze;
using mne::viz::BIDSPanel;
using mne::viz::qt::BIDSViewModel;
using mne::viz::qt::PanelWidget;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DataManager::DataManager()
{
    m_iOrder = -10;
}

//=============================================================================================================

DataManager::~DataManager()
{
}

//=============================================================================================================

QSharedPointer<AbstractPlugin> DataManager::clone() const
{
    QSharedPointer<DataManager> pDataManagerClone = QSharedPointer<DataManager>::create();
    return pDataManagerClone;
}

//=============================================================================================================

void DataManager::init()
{
    m_pCommu = new Communicator(this);
}

//=============================================================================================================

void DataManager::unload()
{
}

//=============================================================================================================

QString DataManager::getName() const
{
    return "Data";
}

//=============================================================================================================

QMenu* DataManager::getMenu()
{
    return nullptr;
}

//=============================================================================================================

QDockWidget* DataManager::getControl()
{
    auto pControlDock = std::make_unique<QDockWidget>(getName());
    m_pModel = qobject_cast<BIDSViewModel*>(m_pAnalyzeData->getDataModel());
    m_pPanel = std::make_shared<BIDSPanel>();

    // The panel reports node ids of the model's BIDSTree; the model applies the edits
    BIDSPanel::Callbacks callbacks;
    callbacks.selection_changed = [this](int node) {
        onNodeSelected(node);
    };
    callbacks.add_subject = [this](const std::string& name) {
        if (m_pModel) {
            m_pModel->addSubject(QString::fromStdString(name));
        }
    };
    callbacks.add_session = [this](int subject, const std::string& name) {
        if (m_pModel) {
            m_pModel->addSessionToSubject(indexOf(subject), QString::fromStdString(name));
        }
    };
    callbacks.rename = [this](int node, const std::string& name) {
        if (m_pModel) {
            m_pModel->setData(indexOf(node), QString::fromStdString(name), Qt::DisplayRole);
        }
    };
    callbacks.move_session = [this](int session, int subject) {
        if (m_pModel) {
            m_pModel->moveSessionToSubject(indexOf(subject), indexOf(session));
        }
    };
    callbacks.move_data = [this](int item, int session) {
        if (m_pModel) {
            m_pModel->moveDataToSession(indexOf(session), indexOf(item));
        }
    };
    callbacks.remove = [this](int node) {
        m_pAnalyzeData->removeModel(indexOf(node));
    };
    m_pPanel->set_callbacks(std::move(callbacks));

    auto* pDataManagerView = new PanelWidget(m_pPanel, QString(), pControlDock.get());
    if (m_pModel) {
        m_pPanel->set_bids_tree(m_pModel->tree());
        const auto refresh = [this]() {
            if (m_pModel) {
                m_pPanel->set_bids_tree(m_pModel->tree());
            }
        };
        connect(m_pModel, &QAbstractItemModel::modelReset, pDataManagerView, refresh);
        connect(m_pModel, &QAbstractItemModel::rowsInserted, pDataManagerView, refresh);
        connect(m_pModel, &QAbstractItemModel::rowsRemoved, pDataManagerView, refresh);
        // After the model renamed its tree node
        connect(m_pModel, &QAbstractItemModel::dataChanged, pDataManagerView, refresh);
        // New items are selected, as if the user picked them
        connect(m_pModel, &BIDSViewModel::newItemIndex, pDataManagerView, [this](const QModelIndex& index) {
            const QVariant node = index.data(BIDS_ITEM_NODE);
            if (m_pModel && node.isValid()) {
                m_pPanel->set_bids_tree(m_pModel->tree());
                m_pPanel->select(node.toInt());
                onNodeSelected(node.toInt());
            }
        });
    }

    pControlDock->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    pControlDock->setWidget(pDataManagerView);
    pControlDock->setObjectName(getName());

    return pControlDock.release();
}

//=============================================================================================================

QWidget* DataManager::getView()
{
    return nullptr;
}

//=============================================================================================================

void DataManager::handleEvent(QSharedPointer<Event> e)
{
    // This plugin subscribes to no events, so anything arriving here is
    // unexpected. A switch with only a default label is what MSVC reports as
    // C4065, so warn directly instead.
    mne::Log::warning("[DataManager::handleEvent] received an Event that is not handled: {}", static_cast<int>(e->getType()));
}

//=============================================================================================================

QVector<EVENT_TYPE> DataManager::getEventSubscriptions(void) const
{
    QVector<EVENT_TYPE> temp;

    return temp;
}

//=============================================================================================================

QModelIndex DataManager::indexOf(int node) const
{
    if (!m_pModel || !m_pModel->tree().contains(node)) {
        return QModelIndex();
    }
    QModelIndex index;
    for (const int row : m_pModel->tree().path(node)) {
        index = m_pModel->index(row, 0, index);
    }
    return index;
}

//=============================================================================================================

void DataManager::onNodeSelected(int node)
{
    const QModelIndex index = indexOf(node);
    if (!index.isValid()) {
        return;
    }
    m_pAnalyzeData->newSelection(index);
    // The item's model sits in its default user role
    if (const QVariant model = index.data(Qt::UserRole + 1); !model.isNull()) {
        m_pCommu->publishEvent(EVENT_TYPE::SELECTED_MODEL_CHANGED, model);
    }
}

//=============================================================================================================

QString DataManager::getBuildInfo()
{
    return QString(DATAMANAGERPLUGIN::buildDateTime()) + QString(" - ") + QString(DATAMANAGERPLUGIN::buildHash());
}
