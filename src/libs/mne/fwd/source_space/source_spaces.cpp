//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     source_spaces.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     July 2012
 * @brief    Implementation of @ref mne::SourceSpaces.
 *
 * Defines whole-file FIFF readers that iterate every
 * @c FIFFB_MNE_SOURCE_SPACE block under the root @c FIFFB_MNE block and
 * delegate the per-space parsing to @ref SourceSpace::read. Also
 * implements iteration helpers used by @ref Forward to find
 * the matching source space for a given leadfield column.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_spaces.h"
#include <mne/base/placement_issue.h>

#include "nearest_source.h"
#include <mne/base/log.h>
#include <mne/math/linalg.h>
#include <mne/fs/label.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_trans_io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <format>
#include <memory>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

namespace
{

using mne::ErrorCode;
using mne::Expected;
using mne::fail;

Expected<SourceSpaceHemisphere> read_source_space(FIFFStream& stream, const std::shared_ptr<FIFFDirNode>& p_Tree, const std::string& name)
{
    SourceSpaceHemisphere p_Hemisphere;

    std::optional<FIFFTag> t_pTag;

    //=====================================================================
    // Surface unless the file says otherwise, as in MNE-Python
    if (t_pTag = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_TYPE); t_pTag)
        p_Hemisphere.type = *t_pTag->to_int();
    else
        p_Hemisphere.type = FIFFV_MNE_SPACE_SURFACE;

