//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     iir_filter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of IIRFilter.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "iir_filter.h"

#include <mne/base/log.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <cmath>
#include <complex>
#include <algorithm>
#include <numbers>
#include <array>
#include <iterator>
#include <span>
#include <stdexcept>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// CONSTANTS
//=============================================================================================================

static constexpr double PI = std::numbers::pi;

//=============================================================================================================
// PRIVATE HELPERS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * @brief Evaluate the magnitude of H(z) at z = e^{j*w}, where w is in rad/sample.
 */
double evalMagnitude(const std::vector<IIRBiquad>& sos, double omega)
{
    std::complex<double> z(std::cos(omega), std::sin(omega));
    std::complex<double> H(1.0, 0.0);

    for (const IIRBiquad& bq : sos) {
        std::complex<double> zinv = 1.0 / z;
        std::complex<double> zinv2 = zinv * zinv;
        std::complex<double> num = bq.b0 + bq.b1 * zinv + bq.b2 * zinv2;
        std::complex<double> den = 1.0 + bq.a1 * zinv + bq.a2 * zinv2;
        H *= num / den;
    }
    return std::abs(H);
}

} // anonymous namespace

//=============================================================================================================
// MEMBER DEFINITIONS
//=============================================================================================================

std::vector<IIRBiquad> IIRFilter::designButterworth(int iOrder,
                                                    FilterType type,
                                                    double dCutoffLow,
                                                    double dCutoffHigh,
                                                    double dSFreq)
{
    // Adapted from scipy.signal.butter (buttap, lp2lp_zpk, lp2hp_zpk, lp2bp_zpk, lp2bs_zpk, bilinear_zpk), the
    // design of mne.filter.construct_iir_filter (BSD-3-Clause)
    if (iOrder < 1) {
        Log::warning("IIRFilter::designButterworth: order must be >= 1, got {}", iOrder);
        return {};
    }
    using Complex = std::complex<double>;
    const double fs2 = 2.0 * dSFreq;
    const double low = fs2 * std::tan(PI * dCutoffLow / dSFreq);
    const double high = (type == BandPass || type == BandStop) ? fs2 * std::tan(PI * dCutoffHigh / dSFreq) : 0.0;
    const double center = std::sqrt(low * high);
    const double width = high - low;

    // The analogue poles and zeros
    std::vector<Complex> poles;
    std::vector<Complex> zeros;
    for (int m = -iOrder + 1; m < iOrder; m += 2) {
        const Complex proto = -std::exp(Complex(0.0, PI * m / (2.0 * iOrder)));
        switch (type) {
            case LowPass:
                poles.push_back(low * proto);
                break;
            case HighPass:
                poles.push_back(low / proto);
                zeros.emplace_back(0.0, 0.0);
                break;
            case BandPass: {
                const Complex shifted = proto * width / 2.0;
                const Complex root = std::sqrt(shifted * shifted - center * center);
                poles.push_back(shifted + root);
                poles.push_back(shifted - root);
                zeros.emplace_back(0.0, 0.0);
                break;
            }
            case BandStop: {
                const Complex shifted = (width / 2.0) / proto;
                const Complex root = std::sqrt(shifted * shifted - center * center);
                poles.push_back(shifted + root);
                poles.push_back(shifted - root);
                zeros.emplace_back(0.0, center);
                zeros.emplace_back(0.0, -center);
                break;
            }
        }
    }
    // The bilinear transform; the zeros at infinity go to z = -1
    const auto bilinear = [fs2](Complex s) {
        return (fs2 + s) / (fs2 - s);
    };
    std::vector<Complex> zPoles;
    std::vector<Complex> zZeros;
    for (const Complex& pole : poles) {
        zPoles.push_back(bilinear(pole));
    }
    for (const Complex& zero : zeros) {
        zZeros.push_back(bilinear(zero));
    }
    while (zZeros.size() < zPoles.size()) {
        zZeros.emplace_back(-1.0, 0.0);
    }

    // Second-order sections: each pole of positive imaginary part with its conjugate, the real poles in pairs, each
    // with two zeros (a zero of positive imaginary part with its conjugate, else two real ones)
    std::vector<Complex> pairedPoles;
    std::vector<double> realPoles;
    for (const Complex& pole : zPoles) {
        if (std::abs(pole.imag()) <= 1e-14 * std::abs(pole)) {
            realPoles.push_back(pole.real());
        } else if (pole.imag() > 0.0) {
            pairedPoles.push_back(pole);
        }
    }
    std::vector<Complex> pairedZeros;
    std::vector<double> realZeros;
    for (const Complex& zero : zZeros) {
        if (std::abs(zero.imag()) <= 1e-14 * std::max(std::abs(zero), 1.0)) {
            realZeros.push_back(zero.real());
        } else if (zero.imag() > 0.0) {
            pairedZeros.push_back(zero);
        }
    }
    // For a band-pass each section takes a zero at 1 and one at -1
    std::ranges::sort(realZeros);
    std::vector<double> alternating;
    for (std::size_t lo = 0, hi = realZeros.size(); lo < hi;) {
        alternating.push_back(realZeros[lo++]);
        if (lo < hi) {
            alternating.push_back(realZeros[--hi]);
        }
    }
    std::size_t nextReal = 0;
    std::size_t nextPaired = 0;
    const auto numerator = [&](IIRBiquad& section, bool second) {
        if (nextPaired < pairedZeros.size() && second) {
            const Complex zero = pairedZeros[nextPaired++];
            section.b0 = 1.0;
            section.b1 = -2.0 * zero.real();
            section.b2 = std::norm(zero);
            return;
        }
        const double z1 = nextReal < alternating.size() ? alternating[nextReal++] : 0.0;
        if (!second) {
            section.b0 = 1.0;
            section.b1 = -z1;
            section.b2 = 0.0;
            return;
        }
        const double z2 = nextReal < alternating.size() ? alternating[nextReal++] : 0.0;
        section.b0 = 1.0;
        section.b1 = -(z1 + z2);
        section.b2 = z1 * z2;
    };
    std::vector<IIRBiquad> sos;
    for (const Complex& pole : pairedPoles) {
        IIRBiquad section;
        section.a1 = -2.0 * pole.real();
        section.a2 = std::norm(pole);
        numerator(section, true);
        sos.push_back(section);
    }
    for (std::size_t k = 0; k < realPoles.size(); k += 2) {
        IIRBiquad section;
        const bool pair = k + 1 < realPoles.size();
        section.a1 = pair ? -(realPoles[k] + realPoles[k + 1]) : -realPoles[k];
        section.a2 = pair ? realPoles[k] * realPoles[k + 1] : 0.0;
        numerator(section, pair);
        sos.push_back(section);
    }

    // The gain: one in the pass band (at DC, Nyquist or the centre of the band, which the bilinear transform maps
    // from the analogue one), in the first section as scipy's zpk2sos
    double omega = 0.0;
    if (type == HighPass) {
        omega = PI;
    } else if (type == BandPass) {
        omega = 2.0 * std::atan(center / fs2);
    }
    const double gain = evalMagnitude(sos, omega);
    if (!sos.empty() && gain > 0.0) {
        sos.front().b0 /= gain;
        sos.front().b1 /= gain;
        sos.front().b2 /= gain;
    }
    return sos;
}

