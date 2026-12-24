//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     kspace_reconstruction.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    KSpaceReconstruction definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "kspace_reconstruction.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cmath>
#include <numbers>
#include <stdexcept>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

KSpaceReconstruction::KSpaceReconstruction(std::ptrdiff_t nx, std::ptrdiff_t ny, std::ptrdiff_t coils)
: m_nx(std::max<std::ptrdiff_t>(nx, 0))
, m_ny(std::max<std::ptrdiff_t>(ny, 0))
, m_fft(nx >= 2 && std::has_single_bit(static_cast<std::size_t>(nx)))
, m_profile(static_cast<std::size_t>(m_nx))
{
    const auto n = static_cast<std::size_t>(m_nx);
    const auto lines = static_cast<std::size_t>(m_ny);
    const double half = 0.5 * static_cast<double>(m_nx);
    const auto limit = m_profile.max_size();
    if ((lines && std::max(n, lines) > limit / lines) || (!m_fft && n && n > limit / n)) {
        throw std::length_error("MRI image or Fourier kernel exceeds the storage limit");
    }
    m_images.reserve(static_cast<std::size_t>(std::max<std::ptrdiff_t>(coils, 0)));
    for (std::ptrdiff_t c = 0; c < coils; ++c) {
        m_images.emplace_back(lines * n);
    }
    if (m_fft) {
        m_readoutTwiddles.resize(n / 2);
        for (std::size_t k = 0; k < n / 2; ++k) {
            m_readoutTwiddles[k] = std::polar(1.0, 2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n));
        }
        const int bits = std::countr_zero(n);
        m_bitReverse.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            std::size_t reversed = 0;
            for (int b = 0; b < bits; ++b) {
                reversed |= ((i >> b) & 1U) << (bits - 1 - b);
            }
            m_bitReverse[i] = reversed;
        }
    } else {
        m_readoutTwiddles.resize(n * n);
        for (std::size_t s = 0; s < n; ++s) {
            for (std::size_t p = 0; p < n; ++p) {
                m_readoutTwiddles[s * n + p] =
                    std::polar(1.0, 2.0 * std::numbers::pi * (static_cast<double>(s) - half) * (static_cast<double>(p) - half) / static_cast<double>(n));
            }
        }
    }
    const double halfY = 0.5 * static_cast<double>(m_ny);
    const double scale = m_nx > 0 && m_ny > 0 ? 1.0 / (static_cast<double>(m_nx) * static_cast<double>(m_ny)) : 0.0;
    m_phaseTwiddles.resize(lines * lines);
    for (std::size_t m = 0; m < lines; ++m) {
        for (std::size_t q = 0; q < lines; ++q) {
            m_phaseTwiddles[m * lines + q] =
                std::polar(1.0, 2.0 * std::numbers::pi * (static_cast<double>(m) - halfY) * (static_cast<double>(q) - halfY) / static_cast<double>(m_ny)) * scale;
        }
    }
}

//=============================================================================================================

std::ptrdiff_t KSpaceReconstruction::nx() const noexcept MNE_NONBLOCKING
{
    return m_nx;
}

//=============================================================================================================

std::ptrdiff_t KSpaceReconstruction::ny() const noexcept MNE_NONBLOCKING
{
    return m_ny;
}

//=============================================================================================================

std::ptrdiff_t KSpaceReconstruction::coils() const noexcept MNE_NONBLOCKING
{
    return static_cast<std::ptrdiff_t>(m_images.size());
}

//=============================================================================================================

bool KSpaceReconstruction::uses_fft() const noexcept MNE_NONBLOCKING
{
    return m_fft;
}

//=============================================================================================================

std::ptrdiff_t KSpaceReconstruction::lines() const noexcept MNE_NONBLOCKING
{
    return m_lines;
}

//=============================================================================================================

void KSpaceReconstruction::reset() noexcept MNE_NONBLOCKING
{
    for (auto& image : m_images) {
        std::fill(image.begin(), image.end(), 0.0);
    }
    m_lines = 0;
}

//=============================================================================================================

