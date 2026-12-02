//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    LSL library: publish a stream, discover it and receive its samples over loopback.
 *
 * An outlet publishes a 3-channel stream; an inlet connected to it on
 * 127.0.0.1 must receive every pushed sample in order. Discovery by name is
 * checked when multicast is available. A second outlet publishes one second of
 * a 3-channel signal in chunks, which must arrive unchanged; with
 * MNE_CPP_FIGURE_DIR set, published and received samples are written as a
 * figure. Exits non-zero on any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/lsl/lsl_stream_discovery.h>
#include <mne/lsl/lsl_stream_info.h>
#include <mne/lsl/lsl_stream_inlet.h>
#include <mne/lsl/lsl_stream_outlet.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <numbers>
#include <print>
#include <string_view>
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

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    bool ok = true;

    //! [lsl_stream_outlet_usage]
    LSLStreamInfo info("ex_lsl_eeg", "EEG", 3, 250.0, LSLChannelFormat::Float32, "ex_lsl"); // name, type, channels, Hz
    LSLStreamOutlet outlet(info);                                                           // starts serving immediately
    //! [lsl_stream_outlet_usage]

    //! [lsl_channel_description_usage]
    LSLStreamInfo described("ex_lsl_labelled", "EEG", 2, 250.0, LSLChannelFormat::Float32, "ex_lsl_labelled");
    described.set_channels({{"Fz", "EEG", "microvolts"}, {"Cz", "EEG", "microvolts"}}); // sent with the full info
    LSLStreamOutlet labelled(described);
    //! [lsl_channel_description_usage]
    LSLStreamInfo labelledSource = labelled.info();
    labelledSource.set_data_host("127.0.0.1");
    LSLStreamInlet labelledInlet(labelledSource);
    const LSLStreamInfo full = labelledInlet.info(); // the full info, fetched from the outlet once
    ok &= expect(full.channels().size() == 2 && full.channels()[0].label == "Fz" && full.channels()[1].unit == "microvolts",
                 "LSLChannelDescription: labels and units travel with the stream's full info");
    ok &= expect(outlet.info().name() == "ex_lsl_eeg" && outlet.info().channel_count() == 3 && outlet.info().nominal_srate() == 250.0 && outlet.info().data_port() > 0 && !outlet.info().uid().empty(),
                 std::format("LSLStreamInfo: 3 channels at 250 Hz, served on port {}", outlet.info().data_port()));

    //! [lsl_stream_inlet_usage]
    LSLStreamInfo source = outlet.info(); // normally an entry of resolve_stream("name", "ex_lsl_eeg")
    source.set_data_host("127.0.0.1");
    LSLStreamInlet inlet(source);
    inlet.open_stream();
    QElapsedTimer clock;
    clock.start();
    while (!outlet.have_consumers() && clock.elapsed() < 5000) { // samples pushed before the outlet accepts the inlet are not delivered
        QThread::msleep(5);
    }
    outlet.push_sample({1.0f, 2.0f, 3.0f});
    outlet.push_chunk({{4.0f, 5.0f, 6.0f}, {7.0f, 8.0f, 9.0f}});

    std::vector<std::vector<float>> received;
    clock.restart();
    while (received.size() < 3 && clock.elapsed() < 5000) {
        QThread::msleep(20);
        for (const std::vector<float>& sample : inlet.pull_chunk<float>()) { // one vector per sample
            received.push_back(sample);
        }
    }
    inlet.close_stream();
    //! [lsl_stream_inlet_usage]
    ok &= expect(received == std::vector<std::vector<float>>({{1.0f, 2.0f, 3.0f}, {4.0f, 5.0f, 6.0f}, {7.0f, 8.0f, 9.0f}}),
                 std::format("LSLStreamInlet received {} of 3 samples in order", received.size()));

    //! [lsl_resolve_stream_usage]
    const std::vector<LSLStreamInfo> found = resolve_stream("name", "ex_lsl_eeg", 1.5); // multicast discovery
    //! [lsl_resolve_stream_usage]
    if (found.empty()) {
        std::println("  skip  resolve_stream (multicast discovery not available here)");
    } else {
        ok &= expect(found.front().uid() == outlet.info().uid() && found.front().data_port() == outlet.info().data_port(),
                     "resolve_stream finds the outlet by name");
    }

    // One second of a 3-channel signal (5 Hz sine, 2 Hz square wave, ramp), published in chunks of 25 samples
    constexpr int kSamples = 250;
    constexpr int kChunk = 25;
    constexpr double kRate = 250.0;
    LSLStreamInfo signalInfo("ex_lsl_signal", "EEG", 3, kRate, LSLChannelFormat::Float32, "ex_lsl_signal");
    LSLStreamOutlet signalOutlet(signalInfo);
    LSLStreamInfo signalSource = signalOutlet.info();
    signalSource.set_data_host("127.0.0.1");
    LSLStreamInlet signalInlet(signalSource);
    signalInlet.open_stream();
    clock.restart();
    while (!signalOutlet.have_consumers() && clock.elapsed() < 5000) {
        QThread::msleep(5);
    }
    std::vector<std::vector<float>> published;
    published.reserve(kSamples);
    for (int n = 0; n < kSamples; ++n) {
        const double t = n / kRate;
        published.push_back({static_cast<float>(std::sin(2.0 * std::numbers::pi * 5.0 * t)), std::fmod(t, 0.5) < 0.25 ? 1.0f : -1.0f,
                             static_cast<float>(2.0 * t - 1.0)});
    }
    for (int first = 0; first < kSamples; first += kChunk) {
        signalOutlet.push_chunk(std::vector<std::vector<float>>(published.begin() + first, published.begin() + first + kChunk));
    }
    std::vector<std::vector<float>> arrived;
    arrived.reserve(kSamples);
    clock.restart();
    while (arrived.size() < published.size() && clock.elapsed() < 5000) {
        QThread::msleep(20);
        for (const std::vector<float>& sample : signalInlet.pull_chunk<float>()) {
            arrived.push_back(sample);
        }
    }
    signalInlet.close_stream();
    ok &= expect(arrived == published, std::format("LSLStreamInlet received {} of {} published samples unchanged", arrived.size(), published.size()));

    if (mne::viz::FigureWriter::enabled()) {
        // Each channel offset by 3; received samples dashed in black over the published ones
        using namespace mne::viz;
        LineChart chart;
        chart.set_title("Published and received samples over loopback");
        chart.set_x_label("time (s)");
        chart.set_y_label("channel value + offset");
        const std::array<const char*, 3> names{"5 Hz sine", "2 Hz square wave", "ramp"};
        std::vector<double> times;
        times.reserve(published.size());
        for (std::size_t n = 0; n < published.size(); ++n) {
            times.push_back(static_cast<double>(n) / kRate);
        }
        std::array<std::vector<double>, 3> receivedTraces;
        for (std::size_t ch = 0; ch < names.size(); ++ch) {
            const double offset = 3.0 * static_cast<double>(names.size() - 1 - ch);
            std::vector<double> sent;
            sent.reserve(published.size());
            for (const std::vector<float>& sample : published) {
                sent.push_back(offset + sample[ch]);
            }
            receivedTraces[ch].reserve(arrived.size());
            for (const std::vector<float>& sample : arrived) {
                receivedTraces[ch].push_back(sample.size() > ch ? offset + sample[ch] : offset);
            }
            chart.add_series(times, sent, std::format("published: {}", names[ch]));
        }
        for (std::size_t ch = 0; ch < receivedTraces.size(); ++ch) {
            chart.add_series(times, receivedTraces[ch], ch == 0 ? "received" : "", Color{0, 0, 0}, LineStyle::Dash);
        }
        const FontTextMetrics metrics(FontLibrary::shared());
        FigureWriter::save(chart.render(900, 450, metrics, Font{"", 0.0, 13.0}), "published_received",
                           std::format("The {} samples of three channels published by an LSL outlet in chunks of {} (coloured) and the {} samples an "
                                       "inlet receivedTraces over 127.0.0.1 (dashed black), which lie on top of them.",
                                       published.size(), kChunk, arrived.size()));
    }

    std::println("{}", ok ? "All lsl checks passed." : "lsl checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
