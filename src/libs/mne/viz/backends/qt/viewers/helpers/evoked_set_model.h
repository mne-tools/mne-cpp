//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     evoked_set_model.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     August 2016
 * @brief    QAbstractTableModel wrapping an EvokedSet so views can render per-condition averages without copying data.
 *
 * EvokedSetModel exposes one row per FIFF channel and one column per
 * condition; each cell yields the underlying time-series view
 * (plus colour / visibility) needed by @ref mne::viz::ButterflyPanel and
 * @ref mne::viz::AverageLayoutPanel. It also propagates baseline-correction,
 * SSP-projection and bad-channel updates so the visualisations stay
 * in sync with the latest pre-processing settings.
 */

#ifndef VIZ_QT_EVOKED_SET_MODEL_H
#define VIZ_QT_EVOKED_SET_MODEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/viz_qt_global.h>
#include <mne/engine/nodes/display_correction.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/io/fiff/fiff_types.h>
#include <mne/viz/panels/average_layout_panel.h>
#include <mne/viz/panels/butterfly_panel.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAbstractTableModel>
#include <QColor>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class EvokedSet;
class Projection;
}

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

//=============================================================================================================
// mne::viz::qt FORWARD DECLARATIONS
//=============================================================================================================

namespace EvokedSetModelRoles
{
enum EvokedSetItemRole
{
    GetAverageData = Qt::UserRole + 1020
};
}

//=============================================================================================================
// DEFINE TYPEDEFS
//=============================================================================================================

typedef Eigen::Matrix<double, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor> MatrixXdR;
typedef std::pair<const double*, int> RowVectorPair;
typedef std::pair<std::string, Eigen::RowVectorXd> AvrTypeRowVector;
typedef std::pair<std::string, mne::viz::qt::RowVectorPair> AvrTypeRowVectorPair;

//=============================================================================================================
/**
 * @brief QAbstractTableModel wrapping an EvokedSet (one row per channel, one column per condition).
 *
 * Propagates baseline-correction, SSP-projection and bad-channel
 * updates so connected views (@ref mne::viz::ButterflyPanel,
 * @ref mne::viz::AverageLayoutPanel) stay in sync with the latest
 * pre-processing settings.
 */
