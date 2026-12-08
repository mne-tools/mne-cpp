//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     channeltablemodel.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The channel table of MNE Browse: viz::ChannelTable as the item model of its channel info and filter
 *           tables. Replaces mne_browse's use of the Qt adapter ChannelInfoModel of mne_viz_qt.
 */

#ifndef MNEBROWSE_CHANNELTABLEMODEL_H
#define MNEBROWSE_CHANNELTABLEMODEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/viz.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAbstractTableModel>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE MNEBROWSE
//=============================================================================================================

namespace MNEBROWSE
{

//=============================================================================================================
/**
 * The channels of the measurement info with their layout mapping, one row per channel and the columns of
 * viz::ChannelTable, shown read-only by the QTableViews of MNE Browse. The channel selection panel reads the same
 * table (table()).
 */
class ChannelTableModel : public QAbstractTableModel
{
    Q_OBJECT

public:
    //=========================================================================================================
    /**
     * Constructs an empty table.
     *
     * @param[in] parent   The parent object.
     */
    explicit ChannelTableModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

    //=========================================================================================================
    /**
     * Shows the channels of a measurement info, mapped to the current layout.
     *
     * @param[in] info   The measurement info.
     */
    void setInfo(const std::shared_ptr<mne::Info>& info);

    //=========================================================================================================
    /**
     * Maps the channels to a layout.
     *
     * @param[in] layout   Layout positions by channel name.
     */
    void setLayout(const std::map<std::string, mne::viz::Point>& layout);

    //=========================================================================================================
    /**
     * @return The channel names as mapped to the layout.
     */
    const std::vector<std::string>& getMappedChannelsList() const;

    //=========================================================================================================
    /**
     * @return The rows, layout mapping and cell texts.
     */
    const mne::viz::ChannelTable& table() const
    {
        return *m_table;
    }

    //=========================================================================================================
    /**
     * @return The rows, shared, e.g. for viz::ChannelSelectionPanel::set_channel_table().
     */
    std::shared_ptr<const mne::viz::ChannelTable> sharedTable() const
    {
        return m_table;
    }

signals:
    //=========================================================================================================
    /**
     * Emitted when the channels were mapped to a layout or a new measurement info.
     *
     * @param[in] mappedLayoutChNames   The channel names as mapped to the layout.
     */
    void channelsMappedToLayout(const std::vector<std::string>& mappedLayoutChNames);

private:
    std::shared_ptr<mne::viz::ChannelTable> m_table; /**< Rows, layout mapping and cell contents. */
};

} // namespace MNEBROWSE

#endif // MNEBROWSE_CHANNELTABLEMODEL_H
