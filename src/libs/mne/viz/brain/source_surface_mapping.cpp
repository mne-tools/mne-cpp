//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     source_surface_mapping.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of map_source_values() and spread_over_surface().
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
#include <set>
#include <utility>

//=============================================================================================================
// DEFINE NAMESPACE
//=============================================================================================================

namespace mne::viz
{

namespace
{

//=============================================================================================================
/**
 * @param[in] surface   A surface.
 *
 * @return The neighbours of each vertex, once per triangle edge, in the order of the triangles.
 */
std::vector<std::vector<int>> edge_neighbours(const FreeSurferSurface& surface)
{
    std::vector<std::vector<int>> neighbours(static_cast<std::size_t>(surface.rr().rows()));
    for (Eigen::Index t = 0; t < surface.tris().rows(); ++t) {
        for (int k = 0; k < 3; ++k) {
            const int a = surface.tris()(t, k);
            const int b = surface.tris()(t, (k + 1) % 3);
            neighbours[static_cast<std::size_t>(a)].push_back(b);
            neighbours[static_cast<std::size_t>(b)].push_back(a);
        }
    }
    return neighbours;
}

//=============================================================================================================
/**
 * @param[in] surface   A surface.
 *
 * @return The neighbours of each vertex, each once and in increasing order.
 */
std::vector<Eigen::VectorXi> unique_neighbours(const FreeSurferSurface& surface)
{
    std::vector<std::set<int>> sets(static_cast<std::size_t>(surface.rr().rows()));
    for (Eigen::Index t = 0; t < surface.tris().rows(); ++t) {
        for (int k = 0; k < 3; ++k) {
            const int a = surface.tris()(t, k);
            sets[static_cast<std::size_t>(a)].insert(surface.tris()(t, (k + 1) % 3));
            sets[static_cast<std::size_t>(a)].insert(surface.tris()(t, (k + 2) % 3));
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

Eigen::VectorXf fill_then_smooth(const FreeSurferSurface& surface, const std::vector<Eigen::VectorXi>& vertices, const Eigen::VectorXd& values, int smoothing)
{
    const auto count = static_cast<std::size_t>(surface.rr().rows());
    const std::vector<std::vector<int>> neighbours = edge_neighbours(surface);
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

Eigen::VectorXf nearest_within_reach(const FreeSurferSurface& surface, const std::vector<Eigen::VectorXi>& vertices, const Eigen::VectorXd& values, float reach, int smoothing)
{
    const Eigen::MatrixX3f& rr = surface.rr();
    const std::vector<Eigen::VectorXi> neighbours = unique_neighbours(surface);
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

Eigen::VectorXf grow(const FreeSurferSurface& surface, const std::vector<Eigen::VectorXi>& vertices, const Eigen::VectorXd& values, int steps)
{
    const auto count = static_cast<std::size_t>(surface.rr().rows());
    const std::vector<std::vector<int>> neighbours = edge_neighbours(surface);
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

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::Expected<Eigen::VectorXf> spread_over_surface(const FreeSurferSurface& surface, const std::vector<Eigen::VectorXi>& vertices, const Eigen::VectorXd& values, const SurfaceSpread& spread)
{
    const Eigen::Index count = surface.rr().rows();
    if (count == 0) {
        return fail(ErrorCode::InvalidArgument, "the surface has no vertices");
    }
    if (std::ssize(vertices) != values.size()) {
        return fail(ErrorCode::InvalidArgument, "{} groups of vertices for {} values", vertices.size(), values.size());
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
    switch (spread.method) {
        case SurfaceSpreadMethod::FillThenSmooth:
            return fill_then_smooth(surface, vertices, values, spread.steps);
        case SurfaceSpreadMethod::NearestWithinReach:
            return nearest_within_reach(surface, vertices, values, spread.reach, spread.steps);
        case SurfaceSpreadMethod::Grow:
            return grow(surface, vertices, values, spread.steps);
    }
    return fail(ErrorCode::InvalidArgument, "an unknown spreading over the surface");
}

//=============================================================================================================

mne::Expected<Eigen::VectorXf> map_source_values(const FreeSurferSurface& surface, const SourceSpaces& src, const Eigen::VectorXd& values, const SurfaceSpread& spread)
{
    const char* hemiName = surface.hemi() == 0 ? "left" : "right";
    if (surface.hemi() != 0 && surface.hemi() != 1) {
        return fail(ErrorCode::InvalidArgument, "the surface belongs to hemisphere {}, neither left (0) nor right (1)", surface.hemi());
    }
    Eigen::Index sources = 0;
    Eigen::Index first = -1;
    const SourceSpaceHemisphere* hemisphere = nullptr;
    for (std::int32_t space = 0; space < src.size(); ++space) {
        if (!hemisphere && src.hemiOf(space) == surface.hemi()) {
            hemisphere = src.hemisphereAt(space);
            first = sources;
        }
        sources += src[space].vertno.size();
    }
    if (!hemisphere) {
        return fail(ErrorCode::InvalidArgument, "the source spaces have no {} hemisphere", hemiName);
    }
    if (values.size() != sources) {
        return fail(ErrorCode::InvalidArgument, "{} values for {} sources", values.size(), sources);
    }
    if (hemisphere->np != surface.rr().rows()) {
        return fail(ErrorCode::InvalidArgument, "the {} surface has {} vertices, the source space of that hemisphere {}: not the same subject and hemisphere", hemiName,
                    surface.rr().rows(), hemisphere->np);
    }
    const auto vertices = hemisphere->sourceVertices();
    if (!vertices) {
        return fail(ErrorCode::InvalidArgument, "the source space of the {} hemisphere: {}", hemiName, vertices.error().what());
    }
    return spread_over_surface(surface, *vertices, values.segment(first, std::ssize(*vertices)), spread);
}

} // namespace mne::viz
