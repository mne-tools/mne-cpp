//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanWindow: the window of MNE Scan 3.0, drawn by mne_viz's workbench and driven by the acquisition
 *           service it attaches to (D37, D38, D40, D42).
 *
 * The window is a client of `mne_scan --headless --control`: it finds the running service or starts one, generates
 * its palette, menus, shortcuts and control panels from the service's command registry, shows the live streams from
 * the service's display rings in shared memory and the published results, walks the operator through the workflow
 * (Session, Devices, Check, Record, Review) with layouts per modality, stores its workspace in the project and offers
 * itself to agents through its own control endpoint (ui.inspect, ui.screenshot, ui.invoke). Closing the window
 * never stops a recording. Toolkit-free: the hosts mne_scan (Qt) and mne_scan_sdl (SDL) show root() and call
 * update() once per frame.
 */

#ifndef MNE_SCAN_WINDOW_H
#define MNE_SCAN_WINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_command_model.h"
#include "scan_live_data.h"
#include "scan_service_link.h"

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class ScanView;
class ScanImpedanceView;
class ScanListPanel;
struct ScanClosedLoopStage;
class ScanAboutPanel;
class ScanUIEndpoint;

//=============================================================================================================
/**
 * @brief The MNE Scan window: workbench shell, views, panels and the link to the acquisition service.
 *
 * @since 3.0.0
 */
class ScanWindow
{
public:
    /** @brief How the window starts. */
    struct Options
    {
        ScanServiceLink::Options service{};  /**< Where the service is and how it is started. */
        bool dark = false;                   /**< Recording Dark instead of Clinic Light. */
        bool drawn_menus = true;             /**< Draw the application menu (SDL); hosts with native menus turn it off. */
        bool control = false;                /**< Open the window's control endpoint (ui.*) with its instance file. */
        std::filesystem::path resources{};   /**< resources/mne_scan; empty for the one next to the executable. */
        std::filesystem::path sample_data{}; /**< MNE-sample-data; empty for resources/data/MNE-sample-data. */
        std::string host{"sdl"};             /**< The host, "qt" or "sdl", for ui.inspect. */
        std::string version{"3.0.0"};        /**< The version shown. */
        std::string project{};               /**< A project loaded once connected; empty for the welcome screen. */
    };

    /** @brief What the window needs from its host besides its RenderSurface services; every hook is optional. */
    struct HostHooks
    {
        std::function<void()> menus_changed; /**< Rebuild native menus from menus(). */
        std::function<void()> close;         /**< Close the window now. */
    };

    //=========================================================================================================
    /**
     * Makes the window; nothing connects before start().
     *
     * @param[in] options   How it starts.
     *
     * @since 3.0.0
     */
    explicit ScanWindow(Options options);

    //=========================================================================================================
    /**
     * Saves the workspace, closes the control endpoint and the link; the service keeps running.
     *
     * @since 3.0.0
     */
    ~ScanWindow();

    ScanWindow(const ScanWindow&) = delete;
    ScanWindow& operator=(const ScanWindow&) = delete;
    ScanWindow(ScanWindow&&) = delete;
    ScanWindow& operator=(ScanWindow&&) = delete;

    /** @param[in] hooks     What the host offers. @since 3.0.0 */
    void set_host(HostHooks hooks);

    //=========================================================================================================
    /**
     * @return The client the host shows: the shell, with the drawn application menu over it when
     *         Options::drawn_menus is set.
     *
     * @since 3.0.0
     */
    [[nodiscard]] viz::RenderSurfaceClient& root();

    /** @return The shell. @since 3.0.0 */
    [[nodiscard]] viz::WorkbenchShell& shell();

    /** @return The workspace of tiles. @since 3.0.0 */
    [[nodiscard]] viz::TileWorkspace& workspace();

    /** @return The link to the service. @since 3.0.0 */
    [[nodiscard]] ScanServiceLink& link();

    /** @return The commands generated from the registry. @since 3.0.0 */
    [[nodiscard]] const ScanCommandModel& commands() const;

    //=========================================================================================================
    /**
     * Connects to the service (or starts one) and opens the control endpoint if asked.
     *
     * @since 3.0.0
     */
    void start();

    //=========================================================================================================
    /**
     * Advances the window once per frame on the host's thread: hands the service's answers and notifications over,
     * reads the live streams, fetches changed results, runs the requests of the control endpoint.
     *
     * @param[in] now_ms    The host's clock.
     *
     * @since 3.0.0
     */
    void update(std::int64_t now_ms);

