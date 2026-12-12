//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_connectivity_network.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Tests for the ConnectivityNetwork, NetworkNode, and NetworkEdge classes.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/connectivity/network/connectivity_network.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <stdexcept>
#include <vector>
#include <string>
#include <cmath>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

using IntPair = std::pair<int, int>;
using DoublePair = std::pair<double, double>;
using FloatPair = std::pair<float, float>;

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestConnectivityNetwork
{
private:
    //=========================================================================================================
    /**
     * Build a small synthetic network: 4 nodes forming a diamond graph.
     *
     *   0 --0.8-- 1
     *   |         |
     *  0.5       0.3
     *   |         |
     *   2 --0.6-- 3
     */
    static ConnectivityNetwork buildDiamond()
    {
        ConnectivityNetwork net("TestCorrelation", 0.0);

        net.add_node(Vector3f(0, 0, 0));
        net.add_node(Vector3f(1, 0, 0));
        net.add_node(Vector3f(0, 1, 0));
        net.add_node(Vector3f(1, 1, 0));

        net.add_edge(NetworkEdge(1, 3, MatrixXd::Constant(1, 1, 0.3)));
        net.add_edge(NetworkEdge(0, 2, MatrixXd::Constant(1, 1, 0.5)));
        net.add_edge(NetworkEdge(2, 3, MatrixXd::Constant(1, 1, 0.6)));
        net.add_edge(NetworkEdge(0, 1, MatrixXd::Constant(1, 1, 0.8)));

        return net;
    }

    static ConnectivityNetwork twoNodes()
    {
        ConnectivityNetwork net("Test", 0.0);
        net.add_node(Vector3f::Zero());
        net.add_node(Vector3f::Zero());
        return net;
    }

public:
    //=========================================================================================================
    // NetworkNode
    //=========================================================================================================

    void testNode()
    {
        NetworkNode node(Vector3f(1.0f, 2.0f, 3.0f));
        MNE_COMPARE(node.position()(0), 1.0f);
        MNE_COMPARE(node.position()(2), 3.0f);
        MNE_VERIFY(node.edges().empty());

        MNE_VERIFY(!node.hub());
        node.set_hub(true);
        MNE_VERIFY(node.hub());
    }

    void testNodeEdgeIndices()
    {
        const ConnectivityNetwork net = buildDiamond();
        // Node 3 is the end of edge 0 (1->3) and edge 2 (2->3)
        MNE_COMPARE(net.nodes()[3].edges(), std::vector<int>({0, 2}));
        MNE_COMPARE(net.nodes()[0].edges(), std::vector<int>({1, 3}));
    }

    //=========================================================================================================
    // NetworkEdge
    //=========================================================================================================

    void testEdgeConstruction()
    {
        NetworkEdge edge(0, 1, MatrixXd::Constant(1, 1, 0.75));
        MNE_COMPARE(edge.source(), 0);
        MNE_COMPARE(edge.target(), 1);
        MNE_VERIFY(edge.active());
        MNE_COMPARE(edge.weight(), 0.75);

        edge.set_active(false);
        MNE_VERIFY(!edge.active());
        edge.set_weight(0.99);
        MNE_COMPARE(edge.weight(), 0.99);
    }

    void testEdgeAveragesAllWeights()
    {
        MatrixXd weights(1, 3);
        weights << 0.1, 0.5, 0.9;
        const NetworkEdge edge(2, 5, std::move(weights));
        MNE_VERIFY(std::abs(edge.weight() - 0.5) < 1e-12);
    }

    void testEdgeFrequencyBins()
    {
        MatrixXd binWeights(4, 1);
        binWeights << 0.1, 0.2, 0.3, 0.4;
        NetworkEdge edge(0, 1, std::move(binWeights));

        MNE_COMPARE(edge.frequency_bins(), IntPair(-1, -1));
        MNE_VERIFY(std::abs(edge.weight() - 0.25) < 1e-12);

        edge.set_frequency_bins({0, 1});
        MNE_COMPARE(edge.frequency_bins(), IntPair(0, 1));
        MNE_VERIFY(std::abs(edge.weight() - 0.15) < 1e-12);

        // A window reaching past the last bin is clipped
        edge.set_frequency_bins({2, 10});
        MNE_VERIFY(std::abs(edge.weight() - 0.35) < 1e-12);

        // An invalid window keeps the previous weight
        edge.set_frequency_bins({3, 1});
        MNE_VERIFY(std::abs(edge.weight() - 0.35) < 1e-12);
    }

    void testEdgeWeights()
    {
        MatrixXd weights(2, 2);
        weights << 0.1, 0.2, 0.3, 0.4;
        const NetworkEdge edge(0, 1, std::move(weights));
        MNE_COMPARE(edge.weights().rows(), Index(2));
        MNE_COMPARE(edge.weights().cols(), Index(2));
        MNE_COMPARE(edge.weights()(0, 0), 0.1);
    }

    void testEdgeZeroMatrix()
    {
        const NetworkEdge edge(0, 1, MatrixXd(0, 0));
        MNE_COMPARE(edge.weights().size(), Index(1));
        MNE_COMPARE(edge.weight(), 0.0);
    }

    //=========================================================================================================
    // Network construction
    //=========================================================================================================

    void testEmptyNetwork()
    {
        ConnectivityNetwork net;
        MNE_VERIFY(net.empty());
        MNE_COMPARE(net.method(), std::string("Unknown"));
        MNE_COMPARE(net.weight_range(), DoublePair(0.0, 0.0));
        MNE_COMPARE(net.degree_range(), IntPair(0, 0));

        net.set_method("WPLI");
        MNE_COMPARE(net.method(), std::string("WPLI"));
    }

    void testNetworkMethod()
    {
        const ConnectivityNetwork net("PLI", 0.5);
        MNE_COMPARE(net.method(), std::string("PLI"));
        MNE_COMPARE(net.threshold(), 0.5);
    }

    void testAddNodesAndEdges()
    {
        const ConnectivityNetwork net = buildDiamond();
        MNE_VERIFY(!net.empty());
        MNE_COMPARE(net.nodes().size(), std::size_t(4));
        MNE_COMPARE(net.edges().size(), std::size_t(4));
        MNE_COMPARE(net.edge_count(), std::size_t(4));
        MNE_COMPARE(net.edges()[0].source(), 1);
        MNE_COMPARE(net.edges()[0].target(), 3);
    }

    void testAddEdgeRejectsSelfLoopsAndInvalidNodes()
    {
        ConnectivityNetwork net = twoNodes();
        net.add_edge(NetworkEdge(1, 1, MatrixXd::Constant(1, 1, 0.9)));
        MNE_VERIFY(net.empty());

        MNE_VERIFY_THROWS_EXCEPTION(std::out_of_range, net.add_edge(NetworkEdge(0, 5, MatrixXd::Constant(1, 1, 0.7))));
        MNE_VERIFY_THROWS_EXCEPTION(std::out_of_range, net.add_edge(NetworkEdge(-1, 0, MatrixXd::Constant(1, 1, 0.7))));
        MNE_VERIFY(net.empty());
        MNE_VERIFY(net.nodes()[0].edges().empty());
    }

    void testAddEdgeAppliesThreshold()
    {
        ConnectivityNetwork net("Test", 0.5);
        net.add_node(Vector3f::Zero());
        net.add_node(Vector3f::Zero());
        net.add_node(Vector3f::Zero());
        net.add_edge(NetworkEdge(0, 1, MatrixXd::Constant(1, 1, 0.2)));
        net.add_edge(NetworkEdge(1, 2, MatrixXd::Constant(1, 1, -0.7)));

        MNE_VERIFY(!net.edges()[0].active());
        MNE_VERIFY(net.edges()[1].active());
        MNE_COMPARE(net.edge_count(EdgeSet::thresholded), std::size_t(1));
    }

    void testCopiesAreIndependent()
    {
        const ConnectivityNetwork original = buildDiamond();
        ConnectivityNetwork copy = original;
        copy.set_threshold(0.7);
        copy.normalize();

        MNE_VERIFY(original.edges()[1].active());
        MNE_COMPARE(original.edges()[3].weight(), 0.8);
        MNE_COMPARE(copy.edges()[3].weight(), 1.0);
        MNE_VERIFY(!copy.edges()[1].active());
    }

    //=========================================================================================================
    // Connectivity matrix
    //=========================================================================================================

    void testConnectivityMatrix()
    {
        const ConnectivityNetwork net = buildDiamond();
        const MatrixXd C = net.connectivity_matrix();

        MNE_COMPARE(C.rows(), Index(4));
        MNE_COMPARE(C.diagonal().cwiseAbs().sum(), 0.0);
        MNE_COMPARE(C(0, 1), 0.8);
        MNE_COMPARE(C(1, 0), 0.8);

        const MatrixXd upper = net.connectivity_matrix(EdgeSet::full, false);
        MNE_COMPARE(upper(1, 0), 0.0);
        MNE_COMPARE(upper(0, 1), 0.8);
    }

    void testThresholdedConnectivityMatrix()
    {
        ConnectivityNetwork net = buildDiamond();
        net.set_threshold(0.4);

        const MatrixXd C = net.connectivity_matrix(EdgeSet::thresholded);
        MNE_COMPARE(C(1, 3), 0.0);
        MNE_COMPARE(C(3, 1), 0.0);
        MNE_COMPARE(C(0, 1), 0.8);

        const MatrixXd upper = net.connectivity_matrix(EdgeSet::thresholded, false);
        MNE_COMPARE(upper(1, 0), 0.0);
        MNE_COMPARE(upper(0, 1), 0.8);
    }

    //=========================================================================================================
    // Threshold
    //=========================================================================================================

    void testThresholding()
    {
        ConnectivityNetwork net = buildDiamond();
        net.set_threshold(0.4);
        MNE_COMPARE(net.threshold(), 0.4);
        MNE_COMPARE(net.edge_count(EdgeSet::thresholded), std::size_t(3));
        MNE_VERIFY(!net.edges()[0].active());

        net.set_threshold(0.9);
        MNE_COMPARE(net.edge_count(EdgeSet::thresholded), std::size_t(0));
    }

    //=========================================================================================================
    // Degree and strength
    //=========================================================================================================

    void testDegree()
    {
        ConnectivityNetwork net = buildDiamond();
        MNE_COMPARE(net.degree(0), 2);
        MNE_COMPARE(net.degree(1, EdgeSet::full, EdgeDirection::in), 1);
        MNE_COMPARE(net.degree(0, EdgeSet::full, EdgeDirection::out), 2);
        MNE_COMPARE(net.degree(3, EdgeSet::full, EdgeDirection::in), 2);

        net.set_threshold(0.4);
        MNE_COMPARE(net.degree(0, EdgeSet::thresholded), 2);
        MNE_COMPARE(net.degree(3, EdgeSet::thresholded), 1);
        MNE_COMPARE(net.degree(3, EdgeSet::thresholded, EdgeDirection::in), 1);
        MNE_COMPARE(net.degree(1, EdgeSet::thresholded, EdgeDirection::out), 0);
    }

    void testStrength()
    {
        ConnectivityNetwork net = buildDiamond();
        MNE_VERIFY(std::abs(net.strength(0) - 1.3) < 1e-12);
        MNE_VERIFY(std::abs(net.strength(1, EdgeSet::full, EdgeDirection::in) - 0.8) < 1e-12);
        MNE_VERIFY(std::abs(net.strength(0, EdgeSet::full, EdgeDirection::out) - 1.3) < 1e-12);

        net.set_threshold(0.4);
        MNE_VERIFY(std::abs(net.strength(0, EdgeSet::thresholded) - 1.3) < 1e-12);
        MNE_VERIFY(std::abs(net.strength(3, EdgeSet::thresholded, EdgeDirection::in) - 0.6) < 1e-12);
        MNE_COMPARE(net.strength(1, EdgeSet::thresholded, EdgeDirection::out), 0.0);
    }

    void testMixedDirections()
    {
        ConnectivityNetwork net("Test", 1.0);
        for (int i = 0; i < 5; ++i) {
            net.add_node(Vector3f::Zero());
        }
        net.add_edge(NetworkEdge(0, 1, MatrixXd::Constant(1, 1, 0.5)));
        net.add_edge(NetworkEdge(0, 2, MatrixXd::Constant(1, 1, 0.25)));
        net.add_edge(NetworkEdge(3, 0, MatrixXd::Constant(1, 1, 2.0)));
        net.add_edge(NetworkEdge(4, 0, MatrixXd::Constant(1, 1, 1.5)));
        net.add_edge(NetworkEdge(3, 4, MatrixXd::Constant(1, 1, 8.0)));

        MNE_COMPARE(net.degree(0), 4);
        MNE_COMPARE(net.degree(0, EdgeSet::thresholded), 2);
        MNE_COMPARE(net.degree(0, EdgeSet::full, EdgeDirection::in), 2);
        MNE_COMPARE(net.degree(0, EdgeSet::thresholded, EdgeDirection::in), 2);
        MNE_COMPARE(net.degree(0, EdgeSet::full, EdgeDirection::out), 2);
        MNE_COMPARE(net.degree(0, EdgeSet::thresholded, EdgeDirection::out), 0);

        MNE_COMPARE(net.strength(0), 4.25);
        MNE_COMPARE(net.strength(0, EdgeSet::thresholded), 3.5);
        MNE_COMPARE(net.strength(0, EdgeSet::full, EdgeDirection::in), 3.5);
        MNE_COMPARE(net.strength(0, EdgeSet::full, EdgeDirection::out), 0.75);
    }

    void testTotalDegree()
    {
        ConnectivityNetwork net = buildDiamond();
        MNE_COMPARE(net.total_degree(), 8);
        net.set_threshold(0.4);
        MNE_COMPARE(net.total_degree(EdgeSet::thresholded), 6);
    }

    void testDegreeRanges()
    {
        ConnectivityNetwork net = buildDiamond();
        MNE_COMPARE(net.degree_range(), IntPair(2, 2));
        MNE_COMPARE(net.degree_range(EdgeSet::full, EdgeDirection::in), IntPair(0, 2));
        MNE_COMPARE(net.degree_range(EdgeSet::full, EdgeDirection::out), IntPair(0, 2));

        net.set_threshold(0.4);
        MNE_COMPARE(net.degree_range(EdgeSet::thresholded), IntPair(1, 2));
        MNE_COMPARE(net.degree_range(EdgeSet::thresholded, EdgeDirection::in), IntPair(0, 1));
        MNE_COMPARE(net.degree_range(EdgeSet::thresholded, EdgeDirection::out), IntPair(0, 2));
    }

    //=========================================================================================================
    // Weight ranges, frequency range, normalization
    //=========================================================================================================

    void testWeightRanges()
    {
        ConnectivityNetwork net = buildDiamond();
        MNE_COMPARE(net.weight_range(), DoublePair(0.3, 0.8));

        net.set_threshold(0.4);
        MNE_COMPARE(net.weight_range(EdgeSet::thresholded), DoublePair(0.4, 0.8));
    }

    void testWeightRangeUsesMagnitudes()
    {
        ConnectivityNetwork net = twoNodes();
        net.add_edge(NetworkEdge(0, 1, MatrixXd::Constant(1, 1, -0.9)));
        net.add_edge(NetworkEdge(1, 0, MatrixXd::Constant(1, 1, 0.2)));
        MNE_COMPARE(net.weight_range(), DoublePair(0.2, 0.9));
    }

    void testFrequencyRange()
    {
        ConnectivityNetwork net = twoNodes();
        net.add_edge(NetworkEdge(0, 1, (MatrixXd(4, 1) << 0.125, 0.125, 0.875, 0.875).finished()));
        net.add_edge(NetworkEdge(1, 0, (MatrixXd(4, 1) << 1.0, 1.0, -0.25, -0.25).finished()));

        const FloatPair unset(0.0f, 0.0f);
        net.set_frequency_range(3.0f, 1.0f);
        MNE_COMPARE(net.frequency_range(), unset);
        net.set_frequency_range(1.0f, 3.0f);
        MNE_COMPARE(net.frequency_range(), unset);

        net.set_sampling_frequency(8.0f);
        MNE_COMPARE(net.sampling_frequency(), 8.0f);
        net.set_fft_size(4);
        MNE_COMPARE(net.fft_size(), 4);
        net.set_frequency_range(1.0f, 5.0f);
        MNE_COMPARE(net.frequency_range(), unset);
        net.set_frequency_range(1.0f, 3.0f);
        MNE_COMPARE(net.frequency_range(), unset);

        // Scale factor fft/(sfreq/2) = 1, so 2..3 Hz maps to bins 2..3.
        net.set_used_freq_bins(4);
        MNE_COMPARE(net.used_freq_bins(), 4);
        net.set_frequency_range(2.0f, 3.0f);
        MNE_COMPARE(net.frequency_range(), FloatPair(2.0f, 3.0f));
        MNE_COMPARE(net.edges()[0].weight(), 0.875);
        MNE_COMPARE(net.edges()[1].weight(), -0.25);
        MNE_COMPARE(net.weight_range(), DoublePair(0.25, 0.875));
    }

    void testNormalize()
    {
        ConnectivityNetwork net = buildDiamond();
        net.set_threshold(0.4);
        net.normalize();

        MNE_COMPARE(net.weight_range().second, 1.0);
        MNE_VERIFY(std::abs(net.weight_range().first - 0.3 / 0.8) < 1e-12);
        MNE_VERIFY(std::abs(net.threshold() - 0.5) < 1e-12);
        MNE_COMPARE(net.edge_count(EdgeSet::thresholded), std::size_t(3));
    }

    void testNormalizeNegativeWeights()
    {
        ConnectivityNetwork net = twoNodes();
        net.add_edge(NetworkEdge(0, 1, MatrixXd::Constant(1, 1, -0.5)));
        net.normalize();
        MNE_COMPARE(net.edges()[0].weight(), -1.0);
    }

    void testNormalizeAllZeroIsNoOp()
    {
        ConnectivityNetwork net = twoNodes();
        net.add_edge(NetworkEdge(0, 1, MatrixXd::Constant(1, 1, 0.0)));
        net.normalize();
        MNE_COMPARE(net.edges()[0].weight(), 0.0);
    }

    //=========================================================================================================
    // NetworkStyle
    //=========================================================================================================

    void testNetworkStyle()
    {
        ConnectivityNetwork net;
        MNE_COMPARE(net.visualization_info().coloring, NetworkStyle::Coloring::colormap);

        net.set_visualization_info({.coloring = NetworkStyle::Coloring::fixed, .colormap = "hot"});
        MNE_COMPARE(net.visualization_info().coloring, NetworkStyle::Coloring::fixed);
        MNE_COMPARE(net.visualization_info().colormap, std::string("hot"));
    }
};

