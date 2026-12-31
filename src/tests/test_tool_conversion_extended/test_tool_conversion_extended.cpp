//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_conversion_extended.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Tests for extended conversion tools (ctf_dig2fiff, tufts2fiff, ctf2fiff, kit2fiff and others).
 *
 *           The tool tests run the built binaries on the synthetic fixtures of data/ (make_conversion_fixtures.py)
 *           and compare the output with data/conversion_oracle.json, whose expected values were generated with
 *           MNE-Python 1.13.2: what mne.io.read_raw_ctf, mne.coreg.fit_matched_points,
 *           mne.transforms.get_ras_to_neuromag_trans and mne.Covariance give for the same inputs.
 *           testOutputsAreTheFilesMnePythonRead checks that the tools still write the files MNE-Python read back
 *           and found that oracle in (make_readback_oracle.py, readback_oracle.json); no Python runs in the test.
 */

//=============================================================================================================
// Include tool sources
//=============================================================================================================

// --- mne_ctf_dig2fiff ---
#define main _ctf_dig_main_unused
#include "../../tools/conversion/mne_ctf_dig2fiff/main.cpp"
#undef main

// --- mne_tufts2fiff ---
#define main _tufts_main_unused
#include "../../tools/conversion/mne_tufts2fiff/main.cpp"
#undef main

// --- mne_ctf2fiff ---
#define main _ctf2fiff_main_unused
#include "../../tools/conversion/mne_ctf2fiff/main.cpp"
#undef main

// --- mne_kit2fiff ---
#define main _kit2fiff_main_unused
#include "../../tools/conversion/mne_kit2fiff/main.cpp"
#undef main

// --- mne_make_cor_set ---
#define main _make_cor_set_main_unused
#include "../../tools/conversion/mne_make_cor_set/main.cpp"
#undef main

// --- mne_convert_lspcov ---
#define main _convert_lspcov_main_unused
#include "../../tools/conversion/mne_convert_lspcov/main.cpp"
#undef main

// --- mne_convert_ctf_markers ---
#define main _convert_ctf_markers_main_unused
#include "../../tools/conversion/mne_convert_ctf_markers/main.cpp"
#undef main

#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_dig_io.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/fiff/fiff_cov_io.h>

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/base/json.h>
#include "../common/test_files.h"
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/byte_stream.h>
#include <mne/base/process.h>
#include <mne/base/sha256.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>
#include <format>
#include <filesystem>
#include <optional>
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <tuple>
#include <string_view>

//=============================================================================================================

class TestToolConversionExtended
{
public:
    void initTestCase();

    // --- CTF digitizer tests ---
    void testReadCtfDigBasic();
    void testReadCtfDigFiducials();
    void testReadCtfDigCoordConversion();
    void testComputeHeadTransformIdentity();
    void testComputeHeadTransformOrthogonal();
    void testComputeHeadTransformRotated();

    // --- Tufts converter tests ---
    void testReadElpFileBasic();
    void testReadElpFileCoordinates();
    void testReadCalibrationBasic();
    void testReadCalibrationValues();

    // --- Additional converter tests ---
    void testCtfChannelMappingAndData();
    void testKitHeaderLayoutTransformAndData();
    void testWriteCorDescription();
    void testReadMghFloatAndMgz();
    void testParseLspMatrix();
    void testParseCtfMarkers();

    // --- Tool runs against the MNE-Python oracle ---
    void testCtf2FiffMatchesReadRawCtf();
    void testCtf2FiffErrors();
    void testConvertCtfMarkersMatchesReadRawCtf();
    void testConvertCtfMarkersSfreqAndErrors();
    void testKit2FiffMatchesOracle();
    void testKit2FiffOptionsAndErrors();
    void testTufts2FiffMatchesOracle();
    void testTufts2FiffDefaultsAndErrors();
    void testMatExportErrors();
    void testCtfDig2FiffMatchesNeuromagHeadFrame();
    void testCtfDig2FiffErrors();
    void testMakeCorSetFromMgh();
    void testMakeCorSetFromCorDirectory();
    void testMakeCorSetErrors();
    void testConvertLspcovMatchesMneCovariance();
    void testConvertLspcovErrors();
    void testOutputsAreTheFilesMnePythonRead();

    void cleanupTestCase();

private:
    /** Runs the tool @p name of the build with @p args; returns its exit code, -1 if it did not finish. */
    int runTool(const std::string& name, const mne::StringList& args, std::string* output = nullptr) const;
    /** @return The fixture @p name of data/. */
    static std::string dataPath(const std::string& name);
    /** @return The path of @p name in the temporary directory. */
    std::string outPath(const std::string& name) const;

    std::string m_sResourcePath;
    std::string m_binDir;
    mne::JSONObject m_oracle;
    mne::TemporaryDirectory m_tempDir;
};

//=============================================================================================================

void TestToolConversionExtended::initTestCase()
{
    std::string binDir = mne::utf8_from_path(mne::executable_dir());
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
    m_binDir = binDir + "/../bin";
    MNE_VERIFY(m_tempDir.is_valid());

    const std::optional<std::string> oracle = mne::test::read_file(dataPath("conversion_oracle.json"));
    MNE_VERIFY(oracle.has_value());
    m_oracle = mne::JSONDocument::from_json(*oracle).object();
    MNE_VERIFY(!m_oracle.empty());
}

//=============================================================================================================
// Additional converter tests
//=============================================================================================================

void TestToolConversionExtended::testCtfChannelMappingAndData()
{
    CtfSensorInfo sensor{};
    std::strncpy(sensor.name, "MLC11", CTF_SENSOR_NAME_SIZE - 1); // as qstrncpy(): the last byte stays '\0'
    sensor.sensorType = CTF_SEN_TYPE_MEG;
    sensor.nCoils = 2;
    sensor.coils[0] = {1.0, 2.0, 3.0, 0.0, 0.0, 1.0, 0.01};
    sensor.properGain = 2.0;
    sensor.qGain = 5.0;
    sensor.ioGain = 10.0;

    ChannelInfo channel;
    mapCtfToFiff(sensor, channel);
    MNE_COMPARE(channel.ch_name, std::string("MLC11"));
    MNE_COMPARE(channel.kind, FIFFV_MEG_CH);
    MNE_COMPARE(channel.chpos.coil_type, FIFFV_COIL_CTF_GRAD);
    MNE_COMPARE(channel.chpos.r0, Vector3f(1.0f, 2.0f, 3.0f));

    const std::string meg4Path = mne::utf8_from_path(m_tempDir.file_path("synthetic.meg4"));
    mne::test::BinaryFileWriter meg4(meg4Path, std::endian::big);
    MNE_VERIFY(meg4.is_open());
    meg4.write_raw(std::string_view("MEG41CP", 8));
    meg4 << std::int32_t(100) << std::int32_t(-200);
    meg4.close();

    CtfDatasetInfo info;
    info.meg4Path = meg4Path;
    info.nChannels = 1;
    info.nSamples = 2;
    info.nTrials = 1;
    info.sensors.push_back(sensor);
    MatrixXd data;
    MNE_VERIFY(readMeg4Data(info, data));
    MNE_COMPARE(data.rows(), 1);
    MNE_COMPARE(data.cols(), 2);
    // Calibrated with 1 / (properGain * qGain) as MNE-C and MNE-Python; the I/O gain is not applied
    MNE_COMPARE(data(0, 0), 10.0);
    MNE_COMPARE(data(0, 1), -20.0);

    MNE_VERIFY(std::filesystem::remove(mne::path_from_utf8(meg4Path)));
    MNE_VERIFY(!readMeg4Data(info, data));
}

