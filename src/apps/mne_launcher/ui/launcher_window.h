//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherWindow: MNE Launcher on the shared application frame, called "MNE-CPP" - the catalog, the details
 *           of a component in the inspector, the settings (channel, scope, background process, AI agents and their
 *           MCP clients), About and the palette, driven by the launcher.* commands; its icon in the menu bar or tray.
 */

#ifndef MNE_LAUNCHER_WINDOW_H
#define MNE_LAUNCHER_WINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_catalog_figure.h"
#include "launcher_menu_bar.h"

#include <launcher_service.h>
#include <launcher_session.h>

#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @return The description of MNE Launcher's window: mne_launcher (its instance and its tool mne_app_launcher), called
 *         MNE-CPP, with the brain of the MNE-CPP logo as its icon and the logo's colours (ThemeAccent::Logo).
 *
 * @since 3.0.0
 */
viz::ApplicationDescription launcher_application_description();

//=============================================================================================================
/**
 * Registers the commands of MNE Launcher's window: launcher.* (the long ones as jobs with progress and
 * cancellation), launcher.background.* and launcher.view (grid or list, the search, the component shown).
 *
 * @param[in] application   The application.
 * @param[in] session       The session the commands work on; it outlives the application.
 *
 * @return Nothing, or why a command could not be registered.
 *
 * @since 3.0.0
 */
EngineExpected<void> register_launcher_commands(viz::Application& application, LauncherSession& session);

//=============================================================================================================
/**
 * Runs MNE Launcher's background process (mne_launcher_gui --background) with the first tray icon a backend makes:
 * its menu and tooltip follow the service, its badge the updates; without a tray icon it sleeps on a timer. The sleep
 * is cut into slices that look at @p interrupted (SIGTERM), still without CPU in between.
 *
 * @param[in] options       The service's options.
 * @param[in] trays         The tray icons of the backends (application_trays()); empty: none.
 * @param[in] interrupted   Set by SIGTERM or SIGINT.
 *
 * @return The exit code of LauncherBackgroundService::run().
 *
 * @since 3.0.0
 */
int run_launcher_background(LauncherBackgroundService::Options options, std::span<const viz::TrayBackend> trays, const std::atomic<bool>& interrupted);

//=============================================================================================================
/**
 * @brief The window of MNE Launcher.
 *
 * @since 3.0.0
 */
class LauncherWindow
{
public:
    //=========================================================================================================
    /**
     * @param[in] frame         The frame it fills.
     * @param[in] application   The application with the commands of register_launcher_commands().
     * @param[in] session       The session.
     * @param[in] trays         The tray icons of the backends (application_trays()): the window shows MNE-CPP's icon
     *                          in the menu bar or tray unless the background process does; empty: none.
     *
     * @since 3.0.0
     */
    LauncherWindow(viz::ApplicationFrame& frame, viz::Application& application, LauncherSession& session, std::span<const viz::TrayBackend> trays = {});
    ~LauncherWindow();
    LauncherWindow(const LauncherWindow&) = delete;
    LauncherWindow& operator=(const LauncherWindow&) = delete;
    LauncherWindow(LauncherWindow&&) = delete;
    LauncherWindow& operator=(LauncherWindow&&) = delete;

    /** @return The window's state for ui.inspect: the catalog, the side panel, the menu open. @since 3.0.0 */
    [[nodiscard]] JSONObject inspect() const;

    //=========================================================================================================
    /**
     * A control of the chrome: "rail.apps", "rail.settings", "rail.about", "component.<open|install|update|show>.<id>"
     * (the palette's entries), "status.theme", "status.updates".
     *
     * @param[in] command   The control.
     *
     * @return Whether it was the window's.
     *
     * @since 3.0.0
     */
    bool chrome_command(const std::string& command);

    //=========================================================================================================
    /**
     * An action of the catalog (LauncherCatalogFigure::Action).
     *
     * @param[in] action   The action.
     * @param[in] id       Its component.
     * @param[in] value    Its value.
     *
     * @since 3.0.0
     */
    void act(const std::string& action, const std::string& id, const std::string& value);

    /** @return The catalog. @since 3.0.0 */
    [[nodiscard]] LauncherCatalogFigure& catalog() noexcept;

    /** @return The settings form; nullptr unless the settings are shown. @since 3.0.0 */
    [[nodiscard]] viz::SettingsForm* settings_form() noexcept;

