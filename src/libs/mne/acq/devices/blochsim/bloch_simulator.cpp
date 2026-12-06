//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bloch_simulator.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrainPhantom, PortableGaussianNoise and BlochSimulator definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bloch_simulator.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::detail;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** Relaxation times and proton density of a tissue. */
struct TissueProperties
{
    std::string_view name;
    double t1 = 1.0;
    double t2 = 1.0;
    double proton_density = 0.0;
};

/** Approximate 3 T values (Stanisz et al. 2005, Wansapura et al. 1999); CSF as in common simulation phantoms. */
constexpr std::array<TissueProperties, 4> tissues{{
    {"background", 1.0, 1.0, 0.0},
    {"CSF", 4.0, 2.0, 1.0},
    {"gray matter", 1.331, 0.110, 0.80},
    {"white matter", 0.832, 0.080, 0.69},
}};

const TissueProperties& properties_of(PhantomTissue tissue) noexcept
{
    return tissues[static_cast<std::size_t>(tissue)];
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrainPhantom::BrainPhantom(int size)
: m_size(size)
, m_labels(static_cast<std::size_t>(size) * static_cast<std::size_t>(size), PhantomTissue::None)
{
    const auto inside = [](double px, double py, double cx, double cy, double rx, double ry) {
        const double u = (px - cx) / rx;
        const double v = (py - cy) / ry;
        return u * u + v * v <= 1.0;
    };
    // The shapes are drawn on a 16 voxel grid and scaled to the size
    const double scale = 16.0 / size;
    const double centre = 0.5 * (size - 1);
    for (int j = 0; j < size; ++j) {
        for (int i = 0; i < size; ++i) {
            const double x = (i - centre) * scale;
            const double y = (j - centre) * scale;
            const double r = std::hypot(x / 6.9, y / 7.9);
            PhantomTissue tissue = PhantomTissue::None;
            if (r <= 1.0) {
                tissue = r > 0.86 ? PhantomTissue::CSF : (r > 0.62 ? PhantomTissue::GrayMatter : PhantomTissue::WhiteMatter);
            }
            if (inside(x, y, -1.5, 0.5, 0.9, 2.6) || inside(x, y, 1.3, 1.0, 0.7, 1.7)) {
                tissue = PhantomTissue::CSF;
            }
            if (inside(x, y, -3.0, -2.2, 0.9, 0.9)) {
                tissue = PhantomTissue::CSF;
            }
            m_labels[static_cast<std::size_t>(j) * static_cast<std::size_t>(size) + static_cast<std::size_t>(i)] = tissue;
        }
    }
}

//=============================================================================================================

int BrainPhantom::size() const noexcept
{
    return m_size;
}

//=============================================================================================================

PhantomTissue BrainPhantom::at(int i, int j) const noexcept
{
    return m_labels[static_cast<std::size_t>(j) * static_cast<std::size_t>(m_size) + static_cast<std::size_t>(i)];
}

//=============================================================================================================

PortableGaussianNoise::PortableGaussianNoise(std::uint64_t seed)
: m_engine(seed)
{
}

//=============================================================================================================

double PortableGaussianNoise::next() noexcept MNE_NONBLOCKING
{
    // Box-Muller: std::normal_distribution differs between standard libraries
    if (m_hasSpare) {
        m_hasSpare = false;
        return m_spare;
    }
    const double u1 = (static_cast<double>(m_engine() >> 11) + 0.5) * 0x1.0p-53;
    const double u2 = static_cast<double>(m_engine() >> 11) * 0x1.0p-53;
    const double radius = std::sqrt(-2.0 * std::log(u1));
    m_spare = radius * std::sin(2.0 * std::numbers::pi * u2);
    m_hasSpare = true;
    return radius * std::cos(2.0 * std::numbers::pi * u2);
}

//=============================================================================================================

BlochSimulator::BlochSimulator(const BrainPhantom& phantom, const FLASHProtocol& protocol, double noise_sigma, std::uint64_t seed)
: m_raster(protocol.limits.raster.si())
, m_noiseSigma(noise_sigma)
, m_noise(seed)
{
    const int size = phantom.size();
    const double pixel = protocol.fov.si() / protocol.matrix;
    const int offset = (protocol.matrix - size) / 2;
    const int half = protocol.matrix / 2;
    std::size_t count = 0;
    for (int j = 0; j < size; ++j) {
        for (int i = 0; i < size; ++i) {
            count += phantom.at(i, j) == PhantomTissue::None ? 0 : static_cast<std::size_t>(isochromats_per_voxel);
        }
    }
    for (std::vector<double>* field : {&m_headX, &m_headY, &m_headZ, &m_mx, &m_my, &m_mz, &m_m0, &m_t1, &m_t2, &m_e1, &m_e2}) {
        field->reserve(count);
    }
    for (int j = 0; j < size; ++j) {
        for (int i = 0; i < size; ++i) {
            const PhantomTissue tissue = phantom.at(i, j);
            if (tissue == PhantomTissue::None) {
                continue;
            }
            const TissueProperties& property = properties_of(tissue);
            for (int s = 0; s < isochromats_per_voxel; ++s) {
                m_headX.push_back((i + offset - half) * pixel);
                m_headY.push_back((j + offset - half) * pixel);
                m_headZ.push_back(protocol.slice_thickness.si() * (0.2 * s - 0.4));
                m_m0.push_back(property.proton_density / isochromats_per_voxel);
                m_mz.push_back(m_m0.back());
                m_mx.push_back(0.0);
                m_my.push_back(0.0);
                m_t1.push_back(property.t1);
                m_t2.push_back(property.t2);
                m_e1.push_back(std::exp(-m_raster / property.t1));
                m_e2.push_back(std::exp(-m_raster / property.t2));
            }
        }
    }
    m_x = m_headX;
    m_y = m_headY;
    m_z = m_headZ;
}

//=============================================================================================================

std::size_t BlochSimulator::isochromat_count() const noexcept
{
    return m_m0.size();
}

//=============================================================================================================

void BlochSimulator::move_head(const MRPose& pose) noexcept MNE_NONBLOCKING
{
    const MRRotation rotation = rotation_from_pose(pose);
    for (std::size_t n = 0; n < m_m0.size(); ++n) {
        const std::array<double, 3> p = rotation.apply({m_headX[n], m_headY[n], m_headZ[n]});
        m_x[n] = p[0] + pose.translation[0];
        m_y[n] = p[1] + pose.translation[1];
        m_z[n] = p[2] + pose.translation[2];
    }
}

//=============================================================================================================

void BlochSimulator::execute(const HardwareBlock& block, ADCReadout& readout) noexcept MNE_NONBLOCKING
{
    const double gamma_dt = 2.0 * std::numbers::pi * proton_gamma_bar.si() * m_raster; // rad per T/m * m per tick
    const RFEvent& rf = block.rf;
    const ADCEvent& adc = block.adc;
    const std::array<double, 3>& offset = block.fov_offset;
    // The envelope is calibrated so that the discrete pulse gives the flip angle at the slice centre
    double shape_sum = 0.0;
    for (std::int32_t k = 0; k < rf.duration; ++k) {
        shape_sum += rf_shape((k + 0.5) / rf.duration, rf.time_bandwidth);
    }
    const double nutation_per_shape = shape_sum > 0.0 ? rf.flip.si() / shape_sum : 0.0;
    const double cos_rf = std::cos(rf.phase.si());
    const double sin_rf = std::sin(rf.phase.si());
    const std::complex<double> receiver = std::polar(1.0, -adc.phase.si());
    const std::int32_t rf_centre = rf.start + rf.duration / 2;
    const auto samples = static_cast<std::int32_t>(std::min(readout.samples.size(), static_cast<std::size_t>(std::max(adc.samples, 0))));
    std::array<double, 3> moment{};

    const auto logical_gradient = [&block](std::int32_t at) noexcept MNE_NONBLOCKING {
        std::array<double, 3> sum{};
        for (std::size_t i = 0; i < block.gradient_count; ++i) {
            const GradientEvent& event = block.gradients[i];
            sum[static_cast<std::size_t>(event.axis)] += event.shape.value_at(at + 0.5 - event.start);
        }
        return sum;
    };
    const auto rf_on = [&rf](std::int32_t at) noexcept MNE_NONBLOCKING {
        return at >= rf.start && at < rf.start + rf.duration;
    };
    const auto adc_on = [&adc](std::int32_t at) noexcept MNE_NONBLOCKING {
        return at >= adc.start && at < adc.start + adc.samples * adc.dwell;
    };
    const auto idle = [&](std::int32_t at) noexcept MNE_NONBLOCKING {
        const std::array<double, 3> sum = logical_gradient(at);
        return !rf_on(at) && !adc_on(at) && sum[0] == 0.0 && sum[1] == 0.0 && sum[2] == 0.0;
    };

    std::int32_t tick = 0;
    while (tick < block.duration) {
        if (idle(tick)) {
            std::int32_t end = tick + 1;
            while (end < block.duration && idle(end)) {
                ++end;
            }
            relax(end - tick);
            tick = end;
            continue;
        }
        if (tick == rf_centre) {
            moment = {};
        }
        if (adc_on(tick) && (tick - adc.start) % adc.dwell == 0) {
            const std::int32_t sample = (tick - adc.start) / adc.dwell;
            // Real part first: the order of evaluation of constructor arguments is unspecified (GCC and clang differ)
            const double noiseReal = m_noiseSigma * m_noise.next();
            const std::complex<double> noise(noiseReal, m_noiseSigma * m_noise.next());
            if (sample < samples) {
                readout.samples[static_cast<std::size_t>(sample)] = std::complex<float>(transverse_sum() * receiver + noise);
            }
            for (std::size_t axis = 0; axis < 3; ++axis) {
                const double k = proton_gamma_bar.si() * moment[axis];
                if (sample == 0) {
                    readout.monitored_k_start[axis] = k;
                } else if (sample == 1) {
                    readout.monitored_k_step[axis] = k - readout.monitored_k_start[axis];
                }
            }
        }
        const std::array<double, 3> g = block.rotation.apply(logical_gradient(tick));
        if (rf_on(tick)) {
            const double nutation = nutation_per_shape * rf_shape((tick - rf.start + 0.5) / rf.duration, rf.time_bandwidth);
            rotate_with_rf(nutation * cos_rf, nutation * sin_rf, g, offset, gamma_dt);
        } else {
            precess(g, offset, gamma_dt);
        }
        relax(1);
        for (std::size_t axis = 0; axis < 3; ++axis) {
            moment[axis] += g[axis] * m_raster;
        }
        ++tick;
    }
    // Ideal spoiling, see the class documentation
    std::fill(m_mx.begin(), m_mx.end(), 0.0);
    std::fill(m_my.begin(), m_my.end(), 0.0);
}

//=============================================================================================================

void BlochSimulator::precess(const std::array<double, 3>& g, const std::array<double, 3>& offset, double gamma_dt) noexcept MNE_NONBLOCKING
{
    // Free precession: Mxy turns by -gamma G.r dt, so that the signal is the sum of m exp(-i 2 pi k.r)
    if (g[0] == 0.0 && g[1] == 0.0 && g[2] == 0.0) {
        return;
    }
    for (std::size_t n = 0; n < m_m0.size(); ++n) {
        const double angle = gamma_dt * (g[0] * (m_x[n] - offset[0]) + g[1] * (m_y[n] - offset[1]) + g[2] * (m_z[n] - offset[2]));
        const double c = std::cos(angle);
        const double s = std::sin(angle);
        const double mx = m_mx[n];
        m_mx[n] = mx * c + m_my[n] * s;
        m_my[n] = m_my[n] * c - mx * s;
    }
}

//=============================================================================================================

void BlochSimulator::rotate_with_rf(double wx, double wy, const std::array<double, 3>& g, const std::array<double, 3>& offset,
                                    double gamma_dt) noexcept MNE_NONBLOCKING
{
    // dM/dt = gamma M x B: rotation by -|w| about w = (B1x, B1y, G.r) in angle per tick (Rodrigues)
    for (std::size_t n = 0; n < m_m0.size(); ++n) {
        const double wz = gamma_dt * (g[0] * (m_x[n] - offset[0]) + g[1] * (m_y[n] - offset[1]) + g[2] * (m_z[n] - offset[2]));
        const double w = std::sqrt(wx * wx + wy * wy + wz * wz);
        if (w == 0.0) {
            continue;
        }
        const double nx = wx / w;
        const double ny = wy / w;
        const double nz = wz / w;
        const double c = std::cos(w);
        const double s = -std::sin(w);
        const double vx = m_mx[n];
        const double vy = m_my[n];
        const double vz = m_mz[n];
        const double along = (nx * vx + ny * vy + nz * vz) * (1.0 - c);
        m_mx[n] = vx * c + (ny * vz - nz * vy) * s + nx * along;
        m_my[n] = vy * c + (nz * vx - nx * vz) * s + ny * along;
        m_mz[n] = vz * c + (nx * vy - ny * vx) * s + nz * along;
    }
}

//=============================================================================================================

void BlochSimulator::relax(std::int32_t ticks) noexcept MNE_NONBLOCKING
{
    const double span = ticks * m_raster;
    for (std::size_t n = 0; n < m_m0.size(); ++n) {
        const double e1 = ticks == 1 ? m_e1[n] : std::exp(-span / m_t1[n]);
        const double e2 = ticks == 1 ? m_e2[n] : std::exp(-span / m_t2[n]);
        m_mx[n] *= e2;
        m_my[n] *= e2;
        m_mz[n] = m_m0[n] + (m_mz[n] - m_m0[n]) * e1;
    }
}

//=============================================================================================================

std::complex<double> BlochSimulator::transverse_sum() const noexcept MNE_NONBLOCKING
{
    double re = 0.0;
    double im = 0.0;
    for (std::size_t n = 0; n < m_m0.size(); ++n) {
        re += m_mx[n];
        im += m_my[n];
    }
    return {re, im};
}
