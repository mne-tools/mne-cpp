//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     average_tfr.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of AverageTFR: Morlet and multitaper time-frequency power.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "average_tfr.h"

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
#include <complex>
#include <format>
#include <numbers>
#include <set>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{
constexpr double MORLET_PI = 3.14159265358979323846;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

int AverageTFR::nextPow2(int n)
{
    int p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

//=============================================================================================================

VectorXcd AverageTFR::morletWavelet(double dFreq, double dSFreq, double dNCycles, int& halfLen, bool bZeroMean)
{
    const double sigma_t = dNCycles / (2.0 * MORLET_PI * dFreq);

    // Same grid as np.arange(0.0, 5.0 * sigma_t, 1.0 / sfreq), mirrored around t = 0.
    const double step = 1.0 / dSFreq;
    halfLen = static_cast<int>(std::ceil(5.0 * sigma_t / step)) - 1;

    const int nWav = 2 * halfLen + 1;
    VectorXcd wavelet(nWav);
    const double realOffset = bZeroMean ? std::exp(-2.0 * std::pow(MORLET_PI * dFreq * sigma_t, 2)) : 0.0;

    for (int i = 0; i < nWav; ++i) {
        const double t = (i - halfLen) * step;
        const double gauss = std::exp(-t * t / (2.0 * sigma_t * sigma_t));
        const double phase = 2.0 * MORLET_PI * dFreq * t;
        wavelet[i] = gauss * std::complex<double>(std::cos(phase) - realOffset, std::sin(phase));
    }
    // Norm sqrt(2) for the complex wavelet, i.e. norm 1 for its real part.
    wavelet /= std::sqrt(0.5) * wavelet.norm();
    return wavelet;
}

//=============================================================================================================

MatrixXd AverageTFR::morletPower(const RowVectorXd& vecData,
                                 double dSFreq,
                                 const RowVectorXd& freqs,
                                 double dNCycles)
{
    const int nTimes = static_cast<int>(vecData.cols());
    const int nFreqs = static_cast<int>(freqs.cols());

    MatrixXd power(nFreqs, nTimes);

    // Pre-compute forward FFT of the (real) signal at the maximum needed convolution length.
    // For each frequency the wavelet may differ in length; recompute convolution per frequency.
    Eigen::FFT<double> fft;

    for (int fi = 0; fi < nFreqs; ++fi) {
        int halfLen = 0;
        const VectorXcd wavelet = morletWavelet(freqs[fi], dSFreq, dNCycles, halfLen, true);

        const int nWav = static_cast<int>(wavelet.size());
        const int nConv = nextPow2(nTimes + nWav - 1);

        // --- FFT of zero-padded real signal ---
        VectorXd sigPad = VectorXd::Zero(nConv);
        sigPad.head(nTimes) = vecData.transpose();
        VectorXcd sigSpec;
        fft.fwd(sigSpec, sigPad);

        // --- FFT of zero-padded complex wavelet (real & imag parts separately) ---
        VectorXd wavReal = VectorXd::Zero(nConv);
        VectorXd wavImag = VectorXd::Zero(nConv);
        for (int k = 0; k < nWav; ++k) {
            wavReal[k] = wavelet[k].real();
            wavImag[k] = wavelet[k].imag();
        }
        VectorXcd wavSpecR, wavSpecI;
        fft.fwd(wavSpecR, wavReal);
        fft.fwd(wavSpecI, wavImag);
        // Combine: FFT(real + i·imag) = FFT(real) + i·FFT(imag)
        VectorXcd wavSpec = wavSpecR + std::complex<double>(0.0, 1.0) * wavSpecI;

        // --- Multiply spectra and inverse FFT ---
        VectorXcd product = sigSpec.array() * wavSpec.array();
        VectorXcd conv;
        fft.inv(conv, product);

        // Trim to "same" length: skip the first halfLen samples (linear → same convolution)
        for (int t = 0; t < nTimes; ++t)
            power(fi, t) = std::norm(conv[t + halfLen]);
    }

    return power;
}

//=============================================================================================================

AverageTFR AverageTFR::morlet(const MatrixXd& matData,
                              double dSFreq,
                              const RowVectorXd& freqs,
                              double dNCycles,
                              const RowVectorXi& vecPicks)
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

    AverageTFR result;
    result.vecFreqs = freqs;
    result.vecTimes = RowVectorXd::LinSpaced(matData.cols(), 0.0, static_cast<double>(matData.cols() - 1) / dSFreq);
    result.tfrData.reserve(picks.size());
    for (int ch : picks)
        result.tfrData.push_back(morletPower(matData.row(ch), dSFreq, freqs, dNCycles));
    return result;
}

//=============================================================================================================

