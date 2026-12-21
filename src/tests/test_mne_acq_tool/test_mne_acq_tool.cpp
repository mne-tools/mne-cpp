//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_acq_tool.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Command-line tests of every mne_acq subcommand, with the output checked against the source itself.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/acq/acq.h>
#include <mne/base/string_utils.h>
#include <mne/network/udp_socket.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/acq/lsl/lsl_stream_discovery.h>
#include <mne/acq/lsl/lsl_stream_inlet.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/byte_stream.h>
#include <mne/base/raster_image.h>
#include <mne/base/process.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>
#include <format>
#include <filesystem>
#include <utility>
#include <regex>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

namespace
{

struct ToolResult
{
    int exitCode = -1;
    std::string out;
    std::string err;
};

/** Process output as text, with Windows line ends (\r\n) as \n. */
std::string outputText(std::string text)
{
    for (std::size_t pos = text.find("\r\n"); pos != std::string::npos; pos = text.find("\r\n", pos)) {
        text.erase(pos, 1);
    }
    return text;
}

std::string toolPath()
{
    return mne::utf8_from_path(mne::executable_dir()) + std::string("/../bin/mne_acq");
}

ToolResult runTool(const mne::StringList& arguments, int timeoutMs = 60000, const std::vector<std::pair<std::string, std::string>>& environment = {})
{
    mne::ProcessOptions options;
    options.environment = environment;
    options.timeout = std::chrono::milliseconds(timeoutMs);
    const mne::ProcessResult process = mne::run_process(mne::path_from_utf8(toolPath()), arguments, options);
    ToolResult result;
    if (process.timed_out) {
        result.err = std::string("timed out");
        return result;
    }
    result.exitCode = process.started && !process.crashed ? process.exit_code : -1;
    result.out = outputText(process.std_out);
    result.err = outputText(process.std_err);
    return result;
}

/** A source read to its end: channel names and physical values, column-major channels x samples. */
struct Source
{
    StringList names;
    std::vector<double> values;
};

Source readSource(const std::string& uri)
{
    Source source;
    auto device = AcquisitionDevice::open(uri);
    if (!device) {
        return source;
    }
    auto reader = device->stream().reader(StreamReader::ReadMode::Lossless);
    if (!reader || !device->start().ok()) {
        return source;
    }
    for (const StreamChannelInfo& channel : reader->stream().info()->channels) {
        source.names.push_back(channel.name);
    }
    for (;;) {
        auto lease = reader->lease(1, 1s);
        if (!lease) {
            break;
        }
        const SampleBlock& view = **lease;
        std::vector<double> block(view.channelCount() * view.sampleCount());
        if (!decode(view, StridedMatrixRef<double>::columnMajor(block.data(), view.channelCount(), view.sampleCount())).ok()) {
            return {};
        }
        source.values.insert(source.values.end(), block.begin(), block.end());
    }
    device->close();
    return source;
}

/** Whether this host delivers a multicast datagram it sends on the interface BrainFlow joins groups on. */
bool multicastLoopsBack(const std::string& group, std::uint16_t port)
{
    // STREAMING_BOARD joins on the interface of the default route, as mne_acq sends on it; so does mne::UDPSocket.
    auto receiver = mne::UDPSocket::bind(group, port);
    auto sender = mne::UDPSocket::bind("0.0.0.0", 0);
    if (!receiver || !sender) {
        return false;
    }
    const std::array<std::byte, 5> probe{std::byte{'p'}, std::byte{'r'}, std::byte{'o'}, std::byte{'b'}, std::byte{'e'}};
    if (sender->send_to(probe, group, port)) {
        return false;
    }
    std::array<std::byte, 16> buffer{};
    return receiver->receive(buffer, std::chrono::milliseconds(1000)).has_value();
}

/** Environment of the view window: offscreen, so that it needs no display. */
std::vector<std::pair<std::string, std::string>> viewEnvironment()
{
    // The window is an SDL3 window where mne_viz_sdl is built, otherwise a Qt window; neither needs a display
    return {{"QT_QPA_PLATFORM", "offscreen"}, {"SDL_VIDEODRIVER", "dummy"}};
}

ToolResult runView(const mne::StringList& arguments)
{
    mne::StringList viewArguments{std::string("view")};
    viewArguments.insert(viewArguments.end(), arguments.begin(), arguments.end());
    return runTool(viewArguments, 60000, viewEnvironment());
}

/** The part of @p text after the first @p separator and before the second, as QString::section(separator, 1). */
std::string sectionAfter(const std::string& text, std::string_view separator)
{
    const std::size_t start = text.find(separator);
    if (start == std::string::npos) {
        return {};
    }
    const std::size_t from = start + separator.size();
    const std::size_t end = text.find(separator, from);
    return text.substr(from, end == std::string::npos ? std::string::npos : end - from);
}

/** Milliseconds since the epoch, as epochMilliseconds(), for names of their own per run. */
std::int64_t epochMilliseconds()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

/** Writes an empty file at @p path. */
bool touch(const std::filesystem::path& path)
{
    return mne::write_file_bytes(path, {}).has_value();
}

/** Why the @p eeg EEG channels of the recording at @p path are not the first @p samples samples of @p uri, if so. */
std::string compareRecording(const std::string& path, const std::string& uri, int samples, int eeg)
{
    const Source source = readSource(uri);
    const StringList& names = source.names;
    const std::vector<double>& expected = source.values;
    if (expected.size() < names.size() * static_cast<std::size_t>(samples)) {
        return std::format("the source has fewer than {} samples", samples);
    }
    auto read = read_raw_fif(path);
    if (!read) {
        return std::format("cannot open {}", path);
    }
    Raw raw = std::move(*read);
    if (raw.last_samp - raw.first_samp + 1 != samples) {
        return std::format("the file has {} samples, not {}", raw.last_samp - raw.first_samp + 1, samples);
    }
    Eigen::MatrixXd data, times;
    if (!raw.read_raw_segment(data, times)) {
        return std::format("cannot read {}", path);
    }
    int compared = 0;
    for (std::size_t c = 0; c < names.size(); ++c) {
        if (names[c].rfind("EEG", 0) != 0) {
            continue;
        }
        const auto row = static_cast<Eigen::Index>(mne::index_of(raw.info.ch_names, names[c]));
        if (row < 0) {
            return std::format("{} is not in the file", names[c].c_str());
        }
        for (std::size_t s = 0; s < static_cast<std::size_t>(samples); ++s) {
            const double want = expected[s * names.size() + c];
            const double got = data(row, static_cast<Eigen::Index>(s));
            if (std::abs(got - want) > 1e-6 * std::max(1e-12, std::abs(want))) {
                return std::format("{} sample {}: {} != {}", names[c].c_str(), s, got, want);
            }
        }
        ++compared;
    }
    return compared == eeg ? std::string() : std::format("{} EEG channels compared, not {}", compared, eeg);
}

std::filesystem::path python()
{
    const std::filesystem::path exe = mne::test::find_executable("python3");
    return exe.empty() ? mne::test::find_executable("python") : exe;
}

} // namespace

