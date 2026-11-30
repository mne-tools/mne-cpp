//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2021-2026 MNE-CPP Authors
 *
 * @file     eventmodel.cpp
 * @author   Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.9
 * @date     March, 2021
 * @brief    Definition of the EventModel Class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include "eventmodel.h"

#include "fiffrawviewmodel.h"
#include <mne/core/events.h>
#include <mne/io/fiff/fiff_events_io.h>
#include <mne/mne/mne.h>
#include <mne/dsp/rt/rt_detect_trigger.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QBrush>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QBuffer>
#include <QMessageBox>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <iomanip>
#include <iostream>

//=============================================================================================================
// Eigen INCLUDES
//=============================================================================================================

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::analyze;

//=============================================================================================================
// DEFINE STATIC METHODS
//=============================================================================================================

const double EventModel::m_dThreshold = 1e-2;
;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

EventModel::EventModel(QObject* parent)
: AbstractModel(parent)
, m_iSamplePos(0)
, m_iFirstSample(0)
, m_iLastSample(0)
, m_iSelectedCheckState(0)
, m_fFreq(600)
{
    mne::Log::info("[EventModel::EventModel] CONSTRUCTOR");
    initModel();
}

//=============================================================================================================

EventModel::EventModel(QSharedPointer<FiffRawViewModel> pFiffModel,
                       QObject* parent)
: AbstractModel(parent)
, m_iSamplePos(0)
, m_iFirstSample(0)
, m_iLastSample(0)
, m_iSelectedCheckState(0)
, m_fFreq(pFiffModel->getSamplingFrequency())
, m_pFiffModel(pFiffModel)
{
    initModel();

    connect(m_pFiffModel.data(), &FiffRawViewModel::newRealtimeData,
            this, &EventModel::getEventsFromNewData);
}

//=============================================================================================================

EventModel::EventModel(const QString& sFilePath,
                       const QByteArray& byteLoadedData,
                       float fSampFreq,
                       int iFirstSampOffst,
                       QObject* parent)
: AbstractModel(parent)
, m_iSamplePos(0)
, m_iFirstSample(0)
, m_iLastSample(0)
, m_iSelectedCheckState(0)
, m_fFreq(600)
{
    Q_UNUSED(byteLoadedData)
    Q_UNUSED(fSampFreq)
    Q_UNUSED(iFirstSampOffst)

    initModel();
    initFromFile(sFilePath);
}

//=============================================================================================================

EventModel::~EventModel()
{
}

//=============================================================================================================

bool EventModel::insertRows(int position,
                            int span,
                            const QModelIndex& parent)
{
    Q_UNUSED(parent);

    if (!m_selectedEventGroups.size()) {
        return false;
    }

    m_EventManager.addEvent(m_iSamplePos, m_selectedEventGroups.front());

    beginInsertRows(QModelIndex(), position, position + span - 1);

    endInsertRows();

    //    Update filtered event data
    //    setEventFilterType(m_sFilterEventType);

    eventsUpdated();

    return true;
}

//=============================================================================================================

void EventModel::setSamplePos(int iSamplePos)
{
    m_iSamplePos = iSamplePos;
}

//=============================================================================================================

int EventModel::rowCount(const QModelIndex& parent) const
{
    Q_UNUSED(parent);
    return static_cast<int>(m_EventManager.getEventsInGroups(m_selectedEventGroups)->size());
}

//=============================================================================================================

int EventModel::columnCount(const QModelIndex& parent) const
{
    Q_UNUSED(parent);

    // Sample, onset time, event type and duration.
    return 4;
}

//=============================================================================================================

