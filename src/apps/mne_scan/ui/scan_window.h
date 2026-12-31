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
 * (Session, Devices, Digitize, Check, Record, Review) with layouts per modality, stores its workspace in the project and offers
 * itself to agents through its own control endpoint (ui.inspect, ui.screenshot, ui.invoke). Closing the window
 * never stops a recording. Toolkit-free: run_scan_window() (scan_window_host.h) shows root() in a viz::WorkbenchHost,
 * Qt or SDL as `mne_scan --backend` chooses, and calls update() once per frame.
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

class DigitizeNextFigure;
class DigitizePointsFigure;
class DigitizeScene;
class DigitizeSession;
class ScanView;
class ScanImpedanceView;
class ScanListPanel;
struct ScanClosedLoopStage;
class ScanAboutPanel;

//=============================================================================================================
/**
 * @brief The MNE Scan window: workbench shell, views, panels and the link to the acquisition service; an
 * application window of the shared frame (viz::ApplicationWindow), so viz::run_application_window() hosts it and
 * viz::WindowEndpoint serves its ui.* control endpoint.
 *
 * @since 3.0.0
 */
class ScanWindow : public viz::ApplicationWindow
{
public:
    /** @brief How the window starts. */
    struct Options
    {
        ScanServiceLink::Options service{};  /**< Where the service is and how it is started. */
        bool dark = false;                   /**< Dark instead of Light. */
        bool drawn_menus = false;            /**< Draw the menu bar above the window (hosts without native menus: SDL on Windows, Linux and in the browser). */
        bool control = false;                /**< Open the window's control endpoint (ui.*) with its instance file. */
        std::filesystem::path resources{};   /**< resources/mne_scan; empty for the one next to the executable. */
        std::filesystem::path sample_data{}; /**< MNE-sample-data; empty for resources/data/MNE-sample-data. */
        std::string host{"sdl"};             /**< The host, "qt" or "sdl", for ui.inspect. */
        std::string version{"3.0.0"};        /**< The version shown. */
        std::string project{};               /**< A project loaded once connected; empty for the welcome screen. */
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
    ~ScanWindow() override;

    ScanWindow(const ScanWindow&) = delete;
    ScanWindow& operator=(const ScanWindow&) = delete;
    ScanWindow(ScanWindow&&) = delete;
    ScanWindow& operator=(ScanWindow&&) = delete;

    /** @param[in] hooks     What the host offers; every hook is optional. @since 3.0.0 */
    void set_host(viz::ApplicationHostHooks hooks) override;

    //=========================================================================================================
    /**
     * @return The client the host shows: the shell, with the drawn menu bar above it when Options::drawn_menus
     *         is set.
     *
     * @since 3.0.0
     */
    [[nodiscard]] viz::RenderSurfaceClient& root() override;

    /** @return Where the shell lies in root(): below the drawn menu bar. @since 3.0.0 */
    [[nodiscard]] viz::Point shell_origin() const override;

    /** @return The shell. @since 3.0.0 */
    [[nodiscard]] viz::WorkbenchShell& shell();

    /** @return The workspace of tiles. @since 3.0.0 */
    [[nodiscard]] viz::TileWorkspace& workspace() override;

    /** @return The window management: hidden tiles per step, the side panel and the inspector mode. @since 3.0.0 */
    [[nodiscard]] viz::WindowLayout& window_layout() override;

    /** @return "MNE Scan". @since 3.0.0 */
    [[nodiscard]] std::string title() const override;

    /** @return The link to the service. @since 3.0.0 */
    [[nodiscard]] ScanServiceLink& link();

    /** @return The commands generated from the registry. @since 3.0.0 */
    [[nodiscard]] const ScanCommandModel& commands() const;

    /** @return The form of the Settings panel: theme, signal quality and whether agents may always act. @since 3.0.0 */
    [[nodiscard]] viz::SettingsForm& settings_form();

    //=========================================================================================================
    /**
     * Connects to the service (or starts one) and opens the control endpoint if asked.
     *
     * @since 3.0.0
     */
    void start() override;

    //=========================================================================================================
    /**
     * Advances the window once per frame on the host's thread: hands the service's answers and notifications over,
     * reads the live streams, fetches changed results, runs the requests of the control endpoint.
     *
     * @param[in] now_ms    The host's clock.
     *
     * @since 3.0.0
     */
    void update(std::int64_t now_ms) override;

