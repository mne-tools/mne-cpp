//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_info_helpers.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Tests for info tool helper functions (coordinate frames, tag names, transforms) and runs of mne_list_bem.
 *
 *           mne_list_bem lists the BEM of data/two_layer-bem.fif (make_list_bem_oracle.py); its output is compared
 *           with the surfaces mne.read_bem_surfaces reads from that file, in the formats of MNE-C mne_list_bem.
 *           Reference values are generated with MNE-Python 1.11 by data/make_list_bem_oracle.py.
 */

//=============================================================================================================
// Include tool sources
//=============================================================================================================

// --- mne_list_source_space ---
#define main _list_src_main_unused
#include "../../tools/info/mne_list_source_space/main.cpp"
#undef main

// --- mne_compare_fif_files ---
#define main _compare_fif_main_unused
#include "../../tools/info/mne_compare_fif_files/main.cpp"
#undef main

// --- mne_collect_transforms ---
#define main _collect_trans_main_unused
#include "../../tools/info/mne_collect_transforms/main.cpp"
#undef main

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/process.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <vector>
#include <string>
#include <cmath>
#include <optional>
#include <chrono>

//=============================================================================================================

class TestToolInfoHelpers
{
public:
    void initTestCase();

    // --- coordFrameName tests ---
    void testCoordFrameMRI();
    void testCoordFrameHead();
    void testCoordFrameDevice();
    void testCoordFrameUnknown();
    void testCoordFrameOther();

    // --- spaceTypeName tests ---
    void testSpaceTypeSurface();
    void testSpaceTypeVolume();
    void testSpaceTypeDiscrete();
    void testSpaceTypeUnknown();

    // --- tagName tests ---
    void testTagNameFileId();
    void testTagNameDirPointer();
    void testTagNameDir();
    void testTagNameBlockId();
    void testTagNameBlockStart();
    void testTagNameBlockEnd();
    void testTagNameFreeList();
    void testTagNameNChan();
    void testTagNameSFreq();
    void testTagNameChInfo();
    void testTagNameMeasDate();
    void testTagNameCoordTrans();
    void testTagNameNave();
    void testTagNameFirstSample();
    void testTagNameLastSample();
    void testTagNameComment();
    void testTagNameUnknown();

    // --- printTransform tests ---
    void testPrintTransformIdentity();
    void testPrintTransformDoesNotCrash();

    // --- mne_list_bem against mne.read_bem_surfaces ---
    void testListBemVertexList();
    void testListBemGdipoliAndXfit();
    void testListBemOldFormat();
    void testListBemErrors();

    void cleanupTestCase();

private:
    /** Runs mne_list_bem of the build with @p args; returns its exit code, -1 if it did not finish. */
    int runListBem(const mne::StringList& args) const;
    /** @return The whitespace-separated fields of the lines of the file @p path. */
    static std::vector<mne::StringList> readFields(const std::string& path);
    /** Compares a vertex block of mne_list_bem, numbered or not, with the vertices @p rr (m) times @p scale. */
    static void compareVertices(const std::vector<mne::StringList>& lines, int first, const mne::JSONArray& rr, double scale, bool numbered, double tolerance);

    std::string m_sResourcePath;
    std::string m_binDir;
    mne::JSONObject m_bemOracle;
    mne::TemporaryDirectory m_tmpDir;
};

//=============================================================================================================

void TestToolInfoHelpers::initTestCase()
{
    std::string binDir = mne::utf8_from_path(mne::executable_dir());
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
    m_binDir = binDir + "/../bin";
    MNE_VERIFY(m_tmpDir.is_valid());

    const std::optional<std::string> oracle = mne::test::read_file(std::string(TOOL_DATA_DIR "/list_bem_oracle.json"));
    MNE_VERIFY(oracle.has_value());
    m_bemOracle = mne::JSONDocument::from_json(*oracle).object();
    MNE_VERIFY(!m_bemOracle.empty());
}

//=============================================================================================================
// coordFrameName tests
//=============================================================================================================

void TestToolInfoHelpers::testCoordFrameMRI()
{
    MNE_COMPARE(std::string(coordFrameName(FIFFV_COORD_MRI)), std::string("MRI (surface RAS)"));
}

void TestToolInfoHelpers::testCoordFrameHead()
{
    MNE_COMPARE(std::string(coordFrameName(FIFFV_COORD_HEAD)), std::string("Head"));
}

void TestToolInfoHelpers::testCoordFrameDevice()
{
    MNE_COMPARE(std::string(coordFrameName(FIFFV_COORD_DEVICE)), std::string("Device"));
}

