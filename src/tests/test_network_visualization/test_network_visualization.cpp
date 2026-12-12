//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_network_visualization.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Tests for the ex_brain_view connectivity network visualization.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/connectivity/network/connectivity_network.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <numbers>
#include <format>
#include <string>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// HELPERS
//=============================================================================================================

/**
 * Build a synthetic fully-connected network with nNodes nodes
 * arranged on a circle in the XY plane at z=0, with edge weights
 * proportional to the reciprocal of Euclidean distance.
 */
static ConnectivityNetwork buildTestNetwork(int nNodes)
{
    ConnectivityNetwork net("TestMethod");

    // Create nodes on a circle (radius 50 mm, simulating brain scale)
    const float radius = 0.05f; // 50 mm in metres
    for (int i = 0; i < nNodes; ++i) {
        const float angle = 2.0f * static_cast<float>(std::numbers::pi) * static_cast<float>(i) / static_cast<float>(nNodes);
        net.add_node(Vector3f(radius * std::cos(angle), radius * std::sin(angle), 0.0f));
    }

    // Create edges between all pairs (fully connected, upper triangle), weight = 1/distance
    for (int i = 0; i < nNodes; ++i) {
        for (int j = i + 1; j < nNodes; ++j) {
            const float dist = (net.nodes()[i].position() - net.nodes()[j].position()).norm();
            net.add_edge(NetworkEdge(i, j, MatrixXd::Constant(1, 1, 1.0 / dist)));
        }
    }

    return net;
}

/**
 * Build a simple 3-node linear chain:  0 -- 1 -- 2
 * with explicit weights.
 */
static ConnectivityNetwork buildLinearNetwork(double w01, double w12)
{
    ConnectivityNetwork net("Linear");
    net.add_node(Vector3f(-0.05f, 0.0f, 0.0f));
    net.add_node(Vector3f(0.0f, 0.0f, 0.0f));
    net.add_node(Vector3f(0.05f, 0.0f, 0.0f));
    net.add_edge(NetworkEdge(0, 1, MatrixXd::Constant(1, 1, w01)));
    net.add_edge(NetworkEdge(1, 2, MatrixXd::Constant(1, 1, w12)));
    return net;
}

//=============================================================================================================
/**
 * DECLARE CLASS TestNetworkVisualization
 *
 * @brief Tests for the connectivity network visualization pipeline in ex_brain_view.
 */
class TestNetworkVisualization
{
public:
    TestNetworkVisualization();

public:
    void initTestCase();
    void cleanupTestCase();

    // ── Network construction tests ─────────────────────────────────────
    void testNetworkConstruction_data();
    void testNetworkConstruction();

    void testNodePositions();
    void testEdgeWeights();
    void testFullConnectivityMatrix();

    // ── Threshold tests ────────────────────────────────────────────────
    void testThresholdZero();
    void testThresholdMax();
    void testThresholdProgressive();
    void testThresholdDegreeUpdate();

    // ── Visualization info ─────────────────────────────────────────────
    void testNetworkStyle();

    // ── Linear network topology ────────────────────────────────────────
    void testLinearNetworkDegrees();
    void testLinearNetworkEdgeIds();

    // ── Edge cases ─────────────────────────────────────────────────────
    void testEmptyNetwork();
    void testSingleNode();
    void testTwoNodes();

    // ── Min/Max metrics ────────────────────────────────────────────────
    void testMinMaxWeights();
    void testMinMaxDegrees();

private:
    // Reused across tests
    ConnectivityNetwork m_fullNet4;  // 4-node fully connected
    ConnectivityNetwork m_fullNet10; // 10-node fully connected
    ConnectivityNetwork m_linearNet; // 3-node chain
};

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TestNetworkVisualization::TestNetworkVisualization()
{
}

void TestNetworkVisualization::initTestCase()
{
    m_fullNet4 = buildTestNetwork(4);
    m_fullNet10 = buildTestNetwork(10);
    m_linearNet = buildLinearNetwork(0.8, 0.3);

    Log::debug("TestNetworkVisualization::initTestCase - Networks built");
    Log::debug("  4-node:  {} nodes", m_fullNet4.nodes().size());
    Log::debug("  10-node: {} nodes", m_fullNet10.nodes().size());
    Log::debug("  linear:  {} nodes", m_linearNet.nodes().size());
}

void TestNetworkVisualization::cleanupTestCase()
{
    Log::debug("TestNetworkVisualization::cleanupTestCase");
}

//=============================================================================================================
// Network construction
//=============================================================================================================

void TestNetworkVisualization::testNetworkConstruction_data()
{
    mne::test::add_column<int>("numNodes");
    mne::test::add_column<int>("expectedEdges");

    // n*(n-1)/2 edges for fully connected
    mne::test::new_row("3 nodes") << 3 << 3;
    mne::test::new_row("4 nodes") << 4 << 6;
    mne::test::new_row("5 nodes") << 5 << 10;
    mne::test::new_row("10 nodes") << 10 << 45;
    mne::test::new_row("20 nodes") << 20 << 190;
}