void TestToolConversionExtended::testKitHeaderLayoutTransformAndData()
{
    const std::string sqdPath = mne::utf8_from_path(m_tempDir.file_path("synthetic.sqd"));
    // Little-endian numbers at their offsets in a file of KIT_HEADER_SIZE + 12 bytes
    std::string sqd(KIT_HEADER_SIZE + 12, '\0');
    const auto put = [&sqd](std::size_t offset, auto value) {
        auto bytes = std::bit_cast<std::array<char, sizeof(value)>>(value);
        if constexpr (std::endian::native == std::endian::big) {
            std::ranges::reverse(bytes);
        }
        sqd.replace(offset, bytes.size(), bytes.data(), bytes.size());
    };
    put(KIT_SYSTEM_ID_OFFSET, std::int32_t(1234));
    put(KIT_NCHAN_OFFSET, std::int32_t(2));
    put(KIT_SFREQ_OFFSET, 1000.0);
    put(KIT_NSAMP_OFFSET, std::int32_t(3));
    put(KIT_DATA_OFFSET_OFFSET, std::int32_t(KIT_HEADER_SIZE));
    for (std::int16_t k = 1; k <= 6; ++k) {
        put(KIT_HEADER_SIZE + 2 * static_cast<std::size_t>(k - 1), k);
    }
    MNE_VERIFY(mne::test::write_file(sqdPath, sqd));

    KitDatasetInfo info;
    MNE_VERIFY(parseSqdHeader(sqdPath, info));
    MNE_COMPARE(info.systemId, 1234);
    MNE_COMPARE(info.nChannels, 2);
    MNE_COMPARE(info.nSamples, 3);
    MNE_COMPARE(info.sfreq, 1000.0);

    const std::string sensorPath = mne::utf8_from_path(m_tempDir.file_path("synthetic.sns"));
    MNE_VERIFY(mne::test::write_file(sensorPath, "# index x y z ox oy oz\n1 10 20 30 0 0 1\n2 -10 0 40 0 1 0\n"));
    MNE_VERIFY(readSensorLayout(sensorPath, info));
    MNE_COMPARE(info.sensors[0].coil.position, Vector3d(0.01, 0.02, 0.03));

    const std::string hpiPath = mne::utf8_from_path(m_tempDir.file_path("synthetic.hpi"));
    MNE_VERIFY(mne::test::write_file(hpiPath, "0 0 0 10 20 30\n10 0 0 20 20 30\n0 10 0 10 30 30\n"));
    mne::Transform transform;
    MNE_VERIFY(computeDevHeadTransform(hpiPath, transform));
    MNE_COMPARE(transform.from, FIFFV_COORD_DEVICE);
    MNE_COMPARE(transform.to, FIFFV_COORD_HEAD);
    MNE_VERIFY((transform.trans.block<3, 1>(0, 3) - Vector3f(0.01f, 0.02f, 0.03f)).norm() < 1e-6f);

    info.sensors[0].gain = 2.0;
    info.sensors[1].gain = 0.5;
    MatrixXd data;
    MNE_VERIFY(readSqdData(sqdPath, info, data));
    MNE_COMPARE(data(0, 0), 2.0);
    MNE_COMPARE(data(1, 0), 1.0);
    MNE_COMPARE(data(0, 2), 10.0);
    MNE_COMPARE(data(1, 2), 3.0);
}

namespace
{

/** The arguments of @p a followed by those of @p b, as QStringList::operator+(). */
mne::StringList operator+(mne::StringList a, const mne::StringList& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

// A 2 x 2 x 1 mgh volume of 4-byte big-endian floats
std::vector<std::byte> floatMgh(const std::vector<float>& voxels)
{
    std::vector<std::byte> bytes(284 + 4 * voxels.size());
    std::size_t pos = 0;
    const auto put = [&bytes, &pos](auto value) {
        value = mne::to_big_endian(value);
        std::memcpy(bytes.data() + pos, &value, sizeof(value));
        pos += sizeof(value);
    };
    for (const std::int32_t field : {1, 2, 2, 1, 1, 3}) // version, width, height, depth, frames, MRI_FLOAT
        put(field);
    pos = 284;
    for (const float voxel : voxels)
        put(voxel);
    return bytes;
}

// The bytes as a gzip member with one stored (uncompressed) deflate block
std::vector<std::byte> gzipStored(const std::vector<std::byte>& data)
{
    std::uint32_t crc = 0xffffffffu;
    for (const std::byte b : data) {
        crc ^= static_cast<std::uint32_t>(b);
        for (int bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    crc = ~crc;
    const auto size = static_cast<std::uint16_t>(data.size());
    std::vector<std::byte> gz = {std::byte{0x1f}, std::byte{0x8b}, std::byte{8}, std::byte{0}, std::byte{0},
                                 std::byte{0}, std::byte{0}, std::byte{0}, std::byte{0}, std::byte{255},
                                 std::byte{1},
                                 std::byte(size & 0xff), std::byte(size >> 8),
                                 std::byte(~size & 0xff), std::byte((~size >> 8) & 0xff)};
    gz.insert(gz.end(), data.begin(), data.end());
    for (const std::uint32_t word : {crc, static_cast<std::uint32_t>(data.size())})
        for (int shift = 0; shift < 32; shift += 8)
            gz.push_back(std::byte((word >> shift) & 0xff));
    return gz;
}

} // namespace

//=============================================================================================================

void TestToolConversionExtended::testReadMghFloatAndMgz()
{
    const std::vector<std::byte> mgh = floatMgh({0.0f, 100.0f, 254.0f, 400.0f});
    const std::string mghPath = mne::utf8_from_path(m_tempDir.file_path("float.mgh"));
    const std::string mgzPath = mne::utf8_from_path(m_tempDir.file_path("float.mgz"));
    MNE_VERIFY(mne::write_file_bytes(mghPath, mgh).has_value());
    MNE_VERIFY(mne::write_file_bytes(mgzPath, gzipStored(mgh)).has_value());

    const std::vector<unsigned char> expected = {0, 100, 254, 255};
    for (const std::string& path : {mghPath, mgzPath}) {
        std::vector<std::vector<unsigned char>> slices;
        int width = 0, height = 0, nslice = 0;
        MNE_VERIFY2(readMghVolume(path, slices, width, height, nslice), path);
        MNE_COMPARE(width, 2);
        MNE_COMPARE(height, 2);
        MNE_COMPARE(nslice, 1);
        MNE_VERIFY(slices.size() == 1 && slices[0] == expected);
    }
}

//=============================================================================================================

void TestToolConversionExtended::testWriteCorDescription()
{
    const std::vector<std::vector<unsigned char>> slices = {{0, 1, 2, 3}};
    const std::string outputPath = mne::utf8_from_path(m_tempDir.file_path("cor-description.fif"));
    MNE_VERIFY(writeMriDescription(outputPath, slices, 2, 2, 1));
    MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(outputPath))) > 0);
}

void TestToolConversionExtended::testParseLspMatrix()
{
    std::istringstream validStream("; covariance\n((1 2) (2 4))\n");
    MatrixXd matrix;
    MNE_VERIFY(parseLspMatrix(validStream, matrix));
    MNE_COMPARE(matrix.rows(), 2);
    MNE_COMPARE(matrix.cols(), 2);
    MNE_COMPARE(matrix(0, 1), 2.0);
    MNE_COMPARE(matrix(1, 1), 4.0);

    std::istringstream invalidStream("((1 2 3) (4 5))\n");
    MNE_VERIFY(!parseLspMatrix(invalidStream, matrix));
    std::istringstream incomplete("((1 2) (2 4)");
    MNE_VERIFY(!parseLspMatrix(incomplete, matrix));
    std::istringstream nonfinite("((nan))");
    MNE_VERIFY(!parseLspMatrix(nonfinite, matrix));
}

void TestToolConversionExtended::testParseCtfMarkers()
{
    const std::string markerPath = mne::utf8_from_path(m_tempDir.file_path("MarkerFile.mrk"));
    MNE_VERIFY(mne::test::write_file(markerPath,
                                     "MARKER CLASSIFICATION\nNAME: auditory\nCLASSID: 7\nNUMBER OF MARKERS: 2\n"
                                     "LIST OF MARKERS:\nTRIAL NUMBER TIME\n12 0.1\n34 0.2\n"
                                     "MARKER CLASSIFICATION\nNAME: visual\nCLASSID: 9\nNUMBER OF MARKERS: 1\n"
                                     "LIST OF MARKERS:\nTRIAL NUMBER TIME\n56 0.3\n"));

    const std::vector<CtfMarker> markers = parseCtfMarkers(markerPath);
    MNE_COMPARE(std::ssize(markers), 2);
    MNE_COMPARE(markers[0].name, std::string("auditory"));
    MNE_COMPARE(markers[0].eventId, 7);
    MNE_COMPARE(std::ssize(markers[0].samples), 2);
    MNE_COMPARE(markers[0].samples[1].trial, 34);
    MNE_COMPARE(markers[0].samples[1].time, 0.2);
    MNE_COMPARE(std::ssize(markers[1].samples), 1);
    MNE_COMPARE(markers[1].samples[0].trial, 56);
    MNE_COMPARE(markers[1].samples[0].time, 0.3);
}

//=============================================================================================================
// CTF digitizer tests
//=============================================================================================================

void TestToolConversionExtended::testReadCtfDigBasic()
{
    // Create a CTF digitizer text file (coordinates in cm)
    std::string digPath = mne::utf8_from_path(m_tempDir.file_path("test.pos"));
    std::ofstream out(mne::path_from_utf8(digPath));
    MNE_VERIFY(out.is_open());
    // Nasion, LPA, RPA (first 3 points are fiducials)
    out << "0.0 8.0 0.0\n"  // Nasion (cm)
        << "-7.0 0.0 0.0\n" // LPA
        << "7.0 0.0 0.0\n"  // RPA
        << "0.0 5.0 5.0\n"  // Extra point
        << "1.0 2.0 3.0\n"; // Extra point
    out.close();

    std::vector<CtfDigPoint> points = readCtfDig(digPath, true);
    MNE_COMPARE(std::ssize(points), 5);
    // First 3 should be fiducials
    MNE_COMPARE(points[0].kind, FIFFV_POINT_CARDINAL);
    MNE_COMPARE(points[1].kind, FIFFV_POINT_CARDINAL);
    MNE_COMPARE(points[2].kind, FIFFV_POINT_CARDINAL);
    // Remaining are extra
    MNE_COMPARE(points[3].kind, FIFFV_POINT_EXTRA);
}