    /** @return The actions of the component in the inspector. @since 3.0.0 */
    [[nodiscard]] viz::SettingsForm& details_form() noexcept;

    /** @return The About panel; nullptr unless it is shown. @since 3.0.0 */
    [[nodiscard]] viz::SettingsForm* about_form() noexcept;

    //=========================================================================================================
    /**
     * An entry of the menu of MNE-CPP's icon (launcher_menu()): "open", "open.<id>", "updates", "update_all",
     * "check", "self_update", "settings" or "quit".
     *
     * @param[in] id   The entry.
     *
     * @since 3.0.0
     */
    void menu_command(const std::string& id);

    /** @return The window's icon in the menu bar or tray; nullptr without trays. @since 3.0.0 */
    [[nodiscard]] LauncherMenuBar* menu_bar() noexcept;

    /** @return What the menu of MNE-CPP's icon shows now. @since 3.0.0 */
    [[nodiscard]] LauncherMenuState menu_state() const;

    //=========================================================================================================
    /**
     * Updates MNE Launcher itself ("Update MNE-CPP to x.y and restart"): when the job ends, the background process
     * of the old version stops, the new version's window starts with --restart and this application quits.
     *
     * @since 3.0.0
     */
    void update_and_restart();

    //=========================================================================================================
    /**
     * The window closes: its icon goes to the background process, which is started if it is on and does not run
     * (LauncherMenuBar::leave()); nothing after a restart.
     *
     * @return Whether the background process was started.
     *
     * @since 3.0.0
     */
    bool leave();

private:
    void on_change(LauncherSession::Change change);
    void apply_theme(const viz::Theme& theme);
    void run(const std::string& id, const JSONObject& params = {});
    void on_job(const std::string& command, const CommandOutcome& outcome);
    void show_side_panel(const std::string& id);
    void build_settings(viz::SettingsForm& form);
    void read_settings();
    void on_setting(const std::string& key, const viz::SettingValue& value);
    void read_details();
    void update_identity();
    void update_status();
    void update_inspector();
    void update_palette();
    void update_menu_bar();
    void restart();
    /** What the action "Update MNE-CPP" can do now. */
    struct SelfUpdate
    {
        std::string label;
        bool enabled = false;
        std::string reason;
    };
    [[nodiscard]] SelfUpdate self_update_state() const;
    [[nodiscard]] std::string catalog_text() const;
    void edit_version(viz::VersionCard& card) const;
    [[nodiscard]] std::string background_text(const JSONObject& background, bool brief) const;
    void fail(const std::string& title, const std::string& hint, const std::string& detail = {});
    void alert_catalog();
    void choose_channel(const std::string& channel);
    void start_ubm(bool download);
    void finish_ubm(bool download, const LauncherExpected<JSONObject>& outcome);
    [[nodiscard]] std::string version() const;
    [[nodiscard]] std::vector<viz::RailEntry> rail_entries() const;

    viz::ApplicationFrame& m_frame;
    viz::Application& m_application;
    LauncherSession& m_session;
    viz::Theme m_theme;
    int m_listener = 0;
    std::unique_ptr<LauncherCatalogFigure> m_figure;
    std::unique_ptr<viz::FigureView> m_view;
    std::unique_ptr<viz::SettingsForm> m_detailsForm;
    std::unique_ptr<viz::FormView> m_detailsView;
    /** A panel of the dock: its form and the view of it, which goes first. */
    struct PanelContent
    {
        std::unique_ptr<viz::SettingsForm> form;
        std::unique_ptr<viz::FormView> view;
    };
    std::map<std::string, PanelContent> m_panels; // "settings" and "about"
    std::unique_ptr<LauncherMenuBar> m_menuBar;
    std::string m_sidePanel; // The panel shown last
    std::string m_paletteFor;
    bool m_applying = false;
    bool m_restartAfterUpdate = false; /**< The update of the launcher itself runs: restart when it ends. */
    bool m_restarting = false;         /**< The new version starts: the icon is not handed over. */
    struct UBMDownload;
    std::shared_ptr<UBMDownload> m_ubm;
    std::string m_pendingChannel; /**< The pre-release channel waiting for the person's confirmation. */
    std::string m_catalogAlert;   /**< The catalog's failure in the alert centre, once per cause. */
    int m_alertCount = 0;
};

} // namespace mne

#endif // MNE_LAUNCHER_WINDOW_H
