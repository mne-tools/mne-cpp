//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_morph_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_source_morph() and write_source_morph(): source morphs in MNE-Python's HDF5 format (TASK 29,
 *           T29.2).
 */

#ifndef INV_SOURCE_MORPH_IO_H
#define INV_SOURCE_MORPH_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_morph.h"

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

//=============================================================================================================
/**
 * Reads the source morph MNE-Python saved (morph.save, read by mne.read_source_morph): a surface morph (its
 * morph_mat with the vertices of both hemispheres), a volume morph saved with its matrix (vol_morph_mat, from
 * morph.compute_vol_morph_mat(); the vertices morphed from are those inuse) or a mixed one (both matrices, block by
 * block). SourceMorph::apply then morphs an estimate as MNE-Python's morph.apply(stc) does.
 *
 * A volume morph without vol_morph_mat holds only dipy's affine and SDR warps, which MNE-CPP does not evaluate:
 * Unsupported (compute_vol_morph_mat() before saving it in MNE-Python).
 *
 * @param[in] path   The -morph.h5 file.
 *
 * @return The morph; Unsupported for a volume morph without its matrix, Format for a file that is not a morph.
 *
 * @since 3.0.0
 */
[[nodiscard]] INVSHARED_EXPORT Expected<SourceMorph> read_source_morph(const std::filesystem::path& path);

/**
 * Writes @p morph as MNE-Python's SourceMorph.save does, so that mne.read_source_morph reads it back and its
 * apply() gives MNE-CPP's result: a surface morph as morph_mat, a volume morph as vol_morph_mat (with the grid
 * points of its source spaces as inuse; without dipy's warps).
 *
 * @param[in] path    The file (MNE-Python's name ends in -morph.h5).
 * @param[in] morph   A computed morph.
 *
 * @return Nothing, or InvalidArgument for a morph that is not computed or whose source spaces are unknown.
 *
 * @since 3.0.0
 */
[[nodiscard]] INVSHARED_EXPORT Expected<void> write_source_morph(const std::filesystem::path& path, const SourceMorph& morph);

} // namespace mne

#endif // INV_SOURCE_MORPH_IO_H
