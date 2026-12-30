//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_filter_chpi.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for filter_chpi — cHPI signal removal by notch filtering.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/dsp/filter/filter_chpi.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <format>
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

/**
 * @brief Build a minimal Info with the given number of MEG and EEG channels.
 */
Info make_info(int nMeg, int nEeg)
{
    Info info;
    for (int i = 0; i < nMeg; ++i) {
        ChannelInfo ch;
        ch.kind = FIFFV_MEG_CH;
        ch.ch_name = std::format("MEG{:04}", i + 1);
        info.chs.push_back(ch);
        info.ch_names.push_back(ch.ch_name);
    }
    for (int i = 0; i < nEeg; ++i) {
        ChannelInfo ch;
        ch.kind = FIFFV_EEG_CH;
        ch.ch_name = std::format("EEG{:04}", i + 1);
        info.chs.push_back(ch);
        info.ch_names.push_back(ch.ch_name);
    }
    info.nchan = static_cast<int>(info.chs.size());
    return info;
}

/**
 * @brief Compute power at a specific frequency for a single row using the Goertzel-like DFT bin.
 *
 * Returns sum of (data * cos(2*pi*f*t))^2 + (data * sin(2*pi*f*t))^2 normalised by N^2.
 */
double power_at_freq(MatrixView<const double> data, std::size_t channel, double freq, double sfreq)
{
    const auto N = data.extent(1);
    double cosSum = 0.0;
    double sinSum = 0.0;
    for (std::size_t n = 0; n < N; ++n) {
        const double t = static_cast<double>(n) / sfreq;
        cosSum += data[channel, n] * std::cos(2.0 * std::numbers::pi * freq * t);
        sinSum += data[channel, n] * std::sin(2.0 * std::numbers::pi * freq * t);
    }
    return (cosSum * cosSum + sinSum * sinSum) / (static_cast<double>(N) * static_cast<double>(N));
}

/** Generate a sum of unit sine tones on one channel. */
void set_tones(MatrixView<double> data, std::size_t channel, double sfreq, std::initializer_list<double> frequencies)
{
    for (std::size_t n = 0; n < data.extent(1); ++n) {
        const double t = static_cast<double>(n) / sfreq;
        double sample = 0.0;
        for (double freq : frequencies) {
            sample += std::sin(2.0 * std::numbers::pi * freq * t);
        }
        data[channel, n] = sample;
    }
}

bool same_channel(MatrixView<const double> data, MatrixView<const double> original, std::size_t channel)
{
    for (std::size_t n = 0; n < data.extent(1); ++n) {
        if (data[channel, n] != original[channel, n]) {
            return false;
        }
    }
    return true;
}

} // anonymous namespace

//=============================================================================================================
/**
 * @brief Tests for filter_chpi function.
 */
class TestDspFilterChpi
{
public:
    void testNotchRemovesFrequency();
    void testMultipleFrequencies();
    void testLowFrequencyPreserved();
    void testMegOnlyFiltered();
    void testAllChannelsFiltered();
    void testEmptyFrequencyList();
    void testInvalidFrequency();
    void testDescriptorMismatch();
    void testImpulseAgainstScipy();
    void testAutoDetectFallback();
    void testNotchWidth();
};

//=============================================================================================================

void TestDspFilterChpi::testNotchRemovesFrequency()
{
    // Inject a 143 Hz tone on 3 MEG channels, verify it's attenuated by >40 dB
    const double sfreq = 1000.0;
    const int nSamples = 10000;
    Info info = make_info(3, 1);

    Matrix<double> data(4, nSamples);
    for (int ch = 0; ch < 3; ++ch) {
        set_tones(data, ch, sfreq, {143.0});
    }
    set_tones(data, 3, sfreq, {143.0}); // EEG channel

    const double powerBefore = power_at_freq(data, 0, 143.0, sfreq);

    std::vector<double> hpiFreqs = {143.0};
    filter_chpi(data, info, sfreq, hpiFreqs);

    const double powerAfter = power_at_freq(data, 0, 143.0, sfreq);

    // Attenuation should be > 40 dB
    const double attenuationDb = 10.0 * std::log10(powerBefore / powerAfter);
    MNE_VERIFY2(attenuationDb > 40.0,
                std::format("Expected >40 dB attenuation, got {} dB", attenuationDb));
}

//=============================================================================================================

void TestDspFilterChpi::testMultipleFrequencies()
{
    const double sfreq = 1000.0;
    const int nSamples = 10000;
    Info info = make_info(3, 0);

    Matrix<double> data(3, nSamples);
    for (int ch = 0; ch < 3; ++ch) {
        set_tones(data, ch, sfreq, {83.0, 143.0, 203.0});
    }

    const double pow83Before = power_at_freq(data, 0, 83.0, sfreq);
    const double pow143Before = power_at_freq(data, 0, 143.0, sfreq);
    const double pow203Before = power_at_freq(data, 0, 203.0, sfreq);

    std::vector<double> hpiFreqs = {83.0, 143.0, 203.0};
    filter_chpi(data, info, sfreq, hpiFreqs);

    const double pow83After = power_at_freq(data, 0, 83.0, sfreq);
    const double pow143After = power_at_freq(data, 0, 143.0, sfreq);
    const double pow203After = power_at_freq(data, 0, 203.0, sfreq);

    // All three should be attenuated by > 40 dB
    MNE_VERIFY(10.0 * std::log10(pow83Before / pow83After) > 40.0);
    MNE_VERIFY(10.0 * std::log10(pow143Before / pow143After) > 40.0);
    MNE_VERIFY(10.0 * std::log10(pow203Before / pow203After) > 40.0);
}

