//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     label_adjacency.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of label_adjacency() and volume_label_adjacency().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "label_adjacency.h"

#include "source_space_hemisphere.h"
#include "source_spaces.h"

#include <mne/base/string_utils.h>
#include <mne/fs/atlas_lookup.h>
#include <mne/fs/label.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <set>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;

namespace
{

//=============================================================================================================
/**
 * The 0/1 adjacency of labels whose sources are given per source (the labels each source belongs to) and the
 * neighbouring sources (pairs of sources): labels sharing a source or holding neighbours are adjacent.
 */
Eigen::SparseMatrix<int> adjacency_of(Index nLabels,
                                      const std::vector<std::vector<int>>& labelsOfSource,
                                      const std::vector<std::pair<int, int>>& neighbours)
{
    std::set<std::pair<int, int>> pairs;
    const auto link = [&pairs](const std::vector<int>& a, const std::vector<int>& b) {
        for (const int i : a) {
            for (const int j : b) {
                pairs.emplace(i, j);
                pairs.emplace(j, i);
            }
        }
    };
    for (const std::vector<int>& labels : labelsOfSource) {
        link(labels, labels);
    }
    for (const auto& [a, b] : neighbours) {
        link(labelsOfSource[static_cast<std::size_t>(a)], labelsOfSource[static_cast<std::size_t>(b)]);
    }
    std::vector<Eigen::Triplet<int>> triplets;
    triplets.reserve(pairs.size());
    for (const auto& [i, j] : pairs) {
        triplets.emplace_back(i, j, 1);
    }
    Eigen::SparseMatrix<int> adjacency(nLabels, nLabels);
    adjacency.setFromTriplets(triplets.begin(), triplets.end());
    return adjacency;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<Eigen::SparseMatrix<int>> mne::label_adjacency(const std::vector<Label>& labels, const SourceSpaces& src)
{
    if (src.size() != 2 || src.hemisphereAt(0) == nullptr || src.hemisphereAt(1) == nullptr) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "label_adjacency: the source space must have a left and a right surface hemisphere"));
    }
    // Sources numbered as in the source space: the left hemisphere's, then the right one's, in the order of vertno
    std::vector<std::map<int, int>> sourceOf(2);
    std::vector<std::pair<int, int>> neighbours;
    int offset = 0;
    for (int h = 0; h < 2; ++h) {
        const SourceSpaceHemisphere& hemisphere = *src.hemisphereAt(h);
        if (hemisphere.type != MNE_SOURCE_SPACE_SURFACE || hemisphere.use_itris.rows() == 0) {
            return std::unexpected(Error(ErrorCode::InvalidArgument,
                                         "label_adjacency: the source space has no decimated triangulation (use_tris); adjacency needs an ico or oct surface source space"));
        }
        std::set<int> used;
        for (Index t = 0; t < hemisphere.use_itris.rows(); ++t) {
            for (Index c = 0; c < 3; ++c) {
                used.insert(hemisphere.use_itris(t, c));
            }
        }
        for (std::size_t k = 0; k < hemisphere.vertno.size(); ++k) {
            const int vertex = hemisphere.vertno[k].value();
            if (!used.contains(vertex)) {
                return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("label_adjacency: source vertex {} is not in the decimated triangulation", vertex)));
            }
            sourceOf[static_cast<std::size_t>(h)][vertex] = offset + static_cast<int>(k);
        }
        // The edges of the triangles whose ends are sources (the adjacency of mne.spatial_src_adjacency)
        for (Index t = 0; t < hemisphere.use_itris.rows(); ++t) {
            for (Index c = 0; c < 3; ++c) {
                const auto a = sourceOf[static_cast<std::size_t>(h)].find(hemisphere.use_itris(t, c));
                const auto b = sourceOf[static_cast<std::size_t>(h)].find(hemisphere.use_itris(t, (c + 1) % 3));
                if (a != sourceOf[static_cast<std::size_t>(h)].end() && b != sourceOf[static_cast<std::size_t>(h)].end()) {
                    neighbours.emplace_back(a->second, b->second);
                }
            }
        }
        offset += static_cast<int>(hemisphere.vertno.size());
    }
    std::vector<std::vector<int>> labelsOfSource(static_cast<std::size_t>(offset));
    for (std::size_t l = 0; l < labels.size(); ++l) {
        const Label& label = labels[l];
        if (label.hemi != 0 && label.hemi != 1) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("label_adjacency: label {} belongs to no hemisphere", label.name)));
        }
        const std::map<int, int>& sources = sourceOf[static_cast<std::size_t>(label.hemi)];
        for (Index v = 0; v < label.vertices.size(); ++v) {
            if (const auto source = sources.find(label.vertices(v)); source != sources.end()) {
                std::vector<int>& of = labelsOfSource[static_cast<std::size_t>(source->second)];
                if (std::ranges::find(of, static_cast<int>(l)) == of.end()) {
                    of.push_back(static_cast<int>(l));
                }
            }
        }
    }
    return adjacency_of(static_cast<Index>(labels.size()), labelsOfSource, neighbours);
}

//=============================================================================================================

