//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     io_global.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>
 * @since    0.1.0
 * @date     August 2012
 * @brief    Export macro of mne_io — the file formats that read and write the data model of mne_core.
 *
 * io/fiff holds the Elekta/Neuromag FIFF format: the stream layer (mne::FiffStream, mne::FiffTag,
 * mne::FiffDirNode, mne::FiffDirEntry, mne::FiffId) and the readers and writers of the data model
 * (read_raw_fif(), read_evokeds(), read_cov(), read_trans(), ...). Surface-level parity with @c mne.io
 * and @c mne._fiff in MNE-Python.
 *
 * @c IOSHARED_EXPORT marks the public symbols: exported when building the shared library, imported by
 * its clients, and empty in a static build (@c STATICBUILD).
 */

#ifndef IO_GLOBAL_H
#define IO_GLOBAL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/string_utils.h>

//=============================================================================================================
// DEFINES
//=============================================================================================================

#if defined(STATICBUILD)
#define IOSHARED_EXPORT
#elif defined(_WIN32)
#if defined(MNE_IO_LIBRARY)
#define IOSHARED_EXPORT __declspec(dllexport) /**< Exported when building the shared library. */
#else
#define IOSHARED_EXPORT __declspec(dllimport) /**< Imported by clients of the shared library. */
#endif
#else
#define IOSHARED_EXPORT __attribute__((visibility("default"))) /**< Default visibility on ELF/Mach-O. */
#endif

// Exported classes hold Eigen and standard-library members and share their ABI with clients built by the same
// compiler, so MSVC's warnings about members and bases without dll-interface do not apply (Qt disables them alike).
#if defined(_MSC_VER)
#pragma warning(disable : 4251 4275)
#endif

namespace mne
{

using mne::StringList;

}

#endif // IO_GLOBAL_H