void TestToolInfoHelpers::testCoordFrameUnknown()
{
    MNE_COMPARE(std::string(coordFrameName(FIFFV_COORD_UNKNOWN)), std::string("Unknown"));
}

void TestToolInfoHelpers::testCoordFrameOther()
{
    MNE_COMPARE(std::string(coordFrameName(12345)), std::string("Other"));
}

//=============================================================================================================
// spaceTypeName tests
//=============================================================================================================

void TestToolInfoHelpers::testSpaceTypeSurface()
{
    MNE_COMPARE(std::string(spaceTypeName(FIFFV_MNE_SPACE_SURFACE)), std::string("Surface"));
}

void TestToolInfoHelpers::testSpaceTypeVolume()
{
    MNE_COMPARE(std::string(spaceTypeName(FIFFV_MNE_SPACE_VOLUME)), std::string("Volume"));
}

void TestToolInfoHelpers::testSpaceTypeDiscrete()
{
    MNE_COMPARE(std::string(spaceTypeName(FIFFV_MNE_SPACE_DISCRETE)), std::string("Discrete"));
}

void TestToolInfoHelpers::testSpaceTypeUnknown()
{
    MNE_COMPARE(std::string(spaceTypeName(99999)), std::string("Unknown"));
}

//=============================================================================================================
// tagName tests
//=============================================================================================================

void TestToolInfoHelpers::testTagNameFileId()
{
    MNE_COMPARE(tagName(FIFF_FILE_ID), std::string("FILE_ID"));
}

void TestToolInfoHelpers::testTagNameDirPointer()
{
    MNE_COMPARE(tagName(FIFF_DIR_POINTER), std::string("DIR_POINTER"));
}

void TestToolInfoHelpers::testTagNameDir()
{
    MNE_COMPARE(tagName(FIFF_DIR), std::string("DIR"));
}

void TestToolInfoHelpers::testTagNameBlockId()
{
    MNE_COMPARE(tagName(FIFF_BLOCK_ID), std::string("BLOCK_ID"));
}

void TestToolInfoHelpers::testTagNameBlockStart()
{
    MNE_COMPARE(tagName(FIFF_BLOCK_START), std::string("BLOCK_START"));
}

void TestToolInfoHelpers::testTagNameBlockEnd()
{
    MNE_COMPARE(tagName(FIFF_BLOCK_END), std::string("BLOCK_END"));
}

void TestToolInfoHelpers::testTagNameFreeList()
{
    MNE_COMPARE(tagName(FIFF_FREE_LIST), std::string("FREE_LIST"));
}

void TestToolInfoHelpers::testTagNameNChan()
{
    MNE_COMPARE(tagName(FIFF_NCHAN), std::string("NCHAN"));
}

void TestToolInfoHelpers::testTagNameSFreq()
{
    MNE_COMPARE(tagName(FIFF_SFREQ), std::string("SFREQ"));
}

void TestToolInfoHelpers::testTagNameChInfo()
{
    MNE_COMPARE(tagName(FIFF_CH_INFO), std::string("CH_INFO"));
}

void TestToolInfoHelpers::testTagNameMeasDate()
{
    MNE_COMPARE(tagName(FIFF_MEAS_DATE), std::string("MEAS_DATE"));
}

void TestToolInfoHelpers::testTagNameCoordTrans()
{
    MNE_COMPARE(tagName(FIFF_COORD_TRANS), std::string("COORD_TRANS"));
}

void TestToolInfoHelpers::testTagNameNave()
{
    MNE_COMPARE(tagName(FIFF_NAVE), std::string("NAVE"));
}

void TestToolInfoHelpers::testTagNameFirstSample()
{
    MNE_COMPARE(tagName(FIFF_FIRST_SAMPLE), std::string("FIRST_SAMPLE"));
}

void TestToolInfoHelpers::testTagNameLastSample()
{
    MNE_COMPARE(tagName(FIFF_LAST_SAMPLE), std::string("LAST_SAMPLE"));
}

void TestToolInfoHelpers::testTagNameComment()
{
    MNE_COMPARE(tagName(FIFF_COMMENT), std::string("COMMENT"));
}

void TestToolInfoHelpers::testTagNameUnknown()
{
    // Unknown tags should return TAG_<number>
    MNE_COMPARE(tagName(99999), std::string("TAG_99999"));
}

//=============================================================================================================
// printTransform tests
//=============================================================================================================

void TestToolInfoHelpers::testPrintTransformIdentity()
{
    mne::Transform t;
    t.from = FIFFV_COORD_MRI;
    t.to = FIFFV_COORD_HEAD;
    t.trans = Matrix4f::Identity();

    // Should not crash, just prints to stdout
    printTransform(t);
}

