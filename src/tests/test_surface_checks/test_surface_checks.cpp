//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_surface_checks.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Unit tests for SurfaceChecks (BEM surface topology verification).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../../tools/forward/mne_surf2bem/surfacechecks.h"
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Geometry>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <string>
#include <cmath>
#include <filesystem>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNESURF2BEM;
using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Creates a synthetic icosahedron BEM surface for testing.
 *
 * The icosahedron is a closed convex surface ideal for testing solid angle
 * completeness and surface size checks.
 */
static BEMSurface createIcosahedron(float radius, int surfId)
{
    BEMSurface surf;
    surf.id = surfId;

    // Golden ratio
    const float phi = (1.0f + std::sqrt(5.0f)) / 2.0f;

    // 12 vertices of an icosahedron
    surf.np = 12;
    surf.rr.resize(12, 3);

    surf.rr.row(0) = Vector3f(-1, phi, 0).normalized() * radius;
    surf.rr.row(1) = Vector3f(1, phi, 0).normalized() * radius;
    surf.rr.row(2) = Vector3f(-1, -phi, 0).normalized() * radius;
    surf.rr.row(3) = Vector3f(1, -phi, 0).normalized() * radius;
    surf.rr.row(4) = Vector3f(0, -1, phi).normalized() * radius;
    surf.rr.row(5) = Vector3f(0, 1, phi).normalized() * radius;
    surf.rr.row(6) = Vector3f(0, -1, -phi).normalized() * radius;
    surf.rr.row(7) = Vector3f(0, 1, -phi).normalized() * radius;
    surf.rr.row(8) = Vector3f(phi, 0, -1).normalized() * radius;
    surf.rr.row(9) = Vector3f(phi, 0, 1).normalized() * radius;
    surf.rr.row(10) = Vector3f(-phi, 0, -1).normalized() * radius;
    surf.rr.row(11) = Vector3f(-phi, 0, 1).normalized() * radius;

    // 20 triangular faces
    surf.ntri = 20;
    surf.itris.resize(20, 3);

    // Top cap
    surf.itris.row(0) = Vector3i(0, 11, 5);
    surf.itris.row(1) = Vector3i(0, 5, 1);
    surf.itris.row(2) = Vector3i(0, 1, 7);
    surf.itris.row(3) = Vector3i(0, 7, 10);
    surf.itris.row(4) = Vector3i(0, 10, 11);

    // Adjacent faces
    surf.itris.row(5) = Vector3i(1, 5, 9);
    surf.itris.row(6) = Vector3i(5, 11, 4);
    surf.itris.row(7) = Vector3i(11, 10, 2);
    surf.itris.row(8) = Vector3i(10, 7, 6);
    surf.itris.row(9) = Vector3i(7, 1, 8);

    // Bottom cap adjacent
    surf.itris.row(10) = Vector3i(3, 9, 4);
    surf.itris.row(11) = Vector3i(3, 4, 2);
    surf.itris.row(12) = Vector3i(3, 2, 6);
    surf.itris.row(13) = Vector3i(3, 6, 8);
    surf.itris.row(14) = Vector3i(3, 8, 9);

    // Bottom cap
    surf.itris.row(15) = Vector3i(4, 9, 5);
    surf.itris.row(16) = Vector3i(2, 4, 11);
    surf.itris.row(17) = Vector3i(6, 2, 10);
    surf.itris.row(18) = Vector3i(8, 6, 7);
    surf.itris.row(19) = Vector3i(9, 8, 1);

    return surf;
}

//=============================================================================================================
/**
 * @brief Test class for SurfaceChecks.
 */
class TestSurfaceChecks
{
public:
    void initTestCase();

    // getNameOf tests
    void testGetNameOfHead();
    void testGetNameOfSkull();
    void testGetNameOfBrain();
    void testGetNameOfUnknown();

    // Solid angle / completeness tests
    void testIsCompleteSurface();
    void testIsCompleteWithRealBemData();

    // Surface nesting tests
    void testCheckSurfaces();
    void testCheckSurfacesWrongOrder();

    // Surface size tests
    void testCheckSurfaceSizeValid();
    void testCheckSurfaceSizeTooSmall();

    // Thickness tests
    void testCheckThicknesses();

    // Triangle area reporting

    void cleanupTestCase();

private:
    std::string m_sResourcePath;
};

//=============================================================================================================

void TestSurfaceChecks::initTestCase()
{
    std::string binDir = mne::utf8_from_path(mne::executable_dir());
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
}

//=============================================================================================================

void TestSurfaceChecks::testGetNameOfHead()
{
    const std::string name = SurfaceChecks::getNameOf(FIFFV_BEM_SURF_ID_HEAD);
    MNE_VERIFY(name.find("skin") != std::string::npos);
}