//=============================================================================================================

namespace
{

void filter_from_rest(std::span<double> samples, const std::vector<IIRBiquad>& sos)
{
    for (const IIRBiquad& bq : sos) {
        double s1 = 0.0;
        double s2 = 0.0;
        IIRFilter::runSection(bq, samples.data(), std::ssize(samples), 1, s1, s2);
    }
}

} // namespace

std::vector<double> IIRFilter::applySos(std::span<const double> samples, const std::vector<IIRBiquad>& sos)
{
    std::vector<double> result(samples.begin(), samples.end());
    filter_from_rest(result, sos);
    return result;
}

//=============================================================================================================

void IIRFilter::runSection(const IIRBiquad& bq, double* data, std::ptrdiff_t samples, std::ptrdiff_t stride, double& s1, double& s2) noexcept MNE_NONBLOCKING
{
    // Direct-form II transposed: y = b0 x + s1; s1 = b1 x - a1 y + s2; s2 = b2 x - a2 y.
    double z1 = s1;
    double z2 = s2;
    for (std::ptrdiff_t i = 0; i < samples; ++i) {
        double& v = data[i * stride];
        const double xi = v;
        const double yi = bq.b0 * xi + z1;
        z1 = bq.b1 * xi - bq.a1 * yi + z2;
        z2 = bq.b2 * xi - bq.a2 * yi;
        v = yi;
    }
    s1 = z1;
    s2 = z2;
}

