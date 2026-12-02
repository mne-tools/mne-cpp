//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     averagemodel.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @date     October, 2014
 * @version  2.1.0
 * @brief    This class represents the average model of the model/view framework of mne_browse application.
 */

//*************************************************************************************************************
//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include "averagemodel.h"

#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_file.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//*************************************************************************************************************
//=============================================================================================================
// Qt INCLUDES
//=============================================================================================================


//*************************************************************************************************************
//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEBROWSE;
using namespace mne;

namespace
{

QString baselineTextForEvoked(const Evoked& evoked)
{
    if (evoked.baseline.first == 0.0f && evoked.baseline.second == 0.0f) {
        return QStringLiteral("off");
    }

    return QStringLiteral("[%1, %2] ms")
        .arg(evoked.baseline.first * 1000.0f, 0, 'f', 0)
        .arg(evoked.baseline.second * 1000.0f, 0, 'f', 0);
}

} // namespace


//*************************************************************************************************************
//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AverageModel::AverageModel(QObject* parent)
: QAbstractTableModel(parent)
, m_bFileloaded(false)
, m_pEvokedDataSet(std::make_shared<EvokedSet>())
, m_pfiffIO(QSharedPointer<FIFFFile>(new FIFFFile()))
{
}


//*************************************************************************************************************

AverageModel::AverageModel(QFile& qFile, QObject* parent)
: QAbstractTableModel(parent)
, m_bFileloaded(false)
, m_pEvokedDataSet(std::make_shared<EvokedSet>())
, m_pfiffIO(QSharedPointer<FIFFFile>(new FIFFFile()))
{
    //read evoked fiff data
    loadEvokedData(qFile);
}


//*************************************************************************************************************
//virtual functions
int AverageModel::rowCount(const QModelIndex& /*parent*/) const
{
    //Return number of stored evoked sets
    if (!(m_pEvokedDataSet->evoked.size() == 0))
        return static_cast<int>(m_pEvokedDataSet->evoked.size());
    else
        return 0;
}


//*************************************************************************************************************

int AverageModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 6;
}


//*************************************************************************************************************

QVariant AverageModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role != Qt::DisplayRole && role != Qt::TextAlignmentRole)
        return QVariant();

    //Return the number and description/comment of the fiff evoked data in the set as vertical header
    if (orientation == Qt::Vertical) {
        if (section < std::ssize(m_pEvokedDataSet->evoked))
            return QString("Set %1").arg(section);
    }

    //Return the horizontal header
    if (orientation == Qt::Horizontal) {
        switch (section) {
            case 0:
                return QString("%1").arg("Comment");

            case 1:
                return QString("%1").arg("Epochs");

            case 2:
                return QString("%1").arg("Baseline");

            case 3:
                return QString("%1").arg("First sample");

            case 4:
                return QString("%1").arg("Last sample");

            case 5:
                return QString("%1").arg("Data types");
        }
    }

    return QVariant();
}


//*************************************************************************************************************

QVariant AverageModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() >= std::ssize(m_pEvokedDataSet->evoked))
        return QVariant();

    const Evoked& evoked = m_pEvokedDataSet->evoked.at(index.row());

    if (role == Qt::TextAlignmentRole) {
        return QVariant(Qt::AlignHCenter | Qt::AlignVCenter);
    }

    switch (role) {
        case AverageModelRoles::GetComment:
            return QVariant(QString::fromStdString(evoked.comment));
        case AverageModelRoles::GetAspectKind:
            return QVariant(evoked.aspect_kind);
        case AverageModelRoles::GetFirstSample:
            return QVariant(evoked.first);
        case AverageModelRoles::GetLastSample:
            return QVariant(evoked.last);
        case AverageModelRoles::GetNumAverages:
            return QVariant(evoked.nave);
        case AverageModelRoles::GetBaselineText:
            return QVariant(baselineTextForEvoked(evoked));
        case AverageModelRoles::GetAverageData: {
            QVariant v;
            RowVectorPair averagedData;
            averagedData.first = evoked.data.data();
            averagedData.second = evoked.data.cols();
            v.setValue(averagedData);
            return v;
        }
        case AverageModelRoles::GetInfo: {
            QVariant v;
            const Info* fiffInfo = &evoked.info;
            v.setValue(fiffInfo);
            return v;
        }
        case AverageModelRoles::GetTimeData: {
            QVariant v;
            RowVectorPairF timeData;
            timeData.first = evoked.times.data();
            timeData.second = evoked.times.cols();
            v.setValue(timeData);
            return v;
        }
        case AverageModelRoles::GetProjections: {
            QVariant v;
            RowVectorPair projections;
            projections.first = evoked.proj.data();
            projections.second = evoked.proj.cols();
            v.setValue(projections);
            return v;
        }
        default:
            break;
    }

    if (role != Qt::DisplayRole) {
        return QVariant();
    }

    if (index.isValid()) {
        //******** first column (evoked set comment) ********
        if (index.column() == 0) {
            return QString("%1").arg(evoked.comment);
        } //end column check

        //******** second column (kept epochs) ********
        if (index.column() == 1) {
            return QString::number(evoked.nave);
        } //end column check

        //******** third column (baseline window) ********
        if (index.column() == 2) {
            return baselineTextForEvoked(evoked);
        } //end column check

        //******** fourth column (evoked set first sample) ********
        if (index.column() == 3) {
            return QString("%1").arg(evoked.first);
        } //end column check

        //******** fifth column (evoked set last sample) ********
        if (index.column() == 4) {
            return QString("%1").arg(evoked.last);
        } //end column check

        //******** sixth column (evoked set internal data handle) ********
        if (index.column() == 5) {
            return QStringLiteral("data");
        } //end column check
    } // end index.valid() check

    return QVariant();
}


