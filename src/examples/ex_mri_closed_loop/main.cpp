//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Closed-loop MRI: a reactive pulse-sequence engine, a Bloch simulator server and an MNE Scan style client.
 *
 * A self-contained prototype, written against the C++23 standard library only, of an MRI acquisition whose
 * sequence follows live feedback. Three threads talk through lock-free single-producer single-consumer rings:
 * the sequence engine (namespaces units, reactive, solver, seq) resolves a spoiled gradient echo (FLASH) through a
 * graph of computed signals with dirty flags, so that a feedback value recomputes only the parameters that depend on
 * it, and fits every gradient lobe to the amplitude and slew-rate limits on the 10 us raster with the echo time as
 * short as possible; it emits one hardware block per TR, RF, gradient and ADC events with an ISMRMRD-style
 * trajectory header. The Bloch server (bloch) plays the block on a 16 x 16 digital brain phantom of isochromats
 * with gray matter, white matter and CSF relaxation times, and streams the noisy complex k-space line with the
 * k-space position its gradient monitor measured. The MNE Scan style client (mnescan) runs a plugin pipeline per
 * line - sensor, trajectory verification, closed-loop feedback, incremental reconstruction - and reads a simulated
 * EEG and head-tracking stream: the head turns by 15 degrees at TR 8 and the tracker's pose rotates the gradient
 * axes from TR 8 on (prospective motion correction); an EEG trigger raises the flip angle from 15 to 30 degrees from
 * TR 16 on and the solver re-times the RF pulse and the gradients. The 24-TR scan runs with a still head and in an
 * open loop for comparison; the summary reports the trajectory verification, the gradient limits, the signal
 * after motion correction and after the trigger, and the fidelity of the reconstruction. Exits non-zero on any
 * failed check. With MNE_CPP_FIGURE_DIR set, the phantom, the k-space, the reconstructions with and without motion
 * correction and the signal of every TR are written there as a PNG figure.
 */

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <numbers>
#include <print>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <vector>

//=============================================================================================================
// DEFINES
//=============================================================================================================

// MNE_NONBLOCKING of mne/base/realtime.h, spelled out because this example uses the standard library only. It marks
// the per-TR functions: noexcept, no allocation, no lock, no blocking call. With Clang 20 and later it expands to
// [[clang::nonblocking]], so -Wfunction-effects and RealtimeSanitizer check them.
#if defined(__has_cpp_attribute)
#if __has_cpp_attribute(clang::nonblocking)
#define MRI_NONBLOCKING [[clang::nonblocking]]
#endif
#endif

#ifndef MRI_NONBLOCKING
#define MRI_NONBLOCKING
#endif

//=============================================================================================================
// DEFINE NAMESPACE units
//=============================================================================================================

/** Physical quantities whose dimension is part of the type, and rigid-body poses. */
namespace units
{

//=============================================================================================================
/**
 * A physical quantity in SI units. The exponents of time (s), length (m), magnetic flux density (T) and plane
 * angle (rad) are part of the type: adding a time to a length, or passing a slew rate where a gradient amplitude is
 * expected, does not compile, and products and quotients carry the dimension they have. Plane angle is a dimension
 * of its own (SI counts it as dimensionless) so that degrees cannot be mixed up with cycles.
 *
 * @brief A value with its physical dimension in the type.
 *
 * @since 3.0.0
 */
template<int TimeExp, int LengthExp, int FieldExp, int AngleExp>
class Quantity
{
public:
    /** Zero. */
    constexpr Quantity() noexcept = default;

    /**
     * @param[in] si    The value in SI units (s, m, T, rad and their products).
     */
    constexpr explicit Quantity(double si) noexcept
    : m_si(si)
    {
    }

    /** @return The value in SI units. */
    [[nodiscard]] constexpr double si() const noexcept
    {
        return m_si;
    }

    /** @return The negated quantity. */
    constexpr Quantity operator-() const noexcept
    {
        return Quantity(-m_si);
    }

    /** @return The sum of @p a and @p b, which have the same dimension. */
    friend constexpr Quantity operator+(Quantity a, Quantity b) noexcept
    {
        return Quantity(a.m_si + b.m_si);
    }

    /** @return The difference of @p a and @p b, which have the same dimension. */
    friend constexpr Quantity operator-(Quantity a, Quantity b) noexcept
    {
        return Quantity(a.m_si - b.m_si);
    }

    /** @return @p q scaled by the number @p s. */
    friend constexpr Quantity operator*(Quantity q, double s) noexcept
    {
        return Quantity(q.m_si * s);
    }

    /** @return @p q scaled by the number @p s. */
    friend constexpr Quantity operator*(double s, Quantity q) noexcept
    {
        return Quantity(s * q.m_si);
    }

    /** @return @p q divided by the number @p s. */
    friend constexpr Quantity operator/(Quantity q, double s) noexcept
    {
        return Quantity(q.m_si / s);
    }

    /** Quantities of one dimension are equal when their values are. */
    friend constexpr bool operator==(Quantity a, Quantity b) noexcept
    {
        return a.m_si == b.m_si;
    }

    /** @return Whether @p a is smaller than @p b. */
    friend constexpr bool operator<(Quantity a, Quantity b) noexcept
    {
        return a.m_si < b.m_si;
    }

    /** @return Whether @p a is larger than @p b. */
    friend constexpr bool operator>(Quantity a, Quantity b) noexcept
    {
        return a.m_si > b.m_si;
    }

    /** @return Whether @p a is at most @p b. */
    friend constexpr bool operator<=(Quantity a, Quantity b) noexcept
    {
        return a.m_si <= b.m_si;
    }

    /** @return Whether @p a is at least @p b. */
    friend constexpr bool operator>=(Quantity a, Quantity b) noexcept
    {
        return a.m_si >= b.m_si;
    }

private:
    double m_si = 0.0;
};

/** @return The product of two quantities, with the sum of their dimensions. */
template<int T1, int L1, int B1, int A1, int T2, int L2, int B2, int A2>
constexpr Quantity<T1 + T2, L1 + L2, B1 + B2, A1 + A2> operator*(Quantity<T1, L1, B1, A1> a, Quantity<T2, L2, B2, A2> b) noexcept
{
    return Quantity<T1 + T2, L1 + L2, B1 + B2, A1 + A2>(a.si() * b.si());
}

/** @return The quotient of two quantities, with the difference of their dimensions. */
template<int T1, int L1, int B1, int A1, int T2, int L2, int B2, int A2>
constexpr Quantity<T1 - T2, L1 - L2, B1 - B2, A1 - A2> operator/(Quantity<T1, L1, B1, A1> a, Quantity<T2, L2, B2, A2> b) noexcept
{
    return Quantity<T1 - T2, L1 - L2, B1 - B2, A1 - A2>(a.si() / b.si());
}

/** @return The number @p s divided by a quantity, with the inverse dimension. */
template<int T, int L, int B, int A>
constexpr Quantity<-T, -L, -B, -A> operator/(double s, Quantity<T, L, B, A> q) noexcept
{
    return Quantity<-T, -L, -B, -A>(s / q.si());
}

using Scalar = Quantity<0, 0, 0, 0>;              ///< A number: the quotient of two quantities of one dimension.
using Time = Quantity<1, 0, 0, 0>;                ///< s
using Frequency = Quantity<-1, 0, 0, 0>;          ///< Hz
using Length = Quantity<0, 1, 0, 0>;              ///< m
using SpatialFrequency = Quantity<0, -1, 0, 0>;   ///< 1/m, a k-space position
using Angle = Quantity<0, 0, 0, 1>;               ///< rad
using MagneticField = Quantity<0, 0, 1, 0>;       ///< T
using GradientAmplitude = Quantity<0, -1, 1, 0>;  ///< T/m
using SlewRate = Quantity<-1, -1, 1, 0>;          ///< T/m/s
using GradientMoment = Quantity<1, -1, 1, 0>;     ///< T s/m, the area of a gradient lobe
using GyromagneticRatio = Quantity<-1, 0, -1, 0>; ///< Hz/T

/** gamma / 2 pi of the proton. */
inline constexpr GyromagneticRatio proton_gamma_bar{42.577478518e6};

/** One full turn. */
inline constexpr Angle full_turn{2.0 * std::numbers::pi};

/** @return The value of @p q in multiples of @p unit, which has the same dimension. */
template<int T, int L, int B, int A>
constexpr double value_in(Quantity<T, L, B, A> q, Quantity<T, L, B, A> unit) noexcept
{
    return q.si() / unit.si();
}

/** Literals: 10.0_us, 15.0_deg, 40.0_mT_per_m, 150.0_T_per_m_per_s and the like. */
namespace literals
{

constexpr Time operator""_s(long double v) noexcept
{
    return Time(static_cast<double>(v));
}

constexpr Time operator""_ms(long double v) noexcept
{
    return Time(static_cast<double>(v) * 1e-3);
}

constexpr Time operator""_us(long double v) noexcept
{
    return Time(static_cast<double>(v) * 1e-6);
}

constexpr Frequency operator""_Hz(long double v) noexcept
{
    return Frequency(static_cast<double>(v));
}

constexpr Length operator""_mm(long double v) noexcept
{
    return Length(static_cast<double>(v) * 1e-3);
}

constexpr Angle operator""_deg(long double v) noexcept
{
    return Angle(static_cast<double>(v) * std::numbers::pi / 180.0);
}

constexpr MagneticField operator""_uT(long double v) noexcept
{
    return MagneticField(static_cast<double>(v) * 1e-6);
}

constexpr GradientAmplitude operator""_mT_per_m(long double v) noexcept
{
    return GradientAmplitude(static_cast<double>(v) * 1e-3);
}

constexpr SlewRate operator""_T_per_m_per_s(long double v) noexcept
{
    return SlewRate(static_cast<double>(v));
}

} // namespace literals

// The dimensional analysis the compiler does: a gradient played for a time is a moment, gamma times a moment a
// k-space position, a slew rate over a ramp an amplitude; times and lengths do not add, numbers are no times.
static_assert(std::is_same_v<decltype(GradientAmplitude{} * Time{}), GradientMoment>);
static_assert(std::is_same_v<decltype(proton_gamma_bar * GradientMoment{}), SpatialFrequency>);
static_assert(std::is_same_v<decltype(SlewRate{} * Time{}), GradientAmplitude>);
static_assert(!std::is_invocable_v<std::plus<>, Time, Length>);
static_assert(!std::is_convertible_v<double, Time>);

//=============================================================================================================
/**
 * A rotation matrix, row major, mapping the logical (head) frame to the physical (scanner) frame.
 *
 * @brief A 3 x 3 rotation.
 *
 * @since 3.0.0
 */
struct Rotation
{
    std::array<double, 9> m{1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0}; ///< Row-major elements.

    /** @return R v. @param[in] v A vector of the logical frame. */
    [[nodiscard]] std::array<double, 3> apply(const std::array<double, 3>& v) const noexcept MRI_NONBLOCKING
    {
        return {m[0] * v[0] + m[1] * v[1] + m[2] * v[2], m[3] * v[0] + m[4] * v[1] + m[5] * v[2], m[6] * v[0] + m[7] * v[1] + m[8] * v[2]};
    }

    /** @return Column @p j, the physical direction of logical axis @p j. @param[in] j 0, 1 or 2. */
    [[nodiscard]] std::array<double, 3> column(std::size_t j) const noexcept MRI_NONBLOCKING
    {
        return {m[j], m[3 + j], m[6 + j]};
    }

    /** Rotations are equal when all their elements are. */
    bool operator==(const Rotation&) const = default;
};

//=============================================================================================================
/**
 * The six degrees of freedom of a tracked head: rotation about the scanner's z (yaw), y (pitch) and x (roll)
 * axes, and a translation.
 *
 * @brief A rigid-body pose.
 *
 * @since 3.0.0
 */
struct Pose
{
    Angle yaw;                           ///< Rotation about z, applied last.
    Angle pitch;                         ///< Rotation about y.
    Angle roll;                          ///< Rotation about x, applied first.
    std::array<Length, 3> translation{}; ///< Translation in x, y and z; reported, not corrected by this prototype.

    /** Poses are equal when all six degrees of freedom are. */
    bool operator==(const Pose&) const = default;
};

/** @return R = Rz(yaw) Ry(pitch) Rx(roll) of @p pose. @param[in] pose The pose. */
inline Rotation rotation_from_pose(const Pose& pose) noexcept MRI_NONBLOCKING
{
    const double cy = std::cos(pose.yaw.si());
    const double sy = std::sin(pose.yaw.si());
    const double cp = std::cos(pose.pitch.si());
    const double sp = std::sin(pose.pitch.si());
    const double cr = std::cos(pose.roll.si());
    const double sr = std::sin(pose.roll.si());
    return Rotation{{cy * cp, cy * sp * sr - sy * cr, cy * sp * cr + sy * sr, sy * cp, sy * sp * sr + cy * cr, sy * sp * cr - cy * sr, -sp, cp * sr,
                     cp * cr}};
}

} // namespace units

//=============================================================================================================
// DEFINE NAMESPACE rt
//=============================================================================================================

/** Real-time transport between the threads. */
namespace rt
{

//=============================================================================================================
/**
 * Lock-free single-producer single-consumer ring of preallocated slots. The producer claims a slot, writes it in
 * place and publishes it; the consumer reads the front slot in place and pops it. Neither side allocates, locks or
 * waits: claim() and front() return nullptr when the ring is full or empty, and the caller decides how to wait.
 *
 * @brief A wait-free SPSC ring.
 *
 * @since 3.0.0
 */
template<typename T, std::size_t Capacity>
class SPSCRing
{
    static_assert(std::has_single_bit(Capacity), "the capacity of a ring is a power of two");

public:
    /** @return The next free slot of the producer, or nullptr when the ring is full. */
    [[nodiscard]] T* claim() noexcept MRI_NONBLOCKING
    {
        const std::size_t head = m_head.load(std::memory_order_relaxed);
        return head - m_tail.load(std::memory_order_acquire) == Capacity ? nullptr : &m_slots[head & (Capacity - 1)];
    }

    /** Hands the claimed slot to the consumer. */
    void publish() noexcept MRI_NONBLOCKING
    {
        m_head.store(m_head.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }

    /** @return The oldest published slot, or nullptr when the ring is empty. */
    [[nodiscard]] T* front() noexcept MRI_NONBLOCKING
    {
        const std::size_t tail = m_tail.load(std::memory_order_relaxed);
        return tail == m_head.load(std::memory_order_acquire) ? nullptr : &m_slots[tail & (Capacity - 1)];
    }

    /** Returns the front slot to the producer. */
    void pop() noexcept MRI_NONBLOCKING
    {
        m_tail.store(m_tail.load(std::memory_order_relaxed) + 1, std::memory_order_release);
    }

private:
    alignas(64) std::atomic<std::size_t> m_head{0};
    alignas(64) std::atomic<std::size_t> m_tail{0};
    std::array<T, Capacity> m_slots{};
};

/** A stage gives up after this long without progress of its neighbour: a hang detector, not a latency limit. */
inline constexpr std::chrono::seconds hang_timeout{60};

/**
 * Waits for a slot of a ring by yielding the thread; this runs on the thread's loop, outside the per-TR functions.
 *
 * @param[in] poll      Returns the slot or nullptr.
 * @param[in] failed    Set by a stage that gave up; set here on timeout.
 * @return The slot, or nullptr when the pipeline failed.
 */
template<typename Poll>
auto wait_for(Poll poll, std::atomic<bool>& failed) -> decltype(poll())
{
    const auto deadline = std::chrono::steady_clock::now() + hang_timeout;
    for (;;) {
        if (auto* item = poll()) {
            return item;
        }
        if (failed.load(std::memory_order_relaxed) || std::chrono::steady_clock::now() > deadline) {
            failed.store(true);
            return nullptr;
        }
        std::this_thread::yield();
    }
}

/** @return The steady clock in nanoseconds, the timestamps of blocks and packets. */
inline std::int64_t now_ns()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** @return @p later - @p earlier in microseconds. @param[in] earlier, later Timestamps of now_ns(). */
inline double elapsed_us(std::int64_t earlier, std::int64_t later)
{
    return static_cast<double>(later - earlier) * 1e-3;
}

} // namespace rt

//=============================================================================================================
// DEFINE NAMESPACE reactive
//=============================================================================================================

/** A dataflow graph of signals: inputs that are set, computed signals that are pulled. */
namespace reactive
{

//=============================================================================================================
/**
 * Counts the computed signals that were recomputed since it was last taken.
 *
 * @brief Recomputation counter of a signal graph.
 *
 * @since 3.0.0
 */
class RecomputeCounter
{
public:
    /** Counts one recomputation. */
    void count() noexcept MRI_NONBLOCKING
    {
        ++m_count;
    }

