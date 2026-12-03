//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     pipeline_node.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    One operation in an MNA graph — op_type, typed I/O ports, attributes, execution mode (Batch / Stream / IPC / Script) and provenance.
 *
 * @ref mne::PipelineNode is the executable counterpart to a @ref mne::ProjectFileRef "ProjectFileRef":
 * where the latter records a derived artefact, the node records
 * @em how that artefact is produced. The @c op_type string is
 * resolved against @ref mne::OperationRegistry to obtain the
 * @ref mne::OperationSchema (and, for built-in ops, the implementation
 * function) used by @ref mne::GraphExecutor; @c attributes provides
 * the per-call parameter values validated against that schema.
 *
 * The @c exec_mode field selects one of four executors:
 * @c Batch (default, file-in/file-out), @c Stream (live MNE Scan
 * plugin), @c Ipc (delegates to an external binary via
 * @c ipc_command / @c ipc_args / @c ipc_transport), or @c Script
 * (inline @ref mne::PipelineScript run by an interpreter). Each mode reuses
 * the same node fields, so a pipeline can mix all four without
 * structural changes.
 *
 * @c verification carries pre/post checks, explanation text and the
 * full @ref mne::Provenance snapshot captured at execution time;
 * combined with @c tool_version, @c executed_at and the @c dirty flag
 * this is what makes MNA pipelines reproducible and supports
 * incremental re-execution after a parameter edit.
 */

#ifndef MNA_PIPELINE_NODE_H
#define MNA_PIPELINE_NODE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mna_global.h"
#include "pipeline_port.h"
#include "pipeline_script.h"
#include "mna_types.h"
#include "project_verification.h"

#include <mne/base/cbor.h>
#include <mne/base/json.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * One operation in the computational graph.
 *
 * @brief Single executable step in an MNA pipeline graph, with attributes, typed ports, exec mode, verification and provenance.
 *
 * @snippet ex_mna/main.cpp mna_graph_build
 */
struct MNASHARED_EXPORT PipelineNode
{
    std::string id;        ///< Unique node identifier
    std::string op_type;   ///< Operation type (looked up in OperationRegistry)
    JSONObject attributes; ///< Operation parameters

    std::vector<PipelinePort> inputs;  ///< Input ports
    std::vector<PipelinePort> outputs; ///< Output ports

    ExecutionMode exec_mode = ExecutionMode::Batch; ///< Execution mode

    std::string ipc_command;   ///< External executable command (exec_mode == Ipc)
    StringList ipc_args;       ///< Command-line arguments (supports {{placeholder}} tokens)
    std::string ipc_work_dir;  ///< Working directory for external process
    std::string ipc_transport; ///< "stdio", "tcp", "shm", "file"

    PipelineScript script; ///< Inline source code, interpreter, language (exec_mode == Script)

    ProjectVerification verification; ///< Explanation, checks, results, and provenance snapshot

    std::string tool_version;           ///< Version of tool that last executed this node
    std::optional<UtcTime> executed_at; ///< Timestamp of last execution
    bool dirty = true;                  ///< Whether node needs re-execution
    JSONObject extras;                  ///< Unknown keys preserved for lossless round-trip

    /** @return The node as a JSON object. */
    JSONObject to_json() const;

    /** @param[in] json   A node as written by to_json(). @return The node. */
    static PipelineNode from_json(const JSONObject& json);

    /** @return The node as a CBOR map. */
    CBORMap to_cbor() const;

    /** @param[in] cbor   A node as written by to_cbor(). @return The node. */
    static PipelineNode from_cbor(const CBORMap& cbor);
};

} // namespace mne

#endif // MNA_PIPELINE_NODE_H
