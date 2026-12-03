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
 * mne_engine runs what mne_mna describes: the GraphExecutor executes a PipelineGraph against the OperationRegistry,
 * and the stream nodes (engine/nodes) process live data block by block.
 */

#ifndef ENGINE_ENGINE_H
#define ENGINE_ENGINE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_global.h"
#include "graph_executor.h"
#include "operation_registry.h"
#include "operation_schema.h"
#include "registry_loader.h"

#include "nodes/connectivity_stream.h"
#include "nodes/covariance_stream.h"
#include "nodes/display_correction.h"
#include "nodes/evoked_stream.h"
#include "nodes/head_position_stream.h"
#include "nodes/noise_psd_stream.h"
#include "nodes/raw_display_buffer.h"
#include "nodes/source_estimate_stream.h"

#endif // ENGINE_ENGINE_H
