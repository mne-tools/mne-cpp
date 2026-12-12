//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_atlas_lookup.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for AtlasLookup — FreeSurfer volume parcellation atlas lookup.
 *           Tests the API surface and edge cases. Data-driven tests require
 *           aparc+aseg.mgz from FreeSurfer sample subject (skipped if absent).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/fs/atlas_lookup.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <bit>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>
#include <filesystem>
#include <utility>
#include <cstdlib>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestAtlasLookup
 *
 * @brief Tests for AtlasLookup atlas region lookup.
 */
class TestAtlasLookup
{
public:
    void initTestCase();

    void testDefaultNotLoaded();
    void testLoadNonexistent();
    void testBatchLookupEmpty();
    void testLoadAndLookup();
    void testOutsideBrainReturnsUnknown();
    void testBatchLookup();
    void testSyntheticMghAndMgz();

    void cleanupTestCase();

private:
    std::string m_parcPath;
    bool m_hasTestData = false;
};

//=============================================================================================================

void TestAtlasLookup::initTestCase()
{
    // Try to locate aparc+aseg.mgz from FreeSurfer test data
    // Check common locations relative to the build directory
    mne::StringList candidates;
    const std::string current = mne::utf8_from_path(std::filesystem::current_path());
    candidates.push_back(current + "/../resources/data/mne-cpp-test-data/subjects/sample/mri/aparc+aseg.mgz");
    candidates.push_back(current + "/resources/data/mne-cpp-test-data/subjects/sample/mri/aparc+aseg.mgz");

    // Also check MNE_DATA environment variable
    const char* mneData = std::getenv("MNE_DATA");
    if (mneData != nullptr && *mneData != '\0') {
        candidates.push_back(std::string(mneData) + "/MNE-sample-data/subjects/sample/mri/aparc+aseg.mgz");
    }

    for (const auto& path : candidates) {
        if (std::filesystem::exists(mne::path_from_utf8(path))) {
            m_parcPath = path;
            m_hasTestData = true;
            break;
        }
    }
}

//=============================================================================================================

void TestAtlasLookup::testDefaultNotLoaded()
{
    AtlasLookup lookup;
    MNE_VERIFY(!lookup.is_loaded());
}

//=============================================================================================================

void TestAtlasLookup::testLoadNonexistent()
{
    AtlasLookup lookup;
    bool ok = lookup.load("/nonexistent/aparc+aseg.mgz");
    MNE_VERIFY(!ok);
    MNE_VERIFY(!lookup.is_loaded());
}

//=============================================================================================================

void TestAtlasLookup::testBatchLookupEmpty()
{
    AtlasLookup lookup;
    MNE_VERIFY(lookup.labels_for_positions({}).empty());
}

//=============================================================================================================

void TestAtlasLookup::testLoadAndLookup()
{
    if (!m_hasTestData) {
        Log::warning("No aparc+aseg.mgz found — skipping data-driven atlas lookup test. Set MNE_DATA or provide mne-cpp-test-data.");
        return;
    }

    AtlasLookup lookup;
    MNE_VERIFY(lookup.load(m_parcPath));
    MNE_VERIFY(lookup.is_loaded());

    // RAS coordinate near the brain center — should return a recognized label
    Vector3f center(0.0f, 0.0f, 0.0f);
    const std::string& label = lookup.label_at_ras(center);
    MNE_VERIFY2(!label.empty(),
                "Label at brain center should not be empty");
}

//=============================================================================================================

void TestAtlasLookup::testOutsideBrainReturnsUnknown()
{
    if (!m_hasTestData) {
        Log::warning("No aparc+aseg.mgz found — skipping data-driven test.");
        return;
    }

    AtlasLookup lookup;
    MNE_VERIFY(lookup.load(m_parcPath));

    // RAS coordinate far outside the brain
    Vector3f farAway(500.0f, 500.0f, 500.0f);
    MNE_COMPARE(lookup.label_at_ras(farAway), std::string("Unknown"));
}

//=============================================================================================================

void TestAtlasLookup::testBatchLookup()
{
    if (!m_hasTestData) {
        Log::warning("No aparc+aseg.mgz found — skipping batch lookup test.");
        return;
    }

    AtlasLookup lookup;
    MNE_VERIFY(lookup.load(m_parcPath));

    const std::vector<Vector3f> positions{Vector3f(0.0f, 0.0f, 0.0f),        // center
                                          Vector3f(0.0f, -25.0f, -15.0f),    // near hippocampus
                                          Vector3f(500.0f, 500.0f, 500.0f)}; // outside
    const std::vector<std::string> labels = lookup.labels_for_positions(positions);
    MNE_COMPARE(labels.size(), std::size_t{3});
    // All entries are non-empty, "Unknown" outside the brain
    for (const std::string& label : labels) {
        MNE_VERIFY(!label.empty());
    }
}

