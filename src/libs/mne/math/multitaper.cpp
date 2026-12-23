//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     multitaper.cpp
 * @author   Daniel Strohmeier <daniel.strohmeier@gmail.com>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     March 2018
 * @brief    FFT, multi-taper combination and PSD/CSD assembly kernels.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "multitaper.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <complex>
#include <future>
#include <numbers>
#include <numeric>
#include <span>
#include <thread>
#include <utility>
#include <vector>

using namespace mne;

namespace
{
using Complex = std::complex<double>;

bool valid_input(std::size_t samples, MatrixView<const double> tapers, int nfft)
{
    return samples > 0 && tapers.extent(0) > 0 && tapers.extent(1) == samples && std::cmp_greater_equal(nfft, samples);
}

// Each worker reuses its plan and contiguous scratch buffers. Rows in the column-major views are strided.
void transform_rows(MatrixView<const double> data, MatrixView<const double> tapers, int nfft,
                    std::span<Matrix<Complex>> output, std::size_t first, std::size_t step)
{
    Eigen::FFT<double> fft;
    fft.SetFlag(Eigen::FFT<double>::HalfSpectrum);
    std::vector<double> input(static_cast<std::size_t>(nfft), 0.0);
    std::vector<Complex> bins(input.size() / 2 + 1);
    for (std::size_t channel = first; channel < data.extent(0); channel += step) {
        auto& spectrum = output[channel];
        spectrum = Matrix<Complex>(tapers.extent(0), bins.size());
        for (std::size_t taper = 0; taper < tapers.extent(0); ++taper) {
            for (std::size_t sample = 0; sample < data.extent(1); ++sample) {
                input[sample] = data[channel, sample] * tapers[taper, sample];
            }
            if (nfft == 1) {
                spectrum[taper, 0] = input[0];
                continue;
            }
            fft.fwd(bins, input);
            for (std::size_t bin = 0; bin < bins.size(); ++bin) {
                spectrum[taper, bin] = bins[bin];
            }
        }
    }
}

bool valid_spectrum(MatrixView<const Complex> spectrum, VectorView<const double> weights, int nfft)
{
    return nfft > 0 && spectrum.extent(1) == static_cast<std::size_t>(nfft / 2 + 1) && spectrum.extent(0) == weights.size();
}

double weight_power(VectorView<const double> weights)
{
    return std::inner_product(weights.begin(), weights.end(), weights.begin(), 0.0);
}

double one_sided_factor(std::size_t bin, int nfft)
{
    return bin == 0 || 2 * bin == static_cast<std::size_t>(nfft) ? 1.0 : 2.0;
}
} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Matrix<Complex> Multitaper::computeTaperedSpectraRow(VectorView<const double> vecData, MatrixView<const double> matTaper, int iNfft)
{
    if (!valid_input(vecData.size(), matTaper, iNfft)) {
        return {};
    }
    Matrix<Complex> result;
    transform_rows(MatrixView<const double>(vecData.data(), 1, vecData.size()), matTaper, iNfft, {&result, 1}, 0, 1);
    return result;
}

//=============================================================================================================

std::vector<Matrix<Complex>> Multitaper::computeTaperedSpectraMatrix(MatrixView<const double> matData,
                                                                     MatrixView<const double> matTaper,
                                                                     int iNfft, bool bUseThreads)
{
    const auto rows = matData.extent(0);
    if (rows == 0 || !valid_input(matData.extent(1), matTaper, iNfft)) {
        return {};
    }
    std::vector<Matrix<Complex>> result(rows);
    const std::size_t workers = bUseThreads ? std::min<std::size_t>(std::thread::hardware_concurrency(), rows) : 1;
    if (workers <= 1) {
        transform_rows(matData, matTaper, iNfft, result, 0, 1);
    } else {
        std::vector<std::future<void>> tasks;
        tasks.reserve(workers);
        for (std::size_t w = 0; w < workers; ++w) {
            tasks.push_back(std::async(std::launch::async, [&, w] {
                transform_rows(matData, matTaper, iNfft, result, w, workers);
            }));
        }
        for (auto& task : tasks) {
            task.get();
        }
    }
    return result;
}

