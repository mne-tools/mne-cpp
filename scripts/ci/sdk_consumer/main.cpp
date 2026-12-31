//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Downstream consumer of an installed MNE-CPP SDK: acquire, filter, describe and store one second of data.
 *
 * Uses the components it is built with (MNE_CONSUMER_COMPONENTS in CMakeLists.txt), so that each SDK profile is
 * tested with its own: one second of the seeded synthetic source (acq) or of two sines, measurement info for it
 * (core), an event file written and read back (io), a 30 Hz zero-phase low-pass that keeps a 10 Hz sine and removes
 * a 60 Hz one as the closed form says (dsp), and the data as a source estimate written to an .stc file and
 * read back (inv). Exits non-zero when any step fails.
 */

#include <mne/core/core.h>
#include <mne/io/io.h>
#ifdef MNE_CONSUMER_ACQ
#include <mne/acq/acq.h>
#endif
#ifdef MNE_CONSUMER_DSP
#include <mne/dsp/dsp.h>
#include <mne/math/math.h>
#endif
#ifdef MNE_CONSUMER_INV
#include <mne/inv/inv.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>
#include <string>

namespace
{

constexpr double kSfreq = 250.0;
constexpr int kSamples = 250;

[[maybe_unused]] std::string number(double value)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.3g", value);
    return text;
}

bool check(bool ok, const char* step, const std::string& detail)
{
    std::printf("%s %s: %s\n", ok ? "OK    " : "FAILED", step, detail.c_str());
    return ok;
}

// One second of five channels: a 10 Hz sine plus a 60 Hz sine of a third of its amplitude, each scaled by a gain
[[maybe_unused]] Eigen::MatrixXd two_sines(double gain10, double gain60)
{
    Eigen::MatrixXd data(5, kSamples);
    for (Eigen::Index c = 0; c < data.rows(); ++c) {
        for (Eigen::Index s = 0; s < data.cols(); ++s) {
            const double t = static_cast<double>(s) / kSfreq;
            data(c, s) = gain10 * std::sin(2.0 * std::numbers::pi * 10.0 * t + 0.3 * static_cast<double>(c)) +
                gain60 * std::sin(2.0 * std::numbers::pi * 60.0 * t) / 3.0;
        }
    }
    return data;
}

#ifdef MNE_CONSUMER_DSP
// Gain of a zero-phase (forward and backward) digital Butterworth low-pass of the given order designed by the
// bilinear transform: the squared magnitude 1/(1 + (tan(pi f/fs)/tan(pi fc/fs))^(2 order))
double zero_phase_butterworth_gain(double f, double fc, int order, double fs)
{
    return 1.0 / (1.0 + std::pow(std::tan(std::numbers::pi * f / fs) / std::tan(std::numbers::pi * fc / fs), 2 * order));
}
#endif

} // namespace

