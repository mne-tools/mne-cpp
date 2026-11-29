//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     core_global.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Export macro of mne_core — the data model, independent of file formats.
 *
 * mne_core holds what a recording is, whatever file it comes from: the measurement info with its channels,
 * digitization, coordinate transforms, projections and compensation, raw data, epochs, evoked responses,
 * covariances, events and annotations, and the measurement vocabulary (channel kinds, coil types, units,
 * coordinate frames) with the values of the FIFF format. It depends on mne_base and mne_math only; the file
 * formats that read and write it build on it.
 *
 * @c CORESHARED_EXPORT marks the public symbols: exported when building the shared library, imported by
 * its clients, and empty in a static build (@c STATICBUILD).
 */

#ifndef CORE_GLOBAL_H
#define CORE_GLOBAL_H

//=============================================================================================================
// DEFINES
//=============================================================================================================

#if defined(STATICBUILD)
#define CORESHARED_EXPORT
#elif defined(_WIN32)
#if defined(MNE_CORE_LIBRARY)
#define CORESHARED_EXPORT __declspec(dllexport) /**< Exported when building the shared library. */
#else
#define CORESHARED_EXPORT __declspec(dllimport) /**< Imported by clients of the shared library. */
#endif
#else
#define CORESHARED_EXPORT __attribute__((visibility("default"))) /**< Default visibility on ELF/Mach-O. */
#endif

// Exported classes hold Eigen and standard-library members and share their ABI with clients built by the same
// compiler, so MSVC's warnings about members and bases without dll-interface do not apply (Qt disables them alike).
#if defined(_MSC_VER)
#pragma warning(disable : 4251 4275)
#endif

#endif // CORE_GLOBAL_H