//=============================================================================================================

Vector<double> Multitaper::psdFromTaperedSpectra(MatrixView<const Complex> matTapSpectrum,
                                                 VectorView<const double> vecTapWeights, int iNfft, double dSampFreq)
{
    if (!valid_spectrum(matTapSpectrum, vecTapWeights, iNfft)) {
        return {};
    }
    const double denom = weight_power(vecTapWeights) * dSampFreq;
    if (denom <= 0.0 || !std::isfinite(denom)) {
        return {};
    }
    Vector<double> psd(matTapSpectrum.extent(1));
    for (std::size_t bin = 0; bin < psd.size(); ++bin) {
        double power = 0.0;
        for (std::size_t taper = 0; taper < vecTapWeights.size(); ++taper) {
            power += std::norm(vecTapWeights[taper] * matTapSpectrum[taper, bin]);
        }
        psd[bin] = one_sided_factor(bin, iNfft) * power / denom;
    }
    return psd;
}

//=============================================================================================================

Vector<Complex> Multitaper::csdFromTaperedSpectra(MatrixView<const Complex> matSeed,
                                                  MatrixView<const Complex> matTarget,
                                                  VectorView<const double> weightsSeed,
                                                  VectorView<const double> weightsTarget, int iNfft, double dSampFreq)
{
    if (matSeed.extents() != matTarget.extents() || !valid_spectrum(matSeed, weightsSeed, iNfft) || weightsTarget.size() != weightsSeed.size()) {
        return {};
    }
    const double denom = std::sqrt(weight_power(weightsSeed)) * std::sqrt(weight_power(weightsTarget)) * dSampFreq;
    if (denom <= 0.0 || !std::isfinite(denom)) {
        return {};
    }
    Vector<Complex> csd(matSeed.extent(1));
    for (std::size_t bin = 0; bin < csd.size(); ++bin) {
        Complex cross{};
        for (std::size_t taper = 0; taper < weightsSeed.size(); ++taper) {
            cross += (weightsSeed[taper] * matSeed[taper, bin]) * std::conj(weightsTarget[taper] * matTarget[taper, bin]);
        }
        csd[bin] = one_sided_factor(bin, iNfft) * cross / denom;
    }
    return csd;
}

//=============================================================================================================

Vector<double> Multitaper::calculateFFTFreqs(int iNfft, double dSampFreq)
{
    if (iNfft <= 0 || dSampFreq <= 0.0 || !std::isfinite(dSampFreq)) {
        return {};
    }
    Vector<double> freqs(static_cast<std::size_t>(iNfft / 2 + 1));
    const double step = dSampFreq / iNfft;
    for (std::size_t bin = 0; bin < freqs.size(); ++bin) {
        freqs[bin] = static_cast<double>(bin) * step;
    }
    return freqs;
}

//=============================================================================================================

std::pair<Matrix<double>, Vector<double>> Multitaper::generateTapers(int iSignalLength, const std::string& sWindowType)
{
    const bool rectangular = sWindowType == "ones";
    if (iSignalLength <= 0 || (!rectangular && iSignalLength < 3)) {
        return {};
    }
    const auto length = static_cast<std::size_t>(iSignalLength);
    Matrix<double> tapers(1, length);
    Vector<double> weights(1);
    weights[0] = 1.0;
    if (rectangular) {
        std::fill_n(tapers.data_handle(), length, 1.0 / iSignalLength);
    } else {
        double energy = 0.0;
        for (std::size_t n = 0; n < length; ++n) {
            const double value = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * static_cast<double>(n) / (iSignalLength - 1.0));
            tapers[0, n] = value;
            energy += value * value;
        }
        const double norm = std::sqrt(energy);
        for (std::size_t n = 0; n < length; ++n) {
            tapers[0, n] /= norm;
        }
    }
    return {std::move(tapers), std::move(weights)};
}
