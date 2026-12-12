//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     simulated_digitizer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of SimulatedDigitizer.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "simulated_digitizer.h"
#include <mne/core/constants.h>
#include <mne/core/dig_point.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <numbers>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** SplitMix64: the same numbers on every platform, unlike the distributions of <random>. */
class SplitMix64
{
public:
    explicit SplitMix64(std::uint64_t seed)
    : m_state(seed)
    {
    }

    /** @return A number in [0, 1). */
    double uniform()
    {
        m_state += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = m_state;
        z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
        z ^= z >> 31U;
        return static_cast<double>(z >> 11U) * 0x1.0p-53;
    }

    /** @return A rotation drawn uniformly (Shoemake 1992). */
    Quaterniond rotation()
    {
        const double u1 = uniform();
        const double u2 = 2.0 * std::numbers::pi * uniform();
        const double u3 = 2.0 * std::numbers::pi * uniform();
        const double a = std::sqrt(1.0 - u1);
        const double b = std::sqrt(u1);
        return Quaterniond(b * std::cos(u3), a * std::sin(u2), a * std::cos(u2), b * std::sin(u3)).normalized();
    }

private:
    std::uint64_t m_state;
};

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

SimulatedDigitizer::SimulatedDigitizer(DigPointSet head, std::uint64_t seed)
: m_seed(seed)
{
    for (const DigPoint& point : head) {
        if (point.coord_frame == FIFFV_COORD_HEAD) {
            m_head.push_back(point);
        }
    }
    int count = 0;
    for (const DigPoint& point : m_head) {
        m_centre += Vector3d(point.r[0], point.r[1], point.r[2]);
        ++count;
    }
    if (count > 0) {
        m_centre /= count;
    }
    // The head somewhere in front of the transmitter, turned anyhow; the sensor on the forehead, turned anyhow
    SplitMix64 random(seed);
    m_headToDevice.linear() = random.rotation().toRotationMatrix();
    m_headToDevice.translation() = Vector3d(-0.3 + 0.6 * random.uniform(), -0.3 + 0.6 * random.uniform(), 0.2 + 0.3 * random.uniform());
    m_referenceToHead.linear() = random.rotation().toRotationMatrix();
    m_referenceToHead.translation() = Vector3d(0.0, 0.07, 0.09);
}

//=============================================================================================================

const DigPoint* SimulatedDigitizer::point(int kind, int ident) const
{
    for (const DigPoint& point : m_head) {
        if (point.kind == kind && point.ident == ident) {
            return &point;
        }
    }
    return nullptr;
}

//=============================================================================================================

StylusSample SimulatedDigitizer::at(const Vector3d& position) const
{
    const Isometry3d reference = m_headToDevice * m_referenceToHead;
    StylusSample sample;
    sample.stylus = m_headToDevice * position;
    sample.reference = reference.translation();
    sample.reference_orientation = Quaterniond(reference.linear());
    return sample;
}

//=============================================================================================================

Expected<StylusSample> SimulatedDigitizer::touch(int kind, int ident) const
{
    const DigPoint* found = point(kind, ident);
    if (found == nullptr) {
        return fail(ErrorCode::NotFound, "the simulated head has no point of kind {} and ident {}", kind, ident);
    }
    return at(Vector3d(found->r[0], found->r[1], found->r[2]));
}

//=============================================================================================================

Expected<StylusSample> SimulatedDigitizer::hover(int kind, int ident, double distance) const
{
    const DigPoint* found = point(kind, ident);
    if (found == nullptr) {
        return fail(ErrorCode::NotFound, "the simulated head has no point of kind {} and ident {}", kind, ident);
    }
    const Vector3d position(found->r[0], found->r[1], found->r[2]);
    const Vector3d outward = position - m_centre;
    const double norm = outward.norm();
    return at(norm > 0.0 ? Vector3d(position + outward * (distance / norm)) : position);
}

//=============================================================================================================

void SimulatedDigitizer::move_head(const Isometry3d& motion)
{
    m_headToDevice = motion * m_headToDevice;
}

//=============================================================================================================

void SimulatedDigitizer::slip_reference(const Vector3d& offset)
{
    m_referenceToHead.translation() += offset;
}
