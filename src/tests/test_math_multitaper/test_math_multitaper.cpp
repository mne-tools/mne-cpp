// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include "../common/mne_test.h"
#include <mne/math/multitaper.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <numbers>
#include <numeric>

using namespace mne;

class TestMathMultitaper
{
public:
    void testGenerateTapers()
    {
        const auto [hann, weights] = Multitaper::generateTapers(64);
        MNE_COMPARE(hann.extent(0), 1u);
        MNE_COMPARE(hann.extent(1), 64u);
        MNE_COMPARE(weights.size(), 1u);
        MNE_COMPARE(weights[0], 1.0);
        const auto [fallback, fallbackWeights] = Multitaper::generateTapers(64, "kaiser");
        MNE_COMPARE(fallback.size(), hann.size());
        MNE_COMPARE(fallbackWeights.size(), weights.size());
        double energy = 0.0;
        for (std::size_t i = 0; i < 64; ++i) {
            MNE_VERIFY(std::abs(hann[0, i] - hann[0, 63 - i]) < 1e-12);
            MNE_COMPARE((hann[0, i]), (fallback[0, i]));
            MNE_VERIFY((hann[0, i] <= hann[0, 31] + 1e-12));
            energy += hann[0, i] * hann[0, i];
        }
        MNE_VERIFY(std::abs(energy - 1.0) < 1e-12);
        MNE_COMPARE((hann[0, 0]), 0.0);

        const auto [ones, unit] = Multitaper::generateTapers(8, "ones");
        MNE_COMPARE(ones.extent(0), 1u);
        MNE_COMPARE(ones.extent(1), 8u);
        MNE_COMPARE(unit.size(), 1u);
        MNE_COMPARE(unit[0], 1.0);
        for (std::size_t i = 0; i < 8; ++i) {
            MNE_COMPARE((ones[0, i]), 0.125);
        }
    }

    void testCalculateFFTFreqsMatchesMnePython()
    {
        // Reference values generated with MNE-Python 1.13.2: mne.time_frequency.stftfreq(n_fft, 250.0).
        constexpr std::array expectedEven{0.0, 25.0, 50.0, 75.0, 100.0, 125.0};
        constexpr std::array expectedOdd{0.0, 27.777777777777775, 55.55555555555555, 83.33333333333333, 111.1111111111111};
        const auto even = Multitaper::calculateFFTFreqs(10, 250.0);
        const auto odd = Multitaper::calculateFFTFreqs(9, 250.0);
        MNE_COMPARE(even.size(), expectedEven.size());
        MNE_COMPARE(odd.size(), expectedOdd.size());
        for (std::size_t i = 0; i < even.size(); ++i) {
            MNE_VERIFY(std::abs(even[i] - expectedEven[i]) < 1e-12);
        }
        for (std::size_t i = 0; i < odd.size(); ++i) {
            MNE_VERIFY(std::abs(odd[i] - expectedOdd[i]) < 1e-12);
        }
    }

    void testComputeTaperedSpectraMatrix()
    {
        // Impulses at consecutive times have constant amplitude and a one-sample phase shift.
        Matrix<double> data(2, 4);
        data[0, 0] = 4.0;
        data[1, 1] = 8.0;
        const auto [tapers, weights] = Multitaper::generateTapers(4, "ones");
        for (const bool threaded : {false, true}) {
            const auto spectra = Multitaper::computeTaperedSpectraMatrix(data, tapers, 8, threaded);
            MNE_COMPARE(spectra.size(), 2u);
            for (const auto& spectrum : spectra) {
                MNE_COMPARE(spectrum.extent(0), 1u);
                MNE_COMPARE(spectrum.extent(1), 5u);
            }
            for (std::size_t k = 0; k < 5; ++k) {
                const double angle = -2.0 * std::numbers::pi * static_cast<double>(k) / 8.0;
                MNE_VERIFY(std::abs(spectra[0][0, k] - 1.0) < 1e-12);
                MNE_VERIFY(std::abs(spectra[1][0, k] - std::polar(2.0, angle)) < 1e-12);
            }
        }
    }

