//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_surface_math.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Tests for surface geometry tool functions (patch info, morph maps, smoothing, etc.).
 */

//=============================================================================================================
// Include tool sources
//=============================================================================================================

// --- mne_add_patch_info ---
#define main _patch_info_main_unused
#include "../../tools/surface/mne_add_patch_info/main.cpp"
#undef main

// --- mne_morph_labels ---
#define main _morph_labels_main_unused
#include "../../tools/surface/mne_morph_labels/main.cpp"
#undef main

// --- mne_make_morph_maps ---
#define main _morph_maps_main_unused
#include "../../tools/surface/mne_make_morph_maps/main.cpp"
#undef main

// --- mne_make_eeg_layout ---
#define main _eeg_layout_main_unused
#include "../../tools/surface/mne_make_eeg_layout/main.cpp"
#undef main

// --- mne_smooth ---
#define main _smooth_main_unused
#include "../../tools/inverse/mne_smooth/main.cpp"
#undef main

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <cmath>
#include <algorithm>

//=============================================================================================================
// Helper: build an icosahedron mesh for testing
//=============================================================================================================

static void buildTestIcosahedron(MatrixX3f& rr, MatrixX3i& tris, float radius = 1.0f)
{
    const float phi = (1.0f + std::sqrt(5.0f)) / 2.0f;

    rr.resize(12, 3);
    rr.row(0) = Vector3f(-1, phi, 0).normalized() * radius;
    rr.row(1) = Vector3f(1, phi, 0).normalized() * radius;
    rr.row(2) = Vector3f(-1, -phi, 0).normalized() * radius;
    rr.row(3) = Vector3f(1, -phi, 0).normalized() * radius;
    rr.row(4) = Vector3f(0, -1, phi).normalized() * radius;
    rr.row(5) = Vector3f(0, 1, phi).normalized() * radius;
    rr.row(6) = Vector3f(0, -1, -phi).normalized() * radius;
    rr.row(7) = Vector3f(0, 1, -phi).normalized() * radius;
    rr.row(8) = Vector3f(phi, 0, -1).normalized() * radius;
    rr.row(9) = Vector3f(phi, 0, 1).normalized() * radius;
    rr.row(10) = Vector3f(-phi, 0, -1).normalized() * radius;
    rr.row(11) = Vector3f(-phi, 0, 1).normalized() * radius;

    tris.resize(20, 3);
    tris << 0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11,
        1, 5, 9, 5, 11, 4, 11, 10, 2, 10, 7, 6, 7, 1, 8,
        3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8, 3, 8, 9,
        4, 9, 5, 2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1;
}

//=============================================================================================================

class TestToolSurfaceMath
{
public:
    void initTestCase();

    // --- buildAdjacency tests ---
    void testBuildAdjacencyIcosahedron();
    void testBuildAdjacencyVertexDegrees();
    void testBuildAdjacencyTriangle();

    // --- multiSourceDijkstra tests ---
    void testDijkstraSingleSource();
    void testDijkstraMultipleSource();
    void testDijkstraDistances();
    void testDijkstraAllVertices();

    // --- Nearest label vertex tests ---
    void testBuildNearestMapIdentity();
    void testBuildNearestMapScaled();
    void testBuildNearestMapOffset();

    // --- computeMorphMap tests ---
    void testComputeMorphMapIdentity();
    void testComputeMorphMapSparse();
    void testComputeMorphMapRowSum();

    // --- azimuthalProjection tests ---
    void testAzimuthalProjectionNorthPole();
    void testAzimuthalProjectionEquator();
    void testAzimuthalProjectionSymmetry();

    // --- buildSmoothingOperator tests ---
    void testSmoothingOperatorSize();
    void testSmoothingOperatorRowSum();
    void testSmoothingOperatorConnectivity();
    void testSmoothingOperatorIteration();

    void cleanupTestCase();

private:
    std::string m_sResourcePath;
};

//=============================================================================================================