QVariant EventModel::data(const QModelIndex& index,
                          int role) const
{
    if (role == Qt::TextAlignmentRole)
        return QVariant(Qt::AlignCenter | Qt::AlignVCenter);

    if (role != Qt::DisplayRole && role != Qt::BackgroundRole)
        return QVariant();

    auto events = m_EventManager.getEventsInGroups(m_selectedEventGroups);

    if (index.row() >= static_cast<int>(events->size()))
        return QVariant();

    if (index.isValid()) {
        //******** first column (sample index) ********
        if (index.column() == 0) {
            switch (role) {
                case Qt::DisplayRole: {
                    return QVariant((*events)[index.row()].sample - m_iFirstSample);
                    //                    return QVariant(m_dataSamplesFiltered.at(index.row())-m_iFirstSample);
                }
                case Qt::BackgroundRole: {
                    QBrush brush;
                    if (m_selectedEventGroups.size() < 2) {
                        brush.setStyle(Qt::SolidPattern);
                        brush.setColor(Qt::white);
                    } else {
                        auto groupColor = m_EventManager.getGroup(events->at(index.row()).groupId).color;
                        brush.setStyle(Qt::SolidPattern);
                        brush.setColor(QColor(groupColor.r, groupColor.g, groupColor.b));
                    }
                    QColor colorTemp = brush.color();
                    colorTemp.setAlpha(110);
                    brush.setColor(colorTemp);
                    return QVariant(brush);
                }
            }
        }

        //******** second column (event time plot) ********
        if (index.column() == 1) {
            switch (role) {
                case Qt::DisplayRole: {
                    int iSample = (*events)[index.row()].sample - m_iFirstSample;
                    float fTime = static_cast<float>(iSample) / m_fFreq;
                    return QVariant(fTime);
                    //                    int time = ((m_dataSamplesFiltered.at(index.row()) - m_iFirstSample) / m_fFreq) * 1000;
                    //                    return QVariant((double)time / 1000);
                }
                case Qt::BackgroundRole:
                    QBrush brush;
                    if (m_selectedEventGroups.size() < 2) {
                        brush.setStyle(Qt::SolidPattern);
                        brush.setColor(Qt::white);
                    } else {
                        auto groupColor = m_EventManager.getGroup(events->at(index.row()).groupId).color;
                        brush.setStyle(Qt::SolidPattern);
                        brush.setColor(QColor(groupColor.r, groupColor.g, groupColor.b));
                    }

                    QColor colorTemp = brush.color();
                    colorTemp.setAlpha(110);
                    brush.setColor(colorTemp);
                    return QVariant(brush);
            }
        }

        //******** third column (event type) ********
        if (index.column() == 2) {
            switch (role) {
                case Qt::DisplayRole:
                    // The FIFF trigger code, i.e. which stimulus condition
                    // this event marks. Not the event's unique key.
                    return QVariant((*events)[index.row()].eventCode);

                case Qt::BackgroundRole: {
                    auto groupColor = m_EventManager.getGroup(events->at(index.row()).groupId).color;
                    QBrush brush;
                    brush.setStyle(Qt::SolidPattern);
                    brush.setColor(QColor(groupColor.r, groupColor.g, groupColor.b));

                    QColor colorTemp = brush.color();
                    colorTemp.setAlpha(110);
                    brush.setColor(colorTemp);
                    return QVariant(brush);
                }
            }
        }

        //******** fourth column (event duration) ********
        if (index.column() == 3) {
            switch (role) {
                case Qt::DisplayRole:
                    // Length of the event in seconds. Zero for an
                    // instantaneous event, non zero for a range such as a
                    // BAD segment read from a FIFF annotation.
                    return QVariant(static_cast<float>((*events)[index.row()].duration) / m_fFreq);

                case Qt::BackgroundRole: {
                    auto groupColor = m_EventManager.getGroup(events->at(index.row()).groupId).color;
                    QBrush brush;
                    brush.setStyle(Qt::SolidPattern);
                    brush.setColor(QColor(groupColor.r, groupColor.g, groupColor.b));

                    QColor colorTemp = brush.color();
                    colorTemp.setAlpha(110);
                    brush.setColor(colorTemp);
                    return QVariant(brush);
                }
            }
        }
    }
    return QVariant();
}