    //=========================================================================================================
    /**
     * Runs a command of the window, the palette, a menu or the service, as the user would.
     *
     * @param[in] command   A command id, e.g. "step.devices", "view.add.spectrum" or "scan.start".
     *
     * @since 3.0.0
     */
    void trigger(const std::string& command);

    /** @return The menus, for the host's native menu bar. @since 3.0.0 */
    [[nodiscard]] std::vector<viz::MenuItemDescription> menus() const;

    //=========================================================================================================
    /**
     * The user wants to close the window. While the service records, a dialog asks whether to keep recording in the
     * service (the window closes, the recording goes on), to stop the recording and close, or to stay.
     *
     * @return Whether the window may close now.
     *
     * @since 3.0.0
     */
    bool request_close();

    /** @param[in] dark  Recording Dark or Clinic Light. @since 3.0.0 */
    void set_dark(bool dark);

    /** @return The theme. @since 3.0.0 */
    [[nodiscard]] const viz::Theme& theme() const
    {
        return m_theme;
    }

    /** @return The current workflow step: "session", "devices", "check", "record" or "review". @since 3.0.0 */
    [[nodiscard]] const std::string& step() const
    {
        return m_step;
    }

    /** @return The service's last status (observe.status). @since 3.0.0 */
    [[nodiscard]] const JSONObject& status() const
    {
        return m_status;
    }

    //=========================================================================================================
    /**
     * @return The window as JSON for ui.inspect and tests: connection, step, theme, setup, tiles with their views,
     *         side panel, inspector, dialog, toasts, alerts, recording and the agent access.
     *
     * @since 3.0.0
     */
    [[nodiscard]] JSONObject inspect();

    //=========================================================================================================
    /**
     * Draws the window or one of its tiles offscreen through mne_viz's software renderer.
     *
     * @param[in] tile      A tile id; empty for the whole window.
     * @param[in] width     Width in logical units; 0 for the current size (1600 without a host).
     * @param[in] height    Height in logical units; 0 for the current size (1000 without a host).
     * @param[in] ratio     Device pixel ratio.
     *
     * @return The image, or nothing for an unknown tile.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::optional<viz::Image> screenshot(const std::string& tile = {}, int width = 0, int height = 0, double ratio = 1.0);

    //=========================================================================================================
    /**
     * Runs a function on the window's thread in the next update(), e.g. from the control endpoint.
     *
     * @param[in] task  The function.
     *
     * @since 3.0.0
     */
    void post(std::function<void()> task);

    /** @return The window's control endpoint; nullptr unless Options::control. @since 3.0.0 */
    [[nodiscard]] ScanUIEndpoint* endpoint();

    //=========================================================================================================
    /**
     * @param[in] tile  A tile id.
     *
     * @return The view the tile shows, or nullptr.
     *
     * @since 3.0.0
     */
    [[nodiscard]] ScanView* view(const std::string& tile) const;

    /** @return Whether the last frame of root() showed nothing new (no damage). @since 3.0.0 */
    [[nodiscard]] bool last_frame_unchanged() const;

    /** @return The modality the layout follows: "meg", "eeg", "hpi", "mri", "rtfmri", "fnirs" or "fus". @since 3.0.0 */
    [[nodiscard]] const std::string& modality() const
    {
        return m_modality;
    }

private:
    class RootView;
    struct TileSpec;
    struct NodeForm;

    // Connection and service state
    void on_connected();
    void on_notification(const ScanServiceLink::Notification& notification);
    void apply_status(const JSONObject& status);
    void apply_stopped(const JSONValue& status);
    void apply_event(const JSONObject& event);
    void apply_setup(const JSONObject& setup);
    void refresh_registry();
    void refresh_presets();
    void call(const std::string& method, JSONObject params, std::function<void(const JSONValue&)> done = {}, bool quiet = false);

    // Commands
    void on_command(const std::string& command);
    bool run_service_command(const std::string& id);
    void go_to_step(const std::string& step);
    void load_setup(const std::string& file, const std::string& uri = {}, const std::string& next_step = "record");
    void replay_sample_data();
    void open_project();
    void save_project();
    void choose_file(const viz::FileDialogRequest& request, std::function<void(const std::string&)> chosen);
    void toggle_record();
    void confirm_stop_recording();
    void add_marker(const std::string& key);
    void grant_agents(bool act);
    void show_error(const std::string& title, const CommandError& error);
    void show_rail_panel(const std::string& id);
    void show_command_form(const ScanCommand& command);
    void on_health(const std::string& id);
    void note_recent_setup(const std::string& file);
    [[nodiscard]] std::string marker_label(int code) const;
    [[nodiscard]] std::string setup_title() const;
    [[nodiscard]] std::vector<viz::RailEntry> rail_entries() const;