    /** @return The recomputations since the last call; resets the count. */
    std::uint32_t take() noexcept MRI_NONBLOCKING
    {
        const std::uint32_t count = m_count;
        m_count = 0;
        return count;
    }

private:
    std::uint32_t m_count = 0;
};

//=============================================================================================================
/**
 * A node of the signal graph: it knows the nodes computed from it and whether its own value is stale (dirty).
 * Setting an input marks everything downstream dirty, once: a node that is already dirty stops the walk. Pulling a
 * computed node recomputes it only when it is dirty. The graph is wired at construction into fixed arrays; changing
 * and pulling values neither allocates nor locks.
 *
 * @brief Base of the nodes of a signal graph.
 *
 * @since 3.0.0
 */
class SignalNode
{
public:
    static constexpr std::size_t max_dependents = 12; ///< Nodes one node can feed.

    SignalNode() = default;
    SignalNode(const SignalNode&) = delete;
    SignalNode& operator=(const SignalNode&) = delete;
    SignalNode(SignalNode&&) = delete;
    SignalNode& operator=(SignalNode&&) = delete;
    ~SignalNode() = default;

    /**
     * Registers @p node as computed from this one; only while the graph is built.
     *
     * @param[in] node  The dependent node.
     */
    void add_dependent(SignalNode& node) noexcept
    {
        if (m_dependentCount == max_dependents) {
            std::println(stderr, "a signal feeds more than {} nodes", max_dependents);
            std::abort();
        }
        m_dependents[m_dependentCount++] = &node;
    }

    /** @return Whether the value is stale. */
    [[nodiscard]] bool is_dirty() const noexcept MRI_NONBLOCKING
    {
        return m_dirty;
    }

protected:
    /** Marks every node downstream dirty; stops at nodes that already are. */
    void invalidate_dependents() noexcept MRI_NONBLOCKING
    {
        for (std::size_t i = 0; i < m_dependentCount; ++i) {
            SignalNode* node = m_dependents[i];
            if (!node->m_dirty) {
                node->m_dirty = true;
                node->invalidate_dependents();
            }
        }
    }

    /** Marks the value current. */
    void mark_clean() noexcept MRI_NONBLOCKING
    {
        m_dirty = false;
    }

private:
    std::array<SignalNode*, max_dependents> m_dependents{};
    std::size_t m_dependentCount = 0;
    bool m_dirty = true;
};

//=============================================================================================================
/**
 * A value set from outside the graph, e.g. by live feedback. Setting an equal value changes nothing downstream.
 *
 * @brief An input of the signal graph.
 *
 * @since 3.0.0
 */
template<typename T>
class InputSignal : public SignalNode
{
public:
    using value_type = T; ///< The type of the value.

    /** @param[in] initial The first value. */
    explicit InputSignal(const T& initial)
    : m_value(initial)
    {
        mark_clean();
    }

    /**
     * Sets the value and invalidates the nodes computed from it, unless it is unchanged.
     *
     * @param[in] value The new value.
     * @return Whether the value changed.
     */
    bool set(const T& value) noexcept MRI_NONBLOCKING
    {
        if (value == m_value) {
            return false;
        }
        m_value = value;
        invalidate_dependents();
        return true;
    }

    /** @return The value. */
    [[nodiscard]] const T& get() const noexcept MRI_NONBLOCKING
    {
        return m_value;
    }

private:
    T m_value;
};

//=============================================================================================================
/**
 * A value computed from other signals by a function that is noexcept and nonblocking. It is recomputed when it is
 * pulled while dirty, and cached otherwise; every recomputation is counted.
 *
 * @brief A computed node of the signal graph.
 *
 * @since 3.0.0
 */
template<typename T, typename... Inputs>
class ComputedSignal : public SignalNode
{
public:
    using value_type = T;                                                                   ///< The type of the value.
    using Function = T (*)(const typename Inputs::value_type&...) noexcept MRI_NONBLOCKING; ///< Computes the value.

    /**
     * @param[in] counter   Counts the recomputations.
     * @param[in] function  Computes the value from the values of @p inputs.
     * @param[in] inputs    The signals the value depends on.
     */
    ComputedSignal(RecomputeCounter& counter, Function function, Inputs&... inputs) noexcept
    : m_counter(counter)
    , m_function(function)
    , m_inputs(inputs...)
    {
        (inputs.add_dependent(*this), ...);
    }

    /** @return The value, recomputed first when it is stale. */
    [[nodiscard]] const T& get() noexcept MRI_NONBLOCKING
    {
        if (is_dirty()) {
            m_value = std::apply([this](Inputs&... sources) noexcept MRI_NONBLOCKING { return m_function(sources.get()...); }, m_inputs);
            mark_clean();
            m_counter.count();
        }
        return m_value;
    }

private:
    RecomputeCounter& m_counter;
    Function m_function;
    std::tuple<Inputs&...> m_inputs;
    T m_value{};
};

} // namespace reactive

//=============================================================================================================
// DEFINE NAMESPACE solver
//=============================================================================================================

/** Gradient lobes on the raster within amplitude and slew-rate limits. */
namespace solver
{

//=============================================================================================================
/**
 * @brief The limits of the gradient system and its raster.
 *
 * @since 3.0.0
 */
struct GradientLimits
{
    units::GradientAmplitude max_amplitude; ///< Largest amplitude per physical axis.
    units::SlewRate max_slew;               ///< Largest slew rate per physical axis.
    units::Time raster;                     ///< Gradient raster time; every corner of a lobe lies on it.

    /** Limits are equal when all their values are. */
    bool operator==(const GradientLimits&) const = default;
};

//=============================================================================================================
/**
 * A trapezoidal gradient lobe; its corners lie on the raster (all durations in raster ticks), so the waveform is
 * linear within every tick.
 *
 * @brief A trapezoidal gradient lobe.
 *
 * @since 3.0.0
 */
struct Trapezoid
{
    units::GradientAmplitude amplitude; ///< Flat-top amplitude, signed.
    std::int32_t ramp_up = 0;           ///< Ticks of the rising ramp.
    std::int32_t flat = 0;              ///< Ticks of the flat top.
    std::int32_t ramp_down = 0;         ///< Ticks of the falling ramp.

    /** @return The ticks of the whole lobe. */
    [[nodiscard]] constexpr std::int32_t duration() const noexcept MRI_NONBLOCKING
    {
        return ramp_up + flat + ramp_down;
    }

    /**
     * @param[in] t     Time since the start of the lobe, in ticks (fractional).
     * @return The amplitude at @p t in T/m.
     */
    [[nodiscard]] double value_at(double t) const noexcept MRI_NONBLOCKING
    {
        const double total = duration();
        if (t <= 0.0 || t >= total) {
            return 0.0;
        }
        if (t < ramp_up) {
            return amplitude.si() * t / ramp_up;
        }
        if (t <= ramp_up + flat) {
            return amplitude.si();
        }
        return amplitude.si() * (total - t) / ramp_down;
    }
};

//=============================================================================================================
/**
 * @brief A lobe and whether it satisfies the limits.
 *
 * @since 3.0.0
 */
struct TrapezoidFit
{
    Trapezoid shape;      ///< The lobe; zero when infeasible.
    bool feasible = true; ///< Whether the lobe satisfies the limits.
};

/** @return The ticks @p duration needs on @p raster, rounded up. */
inline std::int32_t ticks_for(units::Time duration, units::Time raster) noexcept MRI_NONBLOCKING
{
    return static_cast<std::int32_t>(std::ceil((duration / raster).si() - 1e-9));
}

/**
 * Fits a symmetric lobe of @p area into exactly @p duration ticks with the lowest amplitude the slew rate allows:
 * the shortest ramps that keep the slew rate, the rest flat. Stretching a lobe into a longer window lowers its
 * amplitude and slew rate; compressing it raises them until a limit is hit.
 *
 * @param[in] area      The area of the lobe.
 * @param[in] duration  The ticks the lobe has.
 * @param[in] limits    The limits to keep.
 * @return The lobe, infeasible when no lobe of @p area fits into @p duration.
 */
inline TrapezoidFit fit_trapezoid(units::GradientMoment area, std::int32_t duration, const GradientLimits& limits) noexcept MRI_NONBLOCKING
{
    const double magnitude = std::abs(area.si());
    if (magnitude == 0.0) {
        return {Trapezoid{}, true};
    }
    const double dt = limits.raster.si();
    constexpr double tolerance = 1.0 + 1e-12;
    for (std::int32_t ramp = 1; 2 * ramp <= duration; ++ramp) {
        const std::int32_t flat = duration - 2 * ramp;
        const double amplitude = magnitude / ((ramp + flat) * dt);
        if (amplitude / (ramp * dt) <= limits.max_slew.si() * tolerance) {
            // The lowest amplitude: longer ramps would shorten the flat top and raise it.
            if (amplitude > limits.max_amplitude.si() * tolerance) {
                break;
            }
            return {Trapezoid{units::GradientAmplitude(std::copysign(amplitude, area.si())), ramp, flat, ramp}, true};
        }
    }
    return {Trapezoid{}, false};
}

/**
 * @param[in] area      The area of the lobe.
 * @param[in] limits    The limits to keep.
 * @return The shortest lobe of @p area on the raster.
 */
inline TrapezoidFit shortest_trapezoid(units::GradientMoment area, const GradientLimits& limits) noexcept MRI_NONBLOCKING
{
    constexpr std::int32_t longest = 1 << 16;
    for (std::int32_t duration = 0; duration <= longest; ++duration) {
        const TrapezoidFit fit = fit_trapezoid(area, duration, limits);
        if (fit.feasible) {
            return fit;
        }
    }
    return {Trapezoid{}, false};
}

/**
 * @param[in] amplitude     The flat-top amplitude.
 * @param[in] flat          The ticks of the flat top.
 * @param[in] limits        The limits to keep.
 * @return A lobe with the given flat top and the shortest ramps the slew rate allows.
 */
inline TrapezoidFit plateau_trapezoid(units::GradientAmplitude amplitude, std::int32_t flat, const GradientLimits& limits) noexcept MRI_NONBLOCKING
{
    const units::GradientAmplitude magnitude(std::abs(amplitude.si()));
    const std::int32_t ramp = ticks_for(magnitude / limits.max_slew, limits.raster);
    return {Trapezoid{amplitude, ramp, flat, ramp}, magnitude <= limits.max_amplitude * (1.0 + 1e-12)};
}

/**
 * Limits for lobes that play on all three logical axes at once while the axes are rotated: a physical axis then
 * carries a sum of logical lobes, at most the largest row sum of |R| times the logical amplitude.
 *
 * @param[in] limits    The limits of every physical axis.
 * @param[in] rotation  The rotation of the logical axes.
 * @return The limits for each logical axis.
 */
inline GradientLimits derate_for_rotation(const GradientLimits& limits, const units::Rotation& rotation) noexcept MRI_NONBLOCKING
{
    double factor = 1.0;
    for (std::size_t row = 0; row < 3; ++row) {
        factor = std::max(factor, std::abs(rotation.m[3 * row]) + std::abs(rotation.m[3 * row + 1]) + std::abs(rotation.m[3 * row + 2]));
    }
    return {limits.max_amplitude / factor, limits.max_slew / factor, limits.raster};
}

} // namespace solver

//=============================================================================================================
// DEFINE NAMESPACE seq
//=============================================================================================================

/** The spoiled gradient echo sequence: its protocol, its signal graph, the hardware blocks it emits. */
namespace seq
{

using namespace units::literals;

inline constexpr std::int32_t matrix_size = 24;                      ///< Readout samples and phase-encode lines.
inline constexpr std::int32_t tr_count = matrix_size;                ///< One phase-encode line per TR.
inline constexpr std::size_t max_adc_samples = 32;                   ///< Capacity of an ADC packet.
inline constexpr std::uint64_t acq_first_in_slice = 1ULL << (7 - 1); ///< ISMRMRD ACQ_FIRST_IN_SLICE.
inline constexpr std::uint64_t acq_last_in_slice = 1ULL << (8 - 1);  ///< ISMRMRD ACQ_LAST_IN_SLICE.

//=============================================================================================================
/**
 * @brief The protocol of a 2D spoiled gradient echo (FLASH) scan.
 *
 * @since 3.0.0
 */
struct Protocol
{
    std::int32_t matrix = matrix_size; ///< Readout samples and phase-encode lines.
    units::Length fov;                 ///< Field of view, square.
    units::Length slice_thickness;     ///< Thickness of the excited slice.
    units::Time repetition_time;       ///< TR.
    solver::GradientLimits limits;     ///< Limits of the gradient system and raster time.
    units::MagneticField max_b1;       ///< Peak RF amplitude the transmitter delivers.
    units::Angle base_flip;            ///< Flip angle without EEG trigger.
    units::Angle boosted_flip;         ///< Flip angle while the EEG trigger is active.
    double rf_time_bandwidth = 4.0;    ///< Time-bandwidth product of the windowed sinc pulse.
    double rf_shape_mean = 0.0;        ///< Mean of the pulse shape over its duration (1 for a hard pulse).
    double spoiler_cycles = 4.0;       ///< Phase cycles the spoiler winds across the slice.
    units::Angle rf_spoil_increment;   ///< Quadratic RF spoiling increment.