//=============================================================================================================

void TestDspFilterChpi::testLowFrequencyPreserved()
{
    // A 10 Hz signal should be preserved (within 1%) after notching at 143 Hz
    const double sfreq = 1000.0;
    const int nSamples = 10000;
    Info info = make_info(1, 0);

    Matrix<double> data(1, nSamples);
    set_tones(data, 0, sfreq, {10.0});

    const double powerBefore = power_at_freq(data, 0, 10.0, sfreq);

    std::vector<double> hpiFreqs = {143.0};
    filter_chpi(data, info, sfreq, hpiFreqs);

    const double powerAfter = power_at_freq(data, 0, 10.0, sfreq);

    // Should be within 1%
    const double ratio = powerAfter / powerBefore;
    MNE_VERIFY2(std::abs(ratio - 1.0) < 0.01,
                std::format("10 Hz power ratio = {}, expected ~1.0", ratio));
}

//=============================================================================================================

void TestDspFilterChpi::testMegOnlyFiltered()
{
    // Default bMegOnly=true: MEG channels filtered, EEG unchanged
    const double sfreq = 1000.0;
    const int nSamples = 10000;
    Info info = make_info(3, 1);

    Matrix<double> data(4, nSamples);
    for (int ch = 0; ch < 4; ++ch) {
        set_tones(data, ch, sfreq, {143.0});
    }

    Matrix<double> dataCopy = data;

    std::vector<double> hpiFreqs = {143.0};
    filter_chpi(data, info, sfreq, hpiFreqs);

    // MEG channels should be filtered (different from original)
    for (int ch = 0; ch < 3; ++ch) {
        MNE_VERIFY(!same_channel(data, dataCopy, ch));
    }

    // EEG channel (index 3) should be unchanged
    MNE_VERIFY(same_channel(data, dataCopy, 3));
}

//=============================================================================================================

void TestDspFilterChpi::testAllChannelsFiltered()
{
    // bMegOnly=false: all channels filtered
    const double sfreq = 1000.0;
    const int nSamples = 10000;
    Info info = make_info(3, 1);

    Matrix<double> data(4, nSamples);
    for (int ch = 0; ch < 4; ++ch) {
        set_tones(data, ch, sfreq, {143.0});
    }

    Matrix<double> dataCopy = data;

    FilterCHPIParams params;
    params.bMegOnly = false;

    std::vector<double> hpiFreqs = {143.0};
    filter_chpi(data, info, sfreq, hpiFreqs, params);

    // All channels should be filtered
    for (int ch = 0; ch < 4; ++ch) {
        MNE_VERIFY(!same_channel(data, dataCopy, ch));
    }
}

//=============================================================================================================

void TestDspFilterChpi::testEmptyFrequencyList()
{
    // Empty frequency list → data unchanged
    const double sfreq = 1000.0;
    const int nSamples = 1000;
    Info info = make_info(2, 0);

    Matrix<double> data(2, nSamples);
    set_tones(data, 0, sfreq, {143.0});
    set_tones(data, 1, sfreq, {83.0});

    Matrix<double> dataCopy = data;

    std::vector<double> hpiFreqs;
    filter_chpi(data, info, sfreq, hpiFreqs);

    MNE_VERIFY(std::equal(data.data_handle(), data.data_handle() + data.size(), dataCopy.data_handle()));
}

//=============================================================================================================

void TestDspFilterChpi::testInvalidFrequency()
{
    // Frequency > Nyquist → skipped with warning, data unchanged for that frequency
    const double sfreq = 1000.0;
    const int nSamples = 5000;
    Info info = make_info(1, 0);

    Matrix<double> data(1, nSamples);
    set_tones(data, 0, sfreq, {10.0});

    Matrix<double> dataCopy = data;

    // 600 Hz > Nyquist (500 Hz) → should be skipped
    std::vector<double> hpiFreqs = {600.0};
    filter_chpi(data, info, sfreq, hpiFreqs);

    MNE_VERIFY(std::equal(data.data_handle(), data.data_handle() + data.size(), dataCopy.data_handle()));
}

//=============================================================================================================

void TestDspFilterChpi::testDescriptorMismatch()
{
    // Do not filter an unidentified row or index beyond the end of the borrowed storage.
    std::vector<double> samples{1.0, 0.0, -1.0, 0.0};
    const auto original = samples;
    filter_chpi(MatrixView<double>(samples.data(), 1, samples.size()), make_info(2, 0), 1000.0, std::vector<double>{83.0});
    MNE_VERIFY(samples == original);
}

