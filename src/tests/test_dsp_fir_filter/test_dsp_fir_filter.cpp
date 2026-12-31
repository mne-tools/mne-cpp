//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_fir_filter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Unit tests for FIRFilter — the discoverable façade over FilterKernel.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/dsp/filter/filter_design.h>
#include <mne/dsp/filter/fir_filter.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/dsp/filter/parks_mcclellan.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <complex>
#include <numbers>
#include <format>
#include <vector>
#include <algorithm>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// HELPERS
//=============================================================================================================

namespace
{

/**
 * @brief Compute the power of a signal in a frequency band [fLow, fHigh] Hz using a simple DFT.
 */
double bandPower(const RowVectorXd& sig, double sFreq, double fLow, double fHigh)
{
    const int N = static_cast<int>(sig.size());
    double power = 0.0;

    for (int k = 0; k < N / 2; ++k) {
        double freq = static_cast<double>(k) * sFreq / static_cast<double>(N);
        if (freq < fLow || freq > fHigh)
            continue;

        double re = 0.0, im = 0.0;
        for (int n = 0; n < N; ++n) {
            double angle = 2.0 * std::numbers::pi * k * n / static_cast<double>(N);
            re += sig(n) * std::cos(angle);
            im -= sig(n) * std::sin(angle);
        }
        power += (re * re + im * im) / static_cast<double>(N * N);
    }
    return power;
}

/**
 * @brief Generate a sine wave at the given frequency.
 */
RowVectorXd makeSine(double freqHz, double sFreq, int nSamples)
{
    RowVectorXd v(nSamples);
    for (int i = 0; i < nSamples; ++i)
        v(i) = std::sin(2.0 * std::numbers::pi * freqHz * i / sFreq);
    return v;
}

} // anonymous namespace

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestDspFIRFilter
{
public:
    //=========================================================================================================
    /** design() returns a FilterKernel with the correct order. */
    void filterOrder_isPreserved();

    //=========================================================================================================
    /** apply() returns a vector of the same length as the input. */
    void apply_preservesLength();

    //=========================================================================================================
    /** applyZeroPhase() returns a vector of the same length as the input. */
    void applyZeroPhase_preservesLength();

    //=========================================================================================================
    /** applyZeroPhaseMatrix() returns a matrix with the same dimensions as the input. */
    void applyZeroPhaseMatrix_preservesDimensions();

    //=========================================================================================================
    /** Low-pass filter passes frequencies below cutoff and attenuates above. */
    void lowPass_frequencySelectivity();

    //=========================================================================================================
    /** High-pass filter passes frequencies above cutoff and attenuates below. */
    void highPass_frequencySelectivity();

    //=========================================================================================================
    /** Band-pass filter passes the band and attenuates outside it. */
    void bandPass_frequencySelectivity();

    //=========================================================================================================
    /** applyZeroPhaseMatrix() with vecPicks only filters the specified rows. */
    void applyZeroPhaseMatrix_picks_onlyFiltersSelectedRows();

    //=========================================================================================================
    /** applyZeroPhaseMatrix() with empty picks filters all rows. */
    void applyZeroPhaseMatrix_emptyPicks_filtersAllRows();

    //=========================================================================================================
    /** ParksMcClellan design method produces a valid kernel. */
    void design_parksMcClellan_producesValidKernel();

    /** Each Parks-McClellan pass type meets its bands; tap counts outside 9..256 are clamped. */
    void parksMcClellan_passTypes_data();
    void parksMcClellan_passTypes();

    void response_matchesBinomialFilter();

    /** firwin2 and filterDataZeroDouble equal scipy.signal.firwin2 and mne.filter.filter_data. */
    void firwin2_matchesScipy();
    void filterDataZeroDouble_matchesMnePython_data();
    void filterDataZeroDouble_matchesMnePython();
};

//=============================================================================================================
// TEST IMPLEMENTATIONS
//=============================================================================================================

