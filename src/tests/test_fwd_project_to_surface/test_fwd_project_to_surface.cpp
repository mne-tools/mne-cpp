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

void TestMNEProjectToSurface::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMNEProjectToSurface)
#include "test_fwd_project_to_surface.moc"