void TestToolInfoHelpers::testPrintTransformDoesNotCrash()
{
    mne::Transform t;
    t.from = FIFFV_COORD_DEVICE;
    t.to = FIFFV_COORD_HEAD;
    t.trans = Matrix4f::Zero();
    t.trans(0, 0) = 0.5f;
    t.trans(1, 1) = 0.5f;
    t.trans(2, 2) = 0.5f;
    t.trans(0, 3) = 0.1f;
    t.trans(1, 3) = 0.2f;
    t.trans(2, 3) = 0.3f;
    t.trans(3, 3) = 1.0f;

    printTransform(t);
}

//=============================================================================================================
// mne_list_bem against mne.read_bem_surfaces
//=============================================================================================================

int TestToolInfoHelpers::runListBem(const mne::StringList& args) const
{
    std::string path = m_binDir + "/mne_list_bem";
#ifdef _WIN32
    path += ".exe";
#endif
    mne::ProcessOptions options;
    options.timeout = std::chrono::milliseconds(30000);
    const mne::ProcessResult process = mne::test::run_process_merged(mne::path_from_utf8(path), args, options);
    if (!process.started || process.timed_out || process.crashed) {
        return -1;
    }
    return process.exit_code;
}

std::vector<mne::StringList> TestToolInfoHelpers::readFields(const std::string& path)
{
    std::vector<mne::StringList> lines;
    if (std::optional<std::string> text = mne::test::read_file(path)) {
        std::erase(*text, '\r'); // read as text
        for (const std::string& line : mne::split(*text, '\n', true)) {
            lines.push_back(mne::split(line, ' ', true));
        }
    }
    return lines;
}

void TestToolInfoHelpers::compareVertices(const std::vector<mne::StringList>& lines, int first, const mne::JSONArray& rr, double scale, bool numbered, double tolerance)
{
    MNE_VERIFY(lines.size() >= first + rr.size());
    for (int k = 0; k < static_cast<int>(rr.size()); ++k) {
        const mne::StringList& fields = lines[first + k];
        MNE_COMPARE(fields.size(), numbered ? 4 : 3);
        if (numbered) {
            MNE_COMPARE(mne::to_int(fields[0]).value_or(0), k + 1);
        }
        for (int i = 0; i < 3; ++i) {
            const double want = scale * rr[k].to_array()[i].to_double();
            MNE_VERIFY2(std::abs(mne::to_double(fields[i + (numbered ? 1 : 0)]).value_or(0.0) - want) <= tolerance, std::format("vertex {}", k));
        }
    }
}

void TestToolInfoHelpers::testListBemVertexList()
{
    // MNE-C: the vertices in mm (%10.3f), of the head (id 4) unless --id says otherwise
    const std::string head = mne::utf8_from_path(m_tmpDir.file_path("head.txt"));
    MNE_COMPARE(runListBem({"--bem", std::string(TOOL_DATA_DIR "/two_layer-bem.fif"), "--out", head}), 0);
    const std::vector<mne::StringList> lines = readFields(head);
    const mne::JSONArray rr = m_bemOracle["4"].to_object()["rr"].to_array();
    MNE_COMPARE(lines.size(), rr.size());
    compareVertices(lines, 0, rr, 1000.0, false, 0.0005 + 1e-6);

    // The inner skull in meters
    const std::string brain = mne::utf8_from_path(m_tmpDir.file_path("brain.txt"));
    MNE_COMPARE(runListBem({"--bem", std::string(TOOL_DATA_DIR "/two_layer-bem.fif"), "--id", "1", "--meters", "--out", brain}), 0);
    compareVertices(readFields(brain), 0, m_bemOracle["1"].to_object()["rr"].to_array(), 1.0, false, 0.0005 + 1e-9);
}

void TestToolInfoHelpers::testListBemGdipoliAndXfit()
{
    // Oostendorp: vertex count, numbered vertices (%9.4f), triangle count, numbered 1-based triangles
    const mne::JSONObject surf = m_bemOracle["4"].to_object();
    const mne::JSONArray rr = surf["rr"].to_array();
    const mne::JSONArray tris = surf["tris"].to_array();
    for (const char* option : {"--gdipoli", "--xfit"}) {
        const std::string out = mne::utf8_from_path(m_tmpDir.file_path(std::format("{}.txt", std::string(option).substr(2))));
        MNE_COMPARE(runListBem({"--bem", std::string(TOOL_DATA_DIR "/two_layer-bem.fif"), option, "--out", out}), 0);
        const std::vector<mne::StringList> lines = readFields(out);
        MNE_COMPARE(lines.size(), rr.size() + tris.size() + 2);
        MNE_COMPARE(lines[0], mne::StringList{std::to_string(rr.size())});
        // --xfit is --gdipoli in meters
        const double scale = std::string(option) == "--xfit" ? 1.0 : 1000.0;
        compareVertices(lines, 1, rr, scale, true, 0.00005 + 1e-9);
        MNE_COMPARE(lines[rr.size() + 1], mne::StringList{std::to_string(tris.size())});
        for (int k = 0; k < static_cast<int>(tris.size()); ++k) {
            const mne::JSONArray tri = tris[k].to_array();
            MNE_COMPARE(lines[rr.size() + 2 + k],
                        (mne::StringList{std::to_string(k + 1), std::to_string(tri[0].to_int() + 1), std::to_string(tri[1].to_int() + 1), std::to_string(tri[2].to_int() + 1)}));
        }
    }
}