void TestToolSurfaceMath::initTestCase()
{
    std::string binDir = mne::utf8_from_path(mne::executable_dir());
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
}

//=============================================================================================================
// buildAdjacency tests
//=============================================================================================================

void TestToolSurfaceMath::testBuildAdjacencyIcosahedron()
{
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);

    auto adj = buildAdjacency(rr, tris);
    MNE_COMPARE((int)adj.size(), 12); // 12 vertices

    // Each vertex of an icosahedron has exactly 5 neighbors
    for (int i = 0; i < 12; i++) {
        MNE_COMPARE((int)adj[i].size(), 5);
    }
}

void TestToolSurfaceMath::testBuildAdjacencyVertexDegrees()
{
    // Simple triangle: 3 vertices, 1 triangle
    MatrixX3f rr(3, 3);
    rr << 0, 0, 0, 1, 0, 0, 0, 1, 0;
    MatrixX3i tris(1, 3);
    tris << 0, 1, 2;

    auto adj = buildAdjacency(rr, tris);
    MNE_COMPARE((int)adj.size(), 3);
    // Each vertex connects to 2 others
    MNE_COMPARE((int)adj[0].size(), 2);
    MNE_COMPARE((int)adj[1].size(), 2);
    MNE_COMPARE((int)adj[2].size(), 2);
}

void TestToolSurfaceMath::testBuildAdjacencyTriangle()
{
    // Verify edge weights are Euclidean distances
    MatrixX3f rr(3, 3);
    rr << 0, 0, 0, 3, 0, 0, 0, 4, 0;
    MatrixX3i tris(1, 3);
    tris << 0, 1, 2;

    auto adj = buildAdjacency(rr, tris);
    // Edge 0→1 should have distance 3.0
    bool found01 = false;
    for (auto& [neighbor, dist] : adj[0]) {
        if (neighbor == 1) {
            MNE_VERIFY(std::abs(dist - 3.0f) < 1e-4f);
            found01 = true;
        }
        if (neighbor == 2) {
            MNE_VERIFY(std::abs(dist - 4.0f) < 1e-4f);
        }
    }
    MNE_VERIFY(found01);
}

//=============================================================================================================
// multiSourceDijkstra tests
//=============================================================================================================

void TestToolSurfaceMath::testDijkstraSingleSource()
{
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);
    auto adj = buildAdjacency(rr, tris);

    VectorXi sourceVerts(1);
    sourceVerts << 0;

    VectorXi nearest;
    VectorXf dist;
    multiSourceDijkstra(adj, sourceVerts, 12, nearest, dist);

    MNE_COMPARE(nearest.size(), (Eigen::Index)12);
    MNE_COMPARE(dist.size(), (Eigen::Index)12);
    // Source vertex should map to itself with distance 0
    MNE_COMPARE(nearest(0), 0);
    MNE_VERIFY(dist(0) < 1e-6f);
    // All vertices should map to source 0
    for (int i = 0; i < 12; i++) {
        MNE_COMPARE(nearest(i), 0);
        MNE_VERIFY(dist(i) >= 0.0f);
    }
}

void TestToolSurfaceMath::testDijkstraMultipleSource()
{
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);
    auto adj = buildAdjacency(rr, tris);

    VectorXi sourceVerts(2);
    sourceVerts << 0, 3; // Two source vertices on opposite sides

    VectorXi nearest;
    VectorXf dist;
    multiSourceDijkstra(adj, sourceVerts, 12, nearest, dist);

    // Each source vertex should map to itself
    MNE_COMPARE(nearest(0), 0);
    MNE_COMPARE(nearest(3), 3);
    // All vertices should map to either source 0 or 3
    for (int i = 0; i < 12; i++) {
        MNE_VERIFY(nearest(i) == 0 || nearest(i) == 3);
    }
}

