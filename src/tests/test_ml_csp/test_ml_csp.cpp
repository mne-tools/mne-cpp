//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_csp.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Synthetic multichannel decoding tests for CSP and offline SSVEP CCA.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/math/matrix.h>
#include <mne/ml/decoding/csp.h>
#include <mne/ml/decoding/ssvep_p.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <random>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Helper: generate synthetic 2-class BCI epochs.
 */
static void generateBciData(std::vector<MatrixXd>& epochs,
                            VectorXi& y,
                            int nEpochsPerClass = 30,
                            int nChannels = 8,
                            int nTimes = 200)
{
    std::mt19937 rng(42);
    std::normal_distribution<double> noise(0.0, 1.0);

    const int nTotal = 2 * nEpochsPerClass;
    epochs.resize(static_cast<size_t>(nTotal));
    y.resize(nTotal);

    // Class 0: strong signal in channel 0
    // Class 1: strong signal in channel 7
    for (int i = 0; i < nTotal; ++i) {
        epochs[static_cast<size_t>(i)] = MatrixXd(nChannels, nTimes);
        for (int ch = 0; ch < nChannels; ++ch) {
            for (int t = 0; t < nTimes; ++t) {
                epochs[static_cast<size_t>(i)](ch, t) = noise(rng);
            }
        }

        if (i < nEpochsPerClass) {
            y(i) = 0;
            epochs[static_cast<size_t>(i)].row(0) *= 5.0;
        } else {
            y(i) = 1;
            epochs[static_cast<size_t>(i)].row(nChannels - 1) *= 5.0;
        }
    }
}

//=============================================================================================================

class TestMLCSP
{
public:
    void testConstruction();
    void testFitAndIsFitted();
    void testTransformAveragePower();
    void testTransformCspSpace();
    void testFitTransform();
    void testInverseTransform();
    void testClassSeparability();
    void testNotFittedThrows();
    void testMismatchedLabelsThrows();
    void testNonBinaryClassThrows();
    void testSsvepHarmonicsAndRank();
    void testSsvepFractionalClock();
    void testSsvepAbstentionAndBounds();
};

//=============================================================================================================

void TestMLCSP::testConstruction()
{
    CSP csp;
    MNE_VERIFY(!csp.isFitted());

    CSP csp2(6, CSP::TransformMode::CspSpace, false);
    MNE_VERIFY(!csp2.isFitted());
}

//=============================================================================================================

void TestMLCSP::testFitAndIsFitted()
{
    std::vector<MatrixXd> epochs;
    VectorXi y;
    generateBciData(epochs, y);

    CSP csp(4);
    csp.fit(epochs, y);
    MNE_VERIFY(csp.isFitted());

    MNE_COMPARE(csp.filters().rows(), 4);
    MNE_COMPARE(csp.filters().cols(), 8);
    MNE_COMPARE(csp.patterns().rows(), 8);
    MNE_COMPARE(csp.patterns().cols(), 4);
    MNE_COMPARE(csp.mean().size(), 4);
    MNE_COMPARE(csp.stddev().size(), 4);
}

//=============================================================================================================

void TestMLCSP::testTransformAveragePower()
{
    std::vector<MatrixXd> epochs;
    VectorXi y;
    generateBciData(epochs, y);

    CSP csp(4, CSP::TransformMode::AveragePower, true);
    csp.fit(epochs, y);

    MatrixXd features = csp.transform(epochs);
    MNE_COMPARE(features.rows(), static_cast<int>(epochs.size()));
    MNE_COMPARE(features.cols(), 4);

    // Log-transformed features should be finite
    MNE_VERIFY(features.allFinite());
}

//=============================================================================================================

void TestMLCSP::testTransformCspSpace()
{
    std::vector<MatrixXd> epochs;
    VectorXi y;
    generateBciData(epochs, y, 10, 8, 100);

    CSP csp(4, CSP::TransformMode::CspSpace);
    csp.fit(epochs, y);

    MatrixXd result = csp.transform(epochs);
    // CspSpace: (n_epochs * n_components, n_times)
    MNE_COMPARE(result.rows(), 20 * 4);
    MNE_COMPARE(result.cols(), 100);
}

//=============================================================================================================

void TestMLCSP::testFitTransform()
{
    std::vector<MatrixXd> epochs;
    VectorXi y;
    generateBciData(epochs, y);

    CSP csp(4);
    MatrixXd features = csp.fitTransform(epochs, y);
    MNE_VERIFY(csp.isFitted());
    MNE_COMPARE(features.rows(), static_cast<int>(epochs.size()));
    MNE_COMPARE(features.cols(), 4);
}

//=============================================================================================================

