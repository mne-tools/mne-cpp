//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     datamanager.h
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Simon Heinke <Simon.Heinke@tu-ilmenau.de>
 * @since    0.1.0
 * @date     August, 2018
 * @brief    Contains the declaration of the DataManager class.
 */

#ifndef DATAMANAGER_H
#define DATAMANAGER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "datamanager_global.h"
#include <anShared/Plugins/abstractplugin.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtWidgets>
#include <QtCore/QtPlugin>
#include <QDebug>
#include <QPointer>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne::analyze
{
class Communicator;
}

namespace mne::viz
{
class BidsPanel;
}

namespace mne::viz::qt
{
class BidsViewModel;
}

//=============================================================================================================
// DEFINE NAMESPACE SURFERPLUGIN
//=============================================================================================================

namespace DATAMANAGERPLUGIN
{

//=============================================================================================================
/**
 * DataManager Plugin
 *
 * @brief The DataManager class provides a view with all currently loaded models.
 */
class DATAMANAGERSHARED_EXPORT DataManager : public mne::analyze::AbstractPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "ansharedlib/1.0" FILE "datamanager.json") //New Qt5 Plugin system replaces Q_EXPORT_PLUGIN2 macro
    // Use the Q_INTERFACES() macro to tell Qt's meta-object system about the interfaces
    Q_INTERFACES(mne::analyze::AbstractPlugin)

public:
    //=========================================================================================================
    /**
     * Constructs a DataManager.
     */
    DataManager();

    //=========================================================================================================
    /**
     * Destroys the DataManager.
     */
    virtual ~DataManager() override;

    // AbstractPlugin functions
    virtual QSharedPointer<AbstractPlugin> clone() const override;
    virtual void init() override;
    virtual void unload() override;
    virtual QString getName() const override;
    virtual QMenu* getMenu() override;
    virtual QDockWidget* getControl() override;
    virtual QWidget* getView() override;
    virtual QString getBuildInfo() override;
    virtual void handleEvent(QSharedPointer<mne::analyze::Event> e) override;
    virtual QVector<mne::analyze::EVENT_TYPE> getEventSubscriptions() const override;

private:
    //=========================================================================================================
    /**
     * @param[in] node   A node of the data model's BidsTree.
     *
     * @return Its index in the data model; invalid for unknown nodes.
     */
    QModelIndex indexOf(int node) const;

    //=========================================================================================================
    /**
     * Stores the selected item in AnalyzeData and publishes the model it carries.
     *
     * @param[in] node   The selected node of the data model's BidsTree.
     */
    void onNodeSelected(int node);

    QPointer<mne::analyze::Communicator> m_pCommu;
    QPointer<mne::viz::qt::BidsViewModel> m_pModel; /**< The data model of AnalyzeData. */
    std::shared_ptr<mne::viz::BidsPanel> m_pPanel;  /**< The panel browsing the data model. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

} // NAMESPACE

#endif // DATAMANAGER_H
