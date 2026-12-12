//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_inverse_computation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Tests for inverse tool functions (collapse, scale, file format readers, helpers).
 */

//=============================================================================================================
// Include tool sources
//=============================================================================================================

// --- mne_compute_mne ---
#define main _compute_mne_main_unused
#include "../../tools/inverse/mne_compute_mne/main.cpp"
#undef main

// --- mne_compute_raw_inverse (helpers) ---
#define main _raw_inv_main_unused
#include "../../tools/inverse/mne_compute_raw_inverse/main.cpp"
#undef main

// --- mne_volume_data2mri ---
#define main _vol2mri_main_unused
#include "../../tools/inverse/mne_volume_data2mri/main.cpp"
#undef main

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <cmath>
#include <filesystem>
#include <cstdint>
#include <memory>

//=============================================================================================================

class TestToolInverseComputation
{
public:
    void initTestCase();

    // --- collapseData tests ---
    void testCollapseMax();
    void testCollapseMaxNegative();
    void testCollapseL1();
    void testCollapseL2();
    void testCollapseSingleTime();
    void testCollapseReplication();

    // --- scaleData tests ---
    void testScaleDataScaleTo();
    void testScaleDataScaleBy();
    void testScaleDataSiCurrents();
    void testScaleDataZeroMax();

    // --- isRawFile tests ---
    void testIsRawFileWithRawData();
    void testIsRawFileWithEvokedData();
    void testIsRawFileNonexistent();

    // --- sanitizeForFilename tests ---
    void testSanitizeNormal();
    void testSanitizeSpecialChars();
    void testSanitizeSpaces();
    void testSanitizeEmpty();

    // --- composeOutName tests ---
    void testComposeOutNameRaw();
    void testComposeOutNameStc();
    void testComposeOutNameWithTag();
    void testComposeOutNameNoTag();

    // --- labelHemisphere tests ---
    void testLabelHemisphereLeft();
    void testLabelHemisphereRight();
    void testLabelHemisphereUnknown();
    void testLabelHemispherePrefix();

    // --- findLabelsInDir tests ---
    void testFindLabelsInDirEmpty();
    void testFindLabelsInDirSorted();
    void testFindLabelsInDirRealData();

    // --- readWFile / readStcFile tests ---
    void testReadWFileSynthetic();
    void testReadStcFileSynthetic();
    void testReadWFileEmpty();

    void cleanupTestCase();

private:
    std::string m_sResourcePath;
    mne::TemporaryDirectory m_tempDir;
};

//=============================================================================================================

void TestToolInverseComputation::initTestCase()
{
    std::string binDir = mne::utf8_from_path(mne::executable_dir());
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
    MNE_VERIFY(m_tempDir.is_valid());
}

//=============================================================================================================
// collapseData tests
//=============================================================================================================

void TestToolInverseComputation::testCollapseMax()
{
    MatrixXd data(3, 4);
    data << 1, -5, 3, 2, // max abs = -5 at col 1
        4, 1, 2, 3,      // max abs = 4 at col 0
        1, 2, 3, -4;     // max abs = -4 at col 3

    collapseData(data, COLLAPSE_MAX);

    // After collapse, all columns should be identical
    for (int t = 0; t < 4; t++) {
        MNE_COMPARE(data(0, t), -5.0); // Preserves sign
        MNE_COMPARE(data(1, t), 4.0);
        MNE_COMPARE(data(2, t), -4.0);
    }
}

void TestToolInverseComputation::testCollapseMaxNegative()
{
    MatrixXd data(1, 3);
    data << -10, -3, -7;
    collapseData(data, COLLAPSE_MAX);
    MNE_COMPARE(data(0, 0), -10.0); // Max absolute, preserving sign
}

void TestToolInverseComputation::testCollapseL1()
{
    MatrixXd data(2, 4);
    data << 1, -1, 3, -3, // |1|+|1|+|3|+|3| = 8, /4 = 2
        2, 2, 2, 2;       // |2|+|2|+|2|+|2| = 8, /4 = 2

    collapseData(data, COLLAPSE_L1);

    for (int t = 0; t < 4; t++) {
        MNE_VERIFY(std::abs(data(0, t) - 2.0) < 1e-10);
        MNE_VERIFY(std::abs(data(1, t) - 2.0) < 1e-10);
    }
}

void TestToolInverseComputation::testCollapseL2()
{
    MatrixXd data(1, 2);
    data << 3.0, 4.0;
    // RMS = sqrt((9 + 16) / 2) = sqrt(12.5)
    double expected = std::sqrt(12.5);

    collapseData(data, COLLAPSE_L2);

    MNE_VERIFY(std::abs(data(0, 0) - expected) < 1e-10);
}

