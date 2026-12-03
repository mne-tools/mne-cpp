//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2021-2026 MNE-CPP Authors
 *
 * @file     eventsharedmemmanager.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.8
 * @date     March, 2021
 * @brief     EventSharedMemManager definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <utility>

//=============================================================================================================
// Qt INCLUDES
//=============================================================================================================

#include <QDebug>
#include <QString>

//=============================================================================================================
// MNECPP INCLUDES
//=============================================================================================================

#include "eventsharedmemmanager.h"
#include "eventmanager.h"

//=============================================================================================================
// NAMESPACE SPEC
//=============================================================================================================

using namespace mne::analyze::events;

//=============================================================================================================
// LOCAL DEFINITIONS
//=============================================================================================================

// The buffer holds raw EventUpdate structs, so the key is versioned. Adding a
// field changes the layout, and two builds that disagree about it must not end
// up attached to the same segment reading each other's bytes as the wrong
// members. Bump the suffix whenever EventUpdate changes.
static const std::string defaultSharedMemoryBufferKey("MNE_EVENTS_SHAREDMEMORY_BUFFER_V2");
static const std::string defaultGroupName("external");

int detail::EventSharedMemManager::m_iLastUpdateIndex(0);

// The limiting factor in the bandwitdh of the shared memory capabilities of this library
// is measured in terms of buffer length divided by the time interval between checks for updates.
// So, in order to say: The library is capable of correctly handle a
// maximum of "sharedMemBufferLength"/"m_fTimerCheckBuffer" events per milisecond.
constexpr static int bufferLength(5);
static long long defatult_timerBufferWatch(200);

//=============================================================================================================

detail::EventUpdate::EventUpdate()
: EventUpdate(0, 0, EventUpdateType::NULL_EVENT)
{
}

//=============================================================================================================

detail::EventUpdate::EventUpdate(int sample, int creator, EventUpdateType t)
: EventUpdate(sample, 0, 1, creator, t)
{
}

//=============================================================================================================

detail::EventUpdate::EventUpdate(int sample, int duration, int eventCode, int creator, EventUpdateType t)
: m_EventSample(sample)
, m_EventDuration(duration < 0 ? 0 : duration)
, m_EventCode(eventCode)
, m_CreatorId(creator)
, m_TypeOfUpdate(t)
{
    m_CreationTime = EventSharedMemManager::getTimeNow();
}

//=============================================================================================================

int detail::EventUpdate::getDuration() const
{
    return m_EventDuration;
}

//=============================================================================================================

int detail::EventUpdate::getEventCode() const
{
    return m_EventCode;
}

//=============================================================================================================

long long detail::EventUpdate::getCreationTime() const
{
    return m_CreationTime;
}

//=============================================================================================================

int detail::EventUpdate::getSample() const
{
    return m_EventSample;
}

//=============================================================================================================

int detail::EventUpdate::getCreatorId() const
{
    return m_CreatorId;
}

//=============================================================================================================

detail::EventUpdateType detail::EventUpdate::getType() const
{
    return m_TypeOfUpdate;
}

//=============================================================================================================

void detail::EventUpdate::setType(EventUpdateType t)
{
    m_TypeOfUpdate = t;
}

//=============================================================================================================

std::string detail::EventUpdate::eventTypeToText()
{
    return detail::EventUpdateTypeString[m_TypeOfUpdate];
}

//=============================================================================================================

detail::EventSharedMemManager::EventSharedMemManager(mne::analyze::events::EventManager* parent)
: m_pEventManager(parent)
, m_SharedMemory(QString::fromStdString(defaultSharedMemoryBufferKey))
, m_IsInit(false)
, m_sGroupName(defaultGroupName)
, m_bGroupCreated(false)
, m_GroupId(0)
, m_SharedMemorySize(sizeof(int) + bufferLength * sizeof(EventUpdate))
, m_fTimerCheckBuffer(defatult_timerBufferWatch)
, m_BufferWatcherThreadRunning(false)
, m_WritingToSharedMemory(false)
, m_lastCheckTime(0)
, m_LocalBuffer(bufferLength)
, m_SharedBuffer(nullptr)
, m_Id(generateId())
, m_Mode(mne::analyze::events::SharedMemoryMode::READ)
{
}

//=============================================================================================================

detail::EventSharedMemManager::~EventSharedMemManager()
{
    detachFromSharedMemory();
}

//=============================================================================================================

