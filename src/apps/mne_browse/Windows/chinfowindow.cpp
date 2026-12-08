//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     chinfowindow.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @date     November, 2014
 * @version  2.1.0
 * @brief    Definition of the ChInfoWindow class.
 */

//*************************************************************************************************************
//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "chinfowindow.h"

#include <mne/core/core.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <memory>
#include <utility>

//*************************************************************************************************************
//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEBROWSE;


//*************************************************************************************************************
//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ChInfoWindow::ChInfoWindow(QWidget* parent)
: QDockWidget(parent)
, ui(new Ui::ChInfoWindow)
, m_table(std::make_shared<mne::viz::ChannelTable>())
{
    ui->setupUi(this);

    initTableViews();
}


//*************************************************************************************************************

ChInfoWindow::~ChInfoWindow()
{
}


//*************************************************************************************************************

void ChInfoWindow::initTableViews()
{
    ui->m_tableView_chInfos->setModel(&m_model);
    ui->m_tableView_chInfos->verticalHeader()->setVisible(false);
    fillTable();
}


//*************************************************************************************************************

void ChInfoWindow::setInfo(const std::shared_ptr<mne::Info>& info)
{
    m_table->set_info(info);
    fillTable();
    emit channelsMappedToLayout(m_table->mapped_names());
}


//*************************************************************************************************************

void ChInfoWindow::setLayout(const std::map<std::string, mne::viz::Point>& layout)
{
    std::map<std::string, std::array<double, 2>> positions;
    for (const auto& [name, point] : layout) {
        positions.emplace(name, std::array<double, 2>{point.x, point.y});
    }
    m_table->set_layout(std::move(positions));
    fillTable();
    emit channelsMappedToLayout(m_table->mapped_names());
}


//*************************************************************************************************************

void ChInfoWindow::fillTable()
{
    using Column = mne::viz::ChannelTable::Column;
    m_model.clear();
    QStringList headers;
    for (int column = 0; column < mne::viz::ChannelTable::column_count; ++column) {
        headers.append(QString::fromStdString(mne::viz::ChannelTable::header(static_cast<Column>(column))));
    }
    m_model.setHorizontalHeaderLabels(headers);
    m_model.setRowCount(m_table->row_count());
    for (int row = 0; row < m_table->row_count(); ++row) {
        for (int column = 0; column < mne::viz::ChannelTable::column_count; ++column) {
            m_model.setItem(row, column, new QStandardItem(QString::fromStdString(m_table->text(row, static_cast<Column>(column)))));
            auto* item = m_model.item(row, column);
            item->setTextAlignment(Qt::AlignCenter);
            item->setEditable(false);
        }
    }
    ui->m_tableView_chInfos->resizeColumnsToContents();
}
