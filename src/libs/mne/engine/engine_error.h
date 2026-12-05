//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     engine_error.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    EngineError and BlockResult: why a graph, a node or a command failed, as a value.
 *
 * The control path (compiling a graph, preparing a node, running a command) returns EngineExpected<T>, whose error
 * carries a code and a message. The real-time path (Node::process(), one call per block) returns a BlockResult,
 * which carries only the code: building a message would allocate.
 */

#ifndef ENGINE_ENGINE_ERROR_H
#define ENGINE_ENGINE_ERROR_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <utility>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * What went wrong, so callers can react without parsing a message.
 *
 * @since 3.0.0
 */
enum class EngineErrorCode : std::uint8_t
{
    InvalidGraph,     /**< The structure of a graph: an unknown node or port, a cycle, an unconnected input, no source. */
    InvalidParameter, /**< A node attribute, a command parameter or an option out of range. */
    ShapeMismatch,    /**< An input whose channels or sampling rate the node cannot take. */
    UnknownType,      /**< No node or command of that type is registered. */
    UnknownData,      /**< No data handle of that name. */
    NotPrepared,      /**< process() before prepare(), or a node prepared for other inputs. */
    NotReady,         /**< A node still lacks an input of the control path, e.g. a noise covariance. */
    Source,           /**< The source failed: a device or file error. */
    Timeout,          /**< No block within the timeout. */
    EndOfStream,      /**< The source has no more samples. */
    SamplesLost,      /**< The source lost samples before the engine could take them (overrun). */
    Failed,           /**< A node or a command failed. */
    Busy              /**< The request cannot be taken now, e.g. the parameter mailbox of a graph is full; try again later. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @param[in] code   An error code.
 *
 * @return Its name, e.g. "InvalidGraph".
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string_view to_string(EngineErrorCode code) noexcept;

//=============================================================================================================
/**
 * @brief Why a graph, a node or a command failed: a code and a message that names the node or the command.
 *
 * @snippet ex_engine/main.cpp engine_node
 *
 * @since 3.0.0
 */
struct EngineError
{
    EngineErrorCode code = EngineErrorCode::Failed; /**< The kind of failure. */
    std::string message;                            /**< What failed and why, for people. */
};

/** @brief A value or the EngineError why there is none (control path). @since 3.0.0 */
template<class T>
using EngineExpected = std::expected<T, EngineError>;

/** @brief Result of a per-block call: nothing, or the code of what went wrong (real-time path). @since 3.0.0 */
using BlockResult = std::expected<void, EngineErrorCode>;

//=============================================================================================================
/**
 * @param[in] code      The kind of failure.
 * @param[in] message   What failed and why.
 *
 * @return An unexpected EngineError, to return from a function that returns an EngineExpected.
 *
 * @since 3.0.0
 */
inline std::unexpected<EngineError> engine_error(EngineErrorCode code, std::string message)
{
    return std::unexpected(EngineError{code, std::move(message)});
}

} // namespace mne

#endif // ENGINE_ENGINE_ERROR_H