void TestToolConversionExtended::testReadCtfDigFiducials()
{
    std::string digPath = mne::utf8_from_path(m_tempDir.file_path("fids.pos"));
    std::ofstream out(mne::path_from_utf8(digPath));
    MNE_VERIFY(out.is_open());
    out << "0.0 10.0 0.0\n"
        << "-8.0 0.0 0.0\n"
        << "8.0 0.0 0.0\n";
    out.close();

    // The fiducials get their FIFF identifiers with and without --numfids
    for (const bool numFids : {true, false}) {
        std::vector<CtfDigPoint> points = readCtfDig(digPath, numFids);
        MNE_COMPARE(std::ssize(points), 3);
        MNE_COMPARE(points[0].ident, FIFFV_POINT_NASION);
        MNE_COMPARE(points[1].ident, FIFFV_POINT_LPA);
        MNE_COMPARE(points[2].ident, FIFFV_POINT_RPA);
    }
}

void TestToolConversionExtended::testReadCtfDigCoordConversion()
{
    // CTF coordinates in cm, internal storage in meters
    std::string digPath = mne::utf8_from_path(m_tempDir.file_path("cm2m.pos"));
    std::ofstream out(mne::path_from_utf8(digPath));
    MNE_VERIFY(out.is_open());
    out << "10.0 20.0 30.0\n"
        << "-5.0 0.0 0.0\n"
        << "5.0 0.0 0.0\n";
    out.close();

    std::vector<CtfDigPoint> points = readCtfDig(digPath, true);
    MNE_VERIFY(!points.empty());
    // 10 cm = 0.10 m
    MNE_VERIFY(std::abs(points[0].r[0] - 0.10f) < 1e-4f);
    MNE_VERIFY(std::abs(points[0].r[1] - 0.20f) < 1e-4f);
    MNE_VERIFY(std::abs(points[0].r[2] - 0.30f) < 1e-4f);
}

void TestToolConversionExtended::testComputeHeadTransformIdentity()
{
    // Nasion on +Y, LPA on -X, RPA on +X → should give identity-like transform
    CtfDigPoint nasion, lpa, rpa;
    nasion.r[0] = 0.0f;
    nasion.r[1] = 0.1f;
    nasion.r[2] = 0.0f;
    lpa.r[0] = -0.08f;
    lpa.r[1] = 0.0f;
    lpa.r[2] = 0.0f;
    rpa.r[0] = 0.08f;
    rpa.r[1] = 0.0f;
    rpa.r[2] = 0.0f;

    Matrix4f trans;
    MNE_VERIFY(computeHeadTransform(nasion, lpa, rpa, trans));

    // Transform should be close to identity for aligned fiducials
    // The origin should be between LPA and RPA
    MNE_VERIFY(trans.determinant() > 0.0f); // Right-handed

    // Apply to nasion → should be on +X axis in head coordinates
    Vector4f nasHead = trans * Vector4f(nasion.r[0], nasion.r[1], nasion.r[2], 1.0f);
    // Nasion should be positive on some axis
    MNE_VERIFY(nasHead.head<3>().norm() > 0.0f);
}

void TestToolConversionExtended::testComputeHeadTransformOrthogonal()
{
    // Verify the rotation component is orthogonal
    CtfDigPoint nasion, lpa, rpa;
    nasion.r[0] = 0.0f;
    nasion.r[1] = 0.09f;
    nasion.r[2] = 0.02f;
    lpa.r[0] = -0.07f;
    lpa.r[1] = -0.01f;
    lpa.r[2] = 0.0f;
    rpa.r[0] = 0.07f;
    rpa.r[1] = 0.01f;
    rpa.r[2] = 0.0f;

    Matrix4f trans;
    MNE_VERIFY(computeHeadTransform(nasion, lpa, rpa, trans));

    // Rotation component (3x3 upper-left) should be orthogonal
    Matrix3f R = trans.block<3, 3>(0, 0);
    Matrix3f RtR = R.transpose() * R;
    Matrix3f I = Matrix3f::Identity();
    MNE_VERIFY((RtR - I).norm() < 1e-4f);
}

void TestToolConversionExtended::testComputeHeadTransformRotated()
{
    // Apply a known rotation to standard fiducials and verify transform
    CtfDigPoint nasion, lpa, rpa;
    // Rotated 45° around Z
    float c = std::cos(std::numbers::pi / 4), s = std::sin(std::numbers::pi / 4);
    nasion.r[0] = -0.08f * s;
    nasion.r[1] = 0.08f * c;
    nasion.r[2] = 0.0f;
    lpa.r[0] = -0.07f * c;
    lpa.r[1] = -0.07f * s;
    lpa.r[2] = 0.0f;
    rpa.r[0] = 0.07f * c;
    rpa.r[1] = 0.07f * s;
    rpa.r[2] = 0.0f;

    Matrix4f trans;
    MNE_VERIFY(computeHeadTransform(nasion, lpa, rpa, trans));
    // Should still produce orthogonal rotation
    Matrix3f R = trans.block<3, 3>(0, 0);
    MNE_VERIFY(std::abs(R.determinant() - 1.0f) < 1e-3f);
}

//=============================================================================================================
// Tufts converter tests
//=============================================================================================================

void TestToolConversionExtended::testReadElpFileBasic()
{
    // Create an ELP file (electrode position file)
    std::string elpPath = mne::utf8_from_path(m_tempDir.file_path("test.elp"));
    std::ofstream out(mne::path_from_utf8(elpPath));
    MNE_VERIFY(out.is_open());
    out << "3\n"
        << "Fp1\t-3.0\t5.0\t8.0\n"
        << "Fp2\t3.0\t5.0\t8.0\n"
        << "Cz\t0.0\t0.0\t10.0\n";
    out.close();

    MatrixX3f positions;
    StringList names;
    MNE_VERIFY(readElpFile(elpPath, positions, names));
    MNE_COMPARE(std::ssize(names), 3);
    MNE_COMPARE(names[0], std::string("Fp1"));
    MNE_COMPARE(names[2], std::string("Cz"));
    MNE_COMPARE(positions.rows(), (Eigen::Index)3);
}

void TestToolConversionExtended::testReadElpFileCoordinates()
{
    std::string elpPath = mne::utf8_from_path(m_tempDir.file_path("coords.elp"));
    std::ofstream out(mne::path_from_utf8(elpPath));
    MNE_VERIFY(out.is_open());
    out << "1\n"
        << "TestCh\t10.5\t20.3\t30.7\n";
    out.close();

    MatrixX3f positions;
    StringList names;
    MNE_VERIFY(readElpFile(elpPath, positions, names));
    MNE_COMPARE(positions.rows(), (Eigen::Index)1);
    // readElpFile converts mm to meters (x0.001)
    MNE_VERIFY(std::abs(positions(0, 0) - 10.5f * 0.001f) < 0.001f);
    MNE_VERIFY(std::abs(positions(0, 1) - 20.3f * 0.001f) < 0.001f);
    MNE_VERIFY(std::abs(positions(0, 2) - 30.7f * 0.001f) < 0.001f);
}

void TestToolConversionExtended::testReadCalibrationBasic()
{
    std::string calPath = mne::utf8_from_path(m_tempDir.file_path("test.cal"));
    std::ofstream out(mne::path_from_utf8(calPath));
    MNE_VERIFY(out.is_open());
    out << "1.5\n"
        << "2.0\n"
        << "0.5\n";
    out.close();

    VectorXf cals;
    MNE_VERIFY(readCalibration(calPath, cals));
    MNE_COMPARE(cals.size(), (Eigen::Index)3);
    MNE_VERIFY(std::abs(cals(0) - 1.5f) < 0.01f);
    MNE_VERIFY(std::abs(cals(1) - 2.0f) < 0.01f);
    MNE_VERIFY(std::abs(cals(2) - 0.5f) < 0.01f);
}

void TestToolConversionExtended::testReadCalibrationValues()
{
    // Test with various calibration values including very small
    std::string calPath = mne::utf8_from_path(m_tempDir.file_path("precise.cal"));
    std::ofstream out(mne::path_from_utf8(calPath));
    MNE_VERIFY(out.is_open());
    out << "1e-6\n"
        << "3.14159\n";
    out.close();

    VectorXf cals;
    MNE_VERIFY(readCalibration(calPath, cals));
    MNE_COMPARE(cals.size(), (Eigen::Index)2);
    MNE_VERIFY(cals(0) > 0);
    MNE_VERIFY(std::abs(cals(1) - 3.14159f) < 0.001f);
}

//=============================================================================================================
// Tool runs against the MNE-Python oracle
//=============================================================================================================

int TestToolConversionExtended::runTool(const std::string& name, const mne::StringList& args, std::string* output) const
{
    std::string path = m_binDir + "/" + name;
#ifdef _WIN32
    path += ".exe";
#endif
    mne::ProcessOptions options;
    options.timeout = std::chrono::milliseconds(30000);
    const mne::ProcessResult process = mne::test::run_process_merged(mne::path_from_utf8(path), args, options);
    if (!process.started || process.timed_out || process.crashed)
        return -1;
    if (output)
        *output = process.std_out;
    return process.exit_code;
}

std::string TestToolConversionExtended::dataPath(const std::string& name)
{
    return std::string(TOOL_DATA_DIR "/") + name;
}

std::string TestToolConversionExtended::outPath(const std::string& name) const
{
    return mne::utf8_from_path(m_tempDir.file_path(name));
}

