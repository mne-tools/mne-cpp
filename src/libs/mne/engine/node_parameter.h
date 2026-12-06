//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     node_parameter.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Typed live parameters of nodes: their description, their values and the change staged for a block boundary.
 *
 * A node describes what may be changed while it runs as a list of NodeParameterInfo, shaped like mne_acq's
 * DeviceControlInfo, so that the command registry, generated panels and agents treat the controls of a device and
 * the parameters of a node alike. A change never blocks the real-time thread. It runs in three phases:
 *
 * 1. Stage, on the caller's thread (Node::stage_parameter()): the node validates the value and computes and
 *    allocates whatever the new value needs (new filter coefficients, a new ring of epochs) into a ParameterChange.
 * 2. Commit, on the real-time thread at a block boundary (ParameterChange::commit()): noexcept and MNE_NONBLOCKING,
 *    it swaps the staged state into the node (a pointer or value swap), so the change takes effect from the first
 *    sample of the block. The ParameterChange then holds the state it replaced.
 * 3. Retire, back on a control thread: the ParameterChange is destroyed there and releases the replaced state.
 *
 * The compiled graph carries the change through a preallocated lock-free mailbox (CompiledGraph::set_parameter()).
 * A parameter whose change needs a new prepare() (ParameterApply::Restart: another epoch length, another FFT
 * length) is applied by a replacement node (Node::replacement()) in a graph rebuilt and swapped in between two
 * blocks (BlockExecutor::set_parameter()); no sample is lost, the node starts with a new state.
 */

#ifndef ENGINE_NODE_PARAMETER_H
#define ENGINE_NODE_PARAMETER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_error.h"
#include "engine_global.h"
#include <mne/base/json.h>
#include <mne/base/realtime.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Type of a node parameter's value.
 *
 * @since 3.0.0
 */
enum class NodeParameterType : std::uint8_t
{
    Bool,   /**< bool. */
    Int,    /**< std::int64_t. */
    Double, /**< double. */
    Choice, /**< std::string, one of NodeParameterInfo::options. */
    Text,   /**< std::string. */
    List    /**< std::vector<double>: numbers such as event codes or an interval. */
};

//=============================================================================================================
/**
 * When a parameter change takes effect.
 *
 * @since 3.0.0
 */
enum class ParameterApply : std::uint8_t
{
    Immediate,     /**< With the next block; the value has no sample to align to (display, publication rate). */
    BlockBoundary, /**< At a block boundary, from a sample the caller may choose (the `at` of CompiledGraph::set_parameter()). */
    Restart        /**< Needs a new prepare(): a replacement node is swapped in between two blocks; its state starts anew. */
};

//=============================================================================================================
/**
 * @param[in] apply   When a change takes effect.
 *
 * @return Its name in the registry: "immediate", "block_boundary" or "restart_required".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(ParameterApply apply) noexcept;

//=============================================================================================================
/**
 * @param[in] type   A parameter type.
 *
 * @return Its name: "bool", "int", "double", "choice", "text" or "list".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(NodeParameterType type) noexcept;

/** @brief A node parameter's value: nothing, a flag, an integer, a number, a text or a list of numbers. @since 3.0.0 */
using NodeParameterValue = std::variant<std::monostate, bool, std::int64_t, double, std::string, std::vector<double>>;

//=============================================================================================================
/**
 * Description of one live parameter of a node, shaped like mne_acq's DeviceControlInfo. Its id is also the name of
 * the attribute the node is created from (NodeRegistry), so a value changed live is saved into the setup's
 * ParameterTree as "<node id>/<id>" and a reloaded setup creates the node with it.
 *
 * @brief What a live parameter of a node is: id, label, type, unit, range, options, default and when it applies.
 *
 * @snippet ex_engine_live/main.cpp engine_live_parameters
 *
 * @since 3.0.0
 */