void TestToolInverseComputation::testCollapseSingleTime()
{
    // Single time point → collapse is no-op
    MatrixXd data(3, 1);
    data << 5, 10, 15;

    // Keep the reference values as plain scalars. Copy constructing another
    // MatrixXd from a comma initialized one makes GCC lose track of the
    // initialization and report a false -Wmaybe-uninitialized inside Eigen.
    const double dExpected0 = data(0, 0);
    const double dExpected1 = data(1, 0);
    const double dExpected2 = data(2, 0);

    collapseData(data, COLLAPSE_MAX);

    MNE_COMPARE(data(0, 0), dExpected0);
    MNE_COMPARE(data(1, 0), dExpected1);
    MNE_COMPARE(data(2, 0), dExpected2);
}

void TestToolInverseComputation::testCollapseReplication()
{
    // After collapse, all columns should contain the same values
    MatrixXd data = MatrixXd::Random(5, 10);
    collapseData(data, COLLAPSE_L1);

    for (int t = 1; t < 10; t++) {
        for (int s = 0; s < 5; s++) {
            MNE_COMPARE(data(s, t), data(s, 0));
        }
    }
}

//=============================================================================================================
// scaleData tests
//=============================================================================================================

void TestToolInverseComputation::testScaleDataScaleTo()
{
    MatrixXd data(2, 3);
    data << 1, 2, 3,
        4, 5, 6;
    // Max abs = 6, scale to 100 → factor = 100/6

    scaleData(data, 100.0, 0.0, false);

    double maxVal = data.cwiseAbs().maxCoeff();
    MNE_VERIFY(std::abs(maxVal - 100.0) < 1e-6);
}

void TestToolInverseComputation::testScaleDataScaleBy()
{
    MatrixXd data(1, 3);
    data << 10, 20, 30;

    scaleData(data, 0.0, 2.0, false);

    MNE_COMPARE(data(0, 0), 20.0);
    MNE_COMPARE(data(0, 1), 40.0);
    MNE_COMPARE(data(0, 2), 60.0);
}

void TestToolInverseComputation::testScaleDataSiCurrents()
{
    MatrixXd data(1, 2);
    data << 1e-9, 2e-9;

    // See testCollapseSingleTime: hold the reference values as scalars to
    // avoid a GCC false positive on the Eigen copy constructor.
    const double dExpected0 = data(0, 0);
    const double dExpected1 = data(0, 1);

    scaleData(data, 100.0, 2.0, true); // siCurrents → no change

    MNE_COMPARE(data(0, 0), dExpected0);
    MNE_COMPARE(data(0, 1), dExpected1);
}

void TestToolInverseComputation::testScaleDataZeroMax()
{
    // If all zeros → scaleTo does nothing (avoids division by zero)
    MatrixXd data = MatrixXd::Zero(2, 3);
    scaleData(data, 50.0, 0.0, false);
    MNE_VERIFY(data.isZero());
}

//=============================================================================================================
// isRawFile tests
//=============================================================================================================

void TestToolInverseComputation::testIsRawFileWithRawData()
{
    std::string rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(rawPath)))
        MNE_SKIP("Raw test data not available");

    MNE_VERIFY(isRawFile(rawPath));
}

void TestToolInverseComputation::testIsRawFileWithEvokedData()
{
    std::string avePath = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(avePath)))
        MNE_SKIP("Evoked test data not available");

    MNE_VERIFY(!isRawFile(avePath));
}

void TestToolInverseComputation::testIsRawFileNonexistent()
{
    MNE_VERIFY(!isRawFile("/nonexistent/path.fif"));
}

//=============================================================================================================
// sanitizeForFilename tests
//=============================================================================================================

void TestToolInverseComputation::testSanitizeNormal()
{
    MNE_COMPARE(sanitizeForFilename("hello_world"), std::string("hello_world"));
}

void TestToolInverseComputation::testSanitizeSpecialChars()
{
    const std::string result = sanitizeForFilename("My File (v2.1)!");
    MNE_VERIFY(!result.contains(' '));
    MNE_VERIFY(!result.contains('('));
    MNE_VERIFY(!result.contains(')'));
    MNE_VERIFY(!result.contains('!'));
}

void TestToolInverseComputation::testSanitizeSpaces()
{
    const std::string result = sanitizeForFilename("hello  world");
    MNE_COMPARE(result, std::string("hello_world"));
}

void TestToolInverseComputation::testSanitizeEmpty()
{
    MNE_COMPARE(sanitizeForFilename(""), std::string("unknown"));
    MNE_COMPARE(sanitizeForFilename("!!!"), std::string("unknown"));
}

//=============================================================================================================
// composeOutName tests
//=============================================================================================================

