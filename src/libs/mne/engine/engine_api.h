//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     engine_api.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Engine: the one API of every frontend, holding named data, running commands and compiling graphs.
 */

#ifndef ENGINE_ENGINE_API_H
#define ENGINE_ENGINE_API_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "compiled_graph.h"
#include "engine_error.h"
#include "engine_global.h"
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <any>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class NodeRegistry;
class OperationRegistry;
class PipelineGraph;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Name of a value the engine holds: an opened recording, an evoked response, a forward solution.
 *
 * @snippet ex_engine/main.cpp engine_api
 *
 * @since 3.0.0
 */
struct DataHandle
{
    std::string name; /**< Unique within the engine; commands name their outputs "<invocation id>/<port>". */

    /** @return Whether the handle names something. */
    [[nodiscard]] bool valid() const noexcept
    {
        return !name.empty();
    }

    /**
     * @param[in] other   Another handle.
     *
     * @return Whether both name the same value.
     */
    bool operator==(const DataHandle& other) const = default;
};

//=============================================================================================================
/**
 * @brief One call of a command: what to run, with which parameters, on which data.
 *
 * @snippet ex_engine/main.cpp engine_api
 *
 * @since 3.0.0
 */
struct CommandInvocation
{
    std::string command{};                                   /**< Op type in the OperationRegistry, e.g. "load_fiff_raw". */
    JSONObject parameters{};                                 /**< Attributes; missing ones take the schema's defaults. */
    std::map<std::string, DataHandle, std::less<>> inputs{}; /**< Input port -> data handle. */
    std::string id{};                                        /**< Names the outputs; empty for "<command>#<n>". */
};

//=============================================================================================================
/**
 * @brief What a command produced: one data handle per output port.
 *
 * @snippet ex_engine/main.cpp engine_api
 *
 * @since 3.0.0
 */
struct CommandResult
{
    std::string id;                                         /**< The invocation's id. */
    std::map<std::string, DataHandle, std::less<>> outputs; /**< Output port -> data handle. */
};

//=============================================================================================================
/**
 * Every frontend (application, tool, control channel, agent gateway) uses one engine. It holds named data
 * handles, runs commands of the OperationRegistry on them and records every invocation, so the history can be
 * saved as an MNA graph and replayed by the GraphExecutor. It compiles streaming MNA graphs with the
 * NodeRegistry into graphs that a BlockExecutor runs offline or in real time.
 *
 * Commands run on the calling thread and return their result (T14.4a); jobs with progress and cancellation,
 * setups (plan, apply) and the event stream follow with T14.4b and TASK 15.
 *
 * @brief The engine API: named data handles, commands with history, streaming graphs.
 *
 * @snippet ex_engine/main.cpp engine_api
 *
 * @since 3.0.0
 */
class ENGINESHARED_EXPORT Engine
{
public:
    /** An engine on the process-wide operation and node registries. */
    Engine();

    //=========================================================================================================
    /**
     * @param[in] operations   The commands.
     * @param[in] nodes        The node types.
     */
    Engine(const OperationRegistry& operations, const NodeRegistry& nodes);

    //=========================================================================================================
    /**
     * Holds a value under a name; replaces a value of the same name.
     *
     * @param[in] name    The name.
     * @param[in] value   The value.
     *
     * @return Its handle.
     */
    DataHandle put(std::string name, std::any value);

    /** @param[in] handle   A handle. @return The value, or nullptr if the engine holds none of that name. */
    [[nodiscard]] const std::any* get(const DataHandle& handle) const;

    /** @param[in] handle   A handle. @return The value as @p T, or nullptr if there is none or it is no @p T. */
    template<class T>
    [[nodiscard]] const T* get_as(const DataHandle& handle) const
    {
        const std::any* value = get(handle);
        return value ? std::any_cast<T>(value) : nullptr;
    }

    /** @param[in] handle   A handle. @return Whether a value was released. */
    bool release(const DataHandle& handle);

    /** @return The handles in ascending order of their names. */
    [[nodiscard]] std::vector<DataHandle> handles() const;

    //=========================================================================================================
    /**
     * Describes a value without its bulk data: its type and, for known types, its shape (channels, samples,
     * sampling rate, rows, columns, the value of a number or text).
     *
     * @param[in] handle   A handle.
     *
     * @return A JSON summary, or UnknownData.
     */
    [[nodiscard]] EngineExpected<JSONObject> inspect(const DataHandle& handle) const;

    //=========================================================================================================
    /**
     * Runs a command on the calling thread: checks its parameters and inputs against the schema, fills in the
     * defaults, calls the implementation and holds its outputs as "<id>/<port>". Every successful invocation is
     * recorded in the history.
     *
     * @param[in] invocation   Command, parameters, inputs and id.
     *
     * @return The output handles, or UnknownType (no such command or no implementation), UnknownData (an input
     *         handle), InvalidParameter (a required parameter or input missing) or Failed (the command threw).
     */
    EngineExpected<CommandResult> dispatch(const CommandInvocation& invocation);

    /** @return The successful invocations in order, with their ids and the defaults filled in. */
    [[nodiscard]] const std::vector<CommandInvocation>& history() const;

    //=========================================================================================================
    /**
     * @return The history as an MNA graph: a batch node per invocation, connected where an invocation read the
     *         output of an earlier one; inputs the engine was given become graph inputs named like their handles.
     *         GraphExecutor::execute() replays it.
     */
    [[nodiscard]] PipelineGraph history_graph() const;

    //=========================================================================================================
    /**
     * Compiles a streaming MNA graph with the engine's node types (GraphExecutor::compile_stream()).
     *
     * @param[in] graph     The graph; its parameter tree is applied to its nodes.
     * @param[in] options   Block length.
     * @param[in] running   A graph that runs now, whose matching nodes are taken over, or nullptr.
     *
     * @return The compiled graph, or why it does not compile.
     */
    [[nodiscard]] EngineExpected<std::shared_ptr<CompiledGraph>> compile(PipelineGraph graph, const CompileOptions& options = {},
                                                                         const CompiledGraph* running = nullptr) const;

    /** @return The commands. */
    [[nodiscard]] const OperationRegistry& operations() const;

    /** @return The node types. */
    [[nodiscard]] const NodeRegistry& nodes() const;

private:
    const OperationRegistry& m_operations;
    const NodeRegistry& m_nodes;
    std::map<std::string, std::any, std::less<>> m_data;
    std::vector<CommandInvocation> m_history;
    std::vector<CommandResult> m_results; /**< Outputs of each history entry. */
    std::uint64_t m_invocations = 0;
};

} // namespace mne

#endif // ENGINE_ENGINE_API_H
