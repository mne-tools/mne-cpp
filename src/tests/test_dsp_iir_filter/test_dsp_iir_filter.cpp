//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_iir_filter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.10
 * @date     March, 2026
 * @brief    Unit tests for IIR order selection, SOS design and application.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <mne/dsp/filter/filter_design.h>
#include <mne/dsp/filter/iir_design.h>
#include <mne/dsp/filter/iir_filter.h>
#include <mne/dsp/raw_filter.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <format>
#include <iterator>
#include <limits>
#include <numbers>
#include <random>
#include <span>
#include <vector>

using namespace mne;

//=============================================================================================================
// Helper: compute power of a signal in a frequency band via DFT
static double band_power(std::span<const double> sig, double freqLow, double freqHigh, double fs)
{
    int N = static_cast<int>(sig.size());
    double power = 0.0;
    for (int k = 0; k < N / 2; ++k) {
        double freq = static_cast<double>(k) * fs / N;
        if (freq >= freqLow && freq <= freqHigh) {
            double re = 0.0, im = 0.0;
            for (int n = 0; n < N; ++n) {
                double angle = 2.0 * std::numbers::pi * k * n / N;
                re += sig[n] * std::cos(angle);
                im -= sig[n] * std::sin(angle);
            }
            power += (re * re + im * im) / (N * N);
        }
    }
    return power;
}

//=============================================================================================================

class TestDspIIRFilter
{
public:
    //=========================================================================
    // Design: section count
    //=========================================================================
    void lpDesign_sectionCount()
    {
        // Order 4 LP → 2 biquads
        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        MNE_COMPARE(sos.size(), 2);
    }

