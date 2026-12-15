//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_estimate_h5.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    read_source_estimate_h5() and write_source_estimate_h5(): source estimates in MNE-Python's HDF5
 *           format (stc.save(fname, ftype="h5"), TASK 29, T29.2).
 */

#ifndef INV_SOURCE_ESTIMATE_H5_H
#define INV_SOURCE_ESTIMATE_H5_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inv_global.h"
#include "source_estimate.h"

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
 * Reads a source estimate MNE-Python saved as HDF5 (stc.save(fname, ftype="h5"), read by
 * mne.read_source_estimate): a SourceEstimate, VectorSourceEstimate, VolSourceEstimate, VolVectorSourceEstimate,
 * MixedSourceEstimate or MixedVectorSourceEstimate. The estimate has the vertices of all source spaces in order
 * with their counts in spaceSizes, nVerticesLh for a surface or mixed one, sourceSpaceType from src_type and the
 * subject; a vector estimate has three rows per vertex (x, y, z), as VectorSourceEstimate.
 *
 * As MNE-Python, the vertices of each source space of a surface, mixed or discrete estimate are sorted, with
 * their rows; MNE-Python 1.13 sorts only the first two spaces and so drops the volume rows of a mixed estimate
 * with unsorted vertices (and fails for a discrete one), which MNE-CPP does not.
 *
 * @param[in] path   The -stc.h5 file.
 *
 * @return The estimate; Unsupported for complex data, Format for a file that is not a source estimate.
 *
 * @since 3.0.0
 */
[[nodiscard]] INVSHARED_EXPORT Expected<SourceEstimate> read_source_estimate_h5(const std::filesystem::path& path);

/**
 * Writes @p stc as MNE-Python's stc.save(fname, ftype="h5") does, so that mne.read_source_estimate reads it back
 * as the class of its kind (a vector estimate when it has three rows per vertex). The source spaces are
 * spaceSizes, or the two hemispheres of nVerticesLh, or one space for a volume or discrete estimate.
 *
 * @param[in] path   The file (MNE-Python's name ends in -stc.h5).
 * @param[in] stc    The estimate.
 *
 * @return Nothing, or InvalidArgument if the rows, vertices and source spaces do not agree.
 *
 * @since 3.0.0
 */
[[nodiscard]] INVSHARED_EXPORT Expected<void> write_source_estimate_h5(const std::filesystem::path& path, const SourceEstimate& stc);

} // namespace mne

#endif // INV_SOURCE_ESTIMATE_H5_H