    //=====================================================================
    if (t_pTag = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_ID); !t_pTag)
        p_Hemisphere.id = FIFFV_MNE_SURF_UNKNOWN;
    else
        p_Hemisphere.id = *t_pTag->to_int();


    //=====================================================================
    if (t_pTag = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NPOINTS); !t_pTag) {
        return fail(ErrorCode::Format, "a source space in {} has no vertex count", name);
    }
    p_Hemisphere.np = *t_pTag->to_int();

    //=====================================================================
    if (t_pTag = p_Tree->find_tag(stream, FIFF_BEM_SURF_NTRI); !t_pTag) {
        if (t_pTag = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NTRI); !t_pTag)
            p_Hemisphere.ntri = 0;
        else
            p_Hemisphere.ntri = *t_pTag->to_int();
    } else {
        p_Hemisphere.ntri = *t_pTag->to_int();
    }

    //=====================================================================
    if (t_pTag = p_Tree->find_tag(stream, FIFF_MNE_COORD_FRAME); !t_pTag) {
        return fail(ErrorCode::Format, "a source space in {} has no coordinate frame", name);
    }
    p_Hemisphere.coord_frame = *t_pTag->to_int();

    // The subject the source space was made for (MNE-Python's subject_his_id)
    if (t_pTag = p_Tree->find_tag(stream, FIFF_SUBJ_HIS_ID); t_pTag) {
        p_Hemisphere.subject = t_pTag->to_string();
    }

    //=====================================================================
    //
    //   Vertices, normals, and triangles
    //
    if (t_pTag = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_POINTS); !t_pTag) {
        return fail(ErrorCode::Format, "a source space in {} has no vertices", name);
    }

    p_Hemisphere.rr = t_pTag->to_float_matrix().transpose();
    std::int32_t rows_rr = p_Hemisphere.rr.rows();

    if (rows_rr != p_Hemisphere.np) {
        return fail(ErrorCode::Format, "a source space in {} has a vertex count that does not match its vertices", name);
    }

    //=====================================================================
    if (t_pTag = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NORMALS); !t_pTag) {
        return fail(ErrorCode::Format, "a source space in {} has no vertex normals", name);
    }

    p_Hemisphere.nn = t_pTag->to_float_matrix().transpose();
    std::int32_t rows_nn = p_Hemisphere.nn.rows();

    if (rows_nn != p_Hemisphere.np) {
        return fail(ErrorCode::Format, "a source space in {} has a normal count that does not match its vertices", name);
    }

    //=====================================================================
    if (p_Hemisphere.ntri > 0) {
        if (t_pTag = p_Tree->find_tag(stream, FIFF_BEM_SURF_TRIANGLES); !t_pTag) {
            if (t_pTag = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_TRIANGLES); !t_pTag) {
                return fail(ErrorCode::Format, "a source space in {} has no triangles", name);
            } else {
                p_Hemisphere.itris = t_pTag->to_int_matrix().transpose();
                p_Hemisphere.itris.array() -= 1; //0 based indizes
            }
        } else {
            p_Hemisphere.itris = t_pTag->to_int_matrix().transpose();
            p_Hemisphere.itris.array() -= 1; //0 based indizes
        }
        if (p_Hemisphere.itris.rows() != p_Hemisphere.ntri) {
            return fail(ErrorCode::Format, "a source space in {} has a triangle count that does not match its triangles", name);
        }
    } else {
        p_Hemisphere.itris.resize(0, 3);
    }

    //
    //   Which vertices are active
    //
    if (t_pTag = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NUSE); !t_pTag) {
        p_Hemisphere.nuse = 0;
        p_Hemisphere.inuse = VectorXi::Zero(p_Hemisphere.nuse);
        p_Hemisphere.vertno.clear();
    } else {
        p_Hemisphere.nuse = *t_pTag->to_int();
        if (t_pTag = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_SELECTION); !t_pTag) {
            return fail(ErrorCode::Format, "a source space in {} has no source selection", name);
        }
        p_Hemisphere.inuse = VectorXi(Map<const VectorXi>(t_pTag->to_int(), t_pTag->size() / 4, 1)); //use copy constructor, for the sake of easy memory management

        if (p_Hemisphere.inuse.rows() != p_Hemisphere.np) {
            return fail(ErrorCode::Format, "a source space in {} has a selection that does not match its vertices", name);
        }
        // As many vertices as nuse: those in use first, zeros where the selection has fewer
        p_Hemisphere.vertno.assign(static_cast<std::size_t>(std::max(p_Hemisphere.nuse, 0)), VertexIndex(0));
        std::size_t pp = 0;
        for (int p = 0; p < p_Hemisphere.np && pp < p_Hemisphere.vertno.size(); ++p) {
            if (p_Hemisphere.inuse(p) == 1) {
                p_Hemisphere.vertno[pp] = VertexIndex(p);
                ++pp;
            }
        }
    }

    //
    //   Use triangulation
    //
    std::optional<FIFFTag> t_pTag1;
    std::optional<FIFFTag> t_pTag2;
    t_pTag1 = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NUSE_TRI);
    t_pTag2 = t_pTag1 ? p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_USE_TRIANGLES) : std::nullopt;
    if (!t_pTag1 || !t_pTag2) {
        MatrixX3i p_defaultMatrix;
        p_Hemisphere.nuse_tri = 0;
        p_Hemisphere.use_itris = p_defaultMatrix;
    } else {
        p_Hemisphere.nuse_tri = *t_pTag1->to_int();
        p_Hemisphere.use_itris = t_pTag2->to_int_matrix().transpose();
        p_Hemisphere.use_itris.array() -= 1; //0 based indizes
    }

    //
    //   Patch-related information
    //
    t_pTag1 = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NEAREST);
    t_pTag2 = t_pTag1 ? p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_NEAREST_DIST) : std::nullopt;
    if (!t_pTag1 || !t_pTag2) {
        p_Hemisphere.nearest.clear();
    } else {
        //res.nearest = tag1.data + 1;
        VectorXi nearestIdx = VectorXi(Map<const VectorXi>(t_pTag1->to_int(), t_pTag1->size() / 4, 1));
        VectorXd nearestDist = VectorXd((Map<const VectorXf>(t_pTag2->to_float(), t_pTag2->size() / 4, 1)).cast<double>());
        p_Hemisphere.setNearestData(nearestIdx, nearestDist);
    }

    //    patch_info(p_Hemisphere.nearest, p_Hemisphere.pinfo);
    if (p_Hemisphere.compute_patch_info())
        Log::info("\tPatch information added...");
    //
    // Distances
    //
    t_pTag1 = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_DIST);
    t_pTag2 = t_pTag1 ? p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_DIST_LIMIT) : std::nullopt;
    if (!t_pTag1 || !t_pTag2) {
        p_Hemisphere.dist = FIFFSparseMatrix();
        p_Hemisphere.dist_limit = 0;
    } else {
        auto dist_lower = FIFFSparseMatrix::fiff_get_float_sparse_matrix(*t_pTag1);
        if (dist_lower) {
            auto dist_full = dist_lower->mne_add_upper_triangle_rcs();
            if (dist_full) {
                p_Hemisphere.dist = std::move(*dist_full);
            }
        }
        p_Hemisphere.dist_limit = *t_pTag2->to_float(); //ToDo Check if this is realy always a float and not a matrix
    }

    //
    // The voxel grid of a volume source space and the MRI it was made from (src_mri_t, shape, vox_mri_t, mri_width,
    // mri_height, mri_depth of MNE-Python); the interpolator into the MRI is not read
    //
    if (Expected<mne::Transform> grid = read_trans(stream, p_Tree, FIFFV_MNE_COORD_MRI_VOXEL, FIFFV_MNE_COORD_SURFACE_RAS)) {
        p_Hemisphere.voxel_surf_RAS_t = *grid;
    }
    if (t_pTag1 = p_Tree->find_tag(stream, FIFF_MNE_SOURCE_SPACE_VOXEL_DIMS); t_pTag1 && t_pTag1->size() >= 12) {
        for (int c = 0; c < 3; ++c) {
            p_Hemisphere.vol_dims[c] = t_pTag1->to_int()[c];
        }
    }
    if (const std::vector<std::shared_ptr<FIFFDirNode>> mris = p_Tree->dir_tree_find(FIFFB_MNE_PARENT_MRI_FILE); !mris.empty()) {
        if (t_pTag1 = mris[0]->find_tag(stream, FIFF_MNE_FILE_NAME); t_pTag1) {
            p_Hemisphere.MRI_volume = t_pTag1->to_string();
        }
        if (Expected<mne::Transform> mri = read_trans(stream, mris[0], FIFFV_MNE_COORD_MRI_VOXEL, FIFFV_MNE_COORD_SURFACE_RAS)) {
            p_Hemisphere.MRI_voxel_surf_RAS_t = *mri;
        }
        if (Expected<mne::Transform> ras = read_trans(stream, mris[0], FIFFV_MNE_COORD_SURFACE_RAS, FIFFV_MNE_COORD_RAS)) {
            p_Hemisphere.MRI_surf_RAS_RAS_t = *ras;
        }
        const int kinds[3] = {FIFF_MRI_WIDTH, FIFF_MRI_HEIGHT, FIFF_MRI_DEPTH};
        for (int c = 0; c < 3; ++c) {
            if (t_pTag1 = mris[0]->find_tag(stream, kinds[c]); t_pTag1) {
                p_Hemisphere.MRI_vol_dims[c] = *t_pTag1->to_int();
            }
        }
    }

    return p_Hemisphere;
}

