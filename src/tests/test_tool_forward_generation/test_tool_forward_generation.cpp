//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_forward_generation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Tests for forward tool functions (icosahedron, icosphere, source space).
 */

//=============================================================================================================
// Include tool sources
//=============================================================================================================

// --- mne_make_sphere_bem ---
#define main _sphere_bem_main_unused
#include "../../tools/forward/mne_make_sphere_bem/main.cpp"
#undef main

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/fwd/source_space/source_space_setup.h>
#include <mne/fwd/source_space/source_spaces.h>
#include <mne/fwd/surface/mesh_surface.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <vector>
#include <string>
#include <cmath>

//=============================================================================================================

class TestToolForwardGeneration
{
public:
    void initTestCase();

    // --- read_ico tests ---
    void testIcosahedronGrade0();
    void testIcosahedronGrade1();
    void testIcosahedronGrade2();
    void testIcosahedronGrade3();
    void testIcosahedronGrade4();
    void testIcosahedronOnUnitSphere();
    void testIcosahedronVertexCount();

    // --- selectVerticesIco tests ---
    void testSelectVerticesIcoBasic();
    void testSelectVerticesIcoCount();
    void testSelectVerticesIcoInuseVector();

    // --- makeIcosphere tests ---
    void testIcosphereGrade0();
    void testIcosphereGrade1();
    void testIcosphereGrade2();
    void testIcosphereGrade3();
    void testIcosphereOnUnitSphere();
    void testIcosphereTriangleCount();
    void testIcosphereClosedSurface();

    void cleanupTestCase();

private:
    TemporaryDirectory m_subjects;

    Expected<SourceSpaces> selectIco(int grade) const
    {
        SourceSpaceSetup setup;
        setup.spacing = {SourceSpacing::Kind::Ico, grade};
        setup.patch_info = false;
        return setup_source_space(m_subjects.path(), "tiny", setup);
    }
};

//=============================================================================================================

void TestToolForwardGeneration::initTestCase()
{
    MNE_VERIFY(m_subjects.is_valid());
    const auto surf = m_subjects.file_path("tiny/surf");
    std::filesystem::create_directories(surf);
    for (const auto& h : StringList{"lh", "rh"}) {
        const auto sphere = path_from_utf8(std::string(TOOL_DATA_DIR "/subjects/to/surf/") + h + ".sphere.reg");
        MNE_VERIFY(std::filesystem::copy_file(sphere, surf / (h + ".sphere")));
        MNE_VERIFY(std::filesystem::copy_file(sphere, surf / (h + ".white")));
    }
}

//=============================================================================================================
// read_ico tests
//=============================================================================================================

static bool read_ico(int grade, MatrixX3f& verts)
{
    const auto surface = MeshSurface::read_bem_surface(resource_path("general/surf2bem/icos.fif"), 9000 + grade, false);
    if (!surface)
        return false;
    verts = surface->rr;
    return true;
}

void TestToolForwardGeneration::testIcosahedronGrade0()
{
    MatrixX3f verts;
    MNE_VERIFY(read_ico(0, verts));
    MNE_COMPARE(verts.rows(), (Eigen::Index)12); // Base icosahedron
}

void TestToolForwardGeneration::testIcosahedronGrade1()
{
    MatrixX3f verts;
    MNE_VERIFY(read_ico(1, verts));
    // After 1 subdivision: 12 + 30 = 42 vertices
    MNE_COMPARE(verts.rows(), (Eigen::Index)42);
}

void TestToolForwardGeneration::testIcosahedronGrade2()
{
    MatrixX3f verts;
    MNE_VERIFY(read_ico(2, verts));
    // After 2 subdivisions: 162 vertices
    MNE_COMPARE(verts.rows(), (Eigen::Index)162);
}

void TestToolForwardGeneration::testIcosahedronGrade3()
{
    MatrixX3f verts;
    MNE_VERIFY(read_ico(3, verts));
    // After 3 subdivisions: 642 vertices
    MNE_COMPARE(verts.rows(), (Eigen::Index)642);
}

void TestToolForwardGeneration::testIcosahedronGrade4()
{
    MatrixX3f verts;
    MNE_VERIFY(read_ico(4, verts));
    // After 4 subdivisions: 2562 vertices
    MNE_COMPARE(verts.rows(), (Eigen::Index)2562);
}

void TestToolForwardGeneration::testIcosahedronOnUnitSphere()
{
    MatrixX3f verts;
    MNE_VERIFY(read_ico(2, verts));

    // All vertices should be on the unit sphere
    for (int i = 0; i < verts.rows(); i++) {
        float norm = verts.row(i).norm();
        MNE_VERIFY(std::abs(norm - 1.0f) < 1e-4f);
    }
}

void TestToolForwardGeneration::testIcosahedronVertexCount()
{
    // Formula: V = 10 * 4^grade + 2
    for (int grade = 0; grade <= 4; grade++) {
        MatrixX3f verts;
        MNE_VERIFY(read_ico(grade, verts));
        int expected = 10 * (int)std::pow(4, grade) + 2;
        MNE_COMPARE(verts.rows(), (Eigen::Index)expected);
    }
}

//=============================================================================================================
// selectVerticesIco tests
//=============================================================================================================

