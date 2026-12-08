//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     controlmanager.h
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.5
 * @date     August, 2020
 * @brief    Contains the declaration of the ControlManager class.
 */

#ifndef CONTROLMANAGER_H
#define CONTROLMANAGER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "controlmanager_global.h"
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

#include <map>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne::analyze
{
class Communicator;
}

namespace mne::viz
{
class ApplyToPanel;
}

namespace mne::viz::qt
{
class PanelWidget;
}

namespace mne::viz
{
class BrainSceneTree;
}

//=============================================================================================================
// DEFINE NAMESPACE SURFERPLUGIN
//=============================================================================================================

namespace CONTROLMANAGERPLUGIN
{

//=============================================================================================================
/**
 * ControlManager Plugin
 *
 * @brief The ControlManager class provides a view with all currently loaded models.
 */
class CONTROLMANAGERSHARED_EXPORT ControlManager : public mne::analyze::AbstractPlugin
{
    Q_OBJECT
    Q_PLUGIN_METADATA(IID "ansharedlib/1.0" FILE "controlmanager.json") //New Qt5 Plugin system replaces Q_EXPORT_PLUGIN2 macro
    // Use the Q_INTERFACES() macro to tell Qt's meta-object system about the interfaces
    Q_INTERFACES(mne::analyze::AbstractPlugin)

public:
    //=========================================================================================================
    /**
     * Constructs a ControlManager.
     */
    ControlManager();

    //=========================================================================================================
    /**
     * Destroys the ControlManager.
     */
    virtual ~ControlManager() override;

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
     * Receives scaling map scalingMap and sends an event to update views.
     *
     * @param[in] scalingMap   new scaling map to be sent out in an event.
     */
    void onScalingChanged(const std::map<int, float>& scalingMap);

    //=========================================================================================================
    /**
     * @return The views ticked in the "Apply to" panel; none while the dock does not exist.
     */
    std::vector<std::string> selectedViews() const;

    //=========================================================================================================
    /**
     * Sends new signal color via the event manager
     *
     * @param[in] signalColor   new signal color.
     */
    void onSignalColorChanged(const QColor& signalColor);

    //=========================================================================================================
    /**
     * Sends new backgroundColor via the event manager
     *
     * @param[in] backgroundColor  new background color.
     */
    void onBackgroundColorChanged(const QColor& backgroundColor);

    //=========================================================================================================
    /**
     * Sends new channel zoom value (number channels shown) via the event manager
     *
     * @param[in] value    new zoom value.
     */
    void onZoomChanged(double dZoomValue);

    //=========================================================================================================
    /**
     * Sends new time window value (number of seconds of data shown) via the event manager
     *
     * @param[in] value    new time window value.
     */
    void onTimeWindowChanged(int iTimeWindow);

    //=========================================================================================================
    /**
     * Sends new spacer distance parameters via the event manager
     *
     * @param[in] value    new time spacer distance value.
     */
    void onDistanceTimeSpacerChanged(int iSpacerDistance);

    //=========================================================================================================
    /**
     * Sends the parameters to take screenshot via event manager
     *
     * @param[in] imageType    screenshot image type.
     */
    void onMakeScreenshot(const QString& imageType);

    //=========================================================================================================
    /**
     * Sets 3D model for the 3D controls
     *
     * @param[in] pModel   new 3D Model.
     */
    void init3DGui(QSharedPointer<mne::viz::BrainSceneTree> pModel);

    //=========================================================================================================
    /**
     * Rebuilds the tree view's items from the scene tree: one checkable row per object.
     *
     * @param[in] removedNode   A node being removed, left out with its subtree; -1 for none.
     */
    void refreshDataTree(int removedNode = -1);

    //=========================================================================================================
    /**
     * Sets the check box of a node's row to the node's visibility; the caller sets m_bSyncingDataTree.
     *
     * @param[in] node   The node.
     */
    void checkDataTreeRow(int node);

    //=========================================================================================================
    /**
     * Sends scene color via the event manager
     *
     * @param[in] color    new scene color.
     */
    void onSceneColorChange(const QColor& color);

    //=========================================================================================================
    /**
     * Send rotation toggle via event manager
     *
     * @param[in] bRotationChanged     rotation toggle.
     */
    void onRotationChanged(bool bRotationChanged);

    //=========================================================================================================
    /**
     * Send coordinate axis toggle via event manager
     *
     * @param[in] bShowCoordAxis   toggle coord axis.
     */
    void onShowCoordAxis(bool bShowCoordAxis);

    //=========================================================================================================
    /**
     * Send fullscreen toggle via event manager
     *
     * @param[in] bShowFullScreen      toggle fullscreen.
     */
    void onShowFullScreen(bool bShowFullScreen);

    //=========================================================================================================
    /**
     * Send light color via the event manager
     *
     * @param[in] color    new light color.
     */
    void onLightColorChanged(const QColor& color);

    //=========================================================================================================
    /**
     * Send light intensity via the event manager
     *
     * @param[in] value    new light intensity.
     */
    void onLightIntensityChanged(double value);

    //=========================================================================================================
    /**
     * Send screenshot toggle via event manager
     */
    void onTakeScreenshotChanged();

    //=========================================================================================================
    /**
     * Creates the tree view of the loaded 3D data, with a context menu to toggle the header and remove items.
     *
     * @param[in] parent   Container of the tree view.
     *
     * @return The tree view.
     */
    QTreeView* createDataTreeView(QWidget* parent);

    QPointer<mne::analyze::Communicator> m_pCommu; /**< Communicator to send events trhoug hevent manager. */

    QPointer<QTreeView> m_pDataTreeView;                   /**< Tree of the loaded 3D data in the 3D controls; null until getControl() and after the dock is closed. */
    QSharedPointer<mne::viz::BrainSceneTree> m_pSceneTree; /**< Objects of the 3-D view, shown in m_pDataTreeView. */
    int m_iSceneTreeListener = 0;                          /**< Listener on m_pSceneTree. */
    QStandardItemModel* m_pDataTreeModel = nullptr;        /**< Rows of m_pSceneTree: text, visibility, node id; a child of this plugin. */
    std::map<int, QStandardItem*> m_dataTreeRows;          /**< Row of each node of m_pSceneTree. */
    bool m_bSyncingDataTree = false;                       /**< m_pDataTreeModel is being rebuilt. */

    QPointer<mne::viz::qt::PanelWidget> m_pApplyToView;  /**< Shows m_pApplyTo; null until getControl() and after the dock is closed. */
    std::shared_ptr<mne::viz::ApplyToPanel> m_pApplyTo;  /**< Controls for selecting views to apply settings. */
    mne::analyze::ScalingParameters m_ScalingParameters; /**< Controls for scaling. */
    mne::analyze::ViewParameters m_ViewParameters;       /**< Struct for 2D view settings. */
    mne::analyze::View3DParameters m_View3DParameters;   /**< Struct for 3D view settings. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

} // NAMESPACE

#endif // CONTROLMANAGER_H