AverageTFR AverageTFR::multitaperSlidingWindow(const MatrixXd& matData,
                                               double sfreq,
                                               int windowSize,
                                               int stepSize,
                                               double halfBandwidth,
                                               int nTapers)
{
    const int nChannels = static_cast<int>(matData.rows());
    const int nTimes = static_cast<int>(matData.cols());

    if (stepSize < 0)
        stepSize = windowSize / 2;

    const int nFreqs = windowSize / 2 + 1;

    // 1. Compute DPSS tapers for the window size
    DPSS dpss = DPSS::compute(windowSize, halfBandwidth, nTapers);
    const int nTap = static_cast<int>(dpss.matTapers.rows());

    // Compute eigenvalue weight sum
    double weightSum = 0.0;
    for (int t = 0; t < nTap; ++t)
        weightSum += dpss.vecEigenvalues[t];

    // 2. Determine number of time steps and build time/freq axes
    int nSteps = 0;
    for (int start = 0; start + windowSize <= nTimes; start += stepSize)
        ++nSteps;

    AverageTFR result;

    // Frequency axis
    result.vecFreqs.resize(nFreqs);
    for (int k = 0; k < nFreqs; ++k)
        result.vecFreqs[k] = static_cast<double>(k) * sfreq / static_cast<double>(windowSize);

    // Time axis: centre of each window in seconds
    result.vecTimes.resize(nSteps);
    for (int s = 0; s < nSteps; ++s) {
        const int start = s * stepSize;
        const double centre = static_cast<double>(start) + static_cast<double>(windowSize - 1) / 2.0;
        result.vecTimes[s] = centre / sfreq;
    }

    // 3. Compute TFR for each channel
    Eigen::FFT<double> fft;

    result.tfrData.reserve(nChannels);
    for (int ch = 0; ch < nChannels; ++ch) {
        MatrixXd tfr = MatrixXd::Zero(nFreqs, nSteps);

        int stepIdx = 0;
        for (int start = 0; start + windowSize <= nTimes; start += stepSize) {
            // Extract window segment
            VectorXd segment = matData.row(ch).segment(start, windowSize).transpose();

            // Apply each taper, FFT, accumulate weighted |X|^2
            RowVectorXd psd = RowVectorXd::Zero(nFreqs);

            for (int t = 0; t < nTap; ++t) {
                VectorXd tapered = segment.array() * dpss.matTapers.row(t).transpose().array();

                VectorXcd spec;
                fft.fwd(spec, tapered);

                const double w = dpss.vecEigenvalues[t];
                for (int k = 0; k < nFreqs; ++k)
                    psd[k] += w * std::norm(spec[k]);
            }

            // Normalise: divide by (weightSum × sfreq)
            const double dNorm = 1.0 / (weightSum * sfreq);
            psd *= dNorm;

            // One-sided: double all non-DC, non-Nyquist bins
            for (int k = 1; k < nFreqs - 1; ++k)
                psd[k] *= 2.0;

            tfr.col(stepIdx) = psd.transpose();
            ++stepIdx;
        }

        result.tfrData.push_back(tfr);
    }

    return result;
}

//=============================================================================================================

AverageTFR AverageTFR::multitaper(const MatrixXd& matData,
                                  double sfreq,
                                  const RowVectorXd& freqs,
                                  double nCycles,
                                  double timeBandwidth,
                                  bool zeroMean)
{
    const int nChannels = static_cast<int>(matData.rows());
    const int nTimes = static_cast<int>(matData.cols());
    const int nFreqs = static_cast<int>(freqs.size());
    const int nTap = static_cast<int>(std::floor(timeBandwidth - 1.0));

    AverageTFR result;
    result.vecFreqs = freqs;
    result.vecTimes = RowVectorXd::LinSpaced(nTimes, 0.0, (nTimes - 1) / sfreq);
    for (int ch = 0; ch < nChannels; ++ch)
        result.tfrData.push_back(MatrixXd::Zero(nFreqs, nTimes));

    for (int fi = 0; fi < nFreqs; ++fi) {
        const double f = freqs[fi];
        const double tWin = nCycles / f;
        // Length of np.arange(0.0, t_win, 1.0 / sfreq)
        const int nWav = static_cast<int>(std::ceil(tWin / (1.0 / sfreq)));
        const DPSS dpss = DPSS::compute(nWav, timeBandwidth / 2.0, nTap, false);

        double weightSum = 0.0;
        for (int m = 0; m < nTap; ++m) {
            // Oscillation centred on the window before tapering
            VectorXcd wavelet(nWav);
            for (int k = 0; k < nWav; ++k) {
                const double phase = 2.0 * std::numbers::pi * f * (k * (1.0 / sfreq) - tWin / 2.0);
                wavelet[k] = dpss.matTapers(m, k) * std::complex<double>(std::cos(phase), std::sin(phase));
            }
            if (zeroMean)
                wavelet.array() -= wavelet.mean();
            wavelet /= std::sqrt(0.5) * wavelet.norm();

            const double weight = dpss.vecEigenvalues[m]; // squared sqrt(concentration)
            weightSum += weight;

            // 'same' convolution: centre of the full convolution
            const int offset = (nWav - 1) / 2;
            for (int ch = 0; ch < nChannels; ++ch) {
                for (int t = 0; t < nTimes; ++t) {
                    std::complex<double> sum(0.0, 0.0);
                    const int n = t + offset;
                    for (int k = std::max(0, n - nTimes + 1); k <= std::min(nWav - 1, n); ++k)
                        sum += matData(ch, n - k) * wavelet[k];
                    result.tfrData[ch](fi, t) += weight * std::norm(sum);
                }
            }
        }
        if (nTap > 1)
            for (int ch = 0; ch < nChannels; ++ch)
                result.tfrData[ch].row(fi) *= 2.0 / weightSum;
    }

    return result;
}