//=============================================================================================================
/**
 * Runs the built mne_acq next to the test binaries.
 */
class TestMneAcqTool
{
public:
    void initTestCase();
    void usageErrors();
    void listShowsSchemesAndSources();
    void infoShowsStreamsAndChannels();
    void infoFailsOnBadUri();
    void recordWritesTheSource();
    void recordFormats();
    void recordStopsOnTerminate();
    void recordFailsOnUnwritablePath();
    void streamPublishesLsl();
    void streamEndsWithTheSource();
    void streamPublishesBrainFlow();
    void viewShowsLiveTraces();
    void viewReportsUnwritableScreenshot();
};

//=============================================================================================================

void TestMneAcqTool::initTestCase()
{
    if (!std::filesystem::exists(mne::path_from_utf8(toolPath())) && !std::filesystem::exists(mne::path_from_utf8(toolPath() + std::string(".exe")))) {
        MNE_SKIP("mne_acq was not built");
    }
}

//=============================================================================================================

void TestMneAcqTool::usageErrors()
{
    MNE_COMPARE(runTool({}).exitCode, 1);
    MNE_COMPARE(runTool({std::string("frobnicate")}).exitCode, 1);
    MNE_COMPARE(runTool({std::string("info")}).exitCode, 1);
    MNE_COMPARE(runTool({std::string("record"), std::string("synthetic://")}).exitCode, 1);
    MNE_COMPARE(runTool({std::string("list"), std::string("--timeout"), std::string("-1")}).exitCode, 1);
    MNE_COMPARE(runTool({std::string("record"), std::string("synthetic://"), std::string("x.fif"),
                         std::string("--duration"), std::string("soon")})
                    .exitCode,
                1);
    const ToolResult noOutput = runTool({std::string("stream"), std::string("synthetic://")});
    MNE_COMPARE(noOutput.exitCode, 1);
    MNE_VERIFY(noOutput.err.contains(std::string("--lsl")));
    const std::string synthetic = std::string("synthetic://?duration=1&realtime=0");
    const std::string bf = std::string("--brainflow-multicast");
    MNE_COMPARE(runTool({std::string("stream"), synthetic, std::string("--lsl"), bf, std::string("225.1.1.1:6677")}).exitCode, 1);
    MNE_COMPARE(runTool({std::string("stream"), synthetic, bf, std::string("10.0.0.1:6677")}).exitCode, 1);
    MNE_COMPARE(runTool({std::string("stream"), synthetic, bf, std::string("225.1.1.1")}).exitCode, 1);
    MNE_COMPARE(runTool({std::string("stream"), synthetic, bf, std::string("225.1.1.1:6677"), std::string("--master-board"), std::string("x")}).exitCode, 1);
    MNE_COMPARE(runTool({std::string("stream"), synthetic, bf, std::string("225.1.1.1:6677"), std::string("--master-board"), std::string("99999")}).exitCode, 2);
    const ToolResult badSource = runTool({std::string("stream"), std::string("nope://x"), std::string("--lsl")});
    MNE_COMPARE(badSource.exitCode, 2);
    MNE_VERIFY(badSource.err.contains(std::string("nope://")));

    const ToolResult help = runTool({std::string("--help")});
    MNE_COMPARE(help.exitCode, 0);
    for (const char* command : {"list", "info", "record", "stream"}) {
        MNE_VERIFY2(help.out.contains(std::format("mne_acq {}", command)), command);
    }
}

