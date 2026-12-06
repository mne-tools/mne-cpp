//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bloch_simulator.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The scanner and the subject of blochsim://: a Bloch simulation of a brain phantom of isochromats.
 */

#ifndef BLOCHSIM_BLOCH_SIMULATOR_H
#define BLOCHSIM_BLOCH_SIMULATOR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "flash_sequence.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

/** Tissues of the phantom. */
enum class PhantomTissue : std::uint8_t
{
    None,
    CSF,
    GrayMatter,
    WhiteMatter
};

//=============================================================================================================
/**
 * An axial slice of a head of size x size voxels (16 in a 24 matrix, two thirds of the matrix in general): a ring
 * of CSF, cortex, white matter, two ventricles of unequal size and a cyst in one hemisphere only, so that a
 * rotation is visible. The shapes are those of a 16 x 16 phantom, scaled.
 *
 * @brief A digital brain phantom.
 *
 * @since 3.0.0
 */
class BrainPhantom
{
public:
    /** @param[in] size Voxels per side. */
    explicit BrainPhantom(int size);

    /** @return Voxels per side. */
    [[nodiscard]] int size() const noexcept;

    /**
     * @param[in] i   Column, along x (left to right).
     * @param[in] j   Row, along y (posterior to anterior).
     *
     * @return The tissue of voxel (@p i, @p j).
     */
    [[nodiscard]] PhantomTissue at(int i, int j) const noexcept;

private:
    int m_size;
    std::vector<PhantomTissue> m_labels;
};

//=============================================================================================================
/**
 * @brief Gaussian noise from a 64-bit Mersenne twister and Box-Muller, identical on every platform.
 *
 * @since 3.0.0
 */
class PortableGaussianNoise
{
public:
    /** @param[in] seed The seed. */
    explicit PortableGaussianNoise(std::uint64_t seed);

    /** @return The next standard normal sample. */
    double next() noexcept MNE_NONBLOCKING;

private:
    std::mt19937_64 m_engine;
    double m_spare = 0.0;
    bool m_hasSpare = false;
};

//=============================================================================================================
/**
 * @brief A k-space readout from the scanner: the samples and what the gradient monitor measured.
 *
 * @since 3.0.0
 */
struct ADCReadout
{
    std::span<std::complex<float>> samples;    ///< Complex samples, demodulated with the receiver phase; one per ADC sample.
    std::array<double, 3> monitored_k_start{}; ///< k of the first sample the gradient monitor measured, 1/m, physical.
    std::array<double, 3> monitored_k_step{};  ///< k step between the first two samples, measured, physical.
};

//=============================================================================================================
/**
 * Steps the magnetisation of every isochromat through each raster tick of a hardware block: rotation about the
 * effective field of the RF pulse and the gradients, then T1 and T2 relaxation. Each voxel of the phantom holds five
 * isochromats across the slice, so the slice profile of the windowed-sinc pulse and its refocusing are simulated.
 * Where the gradients are off and neither RF nor ADC is active, the relaxation of the whole stretch is applied at
 * once (exact). During the ADC the transverse magnetisation of all isochromats is summed, demodulated with the
 * receiver phase and given thermal noise; a gradient monitor integrates the physical gradients from the pulse
 * centre. The field of view follows the block's offset: positions enter the gradient fields relative to it, as the
 * frequency and phase offsets of a scanner shift its field of view.
 *
 * Simplifications: no off-resonance, no T2', no B1 inhomogeneity, no eddy currents; ideal spoiling (the transverse
 * magnetisation left at the end of a TR is set to zero), since a few isochromats per voxel cannot represent the
 * dephasing within a voxel.
 *
 * @brief A Bloch simulation of a phantom of isochromats.
 *
 * @since 3.0.0
 */
class BlochSimulator
{
public:
    static constexpr int isochromats_per_voxel = 5; ///< Isochromats across the slice.

    /**
     * @param[in] phantom       The phantom; centred in the matrix of @p protocol, one voxel per pixel.
     * @param[in] protocol      The protocol (field of view, slice thickness, raster).
     * @param[in] noise_sigma   Standard deviation of the noise per real and imaginary part of a sample.
     * @param[in] seed          Seed of the noise; each ADC sample takes two draws, the first for the real part.
     */
    BlochSimulator(const BrainPhantom& phantom, const FLASHProtocol& protocol, double noise_sigma, std::uint64_t seed);

    /** @return The number of isochromats. */
    [[nodiscard]] std::size_t isochromat_count() const noexcept;

    /**
     * The subject moves: the physical positions of the isochromats become R r + t of their head positions.
     *
     * @param[in] pose  The head pose.
     */
    void move_head(const MRPose& pose) noexcept MNE_NONBLOCKING;

    /**
     * Plays @p block and writes its readout.
     *
     * @param[in] block     The hardware block.
     * @param[out] readout  The readout; its samples hold at least block.adc.samples elements.
     */
    void execute(const HardwareBlock& block, ADCReadout& readout) noexcept MNE_NONBLOCKING;

private:
    void precess(const std::array<double, 3>& g, const std::array<double, 3>& offset, double gamma_dt) noexcept MNE_NONBLOCKING;
    void rotate_with_rf(double wx, double wy, const std::array<double, 3>& g, const std::array<double, 3>& offset, double gamma_dt) noexcept MNE_NONBLOCKING;
    void relax(std::int32_t ticks) noexcept MNE_NONBLOCKING;
    [[nodiscard]] std::complex<double> transverse_sum() const noexcept MNE_NONBLOCKING;

    double m_raster;
    double m_noiseSigma;
    PortableGaussianNoise m_noise;
    std::vector<double> m_headX;
    std::vector<double> m_headY;
    std::vector<double> m_headZ;
    std::vector<double> m_x;
    std::vector<double> m_y;
    std::vector<double> m_z;
    std::vector<double> m_mx;
    std::vector<double> m_my;
    std::vector<double> m_mz;
    std::vector<double> m_m0;
    std::vector<double> m_t1;
    std::vector<double> m_t2;
    std::vector<double> m_e1;
    std::vector<double> m_e2;
};

} // namespace mne::detail

#endif // BLOCHSIM_BLOCH_SIMULATOR_H
