//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     test_geometryinfo.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Blerta Hamzallari <blerta.hamzallari@tu-ilmenau.de>;
 *           Felix Griesau <Felix.Griesau@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Marco Klamke <marco.klamke@tu-ilmenau.de>;
 *           Petros Simidyan <petros.simidyan@tu-ilmenau.de>;
 *           Simon Heinke <Simon.Heinke@tu-ilmenau.de>;
 *           Sugandha Sachdeva <sugandha.sachdeva@tu-ilmenau.de>
 * @since    0.1.0
 * @date     June, 2017
 * Copyright (C) 2017, Lars Debor, Blerta Hamzallari, Felix Griesau, Gabriel B Motta, Lorenz Esch, 
 *                     Marco Klamke, Petros Simidyan, Simon Heinke, Sugandha Sachdeva. All rights reserved.
 * @brief    test_geometryinfo class definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/base/placement_issue.h>
#include <mne/viz/brain/geometryinfo.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_trans_io.h>
#include <mne/core/position_set.h>
#include <mne/base/strong_index.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string_view>
#include <vector>
#include <cmath>
#include <memory>
#include <cstdint>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestGeometryInfo
 *
 * @brief The TestGeometryInfo class provides basic verification tests
 *
 */
class TestGeometryInfo
{
public:
    TestGeometryInfo();

public:
    void initTestCase();
    void testBadChannelFiltering();
    void testEmptyInputsForProjecting();
    void testEmptyInputsForSCDC();
    void testDimensionsForSCDC();
    void testSourcesOutsideMesh();
    void cleanupTestCase();

private:
    // real data
    BEMSurface realSurface;
    // random data (keep computation times short)
    BEMSurface smallSurface;
    std::vector<VertexIndex> vSmallSubset;
};

//=============================================================================================================

TestGeometryInfo::TestGeometryInfo()
{
}

//=============================================================================================================

void TestGeometryInfo::initTestCase()
{
    //acquire real surface data
    BEMSurfaceSet t_sensorSurfaceVV((mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif"));
    realSurface = t_sensorSurfaceVV[0];

    // generate small test mesh with 100 vertices:
    MatrixX3f mVertPos(100, 3);
    for (std::int8_t i = 0; i < 100; i++) {
        float x = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);
        float y = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);
        float z = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);

        mVertPos(i, 0) = x;
        mVertPos(i, 1) = y;
        mVertPos(i, 2) = z;
    }
    smallSurface.rr = mVertPos;

    // generate random adjacency, assume that every vertex has 4 neighbors
    for (int i = 0; i < 100; ++i) {
        Eigen::VectorXi vNeighborList(4);
        for (int a = 0; a < 4; ++a) {
            // this allows duplicates, probably is not a problem
            vNeighborList[a] = rand() % 100;
        }
        smallSurface.neighbor_vert.push_back(vNeighborList);
    }

    //generate random subset of test mesh of size SubsetSize
    int iSubsetSize = rand() % 100;
    vSmallSubset.reserve(static_cast<std::size_t>(iSubsetSize) + 1);
    for (int b = 0; b <= iSubsetSize; b++) {
        // this allows duplicates, probably is not a problem
        vSmallSubset.emplace_back(rand() % 100);
    }
}

//=============================================================================================================