void TestDspFIRFilter::response_matchesBinomialFilter()
{
    // H(w) = exp(-iw) cos²(w/2), one sample of delay. Exercise the FFT and direct grids.
    DesignedFilter filter;
    filter.sfreq = 64.0;
    filter.phase = FilterPhase::Linear;
    filter.fir = mne::Vector<double>(3);
    filter.fir[0] = filter.fir[2] = 0.25;
    filter.fir[1] = 0.5;
    for (int points : {5, 6}) {
        const auto response = filter_frequency_response(filter, points);
        MNE_COMPARE(response.frequencies.size(), static_cast<std::size_t>(points));
        MNE_COMPARE(response.magnitude.size(), response.frequencies.size());
        MNE_COMPARE(response.delay.size(), response.frequencies.size());
        for (std::size_t k = 0; k < response.frequencies.size(); ++k) {
            const double hz = 32.0 * static_cast<double>(k) / static_cast<double>(points - 1);
            const double gain = std::pow(std::cos(std::numbers::pi * hz / 64.0), 2);
            MNE_COMPARE(response.frequencies[k], hz);
            MNE_VERIFY(std::abs(response.magnitude[k] - gain) < 1e-14);
            MNE_COMPARE(response.delay[k], 1.0);
        }
    }
    const auto causal = filter_impulse_response(filter);
    MNE_COMPARE(causal.times.size(), 3u);
    MNE_COMPARE(causal.values.size(), 3u);
    MNE_COMPARE(causal.times[1], 1.0 / 64.0);
    MNE_COMPARE(causal.values[1], 0.5);

    filter.phase = FilterPhase::ZeroDouble;
    const auto impulse = filter_impulse_response(filter);
    const auto response = filter_frequency_response(filter, 5);
    MNE_COMPARE(response.magnitude[2], 0.25);
    MNE_COMPARE(response.delay[2], 0.0);
    mne::Matrix<double> signal(1, 17);
    signal[0, 8] = 1.0;
    const auto filtered = apply_filter(filter, signal);
    constexpr double weights[] = {1, 4, 6, 4, 1};
    MNE_COMPARE(impulse.values.size(), 5u);
    MNE_COMPARE(impulse.times.size(), 5u);
    for (int i = 0; i < 5; ++i) {
        MNE_COMPARE(impulse.times[i], (i - 2) / 64.0);
        MNE_COMPARE(impulse.values[i], weights[i] / 16.0);
        MNE_VERIFY(std::abs(filtered[0, 6 + i] - weights[i] / 16.0) < 1e-14);
    }
}

//=============================================================================================================

void TestDspFIRFilter::firwin2_matchesScipy()
{
    // Reference values produced by scipy.signal.firwin2(16, [0, 0.2, 0.3, 1.0], [1, 1, 0, 0], window="hann")[[0, 3, 7, 8, 15]]
    const double expected[] = {0.0, -0.00873571094037, 0.240768387452, 0.240768387452, 0.0};
    const int taps[] = {0, 3, 7, 8, 15};
    const RowVectorXd h = FIRFilter::firwin2(16, {0.0, 0.2, 0.3, 1.0}, {1.0, 1.0, 0.0, 0.0});
    MNE_COMPARE(h.size(), 16);
    for (int i = 0; i < 5; ++i)
        MNE_VERIFY2(std::abs(h(taps[i]) - expected[i]) < 1e-12, std::format("{:.12g}", h(taps[i])));
}

//=============================================================================================================

void TestDspFIRFilter::filterDataZeroDouble_matchesMnePython_data()
{
    // Reference values produced by mne.filter.filter_data(x, 100.0, 5, 20, None, "10s", 0.5, 0.5,
    // phase="zero-double", fir_window="hann" | "hamming", fir_design="firwin2") (mne 1.11), with t = np.arange(n) / 100
    // and x = np.sin(2 pi 8 t) + 0.5 np.sin(2 pi 30 t) + 0.3 t + 0.2 np.cos(2 pi 1.5 t):
    // sum |y|, then y[3], y[113], y[n // 2 + 7], y[n - 2]. The 1024-tap filter is shorter / longer than the data.
    mne::test::add_column<int>("n");
    mne::test::add_column<bool>("hamming");
    mne::test::add_column<std::vector<double>>("expected");
    mne::test::new_row("1200 samples") << 1200 << false << std::vector<double>{760.416254023, 1.00313539474, 0.24845613157, -0.368126558459, -0.119258490373};
    mne::test::new_row("700 samples") << 700 << false << std::vector<double>{442.540025113, 1.00313543814, 0.248460245928, -0.36768758107, -0.12477357814};
    mne::test::new_row("1200 samples, hamming") << 1200 << true << std::vector<double>{760.43763656, 1.00317665173, 0.248464568063, -0.368144974104, -0.11921357396};
}

//=============================================================================================================