    void hpDesign_sectionCount()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::HighPass, 1.0, 0.0, 1000.0);
        MNE_COMPARE(sos.size(), 2);
    }

    void bpDesign_sectionCount()
    {
        // BP order 4 → 8 poles in 4 biquads, as scipy.signal.butter(4, [1, 40], "bandpass", output="sos")
        auto sos = IIRFilter::designButterworth(4, IIRFilter::BandPass, 1.0, 40.0, 1000.0);
        MNE_COMPARE(sos.size(), 4);
    }

    void bsDesign_sectionCount()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::BandStop, 49.0, 51.0, 1000.0);
        MNE_COMPARE(sos.size(), 4);
    }

    void oddOrderDesign_sectionCount()
    {
        // Order 3 LP → 1 biquad + 1 first-order (stored as biquad with b2=a2=0) = 2 sections
        auto sos = IIRFilter::designButterworth(3, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        MNE_COMPARE(sos.size(), 2);
    }

    void twoPassResponse_hasCenteredLags()
    {
        // H(z) = 0.5 / (1 - 0.5 z^-1). The forward-backward gain is |H|².
        DesignedFilter filter;
        filter.sfreq = 128.0;
        filter.sos = {{0.5, 0.0, 0.0, -0.5, 0.0}};
        filter.phase = FilterPhase::Zero;
        const auto response = filter_frequency_response(filter, 5);
        MNE_COMPARE(response.frequencies.size(), 5u);
        MNE_COMPARE(response.magnitude.size(), 5u);
        MNE_COMPARE(response.delay.size(), 5u);
        for (std::size_t k = 0; k < 5; ++k) {
            const double bin = static_cast<double>(k);
            const double omega = std::numbers::pi * bin / 4.0;
            MNE_COMPARE(response.frequencies[k], 16.0 * bin);
            MNE_COMPARE(response.magnitude[k], 0.25 / (1.25 - std::cos(omega)));
            MNE_COMPARE(response.delay[k], 0.0);
        }

        // The autocorrelation of the first three samples {1/2, 1/4, 1/8}, from lag -2 to +2.
        const auto impulse = filter_impulse_response(filter, 3);
        constexpr std::array expected{4.0, 10.0, 21.0, 10.0, 4.0};
        MNE_COMPARE(impulse.values.size(), expected.size());
        MNE_COMPARE(impulse.times.size(), expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i) {
            MNE_COMPARE(impulse.times[i], (static_cast<double>(i) - 2.0) / 128.0);
            MNE_COMPARE(impulse.values[i], expected[i] / 64.0);
        }
    }

    void minimumOrder_chebyshevIILowPass()
    {
        // MNE-Python 1.13.2 construct_iir_filter (cheby2, phase="forward"), SciPy 1.18.1 cheb2ord,
        // group_delay and sosfilt. The natural frequency of type II is the first -40 dB point, not the pass edge.
        constexpr double sfreq = 500.0;
        constexpr double nyquist = sfreq / 2.0;
        constexpr auto family = IirFamily::ChebyshevII;
        const auto design = iir_order(family, {40.0 / nyquist}, {80.0 / nyquist}, 1.0, 40.0);
        MNE_VERIFY(design && design->band == FilterBand::LowPass && design->wn.size() == 1);
        MNE_COMPARE(design->order, 5);
        const double criticalHz = design->wn.front() * nyquist;
        MNE_VERIFY(std::abs(criticalHz - 68.99552009993148) < 1e-10);

        const auto zpk = iirfilter_zpk(design->order, design->wn, design->band, family, 1.0, 40.0);
        MNE_VERIFY(zpk.has_value());
        const auto sos = zpk_to_sos(*zpk);
        const auto gainDb = [&](double hz) {
            return 20.0 * std::log10(std::abs(sos_response(sos, hz, sfreq)));
        };
        MNE_VERIFY(std::abs(gainDb(40.0) + 1.0) < 1e-10);
        MNE_VERIFY(std::abs(gainDb(criticalHz) + 40.0) < 1e-10);
        MNE_VERIFY(gainDb(80.0) <= -40.0);
        MNE_VERIFY(std::abs(sos_group_delay(sos, 20.0, sfreq) - 5.165396974165402) < 1e-9);

        // A 10 µV impulse at 34 ms peaks 12 ms later. Samples are in volts.
        std::array<double, 256> signal{};
        signal[17] = 10e-6;
        for (const auto& section : sos) {
            double s1 = 0.0;
            double s2 = 0.0;
            IIRFilter::runSection(section, signal.data(), std::ssize(signal), 1, s1, s2);
        }
        const auto peak = std::ranges::max_element(signal, {}, [](double v) { return std::abs(v); });
        MNE_COMPARE(peak - signal.begin(), 23);
        MNE_VERIFY(std::abs(*peak - 1.8596791159474437e-6) < 1e-16);
    }

    void minimumOrder_deepEllipticBandStop()
    {
        constexpr double sfreq = 500.0;
        constexpr double nyquist = sfreq / 2.0;
        constexpr auto family = IirFamily::Elliptic;
        const auto design = iir_order(family, {20.0 / nyquist, 120.0 / nyquist}, {40.0 / nyquist, 80.0 / nyquist}, 1.0, 160.0);
        MNE_VERIFY(design && design->band == FilterBand::BandStop && design->wn.size() == 2);
        // Equal transformed stop-edge magnitudes require the same product of warped pass and stop edges.
        // With the upper edge at 120 Hz this gives a low edge of 23.74524 Hz and elliptic order 8.75335.
        const auto warp = [](double hz) {
            return std::tan(std::numbers::pi * hz / sfreq);
        };
        const double lowerHz = sfreq / std::numbers::pi * std::atan(warp(40.0) * warp(80.0) / warp(120.0));
        MNE_COMPARE(design->order, 9);
        MNE_VERIFY(std::abs(design->wn[0] * nyquist - lowerHz) < 0.002);
        MNE_VERIFY(std::abs(design->wn[1] * nyquist - 120.0) < 0.002);

        const auto zpk = iirfilter_zpk(design->order, design->wn, design->band, family, 1.0, 160.0);
        MNE_VERIFY(zpk.has_value());
        const auto sos = zpk_to_sos(*zpk);
        for (double hz : {40.0, 60.0, 80.0}) {
            MNE_VERIFY(std::abs(sos_response(sos, hz, sfreq)) <= 1e-8);
        }
        for (double hz : {20.0, 120.0}) {
            MNE_VERIFY(std::abs(sos_response(sos, hz, sfreq)) >= std::pow(10.0, -1.0 / 20.0));
        }
    }

    void minimumOrder_rejectsInvalidSpecifications()
    {
        constexpr auto family = IirFamily::Butterworth;
        const auto invalid = [](const Expected<IirOrder>& result) {
            return !result && result.error().code == ErrorCode::InvalidArgument;
        };
        MNE_CHECK(invalid(iir_order(family, {0.2}, {0.2}, 1.0, 40.0)));
        MNE_CHECK(invalid(iir_order(family, {0.4, 0.2}, {0.1, 0.5}, 1.0, 40.0)));
        MNE_CHECK(invalid(iir_order(family, {0.1, 0.5}, {0.2, 0.2}, 1.0, 40.0)));
        MNE_CHECK(invalid(iir_order(family, {0.2}, {0.3}, 0.0, 40.0)));
        MNE_CHECK(invalid(iir_order(family, {0.2}, {0.3}, 1.0, std::numeric_limits<double>::infinity())));
        MNE_CHECK(invalid(iir_order(family, {0.2}, {0.3}, std::numeric_limits<double>::quiet_NaN(), 40.0)));
        // Distinct edges, but even the unrounded Butterworth order exceeds the range of int.
        MNE_CHECK(invalid(iir_order(family, {0.2}, {0.200000000001}, 1.0, 40.0)));
    }

    //=========================================================================
    // Output length preservation
    //=========================================================================
    void applySos_lengthPreserved()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        std::array<double, 512> data{};
        const auto out = IIRFilter::applySos(data, sos);
        MNE_COMPARE(out.size(), data.size());
    }

    void applyZeroPhase_lengthPreserved()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        std::array<double, 512> data{};
        const auto out = IIRFilter::applyZeroPhase(data, sos);
        MNE_COMPARE(out.size(), data.size());
    }

    void applyZeroPhaseMatrix_dimensionsPreserved()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        Matrix<double> data(6, 512);
        const auto out = IIRFilter::applyZeroPhaseMatrix(data, sos);
        MNE_COMPARE(out.extent(0), data.extent(0));
        MNE_COMPARE(out.extent(1), data.extent(1));
        const Matrix<double> empty(6, 0);
        const auto filtered = IIRFilter::applyZeroPhaseMatrix(empty, sos);
        MNE_COMPARE(filtered.extent(0), 6u);
        MNE_COMPARE(filtered.extent(1), 0u);
    }

    void nativeDesignedFilters()
    {
        // A unit impulse and a constant channel, interleaved by sample. For y=(x+y_prev)/2
        // the causal impulse decays by halves. With no padding the forward-backward passes
        // start at steady state, so the first pass gives 1, 1/2, 1/4, 1/8.
        constexpr std::array samples{1.0, -2.0, 0.0, -2.0, 0.0, -2.0, 0.0, -2.0};
        const MatrixView<const double> input(samples.data(), 2, 4);
        DesignedFilter design;
        design.sos = {{0.5, 0, 0, -0.5, 0}};
        design.phase = FilterPhase::Forward;
        const auto causal = apply_filter(design, input);
        design.phase = FilterPhase::Zero;
        const auto zero = apply_filter(design, input);
        constexpr std::array both{43.0 / 64, 11.0 / 32, 3.0 / 16, 1.0 / 8};
        for (std::size_t t = 0; t < 4; ++t) {
            const double impulse = std::ldexp(0.5, -static_cast<int>(t));
            MNE_COMPARE((causal[0, t]), impulse);
            MNE_COMPARE((causal[1, t]), -2.0 * (1.0 - impulse));
            MNE_COMPARE((zero[0, t]), both[t]);
            MNE_COMPARE((zero[1, t]), -2.0);
        }
        const Matrix<double> noRows(0, 4);
        const Matrix<double> noSamples(3, 0);
        MNE_COMPARE(apply_filter(design, noRows).extent(1), 4U);
        MNE_COMPARE(apply_filter(design, noSamples).extent(0), 3U);
    }

    void selectedRawChannels()
    {
        // A first-order Butterworth at fs/4 has H(z)=(1+z^-1)/2.
        RawFilter low;
        low.lowpass = 25.0;
        low.design.family = FilterFamily::Butterworth;
        low.design.phase = FilterPhase::Forward;
        low.design.order = 1;
        constexpr std::array data{2.0, 7.0, -4.0, 0.0, 0.0, 4.0, -2.0, 9.0, 2.0, 4.0, 9.0, 6.0};
        auto samples = data;
        const MatrixView<double> input(samples.data(), 3, 4);
        const auto all = filter_raw(input, 100, low);
        MNE_VERIFY(data == samples);
        for (const auto& bad : {std::array{1, -1}, std::array{0, 3}, std::array{2, 2}}) {
            MNE_VERIFY(!filter_raw_in_place(input, 100, low, bad));
            MNE_VERIFY(data == samples);
        }
        for (const double invalid : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
            auto bad = low;
            bad.highpass = invalid;
            MNE_VERIFY(!filter_raw_in_place(input, 100, bad, std::array{0}));
            MNE_VERIFY(!filter_raw_in_place(input, invalid, low, std::array{0}));
            MNE_VERIFY(!create_filter(100, 1, invalid, low.design));
            bad = low;
            bad.notch = {invalid};
            MNE_VERIFY(!filter_raw_in_place(input, 100, bad, std::array{0}));
            MNE_VERIFY(data == samples);
        }
        MNE_VERIFY(filter_raw_in_place(input, 100, low, {}));
        MNE_VERIFY(!filter_raw_in_place(input, 40, low, std::array{0}));
        MNE_VERIFY(data == samples);
        const auto design = filter_raw_in_place(input, 100, low, std::array{2, 0});
        MNE_VERIFY(design && design->band && !design->notch);
        for (std::size_t i = 0; i < samples.size(); ++i) {
            const double expected = 0.5 * (data[i] + (i < 3 ? 0.0 : data[i - 3]));
            MNE_VERIFY(std::abs(all.data_handle()[i] - expected) < 1e-14);
            if (i % 3 == 1) {
                MNE_COMPARE(samples[i], data[i]); // Preserve the trigger row bit for bit.
            } else {
                MNE_VERIFY(std::abs(samples[i] - expected) < 1e-14);
            }
        }
    }

    void finiteImpulseAndChannelOrder()
    {
        // y[t] = (x[t] + y[t-1]) / 2. At rest an impulse gives 1/2, 1/4, 1/8, 1/16.
        // The backward pass starts at rest after the final sample (no padding).
        const std::vector<IIRBiquad> sos{{0.5, 0.0, 0.0, -0.5, 0.0}};
        constexpr std::array input{1.0, 0.0, 0.0, 0.0};
        constexpr std::array forward{0.5, 0.25, 0.125, 0.0625};
        constexpr std::array both{85.0 / 256, 21.0 / 128, 5.0 / 64, 1.0 / 32};
        MNE_VERIFY(std::ranges::equal(IIRFilter::applySos(input, sos), forward));
        MNE_VERIFY(std::ranges::equal(IIRFilter::applyZeroPhase(input, sos), both));
        MNE_COMPARE(estimate_ringing_samples(sos), 9);

        // A second channel ends with a negative impulse. Zero state must be independent per channel and pass.
        constexpr std::array samples{1.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0, -2.0};
        constexpr std::array second{-0.0625, -0.125, -0.25, -0.5};
        const MatrixView<const double> channels(samples.data(), 2, 4);
        const auto filtered = IIRFilter::applyZeroPhaseMatrix(channels, sos);
        const auto copied = IIRFilter::applyZeroPhaseMatrix(channels, {});
        for (std::size_t t = 0; t < input.size(); ++t) {
            MNE_COMPARE((filtered[0, t]), both[t]);
            MNE_COMPARE((filtered[1, t]), second[t]);
            MNE_COMPARE((copied[0, t]), input[t]);
            MNE_COMPARE((copied[1, t]), samples[2 * t + 1]);
        }
        auto streamed = samples;
        IIRStreamFilter filter(sos, 2);
        MNE_VERIFY(filter.process(MatrixView<double>(streamed.data(), 2, 1)));
        auto wrong = streamed;
        MNE_VERIFY(!filter.process(MatrixView<double>(wrong.data(), 1, 8)));
        MNE_VERIFY(wrong == streamed);
        MNE_VERIFY(filter.process(MatrixView<double>(streamed.data() + 2, 2, 3)));
        for (std::size_t t = 0; t < input.size(); ++t) {
            MNE_COMPARE(streamed[2 * t], forward[t]);
            MNE_COMPARE(streamed[2 * t + 1], t == 3 ? -1.0 : 0.0);
        }
    }

    //=========================================================================
    // LPF: pass low, attenuate high
    //=========================================================================
    void lpFilter_passbandAttenuatesStopband()
    {
        const double fs = 1000.0;
        const double fc = 40.0; // cutoff
        const int N = 4096;
        const double fLow = 10.0; // well inside passband
        const double fHi = 200.0; // well inside stopband

        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, fc, 0.0, fs);

        std::vector<double> sig(N);
        for (int i = 0; i < N; ++i) {
            sig[i] = std::sin(2 * std::numbers::pi * fLow * i / fs) + std::sin(2 * std::numbers::pi * fHi * i / fs);
        }

        const auto filtered = IIRFilter::applyZeroPhase(sig, sos);

        double pLow = band_power(filtered, fLow - 2.0, fLow + 2.0, fs);
        double pHi = band_power(filtered, fHi - 5.0, fHi + 5.0, fs);

        MNE_VERIFY2(pLow > pHi * 100.0,
                    std::format("LP: passband power {} should dominate stopband {}", pLow, pHi));
    }

    //=========================================================================
    // HPF: pass high, attenuate low
    //=========================================================================
    void hpFilter_passbandAttenuatesStopband()
    {
        const double fs = 1000.0;
        const double fc = 50.0;
        const int N = 4096;

        auto sos = IIRFilter::designButterworth(4, IIRFilter::HighPass, fc, 0.0, fs);

        std::vector<double> sig(N);
        for (int i = 0; i < N; ++i) {
            sig[i] = std::sin(2 * std::numbers::pi * 5.0 * i / fs) // stopband (5 Hz)
                + std::sin(2 * std::numbers::pi * 200.0 * i / fs); // passband (200 Hz)
        }

        const auto filtered = IIRFilter::applyZeroPhase(sig, sos);

        double pPass = band_power(filtered, 195.0, 205.0, fs);
        double pStop = band_power(filtered, 3.0, 7.0, fs);

        MNE_VERIFY2(pPass > pStop * 100.0,
                    std::format("HP: passband {} should dominate stopband {}", pPass, pStop));
    }

    //=========================================================================
    // BPF: pass band, attenuate outside
    //=========================================================================
    void bpFilter_passbandAttenuatesOutside()
    {
        const double fs = 1000.0;
        const int N = 4096;

        auto sos = IIRFilter::designButterworth(4, IIRFilter::BandPass, 1.0, 40.0, fs);

        std::vector<double> sig(N);
        for (int i = 0; i < N; ++i) {
            sig[i] = std::sin(2 * std::numbers::pi * 0.05 * i / fs) // below passband (0.05 Hz)
                + std::sin(2 * std::numbers::pi * 10.0 * i / fs)    // inside passband (10 Hz)
                + std::sin(2 * std::numbers::pi * 200.0 * i / fs);  // above passband (200 Hz)
        }

        const auto filtered = IIRFilter::applyZeroPhase(sig, sos);

        double pIn = band_power(filtered, 8.0, 12.0, fs);
        double pHigh = band_power(filtered, 195.0, 205.0, fs);

        MNE_VERIFY2(pIn > pHigh * 10.0,
                    std::format("BP: in-band {} vs high {}", pIn, pHigh));
    }

    //=========================================================================
    // Edge: empty / trivial inputs
    //=========================================================================
    void emptyInput_returnsEmpty()
    {
        auto sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        const std::vector<double> empty;
        const auto out = IIRFilter::applyZeroPhase(empty, sos);
        MNE_COMPARE(out.size(), 0);
    }

    void emptySos_returnsInput()
    {
        std::vector<IIRBiquad> empty;
        const std::vector<double> data{1e-12, 0.0, -2e-6, 0.5};
        const auto out = IIRFilter::applyZeroPhase(data, empty);
        MNE_VERIFY(out == data);
    }

    void invalidOrder_returnsEmptySos()
    {
        auto sos = IIRFilter::designButterworth(0, IIRFilter::LowPass, 40.0, 0.0, 1000.0);
        MNE_VERIFY(sos.empty());
    }

    //=========================================================================
    // Streaming: block by block equals one pass, bit for bit
    //=========================================================================
    void streaming_bitIdenticalToOnePass()
    {
        const auto sos = IIRFilter::designButterworth(4, IIRFilter::BandPass, 1.0, 40.0, 1000.0);
        constexpr std::size_t channels = 3;
        constexpr std::size_t samples = 5000;
        Matrix<double> data(channels, samples);
        Matrix<double> whole(channels, samples);
        std::mt19937 generator(7);
        std::uniform_real_distribution<double> value(-1.0, 1.0);
        std::vector<double> row(samples);
        for (std::size_t c = 0; c < channels; ++c) {
            std::ranges::generate(row, [&] { return value(generator); });
            const auto filtered = IIRFilter::applySos(row, sos);
            for (std::size_t t = 0; t < samples; ++t) {
                data[c, t] = row[t];
                whole[c, t] = filtered[t];
            }
        }
        IIRStreamFilter filter(sos, 3);
        MNE_COMPARE(filter.channels(), 3);
        auto streamed = data;
        std::uint64_t rng = 1;
        for (std::size_t at = 0; at < samples;) {
            rng = rng * 6364136223846793005ULL + 1442695040888963407ULL;
            const auto n = std::min(static_cast<std::size_t>(rng >> 60U), samples - at); // 0..15, empty blocks too
            MNE_VERIFY(filter.process(MatrixView<double>(&streamed[0, at], channels, n)));
            at += n;
        }
        MNE_VERIFY(std::memcmp(streamed.data_handle(), whole.data_handle(), sizeof(double) * whole.size()) == 0);

        filter.reset();
        MNE_VERIFY(filter.process(data));
        MNE_VERIFY(std::memcmp(data.data_handle(), whole.data_handle(), sizeof(double) * whole.size()) == 0);
        IIRStreamFilter passThrough({}, 1);
        const auto copy = row;
        MNE_VERIFY(passThrough.process(MatrixView<double>(row.data(), 1, samples)));
        MNE_VERIFY(row == copy);
    }
};

