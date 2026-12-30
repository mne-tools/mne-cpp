//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Causal streaming kernels of mne_dsp: minimum-phase FIR filtering, recursive covariance, rank-one updates.
 *
 * A real-time thread filters a synthetic recording block by block with the minimum-phase version of MNE-Python's
 * default band-pass, with denormals flushed to zero, and keeps a covariance with exponential forgetting of the
 * filtered data. Every streaming result is compared with its block-free reference over the whole recording: the
 * filter with fir_filter_causal(), the covariance with exponentially_weighted_covariance(); the inverse of the
 * covariance follows a new sample by a Sherman-Morrison update. Exits non-zero on any mismatch. With
 * MNE_CPP_FIGURE_DIR set, the impulse responses of the linear- and minimum-phase filters are written there.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/dsp/dsp.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdlib>
#include <format>
#include <numbers>
#include <print>
#include <random>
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

/** Index of the largest magnitude of @p h: where most of the impulse response arrives. */
Eigen::Index peak_of(const Eigen::RowVectorXd& h)
{
    Eigen::Index peak = 0;
    h.cwiseAbs().maxCoeff(&peak);
    return peak;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    constexpr double kSfreq = 1000.0;
    constexpr Eigen::Index kChannels = 8;
    constexpr Eigen::Index kSamples = 20000;
    constexpr Eigen::Index kBlock = 32;
    bool ok = true;

    // A 10 Hz rhythm in noise, with a slow drift the band-pass removes
    std::mt19937 generator(42); // NOLINT(bugprone-random-generator-seed): a fixed seed keeps the example reproducible
    std::normal_distribution<double> normal;
    Eigen::MatrixXd recording(kChannels, kSamples);
    for (Eigen::Index t = 0; t < kSamples; ++t) {
        const double seconds = static_cast<double>(t) / kSfreq;
        for (Eigen::Index c = 0; c < kChannels; ++c) {
            recording(c, t) = std::sin(2.0 * std::numbers::pi * 10.0 * seconds + 0.3 * static_cast<double>(c)) + 0.5 * normal(generator) + 5.0 * seconds;
        }
    }

    //! [denormal_flush_usage]
    // This thread processes blocks in real time: denormals are flushed to zero while the scope lives
    const DenormalFlushScope denormals;
    //! [denormal_flush_usage]

    //! [fir_stream_usage]
    // Prepare: the minimum-phase version of MNE-Python's 1-40 Hz band-pass; the filter allocates its history and,
    // for a kernel this long, its FFT plan and buffers once
    const Eigen::RowVectorXd linear = FIRFilter::designMne(kSfreq, 1.0, 40.0);
    const Eigen::RowVectorXd minimum = minimum_phase_fir(linear);
    FIRStreamFilter filter(minimum, static_cast<int>(kChannels), kBlock);

    // Process: block by block; allocates nothing
    Eigen::MatrixXd streamed = recording;
    for (Eigen::Index first = 0; first < kSamples; first += kBlock) {
        if (!filter.process(streamed.middleCols(first, std::min(kBlock, kSamples - first)))) {
            return EXIT_FAILURE;
        }
    }
    //! [fir_stream_usage]
    const Eigen::MatrixXd reference = fir_filter_causal(recording, minimum);
    const double filterError = (streamed - reference).cwiseAbs().maxCoeff() / reference.cwiseAbs().maxCoeff();
    ok &= expect(filterError < 1e-12, std::format("{} taps by FFT overlap-add in blocks of {} equal the causal convolution of the recording "
                                                  "(relative error {:.1e})",
                                                  minimum.size(), kBlock, filterError));
    ok &= expect(peak_of(minimum) < peak_of(linear) / 10,
                 std::format("minimum phase peaks after {:.0f} ms instead of {:.0f} ms", 1000.0 * static_cast<double>(peak_of(minimum)) / kSfreq,
                             1000.0 * static_cast<double>(peak_of(linear)) / kSfreq));
    std::println("  denormals flushed to zero on this thread: {}", denormals_flushed() ? "yes" : "no (the platform has no such mode)");

    //! [recursive_covariance_usage]
    // Exponential forgetting with a half-life of two seconds; the estimate allocates its buffers once
    const double decay = std::pow(0.5, 1.0 / (2.0 * kSfreq));
    RecursiveCovariance covariance(kChannels, kBlock, decay);
    for (Eigen::Index first = 0; first < kSamples; first += kBlock) {
        covariance.update(streamed.middleCols(first, std::min(kBlock, kSamples - first)));
    }
    Eigen::MatrixXd estimate = covariance.covariance();
    if (estimate.rows() != kChannels || estimate.cols() != kChannels) {
        return EXIT_FAILURE;
    }
    //! [recursive_covariance_usage]
    const Eigen::MatrixXd whole = exponentially_weighted_covariance(streamed, decay);
    const double covarianceError = (estimate - whole).cwiseAbs().maxCoeff() / whole.cwiseAbs().maxCoeff();
    ok &= expect(covarianceError < 1e-12,
                 std::format("recursive covariance of {} blocks equals the weighted covariance of the recording (relative error {:.1e})",
                             (kSamples + kBlock - 1) / kBlock, covarianceError));

    // Prepare the inverse once: if A = L Lᵀ then A⁻¹ = L⁻ᵀ L⁻¹.
    MatrixView<double> lower(estimate.data(), kChannels, kChannels);
    Matrix<double> identity(kChannels, kChannels), factor(kChannels, kChannels), inverseFactor(kChannels, kChannels);
    for (std::size_t i = 0; i < kChannels; ++i) {
        identity[i, i] = 1.0;
    }
    if (!linalg::cholesky(lower, factor.view()) ||
        !linalg::triangular_matrix_matrix_left_solve(factor, linalg::lower_triangle, linalg::explicit_diagonal, identity, inverseFactor.view())) {
        return EXIT_FAILURE;
    }
    Matrix<double> inverse = inverseFactor.T() * inverseFactor;
    Vector<double> work(kChannels);

    //! [rank_one_update_usage]
    // Add w x xᵀ to the covariance and update its inverse without allocating.
    const VectorView<const double> sample(streamed.col(kSamples - 1).data(), kChannels);
    if (!inverse_rank_one_update(inverse, 0.01, sample, work)) {
        return EXIT_FAILURE;
    }
    symmetric_rank_one_update(lower, 0.01, sample);
    //! [rank_one_update_usage]
    // Reflect the lower triangle before checking both sides of the diagonal.
    for (std::size_t j = 0; j < kChannels; ++j) {
        for (std::size_t i = 0; i < j; ++i) {
            lower[i, j] = lower[j, i];
        }
    }
    Matrix<double> product(kChannels, kChannels);
    if (!linalg::matrix_product(inverse, lower, product.view())) {
        return EXIT_FAILURE;
    }
    const double inverseError = (product - identity).norm();
    ok &= expect(inverseError < 1e-9, std::format("the updated inverse inverts the updated covariance (error {:.1e})", inverseError));

    // The figure: both impulse responses over their whole length
    const Eigen::Index shown = linear.size();
    std::vector<double> ms(static_cast<std::size_t>(shown));
    std::vector<double> linearTrace(ms.size());
    std::vector<double> minimumTrace(ms.size());
    for (std::size_t i = 0; i < ms.size(); ++i) {
        const auto k = static_cast<Eigen::Index>(i);
        ms[i] = 1000.0 * static_cast<double>(k) / kSfreq;
        linearTrace[i] = linear(k);
        minimumTrace[i] = minimum(k);
    }
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    viz::LineChart chart;
    chart.set_title(std::format("Impulse responses of the 1-40 Hz band-pass, {} taps at {:.0f} Hz", linear.size(), kSfreq));
    chart.set_x_label("time after the impulse (ms)");
    chart.set_y_label("tap weight");
    chart.add_series(ms, linearTrace, "linear phase (zero-phase offline filtering)", viz::Color{70, 130, 180});
    chart.add_series(ms, minimumTrace, "minimum phase (real time)", viz::Color{200, 60, 40});
    viz::FigureWriter::save(chart.render(900, 460, metrics, font), "minimum_phase_impulse_response",
                            std::format("The same magnitude response, causal: the minimum-phase filter (red) responds within {:.0f} ms, the "
                                        "linear-phase design (blue) only after {:.0f} ms, half its length.",
                                        1000.0 * static_cast<double>(peak_of(minimum)) / kSfreq,
                                        1000.0 * static_cast<double>(peak_of(linear)) / kSfreq));

    std::println("{}", ok ? "All streaming kernel checks passed." : "streaming kernel checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