void TestDspFIRFilter::filterDataZeroDouble_matchesMnePython()
{
    MNE_FETCH(int, n);
    MNE_FETCH(bool, hamming);
    MNE_FETCH(std::vector<double>, expected);

    MatrixXd x(1, n);
    for (int i = 0; i < n; ++i) {
        const double t = i / 100.0;
        x(0, i) = std::sin(2.0 * std::numbers::pi * 8.0 * t) + 0.5 * std::sin(2.0 * std::numbers::pi * 30.0 * t) + 0.3 * t + 0.2 * std::cos(2.0 * std::numbers::pi * 1.5 * t);
    }
    const MatrixXd y = FIRFilter::filterDataZeroDouble(x, 100.0, 5.0, 20.0, hamming ? FIRFilter::FirWindow::Hamming : FIRFilter::FirWindow::Hann);
    const double got[] = {y.cwiseAbs().sum(), y(0, 3), y(0, 113), y(0, n / 2 + 7), y(0, n - 2)};
    for (int i = 0; i < 5; ++i)
        MNE_VERIFY2(std::abs(got[i] - expected[i]) <= 1e-8 * std::max(1.0, std::abs(expected[i])),
                    std::format("value {}: {:.12g} vs mne {:.12g}", i, got[i], expected[i]));
}

void TestDspFIRFilter::filterOrder_isPreserved()
{
    const int order = 100;
    FilterKernel k = FIRFilter::design(order, FIRFilter::LowPass, 20.0, 0.0, 1000.0);
    MNE_COMPARE(k.filter_order(), order);
}

//=============================================================================================================

void TestDspFIRFilter::apply_preservesLength()
{
    const int N = 512;
    FilterKernel k = FIRFilter::design(64, FIRFilter::LowPass, 50.0, 0.0, 1000.0);

    RowVectorXd input = RowVectorXd::Random(N);
    RowVectorXd output = FIRFilter::apply(input, k);

    MNE_COMPARE(output.size(), N);
}

//=============================================================================================================

void TestDspFIRFilter::applyZeroPhase_preservesLength()
{
    const int N = 1024;
    FilterKernel k = FIRFilter::design(64, FIRFilter::HighPass, 10.0, 0.0, 500.0);

    RowVectorXd input = RowVectorXd::Random(N);
    RowVectorXd output = FIRFilter::applyZeroPhase(input, k);

    MNE_COMPARE(output.size(), N);
}

//=============================================================================================================

void TestDspFIRFilter::applyZeroPhaseMatrix_preservesDimensions()
{
    const int nCh = 8, nSamp = 512;
    FilterKernel k = FIRFilter::design(64, FIRFilter::BandPass, 1.0, 40.0, 500.0);

    MatrixXd data = MatrixXd::Random(nCh, nSamp);
    MatrixXd out = FIRFilter::applyZeroPhaseMatrix(data, k);

    MNE_COMPARE(out.rows(), nCh);
    MNE_COMPARE(out.cols(), nSamp);
}

//=============================================================================================================

void TestDspFIRFilter::lowPass_frequencySelectivity()
{
    // Signal: 5 Hz (pass) + 200 Hz (stop) at 1000 Hz sampling
    const double sFreq = 1000.0;
    const int nSamp = 4096;
    const double cutoff = 40.0;

    RowVectorXd sig = makeSine(5.0, sFreq, nSamp) + makeSine(200.0, sFreq, nSamp);

    FilterKernel k = FIRFilter::design(256, FIRFilter::LowPass, cutoff, 0.0, sFreq, 5.0, FIRFilter::Cosine);
    RowVectorXd filtered = FIRFilter::applyZeroPhase(sig, k);

    double passband = bandPower(filtered, sFreq, 0.0, cutoff - 5.0);
    double stopband = bandPower(filtered, sFreq, cutoff + 30.0, sFreq / 2.0);

    MNE_VERIFY2(passband > stopband * 10.0,
                std::format("LP: passband {} should >> stopband {}", passband, stopband));
}

//=============================================================================================================

void TestDspFIRFilter::highPass_frequencySelectivity()
{
    // Signal: 5 Hz (stop) + 200 Hz (pass) at 1000 Hz sampling
    const double sFreq = 1000.0;
    const int nSamp = 4096;
    const double cutoff = 40.0;

    RowVectorXd sig = makeSine(5.0, sFreq, nSamp) + makeSine(200.0, sFreq, nSamp);

    FilterKernel k = FIRFilter::design(256, FIRFilter::HighPass, cutoff, 0.0, sFreq, 5.0, FIRFilter::ParksMcClellan);
    RowVectorXd filtered = FIRFilter::applyZeroPhase(sig, k);

    double passband = bandPower(filtered, sFreq, cutoff + 30.0, sFreq / 2.0);
    double stopband = bandPower(filtered, sFreq, 0.0, cutoff - 10.0);

    MNE_VERIFY2(passband > stopband * 10.0,
                std::format("HP: passband {} should >> stopband {}", passband, stopband));
}

