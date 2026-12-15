//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ssd.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of the Spatio-Spectral Decomposition narrowband enhancer.
 *
 * Internally band-passes the input continuous data twice — once for the
 * signal band and once for the flanking noise band — with a zero-phase
 * windowed-sinc FIR (forward + reverse pass), computes the two
 * covariance matrices, shrinks the noise covariance towards a scaled
 * identity by @c regParam, and solves the generalised eigenproblem
 * @f$\Sigma_s w = \lambda \Sigma_n w@f$ via Eigen's
 * @c GeneralizedSelfAdjointEigenSolver. The leading @c n_components
 * eigenvectors are stored as filters; their pseudoinverse columns are
 * stored as patterns and the eigenvalues themselves are kept verbatim
 * as the per-component signal-band-to-noise-band power ratio that the
 * caller uses to decide on the effective rank.
 *
 * @ref SSD::transform returns the projection of the input
 * into the (lower-dimensional) signal subspace, while
 * @ref SSD::apply performs the low-rank back-projection
 * @f$X_{\text{clean}} = A_{:,1:k} W_{1:k,:} X@f$ to produce a sensor-
 * space denoised reconstruction with the broadband background
 * suppressed but the narrowband oscillation of interest preserved.
 * The bandpass kernel is generated on the fly per call: this trades a
 * negligible amount of compute for the freedom to reuse the same fitted
 * model with different sampling rates downstream.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ssd.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================

SSD::SSD(int nComponents, double regParam)
: m_nComponents(nComponents)
, m_regParam(regParam)
{
}

//=============================================================================================================

void SSD::fit(const Ref<const MatrixXd>& data,
              double sfreq,
              double signalLow, double signalHigh,
              double noiseLow, double noiseHigh)
{
    if (noiseLow > signalLow || signalHigh > noiseHigh) {
        throw std::invalid_argument(
            "SSD::fit: signal band must be within noise band");
    }

    const auto n_ch = data.rows();
    const auto n_times = data.cols();

    if (n_ch < 2 || n_times < 2) {
        throw std::invalid_argument(
            "SSD::fit: data must have >= 2 channels and >= 2 time points");
    }

    int n_comp = std::min(m_nComponents, static_cast<int>(n_ch));

    // Mean-center
    MatrixXd centered = data.colwise() - data.rowwise().mean();

    // Bandpass filter for signal and noise bands
    MatrixXd data_signal = bandpassFilter(centered, sfreq, signalLow, signalHigh);
    MatrixXd data_noise = bandpassFilter(centered, sfreq, noiseLow, noiseHigh);

    // Covariance matrices
    MatrixXd cov_signal = (data_signal * data_signal.transpose()) / static_cast<double>(n_times - 1);
    MatrixXd cov_noise = (data_noise * data_noise.transpose()) / static_cast<double>(n_times - 1);

    // Regularize noise covariance
    cov_noise += m_regParam * cov_noise.trace() / static_cast<double>(n_ch) * MatrixXd::Identity(n_ch, n_ch);

    // Generalized eigenvalue problem: C_signal w = λ C_noise w
    GeneralizedSelfAdjointEigenSolver<MatrixXd> ges(cov_signal, cov_noise);
    if (ges.info() != Eigen::Success) {
        throw std::runtime_error(
            "SSD::fit: eigenvalue decomposition failed");
    }

    // Eigenvalues ascending → reverse for descending
    VectorXd evals = ges.eigenvalues().reverse();
    MatrixXd evecs = ges.eigenvectors().rowwise().reverse();

    m_eigenvalues = evals.head(n_comp);
    m_filters = evecs.leftCols(n_comp).transpose(); // (n_comp × n_ch)

    // Patterns: A = C W inv(W^T C W)
    MatrixXd cov_full = (centered * centered.transpose()) / static_cast<double>(n_times - 1);
    MatrixXd WtCW = m_filters * cov_full * m_filters.transpose();
    m_patterns = (cov_full * m_filters.transpose() * WtCW.inverse()); // (n_ch × n_comp)

    m_allFilters = m_filters;
    m_allPatterns = m_patterns.transpose();
    m_bands << sfreq, signalLow, signalHigh, noiseLow, noiseHigh;
    m_fitted = true;
}

//=============================================================================================================

MatrixXd SSD::transform(const Ref<const MatrixXd>& data) const
{
    if (!m_fitted) {
        throw std::runtime_error("SSD::transform: not fitted");
    }
    return m_filters * data;
}

//=============================================================================================================

MatrixXd SSD::fitTransform(const Ref<const MatrixXd>& data,
                           double sfreq,
                           double signalLow, double signalHigh,
                           double noiseLow, double noiseHigh)
{
    fit(data, sfreq, signalLow, signalHigh, noiseLow, noiseHigh);
    return transform(data);
}

//=============================================================================================================

