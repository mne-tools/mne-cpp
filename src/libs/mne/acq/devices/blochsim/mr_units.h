//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mr_units.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Physical quantities with their dimension in the type, rotations and rigid-body poses of the blochsim:// sequence.
 *
 * The units of ex_mri_closed_loop, private to the blochsim:// backend: their dimensions (time, length, magnetic flux
 * density, plane angle) are those of an MR sequence, not general enough for mne_base.
 */

#ifndef BLOCHSIM_MR_UNITS_H
#define BLOCHSIM_MR_UNITS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <functional>
#include <numbers>
#include <type_traits>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

//=============================================================================================================
/**
 * A physical quantity in SI units. The exponents of time (s), length (m), magnetic flux density (T) and plane angle
 * (rad) are part of the type: adding a time to a length, or passing a slew rate where a gradient amplitude is
 * expected, does not compile, and products and quotients carry the dimension they have.
 *
 * @brief A value with its physical dimension in the type.
 *
 * @since 3.0.0
 */
template<int TimeExp, int LengthExp, int FieldExp, int AngleExp>
class MRQuantity
{
public:
    /** Zero. */
    constexpr MRQuantity() noexcept = default;

    /** @param[in] si   The value in SI units (s, m, T, rad and their products). */
    constexpr explicit MRQuantity(double si) noexcept
    : m_si(si)
    {
    }

    /** @return The value in SI units. */
    [[nodiscard]] constexpr double si() const noexcept MNE_NONBLOCKING
    {
        return m_si;
    }

    /** @return The negated quantity. */
    constexpr MRQuantity operator-() const noexcept MNE_NONBLOCKING
    {
        return MRQuantity(-m_si);
    }

    /** @return The sum of @p a and @p b, which have the same dimension. */
    friend constexpr MRQuantity operator+(MRQuantity a, MRQuantity b) noexcept MNE_NONBLOCKING
    {
        return MRQuantity(a.m_si + b.m_si);
    }

    /** @return The difference of @p a and @p b, which have the same dimension. */
    friend constexpr MRQuantity operator-(MRQuantity a, MRQuantity b) noexcept MNE_NONBLOCKING
    {
        return MRQuantity(a.m_si - b.m_si);
    }

    /** @return @p q scaled by the number @p s. */
    friend constexpr MRQuantity operator*(MRQuantity q, double s) noexcept MNE_NONBLOCKING
    {
        return MRQuantity(q.m_si * s);
    }

    /** @return @p q scaled by the number @p s. */
    friend constexpr MRQuantity operator*(double s, MRQuantity q) noexcept MNE_NONBLOCKING
    {
        return MRQuantity(s * q.m_si);
    }

    /** @return @p q divided by the number @p s. */
    friend constexpr MRQuantity operator/(MRQuantity q, double s) noexcept MNE_NONBLOCKING
    {
        return MRQuantity(q.m_si / s);
    }

    /** Quantities of one dimension are equal when their values are. */
    friend constexpr bool operator==(MRQuantity a, MRQuantity b) noexcept MNE_NONBLOCKING
    {
        return a.m_si == b.m_si;
    }

    /** @return Whether @p a is smaller than @p b. */
    friend constexpr bool operator<(MRQuantity a, MRQuantity b) noexcept MNE_NONBLOCKING
    {
        return a.m_si < b.m_si;
    }

    /** @return Whether @p a is larger than @p b. */
    friend constexpr bool operator>(MRQuantity a, MRQuantity b) noexcept MNE_NONBLOCKING
    {
        return a.m_si > b.m_si;
    }

    /** @return Whether @p a is at most @p b. */
    friend constexpr bool operator<=(MRQuantity a, MRQuantity b) noexcept MNE_NONBLOCKING
    {
        return a.m_si <= b.m_si;
    }

private:
    double m_si = 0.0;
};

/**
 * @param[in] a   A quantity.
 * @param[in] b   Another quantity.
 *
 * @return The product of two quantities, with the sum of their dimensions.
 */
template<int T1, int L1, int B1, int A1, int T2, int L2, int B2, int A2>
constexpr MRQuantity<T1 + T2, L1 + L2, B1 + B2, A1 + A2> operator*(MRQuantity<T1, L1, B1, A1> a, MRQuantity<T2, L2, B2, A2> b) noexcept MNE_NONBLOCKING
{
    return MRQuantity<T1 + T2, L1 + L2, B1 + B2, A1 + A2>(a.si() * b.si());
}