void TestSurfaceChecks::testGetNameOfSkull()
{
    const std::string name = SurfaceChecks::getNameOf(FIFFV_BEM_SURF_ID_SKULL);
    MNE_VERIFY(name.find("skull") != std::string::npos);
}

void TestSurfaceChecks::testGetNameOfBrain()
{
    const std::string name = SurfaceChecks::getNameOf(FIFFV_BEM_SURF_ID_BRAIN);
    MNE_VERIFY(name.find("skull") != std::string::npos);
}

void TestSurfaceChecks::testGetNameOfUnknown()
{
    const std::string name = SurfaceChecks::getNameOf(9999);
    MNE_VERIFY(name.find("unknown") != std::string::npos);
}

//=============================================================================================================

void TestSurfaceChecks::testIsCompleteSurface()
{
    // Create a closed icosahedron — solid angle from center must be 4*pi
    BEMSurface surf = createIcosahedron(0.1f, FIFFV_BEM_SURF_ID_HEAD);
    MNE_VERIFY(SurfaceChecks::isCompleteSurface(surf));
}

void TestSurfaceChecks::testIsCompleteWithRealBemData()
{
    // Load a real BEM surface from test data
    std::string bemPath = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(bemPath)))
        MNE_SKIP("BEM test data not available");

    const mne::BEMSurfaceSet bem(bemPath);

    MNE_VERIFY(bem.size() > 0);
    for (std::size_t i = 0; i < bem.size(); ++i) {
        MNE_VERIFY(SurfaceChecks::isCompleteSurface(bem[i]));
    }
}

//=============================================================================================================

void TestSurfaceChecks::testCheckSurfaces()
{
    // Create nested surfaces: brain inside skull inside skin
    BEMSurface skin = createIcosahedron(0.10f, FIFFV_BEM_SURF_ID_HEAD);
    BEMSurface skull = createIcosahedron(0.08f, FIFFV_BEM_SURF_ID_SKULL);
    BEMSurface brain = createIcosahedron(0.06f, FIFFV_BEM_SURF_ID_BRAIN);

    std::vector<BEMSurface> surfs;
    surfs = {skin, skull, brain};

    MNE_VERIFY(SurfaceChecks::checkSurfaces(surfs));
}

void TestSurfaceChecks::testCheckSurfacesWrongOrder()
{
    // Create surfaces in wrong order: brain outside skull
    BEMSurface skin = createIcosahedron(0.10f, FIFFV_BEM_SURF_ID_HEAD);
    BEMSurface skull = createIcosahedron(0.08f, FIFFV_BEM_SURF_ID_SKULL);
    BEMSurface brain = createIcosahedron(0.12f, FIFFV_BEM_SURF_ID_BRAIN); // bigger than skin!

    std::vector<BEMSurface> surfs;
    surfs = {skin, skull, brain};

    // This should fail because brain is not inside skull
    MNE_VERIFY(!SurfaceChecks::checkSurfaces(surfs));
}

//=============================================================================================================

void TestSurfaceChecks::testCheckSurfaceSizeValid()
{
    // Surface in meters (reasonable size, > 0.05m)
    BEMSurface surf = createIcosahedron(0.1f, FIFFV_BEM_SURF_ID_HEAD);
    MNE_VERIFY(SurfaceChecks::checkSurfaceSize(surf));
}

void TestSurfaceChecks::testCheckSurfaceSizeTooSmall()
{
    // Surface too small (< 0.05m in some dimension, as if given in meters for a very small head)
    BEMSurface surf = createIcosahedron(0.01f, FIFFV_BEM_SURF_ID_HEAD);
    MNE_VERIFY(!SurfaceChecks::checkSurfaceSize(surf));
}

//=============================================================================================================

void TestSurfaceChecks::testCheckThicknesses()
{
    BEMSurface skin = createIcosahedron(0.10f, FIFFV_BEM_SURF_ID_HEAD);
    BEMSurface skull = createIcosahedron(0.08f, FIFFV_BEM_SURF_ID_SKULL);

    std::vector<BEMSurface> surfs;
    surfs = {skin, skull};

    // checkThicknesses always returns true (just reports distances)
    MNE_VERIFY(SurfaceChecks::checkThicknesses(surfs));
}

//=============================================================================================================

//=============================================================================================================

void TestSurfaceChecks::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestSurfaceChecks, MNE_TEST(testGetNameOfHead), MNE_TEST(testGetNameOfSkull), MNE_TEST(testGetNameOfBrain), MNE_TEST(testGetNameOfUnknown), MNE_TEST(testIsCompleteSurface), MNE_TEST(testIsCompleteWithRealBemData), MNE_TEST(testCheckSurfaces), MNE_TEST(testCheckSurfacesWrongOrder), MNE_TEST(testCheckSurfaceSizeValid), MNE_TEST(testCheckSurfaceSizeTooSmall), MNE_TEST(testCheckThicknesses))