    //=========================================================================================================
    /**
     * Runs a command of the window, the palette, a menu or the service, as the user would.
     *
     * @param[in] command   A command id, e.g. "step.devices", "view.add.spectrum" or "scan.start".
     *
     * @since 3.0.0
     */
    bool trigger(const std::string& command) override;

    /** @return The menus, for the host's native menu bar. @since 3.0.0 */
    [[nodiscard]] std::vector<viz::MenuItemDescription> menus() const override;

    /** @return The palette's entries: the window's commands and the service's. @since 3.0.0 */
    [[nodiscard]] std::vector<viz::PaletteEntry> palette_entries() const override;

    //=========================================================================================================
    /**
     * The user wants to close the window. While the service records, a dialog asks whether to keep recording in the
     * service (the window closes, the recording goes on), to stop the recording and close, or to stay.
     *
     * @return Whether the window may close now.
     *
     * @since 3.0.0
     */
    bool request_close() override;

    /** @param[in] dark  Dark or Light. @since 3.0.0 */
    void set_dark(bool dark) override;

    /** @return The theme. @since 3.0.0 */
    [[nodiscard]] const viz::Theme& theme() const override
    {
        return m_theme;
    }

    /** @return The current workflow step: "session", "devices", "digitize", "check", "record" or "review". @since 3.0.0 */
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
    [[nodiscard]] JSONObject inspect() override;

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
    [[nodiscard]] std::optional<viz::Image> screenshot(const std::string& tile = {}, int width = 0, int height = 0, double ratio = 1.0) override;

    //=========================================================================================================
    /**
     * Runs a function on the window's thread in the next update(), e.g. from the control endpoint.
     *
     * @param[in] task  The function.
     *
     * @since 3.0.0
     */
    void post(std::function<void()> task) override;

    /** @return The window's control endpoint (instance files "mne_scan_window"); nullptr unless Options::control. @since 3.0.0 */
    [[nodiscard]] viz::WindowEndpoint* endpoint();

    /** Name of the window's instance files. */
    static constexpr const char* kEndpointApplication = "mne_scan_window";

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
    [[nodiscard]] bool last_frame_unchanged() const override;

    /** @return The kinds of frames of --stats: unchanged, live data of the Record step, other. @since 3.0.0 */
    [[nodiscard]] std::vector<std::string> frame_kinds() const override;

    /** @return The kind of the frame just drawn (frame_kinds()). @since 3.0.0 */
    [[nodiscard]] std::string frame_kind() const override;

    /** @return The effects of a command of the service the window runs (its registry), for ui.invoke. @since 3.0.0 */
    [[nodiscard]] std::optional<std::uint32_t> command_effects(const std::string& command) const override;

    /** @return The modality the layout follows: "meg", "eeg", "hpi", "mri", "rtfmri", "fnirs" or "fus". @since 3.0.0 */
    [[nodiscard]] const std::string& modality() const
    {
        return m_modality;
    }

private:
    struct TileSpec;
    struct NodeForm;

    // Connection and service state
    void on_connected();
    void on_notification(const ScanServiceLink::Notification& notification);
    void apply_status(const JSONObject& status);
    void apply_stopped(const JSONValue& status);
    void apply_event(const JSONObject& event);
    void apply_trigger(const JSONObject& event);
    [[nodiscard]] std::deque<JSONObject>::const_iterator run_events() const;
    /** Releases the previous setup's views before attaching new display rings. @since 3.0.0 */
    void reset_setup_views();
    void apply_setup(const JSONObject& setup);
    void refresh_registry();
    void refresh_presets();
    void call(const std::string& method, JSONObject params, std::function<void(const JSONValue&)> done = {}, bool quiet = false);

    // Commands
    void on_command(const std::string& command);
    bool run_service_command(const std::string& id);
    void go_to_step(const std::string& step);
    void start_unstarted_setup();
    void enter_layout();
    void load_setup(const std::string& file, const std::string& uri = {}, const std::string& next_step = "record");
    void replay_sample_data();
    void open_project();
    void save_project();
    void choose_file(const viz::FileDialogRequest& request, std::function<void(const std::string&)> chosen);
    void toggle_record();
    void confirm_stop_recording();
    void add_marker(const std::string& key);
    void grant_agents(bool act, bool always);
    void update_agent_banners();
    void ask_stimulation();
    void confirm_stimulation(bool confirm);
    void show_error(const std::string& title, const CommandError& error);
    void show_rail_panel(const std::string& id);
    void show_command_form(const viz::RegistryCommand& command);
    void on_health(const std::string& id);
    void note_recent_setup(const std::string& file);
    [[nodiscard]] std::string marker_label(int code) const;
    [[nodiscard]] std::string setup_title() const;
    [[nodiscard]] std::vector<viz::RailEntry> rail_entries() const;

