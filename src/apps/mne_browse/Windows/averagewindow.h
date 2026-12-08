//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     averagewindow.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @date     October, 2014
 * @version  2.1.0
 * @brief    Contains the declaration of the AverageWindow class.
 */

#ifndef AVERAGEWINDOW_H
#define AVERAGEWINDOW_H

//*************************************************************************************************************
//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ui_averagewindow.h"
#include "../Utils/types.h"
#include "../Models/averagesets.h"
#include "../Delegates/averagedelegate.h"
#include <mne/channels/channels.h>
#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

//*************************************************************************************************************
#include <QAbstractTableModel>
#include <QDockWidget>
#include <QFile>
#include <QAction>
#include <QFileDialog>
#include <QStandardPaths>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>
#include <vector>

class QDoubleSpinBox;

//*************************************************************************************************************
//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne::viz::qt;


//*************************************************************************************************************
//=============================================================================================================
// DEFINE NAMESPACE MNEBROWSE
//=============================================================================================================

namespace MNEBROWSE
{

//=============================================================================================================
/**
 * The item model of the table of evoked responses: the AverageSets in the columns comment, epochs, baseline,
 * first sample, last sample and data.
 */
class AverageModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    /** @param[in] parent   Parent object. */
    explicit AverageModel(QObject* parent = nullptr);

    /**
     * Shows the evoked responses of @p file.
     *
     * @param[in] file     The FIFF file.
     * @param[in] parent   Parent object.
     */
    AverageModel(QFile& file, QObject* parent);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;

    /** @return Whether the evoked responses of @p file could be read. @param[in] file   The FIFF file. */
    bool loadEvokedData(QFile& file);

    /** @return Whether @p evokedSet holds evoked responses. @param[in] evokedSet   The evoked responses. */
    bool setEvokedData(const mne::EvokedSet& evokedSet);

    /** @return Whether the evoked responses were written to @p file. @param[in] file   The FIFF file. */
    bool saveEvokedData(QFile& file);

    /** @return The evoked response of @p row, or nullptr. @param[in] row   Row. */
    const mne::Evoked* getEvoked(int row) const;

    /** @return The measurement info of the set. */
    mne::Info getInfo() const;

    /** @return Whether evoked responses are loaded. */
    bool isFileLoaded() const;

signals:
    /** Evoked responses were loaded (true) or the data held none (false). */
    void fileLoaded(bool loaded);

private:
    bool reset(bool loaded);

    AverageSets m_sets; /**< The evoked responses. */
};


//*************************************************************************************************************
//=============================================================================================================
// DEFINE FORWARD DECLARATIONS
//=============================================================================================================


/**
 * DECLARE CLASS AverageWindow
 *
 * @brief The AverageWindow class provides a dock window for plotting averages.
 */
class AverageWindow : public QDockWidget
{
    Q_OBJECT

public:
    //=========================================================================================================
    /**
     * Constructs a AverageWindow which is a child of parent.
     *
     * @param [in] parent pointer to parent widget; If parent is 0, the new AverageWindow becomes a window. If parent is another widget, AverageWindow becomes a child window inside parent. AverageWindow is deleted when its parent is deleted.
     * @param [in] file default file used to read the evoked data from.
     */
    AverageWindow(QWidget* parent, QFile& file);

    //=========================================================================================================
    /**
     * Constructs a AverageWindow which is a child of parent.
     *
     * @param [in] parent pointer to parent widget; If parent is 0, the new AverageWindow becomes a window. If parent is another widget, AverageWindow becomes a child window inside parent. AverageWindow is deleted when its parent is deleted.
     */
    AverageWindow(QWidget* parent);

    //=========================================================================================================
    /**
     * Constructs a AverageWindow which is a child of parent.
     */
    //    AverageWindow();

    //=========================================================================================================
    /**
     * Destroys the AverageWindow.
     * All AverageWindow's children are deleted first. The application exits if AverageWindow is the main widget.
     */
    ~AverageWindow();

