//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     window_endpoint.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    WindowEndpoint: the control endpoint of an application window (T15.6, D50): ui.inspect, ui.screenshot,
 *           ui.invoke, ui.commands, ui.menus, the tiles and side panels (ui.tiles.*, ui.layout.reset, ui.inspector.mode,
 *           ui.inspector.toggle, ui.sidebar.toggle), the controls (ui.controls.list, ui.controls.set, ui.wheel) on the ControlServer of mne_engine, with an instance file, so
 *           scripts, tests and the MCP gateway reach the user interface of every application.
 */

#ifndef VIZ_WINDOW_ENDPOINT_H
#define VIZ_WINDOW_ENDPOINT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/json.h>
#include <mne/engine/engine_error.h>
#include <mne/viz/viz_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::viz
//=============================================================================================================

namespace mne
{
class CommandRegistry;
class ControlServer;
struct ApplicationInstance;
struct CommandEntry;
struct CommandError;
} // namespace mne

namespace mne::viz
{

class ApplicationWindow;

//=============================================================================================================
/**
 * @brief The control endpoint of an application window: ui.* entries in a CommandRegistry, served by a
 * ControlServer on loopback with an instance file "<application>-<pid>.json". The handlers run on the window's
 * thread (ApplicationWindow::post()); a call from another thread waits for the window's next update(), a call on the
 * window's thread (e.g. from its palette) runs at once.
 *
 * | Id | Does |
 * |---|---|
 * | ui.inspect | The window as JSON (ApplicationWindow::inspect()), or one of its tiles |
 * | ui.screenshot | The window or a tile drawn offscreen as PNG (base64, or written to a file) |
 * | ui.invoke | Runs a command of the window, the palette or a menu, as the user would |
 * | ui.commands | The commands ui.invoke runs: the palette's entries |
 * | ui.menus | The menu bar |
 * | ui.tiles.list | Every tile shown or hidden, the step, the side panel, the inspector mode and the layout |
 * | ui.tiles.show, ui.tiles.hide | Shows or hides a tile in the current step (WindowLayout, undoable) |
 * | ui.layout.reset | The current step's layout as the application declared it (View menu, palette) |
 * | ui.inspector.mode | When the inspector opens: automatic, always or hidden |
 * | ui.inspector.toggle | Closes or opens the inspector; closed it stays closed until opened (View menu, palette, Ctrl+Alt+I) |
 * | ui.sidebar.toggle | Collapses or opens the side panel (View menu, palette, Ctrl+Alt+S) |
 * | ui.drop | Drops files on the window, as the user drags them from the file manager |
 * | ui.controls.list | Every control the person can use: the fields of the side panel's and the inspector's forms, each tile's view kinds, quick controls and menu, the workflow steps and the rail, with values and, while disabled, the reason shown |
 * | ui.controls.set | Uses one of them as the person does; a disabled one is refused with its reason |
 * | ui.wheel | Turns the wheel over the side panel, an inspector section, a tile or a point, as the person does |
 *
 * The endpoint either owns its registry (MNE Scan's window, whose application commands live in the acquisition
 * service) or adds the ui.* entries to the registry of an Application, which serves them with its own commands.
 * Agents can only observe until the operator grants permission to act (ControlServer).
 *
 * @snippet ex_viz_application/main.cpp frame_usage
 *
 * @since 3.0.0
 */
class VIZSHARED_EXPORT WindowEndpoint
{
public:
    //=========================================================================================================
    /**
     * Fills a registry of its own with the ui.* entries; the channel opens with open().
     *
     * @param[in] window        The window; it outlives the endpoint.
     * @param[in] application   Name of the instance files, e.g. "mne_scan_window".
     *
     * @since 3.0.0
     */
    WindowEndpoint(ApplicationWindow& window, std::string application);

    //=========================================================================================================
    /**
     * Adds the ui.* entries to @p registry; the channel opens with open() and serves the whole registry.
     *
     * @param[in] window        The window; it outlives the endpoint.
     * @param[in] registry      The application's registry; it outlives the endpoint.
     * @param[in] application   Name of the instance files, e.g. "mne_analyze".
     *
     * @since 3.0.0
     */
    WindowEndpoint(ApplicationWindow& window, CommandRegistry& registry, std::string application);

    //=========================================================================================================
    /**
     * Closes the channel, removes the instance file and the ui.* entries of a registry it does not own.
     *
     * @since 3.0.0
     */
    ~WindowEndpoint();

    WindowEndpoint(const WindowEndpoint&) = delete;
    WindowEndpoint& operator=(const WindowEndpoint&) = delete;
    WindowEndpoint(WindowEndpoint&&) = delete;
    WindowEndpoint& operator=(WindowEndpoint&&) = delete;

