//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     test_fwd_surface_projector.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Ruben Dörfel <doerfelruben@aol.com>
 * @since    0.1.6
 * @date     August, 2020
 * @brief     Test the SurfaceProjector class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/fwd/surface/surface_projector.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/math/matrix_io.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>
#include <cmath>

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
 * DECLARE CLASS TestFwdSurfaceProjector
 *
 * @brief The TestFwdSurfaceProjector class provides SurfaceProjector verification tests
 *
 */
class TestFwdSurfaceProjector
{
public:
    TestFwdSurfaceProjector();

public:
    void initTestCase();
    void compareValue();
    void noSurface();
    void normalsFromTriangles();
    void cleanupTestCase();

private:
    // declare thresholds, and variables
    double dEpsilon;
    MatrixXf matResult;
    mne::Matrix<double> matRef;
};

//=============================================================================================================

TestFwdSurfaceProjector::TestFwdSurfaceProjector()
: dEpsilon(0.00001)
{
}

//=============================================================================================================

void TestFwdSurfaceProjector::initTestCase()
{
    std::string sRef(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/Result/mne_project_to_surface.txt");

    BEMSurfaceSet bemHead((mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/subjects/sample/bem/sample-1280-1280-1280-bem.fif"));
    std::shared_ptr<BEMSurface> bemSurface = std::make_shared<BEMSurface>(bemHead[0]);
    std::shared_ptr<SurfaceProjector> mneSurfacePoints = std::make_shared<SurfaceProjector>(*bemSurface);

    VectorXi vecNearest; // Triangle of the new point
    VectorXf vecDist;    // The Distance between matX and matP

    MatrixXf matPointsShifted = bemSurface->rr.cast<float>() * 1.1; // Move all points with same amout from surface
    int iNP = matPointsShifted.rows();

    mneSurfacePoints->find_closest_on_surface(matPointsShifted, iNP, matResult, vecNearest, vecDist);

    // read reference
    MNE_VERIFY(mne::read_matrix(matRef, sRef));
    MNE_COMPARE(matRef.extent(0), static_cast<std::size_t>(matResult.rows()));
    MNE_COMPARE(matRef.extent(1), static_cast<std::size_t>(matResult.cols()));
}

//=============================================================================================================

void TestFwdSurfaceProjector::compareValue()
{
    // check if SurfaceProjector was able to get original points on surface
    const Eigen::Map<const MatrixXd> reference(matRef.data_handle(), matRef.extent(0), matRef.extent(1));
    MatrixXf matDiff = reference.cast<float>() - matResult;
    Log::debug("Summed Difference: {}", std::abs(matDiff.sum()));
    MNE_VERIFY(std::abs(matDiff.sum()) < dEpsilon);
}

//=============================================================================================================

void TestFwdSurfaceProjector::noSurface()
{
    // A default projector has no triangles to project onto
    SurfaceProjector projector;
    MatrixXf rTri;
    VectorXi nearest;
    VectorXf dist;
    MNE_VERIFY(!projector.find_closest_on_surface(MatrixXf::Zero(2, 3), 2, rTri, nearest, dist));
    MNE_COMPARE(nearest.size(), Index(2));
    MNE_COMPARE(rTri.rows(), Index(2));
}

//=============================================================================================================

void TestFwdSurfaceProjector::normalsFromTriangles()
{
    // A tetrahedron O, A = (a,0,0), B = (0,a,0), C = (0,0,a) without triangle normals: the projector derives them
    // from the triangles. The point (2, 2, -5) mm lies below the face on z = 0, so its closest surface point is
    // (2, 2, 0) mm at the distance 5 mm.
    const float a = 0.01f;
    BEMSurface surface;
    surface.np = 4;
    surface.rr.resize(4, 3);
    surface.rr << 0, 0, 0, a, 0, 0, 0, a, 0, 0, 0, a;
    surface.ntri = 4;
    surface.itris.resize(4, 3);
    surface.itris << 0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3;
    MNE_VERIFY(surface.tri_nn.isZero(0));

    SurfaceProjector projector(surface);
    MatrixXf r(2, 3);
    r << 0.002f, 0.002f, -0.005f, 0.004f, 0.004f, 0.004f;
    MatrixXf rTri;
    VectorXi nearest;
    VectorXf dist;
    MNE_VERIFY(projector.find_closest_on_surface(r, 2, rTri, nearest, dist));
    MNE_COMPARE(nearest(0), 0);
    MNE_VERIFY(std::fabs(std::fabs(dist(0)) - 0.005f) < 1e-7f);
    MNE_VERIFY(rTri.row(0).isApprox(RowVector3f(0.002f, 0.002f, 0.0f), 1e-5f));

    // (4, 4, 4) mm lies outside the slanted face x + y + z = a, at the distance (12 mm - a) / sqrt(3), and projects
    // onto its centroid (a/3, a/3, a/3)
    MNE_COMPARE(nearest(1), 3);
    MNE_VERIFY(std::fabs(std::fabs(dist(1)) - (0.012f - a) / std::sqrt(3.0f)) < 1e-7f);
    MNE_VERIFY(rTri.row(1).isApprox(RowVector3f::Constant(a / 3.0f), 1e-5f));
}

//=============================================================================================================

void TestFwdSurfaceProjector::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestFwdSurfaceProjector, MNE_TEST(compareValue), MNE_TEST(noSurface), MNE_TEST(normalsFromTriangles))
