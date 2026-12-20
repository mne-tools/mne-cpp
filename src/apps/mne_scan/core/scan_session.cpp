//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of ScanSession.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_session.h"
#include "scan_result_summary.h"
#include <digitize_commands.h>
#include <digitize_session.h>
#include <mne/acq/acq.h>
#include <mne/acq/fiff/acq_fiff.h>
#include <mne/core/core.h>
#include <mne/fwd/fwd.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <iterator>
#include <optional>
#include <tuple>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr int kIdle = 0;
constexpr int kReady = 1;
constexpr int kRunning = 2;
constexpr int kStopped = 3;

constexpr std::array<const char*, 4> kStateNames{"idle", "ready", "running", "stopped"};

/** @return The schema of an object with these properties. */
JSONObject object_schema(JSONObject properties, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

/** @return The schema of a result object, described but not constrained. */
JSONObject result_schema(std::string_view description)
{
    return JSONObject{{"type", "object"}, {"description", description}};
}

/** @return The schema of a string. */
JSONObject string_schema(std::string_view description)
{
    return JSONObject{{"type", "string"}, {"description", description}};
}

/** @return The schema of an integer from @p minimum on. */
JSONObject integer_schema(std::string_view description, std::int64_t minimum)
{
    return JSONObject{{"type", "integer"}, {"minimum", minimum}, {"description", description}};
}

/** The schemes a session that lets agents act from the start opens: simulations and file replays, never hardware. */
constexpr std::array<std::string_view, 4> kSimulatedSchemes{"fiff", "synthetic", "blochsim", "simulated-audio"};

/** How the message of a refused hardware device begins; outcome_of() turns it into the error "simulation_only". */
constexpr std::string_view kSimulationOnly = "simulated devices only: ";

constexpr std::string_view kSimulationHint = "This service was started with --grant-agents, which lets agents act on simulated devices and file replays "
                                             "only (synthetic://, fiff://, blochsim://, simulated-audio://, the simulated digitizer). For hardware start "
                                             "mne_scan without --grant-agents; the operator grants agents in the window.";

/** What to do about an unknown device, for the errors of the commands that name one. */
constexpr std::string_view kDeviceHint = "device.list names the open devices; device.open opens one.";

/** What to do when no recording is in the state a command needs, for the errors of recording.pause, resume and stop. */
constexpr std::string_view kRecordingHint = "recording.status tells whether it records or is paused; recording.start starts a recording, recording.resume "
                                            "continues a paused one.";

/** @return The structured error of an engine error with @p hint instead of the engine's general one, if given. */
CommandError error_of(const EngineError& error, std::string_view hint = {})
{
    CommandError command = command_error(error);
    if (!hint.empty()) {
        command.hint = std::string(hint);
    }
    return command;
}

/** @return The structured error of an engine error, as a command outcome; @p hint says what to do instead of the engine's general hint. */
CommandOutcome outcome_of(const EngineExpected<JSONObject>& result, std::string_view hint = {})
{
    if (!result) {
        if (result.error().code == EngineErrorCode::Source && result.error().message.starts_with(kSimulationOnly)) {
            return std::unexpected(CommandError{"simulation_only", result.error().message, std::string(kSimulationHint)});
        }
        return std::unexpected(error_of(result.error(), hint));
    }
    return JSONValue(*result);
}

/** @return The outcome of recording.pause, resume or stop: a recording in another state is told what to do instead. */
CommandOutcome recording_outcome(const EngineExpected<JSONObject>& result)
{
    return outcome_of(result, !result && result.error().code != EngineErrorCode::Failed ? kRecordingHint : std::string_view());
}

/** @return The severity of an executor event, after the alarm priorities of IEC 60601-1-8. */
std::string_view severity_of(ExecutionEventKind kind)
{
    switch (kind) {
        case ExecutionEventKind::Hang:
        case ExecutionEventKind::Stopped:
        case ExecutionEventKind::IncidentFault:
        case ExecutionEventKind::IncidentDeadline:
        case ExecutionEventKind::IncidentConfidence:
        case ExecutionEventKind::IncidentLimit:
            return "high";
        case ExecutionEventKind::Overrun:
        case ExecutionEventKind::Bypassed:
        case ExecutionEventKind::Dropped:
        case ExecutionEventKind::Degraded:
        case ExecutionEventKind::Clamped:
        case ExecutionEventKind::ReactionTaken:
            return "medium";
        case ExecutionEventKind::Recovered:
        case ExecutionEventKind::Resumed:
            return "low";
        case ExecutionEventKind::HoldDeclared:
        case ExecutionEventKind::ParameterCommitted:
            break;
    }
    return "info";
}

/** @return A parameter value as text for the event log. */
std::string value_text(const NodeParameterValue& value)
{
    return JSONDocument(JSONObject{{"v", parameter_to_json(value)}}).to_json(JSONDocument::Compact).substr(5);
}

/** @return Nanoseconds as microseconds. */
double microseconds(std::chrono::nanoseconds duration)
{
    return static_cast<double>(duration.count()) / 1000.0;
}

/** @return A duration summary in microseconds. */
JSONObject timing_json(const DurationSummary& summary)
{
    return JSONObject{{"count", static_cast<std::int64_t>(summary.count)},
                      {"min_us", microseconds(summary.min)},
                      {"p50_us", microseconds(summary.p50)},
                      {"p99_us", microseconds(summary.p99)},
                      {"p999_us", microseconds(summary.p999)},
                      {"max_us", microseconds(summary.max)},
                      {"mean_us", microseconds(summary.mean)}};
}

/** @return The bytes of a matrix, float64 little-endian, column major. */
CborByteArray matrix_bytes(const Eigen::MatrixXd& matrix)
{
    CborByteArray bytes(static_cast<std::size_t>(matrix.size()) * sizeof(double));
    if (!bytes.empty()) {
        std::memcpy(bytes.data(), matrix.data(), bytes.size());
    }
    return bytes;
}

/** @return Whether a device name is letters, digits and "_". */
bool valid_device_name(std::string_view name)
{
    return !name.empty() && name.size() <= 64 && std::ranges::all_of(name, [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    });
}

/** @return The text of a device state. */
std::string_view device_state_text(DeviceState state)
{
    switch (state) {
        case DeviceState::Opened:
            return "opened";
        case DeviceState::Running:
            return "running";
        case DeviceState::Stopped:
            return "stopped";
        case DeviceState::Failed:
            return "failed";
        case DeviceState::Closed:
            break;
    }
    return "closed";
}

} // namespace

/** The event reader of a source stream without a stimulus channel. */
struct ScanSession::SourceEvents
{
    std::string source;              /**< The stream_source. */
    std::string stream;              /**< Name of its stream. */
    std::vector<std::string> labels; /**< Names of the event codes. */
    double sfreq = 0.0;              /**< Of the stream. */
    double scale = 1.0;              /**< Samples of the reference source per sample of the stream. */
    StreamReader reader;             /**< Reads everything, without gating: a lagging reader loses its own events only. */
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ScanSession::ScanSession(Options options)
: m_options(std::move(options))
, m_nodes(NodeRegistry::instance())
, m_engine(OperationRegistry::instance(), m_nodes)
, m_digitize(std::make_unique<DigitizeSession>())
{
    std::ignore = register_fiff_scheme();
    std::ignore = register_device_schemes();
    std::ignore = register_lsl_scheme();
    if (m_options.shared_displays) {
        m_displayMemory = std::make_shared<SharedDisplayMemoryProvider>();
    }
    if (auto presets = ScanPresetTable::read(m_options.presets_file)) {
        m_presets = std::move(*presets);
    } else {
        log("session", "medium", std::format("No presets: {}", presets.error().message));
    }
    m_events.set_listener([this](const ScanEvent& event) {
        annotate(event);
        if (const std::shared_ptr<ControlServer> channel = control_server()) {
            channel->publish("events.appended", event.to_json());
        }
    });
    register_node_types();
    register_commands();
    // The Digitize step (D59): the commands of MNE Digitize, each run under the lock of the digitization
    for (CommandEntry entry : digitize_commands(*m_digitize)) {
        if (entry.handler) {
            const bool connects = entry.id == "digitize.connect";
            entry.handler = [this, connects, handler = std::move(entry.handler)](const JSONObject& params) -> CommandOutcome {
                if (const std::string device(params["device"].to_string("simulated")); connects && m_options.agents_act_on_simulation && device != "simulated") {
                    return std::unexpected(CommandError{"simulation_only", std::format("{}the digitizer {} is hardware", kSimulationOnly, device), std::string(kSimulationHint)});
                }
                const std::lock_guard lock(m_digitizeMutex);
                return handler(params);
            };
        }
        if (entry.enabled) {
            entry.enabled = [this, enabled = std::move(entry.enabled)]() {
                const std::lock_guard lock(m_digitizeMutex);
                return enabled();
            };
        }
        const std::string id = entry.id;
        if (auto added = m_registry.add(std::move(entry)); !added) {
            log("session", "high", std::format("Command {} not registered: {}", id, added.error().message));
        }
    }
}

//=============================================================================================================

ScanSession::~ScanSession()
{
    close_control_channel();
    {
        const std::lock_guard lock(m_mutex);
        if (m_state.load() == kRunning) {
            std::ignore = stop_locked("the session closes");
        }
        if (m_runThread.joinable()) {
            m_runThread.join();
        }
    }
    m_events.set_listener(nullptr);
    {
        const std::lock_guard lock(m_listenerMutex);
        m_recorder.reset();
    }
    m_registry.remove_prefix("pipeline/");
    m_registry.remove_prefix("devices/");
    m_registry.remove_prefix("digitize.");
    const std::lock_guard lock(m_mutex);
    m_executor.reset();
    m_compiled.reset();
    for (auto& [name, slot] : m_devices) {
        slot.device->close();
    }
    m_devices.clear();
}

//=============================================================================================================

CommandRegistry& ScanSession::registry() noexcept
{
    return m_registry;
}

//=============================================================================================================

ScanEventLog& ScanSession::events() noexcept
{
    return m_events;
}

//=============================================================================================================

const ScanPresetTable& ScanSession::presets() const noexcept
{
    return m_presets;
}

//=============================================================================================================

void ScanSession::register_node_types()
{
    // Sources read the session's devices, so their controls stay with the session; display rings are shared
    m_nodes.register_node(
        "stream_source", m_nodes.description("stream_source"),
        [this](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
            const std::string uri = attributes["uri"].to_std_string();
            StreamSource::Settings settings;
            // A replay that is not paced must wait for the graph, or it would overwrite what the graph has not read
            settings.gating = attributes.contains("gating") ? attributes["gating"].to_bool(false) : uri.find("realtime=0") != std::string::npos;
            settings.low_latency = attributes["low_latency"].to_bool(false);
            auto stream = source_stream_locked(attributes);
            if (!stream) {
                return std::unexpected(stream.error());
            }
            if (*stream) {
                return std::shared_ptr<Node>(std::make_shared<StreamSource>(**stream, nullptr, settings));
            }
            if (uri.empty()) {
                return engine_error(EngineErrorCode::InvalidParameter, "stream_source needs a uri or a device");
            }
            auto source = StreamSource::open(resolve_uri(uri), settings);
            if (!source) {
                return std::unexpected(source.error());
            }
            return std::shared_ptr<Node>(std::move(*source));
        },
        NodeRegistry::instance().parameters("stream_source"));
    m_nodes.register_node(
        "display_output", m_nodes.description("display_output"),
        [this](const JSONObject& attributes) -> EngineExpected<std::shared_ptr<Node>> {
            DisplayOutput::Settings settings;
            settings.decimation = attributes["decimation"].to_int(1);
            for (const JSONValue& pick : attributes["picks"].to_array()) {
                settings.picks.push_back(pick.to_int());
            }
            settings.seconds = attributes["seconds"].to_double(settings.seconds);
            settings.name = attributes["name"].to_std_string();
            settings.memory = m_displayMemory;
            return std::shared_ptr<Node>(std::make_shared<DisplayOutput>(std::move(settings)));
        },
        DisplayOutput::parameter_infos());
}

//=============================================================================================================

EngineExpected<std::optional<SampleStream>> ScanSession::source_stream_locked(const JSONObject& attributes) const
{
    const std::string uri = attributes["uri"].to_std_string();
    const std::string name = attributes.contains("device") ? attributes["device"].to_std_string() : device_of_uri(uri);
    const auto it = m_devices.find(name);
    if (name.empty() || it == m_devices.end()) {
        return std::optional<SampleStream>(); // the source opens a device of its own
    }
    if (it->second.device->streams().empty()) {
        return engine_error(EngineErrorCode::Source, std::format("the device '{}' has no stream", name));
    }
    // "stream" names one of the device's input streams, e.g. "fnirs" of synthetic://; the first by default
    const std::string streamName = attributes["stream"].to_std_string();
    std::size_t index = 0;
    if (!streamName.empty()) {
        const std::span<const SampleStream> streams = it->second.device->streams();
        const auto found = std::ranges::find_if(streams, [&](const SampleStream& candidate) {
            const auto info = candidate.info();
            return candidate.direction() == StreamDirection::Input && info && info->name == streamName;
        });
        if (found == streams.end()) {
            return engine_error(EngineErrorCode::Source, std::format("the device '{}' has no input stream '{}'", name, streamName));
        }
        index = static_cast<std::size_t>(std::distance(streams.begin(), found));
    }
    return std::optional<SampleStream>(it->second.device->stream(index));
}

//=============================================================================================================

void ScanSession::open_source_events_locked()
{
    m_sourceEvents.clear();
    if (!m_compiled || m_compiled->graph->source_ids().empty()) {
        return;
    }
    const double reference = m_compiled->graph->signal(m_compiled->graph->source_ids().front()).sfreq;
    std::vector<std::pair<std::string, JSONObject>> sources;
    for (const SetupSource& source : m_setup.sources) {
        if (source.type == "stream_source") {
            sources.emplace_back(source.id, source.attributes);
        }
    }
    for (const PipelineNode& node : m_setup.graph.nodes()) {
        if (node.op_type == "stream_source") {
            sources.emplace_back(node.id, node.attributes);
        }
    }
    for (const auto& [id, attributes] : sources) {
        const auto stream = source_stream_locked(attributes);
        const auto info = stream && *stream ? (*stream)->info() : nullptr;
        // A stimulus channel carries the triggers in the samples already
        if (!info || info->sfreq <= 0.0 || reference <= 0.0 ||
            std::ranges::any_of(info->channels, [](const StreamChannelInfo& channel) { return channel.kind == StreamChannelKind::Stim; })) {
            continue;
        }
        auto reader = (*stream)->reader(StreamReader::ReadMode::Lossless);
        if (!reader) {
            log("session", "low", std::format("The events of '{}' are not shown: {}", id, reader.error().text()), JSONObject{{"source", id}});
            continue;
        }
        auto events = std::make_unique<SourceEvents>();
        events->source = id;
        events->stream = info->name;
        events->labels = info->eventLabels;
        events->sfreq = info->sfreq;
        events->scale = reference / info->sfreq;
        events->reader = std::move(*reader);
        m_sourceEvents.push_back(std::move(events));
    }
}

//=============================================================================================================

void ScanSession::read_source_events_locked()
{
    for (const std::unique_ptr<SourceEvents>& source : m_sourceEvents) {
        // Everything the stream holds now, without waiting; the reader only looks at the events
        for (int views = 0; views < 64; ++views) {
            auto view = source->reader.acquire(0, std::chrono::nanoseconds(0));
            if (!view) {
                break;
            }
            const std::size_t samples = view->sampleCount();
            const SpanPair<const StreamEvent>& events = view->events();
            for (std::size_t i = 0; i < events.size(); ++i) {
                const StreamEvent& event = events[i];
                const std::string label = event.code >= 0 && static_cast<std::size_t>(event.code) < source->labels.size() && !source->labels[static_cast<std::size_t>(event.code)].empty()
                    ? source->labels[static_cast<std::size_t>(event.code)]
                    : std::format("event {}", event.code);
                const auto sample = std::llround(static_cast<double>(event.sample) * source->scale);
                const auto duration = std::llround(static_cast<double>(event.duration) * source->scale);
                const double seconds = static_cast<double>(event.duration) / source->sfreq;
                std::string text = label;
                text.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(text.front())));
                if (event.duration > 0) {
                    text += std::format(" ({:g} s)", seconds);
                }
                log("trigger", "info", std::move(text),
                    JSONObject{{"code", static_cast<std::int64_t>(event.code)},
                               {"label", label},
                               {"duration", seconds},
                               {"duration_samples", static_cast<std::int64_t>(duration)},
                               {"source", source->source},
                               {"stream", source->stream},
                               {"stream_sample", static_cast<std::int64_t>(event.sample)}},
                    static_cast<std::int64_t>(sample));
            }
            std::ignore = source->reader.release(*view);
            if (samples == 0) {
                break;
            }
        }
    }
}

