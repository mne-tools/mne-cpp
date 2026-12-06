//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     flash_sequence.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The solver functions of the FLASH signal graph and FLASHSequence.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "flash_sequence.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::detail;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The flip angle: the request, within the transmit limit, or the protocol's. */
MRAngle solve_flip(const MRAngle& request, const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    if (request.si() <= 0.0) {
        return protocol.flip;
    }
    return request > protocol.max_flip ? protocol.max_flip : request;
}

/** @return The pulse for @p flip: as short as the peak RF amplitude and the slice-select gradient allow. */
RFPulse solve_rf_pulse(const MRAngle& flip, const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    const MRTime raster = protocol.limits.raster;
    const double turns = (flip / full_turn).si();
    // flip = 2 pi gamma_bar B1_peak mean(shape) T, and the slice bandwidth TBW / T = gamma_bar G thickness
    const MRTime b1_time = turns / (proton_gamma_bar * protocol.max_b1 * protocol.rf_shape_mean);
    const MRTime gradient_time = protocol.rf_time_bandwidth / (proton_gamma_bar * protocol.limits.max_amplitude * protocol.slice_thickness);
    std::int32_t ticks = std::max(ticks_for(b1_time, raster), ticks_for(gradient_time, raster));
    ticks += ticks % 2;
    const MRTime duration = raster * static_cast<double>(ticks);
    RFPulse pulse;
    pulse.flip = flip;
    pulse.ticks = ticks;
    pulse.peak_b1 = turns / (proton_gamma_bar * duration * protocol.rf_shape_mean);
    pulse.slice_select = protocol.rf_time_bandwidth / (proton_gamma_bar * duration * protocol.slice_thickness);
    pulse.b1_limited = b1_time > gradient_time;
    return pulse;
}

/** @return The slice-select lobe, its flat top as long as the pulse; it plays alone, so the limits are nominal. */
Trapezoid solve_slice_select(const RFPulse& rf, const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    return plateau_trapezoid(rf.slice_select, rf.ticks, protocol.limits).shape;
}

/** @return The limits of the prephasing window, where the rotated logical axes play at once. */
GradientLimits solve_concurrent_limits(const FLASHProtocol& protocol, const MRRotation& rotation) noexcept MNE_NONBLOCKING
{
    return derate_for_rotation(protocol.limits, rotation);
}

/** @return The readout: one sample per dwell, so that the k step per sample is 1/FOV. */
ReadoutLobe solve_readout(const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    const MRSpatialFrequency dk = 1.0 / protocol.fov;
    const MRGradient amplitude = dk / (proton_gamma_bar * protocol.limits.raster * static_cast<double>(protocol.dwell));
    const TrapezoidFit fit = plateau_trapezoid(amplitude, protocol.matrix * protocol.dwell, protocol.limits);
    return {fit.shape, dk, fit.feasible};
}

/** @return The prephasing window: as long as its longest lobe needs, the others stretched into it. */
PrephaseWindow solve_prephase(const RFPulse& rf, const Trapezoid& slice_select, const ReadoutLobe& readout, const GradientLimits& concurrent,
                              const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    const MRTime raster = protocol.limits.raster;
    // The slice selection after the pulse centre and its falling ramp, refocused
    const MRGradientMoment rephaser_area = -(slice_select.amplitude * (raster * (0.5 * rf.ticks + 0.5 * slice_select.ramp_down)));
    // k at the first sample is -N/2 dk once the rising ramp of the readout has added its area
    const MRGradientMoment half_line = readout.dk * (0.5 * protocol.matrix) / proton_gamma_bar;
    const MRGradientMoment prephaser_area = -half_line - readout.gradient.amplitude * (raster * (0.5 * readout.gradient.ramp_up));
    std::int32_t ticks = 0;
    bool feasible = true;
    for (const MRGradientMoment area : std::array{rephaser_area, prephaser_area, half_line}) {
        const TrapezoidFit fit = shortest_trapezoid(area, concurrent);
        feasible = feasible && fit.feasible;
        ticks = std::max(ticks, fit.shape.duration());
    }
    const TrapezoidFit rephaser = fit_trapezoid(rephaser_area, ticks, concurrent);
    const TrapezoidFit prephaser = fit_trapezoid(prephaser_area, ticks, concurrent);
    return {ticks, rephaser.shape, prephaser.shape, feasible && rephaser.feasible && prephaser.feasible};
}