class VIZQTSHARED_EXPORT EvokedSetModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    //=========================================================================================================
    /**
     * Constructs an real-time multi sample array table model for the given parent.
     *
     * @param[in] parent     parent of the table model.
     */
    EvokedSetModel(QObject* parent = 0);

    ~EvokedSetModel();

    //=========================================================================================================
    /**
     * Returns whether this class is initalized.
     *
     * @return Flag specifying whether this class is initalized.
     */
    bool isInit() const;

    //=========================================================================================================
    /**
     * Returns the number of samples.
     *
     * @return The number of samples.
     */
    qint32 getNumSamples() const;

    //=========================================================================================================
    /**
     * Returns the number of rows under the given parent. When the parent is valid it means that rowCount is returning the number of children of parent.
     *
     * @param[in] parent     not used.
     *
     * @return number of rows.
     */
    virtual int rowCount(const QModelIndex& parent = QModelIndex()) const;

    //=========================================================================================================
    /**
     * Returns the number of columns for the children of the given parent.
     *
     * @param[in] parent     not used.
     *
     * @return number of columns.
     */
    virtual int columnCount(const QModelIndex& parent = QModelIndex()) const;

    //=========================================================================================================
    /**
     * Data for the row and column and given display role
     *
     * @param[in] row       index row.
     * @param[in] column    index column.
     * @param[in] role      display role to access.
     *
     * @return the accessed data.
     */
    QVariant data(int row,
                  int column,
                  int role = Qt::DisplayRole) const;

    //=========================================================================================================
    /**
     * Returns the data stored under the given role for the item referred to by the index.
     *
     * @param[in] index      determines item location.
     * @param[in] role       role to return.
     *
     * @return accessed data.
     */
    virtual QVariant data(const QModelIndex& index,
                          int role = Qt::DisplayRole) const;

    //=========================================================================================================
    /**
     * Returns the data for the given role and section in the header with the specified orientation.
     *
     * @param[in] section        For horizontal headers, the section number corresponds to the column number. Similarly, for vertical headers, the section number corresponds to the row number.
     * @param[in] orientation    Qt::Horizontal or Qt::Vertical.
     * @param[in] role           role to show.
     *
     * @return accessed eader data.
     */
    virtual QVariant headerData(int section,
                                Qt::Orientation orientation,
                                int role = Qt::DisplayRole) const;

    void init();

    //=========================================================================================================
    /**
     * Sets corresponding evoked set
     *
     * @param[in] pEvokedSet      The evoked set.
     */
    void setEvokedSet(std::shared_ptr<mne::EvokedSet> pEvokedSet);

    //=========================================================================================================
    std::shared_ptr<mne::EvokedSet> getEvokedSet();

    //=========================================================================================================
    /**
     * Update stored data
     */
    void updateData();

    //=========================================================================================================
    /**
     * Get the current average colors
     *
     * @return Pointer to the current average colors.
     */
    std::shared_ptr<std::map<std::string, QColor>> getAverageColor() const;

    //=========================================================================================================
    /**
     * Get the current average activations
     *
     * @return Pointer to the current average activations.
     */
    std::shared_ptr<std::map<std::string, bool>> getAverageActivation() const;

    //=========================================================================================================
    /**
     * Set the average colors
     *
     * @param[in] qMapAverageColor      Pointer to the new average colors.
     */
    void setAverageColor(const std::shared_ptr<std::map<std::string, QColor>>& qMapAverageColor);

    //=========================================================================================================
    /**
     * Set the average activations
     *
     * @param[in] qMapAverageActivation      Pointer to the new average activations.
     */
    void setAverageActivation(const std::shared_ptr<std::map<std::string, bool>>& qMapAverageActivation);

    //=========================================================================================================
    /**
     * Returns the kind of a given channel number
     *
     * @param[in] row    row number which correspodns to a given channel.
     *
     * @return kind of given channel number.
     */
    mne::fiff_int_t getKind(qint32 row) const;

    //=========================================================================================================
    /**
     * Returns true or fals whether the provided channel is bad.
     *
     * @param[in] row    row number which correspodns to a given channel.
     *
     * @return Returns true or fals whether the provided channel is bad.
     */
    bool getIsChannelBad(qint32 row) const;

    //=========================================================================================================
    /**
     * Returns the unit of a given channel number
     *
     * @param[in] row    row number which correspodns to a given channel.
     *
     * @return unit of given channel number.
     */
    mne::fiff_int_t getUnit(qint32 row) const;

    //=========================================================================================================
    /**
     * Returns the coil type of a given channel number
     *
     * @param[in] row    row number which correspodns to a given channel.
     *
     * @return coil type of given channel number.
     */
    mne::fiff_int_t getCoil(qint32 row) const;

    //=========================================================================================================
    /**
     * Returns a map which conatins the channel idx and its corresponding selection status
     *
     * @return the channel idx to selection status.
     */
    const std::map<int, int>& getIdxSelMap() const;

    //=========================================================================================================
    /**
     * Returns the current number for the time spacers
     *
     * @return the current number for the time spacers.
     */
    int getNumberOfTimeSpacers() const;

    //=========================================================================================================
    /**
     * Returns the current baseline information
     *
     * @return the current baseline information as a from to pair in seconds.
     */
    std::pair<float, float> getBaselineInfo() const;

    //=========================================================================================================
    /**
     * Returns the current number of stored averages
     *
     * @return the current number of stored averages.
     */
    int getNumAverages() const;

    //=========================================================================================================
    /**
     * Returns the number of pre-stimulus samples
     *
     * @return the number of pre-stimulus samples.
     */
    qint32 getNumPreStimSamples() const;

    //=========================================================================================================
    /**
     * The averages as an average layout shows them: the shown data of each average (frozen while frozen), the
     * first sample relative to the stimulus and the bad channels.
     *
     * @return The averages; their data stay valid until the model's data change.
     *
     * @since 3.0.0
     */
    viz::EvokedAverages evokedAverages() const;

    //=========================================================================================================
    /**
     * The time axis as a butterfly plot shows it: the samples, the stimulus, the baseline, the time spacers and
     * whether the data are frozen.
     *
     * @return The time axis.
     *
     * @since 3.0.0
     */
    viz::ButterflyFigure::Timing butterflyTiming() const;

    //=========================================================================================================
    /**
     * Returns the current sampling frequency
     *
     * @return the current sampling frequency.
     */
    float getSamplingFrequency() const;

    //=========================================================================================================
    /**
     * Selects the given list of channel indeces and unselect all other channels
     *
     * @param[in] selection      channel index list to select.
     */
    void selectRows(const std::vector<int>& selection);

    //=========================================================================================================
    /**
     * Resets the current selection (selects all channels)
     */
    void resetSelection();

    //=========================================================================================================
    /**
     * Returns the number of vertical lines (one per second)
     *
     * @return number of vertical lines.
     */
    qint32 numVLines() const;

    //=========================================================================================================
    /**
     * Returns current freezing status
     *
     * @return the current freezing status.
     */
    bool isFreezed() const;

    //=========================================================================================================
    /**
     * Update projections
     *
     * @param[in] projs  SSP projectors to store in the evoked set info and build the projection matrix from.
     */
    void updateProjection(const std::vector<mne::Projection>& projs);

    //=========================================================================================================
    /**
     * Update the compensator
     *
     * @param[in] to    Compensator to use in fiff constant format Compensation.kind (NOT Compensation.ctfkind).
     */
    void updateCompensator(int to);

    //=========================================================================================================
    /**
     * Toggle freeze for all channels when a channel is double clicked
     */
    void toggleFreeze();