    /** Protocols are equal when all their values are. */
    bool operator==(const Protocol&) const = default;
};

/**
 * @param[in] u     Time within the pulse, 0 to 1.
 * @param[in] tbw   The time-bandwidth product.
 * @return The Hann-windowed sinc envelope of the RF pulse at @p u, 1 at the centre.
 */
inline double rf_shape(double u, double tbw) noexcept MRI_NONBLOCKING
{
    const double x = tbw * (u - 0.5);
    const double sinc = std::abs(x) < 1e-12 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
    return sinc * (0.5 + 0.5 * std::cos(2.0 * std::numbers::pi * (u - 0.5)));
}

/** @return The protocol of the example: 24 TRs of 10 ms, 220 mm, 40 mT/m, 150 T/m/s, 10 us raster. */
inline Protocol flash_protocol()
{
    Protocol protocol;
    protocol.fov = 220.0_mm;
    protocol.slice_thickness = 5.0_mm;
    protocol.repetition_time = 10.0_ms;
    protocol.limits = {40.0_mT_per_m, 150.0_T_per_m_per_s, 10.0_us};
    protocol.max_b1 = 15.0_uT;
    protocol.base_flip = 15.0_deg;
    protocol.boosted_flip = 30.0_deg;
    protocol.rf_spoil_increment = 117.0_deg;
    constexpr int points = 4096;
    double sum = 0.0;
    for (int i = 0; i < points; ++i) {
        sum += rf_shape((i + 0.5) / points, protocol.rf_time_bandwidth);
    }
    protocol.rf_shape_mean = sum / points;
    return protocol;
}

//=============================================================================================================
/**
 * @brief The RF pulse the solver chose for a flip angle.
 *
 * @since 3.0.0
 */
struct RFPulse
{
    units::Angle flip;                     ///< Flip angle at the slice centre.
    std::int32_t ticks = 0;                ///< Duration, an even number of ticks so that the centre lies on the raster.
    units::MagneticField peak_b1;          ///< Peak RF amplitude.
    units::GradientAmplitude slice_select; ///< Slice-select amplitude during the pulse.
    bool b1_limited = false;               ///< Whether the peak RF amplitude, not the gradient, set the duration.
};

//=============================================================================================================
/**
 * @brief The readout lobe and the k-space step of one sample.
 *
 * @since 3.0.0
 */
struct Readout
{
    solver::Trapezoid gradient; ///< Readout lobe; its flat top holds one sample per tick.
    units::SpatialFrequency dk; ///< k-space step, 1/FOV.
    bool feasible = true;       ///< Whether the readout amplitude is within the limits.
};

//=============================================================================================================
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
    std::int32_t ticks = 0;              ///< Length of the window.
    solver::Trapezoid slice_rephaser;    ///< Refocuses the slice-select gradient.
    solver::Trapezoid readout_prephaser; ///< Moves k to the first readout sample.
    bool feasible = true;                ///< Whether all lobes fit.
};

//=============================================================================================================
/**
 * @brief The event times of one TR, in ticks from its start, and the echo time.
 *
 * @since 3.0.0
 */
struct Timing
{
    std::int32_t rf_start = 0;       ///< RF pulse, on the flat top of the slice selection.
    std::int32_t prephase_start = 0; ///< Prephasing window.
    std::int32_t readout_start = 0;  ///< Rising ramp of the readout.
    std::int32_t adc_start = 0;      ///< First ADC sample.
    std::int32_t spoiler_start = 0;  ///< Spoiler on the slice axis.
    std::int32_t minimum_tr = 0;     ///< End of the spoiler.
    std::int32_t tr = 0;             ///< The TR of the protocol.
    units::Time te_min;              ///< The shortest echo time; the echo time is set to it (TE == minimal).
    bool feasible = true;            ///< Whether all lobes fit and the TR is long enough.
};

//=============================================================================================================
/**
 * @brief Start and step of the k-space position of the readout samples (1/m, logical frame).
 *
 * @since 3.0.0
 */
struct KSpaceLine
{
    std::array<double, 3> k_start{}; ///< k of the first sample (read, phase, slice).
    std::array<double, 3> k_step{};  ///< k step from sample to sample.
};

/** @return The pulse for @p flip: as short as the peak RF amplitude and the slice-select gradient allow. */
inline RFPulse solve_rf_pulse(const units::Angle& flip, const Protocol& protocol) noexcept MRI_NONBLOCKING
{
    const units::Time raster = protocol.limits.raster;
    const double turns = (flip / units::full_turn).si();
    // flip = 2 pi gamma_bar B1_peak mean(shape) T, and the slice bandwidth TBW / T = gamma_bar G thickness
    const units::Time b1_time = turns / (units::proton_gamma_bar * protocol.max_b1 * protocol.rf_shape_mean);
    const units::Time gradient_time = protocol.rf_time_bandwidth / (units::proton_gamma_bar * protocol.limits.max_amplitude * protocol.slice_thickness);
    std::int32_t ticks = std::max(solver::ticks_for(b1_time, raster), solver::ticks_for(gradient_time, raster));
    ticks += ticks % 2;
    const units::Time duration = raster * static_cast<double>(ticks);
    RFPulse pulse;
    pulse.flip = flip;
    pulse.ticks = ticks;
    pulse.peak_b1 = turns / (units::proton_gamma_bar * duration * protocol.rf_shape_mean);
    pulse.slice_select = protocol.rf_time_bandwidth / (units::proton_gamma_bar * duration * protocol.slice_thickness);
    pulse.b1_limited = b1_time > gradient_time;
    return pulse;
}

/** @return The slice-select lobe, its flat top as long as the pulse; it plays alone, so the limits are nominal. */
inline solver::Trapezoid solve_slice_select(const RFPulse& rf, const Protocol& protocol) noexcept MRI_NONBLOCKING
{
    return solver::plateau_trapezoid(rf.slice_select, rf.ticks, protocol.limits).shape;
}

/** @return The limits of the prephasing window, where the rotated logical axes play at once. */
inline solver::GradientLimits solve_concurrent_limits(const Protocol& protocol, const units::Rotation& rotation) noexcept MRI_NONBLOCKING
{
    return solver::derate_for_rotation(protocol.limits, rotation);
}

/** @return The readout: one sample per tick, so that the k step per tick is 1/FOV. */
inline Readout solve_readout(const Protocol& protocol) noexcept MRI_NONBLOCKING
{
    const units::SpatialFrequency dk = 1.0 / protocol.fov;
    const units::GradientAmplitude amplitude = dk / (units::proton_gamma_bar * protocol.limits.raster);
    const solver::TrapezoidFit fit = solver::plateau_trapezoid(amplitude, protocol.matrix, protocol.limits);
    return {fit.shape, dk, fit.feasible};
}

/** @return The prephasing window: as long as its longest lobe needs, the others stretched into it. */
inline PrephaseWindow solve_prephase(const RFPulse& rf,
                                     const solver::Trapezoid& slice_select,
                                     const Readout& readout,
                                     const solver::GradientLimits& concurrent,
                                     const Protocol& protocol) noexcept MRI_NONBLOCKING
{
    const units::Time raster = protocol.limits.raster;
    // The slice selection after the pulse centre and its falling ramp, refocused
    const units::GradientMoment rephaser_area = -(slice_select.amplitude * (raster * (0.5 * rf.ticks + 0.5 * slice_select.ramp_down)));
    // k at the first sample is -N/2 dk once the rising ramp of the readout has added its area
    const units::GradientMoment half_line = readout.dk * (0.5 * protocol.matrix) / units::proton_gamma_bar;
    const units::GradientMoment prephaser_area = -half_line - readout.gradient.amplitude * (raster * (0.5 * readout.gradient.ramp_up));
    std::int32_t ticks = 0;
    bool feasible = true;
    for (const units::GradientMoment area : std::array{rephaser_area, prephaser_area, half_line}) {
        const solver::TrapezoidFit fit = solver::shortest_trapezoid(area, concurrent);
        feasible = feasible && fit.feasible;
        ticks = std::max(ticks, fit.shape.duration());
    }
    const solver::TrapezoidFit rephaser = solver::fit_trapezoid(rephaser_area, ticks, concurrent);
    const solver::TrapezoidFit prephaser = solver::fit_trapezoid(prephaser_area, ticks, concurrent);
    return {ticks, rephaser.shape, prephaser.shape, feasible && rephaser.feasible && prephaser.feasible};
}

/** @return The phase-encoding lobe of @p line, stretched into the prephasing window. */
inline solver::TrapezoidFit solve_phase_encode(const std::int32_t& line,
                                               const PrephaseWindow& prephase,
                                               const solver::GradientLimits& concurrent,
                                               const Protocol& protocol) noexcept MRI_NONBLOCKING
{
    const units::SpatialFrequency ky = (1.0 / protocol.fov) * (static_cast<double>(line) - 0.5 * protocol.matrix);
    return solver::fit_trapezoid(ky / units::proton_gamma_bar, prephase.ticks, concurrent);
}

/** @return The spoiler: the shortest lobe that winds the given cycles across the slice. */
inline solver::TrapezoidFit solve_spoiler(const Protocol& protocol) noexcept MRI_NONBLOCKING
{
    return solver::shortest_trapezoid(protocol.spoiler_cycles / (units::proton_gamma_bar * protocol.slice_thickness), protocol.limits);
}

/** @return The event times of a TR, back to back, and the shortest echo time they give. */
inline Timing solve_timing(const RFPulse& rf,
                           const solver::Trapezoid& slice_select,
                           const PrephaseWindow& prephase,
                           const Readout& readout,
                           const solver::TrapezoidFit& spoiler,
                           const Protocol& protocol) noexcept MRI_NONBLOCKING
{
    Timing timing;
    timing.rf_start = slice_select.ramp_up;
    timing.prephase_start = slice_select.duration();
    timing.readout_start = timing.prephase_start + prephase.ticks;
    timing.adc_start = timing.readout_start + readout.gradient.ramp_up;
    timing.spoiler_start = timing.readout_start + readout.gradient.duration();
    timing.minimum_tr = timing.spoiler_start + spoiler.shape.duration();
    timing.tr = solver::ticks_for(protocol.repetition_time, protocol.limits.raster);
    const std::int32_t rf_centre = timing.rf_start + rf.ticks / 2;
    const std::int32_t echo = timing.adc_start + protocol.matrix / 2;
    timing.te_min = protocol.limits.raster * static_cast<double>(echo - rf_centre);
    timing.feasible = prephase.feasible && readout.feasible && spoiler.feasible && timing.minimum_tr <= timing.tr;
    return timing;
}

/** @return The flip angle: boosted while the EEG trigger is active. */
inline units::Angle solve_flip(const bool& eeg_trigger_active, const Protocol& protocol) noexcept MRI_NONBLOCKING
{
    return eeg_trigger_active ? protocol.boosted_flip : protocol.base_flip;
}

/** @return The RF and receiver phase of TR @p tr: quadratic RF spoiling. */
inline units::Angle solve_rf_phase(const std::int32_t& tr, const Protocol& protocol) noexcept MRI_NONBLOCKING
{
    const double n = tr;
    return units::Angle(std::fmod(protocol.rf_spoil_increment.si() * 0.5 * n * (n + 1.0), units::full_turn.si()));
}

/** @return The k-space positions of the samples of @p line: a Cartesian line, k = 0 at sample N/2. */
inline KSpaceLine solve_kspace_line(const std::int32_t& line, const Readout& readout, const Protocol& protocol) noexcept MRI_NONBLOCKING
{
    const double dk = readout.dk.si();
    return {{-0.5 * protocol.matrix * dk, (static_cast<double>(line) - 0.5 * protocol.matrix) * dk, 0.0}, {dk, 0.0, 0.0}};
}

/** Logical gradient axes. */
enum class GradientAxis : std::uint8_t
{
    Read,
    Phase,
    Slice
};

//=============================================================================================================
/**
 * @brief A windowed-sinc RF pulse.
 *
 * @since 3.0.0
 */
struct RFEvent
{
    std::int32_t start = 0;      ///< First tick.
    std::int32_t duration = 0;   ///< Ticks.
    units::Angle flip;           ///< Flip angle at the slice centre.
    units::Angle phase;          ///< RF phase.
    double time_bandwidth = 0.0; ///< Time-bandwidth product of the envelope.
};

//=============================================================================================================
/**
 * @brief A trapezoid on a logical axis.
 *
 * @since 3.0.0
 */
struct GradientEvent
{
    GradientAxis axis = GradientAxis::Read; ///< Logical axis.
    std::int32_t start = 0;                 ///< First tick.
    solver::Trapezoid shape;                ///< The lobe.
};

//=============================================================================================================
/**
 * @brief An ADC window, one sample per dwell.
 *
 * @since 3.0.0
 */
struct ADCEvent
{
    std::int32_t start = 0;   ///< Tick of the first sample.
    std::int32_t samples = 0; ///< Number of samples.
    std::int32_t dwell = 1;   ///< Ticks per sample.
    units::Angle phase;       ///< Receiver phase, following the RF phase.
};

//=============================================================================================================
/**
 * The self-describing trajectory of an ADC window, with the fields of an ISMRMRD AcquisitionHeader where it has
 * them; the k-space position of sample s is k_start + s k_step.
 *
 * @brief Trajectory header of a k-space line.
 *
 * @since 3.0.0
 */
struct TrajectoryHeader
{
    std::uint32_t scan_counter = 0;         ///< ISMRMRD scan_counter: the TR.
    std::uint16_t kspace_encode_step_1 = 0; ///< ISMRMRD idx.kspace_encode_step_1: the phase-encode line.
    std::uint16_t number_of_samples = 0;    ///< ISMRMRD number_of_samples.
    float sample_time_us = 0.0F;            ///< ISMRMRD sample_time_us: the dwell time.
    std::uint64_t flags = 0;                ///< ISMRMRD flags (first and last line of the slice).
    std::array<float, 3> read_dir{};        ///< ISMRMRD read_dir: physical direction of the readout.
    std::array<float, 3> phase_dir{};       ///< ISMRMRD phase_dir.
    std::array<float, 3> slice_dir{};       ///< ISMRMRD slice_dir.
    std::array<double, 3> k_start{};        ///< k of the first sample, 1/m, logical frame (read, phase, slice).
    std::array<double, 3> k_step{};         ///< k step per sample, 1/m, logical frame.
    float echo_time_us = 0.0F;              ///< Echo time.
    float flip_deg = 0.0F;                  ///< Flip angle.
};

//=============================================================================================================
/**
 * @brief Everything the scanner plays in one TR.
 *
 * @since 3.0.0
 */
struct HardwareBlock
{
    std::int32_t tr_index = 0;                ///< The TR, from 0.
    units::Time raster;                       ///< Tick length.
    std::int32_t duration = 0;                ///< Ticks of the TR.
    RFEvent rf;                               ///< The excitation.
    std::array<GradientEvent, 8> gradients{}; ///< The lobes, logical axes.
    std::size_t gradient_count = 0;           ///< Lobes in use.
    ADCEvent adc;                             ///< The readout window.
    units::Rotation rotation;                 ///< Logical to physical gradient axes (prospective correction).
    TrajectoryHeader trajectory;              ///< The trajectory of the ADC window.
    std::int64_t dispatch_ns = 0;             ///< When the engine handed the block on.
};

//=============================================================================================================
/**
 * @brief Feedback of the acquisition client to the sequence engine, one per processed TR.
 *
 * @since 3.0.0
 */
struct SequenceFeedback
{
    std::int32_t processed_tr = -1;  ///< The client has processed this TR; the engine may prepare the next.
    bool motion_correction = false;  ///< Whether the engine follows @c pose.
    units::Pose pose;                ///< The head pose the tracker reports.
    bool eeg_trigger_active = false; ///< Whether the EEG trigger has fired.
    std::int64_t sent_ns = 0;        ///< When the client sent it.
};

//=============================================================================================================
/**
 * @brief What the engine did in one TR.
 *
 * @since 3.0.0
 */
struct DispatchTelemetry
{
    std::int32_t tr = 0;              ///< The TR, from 0.
    std::int32_t ky = 0;              ///< Phase-encode index, -N/2 to N/2 - 1.
    double te_min_us = 0.0;           ///< Resolved shortest echo time, which is the echo time.
    double minimum_tr_us = 0.0;       ///< Shortest TR of the resolved events.
    double rf_us = 0.0;               ///< RF duration.
    bool b1_limited = false;          ///< Whether the RF amplitude, not the gradient, set the RF duration.
    double flip_deg = 0.0;            ///< Flip angle.
    double peak_gradient = 0.0;       ///< Largest physical-axis amplitude, T/m.
    double peak_slew = 0.0;           ///< Largest physical-axis slew rate, T/m/s.
    std::uint32_t recomputed = 0;     ///< Computed signals recomputed for this TR.
    bool pose_changed = false;        ///< Whether a new pose rotated the gradient axes before this TR.
    bool trigger_changed = false;     ///< Whether the EEG trigger changed before this TR.
    double yaw_deg = 0.0;             ///< Yaw of the gradient axes.
    double feedback_latency_us = 0.0; ///< From the client sending the feedback to the engine applying it.
    bool feasible = true;             ///< Whether the solver found a valid timing.
};

/**
 * @param[in] block             A hardware block.
 * @param[out] peak_gradient    The largest amplitude on any physical axis, T/m.
 * @param[out] peak_slew        The largest slew rate on any physical axis, T/m/s.
 */
inline void measure_gradient_peaks(const HardwareBlock& block, double& peak_gradient, double& peak_slew) noexcept MRI_NONBLOCKING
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
/**
 * The sequence as a graph of signals. Inputs: the protocol, the EEG trigger, the rotation of the gradient axes
 * (prospective motion correction), the phase-encode line and the TR. Every other parameter is a computed signal;
 * a change of an input recomputes only the parameters downstream of it when the next TR pulls them:
 *
 *     trigger -> flip -> RF pulse -> slice select -> prephase window -> phase encode, timing
 *     rotation -> concurrent limits -> prephase window -> phase encode, timing
 *     line -> phase encode, k-space line;  TR -> RF phase
 *
 * dispatch() writes the hardware block in place into its slot of the ring; it neither allocates nor locks.
 *
 * @brief The reactive FLASH sequence engine.
 *
 * @since 3.0.0
 */
class SequenceEngine
{
public:
    /** @param[in] protocol The protocol of the scan. */
    explicit SequenceEngine(const Protocol& protocol)
    : m_protocol(protocol)
    , m_eegTrigger(false)
    , m_rotation(units::Rotation{})
    , m_line(0)
    , m_tr(0)
    , m_flip(m_counter, &solve_flip, m_eegTrigger, m_protocol)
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