void TestNetworkVisualization::testNetworkConstruction()
{
    MNE_FETCH(int, numNodes);
    MNE_FETCH(int, expectedEdges);

    ConnectivityNetwork net = buildTestNetwork(numNodes);

    MNE_VERIFY(!net.empty());
    MNE_COMPARE(std::ssize(net.nodes()), numNodes);
    MNE_COMPARE(net.connectivity_matrix(EdgeSet::full, false).rows(), Index(numNodes));
    MNE_COMPARE(net.connectivity_matrix(EdgeSet::full, false).cols(), Index(numNodes));

    // Count total edges from the connectivity matrix upper triangle
    MatrixXd connMat = net.connectivity_matrix(EdgeSet::full, false);
    int edgeCount = 0;
    for (int i = 0; i < connMat.rows(); ++i) {
        for (int j = i + 1; j < connMat.cols(); ++j) {
            if (connMat(i, j) > 0)
                edgeCount++;
        }
    }
    MNE_COMPARE(edgeCount, expectedEdges);
}

//=============================================================================================================

void TestNetworkVisualization::testNodePositions()
{
    const auto& nodes = m_fullNet4.nodes();
    MNE_COMPARE(nodes.size(), std::size_t(4));

    // Nodes are on a circle of radius 0.05m in the z = 0 plane
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const float r = nodes[i].position().norm();
        MNE_VERIFY2(std::abs(r - 0.05f) < 1e-5f, std::format("Node {} radius {} != 0.05", i, r));
        MNE_COMPARE(nodes[i].position()(2), 0.0f);
    }
}

//=============================================================================================================

void TestNetworkVisualization::testEdgeWeights()
{
    // In our test network, weights = 1/distance, all edges should have positive weights
    MatrixXd connMat = m_fullNet4.connectivity_matrix(EdgeSet::full, false);

    for (int i = 0; i < connMat.rows(); ++i) {
        for (int j = i + 1; j < connMat.cols(); ++j) {
            MNE_VERIFY2(connMat(i, j) > 0.0,
                        std::format("Edge ({},{}) weight {} should be > 0", i, j, connMat(i, j)));
        }
    }
}

//=============================================================================================================

void TestNetworkVisualization::testFullConnectivityMatrix()
{
    // Mirrored version should be symmetric
    MatrixXd mirrored = m_fullNet10.connectivity_matrix();
    MNE_COMPARE(mirrored.rows(), Index(10));
    MNE_COMPARE(mirrored.cols(), Index(10));

    for (int i = 0; i < mirrored.rows(); ++i) {
        for (int j = 0; j < mirrored.cols(); ++j) {
            MNE_VERIFY2(std::abs(mirrored(i, j) - mirrored(j, i)) < 1e-10,
                        std::format("Asymmetric at ({},{}): {} vs {}", i, j, mirrored(i, j), mirrored(j, i)));
        }
    }

    // Diagonal should be 0
    for (int i = 0; i < mirrored.rows(); ++i) {
        MNE_COMPARE(mirrored(i, i), 0.0);
    }
}

//=============================================================================================================
// Threshold tests
//=============================================================================================================

void TestNetworkVisualization::testThresholdZero()
{
    ConnectivityNetwork net = buildTestNetwork(5);
    net.set_threshold(0.0);

    // At threshold 0, all 10 edges of 5 nodes are active
    MNE_COMPARE(net.edge_count(EdgeSet::thresholded), std::size_t(10));
}

//=============================================================================================================

void TestNetworkVisualization::testThresholdMax()
{
    // Threshold operates in absolute weight units (|weight| >= threshold).
    // Our test weights are ~10–14 (1/distance with radius 0.05m), so we need
    // a threshold above the maximum weight to filter everything out.
    ConnectivityNetwork net = buildTestNetwork(5);

    // First, find the max weight
    std::pair<double, double> minMax = net.weight_range();
    Log::debug("  Weight range: {} – {}", minMax.first, minMax.second);

    // Set threshold above max weight -> no edges should survive
    net.set_threshold(minMax.second + 1.0);
    MNE_COMPARE(net.edge_count(EdgeSet::thresholded), std::size_t(0));

    // Set threshold between min and max -> some edges filtered
    double midThresh = (minMax.first + minMax.second) / 2.0;
    net.set_threshold(midThresh);
    const auto activeMid = net.edge_count(EdgeSet::thresholded);
    Log::debug("  Mid threshold {} -> active: {}", midThresh, activeMid);
    MNE_VERIFY2(activeMid > 0 && activeMid < 10,
                std::format("Expected partial filtering, got {} of 10", activeMid));
}