//=============================================================================================================

} // namespace

//=============================================================================================================

SourceSpaces::SourceSpaces()
{
}

//=============================================================================================================

SourceSpaces::SourceSpaces(const SourceSpaces& p_MNESourceSpaces)
{
    m_sourceSpaces.reserve(p_MNESourceSpaces.m_sourceSpaces.size());
    for (const auto& sp : p_MNESourceSpaces.m_sourceSpaces)
        m_sourceSpaces.push_back(sp->clone());
}

//=============================================================================================================

SourceSpaces& SourceSpaces::operator=(const SourceSpaces& other)
{
    if (this != &other) {
        SourceSpaces copy(other);
        m_sourceSpaces = std::move(copy.m_sourceSpaces);
    }
    return *this;
}

//=============================================================================================================

SourceSpaces::SourceSpaces(const std::filesystem::path& path)
: SourceSpaces(read(path).value())
{
}

//=============================================================================================================

SourceSpaces::~SourceSpaces()
{
}

//=============================================================================================================

void SourceSpaces::clear()
{
    m_sourceSpaces.clear();
}

//=============================================================================================================

void SourceSpaces::append(const SourceSpace& space)
{
    m_sourceSpaces.push_back(space.clone());
}

//=============================================================================================================

std::vector<std::vector<VertexIndex>> SourceSpaces::get_vertno() const
{
    std::vector<std::vector<VertexIndex>> p_vertices;
    p_vertices.reserve(m_sourceSpaces.size());
    for (const auto& space : m_sourceSpaces)
        p_vertices.push_back(space->vertno);
    return p_vertices;
}

//=============================================================================================================

std::vector<VertexIndex> SourceSpaces::all_vertices() const
{
    std::vector<VertexIndex> vertices;
    std::size_t count = 0;
    for (const auto& space : m_sourceSpaces) {
        count += space->vertno.size();
    }
    vertices.reserve(count);
    for (const auto& space : m_sourceSpaces) {
        vertices.insert(vertices.end(), space->vertno.begin(), space->vertno.end());
    }
    return vertices;
}

//=============================================================================================================