    //=========================================================================================================
    /**
     * Returns the AverageModel of this window
     */
    AverageModel* getAverageModel();

    //=========================================================================================================
    /**
     * Shows the channels picked in the channel selection view, one tile each.
     *
     * @param [in] sensors   The picked sensors with their layout positions.
     */
    void channelSelectionManagerChanged(const std::vector<mne::viz::SensorLayout::Sensor>& sensors);

    //=========================================================================================================
    /**
     * Scales the averaged data according to scaleMap
     *
     * @param [in] scaleMap map with all channel types and their current scaling value
     */
    void scaleAveragedData(const QMap<QString, double>& scaleMap);

    //=========================================================================================================
    /**
     * Scales the averaged data according to scaleMap
     *
     * @param [in] mappedChannelNames all mapped channel names
     */
    void setMappedChannelNames(const std::vector<std::string>& mappedChannelNames);

    //=========================================================================================================
    /**
     * Set the covariance used for whitening butterfly plots.
     *
     * @param covariance the active noise covariance.
     */
    void setNoiseCovariance(const mne::Covariance& covariance);

    //=========================================================================================================
    /**
     * Clear the covariance used for whitening butterfly plots.
     */
    void clearNoiseCovariance();

    //=========================================================================================================
    /**
     * Update whitening settings used by the covariance-aware display paths.
     *
     * @param settings The new whitening settings.
     */
    void setWhiteningSettings(const WhiteningSettings& settings);

    //=========================================================================================================
    /**
     * Returns the current whitening settings.
     *
     * @return Active whitening settings.
     */
    WhiteningSettings whiteningSettings() const;

    //=========================================================================================================
    /**
     * Enable or disable whitening in the butterfly plot.
     *
     * @param enabled true to whiten the butterfly plot.
     */
    void setButterflyWhiteningEnabled(bool enabled);

    //=========================================================================================================
    /**
     * Returns whether butterfly whitening is currently enabled.
     *
     * @return true when whitening is active.
     */
    bool isButterflyWhiteningEnabled() const;

    //=========================================================================================================
    /**
     * Toggle GFP (Global Field Power) overlay in the butterfly plot.
     *
     * @param show true to show GFP.
     */
    void setShowGFP(bool show);

    //=========================================================================================================
    /**
     * Returns whether GFP overlay is currently enabled.
     */
    bool isShowGFP() const;

    //=========================================================================================================
    /**
     * Returns the currently selected evoked-set rows.
     *
     * @return Selected row indices in the loaded-set table.
     */
    QList<int> selectedSetRows() const;

    //=========================================================================================================
    /**
     * Enable or disable the quick "recompute last evoked" action in the average manager.
     *
     * @param available true when a previously used evoked setup is available.
     */
    void setRecomputeAvailable(bool available);

private:
    //=========================================================================================================
    /**
     * called by constructor to perform common initialization step
     */
    void init();

    //=========================================================================================================
    /**
     * inits the model view controller paradigm of this window
     *
     * @param [in] file holds the file which is to be loaded on startup
     */
    void initMVC(QFile& file);

    //=========================================================================================================
    /**
     * inits the model view controller paradigm of this window
     */
    void initMVC();

    //=========================================================================================================
    /**
     * inits the table widgets of this window
     */
    void initTableViewWidgets();

    //=========================================================================================================
    /**
     * inits the average scene of this window
     */
    void initAverageSceneView();

    //=========================================================================================================
    /**
     * Inits all QPushButtons in this window
     */
    void initButtons();

    //=========================================================================================================
    /**
     * Inits all QComboBoxes in this window
     */
    void initComboBoxes();

    //=========================================================================================================
    /**
     * call this function whenever a selection was made in teh evoked data set list
     */
    void onSelectionChanged(const QItemSelection& selected, const QItemSelection& deselected);