namespace
{

/** @return A JSON array of arrays of numbers as a matrix. */
MatrixXd jsonMatrix(const mne::JSONValue& value)
{
    const mne::JSONArray rows = value.to_array();
    const std::size_t cols = rows.empty() ? 0 : rows.first().to_array().size();
    MatrixXd matrix(rows.size(), cols);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const mne::JSONArray row = rows[i].to_array();
        for (std::size_t j = 0; j < cols; ++j)
            matrix(i, j) = row[j].to_double();
    }
    return matrix;
}

/** @return A JSON array of numbers as a vector. */
VectorXd jsonVector(const mne::JSONValue& value)
{
    const mne::JSONArray items = value.to_array();
    VectorXd vector(items.size());
    for (std::size_t i = 0; i < items.size(); ++i)
        vector(i) = items[i].to_double();
    return vector;
}

/** @return A JSON array of strings. */
StringList jsonStrings(const mne::JSONValue& value)
{
    const mne::JSONArray items = value.to_array();
    StringList strings;
    strings.reserve(static_cast<std::size_t>(items.size()));
    for (const auto& item : items)
        strings.push_back(item.to_std_string());
    return strings;
}

/** Writes @p text to @p path. */
bool writeText(const std::string& path, std::string_view text)
{
    return mne::test::write_file(path, text);
}

/** @return The calibrated data of a raw FIFF file. */
MatrixXd readRawData(const std::string& path, Info& info)
{
    Raw raw = read_raw_fif(path).value();
    info = raw.info;
    MatrixXd data, times;
    if (!raw.read_raw_segment(data, times))
        return {};
    return data;
}

/** @return Whether |a - b| <= atol + rtol * |b| element-wise. */
bool allClose(const MatrixXd& a, const MatrixXd& b, double rtol, double atol)
{
    return a.rows() == b.rows() && a.cols() == b.cols() && ((a - b).array().abs() <= atol + rtol * b.array().abs()).all();
}

/** The FIFFB_MRI block of a mne_make_cor_set output. */
struct MriSet
{
    int width = 0;
    int height = 0;
    int depth = 0;
    int encoding = -1;
    mne::Transform trans;
    std::vector<std::vector<unsigned char>> slices;
};

bool readMriSet(const std::string& path, MriSet& set)
{
    auto stream = FIFFStream::open(path);
    if (!stream)
        return false;
    const auto nodes = stream->dirtree()->dir_tree_find(FIFFB_MRI);
    if (nodes.size() != 1)
        return false;
    for (const FIFFDirEntry& entry : nodes[0]->dir) {
        const std::optional<FIFFTag> tag = stream->read_tag(entry.pos);
        if (!tag)
            return false;
        switch (entry.kind) {
            case FIFF_MRI_WIDTH:
                set.width = *tag->to_int();
                break;
            case FIFF_MRI_HEIGHT:
                set.height = *tag->to_int();
                break;
            case FIFF_MRI_DEPTH:
                set.depth = *tag->to_int();
                break;
            case FIFF_MRI_PIXEL_ENCODING:
                set.encoding = *tag->to_int();
                break;
            case FIFF_COORD_TRANS:
                set.trans = tag->to_coord_trans();
                break;
            case FIFF_MRI_PIXEL_DATA:
                set.slices.emplace_back(tag->to_byte(), tag->to_byte() + tag->size());
                break;
            default:
                break;
        }
    }
    return true;
}

/** @return Kind, type and payload of every tag of a FIFF file but the file and block identifiers, in file order. */
std::vector<std::tuple<int, int, std::vector<std::byte>>> fiffContent(const std::string& path)
{
    std::vector<std::tuple<int, int, std::vector<std::byte>>> tags;
    auto stream = FIFFStream::open(path);
    if (!stream)
        return tags;
    for (const FIFFDirEntry& entry : stream->dir()) {
        if (entry.kind == FIFF_FILE_ID || entry.kind == FIFF_BLOCK_ID || entry.kind == FIFF_PARENT_FILE_ID || entry.kind == FIFF_PARENT_BLOCK_ID || entry.kind == FIFF_DIR_POINTER)
            continue;
        const std::optional<FIFFTag> tag = stream->read_tag(entry.pos);
        if (!tag)
            return {};
        tags.emplace_back(entry.kind, entry.type, std::vector<std::byte>(tag->data(), tag->data() + tag->size()));
    }
    return tags;
}

/** @return The lines "sample 0 id" of an event text file as (sample, id) pairs. */
std::vector<std::array<int, 2>> readEventText(const std::string& path)
{
    std::vector<std::array<int, 2>> events;
    std::optional<std::string> text = mne::test::read_file(path);
    if (!text)
        return events;
    std::erase(*text, '\r'); // read as text
    const mne::StringList lines = mne::split(*text, '\n');
    events.reserve(static_cast<std::size_t>(lines.size()));
    for (const std::string& line : lines) {
        // As QByteArray::simplified() and split(' ')
        const std::vector<std::string_view> parts = mne::split_whitespace(line);
        if (parts.size() == 3)
            events.push_back({mne::to_int(parts[0]).value_or(0), mne::to_int(parts[2]).value_or(0)});
    }
    return events;
}

} // namespace

//=============================================================================================================

void TestToolConversionExtended::testCtf2FiffMatchesReadRawCtf()
{
    // synth.ds: two trials of seven channels with every sensor type, a filter, a run description and one
    // compensation record in the res4 layout; the oracle is mne.io.read_raw_ctf on the same dataset
    const mne::JSONObject ctf = m_oracle["ctf"].to_object();
    std::string log;
    MNE_COMPARE(runTool("mne_ctf2fiff", {"--ds", dataPath("synth.ds"), "--out", outPath("ctf_raw.fif")}, &log), 0);

    Info info;
    const MatrixXd data = readRawData(outPath("ctf_raw.fif"), info);
    MNE_COMPARE(static_cast<double>(info.sfreq), ctf["sfreq"].to_double());
    MNE_VERIFY(info.ch_names == jsonStrings(ctf["ch_names"]));
    const MatrixXd expected = jsonMatrix(ctf["data"]);
    MNE_COMPARE(static_cast<std::int64_t>(data.cols()), ctf["n_times"].to_integer());
    // float32 samples; the oracle is double
    MNE_VERIFY2(allClose(data, expected, 1e-6, 1e-20), log);

    const MatrixXd r0 = jsonMatrix(ctf["r0"]);
    const MatrixXd ez = jsonMatrix(ctf["ez"]);
    for (int c = 0; c < info.nchan; ++c) {
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(c)];
        MNE_COMPARE(ch.kind, ctf["kinds"].to_array()[c].to_int());
        MNE_COMPARE(ch.chpos.coil_type, ctf["coil_types"].to_array()[c].to_int());
        MNE_COMPARE(ch.unit, ctf["units"].to_array()[c].to_int());
        // The coil location stays in the CTF device frame (read_raw_ctf moves it to the Neuromag device frame)
        MNE_VERIFY((ch.chpos.r0.cast<double>() - r0.row(c).transpose()).norm() < 1e-7);
        MNE_VERIFY((ch.chpos.ez.cast<double>() - ez.row(c).transpose()).norm() < 1e-7);
    }

    // Keep just the first coil record for MLC11. MNE-Python 1.13.2 still reads it as a type-5
    // gradiometer, not as a type-0 reference magnetometer like BG1 in the same dataset.
    auto res4 = mne::test::read_file(dataPath("synth.ds/synth.res4"));
    MNE_VERIFY(res4.has_value());
    const auto names = res4->find("MLC11");
    MNE_VERIFY(names != std::string::npos);
    const auto sensor = names + info.chs.size() * CTF_SENSOR_NAME_SIZE;
    MNE_VERIFY(res4->size() >= sensor + CTF_SENSOR_RECORD_SIZE);
    MNE_COMPARE(res4->at(sensor + 41), 2); // low byte of the big-endian coil count
    res4->at(sensor + 41) = 1;
    constexpr std::size_t coilBytes = 80;
    for (const auto table : {sensor + 48, sensor + 48 + CTF_MAX_COILS * coilBytes}) {
        res4->replace(table + coilBytes, coilBytes, coilBytes, '\0'); // second device and head coils
    }
    MNE_VERIFY(mne::test::make_path(outPath("single.ds")));
    MNE_VERIFY(writeText(outPath("single.ds/single.res4"), *res4));
    MNE_VERIFY(mne::test::copy_file(dataPath("synth.ds/synth.meg4"), outPath("single.ds/single.meg4")));
    MNE_COMPARE(runTool("mne_ctf2fiff", {"--ds", outPath("single.ds"), "--out", outPath("single_raw.fif")}, &log), 0);
    Info single;
    MNE_VERIFY2(allClose(readRawData(outPath("single_raw.fif"), single), expected, 1e-6, 1e-20), log);
    MNE_VERIFY(single.chs.size() >= 3);
    MNE_COMPARE(single.chs[0].chpos.coil_type, FIFFV_COIL_CTF_GRAD);
    MNE_COMPARE(single.chs[2].chpos.coil_type, FIFFV_COIL_CTF_REF_MAG);
    MNE_COMPARE(single.chs[0], info.chs[0]);
}