std::vector<std::vector<VertexIndex>> SourceSpaces::label_src_vertno_sel(const Label& p_label, std::vector<SourceIndex>& src_sel) const
{
    std::vector<std::vector<VertexIndex>> vertno(2);
    src_sel.clear();
    if (p_label.hemi != 0 && p_label.hemi != 1) {
        Log::warning("Unknown hemisphere type\n");
        return vertno;
    }
    // The label's vertices among the sources of its hemisphere; the sources of the right one follow the left ones
    const auto hemi = static_cast<std::size_t>(p_label.hemi);
    const auto vertices = index_values<std::vector<int>>(m_sourceSpaces[hemi]->vertno);
    mne::Vector<int> selection;
    const auto selected = Linalg::intersect(vertices, {p_label.vertices.data(), static_cast<std::size_t>(p_label.vertices.size())}, selection);
    vertno[hemi] = make_indices<VertexIndex>(selected);
    const int offset = p_label.hemi == 1 ? static_cast<int>(this->m_sourceSpaces[0]->vertno.size()) : 0;
    src_sel.reserve(selection.size());
    for (const int source : selection.view()) {
        src_sel.emplace_back(source + offset);
    }
    return vertno;
}

//=============================================================================================================

SourceSpaces SourceSpaces::pick_regions(const std::vector<Label>& p_qListLabels) const
{
    SourceSpaces selectedSrc(*this);

    for (std::int32_t h = 0; h < 2; ++h) {
        auto& srcSpace = *selectedSrc.m_sourceSpaces[h];
        const auto& origSpace = *this->m_sourceSpaces[h];
        auto* selHemi = dynamic_cast<SourceSpaceHemisphere*>(&srcSpace);
        auto* origHemi = dynamic_cast<const SourceSpaceHemisphere*>(&origSpace);

        const auto vertices = index_values<std::vector<int>>(origSpace.vertno);
        std::vector<int> selectedSources;
        for (const auto& label : p_qListLabels) {
            if (label.hemi == h) {
                mne::Vector<int> currentSelection;
                Linalg::intersect(vertices, {label.vertices.data(), static_cast<std::size_t>(label.vertices.size())}, currentSelection);
                const auto sources = currentSelection.view();
                selectedSources.insert(selectedSources.end(), sources.begin(), sources.end());
            }
        }

        Linalg::sort<int>(selectedSources, false);

        std::vector<int> newVertno(selectedSources.size());
        srcSpace.inuse = VectorXi::Zero(srcSpace.np);

        for (std::size_t i = 0; i < selectedSources.size(); ++i) {
            newVertno[i] = vertices[static_cast<std::size_t>(selectedSources[i])];
            srcSpace.inuse[newVertno[i]] = 1;
        }

        srcSpace.nuse = static_cast<int>(selectedSources.size());
        srcSpace.vertno = make_indices<VertexIndex>(newVertno);

        //
        // Tris
        //
        VectorXi idx_select = VectorXi::Zero(origSpace.use_itris.rows());
        for (std::int32_t i = 0; i < 3; ++i) {
            const VectorXi tri_dim = origSpace.use_itris.col(i);
            mne::Vector<int> idx_dim;
            Linalg::intersect({tri_dim.data(), static_cast<std::size_t>(tri_dim.size())}, newVertno, idx_dim);

            for (const int triangle : idx_dim.view())
                idx_select[triangle] = 1;
        }

        std::int32_t countSel = 0;
        for (std::int32_t i = 0; i < idx_select.size(); ++i)
            if (idx_select[i] == 1)
                ++countSel;

        srcSpace.nuse_tri = countSel;

        MatrixX3i use_tris_new(countSel, 3);
        MatrixX3d use_tri_cent_new(countSel, 3);
        MatrixX3d use_tri_nn_new(countSel, 3);
        VectorXd use_tri_area_new(countSel);

        countSel = 0;
        for (std::int32_t i = 0; i < idx_select.size(); ++i) {
            if (idx_select[i] == 1) {
                use_tris_new.row(countSel) = origSpace.use_itris.row(i);
                if (origHemi && selHemi) {
                    use_tri_cent_new.row(countSel) = origHemi->use_tri_cent.row(i);
                    use_tri_nn_new.row(countSel) = origHemi->use_tri_nn.row(i);
                    use_tri_area_new[countSel] = origHemi->use_tri_area[i];
                }
                ++countSel;
            }
        }

        srcSpace.use_itris = use_tris_new;
        if (selHemi) {
            selHemi->use_tri_cent = use_tri_cent_new;
            selHemi->use_tri_nn = use_tri_nn_new;
            selHemi->use_tri_area = use_tri_area_new;
            // patch_inds is indexed by used source, so it must follow the selection
            if (origHemi && origHemi->patch_inds.size() == origSpace.nuse) {
                selHemi->patch_inds.resize(srcSpace.nuse);
                for (std::size_t i = 0; i < selectedSources.size(); ++i)
                    selHemi->patch_inds[i] = origHemi->patch_inds[selectedSources[i]];
            }
        }
    }

    return selectedSrc;
}

