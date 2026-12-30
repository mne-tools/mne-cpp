//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_bad_channel_detector.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Unit tests for BadChannelDetector.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/dsp/artifacts/bad_channel_detector.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// HELPERS
//=============================================================================================================

namespace
{

/** Build an n_ch × n_samp matrix where all channels are correlated sinusoids. */
Matrix<double> make_sine_matrix(int nCh, int nSamp, double sFreq, double freqHz)
{
    Matrix<double> m(nCh, nSamp);
    for (int ch = 0; ch < nCh; ++ch) {
        double phase = ch * 0.1; // small phase offset so channels are distinct but correlated
        for (int t = 0; t < nSamp; ++t)
            m[ch, t] = std::sin(2.0 * std::numbers::pi * freqHz * t / sFreq + phase);
    }
    return m;
}

} // anonymous namespace

//=============================================================================================================

class TestDspBadChannelDetector
{
public:
    // ---- detectFlat ----
    void detectFlat_identifiesZeroChannel();
    void detectFlat_identifiesSubThresholdChannel();
    void detectFlat_leavesNormalChannelUnflagged();
    void detectFlat_allFlatReturnsAllIndices();

    // ---- detectHighVariance ----
    void detectHighVariance_identifiesNoisyChannel();
    void detectHighVariance_leavesNormalChannelsUnflagged();
    void detectHighVariance_equalPowerInDifferentOrders();
    void detectHighVariance_tooFewChannels_returnsEmpty();

    // ---- detectLowCorrelation ----
    void detectLowCorrelation_identifiesUncorrelatedChannel();
    void detectLowCorrelation_correlatedChannels_unflagged();
    void detectLowCorrelation_singleChannel_returnsEmpty();

    // ---- detect (combined) ----
    void detect_unionOfAllThree();
    void detect_noDefaults_clean_returnsEmpty();
    void detect_borrowedSamples();
    void detect_emptySamples();
};

//=============================================================================================================
// detectFlat tests
//=============================================================================================================

void TestDspBadChannelDetector::detectFlat_identifiesZeroChannel()
{
    const int nCh = 5, nSamp = 1000;
    auto data = make_sine_matrix(nCh, nSamp, 1000.0, 10.0);
    for (int t = 0; t < nSamp; ++t)
        data[2, t] = 0.0;

    auto bad = BadChannelDetector::detectFlat(data, 1e-10);
    MNE_VERIFY(std::ranges::contains(bad, 2));
    MNE_VERIFY(!std::ranges::contains(bad, 0));
}

//=============================================================================================================

void TestDspBadChannelDetector::detectFlat_identifiesSubThresholdChannel()
{
    const int nCh = 4, nSamp = 500;
    auto data = make_sine_matrix(nCh, nSamp, 1000.0, 10.0);
    // Channel 1 has PTP = 1e-15 < threshold 1e-13
    for (int t = 0; t < nSamp; ++t)
        data[1, t] = 1e-15 * t / (nSamp - 1);

    auto bad = BadChannelDetector::detectFlat(data, 1e-13);
    MNE_COMPARE(bad, std::vector<int>{1});
}

//=============================================================================================================

void TestDspBadChannelDetector::detectFlat_leavesNormalChannelUnflagged()
{
    const int nCh = 3, nSamp = 500;
    const auto data = make_sine_matrix(nCh, nSamp, 1000.0, 20.0);

    auto bad = BadChannelDetector::detectFlat(data, 1e-13);
    MNE_VERIFY(bad.empty());
}

//=============================================================================================================

void TestDspBadChannelDetector::detectFlat_allFlatReturnsAllIndices()
{
    const Matrix<double> data(4, 200);
    auto bad = BadChannelDetector::detectFlat(data, 1e-13);
    MNE_COMPARE(bad.size(), 4);
}

//=============================================================================================================
// detectHighVariance tests
//=============================================================================================================

void TestDspBadChannelDetector::detectHighVariance_identifiesNoisyChannel()
{
    const int nCh = 20, nSamp = 2000;
    // All channels: small sine (amplitude ~1e-12, representing fT)
    Matrix<double> data(nCh, nSamp);
    for (int ch = 0; ch < nCh; ++ch)
        for (int t = 0; t < nSamp; ++t)
            data[ch, t] = 1e-12 * std::sin(2.0 * std::numbers::pi * 10.0 * t / 1000.0);

    // Channel 5: large noise (1000x higher amplitude)
    for (int t = 0; t < nSamp; ++t)
        data[5, t] = 1e-9 * std::sin(2.0 * std::numbers::pi * 50.0 * t / 1000.0 + 0.7);

    auto bad = BadChannelDetector::detectHighVariance(data, 4.0);
    MNE_VERIFY(std::ranges::contains(bad, 5));
}