    void testWeightedSpectraMatchMnePython()
    {
        using Complex = std::complex<double>;
        constexpr std::array signals{std::array{1.0, 2.0, -1.0, 3.0}, std::array{2.0, -1.0, 3.0, 1.0}};
        constexpr std::array windows{std::array{1.0, 1.0, 1.0, 1.0}, std::array{1.0, -1.0, 2.0, 0.0}};
        constexpr std::array seedWeights{3.0, 4.0};
        constexpr std::array targetWeights{1.0, 2.0};
        Matrix<double> data(2, 4), tapers(2, 4);
        for (std::size_t row = 0; row < 2; ++row) {
            for (std::size_t t = 0; t < 4; ++t) {
                data[row, t] = signals[row][t];
                tapers[row, t] = windows[row][t];
            }
        }
        // Expected values generated with MNE-Python 1.13.2, mne.time_frequency.multitaper:
        // _mt_spectra(signals, windows, 20., n_fft=nfft, remove_dc=False), followed by
        // _psd_from_mt(x, w) / 20 and _csd_from_mt(x, y, w, v) / 20 with column weights.
        // Both lengths give three bins, but only the even transform has a Nyquist bin.
        for (const int nfft : {4, 5}) {
            const auto expectedPsd = nfft == 4 ? std::array{0.738, 1.012, 0.482}
                                               : std::array{0.738, 0.8694752415750147, 1.1825247584249852};
            const auto expectedCsd = nfft == 4
                ? std::array{Complex{-0.6305711696549408}, Complex{-1.0017584539199058, -0.4919349550499537}, Complex{-0.084970583144992}}
                : std::array{Complex{-0.6305711696549408}, Complex{-1.3530270443724284, 0.06170832430248901}, Complex{-0.1630270443724286, -1.4313252889234436}};
            const auto spectra = Multitaper::computeTaperedSpectraMatrix(data, tapers, nfft);
            MNE_COMPARE(spectra.size(), signals.size());
            for (std::size_t ch = 0; ch < signals.size(); ++ch) {
                const auto row = Multitaper::computeTaperedSpectraRow(signals[ch], tapers, nfft);
                MNE_COMPARE(row.extent(0), windows.size());
                MNE_COMPARE(row.extent(1), expectedPsd.size());
                MNE_COMPARE(spectra[ch].extent(0), row.extent(0));
                MNE_COMPARE(spectra[ch].extent(1), row.extent(1));
                // The public FFT is raw, before MNE-Python's endpoint correction. Compare each bin to the DFT.
                for (std::size_t j = 0; j < windows.size(); ++j) {
                    for (std::size_t k = 0; k < expectedPsd.size(); ++k) {
                        Complex expected{};
                        for (std::size_t t = 0; t < signals[ch].size(); ++t) {
                            const double angle = -2.0 * std::numbers::pi * static_cast<double>(k * t) / nfft;
                            expected += signals[ch][t] * windows[j][t] * std::polar(1.0, angle);
                        }
                        MNE_VERIFY(std::abs(row[j, k] - expected) < 1e-12);
                        MNE_VERIFY(std::abs(spectra[ch][j, k] - expected) < 1e-12);
                    }
                }
            }
            const auto psd = Multitaper::psdFromTaperedSpectra(spectra[0], seedWeights, nfft, 20.0);
            const auto csd = Multitaper::csdFromTaperedSpectra(spectra[0], spectra[1], seedWeights, targetWeights, nfft, 20.0);
            const auto reverse = Multitaper::csdFromTaperedSpectra(spectra[1], spectra[0], targetWeights, seedWeights, nfft, 20.0);
            MNE_COMPARE(psd.size(), expectedPsd.size());
            MNE_COMPARE(csd.size(), expectedCsd.size());
            MNE_COMPARE(reverse.size(), expectedCsd.size());
            for (std::size_t k = 0; k < expectedPsd.size(); ++k) {
                MNE_VERIFY(std::abs(psd[k] - expectedPsd[k]) < 1e-12);
                MNE_VERIFY(std::abs(csd[k] - expectedCsd[k]) < 1e-12);
                MNE_VERIFY(std::abs(reverse[k] - std::conj(expectedCsd[k])) < 1e-12);
            }
        }
    }

    void testSingleBinAndInvalidNormalization()
    {
        const auto [tapers, weights] = Multitaper::generateTapers(1, "ones");
        constexpr std::array signal{-2.0};
        const auto spectrum = Multitaper::computeTaperedSpectraRow(signal, tapers, 1);
        const auto power = Multitaper::psdFromTaperedSpectra(spectrum, weights, 1);
        MNE_COMPARE(power.size(), 1u);
        MNE_COMPARE(power[0], 4.0);
        constexpr std::array zero{0.0};
        MNE_COMPARE(Multitaper::psdFromTaperedSpectra(spectrum, zero, 1).size(), 0u);
        MNE_COMPARE(Multitaper::csdFromTaperedSpectra(spectrum, spectrum, weights, zero, 1).size(), 0u);
        MNE_COMPARE(Multitaper::psdFromTaperedSpectra(spectrum, weights, 1, 0.0).size(), 0u);
        MNE_COMPARE(Multitaper::calculateFFTFreqs(0, 100.0).size(), 0u);
        MNE_COMPARE(Multitaper::generateTapers(2).first.size(), 0u); // The symmetric Hann would have zero energy.
    }