//=============================================================================================================

Expected<SourceSpaces> SourceSpaces::read(const std::filesystem::path& path, bool add_geom)
{
    auto stream = FIFFStream::open(path);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    return read(*stream, add_geom);
}

//=============================================================================================================

Expected<SourceSpaces> SourceSpaces::read(FIFFStream& stream, bool add_geom)
{
    const std::string name = stream.stream_name();
    if (!stream.is_open() && !stream.open()) {
        return fail(ErrorCode::Io, "cannot open {}", name);
    }
    const std::vector<std::shared_ptr<FIFFDirNode>> nodes = stream.dirtree()->dir_tree_find(FIFFB_MNE_SOURCE_SPACE);
    if (nodes.empty()) {
        return fail(ErrorCode::NotFound, "no source spaces in {}", name);
    }

    SourceSpaces spaces;
    spaces.m_sourceSpaces.reserve(nodes.size());
    for (const std::shared_ptr<FIFFDirNode>& node : nodes) {
        auto hemisphere = read_source_space(stream, node, name);
        if (!hemisphere) {
            return std::unexpected(hemisphere.error());
        }
        if (add_geom) {
            hemisphere->complete_source_space_info();
        }
        spaces.m_sourceSpaces.push_back(std::make_shared<SourceSpaceHemisphere>(std::move(*hemisphere)));
    }
    Log::info("\t{} source spaces read", nodes.size());
    return spaces;
}

//=============================================================================================================

Expected<void> SourceSpaces::write(const std::filesystem::path& path) const
{
    auto stream = FIFFStream::start_file(path);
    if (!stream) {
        return fail(ErrorCode::Io, "cannot write {}", utf8_from_path(path));
    }
    write_to_stream(*stream);
    stream->end_file();
    return {};
}

//=============================================================================================================

bool SourceSpaces::transform_source_space_to(fiff_int_t dest, mne::Transform& trans)
{
    for (size_t k = 0; k < this->m_sourceSpaces.size(); ++k) {
        auto* hemi = dynamic_cast<SourceSpaceHemisphere*>(m_sourceSpaces[k].get());
        if (hemi) {
            if (!hemi->transform_hemisphere_to(dest, trans)) {
                Log::warning("{} Could not transform source space.", mne::placement_issue_tag(mne::PlacementIssue::FrameMismatch));
                return false;
            }
        }
    }
    return true;
}

//=============================================================================================================

void SourceSpaces::write_to_stream(FIFFStream& stream) const
{
    for (size_t h = 0; h < m_sourceSpaces.size(); ++h) {
        Log::info("\tWrite a source space... ");
        stream.start_block(FIFFB_MNE_SOURCE_SPACE);
        const auto* hemi = dynamic_cast<const SourceSpaceHemisphere*>(m_sourceSpaces[h].get());
        if (hemi)
            hemi->writeToStream(stream);
        stream.end_block(FIFFB_MNE_SOURCE_SPACE);
        Log::info("[done]\n");
    }
    Log::info("\t{} source spaces written\n", m_sourceSpaces.size());
}

//=============================================================================================================

SourceSpace& SourceSpaces::operator[](std::int32_t idx)
{
    if (idx >= 0 && static_cast<std::int32_t>(m_sourceSpaces.size()) > idx)
        return *m_sourceSpaces[idx];
    else {
        Log::warning("Warning: Index out of bound! Returning last element.");
        return *m_sourceSpaces.back();
    }
}

//=============================================================================================================

const SourceSpace& SourceSpaces::operator[](std::int32_t idx) const
{
    if (idx >= 0 && static_cast<std::int32_t>(m_sourceSpaces.size()) > idx)
        return *m_sourceSpaces[idx];
    else {
        Log::warning("Warning: Index out of bound! Returning last element.");
        return *m_sourceSpaces.back();
    }
}

//=============================================================================================================

