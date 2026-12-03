//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *

 * @file     epochwindow.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @version  2.1.0
 * @date     March, 2026
 *
 * @brief    Definition of the EpochWindow class.
 */

//*************************************************************************************************************
//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "epochwindow.h"

#include "mainwindow.h"

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAction>
#include <QCheckBox>
#include <QEvent>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QSignalBlocker>
#include <QTableView>
#include <QToolBar>
#include <QVBoxLayout>
#include <QWidget>

using namespace MNEBROWSE;

//=============================================================================================================
// EpochModel
//=============================================================================================================

EpochModel::EpochModel(QObject* parent)
: QAbstractTableModel(parent)
{
}

//=============================================================================================================

int EpochModel::rowCount(const QModelIndex& /*parent*/) const
{
    return m_review.size();
}

//=============================================================================================================

int EpochModel::columnCount(const QModelIndex& /*parent*/) const
{
    return 6;
}

//=============================================================================================================

QVariant EpochModel::headerData(int section, Qt::Orientation orientation, int role) const
{
    if (role == Qt::TextAlignmentRole) {
        return QVariant(Qt::AlignHCenter | Qt::AlignVCenter);
    }
    if (role != Qt::DisplayRole) {
        return QVariant();
    }
    if (orientation == Qt::Vertical) {
        return QStringLiteral("Epoch %1").arg(section);
    }
    switch (section) {
        case 0:
            return QStringLiteral("Use");
        case 1:
            return QStringLiteral("Event");
        case 2:
            return QStringLiteral("Sample");
        case 3:
            return QStringLiteral("Time (s)");
        case 4:
            return QStringLiteral("Auto Reject");
        case 5:
            return QStringLiteral("Status");
        default:
            break;
    }
    return QVariant();
}

//=============================================================================================================

QVariant EpochModel::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_review.size()) {
        return QVariant();
    }
    const EpochReview::Entry& entry = m_review.entry(index.row());
    if (role == Qt::TextAlignmentRole) {
        return QVariant(Qt::AlignCenter | Qt::AlignVCenter);
    }
    if (index.column() == 0 && role == Qt::CheckStateRole) {
        return m_review.isIncluded(index.row()) ? Qt::Checked : Qt::Unchecked;
    }
    if (role == Qt::DisplayRole) {
        switch (index.column()) {
            case 1:
                return entry.eventCode;
            case 2:
                return entry.sample;
            case 3:
                return QString::number(entry.timeSeconds, 'f', 3);
            case 4:
                return entry.epoch && entry.epoch->bReject ? QStringLiteral("yes") : QStringLiteral("no");
            case 5:
                return QString::fromStdString(m_review.statusText(index.row()));
            default:
                break;
        }
    }
    return QVariant();
}

//=============================================================================================================

bool EpochModel::setData(const QModelIndex& index, const QVariant& value, int role)
{
    if (!index.isValid() || index.column() != 0 || role != Qt::CheckStateRole) {
        return false;
    }
    if (!m_review.setIncluded(index.row(), value.toInt() == Qt::Checked)) {
        return false;
    }
    emit dataChanged(createIndex(index.row(), 0), createIndex(index.row(), columnCount() - 1), {Qt::DisplayRole, Qt::CheckStateRole});
    emit epochsChanged();
    return true;
}

//=============================================================================================================

Qt::ItemFlags EpochModel::flags(const QModelIndex& index) const
{
    if (!index.isValid()) {
        return Qt::NoItemFlags;
    }
    Qt::ItemFlags itemFlags = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (index.column() == 0 && m_review.canToggle(index.row())) {
        itemFlags |= Qt::ItemIsUserCheckable;
    }
    return itemFlags;
}

//=============================================================================================================

void EpochModel::setEpochs(const QList<mne::Epochs>& epochLists, const QList<int>& eventCodes, int firstSample, float sfreq)
{
    beginResetModel();
    m_review.setEpochs(std::vector<mne::Epochs>(epochLists.begin(), epochLists.end()), std::vector<int>(eventCodes.begin(), eventCodes.end()),
                       firstSample, sfreq);
    endResetModel();
    emit epochsChanged();
}

//=============================================================================================================

void EpochModel::clearModel()
{
    beginResetModel();
    m_review.clear();
    endResetModel();
    emit epochsChanged();
}

//=============================================================================================================

void EpochModel::setRespectAutoRejects(bool respectAutoRejects)
{
    if (!m_review.setRespectAutoRejects(respectAutoRejects)) {
        return;
    }
    if (m_review.size() > 0) {
        emitAllChanged();
    }
    emit epochsChanged();
}

//=============================================================================================================

bool EpochModel::respectAutoRejects() const
{
    return m_review.respectAutoRejects();
}

//=============================================================================================================

void EpochModel::resetManualExclusions()
{
    if (!m_review.resetManualExclusions()) {
        return;
    }
    emitAllChanged();
    emit epochsChanged();
}

//=============================================================================================================

int EpochModel::sampleAt(int row) const
{
    return m_review.sampleAt(row);
}

//=============================================================================================================

QString EpochModel::summaryText() const
{
    return QString::fromStdString(m_review.summaryText());
}

//=============================================================================================================

QVector<double> EpochModel::ptpAmplitudes() const
{
    const std::vector<double> amplitudes = m_review.ptpAmplitudes();
    return QVector<double>(amplitudes.begin(), amplitudes.end());
}

//=============================================================================================================

void EpochModel::emitAllChanged()
{
    emit dataChanged(createIndex(0, 0), createIndex(m_review.size() - 1, columnCount() - 1), {Qt::DisplayRole, Qt::CheckStateRole});
}