void KSpaceReconstruction::transform_line(std::span<const std::complex<double>> samples) noexcept MNE_NONBLOCKING
{
    const auto n = static_cast<std::size_t>(m_nx);
    if (!m_fft) {
        // The centred DFT on its precomputed kernel, summed in the order of ex_mri_closed_loop
        for (std::size_t p = 0; p < n; ++p) {
            m_profile[p] = 0.0;
        }
        for (std::size_t s = 0; s < n; ++s) {
            const std::complex<double> sample = samples[s];
            for (std::size_t p = 0; p < n; ++p) {
                m_profile[p] += sample * m_readoutTwiddles[s * n + p];
            }
        }
        return;
    }
    // exp(i 2 pi (s - n/2)(p - n/2) / n) = (-1)^s (-1)^p (-1)^(n/2) exp(i 2 pi s p / n): an FFT of the alternated samples
    for (std::size_t s = 0; s < n; ++s) {
        m_profile[m_bitReverse[s]] = (s % 2 == 0) ? samples[s] : -samples[s];
    }
    for (std::size_t length = 2; length <= n; length <<= 1U) {
        const std::size_t step = n / length;
        const std::size_t halfLength = length / 2;
        for (std::size_t start = 0; start < n; start += length) {
            for (std::size_t j = 0; j < halfLength; ++j) {
                const std::complex<double> odd = m_profile[start + j + halfLength] * m_readoutTwiddles[j * step];
                const std::complex<double> even = m_profile[start + j];
                m_profile[start + j] = even + odd;
                m_profile[start + j + halfLength] = even - odd;
            }
        }
    }
    const bool flip = (n / 2) % 2 == 1;
    for (std::size_t p = 0; p < n; ++p) {
        if ((p % 2 == 1) != flip) {
            m_profile[p] = -m_profile[p];
        }
    }
}

//=============================================================================================================

bool KSpaceReconstruction::add_line(std::ptrdiff_t line, std::ptrdiff_t coil, std::span<const std::complex<double>> samples) noexcept MNE_NONBLOCKING
{
    if (line < 0 || line >= m_ny || coil < 0 || coil >= coils() || std::ssize(samples) != m_nx) {
        return false;
    }
    transform_line(samples);
    // A rank-one update of the coil's image, column by column, in the storage the constructor allocated
    const auto lines = static_cast<std::size_t>(m_ny);
    MatrixView<std::complex<double>> image(m_images[static_cast<std::size_t>(coil)].data(), lines, static_cast<std::size_t>(m_nx));
    const MatrixView<const std::complex<double>> phase(m_phaseTwiddles.data(), lines, lines);
    for (std::size_t p = 0; p < static_cast<std::size_t>(m_nx); ++p) {
        const std::complex<double> value = m_profile[p];
        for (std::size_t q = 0; q < lines; ++q) {
            image[q, p] += value * phase[q, static_cast<std::size_t>(line)];
        }
    }
    return true;
}

//=============================================================================================================

void KSpaceReconstruction::finish_line() noexcept MNE_NONBLOCKING
{
    ++m_lines;
}

//=============================================================================================================

MatrixView<const std::complex<double>> KSpaceReconstruction::image(std::ptrdiff_t coil) const& noexcept MNE_NONBLOCKING
{
    if (coil < 0 || coil >= coils()) {
        return {};
    }
    return MatrixView<const std::complex<double>>(m_images[static_cast<std::size_t>(coil)].data(), static_cast<std::size_t>(m_ny), static_cast<std::size_t>(m_nx));
}

//=============================================================================================================

void KSpaceReconstruction::magnitude(MatrixView<double> out) const noexcept MNE_NONBLOCKING
{
    if (out.extent(0) != static_cast<std::size_t>(m_ny) || out.extent(1) != static_cast<std::size_t>(m_nx)) {
        return;
    }
    double* values = out.data_handle();
    if (m_images.size() == 1) {
        const auto* pixels = m_images.front().data();
        for (std::size_t i = 0; i < out.size(); ++i) {
            values[i] = std::abs(pixels[i]);
        }
        return;
    }
    std::fill_n(values, out.size(), 0.0);
    for (const auto& image : m_images) {
        const auto* pixels = image.data();
        for (std::size_t i = 0; i < out.size(); ++i) {
            values[i] += std::norm(pixels[i]);
        }
    }
    for (std::size_t i = 0; i < out.size(); ++i) {
        values[i] = std::sqrt(values[i]);
    }
}