//=============================================================================================================

bool EventModel::setData(const QModelIndex& index,
                         const QVariant& value,
                         int role)
{
    if (index.row() >= rowCount() || index.column() >= columnCount())
        return false;

    if (role == Qt::EditRole) {
        int column = index.column();
        auto events = m_EventManager.getEventsInGroups(m_selectedEventGroups);
        switch (column) {
            case 0: //sample values
                m_EventManager.moveEvent(events->at(index.row()).id, value.toInt() + m_iFirstSample);
                break;

            case 1: //time values
                m_EventManager.moveEvent(events->at(index.row()).id, value.toDouble() * m_fFreq + m_iFirstSample);
                break;

            case 2: //event type, i.e. the FIFF trigger code
                m_EventManager.setEventCode(events->at(index.row()).id, value.toInt());
                break;

            case 3: //duration in seconds
                m_EventManager.setEventDuration(events->at(index.row()).id,
                                                static_cast<int>(value.toDouble() * m_fFreq));
                break;
        }
    }

    emit dataChanged(index, index);

    return true;
}

//=============================================================================================================

Qt::ItemFlags EventModel::flags(const QModelIndex& index) const
{
    Q_UNUSED(index);
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable;
}

//=============================================================================================================

QVariant EventModel::headerData(int section,
                                Qt::Orientation orientation,
                                int role) const
{
    if (role != Qt::DisplayRole && role != Qt::TextAlignmentRole) {
        return QVariant();
    }

    if (role == Qt::TextAlignmentRole) {
        Qt::Alignment a = Qt::AlignHCenter | Qt::AlignVCenter;
        return QVariant(a);
    }

    if (orientation == Qt::Horizontal) {
        switch (section) {
            case 0: //sample column
                return QVariant("Sample");
            case 1: //onset time column
                return QVariant("Onset (s)");
            case 2: //event type column
                return QVariant("Type");
            case 3: //duration column
                return QVariant("Duration (s)");
        }
    } else if (orientation == Qt::Vertical) {
        return QString(" %1 ").arg(section);
    }

    return QVariant();
}

//=============================================================================================================

bool EventModel::removeRows(int position,
                            int span,
                            const QModelIndex& parent)
{
    Q_UNUSED(parent);

    beginRemoveRows(QModelIndex(), position, position + span - 1);

    auto events = m_EventManager.getEventsInGroups(m_selectedEventGroups);

    for (int i = 0; i < span; ++i) {
        m_EventManager.deleteEvent(events->at(position + i).id);
    }

    endRemoveRows();

    return true;
}

//=============================================================================================================

void EventModel::setFirstLastSample(int firstSample,
                                    int lastSample)
{
    m_iFirstSample = firstSample;
    m_iLastSample = lastSample;
}

//=============================================================================================================

QPair<int, int> EventModel::getFirstLastSample() const
{
    QPair<int, int> pair(m_iFirstSample, m_iLastSample);
    return pair;
}

//=============================================================================================================

float EventModel::getSampleFreq() const
{
    return m_fFreq;
}

//=============================================================================================================

void EventModel::setSampleFreq(float fFreq)
{
    m_fFreq = fFreq;
}

//=============================================================================================================

int EventModel::getNumberOfEventsToDisplay() const
{
    return rowCount();
}

//=============================================================================================================

int EventModel::getNumberOfGroups() const
{
    return m_EventManager.getNumGroups();
}

//=============================================================================================================

int EventModel::getEvent(int iIndex) const
{
    return m_EventManager.getAllEvents()->at(iIndex).sample;
}

//=============================================================================================================

void EventModel::setShowSelected(int iSelectedState)
{
    m_iSelectedCheckState = iSelectedState;
}

//=============================================================================================================

int EventModel::getShowSelected()
{
    return m_iSelectedCheckState;
}

//=============================================================================================================