void TestToolSurfaceMath::testDijkstraDistances()
{
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);
    auto adj = buildAdjacency(rr, tris);

    VectorXi sourceVerts(1);
    sourceVerts << 0;

    VectorXi nearest;
    VectorXf dist;
    multiSourceDijkstra(adj, sourceVerts, 12, nearest, dist);

    // Neighbors of vertex 0 should have shorter distance than non-neighbors
    float maxNeighborDist = 0;
    for (auto& [neighbor, edgeDist] : adj[0]) {
        maxNeighborDist = std::max(maxNeighborDist, dist(neighbor));
    }

    // Non-neighbor vertices should have distance >= max neighbor distance
    for (int i = 0; i < 12; i++) {
        bool isNeighbor = false;
        for (auto& [neighbor, edgeDist] : adj[0]) {
            if (neighbor == i)
                isNeighbor = true;
        }
        if (!isNeighbor && i != 0) {
            MNE_VERIFY(dist(i) >= maxNeighborDist - 1e-5f);
        }
    }
}

void TestToolSurfaceMath::testDijkstraAllVertices()
{
    // When all vertices are sources, each maps to itself with distance 0
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);
    auto adj = buildAdjacency(rr, tris);

    VectorXi sourceVerts(12);
    for (int i = 0; i < 12; i++)
        sourceVerts(i) = i;

    VectorXi nearest;
    VectorXf dist;
    multiSourceDijkstra(adj, sourceVerts, 12, nearest, dist);

    for (int i = 0; i < 12; i++) {
        MNE_COMPARE(nearest(i), i);
        MNE_VERIFY(dist(i) < 1e-6f);
    }
}

//=============================================================================================================
// Nearest label vertex tests
//=============================================================================================================

void TestToolSurfaceMath::testBuildNearestMapIdentity()
{
    // Same source and destination → each vertex maps to itself
    MatrixX3f sphere(4, 3);
    sphere << 1, 0, 0, 0, 1, 0, 0, 0, 1, -1, 0, 0;

    for (int i = 0; i < 4; i++) {
        MNE_COMPARE(nearest_label_vertex(sphere, i, sphere), i);
    }
}

void TestToolSurfaceMath::testBuildNearestMapScaled()
{
    // Scaled sphere → same nearest mapping
    MatrixX3f src(3, 3);
    src << 1, 0, 0, 0, 1, 0, 0, 0, 1;

    MatrixX3f dst(3, 3);
    dst << 2, 0, 0, 0, 2, 0, 0, 0, 2; // Same directions, different magnitudes

    for (int i = 0; i < 3; i++) {
        MNE_COMPARE(nearest_label_vertex(src, i, dst), i);
    }
}

void TestToolSurfaceMath::testBuildNearestMapOffset()
{
    MatrixX3f src(2, 3);
    src << 1, 0, 0, -1, 0, 0; // Two dipolar sources

    MatrixX3f dst(3, 3);
    dst << 0.9f, 0.1f, 0, -0.8f, 0.2f, 0, 0, 0, 1; // 3 destinations

    MNE_COMPARE(nearest_label_vertex(src, 0, dst), 0);
    MNE_COMPARE(nearest_label_vertex(src, 1, dst), 1);
    // A non-identity order and unequal sizes catch reversed source and destination indices.
    dst.row(0).swap(dst.row(2));
    MNE_COMPARE(nearest_label_vertex(src, 0, dst), 2);
    MNE_COMPARE(nearest_label_vertex(dst, 2, src), 0);
}

//=============================================================================================================
// computeMorphMap tests
//=============================================================================================================

void TestToolSurfaceMath::testComputeMorphMapIdentity()
{
    // Same sphere on both sides: every vertex maps onto itself
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);

    SparseMatrix<double> M = MorphMap::compute(rr, tris, rr).toEigen();
    MNE_COMPARE(M.rows(), (Eigen::Index)12);
    MNE_COMPARE(M.cols(), (Eigen::Index)12);
    MNE_VERIFY((MatrixXd(M) - MatrixXd::Identity(12, 12)).cwiseAbs().maxCoeff() < 1e-5);
}