void detail::EventSharedMemManager::init(mne::analyze::events::SharedMemoryMode mode)
{
    //    qDebug() << " ========================================================";
    //    qDebug() << "Init started!\n";

    if (!m_IsInit) {
        detachFromSharedMemory();

        m_Mode = mode;
        if (m_Mode == mne::analyze::events::SharedMemoryMode::READ) {
            attachToSharedSegment(QSharedMemory::AccessMode::ReadOnly);
            launchSharedMemoryWatcherThread();

        } else if (m_Mode == mne::analyze::events::SharedMemoryMode::WRITE) {
            attachToOrCreateSharedSegment(QSharedMemory::AccessMode::ReadWrite);
        } else if (m_Mode == mne::analyze::events::SharedMemoryMode::READWRITE) {
            attachToOrCreateSharedSegment(QSharedMemory::AccessMode::ReadWrite);
            launchSharedMemoryWatcherThread();
        }
    }
}

//=============================================================================================================

void detail::EventSharedMemManager::attachToOrCreateSharedSegment(QSharedMemory::AccessMode mode)
{
    attachToSharedSegment(mode);
    if (!m_IsInit) {
        m_IsInit = createSharedSegment(m_SharedMemorySize, mode);
    }
}

//=============================================================================================================

void detail::EventSharedMemManager::attachToSharedSegment(QSharedMemory::AccessMode mode)
{
    m_IsInit = m_SharedMemory.attach(mode);
    if (m_IsInit) {
        m_SharedBuffer = static_cast<EventUpdate*>(m_SharedMemory.data());
    }
}

//=============================================================================================================

bool detail::EventSharedMemManager::createSharedSegment(int bufferSize, QSharedMemory::AccessMode mode)
{
    bool output = m_SharedMemory.create(bufferSize, mode);
    if (output) {
        m_SharedBuffer = static_cast<EventUpdate*>(m_SharedMemory.data());
        initializeSharedMemory();
    }
    return output;
}

//=============================================================================================================

void detail::EventSharedMemManager::launchSharedMemoryWatcherThread()
{
    m_BufferWatcherThread = std::thread(&EventSharedMemManager::bufferWatcher, this);
}

//=============================================================================================================

void detail::EventSharedMemManager::detachFromSharedMemory()
{
    stopSharedMemoryWatcherThread();
    if (!m_BufferWatcherThreadRunning && !m_WritingToSharedMemory) {
        if (m_SharedMemory.isAttached()) {
            m_SharedMemory.detach();
        }
    }
}

//=============================================================================================================

void detail::EventSharedMemManager::stopSharedMemoryWatcherThread()
{
    if (m_BufferWatcherThreadRunning) {
        m_IsInit = false;
        m_BufferWatcherThread.join();
    }
}

//=============================================================================================================

void detail::EventSharedMemManager::stop()
{
    detachFromSharedMemory();
    m_IsInit = false;
}

//=============================================================================================================

bool detail::EventSharedMemManager::isInit() const
{
    return m_IsInit;
}

//=============================================================================================================

void detail::EventSharedMemManager::addEvent(int sample)
{
    addEvent(sample, 0, 1);
}

//=============================================================================================================

void detail::EventSharedMemManager::addEvent(int sample, int duration, int eventCode)
{
    if (m_IsInit &&
        (m_Mode == mne::analyze::events::SharedMemoryMode::WRITE ||
         m_Mode == mne::analyze::events::SharedMemoryMode::READWRITE)) {
        EventUpdate newUpdate(sample, duration, eventCode, m_Id, EventUpdateType::NEW_EVENT);
        copyNewUpdateToSharedMemory(newUpdate);
    }
}

//=============================================================================================================

void detail::EventSharedMemManager::deleteEvent(int sample)
{
    if (m_IsInit &&
        (m_Mode == mne::analyze::events::SharedMemoryMode::WRITE ||
         m_Mode == mne::analyze::events::SharedMemoryMode::READWRITE)) {
        EventUpdate newUpdate(sample, m_Id, EventUpdateType::DELETE_EVENT);
        copyNewUpdateToSharedMemory(newUpdate);
    }
}

//=============================================================================================================

void detail::EventSharedMemManager::initializeSharedMemory()
{
    //    qDebug() << "Initializing Shared Memory Buffer ========  id: " << m_Id;
    //    printLocalBuffer();
    void* localBuffer = static_cast<void*>(m_LocalBuffer.data());
    char* sharedBuffer = static_cast<char*>(m_SharedMemory.data()) + sizeof(int);
    int indexIterator(0);
    m_WritingToSharedMemory = true;
    if (m_SharedMemory.isAttached()) {
        m_SharedMemory.lock();
        memcpy(m_SharedMemory.data(), &indexIterator, sizeof(int));
        memcpy(sharedBuffer, localBuffer, bufferLength * sizeof(EventUpdate));
        m_SharedMemory.unlock();
    }
    m_WritingToSharedMemory = false;
}

//=============================================================================================================

