//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     bem_surface_set.cpp
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Jana Kiesel <jana.kiesel@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>
 * @since    0.1.0
 * @date     June 2015
 * @brief    Implementation of @ref mne::BEMSurfaceSet.
 *
 * Implements FIFF read/write of the @c FIFFB_BEM block, dispatching the
 * @c FIFFB_BEM_SURF child blocks to @ref BEMSurface::read and
 * preserving the coordinate frame and conductivity metadata used by the
 * forward solver.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bem_surface_set.h"

#include <mne/base/log.h>
#include <mne/math/warp.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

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

//=============================================================================================================

std::optional<FIFFTag> find_tag(FIFFStream& stream, const std::shared_ptr<FIFFDirNode>& node, std::initializer_list<fiff_int_t> kinds)
{
    for (const fiff_int_t kind : kinds) {
        if (auto tag = node->find_tag(stream, kind)) {
            return tag;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

Expected<BEMSurface> read_surface(FIFFStream& stream, const std::shared_ptr<FIFFDirNode>& node, const std::string& name)
{
    BEMSurface surface;
    const auto id = find_tag(stream, node, {FIFF_BEM_SURF_ID});
    surface.id = id ? *id->to_int() : FIFFV_BEM_SURF_ID_UNKNOWN;
    const auto sigma = find_tag(stream, node, {FIFF_BEM_SIGMA});
    surface.sigma = sigma ? *sigma->to_float() : 1.0f;

    const auto np = find_tag(stream, node, {FIFF_BEM_SURF_NNODE});
    if (!np) {
        return fail(ErrorCode::Format, "a BEM surface in {} has no vertex count", name);
    }
    surface.np = *np->to_int();
    const auto ntri = find_tag(stream, node, {FIFF_BEM_SURF_NTRI});
    if (!ntri) {
        return fail(ErrorCode::Format, "a BEM surface in {} has no triangle count", name);
    }
    surface.ntri = *ntri->to_int();

    // MNE-C files carry FIFF_BEM_COORD_FRAME, newer ones FIFF_MNE_COORD_FRAME
    const auto frame = find_tag(stream, node, {FIFF_MNE_COORD_FRAME, FIFF_BEM_COORD_FRAME});
    if (!frame) {
        return fail(ErrorCode::Format, "a BEM surface in {} has no coordinate frame", name);
    }
    surface.coord_frame = *frame->to_int();

    const auto nodes = find_tag(stream, node, {FIFF_BEM_SURF_NODES});
    if (!nodes) {
        return fail(ErrorCode::Format, "a BEM surface in {} has no vertices", name);
    }
    surface.rr = nodes->to_float_matrix().transpose();
    if (surface.rr.rows() != surface.np) {
        return fail(ErrorCode::Format, "a BEM surface in {} has {} vertices instead of {}", name, surface.rr.rows(), surface.np);
    }

    // Stored normals are optional (mne-python, MNE-C); read() computes missing ones
    if (const auto normals = find_tag(stream, node, {FIFF_BEM_SURF_NORMALS, FIFF_MNE_SOURCE_SPACE_NORMALS})) {
        surface.nn = normals->to_float_matrix().transpose();
        if (surface.nn.rows() != surface.np) {
            return fail(ErrorCode::Format, "a BEM surface in {} has {} normals for {} vertices", name, surface.nn.rows(), surface.np);
        }
    } else {
        surface.nn.resize(0, 3);
    }

    if (surface.ntri > 0) {
        const auto triangles = find_tag(stream, node, {FIFF_BEM_SURF_TRIANGLES, FIFF_MNE_SOURCE_SPACE_TRIANGLES});
        if (!triangles) {
            return fail(ErrorCode::Format, "a BEM surface in {} has no triangles", name);
        }
        surface.itris = triangles->to_int_matrix().transpose().array() - 1; // 1-based in the file
        if (surface.itris.rows() != surface.ntri) {
            return fail(ErrorCode::Format, "a BEM surface in {} has {} triangles instead of {}", name, surface.itris.rows(), surface.ntri);
        }
    } else {
        surface.itris.resize(0, 3);
    }
    return surface;
}

} // namespace

//=============================================================================================================

BEMSurfaceSet::BEMSurfaceSet(const std::filesystem::path& path)
: BEMSurfaceSet(read(path).value())
{
}

//=============================================================================================================

Expected<BEMSurfaceSet> BEMSurfaceSet::read(const std::filesystem::path& path, bool patch_stats)
{
    auto stream = FIFFStream::open(path);
    if (!stream) {
        return std::unexpected(stream.error());
    }
    return read(*stream, patch_stats);
}

//=============================================================================================================

Expected<BEMSurfaceSet> BEMSurfaceSet::read(FIFFStream& stream, bool patch_stats)
{
    const std::string name = stream.stream_name();
    if (!stream.is_open() && !stream.open()) {
        return fail(ErrorCode::Io, "cannot open {}", name);
    }
    if (stream.dirtree()->dir_tree_find(FIFFB_BEM).empty()) {
        return fail(ErrorCode::NotFound, "no BEM in {}", name);
    }
    const std::vector<std::shared_ptr<FIFFDirNode>> nodes = stream.dirtree()->dir_tree_find(FIFFB_BEM_SURF);
    if (nodes.empty()) {
        return fail(ErrorCode::NotFound, "no BEM surfaces in {}", name);
    }

    BEMSurfaceSet bem;
    bem.m_surfaces.reserve(nodes.size());
    for (const std::shared_ptr<FIFFDirNode>& node : nodes) {
        auto surface = read_surface(stream, node, name);
        if (!surface) {
            return std::unexpected(surface.error());
        }
        surface->addTriangleData();
        if (patch_stats || surface->nn.rows() == 0) {
            surface->addVertexNormals();
        }
        bem.m_surfaces.push_back(std::move(*surface));
    }
    Log::info("\t{} BEM surfaces read", bem.size());
    return bem;
}

//=============================================================================================================

Expected<void> BEMSurfaceSet::write(const std::filesystem::path& path) const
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

void BEMSurfaceSet::write_to_stream(FIFFStream& stream) const
{
    stream.start_block(FIFFB_BEM);
    for (const BEMSurface& surface : m_surfaces) {
        stream.start_block(FIFFB_BEM_SURF);
        surface.write_to_stream(stream);
        stream.end_block(FIFFB_BEM_SURF);
    }
    stream.end_block(FIFFB_BEM);
}

//=============================================================================================================

void BEMSurfaceSet::warp(MatrixView<const float> source, MatrixView<const float> destination)
{
    // Mesh vertices are row-major; copy coordinates, not the underlying byte order.
    std::vector<mne::Matrix<float>> vertices;
    vertices.reserve(m_surfaces.size());
    for (const BEMSurface& surface : m_surfaces) {
        auto& points = vertices.emplace_back(static_cast<std::size_t>(surface.rr.rows()), 3);
        Eigen::Map<Eigen::Matrix<float, Dynamic, 3, ColMajor>>(points.data_handle(), surface.rr.rows(), 3) = surface.rr;
    }
    Warp().calculate(source, destination, vertices);
    for (std::size_t i = 0; i < m_surfaces.size(); ++i) {
        m_surfaces[i].rr = Eigen::Map<const Eigen::Matrix<float, Dynamic, 3, ColMajor>>(vertices[i].data_handle(), static_cast<Index>(vertices[i].extent(0)), 3);
    }
}

//=============================================================================================================

void BEMSurfaceSet::transform(const mne::Transform& trans)
{
    for (BEMSurface& surface : m_surfaces) {
        surface.rr = trans.apply_trans(surface.rr);
    }
}

//=============================================================================================================

void BEMSurfaceSet::inverse_transform(const mne::Transform& trans)
{
    for (BEMSurface& surface : m_surfaces) {
        surface.rr = trans.apply_inverse_trans(surface.rr);
    }
}
