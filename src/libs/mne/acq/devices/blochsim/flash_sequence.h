//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     flash_sequence.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The reactive spoiled gradient echo (FLASH) sequence of blochsim://: protocol, solver and hardware blocks.
 *
 * The sequence of ex_mri_closed_loop as the sequence-control side of the blochsim:// source. Inputs: the protocol, the
 * requested flip angle, the rotation of the gradient axes (prospective motion correction), the phase-encode line and
 * the TR. Every other parameter is a computed signal; a change of an input recomputes only the parameters downstream
 * of it when the next TR pulls them:
 *
 *     flip request -> flip -> RF pulse -> slice select -> prephase window -> phase encode, timing
 *     rotation -> concurrent limits -> prephase window -> phase encode, timing
 *     line -> phase encode, k-space line;  TR -> RF phase
 */

#ifndef BLOCHSIM_FLASH_SEQUENCE_H
#define BLOCHSIM_FLASH_SEQUENCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "gradient_solver.h"
#include "mr_units.h"
#include "signal_graph.h"

#include <mne/acq/mr_readout.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

//=============================================================================================================
/**
 * @brief The protocol of a 2D spoiled gradient echo (FLASH) scan.
 *
 * @since 3.0.0
 */
struct FLASHProtocol
{
    std::int32_t matrix = 24;       ///< Readout samples and phase-encode lines.
    std::int32_t dwell = 1;         ///< Raster ticks per readout sample.
    MRLength fov;                   ///< Field of view, square.
    MRLength slice_thickness;       ///< Thickness of the excited slice.
    MRTime repetition_time;         ///< TR.
    MRTime echo_time;               ///< TE; zero or less than the shortest TE: the shortest.
    GradientLimits limits;          ///< Limits of the gradient system and raster time.
    MRField max_b1;                 ///< Peak RF amplitude the transmitter delivers.
    MRAngle flip;                   ///< Flip angle without a request.
    MRAngle max_flip;               ///< Largest flip angle a request may set (the transmit limit of the protocol).
    double rf_time_bandwidth = 4.0; ///< Time-bandwidth product of the windowed sinc pulse.
    double rf_shape_mean = 0.0;     ///< Mean of the pulse shape over its duration (1 for a hard pulse).
    double spoiler_cycles = 4.0;    ///< Phase cycles the spoiler winds across the slice.
    MRAngle rf_spoil_increment;     ///< Quadratic RF spoiling increment.

    /** @return Whether the protocols are equal: all their values are. */
    bool operator==(const FLASHProtocol&) const = default;
};

/**
 * @param[in] u     Time within the pulse, 0 to 1.
 * @param[in] tbw   The time-bandwidth product.
 * @return The Hann-windowed sinc envelope of the RF pulse at @p u, 1 at the centre.
 */
double rf_shape(double u, double tbw) noexcept MNE_NONBLOCKING;

/** @return The protocol of ex_mri_closed_loop: matrix 24, 220 mm, 5 mm, TR 10 ms, 40 mT/m, 150 T/m/s, 10 us, 15 deg. */
FLASHProtocol flash_protocol() noexcept;

/** Sets FLASHProtocol::rf_shape_mean from the pulse shape. @param[in, out] protocol The protocol. */
void calibrate_rf_shape(FLASHProtocol& protocol) noexcept;

//=============================================================================================================
/**
 * @brief The RF pulse the solver chose for a flip angle.
 *
 * @since 3.0.0
 */
struct RFPulse
{
    MRAngle flip;            ///< Flip angle at the slice centre.
    std::int32_t ticks = 0;  ///< Duration, an even number of ticks so that the centre lies on the raster.
    MRField peak_b1;         ///< Peak RF amplitude.
    MRGradient slice_select; ///< Slice-select amplitude during the pulse.
    bool b1_limited = false; ///< Whether the peak RF amplitude, not the gradient, set the duration.
};

/** @brief The readout lobe and the k-space step of one sample. @since 3.0.0 */
struct ReadoutLobe
{
    Trapezoid gradient;    ///< Readout lobe; its flat top holds one sample per dwell.
    MRSpatialFrequency dk; ///< k-space step, 1/FOV.
    bool feasible = true;  ///< Whether the readout amplitude is within the limits.
};

/**
 * Between the end of the slice selection and the readout three lobes play at once: the slice rephaser, the readout
 * prephaser and the phase encoding. The window is as long as the longest of them needs; the others are stretched
 * into it.
 *
 * @brief The window of the prephasing lobes.
 *
 * @since 3.0.0
 */
