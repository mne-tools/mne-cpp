//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    mne_acq: list, inspect, record and re-publish acquisition sources from the command line.
 *
 *   mne_acq list [--timeout s]                         schemes and reachable sources with ready-to-use URIs
 *   mne_acq info <uri>                                 device, streams and channels of a source
 *   mne_acq record <uri> <output> [--format type] [--duration s]     record one stream or a BIDS session
 *   mne_acq stream <uri> --lsl [--name n] [--duration s]   publish the first stream as an LSL outlet
 *   mne_acq stream <uri> --brainflow-multicast a:p [--master-board id]   publish it for BrainFlow's STREAMING_BOARD
 *   mne_acq view <uri> [--window s] [--duration s] [--screenshot file.png]   live traces in a sweep display
 *
 * record and stream run until the duration has passed, the source ends (e.g. a file replay without loop) or
 * Ctrl+C. view opens an SDL3 window (mne_viz_sdl) or, in builds without it, a Qt window (mne_viz_qt); a build
 * with neither reports view as unavailable. Exit codes: 0 success, 1 usage error, 2 the source or the output
 * failed or view is unavailable.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/acq/devices/brainflow/brainflow_streamer.h>
#include <mne/acq/fiff/acq_fiff.h>
#include <mne/acq/fiff/recording_session.h>
#include <mne/acq/fiff/stream_recorder.h>
#include <mne/base/base.h>
#if defined(MNE_ACQ_VIEW)
#include "acq_view.h"
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

constexpr int kUsageError = 1;
constexpr int kRunError = 2;

std::atomic<bool> g_interrupted{false};

extern "C" void onInterrupt(int /*signal*/)
{
    g_interrupted.store(true);
}

const char* formatName(SampleFormat format)
{
    switch (format) {
        case SampleFormat::Int16:
            return "int16";
        case SampleFormat::Int24Packed:
            return "int24";
        case SampleFormat::Int32:
            return "int32";
        case SampleFormat::Float32:
            return "float32";
        case SampleFormat::Float64:
            return "float64";
        case SampleFormat::ComplexInt16:
            return "complex int16";
        case SampleFormat::ComplexFloat32:
            return "complex float32";
    }
    return "?";
}

const char* kindName(StreamChannelKind kind)
{
    static constexpr const char* kNames[] = {"unknown", "EEG", "MEG", "OPM", "ECG", "EOG", "ERG", "EMG",
                                             "sEEG", "ECoG", "DBS", "fNIRS", "respiration", "GSR", "stim",
                                             "accelerometer", "gyroscope", "temperature", "timestamp", "marker"};
    const auto index = static_cast<std::size_t>(kind);
    return index < std::size(kNames) ? kNames[index] : "other";
}

std::string unitName(const StreamChannelInfo& channel)
{
    static constexpr const char* kUnits[] = {"?", "", "V", "A", "T", "T/m", "Am", "m/s^2", "rad/s", "degC",
                                             "s", "Ohm", "W", "Pa", "M"};
    const auto index = static_cast<std::size_t>(channel.unit);
    std::string unit = index < std::size(kUnits) ? kUnits[index] : "?";
    if (channel.unitExponent != 0 && !unit.empty()) {
        unit = "1e" + std::to_string(channel.unitExponent) + " " + unit;
    }
    return unit;
}

/** Registers the schemes of the bridge and device libraries; loading a library registers none. */
void registerSchemes()
{
    register_fiff_scheme();
    register_lsl_scheme();
    static_cast<void>(register_device_schemes());
}

/** Opens @p uri, printing the error; all schemes are registered first. */
StreamExpected<AcquisitionDevice> openSource(const std::string& uri)
{
    registerSchemes();
    auto device = AcquisitionDevice::open(uri);
    if (!device) {
        std::print(stderr, "mne_acq: {}: {}\n", uri, device.error().text());
    }
    return device;
}

/** Waits until @p done(), the duration (0 = none) has passed or Ctrl+C. */
template<typename Done>
void waitUntil(double seconds, Done done)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (!done() && !g_interrupted.load() && (seconds <= 0.0 || std::chrono::steady_clock::now() < deadline)) {
        std::this_thread::sleep_for(20ms);
    }
}

