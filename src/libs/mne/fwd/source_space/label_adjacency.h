//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     label_adjacency.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Adjacency of cortical and volume labels in a source space, as mne.label_adjacency and
 *           mne.volume_label_adjacency.
 *
 * Two labels are adjacent when a source of one is the same as or a neighbour of a source of the other in the source
 * space: the triangles of the decimated surface (use_tris) for cortical labels, the six face neighbours of the grid for
 * volume labels (spatial_src_adjacency of MNE-Python). A label with a source is adjacent to itself.
 */

#ifndef FWD_LABEL_ADJACENCY_H
#define FWD_LABEL_ADJACENCY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/fwd/fwd_global.h>

#include <mne/base/error.h>
#include <mne/base/strong_index.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Label;
class SourceSpaces;

//=============================================================================================================
/**
 * @brief The adjacency of the volume labels of an atlas and their names (the result of mne.volume_label_adjacency).
 *
 * @snippet ex_bem_source_spaces/main.cpp volume_label_adjacency_usage
 *
 * label_adjacency() gives the adjacency of cortical labels:
 *
 * @snippet ex_bem_source_spaces/main.cpp label_adjacency_usage
 *
 * @since 3.0.0
 */
struct FWDSHARED_EXPORT VolumeLabelAdjacency
{
    Eigen::SparseMatrix<int> adjacency;                  /**< 1 where two labels are adjacent (labels x labels, symmetric). */
    std::vector<std::string> labels;                     /**< The labels of the rows, also those without a source. */
    std::vector<std::vector<mne::VertexIndex>> vertices; /**< The sources of each label: the grid vertices (vertno) whose nearest atlas voxel has the label. */
};

//=============================================================================================================
/**
 * The adjacency of cortical labels as mne.label_adjacency(labels, src): the labels' vertices used by the source space
 * of their hemisphere, adjacent along the triangles of the decimated surface (use_tris) of the sources.
 *
 * @param[in] labels   The labels, left or right hemisphere.
 * @param[in] src      The surface source space (left and right hemisphere) the labels are defined on.
 *
 * @return 1 where two labels are adjacent (labels x labels, symmetric), or why there is no adjacency (not two
 *         surface hemispheres, no decimated triangulation, sources outside it).
 *
 * @snippet ex_bem_source_spaces/main.cpp label_adjacency_usage
 *
 * @since 3.0.0
 */
FWDSHARED_EXPORT Expected<Eigen::SparseMatrix<int>> label_adjacency(const std::vector<Label>& labels, const SourceSpaces& src);

//=============================================================================================================
/**
 * The adjacency of the volume labels of a FreeSurfer atlas as mne.volume_label_adjacency(src, subject, subjects_dir,
 * aseg, labels): every source of the volume source space belongs to the label of the atlas voxel nearest to it, and
 * labels are adjacent where their sources are face neighbours in the grid.
 *
 * @param[in] src      The volume source space; made from the MRI of the atlas (same voxel grid).
 * @param[in] atlas    The atlas volume, e.g. subjects_dir/subject/mri/aparc+aseg.mgz (aseg="auto" of MNE-Python).
 * @param[in] labels   The names of the labels in FreeSurferColorLUT; empty for every label of the atlas, in the
 *                     order of their ids.
 *
 * @return The adjacency and the labels, or why there is none (not a volume source space, the atlas cannot be read
 *         or does not match the MRI of the source space, an unknown label).
 *
 * @since 3.0.0
 */
FWDSHARED_EXPORT Expected<VolumeLabelAdjacency> volume_label_adjacency(const SourceSpaces& src,
                                                                       const std::filesystem::path& atlas,
                                                                       const std::vector<std::string>& labels = {});

} // namespace mne

#endif // FWD_LABEL_ADJACENCY_H