/** @return The phase-encoding lobe of @p line, stretched into the prephasing window. */
TrapezoidFit solve_phase_encode(const std::int64_t& line, const PrephaseWindow& prephase, const GradientLimits& concurrent,
                                const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    const MRSpatialFrequency ky = (1.0 / protocol.fov) * (static_cast<double>(line) - 0.5 * protocol.matrix);
    return fit_trapezoid(ky / proton_gamma_bar, prephase.ticks, concurrent);
}

/** @return The spoiler: the shortest lobe that winds the given cycles across the slice. */
TrapezoidFit solve_spoiler(const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    return shortest_trapezoid(protocol.spoiler_cycles / (proton_gamma_bar * protocol.slice_thickness), protocol.limits);
}

/** @return The event times of a TR, back to back, with the readout delayed to the protocol's TE if it is longer. */
FLASHTiming solve_timing(const RFPulse& rf, const Trapezoid& slice_select, const PrephaseWindow& prephase, const ReadoutLobe& readout,
                         const TrapezoidFit& spoiler, const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    const MRTime raster = protocol.limits.raster;
    FLASHTiming timing;
    timing.rf_start = slice_select.ramp_up;
    timing.prephase_start = slice_select.duration();
    timing.readout_start = timing.prephase_start + prephase.ticks;
    timing.adc_start = timing.readout_start + readout.gradient.ramp_up;
    const std::int32_t rf_centre = timing.rf_start + rf.ticks / 2;
    const std::int32_t echo = timing.adc_start + protocol.matrix / 2 * protocol.dwell;
    timing.te_min = raster * static_cast<double>(echo - rf_centre);
    const std::int32_t delay = protocol.echo_time > timing.te_min ? ticks_for(protocol.echo_time - timing.te_min, raster) : 0;
    timing.readout_start += delay;
    timing.adc_start += delay;
    timing.te = raster * static_cast<double>(echo + delay - rf_centre);
    timing.spoiler_start = timing.readout_start + readout.gradient.duration();
    timing.minimum_tr = timing.spoiler_start + spoiler.shape.duration();
    timing.tr = ticks_for(protocol.repetition_time, raster);
    timing.feasible = prephase.feasible && readout.feasible && spoiler.feasible && timing.minimum_tr <= timing.tr;
    return timing;
}

/** @return The RF and receiver phase of TR @p tr: quadratic RF spoiling. */
MRAngle solve_rf_phase(const std::int64_t& tr, const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    const auto n = static_cast<double>(tr);
    return MRAngle(std::fmod(protocol.rf_spoil_increment.si() * 0.5 * n * (n + 1.0), full_turn.si()));
}