    //=========================================================================================================
    /**
     * Rebuild plots from the current selection and display settings.
     */
    void refreshPlots();

    /**
     * Populate the 2D layout scene from evoked channel info.
     * Creates one tile per channel at a position derived from the channel coordinates.
     *
     * @param[in] selectedRows  The currently selected evoked-set model indices.
     * @return true if items were created, false otherwise.
     */
    bool populateLayoutFromEvoked(const QModelIndexList& selectedRows);

    //=========================================================================================================
    /**
     * saves the current layout average plot as png or svg to file
     */
    void exportAverageLayoutPlot();

    //=========================================================================================================
    /**
     * saves the current butterfly average plot as png or svg to file
     */
    void exportAverageButterflyPlot();

    //=========================================================================================================
    /**
     * Asks for an SVG or PNG file and writes a plot to it.
     *
     * @param[in] caption   Caption of the file dialog.
     * @param[in] name      End of the suggested file name.
     * @param[in] figure    The plot.
     */
    void exportFigure(const QString& caption, const QString& name, const mne::viz::DisplayList& figure);

    //=========================================================================================================
    /**
     * Selects all loaded evoked sets so newly loaded/computed data is shown immediately.
     */
    void selectLoadedSets();

    //=========================================================================================================
    /**
     * reimplemented resize event.
     */
    void resizeEvent(QResizeEvent* event);

    std::unique_ptr<Ui::AverageWindow> ui; /**< Pointer to the qt designer generated ui class.*/

    std::shared_ptr<mne::viz::AverageLayoutFigure> m_pAverageLayout; /**< The averages at the sensor positions. */
    std::unique_ptr<mne::viz::FigureView> m_pAverageLayoutView;      /**< Shows the averages in the layout tab, in any backend. */

    std::unique_ptr<mne::viz::ButterflyFigure> m_pButterfly; /**< The averages of the selected sets on top of each other. */
    std::unique_ptr<mne::viz::FigureView> m_pButterflyView;  /**< Shows the butterfly plot, in any backend. */
    std::vector<mne::Evoked> m_butterflyDisplayEvokeds;      /**< The data the butterfly plot reads, one per shown set. */
    std::vector<mne::viz::Color> m_butterflyColors;          /**< 500 random colours, one per channel of a single set. */

    std::vector<std::string> m_mappedChannelNames; /**< List which holds the mapped channel names.*/

    AverageModel* m_pAverageModel;       /**< The QAbstractTable average model being part of the model/view framework of Qt. */
    AverageDelegate* m_pAverageDelegate; /**< The QItemDelegateaverage delegate being part of the model/view framework of Qt. */

    mne::Covariance m_noiseCovariance;               /**< Optional covariance used to whiten butterfly plots. */
    WhiteningSettings m_whiteningSettings;           /**< Whitening controls shared with the covariance manager. */
    std::vector<mne::Evoked> m_layoutDisplayEvokeds; /**< Cached display evokeds so layout plots can reference transformed data. */

signals:
    //=========================================================================================================
    /**
     * Emitted when the user requests a new evoked computation from the average manager UI.
     */
    void addAverageRequested();

    //=========================================================================================================
    /**
     * Emitted when the user requests recomputation with the last-used evoked settings.
     */
    void recomputeAverageRequested();

private:
    QAction* m_pComputeAverageAction = nullptr;   /**< Default evoked-compute action shown by the add button. */
    QAction* m_pRecomputeAverageAction = nullptr; /**< Quick recompute action using the last saved settings. */

    QDoubleSpinBox* m_pSpinGrad = nullptr;
    QDoubleSpinBox* m_pSpinMag = nullptr;
    QDoubleSpinBox* m_pSpinEEG = nullptr;
    bool m_bAutoScaled = false;
    bool m_bButterflyAutoScaled = false;
    bool m_bShowGFP = false;
};

} // NAMESPACE MNEBROWSE

#endif // AVERAGEWINDOW_H