    // Chrome
    void build_window_commands();
    void update_palette_and_menus();
    void update_steps();
    void update_chrome();
    void update_status_bar();
    void update_health();
    void update_strip();
    void update_alerts();
    void update_welcome();
    void update_inspector();
    void update_event_panel();

    // Devices
    void select_preset(const std::string& id);
    void open_selected_preset();
    void show_device_panels();
    NodeForm& node_form(const std::string& prefix, bool inspector);
    void read_live_values(const std::string& prefix, viz::SettingsForm& form);
    [[nodiscard]] viz::InspectorSection quality_section() const;
    [[nodiscard]] std::string node_type(const std::string& node) const;
    void measure_impedances();
    void apply_live_value(const std::string& id, const JSONValue& value);

    // Views and layouts
    void attach_streams();
    void fetch_results(std::int64_t now_ms);
    void apply_result(const std::shared_ptr<ScanResultData>& result);
    void apply_layout(const std::string& modality);
    void add_view(const std::string& kind, const std::string& target = {}, viz::DockSide side = viz::DockSide::Right);
    bool add_tile(const TileSpec& spec);
    void clear_tiles();
    void on_quick_control(const std::string& tile, const std::string& control, viz::QuickControlAction action, int value);
    void on_view_kind(const std::string& tile, int kind);
    void refresh_live_views(std::int64_t now_ms);
    void save_workspace();
    void restore_workspace(const JSONObject& workspace);
    [[nodiscard]] std::string detect_modality() const;
    [[nodiscard]] ScanStreamData* main_stream() const;
    [[nodiscard]] ScanStreamData* main_image_stream() const;
    [[nodiscard]] double task_block_seconds() const;
    [[nodiscard]] std::vector<ScanClosedLoopStage> closed_loop_stages() const;
    [[nodiscard]] std::string condition_name(const std::string& comment) const;
    void update_inspector_quality();
    void fetch_source_space();
    [[nodiscard]] std::string result_node(std::string_view kind) const;
    void open_review();

    Options m_options;
    viz::Theme m_theme;
    viz::TileWorkspace m_workspace;
    viz::WorkbenchShell m_shell;
    std::unique_ptr<RootView> m_root;
    std::unique_ptr<viz::FontTextMetrics> m_metrics;
    ScanServiceLink m_link;
    ScanCommandModel m_commands;
    HostHooks m_host;
    std::shared_ptr<viz::Image> m_logo;

    // Service state
    ScanServiceLink::State m_linkState = ScanServiceLink::State::Idle;
    JSONObject m_status;
    JSONArray m_presets;
    JSONObject m_setup;
    std::string m_setupFile;
    std::string m_setupName;
    std::string m_projectTitle;
    std::string m_serviceState{"idle"};
    std::deque<JSONObject> m_events;
    std::int64_t m_lastEvent = 0;
    bool m_registryDirty = false;
    std::int64_t m_registryRequested = -1;
    std::vector<std::string> m_recent;
    std::vector<std::string> m_recentFiles;
    JSONObject m_savedWorkspace;
    std::set<std::string> m_acknowledged;

    // Workflow
    std::string m_step{"session"};
    std::string m_modality{"eeg"};
    std::string m_selectedPreset;
    std::string m_openedDevice;
    std::string m_recordedFile;
    std::string m_reviewFile;
    bool m_layoutApplied = false;
    bool m_closeAfterStop = false;
    bool m_closing = false;

    // Live data and views
    std::map<std::string, std::unique_ptr<ScanStreamData>> m_streams;
    std::map<std::string, std::shared_ptr<ScanResultData>> m_results;
    std::map<std::string, std::int64_t> m_resultVersions;
    std::map<std::string, std::unique_ptr<ScanView>> m_views;
    std::map<std::string, std::string> m_tileKinds;
    std::map<std::string, int> m_tileConditions;
    std::map<std::string, std::uint64_t> m_imageRevision;
    std::shared_ptr<const ScanSourceSpace> m_sourceSpace;
    bool m_sourceSpaceRequested = false;
    JSONObject m_latency;
    std::unique_ptr<ScanImpedanceView> m_impedanceView;
    viz::RenderSurfaceSize m_hostSize;
    std::set<std::string> m_pendingResults;
    std::int64_t m_now = 0;
    std::int64_t m_lastResults = 0;
    std::int64_t m_lastImages = 0;
    std::int64_t m_lastRepaint = 0;
    std::int64_t m_lastQuality = 0;
    std::int64_t m_layoutChangedAt = -1;
    std::int64_t m_statusAt = 0;
    double m_traceGain = 1.0;
    double m_traceWindow = 10.0;

