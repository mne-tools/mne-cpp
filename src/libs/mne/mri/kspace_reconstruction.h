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

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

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
 * by a 1-D inverse Fourier transform (a radix-2 FFT for a power-of-two matrix, a DFT on precomputed twiddles
 * otherwise) and added, with the phase of its phase-encode step, to every row of the image of its coil. After the
 * last line the image is the full centred inverse DFT,
 *
 *     image(y, x) = 1 / (nx ny) sum_ky sum_kx K(ky, kx) exp(i 2 pi ((kx - nx/2)(x - nx/2) / nx + (ky - ny/2)(y - ny/2) / ny)),
 *
 * so pixel (y, x) lies at ((x - nx/2), (y - ny/2)) times the voxel size. A line costs O(nx log nx + nx ny) per
 * coil; the constructor allocates everything, add_line() and the readers allocate nothing. Coils are combined as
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
    KSpaceReconstruction(Eigen::Index nx, Eigen::Index ny, Eigen::Index coils = 1);

    /** @return Readout samples per line. */
    [[nodiscard]] Eigen::Index nx() const noexcept MNE_NONBLOCKING;

    /** @return Phase-encode lines. */
    [[nodiscard]] Eigen::Index ny() const noexcept MNE_NONBLOCKING;

    /** @return Receive coils. */
    [[nodiscard]] Eigen::Index coils() const noexcept MNE_NONBLOCKING;

    /** @return Whether the readout is transformed by a radix-2 FFT (a power-of-two nx). */
    [[nodiscard]] bool uses_fft() const noexcept MNE_NONBLOCKING;

    /** @return Lines added since the last reset(), a repeated line counted again. */
    [[nodiscard]] Eigen::Index lines() const noexcept MNE_NONBLOCKING;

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
    bool add_line(Eigen::Index line, Eigen::Index coil, std::span<const std::complex<double>> samples) noexcept MNE_NONBLOCKING;

    /** Counts a line of every coil as added; call once after add_line() for each coil of the line. */
    void finish_line() noexcept MNE_NONBLOCKING;

    //=========================================================================================================
    /**
     * @param[in] coil   Coil.
     *
     * @return The complex image of @p coil, ny rows by nx columns.
     */
    [[nodiscard]] const Eigen::MatrixXcd& image(Eigen::Index coil = 0) const noexcept;

    //=========================================================================================================
    /**
     * Writes the magnitude of the coil-combined image (root of the sum of squares) into @p out.
     *
     * @param[out] out   ny by nx, allocated by the caller.
     */
    void magnitude(Eigen::Ref<Eigen::MatrixXd> out) const noexcept MNE_NONBLOCKING;

private:
    void transform_line(std::span<const std::complex<double>> samples) noexcept MNE_NONBLOCKING;

    Eigen::Index m_nx = 0;
    Eigen::Index m_ny = 0;
    Eigen::Index m_lines = 0;
    bool m_fft = false;
    std::vector<std::complex<double>> m_readoutTwiddles; /**< DFT: nx x nx centred kernel; FFT: nx / 2 roots. */
    std::vector<std::size_t> m_bitReverse;               /**< FFT: bit-reversed index of every sample. */
    std::vector<std::complex<double>> m_phaseTwiddles;   /**< ny x ny centred kernel of the phase encoding, scaled by 1 / (nx ny). */
    std::vector<std::complex<double>> m_profile;         /**< The transformed line. */
    std::vector<Eigen::MatrixXcd> m_images;              /**< One image per coil. */
};

} // namespace mne

#endif // MRI_KSPACE_RECONSTRUCTION_H
