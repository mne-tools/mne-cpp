//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     brainsurface.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    CPU mesh build, per-vertex colour packing and QRhi vertex / index buffer management for cortical and BEM surfaces.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brainsurface.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/viz/views/ray_picking.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Geometry>
#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

namespace mne::viz
{

namespace
{
uint32_t withAlpha(uint32_t color, uint32_t alpha)
{
    return (color & 0x00FFFFFFu) | ((alpha & 0xFFu) << 24);
}

uint32_t curvatureGray(const std::vector<float>& curvature, int index)
{
    return (index >= 0 && index < std::ssize(curvature) && curvature[index] > 0.0f)
        ? 0x40u
        : 0xAAu;
}

// Overlay alpha is blended into RGB here because the shader keeps the curvature grey in the alpha channel.
uint32_t overCortex(uint32_t overlay, uint32_t gray)
{
    const uint32_t a = overlay >> 24;
    uint32_t rgb = 0;
    for (int shift = 0; shift < 24; shift += 8) {
        const uint32_t c = (overlay >> shift) & 0xFFu;
        rgb |= ((c * a + gray * (255u - a) + 127u) / 255u) << shift;
    }
    return withAlpha(rgb, gray);
}

/**
 * Splits every triangle into four at the midpoints of its edges until there are at least @p minVertices vertices. The
 * vertices so far keep their indices and the new ones follow; a new normal is the normalized mean of its edge's.
 */
void subdivide(std::vector<VertexData>& vertices, std::vector<uint32_t>& indices, int minVertices)
{
    while (std::ssize(vertices) < minVertices && !indices.empty()) {
        std::unordered_map<std::uint64_t, uint32_t> midpoints;
        const auto midpoint = [&vertices, &midpoints](uint32_t a, uint32_t b) {
            const std::uint64_t key = (static_cast<std::uint64_t>(std::min(a, b)) << 32) | std::max(a, b);
            const auto [it, inserted] = midpoints.try_emplace(key, static_cast<uint32_t>(vertices.size()));
            if (inserted) {
                const VertexData middle{0.5f * (vertices[a].pos + vertices[b].pos), (vertices[a].norm + vertices[b].norm).normalized()};
                vertices.push_back(middle);
            }
            return it->second;
        };
        std::vector<uint32_t> refined;
        refined.reserve(indices.size() * 4);
        for (std::size_t t = 0; t + 2 < indices.size(); t += 3) {
            const uint32_t a = indices[t];
            const uint32_t b = indices[t + 1];
            const uint32_t c = indices[t + 2];
            const uint32_t ab = midpoint(a, b);
            const uint32_t bc = midpoint(b, c);
            const uint32_t ca = midpoint(c, a);
            refined.insert(refined.end(), {a, ab, ca, ab, b, bc, ca, bc, c, ab, bc, ca});
        }
        indices = std::move(refined);
    }
}

/** The neighbours of each of @p vertexCount vertices along the edges of @p triangleCount triangles, ascending. */
template<typename Corner>
std::vector<Eigen::VectorXi> mesh_neighbors(std::size_t vertexCount, std::size_t triangleCount, const Corner& corner)
{
    std::vector<std::set<int>> sets(vertexCount);
    for (std::size_t t = 0; t < triangleCount; ++t) {
        const std::array<int, 3> v = {corner(t, 0), corner(t, 1), corner(t, 2)};
        for (std::size_t k = 0; k < 3; ++k) {
            sets[static_cast<std::size_t>(v[k])].insert(v[(k + 1) % 3]);
            sets[static_cast<std::size_t>(v[k])].insert(v[(k + 2) % 3]);
        }
    }
    std::vector<Eigen::VectorXi> neighbors(vertexCount);
    for (std::size_t k = 0; k < vertexCount; ++k) {
        neighbors[k].resize(std::ssize(sets[k]));
        Eigen::Index index = 0;
        for (const int vertex : sets[k]) {
            neighbors[k][index++] = vertex;
        }
    }
    return neighbors;
}
} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrainSurface::BrainSurface() = default;

//=============================================================================================================

BrainSurface::~BrainSurface() = default;

//=============================================================================================================

void BrainSurface::markGeometryDirty()
{
    ++m_geometryGeneration;
    m_bAABBDirty = true;
}

//=============================================================================================================

GPUStream BrainSurface::geometryStream() const
{
    return {m_vertexData.data(), static_cast<std::uint32_t>(m_vertexData.size() * sizeof(VertexData)), m_geometryGeneration};
}

GPUStream BrainSurface::colorStream() const
{
    return {m_colors.data(), static_cast<std::uint32_t>(m_colors.size() * sizeof(uint32_t)), m_colorGeneration};
}

GPUStream BrainSurface::annotationStream() const
{
    return {m_annotationColors.data(), static_cast<std::uint32_t>(m_annotationColors.size() * sizeof(uint32_t)), m_annotationGeneration};
}

GPUStream BrainSurface::indexStream() const
{
    return {m_indexData.data(), static_cast<std::uint32_t>(m_indexData.size() * sizeof(uint32_t)), m_indexGeneration};
}

//=============================================================================================================

void BrainSurface::setGeometry(std::vector<VertexData> vertices, std::vector<uint32_t> indices, const Color& color)
{
    m_vertexData = std::move(vertices);
    m_originalVertexData = m_vertexData;
    m_indexData = std::move(indices);
    m_indexCount = static_cast<uint32_t>(m_indexData.size());
    ++m_indexGeneration;
    markGeometryDirty();
    m_defaultColor = color;
    m_baseColor = color;
    m_colors.resize(m_vertexData.size());
    m_annotationColors.assign(m_vertexData.size(), 0u);
    m_vertexLabelIds.assign(m_vertexData.size(), -1);
    ++m_annotationGeneration;
    if (m_hasAnnotation)
        addAnnotation(m_annotation);
    updateVertexColors();
}

//=============================================================================================================

void BrainSurface::fromSurface(const mne::FreeSurferSurface& surf)
{
    const Eigen::MatrixXf& rr = surf.rr();
    const Eigen::MatrixXf& nn = surf.nn();
    const Eigen::MatrixXi& tris = surf.tris();
    const Eigen::VectorXf& curv = surf.curv();
    m_curvature.resize(curv.size());
    for (int i = 0; i < curv.size(); ++i)
        m_curvature[i] = curv[i];

    std::vector<VertexData> vertices(rr.rows());
    for (int i = 0; i < rr.rows(); ++i)
        vertices[i] = {Eigen::Vector3f(rr(i, 0), rr(i, 1), rr(i, 2)), Eigen::Vector3f(nn(i, 0), nn(i, 1), nn(i, 2))};
    std::vector<uint32_t> indices(tris.rows() * 3);
    for (int i = 0; i < tris.rows(); ++i)
        for (int j = 0; j < 3; ++j)
            indices[3 * i + j] = tris(i, j);
    setGeometry(std::move(vertices), std::move(indices), Color::white());
}

//=============================================================================================================

void BrainSurface::fromBemSurface(const mne::BEMSurface& surf, const Color& color, int minVertices)
{
    m_curvature.clear();

    const auto nVerts = static_cast<int>(surf.rr.rows());
    Eigen::MatrixX3f nn = surf.nn;
    if (nn.rows() != nVerts) {
        nn = mne::FreeSurferSurface::compute_normals(Eigen::MatrixX3f(surf.rr), Eigen::MatrixX3i(surf.itris));
    }
    std::vector<VertexData> vertices(nVerts);
    for (int i = 0; i < nVerts; ++i)
        vertices[i] = {Eigen::Vector3f(surf.rr(i, 0), surf.rr(i, 1), surf.rr(i, 2)), Eigen::Vector3f(nn(i, 0), nn(i, 1), nn(i, 2))};
    std::vector<uint32_t> indices(surf.itris.rows() * 3);
    for (int i = 0; i < surf.itris.rows(); ++i)
        for (int j = 0; j < 3; ++j)
            indices[3 * i + j] = surf.itris(i, j);
    subdivide(vertices, indices, minVertices);
    setGeometry(std::move(vertices), std::move(indices), color);
}

void BrainSurface::createFromData(const Eigen::MatrixX3f& vertices, const Eigen::MatrixX3i& triangles, const Color& color)
{
    createFromData(vertices, mne::FreeSurferSurface::compute_normals(vertices, triangles), triangles, color);
}

void BrainSurface::createFromData(const Eigen::MatrixX3f& vertices, const Eigen::MatrixX3f& normals, const Eigen::MatrixX3i& triangles, const Color& color)
{
    m_curvature.clear();

    std::vector<VertexData> verts(vertices.rows());
    for (int i = 0; i < vertices.rows(); ++i)
        verts[i] = {Eigen::Vector3f(vertices(i, 0), vertices(i, 1), vertices(i, 2)), Eigen::Vector3f(normals(i, 0), normals(i, 1), normals(i, 2))};
    std::vector<uint32_t> indices(triangles.rows() * 3);
    for (int i = 0; i < triangles.rows(); ++i)
        for (int j = 0; j < 3; ++j)
            indices[3 * i + j] = triangles(i, j);
    setGeometry(std::move(verts), std::move(indices), color);
}

//=============================================================================================================

Eigen::MatrixX3f BrainSurface::vertexPositions() const
{
    Eigen::MatrixX3f rr(m_vertexData.size(), 3);
    for (int i = 0; i < std::ssize(m_vertexData); ++i) {
        rr(i, 0) = m_vertexData[i].pos.x();
        rr(i, 1) = m_vertexData[i].pos.y();
        rr(i, 2) = m_vertexData[i].pos.z();
    }
    return rr;
}

//=============================================================================================================

Eigen::MatrixX3f BrainSurface::vertexNormals() const
{
    Eigen::MatrixX3f nn(m_vertexData.size(), 3);
    for (int i = 0; i < std::ssize(m_vertexData); ++i) {
        nn(i, 0) = m_vertexData[i].norm.x();
        nn(i, 1) = m_vertexData[i].norm.y();
        nn(i, 2) = m_vertexData[i].norm.z();
    }
    return nn;
}

//=============================================================================================================

bool BrainSurface::loadAnnotation(const std::filesystem::path& path)
{
    mne::FreeSurferAnnotation annotation;
    if (!mne::FreeSurferAnnotation::read(path, annotation)) {
        mne::Log::warning("BrainSurface: Failed to load annotation from {}", mne::utf8_from_path(path));
        return false;
    }
    addAnnotation(annotation);
    return true;
}

void BrainSurface::addAnnotation(const mne::FreeSurferAnnotation& annotation)
{
    m_annotation = annotation;
    m_hasAnnotation = true;

    // Per-vertex label ids and colours, so hover lookups and drawing need no search
    const Eigen::VectorXi& vertices = m_annotation.getVertices();
    const Eigen::VectorXi& labelIds = m_annotation.getLabelIds();
    const mne::FreeSurferColorTable& ct = m_annotation.getColortable();
    std::unordered_map<int, uint32_t> labelColors;
    for (int c = 0; c < ct.numEntries; ++c)
        labelColors.insert_or_assign(ct.table(c, 4), pack_abgr(ct.table(c, 0), ct.table(c, 1), ct.table(c, 2)));
    m_vertexLabelIds.assign(m_vertexData.size(), -1);
    m_annotationColors.assign(m_vertexData.size(), 0u);
    for (int i = 0; i < labelIds.rows(); ++i) {
        const int v = vertices(i);
        if (v < 0 || v >= std::ssize(m_vertexData))
            continue;
        m_vertexLabelIds[v] = labelIds(i);
        const auto color = labelColors.find(labelIds(i));
        m_annotationColors[v] = color == labelColors.end() ? 0u : color->second;
    }
    ++m_annotationGeneration;
}

//=============================================================================================================

void BrainSurface::labelElements(int verticesPerElement)
{
    if (verticesPerElement <= 0)
        return;
    // Alpha 0 keeps element keys apart from atlas colours, which are opaque
    for (int v = 0; v < std::ssize(m_annotationColors); ++v) {
        const uint32_t key = uint32_t(v / verticesPerElement + 1);
        m_annotationColors[v] = pack_abgr(key & 0xFFu, (key >> 8) & 0xFFu, (key >> 16) & 0xFFu, 0u);
    }
    ++m_annotationGeneration;
}

//=============================================================================================================

void BrainSurface::setVisible(bool visible)
{
    m_visible = visible;
}

//=============================================================================================================

void BrainSurface::setVisualizationMode(VisualizationMode mode)
{
    // The colour stream holds the same data in every mode; each view picks the channel by uniform
    m_visMode = mode;
}

//=============================================================================================================

void BrainSurface::applySourceEstimateColors(const std::vector<uint32_t>& colors)
{
    m_visMode = ModeSourceEstimate;
    m_stcColors = colors;

    // Preserve the neutral curvature grey in alpha so Surface mode can still render the light/dark
    // cortex while RGB carries the source-estimate colours.
    const int n = static_cast<int>(std::min(colors.size(), m_colors.size()));
    for (int i = 0; i < n; ++i) {
        m_colors[i] = overCortex(colors[i], curvatureGray(m_curvature, i));
    }
    ++m_colorGeneration;
}

//=============================================================================================================

void BrainSurface::clearSourceEstimateColors()
{
    m_stcColors.clear();
    m_visMode = ModeSurface;
    updateVertexColors();
}

//=============================================================================================================

void BrainSurface::setUseDefaultColor(bool useDefault)
{
    m_baseColor = useDefault ? m_defaultColor : Color::white();
    updateVertexColors();
}

//=============================================================================================================

void BrainSurface::setColor(const Color& color)
{
    m_defaultColor = color;
    m_baseColor = color;
    updateVertexColors();
}

void BrainSurface::setCurvature(const Eigen::VectorXf& curvature)
{
    m_curvature.clear();
    if (curvature.size() == std::ssize(m_vertexData)) {
        m_curvature.assign(curvature.data(), curvature.data() + curvature.size());
    }
    updateVertexColors();
}

//=============================================================================================================

void BrainSurface::updateVertexColors()
{
    // Cortex: curvature grey; other surfaces (BEM, sensors, ...): the base colour
    if (!m_curvature.empty() && m_curvature.size() == m_colors.size()) {
        for (int i = 0; i < std::ssize(m_colors); ++i) {
            const uint32_t val = curvatureGray(m_curvature, i);
            m_colors[i] = pack_abgr(val, val, val, val);
        }
    } else {
        std::ranges::fill(m_colors, pack_abgr(m_baseColor.r, m_baseColor.g, m_baseColor.b, m_baseColor.a));
    }

    // Source-estimate colours stay in the colour stream: each view selects its overlay by uniform
    const int n = static_cast<int>(std::min(m_stcColors.size(), m_colors.size()));
    for (int i = 0; i < n; ++i) {
        m_colors[i] = overCortex(m_stcColors[i], curvatureGray(m_curvature, i));
    }
    ++m_colorGeneration;
}

float BrainSurface::minX() const
{
    float minVal = std::numeric_limits<float>::max();
    for (const auto& v : m_vertexData) {
        if (v.pos.x() < minVal)
            minVal = v.pos.x();
    }
    return minVal;
}

float BrainSurface::maxX() const
{
    float maxVal = std::numeric_limits<float>::lowest();
    for (const auto& v : m_vertexData) {
        if (v.pos.x() > maxVal)
            maxVal = v.pos.x();
    }
    return maxVal;
}

void BrainSurface::translateX(float offset)
{
    for (auto& v : m_vertexData) {
        v.pos.x() += offset;
    }
    markGeometryDirty();
}

//=============================================================================================================

void BrainSurface::transform(const Eigen::Matrix4f& m)
{
    // Normals transform with the inverse transpose of the upper-left 3x3, so non-uniform scales keep them normal
    const Eigen::Matrix3f normalMat = m.topLeftCorner<3, 3>().inverse().transpose();

    for (auto& v : m_vertexData) {
        const Eigen::Vector4f p = m * v.pos.homogeneous();
        v.pos = p.head<3>() / p.w();
        v.norm = (normalMat * v.norm).normalized();
    }
    markGeometryDirty();
}

//=============================================================================================================

void BrainSurface::applyTransform(const Eigen::Matrix4f& m)
{
    m_vertexData = m_originalVertexData;
    if (!m.isIdentity()) {
        transform(m);
    } else {
        markGeometryDirty();
    }
}

//=============================================================================================================

std::vector<Eigen::VectorXi> BrainSurface::computeNeighbors() const
{
    return mesh_neighbors(m_vertexData.size(), m_indexData.size() / 3, [this](std::size_t t, std::size_t k) {
        return static_cast<int>(m_indexData[3 * t + k]);
    });
}

//=============================================================================================================

std::vector<uint32_t> BrainSurface::triangleIndices() const
{
    return m_indexData;
}

//=============================================================================================================

std::shared_ptr<const SurfaceGeometry> BrainSurface::loadedGeometry() const
{
    auto geometry = std::make_shared<SurfaceGeometry>();
    geometry->rr.resize(std::ssize(m_originalVertexData), 3);
    for (Eigen::Index i = 0; i < geometry->rr.rows(); ++i) {
        geometry->rr.row(i) = m_originalVertexData[static_cast<std::size_t>(i)].pos.transpose();
    }
    geometry->tris.resize(std::ssize(m_indexData) / 3, 3);
    for (Eigen::Index t = 0; t < geometry->tris.rows(); ++t) {
        for (Eigen::Index k = 0; k < 3; ++k) {
            geometry->tris(t, k) = static_cast<int>(m_indexData[static_cast<std::size_t>(3 * t + k)]);
        }
    }
    return geometry;
}

//=============================================================================================================

std::vector<Eigen::VectorXi> SurfaceGeometry::neighbors() const
{
    return mesh_neighbors(static_cast<std::size_t>(rr.rows()), static_cast<std::size_t>(tris.rows()), [this](std::size_t t, std::size_t k) {
        return tris(static_cast<Eigen::Index>(t), static_cast<Eigen::Index>(k));
    });
}

//=============================================================================================================

Eigen::MatrixX3f BrainSurface::verticesAsMatrix() const
{
    Eigen::MatrixX3f mat(m_vertexData.size(), 3);
    for (int i = 0; i < std::ssize(m_vertexData); ++i) {
        mat(i, 0) = m_vertexData[i].pos.x();
        mat(i, 1) = m_vertexData[i].pos.y();
        mat(i, 2) = m_vertexData[i].pos.z();
    }
    return mat;
}


//=============================================================================================================

void BrainSurface::boundingBox(Eigen::Vector3f& min, Eigen::Vector3f& max) const
{
    if (!m_bAABBDirty) {
        min = m_aabbMin;
        max = m_aabbMax;
        return;
    }

    if (m_vertexData.empty()) {
        min = Eigen::Vector3f(0, 0, 0);
        max = Eigen::Vector3f(0, 0, 0);
        return;
    }

    min = m_vertexData[0].pos;
    max = m_vertexData[0].pos;

    for (const auto& v : m_vertexData) {
        min = min.cwiseMin(v.pos);
        max = max.cwiseMax(v.pos);
    }

    m_aabbMin = min;
    m_aabbMax = max;
    m_bAABBDirty = false;
}

struct BrainSurface::Bvh
{
    struct Node
    {
        float min[3];
        float max[3];
        int first; // first triangle (leaf) or left child (inner node)
        int count; // triangles in a leaf, 0 for an inner node
        int right; // right child of an inner node
    };
    std::vector<Node> nodes;
    std::vector<int> triangles; // triangle indices, grouped by leaf
    std::uint64_t geometryGeneration = 0;
    std::uint64_t indexGeneration = 0;
};

namespace
{
constexpr int kBvhLeafSize = 4;
// Pads node bounds so a ray grazing a flat, axis-aligned box still enters it
constexpr float kBvhPad = 1e-6f;

void growBox(float* lo, float* hi, const Eigen::Vector3f& p)
{
    for (int a = 0; a < 3; ++a) {
        lo[a] = std::min(lo[a], p[a]);
        hi[a] = std::max(hi[a], p[a]);
    }
}

// Ray parameter where the ray enters the box, or +inf when it misses it before maxT
float enterBox(const float* lo, const float* hi, const float* origin, const float* invDir, float maxT)
{
    float tNear = 0.0f;
    float tFar = maxT;
    for (int a = 0; a < 3; ++a) {
        float t0 = (lo[a] - origin[a]) * invDir[a];
        float t1 = (hi[a] - origin[a]) * invDir[a];
        if (t0 > t1)
            std::swap(t0, t1);
        // NaN (origin on a slab plane of a ray parallel to it) keeps the previous bound
        tNear = t0 > tNear ? t0 : tNear;
        tFar = t1 < tFar ? t1 : tFar;
        if (tNear > tFar)
            return std::numeric_limits<float>::infinity();
    }
    return tNear;
}
} // namespace

//=============================================================================================================

const BrainSurface::Bvh& BrainSurface::bvh() const
{
    if (m_bvh && m_bvh->geometryGeneration == m_geometryGeneration && m_bvh->indexGeneration == m_indexGeneration)
        return *m_bvh;

    auto tree = std::make_shared<Bvh>();
    tree->geometryGeneration = m_geometryGeneration;
    tree->indexGeneration = m_indexGeneration;
    const int triangleCount = int(m_indexData.size() / 3);

    // Triangle boxes in one contiguous array that the build partitions in place
    struct Item
    {
        float lo[3];
        int triangle;
        float hi[3];
        float pad;
    };
    std::vector<Item> items(static_cast<size_t>(triangleCount));
    for (int t = 0; t < triangleCount; ++t) {
        Item& item = items[size_t(t)];
        item.triangle = t;
        for (int a = 0; a < 3; ++a) {
            item.lo[a] = std::numeric_limits<float>::max();
            item.hi[a] = std::numeric_limits<float>::lowest();
        }
        for (int k = 0; k < 3; ++k)
            growBox(item.lo, item.hi, m_vertexData[m_indexData[3 * t + k]].pos);
    }
    tree->nodes.reserve(size_t(std::max(1, 2 * triangleCount / kBvhLeafSize + 1)));

    // Top-down build: split each node at the median box centre along its widest centre axis
    struct Task
    {
        int node;
        int begin;
        int end;
    };
    std::vector<Task> tasks;
    tree->nodes.push_back({});
    tasks.push_back({0, 0, triangleCount});
    while (!tasks.empty()) {
        const Task task = tasks.back();
        tasks.pop_back();
        Bvh::Node node{};
        float cLo[3];
        float cHi[3];
        for (int a = 0; a < 3; ++a) {
            node.min[a] = cLo[a] = std::numeric_limits<float>::max();
            node.max[a] = cHi[a] = std::numeric_limits<float>::lowest();
        }
        for (int i = task.begin; i < task.end; ++i) {
            const Item& item = items[size_t(i)];
            for (int a = 0; a < 3; ++a) {
                node.min[a] = std::min(node.min[a], item.lo[a]);
                node.max[a] = std::max(node.max[a], item.hi[a]);
                const float c = item.lo[a] + item.hi[a];
                cLo[a] = std::min(cLo[a], c);
                cHi[a] = std::max(cHi[a], c);
            }
        }
        for (int a = 0; a < 3; ++a) {
            node.min[a] -= kBvhPad;
            node.max[a] += kBvhPad;
        }

        const int axis = (cHi[1] - cLo[1] > cHi[0] - cLo[0]) ? ((cHi[2] - cLo[2] > cHi[1] - cLo[1]) ? 2 : 1)
                                                             : ((cHi[2] - cLo[2] > cHi[0] - cLo[0]) ? 2 : 0);
        if (task.end - task.begin <= kBvhLeafSize || cHi[axis] <= cLo[axis]) {
            node.first = task.begin;
            node.count = task.end - task.begin;
            tree->nodes[size_t(task.node)] = node;
            continue;
        }
        const int mid = (task.begin + task.end) / 2;
        std::nth_element(items.begin() + task.begin, items.begin() + mid, items.begin() + task.end,
                         [axis](const Item& l, const Item& r) { return l.lo[axis] + l.hi[axis] < r.lo[axis] + r.hi[axis]; });
        const int left = int(tree->nodes.size());
        const int right = left + 1;
        tree->nodes.resize(tree->nodes.size() + 2);
        node.first = left;
        node.count = 0;
        node.right = right;
        tree->nodes[size_t(task.node)] = node;
        tasks.push_back({right, mid, task.end});
        tasks.push_back({left, task.begin, mid});
    }

    tree->triangles.resize(size_t(triangleCount));
    for (int i = 0; i < triangleCount; ++i)
        tree->triangles[size_t(i)] = items[size_t(i)].triangle;

    m_bvh = std::move(tree);
    return *m_bvh;
}

//=============================================================================================================

bool BrainSurface::intersects(const Eigen::Vector3f& rayOrigin, const Eigen::Vector3f& rayDir, float& dist, int& vertexIdx) const
{
    vertexIdx = -1;
    if (m_vertexData.empty() || m_indexData.size() < 3)
        return false;

    const Bvh& tree = bvh();
    const float origin[3] = {rayOrigin.x(), rayOrigin.y(), rayOrigin.z()};
    const float invDir[3] = {1.0f / rayDir.x(), 1.0f / rayDir.y(), 1.0f / rayDir.z()};
    const viz::Ray ray{{rayOrigin.x(), rayOrigin.y(), rayOrigin.z()}, {rayDir.x(), rayDir.y(), rayDir.z()}};

    double closestDist = std::numeric_limits<double>::max();
    int closestTriangle = -1;

    // Möller–Trumbore (viz::intersect_ray_triangle) on the triangles of the leaves the ray enters, nearest
    // first. Median splits keep the depth near log2(triangles / leaf size), far below the stack size.
    int stack[64];
    int top = 0;
    stack[top++] = 0;
    while (top > 0) {
        const Bvh::Node& node = tree.nodes[size_t(stack[--top])];
        const float limit = closestDist < double(std::numeric_limits<float>::max()) ? float(closestDist) : std::numeric_limits<float>::max();
        if (enterBox(node.min, node.max, origin, invDir, limit) == std::numeric_limits<float>::infinity())
            continue;
        if (node.count == 0) {
            const Bvh::Node& l = tree.nodes[size_t(node.first)];
            const Bvh::Node& r = tree.nodes[size_t(node.right)];
            const float tl = enterBox(l.min, l.max, origin, invDir, limit);
            const float tr = enterBox(r.min, r.max, origin, invDir, limit);
            constexpr float miss = std::numeric_limits<float>::infinity();
            // Push the farther child first so the nearer one is visited next
            const bool leftFirst = tl <= tr;
            const int nearChild = leftFirst ? node.first : node.right;
            const int farChild = leftFirst ? node.right : node.first;
            if ((leftFirst ? tr : tl) != miss)
                stack[top++] = farChild;
            if ((leftFirst ? tl : tr) != miss)
                stack[top++] = nearChild;
            continue;
        }

        for (int i = node.first; i < node.first + node.count; ++i) {
            const int t = tree.triangles[size_t(i)];
            const Eigen::Vector3f& v0 = m_vertexData[m_indexData[3 * t]].pos;
            const Eigen::Vector3f& v1 = m_vertexData[m_indexData[3 * t + 1]].pos;
            const Eigen::Vector3f& v2 = m_vertexData[m_indexData[3 * t + 2]].pos;
            const std::optional<double> hitT = viz::intersect_ray_triangle(ray, {v0.x(), v0.y(), v0.z()}, {v1.x(), v1.y(), v1.z()},
                                                                           {v2.x(), v2.y(), v2.z()});
            if (hitT && *hitT < closestDist) {
                closestDist = *hitT;
                closestTriangle = t;
            }
        }
    }

    if (closestTriangle < 0)
        return false;

    // The vertex of the hit triangle nearest to the hit point, used for region lookup
    const Eigen::Vector3f hit = rayOrigin + static_cast<float>(closestDist) * rayDir;
    float best = std::numeric_limits<float>::max();
    for (int k = 0; k < 3; ++k) {
        const int v = int(m_indexData[3 * closestTriangle + k]);
        const float d = (m_vertexData[v].pos - hit).squaredNorm();
        if (d < best) {
            best = d;
            vertexIdx = v;
        }
    }
    dist = float(closestDist);
    return true;
}

//=============================================================================================================

std::string BrainSurface::getAnnotationLabel(int vertexIdx) const
{
    if (!m_hasAnnotation || vertexIdx < 0 || vertexIdx >= std::ssize(m_vertexLabelIds)) {
        return "";
    }
    const int labelId = m_vertexLabelIds[vertexIdx];
    if (labelId == -1)
        return "Unknown";

    const mne::FreeSurferColorTable& ct = m_annotation.getColortable();
    for (int i = 0; i < ct.numEntries; ++i) {
        if (ct.table(i, 4) == labelId) {
            std::string name = ct.struct_names[static_cast<std::size_t>(i)];
            // Remove null characters and trailing whitespace that might cause "strange signs"
            while (!name.empty() && (name.back() == '\0' || name.back() == ' ')) {
                name.pop_back();
            }
            return name;
        }
    }

    return "Unknown";
}

int BrainSurface::getAnnotationLabelId(int vertexIdx) const
{
    if (!m_hasAnnotation || vertexIdx < 0 || vertexIdx >= std::ssize(m_vertexLabelIds))
        return -1;
    return m_vertexLabelIds[vertexIdx];
}

void BrainSurface::setSelectedRegion(int regionId)
{
    m_selectedRegionId = regionId;
}

void BrainSurface::setSelected(bool selected)
{
    m_selected = selected;
}

void BrainSurface::setSelectedVertexRange(int start, int count)
{
    m_selectedVertexStart = start;
    m_selectedVertexCount = count;
}

std::optional<uint32_t> BrainSurface::selectedLabel() const
{
    if (m_selectedVertexStart >= 0 && m_selectedVertexCount > 0 && m_selectedVertexStart < std::ssize(m_annotationColors))
        return m_annotationColors[m_selectedVertexStart];
    if (m_selected && m_selectedRegionId != -1 && m_hasAnnotation) {
        const mne::FreeSurferColorTable& ct = m_annotation.getColortable();
        for (int c = 0; c < ct.numEntries; ++c) {
            if (ct.table(c, 4) == m_selectedRegionId)
                return pack_abgr(ct.table(c, 0), ct.table(c, 1), ct.table(c, 2));
        }
    }
    return std::nullopt;
}

} // namespace mne::viz