//=============================================================================================================

void TestMneAcqTool::listShowsSchemesAndSources()
{
    const ToolResult list = runTool({std::string("list"), std::string("--timeout"), std::string("0.2")});
    MNE_COMPARE(list.exitCode, 0);
    for (const char* scheme : {"synthetic://", "fiff://", "lsl://", "brainflow://", "eego://", "natus://", "babymeg://", "rtserver://"}) {
        MNE_VERIFY2(list.out.contains(scheme), list.out);
    }
    // The synthetic source is always reachable.
    MNE_VERIFY2(sectionAfter(list.out, "Sources").contains(std::string("synthetic://")), list.out);
}

//=============================================================================================================

void TestMneAcqTool::infoShowsStreamsAndChannels()
{
    const ToolResult info = runTool({std::string("info"), std::string("synthetic://?eeg=3&sfreq=500")});
    MNE_COMPARE(info.exitCode, 0);
    MNE_VERIFY2(info.out.contains(std::string("backend   synthetic")), info.out);
    MNE_VERIFY2(info.out.contains(std::string("float32, 500 Hz")), info.out);
    for (const char* channel : {"EEG 001", "EEG 002", "EEG 003", "STI 014"}) {
        MNE_VERIFY2(info.out.contains(channel), info.out);
    }
    MNE_VERIFY(std::regex_search(info.out, std::regex("EEG 001\\s+EEG\\s+V")));
    MNE_VERIFY(std::regex_search(info.out, std::regex("STI 014\\s+stim")));
}

//=============================================================================================================

void TestMneAcqTool::infoFailsOnBadUri()
{
    const ToolResult unknown = runTool({std::string("info"), std::string("nope://x")});
    MNE_COMPARE(unknown.exitCode, 2);
    MNE_VERIFY(unknown.err.contains(std::string("nope://")));
    MNE_COMPARE(runTool({std::string("info"), std::string("fiff:///does/not/exist_raw.fif")}).exitCode, 2);
}


