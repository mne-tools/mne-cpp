//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_surface_mapping.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of map_source_values(), source_value_matrix() and spread_over_surface().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "source_surface_mapping.h"
#include <mne/fs/freesurfer_surface.h>
#include <mne/fwd/source_space/source_spaces.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <functional>
#include <limits>
#include <queue>
#include <algorithm>
#include <set>
#include <utility>

//=============================================================================================================
// DEFINE NAMESPACE
//=============================================================================================================

namespace mne::viz
{

namespace
{

/** A triangle mesh: the vertices and triangles of a surface. */
struct Mesh
{
    const Eigen::MatrixX3f& rr;   /**< Vertex positions, in m. */
    const Eigen::MatrixX3i& tris; /**< Three vertex indices per triangle. */
};

//=============================================================================================================
/**
 * @param[in] mesh   A mesh.
 *
 * @return The neighbours of each vertex, once per triangle edge, in the order of the triangles.
 */
std::vector<std::vector<int>> edge_neighbours(const Mesh& mesh)
{
    std::vector<std::vector<int>> neighbours(static_cast<std::size_t>(mesh.rr.rows()));
    for (Eigen::Index t = 0; t < mesh.tris.rows(); ++t) {
        for (int k = 0; k < 3; ++k) {
            const int a = mesh.tris(t, k);
            const int b = mesh.tris(t, (k + 1) % 3);
            neighbours[static_cast<std::size_t>(a)].push_back(b);
            neighbours[static_cast<std::size_t>(b)].push_back(a);
        }
    }
    return neighbours;
}

//=============================================================================================================
/**
 * @param[in] mesh   A mesh.
 *
 * @return The neighbours of each vertex, each once and in increasing order.
 */
std::vector<Eigen::VectorXi> unique_neighbours(const Mesh& mesh)
{
    std::vector<std::set<int>> sets(static_cast<std::size_t>(mesh.rr.rows()));
    for (Eigen::Index t = 0; t < mesh.tris.rows(); ++t) {
        for (int k = 0; k < 3; ++k) {
            const int a = mesh.tris(t, k);
            sets[static_cast<std::size_t>(a)].insert(mesh.tris(t, (k + 1) % 3));
            sets[static_cast<std::size_t>(a)].insert(mesh.tris(t, (k + 2) % 3));
        }
    }
    std::vector<Eigen::VectorXi> neighbours(sets.size());
    for (std::size_t v = 0; v < sets.size(); ++v) {
        neighbours[v].resize(static_cast<Eigen::Index>(sets[v].size()));
        Eigen::Index i = 0;
        for (const int w : sets[v]) {
            neighbours[v](i++) = w;
        }
    }
    return neighbours;
}

//=============================================================================================================

Eigen::VectorXf fill_then_smooth(const Mesh& mesh, const std::vector<Eigen::VectorXi>& vertices, const Eigen::VectorXd& values, int smoothing)
{
    const auto count = static_cast<std::size_t>(mesh.rr.rows());
    const std::vector<std::vector<int>> neighbours = edge_neighbours(mesh);
    Eigen::VectorXf value = Eigen::VectorXf::Zero(static_cast<Eigen::Index>(count));
    std::vector<bool> known(count, false);
    for (std::size_t source = 0; source < vertices.size(); ++source) {
        for (const int vertex : vertices[source]) {
            value[vertex] = static_cast<float>(values[static_cast<Eigen::Index>(source)]);
            known[static_cast<std::size_t>(vertex)] = true;
        }
    }
    for (bool grown = true; grown;) {
        grown = false;
        Eigen::VectorXf next = value;
        std::vector<bool> nextKnown = known;
        for (std::size_t v = 0; v < count; ++v) {
            if (known[v]) {
                continue;
            }
            float sum = 0.f;
            int n = 0;
            for (const int w : neighbours[v]) {
                if (known[static_cast<std::size_t>(w)]) {
                    sum += value[w];
                    ++n;
                }
            }
            if (n > 0) {
                next[static_cast<Eigen::Index>(v)] = sum / static_cast<float>(n);
                nextKnown[v] = true;
                grown = true;
            }
        }
        value = std::move(next);
        known = std::move(nextKnown);
    }
    for (int step = 0; step < smoothing; ++step) {
        Eigen::VectorXf next = value;
        for (std::size_t v = 0; v < count; ++v) {
            float sum = value[static_cast<Eigen::Index>(v)];
            for (const int w : neighbours[v]) {
                sum += value[w];
            }
            next[static_cast<Eigen::Index>(v)] = sum / static_cast<float>(neighbours[v].size() + 1);
        }
        value = std::move(next);
    }
    return value;
}

//=============================================================================================================

Eigen::VectorXf nearest_within_reach(const Mesh& mesh, const std::vector<Eigen::VectorXi>& vertices, const Eigen::VectorXd& values, float reach, int smoothing)
{
    const Eigen::MatrixX3f& rr = mesh.rr;
    const std::vector<Eigen::VectorXi> neighbours = unique_neighbours(mesh);
    Eigen::VectorXf distance = Eigen::VectorXf::Constant(rr.rows(), std::numeric_limits<float>::max());
    Eigen::VectorXf spread = Eigen::VectorXf::Zero(rr.rows());
    using Item = std::pair<float, Eigen::Index>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    for (std::size_t source = 0; source < vertices.size(); ++source) {
        for (const int vertex : vertices[source]) {
            distance(vertex) = 0.0f;
            spread(vertex) = static_cast<float>(values(static_cast<Eigen::Index>(source)));
            queue.emplace(0.0f, vertex);
        }
    }
    while (!queue.empty()) {
        const auto [d, v] = queue.top();
        queue.pop();
        if (d > distance(v)) {
            continue;
        }
        for (const int n : neighbours[static_cast<std::size_t>(v)]) {
            const float next = d + (rr.row(v) - rr.row(n)).norm();
            if (next < distance(n) && next <= reach) {
                distance(n) = next;
                spread(n) = spread(v);
                queue.emplace(next, n);
            }
        }
    }
    for (int step = 0; step < smoothing; ++step) {
        Eigen::VectorXf smoothed = spread;
        for (Eigen::Index v = 0; v < rr.rows(); ++v) {
            if (distance(v) <= reach) {
                const Eigen::VectorXi& around = neighbours[static_cast<std::size_t>(v)];
                float sum = spread(v);
                for (const int n : around) {
                    sum += spread(n);
                }
                smoothed(v) = sum / static_cast<float>(around.size() + 1);
            }
        }
        spread = smoothed;
    }
    return spread;
}

//=============================================================================================================

Eigen::VectorXf grow(const Mesh& mesh, const std::vector<Eigen::VectorXi>& vertices, const Eigen::VectorXd& values, int steps)
{
    const auto count = static_cast<std::size_t>(mesh.rr.rows());
    const std::vector<std::vector<int>> neighbours = edge_neighbours(mesh);
    Eigen::VectorXf value = Eigen::VectorXf::Zero(static_cast<Eigen::Index>(count));
    std::vector<bool> known(count, false);
    for (std::size_t source = 0; source < vertices.size(); ++source) {
        for (const int vertex : vertices[source]) {
            value[vertex] = static_cast<float>(values[static_cast<Eigen::Index>(source)]);
            known[static_cast<std::size_t>(vertex)] = true;
        }
    }
    for (int step = 0; step < steps; ++step) {
        Eigen::VectorXf next = value;
        std::vector<bool> nextKnown = known;
        for (std::size_t v = 0; v < count; ++v) {
            if (known[v]) {
                continue;
            }
            for (const int w : neighbours[v]) {
                if (known[static_cast<std::size_t>(w)]) {
                    next[static_cast<Eigen::Index>(v)] = value[w];
                    nextKnown[v] = true;
                    break;
                }
            }
        }
        value = std::move(next);
        known = std::move(nextKnown);
    }
    return value;
}

//=============================================================================================================

/** The weights of one vertex on the sources, ordered by source. */
using WeightRow = std::vector<std::pair<int, float>>;

/** Sums weighted rows into one, with a scratch buffer of one value per source. */
class RowSum
{
public:
    explicit RowSum(Eigen::Index sources)
    : m_sum(static_cast<std::size_t>(sources), 0.0f)
    , m_used(static_cast<std::size_t>(sources), false)
    {
    }

