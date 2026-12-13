//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     resample.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of Resample.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "resample.h"

#include <mne/base/log.h>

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
#include <numbers>
#include <numeric>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

Index largest_prime_factor(Index n)
{
    Index largest = 1;
    for (Index d = 2; d * d <= n; ++d) {
        while (n % d == 0) {
            largest = d;
            n /= d;
        }
    }
    return std::max(largest, n);
}

/**
 * The unscaled inverse DFT of one length: kissfft for lengths with small prime factors, Bluestein's chirp-z
 * transform through power-of-two FFTs otherwise (kissfft's generic butterflies take O(n p) for a prime factor p).
 */
class InverseDft
{
public:
    explicit InverseDft(Index n)
    : m_n(n)
    {
        m_fft.SetFlag(FFT<double>::Unscaled);
        if (largest_prime_factor(n) <= 7) {
            return;
        }
        m_bluestein = true;
        m_m = 1;
        while (m_m < 2 * n - 1) {
            m_m <<= 1;
        }
        // w_k = exp(i pi k^2 / n), with k^2 taken modulo 2 n to keep the phase exact for long transforms
        m_chirp.resize(n);
        for (Index k = 0; k < n; ++k) {
            const auto k2 = static_cast<long long>(k) * static_cast<long long>(k) % (2LL * static_cast<long long>(n));
            const double phase = std::numbers::pi * static_cast<double>(k2) / static_cast<double>(n);
            m_chirp(k) = std::complex<double>(std::cos(phase), std::sin(phase));
        }
        VectorXcd kernel = VectorXcd::Zero(m_m);
        kernel(0) = std::conj(m_chirp(0));
        for (Index k = 1; k < n; ++k) {
            kernel(k) = std::conj(m_chirp(k));
            kernel(m_m - k) = std::conj(m_chirp(k));
        }
        m_fft.fwd(m_kernelSpectrum, kernel);
    }

    /** y_t = sum_k z_k exp(2 pi i k t / n), without the 1 / n. */
    void apply(const VectorXcd& z, VectorXcd& y)
    {
        if (!m_bluestein) {
            m_fft.inv(y, z);
            return;
        }
        VectorXcd a = VectorXcd::Zero(m_m);
        a.head(m_n) = z.cwiseProduct(m_chirp);
        VectorXcd spectrum;
        m_fft.fwd(spectrum, a);
        spectrum = spectrum.cwiseProduct(m_kernelSpectrum);
        VectorXcd convolved;
        m_fft.inv(convolved, spectrum);
        y = convolved.head(m_n).cwiseProduct(m_chirp) / static_cast<double>(m_m);
    }

private:
    Index m_n;
    Index m_m = 0;
    bool m_bluestein = false;
    VectorXcd m_chirp;
    VectorXcd m_kernelSpectrum;
    FFT<double> m_fft;
};

} // namespace

//=============================================================================================================
// PRIVATE
//=============================================================================================================

int Resample::gcd(int a, int b)
{
    while (b) {
        int t = b;
        b = a % b;
        a = t;
    }
    return a;
}

//=============================================================================================================

RowVectorXd Resample::buildKernel(int p, int q, int iNZeros)
{
    int M = std::max(p, q);
    int halfLen = iNZeros * M;
    int L = 2 * halfLen + 1;

    // Cutoff as a fraction of the sampling frequency at the upsampled rate p*oldSFreq.
    // We want to cut at the lower Nyquist: min(oldSFreq, newSFreq)/2.
    // In normalised terms (fraction of upsampled fs):
    //   cutoff_norm = min(p,q) / (2.0 * max(p,q))  ... but the conventional sinc parameterisation
    //   uses cutoff as a fraction of fs (not Nyquist), i.e. in [0,0.5].
    // So fc_fs = min(p,q) / (2.0 * max(p,q)).
    const double fc = static_cast<double>(std::min(p, q)) / (2.0 * static_cast<double>(M));

    RowVectorXd h(L);
    for (int k = 0; k < L; ++k) {
        double n = k - halfLen;
        double win = 0.54 - 0.46 * std::cos(2.0 * std::numbers::pi * k / (L - 1)); // Hamming

        if (std::abs(n) < 1e-10) {
            h(k) = 2.0 * fc * win;
        } else {
            // sinc(2*fc*n) * 2*fc  =  sin(2π*fc*n) / (π*n)
            h(k) = std::sin(2.0 * std::numbers::pi * fc * n) / (std::numbers::pi * n) * win;
        }
    }

    // Scale by p to restore unity gain after the conceptual upsampling-by-p step.
    h *= static_cast<double>(p);
    return h;
}

