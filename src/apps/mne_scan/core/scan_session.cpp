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
#include "scan_alpha.h"
#include "scan_alpha_replay.h"
#include "scan_result_summary.h"
#include "scan_ubm_replay.h"
#include <digitize_commands.h>
#include <digitize_session.h>
#include <mne/acq/acq.h>
#include <mne/acq/fiff/acq_fiff.h>
#include <mne/acq/fiff/recording_session.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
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
#include <fstream>
#include <iterator>
#include <optional>
#include <stop_token>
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

/** Use the condition labels and pass band of this branch, not a filter on another branch of the setup. */
void describe_averages(EvokedSet& set, const PipelineNode* node, const EngineSetup& setup, const CompiledGraph& graph)
{
    if (!node) {
        return;
    }
    const JSONObject names = node->attributes["event_names"].to_object();
    for (Evoked& response : set.evoked) {
        const std::string label = names[response.comment].to_std_string();
        if (!label.empty()) {
            response.comment = label;
        }
    }
    while (node && node->inputs.size() == 1) {
        const std::string& source = node->inputs.front().source_node_id;
        node = setup.graph.find_node(source);
        const auto filter = graph.node_as<FilterStream>(source);
        if (!filter || !filter->settings().picks.empty()) {
            continue;
        }
        const auto& settings = filter->settings();
        if (settings.type == IIRFilter::HighPass || settings.type == IIRFilter::BandPass) {
            set.info.highpass = std::max(set.info.highpass, static_cast<float>(settings.l_freq));
        }
        if (settings.type == IIRFilter::LowPass || settings.type == IIRFilter::BandPass) {
            const auto cutoff = static_cast<float>(settings.h_freq);
            set.info.lowpass = set.info.lowpass > 0 ? std::min(set.info.lowpass, cutoff) : cutoff;
        }
    }
}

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

/** What to do about a device that does not open. */
constexpr std::string_view kOpenHint = "Check that the device is connected and switched on, or that the file of a replay exists; preset.list names the presets.";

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
        return std::unexpected(error_of(result.error(), hint));
    }
    return JSONValue(*result);
}

/** @return The outcome of device.open: a device that does not open is told what to check. */
CommandOutcome open_outcome(const EngineExpected<JSONObject>& result)
{
    return outcome_of(result, !result && result.error().code == EngineErrorCode::Source ? kOpenHint : std::string_view());
}

/** @return The outcome of recording.pause, resume or stop: a recording in another state is told what to do instead. */
CommandOutcome recording_outcome(const EngineExpected<JSONObject>& result)
{
    return outcome_of(result, !result && result.error().code != EngineErrorCode::Failed ? kRecordingHint : std::string_view());
}

/** @return The client a command runs for: its client of the control channel, or the operator of this process (the window of --window, a script, a test) outside a call of it. */
JSONObject caller_json()
{
    if (const std::optional<ControlCaller> caller = ControlServer::calling_client()) {
        JSONObject client = caller->client.to_json();
        client.remove("access");
        return client;
    }
    return JSONObject{{"kind", "operator"}, {"name", "this process"}};
}

/** @return Whether an agent on the control channel calls the command that runs now. */
bool called_by_agent()
{
    const std::optional<ControlCaller> caller = ControlServer::calling_client();
    return caller && caller->client.kind == ControlClientKind::Agent;
}

/** @return The schema of a positive number. */
JSONObject number_schema(std::string_view description)
{
    return JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}, {"description", description}};
}

/** What an agent does when a command needs a protocol the operator confirmed. */
constexpr std::string_view kProtocolHint = "propose the protocol with stimulation.propose (its target names what stimulates); the operator confirms it with "
                                           "limits in the window; stimulation.status shows it";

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

/** Keep the exact ring the graph reads: another device with the same URI can open after compilation. */
struct SessionStreamSource final : StreamSource
{
    SessionStreamSource(const SampleStream& stream, Settings settings)
    : StreamSource(stream, nullptr, settings)
    , m_stream(stream)
    {
    }

