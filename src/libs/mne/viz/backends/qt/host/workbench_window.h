//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     workbench_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    WorkbenchWindow hosts a whole toolkit-free workbench in a top-level Qt window.
 *
 * The workbench (viz::WorkbenchShell with its viz::TileWorkspace) is drawn entirely by mne_viz; the window only adds
 * what belongs to the platform: a native menu bar built from viz::MenuItemDescription (the global menu on macOS),
 * native file dialogs, a top-level window per detached tile or other view, and a close request the application may
 * refuse. qt::QtWorkbenchHost runs it as a viz::WorkbenchHost.
 */

#ifndef VIZ_QT_WORKBENCH_WINDOW_H
#define VIZ_QT_WORKBENCH_WINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/viz_qt_global.h>
#include <mne/viz/workbench/popup_menu.h>
#include <mne/viz/workbench/workbench_host.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QMainWindow>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

class QAction;
class QCloseEvent;
class QDragEnterEvent;
class QDropEvent;
class QMenu;

namespace mne::viz
{
class RenderSurfaceClient;
class TileWorkspace;
} // namespace mne::viz

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

class RenderSurfaceView;

//=============================================================================================================
/**
 * @brief A top-level window showing a toolkit-free workbench: one RenderSurfaceView filling the window, a native
 * menu bar built from menu descriptions, native file dialogs and a window of its own for each detached tile.
 *
 * @code
 * WorkbenchWindow window;
 * window.setClient(&shell);
 * window.setMenus(menus);
 * window.setCommandHandler([&](const std::string& id) { shell.trigger(id); });
 * window.setWorkspace(&workspace);
 * window.show();
 * @endcode
 *
 * @snippet ex_brain_scene/brain_scene_window_qt.cpp qt_workbench_host_usage
 *
 * @since 3.0.0
 */
class VIZQTSHARED_EXPORT WorkbenchWindow : public QMainWindow
{
    Q_OBJECT

public:
    //=========================================================================================================
    /**
     * Creates the window with an empty view.
     *
     * @param[in] parent    Parent widget.
     *
     * @since 3.0.0
     */
    explicit WorkbenchWindow(QWidget* parent = nullptr);

    //=========================================================================================================
    /**
     * Closes the windows of detached tiles and detaches the clients.
     *
     * @since 3.0.0
     */
    ~WorkbenchWindow() override;

    //=========================================================================================================
    /**
     * Shows a client, usually a viz::WorkbenchShell, in the whole window.
     *
     * @param[in] client    The client, not owned; nullptr shows nothing.
     *
     * @since 3.0.0
     */
    void setClient(viz::RenderSurfaceClient* client);

    //=========================================================================================================
    /**
     * @return The view filling the window.
     *
     * @since 3.0.0
     */
    RenderSurfaceView* view() const;

    //=========================================================================================================
    /**
     * Builds the native menu bar: each top-level description is a menu, its children are the entries (separators,
     * submenus, check marks, shortcuts in portable form such as "Ctrl+K", shown as Cmd+K on macOS).
     *
     * @param[in] menus     The menus; replaces the previous ones.
     *
     * @since 3.0.0
     */
    void setMenus(const std::vector<viz::MenuItemDescription>& menus);

    //=========================================================================================================
    /**
     * Sets what runs when a menu entry is chosen.
     *
     * @param[in] handler   Receives the entry's command id.
     *
     * @since 3.0.0
     */
    void setCommandHandler(std::function<void(const std::string& id)> handler);

    //=========================================================================================================
    /**
     * @param[in] id    A command id of the menus.
     *
     * @return The native action of the entry, e.g. to change its check mark or enabled state, or nullptr.
     *
     * @since 3.0.0
     */
    QAction* menuAction(const std::string& id) const;

    //=========================================================================================================
    /**
     * Shows the tiles that @p workspace detaches in windows of their own and docks a tile again when its window
     * closes. Chains to the workspace's detach and redock callbacks, so set them first.
     *
     * @param[in] workspace     The workspace, not owned; it outlives the window or is replaced first. nullptr
     *                          disconnects it.
     *
     * @since 3.0.0
     */
    void setWorkspace(viz::TileWorkspace* workspace);

    //=========================================================================================================
    /**
     * @return The number of windows of detached tiles.
     *
     * @since 3.0.0
     */
    int detachedTileCount() const;

    //=========================================================================================================
    /**
     * @param[in] tile  A tile id.
     *
     * @return The view of the tile's window, or nullptr if it is docked.
     *
     * @since 3.0.0
     */
    RenderSurfaceView* detachedTileView(const std::string& tile) const;

    //=========================================================================================================
    /**
     * Asks for a file to open with the native dialog.
     *
     * @param[in] title         Title of the dialog.
     * @param[in] filter        Name filter, e.g. "FIFF files (*.fif)"; empty for all files.
     * @param[in] directory     Directory shown first; empty for the current one.
     *
     * @return The chosen path, or nothing if the dialog was cancelled.
     *
     * @since 3.0.0
     */
    std::optional<std::string> openFile(const std::string& title, const std::string& filter = {}, const std::string& directory = {});