    /**
     * Applies the feedback of the client to the inputs; unchanged values invalidate nothing.
     *
     * @param[in] feedback      The feedback.
     * @param[in] latency_us    From sending to applying, for the telemetry.
     */
    void apply(const SequenceFeedback& feedback, double latency_us) noexcept MRI_NONBLOCKING
    {
        if (feedback.motion_correction) {
            m_poseChanged = m_rotation.set(units::rotation_from_pose(feedback.pose)) || m_poseChanged;
        }
        m_triggerChanged = m_eegTrigger.set(feedback.eeg_trigger_active) || m_triggerChanged;
        m_feedbackLatencyUs = latency_us;
    }

    /**
     * Resolves the graph for TR @p tr and writes its hardware block.
     *
     * @param[in] tr        The TR, from 0; with sequential ordering also the phase-encode line.
     * @param[out] block    The slot of the ring to write.
     * @return What the engine did.
     */
    DispatchTelemetry dispatch(std::int32_t tr, HardwareBlock& block) noexcept MRI_NONBLOCKING
    {
        m_tr.set(tr);
        m_line.set(tr);
        const Protocol& protocol = m_protocol.get();
        const RFPulse& rf = m_rf.get();
        const solver::Trapezoid& slice_select = m_sliceSelect.get();
        const PrephaseWindow& prephase = m_prephase.get();
        const solver::TrapezoidFit& phase_encode = m_phaseEncode.get();
        const Readout& readout = m_readout.get();
        const solver::TrapezoidFit& spoiler = m_spoiler.get();
        const Timing& timing = m_timing.get();
        const units::Angle rf_phase = m_rfPhase.get();
        const KSpaceLine& line = m_kspaceLine.get();
        const units::Rotation& rotation = m_rotation.get();

        block.tr_index = tr;
        block.raster = protocol.limits.raster;
        block.duration = timing.tr;
        block.rf = {timing.rf_start, rf.ticks, rf.flip, rf_phase, protocol.rf_time_bandwidth};
        block.gradient_count = 0;
        const auto add = [&block](GradientAxis axis, std::int32_t start, const solver::Trapezoid& shape) noexcept MRI_NONBLOCKING {
            block.gradients[block.gradient_count++] = {axis, start, shape};
        };
        add(GradientAxis::Slice, 0, slice_select);
        add(GradientAxis::Slice, timing.prephase_start, prephase.slice_rephaser);
        add(GradientAxis::Read, timing.prephase_start, prephase.readout_prephaser);
        add(GradientAxis::Phase, timing.prephase_start, phase_encode.shape);
        add(GradientAxis::Read, timing.readout_start, readout.gradient);
        add(GradientAxis::Slice, timing.spoiler_start, spoiler.shape);
        block.adc = {timing.adc_start, protocol.matrix, 1, rf_phase};
        block.rotation = rotation;

        TrajectoryHeader& header = block.trajectory;
        header.scan_counter = static_cast<std::uint32_t>(tr);
        header.kspace_encode_step_1 = static_cast<std::uint16_t>(tr);
        header.number_of_samples = static_cast<std::uint16_t>(protocol.matrix);
        header.sample_time_us = static_cast<float>(units::value_in(protocol.limits.raster, 1.0_us));
        header.flags = (tr == 0 ? acq_first_in_slice : 0) | (tr == tr_count - 1 ? acq_last_in_slice : 0);
        for (std::size_t i = 0; i < 3; ++i) {
            header.read_dir[i] = static_cast<float>(rotation.column(0)[i]);
            header.phase_dir[i] = static_cast<float>(rotation.column(1)[i]);
            header.slice_dir[i] = static_cast<float>(rotation.column(2)[i]);
        }
        header.k_start = line.k_start;
        header.k_step = line.k_step;
        header.echo_time_us = static_cast<float>(units::value_in(timing.te_min, 1.0_us));
        header.flip_deg = static_cast<float>(units::value_in(rf.flip, 1.0_deg));

        DispatchTelemetry telemetry;
        telemetry.tr = tr;
        telemetry.ky = tr - protocol.matrix / 2;
        telemetry.te_min_us = units::value_in(timing.te_min, 1.0_us);
        telemetry.minimum_tr_us = units::value_in(protocol.limits.raster * static_cast<double>(timing.minimum_tr), 1.0_us);
        telemetry.rf_us = units::value_in(protocol.limits.raster * static_cast<double>(rf.ticks), 1.0_us);
        telemetry.b1_limited = rf.b1_limited;
        telemetry.flip_deg = units::value_in(rf.flip, 1.0_deg);
        measure_gradient_peaks(block, telemetry.peak_gradient, telemetry.peak_slew);
        telemetry.recomputed = m_counter.take();
        telemetry.pose_changed = m_poseChanged;
        telemetry.trigger_changed = m_triggerChanged;
        telemetry.yaw_deg = std::atan2(rotation.m[3], rotation.m[0]) * 180.0 / std::numbers::pi;
        telemetry.feedback_latency_us = m_feedbackLatencyUs;
        telemetry.feasible = timing.feasible && phase_encode.feasible;
        m_poseChanged = false;
        m_triggerChanged = false;
        return telemetry;
    }

private:
    using ProtocolSignal = reactive::InputSignal<Protocol>;
    using TriggerSignal = reactive::InputSignal<bool>;
    using RotationSignal = reactive::InputSignal<units::Rotation>;
    using IndexSignal = reactive::InputSignal<std::int32_t>;
    using FlipSignal = reactive::ComputedSignal<units::Angle, TriggerSignal, ProtocolSignal>;
    using RFSignal = reactive::ComputedSignal<RFPulse, FlipSignal, ProtocolSignal>;
    using SliceSelectSignal = reactive::ComputedSignal<solver::Trapezoid, RFSignal, ProtocolSignal>;
    using LimitsSignal = reactive::ComputedSignal<solver::GradientLimits, ProtocolSignal, RotationSignal>;
    using ReadoutSignal = reactive::ComputedSignal<Readout, ProtocolSignal>;
    using PrephaseSignal = reactive::ComputedSignal<PrephaseWindow, RFSignal, SliceSelectSignal, ReadoutSignal, LimitsSignal, ProtocolSignal>;
    using PhaseEncodeSignal = reactive::ComputedSignal<solver::TrapezoidFit, IndexSignal, PrephaseSignal, LimitsSignal, ProtocolSignal>;
    using SpoilerSignal = reactive::ComputedSignal<solver::TrapezoidFit, ProtocolSignal>;
    using TimingSignal = reactive::ComputedSignal<Timing, RFSignal, SliceSelectSignal, PrephaseSignal, ReadoutSignal, SpoilerSignal, ProtocolSignal>;
    using PhaseSignal = reactive::ComputedSignal<units::Angle, IndexSignal, ProtocolSignal>;
    using KSpaceLineSignal = reactive::ComputedSignal<KSpaceLine, IndexSignal, ReadoutSignal, ProtocolSignal>;

    reactive::RecomputeCounter m_counter;
    ProtocolSignal m_protocol;
    TriggerSignal m_eegTrigger;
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
    bool m_poseChanged = false;
    bool m_triggerChanged = false;
    double m_feedbackLatencyUs = 0.0;
};

/**
 * The sequencer thread: waits for the client's feedback on the previous TR, applies it and dispatches the next
 * block. A scanner does not wait - it reads the latest feedback at a fixed point before each TR; the simulation runs
 * faster than real time and lets the engine wait so that the result does not depend on the speed of the machine.
 *
 * @param[in] engine        The engine.
 * @param[in] feedback      Feedback from the client.
 * @param[out] blocks       Hardware blocks to the Bloch server.
 * @param[out] log          Telemetry to the main thread.
 * @param[in, out] failed   Set when a neighbour hangs.
 */
inline void run_sequencer(SequenceEngine& engine,
                          rt::SPSCRing<SequenceFeedback, 4>& feedback,
                          rt::SPSCRing<HardwareBlock, 4>& blocks,
                          rt::SPSCRing<DispatchTelemetry, 32>& log,
                          std::atomic<bool>& failed)
{
    for (std::int32_t tr = 0; tr < tr_count; ++tr) {
        if (tr > 0) {
            SequenceFeedback* message = rt::wait_for([&feedback] { return feedback.front(); }, failed);
            if (message == nullptr) {
                return;
            }
            engine.apply(*message, rt::elapsed_us(message->sent_ns, rt::now_ns()));
            feedback.pop();
        }
        HardwareBlock* block = rt::wait_for([&blocks] { return blocks.claim(); }, failed);
        DispatchTelemetry* record = rt::wait_for([&log] { return log.claim(); }, failed);
        if (block == nullptr || record == nullptr) {
            return;
        }
        *record = engine.dispatch(tr, *block);
        block->dispatch_ns = rt::now_ns();
        blocks.publish();
        log.publish();
    }
}

} // namespace seq

//=============================================================================================================
// DEFINE NAMESPACE bloch
//=============================================================================================================

/** The scanner and the subject: a Bloch simulation of isochromats that plays the hardware blocks. */
namespace bloch
{

using namespace units::literals;

/** Tissues of the phantom. */
enum class Tissue : std::uint8_t
{
    None,
    CSF,
    GrayMatter,
    WhiteMatter
};

//=============================================================================================================
/**
 * @brief Relaxation times and proton density of a tissue.
 *
 * @since 3.0.0
 */
struct TissueProperties
{
    std::string_view name;       ///< Name.
    units::Time t1;              ///< Longitudinal relaxation time.
    units::Time t2;              ///< Transverse relaxation time.
    double proton_density = 0.0; ///< Proton density relative to water.
};

/** Approximate 3 T values (Stanisz et al. 2005, Wansapura et al. 1999); CSF as in common simulation phantoms. */
inline constexpr std::array<TissueProperties, 4> tissues{{
    {"background", 1.0_s, 1.0_s, 0.0},
    {"CSF", 4000.0_ms, 2000.0_ms, 1.0},
    {"gray matter", 1331.0_ms, 110.0_ms, 0.80},
    {"white matter", 832.0_ms, 80.0_ms, 0.69},
}};

/** @return The properties of @p tissue. */
inline const TissueProperties& properties_of(Tissue tissue) noexcept
{
    return tissues[static_cast<std::size_t>(tissue)];
}

//=============================================================================================================
/**
 * An axial slice of a head, 16 x 16 voxels: a ring of CSF, cortex, white matter, two ventricles of unequal size and
 * a cyst in one hemisphere only, so that a rotation is visible.
 *
 * @brief A digital brain phantom.
 *
 * @since 3.0.0
 */
class DigitalPhantom
{
public:
    static constexpr int size = 16; ///< Voxels per side.

    DigitalPhantom()
    {
        const auto inside = [](double px, double py, double cx, double cy, double rx, double ry) {
            const double u = (px - cx) / rx;
            const double v = (py - cy) / ry;
            return u * u + v * v <= 1.0;
        };
        for (int j = 0; j < size; ++j) {
            for (int i = 0; i < size; ++i) {
                const double x = i - 7.5;
                const double y = j - 7.5;
                const double r = std::hypot(x / 6.9, y / 7.9);
                Tissue tissue = Tissue::None;
                if (r <= 1.0) {
                    tissue = r > 0.86 ? Tissue::CSF : (r > 0.62 ? Tissue::GrayMatter : Tissue::WhiteMatter);
                }
                if (inside(x, y, -1.5, 0.5, 0.9, 2.6) || inside(x, y, 1.3, 1.0, 0.7, 1.7)) {
                    tissue = Tissue::CSF;
                }
                if (inside(x, y, -3.0, -2.2, 0.9, 0.9)) {
                    tissue = Tissue::CSF;
                }
                m_labels[index(i, j)] = tissue;
            }
        }
    }

    /** @return The tissue of voxel (@p i, @p j); i runs along x (left to right), j along y (posterior to anterior). */
    [[nodiscard]] Tissue at(int i, int j) const noexcept
    {
        return m_labels[index(i, j)];
    }

private:
    static constexpr std::size_t voxel_count = static_cast<std::size_t>(size) * static_cast<std::size_t>(size);

    static std::size_t index(int i, int j) noexcept
    {
        return static_cast<std::size_t>(j) * static_cast<std::size_t>(size) + static_cast<std::size_t>(i);
    }

    std::array<Tissue, voxel_count> m_labels{};
};

//=============================================================================================================
/**
 * @brief A k-space line from the scanner: the samples, the header of the block and the gradient monitor.
 *
 * @since 3.0.0
 */
struct ADCPacket
{
    seq::TrajectoryHeader header;                                    ///< The trajectory the block declared.
    std::array<std::complex<float>, seq::max_adc_samples> samples{}; ///< Complex samples, demodulated with the receiver phase.
    std::array<double, 3> monitored_k_start{};                       ///< k of the first sample the gradient monitor measured, 1/m, physical.
    std::array<double, 3> monitored_k_step{};                        ///< k step between the first two samples, measured, physical.
    std::int64_t dispatch_ns = 0;                                    ///< When the engine dispatched the block.
    std::int64_t emitted_ns = 0;                                     ///< When the server emitted the packet.
};

//=============================================================================================================
/**
 * @brief What the Bloch server did in one TR.
 *
 * @since 3.0.0
 */
struct ExecutionTelemetry
{
    std::int32_t tr = 0;          ///< The TR, from 0.
    std::int32_t ticks = 0;       ///< Raster ticks simulated.
    double scanner_ms = 0.0;      ///< Scanner time of the TR.
    std::int32_t samples = 0;     ///< ADC samples emitted.
    double execution_us = 0.0;    ///< Wall time of the simulation of the TR.
    double emit_latency_us = 0.0; ///< From dispatch of the block to emission of the packet.
    bool head_moved = false;      ///< Whether the subject moved before this TR.
};

//=============================================================================================================
/**
 * @brief Gaussian noise from a 64-bit Mersenne twister, identical on every platform.
 *
 * @since 3.0.0
 */
class GaussianNoise
{
public:
    /** @param[in] seed The seed. */
    explicit GaussianNoise(std::uint64_t seed)
    : m_engine(seed)
    {
    }