//=============================================================================================================

RowVectorXd Resample::polyphaseConv(const RowVectorXd& vecX,
                                    const RowVectorXd& vecH,
                                    int p,
                                    int q,
                                    int halfLen)
{
    const long long nIn = static_cast<long long>(vecX.size());
    const long long L = static_cast<long long>(vecH.size()); // = 2*halfLen + 1

    // Output length: ceil(nIn * p / q)
    const long long nOut = (nIn * p + q - 1) / q;

    RowVectorXd y(nOut);

    for (long long m = 0; m < nOut; ++m) {
        // The filter delay (halfLen upsampled samples) is absorbed into the center index so that
        // output sample 0 aligns with input sample 0.
        long long center = m * static_cast<long long>(q) + halfLen;

        // Iterate over all input indices j whose upsampled position j*p lies within
        // the filter window [center - L + 1, center].
        // That is: j*p in [center - L + 1, center]
        //       => j in [ceil((center-L+1)/p), floor(center/p)]  ∩ [0, nIn-1]
        long long j_min = (center - L + 1 + p - 1) / p; // ceil division
        if (j_min < 0)
            j_min = 0;
        long long j_max = center / p;
        if (j_max >= nIn)
            j_max = nIn - 1;

        double val = 0.0;
        for (long long j = j_min; j <= j_max; ++j) {
            long long tap = center - j * static_cast<long long>(p);
            if (tap >= 0 && tap < L) {
                val += vecH(static_cast<int>(tap)) * vecX(static_cast<int>(j));
            }
        }
        y(static_cast<int>(m)) = val;
    }

    return y;
}

//=============================================================================================================
// PUBLIC
//=============================================================================================================

RowVectorXd Resample::resample(const RowVectorXd& vecData,
                               double dNewSFreq,
                               double dOldSFreq,
                               int iNZeros)
{
    if (vecData.size() == 0) {
        Log::warning("Resample::resample: empty input.");
        return vecData;
    }
    if (dNewSFreq <= 0.0 || dOldSFreq <= 0.0) {
        Log::warning("Resample::resample: sampling frequencies must be positive.");
        return vecData;
    }

    // Represent ratio as integers to avoid floating-point drift.
    // Multiply both rates by 1000 and reduce by GCD (handles e.g. 600.0/1000.0 → 3/5).
    const int scale = 1000;
    int p_raw = static_cast<int>(std::round(dNewSFreq * scale));
    int q_raw = static_cast<int>(std::round(dOldSFreq * scale));
    int g = gcd(p_raw, q_raw);
    int p = p_raw / g;
    int q = q_raw / g;

    if (p == q) {
        return vecData; // Same rate after reduction
    }

    const int halfLen = iNZeros * std::max(p, q);
    RowVectorXd h = buildKernel(p, q, iNZeros);

    return polyphaseConv(vecData, h, p, q, halfLen);
}

//=============================================================================================================

MatrixXd Resample::resampleMatrix(const MatrixXd& matData,
                                  double dNewSFreq,
                                  double dOldSFreq,
                                  const RowVectorXi& vecPicks,
                                  int iNZeros)
{
    if (matData.size() == 0)
        return matData;

    // Pre-build kernel once for all channels
    const int scale = 1000;
    int p_raw = static_cast<int>(std::round(dNewSFreq * scale));
    int q_raw = static_cast<int>(std::round(dOldSFreq * scale));
    int g = gcd(p_raw, q_raw);
    int p = p_raw / g;
    int q = q_raw / g;

    if (p == q)
        return matData;

    const int halfLen = iNZeros * std::max(p, q);
    RowVectorXd h = buildKernel(p, q, iNZeros);

    const int nIn = static_cast<int>(matData.cols());
    const int nOut = static_cast<int>((static_cast<long long>(nIn) * p + q - 1) / q);
    const int nCh = static_cast<int>(matData.rows());

    MatrixXd result(nCh, nOut);

    if (vecPicks.size() == 0) {
        for (int i = 0; i < nCh; ++i) {
            result.row(i) = polyphaseConv(matData.row(i), h, p, q, halfLen);
        }
    } else {
        // Initialise to zero then fill picked rows (non-picked rows remain zero —
        // callers using picks should be aware rows are not copied; use full resampling
        // if a copy of non-MEG channels is needed).
        result.setZero();
        for (int k = 0; k < vecPicks.size(); ++k) {
            int i = vecPicks(k);
            if (i >= 0 && i < nCh) {
                result.row(i) = polyphaseConv(matData.row(i), h, p, q, halfLen);
            }
        }
    }

    return result;
}