//=============================================================================================================

int list(double timeout)
{
    registerSchemes();
    DeviceRegistry& registry = DeviceRegistry::instance();
    std::print("Schemes:\n");
    for (const DeviceSchemeInfo& scheme : registry.schemes()) {
        std::print("  {:<14} {}\n", scheme.scheme + "://", scheme.description);
    }
    std::print("Sources (searched for {:.1f} s):\n", timeout);
    const auto found = registry.discover(std::chrono::milliseconds(static_cast<long long>(timeout * 1000.0)));
    if (found.empty()) {
        std::print("  none\n");
    }
    for (const DiscoveredDevice& device : found) {
        std::print("  {}  {} ({}){}\n", device.uri, device.label, device.detail, device.available ? "" : " [unavailable]");
    }
    return 0;
}

//=============================================================================================================

int info(const std::string& uri)
{
    auto device = openSource(uri);
    if (!device) {
        return kRunError;
    }
    const DeviceDescription description = device->description();
    std::print("{}\n  backend   {}{}\n  device    {}\n", description.uri, description.backend,
               description.backendVersion.empty() ? std::string() : " (" + description.backendVersion + ")", description.device);
    for (const SampleStream& stream : device->streams()) {
        const auto streamInfo = stream.info();
        std::print("Stream \"{}\": {} channels, {}, {:g} Hz{}{}\n", streamInfo->name, streamInfo->channels.size(),
                   formatName(streamInfo->format), streamInfo->sfreq, streamInfo->clockDomain.empty() ? "" : ", clock ",
                   streamInfo->clockDomain);
        for (const StreamChannelInfo& channel : streamInfo->channels) {
            std::print("  {:<16} {:<12} {}\n", channel.name, kindName(channel.kind), unitName(channel));
        }
    }
    device->close();
    return 0;
}

//=============================================================================================================

int record(const std::string& uri, std::filesystem::path path, double duration, const CommandLineParser& parser)
{
    const std::string format = to_lower(parser.value("format"));
    const bool bids = format == "bids" || format == "bids-brainvision";
    if (bids) {
        std::error_code error;
        if (std::filesystem::exists(path, error) || error) {
            std::print(stderr, "mne_acq: choose a new BIDS dataset folder\n");
            return kUsageError;
        }
    } else if (!format.empty()) {
        const std::string extension = format == "fiff" ? ".fif" : format == "brainvision" ? ".vhdr"
                                                                                          : "." + format;
        if ((extension != ".fif" && extension != ".vhdr" && extension != ".edf" && extension != ".bdf" && extension != ".xdf" && extension != ".snirf") ||
            (path.has_extension() && to_lower(utf8_from_path(path.extension())) != extension)) {
            std::print(stderr, "mne_acq: unknown format or conflicting file extension: {} ({})\n", format, utf8_from_path(path));
            return kUsageError;
        }
        if (!path.has_extension()) {
            path.replace_extension(extension);
        }
    }
    if (!bids && !path.has_extension()) {
        path.replace_extension(".fif");
    }
    auto device = openSource(uri);
    if (!device) {
        return kRunError;
    }
    std::vector<SampleStream> streams;
    const std::string extension = to_lower(utf8_from_path(path.extension()));
    for (const auto& stream : device->streams()) {
        const auto info = stream.info();
        if (!info || stream.direction() != StreamDirection::Input) {
            continue;
        }
        if (!bids && extension == ".snirf" && std::ranges::none_of(info->channels, [](const auto& ch) { return ch.kind == StreamChannelKind::Fnirs; })) {
            continue;
        }
        streams.push_back(stream);
        if (!bids) {
            break;
        }
    }
    if (streams.empty()) {
        std::print(stderr, "mne_acq: no matching input stream\n");
        return kRunError;
    }
    RecordingSession session;
    StreamRecorder single;
    if (bids) {
        RecordingSessionOptions options;
        options.eeg = format == "bids-brainvision" ? SessionEegFormat::BrainVision : SessionEegFormat::FIFF;
        options.devices.assign(streams.size(), device->description());
        auto started = RecordingSession::start(streams, BIDSPath(path, parser.value("subject"), parser.value("session"), parser.value("task")), options);
        if (!started) {
            std::print(stderr, "mne_acq: {}\n", started.error().text());
            return kRunError;
        }
        session = std::move(*started);
    } else {
        StreamRecorderOptions options;
        options.device = device->description();
        options.stimChannel = extension == ".fif";
        auto started = StreamRecorder::start(streams.front(), path, options);
        if (!started) {
            std::print(stderr, "mne_acq: {}: {}\n", utf8_from_path(path), started.error().text());
            return kRunError;
        }
        single = std::move(*started);
    }
    if (const StreamError started = device->start(); !started.ok()) {
        std::print(stderr, "mne_acq: {}\n", started.text());
        return kRunError;
    }
    const std::size_t count = bids ? streams.size() : 1;
    const auto recorder = [&](std::size_t i) -> const StreamRecorder& {
        return bids ? session.recorder(i) : single;
    };
    waitUntil(duration, [&] {
        bool ended = true;
        for (std::size_t i = 0; i < count; ++i) {
            if (!recorder(i).isRecording()) {
                return true;
            }
            ended = ended && recorder(i).inputEnded();
        }
        return ended;
    });
    device->close();
    const StreamError stopped = bids ? session.stop() : single.stop();
    for (std::size_t i = 0; i < count; ++i) {
        const auto stats = recorder(i).stats();
        const auto files = recorder(i).files();
        std::print("Recorded {} samples ({} lost) and {} events to {} file(s):\n", stats.samples, stats.lost, stats.events, files.size());
        for (const auto& file : files) {
            std::print("  {}\n", utf8_from_path(file));
        }
    }
    if (!stopped.ok()) {
        std::print(stderr, "mne_acq: {}\n", stopped.text());
        return kRunError;
    }
    return 0;
}

