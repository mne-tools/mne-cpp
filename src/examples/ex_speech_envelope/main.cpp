//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Reconstruct a speech-like envelope from simulated EEG using a backward temporal response model.
 *
 * This teaching example follows the stimulus reconstruction approach of O'Sullivan et al. (2015) and
 * Crosse et al. (2016). Two smooth synthetic envelopes drive two EEG channels with different delays.
 * Calibrate on one block and freeze the weights. In each later block compare the reconstruction with
 * both candidate envelopes. This is not real speech, word recognition or an intelligible audio decoder.
 * The filter needs 250 ms of future EEG; scoring a full block adds a separate observation delay.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <numeric>
#include <print>
#include <stdexcept>
#include <vector>

using namespace mne;

namespace
{
constexpr int rate = 64;
constexpr int samples = 20 * rate;
constexpr int firstLag = 3;
constexpr int lastLag = 16;
constexpr int warmup = 10;
constexpr int usable = samples - warmup - lastLag;
constexpr int lags = lastLag - firstLag + 1;

struct Block
{
    Matrix<double> eeg{2, samples}; // µV
    std::array<Vector<double>, 2> envelopes{Vector<double>(samples), Vector<double>(samples)};
};

Block simulate(int index, int attended)
{
    Block block;
    const auto& target = block.envelopes[attended];
    const auto& distractor = block.envelopes[1 - attended];
    for (int i = 0; i < samples; ++i) {
        const double t = static_cast<double>(index * samples + i) / rate;
        const double phase = 2 * std::numbers::pi * t;
        block.envelopes[0][i] = 1 + 0.45 * std::sin(phase * (2.13 + 0.001 * t)) + 0.18 * std::cos(phase * 4.07);
        block.envelopes[1][i] = 1 + 0.40 * std::sin(phase * (3.16 - 0.002 * t)) + 0.24 * std::cos(phase * 5.21);
        if (i >= warmup) {
            block.eeg[0, i] = target[i - 6] - 1 + 0.4 * (distractor[i - 9] - 1) + 0.29 * std::sin(phase * 9.31);
            block.eeg[1, i] = 0.4 * (target[i - 8] - 1) - 0.55 * (distractor[i - 10] - 1) + 0.31 * std::cos(phase * 7.27);
        }
    }
    return block;
}

// A column at stimulus sample t contains later EEG samples t + lag. No window crosses a block boundary.
Matrix<double> delayed_eeg(MatrixView<const double> eeg)
{
    Matrix<double> x(2 * lags, usable);
    for (int i = 0; i < usable; ++i) {
        for (int channel = 0; channel < 2; ++channel) {
            for (int lag = firstLag; lag <= lastLag; ++lag) {
                x[channel * lags + lag - firstLag, i] = eeg[channel, warmup + i + lag];
            }
        }
    }
    return x;
}

Matrix<double> train(const Block& calibration)
{
    using namespace linalg;
    const auto x = delayed_eeg(calibration.eeg.view());
    Matrix<double> target(usable, 1);
    for (int i = 0; i < usable; ++i) {
        target[i, 0] = calibration.envelopes[0][warmup + i] - 1;
    }
    auto gram = x * x.T();
    for (int i = 0; i < 2 * lags; ++i) {
        gram[i, i] += 2.0; // Fixed ridge penalty, in squared microvolts.
    }
    const auto rhs = x * target;
    Matrix<double> lower(2 * lags, 2 * lags), intermediate(2 * lags, 1), weights(2 * lags, 1);
    if (!cholesky(gram.view(), lower.view()) ||
        !triangular_matrix_matrix_left_solve(lower.view(), lower_triangle, explicit_diagonal, rhs.view(), intermediate.view())) {
        throw std::runtime_error("Could not factor the regularized EEG Gram matrix.");
    }
    const auto upper = lower.T();
    if (!triangular_matrix_matrix_left_solve(upper.view(), upper_triangle, explicit_diagonal, intermediate.view(), weights.view())) {
        throw std::runtime_error("Could not solve for the envelope filter.");
    }
    return weights.T();
}

double correlation(VectorView<const double> x, VectorView<const double> y)
{
    const double mx = std::accumulate(x.begin(), x.end(), 0.0) / usable;
    const double my = std::accumulate(y.begin(), y.end(), 0.0) / usable;
    double xx = 0, yy = 0, xy = 0;
    for (int i = 0; i < usable; ++i) {
        const double dx = x[i] - mx;
        const double dy = y[i] - my;
        xx += dx * dx;
        yy += dy * dy;
        xy += dx * dy;
    }
    if (!(xx > 0 && yy > 0)) {
        throw std::runtime_error("A constant envelope cannot be scored.");
    }
    return xy / std::sqrt(xx * yy);
}
} // namespace

int main()
{
    try {
        const auto decoder = train(simulate(0, 0));
        // Independent NumPy solve and corrcoef on the same valid support, not rounded accuracy alone.
        constexpr double expected[][2] = {{0.042408194874, 0.994152251089}, {0.999453550817, -0.010989798937}, {0.023674774977, 0.994310833295}, {0.999406763240, -0.018633762204}};
        for (int block = 1; block <= 4; ++block) {
            const auto test = simulate(block, block % 2);
            const auto prediction = decoder * delayed_eeg(test.eeg.view());
            const VectorView<const double> estimated(prediction.data_handle(), usable);
            std::array<double, 2> scores{};
            for (int stream = 0; stream < 2; ++stream) {
                scores[stream] = correlation(estimated, test.envelopes[stream].view().subspan(warmup, usable));
                if (!std::isfinite(scores[stream]) || std::abs(scores[stream] - expected[block - 1][stream]) > 1e-8) {
                    throw std::runtime_error("Check delay direction, centering and valid sample support against the reference.");
                }
            }
            const int choice = scores[1] > scores[0] ? 1 : 0;
            std::println("Block {}: r(A) = {:.4f}, r(B) = {:.4f}; selected {}", block, scores[0], scores[1], choice ? "B" : "A");
            if (block == 1) {
                std::vector<double> seconds, reconstructed, attended, ignored;
                for (int i = 0; i < 2 * rate; ++i) {
                    seconds.push_back(static_cast<double>(warmup + i) / rate);
                    reconstructed.push_back(estimated[i] + 1);
                    attended.push_back(test.envelopes[1][warmup + i]);
                    ignored.push_back(test.envelopes[0][warmup + i]);
                }
                viz::LineChart chart;
                chart.set_title("Simulated speech envelopes · first held-out block");
                chart.set_x_label("Time from block start (s)");
                chart.set_y_label("Envelope (relative amplitude)");
                chart.add_series(seconds, ignored, "Ignored A", viz::Color{139, 147, 160}, viz::LineStyle::Dot);
                chart.add_series(seconds, attended, "Attended B", viz::Color{22, 105, 174});
                chart.add_series(seconds, reconstructed, "Reconstructed", viz::Color{198, 80, 10}, viz::LineStyle::Dash);
                const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
                viz::FigureWriter::save(chart.render(960, 480, metrics, viz::Font{"", 0.0, 13.0}), "envelope",
                                        "The dashed reconstruction follows the attended synthetic envelope. Scoring uses all 1254 valid samples, not just the two seconds shown.");
            }
        }
        return EXIT_SUCCESS;
    } catch (const std::exception& error) {
        std::println("{}", error.what());
        return EXIT_FAILURE;
    }
}
