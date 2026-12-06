//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     signal_graph.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A dataflow graph of input and computed signals with dirty flags, for the protocol parameters of a sequence.
 *
 * Setting an input marks everything computed from it stale, once; pulling a computed signal recomputes it only
 * while it is stale. The graph is wired at construction into fixed arrays, so changing and pulling values neither
 * allocates nor locks: a feedback value applied at a TR boundary recomputes only the parameters downstream of it.
 */

#ifndef BLOCHSIM_SIGNAL_GRAPH_H
#define BLOCHSIM_SIGNAL_GRAPH_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <tuple>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne::detail
{

//=============================================================================================================
/**
 * @brief Counts the computed signals that were recomputed since it was last taken.
 *
 * @since 3.0.0
 */
class RecomputeCounter
{
public:
    /** Counts one recomputation. */
    void count() noexcept MNE_NONBLOCKING
    {
        ++m_count;
    }

    /** @return The recomputations since the last call; resets the count. */
    std::uint32_t take() noexcept MNE_NONBLOCKING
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
 * A node of the signal graph: it knows the nodes computed from it and whether its own value is stale.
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
            std::abort(); // a wiring error of the sequence, found by every test
        }
        m_dependents[m_dependentCount++] = &node;
    }

    /** @return Whether the value is stale. */
    [[nodiscard]] bool is_dirty() const noexcept MNE_NONBLOCKING
    {
        return m_dirty;
    }

protected:
    /** Marks every node downstream stale; stops at nodes that already are. */
    void invalidate_dependents() noexcept MNE_NONBLOCKING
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
    void mark_clean() noexcept MNE_NONBLOCKING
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
    bool set(const T& value) noexcept MNE_NONBLOCKING
    {
        if (value == m_value) {
            return false;
        }
        m_value = value;
        invalidate_dependents();
        return true;
    }

    /** @return The value. */
    [[nodiscard]] const T& get() const noexcept MNE_NONBLOCKING
    {
        return m_value;
    }

private:
    T m_value;
};

//=============================================================================================================
/**
 * A value computed from other signals by a function that is noexcept and nonblocking. It is recomputed when it is
 * pulled while stale, and cached otherwise; every recomputation is counted.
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
    using Function = T (*)(const typename Inputs::value_type&...) noexcept MNE_NONBLOCKING; ///< Computes the value.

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
    [[nodiscard]] const T& get() noexcept MNE_NONBLOCKING
    {
        if (is_dirty()) {
            m_value = std::apply([this](Inputs&... sources) noexcept MNE_NONBLOCKING { return m_function(sources.get()...); }, m_inputs);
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

} // namespace mne::detail

#endif // BLOCHSIM_SIGNAL_GRAPH_H
