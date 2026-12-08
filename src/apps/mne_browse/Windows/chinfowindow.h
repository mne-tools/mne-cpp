//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2014-2026 MNE-CPP Authors
 *
 * @file     chinfowindow.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @date     November, 2014
 * @version  2.1.0
 * @brief    Contains the declaration of the ChInfoWindow class.
 */

#ifndef CHINFOWINDOW_H
#define CHINFOWINDOW_H

//*************************************************************************************************************
//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ui_chinfowindow.h"

#include <mne/io/io.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

//*************************************************************************************************************
#include <QDockWidget>
#include <QStandardItemModel>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <memory>
#include <string>
#include <vector>

//*************************************************************************************************************
//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;


//*************************************************************************************************************
//=============================================================================================================
// DEFINE NAMESPACE MNEBROWSE
//=============================================================================================================

namespace MNEBROWSE
{


//*************************************************************************************************************
//=============================================================================================================
// DEFINE FORWARD DECLARATIONS
//=============================================================================================================


/**
 * DECLARE CLASS ChInfoWindow
 *
 * @brief The ChInfoWindow class provides a dock window for informations about every loaded channel.
 */
class ChInfoWindow : public QDockWidget
{
    Q_OBJECT

public:
    //=========================================================================================================
    /**
     * Constructs a ChInfoWindow which is a child of parent.
     *
     * @param [in] parent pointer to parent widget; If parent is 0, the new ChInfoWindow becomes a window. If parent is another widget, ChInfoWindow becomes a child window inside parent. ChInfoWindow is deleted when its parent is deleted.
     */
    ChInfoWindow(QWidget* parent = 0);

    //=========================================================================================================
    /**
     * Destroys the ChInfoWindow.
     * All ChInfoWindow's children are deleted first. The application exits if ChInfoWindow is the main widget.
     */
    ~ChInfoWindow();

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
    const std::vector<std::string>& mappedChannels() const
    {
        return m_table->mapped_names();
    }

    //=========================================================================================================
    /**
     * @return The rows, layout mapping and cell texts of the channels (viz::ChannelTable).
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

    //=========================================================================================================
    /**
     * @return The read-only item model of the channel table, also shown by the filter window.
     */
    QStandardItemModel* tableModel()
    {
        return &m_model;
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
    //=========================================================================================================
    /**
     * Inits all QTableViews of this window.
     *
     */
    void initTableViews();

    //=========================================================================================================
    /**
     * Fills the item model with the cells of the channel table.
     */
    void fillTable();

    std::unique_ptr<Ui::ChInfoWindow> ui; /**< Pointer to the qt designer generated ui class.*/

    std::shared_ptr<mne::viz::ChannelTable> m_table; /**< Rows, layout mapping and cell texts of the channels. */
    QStandardItemModel m_model;                      /**< The table as the views show it. */
};

} // NAMESPACE MNEBROWSE

#endif // CHINFOWINDOW_H
