//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Decode left versus right visual stimuli in the MNE sample MEG recording.
 *
 * Train two class centroids on the first 96 visual trials. Predict the last 48 from occipital gradiometers
 * alone, without using the stimulus code as a feature. Compare against a pre-stimulus decoder and an order
 * control that guesses the opposite of the previous known label. The recording nearly alternates left and
 * right: high accuracy on this single run is not evidence of generalization to new runs or participants.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/acq/acq.h>
#include <mne/acq/fiff/acq_fiff.h>
#include <mne/base/base.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <print>
#include <span>
#include <stdexcept>
#include <vector>

using namespace mne;

namespace
{
// MNE-Python 1.13.2: read_vectorview_selection(['Left-occipital', 'Right-occipital']), gradiometers only.
constexpr std::array sites{164, 171, 172, 173, 174, 191, 192, 193, 194, 203, 204, 211, 212, 213, 214, 231, 232, 233, 234, 243, 251, 252, 253, 254};
constexpr std::size_t sensors = 2 * sites.size();
constexpr std::size_t training = 96;
using Pattern = std::array<double, sensors>;

struct Trial
{
    std::size_t onset;
    int label;
};

struct Recording
{
    std::array<std::vector<double>, sensors> traces;
    std::vector<Trial> trials;
};

Recording read_visual_trials()
{
    const auto path = resource_path("data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    register_fiff_scheme();
    auto device = AcquisitionDevice::open(DeviceURI{"fiff", utf8_from_path(path), {{"realtime", "0"}, {"stim", "STI 014"}}}.toString());
    if (!device) {
        throw std::runtime_error("Install MNE-sample-data with sample_audvis_raw.fif before running this example.");
    }
    const auto stream = device->stream();
    const auto info = stream.info();
    if (!info || info->replayFirstSample != 25800 || info->sfreq != 600.614990234375) {
        throw std::runtime_error("Expected the original MNE sample recording and sample clock.");
    }
    std::vector<std::size_t> picks;
    for (int site : sites) {
        for (int coil : {2, 3}) {
            const auto name = std::format("MEG {}{}", site, coil);
            const auto channel = std::ranges::find(info->channels, name, &StreamChannelInfo::name);
            if (channel == info->channels.end() || channel->kind != StreamChannelKind::Meg || channel->unit != StreamUnit::TeslaPerMeter || channel->unitExponent != 0) {
                throw std::runtime_error("Expected a gradiometer in T/m: " + name);
            }
            picks.push_back(static_cast<std::size_t>(channel - info->channels.begin()));
        }
    }
    StreamReaderOptions options;
    options.gating = true;
    auto reader = stream.reader(StreamReader::ReadMode::Lossless, options);
    if (!reader || !device->start().ok()) {
        throw std::runtime_error("Could not start lossless FIFF replay.");
    }
    Recording recording;
    Matrix<double> block(info->channels.size(), 1024);
    for (;;) {
        auto view = reader->acquire(1, std::chrono::seconds(10), 1024);
        if (!view) {
            if (view.error().code() == StreamErrorCode::EndOfStream) {
                break;
            }
            throw std::runtime_error("Incomplete FIFF replay.");
        }
        const auto count = view->sampleCount();
        const auto target = StridedMatrixRef<double>::columnMajor(block.data_handle(), info->channels.size(), count);
        const bool valid = !view->lost() && view->firstSample() == recording.traces.front().size() && decode(*view, target).ok();
        for (std::size_t i = 0; i < view->events().size(); ++i) {
            const auto& event = view->events()[i];
            if (event.code == 3 || event.code == 4) {
                recording.trials.push_back({static_cast<std::size_t>(event.sample), event.code - 3});
            }
        }
        if (!reader->release(*view).ok() || !valid) {
            throw std::runtime_error("Lost samples or invalid calibration during replay.");
        }
        for (std::size_t row = 0; row < sensors; ++row) {
            auto& trace = recording.traces[row];
            for (std::size_t i = 0; i < count; ++i) {
                trace.push_back(block[picks[row], i]);
            }
        }
    }
    device->close();
    const auto& trials = recording.trials;
    if (trials.size() != 144 || trials.front().onset + 25800 != 28345 || trials[training].onset + 25800 != 113589 || trials.back().onset + 25800 != 154486 || recording.traces.front().size() != 166800) {
        throw std::runtime_error("Unexpected visual triggers or sample offsets.");
    }
    for (std::size_t i = 1; i < trials.size(); ++i) {
        if (trials[i].onset <= trials[i - 1].onset + 288) {
            throw std::runtime_error("Overlapping baseline and response supports.");
        }
    }
    return recording;
}

Pattern response(const Recording& recording, std::size_t onset)
{
    Pattern feature{};
    for (std::size_t row = 0; row < sensors; ++row) {
        const auto& trace = recording.traces[row];
        double baseline = 0;
        double evoked = 0;
        for (std::size_t i = onset - 60; i < onset; ++i) {
            baseline += trace[i];
        }
        // Nearest samples to 80 and 180 ms, both inclusive. The baseline excludes the stimulus.
        for (std::size_t i = onset + 48; i <= onset + 108; ++i) {
            evoked += trace[i];
        }
        feature[row] = evoked / 61 - baseline / 60;
        if (!std::isfinite(feature[row])) {
            throw std::runtime_error("Non-finite gradiometer sample in the trial window.");
        }
    }
    return feature;
}

using Confusion = std::array<int, 4>;

Confusion classify(const Recording& recording, std::size_t shift)
{
    std::array<Pattern, 2> centers{};
    std::array<int, 2> counts{};
    const std::span<const Trial> trials(recording.trials);
    for (const auto& trial : trials.first(training)) {
        const auto features = response(recording, trial.onset - shift);
        ++counts[trial.label];
        for (std::size_t row = 0; row < sensors; ++row) {
            centers[trial.label][row] += features[row];
        }
    }
    if (counts[0] != 49 || counts[1] != 47) {
        throw std::runtime_error("Unexpected training labels.");
    }
    for (int label : {0, 1}) {
        for (double& value : centers[label]) {
            value /= counts[label];
        }
    }
    Confusion matrix{};
    for (const auto& trial : trials.subspan(training)) {
        const auto features = response(recording, trial.onset - shift);
        const auto distance = [&](const Pattern& center) {
            double sum = 0;
            for (std::size_t row = 0; row < sensors; ++row) {
                const double residual = features[row] - center[row];
                sum += residual * residual;
            }
            return sum;
        };
        const int predicted = distance(centers[1]) < distance(centers[0]) ? 1 : 0;
        ++matrix[2 * trial.label + predicted];
    }
    return matrix;
}
} // namespace

int main()
{
    try {
        const auto recording = read_visual_trials();
        const auto visual = classify(recording, 0);
        const auto before = classify(recording, 120);
        int alternating = 0;
        for (std::size_t i = training; i < recording.trials.size(); ++i) {
            alternating += recording.trials[i].label != recording.trials[i - 1].label;
        }
        // Independent MNE-Python 1.13.2 get_data(), no projection or filtering; NumPy squared distances.
        const double first = response(recording, recording.trials[training].onset)[0] * 1e13;
        if (!std::isfinite(first) || std::abs(first - 22.0299895486) > 1e-6 || visual != Confusion{23, 1, 0, 24} || before != Confusion{17, 7, 14, 10} || alternating != 46) {
            std::println("Check MEG 1642 calibration ({:.9f} fT/cm), event order and held-out predictions.", first);
            return EXIT_FAILURE;
        }
        std::println("Actual rows, predicted columns (left, right): [{}, {}], [{}, {}].", visual[0], visual[1], visual[2], visual[3]);
        std::println("Balanced accuracy: {:.2f}%. Previous-label control: {}/48. One run only.", 50.0 * (visual[0] / 24.0 + visual[3] / 24.0), alternating);
        viz::BarChart chart;
        chart.set_title("Visual field decoding · 48 held-out MEG trials");
        chart.set_y_label("Correct trials");
        const int preStimulus = before[0] + before[3];
        const int correct = visual[0] + visual[3];
        chart.set_bars({std::format("Pre-stimulus · {}", preStimulus), std::format("Opposite previous label · {}", alternating), std::format("80–180 ms response · {}", correct)}, {preStimulus, alternating, correct});
        const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
        viz::FigureWriter::save(chart.render(900, 460, metrics, viz::Font{"", 0.0, 13.0}), "visual_field",
                                "The stimulus order nearly alternates. Guessing the opposite of the previous true label is only one trial behind the neural decoder. Neither test demonstrates generalization to other runs.");
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::println("{}", error.what());
        return EXIT_FAILURE;
    }
}