//=============================================================================================================
// DEFINE MEMBER METHODS IIRStreamFilter
//=============================================================================================================

IIRStreamFilter::IIRStreamFilter(const std::vector<IIRBiquad>& sos, int channels)
: m_sos(sos)
, m_channels(static_cast<std::size_t>(std::max(channels, 0)))
{
    if (m_channels && sos.size() > m_state.max_size() / m_channels) {
        throw std::length_error("IIR state exceeds the maximum number of delay pairs");
    }
    m_state.resize(m_channels * sos.size());
}

bool IIRStreamFilter::process(MatrixView<double> block) noexcept MNE_NONBLOCKING
{
    if (block.extent(0) != m_channels) {
        return false;
    }
    if (block.empty()) {
        return true;
    }
    const auto samples = static_cast<std::ptrdiff_t>(block.extent(1));
    const auto stride = static_cast<std::ptrdiff_t>(block.stride(1));
    for (std::size_t c = 0; c < block.extent(0); ++c) {
        for (std::size_t k = 0; k < m_sos.size(); ++k) {
            Delay& delay = m_state[c * m_sos.size() + k];
            IIRFilter::runSection(m_sos[k], &block[c, 0], samples, stride, delay.s1, delay.s2);
        }
    }
    return true;
}

void IIRStreamFilter::reset() noexcept MNE_NONBLOCKING
{
    std::fill(m_state.begin(), m_state.end(), Delay{});
}

int IIRStreamFilter::channels() const noexcept
{
    return static_cast<int>(m_channels);
}

//=============================================================================================================

std::vector<double> IIRFilter::applyZeroPhase(std::span<const double> samples, const std::vector<IIRBiquad>& sos)
{
    std::vector<double> result(samples.begin(), samples.end());
    applyZeroPhaseInPlace(result, sos);
    return result;
}

//=============================================================================================================

void IIRFilter::applyZeroPhaseInPlace(std::span<double> samples, const std::vector<IIRBiquad>& sos)
{
    if (sos.empty() || samples.empty()) {
        return;
    }
    filter_from_rest(samples, sos);
    std::ranges::reverse(samples);
    filter_from_rest(samples, sos);
    std::ranges::reverse(samples);
}

//=============================================================================================================