void detail::EventSharedMemManager::copyNewUpdateToSharedMemory(EventUpdate& newUpdate)
{
    //    qDebug() << "Sending Buffer ========  id: " << m_Id;

    char* sharedBuffer = static_cast<char*>(m_SharedMemory.data()) + sizeof(int);
    int indexIterator(0);
    m_WritingToSharedMemory = true;
    if (m_SharedMemory.isAttached()) {
        m_SharedMemory.lock();
        memcpy(&indexIterator, m_SharedMemory.data(), sizeof(int));
        memcpy(m_SharedMemory.data(), &(++indexIterator), sizeof(int));
        int index = (indexIterator - 1) % bufferLength;
        memcpy(sharedBuffer + (index * sizeof(EventUpdate)), static_cast<void*>(&newUpdate), sizeof(EventUpdate));
        m_SharedMemory.unlock();
    }
    m_WritingToSharedMemory = false;
}

//=============================================================================================================

void detail::EventSharedMemManager::copySharedMemoryToLocalBuffer()
{
    void* localBuffer = static_cast<void*>(m_LocalBuffer.data());
    char* sharedBuffer = static_cast<char*>(m_SharedMemory.data()) + sizeof(int);
    if (m_SharedMemory.isAttached()) {
        m_SharedMemory.lock();
        memcpy(localBuffer, sharedBuffer, bufferLength * sizeof(EventUpdate));
        m_SharedMemory.unlock();
    }
    //    qDebug() << "Receiving Buffer ========  id: " << m_Id;
    //    printLocalBuffer();
}

//=============================================================================================================

void detail::EventSharedMemManager::bufferWatcher()
{
    m_BufferWatcherThreadRunning = true;
    //    qDebug() << "buffer Watcher thread launched";
    while (m_IsInit) {
        //        qDebug() << "Running buffer watcher!";
        copySharedMemoryToLocalBuffer();
        auto timeCheck = getTimeNow();
        processLocalBuffer();
        m_lastCheckTime = timeCheck;
        std::this_thread::sleep_for(std::chrono::milliseconds(m_fTimerCheckBuffer));
    }
    m_BufferWatcherThreadRunning = false;
}

//=============================================================================================================

void detail::EventSharedMemManager::processLocalBuffer()
{
    for (int i = 0; i < bufferLength; ++i) {
        //        qDebug() << "Checking update: " << i;
        if (m_LocalBuffer[i].getCreationTime() > m_lastCheckTime &&
            m_LocalBuffer[i].getCreatorId() != m_Id) {
            createGroupIfNeeded();
            processEvent(m_LocalBuffer[i]);
        }
    }
}

//=============================================================================================================

void detail::EventSharedMemManager::processEvent(const EventUpdate& ne)
{
    //    qDebug() << "process new update";
    switch (ne.getType()) {
        case EventUpdateType::NEW_EVENT: {
            processNewEvent(ne);
            break;
        }
        case EventUpdateType::DELETE_EVENT: {
            processDeleteEvent(ne);
            break;
        }
        default:
            break;
    }
}

//=============================================================================================================

void detail::EventSharedMemManager::processNewEvent(const EventUpdate& ne)
{
    detail::EventINT newEvent(
        m_pEventManager->generateNewEventId(), ne.getSample(), m_GroupId);

    // Carry the range and the condition across as well, otherwise an
    // annotation arriving from another process collapses to an instant and
    // every event looks like the same trigger.
    newEvent.setDuration(ne.getDuration());
    newEvent.setEventCode(ne.getEventCode());

    m_pEventManager->insertEvent(newEvent);
}

//=============================================================================================================

void detail::EventSharedMemManager::processDeleteEvent(const EventUpdate& ne)
{
    auto eventsInSample = m_pEventManager->getEventsInSample(ne.getSample());
    for (auto& e : *eventsInSample) {
        if (e.groupId == m_GroupId) {
            m_pEventManager->eraseEvent(e.id);
            break;
        };
    }
}

//=============================================================================================================

long long detail::EventSharedMemManager::getTimeNow()
{
    const auto tNow = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               tNow.time_since_epoch())
        .count();
}

//=============================================================================================================

void detail::EventSharedMemManager::createGroupIfNeeded()
{
    if (!m_bGroupCreated) {
        mne::analyze::events::EventGroup g = m_pEventManager->addGroup(m_sGroupName);
        m_GroupId = g.id;
        m_bGroupCreated = true;
    }
}

//=============================================================================================================

void detail::EventSharedMemManager::printLocalBuffer()
{
    for (int i = 0; i < bufferLength; ++i) {
        mne::Log::debug("[ {} ] - {} - {} - {} - {}\n", i, m_LocalBuffer[i].eventTypeToText(), m_LocalBuffer[i].getSample(), m_LocalBuffer[i].getCreatorId(), m_LocalBuffer[i].getCreationTime());
    }
}

//=============================================================================================================