//=============================================================================================================

/** One decoded block: physical units, column-major channels x samples. */
struct Block
{
    std::vector<double> values;
    std::size_t samples = 0;
    std::uint64_t first = 0;
};

/** Hands every block of @p reader to @p sink until the duration (0: none), the end of the source or Ctrl+C. */
template<typename Sink>
int pump(AcquisitionDevice& device, StreamReader& reader, double duration, Sink sink)
{
    if (const StreamError started = device.start(); !started.ok()) {
        std::print(stderr, "mne_acq: {}\n", started.text());
        return kRunError;
    }
    const std::size_t channels = reader.channelCount();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(duration);
    Block block;
    std::uint64_t published = 0;
    bool ended = false;
    while (!ended && !g_interrupted.load() && (duration <= 0.0 || std::chrono::steady_clock::now() < deadline)) {
        auto view = reader.acquire(1, 100ms);
        if (!view) {
            ended = view.error().code() != StreamErrorCode::Timeout;
            continue;
        }
        block.samples = view->sampleCount();
        block.first = view->firstSample();
        block.values.resize(block.samples * channels);
        const StreamError decoded = decode(*view, StridedMatrixRef<double>::columnMajor(block.values.data(), channels, block.samples));
        static_cast<void>(reader.release(*view));
        if (!decoded.ok()) {
            std::print(stderr, "mne_acq: {}\n", decoded.text());
            return kRunError;
        }
        sink(block);
        published += block.samples;
    }
    device.close();
    std::print("Published {} samples\n", published);
    return 0;
}

//=============================================================================================================

int streamLsl(AcquisitionDevice& device, StreamReader& reader, const std::string& name, double duration)
{
    const auto streamInfo = reader.stream().info();
    const std::size_t channels = streamInfo->channels.size();
    const std::string type = channels > 0 ? kindName(streamInfo->channels.front().kind) : "unknown";
    mne::LSLStreamOutlet outlet(mne::LSLStreamInfo(name.empty() ? streamInfo->name : name, type,
                                                   static_cast<int>(channels), streamInfo->sfreq,
                                                   mne::LSLChannelFormat::Float32, device.description().uri));
    std::print("Publishing {} as LSL stream \"{}\" ({} channels, {:g} Hz, float32)\n", device.description().uri,
               outlet.info().name(), channels, streamInfo->sfreq);
    std::fflush(stdout);
    std::vector<std::vector<float>> chunk;
    return pump(device, reader, duration, [&](const Block& block) {
        chunk.assign(block.samples, std::vector<float>(channels));
        for (std::size_t s = 0; s < block.samples; ++s) {
            for (std::size_t c = 0; c < channels; ++c) {
                chunk[s][c] = static_cast<float>(block.values[s * channels + c]);
            }
        }
        outlet.push_chunk(chunk);
    });
}

