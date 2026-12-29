//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Compare frozen and adaptive thresholds on synthetic single-trial P300 peaks.
 *
 * Calibrate on one block, then predict before revealing each subsequent block's labels. Both classes drift
 * by 1.25 microvolts per block. This deliberately simple simulation illustrates evaluation order, not an
 * estimate of human performance. No hardware, presentation, trained model or dataset is required.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdlib>
#include <print>
#include <span>
#include <vector>

namespace
{
constexpr int kRate = 200;
constexpr int kOnset = kRate / 5;
constexpr int kResponse = kOnset + 3 * kRate / 10;
constexpr double kMicrovolt = 1e-6;

using Epoch = std::array<double, kRate>;
using Block = std::array<double, 4>;

Epoch simulate_epoch(double amplitude)
{
    Epoch volts{};
    for (int sample = 0; sample < kRate; ++sample) {
        const double distance = static_cast<double>(sample - kResponse) / (0.05 * kRate);
        volts[sample] = amplitude * std::exp(-0.5 * distance * distance);
    }
    return volts;
}

struct Decisions
{
    int hits = 0;
    int falseAlarms = 0;

    void score(const Block& peaks, double threshold, int target)
    {
        for (int trial = 0; trial < 4; ++trial) {
            if (peaks[trial] > threshold) {
                if (trial == target) {
                    ++hits;
                } else {
                    ++falseAlarms;
                }
            }
        }
    }
};
} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

int main()
{
    constexpr std::array targets{2, 0, 3, 1, 3, 2};
    std::vector<double> blocks, standards, oddballs, frozen, adaptive;
    Decisions fixedScore, updatedScore;
    double initial = 0.0;
    double threshold = 0.0;
    for (int block = 0; block < static_cast<int>(targets.size()); ++block) {
        const int target = targets[block];
        Block peaks{};
        for (int trial = 0; trial < 4; ++trial) {
            const double amplitude = ((trial == target ? 6.0 : 2.0) + 1.25 * block) * kMicrovolt;
            const auto epoch = simulate_epoch(amplitude);
            // The detector returns an index relative to the 200–500 ms search window, not to the stimulus.
            constexpr int begin = kOnset + kRate / 5;
            const auto found = mne::peak_finder(std::span(epoch).subspan(begin, 3 * kRate / 10));
            if (found.size() != 1 || begin + found.front().first != kResponse || std::abs(found.front().second - amplitude) > 1e-15) {
                std::println("Expected one positive peak 300 ms after the stimulus");
                return EXIT_FAILURE;
            }
            peaks[trial] = found.front().second;
        }
        if (block > 0) {
            fixedScore.score(peaks, initial, target);
            updatedScore.score(peaks, threshold, target);
            blocks.push_back(block);
            frozen.push_back(initial / kMicrovolt);
            adaptive.push_back(threshold / kMicrovolt);
        }
        // Only now use the labels to define the boundary for the next block.
        double standard = 0.0;
        for (int trial = 0; trial < 4; ++trial) {
            if (trial != target) {
                standard += peaks[trial] / 3.0;
            }
        }
        threshold = (standard + peaks[target]) / 2.0;
        if (block == 0) {
            initial = threshold;
        } else {
            standards.push_back(standard / kMicrovolt);
            oddballs.push_back(peaks[target] / kMicrovolt);
        }
    }
    std::println("Held out: 5 targets, 15 standards. Frozen: {} hits, {} false alarms. Adaptive: {} hits, {} false alarms.",
                 fixedScore.hits, fixedScore.falseAlarms, updatedScore.hits, updatedScore.falseAlarms);
    if (fixedScore.hits != 5 || fixedScore.falseAlarms != 12 || updatedScore.hits != 5 || updatedScore.falseAlarms != 0) {
        return EXIT_FAILURE;
    }
    using namespace mne::viz;
    LineChart chart;
    chart.set_title("Synthetic P300: decisions before each block update");
    chart.set_x_label("Held-out block");
    chart.set_y_label("Peak amplitude (µV)");
    chart.add_series(blocks, oddballs, "Target", Color{30, 94, 168});
    chart.add_series(blocks, standards, "Standard", Color{192, 92, 12});
    chart.add_series(blocks, frozen, "Frozen threshold", Color{87, 80, 106}, LineStyle::Dash);
    chart.add_series(blocks, adaptive, "Adaptive threshold", Color{0, 125, 94}, LineStyle::Dash);
    const FontTextMetrics metrics(FontLibrary::shared());
    FigureWriter::save(chart.render(920, 500, metrics, Font{"", 0.0, 13.0}), "p300_drift",
                       "The standard crosses the frozen 4 µV threshold in block 2. The boundary fitted on the previous block stays between the two simulated classes.");
    return EXIT_SUCCESS;
}