//=============================================================================================================

void TestMneAcqTool::recordWritesTheSource()
{
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string path = mne::utf8_from_path(dir.file_path("cli_raw.fif"));
    const std::string uri = "synthetic://?eeg=4&sfreq=1000&duration=2&realtime=0&seed=11";
    const ToolResult record = runTool({std::string("record"), uri, path});
    MNE_VERIFY2(record.exitCode == 0, (record.out + record.err));
    MNE_VERIFY2(record.out.contains(std::string("Recorded 2000 samples (0 lost)")), record.out);

    const std::string mismatch = compareRecording(path, uri, 2000, 4);
    MNE_VERIFY2(mismatch.empty(), mismatch);
}

//=============================================================================================================

void TestMneAcqTool::recordFormats()
{
    TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string uri = "synthetic://?eeg=4&fnirs=2&sfreq=1000&duration=2&realtime=0&seed=11";
    const std::string base = utf8_from_path(dir.file_path("signals"));
    MNE_COMPARE(runTool({"record", uri, base + ".edf", "--format", "fiff"}).exitCode, 1);
    const auto single = runTool({"record", uri, base, "--format", "brainvision"});
    MNE_VERIFY2(single.exitCode == 0, single.err);
    MNE_VERIFY(std::filesystem::exists(dir.file_path("signals.vhdr")));
    const auto dataset = runTool({"record", uri, base, "--format", "bids", "--subject", "42", "--task", "rest"});
    MNE_VERIFY2(dataset.exitCode == 0, dataset.err);
    MNE_VERIFY(dataset.out.contains("Recorded 2000 samples (0 lost)"));
    MNE_VERIFY(dataset.out.contains("Recorded 20 samples (0 lost)"));
    MNE_VERIFY(std::filesystem::exists(dir.file_path("signals/sub-42/ses-01/nirs/sub-42_ses-01_task-rest_nirs.snirf")));
}

//=============================================================================================================

void TestMneAcqTool::recordStopsOnTerminate()
{
#if defined(_WIN32)
    MNE_SKIP("no SIGTERM for a console program on Windows");
#else
    // Without --duration, record runs until the (endless, paced) source is stopped with SIGTERM or Ctrl+C
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string path = mne::utf8_from_path(dir.file_path("term_raw.fif"));
    const std::string uri = "synthetic://?eeg=2&sfreq=1000&seed=4";
    // The shell prints its process id and becomes mne_acq (exec), so that the test can send it SIGTERM
    mne::test::ChildProcess tool("/bin/sh", {"-c", "echo $$; exec \"$0\" \"$@\"", toolPath(), "record", uri, path});
    MNE_VERIFY(tool.wait_for_started() && tool.wait_for_output("\n", 20s));
    const std::string pidLine = tool.std_out();
    const std::int64_t pid = std::stoll(pidLine.substr(0, pidLine.find('\n')));
    const auto deadline = std::chrono::steady_clock::now() + 20s;
    while (!std::filesystem::exists(mne::path_from_utf8(path)) && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(20ms);
    }
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(path)));
    std::this_thread::sleep_for(500ms);
    static_cast<void>(mne::terminate_process(pid));
    MNE_VERIFY(tool.wait_for_finished(20000ms));
    const mne::ProcessResult finished = tool.result();
    const std::string out = outputText(finished.std_out);
    MNE_VERIFY2(finished.started && !finished.crashed && finished.exit_code == 0, (out + finished.std_err));
    std::smatch recorded;
    MNE_VERIFY2(std::regex_search(out, recorded, std::regex("Recorded (\\d+) samples \\(0 lost\\)")), out);
    const int samples = std::stoi(recorded[1].str());
    // Paced at 1000 Hz for at least the 0.5 s after the file appeared
    MNE_VERIFY2(samples >= 400, out);
    const std::string mismatch = compareRecording(path, uri + "&realtime=0&duration=" + std::to_string(samples / 1000 + 1), samples, 2);
    MNE_VERIFY2(mismatch.empty(), mismatch);
