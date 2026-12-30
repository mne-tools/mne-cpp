//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_resample.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Unit tests for Resample (polyphase sinc resampler).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/dsp/filter/resample.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <numeric>
#include <span>
#include <stdexcept>
#include <vector>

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

std::vector<double> make_sine(double freqHz, double sFreq, std::size_t nSamples)
{
    std::vector<double> v(nSamples);
    for (std::size_t i = 0; i < nSamples; ++i) {
        v[i] = std::sin(2.0 * std::numbers::pi * freqHz * static_cast<double>(i) / sFreq);
    }
    return v;
}

/** DFT magnitude at a single frequency bin (Hz). */
double dft_magnitude(std::span<const double> sig, double sFreq, double freqHz)
{
    double re = 0.0, im = 0.0;
    for (std::size_t n = 0; n < sig.size(); ++n) {
        const double angle = 2.0 * std::numbers::pi * freqHz * static_cast<double>(n) / sFreq;
        re += sig[n] * std::cos(angle);
        im -= sig[n] * std::sin(angle);
    }
    return std::sqrt(re * re + im * im) / static_cast<double>(sig.size());
}

double rms(std::span<const double> samples)
{
    return std::sqrt(std::inner_product(samples.begin(), samples.end(), samples.begin(), 0.0) / static_cast<double>(samples.size()));
}

} // anonymous namespace

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestDspResample
{
public:
    /** Output length = ceil(nIn * newRate / oldRate). */
    void outputLength_decimation();

    /** Output length for upsampling. */
    void outputLength_interpolation();

    /** Equal rates or rates that round to zero return the input unchanged. */
    void sameRate_returnsIdentity();

    /** A 4:1 decimation of a DC signal preserves the DC value. */
    void decimation_DCpreserved();

    /** A low-frequency sine survives 4:1 decimation (passband signal). */
    void decimation_passband_preserved();

    /** A high-frequency sine is suppressed by 4:1 decimation (anti-aliasing). */
    void decimation_stopband_attenuated();

    /** A 2:1 upsampling of a sine preserves the sinusoid frequency. */
    void interpolation_sinusoidPreserved();

    /** Rational ratio (600→250 Hz, i.e. 5/12) produces correct length and preserves low-freq content. */
    void rationalRatio_correctLengthAndContent();

    /** A subspan impulse stays aligned with the same instant in the output. */
    void interpolation_impulseAlignment();

    /** A one-point forward or inverse transform contains only the DC component. */
    void fft_singleSample();

    /** Empty input returns empty output. */
    void emptyInput_returnsEmpty();

    /** resampleMatrix() produces correct dimensions. */
    void resampleMatrix_dimensions();

    /** resampleMatrix() with picks only resamples selected rows. */
    void resampleMatrix_picks();
};

//=============================================================================================================

void TestDspResample::outputLength_decimation()
{
    // 4:1 decimation: 1000 → 250 Hz, 4096 samples → ceil(4096 * 250/1000) = 1024
    const int nIn = 4096;
    const std::size_t nExpected = 1024;
    const std::vector<double> sig(nIn);
    const auto out = Resample::resample(sig, 250.0, 1000.0);
    MNE_COMPARE(out.size(), nExpected);
}

//=============================================================================================================

void TestDspResample::outputLength_interpolation()
{
    // 4:1 upsampling: 250 → 1000 Hz, 256 samples → ceil(256 * 4) = 1024
    const int nIn = 256;
    const std::size_t nExpected = 1024;
    const std::vector<double> sig(nIn);
    const auto out = Resample::resample(sig, 1000.0, 250.0);
    MNE_COMPARE(out.size(), nExpected);
}

//=============================================================================================================

void TestDspResample::sameRate_returnsIdentity()
{
    const auto sig = make_sine(25.0, 1000.0, 512);
    MNE_COMPARE(Resample::resample(sig, 1000.0, 1000.0), sig);
    MNE_COMPARE(Resample::resample(sig, 250.0, 0.0001), sig);
}

//=============================================================================================================

void TestDspResample::decimation_DCpreserved()
{
    const int nIn = 4096;
    const double dcVal = 3.14;
    const std::vector<double> sig(nIn, dcVal);
    const auto out = Resample::resample(sig, 250.0, 1000.0);

    // Interior samples should be very close to dcVal (edges may have transients)
    constexpr std::size_t edge = 10;
    MNE_VERIFY(out.size() > 2 * edge);
    for (std::size_t i = edge; i + edge < out.size(); ++i) {
        MNE_VERIFY2(std::abs(out[i] - dcVal) < 0.01, "DC value not preserved after decimation");
    }
}