//*************************************************************************************************************

bool AverageModel::insertRows(int position, int span, const QModelIndex& parent)
{
    Q_UNUSED(position);
    Q_UNUSED(span);
    Q_UNUSED(parent);

    return true;
}


//*************************************************************************************************************

bool AverageModel::removeRows(int position, int span, const QModelIndex& parent)
{
    Q_UNUSED(position);
    Q_UNUSED(span);
    Q_UNUSED(parent);

    return true;
}


//*************************************************************************************************************

Qt::ItemFlags AverageModel::flags(const QModelIndex& index) const
{
    Q_UNUSED(index);
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable /*| Qt::ItemIsEditable*/;
}


//*************************************************************************************************************

bool AverageModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    Q_UNUSED(index);
    Q_UNUSED(value);
    Q_UNUSED(role);

    return true;
}


//*************************************************************************************************************

bool AverageModel::loadEvokedData(QFile& qFile)
{
    auto read = read_evokeds(qFile.fileName().toStdU16String());
    if (!read) {
        Log::warning("AverageModel: {}", read.error().what());
        return false;
    }
    return setEvokedData(*read);
}


//*************************************************************************************************************

bool AverageModel::setEvokedData(const EvokedSet& evokedSet)
{
    beginResetModel();

    m_pEvokedDataSet->clear();
    *m_pEvokedDataSet = evokedSet;

    m_bFileloaded = !m_pEvokedDataSet->evoked.empty();

    endResetModel();

    if (!m_bFileloaded) {
        Log::warning("AverageModel: ERROR! Data set does not contain any evoked data!");
        emit fileLoaded(false);
        return false;
    }

    emit fileLoaded(true);
    emit dataChanged(createIndex(0, 0), createIndex(rowCount() - 1, columnCount() - 1));

    return true;
}


//*************************************************************************************************************

bool AverageModel::saveEvokedData(QFile& qFile)
{
    if (!m_bFileloaded || !m_pEvokedDataSet || m_pEvokedDataSet->evoked.empty()) {
        Log::warning("AverageModel: ERROR! No evoked data available for saving.");
        return false;
    }

    const auto saved = write_evokeds(qFile.fileName().toStdU16String(), *m_pEvokedDataSet);
    if (!saved) {
        Log::warning("AverageModel: {}", saved.error().what());
    }
    return saved.has_value();
}


//*************************************************************************************************************

const Evoked* AverageModel::getEvoked(int row) const
{
    if (!m_bFileloaded || !m_pEvokedDataSet || row < 0 || row >= std::ssize(m_pEvokedDataSet->evoked)) {
        return nullptr;
    }

    return &m_pEvokedDataSet->evoked.at(row);
}


//*************************************************************************************************************

const Info AverageModel::getInfo()
{
    return m_pEvokedDataSet->info;
}


//*************************************************************************************************************

void AverageModel::clearModel()
{
    beginResetModel();
    //clear average data model structure
    m_pEvokedDataSet->clear();

    m_bFileloaded = false;

    endResetModel();

    Log::info("AverageModel cleared.");
}