    /** @return The next standard normal sample (Box-Muller; std::normal_distribution differs between libraries). */
    double next() noexcept MRI_NONBLOCKING
    {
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

private:
    std::mt19937_64 m_engine;
    double m_spare = 0.0;
    bool m_hasSpare = false;
};

//=============================================================================================================
/**
 * Steps the magnetisation of every isochromat through each raster tick of a hardware block: rotation about the
 * effective field of the RF pulse and the gradients, B = (B1 cos phi, B1 sin phi, G . r), then T1 and T2
 * relaxation. Each voxel of the phantom holds five isochromats across the slice, so the slice profile of the
 * windowed-sinc pulse and its refocusing are simulated. Where the gradients are off and neither RF nor ADC is
 * active, the relaxation of the whole stretch is applied at once (exact). During the ADC the transverse
 * magnetisation of all isochromats is summed, demodulated with the receiver phase and given thermal noise; a
 * gradient monitor integrates the physical gradients from the pulse centre and reports the k-space position of the
 * first two samples.
 *
 * Simplifications: no off-resonance, no T2', no B1 inhomogeneity, no eddy currents. A real FLASH spoils with the
 * gradient spoiler (and RF spoiling) by dephasing within each voxel, which a few isochromats per voxel cannot
 * represent; the spoiler is played and simulated, and the transverse magnetisation left at the end of the TR is
 * then set to zero (ideal spoiling).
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
     * @param[in] phantom       The phantom; its voxels lie on the pixels of the central 16 x 16 of the 24 x 24 image.
     * @param[in] protocol      The protocol (field of view, slice thickness, raster).
     * @param[in] noise_sigma   Standard deviation of the noise per real and imaginary part of a sample.
     * @param[in] seed          Seed of the noise.
     */
    BlochSimulator(const DigitalPhantom& phantom, const seq::Protocol& protocol, double noise_sigma, std::uint64_t seed)
    : m_raster(protocol.limits.raster.si())
    , m_noiseSigma(noise_sigma)
    , m_noise(seed)
    {
        const double pixel = protocol.fov.si() / protocol.matrix;
        const int offset = (protocol.matrix - DigitalPhantom::size) / 2;
        const int half = protocol.matrix / 2;
        std::size_t count = 0;
        for (int j = 0; j < DigitalPhantom::size; ++j) {
            for (int i = 0; i < DigitalPhantom::size; ++i) {
                count += phantom.at(i, j) == Tissue::None ? 0 : static_cast<std::size_t>(isochromats_per_voxel);
            }
        }
        for (std::vector<double>* field : {&m_headX, &m_headY, &m_headZ, &m_mx, &m_my, &m_mz, &m_m0, &m_t1, &m_t2, &m_e1, &m_e2}) {
            field->reserve(count);
        }
        for (int j = 0; j < DigitalPhantom::size; ++j) {
            for (int i = 0; i < DigitalPhantom::size; ++i) {
                const Tissue tissue = phantom.at(i, j);
                if (tissue == Tissue::None) {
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
                    m_t1.push_back(property.t1.si());
                    m_t2.push_back(property.t2.si());
                    m_e1.push_back(std::exp(-m_raster / property.t1.si()));
                    m_e2.push_back(std::exp(-m_raster / property.t2.si()));
                }
            }
        }
        m_x = m_headX;
        m_y = m_headY;
        m_z = m_headZ;
    }

    /** @return The number of isochromats. */
    [[nodiscard]] std::size_t isochromat_count() const noexcept
    {
        return m_m0.size();
    }

    /**
     * The subject moves: the physical positions of the isochromats become R r of their head positions.
     *
     * @param[in] rotation  The head rotation.
     */
    void move_head(const units::Rotation& rotation) noexcept MRI_NONBLOCKING
    {
        for (std::size_t n = 0; n < m_m0.size(); ++n) {
            const std::array<double, 3> p = rotation.apply({m_headX[n], m_headY[n], m_headZ[n]});
            m_x[n] = p[0];
            m_y[n] = p[1];
            m_z[n] = p[2];
        }
    }

