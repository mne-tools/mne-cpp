//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *

 * @file     epochwindow.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 *
 * @version  2.1.0
 * @date     March, 2026
 *
 * @brief    Dock window that manages reviewed averaging epochs.
 */

#ifndef EPOCHWINDOW_H
#define EPOCHWINDOW_H

//*************************************************************************************************************
//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../Models/epochreview.h"

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAbstractTableModel>
#include <QDockWidget>
#include <QList>
#include <QVector>

class QCheckBox;
class QLabel;
class QTableView;
class QToolBar;
class QVBoxLayout;
class QWidget;

namespace MNEBROWSE
{

class MainWindow;

//=============================================================================================================
/**
 * The item model of the epoch table: the EpochReview of the epochs in the columns use, event, sample, time,
 * auto reject and status; the check box of the first column includes or excludes an epoch by hand.
 */
class EpochModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    /** @param[in] parent   Parent object. */
    explicit EpochModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role = Qt::EditRole) override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

    /**
     * Replaces the epochs; see EpochReview::setEpochs().
     *
     * @param[in] epochLists    One list of epochs per event code.
     * @param[in] eventCodes    The event code of each list.
     * @param[in] firstSample   First sample of the raw file.
     * @param[in] sfreq         Sampling frequency in Hz.
     */
    void setEpochs(const QList<mne::Epochs>& epochLists, const QList<int>& eventCodes, int firstSample, float sfreq);

    /** Removes all epochs. */
    void clearModel();

    /** @param[in] respectAutoRejects   Whether automatically rejected epochs stay excluded. */
    void setRespectAutoRejects(bool respectAutoRejects);

    /** @return Whether automatically rejected epochs stay excluded. */
    bool respectAutoRejects() const;

    /** Includes every epoch excluded by hand again. */
    void resetManualExclusions();

    /** @return The absolute trigger sample of @p row. @param[in] row   Row. */
    int sampleAt(int row) const;

    /** @return The summary line of the review. */
    QString summaryText() const;

    /** @return The peak-to-peak amplitude of every contributing epoch. */
    QVector<double> ptpAmplitudes() const;

signals:
    /** The epochs or their inclusion changed. */
    void epochsChanged();

private:
    void emitAllChanged();

    EpochReview m_review; /**< The epochs and their inclusion. */
};

class EpochWindow : public QDockWidget
{
    Q_OBJECT

public:
    explicit EpochWindow(QWidget* parent = nullptr);
    ~EpochWindow() override;

    void init();

    EpochModel* getEpochModel() const;

    void setRespectAutoRejects(bool enabled);
    void refreshFromModel();

protected:
    bool event(QEvent* event) override;

private:
    void setupUi();
    void initTable();
    void initToolBar();
    void updateSummary();

private slots:
    void resetManualExclusions();
    void jumpToEpoch(const QModelIndex& current, const QModelIndex& previous);

private:
    MainWindow* m_pMainWindow = nullptr;
    QWidget* m_pContents = nullptr;
    QVBoxLayout* m_pLayout = nullptr;
    QLabel* m_pHintLabel = nullptr;
    QCheckBox* m_pAutoRejectCheckBox = nullptr;
    QLabel* m_pSummaryLabel = nullptr;
    QToolBar* m_pToolBar = nullptr;
    QTableView* m_pTableView = nullptr;
    EpochModel* m_pEpochModel = nullptr;
};

} // namespace MNEBROWSE

#endif // EPOCHWINDOW_H