//=============================================================================================================

void TestDspBadChannelDetector::detectHighVariance_leavesNormalChannelsUnflagged()
{
    const int nCh = 10, nSamp = 1000;
    // All channels identical amplitude sine
    const auto data = make_sine_matrix(nCh, nSamp, 1000.0, 10.0);

    auto bad = BadChannelDetector::detectHighVariance(data, 4.0);
    MNE_VERIFY(bad.empty());
}

//=============================================================================================================

void TestDspBadChannelDetector::detectHighVariance_equalPowerInDifferentOrders()
{
    // All rows have zero mean and energy (2 + 2^-44) * amplitude². Only the order of the pairs differs.
    for (const double amplitude : {1.0, 0x1p-20, 0x1p-40}) {
        Matrix<double> data(20, 1027);
        for (int ch = 0; ch < 20; ++ch) {
            const int peak = ch < 10 ? 1 : (ch < 19 ? 129 : 1025);
            for (int t = 1; t < 1027; t += 2) {
                const double value = t == peak ? amplitude : amplitude * 0x1p-27;
                data[ch, t] = value;
                data[ch, t + 1] = -value;
            }
        }
        MNE_VERIFY(BadChannelDetector::detectHighVariance(data).empty());
        data[19, 1025] = amplitude * 1.000001;
        data[19, 1026] = -amplitude * 1.000001;
        MNE_COMPARE(BadChannelDetector::detectHighVariance(data), std::vector<int>{19});
    }
}

//=============================================================================================================

void TestDspBadChannelDetector::detectHighVariance_tooFewChannels_returnsEmpty()
{
    const auto data = make_sine_matrix(2, 500, 1000.0, 10.0);
    auto bad = BadChannelDetector::detectHighVariance(data, 4.0);
    MNE_VERIFY(bad.empty());
}

//=============================================================================================================
// detectLowCorrelation tests
//=============================================================================================================

void TestDspBadChannelDetector::detectLowCorrelation_identifiesUncorrelatedChannel()
{
    const int nCh = 10, nSamp = 2000;
    // All channels: correlated (same 10 Hz sine with small phase offsets)
    auto data = make_sine_matrix(nCh, nSamp, 1000.0, 10.0);

    // Over two whole seconds a 17 Hz sine is orthogonal to every 10 Hz channel.
    for (int t = 0; t < nSamp; ++t)
        data[4, t] = std::sin(2.0 * std::numbers::pi * 17.0 * t / 1000.0);

    auto bad = BadChannelDetector::detectLowCorrelation(data, 0.4, 3);
    MNE_VERIFY(std::ranges::contains(bad, 4));
}

//=============================================================================================================

void TestDspBadChannelDetector::detectLowCorrelation_correlatedChannels_unflagged()
{
    const int nCh = 8, nSamp = 2000;
    const auto data = make_sine_matrix(nCh, nSamp, 1000.0, 10.0);

    auto bad = BadChannelDetector::detectLowCorrelation(data, 0.4, 3);
    MNE_VERIFY(bad.empty());
}

//=============================================================================================================

void TestDspBadChannelDetector::detectLowCorrelation_singleChannel_returnsEmpty()
{
    const auto data = make_sine_matrix(1, 500, 1000.0, 10.0);
    auto bad = BadChannelDetector::detectLowCorrelation(data, 0.4, 3);
    MNE_VERIFY(bad.empty());
}

//=============================================================================================================
// Combined detect() tests
//=============================================================================================================

