//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     channelselection.h
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.5
 * @date     July, 2020
 * @brief    Contains the declaration of the ChannelSelection class.
 */

#ifndef CHANNELSELECTION_H
#define CHANNELSELECTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "channelselection_global.h"
#include <anShared/Plugins/abstractplugin.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtWidgets>
#include <QtCore/QtPlugin>
#include <QDebug>
#include <QPointer>
#include <QHBoxLayout>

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
class AbstractModel;
}

namespace mne::viz
{
class ApplyToPanel;
class ChannelSelectionPanel;
}

namespace mne::viz::qt
{
class PanelWidget;
class ChannelInfoModel;
class SelectionItem;
}

namespace mne
{
class Info;
}

//=============================================================================================================
// DEFINE NAMESPACE SURFERPLUGIN
//=============================================================================================================

namespace CHANNELSELECTIONPLUGIN
{

//=============================================================================================================
/**
 * channelselection Plugin
 *
 * @brief The channelselection class provides a view with all currently loaded models.
 */
class CHANNELSELECTIONSHARED_EXPORT ChannelSelection : public mne::analyze::AbstractPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "ansharedlib/1.0" FILE "channelselection.json") //New Qt5 Plugin system replaces Q_EXPORT_PLUGIN2 macro
    // Use the Q_INTERFACES() macro to tell Qt's meta-object system about the interfaces
    Q_INTERFACES(mne::analyze::AbstractPlugin)

public:
    //=========================================================================================================
    /**
     * Constructs a channelselection.
     */
    ChannelSelection();

    //=========================================================================================================
    /**
     * Destroys the channelselection.
     */
    virtual ~ChannelSelection() override;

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

private slots:
    //=========================================================================================================
    /**
     * Stores the picked channels with their numbers in the loaded data and sends them to the event manager.
     *
     * @param[in] selection     The channels picked in the channel selection view.
     */
    void onSelectionChanged(const mne::viz::qt::SelectionItem& selection);

private:
    //=========================================================================================================
    /**
     * Receives new model and updates stored Info
     *
     * @param[in] pNewModel    new loaded model.
     */
    void onModelChanged(QSharedPointer<mne::analyze::AbstractModel> pNewModel);

    //=========================================================================================================
    /**
     * Handles clearing view if currently used model is being removed
     *
     * @param[in] pRemovedModel    Pointer to model being removed.
     */
    void onModelRemoved(QSharedPointer<mne::analyze::AbstractModel> pRemovedModel);

    //=========================================================================================================
    /**
     * Sets up channel info model and Channel selection view / subsequently updates with new fiff info
     *
     * @param[in] pInfo    Info for currently loaded file.
     */
    void setFiffSettings(std::shared_ptr<mne::Info> pInfo);

    QPointer<mne::analyze::Communicator> m_pCommu; /**< To broadcast signals. */

    std::unique_ptr<mne::viz::qt::SelectionItem> m_pSelectionItem; /**< The selection received from the channel selection view, published to the other plugins. */

    std::shared_ptr<mne::viz::ChannelSelectionPanel> m_pChannelSelection; /**< Picks the channels to be displayed. */
    QPointer<mne::viz::qt::PanelWidget> m_pChannelSelectionView;          /**< Controls of the channel selection, owned by the control widget; its layout figure sits in the view. */
    std::shared_ptr<mne::viz::qt::ChannelInfoModel> m_pChannelInfoModel;  /**< Hold channel info - needed to initialize channelselectionview. */
    std::shared_ptr<mne::Info> m_pInfo;                                   /**< Hold Information baout currently loaded file. */

    std::shared_ptr<mne::viz::ApplyToPanel> m_pApplyTo; /**< Chooses the views the selection applies to. */

    QHBoxLayout* m_pViewLayout;    /**< Holds the view portion of the channel selection to be displayed. */
    QVBoxLayout* m_pControlLayout; /**< Holds the control portion of the channel selection to be displayed. */

    bool m_bIsInit; /**< Whether channelselectionview and channelinfomodel have been initialized. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

} // NAMESPACE

#endif // CHANNELSELECTION_H