float EventModel::getFreq()
{
    return m_fFreq;
}

//=============================================================================================================

bool EventModel::saveToFile(const QString& sPath)
{
#ifdef WASMBUILD
    // The browser offers the bytes as a download; sPath has no meaning there.
    Q_UNUSED(sPath)
    QBuffer device;
    device.open(QIODevice::WriteOnly);
#else
    QFile device(sPath);
    if (!device.open(QIODevice::WriteOnly)) {
        mne::Log::warning("[EventModel::saveToFile] Unable to access file.");
        return false;
    }
#endif

    QTextStream out(&device);
    auto events = m_EventManager.getEventsInGroups(m_selectedEventGroups);
    for (const auto& event : *events) {
        // .eve columns are sample, onset in seconds, before and after. The
        // last one is the trigger code and used to be hardcoded to 1, which
        // exported every event as the same condition.
        out << "  " << event.sample
            << "   " << QString::number(static_cast<float>(event.sample - m_pFiffModel->absoluteFirstSample()) / this->getFreq(), 'f', 4)
            << "          0         " << event.eventCode << "\n";
    }
    out.flush();

#ifdef WASMBUILD
    QFileDialog::saveFileContent(device.data(), "events.eve");
#endif
    return true;
}

//=============================================================================================================

void EventModel::clearEventSelection()
{
    m_listEventSelection.clear();
}

//=============================================================================================================

void EventModel::appendSelected(int iSelectedIndex)
{
    m_listEventSelection.push_back(iSelectedIndex);
}

//=============================================================================================================

MatrixXi EventModel::getEventMatrix()
{
    MatrixXi matEventDataMatrix;

    auto events = m_EventManager.getEventsInGroups(m_selectedEventGroups);

    // FIFF event matrix layout is [sample, before, after], where the third
    // column is the trigger code identifying the kind of event. It used to be
    // hardcoded to 1, which meant every event was exported as the same
    // condition and downstream averaging could not tell them apart.
    matEventDataMatrix.resize(events->size(), 3);
    for (int i = 0; i < static_cast<int>(events->size()); i++) {
        matEventDataMatrix(i, 0) = events->at(i).sample;
        matEventDataMatrix(i, 1) = 0;
        matEventDataMatrix(i, 2) = events->at(i).eventCode;
    }

    return matEventDataMatrix;
}

//=============================================================================================================

void EventModel::setGroupColor(const QColor& groupColor)
{
    for (int group : m_selectedEventGroups) {
        int red, green, blue;
        groupColor.getRgb(&red, &green, &blue);
        m_EventManager.setGroupColor(group, mne::analyze::events::RgbColor(red, green, blue));
    }
    emit eventGroupsUpdated();
}

//=============================================================================================================

void EventModel::setGroupName(int iGroupIndex,
                              const QString& sGroupName)
{
    m_EventManager.renameGroup(iGroupIndex, sGroupName.toStdString());
    emit eventGroupsUpdated();
}

//=============================================================================================================

void EventModel::setSelectedGroupName(const QString& sGroupName)
{
    m_EventManager.renameGroup(m_selectedEventGroups.front(), sGroupName.toStdString());
}

//=============================================================================================================

void EventModel::setFiffModel(QSharedPointer<FiffRawViewModel> pModel)
{
    m_pFiffModel = pModel;
}

//=============================================================================================================

QSharedPointer<FiffRawViewModel> EventModel::getFiffModel()
{
    return m_pFiffModel;
}

//=============================================================================================================

void EventModel::initModel()
{
    m_bIsInit = true;
}

//=============================================================================================================

