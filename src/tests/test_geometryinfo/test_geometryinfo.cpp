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

#include <mne/base/log.h>
#include <mne/base/placement_issue.h>

#include <mne/viz/brain/geometryinfo.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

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
class TestGeometryInfo : public QObject
{
    Q_OBJECT

public:
    TestGeometryInfo();

private slots:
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
    Eigen::VectorXi vSmallSubset;
};

//=============================================================================================================

TestGeometryInfo::TestGeometryInfo()
{
}

//=============================================================================================================

void TestGeometryInfo::initTestCase()
{
    //acquire real surface data
    BEMSurfaceSet t_sensorSurfaceVV((QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-5120-bem.fif").toStdU16String());
    realSurface = t_sensorSurfaceVV[0];

    // generate small test mesh with 100 vertices:
    MatrixX3f mVertPos(100, 3);
    for (qint8 i = 0; i < 100; i++) {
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
    vSmallSubset.resize(iSubsetSize + 1);
    for (int b = 0; b <= iSubsetSize; b++) {
        // this allows duplicates, probably is not a problem
        vSmallSubset[b] = rand() % 100;
    }
}

//=============================================================================================================

void TestGeometryInfo::testBadChannelFiltering()
{
    //acquire real sensor positions
    Evoked evoked = read_evoked((QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif").toStdU16String(), 0).value();
    if (evoked.empty()) {
        return;
    }
    // Build sensor position matrix
    int nMegSensors = 0;
    for (const ChannelInfo& info : evoked.info.chs) {
        if (info.kind == FIFFV_MEG_CH)
            ++nMegSensors;
    }
    MatrixX3f matMegSensors(nMegSensors, 3);
    int sIdx = 0;
    for (const ChannelInfo& info : evoked.info.chs) {
        if (info.kind == FIFFV_MEG_CH) {
            matMegSensors.row(sIdx++) = info.chpos.r0.transpose();
        }
    }

    // projecting with MEG:
    VectorXi mappedSubSet = GeometryInfo::projectSensors(realSurface.rr, matMegSensors);
    // SCDC with cancel distance 0.03:
    std::shared_ptr<MatrixXd> pDistanceMatrix = GeometryInfo::scdc(realSurface.rr, realSurface.neighbor_vert, mappedSubSet, 0.03);
    // filter for bad MEG channels:
    VectorXi vErasedColums = GeometryInfo::filterBadChannels(pDistanceMatrix, evoked.info, FIFFV_MEG_CH);

    for (Eigen::Index c = 0; c < vErasedColums.size(); ++c) {
        qint32 col = vErasedColums[c];
        qint64 iNotInfCount = 0;
        for (qint32 row = 0; row < pDistanceMatrix->rows(); ++row) {
            if (pDistanceMatrix->coeff(row, col) != FLOAT_INFINITY) {
                iNotInfCount++;
            }
        }
        QVERIFY(iNotInfCount == 0);
    }
}

//=============================================================================================================

void TestGeometryInfo::testEmptyInputsForProjecting()
{
    // sensor projecting:
    MatrixX3f matEmptySensors(0, 3);
    VectorXi vEmptyMapping = GeometryInfo::projectSensors(realSurface.rr, matEmptySensors);
    QVERIFY(vEmptyMapping.size() == 0);
}

//=============================================================================================================

void TestGeometryInfo::testEmptyInputsForSCDC()
{
    VectorXi vVertSubset;
    std::shared_ptr<MatrixXd> pDistTable = GeometryInfo::scdc(smallSurface.rr, smallSurface.neighbor_vert, vVertSubset);
    QVERIFY(pDistTable->rows() == pDistTable->cols());
}

//=============================================================================================================

void TestGeometryInfo::testDimensionsForSCDC()
{
    std::shared_ptr<MatrixXd> pDistTable = GeometryInfo::scdc(smallSurface.rr, smallSurface.neighbor_vert, vSmallSubset);
    QVERIFY(pDistTable->rows() == smallSurface.rr.rows());
    QVERIFY(pDistTable->cols() == vSmallSubset.size());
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

    // A clustered source space stores label ids, not vertex indices, as its vertno
    VectorXi vecSources(4);
    vecSources << 0, 3, 16399385, -1;

    const auto linear = +[](double dDist) {
        return dDist;
    };
    // The sources off the mesh are reported with the stable code example runs count (T19.6)
    LogCapture capture;
    std::shared_ptr<SparseMatrix<float>> pInterp = GeometryInfo::scdcInterpolationMat(matVertices, vecNeighbors, vecSources, linear, 10.0);
    QCOMPARE(capture.count(Log::Level::Warning, placement_issue_tag(PlacementIssue::SourceOffMesh)), 1);
    QVERIFY(pInterp);
    QCOMPARE(pInterp->rows(), 4);
    QCOMPARE(pInterp->cols(), 4);
    QCOMPARE(pInterp->coeff(0, 0), 1.0f);
    QCOMPARE(pInterp->coeff(3, 1), 1.0f);
    const MatrixXf matDense = MatrixXf(*pInterp);
    QCOMPARE(matDense.col(2).cwiseAbs().sum(), 0.0f);
    QCOMPARE(matDense.col(3).cwiseAbs().sum(), 0.0f);
    QVERIFY(std::abs(matDense.row(1).sum() - 1.0f) < 1e-6f);
    QVERIFY(std::abs(matDense.row(2).sum() - 1.0f) < 1e-6f);

    std::shared_ptr<MatrixXd> pDistTable = GeometryInfo::scdc(matVertices, vecNeighbors, vecSources, 10.0);
    QCOMPARE(pDistTable->rows(), 4);
    QCOMPARE(pDistTable->cols(), 4);
    QCOMPARE(pDistTable->coeff(3, 0), 3.0);
    QVERIFY((pDistTable->col(2).array() == FLOAT_INFINITY).all());
    QVERIFY((pDistTable->col(3).array() == FLOAT_INFINITY).all());
}

//=============================================================================================================

void TestGeometryInfo::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestGeometryInfo)
#include "test_geometryinfo.moc"