/**
 * @param[in] a   The dividend.
 * @param[in] b   The divisor.
 *
 * @return The quotient of two quantities, with the difference of their dimensions.
 */
template<int T1, int L1, int B1, int A1, int T2, int L2, int B2, int A2>
constexpr MRQuantity<T1 - T2, L1 - L2, B1 - B2, A1 - A2> operator/(MRQuantity<T1, L1, B1, A1> a, MRQuantity<T2, L2, B2, A2> b) noexcept MNE_NONBLOCKING
{
    return MRQuantity<T1 - T2, L1 - L2, B1 - B2, A1 - A2>(a.si() / b.si());
}

/**
 * @param[in] s   A number.
 * @param[in] q   The divisor.
 *
 * @return The number @p s divided by a quantity, with the inverse dimension.
 */
template<int T, int L, int B, int A>
constexpr MRQuantity<-T, -L, -B, -A> operator/(double s, MRQuantity<T, L, B, A> q) noexcept MNE_NONBLOCKING
{
    return MRQuantity<-T, -L, -B, -A>(s / q.si());
}

using MRScalar = MRQuantity<0, 0, 0, 0>;              ///< A number: the quotient of two quantities of one dimension.
using MRTime = MRQuantity<1, 0, 0, 0>;                ///< s
using MRLength = MRQuantity<0, 1, 0, 0>;              ///< m
using MRSpatialFrequency = MRQuantity<0, -1, 0, 0>;   ///< 1/m, a k-space position
using MRAngle = MRQuantity<0, 0, 0, 1>;               ///< rad
using MRField = MRQuantity<0, 0, 1, 0>;               ///< T
using MRGradient = MRQuantity<0, -1, 1, 0>;           ///< T/m
using MRSlewRate = MRQuantity<-1, -1, 1, 0>;          ///< T/m/s
using MRGradientMoment = MRQuantity<1, -1, 1, 0>;     ///< T s/m, the area of a gradient lobe
using MRGyromagneticRatio = MRQuantity<-1, 0, -1, 0>; ///< Hz/T

/** gamma / 2 pi of the proton. */
inline constexpr MRGyromagneticRatio proton_gamma_bar{42.577478518e6};

/** One full turn. */
inline constexpr MRAngle full_turn{2.0 * std::numbers::pi};

/**
 * @param[in] q      A quantity.
 * @param[in] unit   A unit of the same dimension.
 *
 * @return The value of @p q in multiples of @p unit.
 */
template<int T, int L, int B, int A>
constexpr double value_in(MRQuantity<T, L, B, A> q, MRQuantity<T, L, B, A> unit) noexcept MNE_NONBLOCKING
{
    return q.si() / unit.si();
}

/** @param[in] ms   A time in milliseconds. @return @p ms milliseconds. */
constexpr MRTime milliseconds(double ms) noexcept
{
    return MRTime(ms * 1e-3);
}

/** @param[in] us   A time in microseconds. @return @p us microseconds. */
constexpr MRTime microseconds(double us) noexcept
{
    return MRTime(us * 1e-6);
}

/** @param[in] mm   A length in millimetres. @return @p mm millimetres. */
constexpr MRLength millimetres(double mm) noexcept
{
    return MRLength(mm * 1e-3);
}

/** @param[in] deg   An angle in degrees. @return @p deg degrees. */
constexpr MRAngle degrees(double deg) noexcept
{
    return MRAngle(deg * std::numbers::pi / 180.0);
}

// The dimensional analysis the compiler does: a gradient played for a time is a moment, gamma times a moment a
// k-space position, a slew rate over a ramp an amplitude; times and lengths do not add, numbers are no times.
static_assert(std::is_same_v<decltype(MRGradient{} * MRTime{}), MRGradientMoment>);
static_assert(std::is_same_v<decltype(proton_gamma_bar * MRGradientMoment{}), MRSpatialFrequency>);
static_assert(std::is_same_v<decltype(MRSlewRate{} * MRTime{}), MRGradient>);
static_assert(!std::is_invocable_v<std::plus<>, MRTime, MRLength>);
static_assert(!std::is_convertible_v<double, MRTime>);

