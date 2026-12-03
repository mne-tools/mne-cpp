//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     operation_registry.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Implementation of the @ref OperationRegistry singleton, including the upward search for @c resources/mna/ and the drop-in registry merge logic.
 *
 * The registry stores schemas and op functions in two
 * @c QMap members keyed by op type. @ref register_op and
 * @ref register_op_func both replace any existing entry so plug-ins
 * loaded later can shadow built-ins by design. @ref load_registry_files
 * walks upward from @c QCoreApplication::applicationDirPath looking
 * for a @c resources/mna/ directory, then delegates to
 * @ref RegistryLoader::load_directory, which in turn reads the
 * master @c mna-registry.json plus every drop-in under
 * @c mna-registry.d/ in alphabetical order. @ref missing_ops walks
 * a supplied tool list and returns those entries with no
 * registered schema, which is the simplest way to detect a stale
 * or partial install before a graph is executed.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "operation_registry.h"

#include "registry_loader.h"

#include <mne/base/log.h>
#include <mne/mna/pipeline_graph.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <format>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

OperationRegistry::OperationRegistry()
{
    load_registry_files();
}

//=============================================================================================================

OperationRegistry& OperationRegistry::instance()
{
    static OperationRegistry registry;
    return registry;
}

//=============================================================================================================

void OperationRegistry::register_op(const OperationSchema& schema)
{
    m_schemas.insert_or_assign(schema.op_type, schema);
}

//=============================================================================================================

bool OperationRegistry::has_op(std::string_view op_type) const
{
    return m_schemas.contains(op_type);
}

//=============================================================================================================

const OperationSchema& OperationRegistry::schema(std::string_view op_type) const
{
    static const OperationSchema empty;
    const auto it = m_schemas.find(op_type);
    return it != m_schemas.end() ? it->second : empty;
}

//=============================================================================================================

StringList OperationRegistry::registered_ops() const
{
    StringList ops;
    ops.reserve(m_schemas.size());
    for (const auto& [op, schema] : m_schemas) {
        ops.push_back(op);
    }
    return ops;
}

//=============================================================================================================

void OperationRegistry::register_op_func(std::string_view op_type, OpFunc func)
{
    m_funcs.insert_or_assign(std::string(op_type), std::move(func));
}

//=============================================================================================================

const OperationRegistry::OpFunc& OperationRegistry::op_func(std::string_view op_type) const
{
    static const OpFunc none;
    const auto it = m_funcs.find(op_type);
    return it != m_funcs.end() ? it->second : none;
}

//=============================================================================================================

int OperationRegistry::load_registry_files()
{
    std::error_code ec;
    std::filesystem::path dir = executable_dir();
    for (int i = 0; i < 6 && !dir.empty(); ++i) {
        if (const std::filesystem::path candidate = dir / "resources" / "mna"; std::filesystem::is_directory(candidate, ec)) {
            return RegistryLoader::load_directory(candidate, *this);
        }
        dir = dir.parent_path();
    }
    if (std::filesystem::is_directory("resources/mna", ec)) {
        return RegistryLoader::load_directory(std::filesystem::current_path(ec) / "resources" / "mna", *this);
    }
    Log::warning("OperationRegistry: Could not find resources/mna/ registry directory");
    return 0;
}

//=============================================================================================================

StringList OperationRegistry::missing_ops(const StringList& tools) const
{
    StringList missing;
    for (const std::string& tool : tools) {
        if (!m_schemas.contains(tool)) {
            missing.push_back(tool);
        }
    }
    return missing;
}

//=============================================================================================================

StringList OperationRegistry::validate(const PipelineGraph& graph) const
{
    StringList errors;
    for (const PipelineNode& n : graph.nodes()) {
        if (!has_op(n.op_type)) {
            errors.push_back(std::format("Node '{}' has unregistered op type '{}'", n.id, n.op_type));
            continue;
        }
        const OperationSchema& op_schema = schema(n.op_type);
        for (const std::string& e : op_schema.validate(n)) {
            errors.push_back(std::format("Node '{}': {}", n.id, e));
        }
        for (const OperationSchemaPort& sp : op_schema.input_ports) {
            if (!sp.required) {
                continue;
            }
            for (const PipelinePort& np : n.inputs) {
                if (np.name == sp.name && np.source_node_id.empty()) {
                    errors.push_back(std::format("Node '{}': required input port '{}' is not connected", n.id, sp.name));
                }
            }
        }
    }
    return errors;
}
