//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     lsl.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February 2026
 * @brief    Umbrella include header that exposes the full mne_lsl public surface in a single import.
 *
 * mne_lsl is mne-cpp's in-tree, standard-C++ reimplementation of the Lab
 * Streaming Layer (LSL) client API. It mirrors the public subset of liblsl's
 * @c lsl_cpp.h header (the member functions keep liblsl's names; the classes
 * are named LSLStreamInfo, LSLStreamOutlet and LSLStreamInlet instead of
 * @c stream_info, @c stream_outlet and @c stream_inlet) and speaks liblsl's
 * wire protocol, so acquisition plug-ins and analysis tools can talk to any
 * LSL-speaking device on the network without pulling the external @c liblsl
 * dependency into the build.
 *
 * Including this header transitively pulls in the four public components
 * that together cover the round-trip data path: @ref mne::LSLStreamInfo
 * for describing a stream's content type, channel layout and sampling
 * rate; @ref mne::LSLStreamOutlet for publishing samples over TCP while
 * advertising the stream via UDP multicast; @ref mne::LSLStreamInlet for
 * connecting to a resolved outlet and pulling chunks of multichannel
 * float samples; and the @c resolve_streams / @c resolve_stream free
 * functions in @ref lsl_stream_discovery.h for enumerating outlets
 * currently visible on the LAN. Downstream code should depend on this
 * single header rather than the individual component headers so that the
 * public surface remains coherent as the library evolves.
 */

#ifndef LSL_H
#define LSL_H

//=============================================================================================================
// LSL LIBRARY HEADERS
//=============================================================================================================

#include "lsl_global.h"
#include "lsl_stream_info.h"
#include "lsl_stream_outlet.h"
#include "lsl_stream_inlet.h"
#include "lsl_stream_discovery.h"

#endif // LSL_H
