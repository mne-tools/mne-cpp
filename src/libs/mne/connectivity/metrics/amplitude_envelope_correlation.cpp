//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     amplitude_envelope_correlation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    AmplitudeEnvelopeCorrelation class implementation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "amplitude_envelope_correlation.h"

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
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

/** The smallest product of powers of 2, 3 and 5 at least @p target, as mne.filter.next_fast_len. */
Index next_fast_len(Index target)
{
    if (target <= 6) {
        return std::max<Index>(target, 1);
    }
    Index best = 1;
    while (best < target) {
        best *= 2;
    }
    for (Index p5 = 1; p5 < best; p5 *= 5) {
        for (Index p35 = p5; p35 < best; p35 *= 3) {
            Index n = p35;
            while (n < target) {
                n *= 2;
            }
            best = std::min(best, n);
        }
    }
    return best;
}

/** The analytic signal of @p signal as scipy.signal.hilbert(signal, N=nFft)[:n_samples]. */
VectorXcd analytic_signal(const VectorXd& signal, Index nFft)
{
    const Index n = signal.size();
    const Index nPad = std::max<Index>(nFft, n);
    if (n == 0) {
        return VectorXcd();
    }
    VectorXd padded = VectorXd::Zero(nPad);
    padded.head(n) = signal;

    FFT<double> fft;
    fft.SetFlag(FFT<double>::HalfSpectrum);
    VectorXcd half;
    fft.fwd(half, padded);

    VectorXcd spec = VectorXcd::Zero(nPad);
    spec.head(half.size()) = half;
    spec.segment(1, (nPad - 1) / 2) *= 2.0;

    fft.ClearFlag(FFT<double>::HalfSpectrum);
    VectorXcd analytic;
    fft.inv(analytic, spec);
    return analytic.head(n);
}