int main()
{
    bool ok = true;

#ifdef MNE_CONSUMER_ACQ
    using namespace std::chrono_literals;
    auto device = mne::AcquisitionDevice::open("synthetic://?eeg=4&sfreq=250&duration=1&realtime=0&seed=3");
    if (!device) {
        std::fprintf(stderr, "open: %s\n", device.error().text().c_str());
        return EXIT_FAILURE;
    }
    auto reader = device->stream().reader(mne::StreamReader::ReadMode::Lossless);
    if (!reader || !device->start().ok()) {
        std::fprintf(stderr, "cannot start the source\n");
        return EXIT_FAILURE;
    }
    const auto info = reader->stream().info();
    const auto channels = reader->channelCount();
    Eigen::Matrix<double, Eigen::Dynamic, Eigen::Dynamic, Eigen::ColMajor> data(static_cast<Eigen::Index>(channels), kSamples);
    const auto samples = mne::StridedMatrixRef<double>::columnMajor(data.data(), channels, kSamples);
    const auto block = reader->read(samples, 5s);
    if (!block || block->samples != kSamples || block->lost != 0) {
        std::fprintf(stderr, "cannot read one second\n");
        return EXIT_FAILURE;
    }
    device->close();
    ok &= check(data.allFinite() && data.row(0).cwiseAbs().maxCoeff() > 0.0, "acq",
                std::to_string(data.rows()) + " channels from synthetic://");
    const double sfreq = info->sfreq;
#else
    const Eigen::MatrixXd data = two_sines(1.0, 1.0);
    const double sfreq = kSfreq;
#endif

    mne::Info fiffInfo;
    fiffInfo.sfreq = static_cast<float>(sfreq);
    fiffInfo.nchan = static_cast<int>(data.rows());
    ok &= check(fiffInfo.nchan == 5 && fiffInfo.sfreq == 250.0f, "core", std::to_string(fiffInfo.nchan) + " channels at 250 Hz");

    Eigen::MatrixXi eventRows(3, 3);
    eventRows << 25, 0, 1, 125, 0, 2, 200, 0, 1;
    const mne::Events events(eventRows);
    const auto written = mne::write_events_fif("sdk_consumer-eve.fif", events);
    const auto readBack = written ? mne::read_events_fif("sdk_consumer-eve.fif") : mne::Expected<mne::Events>(std::unexpected(written.error()));
    ok &= check(readBack && readBack->events == eventRows, "io", readBack ? "3 events written to and read from FIFF" : readBack.error().what());

#ifdef MNE_CONSUMER_DSP
    // Away from the edges a zero-phase filter scales each sine by its gain: 0.99989 at 10 Hz, 0.00100 at 60 Hz
    const auto sos = mne::IIRFilter::designButterworth(4, mne::IIRFilter::LowPass, 30.0, 0.0, sfreq);
    const auto filter = [&sos](const Eigen::MatrixXd& input) {
        const mne::MatrixView<const double> channelsByTime(input.data(), static_cast<std::size_t>(input.rows()), static_cast<std::size_t>(input.cols()));
        return mne::IIRFilter::applyZeroPhaseMatrix(channelsByTime, sos);
    };
    const auto filtered = filter(two_sines(1.0, 1.0));
    const Eigen::MatrixXd expected =
        two_sines(zero_phase_butterworth_gain(10.0, 30.0, 4, kSfreq), zero_phase_butterworth_gain(60.0, 30.0, 4, kSfreq));
    if (filtered.extent(0) != static_cast<std::size_t>(expected.rows()) || filtered.extent(1) != kSamples) {
        std::fprintf(stderr, "Unexpected filtered signal dimensions\n");
        return EXIT_FAILURE;
    }
    double filterError = 0.0;
    for (Eigen::Index s = kSamples / 4; s < kSamples / 4 + kSamples / 2; ++s) {
        for (Eigen::Index c = 0; c < expected.rows(); ++c) {
            const double error = std::abs(filtered[c, s] - expected(c, s));
            if (!std::isfinite(error)) {
                return EXIT_FAILURE;
            }
            filterError = std::max(filterError, error);
        }
    }
    ok &= check(filterError < 1e-5, "dsp", "30 Hz low-pass of 10 and 60 Hz sines against the closed form, error " + number(filterError));
    const auto filteredData = filter(data);
    ok &= check(filteredData.extent(0) == static_cast<std::size_t>(data.rows()) && filteredData.extent(1) == static_cast<std::size_t>(data.cols()) &&
                    std::all_of(filteredData.data_handle(), filteredData.data_handle() + filteredData.size(), [](double value) { return std::isfinite(value); }),
                "dsp", "every channel filtered");
#endif

#ifdef MNE_CONSUMER_INV
    std::vector<mne::VertexIndex> vertices;
    for (int v = 0; v < static_cast<int>(data.rows()); ++v) {
        vertices.emplace_back(v * 10);
    }
    const mne::SourceEstimate stc(data, vertices, 0.0f, static_cast<float>(1.0 / sfreq));
    const auto stored = stc.write("sdk_consumer.stc");
    const auto loaded = stored ? mne::SourceEstimate::read("sdk_consumer.stc")
                               : mne::Expected<mne::SourceEstimate>(std::unexpected(stored.error()));
    // An .stc file holds single-precision amplitudes
    const double stcError = loaded && loaded->data.rows() == data.rows() && loaded->data.cols() == data.cols()
        ? (loaded->data - data).cwiseAbs().maxCoeff() / data.cwiseAbs().maxCoeff()
        : 1.0;
    ok &= check(loaded && stcError < 1e-6 && loaded->vertices == vertices, "inv",
                loaded ? "source estimate written to and read from .stc, relative error " + number(stcError) : loaded.error().what());
#endif

    std::printf("%s\n", ok ? "OK" : "FAILED");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
