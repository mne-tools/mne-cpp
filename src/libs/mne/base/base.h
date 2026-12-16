//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     base.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_base, the foundation of all libraries, in a single include.
 *
 * mne_base holds what every library needs and no library owns: errors and logging, JSON, CBOR and XML, byte streams
 * and circular buffers, threads and processes, strings, hashing, raster images and the command line.
 */

#ifndef BASE_BASE_H
#define BASE_BASE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "aes128.h"
#include "base_global.h"
#include "byte_stream.h"
#include "cbor.h"
#include "circular_buffer.h"
#include "command_line.h"
#include "cycle_clock.h"
#include "denormal_flush.h"
#include "duration_histogram.h"
#include "ed25519.h"
#include "endian.h"
#include "error.h"
#include "json.h"
#include "json_stream_parser.h"
#include "latest_value.h"
#include "log.h"
#include "placement_issue.h"
#include "portable_random.h"
#include "process.h"
#include "raster_image.h"
#include "realtime.h"
#include "running_process.h"
#include "sha256.h"
#include "sha512.h"
#include "shared_memory.h"
#include "string_utils.h"
#include "strong_index.h"
#include "tar_archive.h"
#include "temporary_directory.h"
#include "thread_pool.h"
#include "xml.h"

#endif // BASE_BASE_H