    // Panels and forms
    std::unique_ptr<ScanListPanel> m_devicePanel;
    std::unique_ptr<ScanListPanel> m_pipelinePanel;
    std::unique_ptr<ScanListPanel> m_eventPanel;
    std::unique_ptr<ScanAboutPanel> m_aboutPanel;
    std::unique_ptr<viz::SettingsForm> m_presetForm;
    std::unique_ptr<viz::FormView> m_presetView;
    std::unique_ptr<viz::SettingsForm> m_deviceForm;
    std::unique_ptr<viz::FormView> m_deviceView;
    std::unique_ptr<viz::SettingsForm> m_settingsForm;
    std::unique_ptr<viz::FormView> m_settingsView;
    std::unique_ptr<viz::SettingsForm> m_notesForm;
    std::unique_ptr<viz::FormView> m_notesView;
    std::map<std::string, std::unique_ptr<NodeForm>> m_nodeForms;
    std::vector<std::unique_ptr<NodeForm>> m_retiredForms; // replaced forms the inspector may still show until it is rebuilt
    std::unique_ptr<viz::SettingsForm> m_commandForm;
    std::unique_ptr<viz::FormView> m_commandView;
    std::string m_commandId;
    std::unique_ptr<viz::TraceBuffer> m_reviewBuffer;
    std::unique_ptr<viz::TraceBrowserClient> m_reviewBrowser;
    std::string m_railActive;
    bool m_applyingValues = false;

    // Automation
    std::unique_ptr<ScanUIEndpoint> m_endpoint;
    std::mutex m_postMutex;
    std::deque<std::function<void()>> m_posted;
    bool m_agentsMayAct = false;
    std::string m_grantText;
};

//=============================================================================================================
/**
 * @brief The command line of the window hosts mne_scan and mne_scan_sdl.
 *
 * @since 3.0.0
 */
struct ScanWindowArguments
{
    ScanWindow::Options options{}; /**< The window's options. */
    int width = 1600;              /**< Initial width. */
    int height = 1000;             /**< Initial height. */
    int frames = -1;               /**< Frames to run before quitting, for tests; -1 until the window closes. */
    bool stats = false;            /**< --stats: draw continuously and print the frame times when the window closes. */
    bool help = false;             /**< --help was given. */
    std::string error{};           /**< What is wrong with the command line; empty if nothing. */
};

//=============================================================================================================
/**
 * Reads the window's command line:
 *     [<project.mna>] [--dark] [--service PATH] [--attach] [--no-control] [--size WxH] [--frames N] [--stats] [--help]
 *
 * @param[in] argc  Argument count.
 * @param[in] argv  Arguments.
 * @param[in] host  "qt" or "sdl".
 *
 * @return The arguments; ScanWindowArguments::error says what is wrong.
 *
 * @since 3.0.0
 */
ScanWindowArguments parse_scan_window_arguments(int argc, char* argv[], const std::string& host);

//=============================================================================================================
/**
 * @param[in] program   The executable's name.
 *
 * @return The window's usage text.
 *
 * @since 3.0.0
 */
std::string scan_window_usage(const std::string& program);

//=============================================================================================================
/**
 * @brief Frame times of a window host (--stats), by what the frames showed: nothing new, live data of the Record
 * step, anything else.
 *
 * @since 3.0.0
 */
class ScanFrameStatistics
{
public:
    //=========================================================================================================
    /**
     * Counts a frame.
     *
     * @param[in] milliseconds  What the host spent on it.
     * @param[in] window        The window, for the step, the state of the acquisition and the frame's damage.
     *
     * @since 3.0.0
     */
    void add(double milliseconds, const ScanWindow& window);

    //=========================================================================================================
    /**
     * @param[in] host  The host and its renderer, e.g. "SDL GPU (metal)".
     *
     * @return The median and the 99th percentile of each kind of frame, one line each.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::string summary(const std::string& host) const;

private:
    std::vector<double> m_unchanged;
    std::vector<double> m_live;
    std::vector<double> m_other;
};

} // namespace mne

#endif // MNE_SCAN_WINDOW_H
