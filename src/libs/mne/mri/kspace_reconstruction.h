//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     kspace_reconstruction.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    KSpaceReconstruction: an image reconstructed line by line from Cartesian k-space, without allocation per line.
 */

#ifndef MRI_KSPACE_RECONSTRUCTION_H
#define MRI_KSPACE_RECONSTRUCTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mri_global.h"

#include <mne/base/realtime.h>
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <cstddef>
#include <span>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Reconstructs a 2-D image from Cartesian k-space as the lines arrive: each line is transformed along the readout
 * by a 1-D inverse Fourier transform (a radix-2 FFT for power-of-two readouts of at least two samples, a DFT
 * on precomputed twiddles otherwise) and added, with the phase of its phase-encode step, to every row of the
 * image of its coil. After the last line the image is the full centred inverse DFT,
 *
 *     image(y, x) = 1 / (nx ny) sum_ky sum_kx K(ky, kx) exp(i 2 pi ((kx - nx/2)(x - nx/2) / nx + (ky - ny/2)(y - ny/2) / ny)),
 *
 * so pixel [y, x] lies at ((x - nx/2), (y - ny/2)) times the voxel size. The halves are exact, including
 * half-integer centres on odd axes. A line costs O(nx log nx + nx ny) per coil with the FFT or O(nx² + nx ny)
 * with the DFT; the constructor allocates everything, add_line() and the readers allocate nothing. Coils are combined as
 * the root of the sum of squares.
 *
 * @brief Line-by-line Cartesian k-space reconstruction: per-line inverse FFT along the readout, incremental image update.
 *
 * @snippet ex_acq_mri/main.cpp mri_kspace_reconstruction
 *
 * @since 3.0.0
 */
class MRISHARED_EXPORT KSpaceReconstruction
{
public:
    /** An empty reconstruction (no matrix). */
    KSpaceReconstruction() = default;

    //=========================================================================================================
    /**
     * Allocates the twiddles, the line buffer and the images.
     *
     * @param[in] nx      Readout samples per line (columns of the image).
     * @param[in] ny      Phase-encode lines (rows of the image).
     * @param[in] coils   Receive coils.
     */
    KSpaceReconstruction(std::ptrdiff_t nx, std::ptrdiff_t ny, std::ptrdiff_t coils = 1);

    /** @return Readout samples per line. */
    [[nodiscard]] std::ptrdiff_t nx() const noexcept MNE_NONBLOCKING;

    /** @return Phase-encode lines. */
    [[nodiscard]] std::ptrdiff_t ny() const noexcept MNE_NONBLOCKING;

    /** @return Receive coils. */
    [[nodiscard]] std::ptrdiff_t coils() const noexcept MNE_NONBLOCKING;

    /** @return Whether the readout is transformed by a radix-2 FFT (a power-of-two nx). */
    [[nodiscard]] bool uses_fft() const noexcept MNE_NONBLOCKING;

    /** @return Lines added since the last reset(), a repeated line counted again. */
    [[nodiscard]] std::ptrdiff_t lines() const noexcept MNE_NONBLOCKING;

    /** Clears the images, for the next frame; allocates nothing. */
    void reset() noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * Adds one line of one coil.
     *
     * @param[in] line      Phase-encode index, 0 to ny - 1 (ky = line - ny/2).
     * @param[in] coil      Coil, 0 to coils - 1.
     * @param[in] samples   nx samples, sample s at kx = s - nx/2.
     *
     * @return Whether the line was added; false for an index or size out of range.
     */
    bool add_line(std::ptrdiff_t line, std::ptrdiff_t coil, std::span<const std::complex<double>> samples) noexcept MNE_NONBLOCKING;

    /** Counts a line of every coil as added; call once after add_line() for each coil of the line. */
    void finish_line() noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * @param[in] coil   Coil.
     *
     * @return A borrowed, column-major view of @p coil, ny rows by nx columns, or an empty view for an invalid coil.
     *         It reflects subsequent updates and reset(); do not retain it beyond reassignment or destruction.
     * @since 3.0.0
     */
    [[nodiscard]] MatrixView<const std::complex<double>> image(std::ptrdiff_t coil = 0) const& noexcept MNE_NONBLOCKING;
    MatrixView<const std::complex<double>> image(std::ptrdiff_t coil = 0) const&& = delete;

    //=========================================================================================================
    /**
     * Writes the magnitude of the coil-combined image (root of the sum of squares) into @p out.
     *
     * @param[out] out   Column-major storage allocated by the caller, unchanged unless its shape is ny by nx.
     * @since 3.0.0
     */
    void magnitude(MatrixView<double> out) const noexcept MNE_NONBLOCKING;

private:
    void transform_line(std::span<const std::complex<double>> samples) noexcept MNE_NONBLOCKING;

    std::ptrdiff_t m_nx = 0;
    std::ptrdiff_t m_ny = 0;
    std::ptrdiff_t m_lines = 0;
    bool m_fft = false;
    std::vector<std::complex<double>> m_readoutTwiddles;     /**< DFT: nx x nx centred kernel; FFT: nx / 2 roots. */
    std::vector<std::size_t> m_bitReverse;                   /**< FFT: bit-reversed index of every sample. */
    std::vector<std::complex<double>> m_phaseTwiddles;       /**< ny x ny centred kernel of the phase encoding, scaled by 1 / (nx ny). */
    std::vector<std::complex<double>> m_profile;             /**< The transformed line. */
    std::vector<std::vector<std::complex<double>>> m_images; /**< Column-major pixels, one buffer per coil. */
};

} // namespace mne

#endif // MRI_KSPACE_RECONSTRUCTION_H
