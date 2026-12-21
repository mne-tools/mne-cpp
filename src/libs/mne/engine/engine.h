//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     engine.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_engine: includes its complete public API.
 *
 * mne_engine runs what mne_mna describes. The Engine holds data, runs commands of the OperationRegistry and loads
 * setup documents (EngineSetup); the GraphExecutor executes batch PipelineGraphs; streaming graphs of Nodes
 * (engine/nodes) are compiled into a CompiledGraph and run block by block by the BlockExecutor, offline or in real
 * time, on one thread or on a thread pool, with several sources, a degradation order and a watchdog per node
 * (NodePolicy, ExecutionEvent).
 */

#ifndef ENGINE_ENGINE_H
#define ENGINE_ENGINE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "agent_grant.h"
#include "application_instance.h"
#include "block_executor.h"
#include "command_registry.h"
#include "command_schema.h"
#include "compiled_graph.h"
#include "control_channel.h"
#include "engine_api.h"
#include "engine_error.h"
#include "engine_global.h"
#include "execution_event.h"
#include "graph_executor.h"
#include "model_store_commands.h"
#include "node.h"
#include "node_parameter.h"
#include "node_policy.h"
#include "node_registry.h"
#include "operation_registry.h"
#include "operation_schema.h"
#include "project_links.h"
#include "registry_loader.h"
#include "shared_display_memory.h"
#include "update_check.h"
#include "update_commands.h"
#include "user_settings.h"

#include "launcher/autostart.h"
#include "launcher/component_manifest.h"
#include "launcher/install_layout.h"
#include "launcher/launcher.h"
#include "launcher/launcher_background.h"
#include "launcher/launcher_commands.h"

#include "nodes/connectivity_stream.h"
#include "nodes/covariance_stream.h"
#include "nodes/display_correction.h"
#include "nodes/display_output.h"
#include "nodes/evoked_stream.h"
#include "nodes/filter_stream.h"
#include "nodes/forward_stream.h"
#include "nodes/head_position_stream.h"
#include "nodes/inference_stream.h"
#include "nodes/mri_reconstruction_stream.h"
#include "nodes/noise_psd_stream.h"
#include "nodes/noise_reduction_stream.h"
#include "nodes/raw_display_buffer.h"
#include "nodes/recording_output.h"
#include "nodes/recording_source.h"
#include "nodes/sequence_feedback_output.h"
#include "nodes/signal_output.h"
#include "nodes/source_estimate_stream.h"
#include "nodes/stream_output.h"
#include "nodes/stream_source.h"
#include "nodes/trigger_output.h"
#include "nodes/volume_folder_source.h"

#endif // ENGINE_ENGINE_H
