//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_bids_coordinate_system.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for BIDS coordinate system parsing and Transform conversion.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/io/bids/bids_coordinate_system.h>
#include <mne/core/transform.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <filesystem>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
/**
 * DECLARE CLASS TestBIDSCoordinateSystem
 *
 * @brief Tests for BIDS coordinate system JSON parsing and transform conversion.
 */
class TestBIDSCoordinateSystem
{
public:
    void initTestCase();

    void testReadJsonValid();
    void testWriteJsonRoundTrip();
    void testToTransform();
    void testTransformValues();
    void testIdentityTransform();
    void testReadNonexistentFile();

    void cleanupTestCase();

private:
    mne::TemporaryDirectory m_tempDir;
};

//=============================================================================================================

void TestBIDSCoordinateSystem::initTestCase()
{
    MNE_VERIFY(m_tempDir.is_valid());
}

//=============================================================================================================

void TestBIDSCoordinateSystem::testReadJsonValid()
{
    const auto path = m_tempDir.file_path("sub-01_space-Other_coordsystem.json");
    MNE_VERIFY(write_text_file(path, R"({"iEEGCoordinateSystem":"Other","iEEGCoordinateUnits":"mm",
        "iEEGCoordinateSystemDescription":"Native scanner RAS",
        "iEEGCoordinateProcessingTransform":[[1,0,0,5],[0,1,0,10],[0,0,1,15],[0,0,0,1]]})"));
    const auto cs = BIDSCoordinateSystem::read_json(path);

    MNE_COMPARE(cs.system, std::string("Other"));
    MNE_COMPARE(cs.units, std::string("mm"));
    MNE_VERIFY(!cs.description.empty());
    MNE_COMPARE(cs.transform[12], 5.0);
    MNE_COMPARE(cs.transform[13], 10.0);
    MNE_COMPARE(cs.transform[14], 15.0);
}

//=============================================================================================================

void TestBIDSCoordinateSystem::testWriteJsonRoundTrip()
{
    // Create a coordinate system, write it, read it back
    BIDSCoordinateSystem cs;
    cs.system = "MNI152NLin2009aSym";
    cs.units = "mm";
    cs.description = "Test coordinate system";
    cs.transform = {0, 1, 0, 0,
                    -1, 0, 0, 0,
                    0, 0, 1, 0,
                    0.1, -20, 30, 1}; // 0.1 must come back bit for bit

    const std::filesystem::path outPath = m_tempDir.file_path("test_coordsystem.json");
    MNE_VERIFY(BIDSCoordinateSystem::write_json(outPath, cs));

    BIDSCoordinateSystem csRead = BIDSCoordinateSystem::read_json(outPath);
    MNE_COMPARE(csRead.system, cs.system);
    MNE_COMPARE(csRead.units, cs.units);
    MNE_COMPARE(csRead.description, cs.description);

    // The 4x4 transform round-trips exactly
    MNE_VERIFY(csRead.transform == cs.transform);
}

//=============================================================================================================

void TestBIDSCoordinateSystem::testToTransform()
{
    BIDSCoordinateSystem cs;
    cs.system = "Other";
    cs.units = "mm";
    cs.transform[12] = 5.0;
    const auto trans = cs.to_fiff_coord_trans(FIFFV_COORD_HEAD, FIFFV_COORD_MRI);
    MNE_COMPARE(trans.from, FIFFV_COORD_HEAD);
    MNE_COMPARE(trans.to, FIFFV_COORD_MRI);
    MNE_COMPARE(trans.trans(0, 3), 0.005f);

    cs.units = "cm";
    MNE_COMPARE(cs.to_fiff_coord_trans().trans(0, 3), 0.05f);
    cs.units = "m";
    MNE_COMPARE(cs.to_fiff_coord_trans().trans(0, 3), 5.0f);
}

//=============================================================================================================

void TestBIDSCoordinateSystem::testTransformValues()
{
    // JSON rows encode a quarter turn about z followed by (5, -10, 15) mm.
    const auto path = m_tempDir.file_path("rotation_coordsystem.json");
    MNE_VERIFY(write_text_file(path, R"({"iEEGCoordinateSystem":"Other","iEEGCoordinateUnits":"mm",
        "Transform":[[0,-1,0,5],[1,0,0,-10],[0,0,1,15],[0,0,0,1]]})"));
    const auto cs = BIDSCoordinateSystem::read_json(path);
    const auto trans = cs.to_fiff_coord_trans();
    MNE_COMPARE(trans.from, FIFFV_COORD_MRI);
    MNE_COMPARE(trans.to, FIFFV_COORD_HEAD);

    float point[3]{0.02f, 0.03f, -0.04f};
    Transform::apply_trans(point, trans, true);
    MNE_VERIFY(std::abs(point[0] + 0.025f) < 1e-8f);
    MNE_VERIFY(std::abs(point[1] - 0.01f) < 1e-8f);
    MNE_VERIFY(std::abs(point[2] + 0.025f) < 1e-8f);
    Transform::apply_inverse_trans(point, trans, true);
    MNE_VERIFY(std::abs(point[0] - 0.02f) < 1e-8f);
    MNE_VERIFY(std::abs(point[1] - 0.03f) < 1e-8f);
    MNE_VERIFY(std::abs(point[2] + 0.04f) < 1e-8f);
}

//=============================================================================================================

void TestBIDSCoordinateSystem::testIdentityTransform()
{
    BIDSCoordinateSystem cs;
    cs.system = "Other";
    cs.units = "m";
    const auto path = m_tempDir.file_path("identity_coordsystem.json");
    MNE_VERIFY(BIDSCoordinateSystem::write_json(path, cs));
    const auto text = read_text_file(path);
    MNE_VERIFY(text && !JSONDocument::from_json(*text).object().contains("iEEGCoordinateProcessingTransform"));
    const auto trans = BIDSCoordinateSystem::read_json(path).to_fiff_coord_trans(FIFFV_COORD_HEAD, FIFFV_COORD_HEAD);
    MNE_VERIFY(trans == Transform::identity(FIFFV_COORD_HEAD, FIFFV_COORD_HEAD));
}

//=============================================================================================================

void TestBIDSCoordinateSystem::testReadNonexistentFile()
{
    // Reading a nonexistent file should not crash — return default/empty struct
    BIDSCoordinateSystem cs = BIDSCoordinateSystem::read_json("/nonexistent/path/coordsystem.json");
    // Should have empty/default values, not crash
    MNE_VERIFY(cs.system.empty());
}

//=============================================================================================================

void TestBIDSCoordinateSystem::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestBIDSCoordinateSystem, MNE_TEST(testReadJsonValid), MNE_TEST(testWriteJsonRoundTrip), MNE_TEST(testToTransform), MNE_TEST(testTransformValues), MNE_TEST(testIdentityTransform), MNE_TEST(testReadNonexistentFile))