Matrix<double> IIRFilter::applyZeroPhaseMatrix(MatrixView<const double> matData, const std::vector<IIRBiquad>& sos)
{
    Matrix<double> result(matData.extent(0), matData.extent(1));
    if (matData.empty() || sos.empty()) {
        std::copy_n(matData.data_handle(), matData.size(), result.data_handle());
        return result;
    }

    std::vector<double> row(matData.extent(1));
    for (std::size_t c = 0; c < matData.extent(0); ++c) {
        for (std::size_t t = 0; t < row.size(); ++t) {
            row[t] = matData[c, t];
        }
        applyZeroPhaseInPlace(row, sos);
        for (std::size_t t = 0; t < row.size(); ++t) {
            result[c, t] = row[t];
        }
    }
    return result;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

/** The steady state of every section for a unit step, as scipy.signal.sosfilt_zi (s1, s2 per section). */
std::vector<std::pair<double, double>> sosfilt_zi(const std::vector<IIRBiquad>& sos)
{
    std::vector<std::pair<double, double>> zi;
    double scale = 1.0;
    for (const IIRBiquad& section : sos) {
        // lfilter_zi: (I - companion(a).T) zi = b[1:] - a[1:] b[0]
        const double r1 = section.b1 - section.a1 * section.b0;
        const double r2 = section.b2 - section.a2 * section.b0;
        const double det = (1.0 + section.a1) + section.a2;
        const double z1 = (r1 + r2) / det;
        const double z2 = r2 - section.a2 * z1;
        zi.emplace_back(scale * z1, scale * z2);
        scale *= (section.b0 + section.b1 + section.b2) / (1.0 + section.a1 + section.a2);
    }
    return zi;
}

/** sosfilt of a row in place, each section starting from @p x0 times its steady state. */
void sosfilt_from(const std::vector<IIRBiquad>& sos, const std::vector<std::pair<double, double>>& zi, double x0, std::span<double> row)
{
    for (std::size_t k = 0; k < sos.size(); ++k) {
        double s1 = zi[k].first * x0;
        double s2 = zi[k].second * x0;
        IIRFilter::runSection(sos[k], row.data(), std::ssize(row), 1, s1, s2);
    }
}

} // namespace

//=============================================================================================================

int mne::estimate_ringing_samples(const std::vector<IIRBiquad>& sos, int max_try)
{
    constexpr int per_chunk = 1000;
    const int chunks = static_cast<int>(std::ceil(static_cast<double>(max_try) / per_chunk));
    std::vector<std::pair<double, double>> state(sos.size(), {0.0, 0.0});
    std::array<double, per_chunk> h;
    int lastGood = per_chunk;
    double threshold = 0.0;
    for (int ii = 0; ii < chunks; ++ii) {
        h.fill(0.0);
        h[0] = ii == 0 ? 1.0 : 0.0;
        for (std::size_t k = 0; k < sos.size(); ++k) {
            IIRFilter::runSection(sos[k], h.data(), h.size(), 1, state[k].first, state[k].second);
        }
        double peak = 0.0;
        for (double value : h) {
            peak = std::max(peak, std::abs(value));
        }
        threshold = std::max(0.001 * peak, threshold);
        int last = -1;
        for (int i = per_chunk - 1; i >= 0; --i) {
            if (std::abs(h[static_cast<std::size_t>(i)]) > threshold) {
                last = i;
                break;
            }
        }
        if (last < 0) {
            return (ii - 1) * per_chunk + lastGood;
        }
        lastGood = last;
    }
    Log::warning("estimate_ringing_samples: the filter still rings after {} samples", per_chunk * chunks);
    return per_chunk * chunks;
}

//=============================================================================================================

void mne::iir_filter_data(MatrixView<double> data, const std::vector<IIRBiquad>& sos, int padlen)
{
    const auto n = data.extent(1);
    if (sos.empty() || n == 0 || data.extent(0) == 0) {
        return;
    }
    const auto pad = std::min(static_cast<std::size_t>(padlen < 0 ? estimate_ringing_samples(sos) : padlen), n - 1);
    const auto zi = sosfilt_zi(sos);
    std::vector<double> ext(n + 2 * pad);
    for (std::size_t r = 0; r < data.extent(0); ++r) {
        // MNE's reflect_limited padding, confined to the current channel and analysis window.
        for (std::size_t i = 0; i < pad; ++i) {
            ext[i] = 2.0 * data[r, 0] - data[r, pad - i];
            ext[pad + n + i] = 2.0 * data[r, n - 1] - data[r, n - 2 - i];
        }
        for (std::size_t i = 0; i < n; ++i) {
            ext[pad + i] = data[r, i];
        }
        sosfilt_from(sos, zi, ext.front(), ext);
        std::ranges::reverse(ext);
        sosfilt_from(sos, zi, ext.front(), ext);
        for (std::size_t i = 0; i < n; ++i) {
            data[r, i] = ext[pad + n - 1 - i];
        }
    }
}