    void testMismatchedInputsGiveEmptyResults()
    {
        constexpr int n = 32;
        const auto [tapers, weights] = Multitaper::generateTapers(n);
        const Vector<double> data(n);
        MNE_COMPARE(Multitaper::computeTaperedSpectraRow(data.view().first(n - 1), tapers, n).size(), 0u);
        MNE_COMPARE(Multitaper::computeTaperedSpectraRow(data, tapers, n - 1).size(), 0u);
        const Matrix<double> channels(2, n);
        for (const bool threaded : {false, true}) {
            MNE_VERIFY(Multitaper::computeTaperedSpectraMatrix(channels, tapers, n - 1, threaded).empty());
        }
        const auto spectra = Multitaper::computeTaperedSpectraRow(data, tapers, n);
        const Matrix<std::complex<double>> twoTapers(2, n / 2 + 1);
        const Matrix<std::complex<double>> narrower(1, n / 2);
        constexpr std::array twoWeights{1.0, 1.0};
        MNE_COMPARE(Multitaper::psdFromTaperedSpectra(spectra, twoWeights, n).size(), 0u);
        MNE_COMPARE(Multitaper::psdFromTaperedSpectra(narrower, weights, n).size(), 0u);
        MNE_COMPARE(Multitaper::csdFromTaperedSpectra(spectra, twoTapers, weights, weights, n).size(), 0u);
        MNE_COMPARE(Multitaper::csdFromTaperedSpectra(spectra, narrower, weights, weights, n).size(), 0u);
        MNE_COMPARE(Multitaper::csdFromTaperedSpectra(spectra, spectra, twoWeights, weights, n).size(), 0u);
        MNE_COMPARE(Multitaper::csdFromTaperedSpectra(spectra, spectra, weights, twoWeights, n).size(), 0u);
    }

    void testPsdParseval()
    {
        constexpr int n = 256;
        constexpr double sfreq = 1000.0;
        const auto [tapers, weights] = Multitaper::generateTapers(n);
        Vector<double> data(n);
        double energy = 0.0;
        for (int i = 0; i < n; ++i) {
            data[i] = std::sin(2.0 * std::numbers::pi * 100.0 * i / sfreq);
            const double sample = data[i] * tapers[0, i];
            energy += sample * sample;
        }
        const auto spectra = Multitaper::computeTaperedSpectraRow(data, tapers, n);
        MNE_COMPARE(spectra.extent(0), 1u);
        MNE_COMPARE(spectra.extent(1), 129u);
        const auto psd = Multitaper::psdFromTaperedSpectra(spectra, weights, n, sfreq);
        const auto csd = Multitaper::csdFromTaperedSpectra(spectra, spectra, weights, weights, n, sfreq);
        MNE_COMPARE(psd.size(), 129u);
        MNE_COMPARE(csd.size(), psd.size());
        for (std::size_t k = 0; k < psd.size(); ++k) {
            MNE_VERIFY(psd[k] >= 0.0);
            MNE_VERIFY(std::abs(csd[k] - psd[k]) < 1e-12);
        }
        const auto peak = std::ranges::max_element(psd.view()) - psd.view().begin();
        MNE_COMPARE(peak, 26); // Nearest bin to 100 Hz.
        const double integral = std::accumulate(psd.view().begin(), psd.view().end(), 0.0) * sfreq / n;
        MNE_VERIFY(std::abs(integral - energy) < 1e-12);
    }
};

MNE_TEST_MAIN(TestMathMultitaper, MNE_TEST(testGenerateTapers), MNE_TEST(testCalculateFFTFreqsMatchesMnePython), MNE_TEST(testComputeTaperedSpectraMatrix), MNE_TEST(testWeightedSpectraMatchMnePython), MNE_TEST(testSingleBinAndInvalidNormalization), MNE_TEST(testMismatchedInputsGiveEmptyResults), MNE_TEST(testPsdParseval))