void TestToolSurfaceMath::testComputeMorphMapSparse()
{
    // A destination point maps to the three corners of the triangle it falls into
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris, 50.0f);

    MatrixX3f dst(2, 3);
    dst.row(0) = (rr.row(tris(4, 0)) + rr.row(tris(4, 1)) + rr.row(tris(4, 2))).normalized() * 3.0f;
    dst.row(1) = (0.6f * rr.row(tris(9, 0)) + 0.3f * rr.row(tris(9, 1)) + 0.1f * rr.row(tris(9, 2))).normalized();

    MatrixXd M(MorphMap::compute(rr, tris, dst).toEigen());
    MNE_COMPARE(M.rows(), (Eigen::Index)2);
    MNE_COMPARE(M.cols(), (Eigen::Index)12);
    for (int c = 0; c < 3; ++c) {
        MNE_VERIFY(std::abs(M(0, tris(4, c)) - 1.0 / 3.0) < 1e-4);
    }
    MNE_VERIFY(M(1, tris(9, 0)) > M(1, tris(9, 1)));
    MNE_VERIFY(M(1, tris(9, 1)) > M(1, tris(9, 2)));
    MNE_VERIFY(M(1, tris(9, 2)) > 0.0);
    MNE_COMPARE((M.array() != 0.0).count(), (Eigen::Index)6);
}

void TestToolSurfaceMath::testComputeMorphMapRowSum()
{
    // Rows are barycentric weights: they sum to 1 and give the foot of the point on a face plane
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);

    MatrixX3f dst(40, 3);
    for (int i = 0; i < dst.rows(); ++i) {
        const float z = -0.95f + 1.9f * i / (dst.rows() - 1);
        const float phi = 2.4f * i;
        const float r = std::sqrt(1.0f - z * z);
        dst.row(i) = Vector3f(r * std::cos(phi), r * std::sin(phi), z);
    }

    SparseMatrix<double> M = MorphMap::compute(rr, tris, dst).toEigen();
    const VectorXd rowSums = M * VectorXd::Ones(12);
    MNE_VERIFY((rowSums.array() - 1.0).abs().maxCoeff() < 1e-5);

    const MatrixXd mapped = M * rr.cast<double>();
    for (int i = 0; i < dst.rows(); ++i) {
        // Unit icosahedron inradius is 0.7947: the foot is at most 1 - 0.7947 away
        MNE_VERIFY((mapped.row(i) - dst.row(i).cast<double>()).norm() < 0.21);
        MNE_VERIFY(mapped.row(i).norm() > 0.79);
    }
}

//=============================================================================================================
// azimuthalProjection tests
//=============================================================================================================

void TestToolSurfaceMath::testAzimuthalProjectionNorthPole()
{
    // Point at the "north pole" of a sphere → should project to center
    Vector3f center(0, 0, 0);
    Vector3f pos(0, 0, 1); // Top of unit sphere
    float radius = 1.0f;
    float x = 0.0f, y = 0.0f;
    azimuthalProjection(pos, center, radius, x, y);

    // North pole → center of projection
    MNE_VERIFY(std::abs(x) < 1e-4f);
    MNE_VERIFY(std::abs(y) < 1e-4f);
}

void TestToolSurfaceMath::testAzimuthalProjectionEquator()
{
    // Points on the equator → should project to a circle
    Vector3f center(0, 0, 0);
    float radius = 1.0f;

    float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f;
    azimuthalProjection(Vector3f(1, 0, 0), center, radius, x1, y1);
    azimuthalProjection(Vector3f(0, 1, 0), center, radius, x2, y2);

    float dist1 = std::sqrt(x1 * x1 + y1 * y1);
    float dist2 = std::sqrt(x2 * x2 + y2 * y2);

    // Both should be at the same distance from center (equidistant projection)
    MNE_VERIFY(std::abs(dist1 - dist2) < 0.1f);
    MNE_VERIFY(dist1 > 0);
}

