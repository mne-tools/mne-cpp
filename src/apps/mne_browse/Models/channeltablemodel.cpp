//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     channeltablemodel.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the ChannelTableModel class, adapted from the Qt adapter ChannelInfoModel.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channeltablemodel.h"

#include <mne/core/core.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEBROWSE;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ChannelTableModel::ChannelTableModel(QObject* parent)
: QAbstractTableModel(parent)
, m_table(std::make_shared<mne::viz::ChannelTable>())
{
}

//=============================================================================================================

int ChannelTableModel::rowCount(const QModelIndex& /*parent*/) const
{
    return m_table->row_count();
}

//=============================================================================================================

int ChannelTableModel::columnCount(const QModelIndex& /*parent*/) const
{
    return mne::viz::ChannelTable::column_count;
}

//=============================================================================================================

QVariant ChannelTableModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role == Qt::TextAlignmentRole) {
        return QVariant(Qt::Alignment(Qt::AlignHCenter | Qt::AlignVCenter));
    }
    if (role != Qt::DisplayRole || section < 0) {
        return {};
    }
    if (orientation == Qt::Vertical) {
        return section < m_table->row_count() ? QVariant(QString("Ch %1").arg(section)) : QVariant();
    }
    if (section < mne::viz::ChannelTable::column_count) {
        return QString::fromStdString(mne::viz::ChannelTable::header(static_cast<mne::viz::ChannelTable::Column>(section)));
    }
    return {};
}

//=============================================================================================================

QVariant ChannelTableModel::data(const QModelIndex& index, int role) const
{
    using Column = mne::viz::ChannelTable::Column;
    if (!index.isValid() || index.row() >= m_table->row_count() || index.column() >= mne::viz::ChannelTable::column_count) {
        return {};
    }
    if (role == Qt::TextAlignmentRole) {
        return QVariant(Qt::Alignment(Qt::AlignHCenter | Qt::AlignVCenter));
    }
    if (role != Qt::DisplayRole) {
        return {};
    }
    const int row = index.row();
    switch (static_cast<Column>(index.column())) {
        case Column::Number:
            return row;
        case Column::Bad:
            return m_table->is_bad(row);
        case Column::Compensators:
            return static_cast<int>(m_table->info()->comps.size());
        case Column::ActiveFilter:
            return {};
        default:
            return QString::fromStdString(m_table->text(row, static_cast<Column>(index.column())));
    }
}

//=============================================================================================================

void ChannelTableModel::setInfo(const std::shared_ptr<mne::Info>& info)
{
    beginResetModel();
    m_table->set_info(info);
    endResetModel();
    emit channelsMappedToLayout(m_table->mapped_names());
}

//=============================================================================================================

void ChannelTableModel::setLayout(const std::map<std::string, mne::viz::Point>& layout)
{
    std::map<std::string, std::array<double, 2>> positions;
    for (const auto& [name, point] : layout) {
        positions.emplace(name, std::array<double, 2>{point.x, point.y});
    }
    beginResetModel();
    m_table->set_layout(std::move(positions));
    endResetModel();
    emit channelsMappedToLayout(m_table->mapped_names());
}

//=============================================================================================================

const std::vector<std::string>& ChannelTableModel::getMappedChannelsList() const
{
    return m_table->mapped_names();
}