SourceSpace& SourceSpaces::operator[](std::string_view idt)
{
    if (idt.compare("lh") == 0)
        return *m_sourceSpaces[0];
    else if (idt.compare("rh") == 0)
        return *m_sourceSpaces[1];
    else {
        Log::warning("Warning: Identifier is not 'lh' or 'rh'! Returning 'lh'.");
        return *m_sourceSpaces[0];
    }
}

//=============================================================================================================

const SourceSpace& SourceSpaces::operator[](std::string_view idt) const
{
    if (idt.compare("lh") == 0)
        return *m_sourceSpaces[0];
    else if (idt.compare("rh") == 0)
        return *m_sourceSpaces[1];
    else {
        Log::warning("Warning: Identifier is not 'lh' or 'rh'! Returning 'lh'.");
        return *m_sourceSpaces[0];
    }
}

//=============================================================================================================

SourceSpaceHemisphere* SourceSpaces::hemisphereAt(std::int32_t idx)
{
    if (idx >= 0 && idx < static_cast<std::int32_t>(m_sourceSpaces.size()))
        return dynamic_cast<SourceSpaceHemisphere*>(m_sourceSpaces[idx].get());
    return nullptr;
}

//=============================================================================================================

const SourceSpaceHemisphere* SourceSpaces::hemisphereAt(std::int32_t idx) const
{
    if (idx >= 0 && idx < static_cast<std::int32_t>(m_sourceSpaces.size()))
        return dynamic_cast<const SourceSpaceHemisphere*>(m_sourceSpaces[idx].get());
    return nullptr;
}

//=============================================================================================================

int SourceSpaces::hemiOf(std::int32_t idx) const
{
    const SourceSpaceHemisphere* hemisphere = hemisphereAt(idx);
    if (!hemisphere) {
        return -1;
    }
    if (hemisphere->id == FIFFV_MNE_SURF_LEFT_HEMI) {
        return 0;
    }
    if (hemisphere->id == FIFFV_MNE_SURF_RIGHT_HEMI) {
        return 1;
    }
    return idx == 0 ? 0 : 1;
}

//=============================================================================================================

Expected<SourceLocation> SourceSpaces::locate(SourceIndex source) const
{
    int first = 0;
    for (std::int32_t space = 0; space < size(); ++space) {
        const auto count = static_cast<int>(m_sourceSpaces[static_cast<std::size_t>(space)]->vertno.size());
        if (source.value() < first || source.value() >= first + count) {
            first += count;
            continue;
        }
        const SourceSpaceHemisphere* hemisphere = hemisphereAt(space);
        if (!hemisphere || hemiOf(space) < 0) {
            return fail(ErrorCode::InvalidArgument, "source {} lies in source space {}, which is not a surface hemisphere", source, space);
        }
        SourceLocation location;
        location.hemi = hemiOf(space);
        location.space = space;
        location.index = SourceIndex(source.value() - first);
        const auto vertex = hemisphere->sourceVertex(location.index);
        if (!vertex) {
            return std::unexpected(vertex.error());
        }
        location.vertex = *vertex;
        location.position = Position(hemisphere->rr.row(location.vertex.value()).transpose(), hemisphere->coord_frame);
        const char* hemiName = location.hemi == 0 ? "lh" : "rh";
        if (hemisphere->isClustered()) {
            const ForwardClusterInfo& clusters = hemisphere->cluster_info;
            const auto k = static_cast<std::size_t>(location.index.value());
            if (k >= clusters.clusterVertnos.size() || clusters.clusterVertnos[k].empty()) {
                return fail(ErrorCode::InvalidArgument, "cluster {} of the {} hemisphere has no vertices", k, hemiName);
            }
            location.vertices = clusters.clusterVertnos[k];
            if (k < clusters.clusterLabelIds.size()) {
                location.label = clusters.clusterLabelIds[k];
            }
            location.name = k < clusters.clusterLabelNames.size() ? std::format("{} {}", hemiName, clusters.clusterLabelNames[k]) : std::format("{} cluster {}", hemiName, k);
        } else {
            location.vertices = {location.vertex};
            location.name = std::format("{} vertex {}", hemiName, location.vertex);
        }
        return location;
    }
    return fail(ErrorCode::InvalidArgument, "source {} of source spaces with {} sources", source, first);
}

//=============================================================================================================

std::shared_ptr<SourceSpace>& SourceSpaces::at(std::int32_t idx)
{
    return m_sourceSpaces.at(idx);
}

//=============================================================================================================

const std::shared_ptr<SourceSpace>& SourceSpaces::at(std::int32_t idx) const
{
    return m_sourceSpaces.at(idx);
}
