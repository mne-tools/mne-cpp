//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     test_mesh_interpolation.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Marco Klamke <marco.klamke@tu-ilmenau.de>;
 *           Petros Simidyan <petros.simidyan@tu-ilmenau.de>;
 *           Simon Heinke <Simon.Heinke@tu-ilmenau.de>;
 *           Sugandha Sachdeva <sugandha.sachdeva@tu-ilmenau.de>
 * @since    0.1.0
 * @date     June, 2017
 * Copyright (C) 2017, Lars Debor, Gabriel B Motta, Lorenz Esch, Marco Klamke, Petros Simidyan, 
 *                     Simon Heinke, Sugandha Sachdeva. All rights reserved.
 * @brief    The interpolation unit test
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/viz/brain/geometryinfo.h>
#include <mne/viz/brain/mesh_interpolation.h>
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

#include <string>
#include <vector>
#include <utility>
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
 * DECLARE CLASS interpolation
 *
 * @brief The test_mesh_interpolation class provides basic verification tests
 *
 */
class TestInterpolation
{
public:
    TestInterpolation();

public:
    void initTestCase();
    void testDimensionsForInterpolation();
    void testSumOfRow();
    void testEmptyInputsForWeightMatrix();
    void cleanupTestCase();

private:
    // real data
    BEMSurface realSurface;
    PositionSet megSensors; /**< The magnetometers in the MRI coordinates of the BEM surface. */
    Evoked evoked;
    // random data (keep computation times short)
    BEMSurface smallSurface;
    std::vector<VertexIndex> vSmallSubset;
};

//=============================================================================================================

TestInterpolation::TestInterpolation()
{
}

//=============================================================================================================