//=============================================================================================================

void TestDspResample::decimation_passband_preserved()
{
    // 10 Hz sine at 1000 Hz → decimate to 250 Hz
    // After decimation Nyquist is 125 Hz; 10 Hz is well within passband
    const double sFreqOld = 1000.0;
    const double sFreqNew = 250.0;
    const int nIn = 8192;
    const double freqHz = 10.0;

    const auto sig = make_sine(freqHz, sFreqOld, nIn);
    const auto out = Resample::resample(sig, sFreqNew, sFreqOld);

    // Magnitude at 10 Hz in decimated signal should be close to 0.5 (peak of sine / N ≈ 0.5)
    double mag = dft_magnitude(out, sFreqNew, freqHz);
    MNE_VERIFY2(mag > 0.3, std::format("Passband 10 Hz attenuated too much: mag={}", mag));
}

//=============================================================================================================

void TestDspResample::decimation_stopband_attenuated()
{
    // 200 Hz sine at 1000 Hz → decimate to 250 Hz
    // 200 Hz is above new Nyquist (125 Hz) → should be strongly attenuated
    const double sFreqOld = 1000.0;
    const double sFreqNew = 250.0;
    const int nIn = 8192;
    const double freqHz = 200.0;

    const auto sig = make_sine(freqHz, sFreqOld, nIn);
    const auto out = Resample::resample(sig, sFreqNew, sFreqOld);

    // The 200 Hz component should alias somewhere, but the anti-aliasing filter should suppress it.
    // Check RMS of output is much less than input RMS (input RMS ≈ 0.707)
    const double rmsOut = rms(out);
    const double rmsIn = rms(sig);
    MNE_VERIFY2(rmsOut < rmsIn * 0.05,
                std::format("Stopband not suppressed: rmsOut={}, rmsIn={}", rmsOut, rmsIn));
}

//=============================================================================================================

void TestDspResample::interpolation_sinusoidPreserved()
{
    // 5 Hz sine at 250 Hz, upsample to 1000 Hz
    const double sFreqOld = 250.0;
    const double sFreqNew = 1000.0;
    const int nIn = 1024;
    const double freqHz = 5.0;

    const auto sig = make_sine(freqHz, sFreqOld, nIn);
    const auto out = Resample::resample(sig, sFreqNew, sFreqOld);

    double mag = dft_magnitude(out, sFreqNew, freqHz);
    MNE_VERIFY2(mag > 0.3, std::format("5 Hz not preserved after upsampling: mag={}", mag));
}

//=============================================================================================================

void TestDspResample::rationalRatio_correctLengthAndContent()
{
    // 600 Hz → 250 Hz: ratio = 5/12 after GCD(250*1000, 600*1000) reduction
    const double sFreqOld = 600.0;
    const double sFreqNew = 250.0;
    const int nIn = 6000; // 10 s at 600 Hz
    // Expected: ceil(6000 * 250 / 600) = ceil(2500) = 2500
    const std::size_t nExpected = 2500;

    const auto sig = make_sine(20.0, sFreqOld, nIn);
    const auto out = Resample::resample(sig, sFreqNew, sFreqOld);

    MNE_COMPARE(out.size(), nExpected);

    // SciPy resample_poly(x, 5, 12, window=firwin(241, 1/12, window="hamming", scale=False)).
    // A 200 Hz input would alias onto 50 Hz at the new rate without anti-aliasing.
    const auto stop = make_sine(200.0, sFreqOld, nIn);
    const auto filtered = Resample::resample(stop, sFreqNew, sFreqOld);
    const double alias = dft_magnitude(filtered, sFreqNew, 50.0);
    MNE_VERIFY2(std::abs(alias - 0.0004041411675047016) < 1e-11, std::format("50 Hz alias: {}", alias));
    MNE_VERIFY(std::abs(dft_magnitude(out, sFreqNew, 20.0) - 0.49975672243748404) < 1e-11);

    // At 3/2 the kernel centre has unit gain, and the impulse moves from sample 600 to 900.
    MatrixXd impulse = MatrixXd::Zero(1, 1200);
    impulse(0, 600) = 1.0;
    const auto up = Resample::resampleMatrix(impulse, 300.0, 200.0);
    MNE_COMPARE(up.cols(), 1800);
    MNE_VERIFY(std::abs(up(0, 900) - 1.0) < 1e-14);
    MNE_VERIFY(std::abs(up(0, 901) - 0.40934016015968133) < 1e-14);
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, Resample::resample(sig, 250.0, 600.0, 0));
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, Resample::resample(sig, 250.0, 600.0, std::numeric_limits<int>::max()));
}