    void add(const WeightRow& row)
    {
        for (const auto& [source, weight] : row) {
            const auto s = static_cast<std::size_t>(source);
            if (!m_used[s]) {
                m_used[s] = true;
                m_touched.push_back(source);
            }
            m_sum[s] += weight;
        }
    }

    /** @return The sum divided by @p count; the buffer is cleared. */
    WeightRow take(float count)
    {
        std::ranges::sort(m_touched);
        WeightRow row;
        row.reserve(m_touched.size());
        for (const int source : m_touched) {
            const auto s = static_cast<std::size_t>(source);
            row.emplace_back(source, m_sum[s] / count);
            m_sum[s] = 0.0f;
            m_used[s] = false;
        }
        m_touched.clear();
        return row;
    }

private:
    std::vector<float> m_sum;
    std::vector<bool> m_used;
    std::vector<int> m_touched;
};

//=============================================================================================================

/** The rows of the sources' own vertices: weight 1 on the source (the last one for a vertex of several). */
std::vector<WeightRow> seed_rows(Eigen::Index count, const std::vector<Eigen::VectorXi>& vertices, std::vector<bool>& known)
{
    std::vector<WeightRow> rows(static_cast<std::size_t>(count));
    known.assign(static_cast<std::size_t>(count), false);
    for (std::size_t source = 0; source < vertices.size(); ++source) {
        for (const int vertex : vertices[source]) {
            rows[static_cast<std::size_t>(vertex)] = {{static_cast<int>(source), 1.0f}};
            known[static_cast<std::size_t>(vertex)] = true;
        }
    }
    return rows;
}

//=============================================================================================================

std::vector<WeightRow> fill_then_smooth_rows(const Mesh& mesh, const std::vector<Eigen::VectorXi>& vertices, int smoothing)
{
    const auto count = static_cast<std::size_t>(mesh.rr.rows());
    const std::vector<std::vector<int>> neighbours = edge_neighbours(mesh);
    std::vector<bool> known;
    std::vector<WeightRow> rows = seed_rows(mesh.rr.rows(), vertices, known);
    RowSum sum(std::ssize(vertices));
    for (bool grown = true; grown;) {
        grown = false;
        std::vector<std::pair<std::size_t, WeightRow>> filled;
        for (std::size_t v = 0; v < count; ++v) {
            if (known[v]) {
                continue;
            }
            int n = 0;
            for (const int w : neighbours[v]) {
                if (known[static_cast<std::size_t>(w)]) {
                    sum.add(rows[static_cast<std::size_t>(w)]);
                    ++n;
                }
            }
            if (n > 0) {
                filled.emplace_back(v, sum.take(static_cast<float>(n)));
            }
        }
        for (auto& [v, row] : filled) {
            rows[v] = std::move(row);
            known[v] = true;
            grown = true;
        }
    }
    for (int step = 0; step < smoothing; ++step) {
        std::vector<WeightRow> next(count);
        for (std::size_t v = 0; v < count; ++v) {
            sum.add(rows[v]);
            for (const int w : neighbours[v]) {
                sum.add(rows[static_cast<std::size_t>(w)]);
            }
            next[v] = sum.take(static_cast<float>(neighbours[v].size() + 1));
        }
        rows = std::move(next);
    }
    return rows;
}

//=============================================================================================================

std::vector<WeightRow> nearest_within_reach_rows(const Mesh& mesh, const std::vector<Eigen::VectorXi>& vertices, float reach, int smoothing)
{
    const Eigen::MatrixX3f& rr = mesh.rr;
    const std::vector<Eigen::VectorXi> neighbours = unique_neighbours(mesh);
    Eigen::VectorXf distance = Eigen::VectorXf::Constant(rr.rows(), std::numeric_limits<float>::max());
    std::vector<int> owner(static_cast<std::size_t>(rr.rows()), -1);
    using Item = std::pair<float, Eigen::Index>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    for (std::size_t source = 0; source < vertices.size(); ++source) {
        for (const int vertex : vertices[source]) {
            distance(vertex) = 0.0f;
            owner[static_cast<std::size_t>(vertex)] = static_cast<int>(source);
            queue.emplace(0.0f, vertex);
        }
    }
    while (!queue.empty()) {
        const auto [d, v] = queue.top();
        queue.pop();
        if (d > distance(v)) {
            continue;
        }
        for (const int n : neighbours[static_cast<std::size_t>(v)]) {
            const float next = d + (rr.row(v) - rr.row(n)).norm();
            if (next < distance(n) && next <= reach) {
                distance(n) = next;
                owner[static_cast<std::size_t>(n)] = owner[static_cast<std::size_t>(v)];
                queue.emplace(next, n);
            }
        }
    }
    std::vector<WeightRow> rows(owner.size());
    for (std::size_t v = 0; v < owner.size(); ++v) {
        if (owner[v] >= 0) {
            rows[v] = {{owner[v], 1.0f}};
        }
    }
    RowSum sum(std::ssize(vertices));
    for (int step = 0; step < smoothing; ++step) {
        std::vector<WeightRow> next = rows;
        for (Eigen::Index v = 0; v < rr.rows(); ++v) {
            if (distance(v) <= reach) {
                const Eigen::VectorXi& around = neighbours[static_cast<std::size_t>(v)];
                sum.add(rows[static_cast<std::size_t>(v)]);
                for (const int n : around) {
                    sum.add(rows[static_cast<std::size_t>(n)]);
                }
                next[static_cast<std::size_t>(v)] = sum.take(static_cast<float>(around.size() + 1));
            }
        }
        rows = std::move(next);
    }
    return rows;
}

//=============================================================================================================

std::vector<WeightRow> grow_rows(const Mesh& mesh, const std::vector<Eigen::VectorXi>& vertices, int steps)
{
    const auto count = static_cast<std::size_t>(mesh.rr.rows());
    const std::vector<std::vector<int>> neighbours = edge_neighbours(mesh);
    std::vector<bool> known;
    std::vector<WeightRow> rows = seed_rows(mesh.rr.rows(), vertices, known);
    for (int step = 0; step < steps; ++step) {
        std::vector<std::pair<std::size_t, std::size_t>> grown;
        for (std::size_t v = 0; v < count; ++v) {
            if (known[v]) {
                continue;
            }
            for (const int w : neighbours[v]) {
                if (known[static_cast<std::size_t>(w)]) {
                    grown.emplace_back(v, static_cast<std::size_t>(w));
                    break;
                }
            }
        }
        for (const auto& [v, w] : grown) {
            rows[v] = rows[w];
            known[v] = true;
        }
    }
    return rows;
}

//=============================================================================================================

/** Checks groups of vertices, their values and a spreading against a surface of @p count vertices. */
mne::Expected<void> check_groups(Eigen::Index count, const std::vector<Eigen::VectorXi>& vertices, Eigen::Index values, const SurfaceSpread& spread)
{
    if (count == 0) {
        return fail(ErrorCode::InvalidArgument, "the surface has no vertices");
    }
    if (std::ssize(vertices) != values) {
        return fail(ErrorCode::InvalidArgument, "{} groups of vertices for {} values", vertices.size(), values);
    }
    if (spread.steps < 0 || (spread.method == SurfaceSpreadMethod::NearestWithinReach && !(spread.reach > 0.0f))) {
        return fail(ErrorCode::InvalidArgument, "a spreading over the surface with {} steps and a reach of {} m", spread.steps, spread.reach);
    }
    for (std::size_t group = 0; group < vertices.size(); ++group) {
        if (vertices[group].size() == 0) {
            return fail(ErrorCode::InvalidArgument, "group {} has no vertices", group);
        }
        for (const int vertex : vertices[group]) {
            if (vertex < 0 || vertex >= count) {
                return fail(ErrorCode::InvalidArgument, "vertex {} of group {} is not on the surface of {} vertices", vertex, group, count);
            }
        }
    }
    return {};
}

//=============================================================================================================

/** The sources of one hemisphere of source spaces: the first row of their values and the vertices of each. */
struct HemisphereSources
{
    Eigen::Index first = 0;                /**< Row of the first source of the hemisphere among all sources. */
    Eigen::Index total = 0;                /**< Number of sources of all source spaces. */
    std::vector<Eigen::VectorXi> vertices; /**< The vertices of each source of the hemisphere. */
};

/** The sources of hemisphere @p hemi of @p src, checked against a surface of @p count vertices. */
mne::Expected<HemisphereSources> hemisphere_sources(const SourceSpaces& src, int hemi, Eigen::Index count)
{
    if (hemi != 0 && hemi != 1) {
        return fail(ErrorCode::InvalidArgument, "the surface belongs to hemisphere {}, neither left (0) nor right (1)", hemi);
    }
    const char* hemiName = hemi == 0 ? "left" : "right";
    HemisphereSources sources;
    const SourceSpaceHemisphere* hemisphere = nullptr;
    for (std::int32_t space = 0; space < src.size(); ++space) {
        if (!hemisphere && src.hemiOf(space) == hemi) {
            hemisphere = src.hemisphereAt(space);
            sources.first = sources.total;
        }
        sources.total += src[space].vertno.size();
    }
    if (!hemisphere) {
        return fail(ErrorCode::InvalidArgument, "the source spaces have no {} hemisphere", hemiName);
    }
    if (hemisphere->np != count) {
        return fail(ErrorCode::InvalidArgument, "the {} surface has {} vertices, the source space of that hemisphere {}: not the same subject and hemisphere", hemiName, count,
                    hemisphere->np);
    }
    auto vertices = hemisphere->sourceVertices();
    if (!vertices) {
        return fail(ErrorCode::InvalidArgument, "the source space of the {} hemisphere: {}", hemiName, vertices.error().what());
    }
    sources.vertices = std::move(*vertices);
    return sources;
}

//=============================================================================================================

mne::Expected<Eigen::SparseMatrix<float>> value_matrix(const Mesh& mesh, int hemi, const SourceSpaces& src, const SurfaceSpread& spread)
{
    const auto sources = hemisphere_sources(src, hemi, mesh.rr.rows());
    if (!sources) {
        return std::unexpected(sources.error());
    }
    if (const auto checked = check_groups(mesh.rr.rows(), sources->vertices, std::ssize(sources->vertices), spread); !checked) {
        return std::unexpected(checked.error());
    }
    std::vector<WeightRow> rows;
    switch (spread.method) {
        case SurfaceSpreadMethod::FillThenSmooth:
            rows = fill_then_smooth_rows(mesh, sources->vertices, spread.steps);
            break;
        case SurfaceSpreadMethod::NearestWithinReach:
            rows = nearest_within_reach_rows(mesh, sources->vertices, spread.reach, spread.steps);
            break;
        case SurfaceSpreadMethod::Grow:
            rows = grow_rows(mesh, sources->vertices, spread.steps);
            break;
    }
    std::size_t entries = 0;
    for (const WeightRow& row : rows) {
        entries += row.size();
    }
    std::vector<Eigen::Triplet<float>> triplets;
    triplets.reserve(entries);
    for (std::size_t v = 0; v < rows.size(); ++v) {
        for (const auto& [source, weight] : rows[v]) {
            triplets.emplace_back(static_cast<int>(v), source, weight);
        }
        WeightRow().swap(rows[v]);
    }
    Eigen::SparseMatrix<float> matrix(mesh.rr.rows(), std::ssize(sources->vertices));
    matrix.setFromTriplets(triplets.begin(), triplets.end());
    return matrix;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<Eigen::VectorXf> spread_over_surface(const FreeSurferSurface& surface, const std::vector<Eigen::VectorXi>& vertices, const Eigen::VectorXd& values, const SurfaceSpread& spread)
{
    if (const auto checked = check_groups(surface.rr().rows(), vertices, values.size(), spread); !checked) {
        return std::unexpected(checked.error());
    }
    const Mesh mesh{surface.rr(), surface.tris()};
    switch (spread.method) {
        case SurfaceSpreadMethod::FillThenSmooth:
            return fill_then_smooth(mesh, vertices, values, spread.steps);
        case SurfaceSpreadMethod::NearestWithinReach:
            return nearest_within_reach(mesh, vertices, values, spread.reach, spread.steps);
        case SurfaceSpreadMethod::Grow:
            return grow(mesh, vertices, values, spread.steps);
    }
    return fail(ErrorCode::InvalidArgument, "an unknown spreading over the surface");
}

//=============================================================================================================

mne::Expected<Eigen::VectorXf> map_source_values(const FreeSurferSurface& surface, const SourceSpaces& src, const Eigen::VectorXd& values, const SurfaceSpread& spread)
{
    const auto sources = hemisphere_sources(src, surface.hemi(), surface.rr().rows());
    if (!sources) {
        return std::unexpected(sources.error());
    }
    if (values.size() != sources->total) {
        return fail(ErrorCode::InvalidArgument, "{} values for {} sources", values.size(), sources->total);
    }
    return spread_over_surface(surface, sources->vertices, values.segment(sources->first, std::ssize(sources->vertices)), spread);
}

//=============================================================================================================

mne::Expected<Eigen::SparseMatrix<float>> source_value_matrix(const FreeSurferSurface& surface, const SourceSpaces& src, const SurfaceSpread& spread)
{
    return value_matrix(Mesh{surface.rr(), surface.tris()}, surface.hemi(), src, spread);
}

//=============================================================================================================

mne::Expected<Eigen::SparseMatrix<float>> source_value_matrix(const Eigen::MatrixX3f& rr, const Eigen::MatrixX3i& tris, int hemi, const SourceSpaces& src, const SurfaceSpread& spread)
{
    if (tris.size() > 0 && (tris.minCoeff() < 0 || tris.maxCoeff() >= rr.rows())) {
        return fail(ErrorCode::InvalidArgument, "triangles of vertices that a surface of {} vertices does not have", rr.rows());
    }
    return value_matrix(Mesh{rr, tris}, hemi, src, spread);
}

} // namespace mne::viz
