//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     operation_registry.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Process-wide singleton catalog mapping @c op_type strings to their @ref mne::OperationSchema and (for built-in ops) executable implementation.
 *
 * @ref mne::OperationRegistry is the lookup table that the rest of the
 * library hits whenever an @c op_type string needs to be resolved
 * into something runnable. It stores two parallel maps: one from
 * op type to @ref mne::OperationSchema (used by @ref mne::OperationRegistry::validate "validate" and
 * by GUI editors to render attribute forms), and one from op type
 * to an @ref mne::OperationRegistry::OpFunc "OpFunc" lambda (used by @ref mne::GraphExecutor to run
 * the node). External / CLI / Script ops typically only register a
 * schema; in-process ops register both.
 *
 * @ref mne::OperationRegistry::load_registry_files "load_registry_files" searches upward from the application
 * directory for @c resources/mna/ and asks @ref mne::RegistryLoader
 * to ingest @c mna-registry.json plus every drop-in under
 * @c mna-registry.d/, so new operations can be added without
 * rebuilding the library. @ref mne::OperationRegistry::missing_ops "missing_ops" reports the op types
 * referenced by a loaded project that the current process cannot
 * resolve — the simplest way to detect a stale or partial install.
 */

#ifndef ENGINE_OPERATION_REGISTRY_H
#define ENGINE_OPERATION_REGISTRY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_global.h"
#include "operation_schema.h"
#include <mne/mna/mna_types.h>

#include <mne/base/json.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <string>
#include <string_view>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class PipelineGraph;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Process-wide catalog of operation schemas and, for built-in operations, their implementations.
 *
 * @brief Process-wide lookup from @c op_type to @ref OperationSchema and implementation function.
 *
 * @snippet ex_mna/main.cpp mna_registry_loader_usage
 */
class ENGINESHARED_EXPORT OperationRegistry
{
public:
    /** Implementation of an operation: input values by port name and the node attributes in, output values out. */
    using OpFunc = std::function<PortValues(const PortValues& inputs, const JSONObject& attributes)>;

    /** @return The registry, loaded from resources/mna on first use. */
    static OperationRegistry& instance();

    /** @param[in] schema   A schema; replaces the schema of the same op type. */
    void register_op(const OperationSchema& schema);

    /** @param[in] op_type   An op type. @return Whether it has a schema. */
    bool has_op(std::string_view op_type) const;

    /** @param[in] op_type   An op type. @return Its schema, or an empty schema if there is none. */
    const OperationSchema& schema(std::string_view op_type) const;

    /** @return The op types with a schema in ascending order. */
    StringList registered_ops() const;

    /** @param[in] op_type   An op type. @param[in] func   Its implementation; replaces an earlier one. */
    void register_op_func(std::string_view op_type, OpFunc func);

    /** @param[in] op_type   An op type. @return Its implementation, or an empty function if there is none. */
    const OpFunc& op_func(std::string_view op_type) const;

    //=========================================================================================================
    /**
     * Loads the schemas of the resources/mna directory found next to the executable, up to five directories
     * above it, or in the working directory.
     *
     * @return The number of schemas loaded.
     */
    int load_registry_files();

    /** @param[in] tools   Op types a pipeline needs. @return Those without a schema. */
    StringList missing_ops(const StringList& tools) const;

    //=========================================================================================================
    /**
     * Checks every node of a graph against the schema of its op type: the op type is registered, the node
     * conforms to OperationSchema::validate() and every required input port is connected.
     *
     * @param[in] graph   The graph.
     *
     * @return The problems found; empty if every node conforms.
     *
     * @since 3.0.0
     */
    StringList validate(const PipelineGraph& graph) const;

private:
    OperationRegistry();

    std::map<std::string, OperationSchema, std::less<>> m_schemas;
    std::map<std::string, OpFunc, std::less<>> m_funcs;
};

} // namespace mne

#endif // ENGINE_OPERATION_REGISTRY_H
