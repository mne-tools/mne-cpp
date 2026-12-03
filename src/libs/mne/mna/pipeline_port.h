//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     pipeline_port.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Typed input or output slot on a graph node — carries an @ref mne::PortDataKind "PortDataKind", an upstream link, an optional real-time stream binding and a cached-result reference.
 *
 * @ref mne::PipelinePort is the unit of connectivity in an MNA graph: every
 * data hand-off from one @ref mne::PipelineNode to another goes through a
 * named, typed port pair, never an anonymous string. Input ports
 * carry an explicit @c source_node_id / @c source_port_name pointing at
 * the producing output, which is what @c mne::PipelineGraph::topological_sort "PipelineGraph::topological_sort"
 * and @ref mne::PipelineGraph::validate "PipelineGraph::validate" rely on to detect cycles and reject
 * mismatched @ref mne::PortDataKind "PortDataKind" connections at edit time.
 *
 * When a port participates in a streaming pipeline (e.g. MNE Scan),
 * @c stream_protocol selects the transport — @c fiff-rt, @c lsl,
 * @c ftbuffer, @c shm or the in-process default — and
 * @c stream_endpoint / @c stream_buffer_ms configure the live
 * connection. For batch outputs, @c cached_result_path plus
 * @c cached_result_hash let the executor skip re-computation when
 * upstream inputs are unchanged. @c extras keeps any forward-
 * compatible attributes a newer registry may attach.
 */

#ifndef MNA_PIPELINE_PORT_H
#define MNA_PIPELINE_PORT_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mna_global.h"
#include "mna_types.h"

#include <mne/base/cbor.h>
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Typed input/output slot on a graph node.
 *
 * @brief Named, typed port on an MNA graph node with upstream link and optional real-time stream binding.
 *
 * @snippet ex_mna/main.cpp mna_graph_build
 */
struct MNASHARED_EXPORT PipelinePort
{
    std::string name;                               ///< Port name (unique within a node)
    PortDataKind data_kind = PortDataKind::Custom;  ///< Data kind flowing through this port
    PortDirection direction = PortDirection::Input; ///< Input or Output

    std::string source_node_id;   ///< Which node produces this input? (empty → graph-level input)
    std::string source_port_name; ///< Which output port on that node?

    std::string stream_protocol; ///< "fiff-rt", "lsl", "ftbuffer", "shm", "" = internal signal/slot
    std::string stream_endpoint; ///< Protocol-specific address (e.g. "localhost:4218" for fiff-rt)
    int stream_buffer_ms = 0;    ///< Ring-buffer length in ms (0 = unbounded)

    std::string cached_result_path; ///< Relative path to cached result
    std::string cached_result_hash; ///< SHA-256 for invalidation

    JSONObject extras; ///< Unknown keys preserved for lossless round-trip

    /** @return The port as a JSON object. */
    JSONObject to_json() const;

    /** @param[in] json   A port as written by to_json(). @return The port. */
    static PipelinePort from_json(const JSONObject& json);

    /** @return The port as a CBOR map. */
    CBORMap to_cbor() const;

    /** @param[in] cbor   A port as written by to_cbor(). @return The port. */
    static PipelinePort from_cbor(const CBORMap& cbor);
};

} // namespace mne

#endif // MNA_PIPELINE_PORT_H
