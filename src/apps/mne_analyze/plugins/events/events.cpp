//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2021-2026 MNE-CPP Authors
 *
 * @file     events.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.0
 * @date     March, 2021
 * @brief    Definition of the Events class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "events.h"

#include <mne/base/base.h>
#include <anShared/Model/fiffrawviewmodel.h>
#include <anShared/Management/communicator.h>
#include <anShared/Management/analyzedata.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace EVENTSPLUGIN;
using namespace mne::analyze;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Events::Events()
{
}

//=============================================================================================================

Events::~Events()
{
}

//=============================================================================================================

QSharedPointer<AbstractPlugin> Events::clone() const
{
    QSharedPointer<Events> pEventsClone(new Events);
    return pEventsClone;
}

//=============================================================================================================

void Events::init()
{
    m_pCommu = QSharedPointer<mne::analyze::Communicator>(new mne::analyze::Communicator(this));
}

//=============================================================================================================

void Events::unload()
{
}

//=============================================================================================================

QString Events::getName() const
{
    return "Events";
}

//=============================================================================================================

QMenu* Events::getMenu()
{
    return nullptr;
}

//=============================================================================================================

QDockWidget* Events::getControl()
{
    auto pControl = std::make_unique<QDockWidget>(getName());
    EventView* pEventView = new EventView(pControl.get());
    pEventView->setSizePolicy(QSizePolicy(QSizePolicy::Expanding,
                                          QSizePolicy::Preferred));

    connect(pEventView, &EventView::triggerRedraw,
            this, &Events::onTriggerRedraw, Qt::UniqueConnection);

    connect(pEventView, &EventView::eventsUpdated,
            this, &Events::onEventsUpdated, Qt::UniqueConnection);

    connect(pEventView, &EventView::activeEventsChecked,
            this, &Events::toggleDisplayEvent, Qt::UniqueConnection);

    connect(pEventView, &EventView::jumpToSelected,
            this, &Events::onJumpToSelected, Qt::UniqueConnection);

    connect(this, &Events::newEventAvailable,
            pEventView, &EventView::addEventToModel, Qt::UniqueConnection);

    connect(this, &Events::disconnectFromModel,
            pEventView, &EventView::disconnectFromModel, Qt::UniqueConnection);

    connect(this, &Events::newEventModelAvailable,
            pEventView, &EventView::setModel, Qt::UniqueConnection);

    connect(this, &Events::newFiffRawViewModel,
            pEventView, &EventView::onNewFiffRawViewModel, Qt::UniqueConnection);

    connect(pEventView, &EventView::loadingStart,
            this, &Events::triggerLoadingStart, Qt::DirectConnection);

    connect(pEventView, &EventView::loadingEnd,
            this, &Events::triggerLoadingEnd, Qt::DirectConnection);

    connect(this, &Events::clearView,
            pEventView, &EventView::clearView, Qt::UniqueConnection);

    pControl->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea | Qt::BottomDockWidgetArea);
    pControl->setWidget(pEventView);
    pControl->setObjectName(getName());
    pControl->setSizePolicy(QSizePolicy(QSizePolicy::Expanding,
                                        QSizePolicy::Preferred));

    return pControl.release();
}

//=============================================================================================================

QWidget* Events::getView()
{
    return nullptr;
}

//=============================================================================================================

void Events::handleEvent(QSharedPointer<Event> e)
{
    switch (e->getType()) {
        case EVENT_TYPE::NEW_EVENT_ADDED:
            emit newEventAvailable(e->getData().toInt());
            onTriggerRedraw();
            break;
        case EVENT_TYPE::SELECTED_MODEL_CHANGED:
            onModelChanged(e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>());
            break;
        case EVENT_TYPE::MODEL_REMOVED:
            onModelRemoved(e->getData().value<QSharedPointer<mne::analyze::AbstractModel>>());
            break;
        default:
            mne::Log::warning("[Events::handleEvent] Received an Event that is not handled by switch cases.");
    }
}

//=============================================================================================================

QVector<EVENT_TYPE> Events::getEventSubscriptions(void) const
{
    QVector<EVENT_TYPE> temp;
    temp.push_back(NEW_EVENT_ADDED);
    temp.push_back(SELECTED_MODEL_CHANGED);
    temp.push_back(MODEL_REMOVED);

    return temp;
}

//=============================================================================================================

void Events::onModelChanged(QSharedPointer<mne::analyze::AbstractModel> pNewModel)
{
    if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_FIFFRAW_MODEL) {
        emit disconnectFromModel();
        FiffRawViewModel::SPtr pFiffRawModel = qSharedPointerCast<FiffRawViewModel>(pNewModel);

        if (pFiffRawModel->hasEventModel()) {
            emit newEventModelAvailable(pFiffRawModel->getEventModel());
        } else {
            QSharedPointer<EventModel> pEventModel = QSharedPointer<EventModel>::create(pFiffRawModel);
            if (pFiffRawModel->isRealtime()) {
                pEventModel->setSharedMemory(true);
            }
            pFiffRawModel->setEventModel(pEventModel);
            emit newEventModelAvailable(pEventModel);
            m_pAnalyzeData->addModel<mne::analyze::EventModel>(pEventModel,
                                                               "Events");
        }
        emit newFiffRawViewModel(pFiffRawModel);
    } else if (pNewModel->getType() == MODEL_TYPE::ANSHAREDLIB_EVENT_MODEL) {
        emit disconnectFromModel();
        EventModel::SPtr pEventModel = qSharedPointerCast<EventModel>(pNewModel);
        emit newEventModelAvailable(pEventModel);
    }
}

//=============================================================================================================

void Events::toggleDisplayEvent(int iToggle)
{
    QVariant data;
    data.setValue(iToggle);
    m_pCommu->publishEvent(EVENT_TYPE::TRIGGER_ACTIVE_CHANGED, data);
}

//=============================================================================================================

void Events::onTriggerRedraw()
{
    m_pCommu->publishEvent(TRIGGER_REDRAW);
}

//=============================================================================================================

void Events::onJumpToSelected()
{
    m_pCommu->publishEvent(TRIGGER_VIEWER_MOVE);
}

//=============================================================================================================

void Events::onEventsUpdated()
{
    m_pCommu->publishEvent(EVENTS_UPDATED);
}

//=============================================================================================================

void Events::triggerLoadingStart(const QString& sMessage)
{
    m_pCommu->publishEvent(LOADING_START, QVariant::fromValue(sMessage));
}

//=============================================================================================================

void Events::triggerLoadingEnd(const QString& sMessage)
{
    m_pCommu->publishEvent(LOADING_END, QVariant::fromValue(sMessage));
}

//=============================================================================================================

void Events::onModelRemoved(QSharedPointer<mne::analyze::AbstractModel> pRemovedModel)
{
    if (pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_EVENT_MODEL || pRemovedModel->getType() == MODEL_TYPE::ANSHAREDLIB_FIFFRAW_MODEL) {
        emit clearView(pRemovedModel);
    }
}

//=============================================================================================================

QString Events::getBuildInfo()
{
    return QString(EVENTSPLUGIN::buildDateTime()) + QString(" - ") + QString(EVENTSPLUGIN::buildHash());
}