//=============================================================================================================

Index Resample::resampledLength(Index nSamples, double dNewSFreq, double dOldSFreq)
{
    // Python round(): half to even
    return std::max<Index>(static_cast<Index>(std::nearbyint(dNewSFreq / dOldSFreq * static_cast<double>(nSamples))), 1);
}

//=============================================================================================================

MatrixXd Resample::resampleFft(const MatrixXd& matData, double dNewSFreq, double dOldSFreq, Index npad)
{
    // Adapted from mne.filter.resample / _resample_fft and mne.cuda._fft_resample / _smart_pad
    // (MNE-Python, BSD-3-Clause) with the defaults of mne.io.Raw.resample.
    const Index nIn = matData.cols();
    if (nIn == 0 || matData.rows() == 0 || dNewSFreq == dOldSFreq || dNewSFreq <= 0.0 || dOldSFreq <= 0.0) {
        return matData;
    }
    const double ratio = dNewSFreq / dOldSFreq;
    const Index finalLen = resampledLength(nIn, dNewSFreq, dOldSFreq);

    // npad "auto": pad to the next power of two, at least min(n / 8, 100) samples on each side; else npad on each
    Index origLen = nIn + 2 * std::max<Index>(npad, 0);
    if (npad < 0) {
        const Index minAdd = std::min<Index>(nIn / 8, 100) * 2;
        origLen = 1;
        while (origLen < nIn + minAdd) {
            origLen <<= 1;
        }
    }
    const Index npadFront = (origLen - nIn) / 2;
    const Index npadBack = origLen - nIn - npadFront;
    const Index newLen = std::max<Index>(static_cast<Index>(std::nearbyint(ratio * static_cast<double>(origLen))), 1);
    const Index removeFront = static_cast<Index>(std::nearbyint(ratio * static_cast<double>(npadFront)));

    // Window "auto" = boxcar: one gain new / old length. The Nyquist bin of the shorter length is doubled when
    // downsampling and halved when upsampling, as in MNE-Python.
    const double gain = static_cast<double>(newLen) / static_cast<double>(origLen);
    const bool shorter = newLen < origLen;
    const Index useLen = shorter ? newLen : origLen;
    const Index nyquistBin = useLen % 2 == 0 ? useLen / 2 : -1;

    FFT<double> fft;
    fft.SetFlag(FFT<double>::HalfSpectrum);
    InverseDft inverse(newLen);

    MatrixXd result(matData.rows(), finalLen);
    RowVectorXd padded(origLen);
    RowVectorXcd spectrum;
    VectorXcd full(newLen);
    VectorXcd back;
    for (Index r = 0; r < matData.rows(); ++r) {
        const RowVectorXd x = matData.row(r);
        // "reflect_limited": odd reflection about the end samples, zeros where the row is shorter than the padding
        padded.setZero();
        for (Index i = 0; i < npadFront; ++i) {
            const Index source = npadFront - i;
            padded(i) = source < nIn ? 2.0 * x(0) - x(source) : 0.0;
        }
        padded.segment(npadFront, nIn) = x;
        for (Index i = 0; i < npadBack; ++i) {
            const Index source = nIn - 2 - i;
            padded(npadFront + nIn + i) = source >= 0 ? 2.0 * x(nIn - 1) - x(source) : 0.0;
        }
        fft.fwd(spectrum, padded);
        if (nyquistBin >= 0 && nyquistBin < spectrum.size()) {
            spectrum(nyquistBin) *= shorter ? 2.0 : 0.5;
        }
        // irfft of length newLen: the first newLen / 2 + 1 bins with their Hermitian mirror; the imaginary parts
        // of the zero and (for an even length) the Nyquist bin are dropped
        full.setZero();
        const Index nHalf = newLen / 2 + 1;
        const Index nCopy = std::min<Index>(nHalf, spectrum.size());
        for (Index k = 0; k < nCopy; ++k) {
            full(k) = spectrum(k);
        }
        full(0) = full(0).real();
        if (newLen % 2 == 0) {
            full(newLen / 2) = full(newLen / 2).real();
        }
        for (Index k = 1; k < nHalf; ++k) {
            if (newLen - k != k) {
                full(newLen - k) = std::conj(full(k));
            }
        }
        inverse.apply(full, back);
        const double scale = gain / static_cast<double>(newLen);
        for (Index t = 0; t < finalLen; ++t) {
            result(r, t) = back(removeFront + t).real() * scale;
        }
    }
    return result;
}