    //=========================================================================================================
    /**
     * Asks for a file to save to with the native dialog.
     *
     * @param[in] title         Title of the dialog.
     * @param[in] filter        Name filter; empty for all files.
     * @param[in] path          Suggested path or directory; empty for the current directory.
     *
     * @return The chosen path, or nothing if the dialog was cancelled.
     *
     * @since 3.0.0
     */
    std::optional<std::string> saveFile(const std::string& title, const std::string& filter = {}, const std::string& path = {});

    //=========================================================================================================
    /**
     * Opens a top-level window showing @p client, e.g. a detached tile or a second view.
     *
     * @param[in] client    The view to show, not owned; it outlives the window or the window is closed first.
     * @param[in] title     Title of the window.
     * @param[in] width     Width in logical units.
     * @param[in] height    Height in logical units.
     *
     * @return An id of the window, greater than 0.
     *
     * @since 3.0.0
     */
    int openWindow(viz::RenderSurfaceClient& client, const std::string& title, int width, int height);

    //=========================================================================================================
    /**
     * Closes a window of openWindow(); its client is detached at once. The window closed handler is not called.
     *
     * @param[in] id    The window.
     *
     * @since 3.0.0
     */
    void closeWindow(int id);

    //=========================================================================================================
    /**
     * Sets a handler called when the user closes a window of openWindow() that does not show a detached tile.
     *
     * @param[in] handler   Called with the window's id after it closed.
     *
     * @since 3.0.0
     */
    void setWindowClosedHandler(std::function<void(int id)> handler);

    //=========================================================================================================
    /**
     * Sets who decides when the window is asked to close, e.g. to ask before a recording would end.
     *
     * @param[in] handler   Returns whether the window may close; without a handler it closes.
     *
     * @since 3.0.0
     */
    void setCloseHandler(std::function<bool()> handler);

    //=========================================================================================================
    /**
     * Lets the window take files dropped on it, e.g. from the file manager.
     *
     * @param[in] handler   Receives the local files dropped, in their order, and a file the desktop opens with the
     *                      application (a double click in Finder); empty: the window takes no drops.
     * @param[in] accepts   Whether drops are taken now; empty: always while there is a handler.
     *
     * @since 3.0.0
     */
    void setDropHandler(std::function<void(const std::vector<std::filesystem::path>& files)> handler, std::function<bool()> accepts = {});

    /** @return The names of the screens of the desktop the window is on, unique among them. @since 3.0.0 */
    std::vector<std::string> screens() const;

    /** @param[in] id A window of openWindow(), also one closed since. @return Where it lies, or lay when it closed; nothing for an unknown window. @since 3.0.0 */
    std::optional<viz::WindowPlacement> windowPlacement(int id) const;

    //=========================================================================================================
    /**
     * Moves and resizes a window of openWindow() onto a screen, kept inside the screen's available area.
     *
     * @param[in] id            The window.
     * @param[in] placement     Where it goes.
     *
     * @return Whether the window and the screen exist.
     *
     * @since 3.0.0
     */
    bool placeWindow(int id, const viz::WindowPlacement& placement);

protected:
    //=========================================================================================================
    /**
     * Asks the close handler whether the window may close.
     *
     * @param[in] event     The close event; ignored when the handler refuses.
     */
    void closeEvent(QCloseEvent* event) override;

    //=========================================================================================================
    /**
     * Takes a drag of local files while there is a drop handler.
     *
     * @param[in] event     The event.
     */
    void dragEnterEvent(QDragEnterEvent* event) override;

    //=========================================================================================================
    /**
     * Hands the local files dropped to the drop handler.
     *
     * @param[in] event     The event.
     */
    void dropEvent(QDropEvent* event) override;

    //=========================================================================================================
    /**
     * Docks a tile again when its window is closed.
     *
     * @param[in] watched   The object the event is for.
     * @param[in] event     The event.
     *
     * @return Whether the event was consumed.
     */
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void addEntries(QMenu* menu, const std::vector<viz::MenuItemDescription>& entries);
    QAction* makeAction(const viz::MenuItemDescription& entry, QObject* parent);
    void showDetachedTile(const std::string& tile);
    void closeDetachedTile(const std::string& tile);
    RenderSurfaceView* windowView(int id) const;

    RenderSurfaceView* m_view = nullptr;
    std::function<void(const std::string&)> m_handler;
    std::map<std::string, QAction*> m_actions;
    viz::TileWorkspace* m_workspace = nullptr;
    std::function<void(const std::string&)> m_previousDetach;
    std::function<void(const std::string&)> m_previousRedock;
    std::map<std::string, int> m_detached;
    std::map<int, RenderSurfaceView*> m_windows;
    std::map<int, viz::WindowPlacement> m_closedPlacements; /**< Where windows lay when they closed. */
    int m_nextWindow = 1;
    std::function<void(int)> m_windowClosed;
    std::function<bool()> m_closeHandler;
    std::function<void(const std::vector<std::filesystem::path>&)> m_dropHandler;
    std::function<bool()> m_acceptsDrops;
};

} // namespace mne::viz::qt

#endif // VIZ_QT_WORKBENCH_WINDOW_H