void TestToolInverseComputation::testComposeOutNameRaw()
{
    const std::string result = composeOutName("/data/lh.V1.label", "dSPM", true);
    MNE_VERIFY(result.ends_with("_raw.fif"));
    MNE_VERIFY(result.contains("dSPM"));
}

void TestToolInverseComputation::testComposeOutNameStc()
{
    const std::string result = composeOutName("/data/lh.V1.label", "MNE", false);
    MNE_VERIFY(result.ends_with("-stc.fif"));
    MNE_VERIFY(result.contains("MNE"));
}

void TestToolInverseComputation::testComposeOutNameWithTag()
{
    const std::string result = composeOutName("/path/to/my.label", "tag", false);
    MNE_VERIFY(result.contains("-tag"));
}

void TestToolInverseComputation::testComposeOutNameNoTag()
{
    const std::string result = composeOutName("/path/to/my.label", "", false);
    MNE_VERIFY(!result.contains("--"));
    MNE_VERIFY(result.ends_with("-stc.fif"));
}

//=============================================================================================================
// labelHemisphere tests
//=============================================================================================================

void TestToolInverseComputation::testLabelHemisphereLeft()
{
    MNE_COMPARE(labelHemisphere("/path/to/lh.V1.label"), 0);
    MNE_COMPARE(labelHemisphere("label-lh.label"), 0);
}

void TestToolInverseComputation::testLabelHemisphereRight()
{
    MNE_COMPARE(labelHemisphere("/path/to/rh.V1.label"), 1);
    MNE_COMPARE(labelHemisphere("label-rh.label"), 1);
}

void TestToolInverseComputation::testLabelHemisphereUnknown()
{
    MNE_COMPARE(labelHemisphere("/path/to/unknown.label"), -1);
    MNE_COMPARE(labelHemisphere("no_hemisphere.txt"), -1);
}

void TestToolInverseComputation::testLabelHemispherePrefix()
{
    MNE_COMPARE(labelHemisphere("lh.aparc.label"), 0);
    MNE_COMPARE(labelHemisphere("rh.aparc.label"), 1);
}

//=============================================================================================================
// findLabelsInDir tests
//=============================================================================================================

void TestToolInverseComputation::testFindLabelsInDirEmpty()
{
    std::string emptyDir = mne::utf8_from_path(m_tempDir.file_path("empty_labels"));
    std::filesystem::create_directories(mne::path_from_utf8(emptyDir));
    const StringList labels = findLabelsInDir(emptyDir);
    MNE_COMPARE(labels.size(), std::size_t(0));
}

void TestToolInverseComputation::testFindLabelsInDirSorted()
{
    std::string labelDir = mne::utf8_from_path(m_tempDir.file_path("test_labels"));
    std::filesystem::create_directories(mne::path_from_utf8(labelDir));

    // Create label files out of order
    static_cast<void>(mne::test::write_file(labelDir + "/rh.V1.label", ""));
    static_cast<void>(mne::test::write_file(labelDir + "/lh.V1.label", ""));
    static_cast<void>(mne::test::write_file(labelDir + "/lh.MT.label", ""));
    static_cast<void>(mne::test::write_file(labelDir + "/not_a_label.txt", ""));

    const StringList labels = findLabelsInDir(labelDir);
    MNE_COMPARE(labels.size(), std::size_t(3)); // Only .label files
    // Should be sorted
    MNE_VERIFY(labels[0] < labels[1]);
    MNE_VERIFY(labels[1] < labels[2]);
}

void TestToolInverseComputation::testFindLabelsInDirRealData()
{
    std::string labelDir = m_sResourcePath + "subjects/sample/label/";
    if (!std::filesystem::is_directory(mne::path_from_utf8(labelDir)))
        MNE_SKIP("Label test data not available");

    const StringList labels = findLabelsInDir(labelDir);
    MNE_VERIFY(labels.size() >= 1); // At least lh.V1.label
}

//=============================================================================================================
// readWFile / readStcFile tests
//=============================================================================================================

