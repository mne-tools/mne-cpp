//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Audio output from the engine: a real-time graph plays EEG on a clocked mne_acq output stream.
 *
 * synthetic:// produces EEG with an alpha rhythm in real time; a SignalOutput node plays it, scaled to audio
 * units, on simulated-audio://, a software audio device whose clock thread plays one period of 8 ms at a time and
 * writes every played frame into a file. The node never waits for the device: a margin of silence absorbs the
 * graph's jitter, blocks without space would be dropped and frames the graph did not deliver in time are played
 * as zeros. The device reports the jitter of its clock (p50, p99, p99.9) and the underruns. Exits non-zero if
 * samples were lost. With MNE_CPP_FIGURE_DIR set, the played signal is written there as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <memory>
#include <print>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

/** A status number of the device, -1 if it has none. */
double status(AcquisitionDevice& device, std::string_view id)
{
    const auto value = device.read(id);
    if (!value) {
        return -1.0;
    }
    if (const auto* number = std::get_if<double>(&*value)) {
        return *number;
    }
    const auto* count = std::get_if<std::int64_t>(&*value);
    return count ? static_cast<double>(*count) : -1.0;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    bool ok = true;
    const std::filesystem::path played = std::filesystem::temp_directory_path() / std::format("ex_engine_audio_output_{}.f32", std::random_device()());

    //! [engine_signal_output]
    // The output: one channel at the rate of the EEG, periods of 8 ms, every played frame into a file; the clock
    // thread runs with real-time priority where the system allows it
    register_simulated_audio_scheme(); // once per program, before the first simulated-audio:// URI is opened
    const std::string uri = "simulated-audio://" + played.string() + "?channels=1&sfreq=1000&period=8&buffer=1024";
    auto device = AcquisitionDevice::open(uri + "&priority=realtime");
    if (!device || !device->start().ok()) {
        device = AcquisitionDevice::open(uri);
    }
    if (!device || (device->state() != DeviceState::Running && !device->start().ok())) {
        std::println("cannot start {}", uri);
        return EXIT_FAILURE;
    }

    // The graph: two seconds of EEG in real time, played at 1 V per 100 uV with 30 ms of margin
    auto source = StreamSource::open("synthetic://?eeg=1&stim=0&sfreq=1000&block=10&duration=2");
    if (!source) {
        std::println("{}", source.error().message);
        return EXIT_FAILURE;
    }
    auto output = std::make_shared<SignalOutput>(device->findStream("audio"), SignalOutput::Settings{.gain = 1e4, .output = {.lead_samples = 30}});
    NodeGraph graph;
    graph.add("eeg", *source).add("audio", output).connect("eeg", "audio");
    auto compiled = CompiledGraph::compile(graph, {.block_size = 10});
    if (!compiled || !BlockExecutor(*compiled).run()) {
        return EXIT_FAILURE;
    }
    //! [engine_signal_output]

    // The device plays what is still in the stream, then stops
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (8.0 * status(*device, "output/periods") - status(*device, "output/underrun_frames") < 2030.0 && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    device->stop();

    const double periods = status(*device, "output/periods");
    ok &= expect(output->dropped_samples() == 0 && output->written_samples() == 2000,
                 std::format("{} samples played, {} dropped", output->written_samples(), output->dropped_samples()));
    std::println("  output jitter of the device clock over {:.0f} periods: p50 {:.1f} us, p99 {:.1f} us, p99.9 {:.1f} us, max {:.1f} us", periods,
                 status(*device, "output/jitter_p50"), status(*device, "output/jitter_p99"), status(*device, "output/jitter_p999"),
                 status(*device, "output/jitter_max"));
    std::println("  {:.0f} frames played as zeros: before the first block and while the graph was late by more than the margin",
                 status(*device, "output/underrun_frames"));

    // What the device played, from its file
    std::vector<float> frames;
    {
        std::ifstream file(played, std::ios::binary | std::ios::ate);
        frames.resize(static_cast<std::size_t>(file.tellg()) / sizeof(float));
        file.seekg(0);
        file.read(reinterpret_cast<char*>(frames.data()), static_cast<std::streamsize>(frames.size() * sizeof(float)));
    }
    std::error_code removed;
    std::filesystem::remove(played, removed);
    ok &= expect(static_cast<double>(frames.size()) == 8.0 * periods, std::format("the file holds the {} frames the device played", frames.size()));

    std::vector<double> seconds(frames.size());
    std::vector<double> amplitude(frames.size());
    for (std::size_t i = 0; i < frames.size(); ++i) {
        seconds[i] = static_cast<double>(i) / 1000.0;
        amplitude[i] = frames[i];
    }
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    viz::LineChart chart;
    chart.set_title("EEG played on simulated-audio:// by the engine, periods of 8 ms");
    chart.set_x_label("device time (s)");
    chart.set_y_label("output (full scale 1)");
    chart.add_series(seconds, amplitude, "played frames, zeros where the graph had not delivered", viz::Color{70, 130, 180});
    viz::FigureWriter::save(chart.render(900, 460, metrics, font), "played_audio",
                            std::format("What the device clock played, period by period: silence until the first block and its margin, then "
                                        "the EEG; p99 jitter of the clock {:.0f} us.",
                                        status(*device, "output/jitter_p99")));

    std::println("{}", ok ? "All audio output checks passed." : "audio output checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