void TestDspBadChannelDetector::detect_unionOfAllThree()
{
    const int nCh = 12, nSamp = 2000;
    auto data = make_sine_matrix(nCh, nSamp, 1000.0, 10.0);

    for (int t = 0; t < nSamp; ++t) {
        data[0, t] = 0.0;
        data[6, t] = 1e3 * std::sin(2.0 * std::numbers::pi * 17.0 * t / 1000.0);
    }

    BadChannelDetector::Params p;
    p.dFlatThreshold = 1e-10;
    p.dVarZThresh = 4.0;
    p.dCorrThresh = 0.4;
    p.iNeighbours = 3;

    auto bad = BadChannelDetector::detect(data, p);

    // Both flagged channels must appear exactly once
    MNE_VERIFY(std::ranges::contains(bad, 0));
    MNE_VERIFY(std::ranges::contains(bad, 6));

    // No duplicates
    std::vector<int> sorted = bad;
    std::sort(sorted.begin(), sorted.end());
    auto it = std::unique(sorted.begin(), sorted.end());
    MNE_COMPARE(it, sorted.end());
}

//=============================================================================================================

void TestDspBadChannelDetector::detect_noDefaults_clean_returnsEmpty()
{
    // Completely clean data — all channels correlated, moderate amplitude
    const int nCh = 8, nSamp = 2000;
    const auto data = make_sine_matrix(nCh, nSamp, 1000.0, 10.0);

    BadChannelDetector::Params p;
    p.dFlatThreshold = 1e-13;
    p.dVarZThresh = 4.0;
    p.dCorrThresh = 0.4;

    auto bad = BadChannelDetector::detect(data, p);
    MNE_VERIFY(bad.empty());
}

//=============================================================================================================

void TestDspBadChannelDetector::detect_borrowedSamples()
{
    // Four samples, five channels each. Population SDs are 1, 2, 3, 4, 20 (median 3, MAD 1).
    constexpr std::array samples{2., 10., 0., 0., 50.,
                                 4., 6., 0., 8., 10.,
                                 2., 10., 6., 0., 50.,
                                 4., 6., 6., 8., 10.};
    const MatrixView<const double> data(samples.data(), 5, 4);
    MNE_COMPARE(BadChannelDetector::detectFlat(data, 4.0), std::vector<int>{0});
    MNE_COMPARE(BadChannelDetector::detectHighVariance(data), std::vector<int>{4});
    // Adjacent absolute correlations are 1, 0, 0, 1. A mean of exactly 0.5 is not below threshold.
    MNE_COMPARE(BadChannelDetector::detectLowCorrelation(data, 0.5, 1), std::vector<int>{2});
    MNE_COMPARE(BadChannelDetector::detectLowCorrelation(data, 0.75, std::numeric_limits<int>::max()), std::vector<int>{2});
    MNE_VERIFY(BadChannelDetector::detectLowCorrelation(data, 0.5, 0).empty());
    const BadChannelDetector::Params params{4.0, 4.0, 0.5, 1};
    MNE_COMPARE(BadChannelDetector::detect(data, params), (std::vector<int>{0, 2, 4}));
}

//=============================================================================================================

void TestDspBadChannelDetector::detect_emptySamples()
{
    const MatrixView<const double> empty(nullptr, 5, 0);
    MNE_VERIFY(BadChannelDetector::detect(empty).empty());
    const auto tooMany = static_cast<std::size_t>(std::numeric_limits<int>::max()) + 1;
    const MatrixView<const double> wide(nullptr, tooMany, 0);
    MNE_VERIFY_THROWS_EXCEPTION(std::length_error, BadChannelDetector::detect(wide));
}

//=============================================================================================================

MNE_TEST_MAIN(TestDspBadChannelDetector, MNE_TEST(detectFlat_identifiesZeroChannel), MNE_TEST(detectFlat_identifiesSubThresholdChannel), MNE_TEST(detectFlat_leavesNormalChannelUnflagged), MNE_TEST(detectFlat_allFlatReturnsAllIndices), MNE_TEST(detectHighVariance_identifiesNoisyChannel), MNE_TEST(detectHighVariance_leavesNormalChannelsUnflagged), MNE_TEST(detectHighVariance_equalPowerInDifferentOrders), MNE_TEST(detectHighVariance_tooFewChannels_returnsEmpty), MNE_TEST(detectLowCorrelation_identifiesUncorrelatedChannel), MNE_TEST(detectLowCorrelation_correlatedChannels_unflagged), MNE_TEST(detectLowCorrelation_singleChannel_returnsEmpty), MNE_TEST(detect_unionOfAllThree), MNE_TEST(detect_noDefaults_clean_returnsEmpty), MNE_TEST(detect_borrowedSamples), MNE_TEST(detect_emptySamples))