//=============================================================================================================
// EpochWindow
//=============================================================================================================

EpochWindow::EpochWindow(QWidget* parent)
: QDockWidget(parent)
, m_pMainWindow(static_cast<MainWindow*>(parent))
, m_pEpochModel(new EpochModel(this))
{
    setupUi();
}

//=============================================================================================================

EpochWindow::~EpochWindow() = default;

//=============================================================================================================

void EpochWindow::init()
{
    initTable();
    initToolBar();
    updateSummary();
}

//=============================================================================================================

EpochModel* EpochWindow::getEpochModel() const
{
    return m_pEpochModel;
}

//=============================================================================================================

void EpochWindow::setRespectAutoRejects(bool enabled)
{
    if (!m_pAutoRejectCheckBox) {
        return;
    }

    QSignalBlocker blocker(m_pAutoRejectCheckBox);
    m_pAutoRejectCheckBox->setChecked(enabled);
    m_pEpochModel->setRespectAutoRejects(enabled);
}

//=============================================================================================================

void EpochWindow::refreshFromModel()
{
    if (m_pTableView) {
        m_pTableView->resizeColumnsToContents();
    }

    updateSummary();
}

//=============================================================================================================

bool EpochWindow::event(QEvent* event)
{
    if (event->type() == QEvent::KeyPress && m_pTableView && m_pTableView->hasFocus()) {
        QKeyEvent* keyEvent = static_cast<QKeyEvent*>(event);
        if (keyEvent->key() == Qt::Key_Space) {
            const QModelIndex current = m_pTableView->currentIndex();
            if (current.isValid()) {
                const QModelIndex checkboxIndex = m_pEpochModel->index(current.row(), 0);
                const bool checked =
                    m_pEpochModel->data(checkboxIndex, Qt::CheckStateRole).toInt() == Qt::Checked;
                m_pEpochModel->setData(checkboxIndex,
                                       checked ? Qt::Unchecked : Qt::Checked,
                                       Qt::CheckStateRole);
                return true;
            }
        }
    }

    return QDockWidget::event(event);
}

//=============================================================================================================

void EpochWindow::setupUi()
{
    setWindowTitle(QStringLiteral("Epoch Manager"));
    setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea | Qt::BottomDockWidgetArea);

    m_pContents = new QWidget(this);
    m_pLayout = new QVBoxLayout(m_pContents);
    m_pLayout->setContentsMargins(6, 6, 6, 6);
    m_pLayout->setSpacing(6);

    m_pHintLabel = new QLabel(QStringLiteral("Review automatically detected epochs, exclude individual trials, and the evoked view updates immediately."), m_pContents);
    m_pHintLabel->setWordWrap(true);
    m_pLayout->addWidget(m_pHintLabel);

    m_pAutoRejectCheckBox = new QCheckBox(QStringLiteral("Honor automatic artifact rejection"), m_pContents);
    m_pAutoRejectCheckBox->setChecked(true);
    m_pLayout->addWidget(m_pAutoRejectCheckBox);

    m_pSummaryLabel = new QLabel(m_pContents);
    m_pSummaryLabel->setWordWrap(true);
    m_pLayout->addWidget(m_pSummaryLabel);

    m_pTableView = new QTableView(m_pContents);
    m_pLayout->addWidget(m_pTableView, 1);

    setWidget(m_pContents);
}

//=============================================================================================================

void EpochWindow::initTable()
{
    m_pTableView->setModel(m_pEpochModel);
    m_pTableView->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_pTableView->setSelectionMode(QAbstractItemView::SingleSelection);
    m_pTableView->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_pTableView->horizontalHeader()->setStretchLastSection(true);
    m_pTableView->verticalHeader()->setVisible(false);
    m_pTableView->resizeColumnsToContents();

    connect(m_pTableView->selectionModel(), &QItemSelectionModel::currentRowChanged,
            this, &EpochWindow::jumpToEpoch);

    connect(m_pEpochModel, &EpochModel::epochsChanged, this, [this]() {
        if (m_pTableView) {
            m_pTableView->resizeColumnsToContents();
        }
        updateSummary();
    });

    connect(m_pAutoRejectCheckBox, &QCheckBox::toggled,
            m_pEpochModel, &EpochModel::setRespectAutoRejects);
}

//=============================================================================================================

void EpochWindow::initToolBar()
{
    m_pToolBar = new QToolBar(this);
    m_pToolBar->setMovable(false);

    QAction* resetManualAction = new QAction(tr("Reset manual exclusions"), this);
    connect(resetManualAction, &QAction::triggered,
            this, &EpochWindow::resetManualExclusions);
    m_pToolBar->addAction(resetManualAction);

    m_pLayout->insertWidget(3, m_pToolBar);
}

//=============================================================================================================

void EpochWindow::updateSummary()
{
    if (!m_pSummaryLabel) {
        return;
    }

    m_pSummaryLabel->setText(m_pEpochModel->summaryText());
}

//=============================================================================================================

void EpochWindow::resetManualExclusions()
{
    m_pEpochModel->resetManualExclusions();
}

//=============================================================================================================

void EpochWindow::jumpToEpoch(const QModelIndex& current, const QModelIndex& previous)
{
    Q_UNUSED(previous)

    if (!current.isValid() || !m_pMainWindow || !m_pMainWindow->dataWindow() || !m_pMainWindow->dataWindow()->getRawView()) {
        return;
    }

    m_pMainWindow->dataWindow()->getRawView()->scrollToSample(m_pEpochModel->sampleAt(current.row()), true);
}