    //=========================================================================================================
    /**
     * Opens the control channel and writes the instance file.
     *
     * @param[in] version           The application's version.
     * @param[in] agents_may_act    Whether agents may act from the start (a headless instance an agent's gateway
     *                              started); otherwise they observe until the operator grants acting.
     *
     * @return The instance, or Failed.
     *
     * @since 3.0.0
     */
    EngineExpected<ApplicationInstance> open(const std::string& version, bool agents_may_act = false);

    //=========================================================================================================
    /**
     * Makes the endpoint follow the grant of agents remembered for another program (agents.act.\<program\> of
     * settings.json), e.g. MNE Scan's window that of its service "mne_scan"; call it before open().
     *
     * @param[in] program   The program; empty for the endpoint's application.
     *
     * @since 3.0.0
     */
    void set_grant_program(std::string program);

    /** Closes the channel and removes the instance file; idempotent. @since 3.0.0 */
    void close();

    /** @return The registry the endpoint serves. @since 3.0.0 */
    [[nodiscard]] CommandRegistry& registry() noexcept;

    /** @return The name of the instance files. @since 3.0.0 */
    [[nodiscard]] const std::string& application() const noexcept;

    /** @return The instance once open. @since 3.0.0 */
    [[nodiscard]] const ApplicationInstance& instance() const noexcept;

    /** @return The server once open; nullptr before. @since 3.0.0 */
    [[nodiscard]] ControlServer* server() noexcept;

    //=========================================================================================================
    /**
     * Runs a task on the window's thread: at once on that thread, else at the window's next update().
     *
     * @param[in] task      The task.
     * @param[in] timeout   How long to wait for the window.
     *
     * @return The task's outcome, or "timeout" if the window did not update in time.
     *
     * @since 3.0.0
     */
    std::expected<JSONValue, CommandError> on_window(const std::function<std::expected<JSONValue, CommandError>()>& task,
                                                     std::chrono::milliseconds timeout = std::chrono::seconds(20));

    //=========================================================================================================
    /**
     * Makes the examples of the commands that name a tile (ui.inspect, ui.screenshot, ui.tiles.*) name a tile of
     * this window, so that every example of the registry works in the application.
     *
     * @param[in] tile      The id of a tile of the window.
     *
     * @since 3.0.0
     */
    void set_example_tile(const std::string& tile);

    //=========================================================================================================
    /**
     * Gives a command of the window this application's own examples, for a control or a part of the window that only
     * it has (e.g. MNE Analyze's inspector section "view" for ui.controls.set); every example must work there.
     *
     * @param[in] id        The command, e.g. "ui.controls.set".
     * @param[in] examples  Its examples.
     *
     * @since 3.0.0
     */
    void set_examples(const std::string& id, std::vector<JSONObject> examples);

private:
    void register_commands();
    void register_tool_commands();
    void register_panel_commands();
    /** Registers ui.tool.select, .options, .readout and .apply while the window has tools, with examples of them. */
    void adapt_tool_commands();
    /** Names this window's first rail entry, else its first workflow step, in the examples of ui.controls.set. */
    void set_control_examples();

    ApplicationWindow& m_window;
    std::unique_ptr<CommandRegistry> m_ownRegistry;
    CommandRegistry& m_registry;
    std::string m_application;
    std::thread::id m_windowThread;
    std::unique_ptr<ControlServer> m_server;
    std::unique_ptr<ApplicationInstance> m_instance;
    int m_toolsListener = 0;                                      /**< On the window's tools, which tool.* commands follow. */
    std::vector<std::string> m_toolCommands;                      /**< The tool.\<id\> commands registered. */
    std::string m_toolSignature;                                  /**< The tools they were registered for. */
    bool m_examplesAdapted = false;                               /**< Whether the application has named its own examples. */
    std::string m_exampleTile;                                    /**< The tile the examples name (set_example_tile()); empty: none named. */
    std::map<std::string, std::vector<JSONObject>> m_ownExamples; /**< The application's own examples (set_examples()). */
    std::vector<CommandEntry> m_toolEntries;                      /**< ui.tool.select, .options, .readout and .apply, registered while there are tools. */
    bool m_toolSignatureSet = false;                              /**< Whether the tool commands were registered once. */
    std::string m_grantProgram;                                   /**< The program whose remembered grant the endpoint follows; empty: m_application. */
    int m_panelsListener = 0;                                     /**< On the window's dock, which dock.show.* commands follow. */
    std::vector<std::string> m_panelCommands;                     /**< The dock.show.\<id\> commands registered. */
    std::string m_panelSignature;                                 /**< The panels they were registered for. */
};

} // namespace mne::viz

#endif // VIZ_WINDOW_ENDPOINT_H