    const SampleStream m_stream;
};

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
    // The operator's recording folder (D67): --output, else the one the operator set before
    if (!m_options.output_dir.empty()) {
        std::error_code ignored;
        m_recordingFolder = std::filesystem::absolute(m_options.output_dir, ignored).lexically_normal();
    } else if (const std::optional<JSONValue> stored = read_setting(user_settings_file(), "mne_scan", "recording_folder"); stored && stored->is_string()) {
        m_recordingFolder = path_from_utf8(stored->to_std_string());
    }
    register_agent_commands();
    // The Digitize step (D59): the commands of MNE Digitize, each run under the lock of the digitization
    for (CommandEntry entry : digitize_commands(*m_digitize)) {
        if (entry.handler) {
            entry.handler = [this, handler = std::move(entry.handler)](const JSONObject& params) -> CommandOutcome {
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
    // The files agents write: below the recording folder, never over a file, each logged (D67)
    guard_agent_writes("setup.save", {"file"});
    guard_agent_writes("digitize.save", {"file"});
    guard_agent_writes("digitize.save_bids", {"root"});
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
    register_scan_alpha(m_nodes, m_runEnded);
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
                return std::shared_ptr<Node>(std::make_shared<SessionStreamSource>(**stream, settings));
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
        return [this, allowed = std::vector<int>(states)]() {
            return std::ranges::find(allowed, m_state.load()) != allowed.end();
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

    add(scan_alpha_replay_command());
    add(scan_ubm_replay_command());
    add({.id = "scan.status",
         .label = "Status",
         .group = "Acquisition",
         .description = "State of the session: setup, devices, run counters, recording and clients.",
         .kind = CommandKind::Status,
         .params = noParams,
         .result = result_schema("Session status including ubm: state, latest decision or null, reason and recovery when stale or failed, replay flag, sample-clock lookahead and block delay, and host timings in microseconds when attached."),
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
         .handler = [this](const JSONObject&) -> CommandOutcome {
             const std::lock_guard lock(m_mutex);
             if (const auto denied = start_guard_locked()) {
                 return std::unexpected(*denied);
             }
             if (auto prepared = prepare_start_locked(); !prepared) {
                 return std::unexpected(error_of(prepared.error()));
             }
             return outcome_of(run_locked());
         }});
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
    // The window's File › Open Project… (Ctrl+O) loads a setup; the window has no second entry for it
    add({.id = "setup.load",
         .label = "Load setup",
         .group = "Setup",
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
             if (called_by_agent()) {
                 // A recording an agent makes is started with recording.start, below the operator's folder
                 if (auto project = Project::read(path_from_utf8(params["file"].to_std_string()))) {
                     for (const EngineSetup& candidate : project->setups) {
                         if (!params["setup"].to_string().empty() && candidate.name != params["setup"].to_string()) {
                             continue;
                         }
                         for (const PipelineNode& node : candidate.graph.nodes()) {
                             if (node.op_type == "recording_output" && node.attributes["recording"].to_bool(false)) {
                                 return std::unexpected(CommandError{"records_from_start", std::format("the node '{}' of the setup '{}' records from the start into a file of its own", node.id, candidate.name),
                                                                     "agents record with recording.start, below the operator's recording folder; load a setup whose recording_output does not record from the start"});
                             }
                         }
                         if (params["setup"].to_string().empty()) {
                             break;
                         }
                     }
                 }
             }
             return outcome_of(load(params["file"].to_std_string(), params["setup"].to_string(), params["uri"].to_string()));
         }});
    add({.id = "setup.save",
         .label = "Save setup",
         .group = "Setup",
         .menu_path = "File/Save Project",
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
         .description = "List available acquisition presets with their URI templates, parameters, panels, default setups and layouts.",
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
                 return open_outcome(open_preset(params["preset"].to_string(), params["values"].to_object(JSONObject()), name));
             }
             if (!params.contains("uri")) {
                 return std::unexpected(CommandError{"invalid_params", "device.open needs a uri or a preset", "preset.list lists the presets."});
             }
             return open_outcome(open_device(name.empty() ? std::string("device") : name, params["uri"].to_std_string()));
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
             std::string name = params["name"].to_std_string();
             bool opened = false;
             {
                 const std::lock_guard lock(m_mutex);
                 if (name.empty()) {
                     name = m_devices.empty() ? std::string() : m_devices.begin()->first;
                 }
                 opened = m_devices.contains(name);
             }
             // The test current reaches the person: an agent measures with a protocol the operator confirmed for the device (D67)
             if (opened && called_by_agent()) {
                 const std::lock_guard lock(m_agentMutex);
                 if (m_stimulation.state() != ScanStimulation::State::Confirmed || m_stimulation.protocol().target != name) {
                     return std::unexpected(CommandError{"no_protocol", std::format("measuring the impedances of '{}' drives a test current through the electrodes, which needs a "
                                                                                    "stimulation protocol the operator confirmed for '{}'",
                                                                                    name, name),
                                                         std::string(kProtocolHint)});
                 }
             }
             const EngineExpected<JSONObject> measured = measure_impedances(name);
             if (measured) {
                 log("stimulus", "info", std::format("Impedance check of '{}': a test current through {} electrodes", name, (*measured)["electrodes"].to_array().size()),
                     JSONObject{{"target", name}, {"kind", "impedance"}, {"by", caller_json()}});
             }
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

    // The window's Recording › Record (Ctrl+R) starts, pauses and resumes it
    add({.id = "recording.start",
         .label = "Start recording",
         .group = "Recording",
         .description = "Records the graph output to FIFF or the source device inputs as a continuous BIDS session with shared events. If not running, arms the recorder before acquisition starts.",
         .kind = CommandKind::Instant,
         .params = object_schema(JSONObject{{"format", string_schema("fiff (graph output, default), bids (MEG/EEG FIFF, fNIRS SNIRF) or bids-brainvision (EEG BrainVision). Sessions are operator-only and cannot pause.")},
                                            {"subject", string_schema("BIDS subject label (default 01).")},
                                            {"session", string_schema("BIDS session label (default 01).")},
                                            {"task", string_schema("BIDS task label (default recording).")},
                                            {"file", string_schema("FIFF file or new dataset directory, relative to the recording folder; empty for a new <setup>_<time>_raw.fif. An agent writes "
                                                                   "only below the operator's recording folder and never over an existing file.")},
                                            {"duration_s", number_schema("How long it will record, s: the disk must hold it at the recording's data rate with a margin; "
                                                                         "600 if not stated.")}}),
         .result = result_schema("The recording status (RecordingStatus) with \"disk\" (recording.disk for the duration) and \"chosen\" (the session chose the "
                                 "file's name)."),
         .when = "ready|running|stopped",
         .enabled = state_is({kReady, kRunning, kStopped}),
         .effects = EffectAcquire | EffectRecord | EffectWriteFile,
         .examples = {JSONObject{{"file", "sub-01_task-auditory_raw.fif"}, {"duration_s", 300}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             const double duration = params["duration_s"].to_double(0.0);
             std::string file = params["file"].to_std_string();
             const bool agent = called_by_agent();
             if (agent) {
                 if (params["format"].to_string("fiff") != "fiff") {
                     return std::unexpected(CommandError{"operator_only", "a BIDS session records additional device streams and sidecars", "ask the operator to start the session"});
                 }
                 // An agent writes below the operator's recording folder only, never over a file, and only what the disk holds
                 if (!file.empty()) {
                     auto checked = agent_path(path_from_utf8(file), false);
                     if (!checked) {
                         return std::unexpected(checked.error());
                     }
                     if (std::error_code ignored; std::filesystem::exists(scan_digitization_file(*checked), ignored)) {
                         return std::unexpected(CommandError{"file_exists", std::format("{} exists beside it; a recording saves its digitization there and agents never overwrite a file", utf8_from_path(scan_digitization_file(*checked))),
                                                             "choose another name, or leave the file out and the session chooses a new one"});
                     }
                     file = utf8_from_path(*checked);
                 } else if (recording_folder().empty()) {
                     return std::unexpected(agent_path({}, false).error());
                 }
                 const JSONObject disk = disk_status(duration > 0.0 ? duration : kScanDefaultRecordingSeconds);
                 const ScanDiskBudget budget = scan_disk_budget(disk["free_bytes"].is_number() ? std::optional<std::uint64_t>(static_cast<std::uint64_t>(disk["free_bytes"].to_integer(0)))
                                                                                               : std::nullopt,
                                                                disk["rate_bytes_per_s"].to_double(0.0));
                 if (std::optional<CommandError> full = scan_check_disk(budget, duration > 0.0 ? duration : kScanDefaultRecordingSeconds)) {
                     return std::unexpected(*full);
                 }
             }
             const std::lock_guard sessionLock(m_mutex);
             if (m_state.load() != kRunning) {
                 if (const auto denied = start_guard_locked()) {
                     return std::unexpected(*denied);
                 }
             }
             const EngineExpected<JSONObject> started = start_recording_locked(file, duration, params);
             m_publishSoon.store(true);
             if (started && agent) {
                 const JSONObject by = caller_json();
                 const JSONObject& result = *started;
                 const std::string recorded(result["file"].to_string());
                 {
                     const std::lock_guard lock(m_agentMutex);
                     m_agentRecording = AgentRecording{.by = by, .file = recorded, .started = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()), true)};
                     m_agentFiles.push_back(path_from_utf8(recorded));
                 }
                 log("file", "info", std::format("Agent '{}' records {}", by["name"].to_string(), recorded), JSONObject{{"by", by}, {"file", recorded}, {"kind", "recording"}, {"state", "open"}});
                 if (const std::string dig(result["digitization"]["file"].to_string()); !dig.empty()) {
                     log_file(by, path_from_utf8(dig), "digitization");
                 }
             }
             return outcome_of(started);
         }});
    add({.id = "recording.pause",
         .label = "Pause recording",
         .group = "Recording",
         .description = "Replaces paused input with zeros marked BAD_ACQ_SKIP, retaining the sample timeline and both pause boundaries.",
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
    m_resultFiles.clear();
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

std::optional<CommandError> ScanSession::start_guard_locked() const
{
    // Both scan.start and recording.start can start a setup that drives stimulation outputs (D67).
    if (called_by_agent() && stimulates_locked()) {
        const std::lock_guard lock(m_agentMutex);
        if (m_stimulation.state() != ScanStimulation::State::Running || m_stimulation.protocol().target != "setup") {
            return CommandError{"no_protocol", "the setup drives stimulation outputs, which stimulate while it runs; an agent starts it within the run of a protocol the operator confirmed",
                                std::format("{}, then stimulation.start with the target \"setup\" and scan.start within its duration", kProtocolHint)};
        }
    }
    return std::nullopt;
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::start()
{
    const std::lock_guard lock(m_mutex);
    if (auto prepared = prepare_start_locked(); !prepared) {
        return std::unexpected(prepared.error());
    }
    return run_locked();
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::start_with_ubm(std::string_view source, std::vector<ScanUBMStream::Channel> channels, int stride,
                                                       std::string_view probeJson, ScanUBMStream::Encoder encoder)
{
    const std::lock_guard lock(m_mutex);
    if (auto prepared = prepare_start_locked(); !prepared) {
        return std::unexpected(prepared.error());
    }
    if (!m_compiled->graph->person_outputs().empty()) {
        return engine_error(EngineErrorCode::InvalidParameter, "UBM observation requires a setup without participant outputs");
    }
    const auto input = m_compiled->graph->node_as<SessionStreamSource>(source);
    if (!input) {
        return engine_error(EngineErrorCode::UnknownData, std::format("no session-owned stream_source named '{}'", source));
    }
    // Attach after prepare_start_locked() reopens devices, but before run_locked() starts the writers.
    auto observer = ScanUBMStream::attach(input->m_stream, std::move(channels), stride, probeJson, std::move(encoder));
    if (!observer) {
        return engine_error(EngineErrorCode::InvalidParameter, observer.error().what());
    }
    return run_locked(std::move(*observer));
}

//=============================================================================================================

std::optional<ScanUBMStream::Report> ScanSession::ubm_report() const
{
    const std::lock_guard lock(m_mutex);
    return ubm_report_locked();
}

//=============================================================================================================

std::optional<ScanUBMStream::Report> ScanSession::ubm_report_locked() const
{
    if (!m_ubm || m_runEnded.load()) {
        return std::nullopt;
    }
    return m_ubm->report();
}

//=============================================================================================================

EngineExpected<void> ScanSession::prepare_start_locked()
{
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
    return {};
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::run_locked(std::unique_ptr<ScanUBMStream> observer)
{
    // Readers of the source streams' events attach before the devices start, so they see the first events
    open_source_events_locked();
    for (auto& [name, slot] : m_devices) {
        if (slot.started || slot.device->state() == DeviceState::Running) {
            continue;
        }
        if (const StreamError error = slot.device->start(); !error.ok()) {
            log("device", "high", std::format("Device '{}' does not start: {}", name, error.text()), JSONObject{{"name", name}});
            m_sourceEvents.clear();
            for (auto& entry : m_devices) {
                if (entry.second.started) {
                    std::ignore = entry.second.device->stop();
                    entry.second.started = false;
                }
            }
            m_state.store(kStopped);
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
    m_ubm = std::move(observer);
    m_runEnded.store(false);
    m_finished.store(false);
    m_state.store(kRunning);
    m_startedAt = std::chrono::steady_clock::now();
    const std::shared_ptr<BlockExecutor> executor = m_executor;
    const RunOptions options = m_compiled->run_options;
    m_runThread = std::jthread([this, executor, options](std::stop_token token) {
        const auto ran = executor->run(options, std::move(token));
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
    // The operator can stop immediately, before the worker has entered the executor.
    m_runThread.request_stop();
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
        if (finished) {
            note_recording_closed(*finished);
        }
    }
    m_sourceEvents.clear();
    for (auto& [name, slot] : m_devices) {
        if (slot.started) {
            std::ignore = slot.device->stop();
            slot.started = false;
        }
    }
    m_ubm.reset();
    if (!m_options.output_dir.empty()) {
        if (auto written = write_results_locked(); !written) {
            const std::lock_guard runLock(m_runMutex);
            if (!m_runError.empty()) {
                m_runError += "; ";
            }
            m_runError += written.error().message;
        }
    }
    const std::string error = run_error();
    const RunStats stats = m_executor ? m_executor->stats() : RunStats{};
    log("session", error.empty() ? "info" : "high", error.empty() ? std::format("Acquisition ended: {}", why) : std::format("Acquisition failed: {}", error),
        JSONObject{{"blocks", static_cast<std::int64_t>(stats.blocks)}, {"samples", static_cast<std::int64_t>(stats.samples)}},
        static_cast<std::int64_t>(stats.next_sample));
    // Readers of state() and finished() can inspect the stop reason without taking the session lock.
    m_state.store(kStopped);
    m_finished.store(true);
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

EngineExpected<JSONObject> ScanSession::start_recording(const std::string& file, double duration_s, const JSONObject& options)
{
    const std::lock_guard lock(m_mutex);
    return start_recording_locked(file, duration_s, options);
}

//=============================================================================================================

EngineExpected<JSONObject> ScanSession::start_recording_locked(const std::string& file, double duration_s, const JSONObject& options)
{
    const bool startRun = m_state.load() != kRunning;
    if (startRun) {
        if (auto prepared = prepare_start_locked(); !prepared) {
            return std::unexpected(prepared.error());
        }
    }
    const std::shared_ptr<RecordingOutput> active = recorder();
    if (!active) {
        return engine_error(EngineErrorCode::NotReady, "the setup has no recording_output node");
    }
    const std::string format(options["format"].to_string("fiff"));
    const bool bids = format == "bids" || format == "bids-brainvision";
    if (!bids && format != "fiff") {
        return engine_error(EngineErrorCode::InvalidParameter, "recording format must be fiff, bids or bids-brainvision");
    }
    std::filesystem::path path = path_from_utf8(file);
    const bool chosen = path.empty();
    if (chosen) {
        path = default_recording_file_locked();
        if (bids) {
            path.replace_extension(".bids");
        }
    }
    if (path.is_relative()) {
        const std::filesystem::path folder = recording_folder();
        path = (!folder.empty() ? folder : (m_options.output_dir.empty() ? std::filesystem::current_path() : m_options.output_dir)) / path;
    }
    if (chosen) {
        // A name the session chooses never replaces a file
        path = scan_unused_file(path);
    }
    std::vector<SampleStream> inputs;
    RecordingSessionOptions sessionOptions;
    double rate = recording_rate_locked();
    if (bids) {
        std::error_code error;
        if (std::filesystem::exists(path, error) || error) {
            return engine_error(EngineErrorCode::InvalidParameter, "choose a new BIDS dataset folder");
        }
        sessionOptions.eeg = format == "bids-brainvision" ? SessionEegFormat::BrainVision : SessionEegFormat::FIFF;
        sessionOptions.datasetName = m_setup.name;
        double deviceRate = 0.0;
        std::vector<std::string> used;
        for (const auto& source : m_setup.sources) {
            if (source.type != "stream_source") {
                continue;
            }
            const auto& attributes = source.attributes;
            const auto name = attributes.contains("device") ? attributes["device"].to_std_string() : device_of_uri(attributes["uri"].to_std_string());
            const auto found = m_devices.find(name);
            if (found == m_devices.end() || std::ranges::find(used, name) != used.end()) {
                continue;
            }
            used.push_back(name);
            const auto& device = found->second.device;
            for (const auto& stream : device->streams()) {
                const auto info = stream.info();
                if (stream.direction() == StreamDirection::Input && info) {
                    inputs.push_back(stream);
                    sessionOptions.devices.push_back(device->description());
                    deviceRate += info->sfreq * static_cast<double>(info->channelCount()) * sizeof(double);
                }
            }
        }
        if (inputs.empty()) {
            return engine_error(EngineErrorCode::NotReady, "a BIDS session needs a setup with a live device source");
        }
        rate = std::max(rate, deviceRate);
    }
    // The disk holds the stated duration with a margin, or the operator is warned (agents are refused before, D67)
    const double duration = duration_s > 0.0 ? duration_s : kScanDefaultRecordingSeconds;
    const ScanDiskBudget budget = scan_disk_budget(free_space(path.parent_path()), rate);
    const std::optional<CommandError> tight = scan_check_disk(budget, duration);
    if (tight) {
        log("alert", "medium", std::format("Too little disk for the recording: {}", tight->message), budget.to_json());
    }
    {
        const std::lock_guard agentLock(m_agentMutex);
        m_diskWarned = false;
    }
    apply_digitization_locked();
    RecordingHeadInfo head;
    const JSONObject digitization = recording_head_locked(path, active, head);
    sessionOptions.dig = head.dig;
    sessionOptions.devHeadT = head.dev_head_t;
    const auto started = bids ? active->start_session(inputs, BIDSPath(path, std::string(options["subject"].to_string("01")), std::string(options["session"].to_string("01")), std::string(options["task"].to_string("recording"))), sessionOptions)
                              : active->start(utf8_from_path(path), head);
    if (!started) {
        return std::unexpected(started.error());
    }
    if (startRun) {
        if (auto running = run_locked(); !running) {
            std::ignore = active->stop();
            if (called_by_agent()) {
                const JSONObject by = caller_json();
                log_file(by, path, "recording");
                if (const auto dig = digitization["file"].to_std_string(); !dig.empty()) {
                    log_file(by, path_from_utf8(dig), "digitization");
                }
            }
            return std::unexpected(running.error());
        }
    }
    JSONObject status = active->status().to_json();
    status.insert("digitization", digitization);
    JSONObject disk = budget.to_json();
    disk.insert("duration_s", duration);
    disk.insert("needed_bytes", static_cast<std::int64_t>(scan_bytes_needed(budget, duration)));
    disk.insert("fits", !tight.has_value());
    status.insert("disk", disk);
    status.insert("chosen", chosen);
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
    JSONObject result = finished->to_json();
    // An agent's recording: the files as the session's protocol has them, with size and hash
    if (const JSONArray logged = note_recording_closed(*finished); !logged.empty()) {
        result.insert("logged", logged);
    }
    m_publishSoon.store(true);
    return result;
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
    JSONObject data{{"code", code}};
    if (called_by_agent()) {
        data.insert("client", caller_json());
    }
    const std::uint64_t sequence = m_events.append(
        ScanEvent{.sequence = 0, .time = {}, .kind = "marker", .severity = "info", .text = label, .sample = sample, .data = std::move(data)});
    const std::vector<ScanEvent> appended = m_events.since(sequence - 1, 1);
    return appended.empty() ? JSONObject{{"sequence", static_cast<std::int64_t>(sequence)}} : appended.front().to_json();
}

//=============================================================================================================

void ScanSession::annotate(const ScanEvent& event)
{
    if (event.kind != "marker" && event.kind != "change" && event.kind != "trigger" && event.kind != "stimulus") {
        return;
    }
    if (event.kind == "change") {
        // Keep the full client audit trail in the event log. The marker itself is the file annotation.
        const auto method = event.data["method"].to_string();
        const auto command = event.data["params"]["command"].to_string();
        if (method == "marker.add" || (method == "ui.invoke" && (command == "marker.add" || command.starts_with("marker.add.")))) {
            return;
        }
    }
    const std::shared_ptr<RecordingOutput> active = recorder();
    if (!active) {
        return;
    }
    const RecordingStatus status = active->status();
    if (status.state == RecordingOutputState::Idle) {
        return;
    }
    if (event.kind == "trigger") {
        if (status.session) {
            return; // RecordingSession already takes triggers from the device and aligns them across modalities.
        }
        // A trigger of a stream without a stimulus channel at its sample, a task block with its length
        if (event.sample >= 0) {
            std::ignore = active->annotate(std::string(event.data["label"].to_string()), static_cast<std::uint64_t>(event.sample),
                                           static_cast<std::uint64_t>(std::max<std::int64_t>(0, event.data["duration_samples"].to_integer(0))));
        }
        return;
    }
    std::string text = event.kind == "marker" && event.data["code"].to_integer(0) != 0
        ? std::format("{} ({})", event.text, event.data["code"].to_integer(0))
        : event.text;
    if (event.kind == "marker" && event.data["client"]["kind"].to_string() == "agent") {
        text += std::format(" [agent '{}': marker.add]", event.data["client"]["name"].to_string());
    }
    // A BIDS session stamps the marker on its event stream, which can run at a different rate from the graph.
    if (event.kind == "marker" && event.sample >= 0 && !status.session) {
        std::ignore = active->annotate(text, static_cast<std::uint64_t>(event.sample));
    } else {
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

JSONObject mne::scan_ubm_status_json(const ScanUBMStream::Report& report)
{
    JSONArray conditions;
    for (const int id : report.conditionIds) {
        conditions.append(id);
    }
    JSONObject result{{"replay", report.replay},
                      {"sfreq_hz", ScanUBMWindow::modelRate},
                      {"lookahead_samples", report.lookaheadSamples},
                      {"lookahead_s", report.lookahead.count()},
                      {"condition_ids", std::move(conditions)},
                      {"discontinuities", static_cast<std::int64_t>(report.discontinuities)},
                      {"reported_lost_samples", static_cast<std::int64_t>(report.reportedLostSamples)},
                      {"dropped", static_cast<std::int64_t>(report.dropped)},
                      {"failed", static_cast<std::int64_t>(report.failed)},
                      {"host", JSONObject{{"queue_wait", timing_json(report.queueWait)}, {"compute", timing_json(report.compute)}, {"from_ready", timing_json(report.fromReady)}}}};
    if (!report.latest) {
        result["state"] = report.stale ? "stale" : (report.failed ? "failed" : "waiting");
        result["latest"] = nullptr;
        using Issue = ScanUBMStream::Report::Issue;
        switch (report.issue) {
            case Issue::Discontinuity:
                result["reason"] = "discontinuity";
                result["recovery"] = "Check the input stream. Scan needs eight continuous seconds of held-out samples after a reset.";
                break;
            case Issue::QueueFull:
                result["reason"] = "queue_full";
                result["recovery"] = "Wait for a fresh decision. If drops continue, increase the stride between windows or reduce inference load.";
                break;
            case Issue::ReaderOverrun:
                result["reason"] = "reader_overrun";
                result["recovery"] = "The input buffer overwrote unread samples. Check acquisition load and wait for a complete new window.";
                break;
            case Issue::MetadataChanged:
                result["reason"] = "metadata_changed";
                result["recovery"] = "Stop the session and verify channel order, units and calibration against the new stream before restarting.";
                break;
            case Issue::EncoderFailed:
                result["reason"] = "encoder_failed";
                result["recovery"] = "Check the encoder and inference backend. Scan will retry on the next window.";
                break;
            case Issue::InvalidTokens:
                result["reason"] = "invalid_tokens";
                result["recovery"] = "Verify the encoder output shape and finite token values for the selected channels.";
                break;
            case Issue::ProbeRejected:
                result["reason"] = "probe_rejected";
                result["recovery"] = "Check the frozen probe against the encoder identity and feature dimensions.";
                break;
            case Issue::None:
                break;
        }
        return result;
    }
    const auto& decision = *report.latest;
    JSONArray scores;
    for (const double value : decision.scores) {
        scores.append(value);
    }
    result["state"] = "available";
    result["latest"] = JSONObject{{"begin_sample", decision.window.begin},
                                  {"anchor_sample", decision.window.sample},
                                  {"end_sample", decision.window.end},
                                  {"block_end_sample", decision.blockEnd},
                                  {"block_delay_samples", decision.blockDelaySamples()},
                                  {"predicted", decision.predicted},
                                  {"scores", std::move(scores)}};
    return result;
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
    json["result_files"] = JSONArray::from_string_list(m_resultFiles);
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
    json["agents"] = agents_status_locked();
    json["agents_may_act"] = channel ? channel->agents_may_act() : false;
    json["agent_grant"] = channel ? JSONValue(channel->agent_grant().to_json()) : JSONValue(nullptr);
    const std::vector<ScanEvent> alerts = m_events.since(0, 0, "alert");
    json["alerts"] = static_cast<std::int64_t>(alerts.size());
    json["last_alert"] = alerts.empty() ? JSONObject() : alerts.back().to_json();
    json["last_event"] = static_cast<std::int64_t>(m_events.last());
    const auto report = ubm_report_locked();
    json["ubm"] = report ? scan_ubm_status_json(*report) : JSONObject{{"state", "inactive"}, {"latest", nullptr}};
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
                       {"movement_threshold_mm", fit.movement_threshold_mm},
                       {"rotation_threshold_deg", fit.rotation_threshold_deg},
                       {"completed_fits", static_cast<std::int64_t>(head->completed_fits())},
                       {"skipped_fits", static_cast<std::int64_t>(head->skipped_fits())},
                       {"sample", static_cast<std::int64_t>(fit.end_sample)}};
    } else if (const auto mri = std::dynamic_pointer_cast<MRIReconstructionStream>(instance); mri && name == "image") {
        MRIImageFrame frame;
        const std::uint64_t version = mri->latest(frame);
        // The wire format keeps three separate column-major planes of doubles.
        CborByteArray magnitude(frame.magnitude.size() * sizeof(double));
        CborByteArray real(frame.image.size() * sizeof(double));
        CborByteArray imag(frame.image.size() * sizeof(double));
        if (!magnitude.empty()) {
            std::memcpy(magnitude.data(), frame.magnitude.data_handle(), magnitude.size());
        }
        for (std::size_t i = 0; i < frame.image.size(); ++i) {
            const auto pixel = frame.image.data_handle()[i];
            const double re = pixel.real();
            const double im = pixel.imag();
            std::memcpy(real.data() + i * sizeof(double), &re, sizeof(double));
            std::memcpy(imag.data() + i * sizeof(double), &im, sizeof(double));
        }
        data = CBORMap{{"kind", "image"},
                       {"version", static_cast<std::int64_t>(version)},
                       {"frame", static_cast<std::int64_t>(frame.frame)},
                       {"lines", static_cast<std::int64_t>(frame.lines)},
                       {"complete", frame.complete},
                       {"rows", static_cast<std::int64_t>(frame.magnitude.extent(0))},
                       {"cols", static_cast<std::int64_t>(frame.magnitude.extent(1))},
                       {"data", std::move(magnitude)},
                       {"real", std::move(real)},
                       {"imag", std::move(imag)}};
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

EngineExpected<void> ScanSession::write_results_locked()
{
    const auto component = [](std::string text) {
        for (char& c : text) {
            if (static_cast<unsigned char>(c) < 32 || std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos) {
                c = '_';
            }
        }
        return text;
    };
    std::string stamp = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()), true);
    std::erase(stamp, ':');
    std::erase(stamp, '-');
    const std::string prefix = std::format("{}_{}", component(m_setup.name), stamp);
    const auto save = [&](const std::string& id, std::string_view suffix, const auto& write) -> EngineExpected<void> {
        std::error_code error;
        std::filesystem::create_directories(m_options.output_dir, error);
        if (error) {
            return engine_error(EngineErrorCode::Failed, std::format("cannot create {}: {}", utf8_from_path(m_options.output_dir), error.message()));
        }
        // Reserve the name before the FIFF writer opens it, including when two services finish in the same millisecond.
        for (int attempt = 0;; ++attempt) {
            const std::string extra = attempt == 0 ? std::string() : std::format("_{}", attempt);
            const auto file = m_options.output_dir / path_from_utf8(std::format("{}{}_{}{}", prefix, extra, component(id), suffix));
            if (!std::ofstream(file, std::ios::out | std::ios::noreplace)) {
                if (std::filesystem::exists(file, error)) {
                    continue;
                }
                return engine_error(EngineErrorCode::Failed, std::format("cannot create {}", utf8_from_path(file)));
            }
            if (auto written = write(file); !written) {
                std::filesystem::remove(file, error);
                return engine_error(EngineErrorCode::Failed, std::format("cannot write {}: {}", utf8_from_path(file), written.error().what()));
            }
            m_resultFiles.push_back(utf8_from_path(file));
            return {};
        }
    };
    const auto graph = m_executor->graph();
    for (const std::string& id : graph->order()) {
        if (const auto evoked = graph->node_as<EvokedStream>(id)) {
            EvokedSet set;
            if (evoked->latest(set) == 0 || set.evoked.empty()) {
                continue;
            }
            describe_averages(set, m_setup.graph.find_node(id), m_setup, *graph);
            if (auto saved = save(id, "-ave.fif", [&](const auto& file) { return write_evokeds(file, set); }); !saved) {
                return saved;
            }
        } else if (const auto covariance = graph->node_as<CovarianceStream>(id)) {
            Covariance cov;
            if (covariance->latest(cov) == 0) {
                continue;
            }
            if (auto saved = save(id, "-cov.fif", [&](const auto& file) { return write_cov(file, cov); }); !saved) {
                return saved;
            }
        }
    }
    return {};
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
            if (m_ubm && !m_runEnded.load()) {
                // One bounded read per control tick. Other read errors already invalidate the context.
                const auto read = m_ubm->poll();
                if (!read && read.error().code() == StreamErrorCode::EndOfStream) {
                    m_ubm.reset();
                }
            }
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
    deliver_stimuli_locked();
    check_disk_locked();
    const std::shared_ptr<ControlServer> channel = control_server();
    const auto now = std::chrono::steady_clock::now();
    if (channel && (now - m_lastPublished >= std::chrono::seconds(1) || m_publishSoon.exchange(false))) {
        m_lastPublished = now;
        channel->publish("observe.status", status_locked());
    }
}

//=============================================================================================================

void ScanSession::publish_pipeline()
{
    m_registry.remove_prefix("pipeline/");
    if (!m_executor) {
        return;
    }
    if (auto added = add_node_parameters(m_registry, m_executor); !added) {
        log("session", "low", std::format("The node parameters are not published: {}", added.error().message));
    }
    // The parameters of a stimulation output stimulate (D67), and a recording output records into a file of its own:
    // agents change neither, they stimulate with a confirmed protocol and record with recording.start
    const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
    for (const std::string& id : graph->order()) {
        const std::shared_ptr<Node> node = graph->node(id);
        const bool stimulation = node && node->spec().person_output == PersonOutput::Stimulation;
        const bool recording = graph->node_as<RecordingOutput>(id) != nullptr;
        if (!stimulation && !recording) {
            continue;
        }
        for (CommandEntry entry : m_registry.list(std::format("pipeline/{}/", id))) {
            if ((entry.effects & ~static_cast<std::uint32_t>(EffectObserve)) == 0U || !entry.handler) {
                continue;
            }
            entry.effects |= stimulation ? static_cast<std::uint32_t>(EffectStimulate) : static_cast<std::uint32_t>(EffectRecord | EffectWriteFile);
            entry.handler = [stimulation, id, handler = std::move(entry.handler)](const JSONObject& params) -> CommandOutcome {
                if (called_by_agent() && params.contains("value")) {
                    return std::unexpected(stimulation ? CommandError{"stimulation_output", std::format("'{}' is a stimulation output: its parameters set what reaches the person", id),
                                                                      std::string(kProtocolHint)}
                                                       : CommandError{"recording_output", std::format("'{}' records into a file of its own", id),
                                                                      "agents record with recording.start, below the operator's recording folder"});
                }
                return handler(params);
            };
            std::ignore = m_registry.add(std::move(entry), true);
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
    const auto read = source_spaces_of(path_from_utf8(resolve_file(file)));
    if (!read) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("cannot read the source space of {}: {}", file, read.error().what()));
    }
    const SourceSpaces* spaces = read->get();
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
    if (file.empty()) {
        return {};
    }
    const auto spaces = source_spaces_of(path_from_utf8(resolve_file(file)));
    return spaces ? estimate_peak_json(values, **spaces, subjects) : JSONObject();
}

//=============================================================================================================

Expected<std::shared_ptr<const SourceSpaces>> ScanSession::source_spaces_of(const std::filesystem::path& file) const
{
    // Read once per file and modification time: the peak of every estimate an agent reads and the source view of the
    // window need the source spaces of the same forward solution again and again
    std::error_code error;
    const std::filesystem::file_time_type modified = std::filesystem::last_write_time(file, error);
    if (!error) {
        const std::lock_guard lock(m_sourceSpacesMutex);
        if (const auto cached = m_sourceSpaces.find(file); cached != m_sourceSpaces.end() && cached->second.modified == modified) {
            return cached->second.spaces;
        }
    }
    auto read = SourceSpaces::read(file, false);
    if (!read) {
        return std::unexpected(read.error());
    }
    auto spaces = std::make_shared<const SourceSpaces>(std::move(*read));
    if (!error) {
        const std::lock_guard lock(m_sourceSpacesMutex);
        m_sourceSpaces.insert_or_assign(file, ReadSourceSpaces{.modified = modified, .spaces = spaces});
    }
    return spaces;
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
    options.agents_may_act = m_options.agents_act;
    // The policy and the consent switch, and the grant the operator remembered for MNE Scan (D67): it covers what the
    // grant of a session does, but stimulation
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

AgentGrant ScanSession::agent_grant() const
{
    if (const std::shared_ptr<ControlServer> channel = control_server()) {
        return channel->agent_grant();
    }
    AgentGrant grant = read_agent_grant(user_settings_file(), policy_files(), m_options.application);
    grant.session = m_options.agents_act ? SessionGrant::Granted : SessionGrant::None;
    return grant;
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

//=============================================================================================================
// Agents: recording and stimulation (D67)
//=============================================================================================================

void ScanSession::register_agent_commands()
{
    const auto add = [this](CommandEntry entry) {
        entry.source = "application";
        const std::string id = entry.id;
        if (auto added = m_registry.add(std::move(entry)); !added) {
            log("session", "high", std::format("Command {} not registered: {}", id, added.error().message));
        }
    };
    add({.id = "recording.disk",
         .label = "Disk of the recording",
         .group = "Recording",
         .description = "The operator's recording folder, whether agents may record now, and the disk: free space, the recording's data rate, the reserve a "
                        "recording leaves free and the time left; with a duration whether it fits.",
         .kind = CommandKind::Status,
         .params = object_schema(JSONObject{{"duration_s", number_schema("A duration to check, s; the running recording's or 600 if not given.")}}),
         .result = result_schema("{\"folder\", \"may_record\", \"why_not\", \"free_bytes\", \"rate_bytes_per_s\", \"reserve_bytes\", \"seconds_left\", \"state\", "
                                 "\"duration_s\", \"needed_bytes\", \"fits\"}."),
         .examples = {JSONObject{}, JSONObject{{"duration_s", 600}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             JSONObject disk = disk_status(params["duration_s"].to_double(0.0));
             const JSONObject agents = agents_status();
             disk.insert("may_record", agents["may_record"]);
             disk.insert("why_not", agents["why_not"]);
             return JSONValue(disk);
         }});
    add({.id = "recording.folder.set",
         .label = "Set recording folder",
         .group = "Recording",
         .description = "The operator's recording folder, below which agents record and write files; kept in the settings. Only the operator sets it, never an agent.",
         .kind = CommandKind::Command,
         .params = object_schema(JSONObject{{"folder", string_schema("An absolute folder; created if missing.")}}, {"folder"}),
         .result = result_schema("{\"folder\"}."),
         .effects = EffectConfigure | EffectConsent,
         .examples = {JSONObject{{"folder", "/data/recordings"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             const EngineExpected<std::filesystem::path> set = set_recording_folder(path_from_utf8(params["folder"].to_std_string()));
             if (!set) {
                 return std::unexpected(error_of(set.error(), "Name an absolute folder the service may create and write to."));
             }
             return JSONValue(JSONObject{{"folder", utf8_from_path(*set)}});
         }});

    add({.id = "stimulation.status",
         .label = "Stimulation",
         .group = "Stimulation",
         .description = "The stimulation protocol: proposed, confirmed with the operator's limits (maximum rate, total duration and intensity) or running, "
                        "with the time used and left.",
         .kind = CommandKind::Status,
         .params = object_schema(JSONObject()),
         .result = result_schema("ScanStimulation::to_json(): {\"state\", \"protocol\", \"proposed_by\", \"limits\", \"confirmed_by\", \"used_s\", \"remaining_s\", \"run\"}."),
         .handler = [this](const JSONObject&) -> CommandOutcome {
             const std::lock_guard lock(m_agentMutex);
             return JSONValue(m_stimulation.to_json(ScanStimulation::Clock::now()));
         }});
    add({.id = "stimulation.propose",
         .label = "Propose stimulation protocol",
         .group = "Stimulation",
         .description = "Proposes a stimulation protocol for the operator to confirm with limits; nothing stimulates before. Replaces a protocol proposed or "
                        "confirmed before. Targets: \"simulated\" (the simulated stimulator), \"setup\" (the stimulation outputs of the loaded setup) or an "
                        "opened device (its impedance check).",
         .kind = CommandKind::Command,
         .params = object_schema(JSONObject{{"name", string_schema("What it is called, e.g. \"10 Hz train\".")},
                                            {"target", string_schema("\"simulated\", \"setup\" or an opened device; \"simulated\" if not given.")},
                                            {"rate_hz", number_schema("Stimuli per second.")},
                                            {"duration_s", number_schema("How long it runs, s.")},
                                            {"intensity", number_schema("Intensity of each stimulus, in unit.")},
                                            {"unit", string_schema("Unit of the intensity, e.g. mA; mA if not given.")},
                                            {"pulse_ms", number_schema("Width of a stimulus, ms; 0.2 if not given.")},
                                            {"description", string_schema("What it is for, for the operator.")}},
                                 {"name", "rate_hz", "duration_s", "intensity"}),
         .result = result_schema("The stimulation status."),
         .effects = EffectConfigure,
         .examples = {JSONObject{{"name", "10 Hz train"}, {"target", "simulated"}, {"rate_hz", 10}, {"duration_s", 2}, {"intensity", 1.5}, {"unit", "mA"}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             auto protocol = ScanStimulationProtocol::from_json(params);
             if (!protocol) {
                 return std::unexpected(protocol.error());
             }
             {
                 const std::lock_guard lock(m_mutex);
                 if (protocol->target == "setup" && !stimulates_locked()) {
                     return std::unexpected(CommandError{"no_stimulation_output", "the loaded setup has no stimulation output", "load a setup with a stimulation output, or propose the target \"simulated\""});
                 }
                 if (protocol->target != "setup" && protocol->target != "simulated" && !m_devices.contains(protocol->target)) {
                     return std::unexpected(CommandError{"unknown_target", std::format("no device '{}' is open", protocol->target), "the target is \"simulated\", \"setup\" or an opened device (device.list)"});
                 }
             }
             const JSONObject by = caller_json();
             const std::string text = std::format("'{}' proposes the stimulation protocol {}: {:g} Hz, {:g} {}, {:g} s on {}", by["name"].to_string(), protocol->name, protocol->rate_hz,
                                                  protocol->intensity, protocol->unit, protocol->duration_s, protocol->target);
             JSONObject status;
             {
                 const std::lock_guard lock(m_agentMutex);
                 if (std::optional<CommandError> refused = m_stimulation.propose(*protocol, by)) {
                     return std::unexpected(*refused);
                 }
                 status = m_stimulation.to_json(ScanStimulation::Clock::now());
             }
             log("stimulation", "medium", text, JSONObject{{"protocol", protocol->to_json()}, {"by", by}});
             m_publishSoon.store(true);
             return JSONValue(status);
         }});
    add({.id = "stimulation.confirm",
         .label = "Confirm stimulation protocol",
         .group = "Stimulation",
         .description = "The operator confirms the proposed stimulation protocol with limits: the most stimuli per second, the most seconds of stimulation in "
                        "total and the highest intensity. Only the operator confirms, never an agent.",
         .kind = CommandKind::Command,
         .params = object_schema(JSONObject{{"max_rate_hz", number_schema("Most stimuli per second.")},
                                            {"max_duration_s", number_schema("Most seconds of stimulation in total, over every run.")},
                                            {"max_intensity", number_schema("Highest intensity of a stimulus, in the protocol's unit.")}},
                                 {"max_rate_hz", "max_duration_s", "max_intensity"}),
         .result = result_schema("The stimulation status."),
         .effects = EffectConfigure | EffectConsent,
         .examples = {JSONObject{{"max_rate_hz", 10}, {"max_duration_s", 10}, {"max_intensity", 2}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             auto limits = ScanStimulationLimits::from_json(params);
             if (!limits) {
                 return std::unexpected(limits.error());
             }
             const JSONObject by = caller_json();
             JSONObject status;
             {
                 const std::lock_guard lock(m_agentMutex);
                 if (std::optional<CommandError> refused = m_stimulation.confirm(*limits, by)) {
                     return std::unexpected(*refused);
                 }
                 status = m_stimulation.to_json(ScanStimulation::Clock::now());
             }
             log("stimulation", "medium",
                 std::format("The operator confirmed the stimulation protocol {} with the limits {:g} Hz, {:g} s in total, {:g} {}", status["protocol"]["name"].to_string(),
                             limits->max_rate_hz, limits->max_duration_s, limits->max_intensity, status["protocol"]["unit"].to_string()),
                 JSONObject{{"limits", limits->to_json()}, {"by", by}});
             m_publishSoon.store(true);
             return JSONValue(status);
         }});
    add({.id = "stimulation.reject",
         .label = "Decline stimulation protocol",
         .group = "Stimulation",
         .description = "The operator declines the proposed or withdraws the confirmed stimulation protocol. Only the operator, never an agent.",
         .kind = CommandKind::Command,
         .params = object_schema(JSONObject()),
         .result = result_schema("The stimulation status."),
         .effects = EffectConfigure | EffectConsent,
         .handler = [this](const JSONObject&) -> CommandOutcome {
             JSONObject status;
             {
                 const std::lock_guard lock(m_agentMutex);
                 if (!m_stimulation.reject()) {
                     return std::unexpected(CommandError{"not_proposed", "no stimulation protocol is proposed or confirmed, or a run goes on", "stimulation.stop ends a run; stimulation.status shows the protocol"});
                 }
                 status = m_stimulation.to_json(ScanStimulation::Clock::now());
             }
             log("stimulation", "info", "The operator declined the stimulation protocol", JSONObject{{"by", caller_json()}});
             m_publishSoon.store(true);
             return JSONValue(status);
         }});
    add({.id = "stimulation.start",
         .label = "Start stimulation",
         .group = "Stimulation",
         .description = "Runs the confirmed stimulation protocol within the operator's limits; values above them are refused. Needs the operator's grant for "
                        "this session (the remembered grant never covers stimulation). Every stimulus is logged and annotated in a running recording.",
         .kind = CommandKind::Instant,
         .params = object_schema(JSONObject{{"rate_hz", number_schema("Stimuli per second; the protocol's if not given.")},
                                            {"duration_s", number_schema("How long, s; the protocol's if not given.")},
                                            {"intensity", number_schema("Intensity; the protocol's if not given.")}}),
         .result = result_schema("The stimulation status."),
         .effects = EffectStimulate,
         .examples = {JSONObject{{"rate_hz", 10}, {"duration_s", 2}, {"intensity", 1.5}}},
         .handler = [this](const JSONObject& params) -> CommandOutcome {
             const std::lock_guard lock(m_mutex);
             const JSONObject by = caller_json();
             JSONObject status;
             {
                 const std::lock_guard agentLock(m_agentMutex);
                 const ScanStimulationProtocol& protocol = m_stimulation.protocol();
                 if (m_stimulation.state() == ScanStimulation::State::Confirmed && protocol.target != "simulated" && protocol.target != "setup") {
                     return std::unexpected(CommandError{"impedance_protocol", std::format("the protocol is the impedance check of '{}'", protocol.target),
                                                         std::format("device.impedances with the name '{}' runs it", protocol.target)});
                 }
                 if (m_stimulation.state() == ScanStimulation::State::Confirmed && protocol.target == "setup" && !stimulates_locked()) {
                     return std::unexpected(CommandError{"no_stimulation_output", "the loaded setup has no stimulation output", "load the setup the protocol was confirmed for"});
                 }
                 const double rate = params["rate_hz"].to_double(protocol.rate_hz);
                 const double duration = params["duration_s"].to_double(protocol.duration_s);
                 const double intensity = params["intensity"].to_double(protocol.intensity);
                 if (std::optional<CommandError> refused = m_stimulation.start(rate, duration, intensity, by, ScanStimulation::Clock::now())) {
                     if (refused->code == "no_protocol") {
                         refused->hint = std::string(kProtocolHint);
                     }
                     return std::unexpected(*refused);
                 }
                 status = m_stimulation.to_json(ScanStimulation::Clock::now());
             }
             const JSONObject& run = status["run"].to_object();
             log("stimulation", "high",
                 std::format("Stimulation started by '{}': {} on {}, {:g} Hz, {:g} {}, {:g} s", by["name"].to_string(), status["protocol"]["name"].to_string(),
                             status["protocol"]["target"].to_string(), run["rate_hz"].to_double(0.0), run["intensity"].to_double(0.0), status["protocol"]["unit"].to_string(),
                             run["duration_s"].to_double(0.0)),
                 JSONObject{{"run", run}, {"protocol", status["protocol"]}, {"by", by}});
             deliver_stimuli_locked();
             m_publishSoon.store(true);
             return JSONValue(status);
         }});
    add({.id = "stimulation.stop",
         .label = "Stop stimulation",
         .group = "Stimulation",
         .description = "Stops a running stimulation at once (the window's emergency stop); with the target \"setup\" the acquisition stops with it.",
         .kind = CommandKind::Instant,
         .params = object_schema(JSONObject()),
         .result = result_schema("The stimulation status."),
         .effects = EffectStimulate,
         .handler = [this](const JSONObject&) -> CommandOutcome {
             const std::lock_guard lock(m_mutex);
             deliver_stimuli_locked();
             bool stopped = false;
             bool setup = false;
             JSONObject status;
             {
                 const std::lock_guard agentLock(m_agentMutex);
                 stopped = m_stimulation.stop(ScanStimulation::Clock::now());
                 setup = m_stimulation.protocol().target == "setup";
                 status = m_stimulation.to_json(ScanStimulation::Clock::now());
             }
             if (!stopped) {
                 return std::unexpected(CommandError{"not_running", "no stimulation runs", "stimulation.status shows the protocol"});
             }
             const JSONObject by = caller_json();
             log("stimulation", "high", std::format("Stimulation stopped by '{}'", by["name"].to_string()), JSONObject{{"by", by}, {"used_s", status["used_s"]}});
             if (setup && m_state.load() == kRunning) {
                 std::ignore = stop_locked("the stimulation was stopped");
             }
             m_publishSoon.store(true);
             return JSONValue(status);
         }});
}

//=============================================================================================================

bool ScanSession::guard_agent_writes(std::string_view id, std::vector<std::string> params, bool own_files, bool enforce)
{
    std::optional<CommandEntry> entry = m_registry.find(id);
    if (!entry || !entry->handler) {
        return false;
    }
    const bool folders = id == "digitize.save_bids";
    entry->handler = [this, command = std::string(id), pathKeys = std::move(params), own_files, folders, enforce, handler = std::move(entry->handler)](const JSONObject& given) -> CommandOutcome {
        if (!called_by_agent()) {
            return handler(given);
        }
        JSONObject checked = given;
        for (const std::string& key : pathKeys) {
            if (!enforce) {
                break;
            }
            const std::string value = given[key].to_std_string();
            if (value.empty()) {
                if (command == "setup.save") {
                    return std::unexpected(CommandError{"no_file", "an agent saves the project under a file it names, never over the file it was read from",
                                                        "name a file below the operator's recording folder (recording.disk shows it)"});
                }
                continue;
            }
            // A BIDS dataset is a folder an agent adds to; files are never replaced otherwise
            auto path = agent_path(path_from_utf8(value), own_files || folders);
            if (!path) {
                return std::unexpected(path.error());
            }
            checked[key] = utf8_from_path(*path);
        }
        const std::string started = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()), true);
        CommandOutcome outcome = handler(checked);
        if (!outcome || !outcome->is_object()) {
            return outcome;
        }
        // Every file it wrote, with size and hash
        const JSONObject result = outcome->to_object();
        std::vector<std::string> files;
        for (const JSONValue& file : result["files"].to_array()) {
            files.push_back(file.to_std_string());
        }
        if (const std::string file(result["file"].to_string()); files.empty() && !file.empty()) {
            files.push_back(file);
        }
        const JSONObject by = caller_json();
        for (const std::string& file : files) {
            {
                const std::lock_guard lock(m_agentMutex);
                m_agentFiles.push_back(path_from_utf8(file));
            }
            log_file(by, path_from_utf8(file), command, started);
        }
        return outcome;
    };
    return m_registry.add(std::move(*entry), true).has_value();
}

//=============================================================================================================

std::expected<std::filesystem::path, CommandError> ScanSession::agent_path(const std::filesystem::path& path, bool own_files) const
{
    const std::filesystem::path folder = recording_folder();
    if (folder.empty()) {
        return std::unexpected(CommandError{"no_recording_folder", "the operator has not set a recording folder, so agents write no files",
                                            "the operator sets it in the window (Settings, Recording by agents) or with recording.folder.set; recording.disk shows it"});
    }
    const std::filesystem::path target = (path.is_relative() ? folder / path : path).lexically_normal();
    if (!scan_path_inside(folder, target)) {
        return std::unexpected(CommandError{"outside_recording_folder", std::format("{} is not below the operator's recording folder {}", utf8_from_path(target), utf8_from_path(folder)),
                                            std::format("write below {} (a relative name is taken there); only the operator chooses the folder", utf8_from_path(folder))});
    }
    std::error_code ignored;
    if (std::filesystem::exists(target, ignored) && !std::filesystem::is_directory(target, ignored)) {
        const std::lock_guard lock(m_agentMutex);
        if (!own_files || std::ranges::find(m_agentFiles, target) == m_agentFiles.end()) {
            return std::unexpected(CommandError{"file_exists", std::format("{} exists; agents never overwrite a file", utf8_from_path(target)),
                                                "choose another name; recording.start without a file chooses a new one"});
        }
    }
    return target;
}

//=============================================================================================================

JSONObject ScanSession::log_file(const JSONObject& by, const std::filesystem::path& file, std::string_view kind, std::string_view started)
{
    std::error_code error;
    const auto bytes = std::filesystem::file_size(file, error);
    const std::string hash = scan_file_sha256(file);
    const std::string closed = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()), true);
    JSONObject data{{"by", by},
                    {"file", utf8_from_path(file)},
                    {"kind", kind},
                    {"state", "closed"},
                    {"bytes", error ? JSONValue(nullptr) : JSONValue(static_cast<std::int64_t>(bytes))},
                    {"sha256", hash},
                    {"started", started.empty() ? closed : std::string(started)},
                    {"closed", closed}};
    log("file", "info", std::format("Agent '{}' wrote {} ({} bytes, SHA-256 {})", by["name"].to_string(), utf8_from_path(file), error ? 0 : bytes, hash.empty() ? "unreadable" : hash.substr(0, 12)), data);
    return data;
}

//=============================================================================================================

JSONArray ScanSession::note_recording_closed(const RecordingStatus& finished)
{
    std::optional<AgentRecording> recording;
    {
        const std::lock_guard lock(m_agentMutex);
        recording = std::exchange(m_agentRecording, std::nullopt);
        m_diskWarned = false;
    }
    JSONArray logged;
    if (!recording) {
        return logged;
    }
    std::vector<std::string> files = finished.files;
    if (files.empty()) {
        files.push_back(finished.file);
    }
    for (const std::string& file : files) {
        {
            const std::lock_guard lock(m_agentMutex);
            m_agentFiles.push_back(path_from_utf8(file));
        }
        logged.append(log_file(recording->by, path_from_utf8(file), "recording", recording->started));
    }
    m_publishSoon.store(true);
    return logged;
}

//=============================================================================================================

std::optional<std::uint64_t> ScanSession::free_space(const std::filesystem::path& folder) const
{
    {
        const std::lock_guard lock(m_agentMutex);
        if (m_freeSpace) {
            return m_freeSpace(folder);
        }
    }
    // The disk of the folder, or of its nearest existing parent before it is created
    std::error_code error;
    std::filesystem::path existing = std::filesystem::absolute(folder.empty() ? std::filesystem::current_path(error) : folder, error);
    while (!existing.empty() && !std::filesystem::exists(existing, error) && existing.has_parent_path() && existing.parent_path() != existing) {
        existing = existing.parent_path();
    }
    const std::filesystem::space_info space = std::filesystem::space(existing, error);
    return error ? std::nullopt : std::optional<std::uint64_t>(static_cast<std::uint64_t>(space.available));
}

//=============================================================================================================

double ScanSession::recording_rate_locked() const
{
    // What the recording writes: every channel of its inputs at 4 bytes a sample (the widest FIFF sample it writes)
    const std::shared_ptr<RecordingOutput> active = recorder();
    if (!active) {
        return 0.0;
    }
    double rate = 0.0;
    for (const SignalInfo& input : active->prepared_inputs()) {
        rate += static_cast<double>(input.channels) * input.sfreq * 4.0;
    }
    // A recording that runs measures its rate
    const RecordingStatus status = active->status();
    if (status.state != RecordingOutputState::Idle && status.elapsed > 1.0) {
        rate = std::max(rate, static_cast<double>(status.bytes) / status.elapsed);
    }
    return rate;
}

//=============================================================================================================

std::filesystem::path ScanSession::default_recording_file_locked() const
{
    const std::string stamp = format_iso8601(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()));
    std::string compact;
    std::ranges::copy_if(stamp, std::back_inserter(compact), [](char c) { return c != ':' && c != '-'; });
    return path_from_utf8(std::format("{}_{}_raw.fif", m_setup.name.empty() ? std::string("scan") : m_setup.name, compact));
}

//=============================================================================================================

bool ScanSession::stimulates_locked() const
{
    if (!m_executor) {
        return false;
    }
    const std::shared_ptr<CompiledGraph> graph = m_executor->graph();
    return std::ranges::any_of(graph->person_outputs(), [&graph](const std::string& id) {
        const std::shared_ptr<Node> node = graph->node(id);
        return node && node->spec().person_output == PersonOutput::Stimulation;
    });
}

//=============================================================================================================

void ScanSession::check_disk_locked()
{
    const std::shared_ptr<RecordingOutput> active = recorder();
    if (!active) {
        return;
    }
    const RecordingStatus status = active->status();
    if (status.state == RecordingOutputState::Idle) {
        return;
    }
    const ScanDiskBudget budget = scan_disk_budget(free_space(path_from_utf8(status.file).parent_path()), recording_rate_locked());
    if (budget.state == "full") {
        // Stopped cleanly while the reserve is free: the file is closed whole before the disk is full
        auto finished = active->stop();
        log("alert", "high",
            finished ? std::format("Recording stopped: the disk is nearly full ({:.0f} MiB free); {} is closed and complete",
                                   static_cast<double>(budget.free_bytes.value_or(0)) / (1024.0 * 1024.0), finished->file)
                     : std::format("Recording failed on a full disk: {}", finished.error().message),
            budget.to_json());
        if (finished) {
            log("recording", "info", std::format("Recording stopped: {} ({} samples)", finished->file, finished->samples), finished->to_json());
            note_recording_closed(*finished);
        }
        m_publishSoon.store(true);
        return;
    }
    bool warn = false;
    {
        const std::lock_guard lock(m_agentMutex);
        warn = budget.state == "low" && !m_diskWarned;
        m_diskWarned = m_diskWarned || warn;
    }
    if (warn) {
        log("alert", "medium",
            std::format("The disk fills: about {:.0f} min of recording are left before it stops to keep {:.0f} MiB free", budget.seconds_left.value_or(0.0) / 60.0,
                        static_cast<double>(budget.reserve_bytes) / (1024.0 * 1024.0)),
            budget.to_json());
    }
}

//=============================================================================================================

void ScanSession::deliver_stimuli_locked()
{
    std::vector<ScanStimulation::Stimulus> due;
    bool ended = false;
    ScanStimulationProtocol protocol;
    JSONObject by;
    {
        const std::lock_guard lock(m_agentMutex);
        if (m_stimulation.state() != ScanStimulation::State::Running) {
            return;
        }
        due = m_stimulation.due(ScanStimulation::Clock::now());
        ended = m_stimulation.finished();
        protocol = m_stimulation.protocol();
        by = m_stimulation.started_by();
    }
    const std::int64_t sample = m_executor && m_state.load() == kRunning ? static_cast<std::int64_t>(m_executor->stats().next_sample) : -1;
    // The simulated stimulator delivers each stimulus here; the stimulation outputs of a setup deliver theirs in the graph
    for (const ScanStimulation::Stimulus& stimulus : due) {
        log("stimulus", "info", std::format("Stimulus {} of {}: {:g} {} on {}", stimulus.index, protocol.name, stimulus.intensity, protocol.unit, protocol.target),
            JSONObject{{"index", static_cast<std::int64_t>(stimulus.index)},
                       {"at_s", stimulus.at_s},
                       {"intensity", stimulus.intensity},
                       {"unit", protocol.unit},
                       {"pulse_ms", protocol.pulse_ms},
                       {"protocol", protocol.name},
                       {"target", protocol.target},
                       {"by", by}},
            sample);
    }
    if (ended) {
        log("stimulation", "info", std::format("Stimulation ended: {} ran its duration", protocol.name), JSONObject{{"protocol", protocol.name}, {"by", by}});
        if (protocol.target == "setup" && m_state.load() == kRunning) {
            std::ignore = stop_locked("the stimulation protocol's run ended");
        }
        m_publishSoon.store(true);
    }
}

//=============================================================================================================

std::filesystem::path ScanSession::recording_folder() const
{
    const std::lock_guard lock(m_agentMutex);
    return m_recordingFolder;
}

//=============================================================================================================

EngineExpected<std::filesystem::path> ScanSession::set_recording_folder(const std::filesystem::path& folder)
{
    if (folder.empty() || folder.is_relative()) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("the recording folder must be an absolute folder, not '{}'", utf8_from_path(folder)));
    }
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (error || !std::filesystem::is_directory(folder, error)) {
        return engine_error(EngineErrorCode::Failed, std::format("cannot create the recording folder {}", utf8_from_path(folder)));
    }
    const std::filesystem::path normal = folder.lexically_normal();
    {
        const std::lock_guard lock(m_agentMutex);
        m_recordingFolder = normal;
    }
    if (Expected<void> written = write_setting(user_settings_file(), "mne_scan", "recording_folder", JSONValue(utf8_from_path(normal))); !written) {
        log("session", "low", std::format("The recording folder is not kept in the settings: {}", written.error().what()));
    }
    log("session", "info", std::format("Recording folder: {}", utf8_from_path(normal)), JSONObject{{"folder", utf8_from_path(normal)}, {"by", caller_json()}});
    m_publishSoon.store(true);
    return normal;
}

//=============================================================================================================

JSONObject ScanSession::disk_status(double duration_s) const
{
    std::filesystem::path folder = recording_folder();
    double rate = 0.0;
    double running = 0.0;
    {
        const std::lock_guard lock(m_mutex);
        if (const std::shared_ptr<RecordingOutput> active = recorder(); active && active->status().state != RecordingOutputState::Idle) {
            const RecordingStatus status = active->status();
            folder = path_from_utf8(status.file).parent_path();
            running = status.elapsed;
        }
        rate = recording_rate_locked();
    }
    const ScanDiskBudget budget = scan_disk_budget(free_space(folder.empty() ? m_options.output_dir : folder), rate);
    const double duration = duration_s > 0.0 ? duration_s : kScanDefaultRecordingSeconds;
    JSONObject json = budget.to_json();
    json.insert("folder", utf8_from_path(folder));
    json.insert("duration_s", duration);
    json.insert("needed_bytes", static_cast<std::int64_t>(scan_bytes_needed(budget, duration)));
    json.insert("fits", !scan_check_disk(budget, duration).has_value());
    json.insert("recorded_s", running);
    return json;
}

//=============================================================================================================

void ScanSession::set_free_space_probe(std::function<std::optional<std::uint64_t>(const std::filesystem::path&)> probe)
{
    const std::lock_guard lock(m_agentMutex);
    m_freeSpace = std::move(probe);
}

//=============================================================================================================

JSONObject ScanSession::agents_status() const
{
    const std::lock_guard lock(m_mutex);
    return agents_status_locked();
}

//=============================================================================================================

JSONObject ScanSession::agents_status_locked() const
{
    const std::shared_ptr<ControlServer> channel = control_server();
    const AgentGrant grant = channel ? channel->agent_grant() : AgentGrant{};
    const std::shared_ptr<RecordingOutput> active = recorder();
    // The disk of a running recording, for the banner of the window; recording.disk tells it at any time
    std::optional<ScanDiskBudget> disk;
    if (active && active->status().state != RecordingOutputState::Idle) {
        disk = scan_disk_budget(free_space(path_from_utf8(active->status().file).parent_path()), recording_rate_locked());
    }
    const bool hasRecorder = active != nullptr;
    const std::lock_guard lock(m_agentMutex);
    std::string whyNot;
    if (!grant.allows(EffectRecord | EffectWriteFile)) {
        whyNot = grant.level() == AgentGrantLevel::Refused ? "the administrator's policy or the consent switch refuses agents" : "agents may only observe until the operator grants them to act";
    } else if (m_recordingFolder.empty()) {
        whyNot = "the operator has not set a recording folder";
    } else if (!hasRecorder) {
        whyNot = "the loaded setup has no recording_output";
    }
    JSONObject recording;
    if (m_agentRecording) {
        recording = JSONObject{{"by", m_agentRecording->by}, {"file", m_agentRecording->file}, {"started", m_agentRecording->started}};
    }
    return JSONObject{{"recording_folder", utf8_from_path(m_recordingFolder)},
                      {"may_record", whyNot.empty()},
                      {"why_not", whyNot},
                      {"recording", m_agentRecording ? JSONValue(recording) : JSONValue(nullptr)},
                      {"disk", disk ? JSONValue(disk->to_json()) : JSONValue(nullptr)},
                      {"stimulation", m_stimulation.to_json(ScanStimulation::Clock::now())},
                      {"files", static_cast<std::int64_t>(m_agentFiles.size())}};
}
