//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     application_frame.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ApplicationFrame: the window of an Application (D49): the workbench (WorkbenchShell, TileWorkspace),
 *           palette, menus, shortcuts and forms generated from the application's registry, every action dispatched
 *           through it, and the ui.* control endpoint.
 */

#ifndef VIZ_APPLICATION_FRAME_H
#define VIZ_APPLICATION_FRAME_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "application_window.h"
#include "command_model.h"

#include <mne/base/json.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/forms/settings_form.h>
#include <mne/viz/panels/form_view.h>
#include <mne/viz/viz_global.h>
#include <mne/viz/workbench/tile_layout.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/window_layout.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne::viz
{

class Application;
class FontTextMetrics;
class WindowEndpoint;
class WorkbenchRoot;

//=============================================================================================================
/**
 * @brief The window of an Application, drawn entirely by mne_viz: a WorkbenchShell with the application's tiles,
 * the palette, menus and shortcuts generated from its registry (CommandModel), and a form generated from the schema
 * of a command that needs arguments. Every action of the user runs the command of the same id through the
 * registry; results of observing commands and errors appear as toasts. A command whose only parameter without a
 * default is "file" opens the host's file dialog with the filters of its ui_hints "file_filters" ([{"name",
 * "pattern"}]) and, with "file_many": true, passes further files chosen as "files"; one whose only parameter without a
 * default is "folder" opens its folder dialog. Its WindowEndpoint adds ui.* to the registry; a
 * frame without a host (the headless runner) still answers ui.inspect and ui.screenshot. Its WindowLayout shows the tiles
 * each step of the application needs and keeps what a person changes per step in "layout.json" of the application's
 * settings (ApplicationSession::settings_dir(), user_settings_dir()/\<program\> by default); the changes are undoable
 * (edit.undo).
 *
 * @snippet ex_viz_application/main.cpp frame_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT ApplicationFrame : public ApplicationWindow
{
public:
    /**
     * @brief How the frame starts.
     *
     * @since 3.0.0
     */
    struct Options
    {
        bool dark = false;            /**< The dark theme. */
        bool drawn_menus = false;     /**< Draw the menu bar above the window (hosts without native menus: SDL on Windows, Linux and in the browser). */
        bool control = false;         /**< Open the control channel when the frame starts. */
        bool agents_may_act = false;  /**< Agents may act from the start (headless instances of the gateway). */
        std::string project{};        /**< A session file opened when the frame starts; empty for none. */
        std::string host{"headless"}; /**< The host, e.g. "qt", "sdl" or "headless", for ui.inspect. */
    };

    //=========================================================================================================
    /**
     * Makes the frame of @p application and registers it there (Application::frame()).
     *
     * @param[in] application   The application; it outlives the frame.
     * @param[in] options       How the frame starts.
     *
     * @since 3.0.0
     */
    ApplicationFrame(Application& application, Options options);

    ~ApplicationFrame() override;

    ApplicationFrame(const ApplicationFrame&) = delete;
    ApplicationFrame& operator=(const ApplicationFrame&) = delete;
    ApplicationFrame(ApplicationFrame&&) = delete;
    ApplicationFrame& operator=(ApplicationFrame&&) = delete;

    //=========================================================================================================
    /**
     * Makes the examples of the commands that name a tile or a layout (ui.inspect, ui.screenshot, ui.tiles.*,
     * view.focus, view.maximise, view.layout) name the application's first tile and the layout of its tiles, so that
     * every example of the registry works in the application. start() calls it once the application added its tiles,
     * and the export of the registry (--registry-json) after the application's setup.
     *
     * @since 3.0.0
     */
    void set_examples_of_tiles();

    //=========================================================================================================
    /**
     * @param[in] tile  The tile the examples of the commands that name a tile name: one that every step of the
     *                  application shows (e.g. MNE Analyze's "brain"); empty: the first tile.
     *
     * @since 3.0.0
     */
    void set_example_tile(std::string tile);

    //=========================================================================================================
    /**
     * Gives a command of the window this application's own examples where the frame's would not work in it (e.g.
     * MNE Analyze's inspector section "view" for ui.controls.set); applied by set_examples_of_tiles().
     *
     * @param[in] id        The command, e.g. "ui.controls.set".
     * @param[in] examples  Its examples; every one must work in the application.
     *
     * @since 3.0.0
     */
    void set_command_examples(std::string id, std::vector<JSONObject> examples);

    //=========================================================================================================
    /**
     * Adds a view of the application as a tile; without a base layout of the application's steps
     * (WindowLayout::set_base()) the layout of the tiles when the frame starts is what ui.layout.reset restores.
     *
     * @param[in] tile      The tile with its client; the client outlives the frame.
     * @param[in] target    A tile to dock next to; empty for the workspace.
     * @param[in] side      Where next to the target.
     *
     * @return Whether it was added (false for a duplicate id).
     *
     * @since 3.0.0
     */
    bool add_view(WorkbenchTile tile, const std::string& target = {}, DockSide side = DockSide::Center);

    //=========================================================================================================
    /**
     * Shows a short message in the window.
     *
     * @param[in] title     Headline.
     * @param[in] message   One or two lines.
     * @param[in] severity  Severity.
     *
     * @since 3.0.0
     */
    void notify(const std::string& title, const std::string& message, StatusSeverity severity = StatusSeverity::Info);

    //=========================================================================================================
    /**
     * Shows the version of MNE-CPP after the application's name in the top bar, with MNE Launcher's channel as a badge,
     * and fills its popover: the version and build, the channel and the last update check, what is new, Check for
     * updates and Copy diagnostic info. The frame calls it when it starts and after every update check.
     *
     * @since 3.0.0
     */
    void refresh_version();

    //=========================================================================================================
    /**
     * Lets the application complete the version popover before it is shown, e.g. MNE Launcher its catalog's check.
     *
     * @param[in] editor    Changes the card; empty for none.
     *
     * @since 3.0.0
     */
    void set_version_editor(std::function<void(VersionCard& card)> editor);

    //=========================================================================================================
    /**
     * Fills an About panel as every application shows it: what the application does, its version and build, MNE
     * Launcher's channel, how and where it is installed (Show in the file manager), the licence and the third-party
     * licences, the links of MNE-CPP as "… ↗" buttons and Copy diagnostic info. Its buttons run the commands
     * app.link.*, app.reveal_installation and app.diagnostics.
     *
     * @param[in] form    The form, e.g. of the application's Help panel.
     * @param[in] what    One or two sentences about the application.
     * @param[in] extra   Adds the application's own rows after the version, before the build; empty for none.
     *
     * @since 3.0.0
     */
    void add_about(SettingsForm& form, const std::string& what, const std::function<void(SettingsForm& form)>& extra = {});

    /** @return The window's host, e.g. "qt", "sdl" or "headless" (Options::host). @since 3.0.0 */
    [[nodiscard]] const std::string& host_name() const noexcept;

    //=========================================================================================================
    /**
     * Puts text on the system clipboard, e.g. the diagnostic facts of the build.
     *
     * @param[in] text  The text.
     *
     * @return Whether a window's clipboard took it (not headless, not before the window is shown).
     *
     * @since 3.0.0
     */
    bool copy_to_clipboard(const std::string& text);

    //=========================================================================================================
    /**
     * @param[in] handler   Called with each command of the window that is no registry command - a step
     *                      ("step.<id>"), a rail entry ("rail.<id>"), a card or recent file of the welcome screen
     *                      ("welcome.preset.<id>", "welcome.recent.<id>"), a status field or a toast action - so the
     *                      application runs its registry command for it; returns whether it handled it. Empty for none.
     *
     * @since 3.0.0
     */
    void set_chrome_handler(std::function<bool(const std::string& command)> handler);

    //=========================================================================================================
    /**
     * @param[in] handler   Opens the files the user drops on the window (or ui.drop drops), e.g. with the
     *                      application's command that opens a file; empty: the window takes no drops.
     * @param[in] example   A file the window opens when it is dropped, e.g. "sample_audvis_raw.fif": the example of
     *                      ui.drop in the registry; empty keeps the example.
     *
     * @since 3.0.0
     */
    void set_drop_handler(std::function<void(const std::vector<std::filesystem::path>& files)> handler, const std::string& example = {});

    //=========================================================================================================
    /**
     * @param[in] handler   Adds the application's state to ui.inspect under "state"; empty for none.
     *
     * @since 3.0.0
     */
    void set_inspect_handler(std::function<JSONObject()> handler);

    //=========================================================================================================
    /**
     * @param[in] guard     Called before the window runs a command (menu, palette, shortcut, form, ui.invoke) with
     *                      its id and parameters; returns false when the application asks first instead, e.g. shows
     *                      a dialog and runs the command again itself with the answer. Empty: every command runs.
     *
     * @since 3.0.0
     */
    void set_command_guard(std::function<bool(const std::string& id, const JSONObject& params)> guard);

    //=========================================================================================================
    /**
     * @param[in] handler   What closing the window would lose beyond the session document, one row per kind of
     *                      work, e.g. {"Averages", "4, not saved to a file"}; asked before closing. Empty for none.
     *
     * @since 3.0.0
     */
    void set_unsaved_handler(std::function<std::vector<InspectorRow>()> handler);

    //=========================================================================================================
    /**
     * @param[in] handler   What "Save…" in the question before closing does instead of app.save, e.g. showing the
     *                      application's save step; the window then stays open. Empty: app.save, then the window closes.
     *
     * @since 3.0.0
     */
    void set_save_handler(std::function<void()> handler);

    //=========================================================================================================
    /**
     * @param[in] handler   Called before screenshot() draws: brings what the application's views still compute on
     *                      other threads (e.g. a source estimate being loaded) into them, so the image shows the
     *                      state its commands report; empty for none.
     *
     * @since 3.0.0
     */
    void set_settle_handler(std::function<void()> handler);

    //=========================================================================================================
    /**
     * @param[in] handler   Called in every frame of the host (also headless) with its clock in milliseconds, after
     *                      the posted tasks ran, e.g. to play a time course on; empty for none.
     *
     * @since 3.0.0
     */
    void set_frame_handler(std::function<void(std::int64_t now_ms)> handler);

    //=========================================================================================================
    /**
     * @param[in] listener  Called after the theme changed, so the application redraws its views; empty for none.
     *
     * @since 3.0.0
     */
    void set_theme_listener(std::function<void(const Theme& theme)> listener);

    /** Reads the registry again: palette, menus and shortcuts. @since 3.0.0 */
    void refresh_commands();

    /** @return The application. @since 3.0.0 */
    [[nodiscard]] Application& application() noexcept;

    /** @return The shell. @since 3.0.0 */
    [[nodiscard]] WorkbenchShell& shell() noexcept;

    /** @return The commands as the window shows them. @since 3.0.0 */
    [[nodiscard]] const CommandModel& commands() const noexcept;

    //=========================================================================================================
    /**
     * Orders the application's entries of a menu (CommandModel::set_menu_layout()): they come where the frame's
     * layout of the menu has its "*", before the frame's own entries, e.g. File: the application's entries, then
     * Open Session…, Save Session, then Quit; Edit: Undo and Redo, then the application's; Help: the application's,
     * then Check for Updates, Agents and About. Entries listed nowhere come after the listed ones.
     *
     * @param[in] menu      The menu's path, e.g. "File" or "View".
     * @param[in] entries   Command ids and submenu labels in their order; "-" is a separator.
     *
     * @since 3.0.0
     */
    void set_menu_layout(const std::string& menu, std::vector<std::string> entries);

    /** @param[in] order The top-level menus in their order (CommandModel::set_menu_order()), e.g. the steps of a workflow. @since 3.0.0 */
    void set_menu_order(std::vector<std::string> order);

    /** @return The control endpoint (ui.*). @since 3.0.0 */
    [[nodiscard]] WindowEndpoint& endpoint() noexcept;

    /** @return The text metrics the frame draws with. @since 3.0.0 */
    [[nodiscard]] const TextMetrics& text_metrics() const noexcept;

    /** @return The id of the command whose generated form is open; empty if none. @since 3.0.0 */
    [[nodiscard]] const std::string& form_command() const noexcept;

    /** @return The generated form of the command that needs arguments; nullptr if none is open. @since 3.0.0 */
    [[nodiscard]] SettingsForm* command_form() noexcept;

    /** @return The layout of the tiles as JSON (TileLayout::to_json()). @since 3.0.0 */
    [[nodiscard]] JSONObject layout_json() const;

    //=========================================================================================================
    /**
     * Applies a layout of the same tiles.
     *
     * @param[in] layout    A layout as written by layout_json().
     *
     * @return Whether it was applied (false for another set of tiles or no layout).
     *
     * @since 3.0.0
     */
    bool apply_layout(const JSONObject& layout);

    /** Shows the current step's tiles as the application declared them (WindowLayout::reset()). @since 3.0.0 */
    void reset_layout();

    // ApplicationWindow
    [[nodiscard]] RenderSurfaceClient& root() override;

    /** @return Where the shell lies in root(): below the drawn menu bar. @since 3.0.0 */
    [[nodiscard]] Point shell_origin() const override;
    [[nodiscard]] TileWorkspace& workspace() override;
    [[nodiscard]] WindowLayout& window_layout() override;
    [[nodiscard]] std::string title() const override;
    void set_host(ApplicationHostHooks hooks) override;
    void start() override;
    void update(std::int64_t now_ms) override;
    bool trigger(const std::string& command) override;
    [[nodiscard]] std::vector<MenuItemDescription> menus() const override;
    [[nodiscard]] std::vector<PaletteEntry> palette_entries() const override;
    bool request_close() override;
    [[nodiscard]] const Theme& theme() const override;
    void set_dark(bool dark) override;
    [[nodiscard]] JSONObject inspect() override;
    [[nodiscard]] std::optional<Image> screenshot(const std::string& tile = {}, int width = 0, int height = 0, double ratio = 1.0) override;
    void post(std::function<void()> task) override;
    [[nodiscard]] bool last_frame_unchanged() const override;
    [[nodiscard]] bool accepts_drops() const override;
    bool drop_files(const std::vector<std::filesystem::path>& files) override;
    [[nodiscard]] std::vector<std::string> take_started_jobs() override;
    [[nodiscard]] JSONArray wait_for_jobs(const std::vector<std::string>& jobs, std::chrono::milliseconds timeout) override;

private:
    /** @return The text of the badge of agents for the grant now: "Agents may act", ...; empty while they observe. */
    [[nodiscard]] std::string agent_badge() const;
    /** Shows "Agents may act" in the status bar while agents may act, with the way to make them observe. */
    void update_agent_badge();
    void on_command(const std::string& command);
    void run_command(const RegistryCommand& command, const JSONObject& params, std::function<void(bool succeeded)> after = {});
    void ask_arguments(const RegistryCommand& command);
    void close_form();
    void show_about();
    void close_window();

    Application& m_application;
    Options m_options;
    Theme m_theme;
    TileWorkspace m_workspace;
    WorkbenchShell m_shell;
    WindowLayout m_windowLayout;
    std::unique_ptr<FontTextMetrics> m_metrics;
    std::unique_ptr<WorkbenchRoot> m_root;
    std::unique_ptr<WindowEndpoint> m_endpoint;
    std::string m_exampleTile;                                        // The tile the examples of the commands that name one name; empty: the first
    std::map<std::string, std::vector<JSONObject>> m_commandExamples; // The application's own examples of window commands
    CommandModel m_commands;
    ApplicationHostHooks m_host;
    RenderSurfaceSize m_hostSize;
    std::unique_ptr<SettingsForm> m_form;
    std::unique_ptr<FormView> m_formView;
    std::unique_ptr<SettingsForm> m_aboutForm; // About of an application without a Help panel of its own
    std::unique_ptr<FormView> m_aboutView;
    std::function<void(VersionCard&)> m_versionEditor;
    std::string m_agentBadge; /**< The text of the badge of agents; empty while they observe. */
    std::string m_formCommand;
    std::function<void(const Theme&)> m_themeListener;
    std::function<bool(const std::string&)> m_chromeHandler;
    std::function<JSONObject()> m_inspectHandler;
    std::function<bool(const std::string&, const JSONObject&)> m_commandGuard;
    std::function<std::vector<InspectorRow>()> m_unsavedHandler;
    std::function<void()> m_saveHandler;
    std::function<void(const std::vector<std::filesystem::path>&)> m_dropHandler;
    std::function<void()> m_settleHandler;
    std::function<void(std::int64_t)> m_frameHandler;
    std::shared_ptr<std::atomic<bool>> m_commandsChanged;
    std::uint64_t m_registryListener = 0;
    std::vector<std::string> m_startedJobs;
    std::uint64_t m_formSerial = 0;
    bool m_started = false;
    mutable unsigned m_panelMenuState = 0;   // WorkbenchShell::panel_menu_state() of the menus the host shows
    mutable std::size_t m_tileMenuState = 0; // WindowLayout::tile_menu_state() of the menus the host shows
    bool m_closing = false;
    bool m_triggering = false;
    bool m_triggerKnown = true; /**< Whether the command trigger() runs was known: the registry's, the frame's or the application's. */
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

} // namespace mne::viz

#endif // VIZ_APPLICATION_FRAME_H