void TestInterpolation::initTestCase()
{
    //acquire real data
    BEMSurfaceSet t_sensorSurfaceVV((mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif"));
    realSurface = t_sensorSurfaceVV[0];
    fiff_int_t setno = 0;
    std::pair<float, float> baseline(-1.0f, -1.0f);
    evoked = read_evoked((mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif"), setno, baseline).value();
    if (evoked.empty()) {
        return;
    }
    // The magnetometers, moved from device to the MRI coordinates of the BEM surface
    std::vector<int> magnetometers;
    for (int ch = 0; ch < std::ssize(evoked.info.chs); ++ch) {
        const ChannelInfo& info = evoked.info.chs[static_cast<std::size_t>(ch)];
        if (info.kind == FIFFV_MEG_CH && info.unit == FIFF_UNIT_T)
            magnetometers.push_back(ch);
    }
    const auto headMri = read_trans((mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/all-trans.fif"), FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    MNE_VERIFY(headMri.has_value());
    megSensors = GeometryInfo::channelPositionsInMri(evoked.info, magnetometers, *headMri).value();

    // generate small test mesh with 100 vertices:
    MatrixX3f vVertPos(100, 3);
    for (std::int8_t i = 0; i < 100; i++) {
        float x = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);
        float y = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);
        float z = static_cast<float>(rand()) / static_cast<float>(RAND_MAX);

        vVertPos(i, 0) = x;
        vVertPos(i, 1) = y;
        vVertPos(i, 2) = z;
    }
    smallSurface.rr = vVertPos;

    // generate random adjacency, assume that every vertex has 4 neighbors
    for (int i = 0; i < 100; ++i) {
        Eigen::VectorXi vNeighborList(4);
        for (int a = 0; a < 4; ++a) {
            // this allows duplicates, probably is not a problem
            vNeighborList[a] = rand() % 100;
        }
        smallSurface.neighbor_vert.push_back(vNeighborList);
    }

    // generate random subset of test mesh of size iSubsetSize
    int iSubsetSize = rand() % 100;
    vSmallSubset.reserve(static_cast<std::size_t>(iSubsetSize) + 1);
    for (int b = 0; b <= iSubsetSize; b++) {
        // this allows duplicates, probably is not a problem
        vSmallSubset.emplace_back(rand() % 100);
    }
}

//=============================================================================================================

void TestInterpolation::testDimensionsForInterpolation()
{
    // create weight matrix from distance table
    std::shared_ptr<MatrixXd> pDistTable = GeometryInfo::scdc(smallSurface.rr, smallSurface.neighbor_vert, vSmallSubset);
    std::shared_ptr<SparseMatrix<float>> pTestWeightMatrix = MeshInterpolation::createInterpolationMat(vSmallSubset,
                                                                                                       pDistTable,
                                                                                                       MeshInterpolation::linear);

    MNE_VERIFY(pTestWeightMatrix->rows() == pDistTable->rows());
    MNE_VERIFY(pTestWeightMatrix->cols() == pDistTable->cols());

    // random data set
    VectorXd testSignal = VectorXd::Random(std::ssize(vSmallSubset));

    MNE_VERIFY(pTestWeightMatrix->cols() == testSignal.rows());

    // interpolate with random data set
    VectorXf vTestInterpolatedSignal = MeshInterpolation::interpolateSignal(*pTestWeightMatrix, testSignal.cast<float>());

    MNE_VERIFY(vTestInterpolatedSignal.rows() == smallSurface.rr.rows());
    MNE_VERIFY(vTestInterpolatedSignal.cols() == 1);
}

//=============================================================================================================

void TestInterpolation::testSumOfRow()
{
    // projecting with MEG:
    std::vector<VertexIndex> vMappedSubSet = GeometryInfo::projectSensors(PositionSet(realSurface.rr, realSurface.coord_frame), megSensors).value();

    // SCDC with cancel distance 0.20 m:
    std::shared_ptr<MatrixXd> pDistanceMatrix = GeometryInfo::scdc(realSurface.rr,
                                                                   realSurface.neighbor_vert,
                                                                   vMappedSubSet,
                                                                   0.20);

    // filtering of bad channel
    GeometryInfo::filterBadChannels(pDistanceMatrix,
                                    evoked.info,
                                    FIFFV_MEG_CH);

    // weight matrix creation
    std::shared_ptr<SparseMatrix<float>> pW = MeshInterpolation::createInterpolationMat(vMappedSubSet,
                                                                                        pDistanceMatrix,
                                                                                        MeshInterpolation::linear,
                                                                                        0.20);

    std::int32_t n = pW->rows();
    std::int32_t m = pW->cols();

    const float LOWER_TRESH = 0.99999f;
    const float UPPER_TRESH = 1.00001f;

    for (int r = 0; r < n; ++r) {
        float fRowSum = 0.0f;
        for (int c = 0; c < m; ++c) {
            fRowSum += pW->coeff(r, c);
        }
        // either 1.0 (within range of some sensors) or 0.0 (out of range for all sensors)
        MNE_VERIFY((fRowSum >= LOWER_TRESH && fRowSum <= UPPER_TRESH) || fRowSum == 0.0);
    }
}

//=============================================================================================================

void TestInterpolation::testEmptyInputsForWeightMatrix()
{
    // SCDC with cancel distance 0.03:
    std::shared_ptr<MatrixXd> pDistTable = GeometryInfo::scdc(smallSurface.rr, smallSurface.neighbor_vert, vSmallSubset, 0.03);

    // ---------- empty sensor indices ----------
    const std::vector<VertexIndex> vEmptySensors;
    MNE_VERIFY(MeshInterpolation::createInterpolationMat(vEmptySensors,
                                                         pDistTable,
                                                         MeshInterpolation::linear,
                                                         0.03)
                   ->size() == 0);

    // ---------- empty distance table ----------
    std::shared_ptr<MatrixXd> pEmptypDistTable = std::make_shared<MatrixXd>();
    std::shared_ptr<SparseMatrix<float>> pResultMat = MeshInterpolation::createInterpolationMat(vSmallSubset,
                                                                                                pEmptypDistTable,
                                                                                                MeshInterpolation::linear,
                                                                                                0.03);

    MNE_VERIFY((pResultMat->rows() == 0) && (pResultMat->cols() == 0));
}

//=============================================================================================================

void TestInterpolation::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestInterpolation, MNE_TEST(testDimensionsForInterpolation), MNE_TEST(testSumOfRow), MNE_TEST(testEmptyInputsForWeightMatrix))