/** The rows minus their means and the norms of those, 1 for a constant row, as envelope_correlation. */
std::pair<MatrixXd, VectorXd> centred(const MatrixXd& rows)
{
    MatrixXd out = rows.colwise() - rows.rowwise().mean();
    VectorXd norms = out.rowwise().norm();
    for (Index k = 0; k < norms.size(); ++k) {
        norms(k) = norms(k) == 0.0 ? 1.0 : norms(k);
    }
    return {std::move(out), std::move(norms)};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MatrixXd AmplitudeEnvelopeCorrelation::compute(const MatrixXd& matData)
{
    const int nSig = static_cast<int>(matData.rows());
    const int nSamples = static_cast<int>(matData.cols());

    MatrixXd aec = MatrixXd::Identity(nSig, nSig);

    if (nSig < 2 || nSamples < 2)
        return aec;

    // Compute envelopes
    MatrixXd envs(nSig, nSamples);
    for (int i = 0; i < nSig; ++i) {
        envs.row(i) = hilbertEnvelope(matData.row(i).transpose()).transpose();
    }

    // Pairwise correlation of envelopes
    for (int i = 0; i < nSig; ++i) {
        for (int j = i + 1; j < nSig; ++j) {
            double r = pearsonCorrelation(envs.row(i).transpose(), envs.row(j).transpose());
            aec(i, j) = r;
            aec(j, i) = r;
        }
    }

    return aec;
}

//=============================================================================================================

MatrixXd AmplitudeEnvelopeCorrelation::computeOrthogonalized(const MatrixXd& matData)
{
    const int nSig = static_cast<int>(matData.rows());
    const int nSamples = static_cast<int>(matData.cols());

    MatrixXd aec = MatrixXd::Identity(nSig, nSig);

    if (nSig < 2 || nSamples < 2)
        return aec;

    // For orthogonalized AEC, we orthogonalize signal j w.r.t. i, then correlate envelopes
    for (int i = 0; i < nSig; ++i) {
        VectorXd si = matData.row(i).transpose();
        VectorXd envI = hilbertEnvelope(si);

        for (int j = i + 1; j < nSig; ++j) {
            VectorXd sj = matData.row(j).transpose();

            // Orthogonalize j w.r.t. i: sj_orth = sj - (sj·si / si·si) * si
            double siNorm2 = si.squaredNorm();
            VectorXd sjOrth_ij;
            if (siNorm2 > 1e-30)
                sjOrth_ij = sj - (sj.dot(si) / siNorm2) * si;
            else
                sjOrth_ij = sj;

            VectorXd envJOrth = hilbertEnvelope(sjOrth_ij);
            double r_ij = std::abs(pearsonCorrelation(envI, envJOrth));

            // Orthogonalize i w.r.t. j
            double sjNorm2 = sj.squaredNorm();
            VectorXd siOrth_ji;
            if (sjNorm2 > 1e-30)
                siOrth_ji = si - (si.dot(sj) / sjNorm2) * sj;
            else
                siOrth_ji = si;

            VectorXd envJ = hilbertEnvelope(sj);
            VectorXd envIOrth = hilbertEnvelope(siOrth_ji);
            double r_ji = std::abs(pearsonCorrelation(envIOrth, envJ));

            // Symmetrise
            double r = (r_ij + r_ji) / 2.0;
            aec(i, j) = r;
            aec(j, i) = r;
        }
    }

    return aec;
}

//=============================================================================================================

VectorXd AmplitudeEnvelopeCorrelation::hilbertEnvelope(const VectorXd& signal, int nFft)
{
    return analytic_signal(signal, nFft).cwiseAbs();
}

//=============================================================================================================

MatrixXd AmplitudeEnvelopeCorrelation::envelopeCorrelation(const MatrixXd& epoch, bool orthogonalize, bool log, bool absolute)
{
    const Index signals = epoch.rows();
    const Index samples = epoch.cols();
    MatrixXd corr = MatrixXd::Zero(signals, signals);
    if (signals == 0 || samples == 0) {
        return corr;
    }
    const Index nFft = next_fast_len(samples);
    MatrixXcd analytic(signals, samples);
    for (Index k = 0; k < signals; ++k) {
        analytic.row(k) = analytic_signal(epoch.row(k).transpose(), nFft).transpose();
    }
    MatrixXd magnitude = analytic.cwiseAbs();
    // The unit phasors conj(z) / |z| the other signals are orthogonalised to
    const MatrixXcd phasors = analytic.conjugate().cwiseQuotient(magnitude.cast<std::complex<double>>());
    if (log) {
        magnitude = magnitude.cwiseAbs2().array().log().matrix();
    }
    const auto [envelopes, norms] = centred(magnitude);
    for (Index i = 0; i < signals; ++i) {
        if (!orthogonalize) {
            // The envelope of i itself; the centred envelopes of the others make it a Pearson correlation
            for (Index k = 0; k < signals; ++k) {
                corr(i, k) = magnitude.row(i).dot(envelopes.row(k)) / norms(k) / norms(i);
            }
            continue;
        }
        // Signal i orthogonalised to each signal k: |Im(z_i conj(z_k) / |z_k|)|; to itself the constant 1
        MatrixXd orthogonal = (phasors.array().rowwise() * analytic.row(i).array()).imag().abs().matrix();
        orthogonal.row(i).setOnes();
        if (log) {
            orthogonal = orthogonal.cwiseAbs2().array().log().matrix();
        }
        const auto [orthCentred, orthNorms] = centred(orthogonal);
        for (Index k = 0; k < signals; ++k) {
            corr(i, k) = orthCentred.row(k).dot(envelopes.row(k)) / norms(k) / orthNorms(k);
        }
    }
    if (orthogonalize) {
        if (absolute) {
            corr = corr.cwiseAbs();
        }
        const MatrixXd transposed = corr.transpose();
        corr = (corr + transposed) / 2.0;
    }
    return corr;
}

//=============================================================================================================

MatrixXd AmplitudeEnvelopeCorrelation::envelopeCorrelation(const std::vector<MatrixXd>& epochs, bool orthogonalize, bool log, bool absolute)
{
    if (epochs.empty()) {
        return MatrixXd();
    }
    MatrixXd mean = MatrixXd::Zero(epochs.front().rows(), epochs.front().rows());
    for (const MatrixXd& epoch : epochs) {
        if (epoch.rows() != mean.rows()) {
            return MatrixXd();
        }
        mean += envelopeCorrelation(epoch, orthogonalize, log, absolute);
    }
    return mean / static_cast<double>(epochs.size());
}

//=============================================================================================================

double AmplitudeEnvelopeCorrelation::pearsonCorrelation(const VectorXd& a, const VectorXd& b)
{
    const int n = static_cast<int>(a.size());
    if (n < 2 || b.size() != n)
        return 0.0;

    double meanA = a.mean();
    double meanB = b.mean();

    VectorXd ac = a.array() - meanA;
    VectorXd bc = b.array() - meanB;

    double stdA = std::sqrt(ac.squaredNorm() / static_cast<double>(n - 1));
    double stdB = std::sqrt(bc.squaredNorm() / static_cast<double>(n - 1));

    if (stdA < 1e-15 || stdB < 1e-15)
        return 0.0;

    return ac.dot(bc) / (static_cast<double>(n - 1) * stdA * stdB);
}