//=============================================================================================================

MatrixXd Resample::resamplePolyphase(const MatrixXd& matData, double up, double down)
{
    // Adapted from mne.filter._prep_polyphase / _resample_polyphase (MNE-Python) and scipy.signal.resample_poly,
    // firwin and windows.kaiser (BSD-3-Clause)
    const Index nIn = matData.cols();
    if (nIn == 0 || matData.rows() == 0 || !(up > 0.0) || !(down > 0.0)) {
        return matData;
    }
    const Index finalLen = std::max<Index>(static_cast<Index>(std::nearbyint(up / down * static_cast<double>(nIn))), 1);
    const Index divisor = std::gcd(finalLen, nIn);
    const Index p = finalLen / divisor;
    const Index q = nIn / divisor;
    if (p == 1 && q == 1) {
        return matData;
    }
    // firwin(2 half + 1, 1 / max(p, q), window=("kaiser", 5.0)), scaled to unit gain at DC, times p
    const Index rate = std::max(p, q);
    const Index half = 10 * rate;
    const Index taps = 2 * half + 1;
    const double cutoff = 1.0 / static_cast<double>(rate);
    const auto bessel_i0 = [](double x) {
        double sum = 1.0;
        double term = 1.0;
        const double quarter = x * x / 4.0;
        for (int k = 1; k < 500 && term > sum * 1e-18; ++k) {
            term *= quarter / (static_cast<double>(k) * static_cast<double>(k));
            sum += term;
        }
        return sum;
    };
    constexpr double beta = 5.0;
    const double i0Beta = bessel_i0(beta);
    VectorXd h(taps);
    for (Index n = 0; n < taps; ++n) {
        const double m = static_cast<double>(n) - 0.5 * static_cast<double>(taps - 1);
        const double x = cutoff * m;
        const double sinc = x == 0.0 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
        const double ratio = m / (0.5 * static_cast<double>(taps - 1));
        h(n) = cutoff * sinc * bessel_i0(beta * std::sqrt(std::max(1.0 - ratio * ratio, 0.0))) / i0Beta;
    }
    h *= static_cast<double>(p) / h.sum();
    // upfirdn(h, x, p, q, mode="reflect") with h delayed by n_pre_pad zeros, from output sample n_pre_remove on:
    // y[m] = sum_k h[k] u[m q - k], u the reflected input with p - 1 zeros between its samples
    const Index prePad = q - half % q;
    const Index preRemove = (half + prePad) / q;
    const auto reflected = [nIn](Index i) {
        while (i < 0 || i >= nIn) {
            i = i < 0 ? -i : 2 * (nIn - 1) - i;
        }
        return i;
    };
    MatrixXd result(matData.rows(), finalLen);
    for (Index out = 0; out < finalLen; ++out) {
        const Index position = (out + preRemove) * q - prePad; // the index into u of h[0]
        // u[j] is a sample where j = position - k is a multiple of p
        Index k = position % p;
        if (k < 0) {
            k += p;
        }
        VectorXd sum = VectorXd::Zero(matData.rows());
        for (; k < taps; k += p) {
            const Index j = (position - k) / p;
            sum += h(k) * matData.col(nIn == 1 ? 0 : reflected(j));
        }
        result.col(out) = sum;
    }
    return result;
}
