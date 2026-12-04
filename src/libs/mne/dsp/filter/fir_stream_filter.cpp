//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fir_stream_filter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of FIRStreamFilter, fir_filter_causal() and minimum_phase_fir().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fir_stream_filter.h"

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
#include <limits>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/**
 * out[i] = sum over j of reversed[j] * line[i + j], for i < samples: the causal convolution of the samples that
 * follow taps - 1 samples of history in @p line. The kernel of fir_filter_causal() and of the direct method, so
 * both add in the same order.
 */
void convolve_line(const double* reversed, Index taps, const double* line, double* out, Index stride, Index samples) noexcept MNE_NONBLOCKING
{
    for (Index i = 0; i < samples; ++i) {
        double sum = 0.0;
        for (Index j = 0; j < taps; ++j) {
            sum += reversed[j] * line[i + j];
        }
        out[i * stride] = sum;
    }
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

MatrixXd mne::fir_filter_causal(const MatrixXd& data, const RowVectorXd& coefficients)
{
    const Index taps = coefficients.size();
    if (taps == 0 || data.size() == 0) {
        return data;
    }
    const RowVectorXd reversed = coefficients.reverse();
    MatrixXd out(data.rows(), data.cols());
    RowVectorXd line = RowVectorXd::Zero(taps - 1 + data.cols());
    for (Index c = 0; c < data.rows(); ++c) {
        line.tail(data.cols()) = data.row(c);
        convolve_line(reversed.data(), taps, line.data(), &out(c, 0), out.outerStride(), data.cols());
    }
    return out;
}

//=============================================================================================================

RowVectorXd mne::minimum_phase_fir(const RowVectorXd& coefficients, Index n_fft)
{
    const Index taps = coefficients.size();
    if (taps < 2) {
        return coefficients;
    }
    Index size = 1;
    const Index wanted = n_fft > 0 ? std::max(n_fft, taps) : 200 * (taps - 1);
    while (size < wanted) {
        size <<= 1;
    }

    FFT<double> fft;
    VectorXcd padded = VectorXcd::Zero(size);
    padded.head(taps) = coefficients.transpose().cast<std::complex<double>>();
    VectorXcd spectrum;
    fft.fwd(spectrum, padded);
    VectorXd magnitude = spectrum.cwiseAbs();
    double smallest = std::numeric_limits<double>::infinity();
    for (Index k = 0; k < size; ++k) {
        if (magnitude(k) > 0.0) {
            smallest = std::min(smallest, magnitude(k));
        }
    }
    if (!std::isfinite(smallest)) {
        return RowVectorXd::Zero(taps);
    }
    magnitude.array() += 1e-7 * smallest;

    // Real cepstrum of log|H|, folded onto the positive quefrencies: the cepstrum of the minimum-phase filter. As in
    // scipy, quefrency 0 keeps weight 1, 1 to size / 2 - 1 get 2, size / 2 and above 0
    VectorXcd cepstrum;
    fft.inv(cepstrum, magnitude.array().log().matrix().cast<std::complex<double>>().eval());
    VectorXcd folded = VectorXcd::Zero(size);
    folded(0) = cepstrum(0).real();
    for (Index k = 1; k < size / 2; ++k) {
        folded(k) = 2.0 * cepstrum(k).real();
    }
    VectorXcd logSpectrum;
    fft.fwd(logSpectrum, folded);
    VectorXcd minimum;
    fft.inv(minimum, logSpectrum.array().exp().matrix().eval());
    return minimum.head(taps).real().transpose();
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

/** The FFT plan, the kernel's spectrum and the buffers of one block. */
struct FIRStreamFilter::Spectrum
{
    FFT<double> fft;
    Index size = 0;                           /**< Transform length, a power of two >= max_samples + taps - 1. */
    std::vector<std::complex<double>> kernel; /**< Half spectrum of the zero-padded kernel. */
    std::vector<std::complex<double>> bins;   /**< Spectrum of a block; room for a full spectrum. */
    std::vector<double> time;                 /**< A zero-padded block, then its filtered version. */
};

//=============================================================================================================

FIRStreamFilter::FIRStreamFilter() = default;

FIRStreamFilter::~FIRStreamFilter() = default;

FIRStreamFilter::FIRStreamFilter(FIRStreamFilter&& other) noexcept = default;

FIRStreamFilter& FIRStreamFilter::operator=(FIRStreamFilter&& other) noexcept = default;

//=============================================================================================================

FIRStreamFilter::FIRStreamFilter(const RowVectorXd& coefficients, int channels, Index max_samples, Method method)
: m_coefficients(coefficients)
, m_reversed(coefficients.reverse())
, m_maxSamples(std::max<Index>(max_samples, 1))
{
    const Index taps = m_coefficients.size();
    const Index rows = std::max(channels, 0);
    if (method == Method::Auto) {
        method = taps <= kDirectTaps ? Method::Direct : Method::OverlapAdd;
    }
    m_method = method;
    m_history = MatrixXd::Zero(rows, std::max<Index>(taps - 1, 0));
    if (m_method == Method::Direct) {
        m_line = RowVectorXd::Zero(std::max<Index>(taps - 1, 0) + m_maxSamples);
        return;
    }
    auto spectrum = std::make_unique<Spectrum>();
    spectrum->fft.SetFlag(FFT<double>::HalfSpectrum);
    spectrum->size = 1;
    while (spectrum->size < m_maxSamples + std::max<Index>(taps - 1, 0)) {
        spectrum->size <<= 1;
    }
    const auto size = static_cast<std::size_t>(spectrum->size);
    spectrum->kernel.assign(size, {});
    spectrum->bins.assign(size, {});
    spectrum->time.assign(size, 0.0);
    std::copy(m_coefficients.data(), m_coefficients.data() + taps, spectrum->time.begin());
    spectrum->fft.fwd(spectrum->kernel.data(), spectrum->time.data(), spectrum->size);
    // A transform each way makes the plans and the scratch buffers of the FFT, so process() allocates nothing
    spectrum->fft.inv(spectrum->time.data(), spectrum->kernel.data(), spectrum->size);
    std::fill(spectrum->time.begin(), spectrum->time.end(), 0.0);
    m_spectrum = std::move(spectrum);
}

//=============================================================================================================

// NOLINTNEXTLINE(performance-unnecessary-value-param): Eigen::Ref is a view, passed by value as Eigen documents
bool FIRStreamFilter::process(Ref<MatrixXd> block) noexcept MNE_NONBLOCKING
{
    if (block.rows() != m_history.rows() || block.cols() > m_maxSamples) {
        return false;
    }
    if (block.cols() == 0 || m_coefficients.size() == 0) {
        return true;
    }
    if (m_method == Method::Direct) {
        process_direct(block);
    } else {
        process_overlap_add(block);
    }
    return true;
}

//=============================================================================================================

MNE_NONBLOCKING_UNCHECKED_BEGIN
void FIRStreamFilter::process_direct(Ref<MatrixXd> block) noexcept MNE_NONBLOCKING
{
    // Each channel's history and block lie side by side in m_line, so every output is one dot product
    const Index taps = m_coefficients.size();
    const Index kept = taps - 1;
    const Index n = block.cols();
    for (Index c = 0; c < block.rows(); ++c) {
        m_line.head(kept) = m_history.row(c);
        m_line.segment(kept, n) = block.row(c);
        convolve_line(m_reversed.data(), taps, m_line.data(), &block(c, 0), block.outerStride(), n);
        m_history.row(c) = m_line.segment(n, kept);
    }
}

//=============================================================================================================

void FIRStreamFilter::process_overlap_add(Ref<MatrixXd> block) noexcept MNE_NONBLOCKING
{
    // Linear convolution of the block by FFT; the part beyond the block is the tail that the next blocks add
    Spectrum& s = *m_spectrum;
    const Index kept = m_coefficients.size() - 1;
    const Index n = block.cols();
    const Index bins = s.size / 2 + 1;
    for (Index c = 0; c < block.rows(); ++c) {
        for (Index i = 0; i < n; ++i) {
            s.time[static_cast<std::size_t>(i)] = block(c, i);
        }
        std::fill(s.time.begin() + n, s.time.end(), 0.0);
        s.fft.fwd(s.bins.data(), s.time.data(), s.size);
        for (Index k = 0; k < bins; ++k) {
            s.bins[static_cast<std::size_t>(k)] *= s.kernel[static_cast<std::size_t>(k)];
        }
        s.fft.inv(s.time.data(), s.bins.data(), s.size);
        auto tail = m_history.row(c);
        for (Index i = 0; i < n; ++i) {
            block(c, i) = s.time[static_cast<std::size_t>(i)] + (i < kept ? tail(i) : 0.0);
        }
        // In place: tail(j) reads the old tail(n + j), which lies after every entry written so far
        for (Index j = 0; j < kept; ++j) {
            tail(j) = s.time[static_cast<std::size_t>(n + j)] + (n + j < kept ? tail(n + j) : 0.0);
        }
    }
}
MNE_NONBLOCKING_UNCHECKED_END

//=============================================================================================================

void FIRStreamFilter::reset() noexcept MNE_NONBLOCKING
{
    m_history.setZero();
}

//=============================================================================================================

int FIRStreamFilter::channels() const noexcept
{
    return static_cast<int>(m_history.rows());
}

//=============================================================================================================

Index FIRStreamFilter::max_samples() const noexcept
{
    return m_maxSamples;
}

//=============================================================================================================

FIRStreamFilter::Method FIRStreamFilter::method() const noexcept
{
    return m_method;
}

//=============================================================================================================

const RowVectorXd& FIRStreamFilter::coefficients() const noexcept
{
    return m_coefficients;
}