MNE_TEST_MAIN(TestDspIIRFilter,
              MNE_TEST(lpDesign_sectionCount),
              MNE_TEST(hpDesign_sectionCount),
              MNE_TEST(bpDesign_sectionCount),
              MNE_TEST(bsDesign_sectionCount),
              MNE_TEST(oddOrderDesign_sectionCount),
              MNE_TEST(twoPassResponse_hasCenteredLags),
              MNE_TEST(minimumOrder_chebyshevIILowPass),
              MNE_TEST(minimumOrder_deepEllipticBandStop),
              MNE_TEST(minimumOrder_rejectsInvalidSpecifications),
              MNE_TEST(applySos_lengthPreserved),
              MNE_TEST(applyZeroPhase_lengthPreserved),
              MNE_TEST(applyZeroPhaseMatrix_dimensionsPreserved),
              MNE_TEST(nativeDesignedFilters),
              MNE_TEST(selectedRawChannels),
              MNE_TEST(finiteImpulseAndChannelOrder),
              MNE_TEST(lpFilter_passbandAttenuatesStopband),
              MNE_TEST(hpFilter_passbandAttenuatesStopband),
              MNE_TEST(bpFilter_passbandAttenuatesOutside),
              MNE_TEST(emptyInput_returnsEmpty),
              MNE_TEST(emptySos_returnsInput),
              MNE_TEST(invalidOrder_returnsEmptySos),
              MNE_TEST(streaming_bitIdenticalToOnePass))
