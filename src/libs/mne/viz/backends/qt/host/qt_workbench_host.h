//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     qt_workbench_host.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    QtWorkbenchHost: the Qt backend of viz::WorkbenchHost, a WorkbenchWindow with its event loop (D43).
 */

#ifndef VIZ_QT_QT_WORKBENCH_HOST_H
#define VIZ_QT_QT_WORKBENCH_HOST_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/viz_qt_global.h>
#include <mne/viz/workbench/workbench_host.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz::qt
//=============================================================================================================

namespace mne::viz::qt
{

class WorkbenchWindow;

//=============================================================================================================
/**
 * @brief Runs an application drawn by mne_viz in Qt: a WorkbenchWindow with native menus and file dialogs,
 * top-level windows for detached tiles and the Qt event loop. Makes the QApplication if there is none yet.
 *
 * @snippet ex_brain_scene/brain_scene_window_qt.cpp qt_workbench_host_usage
 *
 * @since 3.0.0
 */
class VIZQTSHARED_EXPORT QtWorkbenchHost : public viz::WorkbenchHost
{
public:
    //=========================================================================================================
    /**
     * Makes the QApplication if needed and the main window, not shown before run().
     *
     * @param[in] options   Application name, title, size and icon of the main window.
     *
     * @since 3.0.0
     */
    explicit QtWorkbenchHost(const viz::WorkbenchHostOptions& options = {});

    //=========================================================================================================
    /**
     * Closes the windows and the QApplication it made.
     *
     * @since 3.0.0
     */
    ~QtWorkbenchHost() override;

    QtWorkbenchHost(const QtWorkbenchHost&) = delete;
    QtWorkbenchHost& operator=(const QtWorkbenchHost&) = delete;
    QtWorkbenchHost(QtWorkbenchHost&&) = delete;
    QtWorkbenchHost& operator=(QtWorkbenchHost&&) = delete;

    //=========================================================================================================
    /**
     * @return The main window, e.g. for its native file dialogs.
     *
     * @since 3.0.0
     */
    [[nodiscard]] WorkbenchWindow& window();

    //=========================================================================================================
    /**
     * @return true: Qt opens its windows or aborts.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool is_open() const override;

    //=========================================================================================================
    /**
     * @return An empty text.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const std::string& error() const override;

    //=========================================================================================================
    /**
     * @return "QRhi" and its graphics API once the main window drew, e.g. "QRhi Metal".
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string renderer_name() const override;

    //=========================================================================================================
    /**
     * @return true: the menus are the native menu bar (the global menu on macOS).
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool native_menus() const override;

    //=========================================================================================================
    /**
     * Builds the native menu bar.
     *
     * @param[in] menus     The menus; they replace the previous ones.
     *
     * @since 3.0.0
     */
    void set_menus(const std::vector<MenuItemDescription>& menus) override;

    //=========================================================================================================
    /**
     * Shows @p root in the main window and runs the Qt event loop until the window closes.
     *
     * @param[in] root  The client of the main window.
     * @param[in] tick  Called every 16 ms with the clock of the views in milliseconds.
     *
     * @return The number of frames the main window drew.
     *
     * @since 3.0.0
     */
    int run(RenderSurfaceClient& root, const std::function<void(std::int64_t now_ms)>& tick) override;

    //=========================================================================================================
    /**
     * Closes the main window without asking the close handler and ends run().
     *
     * @since 3.0.0
     */
    void close() override;

    //=========================================================================================================
    /**
     * Opens a top-level window showing @p client.
     *
     * @param[in] client    The view to show; it outlives the window or the window is closed first.
     * @param[in] title     Title of the window.
     * @param[in] width     Width in logical units.
     * @param[in] height    Height in logical units.
     *
     * @return An id of the window, greater than 0.
     *
     * @since 3.0.0
     */
    int open_window(RenderSurfaceClient& client, const std::string& title, int width, int height) override;

    //=========================================================================================================
    /**
     * Closes a window of open_window().
     *
     * @param[in] id    The window.
     *
     * @since 3.0.0
     */
    void close_window(int id) override;

    /** @return The names of the screens of the desktop (QGuiApplication::screens()), unique among them. @since 3.0.0 */
    [[nodiscard]] std::vector<std::string> screens() const override;

    /** @param[in] id A window of open_window(), also one just closed. @return Its screen, position and size. @since 3.0.0 */
    [[nodiscard]] std::optional<WindowPlacement> window_placement(int id) const override;

    /** @param[in] id A window of open_window(). @param[in] placement Where it goes. @return Whether it was moved. @since 3.0.0 */
    bool place_window(int id, const WindowPlacement& placement) override;

    //=========================================================================================================
    /**
     * Runs @p task in the Qt event loop after the current event; safe to call from any thread.
     *
     * @param[in] task  What to run.
     *
     * @since 3.0.0
     */
    void post(std::function<void()> task) override;

    //=========================================================================================================
    /**
     * @return The milliseconds the main window's last frame took on the CPU: building and recording it.
     *
     * @since 3.0.0
     */
    [[nodiscard]] double last_frame_ms() const override;

    //=========================================================================================================
    /**
     * @return The number of frames the main window has drawn.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::int64_t frame_count() const override;

private:
    struct Private;
    std::unique_ptr<Private> m_impl;
};

//=============================================================================================================
/**
 * Makes the Qt host of an application window (`--backend qt`): the registration of the qt backend that
 * mne_add_application() compiles into every application built with Qt (D43, D49).
 *
 * @param[in] options   Application name, title, size and icon of the main window.
 *
 * @return The host; it makes the QApplication.
 *
 * @since 3.0.0
 */
VIZQTSHARED_EXPORT std::unique_ptr<viz::WorkbenchHost> make_workbench_host(const viz::WorkbenchHostOptions& options);

} // namespace mne::viz::qt

#endif // VIZ_QT_QT_WORKBENCH_HOST_H
