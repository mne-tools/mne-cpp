//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     spectrum.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of Spectrum: Welch and multitaper power spectral densities.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "spectrum.h"

#include "dpss.h"
#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{
constexpr double WELCH_PI = 3.14159265358979323846;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

VectorXd Spectrum::buildWindow(int iN, WindowType window)
{
    VectorXd w(iN);
    const double pi2 = 2.0 * WELCH_PI;

    for (int n = 0; n < iN; ++n) {
        const double t = static_cast<double>(n) / static_cast<double>(iN);
        switch (window) {
            case Hann:
                w[n] = 0.5 * (1.0 - std::cos(pi2 * t));
                break;
            case Hamming:
                w[n] = 0.54 - 0.46 * std::cos(pi2 * t);
                break;
            case Blackman:
                w[n] = 0.42 - 0.5 * std::cos(pi2 * t) + 0.08 * std::cos(2.0 * pi2 * t);
                break;
            case FlatTop:
                w[n] = 1.0 - 1.93293488969 * std::cos(pi2 * t) + 1.28349769674 * std::cos(2.0 * pi2 * t) - 0.38763473916 * std::cos(3.0 * pi2 * t) + 0.03279543650 * std::cos(4.0 * pi2 * t);
                break;
        }
    }
    return w;
}

//=============================================================================================================

RowVectorXd Spectrum::freqAxis(int iNfft, double dSFreq)
{
    const int iNFreqs = iNfft / 2 + 1;
    RowVectorXd freqs(iNFreqs);
    for (int k = 0; k < iNFreqs; ++k)
        freqs[k] = static_cast<double>(k) * dSFreq / static_cast<double>(iNfft);
    return freqs;
}

//=============================================================================================================

RowVectorXd Spectrum::welchVector(const RowVectorXd& vecData,
                                  double dSFreq,
                                  int iNfft,
                                  double dOverlap,
                                  WindowType window,
                                  bool bRemoveDc)
{
    const int nIn = static_cast<int>(vecData.cols());
    if (iNfft > nIn)
        iNfft = nIn;

    const int iNFreqs = iNfft / 2 + 1;
    const int iStep = std::max(1, static_cast<int>(std::round(static_cast<double>(iNfft) * (1.0 - dOverlap))));

    const VectorXd w = buildWindow(iNfft, window);
    const double dWinPow = w.squaredNorm(); // Σ w²

    Eigen::FFT<double> fft;
    RowVectorXd psd = RowVectorXd::Zero(iNFreqs);
    int nSeg = 0;

    for (int start = 0; start + iNfft <= nIn; start += iStep) {
        // Apply window and forward FFT
        VectorXd seg = vecData.segment(start, iNfft).transpose();
        if (bRemoveDc)
            seg.array() -= seg.mean();
        seg.array() *= w.array();
        VectorXcd spec;
        fft.fwd(spec, seg);

        for (int k = 0; k < iNFreqs; ++k)
            psd[k] += std::norm(spec[k]); // accumulate |X[k]|²
        ++nSeg;
    }

    if (nSeg == 0)
        return RowVectorXd::Zero(iNFreqs);

    // Normalise: divide by (nSeg × window_power × sfreq)
    const double dNorm = 1.0 / (static_cast<double>(nSeg) * dWinPow * dSFreq);
    psd *= dNorm;

    // One-sided: double every bin with a mirror image (not DC, not an even-length Nyquist)
    const int kLast = (iNfft % 2 == 0) ? iNFreqs - 1 : iNFreqs;
    for (int k = 1; k < kLast; ++k)
        psd[k] *= 2.0;

    return psd;
}

//=============================================================================================================

Spectrum Spectrum::welch(const MatrixXd& matData,
                         double dSFreq,
                         int iNfft,
                         double dOverlap,
                         WindowType window,
                         const RowVectorXi& vecPicks,
                         bool bRemoveDc)
{
    std::vector<int> picks;
    if (vecPicks.size() > 0) {
        picks.reserve(static_cast<std::size_t>(vecPicks.size()));
        for (int i = 0; i < vecPicks.size(); ++i)
            picks.push_back(vecPicks[i]);
    } else {
        picks.reserve(static_cast<std::size_t>(matData.rows()));
        for (int i = 0; i < static_cast<int>(matData.rows()); ++i)
            picks.push_back(i);
    }

    const int iNFreqs = iNfft / 2 + 1;
    Spectrum result;
    result.matPsd.resize(static_cast<int>(picks.size()), iNFreqs);
    result.vecFreqs = freqAxis(iNfft, dSFreq);

    for (int ci = 0; ci < static_cast<int>(picks.size()); ++ci)
        result.matPsd.row(ci) = welchVector(matData.row(picks[ci]),
                                            dSFreq, iNfft, dOverlap, window, bRemoveDc);
    return result;
}

//=============================================================================================================

