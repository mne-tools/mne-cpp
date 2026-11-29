//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     network_global.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     December, 2012
 * @brief    Export macro of mne_network — Byte transports to devices and servers in standard C++: TCP connections and UDP sockets,
 *
 * each with timeouts and std::error_code results.
 *
 * @c NETWORKSHARED_EXPORT marks the public symbols: exported when building the shared library, imported by
 * its clients, and empty in a static build (@c STATICBUILD).
 */

#ifndef NETWORK_GLOBAL_H
#define NETWORK_GLOBAL_H

//=============================================================================================================
// DEFINES
//=============================================================================================================

#if defined(STATICBUILD)
#define NETWORKSHARED_EXPORT
#elif defined(_WIN32)
#if defined(MNE_NETWORK_LIBRARY)
#define NETWORKSHARED_EXPORT __declspec(dllexport) /**< Exported when building the shared library. */
#else
#define NETWORKSHARED_EXPORT __declspec(dllimport) /**< Imported by clients of the shared library. */
#endif
#else
#define NETWORKSHARED_EXPORT __attribute__((visibility("default"))) /**< Default visibility on ELF/Mach-O. */
#endif

// Exported classes hold Eigen and standard-library members and share their ABI with clients built by the same
// compiler, so MSVC's warnings about members and bases without dll-interface do not apply (Qt disables them alike).
#if defined(_MSC_VER)
#pragma warning(disable : 4251 4275)
#endif

#endif // NETWORK_GLOBAL_H