void EventModel::initFromFile(const QString& sFilePath)
{
    QFileInfo fileInfo(sFilePath);

    Eigen::MatrixXi eventList;

    if (fileInfo.exists() && (fileInfo.completeSuffix() == "eve")) {
        if (auto read = mne::read_events_ascii(sFilePath.toStdU16String())) {
            eventList = std::move(read->events);
        }
    } else if (fileInfo.exists() && (fileInfo.completeSuffix() == "fif")) {
        if (auto read = mne::read_events_fif(sFilePath.toStdU16String())) {
            eventList = std::move(read->events);
        }
    } else {
        return;
    }

    addGroup(fileInfo.baseName(),
             QColor("red"));

    // The reader hands back [sample, before, after]. The third column is the
    // trigger code, which used to be dropped so every loaded event became
    // the same condition. Iterate rows, not size(), which counts every
    // element of the matrix rather than the number of events.
    for (int i = 0; i < eventList.rows(); i++) {
        addEventWithCode(eventList(i, 0), eventList(i, 2));
    }
}

//=============================================================================================================

void EventModel::addEvent(int iSample)
{
    setSamplePos(iSample);
    insertRow(0, QModelIndex());
}

//=============================================================================================================

void EventModel::addEventWithCode(int iSample, int iEventCode)
{
    if (m_selectedEventGroups.empty()) {
        return;
    }

    // Go through the manager directly rather than addEvent(), which inserts a
    // row and then leaves no handle on the new event. The container is a
    // multimap keyed by sample, so the most recently inserted event is not
    // necessarily the last one in it.
    mne::analyze::events::Event newEvent = m_EventManager.addEvent(iSample, m_selectedEventGroups.front());
    m_EventManager.setEventCode(newEvent.id, iEventCode);

    beginInsertRows(QModelIndex(), 0, 0);
    endInsertRows();

    eventsUpdated();
}

//=============================================================================================================

void EventModel::addGroup(QString sName,
                          QColor color)
{
    int red, green, blue;
    color.getRgb(&red, &green, &blue);

    auto newGroup = m_EventManager.addGroup(sName.toStdString(), mne::analyze::events::RgbColor(red, green, blue));

    m_selectedEventGroups.clear();
    m_selectedEventGroups.push_back(newGroup.id);

    emit eventGroupsUpdated();
    emit eventsUpdated();
}

//=============================================================================================================

std::unique_ptr<std::vector<mne::analyze::events::Event>> EventModel::getEventsToDisplay(int iBegin,
                                                                                         int iEnd) const
{
    // Events are keyed by their first sample, so asking for exactly the
    // visible range would miss one that starts earlier and reaches into it.
    // Scrolling into the middle of a long annotation would then show nothing.
    // Start the search a whole maximum duration earlier and let the caller
    // clip; the events that do not actually overlap are simply drawn off the
    // left edge.
    const int iLookBehind = m_EventManager.getMaxEventDuration();

    return m_EventManager.getEventsBetween(iBegin - iLookBehind, iEnd, m_selectedEventGroups);
}

//=============================================================================================================

void EventModel::eventsUpdated()
{
    emit dataChanged(createIndex(0, 0), createIndex(rowCount(), columnCount()));
    emit headerDataChanged(Qt::Vertical, 0, static_cast<int>(m_EventManager.getAllEvents()->size()));
}

//=============================================================================================================

std::unique_ptr<std::vector<mne::analyze::events::EventGroup>> EventModel::getGroupsToDisplay() const
{
    return m_EventManager.getAllGroups();
}

//=============================================================================================================

void EventModel::clearGroupSelection()
{
    m_selectedEventGroups.clear();
    //eventsUpdated();
}

//=============================================================================================================

void EventModel::addToSelectedGroups(int iGroupId)
{
    m_selectedEventGroups.push_back(iGroupId);
    //eventsUpdated();
}

//=============================================================================================================

QColor EventModel::getGroupColor(int iGroupId) const
{
    auto group = m_EventManager.getGroup(iGroupId);
    auto color = group.color;

    return QColor(color.r, color.g, color.b);
}

//=============================================================================================================

std::vector<idNum> EventModel::getSelectedGroups() const
{
    return m_selectedEventGroups;
}