#endif
}


//=============================================================================================================

void TestMneAcqTool::recordFailsOnUnwritablePath()
{
    // The recorder creates missing directories, so the parent is a regular file instead.
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::filesystem::path blocker = dir.file_path("not_a_dir");
    MNE_VERIFY(touch(blocker));
    const ToolResult record = runTool({std::string("record"), std::string("synthetic://?duration=1&realtime=0"),
                                       mne::utf8_from_path(blocker) + std::string("/cli_raw.fif")});
    MNE_COMPARE(record.exitCode, 2);
    MNE_VERIFY(!record.err.empty());
}

//=============================================================================================================

void TestMneAcqTool::streamPublishesLsl()
{
    const std::string uri = "synthetic://?eeg=4&sfreq=1000&seed=5";
    const std::string name = std::format("mne_acq_cli_{}", epochMilliseconds());
    mne::test::ChildProcess tool(mne::path_from_utf8(toolPath()), {std::string("stream"), uri, std::string("--lsl"), std::string("--name"), name, std::string("--duration"), std::string("6")});
    MNE_VERIFY(tool.wait_for_started());

    const auto found = mne::resolve_stream("name", name, 10.0, 1);
    MNE_VERIFY2(!found.empty(), tool.std_err());
    MNE_COMPARE(found.front().channel_count(), 5);
    MNE_COMPARE(found.front().nominal_srate(), 1000.0);

    mne::LSLStreamInlet inlet(found.front());
    MNE_VERIFY(inlet.open_stream().ok());
    std::vector<std::vector<float>> received;
    const auto deadline = std::chrono::steady_clock::now() + 3s;
    while (received.size() < 500 && std::chrono::steady_clock::now() < deadline) {
        auto chunk = inlet.pull_chunk_float();
        received.insert(received.end(), chunk.begin(), chunk.end());
        std::this_thread::sleep_for(10ms);
    }
    inlet.close_stream();
    MNE_VERIFY2(received.size() >= 500, std::format("{}", received.size()));
    MNE_VERIFY(tool.wait_for_finished(20000ms));
    MNE_COMPARE(tool.result().exit_code, 0);
    MNE_VERIFY(tool.std_out().contains(std::string("Published")));

    // The inlet joins mid-stream: find its first sample in the seeded source, then compare all received samples.
    const Source source = readSource(uri + "&realtime=0&duration=10");
    std::vector<float> expected(source.values.begin(), source.values.end());
    const std::size_t channels = source.names.size();
    MNE_COMPARE(channels, std::size_t(5));
    const std::size_t total = expected.size() / channels;
    std::size_t offset = total;
    for (std::size_t s = 0; s + received.size() <= total; ++s) {
        if (std::equal(received.front().begin(), received.front().end(), expected.begin() + static_cast<std::ptrdiff_t>(s * channels))) {
            offset = s;
            break;
        }
    }
    MNE_VERIFY2(offset < total, "first received sample is not in the source");
    for (std::size_t s = 0; s < received.size(); ++s) {
        MNE_VERIFY(std::equal(received[s].begin(), received[s].end(),
                              expected.begin() + static_cast<std::ptrdiff_t>((offset + s) * channels)));
    }
}

//=============================================================================================================

void TestMneAcqTool::streamEndsWithTheSource()
{
    // Without --duration, stream publishes until the source ends: 1 s at 500 Hz, unpaced
    const std::string name = std::format("mne_acq_cli_end_{}", epochMilliseconds());
    const ToolResult stream = runTool({std::string("stream"), std::string("synthetic://?eeg=4&sfreq=500&duration=1&realtime=0"),
                                       std::string("--lsl"), std::string("--name"), name});
    MNE_VERIFY2(stream.exitCode == 0, (stream.out + stream.err));
    MNE_VERIFY2(stream.out.contains(std::format("LSL stream \"{}\" (5 channels, 500 Hz, float32)", name)), stream.out);
    MNE_VERIFY2(stream.out.contains(std::string("Published 500 samples")), stream.out);
}