void TestToolConversionExtended::testCtf2FiffErrors()
{
    MNE_COMPARE(runTool("mne_ctf2fiff", {"--out", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_ctf2fiff", {"--ds", dataPath("synth.ds")}), 1);
    MNE_COMPARE(runTool("mne_ctf2fiff", {"--ds", outPath("missing.ds"), "--out", outPath("x.fif")}), 1);

    // A dataset without res4, one without meg4 and one with a truncated res4
    MNE_VERIFY(mne::test::make_path(mne::utf8_from_path(m_tempDir.file_path("empty.ds"))) && mne::test::make_path(mne::utf8_from_path(m_tempDir.file_path("nomeg4.ds"))) &&
               mne::test::make_path(mne::utf8_from_path(m_tempDir.file_path("short.ds"))));
    MNE_VERIFY(mne::test::copy_file(dataPath("synth.ds/synth.res4"), outPath("nomeg4.ds/nomeg4.res4")));
    MNE_VERIFY(writeText(outPath("nomeg4.ds/.hidden.meg4"), "MEG41CP"));
    MNE_VERIFY(writeText(outPath("short.ds/short.res4"), "MEG42RS"));
    MNE_VERIFY(mne::test::copy_file(dataPath("synth.ds/synth.meg4"), outPath("short.ds/short.meg4")));
    std::string log;
    MNE_COMPARE(runTool("mne_ctf2fiff", {"--ds", outPath("empty.ds"), "--out", outPath("x.fif")}, &log), 1);
    MNE_VERIFY2(log.contains("No .res4 file found"), log);
    MNE_COMPARE(runTool("mne_ctf2fiff", {"--ds", outPath("nomeg4.ds"), "--out", outPath("x.fif")}, &log), 1);
    MNE_VERIFY2(log.contains("No .meg4 file found"), log);
    MNE_COMPARE(runTool("mne_ctf2fiff", {"--ds", outPath("short.ds"), "--out", outPath("x.fif")}, &log), 1);
    MNE_VERIFY2(log.contains("Invalid res4 header"), log);
    MNE_VERIFY(std::filesystem::remove(m_tempDir.file_path("short.ds/short.res4")));
    MNE_VERIFY(mne::test::copy_file(dataPath("synth.ds/synth.res4"), outPath("short.ds/short.res4")));
    std::filesystem::resize_file(m_tempDir.file_path("short.ds/short.meg4"), 32);
    MNE_COMPARE(runTool("mne_ctf2fiff", {"--ds", outPath("short.ds"), "--out", outPath("x.fif")}, &log), 1);
    MNE_VERIFY2(log.contains("Cannot read all calibrated samples"), log);
    MNE_VERIFY(!std::filesystem::exists(m_tempDir.file_path("x.fif")));

    // A file can disappear after .ds discovery. Exercise this without racing the child process.
    CtfDatasetInfo missing{};
    missing.res4Path = ctfFindFile(m_tempDir.file_path("nomeg4.ds"), ".res4");
    MNE_VERIFY(std::filesystem::remove(mne::path_from_utf8(missing.res4Path)));
    MNE_VERIFY(!parseRes4(missing));

    // An output that cannot be created
    MNE_COMPARE(runTool("mne_ctf2fiff", {"--ds", dataPath("synth.ds"), "--out", outPath("no/such/dir/x.fif")}), 1);
}

//=============================================================================================================

void TestToolConversionExtended::testConvertCtfMarkersMatchesReadRawCtf()
{
    // The events of the read_raw_ctf annotations of synth.ds: trial * samples per trial + pre-trigger + time * sfreq
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--ds", dataPath("synth.ds"), "--out", outPath("ctf-eve.txt")}), 0);
    const std::vector<std::array<int, 2>> events = readEventText(outPath("ctf-eve.txt"));
    const mne::JSONArray expected = m_oracle["ctf_markers"].to_object()["events"].to_array();
    MNE_COMPARE(static_cast<std::size_t>(events.size()), expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        MNE_COMPARE(events[static_cast<std::size_t>(i)][0], expected[i].to_array()[0].to_int());
        MNE_COMPARE(events[static_cast<std::size_t>(i)][1], expected[i].to_array()[1].to_int());
    }

    // --markers with --ds reads the same file explicitly
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--markers", dataPath("synth.ds/MarkerFile.mrk"), "--ds", dataPath("synth.ds") + "/", "--out", outPath("ctf-eve2.txt")}),
                0);
    MNE_VERIFY(readEventText(outPath("ctf-eve2.txt")) == events);
}

void TestToolConversionExtended::testConvertCtfMarkersSfreqAndErrors()
{
    // Continuous data: --sfreq alone; one malformed sample line is skipped
    const std::string continuous = outPath("continuous.mrk");
    MNE_VERIFY(writeText(continuous, "MARKER CLASSIFICATION\nNAME: blink\nCLASSID: 4\nNUMBER OF MARKERS: 3\n"
                                     "LIST OF MARKERS:\nTRIAL NUMBER TIME\n+0 +0.25\nbad line\n0 1.004\n"));
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--markers", continuous, "--sfreq", "1000", "--out", outPath("c-eve.txt")}), 0);
    const std::vector<std::array<int, 2>> events = readEventText(outPath("c-eve.txt"));
    MNE_VERIFY(events == (std::vector<std::array<int, 2>>{{250, 4}, {1004, 4}}));

    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--markers", continuous, "--sfreq", "inf", "--out", outPath("x-eve.txt")}), 1);
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--markers", continuous, "--ds", dataPath("synth.ds"), "--out", outPath("x-eve.txt")}), 1);
    MNE_VERIFY(!std::filesystem::exists(m_tempDir.file_path("x-eve.txt")));

    // Markers of a later trial need the samples per trial of --ds
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--markers", dataPath("synth.ds/MarkerFile.mrk"), "--sfreq", "600", "--out", outPath("x-eve.txt")}),
                1);
    // No sampling frequency, no markers, no input, no output, unreadable res4, unwritable output
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--markers", continuous, "--out", outPath("x-eve.txt")}), 1);
    MNE_VERIFY(writeText(outPath("none.mrk"), "NAME: empty\nCLASSID: 1\n"));
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--markers", outPath("none.mrk"), "--sfreq", "100", "--out", outPath("x-eve.txt")}), 1);
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--markers", outPath("missing.mrk"), "--sfreq", "100", "--out", outPath("x-eve.txt")}), 1);
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--out", outPath("x-eve.txt")}), 1);
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--markers", continuous}), 1);
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--ds", outPath("missing.ds"), "--out", outPath("x-eve.txt")}), 1);
    MNE_COMPARE(runTool("mne_convert_ctf_markers", {"--markers", continuous, "--sfreq", "100", "--out", outPath("no/such/dir/x-eve.txt")}),
                1);
}

//=============================================================================================================

void TestToolConversionExtended::testKit2FiffMatchesOracle()
{
    const mne::JSONObject kit = m_oracle["kit"].to_object();
    std::string log;
    MNE_COMPARE(runTool("mne_kit2fiff", {"--sqd", dataPath("synth.sqd"), "--sns", dataPath("synth.sns"), "--hpi", dataPath("synth.hpi"), "--stim", "161,-1,999", "--out", outPath("kit_raw.fif")},
                        &log),
                0);
    MNE_VERIFY2(log.contains("system=4321"), log);

    Info info;
    const MatrixXd data = readRawData(outPath("kit_raw.fif"), info);
    MNE_COMPARE(static_cast<double>(info.sfreq), kit["sfreq"].to_double());
    MNE_COMPARE(info.nchan, 162);
    MNE_COMPARE(info.ch_names.front(), std::string("MEG 001"));
    MNE_COMPARE(info.ch_names.back(), std::string("MEG 162"));
    MNE_VERIFY(allClose(data, jsonMatrix(kit["data"]), 0.0, 0.0));

    // The first 160 channels are MEG, then MISC; the layout makes 161 (1-based) MEG and --stim 161 (0-based) STIM
    MNE_COMPARE(info.chs[0].kind, FIFFV_MEG_CH);
    MNE_COMPARE(info.chs[0].chpos.coil_type, FIFFV_COIL_KIT_GRAD);
    MNE_COMPARE(info.chs[159].kind, FIFFV_MEG_CH);
    MNE_COMPARE(info.chs[160].kind, FIFFV_MEG_CH);
    MNE_COMPARE(info.chs[161].kind, FIFFV_STIM_CH);
    const mne::JSONObject sensors = kit["sensors"].to_object();
    for (auto it = sensors.begin(); it != sensors.end(); ++it) {
        const VectorXd expected = jsonVector(it->value());
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(mne::to_int(it->key()).value_or(0) - 1)];
        MNE_VERIFY((ch.chpos.r0.cast<double>() - expected.head<3>()).norm() < 1e-7);
        MNE_VERIFY((ch.chpos.ez.cast<double>() - expected.tail<3>()).norm() < 1e-7);
    }

    // The device-to-head transform of the HPI pairs is the one mne.coreg.fit_matched_points fits
    MNE_COMPARE(info.dev_head_t.from, FIFFV_COORD_DEVICE);
    MNE_COMPARE(info.dev_head_t.to, FIFFV_COORD_HEAD);
    const MatrixXd trans = info.dev_head_t.trans.cast<double>();
    MNE_VERIFY(allClose(trans, jsonMatrix(kit["dev_head_t"]), 0.0, 1e-6));
    MNE_VERIFY(allClose(info.dev_head_t.invtrans.cast<double>(), trans.inverse(), 0.0, 1e-6));
}

