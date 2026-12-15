//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     decoder_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_csp(), read_spoc(), read_ssd(), read_xdawn_transformer() and their writers: MNE-Python's decoder
 *           files (HDF5 through h5io, TASK 29, T29.2).
 *
 * MNE-Python 1.12 saves its decoding transformers with h5io under the title "mnepython": the attributes of the
 * fitted object (its __getstate__()). These functions read them into MNE-CPP's CSP, SPoC and SSD (mne_ml) and
 * XdawnTransformer, whose transforms are then MNE-Python's, and write MNE-CPP's so that MNE-Python's readers load
 * them. They live in mne_dsp because it sees both the HDF5 of mne_io and the decoders of mne_ml.
 */

#ifndef DSP_DECODER_IO_H
#define DSP_DECODER_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dsp_global.h"

#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class CSP;
class SPoC;
class SSD;
struct XdawnTransformer;

/**
 * Reads a CSP that mne.decoding.CSP.save() wrote (mne.decoding.read_csp).
 *
 * @param[in] path   The .h5 file.
 *
 * @return The fitted CSP; Format if the file lacks what MNE-Python requires, NotFound without "mnepython" data.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<CSP> read_csp(const std::filesystem::path& path);

/** @param[in] path   The .h5 file (replaced). @param[in] csp   A fitted CSP. @return Nothing, or the error. @since 3.0.0 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_csp(const std::filesystem::path& path, const CSP& csp);

/** @param[in] path   The .h5 file of mne.decoding.SPoC.save(). @return The fitted SPoC (mne.decoding.read_spoc). @since 3.0.0 */
[[nodiscard]] DSPSHARED_EXPORT Expected<SPoC> read_spoc(const std::filesystem::path& path);

/** @param[in] path   The .h5 file (replaced). @param[in] spoc   A fitted SPoC. @return Nothing, or the error. @since 3.0.0 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_spoc(const std::filesystem::path& path, const SPoC& spoc);

/**
 * Reads an SSD that mne.decoding.SSD.save() wrote (mne.decoding.read_ssd).
 *
 * @param[in] path   The .h5 file.
 *
 * @return The fitted SSD; Unsupported if it was fitted on a subset of the channels (picks) or with
 *         return_filtered, which MNE-CPP's SSD does not apply.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<SSD> read_ssd(const std::filesystem::path& path);

/** @param[in] path   The .h5 file (replaced). @param[in] ssd   A fitted SSD. @return Nothing, or the error. @since 3.0.0 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_ssd(const std::filesystem::path& path, const SSD& ssd);

/** @param[in] path   The .h5 file of mne.decoding.XdawnTransformer.save(). @return The xDAWN of each class (mne.decoding.read_xdawn_transformer). @since 3.0.0 */
[[nodiscard]] DSPSHARED_EXPORT Expected<XdawnTransformer> read_xdawn_transformer(const std::filesystem::path& path);

/** @param[in] path   The .h5 file (replaced). @param[in] xdawn   The xDAWN of each class. @return Nothing, or the error. @since 3.0.0 */
[[nodiscard]] DSPSHARED_EXPORT Expected<void> write_xdawn_transformer(const std::filesystem::path& path, const XdawnTransformer& xdawn);

} // namespace mne

#endif // DSP_DECODER_IO_H