//=============================================================================================================

void TestDspFIRFilter::bandPass_frequencySelectivity()
{
    // Signal: 5 Hz (stop) + 40 Hz (pass) + 200 Hz (stop) at 1000 Hz sampling
    const double sFreq = 1000.0;
    const int nSamp = 4096;
    const double fLow = 20.0;
    const double fHigh = 80.0;

    RowVectorXd sig = makeSine(5.0, sFreq, nSamp) + makeSine(40.0, sFreq, nSamp) + makeSine(200.0, sFreq, nSamp);

    FilterKernel k = FIRFilter::design(256, FIRFilter::BandPass, fLow, fHigh, sFreq, 5.0, FIRFilter::ParksMcClellan);
    RowVectorXd filtered = FIRFilter::applyZeroPhase(sig, k);

    double passband = bandPower(filtered, sFreq, fLow + 5.0, fHigh - 5.0);
    double stopLow = bandPower(filtered, sFreq, 0.0, fLow - 10.0);
    double stopHigh = bandPower(filtered, sFreq, fHigh + 30.0, sFreq / 2.0);

    MNE_VERIFY2(passband > stopLow * 10.0,
                std::format("BP lower stop: passband {} vs stopLow {}", passband, stopLow));
    MNE_VERIFY2(passband > stopHigh * 10.0,
                std::format("BP upper stop: passband {} vs stopHigh {}", passband, stopHigh));
}

//=============================================================================================================

void TestDspFIRFilter::applyZeroPhaseMatrix_picks_onlyFiltersSelectedRows()
{
    const int nCh = 4, nSamp = 512;
    FilterKernel k = FIRFilter::design(64, FIRFilter::LowPass, 50.0, 0.0, 1000.0);

    // Use a constant signal so filtered == original (all-pass by content)
    MatrixXd data = MatrixXd::Ones(nCh, nSamp);
    MatrixXd orig = data;

    // Only filter row 1
    RowVectorXi picks(1);
    picks(0) = 1;
    MatrixXd out = FIRFilter::applyZeroPhaseMatrix(data, k, picks);

    // Rows 0, 2, 3 must be unchanged
    for (int ch : {0, 2, 3}) {
        MNE_VERIFY((out.row(ch) - orig.row(ch)).norm() < 1e-10);
    }
    // Shape preserved
    MNE_COMPARE(out.rows(), nCh);
    MNE_COMPARE(out.cols(), nSamp);
}

//=============================================================================================================

void TestDspFIRFilter::applyZeroPhaseMatrix_emptyPicks_filtersAllRows()
{
    // A pure-sinusoid input at the pass-band centre should survive; a stop-band sinusoid
    // should be attenuated in ALL rows when no picks are specified.
    const double sFreq = 1000.0;
    const int nCh = 3;
    const int nSamp = 2048;

    FilterKernel k = FIRFilter::design(256, FIRFilter::LowPass, 40.0, 0.0, sFreq, 5.0, FIRFilter::Cosine);

    // Each row is the same stop-band signal (200 Hz)
    MatrixXd data(nCh, nSamp);
    for (int ch = 0; ch < nCh; ++ch)
        data.row(ch) = makeSine(200.0, sFreq, nSamp);

    MatrixXd out = FIRFilter::applyZeroPhaseMatrix(data, k);

    for (int ch = 0; ch < nCh; ++ch) {
        double powerOut = out.row(ch).squaredNorm() / nSamp;
        double powerIn = data.row(ch).squaredNorm() / nSamp;
        // Stop-band signal should be strongly attenuated
        MNE_VERIFY2(powerOut < powerIn * 0.01,
                    std::format("Row {} not filtered: powerOut={} powerIn={}", ch, powerOut, powerIn));
    }
}

//=============================================================================================================

void TestDspFIRFilter::design_parksMcClellan_producesValidKernel()
{
    FilterKernel k = FIRFilter::design(128, FIRFilter::BandPass,
                                       1.0, 40.0, 600.0,
                                       3.0, FIRFilter::ParksMcClellan);
    MNE_COMPARE(k.filter_order(), 128);
    // Coefficient vector must be non-zero
    MNE_VERIFY(k.coefficients().norm() > 1e-12);
}

