//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_ui_endpoint.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanUIEndpoint: the control endpoint of the MNE Scan window (T15.6): ui.inspect, ui.screenshot and
 *           ui.invoke on the same ControlServer machinery as the service, with an instance file of its own
 *           ("mne_scan_window"), so scripts, tests and the MCP gateway reach the user interface too.
 */

#ifndef MNE_SCAN_UI_ENDPOINT_H
#define MNE_SCAN_UI_ENDPOINT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class ScanWindow;

//=============================================================================================================
/**
 * Renders a screenshot as PNG.
 *
 * @param[in] image     An RGBA image of mne_viz.
 *
 * @return The PNG file's bytes.
 *
 * @since 3.0.0
 */
std::vector<std::uint8_t> scan_png_of(const viz::Image& image);

//=============================================================================================================
/**
 * @brief The window's control endpoint: a CommandRegistry with ui.inspect, ui.screenshot, ui.invoke and ui.commands,
 * served by a ControlServer on loopback with an instance file "mne_scan_window-<pid>.json". Handlers run on the
 * window's thread (ScanWindow::post()); a call waits for the window's next update().
 *
 * | Id | Does |
 * |---|---|
 * | ui.inspect | The window as JSON: step, theme, tiles and their views, panels, dialog, toasts, recording, agent access |
 * | ui.screenshot | The window or a tile drawn offscreen as PNG (base64, or written to a file) |
 * | ui.invoke | Runs a command of the window, the palette or a menu, as the user would |
 * | ui.commands | The commands ui.invoke runs: the window's own and the service's palette entries |
 *
 * @since 3.0.0
 */
class ScanUIEndpoint
{
public:
    //=========================================================================================================
    /**
     * Fills the registry; the channel opens with open().
     *
     * @param[in] window    The window; it outlives the endpoint.
     *
     * @since 3.0.0
     */
    explicit ScanUIEndpoint(ScanWindow& window);

    //=========================================================================================================
    /**
     * Closes the channel and removes the instance file.
     *
     * @since 3.0.0
     */
    ~ScanUIEndpoint();

    ScanUIEndpoint(const ScanUIEndpoint&) = delete;
    ScanUIEndpoint& operator=(const ScanUIEndpoint&) = delete;
    ScanUIEndpoint(ScanUIEndpoint&&) = delete;
    ScanUIEndpoint& operator=(ScanUIEndpoint&&) = delete;

    //=========================================================================================================
    /**
     * Opens the control channel and writes the instance file.
     *
     * @param[in] version   The application's version.
     *
     * @return The instance, or Failed.
     *
     * @since 3.0.0
     */
    EngineExpected<ApplicationInstance> open(const std::string& version);

    /** Closes the channel and removes the instance file; idempotent. @since 3.0.0 */
    void close();

    /** @return The registry of the ui.* commands. @since 3.0.0 */
    [[nodiscard]] CommandRegistry& registry() noexcept;

    /** @return The instance once open. @since 3.0.0 */
    [[nodiscard]] const ApplicationInstance& instance() const noexcept;

    /** @return The server once open; nullptr before. @since 3.0.0 */
    [[nodiscard]] ControlServer* server() noexcept;

    /** Name of the window's instance files. */
    static constexpr const char* kApplication = "mne_scan_window";

private:
    CommandOutcome on_window(const std::function<CommandOutcome()>& task, std::chrono::milliseconds timeout = std::chrono::seconds(20));
    void register_commands();

    ScanWindow& m_window;
    CommandRegistry m_registry;
    std::unique_ptr<ControlServer> m_server;
    ApplicationInstance m_instance;
};

} // namespace mne

#endif // MNE_SCAN_UI_ENDPOINT_H