/** @return The k-space positions of the samples of @p line: a Cartesian line, k = 0 at sample N/2. */
KSpaceLine solve_kspace_line(const std::int64_t& line, const ReadoutLobe& readout, const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    const double dk = readout.dk.si();
    return {{-0.5 * protocol.matrix * dk, (static_cast<double>(line) - 0.5 * protocol.matrix) * dk, 0.0}, {dk, 0.0, 0.0}};
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

double mne::detail::rf_shape(double u, double tbw) noexcept MNE_NONBLOCKING
{
    const double x = tbw * (u - 0.5);
    const double sinc = std::abs(x) < 1e-12 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
    return sinc * (0.5 + 0.5 * std::cos(2.0 * std::numbers::pi * (u - 0.5)));
}

//=============================================================================================================

void mne::detail::calibrate_rf_shape(FLASHProtocol& protocol) noexcept
{
    constexpr int points = 4096;
    double sum = 0.0;
    for (int i = 0; i < points; ++i) {
        sum += rf_shape((i + 0.5) / points, protocol.rf_time_bandwidth);
    }
    protocol.rf_shape_mean = sum / points;
}

//=============================================================================================================

FLASHProtocol mne::detail::flash_protocol() noexcept
{
    FLASHProtocol protocol;
    protocol.fov = millimetres(220.0);
    protocol.slice_thickness = millimetres(5.0);
    protocol.repetition_time = milliseconds(10.0);
    protocol.limits = {MRGradient(40e-3), MRSlewRate(150.0), microseconds(10.0)};
    protocol.max_b1 = MRField(15e-6);
    protocol.flip = degrees(15.0);
    protocol.max_flip = degrees(90.0);
    protocol.rf_spoil_increment = degrees(117.0);
    calibrate_rf_shape(protocol);
    return protocol;
}

//=============================================================================================================

void mne::detail::measure_gradient_peaks(const HardwareBlock& block, double& peak_gradient, double& peak_slew) noexcept MNE_NONBLOCKING
{
    peak_gradient = 0.0;
    peak_slew = 0.0;
    std::array<double, 3> previous{};
    // The waveforms are linear between ticks: their extremes lie on tick boundaries
    for (std::int32_t tick = 0; tick <= block.duration; ++tick) {
        std::array<double, 3> logical{};
        for (std::size_t i = 0; i < block.gradient_count; ++i) {
            const GradientEvent& event = block.gradients[i];
            logical[static_cast<std::size_t>(event.axis)] += event.shape.value_at(tick - event.start);
        }
        const std::array<double, 3> physical = block.rotation.apply(logical);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            peak_gradient = std::max(peak_gradient, std::abs(physical[axis]));
            if (tick > 0) {
                peak_slew = std::max(peak_slew, std::abs(physical[axis] - previous[axis]) / block.raster.si());
            }
        }
        previous = physical;
    }
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

FLASHSequence::FLASHSequence(const FLASHProtocol& protocol)
: m_protocol(protocol)
, m_flipRequest(MRAngle{})
, m_rotation(MRRotation{})
, m_line(0)
, m_tr(0)
, m_flip(m_counter, &solve_flip, m_flipRequest, m_protocol)
, m_rf(m_counter, &solve_rf_pulse, m_flip, m_protocol)
, m_sliceSelect(m_counter, &solve_slice_select, m_rf, m_protocol)
, m_concurrentLimits(m_counter, &solve_concurrent_limits, m_protocol, m_rotation)
, m_readout(m_counter, &solve_readout, m_protocol)
, m_prephase(m_counter, &solve_prephase, m_rf, m_sliceSelect, m_readout, m_concurrentLimits, m_protocol)
, m_phaseEncode(m_counter, &solve_phase_encode, m_line, m_prephase, m_concurrentLimits, m_protocol)
, m_spoiler(m_counter, &solve_spoiler, m_protocol)
, m_timing(m_counter, &solve_timing, m_rf, m_sliceSelect, m_prephase, m_readout, m_spoiler, m_protocol)
, m_rfPhase(m_counter, &solve_rf_phase, m_tr, m_protocol)
, m_kspaceLine(m_counter, &solve_kspace_line, m_line, m_readout, m_protocol)
{
}

//=============================================================================================================

const FLASHProtocol& FLASHSequence::protocol() const noexcept
{
    return m_protocol.get();
}

//=============================================================================================================

bool FLASHSequence::set_protocol(const FLASHProtocol& protocol) noexcept MNE_NONBLOCKING
{
    return m_protocol.set(protocol);
}

//=============================================================================================================

bool FLASHSequence::set_flip_request(MRAngle flip) noexcept MNE_NONBLOCKING
{
    return m_flipRequest.set(flip);
}

//=============================================================================================================

bool FLASHSequence::set_rotation(const MRRotation& rotation) noexcept MNE_NONBLOCKING
{
    return m_rotation.set(rotation);
}

//=============================================================================================================

void FLASHSequence::set_fov_offset(const std::array<double, 3>& offset) noexcept MNE_NONBLOCKING
{
    m_fovOffset = offset;
}

//=============================================================================================================

DispatchTelemetry FLASHSequence::dispatch(std::uint64_t tr, HardwareBlock& block) noexcept MNE_NONBLOCKING
{
    const FLASHProtocol& protocol = m_protocol.get();
    const auto matrix = static_cast<std::uint64_t>(protocol.matrix);
    const std::uint64_t line_index = tr % matrix;
    m_tr.set(static_cast<std::int64_t>(tr));
    m_line.set(static_cast<std::int64_t>(line_index));
    const RFPulse& rf = m_rf.get();
    const Trapezoid& slice_select = m_sliceSelect.get();
    const PrephaseWindow& prephase = m_prephase.get();
    const TrapezoidFit& phase_encode = m_phaseEncode.get();
    const ReadoutLobe& readout = m_readout.get();
    const TrapezoidFit& spoiler = m_spoiler.get();
    const FLASHTiming& timing = m_timing.get();
    const MRAngle rf_phase = m_rfPhase.get();
    const KSpaceLine& line = m_kspaceLine.get();
    const MRRotation& rotation = m_rotation.get();

    block.tr_index = tr;
    block.raster = protocol.limits.raster;
    block.duration = timing.tr;
    block.rf = {timing.rf_start, rf.ticks, rf.flip, rf_phase, protocol.rf_time_bandwidth};
    block.gradient_count = 0;
    const auto add = [&block](GradientAxis axis, std::int32_t start, const Trapezoid& shape) noexcept MNE_NONBLOCKING {
        block.gradients[block.gradient_count++] = {axis, start, shape};
    };
    add(GradientAxis::Slice, 0, slice_select);
    add(GradientAxis::Slice, timing.prephase_start, prephase.slice_rephaser);
    add(GradientAxis::Read, timing.prephase_start, prephase.readout_prephaser);
    add(GradientAxis::Phase, timing.prephase_start, phase_encode.shape);
    add(GradientAxis::Read, timing.readout_start, readout.gradient);
    add(GradientAxis::Slice, timing.spoiler_start, spoiler.shape);
    block.adc = {timing.adc_start, protocol.matrix, protocol.dwell, rf_phase};
    block.rotation = rotation;
    block.fov_offset = m_fovOffset;

    MRReadoutHeader& header = block.header;
    header = MRReadoutHeader{};
    header.scanCounter = static_cast<std::uint32_t>(tr);
    header.repetition = static_cast<std::uint32_t>(tr / matrix);
    header.line = static_cast<std::uint16_t>(line_index);
    header.sampleCount = static_cast<std::uint16_t>(protocol.matrix);
    header.dwellUs = static_cast<float>(value_in(protocol.limits.raster, microseconds(1.0)) * protocol.dwell);
    header.flags = (line_index == 0 ? MRReadoutHeader::kFirstInSlice : 0) | (line_index == matrix - 1 ? MRReadoutHeader::kLastInSlice : 0);
    for (std::size_t i = 0; i < 3; ++i) {
        header.readDir[i] = static_cast<float>(rotation.column(0)[i]);
        header.phaseDir[i] = static_cast<float>(rotation.column(1)[i]);
        header.sliceDir[i] = static_cast<float>(rotation.column(2)[i]);
    }
    header.kStart = line.k_start;
    header.kStep = line.k_step;
    header.fovOffset = m_fovOffset;
    header.echoTimeUs = static_cast<float>(value_in(timing.te, microseconds(1.0)));
    header.flipDeg = static_cast<float>(value_in(rf.flip, degrees(1.0)));

    DispatchTelemetry telemetry;
    telemetry.tr = tr;
    telemetry.ky = static_cast<std::int32_t>(line_index) - protocol.matrix / 2;
    telemetry.te_us = value_in(timing.te, microseconds(1.0));
    telemetry.te_min_us = value_in(timing.te_min, microseconds(1.0));
    telemetry.minimum_tr_us = value_in(protocol.limits.raster * static_cast<double>(timing.minimum_tr), microseconds(1.0));
    telemetry.rf_us = value_in(protocol.limits.raster * static_cast<double>(rf.ticks), microseconds(1.0));
    telemetry.b1_limited = rf.b1_limited;
    telemetry.flip_deg = value_in(rf.flip, degrees(1.0));
    measure_gradient_peaks(block, telemetry.peak_gradient, telemetry.peak_slew);
    telemetry.recomputed = m_counter.take();
    telemetry.yaw_deg = std::atan2(rotation.m[3], rotation.m[0]) * 180.0 / std::numbers::pi;
    telemetry.feasible = timing.feasible && phase_encode.feasible;
    return telemetry;
}
