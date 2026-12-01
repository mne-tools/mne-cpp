//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     test_fwd_project_to_surface.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.6
 * @date     August, 2020
 * @brief     Test the FwdProjectToSurface class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/fwd/fwd_project_to_surface.h>
#include <mne/fwd/fwd_bem.h>
#include <mne/fwd/fwd_bem_surface.h>
#include <mne/math/matrix_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtCore/QCoreApplication>
#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// Eigen
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// Using NAMESPACE
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestMNEProjectToSurface
 *
 * @brief The TestMNEProjectToSurface class provides FwdProjectToSurface verification tests
 *
 */
class TestMNEProjectToSurface : public QObject
{
    Q_OBJECT

public:
    TestMNEProjectToSurface();

private slots:
    void initTestCase();
    void compareValue();
    void noSurface();
    void normalsFromTriangles();
    void cleanupTestCase();

private:
    // declare thresholds, and variables
    double dEpsilon;
    MatrixXf matResult;
    MatrixXd matRef;
};

//=============================================================================================================

TestMNEProjectToSurface::TestMNEProjectToSurface()
: dEpsilon(0.00001)
{
}

//=============================================================================================================

void TestMNEProjectToSurface::initTestCase()
{
    QString sRef(QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/mne_project_to_surface.txt");

    FwdBem bemHead((QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-1280-1280-1280-bem.fif").toStdU16String());
    std::shared_ptr<FwdBemSurface> bemSurface = std::make_shared<FwdBemSurface>(bemHead[0]);
    std::shared_ptr<FwdProjectToSurface> mneSurfacePoints = std::make_shared<FwdProjectToSurface>(*bemSurface);

    VectorXi vecNearest; // Triangle of the new point
    VectorXf vecDist;    // The Distance between matX and matP

    MatrixXf matPointsShifted = bemSurface->rr.cast<float>() * 1.1; // Move all points with same amout from surface
    int iNP = matPointsShifted.rows();

    mneSurfacePoints->find_closest_on_surface(matPointsShifted, iNP, matResult, vecNearest, vecDist);

    // read reference
    mne::read_matrix(matRef, sRef.toStdString());
}

//=============================================================================================================

void TestMNEProjectToSurface::compareValue()
{
    // check if FwdProjectToSurface was able to get original points on surface
    MatrixXf matDiff = matRef.cast<float>() - matResult;
    Log::debug("Summed Difference: {}", std::abs(matDiff.sum()));
    QVERIFY(std::abs(matDiff.sum()) < dEpsilon);
}

//=============================================================================================================

void TestMNEProjectToSurface::noSurface()
{
    // A default projector has no triangles to project onto
    FwdProjectToSurface projector;
    MatrixXf rTri;
    VectorXi nearest;
    VectorXf dist;
    QVERIFY(!projector.find_closest_on_surface(MatrixXf::Zero(2, 3), 2, rTri, nearest, dist));
    QCOMPARE(nearest.size(), Index(2));
    QCOMPARE(rTri.rows(), Index(2));
}

//=============================================================================================================

void TestMNEProjectToSurface::normalsFromTriangles()
{
    // A tetrahedron O, A = (a,0,0), B = (0,a,0), C = (0,0,a) without triangle normals: the projector derives them
    // from the triangles. The point (2, 2, -5) mm lies below the face on z = 0, so its closest surface point is
    // (2, 2, 0) mm at the distance 5 mm.
    const float a = 0.01f;
    FwdBemSurface surface;
    surface.np = 4;
    surface.rr.resize(4, 3);
    surface.rr << 0, 0, 0, a, 0, 0, 0, a, 0, 0, 0, a;
    surface.ntri = 4;
    surface.itris.resize(4, 3);
    surface.itris << 0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3;
    QVERIFY(surface.tri_nn.isZero(0));

    FwdProjectToSurface projector(surface);
    MatrixXf r(2, 3);
    r << 0.002f, 0.002f, -0.005f, 0.004f, 0.004f, 0.004f;
    MatrixXf rTri;
    VectorXi nearest;
    VectorXf dist;
    QVERIFY(projector.find_closest_on_surface(r, 2, rTri, nearest, dist));
    QCOMPARE(nearest(0), 0);
    QVERIFY(std::fabs(std::fabs(dist(0)) - 0.005f) < 1e-7f);
    QVERIFY(rTri.row(0).isApprox(RowVector3f(0.002f, 0.002f, 0.0f), 1e-5f));

    // (4, 4, 4) mm lies outside the slanted face x + y + z = a, at the distance (12 mm - a) / sqrt(3), and projects
    // onto its centroid (a/3, a/3, a/3)
    QCOMPARE(nearest(1), 3);
    QVERIFY(std::fabs(std::fabs(dist(1)) - (0.012f - a) / std::sqrt(3.0f)) < 1e-7f);
    QVERIFY(rTri.row(1).isApprox(RowVector3f::Constant(a / 3.0f), 1e-5f));
}

//=============================================================================================================

void TestMNEProjectToSurface::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMNEProjectToSurface)
#include "test_fwd_project_to_surface.moc"