struct PrephaseWindow
{
    std::int32_t ticks = 0;      ///< Length of the window.
    Trapezoid slice_rephaser;    ///< Refocuses the slice-select gradient.
    Trapezoid readout_prephaser; ///< Moves k to the first readout sample.
    bool feasible = true;        ///< Whether all lobes fit.
};

/** @brief The event times of one TR, in ticks from its start, and the echo time. @since 3.0.0 */
struct FLASHTiming
{
    std::int32_t rf_start = 0;       ///< RF pulse, on the flat top of the slice selection.
    std::int32_t prephase_start = 0; ///< Prephasing window.
    std::int32_t readout_start = 0;  ///< Rising ramp of the readout.
    std::int32_t adc_start = 0;      ///< First ADC sample.
    std::int32_t spoiler_start = 0;  ///< Spoiler on the slice axis.
    std::int32_t minimum_tr = 0;     ///< End of the spoiler.
    std::int32_t tr = 0;             ///< The TR of the protocol.
    MRTime te_min;                   ///< The shortest echo time.
    MRTime te;                       ///< The echo time played: the protocol's, or the shortest.
    bool feasible = true;            ///< Whether all lobes fit and the TR is long enough.
};

/** @brief Start and step of the k-space position of the readout samples (1/m, logical frame). @since 3.0.0 */
struct KSpaceLine
{
    std::array<double, 3> k_start{}; ///< k of the first sample (read, phase, slice).
    std::array<double, 3> k_step{};  ///< k step from sample to sample.
};

/** Logical gradient axes. */
enum class GradientAxis : std::uint8_t
{
    Read,
    Phase,
    Slice
};

/** @brief A windowed-sinc RF pulse. @since 3.0.0 */
struct RFEvent
{
    std::int32_t start = 0;      ///< First tick.
    std::int32_t duration = 0;   ///< Ticks.
    MRAngle flip;                ///< Flip angle at the slice centre.
    MRAngle phase;               ///< RF phase.
    double time_bandwidth = 0.0; ///< Time-bandwidth product of the envelope.
};

/** @brief A trapezoid on a logical axis. @since 3.0.0 */
struct GradientEvent
{
    GradientAxis axis = GradientAxis::Read; ///< Logical axis.
    std::int32_t start = 0;                 ///< First tick.
    Trapezoid shape;                        ///< The lobe.
};

/** @brief An ADC window, one sample per dwell. @since 3.0.0 */
struct ADCEvent
{
    std::int32_t start = 0;   ///< Tick of the first sample.
    std::int32_t samples = 0; ///< Number of samples.
    std::int32_t dwell = 1;   ///< Ticks per sample.
    MRAngle phase;            ///< Receiver phase, following the RF phase.
};

//=============================================================================================================
/**
 * @brief Everything the scanner plays in one TR.
 *
 * @since 3.0.0
 */
struct HardwareBlock
{
    std::uint64_t tr_index = 0;               ///< The TR, from 0.
    MRTime raster;                            ///< Tick length.
    std::int32_t duration = 0;                ///< Ticks of the TR.
    RFEvent rf;                               ///< The excitation.
    std::array<GradientEvent, 8> gradients{}; ///< The lobes, logical axes.
    std::size_t gradient_count = 0;           ///< Lobes in use.
    ADCEvent adc;                             ///< The readout window.
    MRRotation rotation;                      ///< Logical to physical gradient axes (prospective rotation correction).
    std::array<double, 3> fov_offset{};       ///< Shift of the field of view in m, physical (prospective translation correction).
    MRReadoutHeader header;                   ///< The readout header of the ADC window.
};

//=============================================================================================================
/**
 * @brief What the sequence did in one TR.
 *
 * @since 3.0.0
 */
struct DispatchTelemetry
{
    std::uint64_t tr = 0;         ///< The TR, from 0.
    std::int32_t ky = 0;          ///< Phase-encode index, -N/2 to N/2 - 1.
    double te_us = 0.0;           ///< Echo time.
    double te_min_us = 0.0;       ///< Shortest echo time.
    double minimum_tr_us = 0.0;   ///< Shortest TR of the resolved events.
    double rf_us = 0.0;           ///< RF duration.
    bool b1_limited = false;      ///< Whether the RF amplitude, not the gradient, set the RF duration.
    double flip_deg = 0.0;        ///< Flip angle.
    double peak_gradient = 0.0;   ///< Largest physical-axis amplitude, T/m.
    double peak_slew = 0.0;       ///< Largest physical-axis slew rate, T/m/s.
    std::uint32_t recomputed = 0; ///< Computed signals recomputed for this TR.
    double yaw_deg = 0.0;         ///< Yaw of the gradient axes.
    bool feasible = true;         ///< Whether the solver found a valid timing.
};