void TestToolSurfaceMath::testAzimuthalProjectionSymmetry()
{
    // Symmetric points should project symmetrically
    Vector3f center(0, 0, 0);
    float radius = 1.0f;
    float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f;

    azimuthalProjection(Vector3f(1, 0, 0), center, radius, x1, y1);
    azimuthalProjection(Vector3f(-1, 0, 0), center, radius, x2, y2);

    // Should be symmetric about origin
    MNE_VERIFY(std::abs(x1 + x2) < 0.1f);
    MNE_VERIFY(std::abs(y1 + y2) < 0.1f);
}

//=============================================================================================================
// buildSmoothingOperator tests
//=============================================================================================================

void TestToolSurfaceMath::testSmoothingOperatorSize()
{
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);

    SparseMatrix<double> S = buildSmoothingOperator(tris, 12);
    MNE_COMPARE(S.rows(), (Eigen::Index)12);
    MNE_COMPARE(S.cols(), (Eigen::Index)12);
}

void TestToolSurfaceMath::testSmoothingOperatorRowSum()
{
    // Each row should sum to 1.0 (it's an averaging operator)
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);

    SparseMatrix<double> S = buildSmoothingOperator(tris, 12);

    for (int i = 0; i < 12; i++) {
        double rowSum = 0;
        for (SparseMatrix<double>::InnerIterator it(S, i); it; ++it) {
            rowSum += it.value();
        }
        MNE_VERIFY(std::abs(rowSum - 1.0) < 1e-10);
    }
}

void TestToolSurfaceMath::testSmoothingOperatorConnectivity()
{
    // Diagonal should be 0 (no self-contribution), off-diagonal > 0 for neighbors
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);

    SparseMatrix<double> S = buildSmoothingOperator(tris, 12);

    for (int i = 0; i < 12; i++) {
        MNE_VERIFY(std::abs(S.coeff(i, i)) < 1e-10); // No self-weight
    }

    // Non-zero off-diagonals should correspond to mesh edges
    MNE_VERIFY(S.nonZeros() == 12 * 5); // 12 vertices × 5 neighbors each
}

void TestToolSurfaceMath::testSmoothingOperatorIteration()
{
    // Apply smoothing operator to a delta function → should spread to neighbors
    MatrixX3f rr;
    MatrixX3i tris;
    buildTestIcosahedron(rr, tris);

    SparseMatrix<double> S = buildSmoothingOperator(tris, 12);

    VectorXd data = VectorXd::Zero(12);
    data(0) = 1.0; // Delta at vertex 0

    VectorXd smoothed = S * data;

    // Vertex 0 should now be 0 (no self-weight)
    MNE_VERIFY(std::abs(smoothed(0)) < 1e-10);
    // Neighbors of vertex 0 should have 1/5 each
    MNE_VERIFY(smoothed.sum() > 0.99); // Total mass preserved
}

//=============================================================================================================

void TestToolSurfaceMath::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestToolSurfaceMath, MNE_TEST(testBuildAdjacencyIcosahedron), MNE_TEST(testBuildAdjacencyVertexDegrees), MNE_TEST(testBuildAdjacencyTriangle), MNE_TEST(testDijkstraSingleSource), MNE_TEST(testDijkstraMultipleSource), MNE_TEST(testDijkstraDistances), MNE_TEST(testDijkstraAllVertices), MNE_TEST(testBuildNearestMapIdentity), MNE_TEST(testBuildNearestMapScaled), MNE_TEST(testBuildNearestMapOffset), MNE_TEST(testComputeMorphMapIdentity), MNE_TEST(testComputeMorphMapSparse), MNE_TEST(testComputeMorphMapRowSum), MNE_TEST(testAzimuthalProjectionNorthPole), MNE_TEST(testAzimuthalProjectionEquator), MNE_TEST(testAzimuthalProjectionSymmetry), MNE_TEST(testSmoothingOperatorSize), MNE_TEST(testSmoothingOperatorRowSum), MNE_TEST(testSmoothingOperatorConnectivity), MNE_TEST(testSmoothingOperatorIteration))