void TestToolInverseComputation::testReadWFileSynthetic()
{
    // Create a synthetic W file (big-endian format)
    std::string wPath = mne::utf8_from_path(m_tempDir.file_path("test.w"));
    std::unique_ptr<mne::FileByteStream> file = mne::FileByteStream::open(mne::path_from_utf8(wPath), mne::FileByteStream::Mode::Write);
    MNE_VERIFY(file != nullptr);
    // Big-endian; w files store 4-byte floats, as MNE-Python's _read_w reads them
    const auto put = [&file](auto value) {
        file->write_big_endian(value);
    };

    std::uint16_t header = 0;
    put(header);

    // Number of vertices (3 bytes)
    std::int32_t nvert = 3;
    put((std::uint8_t)((nvert >> 16) & 0xFF));
    put((std::uint8_t)((nvert >> 8) & 0xFF));
    put((std::uint8_t)(nvert & 0xFF));

    // Vertex 0
    put((std::uint8_t)0);
    put((std::uint8_t)0);
    put((std::uint8_t)0);
    float val0 = 1.5f;
    put(val0);

    // Vertex 100
    put((std::uint8_t)0);
    put((std::uint8_t)0);
    put((std::uint8_t)100);
    float val1 = 2.5f;
    put(val1);

    // Vertex 500
    put((std::uint8_t)0);
    put((std::uint8_t)1);
    put((std::uint8_t)244); // 500 = 1*256 + 244
    float val2 = 3.5f;
    put(val2);

    file->close();

    VectorXd data;
    VectorXi vertices;
    MNE_VERIFY(readWFile(wPath, data, vertices));
    MNE_COMPARE(data.size(), (Eigen::Index)3);
    MNE_COMPARE(vertices.size(), (Eigen::Index)3);
    MNE_COMPARE(vertices(0), 0);
    MNE_COMPARE(vertices(1), 100);
    MNE_COMPARE(vertices(2), 500);
    MNE_VERIFY(std::abs(data(0) - 1.5) < 0.01);
    MNE_VERIFY(std::abs(data(1) - 2.5) < 0.01);
    MNE_VERIFY(std::abs(data(2) - 3.5) < 0.01);
}

void TestToolInverseComputation::testReadStcFileSynthetic()
{
    std::string stcPath = mne::utf8_from_path(m_tempDir.file_path("test.stc"));
    MatrixXd inputData(2, 3);
    inputData << 1.0, 3.0, 5.0,
        2.0, 4.0, 6.0;
    VectorXi inputVertices(2);
    inputVertices << 10, 20;
    SourceEstimate input(inputData, make_indices<VertexIndex>(inputVertices), 0.0f, 0.001f);
    MNE_VERIFY(input.write(stcPath));

    MatrixXd data;
    VectorXi vertices;
    float tminOut = 0.0f;
    float tstepOut = 0.0f;
    MNE_VERIFY(readStcFile(stcPath, data, vertices, tminOut, tstepOut));
    MNE_COMPARE(vertices.size(), (Eigen::Index)2);
    MNE_COMPARE(vertices(0), 10);
    MNE_COMPARE(vertices(1), 20);
    MNE_VERIFY(std::abs(tminOut) < 1e-6);
    MNE_VERIFY(std::abs(tstepOut - 0.001f) < 1e-6f);
    MNE_COMPARE(data.rows(), (Eigen::Index)2);
    MNE_COMPARE(data.cols(), (Eigen::Index)3);
    MNE_VERIFY(std::abs(data(0, 0) - 1.0) < 0.01);
    MNE_VERIFY(std::abs(data(1, 2) - 6.0) < 0.01);
}

void TestToolInverseComputation::testReadWFileEmpty()
{
    VectorXd data;
    VectorXi vertices;
    MNE_VERIFY(!readWFile("/nonexistent/file.w", data, vertices));
}

//=============================================================================================================

void TestToolInverseComputation::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestToolInverseComputation, MNE_TEST(testCollapseMax), MNE_TEST(testCollapseMaxNegative), MNE_TEST(testCollapseL1), MNE_TEST(testCollapseL2), MNE_TEST(testCollapseSingleTime), MNE_TEST(testCollapseReplication), MNE_TEST(testScaleDataScaleTo), MNE_TEST(testScaleDataScaleBy), MNE_TEST(testScaleDataSiCurrents), MNE_TEST(testScaleDataZeroMax), MNE_TEST(testIsRawFileWithRawData), MNE_TEST(testIsRawFileWithEvokedData), MNE_TEST(testIsRawFileNonexistent), MNE_TEST(testSanitizeNormal), MNE_TEST(testSanitizeSpecialChars), MNE_TEST(testSanitizeSpaces), MNE_TEST(testSanitizeEmpty), MNE_TEST(testComposeOutNameRaw), MNE_TEST(testComposeOutNameStc), MNE_TEST(testComposeOutNameWithTag), MNE_TEST(testComposeOutNameNoTag), MNE_TEST(testLabelHemisphereLeft), MNE_TEST(testLabelHemisphereRight), MNE_TEST(testLabelHemisphereUnknown), MNE_TEST(testLabelHemispherePrefix), MNE_TEST(testFindLabelsInDirEmpty), MNE_TEST(testFindLabelsInDirSorted), MNE_TEST(testFindLabelsInDirRealData), MNE_TEST(testReadWFileSynthetic), MNE_TEST(testReadStcFileSynthetic), MNE_TEST(testReadWFileEmpty))