void TestToolInfoHelpers::testListBemOldFormat()
{
    // MNE-C --old: as --gdipoli in mm, with the triangles in the opposite orientation (vertices 1, 3, 2)
    const mne::JSONObject surf = m_bemOracle["1"].to_object();
    const mne::JSONArray rr = surf["rr"].to_array();
    const mne::JSONArray tris = surf["tris"].to_array();
    const std::string out = mne::utf8_from_path(m_tmpDir.file_path("old.txt"));
    MNE_COMPARE(runListBem({"--bem", std::string(TOOL_DATA_DIR "/two_layer-bem.fif"), "--id", "1", "--old", "--out", out}), 0);
    const std::vector<mne::StringList> lines = readFields(out);
    MNE_COMPARE(lines.size(), rr.size() + tris.size() + 2);
    compareVertices(lines, 1, rr, 1000.0, true, 0.00005 + 1e-6);
    for (int k = 0; k < static_cast<int>(tris.size()); ++k) {
        const mne::JSONArray tri = tris[k].to_array();
        MNE_COMPARE(lines[rr.size() + 2 + k],
                    (mne::StringList{std::to_string(k + 1), std::to_string(tri[0].to_int() + 1), std::to_string(tri[2].to_int() + 1), std::to_string(tri[1].to_int() + 1)}));
    }
}

void TestToolInfoHelpers::testListBemErrors()
{
    const std::string bem = std::string(TOOL_DATA_DIR "/two_layer-bem.fif");
    MNE_COMPARE(runListBem({"--bem", bem}), 1);
    MNE_COMPARE(runListBem({"--out", mne::utf8_from_path(m_tmpDir.file_path("x.txt"))}), 1);
    // There is no outer skull (id 3)
    MNE_COMPARE(runListBem({"--bem", bem, "--id", "3", "--out", mne::utf8_from_path(m_tmpDir.file_path("x.txt"))}), 1);
    MNE_COMPARE(runListBem({"--bem", std::string(TOOL_DATA_DIR "/list_bem_oracle.json"), "--out", mne::utf8_from_path(m_tmpDir.file_path("x.txt"))}), 1);
    MNE_COMPARE(runListBem({"--bem", bem, "--out", mne::utf8_from_path(m_tmpDir.file_path("no/such/dir.txt"))}), 1);
}

//=============================================================================================================

void TestToolInfoHelpers::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestToolInfoHelpers, MNE_TEST(testCoordFrameMRI), MNE_TEST(testCoordFrameHead), MNE_TEST(testCoordFrameDevice), MNE_TEST(testCoordFrameUnknown), MNE_TEST(testCoordFrameOther), MNE_TEST(testSpaceTypeSurface), MNE_TEST(testSpaceTypeVolume), MNE_TEST(testSpaceTypeDiscrete), MNE_TEST(testSpaceTypeUnknown), MNE_TEST(testTagNameFileId), MNE_TEST(testTagNameDirPointer), MNE_TEST(testTagNameDir), MNE_TEST(testTagNameBlockId), MNE_TEST(testTagNameBlockStart), MNE_TEST(testTagNameBlockEnd), MNE_TEST(testTagNameFreeList), MNE_TEST(testTagNameNChan), MNE_TEST(testTagNameSFreq), MNE_TEST(testTagNameChInfo), MNE_TEST(testTagNameMeasDate), MNE_TEST(testTagNameCoordTrans), MNE_TEST(testTagNameNave), MNE_TEST(testTagNameFirstSample), MNE_TEST(testTagNameLastSample), MNE_TEST(testTagNameComment), MNE_TEST(testTagNameUnknown), MNE_TEST(testPrintTransformIdentity), MNE_TEST(testPrintTransformDoesNotCrash), MNE_TEST(testListBemVertexList), MNE_TEST(testListBemGdipoliAndXfit), MNE_TEST(testListBemOldFormat), MNE_TEST(testListBemErrors))
