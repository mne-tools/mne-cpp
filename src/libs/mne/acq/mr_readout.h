//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mr_readout.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MRReadoutHeader, the segment header of an MR readout, and MRReadoutDecoder, which turns k-space blocks into real rows.
 *
 * A k-space stream (StreamGeometryKind::KSpace) carries complex ADC samples, one channel per receive coil, and one
 * segment per readout (StreamSegmentation::Mode::Triggered) whose payload is an MRReadoutHeader when the stream's
 * StreamSegmentation::headerSchema is mr_readout_schema: the encoding counters and flags of an ISMRMRD
 * AcquisitionHeader, the trajectory the sequence declared (k of the first sample and the step per sample, logical
 * frame) and the trajectory a gradient monitor measured (physical frame). MRReadoutDecoder writes such blocks into
 * real matrices as the engine and analysis code take them: the real and imaginary part of every coil, then the
 * declared and the measured k-space position of every sample in cycles per field of view, the readout counter,
 * the index of the sample within its readout, the readout's length and its flags.
 *
 * @snippet ex_acq_mri/main.cpp acq_mri_readout
 */

#ifndef ACQ_MR_READOUT_H
#define ACQ_MR_READOUT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "acq_global.h"
#include "sample_block.h"
#include "sample_convert.h"
#include "stream_error.h"
#include "stream_info.h"

#include <mne/base/realtime.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** StreamSegmentation::headerSchema of streams whose segment payload is an MRReadoutHeader. @since 3.0.0 */
inline constexpr const char* mr_readout_schema = "mne.MRReadout/1";

//=============================================================================================================
/**
 * The payload of a readout segment: what an ISMRMRD AcquisitionHeader says about the readout, the trajectory the
 * sequence declared and the trajectory a gradient monitor measured. Trivially copyable, little endian as the host
 * writes it; the stream's StreamSegmentation::headerBytes is sizeof(MRReadoutHeader).
 *
 * @brief Segment header of one MR readout: encoding counters, flags, directions and the declared and measured trajectory.
 *
 * @snippet ex_acq_mri/main.cpp acq_mri_readout
 *
 * @since 3.0.0
 */
struct MRReadoutHeader
{
    static constexpr std::uint64_t kFirstInSlice = 1ULL << 6; /**< ISMRMRD ACQ_FIRST_IN_SLICE: the first line of an image. */
    static constexpr std::uint64_t kLastInSlice = 1ULL << 7;  /**< ISMRMRD ACQ_LAST_IN_SLICE: the last line of an image. */

    std::uint64_t flags = 0;                 /**< ISMRMRD flags. */
    std::uint32_t scanCounter = 0;           /**< ISMRMRD scan_counter: the readout since the start, the TR of a single-echo sequence. */
    std::uint32_t repetition = 0;            /**< ISMRMRD idx.repetition: the image the readout belongs to. */
    std::uint16_t line = 0;                  /**< ISMRMRD idx.kspace_encode_step_1: the phase-encode line. */
    std::uint16_t partition = 0;             /**< ISMRMRD idx.kspace_encode_step_2. */
    std::uint16_t slice = 0;                 /**< ISMRMRD idx.slice. */
    std::uint16_t sampleCount = 0;           /**< ISMRMRD number_of_samples. */
    float dwellUs = 0.0F;                    /**< ISMRMRD sample_time_us. */
    float echoTimeUs = 0.0F;                 /**< Echo time of the readout. */
    float flipDeg = 0.0F;                    /**< Flip angle of the excitation. */
    std::array<float, 3> readDir{};          /**< ISMRMRD read_dir: physical direction of the readout axis. */
    std::array<float, 3> phaseDir{};         /**< ISMRMRD phase_dir. */
    std::array<float, 3> sliceDir{};         /**< ISMRMRD slice_dir. */
    std::array<double, 3> kStart{};          /**< Declared k of the first sample in 1/m, logical frame (read, phase, slice). */
    std::array<double, 3> kStep{};           /**< Declared k step per sample in 1/m, logical frame. */
    std::array<double, 3> monitoredKStart{}; /**< Measured k of the first sample in 1/m, physical frame (x, y, z). */
    std::array<double, 3> monitoredKStep{};  /**< Measured k step between the first two samples in 1/m, physical frame. */
    std::array<double, 3> fovOffset{};       /**< Shift of the field of view in m, physical frame (prospective translation correction). */
};
static_assert(std::is_trivially_copyable_v<MRReadoutHeader> && std::is_standard_layout_v<MRReadoutHeader>, "MRReadoutHeader travels as bytes");
static_assert(sizeof(MRReadoutHeader) == 192, "MRReadoutHeader has no padding");