MatrixXd SSD::apply(const Ref<const MatrixXd>& data) const
{
    if (!m_fitted) {
        throw std::runtime_error("SSD::apply: not fitted");
    }

    // Denoise: project to SSD space, then reconstruct using patterns
    // patterns_ is (n_ch × n_comp), ssdSources is (n_comp × n_times)
    MatrixXd ssdSources = transform(data);
    return m_patterns * ssdSources;
}

//=============================================================================================================

const MatrixXd& SSD::filters() const
{
    if (!m_fitted) {
        throw std::runtime_error("SSD::filters: not fitted");
    }
    return m_filters;
}

//=============================================================================================================

const MatrixXd& SSD::patterns() const
{
    if (!m_fitted) {
        throw std::runtime_error("SSD::patterns: not fitted");
    }
    return m_patterns;
}

//=============================================================================================================

const VectorXd& SSD::eigenvalues() const
{
    if (!m_fitted) {
        throw std::runtime_error("SSD::eigenvalues: not fitted");
    }
    return m_eigenvalues;
}

//=============================================================================================================

bool SSD::isFitted() const
{
    return m_fitted;
}

//=============================================================================================================

SSD SSD::fromDecomposition(MatrixXd filters, MatrixXd patterns, VectorXd eigenvalues, int nComponents, const Eigen::Vector<double, 5>& bands)
{
    if (filters.rows() == 0 || patterns.rows() != filters.rows() || patterns.cols() != filters.cols()) {
        throw std::invalid_argument("SSD::fromDecomposition: filters and patterns must have the same, non-zero shape");
    }
    SSD out(nComponents);
    const Eigen::Index n = std::clamp<Eigen::Index>(nComponents, 1, filters.rows());
    out.m_filters = filters.topRows(n);
    out.m_patterns = patterns.topRows(n).transpose();
    out.m_eigenvalues = std::move(eigenvalues);
    out.m_allFilters = std::move(filters);
    out.m_allPatterns = std::move(patterns);
    out.m_bands = bands;
    out.m_fitted = true;
    return out;
}

//=============================================================================================================

const MatrixXd& SSD::allFilters() const
{
    return m_allFilters;
}

//=============================================================================================================

const MatrixXd& SSD::allPatterns() const
{
    return m_allPatterns;
}

//=============================================================================================================

const Eigen::Vector<double, 5>& SSD::bands() const
{
    return m_bands;
}

//=============================================================================================================

MatrixXd SSD::bandpassFilter(const MatrixXd& data,
                             double sfreq,
                             double lowFreq,
                             double highFreq)
{
    const auto n_ch = data.rows();
    const auto n_times = data.cols();

    int filter_order = std::min(
        static_cast<int>(std::round(3.0 * sfreq / lowFreq)),
        static_cast<int>(n_times) - 1);
    if (filter_order % 2 != 0)
        ++filter_order;
    filter_order = std::min(filter_order, 128);

    const int half = filter_order / 2;
    const double pi = std::numbers::pi;

    // Windowed-sinc coefficients
    VectorXd h(filter_order + 1);
    double w_low = 2.0 * pi * lowFreq / sfreq;
    double w_high = 2.0 * pi * highFreq / sfreq;

    for (int i = 0; i <= filter_order; ++i) {
        int n = i - half;
        if (n == 0) {
            h(i) = (w_high - w_low) / pi;
        } else {
            h(i) = (std::sin(w_high * static_cast<double>(n)) - std::sin(w_low * static_cast<double>(n))) / (pi * static_cast<double>(n));
        }
        // Hamming window
        h(i) *= 0.54 - 0.46 * std::cos(2.0 * pi * static_cast<double>(i) / static_cast<double>(filter_order));
    }

    // Normalize to unit gain at center frequency
    double center = (lowFreq + highFreq) / 2.0;
    double w_center = 2.0 * pi * center / sfreq;
    double gain = 0.0;
    for (int i = 0; i <= filter_order; ++i) {
        gain += h(i) * std::cos(w_center * static_cast<double>(i - half));
    }
    if (std::abs(gain) > 1e-12)
        h /= std::abs(gain);

    // Forward + reverse convolution (zero-phase)
    MatrixXd result(n_ch, n_times);

    for (Index ch = 0; ch < n_ch; ++ch) {
        VectorXd forward(n_times);
        for (Index t = 0; t < n_times; ++t) {
            double sum = 0.0;
            for (int k = 0; k <= filter_order; ++k) {
                auto idx = t - k;
                if (idx >= 0 && idx < n_times)
                    sum += h(k) * data(ch, idx);
            }
            forward(t) = sum;
        }

        VectorXd backward(n_times);
        for (Index t = n_times - 1; t >= 0; --t) {
            double sum = 0.0;
            for (int k = 0; k <= filter_order; ++k) {
                auto idx = t + k;
                if (idx >= 0 && idx < n_times)
                    sum += h(k) * forward(idx);
            }
            backward(t) = sum;
        }

        result.row(ch) = backward.transpose();
    }

    return result;
}