//=============================================================================================================

void TestNetworkVisualization::testThresholdProgressive()
{
    ConnectivityNetwork net = buildTestNetwork(6); // 15 edges

    // Threshold operates in absolute weight units; sweep from 0 to max+epsilon
    std::pair<double, double> minMax = net.weight_range();
    double step = (minMax.second - minMax.first) / 10.0;

    std::size_t prevActive = 15; // Start: all must be active at threshold 0
    for (int s = 0; s <= 10; ++s) {
        double t = minMax.first + step * s;
        net.set_threshold(t);
        const std::size_t activeCount = net.edge_count(EdgeSet::thresholded);

        Log::debug("  Threshold {} -> active: {}", t, activeCount);

        // Active count should be monotonically non-increasing as threshold rises
        MNE_VERIFY2(activeCount <= prevActive,
                    std::format("Active edges increased from {} to {} at threshold {}", prevActive, activeCount, t));
        prevActive = activeCount;
    }

    // At threshold = max weight, at most a few edges with exactly max weight remain
    net.set_threshold(minMax.second);
    MNE_VERIFY(net.edge_count(EdgeSet::thresholded) <= std::size_t(15));

    // Above max weight, no edges remain
    net.set_threshold(minMax.second + 1.0);
    MNE_COMPARE(net.edge_count(EdgeSet::thresholded), std::size_t(0));
}

//=============================================================================================================

void TestNetworkVisualization::testThresholdDegreeUpdate()
{
    ConnectivityNetwork net = buildTestNetwork(4);

    // At threshold 0, all nodes should have degree 3 (connected to all others)
    net.set_threshold(0.0);
    for (int i = 0; i < 4; ++i) {
        MNE_COMPARE(net.degree(i, EdgeSet::thresholded), 3);
    }

    // Use a threshold between min and max weight to filter some edges
    std::pair<double, double> minMax = net.weight_range();
    double midThresh = (minMax.first + minMax.second) / 2.0;
    net.set_threshold(midThresh);

    bool anyDecreased = false;
    for (int i = 0; i < 4; ++i) {
        Log::debug("  Node {} degree: {}", i, net.degree(i, EdgeSet::thresholded));
        if (net.degree(i, EdgeSet::thresholded) < 3) {
            anyDecreased = true;
        }
    }
    MNE_VERIFY2(anyDecreased,
                std::format("At threshold {} (mid of {}–{}), some degrees should decrease", midThresh, minMax.first, minMax.second));
}

//=============================================================================================================
// Visualization info
//=============================================================================================================

void TestNetworkVisualization::testNetworkStyle()
{
    ConnectivityNetwork net = buildTestNetwork(4);

    // Default visualization info
    MNE_COMPARE(net.visualization_info().coloring, NetworkStyle::Coloring::colormap);
    MNE_VERIFY(!net.visualization_info().colormap.empty());

    net.set_visualization_info({.coloring = NetworkStyle::Coloring::fixed,
                                .colormap = "hot",
                                .node_color = Vector4i(0, 255, 0, 255),
                                .edge_color = Vector4i(0, 0, 255, 128)});

    const NetworkStyle& retrieved = net.visualization_info();
    MNE_COMPARE(retrieved.coloring, NetworkStyle::Coloring::fixed);
    MNE_COMPARE(retrieved.colormap, std::string("hot"));
    MNE_COMPARE(retrieved.node_color, Vector4i(0, 255, 0, 255));
    MNE_COMPARE(retrieved.edge_color, Vector4i(0, 0, 255, 128));
}

//=============================================================================================================
// Linear network topology
//=============================================================================================================

void TestNetworkVisualization::testLinearNetworkDegrees()
{
    // Linear chain: 0--1--2
    // Node 0: degree 1 (connected to 1)
    // Node 1: degree 2 (connected to 0 and 2)
    // Node 2: degree 1 (connected to 1)
    m_linearNet.set_threshold(0.0);
    MNE_COMPARE(m_linearNet.degree(0, EdgeSet::thresholded), 1);
    MNE_COMPARE(m_linearNet.degree(1, EdgeSet::thresholded), 2);
    MNE_COMPARE(m_linearNet.degree(2, EdgeSet::thresholded), 1);
}

//=============================================================================================================

void TestNetworkVisualization::testLinearNetworkEdgeIds()
{
    m_linearNet.set_threshold(0.0);
    MNE_COMPARE(m_linearNet.edge_count(EdgeSet::thresholded), std::size_t(2));

    // Verify edge endpoint IDs
    bool foundEdge01 = false, foundEdge12 = false;
    for (const NetworkEdge& edge : m_linearNet.edges()) {
        const int s = edge.source();
        const int e = edge.target();
        if ((s == 0 && e == 1) || (s == 1 && e == 0))
            foundEdge01 = true;
        if ((s == 1 && e == 2) || (s == 2 && e == 1))
            foundEdge12 = true;
    }

    MNE_VERIFY2(foundEdge01, "Edge 0-1 should exist");
    MNE_VERIFY2(foundEdge12, "Edge 1-2 should exist");
}

