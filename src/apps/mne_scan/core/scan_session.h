//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_session.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanSession: the acquisition side of MNE Scan, without a window and without Qt (D37).
 *
 * A session owns everything an acquisition needs: the engine with its node types, the opened devices (by URI through
 * mne_acq's DeviceRegistry), the MNA project with the loaded setup, the compiled setup and its BlockExecutor on a
 * thread of its own, the event log (markers, alerts, parameter changes, client changes) and the CommandRegistry that
 * offers all of it. The window (P6), scripts and agents act only through the registry, in this process or over the
 * control channel (open_control_channel()), so `mne_scan --headless` is the acquisition service and closing the
 * window never ends a recording.
 *
 * Commands (static, D40; each with its effects, the states it applies in and a result schema):
 *
 * | Id | Does |
 * |---|---|
 * | scan.status, scan.start, scan.stop, scan.quit | State; start and stop the acquisition; end the service |
 * | setup.list, setup.load, setup.save, setup.get | Setups of an MNA project (.mna, .mnx) |
 * | workspace.get, workspace.set | The window's workspace, stored in the project next to the setup (D42) |
 * | device.list, device.open, device.close, device.impedances, preset.list | Devices by URI or preset (D41); electrode impedances |
 * | recording.start, recording.pause, recording.resume, recording.stop, recording.status | Recording to FIFF |
 * | marker.add | A marker in the event log and the recording |
 * | observe.status, observe.events, observe.alerts, observe.latency, observe.buffers, observe.results, observe.result | Observation |
 * | stream.list | The display rings in shared memory, for live views in other processes |
 * | stream.info | The channels of a node's view: names, types, positions, bad channels, geometry |
 * | digitize.* | The Digitize step (D59): the digitize.* commands of MNE Digitize on the session's digitization |
 *
 * Live entries appear with what they belong to: "devices/<device>/<control>" with an opened device and
 * "pipeline/<node>/<parameter>" (and ".../results/<name>") with a loaded setup.
 *
 * States: "idle" (no setup), "ready" (a setup is compiled), "running", "stopped" (the run ended; start() runs the
 * setup again from its beginning).
 *
 * Agents (D23, D40): agents on the control channel observe until the operator grants them to act. A session made with
 * Options::agents_act_on_simulation (mne_scan --headless --control --grant-agents, for replays and tests without an
 * operator) lets them act from the start, and for its whole life opens simulated devices and file replays only
 * (synthetic://, fiff://, blochsim://, simulated-audio://, the simulated digitizer): a setup, device or digitizer of
 * any other scheme is refused with the error "simulation_only", for every client, so a grant given at the start never
 * reaches hardware.
 *
 * Triggers: a stream with a stimulus channel carries its triggers in its samples, where the graph's nodes find them.
 * A stream without one (fNIRS, functional ultrasound frames) describes them as events (StreamEvent, e.g. the task
 * blocks of synthetic://?design=blocks); while the acquisition runs, the session reads the events of every such stream
 * of its devices that a stream_source reads and logs them as "trigger" events (sample of the reference source, code,
 * label, duration), which the window shows like the triggers of a stimulus channel and an active recording keeps as
 * annotations.
 *
 * Digitization (D59): the session holds a DigitizeSession, the core of MNE Digitize, and offers its digitize.* commands,
 * so the window's Digitize step, scripts and agents digitize the head with a Polhemus Fastrak or the simulated
 * digitizer, or use the digitization of a file (digitize.load). Once its fiducials are taken, the head_position_stream
 * nodes of the loaded setup fit the head position with the digitized HPI coils, and a recording started then writes
 * the digitization into its measurement info - dig points and the device to head transform of the newest HPI fit made
 * with those coils - and saves it on its own as "<recording>-dig.fif" beside it. Without a digitization, or for MEG
 * without a fit, the recording keeps the device's and the session warns in the event log (safe default, D36: a
 * recording is never refused for want of a digitization).
 *
 * Threads: every method is thread-safe. Registry handlers run on the thread that invokes them (a client thread of the
 * control channel); the graph runs on a thread of its own. The owner calls poll() regularly (every 20 to 100 ms): it
 * retires parameter changes, turns the executor's events into alerts, logs the events of the source streams, notices
 * the end of a run and publishes the status to subscribed clients.
 */

#ifndef MNE_SCAN_SESSION_H
#define MNE_SCAN_SESSION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_event_log.h"
#include "scan_preset.h"
#include "scan_simulated_export.h"
#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/mna/mna.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class AcquisitionDevice;
class DigitizeSession;
class HeadDigitization;
class SampleStream;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The acquisition session of MNE Scan: engine, devices, setup, executor, recording, event log, registry and
 *        control channel.
 *
 * @since 3.0.0
 */
class ScanSession
{
public:
    /** @brief How the session is set up. */
    struct Options
    {
        std::string application{"mne_scan"};   /**< Name in instance files and control.hello. */
        std::string version{};                 /**< Version in instance files and control.hello. */
        std::filesystem::path output_dir{};    /**< Folder of recordings and results; empty for the working directory. */
        std::filesystem::path presets_file{};  /**< Presets; empty for resources/mne_scan/presets.json. */
        bool shared_displays = true;           /**< Display rings in named shared memory, for views in other processes. */
        bool timing = true;                    /**< Time every block, for observe.latency. */
        bool agents_act_on_simulation = false; /**< Agents on the control channel may act from the start, and the session opens simulated devices and file replays only, never hardware (mne_scan --grant-agents, for replays and tests). @since 3.0.0 */
    };

    //=========================================================================================================
    /**
     * Registers the device schemes of mne_acq, reads the presets and fills the registry with the static commands.
     *
     * @param[in] options   Application, output folder, presets, shared displays.
     */
    explicit ScanSession(Options options);

    /** Closes the control channel, stops the acquisition and a recording, closes the devices. */
    ~ScanSession();

    ScanSession(const ScanSession&) = delete;
    ScanSession& operator=(const ScanSession&) = delete;
    ScanSession(ScanSession&&) = delete;
    ScanSession& operator=(ScanSession&&) = delete;

    /** @return The registry: static commands and live entries. */
    [[nodiscard]] CommandRegistry& registry() noexcept;

    /** @return The event log. */
    [[nodiscard]] ScanEventLog& events() noexcept;

    /** @return The presets. */
    [[nodiscard]] const ScanPresetTable& presets() const noexcept;

    //=========================================================================================================
    /**
     * Reads an MNA project (.mna or .mnx) and loads one of its setups (load_setup()).
     *
     * @param[in] file         The project.
     * @param[in] setup        Name of the setup; empty for the first one.
     * @param[in] source_uri   Replaces the URI of the setup's reference source if not empty, e.g. another file to
     *                         replay.
     *
     * @return As load_setup(), or Source (the file cannot be read) or UnknownData (no such setup).
     */
    EngineExpected<JSONObject> load(const std::filesystem::path& file, std::string_view setup = {}, std::string_view source_uri = {});

    //=========================================================================================================
    /**
     * Compiles a setup: opens the devices its sources name (unless opened already with the same URI), compiles the
     * graph with the session's node types (display rings in shared memory, sources on the session's devices) and
     * publishes the parameters of its nodes. Not while running.
     *
     * @param[in] setup   The setup; relative fiff:// paths are taken relative to the project's folder, then to
     *                    resources/data.
     *
     * @return The setup's summary {"setup", "nodes", "sources"}, or Busy (running) or why it does not compile.
     */
    EngineExpected<JSONObject> load_setup(EngineSetup setup);

    //=========================================================================================================
    /**
     * Saves the project: the loaded setup with the parameter values in effect now, the workspace, and the other setups
     * as they were read; .mnx writes CBOR, anything else JSON.
     *
     * @param[in] file   Where; empty for the file the project was read from.
     *
     * @return The file, or InvalidParameter (no setup or no file) or Failed.
     */
    EngineExpected<std::filesystem::path> save(const std::filesystem::path& file = {});

    /** @return The setup loaded now, with the parameter values in effect; empty name if none. */
    [[nodiscard]] EngineSetup setup() const;

    /** @return The workspace of the window (applications.mne_scan.workspace of the project); empty if none. */
    [[nodiscard]] JSONObject workspace() const;

    /** @param[in] workspace   The window's workspace, saved with the project; a headless run keeps it untouched. */
    void set_workspace(JSONObject workspace);

    //=========================================================================================================
    /**
     * Opens a device by URI and publishes its controls as "devices/<name>/<control>".
     *
     * @param[in] name   Name of the device in the session, e.g. "meg"; letters, digits and "_".
     * @param[in] uri    Its URI.
     *
     * @return The device's summary, or InvalidParameter (a bad or taken name), Busy (running) or Source.
     */
    EngineExpected<JSONObject> open_device(const std::string& name, const std::string& uri);

    //=========================================================================================================
    /**
     * Opens a device by preset (D41).
     *
     * @param[in] preset   Preset id.
     * @param[in] values   Its parameter values.
     * @param[in] name     Name of the device; empty for the preset id.
     *
     * @return As open_device(), or UnknownType (no such preset) or InvalidParameter (values).
     */
    EngineExpected<JSONObject> open_preset(std::string_view preset, const JSONObject& values, const std::string& name = {});

    //=========================================================================================================
    /**
     * @param[in] name   A device.
     *
     * @return Nothing, or UnknownData or Busy (running, or the loaded setup reads from it).
     */
    EngineExpected<void> close_device(std::string_view name);

    /**
     * Measures the electrode impedances of an opened device (AcquisitionDevice::measureImpedances()); not while
     * running.
     *
     * @param[in] name   The device; empty for the first one.
     *
     * @return {"device", "electrodes": [{"stream", "channel", "name", "ohms"}]}, or Busy, UnknownData or Source.
     *
     * @since 3.0.0
     */
    EngineExpected<JSONObject> measure_impedances(const std::string& name);

    /** @return The devices: name, URI, preset, state, streams and counters. */
    [[nodiscard]] JSONArray devices() const;

    //=========================================================================================================
    /**
     * @return A copy of the digitization of the Digitize step, as the digitize.* commands left it.
     *
     * @since 3.0.0
     */
    [[nodiscard]] HeadDigitization digitization() const;

    /** @return Starts the devices and the graph; the status, or NotReady (no setup) or Busy (running). */
    EngineExpected<JSONObject> start();

    /** @return Stops a recording, the graph and the devices; the status, or InvalidParameter (not running). */
    EngineExpected<JSONObject> stop();

    /** @return "idle", "ready", "running" or "stopped". */
    [[nodiscard]] std::string state() const;

    //=========================================================================================================
    /**
     * Starts recording the setup's recording_output node. With a digitization (its fiducials taken), the file's
     * measurement info holds its points and the device to head transform of the newest HPI fit made with its coils,
     * and the digitization is saved beside it as "<file without _raw.fif>-dig.fif".
     *
     * @param[in] file   FIFF file; relative to the output folder; empty for "<setup>_<date>_raw.fif" there.
     *
     * @return The recording status with "digitization" ({"file", "points", "dev_head_t" (16 numbers, row major, if from
     *         a fit), "head_position" (the node of the fit), "warnings"}), or NotReady (no recording_output in the setup
     *         or not running) or its error.
     */
    EngineExpected<JSONObject> start_recording(const std::string& file = {});

    /** @return The recording status, or the error of RecordingOutput::pause(). */
    EngineExpected<JSONObject> pause_recording();

    /** @return The recording status, or the error of RecordingOutput::resume(). */
    EngineExpected<JSONObject> resume_recording();

    /** @return The status of the finished recording, or the error of RecordingOutput::stop(). */
    EngineExpected<JSONObject> stop_recording();

    /** @return The recording status; {"state": "idle"} without a recording output. */
    [[nodiscard]] JSONObject recording_status() const;

    //=========================================================================================================
    /**
     * Adds a marker to the event log and, while recording, to the recording.
     *
     * @param[in] label   Its text, e.g. "eyes closed".
     * @param[in] code    Its code; 0 for none.
     *
     * @return The event as JSON.
     */
    EngineExpected<JSONObject> add_marker(const std::string& label, std::int64_t code = 0);

    /**
     * @return State, setup, devices, run counters, latency, buffers, recording, clients, the newest alert and the
     *         digitization ({"revision", "device", "points", "head_frame", "complete", "hpi_fit" (the head position nodes
     *         fit with the digitized coils), "fitted" (one of them has published such a fit, which a recording started
     *         now holds)}).
     */
    [[nodiscard]] JSONObject status() const;

    /** @return The display rings: node, segment, channels and their names, capacity, rate, frames written and dropped. */
    [[nodiscard]] JSONArray streams() const;

    /**
     * The channels a view of a node shows: of a display_output the channels of its ring (its picks of its input), of
     * any other node the channels of its first input, with what a window needs to draw them.
     *
     * @param[in] node   A node of the loaded setup.
     *
     * @return {"node", "sfreq", "decimation", "channels": [{"name", "type" ("grad", "mag", "eeg", "eog", "ecg", "emg", "stim",
     *         "hbo", "hbr", "fnirs", "misc"), "kind", "coil_type", "unit", "unit_mul", "loc": [12], "bad"}],
     *         "dev_head_t": [16, row major], "geometry": {"kind", "shape", "voxel_size", "affine"}}, or UnknownData.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<JSONObject> stream_info(std::string_view node) const;

    //=========================================================================================================
    /**
     * The cortical source space of a source_estimate_stream, read from the forward solution the node loads, so a
     * window can draw its estimates on the cortex: per hemisphere the used vertices, their positions and the
     * triangulation of the used vertices.
     *
     * @param[in] node   A source_estimate_stream of the loaded setup with a "forward" file.
     *
     * @return {"node", "encoding": "cbor", "data": base64 of {"subject", "hemispheres": [{"hemi" (0 left, 1 right),
     *         "np" (vertices of the cortical surface), "nuse" (sources), "vertices" (int32: the surface vertices of the
     *         mesh, the sources first in the order of the estimate), "positions" (float32 x, y, z in m),
     *         "triangles" (int32, indices into vertices)}]}}, or UnknownData or InvalidParameter.
     *
     * @since 3.0.0
     */
    [[nodiscard]] EngineExpected<JSONObject> source_space(std::string_view node) const;

    //=========================================================================================================
    /**
     * @param[in] node   Only the results of this node; empty for all.
     *
     * @return The summaries of the published results of the nodes, by node and name.
     */
    [[nodiscard]] JSONObject results(std::string_view node = {}) const;

    //=========================================================================================================
    /**
     * One published result with its data: evoked responses or a covariance as a CBOR map in base64 (encoding
     * "cbor"): {"kind", "channels": [names], ... "data": float64 little-endian bytes, column major}; other results as
     * their JSON summary. The JSON summary of evoked responses adds "responses" (evoked_peaks_json()), that of a
     * source estimate with a forward file its "peak" (estimate_peak_json(): hemisphere, vertex, position and the
     * aparc label of the subject in SUBJECTS_DIR or MNE-sample-data/subjects of resources/data).
     *
     * @param[in] node       A node.
     * @param[in] name       One of its results.
     * @param[in] encoding   "json" for the summary, "cbor" for the data.
     *
     * @return The result, or UnknownData or InvalidParameter.
     */
    [[nodiscard]] EngineExpected<JSONObject> result(std::string_view node, std::string_view name, std::string_view encoding) const;

    //=========================================================================================================
    /**
     * Writes the published results into a folder: the evoked responses of every evoked_stream as
     * "<node>-ave.fif", the covariance of every covariance_stream as "<node>-cov.fif".
     *
     * @param[in] dir   The folder; created if missing.
     *
     * @return The files written, or Failed.
     */
    EngineExpected<std::vector<std::filesystem::path>> write_results(const std::filesystem::path& dir) const;

    //=========================================================================================================
    /**
     * Housekeeping on the control path: retires parameter changes into the event log, turns executor events and lost
     * samples into alerts, logs the events of source streams without a stimulus channel as "trigger" events, notices
     * the end of a run (and stops a recording then), and publishes "observe.status" to subscribed clients about once a
     * second. Call it every 20 to 100 ms.
     */
    void poll();

    //=========================================================================================================
    /**
     * Opens the control channel (T15.6) on loopback TCP with a random token and writes the instance file.
     *
     * @param[in] port   Port; 0 lets the system choose.
     *
     * @return The instance as written, or Failed.
     */
    EngineExpected<ApplicationInstance> open_control_channel(std::uint16_t port = 0);

    /** Removes the instance file and closes the control channel; idempotent. */
    void close_control_channel();

    /** @return The control channel; nullptr if it is closed. */
    [[nodiscard]] std::shared_ptr<ControlServer> control_server() const;

    /** @return Whether a scan.stop or the end of the sources ended the run since the last start. */
    [[nodiscard]] bool finished() const noexcept;

    /** @return Why the last run failed; empty if it did not fail or none ran. */
    [[nodiscard]] std::string run_error() const;

    /** @return Whether a client asked the service to quit (scan.quit). */
    [[nodiscard]] bool quit_requested() const noexcept;

private:
    struct DeviceSlot
    {
        std::string uri;                           /**< URI it was opened with (resolved). */
        std::string setup_uri;                     /**< URI a setup source named it by, before resolving. */
        std::string preset;                        /**< Preset it was opened by; empty for a URI. */
        std::shared_ptr<AcquisitionDevice> device; /**< The device. */
        bool started = false;                      /**< Started by start(). */
    };
    struct SourceEvents;

    void register_commands();
    void register_node_types();
    void publish_pipeline();
    void update_instance();
    void log(std::string kind, std::string severity, std::string text, JSONObject data = {}, std::int64_t sample = -1);
    void annotate(const ScanEvent& event);
    [[nodiscard]] std::string resolve_uri(const std::string& uri) const;
    [[nodiscard]] EngineExpected<void> refuse_hardware(std::string_view uri, std::string_view what) const;
    [[nodiscard]] EngineExpected<void> refuse_hardware(const EngineSetup& setup) const;
    [[nodiscard]] JSONObject estimate_peak(std::string_view node, const Eigen::VectorXd& values) const;
    [[nodiscard]] std::string resolve_file(const std::string& path) const;
    [[nodiscard]] std::string device_of_uri(std::string_view uri) const;
    [[nodiscard]] std::shared_ptr<RecordingOutput> recorder() const;
    [[nodiscard]] JSONObject status_locked() const;
    [[nodiscard]] JSONObject latency_locked() const;
    [[nodiscard]] JSONObject buffers_locked() const;
    [[nodiscard]] JSONArray streams_locked() const;
    [[nodiscard]] JSONArray devices_locked() const;
    [[nodiscard]] JSONObject recording_status_locked() const;
    EngineExpected<JSONObject> open_device_locked(const std::string& name, const std::string& uri, const std::string& preset);
    EngineExpected<JSONObject> load_setup_locked(EngineSetup setup);
    EngineExpected<void> reopen_devices_locked();
    EngineExpected<JSONObject> stop_locked(const std::string& why);
    void finish_run_locked(const std::string& why);
    [[nodiscard]] EngineExpected<std::optional<SampleStream>> source_stream_locked(const JSONObject& attributes) const;
    void open_source_events_locked();
    void read_source_events_locked();
    void apply_digitization_locked();
    [[nodiscard]] JSONObject recording_head_locked(const std::filesystem::path& file, const std::shared_ptr<RecordingOutput>& recorder, RecordingHeadInfo& head);

    Options m_options;
    ScanPresetTable m_presets;
    ScanEventLog m_events;
    CommandRegistry m_registry;
    NodeRegistry m_nodes;
    Engine m_engine;
    std::shared_ptr<DisplayMemoryProvider> m_displayMemory;

    mutable std::mutex m_mutex; /**< The state below. */
    std::map<std::string, DeviceSlot, std::less<>> m_devices;
    std::vector<std::unique_ptr<ScanSimulatedExport>> m_exports; /**< Simulated scanner exports the setup's folder watches read. */
    std::vector<std::unique_ptr<SourceEvents>> m_sourceEvents;   /**< Event readers of the source streams without a stimulus channel, while running. */
    Project m_project;
    std::filesystem::path m_projectFile;
    EngineSetup m_setup;
    bool m_loaded = false;
    std::optional<CompiledSetup> m_compiled;
    std::shared_ptr<BlockExecutor> m_executor;
    std::thread m_runThread;
    std::chrono::steady_clock::time_point m_startedAt{};
    std::uint64_t m_reportedLost = 0;
    std::chrono::steady_clock::time_point m_lastPublished{};
    std::atomic<int> m_state{0};         /**< 0 idle, 1 ready, 2 running, 3 stopped; read by enabled predicates. */
    std::atomic<bool> m_runEnded{false}; /**< Set by the run thread when run() returned. */
    std::atomic<bool> m_finished{false};
    std::atomic<bool> m_quit{false};

    mutable std::mutex m_digitizeMutex;                             /**< The digitization; taken after m_mutex where both are. */
    std::unique_ptr<DigitizeSession> m_digitize;                    /**< The digitization of the Digitize step. */
    std::uint64_t m_appliedRevision = 0;                            /**< The revision of the digitization the head position nodes fit with; guarded by m_mutex. */
    bool m_digitizationApplied = false;                             /**< Whether the nodes fit with the digitized coils; guarded by m_mutex. */
    std::map<std::string, std::uint64_t, std::less<>> m_fitsBefore; /**< Per head position node the version of its last fit before the digitized coils. */

    mutable std::mutex m_runMutex; /**< m_runError, written by the run thread. */
    std::string m_runError;

    mutable std::mutex m_listenerMutex; /**< The pointers the event log's listener reads. */
    std::shared_ptr<RecordingOutput> m_recorder;
    std::shared_ptr<ControlServer> m_server;
    ApplicationInstance m_instance; /**< Guarded by m_mutex. */
};

} // namespace mne

#endif // MNE_SCAN_SESSION_H
