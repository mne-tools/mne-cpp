//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     mainwindow.h
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Simon Heinke <Simon.Heinke@tu-ilmenau.de>;
 *           Juan Garcia-Prieto <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.0
 * @date     January, 2017
 * @brief    Contains the declaration of the MainWindow class.
 */

#ifndef MAINWINDOW_H
#define MAINWINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/viz/backends/qt/viewers/abstractview.h>
#include "analyzecore.h"

//=============================================================================================================
// Qt INCLUDES
//=============================================================================================================

#include <QMainWindow>
#include <QCloseEvent>
#include <QString>
#include <QPointer>
#include <QTextBrowser>
#include <QSettings>
#include <QMutex>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

QT_BEGIN_NAMESPACE
class QAction;
class QMenu;
class QDockWidget;
class QGridLayout;
QT_END_NAMESPACE

namespace mne::viz::qt
{
class MultiView;
}

//=============================================================================================================
// DEFINE NAMESPACE MNEANALYZE
//=============================================================================================================

namespace MNEANALYZE
{

//=============================================================================================================
// MNEANALYZE FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
/**
 * MNE Analyze MainWindow
 *
 * @brief The MainWindow class provides the main mne analyze user interface.
 */
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    typedef QSharedPointer<MainWindow> SPtr;            /**< Shared pointer type for MainWindow. */
    typedef QSharedPointer<const MainWindow> ConstSPtr; /**< Const shared pointer type for MainWindow. */

    //=========================================================================================================
    /**
     * Constructs a MainWindow which is a child of parent.If parent is another widget, MainWindow becomes a
     * child window inside parent. MainWindow is deleted when its parent is deleted.
     *
     * @param [in] pAnalyzeCore Pointer to the application controller class. It is needed to display subwindows froms plugins.
     * @param [in] parent Pointer to parent widget; If parent is nullptr, the new MainWindow becomes a window.
     *
     */
    MainWindow(AnalyzeCore* pAnalyzeCore,
               QWidget* parent = nullptr);

    //=========================================================================================================
    /**
     * Destroys the MainWindow.
     * All MainWindow's children are deleted first. The application exits if MainWindow is the main widget.
     */
    ~MainWindow();

    //=========================================================================================================
    /**
     * This is called when the user presses the "close" button. It notifies the AnalyzeCore via a QtConnect.
     *
     * @param[in] event The event that has happened.
     */
    void closeEvent(QCloseEvent* event) override;

    //=============================================================================================================
    /**
     * Appends a message to the log window; the @ref mne::Log sink of MNE Analyze.
     *
     * @param[in] level     Severity of the message.
     * @param[in] msg       the message to log.
     */
    void writeToLog(mne::Log::Level level,
                    const QString& msg);

    //=========================================================================================================
    /**
     * Saves geometry and state of GUI dock widgets that have given a name with setObjectName()
     */
    void saveSettings();

    //=========================================================================================================
    /**
     * Restores geometry and state as saved by saveSettings()
     */
    void loadSettings();

    //=========================================================================================================
    /**
     * Redraw all the menus and actions created by the plugins.
     */
    void updatePluginsUI();

signals:
    //=========================================================================================================
    /**
     * Signal emmited when the main window is closed
     */
    void mainWindowClosed();

    //=========================================================================================================
    /**
     * Signal emmited whenever the gui modes changes
     *
     * @param[in] mode       the new gui mode.
     */
    void guiModeChanged(mne::viz::qt::AbstractView::GuiMode mode);

    //=========================================================================================================
    /**
     * Signal emmited whenever the gui style changes
     *
     * @param[in] style       the new gui style.
     */
    void guiStyleChanged(mne::viz::qt::AbstractView::StyleMode style);

    //=========================================================================================================
    /**
     * Signal emmited whenever the gui menu option: Reload Plugins is clicked.
     */
    void reloadPlugins();

private:
    //=========================================================================================================
    /**
     * Changes the current layout style of the application.
     *
     * @param[in] sStyle   The new qss style.
     */
    void changeStyle();