ACQ_STD_MEMBERS_BEGIN
//=============================================================================================================
/**
 * Writes blocks of a k-space stream into real matrices, as the engine and analysis code take them: rows 2c and
 * 2c + 1 hold the real and imaginary part of coil c (physical units), then kTrajectoryRows rows per sample: the
 * declared k (read, phase, slice) and the measured k (projected onto the readout's read, phase and slice
 * directions), both in cycles per field of view (k times the field of view of the stream's geometry, so a Cartesian
 * sample lies at its integer offset from the centre of the matrix), the readout's scan counter, the index of the
 * sample within the readout, the readout's sample count and its flags. Samples before the first segment header get
 * scan counter -1. The decoder carries the last header across blocks, so readouts may span blocks; decode() neither
 * allocates nor locks.
 *
 * @brief Decodes k-space blocks with MRReadoutHeader segments into real rows: coils, then the trajectory of every sample.
 *
 * @snippet ex_acq_mri/main.cpp acq_mri_readout
 *
 * @since 3.0.0
 */
class ACQSHARED_EXPORT MRReadoutDecoder
{
public:
    static constexpr std::size_t kTrajectoryRows = 10; /**< kx, ky, kz, measured kx, ky, kz, readout, sample, samples, flags. */

    /** A decoder of no stream; decode() fails. */
    MRReadoutDecoder() noexcept = default;

    //=========================================================================================================
    /**
     * @param[in] info   A k-space stream: complex format, StreamGeometryKind::KSpace, header schema mr_readout_schema.
     */
    explicit MRReadoutDecoder(const StreamInfo& info) noexcept;

    /** @return Whether the stream is a k-space stream with MRReadoutHeader segments. */
    [[nodiscard]] bool isValid() const noexcept;

    /** @return Rows of a decoded block: 2 per coil plus kTrajectoryRows. */
    [[nodiscard]] std::size_t rows() const noexcept;

    //=========================================================================================================
    /**
     * @param[in] info   A stream description.
     *
     * @return Whether decode() takes the stream's blocks.
     */
    [[nodiscard]] static bool decodes(const StreamInfo& info) noexcept;

    //=========================================================================================================
    /**
     * Decodes @p view into @p out.
     *
     * @param[in] view   A block of the stream.
     * @param[out] out   rows() by at least view.sampleCount().
     *
     * @return Success, InvalidState (no k-space stream), ShapeMismatch or UnsupportedFormat.
     */
    StreamError decode(const SampleBlock& view, const StridedMatrixRef<double>& out) noexcept MNE_NONBLOCKING;

    /** Forgets the last header, e.g. after a gap. */
    void reset() noexcept;

private:
    std::size_t m_coils = 0;
    SampleFormat m_format = SampleFormat::ComplexFloat32;
    std::array<double, 3> m_fov{1.0, 1.0, 1.0};
    bool m_valid = false;
    bool m_hasHeader = false;
    std::uint64_t m_headerFirst = 0;
    MRReadoutHeader m_header{};
};
ACQ_STD_MEMBERS_END

} // namespace mne

#endif // ACQ_MR_READOUT_H
