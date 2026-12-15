//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_morph.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of @ref mne::SourceMorph (the surface morph of mne.compute_source_morph, matrix caching and
 *           apply step).
 *
 * Implements @c computeSurface (the smoothing steps on the source subject's sphere and the morph map of the
 * registered spheres, as mne.compute_source_morph), @c compute (caches the from/to vertex lists and the
 * sparse @c (nTo × nFrom) interpolation matrix) and @c apply, which is
 * a single sparse-matrix × dense-matrix product against the data block
 * of the input @ref SourceEstimate. Vertex lists, time origin and
 * time step are propagated from the input so the morphed estimate is
 * indistinguishable in metadata layout from one solved natively on the
 * target subject.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_morph.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/fwd/source_space/source_space.h>
#include <mne/fwd/surface/morph_map.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

using RowSparse = SparseMatrix<double, RowMajor>;

/** @return The adjacency of the vertices of a triangulation with the vertices themselves (mesh_edges + identity). */
RowSparse edges_with_self(const MatrixX3i& tris, Index n)
{
    std::vector<Triplet<double>> entries;
    entries.reserve(static_cast<std::size_t>(6 * tris.rows() + n));
    for (Index t = 0; t < tris.rows(); ++t) {
        for (int k = 0; k < 3; ++k) {
            const int a = tris(t, k);
            const int b = tris(t, (k + 1) % 3);
            entries.emplace_back(a, b, 1.0);
            entries.emplace_back(b, a, 1.0);
        }
    }
    RowSparse edges(n, n);
    edges.setFromTriplets(entries.begin(), entries.end(), [](double, double) { return 1.0; });
    for (Index v = 0; v < n; ++v) {
        edges.coeffRef(v, v) = 1.0;
    }
    edges.makeCompressed();
    return edges;
}

/** Divides every row of @p data by its entry of @p rowSum, unless that is zero. */
void normalize_rows(RowSparse& data, const VectorXd& rowSum)
{
    for (Index r = 0; r < data.outerSize(); ++r) {
        if (rowSum(r) == 0.0) {
            continue;
        }
        for (RowSparse::InnerIterator it(data, r); it; ++it) {
            it.valueRef() /= rowSum(r);
        }
    }
}

/**
 * The upsampling of mne.morph._surf_upsampling_mat: the values of the vertices @p from spread over the surface of
 * @p edges, every reached vertex the mean of the reached vertices around it and itself.
 *
 * @return (vertices x from) and the number of steps made.
 */