    /**
     * Plays @p block and writes the ADC packet.
     *
     * @param[in] block     The hardware block.
     * @param[out] packet   The slot of the outgoing ring.
     */
    void execute(const seq::HardwareBlock& block, ADCPacket& packet) noexcept MRI_NONBLOCKING
    {
        const double gamma_dt = 2.0 * std::numbers::pi * units::proton_gamma_bar.si() * m_raster; // rad per T/m * m per tick
        const seq::RFEvent& rf = block.rf;
        const seq::ADCEvent& adc = block.adc;
        // The envelope is calibrated so that the discrete pulse gives the flip angle at the slice centre
        double shape_sum = 0.0;
        for (std::int32_t k = 0; k < rf.duration; ++k) {
            shape_sum += seq::rf_shape((k + 0.5) / rf.duration, rf.time_bandwidth);
        }
        const double nutation_per_shape = shape_sum > 0.0 ? rf.flip.si() / shape_sum : 0.0;
        const double cos_rf = std::cos(rf.phase.si());
        const double sin_rf = std::sin(rf.phase.si());
        const std::complex<double> receiver = std::polar(1.0, -adc.phase.si());
        const std::int32_t rf_centre = rf.start + rf.duration / 2;
        std::array<double, 3> moment{};

        const auto logical_gradient = [&block](std::int32_t at) noexcept MRI_NONBLOCKING {
            std::array<double, 3> sum{};
            for (std::size_t i = 0; i < block.gradient_count; ++i) {
                const seq::GradientEvent& event = block.gradients[i];
                sum[static_cast<std::size_t>(event.axis)] += event.shape.value_at(at + 0.5 - event.start);
            }
            return sum;
        };
        const auto rf_on = [&rf](std::int32_t at) noexcept MRI_NONBLOCKING {
            return at >= rf.start && at < rf.start + rf.duration;
        };
        const auto adc_on = [&adc](std::int32_t at) noexcept MRI_NONBLOCKING {
            return at >= adc.start && at < adc.start + adc.samples * adc.dwell;
        };
        const auto idle = [&](std::int32_t at) noexcept MRI_NONBLOCKING {
            const std::array<double, 3> sum = logical_gradient(at);
            return !rf_on(at) && !adc_on(at) && sum[0] == 0.0 && sum[1] == 0.0 && sum[2] == 0.0;
        };

        packet.header = block.trajectory;
        packet.dispatch_ns = block.dispatch_ns;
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
                packet.samples[static_cast<std::size_t>(sample)] = std::complex<float>(transverse_sum() * receiver + noise);
                for (std::size_t axis = 0; axis < 3; ++axis) {
                    const double k = units::proton_gamma_bar.si() * moment[axis];
                    if (sample == 0) {
                        packet.monitored_k_start[axis] = k;
                    } else if (sample == 1) {
                        packet.monitored_k_step[axis] = k - packet.monitored_k_start[axis];
                    }
                }
            }
            const std::array<double, 3> g = block.rotation.apply(logical_gradient(tick));
            if (rf_on(tick)) {
                const double nutation = nutation_per_shape * seq::rf_shape((tick - rf.start + 0.5) / rf.duration, rf.time_bandwidth);
                rotate_with_rf(nutation * cos_rf, nutation * sin_rf, g, gamma_dt);
            } else {
                precess(g, gamma_dt);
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

private:
    // Free precession: Mxy turns by -gamma G.r dt, so that the signal is the sum of m exp(-i 2 pi k.r)
    void precess(const std::array<double, 3>& g, double gamma_dt) noexcept MRI_NONBLOCKING
    {
        if (g[0] == 0.0 && g[1] == 0.0 && g[2] == 0.0) {
            return;
        }
        for (std::size_t n = 0; n < m_m0.size(); ++n) {
            const double angle = gamma_dt * (g[0] * m_x[n] + g[1] * m_y[n] + g[2] * m_z[n]);
            const double c = std::cos(angle);
            const double s = std::sin(angle);
            const double mx = m_mx[n];
            m_mx[n] = mx * c + m_my[n] * s;
            m_my[n] = m_my[n] * c - mx * s;
        }
    }

    // dM/dt = gamma M x B: rotation by -|w| about w = (B1x, B1y, G.r) in angle per tick (Rodrigues)
    void rotate_with_rf(double wx, double wy, const std::array<double, 3>& g, double gamma_dt) noexcept MRI_NONBLOCKING
    {
        for (std::size_t n = 0; n < m_m0.size(); ++n) {
            const double wz = gamma_dt * (g[0] * m_x[n] + g[1] * m_y[n] + g[2] * m_z[n]);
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

    // T1 and T2 relaxation over a number of ticks
    void relax(std::int32_t ticks) noexcept MRI_NONBLOCKING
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

    // The signal: the sum of the transverse magnetisation
    [[nodiscard]] std::complex<double> transverse_sum() const noexcept MRI_NONBLOCKING
    {
        double re = 0.0;
        double im = 0.0;
        for (std::size_t n = 0; n < m_m0.size(); ++n) {
            re += m_mx[n];
            im += m_my[n];
        }
        return {re, im};
    }

    double m_raster;
    double m_noiseSigma;
    GaussianNoise m_noise;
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

//=============================================================================================================
/**
 * @brief When and how the subject moves.
 *
 * @since 3.0.0
 */
struct HeadMotion
{
    bool enabled = false;   ///< Whether the head moves at all.
    std::int32_t at_tr = 0; ///< The head is in the new pose from the start of this TR on.
    units::Pose pose;       ///< The new pose.
};

/**
 * The Bloch server thread: plays each block on the phantom and emits its k-space line.
 *
 * @param[in, out] simulator    The simulation.
 * @param[in] motion            The motion of the subject.
 * @param[in] blocks            Hardware blocks from the engine.
 * @param[out] packets          ADC packets to the client.
 * @param[out] log              Telemetry to the main thread.
 * @param[in, out] failed       Set when a neighbour hangs.
 */
inline void run_server(BlochSimulator& simulator,
                       const HeadMotion& motion,
                       rt::SPSCRing<seq::HardwareBlock, 4>& blocks,
                       rt::SPSCRing<ADCPacket, 4>& packets,
                       rt::SPSCRing<ExecutionTelemetry, 32>& log,
                       std::atomic<bool>& failed)
{
    for (std::int32_t tr = 0; tr < seq::tr_count; ++tr) {
        seq::HardwareBlock* block = rt::wait_for([&blocks] { return blocks.front(); }, failed);
        ADCPacket* packet = rt::wait_for([&packets] { return packets.claim(); }, failed);
        ExecutionTelemetry* record = rt::wait_for([&log] { return log.claim(); }, failed);
        if (block == nullptr || packet == nullptr || record == nullptr) {
            return;
        }
        const bool moves = motion.enabled && block->tr_index == motion.at_tr;
        if (moves) {
            simulator.move_head(units::rotation_from_pose(motion.pose));
        }
        const std::int64_t start = rt::now_ns();
        simulator.execute(*block, *packet);
        packet->emitted_ns = rt::now_ns();
        *record = {block->tr_index,
                   block->duration,
                   units::value_in(block->raster * static_cast<double>(block->duration), 1.0_ms),
                   block->adc.samples,
                   rt::elapsed_us(start, packet->emitted_ns),
                   rt::elapsed_us(block->dispatch_ns, packet->emitted_ns),
                   moves};
        blocks.pop();
        packets.publish();
        log.publish();
    }
}

} // namespace bloch

//=============================================================================================================
// DEFINE NAMESPACE mnescan
//=============================================================================================================

/** The MNE Scan style acquisition client: a plugin pipeline per k-space line and the closed-loop feedback. */
namespace mnescan
{

using namespace units::literals;

inline constexpr std::int32_t eeg_samples_per_tr = 10; ///< EEG at 1 kHz, 10 ms TR.

//=============================================================================================================
/**
 * @brief What the client did with one k-space line.
 *
 * @since 3.0.0
 */
struct IngestTelemetry
{
    std::int32_t tr = 0;              ///< The TR, from 0.
    double peak_magnitude = 0.0;      ///< Largest |sample| of the line.
    double kspace_energy = 0.0;       ///< Sum of |sample|^2 of all lines so far.
    bool trajectory_ok = false;       ///< Whether declared and monitored trajectory match the expected line.
    double trajectory_error_dk = 0.0; ///< Largest deviation, in k-space steps.
    double latency_us = 0.0;          ///< From dispatch of the block to ingestion of its line.
    bool motion_detected = false;     ///< Whether the tracker reported a new pose.
    double motion_yaw_deg = 0.0;      ///< Yaw of the new pose.
    bool motion_sent = false;         ///< Whether the pose went to the engine (closed loop).
    bool trigger_detected = false;    ///< Whether the EEG trigger fired.
    double trigger_time_ms = 0.0;     ///< When the EEG trigger fired.
};

//=============================================================================================================
/**
 * @brief An EEG sample: a scalp channel and the trigger channel.
 *
 * @since 3.0.0
 */
struct EEGSample
{
    std::int64_t index = 0; ///< Sample index at 1 kHz.
    double cz_uv = 0.0;     ///< Cz, microvolt.
    double stim = 0.0;      ///< Trigger channel.
};

//=============================================================================================================
/**
 * Simulates the multimodal stream next to the scanner: EEG at 1 kHz (alpha rhythm and noise on Cz, a trigger
 * channel) and the head pose of an optical tracker; both follow the same course of events as the subject in the
 * Bloch server.
 *
 * @brief The EEG and head-tracking stream.
 *
 * @since 3.0.0
 */
class EEGTrackingSource
{
public:
    /**
     * @param[in] motion            The motion of the subject.
     * @param[in] trigger           Whether the EEG trigger fires.
     * @param[in] trigger_sample    The EEG sample at which it fires.
     * @param[in] seed              Seed of the EEG noise.
     */
    EEGTrackingSource(const bloch::HeadMotion& motion, bool trigger, std::int64_t trigger_sample, std::uint64_t seed)
    : m_motion(motion)
    , m_trigger(trigger)
    , m_triggerSample(trigger_sample)
    , m_noise(seed)
    {
    }

    /**
     * @param[in] end   One past the last sample to read.
     * @return The EEG samples from the last read up to @p end.
     */
    std::span<const EEGSample> read_eeg(std::int64_t end) noexcept MRI_NONBLOCKING
    {
        std::size_t count = 0;
        while (m_next < end && count < m_chunk.size()) {
            const double t = static_cast<double>(m_next) * 1e-3;
            const bool stim = m_trigger && m_next >= m_triggerSample && m_next < m_triggerSample + 5;
            m_chunk[count++] = {m_next, 20.0 * std::sin(2.0 * std::numbers::pi * 10.0 * t) + 5.0 * m_noise.next(), stim ? 1.0 : 0.0};
            ++m_next;
        }
        return {m_chunk.data(), count};
    }

    /** @return The head pose the tracker reports at the start of TR @p tr. */
    [[nodiscard]] units::Pose pose_at(std::int32_t tr) const noexcept MRI_NONBLOCKING
    {
        return m_motion.enabled && tr >= m_motion.at_tr ? m_motion.pose : units::Pose{};
    }

private:
    bloch::HeadMotion m_motion;
    bool m_trigger;
    std::int64_t m_triggerSample;
    bloch::GaussianNoise m_noise;
    std::int64_t m_next = 0;
    std::array<EEGSample, 64> m_chunk{};
};

//=============================================================================================================
/**
 * @brief Sensor plugin: the peak magnitude of each line and the energy of the k-space so far.
 *
 * @since 3.0.0
 */
class KSpaceSensor
{
public:
    /** Measures @p packet. @param[in] packet The line. @param[in, out] telemetry Its record. */
    void process(const bloch::ADCPacket& packet, IngestTelemetry& telemetry) noexcept MRI_NONBLOCKING
    {
        double peak = 0.0;
        for (std::size_t s = 0; s < packet.header.number_of_samples; ++s) {
            const double magnitude = std::abs(std::complex<double>(packet.samples[s]));
            peak = std::max(peak, magnitude);
            m_energy += magnitude * magnitude;
        }
        telemetry.peak_magnitude = peak;
        telemetry.kspace_energy = m_energy;
    }

private:
    double m_energy = 0.0;
};

//=============================================================================================================
/**
 * Checks every line against the Cartesian grid: the declared trajectory has to be line kspace_encode_step_1, and
 * the gradient monitor's measurement, turned back into the logical frame with the header's directions, has to agree
 * with it to a thousandth of a k-space step. This checks the solver's areas, the rotation of the axes and the
 * transport of the header at once.
 *
 * @brief Real-time processing plugin: trajectory verification.
 *
 * @since 3.0.0
 */
class TrajectoryVerifier
{
public:
    static constexpr double tolerance_dk = 1e-3; ///< Largest deviation, in k-space steps.

    /** @param[in] protocol The protocol. */
    explicit TrajectoryVerifier(const seq::Protocol& protocol)
    : m_dk((1.0 / protocol.fov).si())
    , m_matrix(protocol.matrix)
    {
    }

    /** Verifies @p packet. @param[in] packet The line. @param[in, out] telemetry Its record. */
    void process(const bloch::ADCPacket& packet, IngestTelemetry& telemetry) noexcept MRI_NONBLOCKING
    {
        const seq::TrajectoryHeader& header = packet.header;
        const std::array<double, 3> expected_start{-0.5 * m_matrix * m_dk, (header.kspace_encode_step_1 - 0.5 * m_matrix) * m_dk, 0.0};
        const std::array<double, 3> expected_step{m_dk, 0.0, 0.0};
        const std::array<const std::array<float, 3>*, 3> directions{&header.read_dir, &header.phase_dir, &header.slice_dir};
        double error = 0.0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const std::array<float, 3>& d = *directions[axis];
            const double measured_start = d[0] * packet.monitored_k_start[0] + d[1] * packet.monitored_k_start[1] + d[2] * packet.monitored_k_start[2];
            const double measured_step = d[0] * packet.monitored_k_step[0] + d[1] * packet.monitored_k_step[1] + d[2] * packet.monitored_k_step[2];
            error = std::max({error, std::abs(header.k_start[axis] - expected_start[axis]), std::abs(header.k_step[axis] - expected_step[axis]),
                              std::abs(measured_start - header.k_start[axis]), std::abs(measured_step - header.k_step[axis])});
        }
        telemetry.trajectory_error_dk = error / m_dk;
        telemetry.trajectory_ok = telemetry.trajectory_error_dk < tolerance_dk && header.number_of_samples == m_matrix;
        m_verified += telemetry.trajectory_ok ? 1 : 0;
        m_largestError = std::max(m_largestError, telemetry.trajectory_error_dk);
    }

    /** @return The lines verified so far. */
    [[nodiscard]] std::int32_t verified() const noexcept
    {
        return m_verified;
    }

    /** @return The largest deviation so far, in k-space steps. */
    [[nodiscard]] double largest_error() const noexcept
    {
        return m_largestError;
    }

private:
    double m_dk;
    std::int32_t m_matrix;
    std::int32_t m_verified = 0;
    double m_largestError = 0.0;
};

//=============================================================================================================
/**
 * Reads the EEG and tracking stream up to the end of each TR and prepares the feedback for the next one: the pose
 * of the head (prospective motion correction, unless the loop is open for motion) and whether the EEG trigger has
 * fired (a rising edge on the trigger channel; it stays active).
 *
 * @brief Closed-loop feedback plugin.
 *
 * @since 3.0.0
 */
class ClosedLoopController
{
public:
    /**
     * @param[in] source            The EEG and tracking stream.
     * @param[in] correct_motion    Whether the pose is fed back to the sequence.
     */
    ClosedLoopController(EEGTrackingSource& source, bool correct_motion)
    : m_source(source)
    , m_correctMotion(correct_motion)
    {
    }

    /** Reads the stream up to the end of the TR of @p packet. @param[in] packet The line. @param[in, out] telemetry Its record. */
    void process(const bloch::ADCPacket& packet, IngestTelemetry& telemetry) noexcept MRI_NONBLOCKING
    {
        const auto tr = static_cast<std::int32_t>(packet.header.scan_counter);
        for (const EEGSample& sample : m_source.read_eeg(static_cast<std::int64_t>(tr + 1) * eeg_samples_per_tr)) {
            if (sample.stim > 0.5 && m_lastStim <= 0.5 && !m_triggerActive) {
                m_triggerActive = true;
                telemetry.trigger_detected = true;
                telemetry.trigger_time_ms = static_cast<double>(sample.index);
            }
            m_lastStim = sample.stim;
        }
        const units::Pose pose = m_source.pose_at(tr + 1);
        if (!(pose == m_lastPose)) {
            telemetry.motion_detected = true;
            telemetry.motion_yaw_deg = units::value_in(pose.yaw, 1.0_deg);
            telemetry.motion_sent = m_correctMotion;
            m_lastPose = pose;
        }
        m_pending = {tr, m_correctMotion, pose, m_triggerActive, 0};
    }

    /** @return The feedback for the next TR. */
    [[nodiscard]] const seq::SequenceFeedback& pending() const noexcept
    {
        return m_pending;
    }

private:
    EEGTrackingSource& m_source;
    bool m_correctMotion;
    bool m_triggerActive = false;
    double m_lastStim = 0.0;
    units::Pose m_lastPose;
    seq::SequenceFeedback m_pending;
};

//=============================================================================================================
/**
 * Keeps the k-space and updates the image with each line by a 2D inverse DFT, separable: the line is transformed
 * along the readout and its profile added with the phase of its ky to every image row. After the last line the
 * image is the full inverse DFT; pixel (q, p) lies at x = (p - N/2) FOV/N, y = (q - N/2) FOV/N.
 *
 * @brief Storage and reconstruction plugin.
 *
 * @since 3.0.0
 */
class KSpaceReconstructor
{
public:
    static constexpr std::size_t n = seq::matrix_size; ///< Matrix size.

    KSpaceReconstructor()
    {
        for (std::size_t m = 0; m < n; ++m) {
            for (std::size_t p = 0; p < n; ++p) {
                const double k = static_cast<double>(m) - 0.5 * static_cast<double>(n);
                const double x = static_cast<double>(p) - 0.5 * static_cast<double>(n);
                m_twiddle[m * n + p] = std::polar(1.0, 2.0 * std::numbers::pi * k * x / static_cast<double>(n));
            }
        }
    }

    /** Stores the line of @p packet and adds it to the image. @param[in] packet The line. */
    void process(const bloch::ADCPacket& packet, IngestTelemetry& /*telemetry*/) noexcept MRI_NONBLOCKING
    {
        const std::size_t line = packet.header.kspace_encode_step_1;
        std::array<std::complex<double>, n> profile{};
        for (std::size_t s = 0; s < n; ++s) {
            const std::complex<double> sample(packet.samples[s]);
            m_kspace[line * n + s] = sample;
            for (std::size_t p = 0; p < n; ++p) {
                profile[p] += sample * m_twiddle[s * n + p];
            }
        }
        constexpr double scale = 1.0 / static_cast<double>(n * n);
        for (std::size_t q = 0; q < n; ++q) {
            const std::complex<double> phase = m_twiddle[line * n + q] * scale;
            for (std::size_t p = 0; p < n; ++p) {
                m_image[q * n + p] += profile[p] * phase;
            }
        }
    }

    /** @return The k-space, row ky + N/2, column kx + N/2. */
    [[nodiscard]] const std::array<std::complex<double>, n * n>& kspace() const noexcept
    {
        return m_kspace;
    }

    /** @return The image, row y, column x. */
    [[nodiscard]] const std::array<std::complex<double>, n * n>& image() const noexcept
    {
        return m_image;
    }

private:
    std::array<std::complex<double>, n * n> m_twiddle{};
    std::array<std::complex<double>, n * n> m_kspace{};
    std::array<std::complex<double>, n * n> m_image{};
};

//=============================================================================================================
/**
 * The plugins of an MNE Scan pipeline in order, sensor -> processing -> feedback -> storage and reconstruction;
 * each line passes through all of them. Bound at compile time, so the per-line call has no indirection.
 *
 * @brief A static plugin pipeline.
 *
 * @since 3.0.0
 */
template<typename... Plugins>
class PluginPipeline
{
public:
    /** @param[in] plugins The plugins, in order. */
    explicit PluginPipeline(Plugins&... plugins)
    : m_plugins(plugins...)
    {
    }

    /** Passes @p packet through every plugin. @param[in] packet The line. @param[out] telemetry Its record. */
    void process(const bloch::ADCPacket& packet, IngestTelemetry& telemetry) noexcept MRI_NONBLOCKING
    {
        std::apply([&packet, &telemetry](Plugins&... plugins) noexcept MRI_NONBLOCKING { (plugins.process(packet, telemetry), ...); }, m_plugins);
    }

private:
    std::tuple<Plugins&...> m_plugins;
};

/** The pipeline of the example. */
using ScanPipeline = PluginPipeline<KSpaceSensor, TrajectoryVerifier, ClosedLoopController, KSpaceReconstructor>;

/**
 * The acquisition thread: ingests each line through the pipeline and sends the feedback for the next TR.
 *
 * @param[in, out] pipeline     The plugins.
 * @param[in] controller        The feedback plugin of @p pipeline.
 * @param[in] packets           ADC packets from the Bloch server.
 * @param[out] feedback         Feedback to the engine.
 * @param[out] log              Telemetry to the main thread.
 * @param[in, out] failed       Set when a neighbour hangs.
 */
inline void run_acquisition(ScanPipeline& pipeline,
                            const ClosedLoopController& controller,
                            rt::SPSCRing<bloch::ADCPacket, 4>& packets,
                            rt::SPSCRing<seq::SequenceFeedback, 4>& feedback,
                            rt::SPSCRing<IngestTelemetry, 32>& log,
                            std::atomic<bool>& failed)
{
    for (std::int32_t tr = 0; tr < seq::tr_count; ++tr) {
        bloch::ADCPacket* packet = rt::wait_for([&packets] { return packets.front(); }, failed);
        IngestTelemetry* record = rt::wait_for([&log] { return log.claim(); }, failed);
        seq::SequenceFeedback* message = rt::wait_for([&feedback] { return feedback.claim(); }, failed);
        if (packet == nullptr || record == nullptr || message == nullptr) {
            return;
        }
        const std::int64_t ingested = rt::now_ns();
        *record = IngestTelemetry{};
        record->tr = tr;
        pipeline.process(*packet, *record);
        record->latency_us = rt::elapsed_us(packet->dispatch_ns, ingested);
        packets.pop();
        *message = controller.pending();
        message->sent_ns = rt::now_ns();
        feedback.publish();
        log.publish();
    }
}

} // namespace mnescan

//=============================================================================================================
// DEFINE NAMESPACE gallery
//=============================================================================================================

/** The figure of the example, a PNG written with the standard library only. */
namespace gallery
{

//=============================================================================================================
/**
 * @brief An 8-bit RGB colour.
 *
 * @since 3.0.0
 */
struct RGB
{
    std::uint8_t r = 0; ///< Red.
    std::uint8_t g = 0; ///< Green.
    std::uint8_t b = 0; ///< Blue.
};

//=============================================================================================================
/**
 * @brief A glyph of the 5 x 7 font: one row per byte, the leftmost pixel in bit 4.
 *
 * @since 3.0.0
 */
struct Glyph
{
    char c = ' ';                       ///< The character.
    std::array<std::uint8_t, 7> rows{}; ///< The rows, top to bottom.
};

/** The characters of the figure's labels. */
inline constexpr std::array<Glyph, 46> font{{
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'D', {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
    {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x11, 0x19, 0x15, 0x13, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
    {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}},
    {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
    {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}},
    {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
    {'/', {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10}},
    {'(', {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02}},
    {')', {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08}},
    {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
    {'|', {0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'=', {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00}},
    {',', {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08}},
}};

//=============================================================================================================
/**
 * @brief An RGB image to draw the figure on.
 *
 * @since 3.0.0
 */
class RGBCanvas
{
public:
    /**
     * @param[in] width         Width in pixels.
     * @param[in] height        Height in pixels.
     * @param[in] background    Colour of every pixel.
     */
    RGBCanvas(int width, int height, RGB background)
    : m_width(width)
    , m_height(height)
    , m_pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3)
    {
        fill_rect(0, 0, width, height, background);
    }

    /**
     * Fills a rectangle, clipped to the canvas.
     *
     * @param[in] x, y      Top left.
     * @param[in] w, h      Size.
     * @param[in] color     Colour.
     */
    void fill_rect(int x, int y, int w, int h, RGB color) noexcept
    {
        for (int row = std::max(y, 0); row < std::min(y + h, m_height); ++row) {
            for (int col = std::max(x, 0); col < std::min(x + w, m_width); ++col) {
                const std::size_t at = (static_cast<std::size_t>(row) * static_cast<std::size_t>(m_width) + static_cast<std::size_t>(col)) * 3;
                m_pixels[at] = color.r;
                m_pixels[at + 1] = color.g;
                m_pixels[at + 2] = color.b;
            }
        }
    }

    /**
     * Draws @p text in the 5 x 7 font, upper case.
     *
     * @param[in] x, y      Top left.
     * @param[in] text      The text.
     * @param[in] scale     Pixels per font pixel.
     * @param[in] color     Colour.
     */
    void draw_text(int x, int y, std::string_view text, int scale, RGB color) noexcept
    {
        int left = x;
        for (const char raw : text) {
            const char c = raw >= 'a' && raw <= 'z' ? static_cast<char>(raw - 'a' + 'A') : raw;
            const auto glyph = std::ranges::find(font, c, &Glyph::c);
            if (glyph != font.end()) {
                for (int row = 0; row < 7; ++row) {
                    for (int col = 0; col < 5; ++col) {
                        if (((glyph->rows[static_cast<std::size_t>(row)] >> (4 - col)) & 1U) != 0) {
                            fill_rect(left + col * scale, y + row * scale, scale, scale, color);
                        }
                    }
                }
            }
            left += 6 * scale;
        }
    }

    /** @return The width of @p text at @p scale. @param[in] text The text. @param[in] scale Pixels per font pixel. */
    static int text_width(std::string_view text, int scale) noexcept
    {
        return static_cast<int>(text.size()) * 6 * scale - scale;
    }

    /** @return Width in pixels. */
    [[nodiscard]] int width() const noexcept
    {
        return m_width;
    }

    /** @return Height in pixels. */
    [[nodiscard]] int height() const noexcept
    {
        return m_height;
    }

    /** @return The pixels, RGB, row by row from the top. */
    [[nodiscard]] const std::vector<std::uint8_t>& pixels() const noexcept
    {
        return m_pixels;
    }

private:
    int m_width;
    int m_height;
    std::vector<std::uint8_t> m_pixels;
};

/** The CRC-32 table of PNG. */
inline constexpr std::array<std::uint32_t, 256> crc_table = [] {
    std::array<std::uint32_t, 256> table{};
    for (std::uint32_t n = 0; n < 256; ++n) {
        std::uint32_t c = n;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1U) != 0 ? 0xEDB88320U ^ (c >> 1) : c >> 1;
        }
        table[n] = c;
    }
    return table;
}();

/** @return The CRC-32 of PNG over @p data. */
inline std::uint32_t crc32(std::span<const std::uint8_t> data) noexcept
{
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const std::uint8_t byte : data) {
        crc = crc_table[(crc ^ byte) & 0xFFU] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFU;
}

//=============================================================================================================
/**
 * A DEFLATE stream (RFC 1951) in one block with the fixed Huffman code and back references to the previous byte and
 * the previous pixel, which is enough for figures of flat colours.
 *
 * @brief A minimal DEFLATE encoder.
 *
 * @since 3.0.0
 */
class DeflateEncoder
{
public:
    /** @return @p data compressed. @param[in] data The bytes. */
    std::vector<std::uint8_t> encode(std::span<const std::uint8_t> data)
    {
        m_bytes.clear();
        m_bytes.reserve(data.size() / 8 + 64);
        write_bits(1, 1); // last block
        write_bits(1, 2); // fixed Huffman code
        std::size_t i = 0;
        while (i < data.size()) {
            std::size_t best_length = 0;
            std::size_t best_distance = 0;
            for (const std::size_t distance : {std::size_t{1}, std::size_t{3}}) {
                if (i < distance) {
                    continue;
                }
                std::size_t length = 0;
                while (length < 258 && i + length < data.size() && data[i + length] == data[i + length - distance]) {
                    ++length;
                }
                if (length > best_length) {
                    best_length = length;
                    best_distance = distance;
                }
            }
            if (best_length >= 3) {
                write_match(static_cast<std::uint32_t>(best_length), static_cast<std::uint32_t>(best_distance));
                i += best_length;
            } else {
                write_symbol(data[i]);
                ++i;
            }
        }
        write_symbol(256);
        if (m_count > 0) {
            m_bytes.push_back(static_cast<std::uint8_t>(m_buffer));
        }
        m_buffer = 0;
        m_count = 0;
        return m_bytes;
    }

private:
    void write_bits(std::uint32_t value, int count)
    {
        for (int bit = 0; bit < count; ++bit) {
            m_buffer |= ((value >> bit) & 1U) << m_count;
            if (++m_count == 8) {
                m_bytes.push_back(static_cast<std::uint8_t>(m_buffer));
                m_buffer = 0;
                m_count = 0;
            }
        }
    }

    // Huffman codes go most significant bit first
    void write_code(std::uint32_t code, int length)
    {
        for (int bit = length - 1; bit >= 0; --bit) {
            write_bits((code >> bit) & 1U, 1);
        }
    }

    void write_symbol(std::uint32_t symbol)
    {
        if (symbol < 144) {
            write_code(0x30 + symbol, 8);
        } else if (symbol < 256) {
            write_code(0x190 + symbol - 144, 9);
        } else if (symbol < 280) {
            write_code(symbol - 256, 7);
        } else {
            write_code(0xC0 + symbol - 280, 8);
        }
    }

    void write_match(std::uint32_t length, std::uint32_t distance)
    {
        static constexpr std::array<std::uint32_t, 29> base{3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27,
                                                            31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static constexpr std::array<int, 29> extra{0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        std::size_t code = base.size() - 1;
        while (base[code] > length) {
            --code;
        }
        write_symbol(257 + static_cast<std::uint32_t>(code));
        write_bits(length - base[code], extra[code]);
        write_code(distance - 1, 5); // distances 1 to 4 have the codes 0 to 3 and no extra bits
    }

    std::vector<std::uint8_t> m_bytes;
    std::uint32_t m_buffer = 0;
    int m_count = 0;
};

/**
 * @param[in] canvas    The image.
 * @param[in] caption   The caption, in the Description text chunk the gallery reads.
 * @return The PNG file.
 */
inline std::vector<std::uint8_t> encode_png(const RGBCanvas& canvas, std::string_view caption)
{
    const auto width = static_cast<std::size_t>(canvas.width());
    const auto height = static_cast<std::size_t>(canvas.height());
    const std::vector<std::uint8_t>& pixels = canvas.pixels();
    // Filter "up" on every row but the first: repeated rows become zeros
    std::vector<std::uint8_t> raw;
    raw.reserve(height * (width * 3 + 1));
    for (std::size_t row = 0; row < height; ++row) {
        raw.push_back(row == 0 ? 0 : 2);
        for (std::size_t i = 0; i < width * 3; ++i) {
            const std::uint8_t above = row == 0 ? 0 : pixels[(row - 1) * width * 3 + i];
            raw.push_back(static_cast<std::uint8_t>(pixels[row * width * 3 + i] - above));
        }
    }
    DeflateEncoder deflate;
    const std::vector<std::uint8_t> compressed = deflate.encode(raw);
    std::vector<std::uint8_t> zlib;
    zlib.reserve(compressed.size() + 6);
    zlib.insert(zlib.end(), {0x78, 0x01});
    zlib.insert(zlib.end(), compressed.begin(), compressed.end());
    std::uint32_t a = 1;
    std::uint32_t b = 0;
    for (const std::uint8_t byte : raw) {
        a = (a + byte) % 65521U;
        b = (b + a) % 65521U;
    }
    const std::uint32_t adler = (b << 16) | a;
    for (int shift = 24; shift >= 0; shift -= 8) {
        zlib.push_back(static_cast<std::uint8_t>(adler >> shift));
    }

    std::vector<std::uint8_t> png;
    png.reserve(zlib.size() + caption.size() + 128);
    png.insert(png.end(), {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'});
    const auto chunk = [&png](std::string_view type, std::span<const std::uint8_t> data) {
        const auto length = static_cast<std::uint32_t>(data.size());
        for (int shift = 24; shift >= 0; shift -= 8) {
            png.push_back(static_cast<std::uint8_t>(length >> shift));
        }
        const std::size_t start = png.size();
        for (const char c : type) {
            png.push_back(static_cast<std::uint8_t>(c));
        }
        png.insert(png.end(), data.begin(), data.end());
        const std::uint32_t crc = crc32(std::span<const std::uint8_t>(png).subspan(start));
        for (int shift = 24; shift >= 0; shift -= 8) {
            png.push_back(static_cast<std::uint8_t>(crc >> shift));
        }
    };
    std::vector<std::uint8_t> header;
    header.reserve(13);
    for (const std::size_t value : {width, height}) {
        for (int shift = 24; shift >= 0; shift -= 8) {
            header.push_back(static_cast<std::uint8_t>(value >> shift));
        }
    }
    header.insert(header.end(), {8, 2, 0, 0, 0}); // 8 bits, RGB, deflate, adaptive filters, no interlace
    chunk("IHDR", header);
    std::vector<std::uint8_t> text;
    text.reserve(12 + caption.size());
    for (const char c : std::string_view("Description")) {
        text.push_back(static_cast<std::uint8_t>(c));
    }
    text.push_back(0);
    for (const char c : caption) {
        text.push_back(static_cast<std::uint8_t>(c));
    }
    chunk("tEXt", text);
    chunk("IDAT", zlib);
    chunk("IEND", {});
    return png;
}

//=============================================================================================================
/**
 * Writes figures as captioned PNG files into the directory named by MNE_CPP_FIGURE_DIR, numbered like those of
 * mne::viz::FigureWriter, which this example does not link: it uses the standard library only.
 *
 * @brief Writes the figures of the example.
 *
 * @since 3.0.0
 */
class PNGFigureWriter
{
public:
    /** @return The figure directory, empty when figures are not written. */
    static std::filesystem::path directory()
    {
        const char* dir = std::getenv("MNE_CPP_FIGURE_DIR");
        return dir != nullptr && *dir != '\0' ? std::filesystem::path(dir) : std::filesystem::path();
    }

    /**
     * @param[in] canvas    The figure.
     * @param[in] name      File name stem.
     * @param[in] caption   Caption.
     * @return The file written, empty when figures are not written or writing failed.
     */
    static std::filesystem::path save(const RGBCanvas& canvas, std::string_view name, std::string_view caption)
    {
        const std::filesystem::path dir = directory();
        std::error_code error;
        if (dir.empty() || (std::filesystem::create_directories(dir, error), error)) {
            return {};
        }
        static int count = 0;
        const std::filesystem::path path = dir / std::format("{:02}_{}.png", ++count, name);
        const std::vector<std::uint8_t> png = encode_png(canvas, caption);
        std::ofstream file(path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        return file ? path : std::filesystem::path();
    }
};

} // namespace gallery

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

using namespace units::literals;

constexpr std::int32_t motion_tr = 7;          // TR 8: the head turns
constexpr std::int32_t trigger_tr = 15;        // TR 16: the first TR with the boosted flip angle
constexpr double noise_sigma = 0.1;            // per real and imaginary part of a sample
constexpr std::uint64_t noise_seed = 20261205; // the same noise in every scan: a paired comparison
constexpr std::size_t pixels = static_cast<std::size_t>(seq::matrix_size) * static_cast<std::size_t>(seq::matrix_size);

// A scan of the example: what the subject does and whether the sequence follows
struct Scenario
{
    std::string_view name;
    bool head_moves = false;
    bool eeg_trigger = false;
    bool correct_motion = false;
    bool verbose = false;
};

// The results of a scan
struct ScanResult
{
    std::array<seq::DispatchTelemetry, seq::tr_count> dispatched{};
    std::array<bloch::ExecutionTelemetry, seq::tr_count> executed{};
    std::array<mnescan::IngestTelemetry, seq::tr_count> ingested{};
    std::array<std::complex<double>, pixels> kspace{};
    std::array<std::complex<double>, pixels> image{};
    std::int32_t trajectories_verified = 0;
    double largest_trajectory_error = 0.0;
    bool completed = false;
};

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

void print_dispatch(const seq::DispatchTelemetry& t)
{
    std::string events;
    if (t.pose_changed) {
        events += std::format("  <- pose: axes yaw {:.1f} deg", t.yaw_deg);
    }
    if (t.trigger_changed) {
        events += std::format("  <- EEG trigger: flip {:.0f} deg", t.flip_deg);
    }
    std::println("TR {:2} | seq    ky {:+3}  TE_min {:.2f} ms  RF {:3.0f} us {:10}  flip {:4.1f} deg  G_phys {:4.1f} mT/m  "
                 "slew {:5.1f} T/m/s  recomputed {:2} nodes{}",
                 t.tr + 1, t.ky, t.te_min_us * 1e-3, t.rf_us, t.b1_limited ? "B1-limited" : "G-limited", t.flip_deg, t.peak_gradient * 1e3, t.peak_slew, t.recomputed,
                 events);
}

void print_execution(const bloch::ExecutionTelemetry& t)
{
    std::println("      | bloch  {} ticks = {:.1f} ms of scanner time, simulated in {:5.0f} us, {} samples emitted {:5.0f} us after dispatch{}", t.ticks,
                 t.scanner_ms, t.execution_us, t.samples, t.emit_latency_us, t.head_moved ? "  ** the head turns" : "");
}

void print_ingest(const mnescan::IngestTelemetry& t)
{
    std::string events;
    if (t.motion_detected) {
        events += std::format("  -> tracker: yaw {:.1f} deg, {}", t.motion_yaw_deg, t.motion_sent ? "prospective correction sent" : "not fed back");
    }
    if (t.trigger_detected) {
        events += std::format("  -> EEG trigger at {:.0f} ms: flip boost sent", t.trigger_time_ms);
    }
    std::println("      | scan   |S|max {:6.2f}  k-space energy {:8.1f}  trajectory {} ({:.0e} dk)  latency {:5.0f} us{}", t.peak_magnitude, t.kspace_energy,
                 t.trajectory_ok ? "ok" : "FAILED", t.trajectory_error_dk, t.latency_us, events);
}

// Runs one scan: the three threads and, on this thread, the telemetry log
ScanResult run_scan(const seq::Protocol& protocol, const bloch::DigitalPhantom& phantom, const Scenario& scenario)
{
    const bloch::HeadMotion motion{scenario.head_moves, motion_tr, units::Pose{15.0_deg, 0.0_deg, 0.0_deg, {}}};
    // The trigger fires 3 ms before the end of TR 15, so that the client reports it before TR 16
    const std::int64_t trigger_sample = static_cast<std::int64_t>(trigger_tr) * mnescan::eeg_samples_per_tr - 3;

    seq::SequenceEngine engine(protocol);
    bloch::BlochSimulator simulator(phantom, protocol, noise_sigma, noise_seed);
    mnescan::EEGTrackingSource source(motion, scenario.eeg_trigger, trigger_sample, noise_seed + 1);
    mnescan::KSpaceSensor sensor;
    mnescan::TrajectoryVerifier verifier(protocol);
    mnescan::ClosedLoopController controller(source, scenario.correct_motion);
    mnescan::KSpaceReconstructor reconstructor;
    mnescan::ScanPipeline pipeline(sensor, verifier, controller, reconstructor);

    rt::SPSCRing<seq::HardwareBlock, 4> blocks;
    rt::SPSCRing<bloch::ADCPacket, 4> packets;
    rt::SPSCRing<seq::SequenceFeedback, 4> feedback;
    rt::SPSCRing<seq::DispatchTelemetry, 32> dispatch_log;
    rt::SPSCRing<bloch::ExecutionTelemetry, 32> execution_log;
    rt::SPSCRing<mnescan::IngestTelemetry, 32> ingest_log;
    std::atomic<bool> failed{false};

    ScanResult result;
    {
        const std::jthread sequencer([&] { seq::run_sequencer(engine, feedback, blocks, dispatch_log, failed); });
        const std::jthread server([&] { bloch::run_server(simulator, motion, blocks, packets, execution_log, failed); });
        const std::jthread client([&] { mnescan::run_acquisition(pipeline, controller, packets, feedback, ingest_log, failed); });
        for (std::size_t tr = 0; tr < static_cast<std::size_t>(seq::tr_count); ++tr) {
            seq::DispatchTelemetry* dispatched = rt::wait_for([&dispatch_log] { return dispatch_log.front(); }, failed);
            bloch::ExecutionTelemetry* executed = rt::wait_for([&execution_log] { return execution_log.front(); }, failed);
            mnescan::IngestTelemetry* ingested = rt::wait_for([&ingest_log] { return ingest_log.front(); }, failed);
            if (dispatched == nullptr || executed == nullptr || ingested == nullptr) {
                std::println(stderr, "the pipeline stalled at TR {}", tr + 1);
                return result;
            }
            result.dispatched[tr] = *dispatched;
            result.executed[tr] = *executed;
            result.ingested[tr] = *ingested;
            dispatch_log.pop();
            execution_log.pop();
            ingest_log.pop();
            if (scenario.verbose) {
                print_dispatch(result.dispatched[tr]);
                print_execution(result.executed[tr]);
                print_ingest(result.ingested[tr]);
            }
        }
    }
    result.kspace = reconstructor.kspace();
    result.image = reconstructor.image();
    result.trajectories_verified = verifier.verified();
    result.largest_trajectory_error = verifier.largest_error();
    result.completed = !failed.load();
    return result;
}

// The magnitudes of an image
std::array<double, pixels> magnitude(const std::array<std::complex<double>, pixels>& image)
{
    std::array<double, pixels> m{};
    std::ranges::transform(image, m.begin(), [](const std::complex<double>& v) { return std::abs(v); });
    return m;
}

// The normalised cross-correlation of two images, 1 when they agree up to a scale
double fidelity(const std::array<double, pixels>& a, const std::array<double, pixels>& b)
{
    double mean_a = 0.0;
    double mean_b = 0.0;
    for (std::size_t i = 0; i < pixels; ++i) {
        mean_a += a[i] / static_cast<double>(pixels);
        mean_b += b[i] / static_cast<double>(pixels);
    }
    double ab = 0.0;
    double aa = 0.0;
    double bb = 0.0;
    for (std::size_t i = 0; i < pixels; ++i) {
        ab += (a[i] - mean_a) * (b[i] - mean_b);
        aa += (a[i] - mean_a) * (a[i] - mean_a);
        bb += (b[i] - mean_b) * (b[i] - mean_b);
    }
    return ab / std::sqrt(aa * bb);
}

// The mean of the first to the last value (inclusive)
double mean_over(const std::array<double, seq::tr_count>& values, std::size_t first, std::size_t last)
{
    double sum = 0.0;
    for (std::size_t i = first; i <= last; ++i) {
        sum += values[i];
    }
    return sum / static_cast<double>(last - first + 1);
}

// Draws an N x N image in gray, y up, zoom pixels per value, white at top
void draw_image(gallery::RGBCanvas& canvas, int x0, int y0, int zoom, std::span<const double> values, double top)
{
    const int n = seq::matrix_size;
    for (int q = 0; q < n; ++q) {
        for (int p = 0; p < n; ++p) {
            const double v = std::clamp(values[static_cast<std::size_t>(q) * seq::matrix_size + static_cast<std::size_t>(p)] / top, 0.0, 1.0);
            const auto gray = static_cast<std::uint8_t>(std::lround(255.0 * v));
            canvas.fill_rect(x0 + p * zoom, y0 + (n - 1 - q) * zoom, zoom, zoom, {gray, gray, gray});
        }
    }
}

// Writes the figure of the example when MNE_CPP_FIGURE_DIR is set
void write_figure(const seq::Protocol& protocol,
                  const bloch::DigitalPhantom& phantom,
                  const ScanResult& closed,
                  const ScanResult& open,
                  const std::array<double, seq::tr_count>& ratio,
                  double closed_fidelity,
                  double open_fidelity)
{
    if (gallery::PNGFigureWriter::directory().empty()) {
        return;
    }
    constexpr int zoom = 10;
    constexpr int panel = seq::matrix_size * zoom;
    constexpr int gap = 28;
    constexpr int margin = 24;
    constexpr int top = 56;
    constexpr int bar = 15;
    constexpr int chart_width = seq::tr_count * bar;
    constexpr gallery::RGB ink{30, 30, 30};
    gallery::RGBCanvas canvas(2 * margin + 4 * (panel + gap) + chart_width, top + panel + 52, {255, 255, 255});

    // The phantom: proton density on the pixels of the image
    std::array<double, pixels> density{};
    const int offset = (protocol.matrix - bloch::DigitalPhantom::size) / 2;
    const auto pixels_per_row = static_cast<std::size_t>(protocol.matrix);
    for (int j = 0; j < bloch::DigitalPhantom::size; ++j) {
        for (int i = 0; i < bloch::DigitalPhantom::size; ++i) {
            density[static_cast<std::size_t>(j + offset) * pixels_per_row + static_cast<std::size_t>(i + offset)] = bloch::properties_of(phantom.at(i, j)).proton_density;
        }
    }
    std::array<double, pixels> kspace{};
    std::ranges::transform(closed.kspace, kspace.begin(), [](const std::complex<double>& v) { return std::log10(1.0 + std::abs(v) / noise_sigma); });
    const std::array<double, pixels> open_image = magnitude(open.image);
    const std::array<double, pixels> closed_image = magnitude(closed.image);
    const double brightest = *std::ranges::max_element(closed_image);

    const std::array<std::string_view, 4> titles{"PHANTOM (PD)", "K-SPACE LOG |S|", "NO MOTION CORRECTION", "CLOSED LOOP"};
    const std::array<std::string, 4> notes{"16 X 16 VOXELS", "KY -12..11 = TR 1-24", std::format("FIDELITY {:.3f}", open_fidelity),
                                           std::format("FIDELITY {:.3f}", closed_fidelity)};
    for (std::size_t k = 0; k < titles.size(); ++k) {
        const int left = margin + static_cast<int>(k) * (panel + gap);
        canvas.draw_text(left, 24, titles[k], 2, ink);
        canvas.draw_text(left, top + panel + 14, notes[k], 2, ink);
    }
    draw_image(canvas, margin, top, zoom, density, 1.0);
    draw_image(canvas, margin + panel + gap, top, zoom, kspace, *std::ranges::max_element(kspace));
    draw_image(canvas, margin + 2 * (panel + gap), top, zoom, open_image, brightest);
    draw_image(canvas, margin + 3 * (panel + gap), top, zoom, closed_image, brightest);

    // The ADC peak of every TR relative to the still head without trigger
    const int x0 = margin + 4 * (panel + gap);
    constexpr double ceiling = 2.0;
    canvas.draw_text(x0, 24, "SIGNAL / STILL HEAD", 2, ink);
    canvas.fill_rect(x0, top + panel, chart_width, 1, ink);
    for (std::size_t tr = 0; tr < ratio.size(); ++tr) {
        const int height = static_cast<int>(std::lround(panel * std::clamp(ratio[tr] / ceiling, 0.0, 1.0)));
        const gallery::RGB color = tr < static_cast<std::size_t>(motion_tr) ? gallery::RGB{150, 150, 150}
            : tr < static_cast<std::size_t>(trigger_tr)                     ? gallery::RGB{40, 130, 170}
                                                                            : gallery::RGB{225, 120, 40};
        canvas.fill_rect(x0 + static_cast<int>(tr) * bar + 2, top + panel - height, bar - 4, height, color);
    }
    const int one = top + panel / 2;
    canvas.fill_rect(x0, one, chart_width, 1, ink);
    canvas.draw_text(x0 + 2, one - 18, "1.0", 2, ink);
    canvas.draw_text(x0 + 2, top, "2.0", 2, ink);
    canvas.draw_text(x0 + motion_tr * bar, top + panel + 14, "TR 8", 2, ink);
    canvas.draw_text(x0 + trigger_tr * bar, top + panel + 14, "TR 16", 2, ink);

    gallery::PNGFigureWriter::save(canvas, "closed_loop_mri",
                                   "A 24-TR FLASH scan of a 16 x 16 digital brain phantom, simulated with the Bloch equations. From the left: the "
                                   "phantom's proton density in the 24 x 24 field of view; the k-space magnitude of the closed-loop scan, one "
                                   "phase-encode line per TR; the reconstruction when the head turns by 15 degrees at TR 8 and the sequence does "
                                   "not follow the tracker; the closed-loop reconstruction, whose gradient axes follow the tracked pose from TR 8 "
                                   "on and whose flip angle the EEG trigger raises from 15 to 30 degrees from TR 16 on (fidelity: correlation "
                                   "with the still-head scan with the same trigger); the ADC peak of every closed-loop TR relative to a still-head "
                                   "scan without trigger - unchanged after the head turned (blue), boosted after the trigger (orange).");
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const seq::Protocol protocol = seq::flash_protocol();
    const bloch::DigitalPhantom phantom;
    {
        const bloch::BlochSimulator probe(phantom, protocol, noise_sigma, noise_seed);
        std::println("Closed-loop MRI: FLASH, {} TRs, matrix {}, FOV {:.0f} mm, slice {:.0f} mm, TR {:.0f} ms, max {:.0f} mT/m, {:.0f} T/m/s, raster {:.0f} us",
                     seq::tr_count, protocol.matrix, units::value_in(protocol.fov, 1.0_mm), units::value_in(protocol.slice_thickness, 1.0_mm),
                     units::value_in(protocol.repetition_time, 1.0_ms), units::value_in(protocol.limits.max_amplitude, 1.0_mT_per_m),
                     protocol.limits.max_slew.si(), units::value_in(protocol.limits.raster, 1.0_us));
        std::println("Phantom: {} x {} voxels, {} isochromats (gray matter, white matter, CSF at 3 T); the head turns by 15 deg yaw at the start of "
                     "TR {}, the EEG trigger fires in TR {}",
                     bloch::DigitalPhantom::size, bloch::DigitalPhantom::size, probe.isochromat_count(), motion_tr + 1, trigger_tr);
    }

    constexpr std::array<Scenario, 4> scenarios{{
        {"closed loop", true, true, true, true},
        {"open loop: motion not corrected", true, true, false, false},
        {"still head, EEG trigger", false, true, true, false},
        {"still head, no EEG trigger", false, false, true, false},
    }};
    std::array<ScanResult, scenarios.size()> results{};
    std::println("\nClosed-loop scan, telemetry of every TR:");
    for (std::size_t i = 0; i < scenarios.size(); ++i) {
        if (i == 1) {
            std::println("\nReference scans:");
        }
        results[i] = run_scan(protocol, phantom, scenarios[i]);
        double latency = 0.0;
        for (const mnescan::IngestTelemetry& t : results[i].ingested) {
            latency = std::max(latency, t.latency_us);
        }
        std::println("  {:32} {}, {} of {} trajectories verified, largest end-to-end latency {:.0f} us", scenarios[i].name,
                     results[i].completed ? "completed" : "FAILED", results[i].trajectories_verified, seq::tr_count, latency);
    }
    const ScanResult& closed = results[0];
    const ScanResult& open = results[1];
    const ScanResult& still_trigger = results[2];
    const ScanResult& still = results[3];

    // The signal of each TR relative to the same TR (the same phase-encode line, the same noise) with a still head
    std::array<double, seq::tr_count> closed_ratio{};
    std::array<double, seq::tr_count> open_ratio{};
    for (std::size_t tr = 0; tr < closed_ratio.size(); ++tr) {
        closed_ratio[tr] = closed.ingested[tr].peak_magnitude / still.ingested[tr].peak_magnitude;
        open_ratio[tr] = open.ingested[tr].peak_magnitude / still.ingested[tr].peak_magnitude;
    }
    const auto first_motion = static_cast<std::size_t>(motion_tr);
    const auto first_boost = static_cast<std::size_t>(trigger_tr);
    const std::size_t last = seq::tr_count - 1;
    const double corrected = mean_over(closed_ratio, first_motion, first_boost - 1);
    double uncorrected_deviation = 0.0;
    for (std::size_t tr = first_motion; tr < first_boost; ++tr) {
        uncorrected_deviation = std::max(uncorrected_deviation, std::abs(open_ratio[tr] - 1.0));
    }
    const double boost = mean_over(closed_ratio, first_boost, last);
    const std::array<double, pixels> reference = magnitude(still_trigger.image);
    const double closed_fidelity = fidelity(magnitude(closed.image), reference);
    const double open_fidelity = fidelity(magnitude(open.image), reference);

    double peak_gradient = 0.0;
    double peak_slew = 0.0;
    bool feasible = true;
    for (const ScanResult& result : results) {
        for (const seq::DispatchTelemetry& t : result.dispatched) {
            peak_gradient = std::max(peak_gradient, t.peak_gradient);
            peak_slew = std::max(peak_slew, t.peak_slew);
            feasible = feasible && t.feasible;
        }
    }
    const auto recomputed = [&closed](std::int32_t index) {
        return closed.dispatched[static_cast<std::size_t>(index)].recomputed;
    };
    const double te_before = closed.dispatched[first_motion - 1].te_min_us;
    const double te_moved = closed.dispatched[first_motion].te_min_us;
    const double te_boosted = closed.dispatched[first_boost].te_min_us;

    std::println("\nSummary");
    std::println("  reactive graph: {} nodes computed for TR 1, {} recomputed on a plain TR, {} at TR {} (pose), {} at TR {} (EEG trigger)", recomputed(0),
                 recomputed(motion_tr - 1), recomputed(motion_tr), motion_tr + 1, recomputed(trigger_tr), trigger_tr + 1);
    std::println("  solver: TE_min {:.2f} ms, {:.2f} ms once the axes turned (derated prephasing), {:.2f} ms with the 30 deg pulse", te_before * 1e-3,
                 te_moved * 1e-3, te_boosted * 1e-3);
    std::println("  gradient limits: peak {:.2f} of {:.0f} mT/m, slew {:.1f} of {:.0f} T/m/s on every physical axis of every TR", peak_gradient * 1e3,
                 units::value_in(protocol.limits.max_amplitude, 1.0_mT_per_m), peak_slew, protocol.limits.max_slew.si());
    std::println("  trajectory verification: {} of {} lines, largest deviation {:.1e} k-space steps", closed.trajectories_verified, seq::tr_count,
                 closed.largest_trajectory_error);
    std::println("  motion correction: signal of TR 8-15 relative to the still head {:.4f} (without correction up to {:.1f} % off)", corrected,
                 100.0 * uncorrected_deviation);
    std::println("  signal boost after the EEG trigger (TR 16-24): {:.3f} (TR 16: {:.3f}, TR 24: {:.3f}; before the trigger {:.4f})", boost,
                 closed_ratio[first_boost], closed_ratio[last], mean_over(closed_ratio, 0, first_boost - 1));
    std::println("  fidelity after motion correction: {:.4f} (without correction {:.4f}), correlation with the still-head scan", closed_fidelity, open_fidelity);

    bool ok = true;
    for (std::size_t i = 0; i < scenarios.size(); ++i) {
        ok = expect(results[i].completed && results[i].trajectories_verified == seq::tr_count,
                    std::format("{}: every TR ran and every trajectory was verified", scenarios[i].name)) &&
            ok;
    }
    ok = expect(feasible, "the solver found a valid timing for every TR") && ok;
    ok = expect(peak_gradient <= protocol.limits.max_amplitude.si() * (1.0 + 1e-9) && peak_slew <= protocol.limits.max_slew.si() * (1.0 + 1e-9),
                "amplitude and slew rate within the limits on every physical axis") &&
        ok;
    ok = expect(recomputed(motion_tr - 1) < recomputed(motion_tr) && recomputed(motion_tr) < recomputed(0) && recomputed(trigger_tr) < recomputed(0),
                "feedback recomputes only the parameters downstream of it") &&
        ok;
    ok = expect(std::abs(corrected - 1.0) < 0.01 && uncorrected_deviation > 0.01, "prospective correction keeps the signal of the moved head") && ok;
    ok = expect(boost > 1.0 && closed_ratio[first_boost] > 1.5, "the EEG trigger boosts the signal from TR 16 on") && ok;
    ok = expect(closed_fidelity > 0.99 && open_fidelity < closed_fidelity, "the closed-loop image matches the still head, the open-loop one does not") && ok;
    std::println("{}", ok ? "all checks passed" : "checks FAILED");

    write_figure(protocol, phantom, closed, open, closed_ratio, closed_fidelity, open_fidelity);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