private:
    std::shared_ptr<mne::EvokedSet> m_pEvokedSet; /**< The evoked set measurement. */

    std::map<int, int> m_qMapIdxRowSelection;                                /**< Selection mapping.*/
    std::shared_ptr<std::map<std::string, QColor>> m_qMapAverageColor;       /**< Average colors. */
    std::shared_ptr<std::map<std::string, bool>> m_qMapAverageActivation;    /**< Average activation status. */
    std::shared_ptr<std::map<std::string, QColor>> m_qMapAverageColorOld;    /**< Average colors. */
    std::shared_ptr<std::map<std::string, bool>> m_qMapAverageActivationOld; /**< Average activation status. */

    std::vector<Eigen::MatrixXd> m_matData;       /**< List that holds the data*/
    std::vector<Eigen::MatrixXd> m_matDataFreeze; /**< List that holds the data when freezed*/
    std::vector<std::string> m_lAvrTypes;         /**< The average types. */
    std::vector<std::string> m_lAvrTypesFreeze;   /**< The average types of m_matDataFreeze. */

    mne::DisplayCorrection m_correction; /**< SSP projector and compensator. */

    std::pair<float, float> m_pairBaseline; /**< Baseline information. */

    bool m_bIsInit;    /**< Init flag. */
    bool m_bIsFreezed; /**< Display is freezed. */
    float m_fSps;      /**< Sampling rate. */

signals:
    //=========================================================================================================
    /**
     * Emmited when new selcetion was made
     *
     * @param[in] selection     list of all selected channels.
     */
    void newSelection(const std::vector<int>& selection);

    //=========================================================================================================
    /**
     * Emmited when new average color is available
     *
     * @param[in] qMapAverageColor     the average color map.
     */
    void newAverageColorMap(const std::shared_ptr<std::map<std::string, QColor>>& qMapAverageColor);

    //=========================================================================================================
    /**
     * Emmited when new average activation is available
     *
     * @param[in] qMapAverageActivation     the average activation map.
     */
    void newAverageActivationMap(const std::shared_ptr<std::map<std::string, bool>>& qMapAverageActivation);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // NAMESPACE

#endif // VIZ_QT_EVOKED_SET_MODEL_H