std::pair<RowSparse, int> upsample(const std::vector<VertexIndex>& from, const RowSparse& edges, std::optional<int> smooth)
{
    const Index n = edges.rows();
    RowSparse data(n, std::ssize(from));
    std::vector<Triplet<double>> start;
    std::vector<char> reached(static_cast<std::size_t>(n), 0);
    for (Index j = 0; j < std::ssize(from); ++j) {
        start.emplace_back(from[static_cast<std::size_t>(j)].value(), j, 1.0);
        reached[static_cast<std::size_t>(from[static_cast<std::size_t>(j)].value())] = 1;
    }
    data.setFromTriplets(start.begin(), start.end());
    if (smooth && *smooth == 0) {
        return {data, 0};
    }
    const int last = smooth ? *smooth - 1 : -1;
    Index nReached = std::ssize(from);
    bool recompute = true;
    VectorXd rowSum = VectorXd::Zero(n);
    int k = 0;
    for (; k < 100; ++k) {
        // The conservative product, then the exact zeros removed: Eigen's product with pruning (.pruned() on the
        // product) gathers every row in a sparse accumulator and was a hundred times slower here
        data = edges * data;
        data.prune(0.0, 0.0);
        if (recompute) {
            if (nReached == n) {
                rowSum = edges * VectorXd::Ones(n);
                recompute = false;
            } else {
                VectorXd mult = VectorXd::Zero(n);
                for (Index v = 0; v < n; ++v) {
                    mult(v) = reached[static_cast<std::size_t>(v)] != 0 ? 1.0 : 0.0;
                }
                rowSum = edges * mult;
                nReached = 0;
                for (Index v = 0; v < n; ++v) {
                    reached[static_cast<std::size_t>(v)] = rowSum(v) != 0.0 ? 1 : 0;
                    nReached += reached[static_cast<std::size_t>(v)];
                }
            }
        }
        normalize_rows(data, rowSum);
        if (k == last || (!smooth && nReached == n)) {
            break;
        }
    }
    if (nReached < n) {
        Log::warning("[SourceMorph] {}/{} vertices not included in smoothing, consider increasing the number of steps", n - nReached, n);
    }
    return {data, k + 1};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Expected<SourceMorph> SourceMorph::computeSurface(const std::array<std::vector<VertexIndex>, 2>& verticesFrom,
                                                  const std::filesystem::path& subjectsDir,
                                                  const std::string& subjectFrom,
                                                  const std::string& subjectTo,
                                                  int spacing,
                                                  std::optional<int> smooth)
{
    if (verticesFrom[0].empty() && verticesFrom[1].empty()) {
        return fail(ErrorCode::InvalidArgument, "no vertices to morph from");
    }
    if (smooth && *smooth < 0) {
        return fail(ErrorCode::InvalidArgument, "the number of smoothing steps must be at least 0, not {}", *smooth);
    }
    const std::vector<std::vector<VertexIndex>> to = SourceSpace::gradeToVertices(subjectsDir, subjectTo, spacing);
    if (to.size() != 2) {
        return fail(ErrorCode::NotFound, "the ico-{} vertices of {} cannot be found on its ?h.sphere.reg in {}", spacing, subjectTo, utf8_from_path(subjectsDir));
    }
    SourceMorph morph;
    std::vector<Triplet<double>> entries;
    Index rowOffset = 0;
    Index colOffset = 0;
    for (int hemi = 0; hemi < 2; ++hemi) {
        const char* name = hemi == 0 ? "lh" : "rh";
        const std::vector<VertexIndex>& from = verticesFrom[static_cast<std::size_t>(hemi)];
        const std::vector<VertexIndex>& target = to[static_cast<std::size_t>(hemi)];
        if (!from.empty()) {
            const std::filesystem::path fromSphere = subjectsDir / path_from_utf8(subjectFrom) / "surf" / std::format("{}.sphere.reg", name);
            const std::filesystem::path toSphere = subjectsDir / path_from_utf8(subjectTo) / "surf" / std::format("{}.sphere.reg", name);
            Expected<FreeSurferSurface::Geometry> fromGeometry = FreeSurferSurface::read_geometry(fromSphere);
            if (!fromGeometry) {
                return std::unexpected(fromGeometry.error());
            }
            Expected<FreeSurferSurface::Geometry> toGeometry = FreeSurferSurface::read_geometry(toSphere);
            if (!toGeometry) {
                return std::unexpected(toGeometry.error());
            }
            const Index n = fromGeometry->rr_mm.rows();
            for (const VertexIndex v : from) {
                if (v.value() < 0 || v.value() >= n) {
                    return fail(ErrorCode::InvalidArgument, "vertex {} is not on the {} surface of {} ({} vertices)", v.value(), name, subjectFrom, n);
                }
            }
            // As mne.read_morph_map: the morph map of morph-maps/<from>-<to>-morph.fif (or <to>-<from>) if there is one,
            // else the one of the registered spheres in the precision of the files
            std::optional<MorphMap> map;
            for (const std::string& file : {std::format("{}-{}-morph.fif", subjectFrom, subjectTo), std::format("{}-{}-morph.fif", subjectTo, subjectFrom)}) {
                const std::filesystem::path path = subjectsDir / "morph-maps" / path_from_utf8(file);
                std::error_code error;
                if (!std::filesystem::exists(path, error)) {
                    continue;
                }
                map = MorphMap::read(path, subjectFrom, subjectTo, hemi);
                if (!map) {
                    return fail(ErrorCode::Format, "{} holds no {} morph map from {} to {}", utf8_from_path(path), name, subjectFrom, subjectTo);
                }
                break;
            }
            if (!map) {
                map = MorphMap::compute(fromGeometry->rr_mm.cast<float>(), fromGeometry->tris, toGeometry->rr_mm.cast<float>());
            }
            const RowSparse maps = map->toEigen();
            if (maps.rows() != toGeometry->rr_mm.rows() || maps.cols() != n) {
                return fail(ErrorCode::Format, "the {} morph map from {} to {} is {} x {}, the spheres have {} and {} vertices", name, subjectFrom, subjectTo, maps.rows(), maps.cols(),
                            toGeometry->rr_mm.rows(), n);
            }
            auto [spread, steps] = upsample(from, edges_with_self(fromGeometry->tris, n), smooth);
            morph.m_smoothSteps[static_cast<std::size_t>(hemi)] = steps;
            RowSparse picked(std::ssize(target), n);
            std::vector<Triplet<double>> rows;
            for (Index r = 0; r < std::ssize(target); ++r) {
                for (RowSparse::InnerIterator it(maps, target[static_cast<std::size_t>(r)].value()); it; ++it) {
                    rows.emplace_back(r, it.col(), it.value());
                }
            }
            picked.setFromTriplets(rows.begin(), rows.end());
            // Weights of zero in the morph map make no entries, as scipy's product leaves none
            RowSparse block = picked * spread;
            block.prune(0.0, 0.0);
            for (Index r = 0; r < block.outerSize(); ++r) {
                for (RowSparse::InnerIterator it(block, r); it; ++it) {
                    entries.emplace_back(rowOffset + r, colOffset + it.col(), it.value());
                }
            }
        }
        rowOffset += std::ssize(target);
        colOffset += std::ssize(from);
    }
    morph.m_morphMatrix.resize(rowOffset, colOffset);
    morph.m_morphMatrix.setFromTriplets(entries.begin(), entries.end());
    morph.m_verticesFrom = verticesFrom[0];
    morph.m_verticesFrom.insert(morph.m_verticesFrom.end(), verticesFrom[1].begin(), verticesFrom[1].end());
    morph.m_verticesTo = to[0];
    morph.m_verticesTo.insert(morph.m_verticesTo.end(), to[1].begin(), to[1].end());
    morph.m_nVerticesToLh = static_cast<int>(to[0].size());
    morph.m_spaceSizesFrom = {static_cast<int>(verticesFrom[0].size()), static_cast<int>(verticesFrom[1].size())};
    morph.m_spaceSizesTo = {static_cast<int>(to[0].size()), static_cast<int>(to[1].size())};
    morph.m_settings.kind = "surface";
    morph.m_settings.subjectFrom = subjectFrom;
    morph.m_settings.subjectTo = subjectTo;
    morph.m_settings.spacing = spacing;
    morph.m_settings.smooth = smooth;
    morph.m_bComputed = true;
    return morph;
}

//=============================================================================================================

SourceMorph SourceMorph::fromMatrix(SourceMorphSettings settings,
                                    const std::vector<std::vector<VertexIndex>>& verticesFrom,
                                    const std::vector<std::vector<VertexIndex>>& verticesTo,
                                    SparseMatrix<double> matrix)
{
    SourceMorph morph;
    std::vector<VertexIndex> from;
    std::vector<VertexIndex> to;
    std::vector<int> sizesFrom;
    std::vector<int> sizesTo;
    for (const auto& space : verticesFrom) {
        from.insert(from.end(), space.begin(), space.end());
        sizesFrom.push_back(static_cast<int>(space.size()));
    }
    for (const auto& space : verticesTo) {
        to.insert(to.end(), space.begin(), space.end());
        sizesTo.push_back(static_cast<int>(space.size()));
    }
    if (matrix.rows() != std::ssize(to) || matrix.cols() != std::ssize(from)) {
        mne::Log::warning("[SourceMorph::fromMatrix] The {} x {} matrix does not map {} to {} vertices", matrix.rows(), matrix.cols(), from.size(), to.size());
        return morph;
    }
    morph.m_verticesFrom = std::move(from);
    morph.m_verticesTo = std::move(to);
    morph.m_morphMatrix = std::move(matrix);
    morph.m_spaceSizesFrom = std::move(sizesFrom);
    morph.m_spaceSizesTo = std::move(sizesTo);
    morph.m_nVerticesToLh = settings.kind == "surface" && !morph.m_spaceSizesTo.empty() ? morph.m_spaceSizesTo.front() : -1;
    morph.m_settings = std::move(settings);
    morph.m_bComputed = true;
    return morph;
}

//=============================================================================================================

void SourceMorph::compute(const std::vector<VertexIndex>& verticesFrom,
                          const std::vector<VertexIndex>& verticesTo,
                          const SparseMatrix<double>& morphMap)
{
    if (verticesFrom.empty() || verticesTo.empty()) {
        mne::Log::warning("[SourceMorph::compute] Empty vertex vectors.");
        return;
    }

    if (morphMap.rows() != std::ssize(verticesTo) || morphMap.cols() != std::ssize(verticesFrom)) {
        mne::Log::warning("[SourceMorph::compute] Morph map dimensions mismatch: {} x {} but expected {} x {}", morphMap.rows(), morphMap.cols(), verticesTo.size(), verticesFrom.size());
        return;
    }

    m_verticesFrom = verticesFrom;
    m_nVerticesToLh = -1;
    m_smoothSteps = {0, 0};
    m_spaceSizesFrom.clear();
    m_spaceSizesTo.clear();
    m_settings = SourceMorphSettings();
    m_verticesTo = verticesTo;
    m_morphMatrix = morphMap;
    m_bComputed = true;
}

//=============================================================================================================

SourceEstimate SourceMorph::apply(const SourceEstimate& stcFrom) const
{
    if (!m_bComputed) {
        mne::Log::warning("[SourceMorph::apply] Morph not computed. Call compute() first.");
        return SourceEstimate();
    }

    if (stcFrom.empty()) {
        mne::Log::warning("[SourceMorph::apply] Source estimate is empty.");
        return SourceEstimate();
    }

    // As MNE-Python, the estimate must hold the vertices the morph maps from; a vector estimate has three rows
    // per vertex, each orientation morphed alike
    const bool vector = !stcFrom.vertices.empty() && stcFrom.data.rows() == 3 * std::ssize(stcFrom.vertices);
    const Index rowsPerVertex = vector ? 3 : 1;
    if (stcFrom.data.rows() != rowsPerVertex * m_morphMatrix.cols() || (!m_verticesFrom.empty() && stcFrom.vertices != m_verticesFrom)) {
        mne::Log::warning("[SourceMorph::apply] The source estimate ({} rows, {} vertices) does not hold the {} vertices the morph maps from", stcFrom.data.rows(), stcFrom.vertices.size(), m_morphMatrix.cols());
        return SourceEstimate();
    }

    MatrixXd morphedData;
    if (vector) {
        morphedData.resize(3 * m_morphMatrix.rows(), stcFrom.data.cols());
        for (Index k = 0; k < 3; ++k) {
            MatrixXd component(m_morphMatrix.cols(), stcFrom.data.cols());
            for (Index v = 0; v < component.rows(); ++v) {
                component.row(v) = stcFrom.data.row(3 * v + k);
            }
            const MatrixXd morphed = m_morphMatrix * component;
            for (Index v = 0; v < morphed.rows(); ++v) {
                morphedData.row(3 * v + k) = morphed.row(v);
            }
        }
    } else {
        morphedData = m_morphMatrix * stcFrom.data;
    }

    SourceEstimate stcTo(morphedData, m_verticesTo, stcFrom.tmin, stcFrom.tstep);
    stcTo.method = stcFrom.method;
    stcTo.sourceSpaceType = m_settings.kind == "volume" ? SourceSpaceType::Volume : (m_spaceSizesTo.size() == 2 ? SourceSpaceType::Surface : stcFrom.sourceSpaceType);
    stcTo.orientationType = stcFrom.orientationType;
    stcTo.nVerticesLh = m_nVerticesToLh;
    stcTo.spaceSizes = m_spaceSizesTo;
    stcTo.subject = m_settings.subjectTo.empty() ? stcFrom.subject : m_settings.subjectTo;

    return stcTo;
}