Spectrum Spectrum::multitaper(const MatrixXd& matData,
                              double sfreq,
                              double halfBandwidth,
                              int nTapers,
                              int nFft)
{
    const int nChannels = static_cast<int>(matData.rows());
    const int nTimes = static_cast<int>(matData.cols());

    if (nFft < 0)
        nFft = nTimes;

    const int nFreqs = nFft / 2 + 1;

    // 1. Compute DPSS tapers; by default those mne.time_frequency.psd_array_multitaper uses
    const bool lowBias = nTapers < 0;
    DPSS dpss = DPSS::compute(nTimes, halfBandwidth, lowBias ? static_cast<int>(2.0 * halfBandwidth) : nTapers, false, lowBias);
    const int nTap = static_cast<int>(dpss.matTapers.rows());

    // Compute eigenvalue weights for weighted averaging
    double weightSum = 0.0;
    for (int t = 0; t < nTap; ++t)
        weightSum += dpss.vecEigenvalues[t];

    Spectrum result;
    result.matPsd = MatrixXd::Zero(nChannels, nFreqs);

    // Build frequency axis
    result.vecFreqs.resize(nFreqs);
    for (int k = 0; k < nFreqs; ++k)
        result.vecFreqs[k] = static_cast<double>(k) * sfreq / static_cast<double>(nFft);

    Eigen::FFT<double> fft;

    // 2. For each channel, apply each taper, FFT, accumulate weighted |X|^2
    for (int ch = 0; ch < nChannels; ++ch) {
        RowVectorXd psd = RowVectorXd::Zero(nFreqs);

        for (int t = 0; t < nTap; ++t) {
            // Apply taper element-wise
            VectorXd tapered = (matData.row(ch).array() - matData.row(ch).mean()).transpose() * dpss.matTapers.row(t).transpose().array();

            // Zero-pad to nFft if needed
            VectorXd padded = VectorXd::Zero(nFft);
            const int copyLen = std::min(nTimes, nFft);
            padded.head(copyLen) = tapered.head(copyLen);

            // Forward FFT
            VectorXcd spec;
            fft.fwd(spec, padded);

            // Accumulate weighted |X[k]|^2
            const double w = dpss.vecEigenvalues[t];
            for (int k = 0; k < nFreqs; ++k)
                psd[k] += w * std::norm(spec[k]);
        }

        // Normalise: divide by (weightSum × sfreq)
        const double dNorm = 1.0 / (weightSum * sfreq);
        psd *= dNorm;

        // One-sided: double all bins that have a mirror image (not DC, not an even-length Nyquist)
        const int kLast = (nFft % 2 == 0) ? nFreqs - 1 : nFreqs;
        for (int k = 1; k < kLast; ++k)
            psd[k] *= 2.0;

        result.matPsd.row(ch) = psd;
    }

    return result;
}

//=============================================================================================================

Expected<EpochsSpectrum> EpochsSpectrum::fromArray(std::vector<MatrixXd> data,
                                                   std::shared_ptr<const Info> info,
                                                   RowVectorXd freqs,
                                                   Matrix<std::int64_t, Dynamic, 3> events,
                                                   std::vector<std::pair<std::string, std::int64_t>> eventId)
{
    if (info == nullptr) {
        return fail(ErrorCode::InvalidArgument, "the spectra of epochs need the info of their channels");
    }
    const auto nChannels = static_cast<Index>(info->chs.size());
    for (std::size_t e = 0; e < data.size(); ++e) {
        if (data[e].rows() != nChannels || data[e].cols() != freqs.size()) {
            return fail(ErrorCode::InvalidArgument, "the PSD of epoch {} is {} x {} for {} channels and {} frequencies", e, data[e].rows(), data[e].cols(), nChannels, freqs.size());
        }
    }
    if (events.rows() != 0 && events.rows() != std::ssize(data)) {
        return fail(ErrorCode::InvalidArgument, "{} events for {} epochs", events.rows(), data.size());
    }
    EpochsSpectrum spectrum;
    spectrum.selection.resize(data.size());
    for (std::size_t e = 0; e < data.size(); ++e) {
        spectrum.selection[e] = static_cast<std::int64_t>(e);
    }
    spectrum.dropLog.resize(data.size());
    spectrum.epochPsd = std::move(data);
    spectrum.vecFreqs = std::move(freqs);
    spectrum.sfreq = info->sfreq;
    spectrum.info = std::move(info);
    spectrum.method = "unknown";
    spectrum.instType = "Array";
    spectrum.events = std::move(events);
    spectrum.eventId = std::move(eventId);
    return spectrum;
}

//=============================================================================================================

Spectrum EpochsSpectrum::average() const
{
    Spectrum result;
    result.vecFreqs = vecFreqs;
    result.info = info;
    result.method = method;
    result.sfreq = sfreq;
    result.instType = instType;
    result.dataType = "Averaged Power Spectrum";
    result.nave = static_cast<int>(epochPsd.size());
    if (epochPsd.empty()) {
        return result;
    }
    // Summed epoch by epoch, then divided, as numpy's mean over the first axis
    result.matPsd = epochPsd.front();
    for (std::size_t e = 1; e < epochPsd.size(); ++e) {
        result.matPsd += epochPsd[e];
    }
    result.matPsd /= static_cast<double>(epochPsd.size());
    return result;
}