void TestGeometryInfo::testBadChannelFiltering()
{
    //acquire real sensor positions
    Evoked evoked = read_evoked((mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif"), 0).value();
    if (evoked.empty()) {
        return;
    }
    // The MEG sensors, in device coordinates, and moved into the MRI coordinates of the BEM surface
    std::vector<int> megChannels;
    for (int ch = 0; ch < std::ssize(evoked.info.chs); ++ch) {
        if (evoked.info.chs[static_cast<std::size_t>(ch)].kind == FIFFV_MEG_CH) {
            megChannels.push_back(ch);
        }
    }
    MatrixX3f matMegSensors(std::ssize(megChannels), 3);
    for (int i = 0; i < std::ssize(megChannels); ++i) {
        matMegSensors.row(i) = evoked.info.chs[static_cast<std::size_t>(megChannels[static_cast<std::size_t>(i)])].chpos.r0.transpose();
    }
    const PositionSet surface(realSurface.rr, realSurface.coord_frame);
    MNE_COMPARE(surface.frame(), FIFFV_COORD_MRI);
    const auto headMri = read_trans((mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/all-trans.fif"), FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    MNE_VERIFY(headMri.has_value());
    const auto sensorsInMri = GeometryInfo::channelPositionsInMri(evoked.info, megChannels, *headMri);
    MNE_VERIFY(sensorsInMri.has_value());

    // Sensors in device coordinates are not projected onto the MRI surface
    const auto inDevice = GeometryInfo::projectSensors(surface, PositionSet(matMegSensors, FIFFV_COORD_DEVICE));
    MNE_VERIFY(!inDevice && std::string_view(inDevice.error().what()).starts_with(placement_issue_tag(PlacementIssue::FrameMismatch)));

    // projecting with MEG:
    std::vector<VertexIndex> mappedSubSet = GeometryInfo::projectSensors(surface, *sensorsInMri).value();
    MNE_COMPARE(std::ssize(mappedSubSet), std::ssize(megChannels));
    // SCDC with cancel distance 0.03:
    std::shared_ptr<MatrixXd> pDistanceMatrix = GeometryInfo::scdc(realSurface.rr, realSurface.neighbor_vert, mappedSubSet, 0.03);
    // filter for bad MEG channels:
    VectorXi vErasedColums = GeometryInfo::filterBadChannels(pDistanceMatrix, evoked.info, FIFFV_MEG_CH);

    for (Eigen::Index c = 0; c < vErasedColums.size(); ++c) {
        std::int32_t col = vErasedColums[c];
        std::int64_t iNotInfCount = 0;
        for (std::int32_t row = 0; row < pDistanceMatrix->rows(); ++row) {
            if (pDistanceMatrix->coeff(row, col) != FLOAT_INFINITY) {
                iNotInfCount++;
            }
        }
        MNE_VERIFY(iNotInfCount == 0);
    }
}

//=============================================================================================================

void TestGeometryInfo::testEmptyInputsForProjecting()
{
    // sensor projecting:
    MatrixX3f matEmptySensors(0, 3);
    const auto vEmptyMapping = GeometryInfo::projectSensors(PositionSet(realSurface.rr, realSurface.coord_frame), PositionSet(matEmptySensors, realSurface.coord_frame));
    MNE_VERIFY(vEmptyMapping.has_value() && vEmptyMapping->empty());
}

//=============================================================================================================

void TestGeometryInfo::testEmptyInputsForSCDC()
{
    std::vector<VertexIndex> vVertSubset;
    std::shared_ptr<MatrixXd> pDistTable = GeometryInfo::scdc(smallSurface.rr, smallSurface.neighbor_vert, vVertSubset);
    MNE_VERIFY(pDistTable->rows() == pDistTable->cols());
}

//=============================================================================================================

void TestGeometryInfo::testDimensionsForSCDC()
{
    std::shared_ptr<MatrixXd> pDistTable = GeometryInfo::scdc(smallSurface.rr, smallSurface.neighbor_vert, vSmallSubset);
    MNE_VERIFY(pDistTable->rows() == smallSurface.rr.rows());
    MNE_VERIFY(pDistTable->cols() == std::ssize(vSmallSubset));
}

//=============================================================================================================

void TestGeometryInfo::testSourcesOutsideMesh()
{
    // A path of four vertices; vertex 1 also lists a neighbour that does not exist
    MatrixX3f matVertices(4, 3);
    matVertices << 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 2.0f, 0.0f, 0.0f, 3.0f, 0.0f, 0.0f;
    std::vector<VectorXi> vecNeighbors(4);
    vecNeighbors[0] = (VectorXi(1) << 1).finished();
    vecNeighbors[1] = (VectorXi(3) << 0, 2, 99).finished();
    vecNeighbors[2] = (VectorXi(2) << 1, 3).finished();
    vecNeighbors[3] = (VectorXi(1) << 2).finished();

    // Source vertices off the mesh, e.g. those of a source space of another subject, and none
    std::vector<VertexIndex> vecSources{VertexIndex(0), VertexIndex(3), VertexIndex(16399385), VertexIndex(-1)};

    const auto linear = +[](double dDist) {
        return dDist;
    };
    // The sources off the mesh are reported with the stable code example runs count (T19.6)
    LogCapture capture;
    std::shared_ptr<SparseMatrix<float>> pInterp = GeometryInfo::scdcInterpolationMat(matVertices, vecNeighbors, vecSources, linear, 10.0);
    MNE_COMPARE(capture.count(Log::Level::Warning, placement_issue_tag(PlacementIssue::SourceOffMesh)), 1);
    MNE_VERIFY(pInterp);
    MNE_COMPARE(pInterp->rows(), 4);
    MNE_COMPARE(pInterp->cols(), 4);
    MNE_COMPARE(pInterp->coeff(0, 0), 1.0f);
    MNE_COMPARE(pInterp->coeff(3, 1), 1.0f);
    const MatrixXf matDense = MatrixXf(*pInterp);
    MNE_COMPARE(matDense.col(2).cwiseAbs().sum(), 0.0f);
    MNE_COMPARE(matDense.col(3).cwiseAbs().sum(), 0.0f);
    MNE_VERIFY(std::abs(matDense.row(1).sum() - 1.0f) < 1e-6f);
    MNE_VERIFY(std::abs(matDense.row(2).sum() - 1.0f) < 1e-6f);

    std::shared_ptr<MatrixXd> pDistTable = GeometryInfo::scdc(matVertices, vecNeighbors, vecSources, 10.0);
    MNE_COMPARE(pDistTable->rows(), 4);
    MNE_COMPARE(pDistTable->cols(), 4);
    MNE_COMPARE(pDistTable->coeff(3, 0), 3.0);
    MNE_VERIFY((pDistTable->col(2).array() == FLOAT_INFINITY).all());
    MNE_VERIFY((pDistTable->col(3).array() == FLOAT_INFINITY).all());
}

//=============================================================================================================

void TestGeometryInfo::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestGeometryInfo, MNE_TEST(testBadChannelFiltering), MNE_TEST(testEmptyInputsForProjecting), MNE_TEST(testEmptyInputsForSCDC), MNE_TEST(testDimensionsForSCDC), MNE_TEST(testSourcesOutsideMesh))
