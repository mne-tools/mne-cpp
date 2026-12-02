//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     freesurfer_cor_reader.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February 2026
 * @brief    Reader for the legacy FreeSurfer COR-NNN per-slice volume layout (256 unsigned-char coronal slices on a 1 mm isotropic grid).
 *
 * COR is the directory-based volume format used by FreeSurfer
 * before MGH became the default. A subject's @c mri/T1 (and
 * historically @c mri/orig, @c mri/brain, ...) directory contains
 * 256 files named @c COR-001 through @c COR-256, each a flat
 * 65 536-byte (256×256 unsigned char) coronal slice. While
 * modern FreeSurfer prefers MGH, COR-format trees still appear
 * in legacy subject directories and in mne-c tutorial data, so
 * mne-cpp must read them to keep round-trip parity with the
 * original MNE C tooling.
 *
 * The reader fans the 256 files into an @ref mne::MRISlice vector
 * with the canonical coronal-to-surface-RAS coordinate transform:
 *
 * - Origin offset (mm): (128, -128, 128)
 * - Axis permutation:   x → -x,  y → z,  z → y
 *
 * which matches the convention emitted by @c make_cor_set() in
 * the original @c mne_make_cor_set C tool and is what every
 * downstream BEM / source-space builder in MNE-CPP expects.
 *
 * Ported from @c make_cor_set() in MNE C @c mne_make_cor_set
 * by Matti Hamalainen.
 */

#ifndef MRI_FREESURFER_COR_READER_H
#define MRI_FREESURFER_COR_READER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mri_global.h"
#include "mri_volume.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Stateless reader for the FreeSurfer COR-NNN directory layout.
 *
 * Walks a @c mri/T1 (or @c mri/orig, @c mri/brain, …) directory, loads
 * the 256 @c COR-001 … @c COR-256 flat 256×256 unsigned-char coronal
 * slice files, and assembles them into an @ref MRIVolume with the per-slice
 * coordinate transform (slice→surface RAS) the rest of mne_mri expects.
 * The class exposes only @c static methods --- there is no per-instance
 * state, the caller supplies the directory path and an output volume.
 *
 * Ported from @c make_cor_set() in MNE C @c mne_make_cor_set by Matti
 * Hamalainen.
 *
 * @snippet ex_mri/main.cpp freesurfer_cor_reader_read
 */
class MRISHARED_EXPORT FreeSurferCORReader
{
public:
    //=========================================================================================================
    /**
     * Reads COR slice files from a directory.
     *
     * Expects files named COR-001 through COR-256, each containing
     * 256×256 unsigned char pixel data.
     *
     * @param[in]  dir      Path to the directory containing COR-NNN files.
     * @param[out] slices   Vector of MRISlice structures to populate.
     * @param[in]  verbose  If true, print progress information.
     *
     * @return True on success, false on error.
     */
    static bool read(const std::string& dir,
                     std::vector<MRISlice>& slices,
                     bool verbose = false);
};

} // namespace mne

#endif // MRI_FREESURFER_COR_READER_H