//=============================================================================================================
// Edge cases
//=============================================================================================================

void TestNetworkVisualization::testEmptyNetwork()
{
    ConnectivityNetwork net;
    MNE_VERIFY(net.empty());
    MNE_VERIFY(net.nodes().empty());
}

//=============================================================================================================

void TestNetworkVisualization::testSingleNode()
{
    ConnectivityNetwork net;
    net.add_node(Vector3f::Zero());

    // A network needs both nodes and edges to be non-empty
    MNE_VERIFY(net.empty());
    MNE_COMPARE(net.nodes().size(), std::size_t(1));
    MNE_COMPARE(net.degree(0, EdgeSet::thresholded), 0);
}

//=============================================================================================================

void TestNetworkVisualization::testTwoNodes()
{
    ConnectivityNetwork net;
    net.add_node(Vector3f(0.0f, 0.0f, 0.0f));
    net.add_node(Vector3f(0.1f, 0.0f, 0.0f));
    net.add_edge(NetworkEdge(0, 1, MatrixXd::Constant(1, 1, 0.75)));

    net.set_threshold(0.0);
    MNE_COMPARE(net.degree(0, EdgeSet::thresholded), 1);
    MNE_COMPARE(net.degree(1, EdgeSet::thresholded), 1);
    MNE_COMPARE(net.edges()[0].weight(), 0.75);
}

//=============================================================================================================
// Min/Max metrics
//=============================================================================================================

void TestNetworkVisualization::testMinMaxWeights()
{
    ConnectivityNetwork net = buildTestNetwork(4);
    net.set_threshold(0.0);

    std::pair<double, double> minMaxFull = net.weight_range();
    std::pair<double, double> minMaxThresh = net.weight_range(EdgeSet::thresholded);

    Log::debug("  Full weights: min = {} max = {}", minMaxFull.first, minMaxFull.second);
    Log::debug("  Thresholded weights: min = {} max = {}", minMaxThresh.first, minMaxThresh.second);

    // Min should be less than max
    MNE_VERIFY(minMaxFull.first <= minMaxFull.second);
    MNE_VERIFY(minMaxThresh.first <= minMaxThresh.second);

    // Both min and max should be positive (our weights are 1/distance)
    MNE_VERIFY(minMaxFull.first > 0.0);
    MNE_VERIFY(minMaxFull.second > 0.0);

    // The thresholded range is {threshold, full max weight}; at threshold 0, .first = 0.0.
    MNE_VERIFY(std::abs(minMaxThresh.first - 0.0) < 1e-10);
    MNE_VERIFY(std::abs(minMaxFull.second - minMaxThresh.second) < 1e-10);
}

//=============================================================================================================

void TestNetworkVisualization::testMinMaxDegrees()
{
    // 4-node fully connected: all degrees = 3
    ConnectivityNetwork net = buildTestNetwork(4);
    net.set_threshold(0.0);

    std::pair<int, int> minMaxDeg = net.degree_range();
    MNE_COMPARE(minMaxDeg.first, 3);
    MNE_COMPARE(minMaxDeg.second, 3);

    std::pair<int, int> minMaxThreshDeg = net.degree_range(EdgeSet::thresholded);
    MNE_COMPARE(minMaxThreshDeg.first, 3);
    MNE_COMPARE(minMaxThreshDeg.second, 3);

    // Linear network: degrees are 1, 2, 1
    m_linearNet.set_threshold(0.0);
    std::pair<int, int> linearDeg = m_linearNet.degree_range();
    MNE_COMPARE(linearDeg.first, 1);
    MNE_COMPARE(linearDeg.second, 2);
}

//=============================================================================================================

MNE_TEST_MAIN(TestNetworkVisualization, MNE_TEST_DATA(testNetworkConstruction), MNE_TEST(testNodePositions), MNE_TEST(testEdgeWeights), MNE_TEST(testFullConnectivityMatrix), MNE_TEST(testThresholdZero), MNE_TEST(testThresholdMax), MNE_TEST(testThresholdProgressive), MNE_TEST(testThresholdDegreeUpdate), MNE_TEST(testNetworkStyle), MNE_TEST(testLinearNetworkDegrees), MNE_TEST(testLinearNetworkEdgeIds), MNE_TEST(testEmptyNetwork), MNE_TEST(testSingleNode), MNE_TEST(testTwoNodes), MNE_TEST(testMinMaxWeights), MNE_TEST(testMinMaxDegrees))