void TestToolForwardGeneration::testSelectVerticesIcoBasic()
{
    const auto spaces = selectIco(1);
    MNE_VERIFY2(spaces.has_value(), spaces.error().what());
    MNE_COMPARE(spaces->size(), 2);
    for (int h = 0; h < spaces->size(); ++h) {
        const auto& space = (*spaces)[h];
        MNE_COMPARE(space.nuse, 42);
        MNE_COMPARE(space.nuse_tri, 80);
        MNE_COMPARE(std::ssize(space.vertno), space.nuse);
        MNE_COMPARE(space.inuse.size(), space.np);
    }
}

void TestToolForwardGeneration::testSelectVerticesIcoCount()
{
    const auto spaces = selectIco(2);
    MNE_VERIFY2(spaces.has_value(), spaces.error().what());
    MNE_COMPARE(spaces->size(), 2);
    for (int h = 0; h < spaces->size(); ++h) {
        MNE_COMPARE((*spaces)[h].nuse, 162);
        MNE_COMPARE((*spaces)[h].nuse_tri, 320);
    }
}

void TestToolForwardGeneration::testSelectVerticesIcoInuseVector()
{
    const auto spaces = selectIco(0);
    MNE_VERIFY2(spaces.has_value(), spaces.error().what());
    MNE_COMPARE(spaces->size(), 2);
    for (int h = 0; h < spaces->size(); ++h) {
        const auto& space = (*spaces)[h];
        MNE_COMPARE(space.nuse, 12);
        for (int i = 0; i < space.inuse.size(); ++i)
            MNE_VERIFY(space.inuse(i) == 0 || space.inuse(i) == 1);
        MNE_COMPARE(space.inuse.sum(), space.nuse);
        for (const VertexIndex vertex : space.vertno)
            MNE_COMPARE(space.inuse(vertex.value()), 1);
    }
}

//=============================================================================================================
// makeIcosphere tests
//=============================================================================================================

void TestToolForwardGeneration::testIcosphereGrade0()
{
    MatrixX3f verts;
    MatrixX3i tris;
    makeIcosphere(0, verts, tris);
    MNE_COMPARE(verts.rows(), (Eigen::Index)12);
    MNE_COMPARE(tris.rows(), (Eigen::Index)20);
}

void TestToolForwardGeneration::testIcosphereGrade1()
{
    MatrixX3f verts;
    MatrixX3i tris;
    makeIcosphere(1, verts, tris);
    MNE_COMPARE(verts.rows(), (Eigen::Index)42);
    MNE_COMPARE(tris.rows(), (Eigen::Index)80);
}

void TestToolForwardGeneration::testIcosphereGrade2()
{
    MatrixX3f verts;
    MatrixX3i tris;
    makeIcosphere(2, verts, tris);
    MNE_COMPARE(verts.rows(), (Eigen::Index)162);
    MNE_COMPARE(tris.rows(), (Eigen::Index)320);
}

void TestToolForwardGeneration::testIcosphereGrade3()
{
    MatrixX3f verts;
    MatrixX3i tris;
    makeIcosphere(3, verts, tris);
    MNE_COMPARE(verts.rows(), (Eigen::Index)642);
    MNE_COMPARE(tris.rows(), (Eigen::Index)1280);
}

void TestToolForwardGeneration::testIcosphereOnUnitSphere()
{
    MatrixX3f verts;
    MatrixX3i tris;
    makeIcosphere(3, verts, tris);

    for (int i = 0; i < verts.rows(); i++) {
        float norm = verts.row(i).norm();
        MNE_VERIFY(std::abs(norm - 1.0f) < 1e-4f);
    }
}

void TestToolForwardGeneration::testIcosphereTriangleCount()
{
    // Formula: F = 20 * 4^level
    for (int level = 0; level <= 4; level++) {
        MatrixX3f verts;
        MatrixX3i tris;
        makeIcosphere(level, verts, tris);
        int expectedFaces = 20 * (int)std::pow(4, level);
        MNE_COMPARE(tris.rows(), (Eigen::Index)expectedFaces);
    }
}

void TestToolForwardGeneration::testIcosphereClosedSurface()
{
    // Euler formula for closed surface: V - E + F = 2
    // For triangulated sphere: E = 3*F/2 (each edge shared by 2 faces)
    MatrixX3f verts;
    MatrixX3i tris;
    makeIcosphere(2, verts, tris);

    int V = verts.rows();
    int F = tris.rows();
    int E = 3 * F / 2;

    MNE_COMPARE(V - E + F, 2);
}

//=============================================================================================================

void TestToolForwardGeneration::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestToolForwardGeneration, MNE_TEST(testIcosahedronGrade0), MNE_TEST(testIcosahedronGrade1), MNE_TEST(testIcosahedronGrade2), MNE_TEST(testIcosahedronGrade3), MNE_TEST(testIcosahedronGrade4), MNE_TEST(testIcosahedronOnUnitSphere), MNE_TEST(testIcosahedronVertexCount), MNE_TEST(testSelectVerticesIcoBasic), MNE_TEST(testSelectVerticesIcoCount), MNE_TEST(testSelectVerticesIcoInuseVector), MNE_TEST(testIcosphereGrade0), MNE_TEST(testIcosphereGrade1), MNE_TEST(testIcosphereGrade2), MNE_TEST(testIcosphereGrade3), MNE_TEST(testIcosphereOnUnitSphere), MNE_TEST(testIcosphereTriangleCount), MNE_TEST(testIcosphereClosedSurface))