//=============================================================================================================

void ScanSession::register_commands()
{
    const auto state_is = [this](std::initializer_list<int> states) {
        return [this, states = std::vector<int>(states)]() {
            return std::ranges::find(states, m_state.load()) != states.end();
        };
    };
    const auto add = [this](CommandEntry entry) {
        entry.source = "application";
        const std::string id = entry.id;
        if (auto added = m_registry.add(std::move(entry)); !added) {
            log("session", "high", std::format("Command {} not registered: {}", id, added.error().message));
        }
    };
    const JSONObject noParams = object_schema(JSONObject());

    add({.id = "scan.status",
         .label = "Status",
         .group = "Acquisition",
         .description = "State of the session: setup, devices, run counters, recording and clients.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("The status (ScanSession::status())."),
         .handler = [this](const JSONObject&) -> CommandOutcome { return JSONValue(status()); }});
    add({.id = "scan.start",
         .label = "Start acquisition",
         .group = "Acquisition",
         .menu_path = "Acquisition/Start",
         .default_shortcut = "F5",
         .description = "Starts the devices and the processing of the loaded setup.",
         .kind = CommandKind::Instant,
         .params = noParams,
         .result = result_schema("The status after the start."),
         .when = "ready|stopped",
         .enabled = state_is({kReady, kStopped}),
         .effects = EffectAcquire,
         .handler = [this](const JSONObject&) -> CommandOutcome { return outcome_of(start()); }});
    add({.id = "scan.stop",
         .label = "Stop acquisition",
         .group = "Acquisition",
         .menu_path = "Acquisition/Stop",
         .default_shortcut = "Shift+F5",
         .description = "Stops a recording, the processing and the devices.",
         .kind = CommandKind::Instant,
         .params = noParams,
         .result = result_schema("The status after the stop."),
         .when = "running",
         .enabled = state_is({kRunning}),
         .effects = EffectAcquire | EffectRecord,
         .handler = [this](const JSONObject&) -> CommandOutcome { return outcome_of(stop()); }});
    add({.id = "scan.quit",
         .label = "Quit the service",
         .group = "Acquisition",
         .description = "Stops everything and ends the acquisition service process (mne_scan --headless --control).",
         .kind = CommandKind::Instant,
         .params = noParams,
         .result = result_schema("{\"quitting\": true}."),
         .effects = EffectAcquire | EffectRecord,
         .handler = [this](const JSONObject&) -> CommandOutcome {
             m_quit.store(true);
             return JSONValue(JSONObject{{"quitting", true}});
         }});

    add({.id = "setup.list",
         .label = "List setups",
         .group = "Setup",
         .description = "The setups of a project file, or of the loaded project.",
         .kind = CommandKind::Command,
         .params = object_schema(JSONObject{{"file", string_schema("A project (.mna or .mnx); empty for the loaded one.")}}),
         .result = result_schema("{\"file\", \"loaded\", \"setups\": [{\"name\", \"description\", \"sources\", \"nodes\"}]}."),
         .examples = {JSONObject{{"file", "resources/mne_scan/setups/mna_scan_auditory.mna"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             Project project;
             std::string file = params["file"].to_std_string();
             std::string loaded;
             if (file.empty()) {
                 const std::lock_guard lock(m_mutex);
                 project = m_project;
                 file = m_projectFile.string();
                 loaded = m_loaded ? m_setup.name : std::string();
             } else {
                 auto read = Project::read(file);
                 if (!read) {
                     return std::unexpected(CommandError{"failed", read.error().what(), "Name an .mna or .mnx file."});
                 }
                 project = std::move(*read);
             }
             JSONArray list;
             for (const EngineSetup& setup : project.setups) {
                 JSONArray sources;
                 for (const SetupSource& source : setup.sources) {
                     sources.append(source.to_json());
                 }
                 list.append(JSONObject{{"name", setup.name},
                                        {"description", setup.description},
                                        {"sources", sources},
                                        {"nodes", static_cast<std::int64_t>(setup.graph.nodes().size())}});
             }
             return JSONValue(JSONObject{{"file", file}, {"loaded", loaded}, {"setups", list}});
         }});
    add({.id = "setup.load",
         .label = "Load setup",
         .group = "Setup",
         .menu_path = "File/Open Setup",
         .default_shortcut = "Ctrl+O",
         .description = "Reads a project and compiles one of its setups; opens the devices its sources name.",
         .kind = CommandKind::Dialog,
         .params = object_schema(JSONObject{{"file", string_schema("The project (.mna or .mnx).")},
                                            {"setup", string_schema("Name of the setup; empty for the first one.")},
                                            {"uri", string_schema("Replaces the URI of the reference source, e.g. another file to replay.")}},
                                 {"file"}),
         .result = result_schema("{\"setup\", \"nodes\", \"sources\"}."),
         .when = "idle|ready|stopped",
         .enabled = state_is({kIdle, kReady, kStopped}),
         .effects = EffectConfigure,
         .examples = {JSONObject{{"file", "resources/mne_scan/setups/mna_scan_auditory.mna"}, {"setup", "mna_scan_auditory"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             return outcome_of(load(params["file"].to_std_string(), params["setup"].to_string(), params["uri"].to_string()));
         }});
    add({.id = "setup.save",
         .label = "Save setup",
         .group = "Setup",
         .menu_path = "File/Save Setup",
         .default_shortcut = "Ctrl+S",
         .description = "Saves the project with the parameter values in effect now; .mnx writes CBOR.",
         .kind = CommandKind::Command,
         .params = object_schema(JSONObject{{"file", string_schema("Where; empty for the file the project was read from.")}}),
         .result = result_schema("{\"file\"}."),
         .effects = EffectWriteFile,
         .examples = {JSONObject{{"file", "my_setup.mna"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             auto saved = save(params["file"].to_std_string());
             if (!saved) {
                 return std::unexpected(command_error(saved.error()));
             }
             return JSONValue(JSONObject{{"file", saved->string()}});
         }});
    add({.id = "setup.get",
         .label = "Setup document",
         .group = "Setup",
         .description = "The loaded setup as its MNA document, with the parameter values in effect now.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("{\"setup\": EngineSetup as JSON, \"file\"}."),
         .handler = [this](const JSONObject&) -> CommandOutcome {
             const EngineSetup current = setup();
             const std::lock_guard lock(m_mutex);
             return JSONValue(JSONObject{{"setup", current.to_json()}, {"file", m_projectFile.string()}});
         }});
    add({.id = "workspace.get",
         .label = "Workspace",
         .group = "Setup",
         .description = "The window's workspace (tiles, views, theme), stored in the project as applications.mne_scan.workspace.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("{\"workspace\"}."),
         .handler = [this](const JSONObject&) -> CommandOutcome { return JSONValue(JSONObject{{"workspace", workspace()}}); }});
    add({.id = "workspace.set",
         .label = "Set workspace",
         .group = "Setup",
         .description = "Replaces the window's workspace; saved with the project.",
         .kind = CommandKind::Command,
         .params = object_schema(JSONObject{{"workspace", result_schema("The workspace.")}}, {"workspace"}),
         .result = result_schema("{\"workspace\"}."),
         .effects = EffectConfigure,
         .examples = {JSONObject{{"workspace", JSONObject{{"layout", "meg"}}}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             set_workspace(params["workspace"].to_object());
             return JSONValue(JSONObject{{"workspace", workspace()}});
         }});

    add({.id = "preset.list",
         .label = "Presets",
         .group = "Devices",
         .description = "The kinds of sources MNE Scan offers (D41): URI template, parameters, panels, default setup and layout.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("{\"schema\", \"presets\": [...]} as resources/mne_scan/presets.json."),
         .handler = [this](const JSONObject&) -> CommandOutcome { return JSONValue(m_presets.to_json()); }});
    add({.id = "device.list",
         .label = "Devices",
         .group = "Devices",
         .description = "The opened devices: name, URI, preset, state, streams and counters.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("{\"devices\": [...]}."),
         .handler = [this](const JSONObject&) -> CommandOutcome { return JSONValue(JSONObject{{"devices", devices()}}); }});
    add({.id = "device.open",
         .label = "Open device",
         .group = "Devices",
         .menu_path = "Devices/Open",
         .description = "Opens a device by URI or by preset; its controls appear as devices/<name>/<control>.",
         .kind = CommandKind::Dialog,
         .params = object_schema(JSONObject{{"name", string_schema("Name of the device; letters, digits and _. Empty: the preset id or \"device\".")},
                                            {"uri", string_schema("Its URI, e.g. synthetic://?eeg=32.")},
                                            {"preset", string_schema("A preset id (preset.list) instead of a URI.")},
                                            {"values", result_schema("Values of the preset's parameters.")}}),
         .result = result_schema("The device: {\"name\", \"uri\", \"preset\", \"state\", \"streams\"}."),
         .when = "idle|ready|stopped",
         .enabled = state_is({kIdle, kReady, kStopped}),
         .effects = EffectConfigure,
         .examples = {JSONObject{{"name", "eeg"}, {"uri", "synthetic://?eeg=8"}},
                      JSONObject{{"preset", "synthetic"}, {"values", JSONObject{{"eeg", 16}}}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             const std::string name = params["name"].to_std_string();
             if (params.contains("preset")) {
                 return outcome_of(open_preset(params["preset"].to_string(), params["values"].to_object(JSONObject()), name));
             }
             if (!params.contains("uri")) {
                 return std::unexpected(CommandError{"invalid_params", "device.open needs a uri or a preset", "preset.list lists the presets."});
             }
             return outcome_of(open_device(name.empty() ? std::string("device") : name, params["uri"].to_std_string()));
         }});
    add({.id = "device.impedances",
         .label = "Measure impedances",
         .group = "Devices",
         .menu_path = "Devices/Measure Impedances",
         .description = "Measures the electrode impedances of a device; not while acquiring (the amplifier injects a test current).",
         .kind = CommandKind::Command,
         .params = object_schema(JSONObject{{"name", string_schema("The device; empty for the first one.")}}),
         .result = result_schema("{\"device\", \"electrodes\": [{\"channel\", \"name\", \"ohms\"}]}."),
         .when = "idle|ready|stopped",
         .enabled = state_is({kIdle, kReady, kStopped}),
         .effects = EffectConfigure | EffectStimulate,
         .examples = {JSONObject{{"name", "eeg"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             const EngineExpected<JSONObject> measured = measure_impedances(params["name"].to_std_string());
             if (!measured && measured.error().code == EngineErrorCode::Busy) {
                 return outcome_of(measured, "scan.stop stops the acquisition; the impedances are measured before scan.start or after scan.stop.");
             }
             return outcome_of(measured, !measured && measured.error().code == EngineErrorCode::UnknownData ? kDeviceHint : std::string_view());
         }});
    add({.id = "device.close",
         .label = "Close device",
         .group = "Devices",
         .description = "Closes a device that the loaded setup does not read from.",
         .kind = CommandKind::Command,
         .params = object_schema(JSONObject{{"name", string_schema("The device.")}}, {"name"}),
         .result = result_schema("{\"closed\"}."),
         .when = "idle|ready|stopped",
         .enabled = state_is({kIdle, kReady, kStopped}),
         .effects = EffectConfigure,
         .examples = {JSONObject{{"name", "eeg"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             const std::string name = params["name"].to_std_string();
             if (auto closed = close_device(name); !closed) {
                 return std::unexpected(error_of(closed.error(), kDeviceHint));
             }
             return JSONValue(JSONObject{{"closed", name}});
         }});

    add({.id = "recording.start",
         .label = "Start recording",
         .group = "Recording",
         .menu_path = "Acquisition/Record",
         .default_shortcut = "Ctrl+R",
         .description = "Records the setup's recording_output to FIFF; every marker and client change goes into the file as an annotation.",
         .kind = CommandKind::Instant,
         .params = object_schema(JSONObject{{"file", string_schema("FIFF file, relative to the output folder; empty for <setup>_<time>_raw.fif.")}}),
         .result = result_schema("The recording status (RecordingStatus)."),
         .when = "running",
         .enabled = state_is({kRunning}),
         .effects = EffectRecord | EffectWriteFile,
         .examples = {JSONObject{{"file", "sub-01_task-auditory_raw.fif"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome { return outcome_of(start_recording(params["file"].to_std_string())); }});
    add({.id = "recording.pause",
         .label = "Pause recording",
         .group = "Recording",
         .description = "Stops writing the input; the file continues where the recording resumes, both annotated.",
         .kind = CommandKind::Instant,
         .params = noParams,
         .result = result_schema("The recording status."),
         .when = "recording",
         .effects = EffectRecord,
         .handler = [this](const JSONObject&) -> CommandOutcome { return recording_outcome(pause_recording()); }});
    add({.id = "recording.resume",
         .label = "Resume recording",
         .group = "Recording",
         .description = "Writes the input again.",
         .kind = CommandKind::Instant,
         .params = noParams,
         .result = result_schema("The recording status."),
         .when = "paused",
         .effects = EffectRecord,
         .handler = [this](const JSONObject&) -> CommandOutcome { return recording_outcome(resume_recording()); }});
    add({.id = "recording.stop",
         .label = "Stop recording",
         .group = "Recording",
         .default_shortcut = "Ctrl+Shift+R",
         .description = "Writes everything recorded and the annotations, and closes the files.",
         .kind = CommandKind::Instant,
         .params = noParams,
         .result = result_schema("The status of the finished recording."),
         .when = "recording|paused",
         .effects = EffectRecord,
         .handler = [this](const JSONObject&) -> CommandOutcome { return recording_outcome(stop_recording()); }});
    add({.id = "recording.status",
         .label = "Recording status",
         .group = "Recording",
         .description = "State, file, samples, elapsed time and free disk space of the recording.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("The recording status."),
         .handler = [this](const JSONObject&) -> CommandOutcome { return JSONValue(recording_status()); }});
    add({.id = "marker.add",
         .label = "Add marker",
         .group = "Events",
         .default_shortcut = "M",
         .description = "Adds a marker to the event log and, while recording, to the recording.",
         .kind = CommandKind::Instant,
         .params = object_schema(JSONObject{{"label", string_schema("Its text.")}, {"code", integer_schema("Its code; 0 for none.", 0)}}, {"label"}),
         .result = result_schema("The event."),
         .effects = EffectRecord,
         .examples = {JSONObject{{"label", "eyes closed"}, {"code", 1}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             return outcome_of(add_marker(params["label"].to_std_string(), params["code"].to_integer(0)));
         }});

    add({.id = "observe.status",
         .label = "Observe status",
         .group = "Observe",
         .description = "Everything an operator watches: state, run counters, dropped samples, latency, buffers, recording, alerts.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("The status; also pushed as the notification observe.status about once a second."),
         .handler = [this](const JSONObject&) -> CommandOutcome { return JSONValue(status()); }});
    const JSONObject eventParams = object_schema(JSONObject{{"after", integer_schema("Sequence number of the last event the client has; 0 for all.", 0)},
                                                            {"limit", integer_schema("Most events; 0 for no limit.", 0)},
                                                            {"kind", string_schema("Only events of this kind.")}});
    add({.id = "observe.events",
         .label = "Events",
         .group = "Observe",
         .description = "The event log from a cursor: markers, alerts, parameter changes, client changes, devices, recording.",
         .kind = CommandKind::Status,
         .params = eventParams,
         .result = result_schema("{\"events\": [...], \"last\"}."),
         .examples = {JSONObject{{"after", 0}, {"limit", 100}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             JSONArray list;
             for (const ScanEvent& event : m_events.since(static_cast<std::uint64_t>(params["after"].to_integer(0)),
                                                          static_cast<std::size_t>(params["limit"].to_integer(0)), params["kind"].to_string())) {
                 list.append(event.to_json());
             }
             return JSONValue(JSONObject{{"events", list}, {"last", static_cast<std::int64_t>(m_events.last())}});
         }});
    add({.id = "observe.alerts",
         .label = "Alerts",
         .group = "Observe",
         .description = "The alerts of the event log from a cursor, with their severity.",
         .kind = CommandKind::Status,
         .params = object_schema(JSONObject{{"after", integer_schema("Sequence number of the last alert the client has.", 0)},
                                            {"limit", integer_schema("Most alerts; 0 for no limit.", 0)}}),
         .result = result_schema("{\"alerts\": [...], \"last\"}."),
         .examples = {JSONObject{}, JSONObject{{"after", 0}, {"limit", 20}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             JSONArray list;
             for (const ScanEvent& event :
                  m_events.since(static_cast<std::uint64_t>(params["after"].to_integer(0)), static_cast<std::size_t>(params["limit"].to_integer(0)), "alert")) {
                 list.append(event.to_json());
             }
             return JSONValue(JSONObject{{"alerts", list}, {"last", static_cast<std::int64_t>(m_events.last())}});
         }});
    add({.id = "observe.latency",
         .label = "Latency",
         .group = "Observe",
         .description = "Processing time per block and per node (cycle counter), as percentiles in microseconds.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("{\"block\": {...}, \"nodes\": {...}}."),
         .handler = [this](const JSONObject&) -> CommandOutcome {
             const std::lock_guard lock(m_mutex);
             return JSONValue(latency_locked());
         }});
    add({.id = "observe.buffers",
         .label = "Buffers",
         .group = "Observe",
         .description = "Fill and drops of the display rings, samples lost by the sources, and the recording's backlog.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("{\"displays\", \"sources\", \"recording\"}."),
         .handler = [this](const JSONObject&) -> CommandOutcome {
             const std::lock_guard lock(m_mutex);
             return JSONValue(buffers_locked());
         }});
    add({.id = "observe.results",
         .label = "Results",
         .group = "Observe",
         .description = "Summaries of the results the nodes publish (evoked responses, covariance, ...).",
         .kind = CommandKind::Status,
         .params = object_schema(JSONObject{{"node", string_schema("Only this node; empty for all.")}}),
         .result = result_schema("{\"<node>\": {\"<result>\": summary}}."),
         .examples = {JSONObject{}, JSONObject{{"node", "average"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome { return JSONValue(results(params["node"].to_string())); }});
    add({.id = "observe.result",
         .label = "Result data",
         .group = "Observe",
         .description = "One published result with its data: evoked responses or a covariance as CBOR (float64 little-endian, column major) in base64.",
         .kind = CommandKind::Status,
         .params = object_schema(JSONObject{{"node", string_schema("The node.")},
                                            {"name", string_schema("Its result, e.g. evoked.")},
                                            {"encoding", JSONObject{{"type", "string"}, {"enum", JSONArray{"json", "cbor"}}, {"default", "json"}}}},
                                 {"node", "name"}),
         .result = result_schema("{\"node\", \"name\", \"encoding\", \"summary\" or \"data\" (base64 CBOR)}."),
         .examples = {JSONObject{{"node", "average"}, {"name", "evoked"}, {"encoding", "cbor"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             return outcome_of(result(params["node"].to_string(), params["name"].to_string(), params["encoding"].to_string("json")));
         }});
    add({.id = "stream.list",
         .label = "Live streams",
         .group = "Observe",
         .description = "The display rings of the setup in named shared memory: a view in another process maps the segment and attaches read-only.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("{\"streams\": [{\"node\", \"segment\", \"channels\", \"names\", \"capacity\", \"sfreq\", ...}]}."),
         .handler = [this](const JSONObject&) -> CommandOutcome { return JSONValue(JSONObject{{"streams", streams()}}); }});
    add({.id = "stream.info",
         .label = "Channels of a view",
         .group = "Observe",
         .description = "The channels a view of a node shows, with their types, sensor positions and bad channels, and the geometry of images.",
         .kind = CommandKind::Status,
         .params = object_schema(JSONObject{{"node", JSONObject{{"type", "string"}, {"description", "A node of the loaded setup, e.g. a display_output."}}}}, {"node"}),
         .result = result_schema("{\"node\", \"sfreq\", \"channels\": [{\"name\", \"type\", \"loc\", \"bad\", ...}], \"dev_head_t\", \"geometry\"}."),
         .examples = {JSONObject{{"node", "raw_view"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome { return outcome_of(stream_info(params["node"].to_string()), "setup.get lists the nodes of the loaded setup; a display_output, e.g. raw_view, shows channels."); }});
    add({.id = "stream.source_space",
         .label = "Source space of an estimate",
         .group = "Observe",
         .description = "The cortical source space of a source_estimate_stream, from its forward solution: per hemisphere the used vertices, "
                        "their positions and their triangulation as CBOR (int32 and float32 little-endian) in base64, to draw the estimates on.",
         .kind = CommandKind::Status,
         .params = object_schema(JSONObject{{"node", JSONObject{{"type", "string"}, {"description", "A source_estimate_stream of the loaded setup."}}}}, {"node"}),
         .result = result_schema("{\"node\", \"encoding\": \"cbor\", \"data\": base64 of {\"subject\", \"hemispheres\": [{\"hemi\", \"np\", \"nuse\", \"vertices\", \"positions\", \"triangles\"}]}}."),
         .examples = {JSONObject{{"node", "inverse"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome { return outcome_of(source_space(params["node"].to_string())); }});
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::load(const std::filesystem::path& file, std::string_view setup, std::string_view source_uri)
{
    auto project = Project::read(file);
    if (!project) {
        return engine_error(EngineErrorCode::Source, std::format("cannot read {}: {}", file.string(), project.error().what()));
    }
    const auto it = setup.empty() ? project->setups.begin() : std::ranges::find(project->setups, setup, &EngineSetup::name);
    if (it == project->setups.end()) {
        return engine_error(EngineErrorCode::UnknownData, setup.empty() ? std::format("{} has no setup", file.string()) : std::format("{} has no setup '{}'", file.string(), setup));
    }
    EngineSetup chosen = *it;
    if (!source_uri.empty() && !chosen.sources.empty()) {
        const auto reference = std::ranges::find_if(chosen.sources, &SetupSource::reference);
        SetupSource& source = reference != chosen.sources.end() ? *reference : chosen.sources.front();
        source.type = "stream_source";
        source.attributes["uri"] = std::string(source_uri);
    }
    const std::lock_guard lock(m_mutex);
    if (m_state.load() == kRunning) {
        return engine_error(EngineErrorCode::Busy, "stop the acquisition before loading a setup");
    }
    const std::filesystem::path previousFile = m_projectFile;
    m_projectFile = std::filesystem::absolute(file);
    auto loaded = load_setup_locked(std::move(chosen));
    if (!loaded) {
        m_projectFile = previousFile;
        return loaded;
    }
    m_project = std::move(*project);
    update_instance();
    return loaded;
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::load_setup(EngineSetup setup)
{
    const std::lock_guard lock(m_mutex);
    if (m_state.load() == kRunning) {
        return engine_error(EngineErrorCode::Busy, "stop the acquisition before loading a setup");
    }
    auto loaded = load_setup_locked(std::move(setup));
    if (loaded && m_projectFile.empty()) {
        m_project = Project();
        m_project.name = m_setup.name;
        m_project.setups = {m_setup};
    }
    update_instance();
    return loaded;
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::load_setup_locked(EngineSetup setup)
{
    if (m_runThread.joinable()) {
        m_runThread.join();
    }
    if (auto refused = refuse_hardware(setup); !refused) {
        return std::unexpected(refused.error());
    }
    // Open the devices the sources name, so their controls belong to the session
    for (const SetupSource& source : setup.sources) {
        if (source.type != "stream_source" || source.attributes.contains("device")) {
            continue;
        }
        const std::string uri = source.attributes["uri"].to_std_string();
        if (uri.empty() || !device_of_uri(uri).empty()) {
            continue;
        }
        std::string name = valid_device_name(source.id) ? source.id : std::string("source");
        for (int n = 2; m_devices.contains(name); ++n) {
            name = std::format("{}_{}", valid_device_name(source.id) ? source.id : std::string("source"), n);
        }
        auto opened = open_device_locked(name, resolve_uri(uri), {});
        if (!opened) {
            return std::unexpected(opened.error());
        }
        m_devices[name].setup_uri = uri;
    }
    EngineSetup compiled = setup;
    compiled.execution.timing = compiled.execution.timing || m_options.timing;
    // A folder watch that asks for it reads a simulated scanner export, started anew with every load
    m_exports.clear();
    const auto simulate = [this](JSONObject& attributes) -> EngineExpected<void> {
        const JSONValue& wanted = std::as_const(attributes)["simulated_export"];
        if (!wanted.is_object() && !wanted.to_bool(false)) {
            return {};
        }
        const JSONObject run = wanted.to_object(JSONObject());
        ScanSimulatedExport::Settings settings;
        settings.repetition_time = run["repetition_time"].to_double(settings.repetition_time);
        settings.task_block = run["task_block"].to_double(settings.task_block);
        settings.activation = run["activation"].to_double(settings.activation);
        settings.noise = run["noise"].to_double(settings.noise);
        settings.seed = static_cast<std::uint32_t>(std::max<std::int64_t>(0, run["seed"].to_integer(0)));
        settings.volumes = static_cast<std::uint64_t>(std::max<std::int64_t>(0, run["volumes"].to_integer(0)));
        if (const JSONArray shape = run["shape"].to_array(); shape.size() == 3) {
            for (std::size_t axis = 0; axis < 3; ++axis) {
                settings.shape.at(axis) = static_cast<int>(shape[axis].to_integer(settings.shape.at(axis)));
            }
        }
        auto started = ScanSimulatedExport::start(settings);
        if (!started) {
            return std::unexpected(started.error());
        }
        attributes["folder"] = (*started)->folder().generic_string();
        attributes["repetition_time"] = (*started)->settings().repetition_time;
        attributes.remove("simulated_export");
        log("session", "info", std::format("Simulated scanner export into {}, TR {:g} s", (*started)->folder().string(), (*started)->settings().repetition_time));
        m_exports.push_back(std::move(*started));
        return {};
    };
    for (SetupSource& source : compiled.sources) {
        if (source.type == "volume_folder_source") {
            if (auto simulated = simulate(source.attributes); !simulated) {
                return std::unexpected(simulated.error());
            }
        }
    }
    for (PipelineNode& node : compiled.graph.nodes()) {
        if (node.op_type == "volume_folder_source") {
            if (auto simulated = simulate(node.attributes); !simulated) {
                return std::unexpected(simulated.error());
            }
        }
    }
    // Files of nodes relative to the project or resources/data, as the URIs of the sources
    for (const PipelineNode& node : setup.graph.nodes()) {
        JSONObject& attributes = compiled.graph.node(node.id).attributes;
        for (const char* key : {"forward", "covariance"}) {
            if (const std::string path = attributes[key].to_std_string(); !path.empty()) {
                attributes[key] = resolve_file(path);
            }
        }
    }
    auto result = m_engine.load_setup(compiled);
    if (!result) {
        log("session", "medium", std::format("The setup '{}' does not compile: {}", setup.name, result.error().message));
        return std::unexpected(result.error());
    }
    m_registry.remove_prefix("pipeline/");
    {
        const std::lock_guard lock(m_listenerMutex);
        m_recorder.reset();
    }
    m_executor.reset();
    m_compiled = std::move(*result);
    m_executor = std::make_shared<BlockExecutor>(m_compiled->graph);
    m_setup = std::move(setup);
    m_loaded = true;
    m_digitizationApplied = false;
    m_fitsBefore.clear();
    apply_digitization_locked();
    m_finished.store(false);
    m_reportedLost = 0;
    m_state.store(kReady);
    for (const std::string& id : m_compiled->graph->order()) {
        if (auto recorder = m_compiled->graph->node_as<RecordingOutput>(id)) {
            const std::lock_guard lock(m_listenerMutex);
            m_recorder = std::move(recorder);
            break;
        }
    }
    publish_pipeline();
    JSONArray nodes;
    for (const std::string& id : m_compiled->graph->order()) {
        nodes.append(JSONObject{{"id", id}, {"type", m_compiled->graph->type(id)}});
    }
    JSONArray sources = JSONArray::from_string_list(m_compiled->graph->source_ids());
    log("session", "info", std::format("Setup '{}' loaded: {} nodes", m_setup.name, nodes.size()), JSONObject{{"setup", m_setup.name}});
    return JSONObject{{"setup", m_setup.name}, {"nodes", nodes}, {"sources", sources}};
}

//=============================================================================================================

EngineExpected<std::filesystem::path> ScanSession::save(const std::filesystem::path& file)
{
    const std::lock_guard lock(m_mutex);
    if (!m_loaded) {
        return engine_error(EngineErrorCode::InvalidParameter, "no setup is loaded");
    }
    std::filesystem::path target = file.empty() ? m_projectFile : file;
    if (target.empty()) {
        return engine_error(EngineErrorCode::InvalidParameter, "the setup has no file yet; name one");
    }
    if (m_executor) {
        m_executor->graph()->store_parameters(m_setup.graph.param_tree);
    }
    Project project = m_project;
    const auto it = std::ranges::find(project.setups, m_setup.name, &EngineSetup::name);
    if (it == project.setups.end()) {
        project.setups.push_back(m_setup);
    } else {
        *it = m_setup;
    }
    project.modified = std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
    if (auto written = project.write(target); !written) {
        return engine_error(EngineErrorCode::Failed, std::format("cannot write {}: {}", target.string(), written.error().what()));
    }
    m_project = std::move(project);
    m_projectFile = std::filesystem::absolute(target);
    log("session", "info", std::format("Setup '{}' saved to {}", m_setup.name, target.string()), JSONObject{{"file", target.string()}});
    return target;
}

//=============================================================================================================

EngineSetup ScanSession::setup() const
{
    const std::lock_guard lock(m_mutex);
    EngineSetup current = m_setup;
    if (m_executor) {
        m_executor->graph()->store_parameters(current.graph.param_tree);
    }
    return current;
}

//=============================================================================================================

JSONObject ScanSession::workspace() const
{
    const std::lock_guard lock(m_mutex);
    return m_project.extras["applications"]["mne_scan"]["workspace"].to_object(JSONObject());
}

//=============================================================================================================

void ScanSession::set_workspace(JSONObject workspace)
{
    const std::lock_guard lock(m_mutex);
    JSONObject applications = m_project.extras["applications"].to_object(JSONObject());
    JSONObject scan = applications["mne_scan"].to_object(JSONObject());
    scan["workspace"] = std::move(workspace);
    applications["mne_scan"] = std::move(scan);
    m_project.extras["applications"] = std::move(applications);
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::open_device(const std::string& name, const std::string& uri)
{
    const std::lock_guard lock(m_mutex);
    auto opened = open_device_locked(name, uri, {});
    update_instance();
    return opened;
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::open_preset(std::string_view preset, const JSONObject& values, const std::string& name)
{
    const ScanPreset* found = m_presets.find(preset);
    if (found == nullptr) {
        return engine_error(EngineErrorCode::UnknownType, std::format("no preset '{}'; preset.list lists them", preset));
    }
    if (!found->opens_device()) {
        return engine_error(EngineErrorCode::InvalidParameter,
                            std::format("the preset '{}' opens no device: its setup reads the data; load resources/mne_scan/setups/{}.mna with setup.load", preset, found->setup));
    }
    auto uri = found->expand(values);
    if (!uri) {
        return std::unexpected(uri.error());
    }
    const std::lock_guard lock(m_mutex);
    auto opened = open_device_locked(name.empty() ? found->id : name, *uri, found->id);
    update_instance();
    return opened;
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::open_device_locked(const std::string& name, const std::string& uri, const std::string& preset)
{
    if (!valid_device_name(name)) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("'{}' is no device name: letters, digits and _", name));
    }
    if (m_devices.contains(name)) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("a device '{}' is open already", name));
    }
    if (m_state.load() == kRunning) {
        return engine_error(EngineErrorCode::Busy, "stop the acquisition before opening a device");
    }
    if (auto refused = refuse_hardware(uri, std::format("the device '{}'", name)); !refused) {
        return std::unexpected(refused.error());
    }
    auto opened = DeviceRegistry::instance().open(uri);
    if (!opened) {
        log("device", "medium", std::format("Cannot open {}: {}", uri, opened.error().text()), JSONObject{{"name", name}, {"uri", uri}});
        return engine_error(EngineErrorCode::Source, std::format("cannot open {}: {}", uri, opened.error().text()));
    }
    DeviceSlot slot;
    slot.uri = uri;
    slot.preset = preset;
    slot.device = std::make_shared<AcquisitionDevice>(std::move(*opened));
    if (auto controls = add_device_controls(m_registry, name, slot.device); !controls) {
        log("device", "low", std::format("The controls of '{}' are not published: {}", name, controls.error().message));
    }
    m_devices.emplace(name, std::move(slot));
    log("device", "info", std::format("Device '{}' opened: {}", name, uri), JSONObject{{"name", name}, {"uri", uri}, {"preset", preset}});
    const JSONArray list = devices_locked();
    for (const JSONValue& device : list) {
        if (device["name"].to_string() == name) {
            return device.to_object();
        }
    }
    return JSONObject{{"name", name}};
}

//=============================================================================================================

EngineExpected<void> ScanSession::reopen_devices_locked()
{
    for (auto& [name, slot] : m_devices) {
        m_registry.remove_prefix(std::format("devices/{}/", name));
        slot.device->close();
        auto opened = DeviceRegistry::instance().open(slot.uri);
        if (!opened) {
            log("device", "high", std::format("Device '{}' does not open again: {}", name, opened.error().text()), JSONObject{{"name", name}});
            return engine_error(EngineErrorCode::Source, std::format("the device '{}' does not open again: {}", name, opened.error().text()));
        }
        slot.device = std::make_shared<AcquisitionDevice>(std::move(*opened));
        slot.started = false;
        std::ignore = add_device_controls(m_registry, name, slot.device);
    }
    return {};
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::measure_impedances(const std::string& name)
{
    std::shared_ptr<AcquisitionDevice> device;
    std::string deviceName = name;
    {
        const std::lock_guard lock(m_mutex);
        if (m_state.load() == kRunning) {
            return engine_error(EngineErrorCode::Busy, "stop the acquisition before measuring impedances");
        }
        const auto it = name.empty() ? m_devices.begin() : m_devices.find(name);
        if (it == m_devices.end()) {
            return engine_error(EngineErrorCode::UnknownData, name.empty() ? std::string("no device is open") : std::format("no device '{}' is open", name));
        }
        deviceName = it->first;
        device = it->second.device;
    }
    auto measured = device->measureImpedances();
    if (!measured) {
        return engine_error(EngineErrorCode::Source, std::format("'{}' cannot measure impedances: {}", deviceName, measured.error().text()));
    }
    const std::span<const SampleStream> streams = device->streams();
    JSONArray electrodes;
    for (const ElectrodeImpedance& electrode : *measured) {
        std::string channel = std::format("{}", electrode.channel + 1);
        const std::shared_ptr<const StreamInfo> info = electrode.stream < streams.size() ? streams[electrode.stream].info() : nullptr;
        if (info && electrode.channel < info->channels.size()) {
            channel = info->channels[electrode.channel].name;
        }
        electrodes.append(JSONObject{{"stream", static_cast<std::int64_t>(electrode.stream)},
                                     {"channel", static_cast<std::int64_t>(electrode.channel)},
                                     {"name", channel},
                                     {"ohms", electrode.ohms}});
    }
    log("device", "info", std::format("Impedances of '{}' measured: {} electrodes", deviceName, measured->size()), JSONObject{{"name", deviceName}});
    return JSONObject{{"device", deviceName}, {"electrodes", electrodes}};
}

//=============================================================================================================

EngineExpected<void> ScanSession::close_device(std::string_view name)
{
    const std::lock_guard lock(m_mutex);
    const auto it = m_devices.find(name);
    if (it == m_devices.end()) {
        return engine_error(EngineErrorCode::UnknownData, std::format("no device '{}' is open", name));
    }
    if (m_state.load() == kRunning) {
        return engine_error(EngineErrorCode::Busy, "stop the acquisition before closing a device");
    }
    if (m_loaded && std::ranges::any_of(m_setup.sources, [&](const SetupSource& source) {
            return source.attributes["device"].to_string() == name || source.attributes["uri"].to_string() == it->second.setup_uri ||
                resolve_uri(source.attributes["uri"].to_std_string()) == it->second.uri;
        })) {
        return engine_error(EngineErrorCode::Busy, std::format("the loaded setup reads from '{}'", name));
    }
    m_registry.remove_prefix(std::format("devices/{}/", name));
    it->second.device->close();
    m_devices.erase(it);
    log("device", "info", std::format("Device '{}' closed", name), JSONObject{{"name", std::string(name)}});
    update_instance();
    return {};
}

//=============================================================================================================

JSONArray ScanSession::devices() const
{
    const std::lock_guard lock(m_mutex);
    return devices_locked();
}

//=============================================================================================================

JSONArray ScanSession::devices_locked() const
{
    JSONArray list;
    for (const auto& [name, slot] : m_devices) {
        JSONArray streams;
        for (const SampleStream& stream : slot.device->streams()) {
            if (const auto info = stream.info()) {
                streams.append(JSONObject{{"name", info->name},
                                          {"channels", static_cast<std::int64_t>(info->channels.size())},
                                          {"sfreq", info->sfreq},
                                          {"direction", info->direction == StreamDirection::Input ? "input" : "output"}});
            }
        }
        list.append(JSONObject{{"name", name},
                               {"uri", slot.uri},
                               {"preset", slot.preset},
                               {"state", device_state_text(slot.device->state())},
                               {"streams", streams},
                               {"controls", static_cast<std::int64_t>(slot.device->controls().size())},
                               {"description", slot.device->description().device}});
    }
    return list;
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::start()
{
    const std::lock_guard lock(m_mutex);
    const int state = m_state.load();
    if (state == kIdle) {
        return engine_error(EngineErrorCode::NotReady, "load a setup first (setup.load)");
    }
    if (state == kRunning) {
        return engine_error(EngineErrorCode::Busy, "the acquisition runs already");
    }
    if (state == kStopped) {
        // A finished run starts the setup again from its beginning, on its devices opened anew: a stream that ended
        // cannot be read again
        m_registry.remove_prefix("pipeline/");
        {
            const std::lock_guard listenerLock(m_listenerMutex);
            m_recorder.reset();
        }
        m_executor.reset();
        m_compiled.reset();
        if (auto reopened = reopen_devices_locked(); !reopened) {
            return std::unexpected(reopened.error());
        }
        if (auto reloaded = load_setup_locked(m_setup); !reloaded) {
            return std::unexpected(reloaded.error());
        }
    }
    // Readers of the source streams' events attach before the devices start, so they see the first events
    open_source_events_locked();
    for (auto& [name, slot] : m_devices) {
        if (slot.started || slot.device->state() == DeviceState::Running) {
            continue;
        }
        if (const StreamError error = slot.device->start(); !error.ok()) {
            log("device", "high", std::format("Device '{}' does not start: {}", name, error.text()), JSONObject{{"name", name}});
            return engine_error(EngineErrorCode::Source, std::format("the device '{}' does not start: {}", name, error.text()));
        }
        slot.started = true;
    }
    {
        const std::lock_guard runLock(m_runMutex);
        m_runError.clear();
    }
    for (const std::unique_ptr<ScanSimulatedExport>& exported : m_exports) {
        exported->resume();
    }
    m_runEnded.store(false);
    m_finished.store(false);
    m_state.store(kRunning);
    m_startedAt = std::chrono::steady_clock::now();
    const std::shared_ptr<BlockExecutor> executor = m_executor;
    const RunOptions options = m_compiled->run_options;
    m_runThread = std::thread([this, executor, options] {
        const auto ran = executor->run(options);
        if (!ran) {
            const std::lock_guard runLock(m_runMutex);
            m_runError = ran.error().message;
        }
        m_runEnded.store(true);
    });
    log("session", "info", std::format("Acquisition started: {}", m_setup.name), JSONObject{{"setup", m_setup.name}});
    return status_locked();
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::stop()
{
    const std::lock_guard lock(m_mutex);
    return stop_locked("stopped by a command");
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::stop_locked(const std::string& why)
{
    if (m_state.load() != kRunning) {
        return engine_error(EngineErrorCode::InvalidParameter, "the acquisition does not run");
    }
    m_executor->stop();
    for (const std::unique_ptr<ScanSimulatedExport>& exported : m_exports) {
        exported->pause();
    }
    finish_run_locked(why);
    return status_locked();
}

//=============================================================================================================

void ScanSession::finish_run_locked(const std::string& why)
{
    if (m_runThread.joinable()) {
        m_runThread.join();
    }
    read_source_events_locked();
    if (const std::shared_ptr<RecordingOutput> active = recorder(); active && active->status().state != RecordingOutputState::Idle) {
        auto finished = active->stop();
        log("recording", finished ? "info" : "high",
            finished ? std::format("Recording stopped with the acquisition: {}", finished->file) : std::format("Recording failed: {}", finished.error().message),
            finished ? finished->to_json() : JSONObject());
    }
    m_sourceEvents.clear();
    for (auto& [name, slot] : m_devices) {
        if (slot.started) {
            std::ignore = slot.device->stop();
            slot.started = false;
        }
    }
    std::string error;
    {
        const std::lock_guard runLock(m_runMutex);
        error = m_runError;
    }
    m_state.store(kStopped);
    m_finished.store(true);
    const RunStats stats = m_executor ? m_executor->stats() : RunStats{};
    log("session", error.empty() ? "info" : "high", error.empty() ? std::format("Acquisition ended: {}", why) : std::format("Acquisition failed: {}", error),
        JSONObject{{"blocks", static_cast<std::int64_t>(stats.blocks)}, {"samples", static_cast<std::int64_t>(stats.samples)}},
        static_cast<std::int64_t>(stats.next_sample));
}

//=============================================================================================================

std::string ScanSession::state() const
{
    return kStateNames.at(static_cast<std::size_t>(m_state.load()));
}

//=============================================================================================================

std::shared_ptr<RecordingOutput> ScanSession::recorder() const
{
    const std::lock_guard lock(m_listenerMutex);
    return m_recorder;
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::start_recording(const std::string& file)
{
    const std::lock_guard lock(m_mutex);
    const std::shared_ptr<RecordingOutput> active = recorder();
    if (!active) {
        return engine_error(EngineErrorCode::NotReady, "the setup has no recording_output node");
    }
    if (m_state.load() != kRunning) {
        return engine_error(EngineErrorCode::NotReady, "start the acquisition first (scan.start)");
    }
    std::filesystem::path path = file;
    if (path.empty()) {
        const std::string stamp = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()));
        std::string compact;
        std::ranges::copy_if(stamp, std::back_inserter(compact), [](char c) { return c != ':' && c != '-'; });
        path = std::format("{}_{}_raw.fif", m_setup.name.empty() ? std::string("scan") : m_setup.name, compact);
    }
    if (path.is_relative()) {
        path = (m_options.output_dir.empty() ? std::filesystem::current_path() : m_options.output_dir) / path;
    }
    apply_digitization_locked();
    RecordingHeadInfo head;
    const JSONObject digitization = recording_head_locked(path, active, head);
    if (auto started = active->start(path.string(), head); !started) {
        return std::unexpected(started.error());
    }
    JSONObject status = active->status().to_json();
    status.insert("digitization", digitization);
    log("recording", "info", std::format("Recording started: {}", path.string()), status,
        m_executor ? static_cast<std::int64_t>(m_executor->stats().next_sample) : -1);
    for (const JSONValue& warning : digitization["warnings"].to_array()) {
        log("recording", "medium", warning.to_std_string());
    }
    return status;
}

//=============================================================================================================

HeadDigitization ScanSession::digitization() const
{
    const std::lock_guard lock(m_digitizeMutex);
    return m_digitize->digitization();
}

//=============================================================================================================

void ScanSession::apply_digitization_locked()
{
    // The head position nodes fit with the digitized coils once the fiducials and at least three coils are taken
    DigPointSet dig;
    std::uint64_t revision = 0;
    {
        const std::lock_guard lock(m_digitizeMutex);
        revision = m_digitize->revision();
        if (m_digitizationApplied && revision == m_appliedRevision) {
            return;
        }
        dig = m_digitize->digitization().dig();
    }
    m_appliedRevision = revision;
    const auto coils = std::ranges::count(dig, FIFFV_POINT_HPI, &DigPoint::kind);
    if (!m_executor || coils < 3) {
        return;
    }
    m_digitizationApplied = true;
    const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
    for (const std::string& id : graph->order()) {
        if (const std::shared_ptr<HeadPositionStream> node = graph->node_as<HeadPositionStream>(id)) {
            node->set_digitizers(dig);
            // A fit published from now on is made with these coils
            HeadPositionStream::Published fit;
            m_fitsBefore[id] = node->latest(fit);
            log("digitization", "info", std::format("{} fits the head position with the {} digitized HPI coils", id, coils), JSONObject{{"node", id}, {"coils", static_cast<std::int64_t>(coils)}});
        }
    }
}

//=============================================================================================================

// GCC 14 with --coverage -O1 takes the JSON values moved into the arrays below for uninitialised (as in MNE Browse's
// and MNE Digitize's commands); no other compiler or optimisation level does
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
JSONObject ScanSession::recording_head_locked(const std::filesystem::path& file, const std::shared_ptr<RecordingOutput>& recorder, RecordingHeadInfo& head)
{
    JSONObject report;
    JSONArray warnings;
    HeadDigitization digitized;
    {
        const std::lock_guard lock(m_digitizeMutex);
        digitized = m_digitize->digitization();
    }
    if (digitized.reference_to_head()) {
        head.dig = digitized.dig();
        // Saved on its own beside the recording: sub-01_raw.fif -> sub-01-dig.fif
        std::string stem = utf8_from_path(file.stem());
        for (const std::string_view suffix : {"_raw", "-raw"}) {
            if (stem.ends_with(suffix)) {
                stem.resize(stem.size() - suffix.size());
                break;
            }
        }
        const std::filesystem::path saved = file.parent_path() / path_from_utf8(stem + "-dig.fif");
        std::error_code ignored;
        std::filesystem::create_directories(file.parent_path(), ignored);
        if (Expected<void> written = digitized.save_fif(saved); written) {
            const std::lock_guard lock(m_digitizeMutex);
            m_digitize->note_saved({saved});
            report.insert("file", utf8_from_path(saved));
        } else {
            warnings.append(std::format("The digitization was not saved beside the recording: {}", written.error().what()));
        }
        report.insert("points", static_cast<std::int64_t>(head.dig->size()));
        if (!digitized.complete()) {
            warnings.append(std::format("The digitization is not complete: {} is not taken yet", digitized.next_target().label));
        }
    } else {
        warnings.append("No digitization: the recording keeps the device's digitizer points. Take the LPA, nasion and RPA in the Digitize step, "
                        "or use the digitization of a file (digitize.load).");
    }
    // The head position: the newest accepted HPI fit, made with the digitized coils when they are in use
    if (m_executor) {
        const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
        for (const std::string& id : graph->order()) {
            const std::shared_ptr<HeadPositionStream> node = graph->node_as<HeadPositionStream>(id);
            if (!node) {
                continue;
            }
            HeadPositionStream::Published fit;
            const std::uint64_t version = node->latest(fit);
            const auto before = m_fitsBefore.find(id);
            if (version == 0 || (m_digitizationApplied && before != m_fitsBefore.end() && version <= before->second)) {
                continue;
            }
            head.dev_head_t = Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Eigen::Matrix4f(fit.dev_head_t.cast<float>()));
            JSONArray transform;
            for (int row = 0; row < 4; ++row) {
                for (int col = 0; col < 4; ++col) {
                    transform.append(static_cast<double>(head.dev_head_t->trans(row, col)));
                }
            }
            report.insert("dev_head_t", transform);
            report.insert("head_position", JSONObject{{"node", id}, {"version", static_cast<std::int64_t>(version)}});
            break;
        }
    }
    const std::vector<SignalInfo> inputs = recorder->prepared_inputs();
    const std::shared_ptr<const Info> info = inputs.empty() ? nullptr : inputs.front().info;
    const bool meg = info && std::ranges::any_of(info->chs, [](const ChannelInfo& ch) { return ch.kind == FIFFV_MEG_CH; });
    if (meg && !head.dev_head_t) {
        warnings.append("No head position from an HPI fit: the recording keeps the device's device to head transform. MEG source analysis needs the "
                        "fiducials, the HPI coils and a fit of the head position (a head_position_stream node).");
    }
    report.insert("warnings", warnings);
    return report;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::pause_recording()
{
    const std::shared_ptr<RecordingOutput> active = recorder();
    if (!active) {
        return engine_error(EngineErrorCode::NotReady, "the setup has no recording_output node");
    }
    if (auto paused = active->pause(); !paused) {
        return std::unexpected(paused.error());
    }
    log("recording", "info", "Recording paused");
    return active->status().to_json();
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::resume_recording()
{
    const std::shared_ptr<RecordingOutput> active = recorder();
    if (!active) {
        return engine_error(EngineErrorCode::NotReady, "the setup has no recording_output node");
    }
    if (auto resumed = active->resume(); !resumed) {
        return std::unexpected(resumed.error());
    }
    log("recording", "info", "Recording resumed");
    return active->status().to_json();
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::stop_recording()
{
    const std::shared_ptr<RecordingOutput> active = recorder();
    if (!active) {
        return engine_error(EngineErrorCode::NotReady, "the setup has no recording_output node");
    }
    auto finished = active->stop();
    if (!finished) {
        return std::unexpected(finished.error());
    }
    log("recording", "info", std::format("Recording stopped: {} ({} samples)", finished->file, finished->samples), finished->to_json());
    return finished->to_json();
}

//=============================================================================================================

JSONObject ScanSession::recording_status() const
{
    const std::shared_ptr<RecordingOutput> active = recorder();
    return active ? active->status().to_json() : JSONObject{{"state", "idle"}};
}

//=============================================================================================================

JSONObject ScanSession::recording_status_locked() const
{
    return recording_status();
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::add_marker(const std::string& label, std::int64_t code)
{
    if (label.empty()) {
        return engine_error(EngineErrorCode::InvalidParameter, "a marker needs a label");
    }
    std::int64_t sample = -1;
    {
        const std::lock_guard lock(m_mutex);
        if (m_executor && m_state.load() == kRunning) {
            sample = static_cast<std::int64_t>(m_executor->stats().next_sample);
        }
    }
    const std::uint64_t sequence = m_events.append(
        ScanEvent{.sequence = 0, .time = {}, .kind = "marker", .severity = "info", .text = label, .sample = sample, .data = JSONObject{{"code", code}}});
    const std::vector<ScanEvent> appended = m_events.since(sequence - 1, 1);
    return appended.empty() ? JSONObject{{"sequence", static_cast<std::int64_t>(sequence)}} : appended.front().to_json();
}

//=============================================================================================================

void ScanSession::annotate(const ScanEvent& event)
{
    if (event.kind != "marker" && event.kind != "change" && event.kind != "trigger") {
        return;
    }
    const std::shared_ptr<RecordingOutput> active = recorder();
    if (active && active->status().state != RecordingOutputState::Idle && event.kind == "trigger") {
        // A trigger of a stream without a stimulus channel at its sample, a task block with its length
        if (event.sample >= 0) {
            std::ignore = active->annotate(std::string(event.data["label"].to_string()), static_cast<std::uint64_t>(event.sample),
                                           static_cast<std::uint64_t>(std::max<std::int64_t>(0, event.data["duration_samples"].to_integer(0))));
        }
        return;
    }
    if (active && active->status().state != RecordingOutputState::Idle) {
        const std::string text = event.kind == "marker" && event.data["code"].to_integer(0) != 0
            ? std::format("{} ({})", event.text, event.data["code"].to_integer(0))
            : event.text;
        std::ignore = active->annotate(text);
    }
}

//=============================================================================================================

void ScanSession::log(std::string kind, std::string severity, std::string text, JSONObject data, std::int64_t sample)
{
    m_events.append(ScanEvent{.sequence = 0,
                              .time = {},
                              .kind = std::move(kind),
                              .severity = std::move(severity),
                              .text = std::move(text),
                              .sample = sample,
                              .data = std::move(data)});
}

//=============================================================================================================

JSONObject ScanSession::status() const
{
    const std::lock_guard lock(m_mutex);
    return status_locked();
}

//=============================================================================================================

JSONObject ScanSession::status_locked() const
{
    JSONObject json;
    json["state"] = kStateNames.at(static_cast<std::size_t>(m_state.load()));
    json["setup"] = m_loaded ? m_setup.name : std::string();
    json["project"] = m_projectFile.string();
    json["devices"] = devices_locked();
    if (m_executor) {
        const RunStats stats = m_executor->stats();
        const double sfreq = m_compiled && !m_compiled->graph->source_ids().empty()
            ? m_compiled->graph->signal(m_compiled->graph->source_ids().front()).sfreq
            : 0.0;
        json["run"] = JSONObject{{"blocks", static_cast<std::int64_t>(stats.blocks)},
                                 {"samples", static_cast<std::int64_t>(stats.samples)},
                                 {"next_sample", static_cast<std::int64_t>(stats.next_sample)},
                                 {"seconds", sfreq > 0.0 ? static_cast<double>(stats.samples) / sfreq : 0.0},
                                 {"lost", static_cast<std::int64_t>(stats.lost)},
                                 {"gaps", static_cast<std::int64_t>(stats.gaps)},
                                 {"errors", static_cast<std::int64_t>(stats.errors)},
                                 {"timeouts", static_cast<std::int64_t>(stats.timeouts)},
                                 {"overloads", static_cast<std::int64_t>(stats.overloads)},
                                 {"degradation", stats.degradation},
                                 {"sfreq", sfreq}};
        json["latency"] = latency_locked()["block"];
        json["buffers"] = buffers_locked();
    }
    json["recording"] = recording_status_locked();
    // Whether a head position node has published a fit made with the digitized coils, which a recording then takes
    bool fitted = false;
    if (m_digitizationApplied && m_executor) {
        const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
        for (const auto& [id, before] : m_fitsBefore) {
            HeadPositionStream::Published fit;
            const std::shared_ptr<HeadPositionStream> node = graph->node_as<HeadPositionStream>(id);
            fitted = fitted || (node && node->latest(fit) > before);
        }
    }
    {
        const std::lock_guard lock(m_digitizeMutex);
        const HeadDigitization& digitized = m_digitize->digitization();
        json["digitization"] = JSONObject{{"revision", static_cast<std::int64_t>(m_digitize->revision())},
                                          {"device", m_digitize->device()},
                                          {"points", static_cast<std::int64_t>(digitized.points().size())},
                                          {"head_frame", digitized.reference_to_head().has_value()},
                                          {"complete", digitized.complete()},
                                          {"hpi_fit", m_digitizationApplied},
                                          {"fitted", fitted}};
    }
    const std::shared_ptr<ControlServer> channel = control_server();
    JSONArray clients;
    if (channel) {
        for (const ControlClientInfo& client : channel->clients()) {
            clients.append(client.to_json());
        }
    }
    json["clients"] = clients;
    json["agents_may_act"] = channel ? channel->agents_may_act() : false;
    json["agent_grant"] = channel ? JSONValue(channel->agent_grant().to_json()) : JSONValue(nullptr);
    const std::vector<ScanEvent> alerts = m_events.since(0, 0, "alert");
    json["alerts"] = static_cast<std::int64_t>(alerts.size());
    json["last_alert"] = alerts.empty() ? JSONObject() : alerts.back().to_json();
    json["last_event"] = static_cast<std::int64_t>(m_events.last());
    return json;
}

//=============================================================================================================

JSONObject ScanSession::latency_locked() const
{
    if (!m_executor) {
        return JSONObject{{"block", timing_json({})}, {"nodes", JSONObject()}};
    }
    const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
    JSONObject nodes;
    for (const std::string& id : graph->order()) {
        const NodeStats stats = graph->node_stats(id);
        JSONObject node = timing_json(stats.timing);
        node["calls"] = static_cast<std::int64_t>(stats.calls);
        node["longest_us"] = microseconds(stats.longest);
        node["overruns"] = static_cast<std::int64_t>(stats.overruns);
        nodes[id] = node;
    }
    JSONObject block = timing_json(graph->block_timing());
    block["block_size"] = static_cast<std::int64_t>(graph->block_size());
    return JSONObject{{"block", block}, {"nodes", nodes}};
}

//=============================================================================================================

JSONObject ScanSession::buffers_locked() const
{
    JSONObject sources;
    if (m_executor) {
        const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
        for (const std::string& id : graph->source_ids()) {
            const SourceStats stats = graph->source_stats(id);
            sources[id] = JSONObject{{"samples", static_cast<std::int64_t>(stats.samples)},
                                     {"empty_blocks", static_cast<std::int64_t>(stats.empty)},
                                     {"errors", static_cast<std::int64_t>(stats.errors)}};
        }
    }
    JSONArray displays;
    for (const JSONValue& stream : streams_locked()) {
        const JSONObject& s = stream.to_object();
        const double capacity = s["capacity"].to_double();
        displays.append(JSONObject{{"node", s["node"]},
                                   {"fill", capacity > 0.0 ? s["available"].to_double() / capacity : 0.0},
                                   {"overruns", s["overruns"]}});
    }
    const JSONObject recording = recording_status_locked();
    const std::int64_t lost = m_executor ? static_cast<std::int64_t>(m_executor->stats().lost) : 0;
    return JSONObject{{"sources", sources}, {"lost", lost}, {"displays", displays}, {"recording_lost", recording["lost"].to_integer(0)}};
}

//=============================================================================================================

JSONArray ScanSession::streams() const
{
    const std::lock_guard lock(m_mutex);
    return streams_locked();
}

//=============================================================================================================

JSONArray ScanSession::streams_locked() const
{
    JSONArray list;
    if (!m_executor) {
        return list;
    }
    const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
    for (const std::string& id : graph->order()) {
        const std::shared_ptr<DisplayOutput> display = graph->node_as<DisplayOutput>(id);
        if (!display || !display->ring()) {
            continue;
        }
        const std::shared_ptr<DisplayRing> ring = display->ring();
        std::vector<std::string> names;
        const std::vector<SignalInfo>& inputs = display->prepared_inputs();
        if (!inputs.empty() && inputs.front().info) {
            const auto& channelNames = inputs.front().info->ch_names;
            if (display->settings().picks.empty()) {
                names.assign(channelNames.begin(), channelNames.end());
            } else {
                for (const int pick : display->settings().picks) {
                    names.push_back(pick >= 0 && pick < std::ssize(channelNames) ? channelNames[static_cast<std::size_t>(pick)] : std::string());
                }
            }
        }
        const std::string segment(ring->memory()->name());
        list.append(JSONObject{{"node", id},
                               {"segment", segment},
                               {"shared", !segment.empty()},
                               {"channels", static_cast<std::int64_t>(ring->channels())},
                               {"names", JSONArray::from_string_list(names)},
                               {"capacity", static_cast<std::int64_t>(ring->capacity())},
                               {"sfreq", ring->sfreq()},
                               {"decimation", static_cast<std::int64_t>(display->settings().decimation)},
                               {"written", static_cast<std::int64_t>(ring->written())},
                               {"available", static_cast<std::int64_t>(ring->available())},
                               {"overruns", static_cast<std::int64_t>(ring->overruns())}});
    }
    return list;
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::stream_info(std::string_view node) const
{
    const std::lock_guard lock(m_mutex);
    if (!m_executor) {
        return engine_error(EngineErrorCode::UnknownData, "no setup is loaded");
    }
    const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
    const std::shared_ptr<Node> instance = graph->node(node);
    if (!instance) {
        return engine_error(EngineErrorCode::UnknownData, std::format("the setup has no node '{}'", node));
    }
    SignalInfo signal;
    std::vector<int> picks;
    double sfreq = 0.0;
    std::int64_t decimation = 1;
    if (const std::shared_ptr<DisplayOutput> display = graph->node_as<DisplayOutput>(node); display && !display->prepared_inputs().empty()) {
        signal = display->prepared_inputs().front();
        picks = display->settings().picks;
        decimation = static_cast<std::int64_t>(display->settings().decimation);
        sfreq = display->ring() ? display->ring()->sfreq() : signal.sfreq;
    } else if (!instance->prepared_inputs().empty()) {
        signal = instance->prepared_inputs().front();
        sfreq = signal.sfreq;
    } else {
        signal = graph->signal(node);
        sfreq = signal.sfreq;
    }
    if (picks.empty()) {
        for (Eigen::Index c = 0; c < signal.channels; ++c) {
            picks.push_back(static_cast<int>(c));
        }
    }
    JSONArray channels;
    const std::shared_ptr<const Info> info = signal.info;
    for (const int pick : picks) {
        JSONObject channel{{"index", pick}};
        if (info && pick >= 0 && pick < static_cast<int>(info->chs.size())) {
            const ChannelInfo& ch = info->chs[static_cast<std::size_t>(pick)];
            std::string type = "misc";
            if (ch.kind == FIFFV_MEG_CH || ch.kind == FIFFV_REF_MEG_CH) {
                type = ch.unit == FIFF_UNIT_T_M ? "grad" : "mag";
            } else if (ch.kind == FIFFV_EEG_CH) {
                type = "eeg";
            } else if (ch.kind == FIFFV_EOG_CH) {
                type = "eog";
            } else if (ch.kind == FIFFV_ECG_CH) {
                type = "ecg";
            } else if (ch.kind == FIFFV_EMG_CH) {
                type = "emg";
            } else if (ch.kind == FIFFV_STIM_CH) {
                type = "stim";
            } else if (ch.kind == FIFFV_FNIRS_CH) {
                type = ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBO ? "hbo" : ch.chpos.coil_type == FIFFV_COIL_FNIRS_HBR ? "hbr"
                                                                                                                       : "fnirs";
            }
            JSONArray loc;
            for (const float v : ch.chpos.r0) {
                const JSONValue value(static_cast<double>(v));
                loc.append(value);
            }
            for (const auto& axis : {ch.chpos.ex, ch.chpos.ey, ch.chpos.ez}) {
                for (const float v : axis) {
                    const JSONValue value(static_cast<double>(v));
                    loc.append(value);
                }
            }
            channel.insert("name", ch.ch_name);
            channel.insert("type", type);
            channel.insert("kind", ch.kind);
            channel.insert("coil_type", ch.chpos.coil_type);
            channel.insert("unit", ch.unit);
            channel.insert("unit_mul", ch.unit_mul);
            channel.insert("coord_frame", ch.coord_frame);
            channel.insert("loc", loc);
            channel.insert("bad", std::ranges::find(info->bads, ch.ch_name) != info->bads.end());
        } else {
            channel.insert("name", std::format("{}", pick + 1));
            channel.insert("type", signal.geometry.kind == SignalGeometryKind::None ? "misc" : "voxel");
            channel.insert("bad", false);
        }
        channels.append(channel);
    }
    JSONArray devHead;
    if (info) {
        for (int r = 0; r < 4; ++r) {
            for (int c = 0; c < 4; ++c) {
                const JSONValue value(static_cast<double>(info->dev_head_t.trans(r, c)));
                devHead.append(value);
            }
        }
    }
    constexpr std::array<const char*, 4> kGeometryNames = {"none", "image", "volume", "kspace"};
    // Named values throughout: moving a JSONValue temporary into an array or an initializer list trips GCC 14's
    // -Wmaybe-uninitialized
    JSONArray shape;
    JSONArray voxelSize;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const JSONValue extent(static_cast<std::int64_t>(signal.geometry.shape[axis]));
        const JSONValue size(signal.geometry.voxel_size[axis]);
        shape.append(extent);
        voxelSize.append(size);
    }
    JSONArray affine;
    for (const double v : signal.geometry.affine) {
        const JSONValue value(v);
        affine.append(value);
    }
    JSONObject geometry;
    const JSONValue kind(std::string(kGeometryNames.at(static_cast<std::size_t>(signal.geometry.kind))));
    geometry.insert("kind", kind);
    geometry.insert("shape", shape);
    geometry.insert("voxel_size", voxelSize);
    geometry.insert("affine", affine);
    JSONObject result;
    result.insert("node", std::string(node));
    result.insert("sfreq", sfreq);
    result.insert("decimation", decimation);
    result.insert("channels", channels);
    result.insert("dev_head_t", devHead);
    result.insert("geometry", geometry);
    return result;
}

//=============================================================================================================

JSONObject ScanSession::results(std::string_view node) const
{
    const std::lock_guard lock(m_mutex);
    JSONObject all;
    if (!m_executor) {
        return all;
    }
    const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
    for (const std::string& id : graph->order()) {
        if (!node.empty() && id != node) {
            continue;
        }
        const std::shared_ptr<Node> instance = graph->node(id);
        JSONObject published;
        for (const PublishedResultInfo& info : instance->published_results()) {
            auto summary = instance->result_summary(info.name);
            published[info.name] = summary ? *summary : JSONObject{{"error", summary.error().message}};
        }
        if (!published.empty()) {
            all[id] = published;
        }
    }
    return all;
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::result(std::string_view node, std::string_view name, std::string_view encoding) const
{
    std::shared_ptr<Node> instance;
    {
        const std::lock_guard lock(m_mutex);
        if (m_executor) {
            instance = m_executor->graph()->node(node);
        }
    }
    if (!instance) {
        return engine_error(EngineErrorCode::UnknownData, std::format("no node '{}' runs", node));
    }
    if (encoding != "cbor") {
        auto summary = instance->result_summary(name);
        if (!summary) {
            return std::unexpected(summary.error());
        }
        if (const auto evoked = std::dynamic_pointer_cast<EvokedStream>(instance); evoked && name == "evoked") {
            EvokedSet set;
            evoked->latest(set);
            summary->insert("responses", evoked_peaks_json(set));
        } else if (const auto estimate = std::dynamic_pointer_cast<SourceEstimateStream>(instance); estimate && (name == "estimate" || name == "evoked_estimate")) {
            SourceEstimateStream::Published values;
            if (estimate->latest(values, name) > 0) {
                if (JSONObject peak = estimate_peak(node, values.values); !peak.empty()) {
                    summary->insert("peak", std::move(peak));
                }
            }
        }
        return JSONObject{{"node", std::string(node)}, {"name", std::string(name)}, {"encoding", "json"}, {"summary", *summary}};
    }
    CBORMap data;
    if (const auto evoked = std::dynamic_pointer_cast<EvokedStream>(instance); evoked && name == "evoked") {
        EvokedSet set;
        evoked->latest(set);
        CBORArray list;
        for (const Evoked& response : set.evoked) {
            list.append(CBORMap{{"comment", response.comment},
                                {"nave", static_cast<std::int64_t>(response.nave)},
                                {"tmin", response.times.size() > 0 ? static_cast<double>(response.times(0)) : 0.0},
                                {"sfreq", static_cast<double>(response.info.sfreq)},
                                {"rows", static_cast<std::int64_t>(response.data.rows())},
                                {"cols", static_cast<std::int64_t>(response.data.cols())},
                                {"data", matrix_bytes(response.data)}});
        }
        data = CBORMap{{"kind", "evoked"}, {"channels", CBORArray::from_string_list(set.info.ch_names)}, {"evoked", list}};
    } else if (const auto covariance = std::dynamic_pointer_cast<CovarianceStream>(instance); covariance && name == "covariance") {
        Covariance cov;
        covariance->latest(cov);
        data = CBORMap{{"kind", "covariance"},
                       {"channels", CBORArray::from_string_list(cov.names)},
                       {"nfree", static_cast<std::int64_t>(cov.nfree)},
                       {"rows", static_cast<std::int64_t>(cov.data.rows())},
                       {"cols", static_cast<std::int64_t>(cov.data.cols())},
                       {"data", matrix_bytes(cov.data)}};
    } else if (const auto head = std::dynamic_pointer_cast<HeadPositionStream>(instance); head && name == "head_position") {
        HeadPositionStream::Published fit;
        const std::uint64_t version = head->latest(fit);
        const Eigen::MatrixXd transform = fit.dev_head_t;
        data = CBORMap{{"kind", "head_position"},
                       {"version", static_cast<std::int64_t>(version)},
                       {"dev_head_t", matrix_bytes(transform)},
                       {"errors", matrix_bytes(Eigen::Map<const Eigen::VectorXd>(fit.errors.data(), static_cast<Eigen::Index>(fit.errors.size())))},
                       {"gof", matrix_bytes(fit.gof)},
                       {"movement", fit.movement},
                       {"rotation", fit.rotation},
                       {"large_movement", fit.large_movement},
                       {"sample", static_cast<std::int64_t>(fit.end_sample)}};
    } else if (const auto mri = std::dynamic_pointer_cast<MRIReconstructionStream>(instance); mri && name == "image") {
        MRIImageFrame frame;
        const std::uint64_t version = mri->latest(frame);
        data = CBORMap{{"kind", "image"},
                       {"version", static_cast<std::int64_t>(version)},
                       {"frame", static_cast<std::int64_t>(frame.frame)},
                       {"lines", static_cast<std::int64_t>(frame.lines)},
                       {"complete", frame.complete},
                       {"rows", static_cast<std::int64_t>(frame.magnitude.rows())},
                       {"cols", static_cast<std::int64_t>(frame.magnitude.cols())},
                       {"data", matrix_bytes(frame.magnitude)},
                       {"real", matrix_bytes(frame.image.real())},
                       {"imag", matrix_bytes(frame.image.imag())}};
    } else if (const auto connectivity = std::dynamic_pointer_cast<ConnectivityStream>(instance); connectivity && name == "network") {
        ConnectivityStream::Published network;
        const std::uint64_t version = connectivity->latest(network);
        data = CBORMap{{"kind", "network"},
                       {"version", static_cast<std::int64_t>(version)},
                       {"trial", static_cast<std::int64_t>(network.trial)},
                       {"rows", static_cast<std::int64_t>(network.matrix.rows())},
                       {"cols", static_cast<std::int64_t>(network.matrix.cols())},
                       {"data", matrix_bytes(network.matrix)}};
    } else if (const auto estimate = std::dynamic_pointer_cast<SourceEstimateStream>(instance); estimate && (name == "estimate" || name == "evoked_estimate")) {
        SourceEstimateStream::Published values;
        const std::uint64_t version = estimate->latest(values, name);
        data = CBORMap{{"kind", "estimate"},
                       {"version", static_cast<std::int64_t>(version)},
                       {"sample", static_cast<std::int64_t>(values.sample)},
                       {"nave", static_cast<std::int64_t>(values.nave)},
                       {"time", values.time},
                       {"source", static_cast<std::int64_t>(values.source)},
                       {"rows", static_cast<std::int64_t>(values.values.size())},
                       {"cols", static_cast<std::int64_t>(1)},
                       {"data", matrix_bytes(values.values)}};
        if (values.course.size() > 0) {
            // An average's time courses: of the largest source at the time, and the largest value of every time
            data.insert("tmin", values.tmin);
            data.insert("sfreq", values.sfreq);
            data.insert("samples", static_cast<std::int64_t>(values.course.size()));
            data.insert("course", matrix_bytes(values.course));
            data.insert("largest", matrix_bytes(values.largest));
        }
    } else {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("'{}' of '{}' has no binary form; ask for the json encoding", name, node));
    }
    const CborByteArray bytes = CBORValue(data).to_cbor();
    return JSONObject{{"node", std::string(node)},
                      {"name", std::string(name)},
                      {"encoding", "cbor"},
                      {"bytes", static_cast<std::int64_t>(bytes.size())},
                      {"data", to_base64(bytes)}};
}

//=============================================================================================================

EngineExpected<std::vector<std::filesystem::path>> ScanSession::write_results(const std::filesystem::path& dir) const
{
    std::shared_ptr<CompiledGraph> graph;
    {
        const std::lock_guard lock(m_mutex);
        if (m_executor) {
            graph = m_executor->graph();
        }
    }
    std::vector<std::filesystem::path> files;
    if (!graph) {
        return files;
    }
    std::error_code error;
    std::filesystem::create_directories(dir, error);
    for (const std::string& id : graph->order()) {
        if (const auto evoked = graph->node_as<EvokedStream>(id)) {
            EvokedSet set;
            if (evoked->latest(set) == 0 || set.evoked.empty()) {
                continue;
            }
            const std::filesystem::path file = dir / std::format("{}-ave.fif", id);
            if (auto written = write_evokeds(file, set); !written) {
                return engine_error(EngineErrorCode::Failed, std::format("cannot write {}: {}", file.string(), written.error().what()));
            }
            files.push_back(file);
        } else if (const auto covariance = graph->node_as<CovarianceStream>(id)) {
            Covariance cov;
            if (covariance->latest(cov) == 0) {
                continue;
            }
            const std::filesystem::path file = dir / std::format("{}-cov.fif", id);
            if (auto written = write_cov(file, cov); !written) {
                return engine_error(EngineErrorCode::Failed, std::format("cannot write {}: {}", file.string(), written.error().what()));
            }
            files.push_back(file);
        }
    }
    return files;
}

//=============================================================================================================

void ScanSession::poll()
{
    const std::lock_guard lock(m_mutex);
    {
        const std::lock_guard digitizeLock(m_digitizeMutex);
        m_digitize->poll();
    }
    apply_digitization_locked();
    if (m_executor) {
        const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
        for (const ParameterCommit& commit : m_executor->retire_parameters()) {
            log("parameter", "info", std::format("{}/{} = {}", commit.node, commit.parameter, value_text(commit.value)),
                JSONObject{{"node", commit.node},
                           {"parameter", commit.parameter},
                           {"value", parameter_to_json(commit.value)},
                           {"restarted", commit.restarted}},
                static_cast<std::int64_t>(commit.sample));
        }
        for (const ExecutionEvent& event : m_executor->take_events()) {
            if (event.kind == ExecutionEventKind::ParameterCommitted) {
                continue;
            }
            const StringList& order = graph->order();
            const std::string node = event.node < order.size() ? order[event.node] : std::string("graph");
            log("alert", std::string(severity_of(event.kind)), std::format("{}: {}", node, to_string(event.kind)),
                JSONObject{{"event", to_string(event.kind)}, {"node", node}, {"block", static_cast<std::int64_t>(event.block)}, {"value", event.value}});
        }
        if (m_state.load() == kRunning) {
            read_source_events_locked();
        }
        const RunStats stats = m_executor->stats();
        if (stats.lost > m_reportedLost) {
            log("alert", "medium", std::format("{} samples lost by the sources", stats.lost - m_reportedLost),
                JSONObject{{"lost", static_cast<std::int64_t>(stats.lost)}}, static_cast<std::int64_t>(stats.next_sample));
            m_reportedLost = stats.lost;
        }
    }
    if (m_state.load() == kRunning && m_runEnded.load()) {
        finish_run_locked("the sources ended");
    }
    const std::shared_ptr<ControlServer> channel = control_server();
    const auto now = std::chrono::steady_clock::now();
    if (channel && now - m_lastPublished >= std::chrono::seconds(1)) {
        m_lastPublished = now;
        channel->publish("observe.status", status_locked());
    }
}

//=============================================================================================================

void ScanSession::publish_pipeline()
{
    m_registry.remove_prefix("pipeline/");
    if (m_executor) {
        if (auto added = add_node_parameters(m_registry, m_executor); !added) {
            log("session", "low", std::format("The node parameters are not published: {}", added.error().message));
        }
    }
}

//=============================================================================================================

std::string ScanSession::device_of_uri(std::string_view uri) const
{
    if (uri.empty()) {
        return {};
    }
    for (const auto& [name, slot] : m_devices) {
        if (slot.uri == uri || slot.setup_uri == uri) {
            return name;
        }
    }
    const std::string resolved = resolve_uri(std::string(uri));
    for (const auto& [name, slot] : m_devices) {
        if (slot.uri == resolved) {
            return name;
        }
    }
    return {};
}

//=============================================================================================================

std::string ScanSession::resolve_file(const std::string& path) const
{
    const std::filesystem::path file = path_from_utf8(path);
    if (file.is_absolute()) {
        return path;
    }
    std::vector<std::filesystem::path> candidates;
    if (!m_projectFile.empty()) {
        candidates.push_back(m_projectFile.parent_path() / file);
    }
    candidates.push_back(resource_path("data") / file);
    std::error_code error;
    for (const std::filesystem::path& candidate : candidates) {
        if (std::filesystem::exists(candidate, error)) {
            return std::filesystem::absolute(candidate, error).lexically_normal().generic_string();
        }
    }
    return path;
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::source_space(std::string_view node) const
{
    std::string file;
    {
        const std::lock_guard lock(m_mutex);
        if (!m_loaded) {
            return engine_error(EngineErrorCode::UnknownData, "no setup is loaded");
        }
        const PipelineNode* found = m_setup.graph.find_node(node);
        if (found == nullptr || found->op_type != "source_estimate_stream") {
            return engine_error(EngineErrorCode::UnknownData, std::format("'{}' is no source_estimate_stream of the setup", node));
        }
        file = found->attributes["forward"].to_std_string();
    }
    if (file.empty()) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("'{}' observes its forward solution; it has no forward file", node));
    }
    auto spaces = SourceSpaces::read(path_from_utf8(resolve_file(file)), false);
    if (!spaces) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("cannot read the source space of {}: {}", file, spaces.error().what()));
    }
    const auto bytes_of = [](const void* data, std::size_t size) {
        CborByteArray bytes(size);
        if (size > 0) {
            std::memcpy(bytes.data(), data, size);
        }
        return bytes;
    };
    CBORArray hemispheres;
    std::string subject;
    for (std::int32_t h = 0; h < spaces->size(); ++h) {
        const SourceSpace& space = (*spaces)[h];
        if (space.nuse <= 0 || space.rr.rows() == 0) {
            continue;
        }
        subject = space.subject;
        if (space.type == FIFFV_MNE_SPACE_VOLUME) {
            // A volume: the positions of its sources, in the order of the estimate
            std::vector<std::int32_t> sources = index_values<std::vector<std::int32_t>>(space.vertno);
            std::vector<float> points;
            points.reserve(sources.size() * 3);
            for (const std::int32_t vertex : sources) {
                for (int axis = 0; axis < 3; ++axis) {
                    points.push_back(space.rr(vertex, axis));
                }
            }
            hemispheres.append(CBORMap{{"hemi", std::int64_t{0}},
                                       {"volume", true},
                                       {"np", static_cast<std::int64_t>(space.rr.rows())},
                                       {"nuse", static_cast<std::int64_t>(sources.size())},
                                       {"vertices", bytes_of(sources.data(), sources.size() * sizeof(std::int32_t))},
                                       {"positions", bytes_of(points.data(), points.size() * sizeof(float))},
                                       {"triangles", CborByteArray()}});
            continue;
        }
        // The mesh of the used triangulation: the used vertices first, in the order of the estimate, then the vertices
        // its triangles reach that the forward solution left out (e.g. too close to the inner skull), so it has no holes
        std::vector<std::int32_t> vertices = index_values<std::vector<std::int32_t>>(space.vertno);
        std::vector<std::int32_t> index(static_cast<std::size_t>(space.rr.rows()), -1);
        for (std::size_t v = 0; v < vertices.size(); ++v) {
            index[static_cast<std::size_t>(vertices[v])] = static_cast<std::int32_t>(v);
        }
        std::vector<std::int32_t> triangles;
        triangles.reserve(static_cast<std::size_t>(space.use_itris.rows()) * 3);
        for (Eigen::Index t = 0; t < space.use_itris.rows(); ++t) {
            for (int corner = 0; corner < 3; ++corner) {
                const int vertex = space.use_itris(t, corner);
                if (vertex < 0 || vertex >= space.rr.rows()) {
                    return engine_error(EngineErrorCode::InvalidParameter, std::format("the source space of {} has a triangle outside its vertices", file));
                }
                std::int32_t& mapped = index[static_cast<std::size_t>(vertex)];
                if (mapped < 0) {
                    mapped = static_cast<std::int32_t>(vertices.size());
                    vertices.push_back(vertex);
                }
                triangles.push_back(mapped);
            }
        }
        std::vector<float> positions;
        positions.reserve(vertices.size() * 3);
        for (const std::int32_t vertex : vertices) {
            for (int axis = 0; axis < 3; ++axis) {
                positions.push_back(space.rr(vertex, axis));
            }
        }
        hemispheres.append(CBORMap{{"hemi", static_cast<std::int64_t>(space.id == FIFFV_MNE_SURF_RIGHT_HEMI ? 1 : 0)},
                                   {"np", static_cast<std::int64_t>(space.rr.rows())},
                                   {"nuse", static_cast<std::int64_t>(space.vertno.size())},
                                   {"vertices", bytes_of(vertices.data(), vertices.size() * sizeof(std::int32_t))},
                                   {"positions", bytes_of(positions.data(), positions.size() * sizeof(float))},
                                   {"triangles", bytes_of(triangles.data(), triangles.size() * sizeof(std::int32_t))}});
    }
    if (hemispheres.size() == 0) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("{} has no cortical source space", file));
    }
    const CborByteArray bytes = CBORValue(CBORMap{{"subject", subject}, {"hemispheres", hemispheres}}).to_cbor();
    return JSONObject{{"node", std::string(node)}, {"encoding", "cbor"}, {"bytes", static_cast<std::int64_t>(bytes.size())}, {"data", to_base64(bytes)}};
}

//=============================================================================================================

std::string ScanSession::resolve_uri(const std::string& uri) const
{
    auto parsed = DeviceURI::parse(uri);
    if (!parsed || parsed->scheme != "fiff" || parsed->target.empty() || std::filesystem::path(parsed->target).is_absolute()) {
        return uri;
    }
    std::vector<std::filesystem::path> candidates;
    if (!m_projectFile.empty()) {
        candidates.push_back(m_projectFile.parent_path() / parsed->target);
    }
    candidates.push_back(resource_path("data") / parsed->target);
    candidates.push_back(std::filesystem::path(parsed->target));
    std::error_code error;
    for (const std::filesystem::path& candidate : candidates) {
        if (std::filesystem::exists(candidate, error)) {
            parsed->target = std::filesystem::absolute(candidate, error).lexically_normal().generic_string();
            return parsed->toString();
        }
    }
    return uri;
}

//=============================================================================================================

EngineExpected<void> ScanSession::refuse_hardware(std::string_view uri, std::string_view what) const
{
    if (!m_options.agents_act_on_simulation) {
        return {};
    }
    const auto parsed = DeviceURI::parse(std::string(uri));
    if (parsed && std::ranges::find(kSimulatedSchemes, parsed->scheme) != kSimulatedSchemes.end()) {
        return {};
    }
    return engine_error(EngineErrorCode::Source, std::format("{}{} would open {}, which is no simulation", kSimulationOnly, what, uri));
}

//=============================================================================================================

EngineExpected<void> ScanSession::refuse_hardware(const EngineSetup& setup) const
{
    for (const SetupSource& source : setup.sources) {
        if (const std::string uri = source.attributes["uri"].to_std_string(); !uri.empty()) {
            if (auto refused = refuse_hardware(uri, std::format("the source '{}'", source.id)); !refused) {
                return refused;
            }
        }
    }
    // Outputs open devices by URI too (signal_output, trigger_output)
    for (const PipelineNode& node : setup.graph.nodes()) {
        if (const std::string uri = node.attributes["uri"].to_std_string(); !uri.empty()) {
            if (auto refused = refuse_hardware(uri, std::format("the node '{}'", node.id)); !refused) {
                return refused;
            }
        }
    }
    return {};
}

//=============================================================================================================

JSONObject ScanSession::estimate_peak(std::string_view node, const Eigen::VectorXd& values) const
{
    std::string file;
    {
        const std::lock_guard lock(m_mutex);
        if (const PipelineNode* found = m_setup.graph.find_node(node); found != nullptr) {
            file = found->attributes["forward"].to_std_string();
        }
    }
    // The subjects of the window's source view: SUBJECTS_DIR, else those of MNE-sample-data
    const char* variable = std::getenv("SUBJECTS_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
    const std::filesystem::path subjects = variable != nullptr && *variable != '\0' ? path_from_utf8(variable) : resource_path("data/MNE-sample-data/subjects");
    // A forward solution from an input port instead of a file leaves the estimate without its place on the cortex
    const std::optional<Expected<SourceSpaces>> spaces = file.empty() ? std::nullopt : std::optional(SourceSpaces::read(path_from_utf8(resolve_file(file)), false));
    return spaces && *spaces ? estimate_peak_json(values, **spaces, subjects) : JSONObject();
}

//=============================================================================================================

void ScanSession::update_instance()
{
    const std::shared_ptr<ControlServer> channel = control_server();
    if (!channel) {
        return;
    }
    m_instance.devices.clear();
    for (const auto& [name, slot] : m_devices) {
        m_instance.devices.push_back(name);
    }
    m_instance.setup = m_loaded ? m_setup.name : std::string();
    std::ignore = write_instance_file(m_instance);
}

//=============================================================================================================

EngineExpected<ApplicationInstance> ScanSession::open_control_channel(std::uint16_t port)
{
    const std::lock_guard lock(m_mutex);
    if (const std::shared_ptr<ControlServer> channel = control_server()) {
        return m_instance;
    }
    ControlServer::Options options;
    options.application = m_options.application;
    options.version = m_options.version;
    options.port = port;
    options.agents_may_act = m_options.agents_act_on_simulation;
    // The policy and the consent switch, and the grant the operator remembered for MNE Scan (D67): it covers what the
    // grant of a session does, but stimulation; hardware stays the operator's (simulation_only) until its own package
    const AgentGrant grant = read_agent_grant(user_settings_file(), policy_files(), m_options.application);
    options.refused = grant.refused;
    options.remembered = grant.remembered;
    auto started = ControlServer::start(m_registry, std::move(options));
    if (!started) {
        return std::unexpected(started.error());
    }
    std::shared_ptr<ControlServer> channel(std::move(*started));
    channel->set_remember_listener([this](bool always) {
        if (Expected<void> written = write_remembered_grant(user_settings_file(), m_options.application, always); !written) {
            log("client", "warning", std::format("the grant of agents cannot be remembered: {}", written.error().what()), JSONObject{});
        }
    });
    channel->set_change_listener([this](const ControlChange& change) {
        const std::string params = JSONDocument(change.params).to_json(JSONDocument::Compact);
        log("change", "info", std::format("{} '{}': {} {}", to_string(change.client.kind), change.client.name, change.method, params),
            JSONObject{{"client", change.client.to_json()}, {"method", change.method}, {"params", change.params}});
    });
    channel->set_client_listener([this](const ControlClientInfo& client, bool connected) {
        log("client", "info", std::format("{} '{}' {}", to_string(client.kind), client.name, connected ? "connected" : "disconnected"),
            JSONObject{{"client", client.to_json()}, {"connected", connected}});
    });
    m_instance = ApplicationInstance{};
    m_instance.application = m_options.application;
    m_instance.version = m_options.version;
    m_instance.pid = current_process_id();
    m_instance.host = channel->address();
    m_instance.port = channel->port();
    m_instance.token = channel->token();
    m_instance.started = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()), true);
    {
        const std::lock_guard listenerLock(m_listenerMutex);
        m_server = channel;
    }
    update_instance();
    if (m_instance.file.empty()) {
        {
            const std::lock_guard listenerLock(m_listenerMutex);
            m_server.reset();
        }
        channel->stop();
        return engine_error(EngineErrorCode::Failed, std::format("cannot write the instance file in {}", instances_dir().string()));
    }
    log("session", "info", std::format("Control channel open on {}:{}", m_instance.host, m_instance.port),
        JSONObject{{"port", static_cast<std::int64_t>(m_instance.port)}, {"file", m_instance.file.string()}});
    return m_instance;
}

//=============================================================================================================

void ScanSession::close_control_channel()
{
    std::shared_ptr<ControlServer> channel;
    {
        const std::lock_guard listenerLock(m_listenerMutex);
        channel = std::move(m_server);
        m_server.reset();
    }
    if (!channel) {
        return;
    }
    {
        const std::lock_guard lock(m_mutex);
        remove_instance_file(m_instance);
        m_instance.file.clear();
    }
    channel->stop();
}

//=============================================================================================================

std::shared_ptr<ControlServer> ScanSession::control_server() const
{
    const std::lock_guard lock(m_listenerMutex);
    return m_server;
}

//=============================================================================================================

bool ScanSession::finished() const noexcept
{
    return m_finished.load();
}

//=============================================================================================================

bool ScanSession::quit_requested() const noexcept
{
    return m_quit.load();
}

//=============================================================================================================

std::string ScanSession::run_error() const
{
    const std::lock_guard lock(m_runMutex);
    return m_runError;
}