struct NodeParameterInfo
{
    std::string id{};                                          /**< Path inside the node, e.g. "h_freq"; the attribute name. */
    std::string label{};                                       /**< Short name for a user interface. */
    std::string group{};                                       /**< User-interface group, e.g. "Filter". */
    std::string description{};                                 /**< One sentence. */
    NodeParameterType type = NodeParameterType::Double;        /**< Type of the value. */
    std::string unit{};                                        /**< Unit of a number, e.g. "Hz", "s"; empty if none. */
    double minimum = -std::numeric_limits<double>::infinity(); /**< Smallest valid number (Int, Double, List items). */
    double maximum = std::numeric_limits<double>::infinity();  /**< Largest valid number (Int, Double, List items). */
    double step = 0.0;                                         /**< Suggested increment for a user interface; 0 if none. */
    std::vector<std::string> options{};                        /**< Valid values of a Choice. */
    NodeParameterValue default_value{};                        /**< The value of a node created without the attribute. */
    ParameterApply apply = ParameterApply::BlockBoundary;      /**< When a change takes effect. */
};

//=============================================================================================================
/**
 * Checks a value against a parameter's description and brings it into the parameter's type: an integer for a
 * Double parameter becomes a double, a whole double for an Int parameter an integer.
 *
 * @param[in] info    The parameter.
 * @param[in] value   The value.
 *
 * @return The value in the parameter's type, or InvalidParameter (wrong type, out of range, not an option).
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT EngineExpected<NodeParameterValue> check_parameter_value(const NodeParameterInfo& info, const NodeParameterValue& value);

//=============================================================================================================
/**
 * @param[in] value   A parameter value.
 *
 * @return The value as JSON: null, a boolean, a number, a string or an array of numbers; also the form it takes as an
 *         attribute in a ParameterTree.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT JSONValue parameter_to_json(const NodeParameterValue& value);

//=============================================================================================================
/**
 * Reads a parameter value from JSON, e.g. from a command's arguments or a ParameterTree, and checks it
 * (check_parameter_value()).
 *
 * @param[in] info    The parameter.
 * @param[in] value   The value as JSON.
 *
 * @return The value, or InvalidParameter.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT EngineExpected<NodeParameterValue> parameter_from_json(const NodeParameterInfo& info, const JSONValue& value);

//=============================================================================================================
/**
 * A change of a node's state, staged on a control thread and committed on the real-time thread at a block
 * boundary. commit() swaps the staged state into the node; afterwards the object holds the state it replaced, which
 * its destructor releases on the control thread (the retire phase). A change is committed at most once.
 *
 * @brief A staged node change: commit() swaps it in without blocking, the destructor retires the old state.
 *
 * @snippet ex_engine_live/main.cpp engine_live_parameters
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT ParameterChange
{
public:
    /** Releases the staged or, after commit(), the replaced state; on a control thread. */
    virtual ~ParameterChange();

    //=========================================================================================================
    /**
     * Swaps the staged state into the node, between two calls of its process(), on the thread that runs it.
     * Allocates nothing, takes no lock and never blocks.
     */
    virtual void commit() noexcept MNE_NONBLOCKING = 0;

    ParameterChange(const ParameterChange&) = delete;
    ParameterChange& operator=(const ParameterChange&) = delete;
    ParameterChange(ParameterChange&&) = delete;
    ParameterChange& operator=(ParameterChange&&) = delete;

protected:
    ParameterChange() = default;
};

//=============================================================================================================
/**
 * The most common change: one value of the node, swapped with a staged value (a number, a vector of filter
 * sections, a matrix). std::swap of these exchanges pointers or numbers and allocates nothing.
 *
 * @brief A ParameterChange that swaps one member of a node with a staged value.
 *
 * @tparam T   A type whose swap is noexcept and allocates nothing.
 *
 * @snippet ex_engine_live/main.cpp engine_live_parameters
 *
 * @since 3.0.0
 */
template<class T>
class ParameterSwap final : public ParameterChange
{
public:
    //=========================================================================================================
    /**
     * @param[in] target   The member of the node that commit() replaces.
     * @param[in] value    The staged value.
     */
    ParameterSwap(T& target, T value)
    : m_target(&target)
    , m_value(std::move(value))
    {
    }

    MNE_NONBLOCKING_UNCHECKED_BEGIN
    /** Swaps the staged value into the node; the replaced value stays here until the change is retired. */
    void commit() noexcept MNE_NONBLOCKING override
    {
        using std::swap;
        swap(*m_target, m_value);
    }
    MNE_NONBLOCKING_UNCHECKED_END

private:
    T* m_target;
    T m_value;
};

} // namespace mne

#endif // ENGINE_NODE_PARAMETER_H