//=============================================================================================================

void EventModel::deleteSelectedGroups()
{
    if (m_selectedEventGroups.size()) {
        for (int groupId : m_selectedEventGroups) {
            m_EventManager.deleteEventsInGroup(groupId);
            m_EventManager.deleteGroup(groupId);
        }

        eventsUpdated();
        emit eventGroupsUpdated();
    }
}

//=============================================================================================================

void EventModel::setSharedMemory(bool bState)
{
    if (bState) {
        m_EventManager.initSharedMemory(mne::analyze::events::SharedMemoryMode::READWRITE);
    } else {
        m_EventManager.stopSharedMemory();
    }
}

//=============================================================================================================

std::vector<uint> EventModel::getEventSelection() const
{
    return m_listEventSelection;
}

//=============================================================================================================

int EventModel::firstSelectedSample() const
{
    if (m_listEventSelection.empty())
        return -1;
    // Selection indices are rows of the table, which lists the events of the selected groups
    auto events = m_EventManager.getEventsInGroups(m_selectedEventGroups);
    const uint row = m_listEventSelection.front();
    return row < events->size() ? events->at(row).sample : -1;
}

//=============================================================================================================

void EventModel::updateSelectedGroups(const QList<QModelIndex>& indexList)
{
    clearGroupSelection();

    for (const auto& row : indexList) {
        addToSelectedGroups(row.data(Qt::UserRole).toInt());
    }

    eventsUpdated();
}

void EventModel::getEventsFromNewData()
{
    auto info = m_pFiffModel->getInfo();
    auto raw = m_pFiffModel->getFiffIO()->raw.front().get();

    auto previousLastSample = m_pFiffModel->getPreviousLastSample();

    int iFirstSample = m_pFiffModel->absoluteFirstSample();

    std::list<int> stimChannelIndexList;

    for (int i = 0; i < std::ssize(info->chs); i++) {
        if (info->chs[i].kind == FIFFV_STIM_CH) {
            stimChannelIndexList.push_back(i);
        }
    }

    Eigen::MatrixXd mSampleData, mSampleTimes;

    if (previousLastSample > 0) {
        if (!raw->read_raw_segment(mSampleData,
                                   mSampleTimes,
                                   previousLastSample)) {
            mne::Log::warning("[EventModel::getEventsFromNewData] Could not read block ");
            return;
        }
    } else {
        if (!raw->read_raw_segment(mSampleData,
                                   mSampleTimes)) {
            mne::Log::warning("[EventModel::getEventsFromNewData] Could not read block ");
            return;
        }
    }

    for (int iChannelIndex : stimChannelIndexList) {
        const std::vector<mne::TriggerFlank> detectedTriggerSamples = mne::detect_trigger_flanks_max(mSampleData,
                                                                                                     iChannelIndex,
                                                                                                     0,
                                                                                                     m_dThreshold,
                                                                                                     0);

        QMap<double, QList<int>> mEventsinTypes;

        for (const mne::TriggerFlank& flank : detectedTriggerSamples) {
            mEventsinTypes[flank.value].append(flank.sample);
        }

        QList<double> keyList = mEventsinTypes.keys();

        auto groups = m_EventManager.getAllGroups();

        for (auto key : std::as_const(keyList)) {
            QString name = QString::fromStdString(info->chs[iChannelIndex].ch_name) + "_" + QString::number(static_cast<int>(key));
            bool foundMatch = false;
            int groupID = 0;
            for (auto& group : *groups) {
                if (name.toStdString() == group.name) {
                    foundMatch = true;
                    groupID = group.id;
                    break;
                }
            }

            if (!foundMatch) {
                auto newGroup = m_EventManager.addGroup(name.toStdString());
                groupID = newGroup.id;
            }

            for (auto event : std::as_const(mEventsinTypes[key])) {
                m_EventManager.addEvent(event + iFirstSample, groupID);
            }
        }
    }
}