MNE_TEST_MAIN(TestConnectivityNetwork, MNE_TEST(testNode), MNE_TEST(testNodeEdgeIndices), MNE_TEST(testEdgeConstruction), MNE_TEST(testEdgeAveragesAllWeights), MNE_TEST(testEdgeFrequencyBins), MNE_TEST(testEdgeWeights), MNE_TEST(testEdgeZeroMatrix), MNE_TEST(testEmptyNetwork), MNE_TEST(testNetworkMethod), MNE_TEST(testAddNodesAndEdges), MNE_TEST(testAddEdgeRejectsSelfLoopsAndInvalidNodes), MNE_TEST(testAddEdgeAppliesThreshold), MNE_TEST(testCopiesAreIndependent), MNE_TEST(testConnectivityMatrix), MNE_TEST(testThresholdedConnectivityMatrix), MNE_TEST(testThresholding), MNE_TEST(testDegree), MNE_TEST(testStrength), MNE_TEST(testMixedDirections), MNE_TEST(testTotalDegree), MNE_TEST(testDegreeRanges), MNE_TEST(testWeightRanges), MNE_TEST(testWeightRangeUsesMagnitudes), MNE_TEST(testFrequencyRange), MNE_TEST(testNormalize), MNE_TEST(testNormalizeNegativeWeights), MNE_TEST(testNormalizeAllZeroIsNoOp), MNE_TEST(testNetworkStyle))