void TestToolConversionExtended::testKit2FiffOptionsAndErrors()
{
    // Without a layout every channel above 160 is MISC; too few HPI points or a missing HPI file keep the identity
    MNE_VERIFY(writeText(outPath("two.hpi"), "0 0 0 1 1 1\n10 0 0 11 1 1\n"));
    for (const std::string& hpi : {outPath("two.hpi"), outPath("missing.hpi")}) {
        MNE_COMPARE(runTool("mne_kit2fiff", {"--sqd", dataPath("synth.sqd"), "--hpi", hpi, "--out", outPath("kit2_raw.fif")}), 0);
        Info info;
        readRawData(outPath("kit2_raw.fif"), info);
        MNE_COMPARE(info.chs[160].kind, FIFFV_MISC_CH);
        MNE_COMPARE(info.chs[161].kind, FIFFV_MISC_CH);
        MNE_VERIFY(info.dev_head_t.trans.isIdentity());
    }

    // A header whose samples do not fit in the file (as with KIT/Ricoh files of the directory layout) is rejected
    const std::optional<std::string> sqd = mne::test::read_file(dataPath("synth.sqd"));
    MNE_VERIFY(sqd.has_value());
    MNE_VERIFY(writeText(outPath("truncated.sqd"), std::string_view(*sqd).substr(0, KIT_HEADER_SIZE + 100)));
    std::string log;
    MNE_COMPARE(runTool("mne_kit2fiff", {"--sqd", outPath("truncated.sqd"), "--out", outPath("x.fif")}, &log), 1);
    MNE_VERIFY2(log.contains("Unsupported SQD header"), log);

    MNE_COMPARE(runTool("mne_kit2fiff", {"--out", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_kit2fiff", {"--sqd", dataPath("synth.sqd")}), 1);
    MNE_COMPARE(runTool("mne_kit2fiff", {"--sqd", outPath("missing.sqd"), "--out", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_kit2fiff", {"--sqd", dataPath("synth.sqd"), "--sns", outPath("missing.sns"), "--out", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_kit2fiff", {"--sqd", dataPath("synth.sqd"), "--out", outPath("no/such/dir/x.fif")}), 1);
}

//=============================================================================================================

void TestToolConversionExtended::testTufts2FiffMatchesOracle()
{
    // 250 samples at 10 Hz: three 10 s buffers; the data read back is the A/D value times the calibration
    const mne::JSONObject tufts = m_oracle["tufts"].to_object();
    MNE_COMPARE(runTool("mne_tufts2fiff", {"--raw", dataPath("synth.tufts"), "--cal", dataPath("synth.cal"), "--elp", dataPath("synth.elp"), "--out", outPath("tufts_raw.fif")}),
                0);

    Info info;
    const MatrixXd data = readRawData(outPath("tufts_raw.fif"), info);
    MNE_COMPARE(static_cast<double>(info.sfreq), tufts["sfreq"].to_double());
    MNE_VERIFY(info.ch_names == jsonStrings(tufts["names"]));
    MNE_VERIFY(allClose(data, jsonMatrix(tufts["data"]), 1e-6, 0.0));

    const MatrixXd positions = jsonMatrix(tufts["positions"]);
    const VectorXd cals = jsonVector(tufts["cals"]);
    MNE_COMPARE(static_cast<Index>(info.dig.size()), positions.rows());
    for (int k = 0; k < positions.rows(); ++k) {
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(k)];
        MNE_COMPARE(ch.kind, FIFFV_EEG_CH);
        MNE_VERIFY(std::abs(ch.cal - cals(k)) <= 1e-6 * cals(k));
        MNE_VERIFY((ch.chpos.r0.cast<double>() - positions.row(k).transpose()).norm() < 1e-7);
        const DigPoint& dig = info.dig[static_cast<std::size_t>(k)];
        MNE_COMPARE(dig.kind, k < 3 ? FIFFV_POINT_CARDINAL : FIFFV_POINT_EEG);
        MNE_VERIFY((Vector3d(dig.r[0], dig.r[1], dig.r[2]) - positions.row(k).transpose()).norm() < 1e-7);
    }
}

void TestToolConversionExtended::testTufts2FiffDefaultsAndErrors()
{
    // Without calibration and positions: unit calibration and generated names; --sfreq overrides the header
    MNE_COMPARE(runTool("mne_tufts2fiff", {"--raw", dataPath("synth.tufts"), "--sfreq", "20", "--out", outPath("tufts2_raw.fif")}), 0);
    Info info;
    const MatrixXd data = readRawData(outPath("tufts2_raw.fif"), info);
    MNE_COMPARE(info.sfreq, 20.0f);
    MNE_COMPARE(info.ch_names.front(), std::string("EEG001"));
    const MatrixXd calibrated = jsonMatrix(m_oracle["tufts"].to_object()["data"]);
    const VectorXd cals = jsonVector(m_oracle["tufts"].to_object()["cals"]);
    MNE_VERIFY(allClose(data, cals.cwiseInverse().asDiagonal() * calibrated, 1e-6, 1e-9));

    // Out-of-range gains must not shift the valid calibrations to different channels.
    const auto gains = mne::test::read_file(dataPath("synth.cal"));
    MNE_VERIFY(gains.has_value());
    MNE_VERIFY(writeText(outPath("range.cal"), "1e50\n1e-50\n" + *gains));
    MNE_COMPARE(runTool("mne_tufts2fiff", {"--raw", dataPath("synth.tufts"), "--cal", outPath("range.cal"), "--out", outPath("range_raw.fif")}), 0);
    MNE_VERIFY(allClose(readRawData(outPath("range_raw.fif"), info), calibrated, 1e-6, 0.0));

    // A header with a zero sampling period falls back to 250 Hz
    const std::optional<std::string> header = mne::test::read_file(dataPath("synth.tufts"));
    MNE_VERIFY(header.has_value());
    std::string bytes = *header;
    bytes[8] = 0;
    bytes[9] = 0;
    MNE_VERIFY(writeText(outPath("noperiod.tufts"), bytes));
    MNE_COMPARE(runTool("mne_tufts2fiff", {"--raw", outPath("noperiod.tufts"), "--cal", outPath("missing.cal"), "--elp", outPath("missing.elp"), "--out", outPath("tufts3_raw.fif")}),
                0);
    readRawData(outPath("tufts3_raw.fif"), info);
    MNE_COMPARE(info.sfreq, 250.0f);

    MNE_COMPARE(runTool("mne_tufts2fiff", {"--out", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_tufts2fiff", {"--raw", dataPath("synth.tufts")}), 1);
    MNE_COMPARE(runTool("mne_tufts2fiff", {"--raw", outPath("missing.tufts"), "--out", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_tufts2fiff", {"--raw", dataPath("synth.tufts"), "--out", outPath("no/such/dir/x.fif")}), 1);
}

//=============================================================================================================

void TestToolConversionExtended::testMatExportErrors()
{
    const std::string raw = dataPath("mnecpp_tufts_raw.fif"); // 250 samples at 10 Hz
    std::string log;
    MNE_COMPARE(runTool("mne_raw2mat", {"--raw", raw}, &log), 1);
    MNE_VERIFY2(log.contains("--out is required"), log);
    MNE_COMPARE(runTool("mne_raw2mat", {"--raw", raw, "--from", "250", "--out", outPath("outside.mat")}, &log), 1);
    MNE_VERIFY2(log.contains("Cannot read data segment"), log);
    MNE_VERIFY(!std::filesystem::exists(m_tempDir.file_path("outside.mat")));
    const auto protectedRaw = outPath("preserve-raw.fif");
    MNE_VERIFY(mne::test::copy_file(raw, protectedRaw));
    MNE_COMPARE(runTool("mne_raw2mat", {"--raw", protectedRaw, "--out", protectedRaw}), 1);
    MNE_VERIFY(mne::test::read_file(protectedRaw) == mne::test::read_file(raw));

    const std::string events = outPath("export.eve");
    const std::string dir = outPath("epochs");
    const auto exportEpochs = [&](const std::string& dest) {
        return runTool("mne_epochs2mat", {"--raw", raw, "--event", events, "--tmin", "-0.1", "--tmax", "0.1", "--event-id", "7", "--out", dest}, &log);
    };
    MNE_COMPARE(exportEpochs(dir), 1);
    MNE_VERIFY2(log.contains("Cannot open event file") && log.contains("export.eve"), log);
    MNE_VERIFY(std::filesystem::is_empty(mne::path_from_utf8(dir)));

    MNE_VERIFY(writeText(events, "10 0 7\n20 0 invalid\n"));
    MNE_COMPARE(exportEpochs(dir), 1);
    MNE_VERIFY(writeText(events, "0 0 7\n15 0 8\n"));
    MNE_COMPARE(exportEpochs(dir), 1);
    MNE_VERIFY2(log.contains("No complete epochs"), log);
    MNE_VERIFY(std::filesystem::is_empty(mne::path_from_utf8(dir)));

    // Neither exporter may overwrite a directory or continue after the first failed write.
    MNE_VERIFY(writeText(events, "10 0 7\n20 0 7\n"));
    MNE_COMPARE(exportEpochs(events), 1);
    MNE_VERIFY2(log.contains("Cannot create output directory"), log);
    const std::string blocked = outPath("epochs/epoch_001.mat");
    MNE_VERIFY(mne::test::make_path(blocked));
    MNE_COMPARE(exportEpochs(dir), 1);
    MNE_VERIFY2(log.contains("cannot open") && log.contains("epoch_001.mat"), log);
    MNE_VERIFY(!std::filesystem::exists(m_tempDir.file_path("epochs/epoch_002.mat")));
    MNE_COMPARE(runTool("mne_raw2mat", {"--raw", raw, "--out", blocked}, &log), 1);
    MNE_VERIFY2(log.contains("cannot open") && log.contains("epoch_001.mat"), log);
    MNE_VERIFY(std::filesystem::is_directory(mne::path_from_utf8(blocked)));
}

//=============================================================================================================

void TestToolConversionExtended::testCtfDig2FiffMatchesNeuromagHeadFrame()
{
    // The head frame of the fiducials is the one of mne.transforms.get_ras_to_neuromag_trans
    const mne::JSONObject dig = m_oracle["ctf_dig"].to_object();
    const MatrixXd head = jsonMatrix(dig["head"]);
    for (const mne::StringList& extra : {mne::StringList{}, mne::StringList{"--numfids"}}) {
        MNE_COMPARE(runTool("mne_ctf_dig2fiff", mne::StringList{"--ctf", dataPath("synth_dig.txt"), "--fif", outPath("synth-dig.fif"), "--hpts", outPath("dig.hpts")} + extra),
                    0);

        auto points = read_dig_fif(path_from_utf8(outPath("synth-dig.fif")));
        MNE_VERIFY(points);
        MNE_COMPARE(static_cast<Index>(points->size()), head.rows());
        for (int k = 0; k < head.rows(); ++k) {
            const DigPoint& point = (*points)[static_cast<std::size_t>(k)];
            MNE_COMPARE(point.kind, dig["kinds"].to_array()[k].to_int());
            MNE_COMPARE(point.ident, dig["idents"].to_array()[k].to_int());
            MNE_COMPARE(point.coord_frame, FIFFV_COORD_HEAD);
            MNE_VERIFY((Vector3d(point.r[0], point.r[1], point.r[2]) - head.row(k).transpose()).norm() < 1e-6);
        }

        // hpts: category, identifier and millimetres with one decimal
        std::optional<std::string> hpts = mne::test::read_file(outPath("dig.hpts"));
        MNE_VERIFY(hpts.has_value());
        std::erase(*hpts, '\r'); // read as text
        const mne::StringList lines = mne::split(*hpts, '\n', true);
        MNE_COMPARE(static_cast<Index>(lines.size()), head.rows());
        for (int k = 0; k < head.rows(); ++k) {
            const mne::StringList parts = mne::split(lines[k], ' ');
            MNE_COMPARE(parts.size(), 5);
            MNE_COMPARE(parts[0], std::string(k < 3 ? "cardinal" : "extra"));
            MNE_COMPARE(mne::to_int(parts[1]).value_or(0), dig["idents"].to_array()[k].to_int());
            for (int j = 0; j < 3; ++j)
                MNE_VERIFY(std::abs(mne::to_double(parts[2 + j]).value_or(0.0) - 1000.0 * head(k, j)) <= 0.05 + 1e-3);
        }
    }
}

void TestToolConversionExtended::testCtfDig2FiffErrors()
{
    MNE_VERIFY(writeText(outPath("two.txt"), "1 2 3\n4 5 6\n"));
    MNE_COMPARE(runTool("mne_ctf_dig2fiff", {"--fif", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_ctf_dig2fiff", {"--ctf", dataPath("synth_dig.txt")}), 1);
    MNE_COMPARE(runTool("mne_ctf_dig2fiff", {"--ctf", outPath("two.txt"), "--fif", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_ctf_dig2fiff", {"--ctf", outPath("missing.txt"), "--fif", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_ctf_dig2fiff", {"--ctf", dataPath("synth_dig.txt"), "--fif", outPath("no/such/dir/x.fif")}), 1);
    MNE_COMPARE(runTool("mne_ctf_dig2fiff", {"--ctf", dataPath("synth_dig.txt"), "--hpts", outPath("no/such/dir/x.hpts")}), 1);
}

//=============================================================================================================

void TestToolConversionExtended::testMakeCorSetFromMgh()
{
    // Every voxel type, clipped to [0, 255]; the transform is FreeSurfer's vox2ras-tkr of a COR volume, in m
    const mne::JSONObject mgh = m_oracle["mgh"].to_object();
    const MatrixXd vox2mri = jsonMatrix(m_oracle["cor"].to_object()["vox2mri"]);
    const mne::StringList inputs = {"uchar.mgh", "int.mgh", "float.mgh", "short.mgh", "float.mgz"};
    for (const std::string& input : inputs) {
        const std::string out = input == "uchar.mgh" ? outPath("cor.fif") : outPath("cor-" + input + ".fif");
        MNE_COMPARE(runTool("mne_make_cor_set", {"--mgh", dataPath(input), "--out", out}), 0);
        MriSet set;
        MNE_VERIFY2(readMriSet(out, set), input);
        const mne::JSONObject expected = mgh[input.substr(0, input.find('.'))].to_object();
        const mne::JSONArray shape = expected["shape"].to_array();
        MNE_COMPARE(set.width, shape[0].to_int());
        MNE_COMPARE(set.height, shape[1].to_int());
        MNE_COMPARE(set.depth, shape[2].to_int());
        MNE_COMPARE(set.encoding, 1);
        MNE_COMPARE(static_cast<std::int64_t>(set.slices.size()), shape[2].to_integer());
        for (std::size_t k = 0; k < set.slices.size(); ++k) {
            const mne::JSONArray slice = expected["slices"].to_array()[static_cast<std::size_t>(k)].to_array();
            MNE_COMPARE(static_cast<std::size_t>(set.slices[k].size()), slice.size());
            for (std::size_t i = 0; i < slice.size(); ++i)
                MNE_COMPARE(static_cast<int>(set.slices[k][static_cast<std::size_t>(i)]), slice[i].to_int());
        }
        MNE_COMPARE(set.trans.from, FIFFV_MNE_COORD_MRI_VOXEL);
        MNE_COMPARE(set.trans.to, FIFFV_COORD_MRI);
        MNE_VERIFY(allClose(set.trans.trans.cast<double>(), vox2mri, 0.0, 1e-7));
        MNE_VERIFY(allClose(set.trans.invtrans.cast<double>(), vox2mri.inverse(), 0.0, 1e-4));
    }
}

void TestToolConversionExtended::testMakeCorSetFromCorDirectory()
{
    // 256 COR-nnn slices of 256 x 256 bytes; slice k holds (k + row + column) % 256
    MNE_VERIFY(mne::test::make_path(mne::utf8_from_path(m_tempDir.file_path("cor"))));
    std::string slice(256 * 256, '\0');
    for (int k = 0; k < 256; ++k) {
        for (std::size_t i = 0; i < slice.size(); ++i)
            slice[i] = static_cast<char>((static_cast<std::size_t>(k) + i / 256 + i % 256) % 256);
        MNE_VERIFY(writeText(outPath(std::format("cor/COR-{:03}", k + 1)), slice));
    }
    MNE_COMPARE(runTool("mne_make_cor_set", {"--dir", outPath("cor"), "--out", outPath("cor-dir.fif")}), 0);
    MriSet set;
    MNE_VERIFY(readMriSet(outPath("cor-dir.fif"), set));
    MNE_COMPARE(set.width, 256);
    MNE_COMPARE(set.height, 256);
    MNE_COMPARE(set.depth, 256);
    MNE_COMPARE(std::ssize(set.slices), 256);
    for (const int k : {0, 17, 255}) {
        const std::vector<unsigned char>& pixels = set.slices[static_cast<std::size_t>(k)];
        MNE_COMPARE(std::ssize(pixels), 256 * 256);
        for (const int i : {0, 1, 256, 65535})
            MNE_COMPARE(static_cast<int>(pixels[static_cast<std::size_t>(i)]), (k + i / 256 + i % 256) % 256);
    }
    // Voxel (128, 128, 128) is the origin of the surface RAS
    const Vector4f center = set.trans.trans * Vector4f(128.0f, 128.0f, 128.0f, 1.0f);
    MNE_VERIFY(center.head<3>().norm() < 1e-6f);

    // A truncated slice and a missing one
    MNE_VERIFY(writeText(outPath("cor/COR-200"), "short"));
    MNE_COMPARE(runTool("mne_make_cor_set", {"--dir", outPath("cor"), "--out", outPath("x.fif")}), 1);
    MNE_VERIFY(std::filesystem::remove(mne::path_from_utf8(outPath("cor/COR-200"))));
    MNE_COMPARE(runTool("mne_make_cor_set", {"--dir", outPath("cor"), "--out", outPath("x.fif")}), 1);
}

void TestToolConversionExtended::testMakeCorSetErrors()
{
    // MRI_LONG voxels and format version 2 are not supported
    MNE_COMPARE(runTool("mne_make_cor_set", {"--mgh", dataPath("long.mgh"), "--out", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_make_cor_set", {"--mgh", dataPath("version2.mgh"), "--out", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_make_cor_set", {"--mgh", outPath("missing.mgh"), "--out", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_make_cor_set", {"--out", outPath("x.fif")}), 1);
    MNE_COMPARE(runTool("mne_make_cor_set", {"--mgh", dataPath("uchar.mgh")}), 1);
    MNE_COMPARE(runTool("mne_make_cor_set", {"--mgh", dataPath("uchar.mgh"), "--out", outPath("no/such/dir/x.fif")}), 1);
}

//=============================================================================================================

void TestToolConversionExtended::testConvertLspcovMatchesMneCovariance()
{
    // lspcov.lsp is the MNE-C LISP array #2A((...)); the oracle is the same matrix saved by mne.Covariance
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--meas", dataPath("lspcov-meas-raw.fif"), "--out", outPath("lspcov-cov.fif"), "--outasc", outPath("lspcov.txt")}),
                0);
    const Covariance cov = read_cov(path_from_utf8(outPath("lspcov-cov.fif"))).value();
    const Covariance expected = read_cov(path_from_utf8(dataPath("lspcov-expected-cov.fif"))).value();
    MNE_COMPARE(cov.kind, expected.kind);
    MNE_COMPARE(cov.dim, expected.dim);
    MNE_COMPARE(cov.diag, expected.diag);
    MNE_COMPARE(cov.nfree, expected.nfree);
    MNE_VERIFY(cov.names == expected.names);
    MNE_VERIFY(cov.names == jsonStrings(m_oracle["lspcov"].to_object()["names"]));
    MNE_VERIFY(allClose(cov.data, expected.data, 1e-12, 0.0));

    // The text output: two comment lines, then the matrix
    std::optional<std::string> text = mne::test::read_file(outPath("lspcov.txt"));
    MNE_VERIFY(text.has_value());
    std::erase(*text, '\r'); // read as text
    const mne::StringList lines = mne::split(*text, '\n', true);
    MNE_COMPARE(lines.size(), static_cast<std::size_t>(2 + expected.dim));
    for (int i = 0; i < expected.dim; ++i) {
        const mne::StringList values = mne::split(lines[2 + i], '\t');
        MNE_COMPARE(values.size(), expected.dim);
        for (int j = 0; j < expected.dim; ++j)
            MNE_VERIFY(std::abs(mne::to_double(values[j]).value_or(0.0) - expected.data(i, j)) <= 1e-8 * std::abs(expected.data(i, j)));
    }
}

void TestToolConversionExtended::testConvertLspcovErrors()
{
    const std::string meas = dataPath("lspcov-meas-raw.fif");
    MNE_VERIFY(writeText(outPath("small.lsp"), "#2A((1 0) (0 1))\n"));
    MNE_VERIFY(writeText(outPath("ragged.lsp"), "((1 2 3) (4 5) (6 7 8))\n"));
    MNE_VERIFY(writeText(outPath("empty.lsp"), "; nothing\n"));
    MNE_VERIFY(writeText(outPath("text.fif"), "not a FIFF file"));
    const std::string x = outPath("x.fif");
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--meas", meas, "--out", x}), 1);
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--out", x}), 1);
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--meas", meas}), 1);
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--meas", outPath("text.fif"), "--out", x}), 1);
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--lspcov", outPath("missing.lsp"), "--meas", meas, "--out", x}), 1);
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--lspcov", outPath("empty.lsp"), "--meas", meas, "--out", x}), 1);
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--lspcov", outPath("ragged.lsp"), "--meas", meas, "--out", x}), 1);
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--lspcov", outPath("small.lsp"), "--meas", meas, "--out", x}), 1);
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--meas", meas, "--outasc", outPath("no/such/dir/x.txt")}),
                1);
    MNE_COMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--meas", meas, "--out", outPath("no/such/dir/x.fif")}),
                1);
}

//=============================================================================================================

void TestToolConversionExtended::testOutputsAreTheFilesMnePythonRead()
{
    // MNE-Python 1.13.2 read the outputs of the tool tests above, committed as data/mnecpp_*, with read_raw_fif,
    // read_events, read_dig_fif, read_dig_hpts, read_cov and its FIFF tag reader and found the values of the
    // conversion oracle in them (make_readback_oracle.py, readback_oracle.json lists each file it read with its
    // SHA-256). The tools still write the same: text byte for byte, FIFF tag for tag apart from the file and block
    // identifiers, which hold the time of writing. MNE_CPP_CONVERSION_FIXTURE_DIR=<data dir> writes them anew.
    const std::array<std::string, 8> outputs = {"ctf_raw.fif", "ctf-eve.txt", "kit_raw.fif", "tufts_raw.fif", "synth-dig.fif", "dig.hpts", "lspcov-cov.fif", "cor.fif"};
    for (const std::string& output : outputs) {
        if (!std::filesystem::exists(mne::path_from_utf8(outPath(output))))
            MNE_SKIP("Compares the outputs of the other tool tests; run the whole test case");
    }
    if (const char* fixtures = std::getenv("MNE_CPP_CONVERSION_FIXTURE_DIR")) {
        for (const std::string& output : outputs) {
            std::error_code error;
            std::filesystem::copy_file(mne::path_from_utf8(outPath(output)), mne::path_from_utf8(std::string(fixtures) + "/mnecpp_" + output), std::filesystem::copy_options::overwrite_existing, error);
            MNE_VERIFY2(!error, output);
        }
    }
    const std::optional<std::string> text = mne::test::read_file(dataPath("readback_oracle.json"));
    MNE_VERIFY(text.has_value());
    const mne::JSONObject readback = mne::JSONDocument::from_json(*text).object();
    MNE_COMPARE(readback["generator"].to_std_string(), std::string("make_readback_oracle.py"));
    const mne::JSONObject files = readback["files"].to_object();
    MNE_COMPARE(files.size(), outputs.size());
    for (const std::string& output : outputs) {
        const std::string committed = "mnecpp_" + output;
        MNE_VERIFY2(files.contains(committed), committed + ": MNE-Python did not read it");
        const std::optional<std::string> bytes = mne::test::read_file(dataPath(committed));
        MNE_VERIFY2(bytes.has_value() && mne::to_hex(mne::SHA256::hash(*bytes)) == files[committed].to_object()["sha256"].to_std_string(), committed + ": not the file MNE-Python read; rerun make_readback_oracle.py");
        if (output.ends_with(".fif"))
            MNE_VERIFY2(fiffContent(outPath(output)) == fiffContent(dataPath(committed)), committed + ": the tool writes other tags than MNE-Python read");
        else {
            std::optional<std::string> written = mne::test::read_file(outPath(output));
            if (written)
                std::erase(*written, '\r'); // written as text
            MNE_VERIFY2(written == bytes, committed + ": the tool writes other text than MNE-Python read");
        }
    }
}

//=============================================================================================================

void TestToolConversionExtended::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestToolConversionExtended, MNE_TEST(testReadCtfDigBasic), MNE_TEST(testReadCtfDigFiducials), MNE_TEST(testReadCtfDigCoordConversion), MNE_TEST(testComputeHeadTransformIdentity), MNE_TEST(testComputeHeadTransformOrthogonal), MNE_TEST(testComputeHeadTransformRotated), MNE_TEST(testReadElpFileBasic), MNE_TEST(testReadElpFileCoordinates), MNE_TEST(testReadCalibrationBasic), MNE_TEST(testReadCalibrationValues), MNE_TEST(testCtfChannelMappingAndData), MNE_TEST(testKitHeaderLayoutTransformAndData), MNE_TEST(testWriteCorDescription), MNE_TEST(testReadMghFloatAndMgz), MNE_TEST(testParseLspMatrix), MNE_TEST(testParseCtfMarkers), MNE_TEST(testCtf2FiffMatchesReadRawCtf), MNE_TEST(testCtf2FiffErrors), MNE_TEST(testConvertCtfMarkersMatchesReadRawCtf), MNE_TEST(testConvertCtfMarkersSfreqAndErrors), MNE_TEST(testKit2FiffMatchesOracle), MNE_TEST(testKit2FiffOptionsAndErrors), MNE_TEST(testTufts2FiffMatchesOracle), MNE_TEST(testTufts2FiffDefaultsAndErrors), MNE_TEST(testMatExportErrors), MNE_TEST(testCtfDig2FiffMatchesNeuromagHeadFrame), MNE_TEST(testCtfDig2FiffErrors), MNE_TEST(testMakeCorSetFromMgh), MNE_TEST(testMakeCorSetFromCorDirectory), MNE_TEST(testMakeCorSetErrors), MNE_TEST(testConvertLspcovMatchesMneCovariance), MNE_TEST(testConvertLspcovErrors), MNE_TEST(testOutputsAreTheFilesMnePythonRead))