//=============================================================================================================

int streamBrainFlow(AcquisitionDevice& device, StreamReader& reader, const std::string& target, int board, double duration)
{
    const std::size_t colon = target.find(':');
    const std::string address = target.substr(0, colon);
    // 0 for a missing or invalid number, which both checks reject.
    const int port = colon == std::string::npos ? 0 : to_int(std::string_view(target).substr(colon + 1)).value_or(0);
    const int first = to_int(address.substr(0, address.find('.'))).value_or(0);
    if (first < 224 || first > 239 || port <= 0 || port > 65535) {
        std::print(stderr, "mne_acq: --brainflow-multicast needs a multicast address:port, e.g. 225.1.1.1:6677\n");
        return kUsageError;
    }
    // STREAMING_BOARD reads packets of BRAINFLOW_BATCH_SIZE samples (default 3), so both sides must agree.
    const char* batchText = std::getenv("BRAINFLOW_BATCH_SIZE");
    const int batchEnv = batchText != nullptr ? to_int(batchText).value_or(0) : 0;
    const std::size_t batch = batchEnv > 1 && batchEnv < 100 ? static_cast<std::size_t>(batchEnv) : 3;
    auto streamer = BrainFlowStreamer::open(std::to_string(board), address, static_cast<std::uint16_t>(port), batch);
    if (!streamer) {
        std::print(stderr, "mne_acq: {}\n", streamer.error().text());
        return kRunError;
    }

    const auto streamInfo = reader.stream().info();
    const std::size_t channels = streamInfo->channels.size();
    const std::size_t mapped = std::min(channels, streamer->eeg_rows().size());
    std::print("Publishing {} in BrainFlow's format to {} as board {} ({}): channels 1-{} of {} on its EEG rows, volts "
               "as microvolts, {} samples per packet\n",
               device.description().uri, target, board, streamer->board_name(), mapped, channels, batch);
    std::fflush(stdout);

    std::vector<double> scale(mapped, 1.0);
    for (std::size_t c = 0; c < mapped; ++c) {
        if (streamInfo->channels[c].unit == StreamUnit::Volt) {
            scale[c] = 1e6;
        }
    }
    std::vector<double> eeg(mapped);
    double t0 = -1.0;
    return pump(device, reader, duration, [&](const Block& block) {
        if (t0 < 0.0) {
            t0 = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count() -
                static_cast<double>(block.first) / streamInfo->sfreq;
        }
        for (std::size_t s = 0; s < block.samples; ++s) {
            for (std::size_t c = 0; c < mapped; ++c) {
                eeg[c] = block.values[s * channels + c] * scale[c];
            }
            static_cast<void>(streamer->push(eeg, 0.0, t0 + static_cast<double>(block.first + s) / streamInfo->sfreq));
        }
    });
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    CommandLineParser parser(
        "List, inspect, record and re-publish acquisition sources.\n\n"
        "  mne_acq list [--timeout s]\n"
        "  mne_acq info <uri>\n"
        "  mne_acq record <uri> <output> [--format type] [--duration s]\n"
        "  mne_acq stream <uri> --lsl [--name n] [--duration s]\n"
        "  mne_acq stream <uri> --brainflow-multicast 225.1.1.1:6677 [--master-board id] [--duration s]\n"
        "  mne_acq view <uri> [--window s] [--duration s] [--screenshot file.png]\n\n"
        "URIs: synthetic://?eeg=32&sfreq=1000, fiff:///data/raw.fif?loop=1, lsl://NAME, ... (see mne_acq list).");
    parser.add_help_option();
    parser.add_version_option();
    parser.add_positional_argument("command", "list, info, record, stream or view.");
    parser.add_positional_argument("[uri]", "Source URI.");
    parser.add_positional_argument("[file]", "Output file of record.");
    parser.add_option({{"format"}, "Record fiff, brainvision, edf, bdf, xdf or snirf (default: extension or FIFF); bids or bids-brainvision records all inputs to a dataset.", "type", ""});
    parser.add_option({{"subject"}, "BIDS subject label.", "label", "01"});
    parser.add_option({{"session"}, "BIDS session label.", "label", "01"});
    parser.add_option({{"task"}, "BIDS task label.", "label", "recording"});
    parser.add_option({{"timeout"}, "Seconds to search for sources (list, default 1).", "s", "1"});
    parser.add_option({{"duration"}, "Seconds to run (record, stream); 0 until the source ends or Ctrl+C.", "s", "0"});
    parser.add_option({{"lsl"}, "Publish as a Lab Streaming Layer outlet (stream).", "", ""});
    parser.add_option({{"name"}, "Name of the published stream (stream; default: the stream's name).", "n", ""});
    parser.add_option({{"brainflow-multicast"}, "Publish in BrainFlow's multicast format for its STREAMING_BOARD (stream).", "address:port", ""});
    parser.add_option({{"master-board"},
                       "BrainFlow board whose row layout is sent; consumers pass it as master_board "
                       "(default -1, the synthetic board).",
                       "id",
                       "-1"});
    parser.add_option({{"window"}, "Visible time window of view in seconds (default 10).", "s", "10"});
    parser.add_option({{"screenshot"}, "PNG of the view window when it closes (view).", "file", ""});
    // It acquires from devices and records: acquisition goes through MNE Scan, observe-only for agents (D23)
    parser.set_effects({"acquire", "record", "write_file"});
    parser.process(argc, argv, "mne_acq", MNE_CPP_VERSION);

    const std::vector<std::string>& args = parser.positional_arguments();
    const std::string command = args.empty() ? std::string() : args[0];
    const std::optional<double> timeout = to_double(parser.value("timeout"));
    const std::optional<double> duration = to_double(parser.value("duration"));
    if (!timeout || *timeout < 0.0 || !duration || *duration < 0.0) {
        std::print(stderr, "mne_acq: --timeout and --duration need non-negative seconds\n");
        return kUsageError;
    }
    std::signal(SIGINT, onInterrupt);
    std::signal(SIGTERM, onInterrupt);

    if (command == "list" && args.size() == 1) {
        return list(*timeout);
    }
    if (command == "info" && args.size() == 2) {
        return info(args[1]);
    }
    if (command == "record" && args.size() == 3) {
        return record(args[1], path_from_utf8(args[2]), *duration, parser);
    }
    if (command == "stream" && args.size() == 2) {
        if (parser.is_set("lsl") == parser.is_set("brainflow-multicast")) {
            std::print(stderr, "mne_acq: stream needs one output, --lsl or --brainflow-multicast\n");
            return kUsageError;
        }
        const std::optional<int> board = to_int(parser.value("master-board"));
        if (!board) {
            std::print(stderr, "mne_acq: --master-board needs a BrainFlow board id\n");
            return kUsageError;
        }
        auto device = openSource(args[1]);
        if (!device) {
            return kRunError;
        }
        auto reader = device->stream().reader(StreamReader::ReadMode::Lossless);
        if (!reader) {
            std::print(stderr, "mne_acq: {}\n", reader.error().text());
            return kRunError;
        }
        return parser.is_set("lsl") ? streamLsl(*device, *reader, parser.value("name"), *duration)
                                    : streamBrainFlow(*device, *reader, parser.value("brainflow-multicast"), *board, *duration);
    }
    if (command == "view" && args.size() == 2) {
        const std::optional<double> window = to_double(parser.value("window"));
        if (!window || *window <= 0.0) {
            std::print(stderr, "mne_acq: --window needs positive seconds\n");
            return kUsageError;
        }
#if defined(MNE_ACQ_VIEW)
        auto device = openSource(args[1]);
        if (!device) {
            return kRunError;
        }
        std::fflush(stderr);
        return runAcqView(argc, argv, *device, *window, *duration, parser.value("screenshot"));
#else
        std::print(stderr, "mne_acq: view is unavailable: this build has no display library (mne_viz_sdl or mne_viz_qt)\n");
        return kRunError;
#endif
    }
    std::print(stderr, "{}\n", parser.help_text("mne_acq"));
    return kUsageError;
}