    // Chrome
    void build_window_commands();
    void open_manual();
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
    void read_live_values(const std::string& prefix);
    [[nodiscard]] viz::InspectorSection quality_section() const;
    [[nodiscard]] std::string node_type(const std::string& node) const;
    void measure_impedances();
    void apply_live_value(const std::string& id, const JSONValue& value);

    // Digitize (D59): the views of MNE Digitize on a mirror of the service's digitization
    void enter_digitize();
    void refresh_digitization(std::int64_t now_ms);
    void refresh_helmet(std::int64_t now_ms);
    void run_digitize(const std::string& id, JSONObject params = {});
    void on_digitize_action(const std::string& key);
    void update_digitize_form();
    /** Makes the window's endpoint grant agents what the service grants them (@p grant: its control.access). */
    void sync_endpoint_grant(const JSONObject& grant);
    void apply_digitize_theme();
    [[nodiscard]] std::vector<viz::InspectorSection> digitize_sections() const;
    [[nodiscard]] JSONObject inspect_digitize() const;

    // Views and layouts
    void attach_streams();
    void fetch_results(std::int64_t now_ms);
    void refresh_alpha(std::int64_t now_ms);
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
    void take_saved_workspace(JSONObject workspace, std::uint64_t theme_revision);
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
    mutable unsigned m_panelMenuState = 0;   // WorkbenchShell::panel_menu_state() of the menus the host shows
    mutable std::size_t m_tileMenuState = 0; // WindowLayout::tile_menu_state() of the menus the host shows
    viz::WindowLayout m_windowLayout;
    std::unique_ptr<viz::WorkbenchRoot> m_root;
    std::unique_ptr<viz::FontTextMetrics> m_metrics;
    ScanServiceLink m_link;
    ScanCommandModel m_commands;
    viz::ApplicationHostHooks m_host;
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
    std::uint64_t m_themeRevision = 0; // counts theme changes, so a workspace that arrives later keeps the operator's theme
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
    bool m_triggerKnown = true; /**< Whether the command trigger() runs was known: the window's or the service's. */
    int m_panelsListener = 0;   /**< On the panels of the dock, which View › Panels follows. */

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
    std::int64_t m_lastAlpha = -1;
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

    // Digitize: the mirror outlives its views, a form its view
    std::unique_ptr<DigitizeSession> m_digitizeMirror;
    std::unique_ptr<DigitizeScene> m_digitizeScene;
    std::unique_ptr<DigitizeNextFigure> m_digitizeNext;
    std::unique_ptr<viz::FigureView> m_digitizeNextView;
    std::unique_ptr<DigitizePointsFigure> m_digitizePoints;
    std::unique_ptr<viz::FigureView> m_digitizePointsView;
    std::unique_ptr<viz::SettingsForm> m_digitizeForm;
    std::unique_ptr<viz::FormView> m_digitizeFormView;
    std::int64_t m_digitizePolled = 0;
    bool m_digitizePending = false;
    std::int64_t m_helmetPolled = 0;
    bool m_helmetPending = false;
    std::string m_helmetSystem;       /**< The helmet of the setup's MEG system; "none" for none. */
    std::int64_t m_helmetVersion = 0; /**< The version of the HPI fit the helmet is placed by. */

    // Automation
    std::unique_ptr<viz::WindowEndpoint> m_endpoint;
    std::mutex m_postMutex;
    std::deque<std::function<void()>> m_posted;
    bool m_agentsMayAct = false;
    bool m_agentsRemembered = false; /**< Whether the operator remembered the grant for MNE Scan (D67). */
    std::string m_grantText;
    viz::StatusItem m_agentActivity;        /**< Latest agent change, separate from the access indicator and safety banners. */
    std::string m_recordingFormat = "fiff"; /**< Format of the next recording. */
    std::string m_recordingFolder;          /**< The operator's recording folder, as the service has it (D67). */
    std::string m_stimulationAsked;         /**< The stimulation protocol the operator was asked about, so its dialog shows once. */
};

} // namespace mne

#endif // MNE_SCAN_WINDOW_H