void TestMLCSP::testInverseTransform()
{
    std::vector<MatrixXd> epochs;
    VectorXi y;
    generateBciData(epochs, y);

    CSP csp(4, CSP::TransformMode::AveragePower, true);
    csp.fit(epochs, y);

    MatrixXd features = csp.transform(epochs);
    MatrixXd reconstructed = csp.inverseTransform(features);

    MNE_COMPARE(reconstructed.rows(), static_cast<int>(epochs.size()));
    MNE_COMPARE(reconstructed.cols(), 8); // n_channels
}

//=============================================================================================================

void TestMLCSP::testClassSeparability()
{
    std::vector<MatrixXd> epochs;
    VectorXi y;
    generateBciData(epochs, y, 30, 8, 200);

    CSP csp(4, CSP::TransformMode::AveragePower, true);
    csp.fit(epochs, y);
    MatrixXd features = csp.transform(epochs);

    // Class means should differ on first component
    double mean0 = 0.0, mean1 = 0.0;
    int n0 = 0, n1 = 0;
    for (int i = 0; i < y.size(); ++i) {
        if (y(i) == 0) {
            mean0 += features(i, 0);
            ++n0;
        } else {
            mean1 += features(i, 0);
            ++n1;
        }
    }
    mean0 /= n0;
    mean1 /= n1;

    MNE_VERIFY(std::abs(mean0 - mean1) > 0.1);
}

//=============================================================================================================

void TestMLCSP::testNotFittedThrows()
{
    CSP csp;
    std::vector<MatrixXd> epochs = {MatrixXd::Random(8, 100)};

    MNE_VERIFY_THROWS_EXCEPTION(std::runtime_error,
                                static_cast<void>(csp.transform(epochs)));
    MNE_VERIFY_THROWS_EXCEPTION(std::runtime_error,
                                static_cast<void>(csp.filters()));
    MNE_VERIFY_THROWS_EXCEPTION(std::runtime_error,
                                static_cast<void>(csp.patterns()));
}

//=============================================================================================================

void TestMLCSP::testMismatchedLabelsThrows()
{
    std::vector<MatrixXd> epochs = {MatrixXd::Random(8, 100),
                                    MatrixXd::Random(8, 100)};
    VectorXi y(3);
    y << 0, 1, 0;

    CSP csp;
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument,
                                csp.fit(epochs, y));
}

//=============================================================================================================

void TestMLCSP::testNonBinaryClassThrows()
{
    std::vector<MatrixXd> epochs = {MatrixXd::Random(8, 100),
                                    MatrixXd::Random(8, 100),
                                    MatrixXd::Random(8, 100)};
    VectorXi y(3);
    y << 0, 1, 2;

    CSP csp;
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument,
                                csp.fit(epochs, y));
}

//=============================================================================================================

void TestMLCSP::testSsvepHarmonicsAndRank()
{
    constexpr std::array frequencies{13.0, 10.0};
    mne::Matrix<double> window(4, 128);
    for (double phase : {0.0, 0.73, std::numbers::pi / 2}) {
        // Only a spatial combination cancels the 17 Hz term. Over one second the remaining
        // 20 and 23 Hz components are orthogonal, giving rho = 3 / hypot(3, 4) at harmonic two.
        for (std::size_t t = 0; t < 128; ++t) {
            const double x = 2.0 * std::numbers::pi * static_cast<double>(t) / 128.0;
            const double common = 3.0 * std::sin(20 * x + phase) + 4.0 * std::cos(23 * x);
            window[0, t] = 1e-6 * (common + 8.0 * std::sin(17 * x));
            window[1, t] = 1e-6 * (common - 8.0 * std::sin(17 * x));
            window[2, t] = -2.0 * window[0, t];
            window[3, t] = 0.1;
        }
        const auto result = mne::detail::score_ssvep(window, 25800, 128.0, frequencies, 2, 0.59);
        MNE_VERIFY(result && result->predicted == 1);
        MNE_COMPARE(result->rank, 2U);
        MNE_VERIFY(result->scores[0] < 1e-12);
        MNE_VERIFY(std::abs(result->scores[1] - 0.6) < 1e-12);
        const auto fundamental = mne::detail::score_ssvep(window, 25800, 128.0, frequencies, 1, 0.59);
        MNE_VERIFY(fundamental && !fundamental->predicted && fundamental->scores[1] < 1e-12);
        const auto strict = mne::detail::score_ssvep(window, 25800, 128.0, frequencies, 2, 0.61);
        MNE_VERIFY(strict && !strict->predicted && std::abs(strict->scores[1] - 0.6) < 1e-12);
    }
}

//=============================================================================================================