//=============================================================================================================
/**
 * A rotation matrix, row major, mapping the logical (head) frame to the physical (scanner) frame.
 *
 * @brief A 3 x 3 rotation.
 *
 * @since 3.0.0
 */
struct MRRotation
{
    std::array<double, 9> m{1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0}; ///< Row-major elements.

    /** @return R v. @param[in] v A vector of the logical frame. */
    [[nodiscard]] std::array<double, 3> apply(const std::array<double, 3>& v) const noexcept MNE_NONBLOCKING
    {
        return {m[0] * v[0] + m[1] * v[1] + m[2] * v[2], m[3] * v[0] + m[4] * v[1] + m[5] * v[2], m[6] * v[0] + m[7] * v[1] + m[8] * v[2]};
    }

    /** @return Column @p j, the physical direction of logical axis @p j. @param[in] j 0, 1 or 2. */
    [[nodiscard]] std::array<double, 3> column(std::size_t j) const noexcept MNE_NONBLOCKING
    {
        return {m[j], m[3 + j], m[6 + j]};
    }

    /** @return Whether the rotations are equal: all their elements are. */
    bool operator==(const MRRotation&) const = default;
};

//=============================================================================================================
/**
 * The six degrees of freedom of a head: the rotation as the vector part of a unit quaternion (q1, q2, q3; q0 =
 * sqrt(1 - q1^2 - q2^2 - q3^2) >= 0), as MaxFilter and FIFF head positions give it, and a translation in metres.
 *
 * @brief A rigid-body pose.
 *
 * @since 3.0.0
 */
struct MRPose
{
    std::array<double, 3> quaternion{};  ///< q1, q2, q3.
    std::array<double, 3> translation{}; ///< x, y, z in metres.

    /** @return Whether the poses are equal: all six values are. */
    bool operator==(const MRPose&) const = default;
};

/**
 * @param[in] yaw     Rotation about z, applied last.
 * @param[in] pitch   Rotation about y.
 * @param[in] roll    Rotation about x, applied first.
 * @return The pose of R = Rz(yaw) Ry(pitch) Rx(roll), without translation.
 */
inline MRPose pose_from_angles(MRAngle yaw, MRAngle pitch, MRAngle roll) noexcept
{
    const double cy = std::cos(0.5 * yaw.si());
    const double sy = std::sin(0.5 * yaw.si());
    const double cp = std::cos(0.5 * pitch.si());
    const double sp = std::sin(0.5 * pitch.si());
    const double cr = std::cos(0.5 * roll.si());
    const double sr = std::sin(0.5 * roll.si());
    double q0 = cr * cp * cy + sr * sp * sy;
    double q1 = sr * cp * cy - cr * sp * sy;
    double q2 = cr * sp * cy + sr * cp * sy;
    double q3 = cr * cp * sy - sr * sp * cy;
    if (q0 < 0.0) {
        q1 = -q1;
        q2 = -q2;
        q3 = -q3;
        q0 = -q0;
    }
    return MRPose{{q1, q2, q3}, {}};
}

/** @return The rotation of @p pose. @param[in] pose The pose. */
inline MRRotation rotation_from_pose(const MRPose& pose) noexcept MNE_NONBLOCKING
{
    const double q1 = pose.quaternion[0];
    const double q2 = pose.quaternion[1];
    const double q3 = pose.quaternion[2];
    const double q0 = std::sqrt(std::max(0.0, 1.0 - q1 * q1 - q2 * q2 - q3 * q3));
    return MRRotation{{q0 * q0 + q1 * q1 - q2 * q2 - q3 * q3, 2.0 * (q1 * q2 - q0 * q3), 2.0 * (q1 * q3 + q0 * q2), 2.0 * (q1 * q2 + q0 * q3),
                       q0 * q0 - q1 * q1 + q2 * q2 - q3 * q3, 2.0 * (q2 * q3 - q0 * q1), 2.0 * (q1 * q3 - q0 * q2), 2.0 * (q2 * q3 + q0 * q1),
                       q0 * q0 - q1 * q1 - q2 * q2 + q3 * q3}};
}

} // namespace mne::detail

#endif // BLOCHSIM_MR_UNITS_H