//=============================================================================================================

void TestDspResample::interpolation_impulseAlignment()
{
    constexpr std::array samples{9.0, 0.0, 1.0, 0.0, -9.0};
    const auto out = Resample::resample(std::span(samples).subspan(1, 3), 2.0, 1.0, 1);
    // The five-tap Hamming window has weight 0.54 at offsets ±1, where the scaled sinc is 2/pi.
    constexpr double side = 1.08 / std::numbers::pi;
    constexpr std::array expected{0.0, side, 1.0, side, 0.0, 0.0};
    MNE_COMPARE(out.size(), expected.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        MNE_VERIFY(std::abs(out[i] - expected[i]) < 1e-14);
    }
}

//=============================================================================================================

void TestDspResample::fft_singleSample()
{
    // A single unpadded observation is constant at every interpolated instant.
    MatrixXd point(2, 1);
    point << 3.5, -2.0;
    const auto up = Resample::resampleFft(point, 300.0, 100.0);
    MNE_COMPARE(up.cols(), 3);
    MNE_VERIFY(up.isApprox(point.replicate(1, 3)));

    // A one-bin inverse transform returns the mean of the padded signal in each channel.
    MatrixXd input(2, 3);
    input << 2, 4, 8, -1, 0, 1;
    const auto unpadded = Resample::resampleFft(input, 100.0, 400.0, 0);
    MNE_COMPARE(unpadded.cols(), 1);
    MNE_COMPARE(unpadded(0, 0), 14.0 / 3.0);
    MNE_COMPARE(unpadded(1, 0), 0.0);

    // Auto padding reflects the last interval, adding 12 and 2, respectively.
    const auto padded = Resample::resampleFft(input, 100.0, 400.0);
    MNE_COMPARE(padded.cols(), 1);
    MNE_COMPARE(padded(0, 0), 6.5);
    MNE_COMPARE(padded(1, 0), 0.5);
}

//=============================================================================================================

void TestDspResample::emptyInput_returnsEmpty()
{
    MNE_VERIFY(Resample::resample({}, 250.0, 1000.0).empty());
}

//=============================================================================================================

void TestDspResample::resampleMatrix_dimensions()
{
    const int nCh = 6, nIn = 4096;
    MatrixXd data = MatrixXd::Random(nCh, nIn);
    MatrixXd out = Resample::resampleMatrix(data, 250.0, 1000.0);

    MNE_COMPARE(out.rows(), nCh);
    MNE_COMPARE(out.cols(), 1024); // ceil(4096 * 250/1000)
}

//=============================================================================================================

void TestDspResample::resampleMatrix_picks()
{
    const int nCh = 4, nIn = 2048;
    const auto signal = make_sine(5.0, 1000.0, nIn);
    MatrixXd data(nCh, nIn);
    for (int ch = 0; ch < nCh; ++ch) {
        for (int i = 0; i < nIn; ++i) {
            data(ch, i) = (ch + 1) * signal[i];
        }
    }

    RowVectorXi picks(2);
    picks << 0, 2; // Only rows 0 and 2

    MatrixXd out = Resample::resampleMatrix(data, 250.0, 1000.0, picks);

    MNE_VERIFY(out.row(0).norm() > 1.0);
    MNE_VERIFY(out.row(2).norm() > 1.0);
    const auto expected = Resample::resample(signal, 250.0, 1000.0);
    MNE_COMPARE(out.cols(), static_cast<Index>(expected.size()));
    for (Index i = 0; i < out.cols(); ++i) {
        MNE_VERIFY(std::abs(out(0, i) - expected[i]) < 1e-14);
        MNE_VERIFY(std::abs(out(2, i) - 3.0 * expected[i]) < 1e-14);
    }
    // Non-picked rows should be zero (as documented)
    MNE_VERIFY(out.row(1).norm() < 1e-10);
    MNE_VERIFY(out.row(3).norm() < 1e-10);
}

//=============================================================================================================

MNE_TEST_MAIN(TestDspResample, MNE_TEST(outputLength_decimation), MNE_TEST(outputLength_interpolation), MNE_TEST(sameRate_returnsIdentity), MNE_TEST(decimation_DCpreserved), MNE_TEST(decimation_passband_preserved), MNE_TEST(decimation_stopband_attenuated), MNE_TEST(interpolation_sinusoidPreserved), MNE_TEST(rationalRatio_correctLengthAndContent), MNE_TEST(interpolation_impulseAlignment), MNE_TEST(fft_singleSample), MNE_TEST(emptyInput_returnsEmpty), MNE_TEST(resampleMatrix_dimensions), MNE_TEST(resampleMatrix_picks))