void TestMLCSP::testSsvepFractionalClock()
{
    constexpr std::int64_t begin = 9007199254740993LL;
    constexpr std::array frequencies{9.0, 11.75, 15.0};
    mne::Matrix<double> window(2, 53);
    for (std::size_t t = 0; t < 53; ++t) {
        const double x = 2.0 * std::numbers::pi * static_cast<double>(t) / 127.5;
        window[0, t] = std::sin(11.75 * x + 0.3) + 0.8 * std::cos(15 * x) + 4.0;
        window[1, t] = std::cos(23.5 * x - 0.7) - 0.4 * std::cos(15 * x) + std::sin(6 * x) - 2.0;
    }
    // NumPy 2.5.5, X = window.T, p = 2*pi*f*arange(53)[:,None]*arange(1,3)/127.5
    // q = lambda a: np.linalg.qr(a-a.mean(0))[0]
    // np.linalg.svd(q(X).T @ q(np.c_[np.sin(p),np.cos(p)]), compute_uv=False)[0]
    constexpr std::array expected{0.15479707490964703, 0.8163554231121978, 0.5993608922493308};
    const auto result = mne::detail::score_ssvep(window, begin, 127.5, frequencies, 2, 0.8);
    MNE_VERIFY(result && result->predicted == 1);
    MNE_COMPARE(result->begin, begin);
    MNE_COMPARE(result->end, begin + 53);
    MNE_COMPARE(result->sfreq, 127.5);
    MNE_COMPARE(result->scores.size(), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        MNE_VERIFY(std::abs(result->scores[i] - expected[i]) < 1e-12);
    }
}

//=============================================================================================================

void TestMLCSP::testSsvepAbstentionAndBounds()
{
    using mne::detail::score_ssvep;
    constexpr std::array frequencies{8.0, 16.0};
    mne::Matrix<double> window(1, 128);
    const auto flat = score_ssvep(window, 0, 128.0, frequencies, 2, 0.1);
    MNE_VERIFY(flat && !flat->predicted && flat->rank == 0 && flat->scores[0] == 0.0);
    for (std::size_t t = 0; t < 128; ++t) {
        window[0, t] = std::cos(std::numbers::pi * static_cast<double>(t) / 4.0);
    }
    const auto unique = score_ssvep(window, 0, 128.0, frequencies, 1, 1.0);
    MNE_VERIFY(unique && unique->predicted == 1);
    const auto shared = score_ssvep(window, 0, 128.0, frequencies, 2, 0.9);
    MNE_VERIFY(shared && !shared->predicted);
    MNE_COMPARE(shared->scores[0], 1.0);
    MNE_COMPARE(shared->scores[1], 1.0);

    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    MNE_VERIFY(!score_ssvep(window, -1, 128.0, frequencies, 1, 0.5));
    MNE_VERIFY(!score_ssvep(window, std::numeric_limits<std::int64_t>::max() - 127, 128.0, frequencies, 1, 0.5));
    MNE_VERIFY(!score_ssvep(window, 0, nan, frequencies, 1, 0.5));
    MNE_VERIFY(!score_ssvep(window, 0, 128.0, {}, 1, 0.5));
    MNE_VERIFY(!score_ssvep(window, 0, 128.0, std::array{8.0, 8.0}, 1, 0.5));
    MNE_VERIFY(!score_ssvep(window, 0, 128.0, std::array{0.0}, 1, 0.5));
    MNE_VERIFY(!score_ssvep(window, 0, 128.0, std::array{1e-20}, 1, 0.5));
    MNE_VERIFY(!score_ssvep(window, 0, 128.0, frequencies, 0, 0.5));
    MNE_VERIFY(!score_ssvep(window, 0, 128.0, frequencies, 4, 0.5)); // Last harmonic at Nyquist.
    for (double threshold : {0.0, 1.1, nan}) {
        MNE_VERIFY(!score_ssvep(window, 0, 128.0, frequencies, 1, threshold));
    }
    const mne::MatrixView<const double> tooShort(window.data_handle(), 1, 3);
    MNE_VERIFY(!score_ssvep(tooShort, 0, 128.0, frequencies, 1, 0.5));
    const mne::Matrix<double> tooLong(1, 16385);
    const mne::Matrix<double> tooManyChannels(129, 16);
    MNE_VERIFY(!score_ssvep(tooLong, 0, 128.0, frequencies, 1, 0.5));
    MNE_VERIFY(!score_ssvep(tooManyChannels, 0, 128.0, frequencies, 1, 0.5));
    MNE_VERIFY(!score_ssvep(window, 0, 512.0, frequencies, 9, 0.5));
    window[0, 8] = nan;
    MNE_VERIFY(!score_ssvep(window, 0, 128.0, frequencies, 1, 0.5));
}

//=============================================================================================================

MNE_TEST_MAIN(TestMLCSP, MNE_TEST(testConstruction), MNE_TEST(testFitAndIsFitted), MNE_TEST(testTransformAveragePower), MNE_TEST(testTransformCspSpace), MNE_TEST(testFitTransform), MNE_TEST(testInverseTransform), MNE_TEST(testClassSeparability), MNE_TEST(testNotFittedThrows), MNE_TEST(testMismatchedLabelsThrows), MNE_TEST(testNonBinaryClassThrows), MNE_TEST(testSsvepHarmonicsAndRank), MNE_TEST(testSsvepFractionalClock), MNE_TEST(testSsvepAbstentionAndBounds))