/**
 * @param[in] block             A hardware block.
 * @param[out] peak_gradient    The largest amplitude on any physical axis, T/m.
 * @param[out] peak_slew        The largest slew rate on any physical axis, T/m/s.
 */
void measure_gradient_peaks(const HardwareBlock& block, double& peak_gradient, double& peak_slew) noexcept MNE_NONBLOCKING;

//=============================================================================================================
/**
 * The FLASH sequence as a graph of signals (signal_graph.h). dispatch() writes the hardware block of a TR in place;
 * neither it nor the setters allocate or lock.
 *
 * @brief The reactive FLASH sequence engine.
 *
 * @since 3.0.0
 */
class FLASHSequence
{
public:
    /** @param[in] protocol The protocol of the scan. */
    explicit FLASHSequence(const FLASHProtocol& protocol);

    /** @return The protocol. */
    [[nodiscard]] const FLASHProtocol& protocol() const noexcept;

    /** @param[in] protocol A new protocol; takes effect with the next dispatch(). @return Whether it changed. */
    bool set_protocol(const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING;

    /** @param[in] flip The flip angle requested by feedback; zero for the protocol's. @return Whether it changed. */
    bool set_flip_request(MRAngle flip) noexcept MNE_NONBLOCKING;

    /** @param[in] rotation The rotation of the gradient axes. @return Whether it changed. */
    bool set_rotation(const MRRotation& rotation) noexcept MNE_NONBLOCKING;

    /** @param[in] offset The shift of the field of view in m, physical. */
    void set_fov_offset(const std::array<double, 3>& offset) noexcept MNE_NONBLOCKING;

    /**
     * Resolves the graph for TR @p tr and writes its hardware block.
     *
     * @param[in] tr        The TR, from 0; line tr mod matrix of image tr / matrix.
     * @param[out] block    The block to write.
     * @return What the sequence did.
     */
    DispatchTelemetry dispatch(std::uint64_t tr, HardwareBlock& block) noexcept MNE_NONBLOCKING;

private:
    using ProtocolSignal = InputSignal<FLASHProtocol>;
    using AngleSignal = InputSignal<MRAngle>;
    using RotationSignal = InputSignal<MRRotation>;
    using IndexSignal = InputSignal<std::int64_t>;
    using FlipSignal = ComputedSignal<MRAngle, AngleSignal, ProtocolSignal>;
    using RFSignal = ComputedSignal<RFPulse, FlipSignal, ProtocolSignal>;
    using SliceSelectSignal = ComputedSignal<Trapezoid, RFSignal, ProtocolSignal>;
    using LimitsSignal = ComputedSignal<GradientLimits, ProtocolSignal, RotationSignal>;
    using ReadoutSignal = ComputedSignal<ReadoutLobe, ProtocolSignal>;
    using PrephaseSignal = ComputedSignal<PrephaseWindow, RFSignal, SliceSelectSignal, ReadoutSignal, LimitsSignal, ProtocolSignal>;
    using PhaseEncodeSignal = ComputedSignal<TrapezoidFit, IndexSignal, PrephaseSignal, LimitsSignal, ProtocolSignal>;
    using SpoilerSignal = ComputedSignal<TrapezoidFit, ProtocolSignal>;
    using TimingSignal = ComputedSignal<FLASHTiming, RFSignal, SliceSelectSignal, PrephaseSignal, ReadoutSignal, SpoilerSignal, ProtocolSignal>;
    using PhaseSignal = ComputedSignal<MRAngle, IndexSignal, ProtocolSignal>;
    using KSpaceLineSignal = ComputedSignal<KSpaceLine, IndexSignal, ReadoutSignal, ProtocolSignal>;

    RecomputeCounter m_counter;
    ProtocolSignal m_protocol;
    AngleSignal m_flipRequest;
    RotationSignal m_rotation;
    IndexSignal m_line;
    IndexSignal m_tr;
    FlipSignal m_flip;
    RFSignal m_rf;
    SliceSelectSignal m_sliceSelect;
    LimitsSignal m_concurrentLimits;
    ReadoutSignal m_readout;
    PrephaseSignal m_prephase;
    PhaseEncodeSignal m_phaseEncode;
    SpoilerSignal m_spoiler;
    TimingSignal m_timing;
    PhaseSignal m_rfPhase;
    KSpaceLineSignal m_kspaceLine;
    std::array<double, 3> m_fovOffset{};
};

} // namespace mne::detail

#endif // BLOCHSIM_FLASH_SEQUENCE_H