    //=========================================================================================================
    /**
     * Handles changes made to the application's GUI mode.
     */
    void manageGuiModeChanged();

    //=========================================================================================================
    /**
     * Creates log dock widget.
     */
    void createLogDockWindow();

    //=========================================================================================================
    /**
     * Setter method for CurrentStyle member variable.
     */
    void setCurrentStyle(const QString& style);

    //=========================================================================================================
    /**
    * Creates all actions for user interface of MainWindow class.
    */
    void createPluginMenus();

    //=========================================================================================================
    /**
     * Creates all dock windows for user interface of MainWindow class.
     */
    void createPluginControls();

    //=========================================================================================================
    /**
     *  Creates all Windows within the MultiView for user interface of MainWindow class.
     */
    void createPluginViews();

    //=========================================================================================================
    /**
     * Tabify all dock windows.
     */
    void tabifyDockWindows();

    //=========================================================================================================
    /**
     * Implements about action.
     */
    void about();

    //=========================================================================================================
    /**
     * Check the initialization state of the plugins and if correct, initialize all the menus, actions created
     * by all the plugins.
     */
    void initMenusAndPluginControls();

    //=========================================================================================================
    /**
     * Creates the menu actions.
     */
    void initMenuBar();

    //=========================================================================================================
    /**
     * Initialize this window's name size and some properties.
     */
    void initWindow();

    //=========================================================================================================
    /**
     * Load previously saved configuration settings for windows, tab order, and style.
     */
    void loadSavedSettingsAndState();

    //=========================================================================================================
    /**
     * Initialize statusbar for this window.
     */
    void initStatusBar();

    //=========================================================================================================
    /**
     * Set the properties of the control views, regarding how and where they can be tabbed.
     */
    void initPluginControls();

    //=========================================================================================================
    /**
     * Initialize the multiview widget that holds the views for each plugin.
     */
    void initPluginViews();

    //=========================================================================================================
    /**
     * Remove all menus from the menu bar. The menus created in initMenuBar are owned by the menu bar.
     */
    void removeMenus();

    QPointer<mne::viz::qt::MultiView> m_pMultiView; /**< The central View.*/
    QPointer<AnalyzeCore> m_pAnalyzeCoreController; /**< Pointer to the application controller Obj.*/
    QPointer<QGridLayout> m_pGridLayout;            /**< Grid Layout is used for MainWindow, so that the MultiView can always fit the size of MainWindow */

    // MainWindow actions
    QPointer<QAction> m_pActionExit;          /**< Exit application action. */
    QPointer<QAction> m_pActionReloadPlugins; /**< Reload plugins action. */
    QPointer<QAction> m_pActionAbout;         /**< Show about dialog action. */
    QPointer<QAction> m_pActionResearchMode;  /**< Toggle research mode action. */
    QPointer<QAction> m_pActionClinicalMode;  /**< Toggle clinical mode action. */
    QPointer<QAction> m_pActionDarkMode;      /**< Toggle dark mode. */

    // MainWindow menus
    QPointer<QMenu> m_pMenuFile;       /**< Holds the file menu.*/
    QPointer<QMenu> m_pMenuView;       /**< Holds the view menu.*/
    QPointer<QMenu> m_pMenuPlugins;    /**< Holds the plugin view sub menu.*/
    QPointer<QMenu> m_pMenuControl;    /**< Holds the control menu. */
    QPointer<QMenu> m_pMenuAppearance; /**< Holds the appearance menu.*/
    QPointer<QMenu> m_pMenuHelp;       /**< Holds the help menu.*/

    QPointer<QTextBrowser> m_pTextBrowser_Log; /**< Holds the text browser for the log.*/

    QSharedPointer<QWidget> m_pAboutWindow; /**< Holds the widget containing the about information.*/

    QString m_sSettingsPath; /**< The settings path to store the GUI settings to. */
    QString m_sCurrentStyle; /**< The currently selected style (dark mode, default mode). */

    QMutex m_Mutex; /**< Thread-safing for printing messages. */
};

} // NAMESPACE

#endif // ANMAINWINDOW_H