//=============================================================================================================

void TestMneAcqTool::streamPublishesBrainFlow()
{
    const std::filesystem::path exe = python();
    if (exe.empty()) {
        MNE_SKIP("no python");
    }
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string received = mne::utf8_from_path(dir.file_path("brainflow.bin"));
    // A port of its own per run, so parallel runs on one host do not mix.
    const std::uint16_t portNumber = static_cast<std::uint16_t>(20000 + mne::current_process_id() % 20000);
    const std::string port = std::to_string(portNumber);
    if (!multicastLoopsBack("225.1.1.1", portNumber)) {
        MNE_SKIP("This host does not loop multicast back (BrainFlow's STREAMING_BOARD receives multicast only)");
    }
    mne::test::ChildProcess consumer(exe, {std::string(MNE_ACQ_BRAINFLOW_RECEIVE), std::string("225.1.1.1"), port, std::string("-1"), std::string("4"), received});
    MNE_VERIFY(consumer.wait_for_started());
    std::this_thread::sleep_for(1000ms); // the consumer joins the group before the first packet

    const std::string uri = "synthetic://?eeg=4&sfreq=250&seed=9";
    const ToolResult tool = runTool({std::string("stream"), uri,
                                     std::string("--brainflow-multicast"), std::string("225.1.1.1:") + port,
                                     std::string("--duration"), std::string("4")});
    MNE_VERIFY(consumer.wait_for_finished(60000ms));
    const mne::ProcessResult consumerRun = consumer.result();
    const std::string& consumerOut = consumerRun.std_out;
    if (consumerRun.exit_code == 2) {
        MNE_SKIP(std::string(mne::trimmed(consumerOut)));
    }
    MNE_VERIFY2(tool.exitCode == 0, (tool.out + tool.err));
    MNE_VERIFY2(tool.out.contains(std::string("as board -1 (Synthetic)")), tool.out);
    MNE_VERIFY2(consumerRun.exit_code == 0, (consumerOut + consumerRun.std_err));

    const auto read = mne::read_file_bytes(mne::path_from_utf8(received));
    MNE_VERIFY(read.has_value());
    const std::vector<std::byte>& bytes = *read;
    MNE_VERIFY(bytes.size() >= 16);
    std::int64_t shape[2] = {0, 0};
    std::memcpy(shape, bytes.data(), sizeof(shape));
    const auto rows = static_cast<std::size_t>(shape[0]);
    const auto count = static_cast<std::size_t>(shape[1]);
    MNE_COMPARE(rows, std::size_t(32));
    MNE_VERIFY2(count >= 250, std::format("{}", count));
    MNE_COMPARE(static_cast<std::size_t>(bytes.size()), 16 + rows * count * sizeof(double));
    std::vector<double> data(rows * count);
    std::memcpy(data.data(), bytes.data() + 16, data.size() * sizeof(double));
    const auto at = [&](std::size_t row, std::size_t sample) {
        return data[row * count + sample];
    };

    // STREAMING_BOARD joins mid-stream: locate its first sample by the EEG rows (microvolts), then compare all.
    const Source source = readSource(uri + "&realtime=0&duration=30");
    const std::size_t channels = source.names.size();
    MNE_COMPARE(channels, std::size_t(5));
    const std::size_t total = source.values.size() / channels;
    const auto expectedRow = [&](std::size_t sample, std::size_t c) {
        const double value = source.values[sample * channels + c];
        return c < 4 ? value * 1e6 : value; // EEG in volts, the stim channel without unit
    };
    std::size_t offset = total;
    for (std::size_t s = 0; s + count <= total && offset == total; ++s) {
        bool same = true;
        for (std::size_t c = 0; c < channels && same; ++c) {
            same = at(c + 1, 0) == expectedRow(s, c);
        }
        offset = same ? s : total;
    }
    MNE_VERIFY2(offset < total, "the first received sample is not in the source");
    int markers = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t sample = offset + i;
        for (std::size_t c = 0; c < channels; ++c) {
            if (at(c + 1, i) != expectedRow(sample, c)) {
                MNE_FAIL(std::format("sample {} channel {}: {} != {}", sample, c, at(c + 1, i), expectedRow(sample, c)));
            }
        }
        MNE_COMPARE(at(0, i), static_cast<double>(sample % 256));
        // STREAMING_BOARD fills the marker row from its own insert_marker(); triggers travel in the stim row.
        markers += at(5, i) != 0.0 ? 1 : 0;
        if (i > 0) {
            MNE_VERIFY(std::abs(at(30, i) - at(30, i - 1) - 1.0 / 250.0) < 1e-6);
        }
    }
    MNE_VERIFY2(markers > 0, "no trigger reached the stim row");
}