//=============================================================================================================

void TestDspFilterChpi::testImpulseAgainstScipy()
{
    // SciPy 1.18.1, for f in (83, 143):
    // sos = butter(4, [f - 2, f + 2], fs=1000, btype="bandstop", output="sos")
    // y = sosfilt(sos, sosfilt(sos, y)[::-1])[::-1]
    // A 1 pT impulse at 37 ms, 256 samples. Both passes start from rest at each notch.
    Matrix<double> data(3, 256);
    data[1, 37] = 1e-12;
    data[2, 37] = 1e-6;
    filter_chpi(data, make_info(2, 1), 1000.0, std::vector<double>{83.0, 143.0});
    constexpr std::array times{0, 36, 37, 38, 120, 255};
    constexpr std::array expected{-5.6057899938514965e-15, -1.4009580312321368e-14, 9.811527152555053e-13,
                                  -1.4103531338241458e-14, -1.1251306317180604e-14, 8.42310006509563e-15};
    for (std::size_t i = 0; i < times.size(); ++i) {
        MNE_VERIFY(std::abs(data[1, times[i]] - expected[i]) < 1e-23);
    }
    for (std::size_t t = 0; t < data.extent(1); ++t) {
        MNE_COMPARE((data[0, t]), 0.0);
        MNE_COMPARE((data[2, t]), t == 37 ? 1e-6 : 0.0);
        MNE_VERIFY((std::abs(data[1, t]) <= data[1, 37]));
    }
}

//=============================================================================================================

void TestDspFilterChpi::testAutoDetectFallback()
{
    // The overload without frequencies takes those of the HPI coils in the info
    const double sfreq = 1000.0;
    const int nSamples = 10000;
    Info info = make_info(2, 0);

    Matrix<double> data(2, nSamples);
    set_tones(data, 0, sfreq, {143.0});
    set_tones(data, 1, sfreq, {83.0});

    Matrix<double> dataCopy = data;

    filter_chpi(data, info, sfreq);
    MNE_VERIFY(std::equal(data.data_handle(), data.data_handle() + data.size(), dataCopy.data_handle()));

    info.hpi_coil_freqs = {83.0f, 143.0f};
    filter_chpi(data, info, sfreq);
    MNE_VERIFY(10.0 * std::log10(power_at_freq(dataCopy, 0, 143.0, sfreq) / power_at_freq(data, 0, 143.0, sfreq)) > 40.0);
    MNE_VERIFY(10.0 * std::log10(power_at_freq(dataCopy, 1, 83.0, sfreq) / power_at_freq(data, 1, 83.0, sfreq)) > 40.0);
}

//=============================================================================================================

void TestDspFilterChpi::testNotchWidth()
{
    // Wider notch removes more bandwidth: compare power at freq +/- 3 Hz offset
    const double sfreq = 1000.0;
    const int nSamples = 10000;
    Info info = make_info(1, 0);

    // Signal at 143 Hz + sidebands at 140 Hz and 146 Hz
    Matrix<double> dataNarrow(1, nSamples);
    set_tones(dataNarrow, 0, sfreq, {143.0, 140.0, 146.0});

    Matrix<double> dataWide = dataNarrow;

    // Narrow notch: width=2 Hz (default)
    FilterCHPIParams paramsNarrow;
    paramsNarrow.dNotchWidth = 2.0;
    std::vector<double> hpiFreqs = {143.0};
    filter_chpi(dataNarrow, info, sfreq, hpiFreqs, paramsNarrow);

    // Wide notch: width=5 Hz
    FilterCHPIParams paramsWide;
    paramsWide.dNotchWidth = 5.0;
    filter_chpi(dataWide, info, sfreq, hpiFreqs, paramsWide);

    // With narrow notch, sideband at 140 Hz should be less attenuated than with wide notch
    const double pow140Narrow = power_at_freq(dataNarrow, 0, 140.0, sfreq);
    const double pow140Wide = power_at_freq(dataWide, 0, 140.0, sfreq);

    // Wide notch should remove more of the 140 Hz sideband
    MNE_VERIFY2(pow140Wide < pow140Narrow,
                std::format("Wide notch power at 140 Hz ({}) should be less than narrow ({})", pow140Wide, pow140Narrow));
}

//=============================================================================================================

MNE_TEST_MAIN(TestDspFilterChpi, MNE_TEST(testNotchRemovesFrequency), MNE_TEST(testMultipleFrequencies), MNE_TEST(testLowFrequencyPreserved), MNE_TEST(testMegOnlyFiltered), MNE_TEST(testAllChannelsFiltered), MNE_TEST(testEmptyFrequencyList), MNE_TEST(testInvalidFrequency), MNE_TEST(testDescriptorMismatch), MNE_TEST(testImpulseAgainstScipy), MNE_TEST(testAutoDetectFallback), MNE_TEST(testNotchWidth))