//=============================================================================================================

void TestAtlasLookup::testSyntheticMghAndMgz()
{
    // A 4x4x4 uchar volume with 1 mm voxels centred on RAS 0: voxel (1, 2, 3) is Left-Hippocampus (17),
    // voxel (3, 0, 0) a label the lookup table does not know
    std::vector<unsigned char> mgh(284 + 64, 0);
    const auto put32 = [&mgh](std::size_t at, std::uint32_t v) {
        for (int k = 0; k < 4; ++k)
            mgh[at + static_cast<std::size_t>(k)] = static_cast<unsigned char>(v >> (24 - 8 * k));
    };
    const auto putFloat = [&put32](std::size_t at, float v) {
        put32(at, std::bit_cast<std::uint32_t>(v));
    };
    put32(0, 1);
    put32(4, 4);
    put32(8, 4);
    put32(12, 4);
    put32(16, 1);
    mgh[29] = 1; // ras_good_flag
    for (std::size_t axis = 0; axis < 3; ++axis) {
        putFloat(30 + 4 * axis, 1.0f);
        putFloat(42 + 12 * axis + 4 * axis, 1.0f);
    }
    mgh[284 + 1 + 4 * (2 + 4 * 3)] = 17;
    mgh[284 + 3] = 250;

    // The same bytes as gzip with one stored deflate block
    std::vector<unsigned char> mgz{0x1f, 0x8b, 0x08, 0, 0, 0, 0, 0, 0, 0x03, 0x01};
    const auto size = static_cast<std::uint16_t>(mgh.size());
    mgz.insert(mgz.end(), {static_cast<unsigned char>(size), static_cast<unsigned char>(size >> 8), static_cast<unsigned char>(~size), static_cast<unsigned char>(~size >> 8)});
    mgz.insert(mgz.end(), mgh.begin(), mgh.end());
    std::uint32_t crc = 0xFFFFFFFFu;
    for (const unsigned char byte : mgh) {
        crc ^= byte;
        for (int k = 0; k < 8; ++k)
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    crc = ~crc;
    for (const std::uint32_t v : {crc, static_cast<std::uint32_t>(mgh.size())})
        for (int k = 0; k < 4; ++k)
            mgz.push_back(static_cast<unsigned char>(v >> (8 * k)));

    mne::TemporaryDirectory dir;
    for (const auto& [name, bytes] : {std::pair{"atlas.mgh", &mgh}, std::pair{"atlas.MGZ", &mgz}}) {
        const std::filesystem::path path = dir.file_path(name);
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes->data()), static_cast<std::streamsize>(bytes->size()));

        AtlasLookup lookup;
        MNE_VERIFY2(lookup.load(path), name);
        MNE_COMPARE(lookup.label_at_ras(Vector3f(-1.0f, 0.0f, 1.0f)), std::string("Left-Hippocampus"));
        MNE_COMPARE(lookup.label_at_ras(Vector3f(1.0f, -2.0f, -2.0f)), std::string("Unknown"));
        MNE_COMPARE(lookup.label_at_ras(Vector3f(0.0f, 0.0f, 0.0f)), std::string("Unknown"));
        MNE_COMPARE(lookup.label_at_ras(Vector3f(9.0f, 0.0f, 0.0f)), std::string("Unknown"));
    }

    // Cut voxel data is rejected
    mgh.resize(300);
    const std::filesystem::path cut = dir.file_path("cut.mgh");
    std::ofstream(cut, std::ios::binary).write(reinterpret_cast<const char*>(mgh.data()), static_cast<std::streamsize>(mgh.size()));
    AtlasLookup lookup;
    MNE_VERIFY(!lookup.load(cut));
    MNE_VERIFY(!lookup.is_loaded());
}

//=============================================================================================================

void TestAtlasLookup::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestAtlasLookup, MNE_TEST(testDefaultNotLoaded), MNE_TEST(testLoadNonexistent), MNE_TEST(testBatchLookupEmpty), MNE_TEST(testLoadAndLookup), MNE_TEST(testOutsideBrainReturnsUnknown), MNE_TEST(testBatchLookup), MNE_TEST(testSyntheticMghAndMgz))