//=============================================================================================================

void TestMneAcqTool::viewShowsLiveTraces()
{
    MNE_COMPARE(runTool({std::string("view"), std::string("synthetic://"), std::string("--window"), std::string("0")}).exitCode, 1);
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string shot = mne::utf8_from_path(dir.file_path("view.png"));
    // The window is an SDL3 window where mne_viz_sdl is built, otherwise a Qt window; neither needs a display
    mne::ProcessOptions options;
    options.environment = viewEnvironment();
    options.timeout = std::chrono::milliseconds(60000);
    const mne::ProcessResult tool = mne::run_process(mne::path_from_utf8(toolPath()), std::vector<std::string>{std::string("view"), std::string("synthetic://?eeg=4&sfreq=500&seed=2"), std::string("--window"), std::string("2"), std::string("--duration"), std::string("2"), std::string("--screenshot"), shot}, options);
    MNE_VERIFY(tool.started && !tool.timed_out);
    const std::string out = outputText(tool.std_out);
    const std::string err = outputText(tool.std_err);
    if (tool.exit_code == 2 && err.contains(std::string("display library"))) {
        MNE_SKIP("mne_acq was built without a display library");
    }
    MNE_VERIFY2(tool.exit_code == 0, (out + err));
    std::smatch shown;
    MNE_VERIFY2(std::regex_search(out, shown, std::regex("Showed (\\d+) samples")), out);
    // Paced at 500 Hz for 2 s.
    MNE_VERIFY2(std::stoi(shown[1].str()) >= 500, out);
    const auto image = mne::RasterImage::load_png(mne::path_from_utf8(shot));
    MNE_VERIFY(image.has_value());
    MNE_COMPARE(std::pair(image->width(), image->height()), std::pair(1200, 700));

    const mne::ProcessResult bad = mne::run_process(mne::path_from_utf8(toolPath()), std::vector<std::string>{std::string("view"), std::string("nope://x")}, options);
    MNE_VERIFY(bad.started && !bad.timed_out);
    MNE_VERIFY(bad.exit_code == 2 || bad.std_err.contains(std::string("display library")));
}


//=============================================================================================================

void TestMneAcqTool::viewReportsUnwritableScreenshot()
{
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::filesystem::path blocker = dir.file_path("not_a_dir");
    MNE_VERIFY(touch(blocker));
    const ToolResult view = runView({std::string("synthetic://?eeg=2&sfreq=500&duration=0.5&realtime=0"), std::string("--screenshot"),
                                     mne::utf8_from_path(blocker) + std::string("/view.png")});
    if (view.exitCode == 2 && view.err.contains(std::string("display library"))) {
        MNE_SKIP("mne_acq was built without a display library");
    }
    MNE_COMPARE(view.exitCode, 2);
    MNE_VERIFY2(view.err.contains(std::string("cannot write")), view.err);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneAcqTool, MNE_TEST(usageErrors), MNE_TEST(listShowsSchemesAndSources), MNE_TEST(infoShowsStreamsAndChannels), MNE_TEST(infoFailsOnBadUri), MNE_TEST(recordWritesTheSource), MNE_TEST(recordFormats), MNE_TEST(recordStopsOnTerminate), MNE_TEST(recordFailsOnUnwritablePath), MNE_TEST(streamPublishesLsl), MNE_TEST(streamEndsWithTheSource), MNE_TEST(streamPublishesBrainFlow), MNE_TEST(viewShowsLiveTraces), MNE_TEST(viewReportsUnwritableScreenshot))