//=============================================================================================================

Expected<EpochsTFR> EpochsTFR::fromArray(std::shared_ptr<const Info> info,
                                         std::vector<std::vector<MatrixXd>> data,
                                         RowVectorXd times,
                                         RowVectorXd freqs,
                                         Matrix<std::int64_t, Dynamic, 3> events,
                                         std::vector<std::pair<std::string, std::int64_t>> eventId,
                                         std::vector<std::int64_t> selection,
                                         std::vector<std::vector<std::string>> dropLog)
{
    if (info == nullptr) {
        return fail(ErrorCode::InvalidArgument, "the power of epochs needs the info of their channels");
    }
    const std::size_t nChannels = info->chs.size();
    for (std::size_t e = 0; e < data.size(); ++e) {
        if (data[e].size() != nChannels) {
            return fail(ErrorCode::InvalidArgument, "epoch {} has {} channels, the info {}", e, data[e].size(), nChannels);
        }
        for (const MatrixXd& power : data[e]) {
            if (power.rows() != freqs.size() || power.cols() != times.size()) {
                return fail(ErrorCode::InvalidArgument, "a channel's power in epoch {} is {} x {} for {} frequencies and {} times", e, power.rows(), power.cols(), freqs.size(), times.size());
            }
        }
    }
    const auto nEpochs = std::ssize(data);
    if ((events.rows() != 0 && events.rows() != nEpochs) || (!selection.empty() && std::ssize(selection) != nEpochs)) {
        return fail(ErrorCode::InvalidArgument, "{} events and {} selected events for {} epochs", events.rows(), selection.size(), nEpochs);
    }
    // MNE-Python's EpochsTFR.__setstate__: an event with id 1 every n_times samples
    if (events.rows() == 0) {
        events.resize(nEpochs, 3);
        for (Index e = 0; e < nEpochs; ++e) {
            events(e, 0) = static_cast<std::int64_t>(times.size()) * (e + 1);
            events(e, 1) = 0;
            events(e, 2) = 1;
        }
    }
    // _check_event_id(None, events): the distinct ids, named by their value
    if (eventId.empty()) {
        for (const std::int64_t id : std::set<std::int64_t>(events.col(2).begin(), events.col(2).end())) {
            eventId.emplace_back(std::to_string(id), id);
        }
    }
    if (selection.empty()) {
        for (Index e = 0; e < nEpochs; ++e) {
            selection.push_back(e);
        }
    }
    if (dropLog.empty()) {
        const std::int64_t last = selection.empty() ? 0 : *std::max_element(selection.begin(), selection.end()) + 1;
        const std::set<std::int64_t> selected(selection.begin(), selection.end());
        for (std::int64_t k = 0; k < std::max<std::int64_t>(events.rows(), last); ++k) {
            dropLog.push_back(selected.contains(k) ? std::vector<std::string>() : std::vector<std::string>{"IGNORED"});
        }
    }
    EpochsTFR tfr;
    tfr.epochData = std::move(data);
    tfr.vecTimes = std::move(times);
    tfr.vecFreqs = std::move(freqs);
    tfr.sfreq = info->sfreq;
    tfr.info = std::move(info);
    tfr.method = "unknown";
    tfr.dataType = "TFR";
    tfr.events = std::move(events);
    tfr.eventId = std::move(eventId);
    tfr.selection = std::move(selection);
    tfr.dropLog = std::move(dropLog);
    return tfr;
}

//=============================================================================================================

AverageTFR EpochsTFR::average() const
{
    AverageTFR result;
    result.vecFreqs = vecFreqs;
    result.vecTimes = vecTimes;
    result.info = info;
    result.method = method;
    result.sfreq = sfreq;
    result.decim = decim;
    result.instType = "Epochs";
    result.dataType = "Average Power";
    const auto nEpochs = static_cast<int>(epochData.size());
    result.nave = nEpochs;
    result.comment = std::format("mean of {} EpochsTFRs", nEpochs);
    if (epochData.empty()) {
        return result;
    }
    // Summed epoch by epoch, then divided, as numpy's mean over the first axis
    result.tfrData = epochData.front();
    for (std::size_t e = 1; e < epochData.size(); ++e) {
        for (std::size_t ch = 0; ch < result.tfrData.size() && ch < epochData[e].size(); ++ch) {
            result.tfrData[ch] += epochData[e][ch];
        }
    }
    for (MatrixXd& power : result.tfrData) {
        power /= static_cast<double>(nEpochs);
    }
    return result;
}
