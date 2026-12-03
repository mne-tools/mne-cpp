//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     network.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Access header of mne_network, TCP and UDP sockets, in a single include.
 *
 * mne_network provides the TCP server and socket and the UDP socket that acquisition, LSL and the engine's control
 * channel use, in standard C++ on the operating system's sockets.
 */

#ifndef NETWORK_NETWORK_H
#define NETWORK_NETWORK_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "network_global.h"
#include "tcp_server.h"
#include "tcp_socket.h"
#include "udp_socket.h"

#endif // NETWORK_NETWORK_H