//=============================================================================================================

void TestDspFIRFilter::parksMcClellan_passTypes_data()
{
    // Frequencies normalized to Nyquist; pass and stop are checked at band centres away from the transitions
    mne::test::add_column<int>("type");
    mne::test::add_column<int>("taps");
    mne::test::add_column<double>("omega");
    mne::test::add_column<double>("bw");
    mne::test::add_column<std::vector<double>>("pass");
    mne::test::add_column<std::vector<double>>("stop");
    mne::test::new_row("lowpass") << int(ParksMcClellan::LPF) << 101 << 0.3 << 0.0 << std::vector<double>{0.0, 0.15} << std::vector<double>{0.6, 0.9};
    mne::test::new_row("highpass, even taps") << int(ParksMcClellan::HPF) << 100 << 0.5 << 0.0 << std::vector<double>{0.75, 0.95} << std::vector<double>{0.0, 0.2};
    mne::test::new_row("bandpass") << int(ParksMcClellan::BPF) << 121 << 0.5 << 0.2 << std::vector<double>{0.5} << std::vector<double>{0.05, 0.95};
    mne::test::new_row("notch, even taps") << int(ParksMcClellan::NOTCH) << 120 << 0.5 << 0.2 << std::vector<double>{0.05, 0.95} << std::vector<double>{0.5};
}

void TestDspFIRFilter::parksMcClellan_passTypes()
{
    MNE_FETCH(int, type);
    MNE_FETCH(int, taps);
    MNE_FETCH(double, omega);
    MNE_FETCH(double, bw);
    MNE_FETCH(std::vector<double>, pass);
    MNE_FETCH(std::vector<double>, stop);
    const auto passType = static_cast<ParksMcClellan::TPassType>(type);
    ParksMcClellan pm(taps, omega, bw, 0.1, passType);
    // High-pass and notch filters need a symmetric odd-length kernel
    const int expectedTaps = (passType == ParksMcClellan::HPF || passType == ParksMcClellan::NOTCH) && taps % 2 == 0 ? taps - 1 : taps;
    MNE_COMPARE(pm.coefficients.size(), Eigen::Index(expectedTaps));
    const auto gain = [](const Eigen::RowVectorXd& h, double w) {
        std::complex<double> sum = 0.0;
        for (Eigen::Index n = 0; n < h.size(); ++n)
            sum += h(n) * std::polar(1.0, -std::numbers::pi * w * static_cast<double>(n));
        return std::abs(sum);
    };
    for (double w : pass)
        MNE_VERIFY2(std::abs(gain(pm.coefficients, w) - 1.0) < 0.05, std::format("pass {}: {}", w, gain(pm.coefficients, w)));
    for (double w : stop)
        MNE_VERIFY2(gain(pm.coefficients, w) < 0.05, std::format("stop {}: {}", w, gain(pm.coefficients, w)));

    // Too few taps are raised to 9, too many lowered to 256; a default object holds no kernel
    const Eigen::RowVectorXd nine = ParksMcClellan(9, omega, bw, 0.1, passType).coefficients;
    MNE_COMPARE(ParksMcClellan(4, omega, bw, 0.1, passType).coefficients, nine);
    const Eigen::RowVectorXd many = ParksMcClellan(256, omega, bw, 0.1, passType).coefficients;
    MNE_COMPARE(ParksMcClellan(300, omega, bw, 0.1, passType).coefficients, many);
    MNE_COMPARE(ParksMcClellan().coefficients.size(), Eigen::Index(0));
}

//=============================================================================================================

MNE_TEST_MAIN(TestDspFIRFilter, MNE_TEST(filterOrder_isPreserved), MNE_TEST(apply_preservesLength), MNE_TEST(applyZeroPhase_preservesLength), MNE_TEST(applyZeroPhaseMatrix_preservesDimensions), MNE_TEST(lowPass_frequencySelectivity), MNE_TEST(highPass_frequencySelectivity), MNE_TEST(bandPass_frequencySelectivity), MNE_TEST(applyZeroPhaseMatrix_picks_onlyFiltersSelectedRows), MNE_TEST(applyZeroPhaseMatrix_emptyPicks_filtersAllRows), MNE_TEST(design_parksMcClellan_producesValidKernel), MNE_TEST_DATA(parksMcClellan_passTypes), MNE_TEST(firwin2_matchesScipy), MNE_TEST(response_matchesBinomialFilter), MNE_TEST_DATA(filterDataZeroDouble_matchesMnePython))