Expected<VolumeLabelAdjacency> mne::volume_label_adjacency(const SourceSpaces& src, const std::filesystem::path& atlas, const std::vector<std::string>& labels)
{
    const SourceSpaceHemisphere* volume = src.size() == 1 ? src.hemisphereAt(0) : nullptr;
    if (volume == nullptr || volume->type != MNE_SOURCE_SPACE_VOLUME || !volume->voxel_surf_RAS_t || volume->voxel_surf_RAS_t->empty()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "volume_label_adjacency: the source space must be one volume source space with its voxel grid"));
    }
    AtlasLookup lookup;
    if (!lookup.load(atlas)) {
        return std::unexpected(Error(ErrorCode::Io, std::format("volume_label_adjacency: cannot read the atlas {}", utf8_from_path(atlas))));
    }
    // The atlas must be on the voxels of the MRI the source space was made from
    const Eigen::Matrix4d atlasToMri = [&lookup] {
        Eigen::Matrix4d t = lookup.voxel_to_surface_ras();
        t.block<3, 4>(0, 0) /= 1000.0;
        return t;
    }();
    if (!volume->MRI_voxel_surf_RAS_t || volume->MRI_voxel_surf_RAS_t->empty()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "volume_label_adjacency: the source space was made without an MRI, its sources cannot be placed in an atlas"));
    }
    if ((volume->MRI_voxel_surf_RAS_t->trans.cast<double>() - atlasToMri).cwiseAbs().maxCoeff() > 1e-6) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "volume_label_adjacency: the voxels of the atlas are not those of the MRI of the source space"));
    }
    const Eigen::Vector3i dims = lookup.dimensions();
    if (dims(0) != volume->MRI_vol_dims[0] || dims(1) != volume->MRI_vol_dims[1] || dims(2) != volume->MRI_vol_dims[2]) {
        return std::unexpected(Error(ErrorCode::InvalidArgument,
                                     std::format("volume_label_adjacency: the atlas has {} x {} x {} voxels, the MRI of the source space {} x {} x {}",
                                                 dims(0),
                                                 dims(1),
                                                 dims(2),
                                                 volume->MRI_vol_dims[0],
                                                 volume->MRI_vol_dims[1],
                                                 volume->MRI_vol_dims[2])));
    }

    // The labels: those named, or every label of the atlas FreeSurferColorLUT knows, in the order of their ids
    VolumeLabelAdjacency out;
    std::vector<int> ids;
    if (labels.empty()) {
        for (const int id : lookup.label_ids()) {
            if (const std::string name = AtlasLookup::label_name(id); !name.empty()) {
                out.labels.push_back(name);
                ids.push_back(id);
            }
        }
    } else {
        for (const std::string& name : labels) {
            const std::optional<int> id = AtlasLookup::label_id(name);
            if (!id) {
                return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("volume_label_adjacency: {} is no label of FreeSurferColorLUT", name)));
            }
            out.labels.push_back(name);
            ids.push_back(*id);
        }
    }

    // Each source in the label of the atlas voxel nearest to it (MNE-Python's _get_atlas_values)
    const int nx = volume->vol_dims[0];
    const int ny = volume->vol_dims[1];
    const int nz = volume->vol_dims[2];
    const Eigen::Matrix4d gridToMri = volume->voxel_surf_RAS_t->trans.cast<double>();
    const Eigen::Matrix4d mriToAtlas = atlasToMri.inverse();
    std::map<int, int> sourceOf;
    for (std::size_t k = 0; k < volume->vertno.size(); ++k) {
        sourceOf[volume->vertno[k].value()] = static_cast<int>(k);
    }
    std::vector<std::vector<int>> labelsOfSource(volume->vertno.size());
    out.vertices.resize(ids.size());
    for (std::size_t k = 0; k < volume->vertno.size(); ++k) {
        const int flat = volume->vertno[k].value();
        const Eigen::Vector4d grid(flat % nx, (flat / nx) % ny, flat / (nx * ny), 1.0);
        const Eigen::Vector4d voxel = mriToAtlas * (gridToMri * grid);
        bool inside = true;
        Eigen::Vector3i nearest;
        for (Index c = 0; c < 3; ++c) {
            inside = inside && voxel(c) >= -0.5 && voxel(c) < static_cast<double>(dims(c)) - 0.5;
            nearest(c) = static_cast<int>(std::nearbyint(voxel(c)));
        }
        const std::optional<int> id = inside ? lookup.label_id_at_voxel(nearest) : std::nullopt;
        if (!id) {
            continue;
        }
        for (std::size_t l = 0; l < ids.size(); ++l) {
            if (ids[l] == *id) {
                labelsOfSource[k].push_back(static_cast<int>(l));
                out.vertices[l].push_back(volume->vertno[k]);
            }
        }
    }
    // Face neighbours in the grid of the source space (sklearn's grid_to_graph of the mask of the sources)
    std::vector<std::pair<int, int>> neighbours;
    for (const auto& [flat, source] : sourceOf) {
        const int x = flat % nx;
        const int y = (flat / nx) % ny;
        const int z = flat / (nx * ny);
        for (const auto& [step, ok] : {std::pair{1, x + 1 < nx}, std::pair{nx, y + 1 < ny}, std::pair{nx * ny, z + 1 < nz}}) {
            if (ok) {
                if (const auto other = sourceOf.find(flat + step); other != sourceOf.end()) {
                    neighbours.emplace_back(source, other->second);
                }
            }
        }
    }
    out.adjacency = adjacency_of(static_cast<Index>(ids.size()), labelsOfSource, neighbours);
    return out;
}
