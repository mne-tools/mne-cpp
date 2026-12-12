//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_conversion_functions.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Data-driven tests for conversion tool static functions
 *           (mne_brain_vision2fiff, mne_convert_dig_data, mne_convert_surface).
 */

//=============================================================================================================
// Include tool sources via #define main trick
//=============================================================================================================

// --- mne_brain_vision2fiff ---
#define main _bv2fiff_main_unused
#include "../../tools/conversion/mne_brain_vision2fiff/main.cpp"
#undef main

// --- mne_convert_dig_data ---
#define main _dig_data_main_unused
#include "../../tools/conversion/mne_convert_dig_data/main.cpp"
#undef main

// --- mne_convert_surface ---
#define main _surface_main_unused
#include "../../tools/conversion/mne_convert_surface/main.cpp"
#undef main

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <bit>
#include <fstream>
#include <string>
#include <cmath>
#include <filesystem>
#include <cstdint>
#include <sstream>

//=============================================================================================================
/**
 * @brief Data-driven tests for conversion tool functions.
 */
class TestToolConversionFunctions
{
public:
    void initTestCase();

    // --- BrainVision parser tests ---
    void testParseBVHeaderBasic();
    void testParseBVHeaderChannelInfo();
    void testParseBVHeaderDefaults();
    void testParseBVHeaderMissingChannels();
    void testParseBVHeaderNonexistent();
    void testParseBVMarkersBasic();
    void testParseBVMarkersEmpty();
    void testReadBVDataInt16Multiplexed();
    void testReadBVDataFloat32Vectorized();
    void testReadBVDataUint16();
    void testReadBVDataWithRealFile();
    void testBrainVisionRoundTrip();

    // --- Digitizer conversion tests ---
    void testReadWriteHptsRoundTrip();
    void testReadHptsCategories();
    void testReadHptsCoordinateConversion();
    void testWriteHptsFormat();
    void testReadWriteFifDigRoundTrip();
    void testReadHptsEmpty();
    void testReadHptsComments();

    // --- Surface conversion tests ---
    void testDetectFormatFif();
    void testDetectFormatTri();
    void testDetectFormatSmf();
    void testDetectFormatFreeSurfer();
    void testDetectFormatUnknown();
    void testTriFileRoundTrip();
    void testTriFileIndexing();
    void testSmfFileRoundTrip();
    void testFifSurfaceRoundTrip();
    void testFifSurfaceWithRealBem();
    void testConvertTriToSmf();
    void testSurfaceWithLargeMesh();

    void cleanupTestCase();

private:
    std::string m_sResourcePath;
    mne::TemporaryDirectory m_tempDir;
};

//=============================================================================================================

void TestToolConversionFunctions::initTestCase()
{
    std::string binDir = mne::utf8_from_path(mne::executable_dir());
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
    MNE_VERIFY(m_tempDir.is_valid());
}

//=============================================================================================================
// BrainVision parser tests
//=============================================================================================================

void TestToolConversionFunctions::testParseBVHeaderBasic()
{
    // Create a minimal .vhdr file
    std::string vhdrPath = mne::utf8_from_path(m_tempDir.file_path("test.vhdr"));
    std::ofstream out(mne::path_from_utf8(vhdrPath));
    MNE_VERIFY(out.is_open());
    out << "Brain Vision Data Exchange Header File Version 1.0\n"
        << "; Test comment\n"
        << "\n"
        << "[Common Infos]\n"
        << "DataFile=test.eeg\n"
        << "MarkerFile=test.vmrk\n"
        << "DataFormat=BINARY\n"
        << "DataOrientation=MULTIPLEXED\n"
        << "NumberOfChannels=3\n"
        << "SamplingInterval=2000\n"
        << "\n"
        << "[Binary Infos]\n"
        << "BinaryFormat=INT_16\n"
        << "\n"
        << "[Channel Infos]\n"
        << "Ch1=Fp1,,0.5,µV\n"
        << "Ch2=Fp2,,1.0,µV\n"
        << "Ch3=Cz,,0.5,µV\n";
    out.close();

    BVHeader hdr;
    MNE_VERIFY(parseBVHeader(vhdrPath, hdr));
    MNE_COMPARE(hdr.dataFile, std::string("test.eeg"));
    MNE_COMPARE(hdr.markerFile, std::string("test.vmrk"));
    MNE_COMPARE(hdr.dataFormat, std::string("BINARY"));
    MNE_COMPARE(hdr.dataOrientation, 0); // MULTIPLEXED
    MNE_COMPARE(hdr.numberOfChannels, 3);
    MNE_COMPARE(hdr.samplingInterval, 2000.0);
    MNE_COMPARE(hdr.binaryFormat, std::string("INT_16"));
}

void TestToolConversionFunctions::testParseBVHeaderChannelInfo()
{
    std::string vhdrPath = mne::utf8_from_path(m_tempDir.file_path("ch_test.vhdr"));
    std::ofstream out(mne::path_from_utf8(vhdrPath));
    MNE_VERIFY(out.is_open());
    out << "[Common Infos]\n"
        << "NumberOfChannels=3\n"
        << "SamplingInterval=1000\n"
        << "\n"
        << "[Channel Infos]\n"
        << "Ch1=EEG1,Ref,0.5,µV\n"
        << "Ch2=EEG2,Ref,1.0,mV\n"
        << "Ch3=EMG,,2.0,µV\n";
    out.close();

    BVHeader hdr;
    MNE_VERIFY(parseBVHeader(vhdrPath, hdr));
    MNE_COMPARE(std::ssize(hdr.channels), 3);
    MNE_COMPARE(hdr.channels[0].name, std::string("EEG1"));
    MNE_COMPARE(hdr.channels[0].refName, std::string("Ref"));
    MNE_COMPARE(hdr.channels[0].resolution, 0.5);
    MNE_COMPARE(hdr.channels[0].unit, std::string("µV"));
    MNE_COMPARE(hdr.channels[1].resolution, 1.0);
    MNE_COMPARE(hdr.channels[1].unit, std::string("mV"));
    MNE_COMPARE(hdr.channels[2].name, std::string("EMG"));
}

void TestToolConversionFunctions::testParseBVHeaderDefaults()
{
    // Minimal header with very few fields - test defaults
    std::string vhdrPath = mne::utf8_from_path(m_tempDir.file_path("default_test.vhdr"));
    std::ofstream out(mne::path_from_utf8(vhdrPath));
    MNE_VERIFY(out.is_open());
    out << "[Common Infos]\n"
        << "NumberOfChannels=2\n";
    out.close();

    BVHeader hdr;
    MNE_VERIFY(parseBVHeader(vhdrPath, hdr));
    MNE_COMPARE(hdr.dataOrientation, 0);                  // default: MULTIPLEXED
    MNE_COMPARE(hdr.binaryFormat, std::string("INT_16")); // default
    MNE_COMPARE(hdr.numberOfChannels, 2);
    // Missing channels should be auto-filled
    MNE_COMPARE(std::ssize(hdr.channels), 2);
    MNE_COMPARE(hdr.channels[0].name, std::string("Ch1"));
    MNE_COMPARE(hdr.channels[0].resolution, 1.0);
}

void TestToolConversionFunctions::testParseBVHeaderMissingChannels()
{
    // NumberOfChannels > actual channel definitions
    std::string vhdrPath = mne::utf8_from_path(m_tempDir.file_path("missing_ch.vhdr"));
    std::ofstream out(mne::path_from_utf8(vhdrPath));
    MNE_VERIFY(out.is_open());
    out << "[Common Infos]\n"
        << "NumberOfChannels=5\n"
        << "[Channel Infos]\n"
        << "Ch1=EEG1,,1.0,µV\n"
        << "Ch2=EEG2,,1.0,µV\n";
    out.close();

    BVHeader hdr;
    MNE_VERIFY(parseBVHeader(vhdrPath, hdr));
    MNE_COMPARE(std::ssize(hdr.channels), 5);
    // First 2 from file, rest auto-generated
    MNE_COMPARE(hdr.channels[0].name, std::string("EEG1"));
    MNE_COMPARE(hdr.channels[2].name, std::string("Ch3"));
}

void TestToolConversionFunctions::testParseBVHeaderNonexistent()
{
    BVHeader hdr;
    MNE_VERIFY(!parseBVHeader("/nonexistent/path.vhdr", hdr));
}

void TestToolConversionFunctions::testParseBVMarkersBasic()
{
    std::string vmrkPath = mne::utf8_from_path(m_tempDir.file_path("test.vmrk"));
    std::ofstream out(mne::path_from_utf8(vmrkPath));
    MNE_VERIFY(out.is_open());
    out << "Brain Vision Data Exchange Marker File Version 1.0\n"
        << "\n"
        << "[Marker Infos]\n"
        << "Mk1=Stimulus,S  1,100,1,0\n"
        << "Mk2=Response,R  1,250,1,0\n"
        << "Mk3=Stimulus,S  2,500,2,3\n";
    out.close();

    BVHeader hdr;
    MNE_VERIFY(parseBVMarkers(vmrkPath, hdr));
    MNE_COMPARE(std::ssize(hdr.markers), 3);
    MNE_COMPARE(hdr.markers[0].type, std::string("Stimulus"));
    MNE_COMPARE(hdr.markers[0].description, std::string("S  1"));
    MNE_COMPARE(hdr.markers[0].position, 100);
    MNE_COMPARE(hdr.markers[0].duration, 1);
    MNE_COMPARE(hdr.markers[0].channel, 0);
    MNE_COMPARE(hdr.markers[2].channel, 3);
}

void TestToolConversionFunctions::testParseBVMarkersEmpty()
{
    BVHeader hdr;
    MNE_VERIFY(!parseBVMarkers("/nonexistent/markers.vmrk", hdr));
}

void TestToolConversionFunctions::testReadBVDataInt16Multiplexed()
{
    // Create binary INT_16 data: 2 channels, 4 samples, multiplexed
    std::string dataPath = mne::utf8_from_path(m_tempDir.file_path("int16_mux.eeg"));
    mne::test::BinaryFileWriter ds(dataPath, std::endian::little);
    MNE_VERIFY(ds.is_open());
    // Multiplexed: [ch0_s0, ch1_s0, ch0_s1, ch1_s1, ...]
    std::int16_t values[] = {100, 200, 300, 400, 500, 600, 700, 800};
    for (int i = 0; i < 8; i++)
        ds << values[i];
    ds.close();

    BVHeader hdr;
    hdr.numberOfChannels = 2;
    hdr.binaryFormat = "INT_16";
    hdr.dataOrientation = 0; // MULTIPLEXED
    hdr.channels.clear();
    BVChannelInfo ch1;
    ch1.name = "A";
    ch1.resolution = 0.5;
    hdr.channels.push_back(ch1);
    BVChannelInfo ch2;
    ch2.name = "B";
    ch2.resolution = 1.0;
    hdr.channels.push_back(ch2);

    MatrixXd data;
    MNE_VERIFY(readBVData(dataPath, hdr, data));
    MNE_COMPARE(data.rows(), 2);
    MNE_COMPARE(data.cols(), (Eigen::Index)4);
    // ch0: 100*0.5, 300*0.5, 500*0.5, 700*0.5
    MNE_COMPARE(data(0, 0), 50.0);
    MNE_COMPARE(data(0, 1), 150.0);
    // ch1: 200*1.0, 400*1.0, 600*1.0, 800*1.0
    MNE_COMPARE(data(1, 0), 200.0);
    MNE_COMPARE(data(1, 3), 800.0);
}

void TestToolConversionFunctions::testReadBVDataFloat32Vectorized()
{
    // Create binary IEEE_FLOAT_32 data: 2 channels, 3 samples, vectorized
    std::string dataPath = mne::utf8_from_path(m_tempDir.file_path("float32_vec.eeg"));
    mne::test::BinaryFileWriter ds(dataPath, std::endian::little, mne::test::BinaryFileWriter::Precision::Single);
    MNE_VERIFY(ds.is_open());
    // Vectorized: all ch0 samples, then all ch1 samples
    float values[] = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
    for (int i = 0; i < 6; i++)
        ds << values[i];
    ds.close();

    BVHeader hdr;
    hdr.numberOfChannels = 2;
    hdr.binaryFormat = "IEEE_FLOAT_32";
    hdr.dataOrientation = 1; // VECTORIZED
    hdr.channels.clear();
    BVChannelInfo ch1;
    ch1.name = "A";
    ch1.resolution = 2.0;
    hdr.channels.push_back(ch1);
    BVChannelInfo ch2;
    ch2.name = "B";
    ch2.resolution = 1.0;
    hdr.channels.push_back(ch2);

    MatrixXd data;
    MNE_VERIFY(readBVData(dataPath, hdr, data));
    MNE_COMPARE(data.rows(), 2);
    MNE_COMPARE(data.cols(), (Eigen::Index)3);
    MNE_COMPARE(data(0, 0), 2.0); // 1.0 * 2.0
    MNE_COMPARE(data(0, 2), 6.0); // 3.0 * 2.0
    MNE_COMPARE(data(1, 0), 4.0); // 4.0 * 1.0
}

void TestToolConversionFunctions::testReadBVDataUint16()
{
    std::string dataPath = mne::utf8_from_path(m_tempDir.file_path("uint16.eeg"));
    mne::test::BinaryFileWriter ds(dataPath, std::endian::little);
    MNE_VERIFY(ds.is_open());
    std::uint16_t values[] = {1000, 2000};
    for (int i = 0; i < 2; i++)
        ds << values[i];
    ds.close();

    BVHeader hdr;
    hdr.numberOfChannels = 1;
    hdr.binaryFormat = "UINT_16";
    hdr.dataOrientation = 0;
    hdr.channels.clear();
    BVChannelInfo ch;
    ch.name = "A";
    ch.resolution = 0.1;
    hdr.channels.push_back(ch);

    MatrixXd data;
    MNE_VERIFY(readBVData(dataPath, hdr, data));
    MNE_COMPARE(data.rows(), 1);
    MNE_COMPARE(data.cols(), (Eigen::Index)2);
    MNE_VERIFY(std::abs(data(0, 0) - 100.0) < 0.01); // 1000 * 0.1
    MNE_VERIFY(std::abs(data(0, 1) - 200.0) < 0.01); // 2000 * 0.1
}

void TestToolConversionFunctions::testReadBVDataWithRealFile()
{
    std::string vhdrPath = m_sResourcePath + "BIDS/sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_ieeg.vhdr";
    if (!std::filesystem::exists(mne::path_from_utf8(vhdrPath)))
        MNE_SKIP("BIDS BrainVision test data not available");

    BVHeader hdr;
    MNE_VERIFY(parseBVHeader(vhdrPath, hdr));
    MNE_COMPARE(hdr.numberOfChannels, 32);
    MNE_COMPARE(hdr.dataFormat, std::string("BINARY"));
    MNE_COMPARE(hdr.binaryFormat, std::string("INT_16"));

    // Parse markers
    std::string vmrkPath = m_sResourcePath + "BIDS/sub-01/ses-01/ieeg/sub-01_ses-01_task-rest_ieeg.vmrk";
    if (std::filesystem::exists(mne::path_from_utf8(vmrkPath))) {
        MNE_VERIFY(parseBVMarkers(vmrkPath, hdr));
        MNE_VERIFY(!hdr.markers.empty());
    }

    // Read actual data
    std::string dataPath = mne::utf8_from_path(mne::path_from_utf8(vhdrPath).parent_path()) + "/" + hdr.dataFile;
    if (std::filesystem::exists(mne::path_from_utf8(dataPath))) {
        MatrixXd data;
        MNE_VERIFY(readBVData(dataPath, hdr, data));
        MNE_COMPARE(data.rows(), 32);
        MNE_VERIFY(data.cols() > 0);
    }
}

void TestToolConversionFunctions::testBrainVisionRoundTrip()
{
    // Write a BV header, parse it, verify all fields
    std::string vhdrPath = mne::utf8_from_path(m_tempDir.file_path("roundtrip.vhdr"));
    {
        std::ofstream out(mne::path_from_utf8(vhdrPath));
        MNE_VERIFY(out.is_open());
        out << "[Common Infos]\n"
            << "DataFile=roundtrip.eeg\n"
            << "DataFormat=BINARY\n"
            << "DataOrientation=VECTORIZED\n"
            << "NumberOfChannels=4\n"
            << "SamplingInterval=500\n"
            << "[Binary Infos]\n"
            << "BinaryFormat=IEEE_FLOAT_32\n"
            << "[Channel Infos]\n"
            << "Ch1=EEG1,,0.5,µV\n"
            << "Ch2=EEG2,,1.0,µV\n"
            << "Ch3=EOG,,2.0,µV\n"
            << "Ch4=STI,,1.0,V\n";
        out.close();
    }

    BVHeader hdr;
    MNE_VERIFY(parseBVHeader(vhdrPath, hdr));
    MNE_COMPARE(hdr.dataOrientation, 1); // VECTORIZED
    MNE_COMPARE(hdr.binaryFormat, std::string("IEEE_FLOAT_32"));
    MNE_COMPARE(hdr.samplingInterval, 500.0);
    MNE_COMPARE(std::ssize(hdr.channels), 4);
    MNE_COMPARE(hdr.channels[3].unit, std::string("V"));
}

//=============================================================================================================
// Digitizer conversion tests
//=============================================================================================================

void TestToolConversionFunctions::testReadWriteHptsRoundTrip()
{
    // Create hpts file
    std::string inputPath = mne::utf8_from_path(m_tempDir.file_path("test.hpts"));
    {
        std::ofstream out(mne::path_from_utf8(inputPath));
        MNE_VERIFY(out.is_open());
        out << "cardinal 1 0.0 80.0 0.0\n"  // Nasion (mm)
            << "cardinal 2 -70.0 0.0 0.0\n" // LPA
            << "cardinal 3 70.0 0.0 0.0\n"  // RPA
            << "hpi 1 0.0 60.0 50.0\n"
            << "eeg 1 -30.0 50.0 80.0\n"
            << "extra 1 10.0 10.0 90.0\n";
        out.close();
    }

    std::vector<DigPt> points = readHpts(inputPath);
    MNE_COMPARE(std::ssize(points), 6);

    // Write back
    std::string outputPath = mne::utf8_from_path(m_tempDir.file_path("test_out.hpts"));
    MNE_VERIFY(writeHpts(outputPath, points));

    // Read again and verify
    std::vector<DigPt> points2 = readHpts(outputPath);
    MNE_COMPARE(std::ssize(points2), 6);

    for (int i = 0; i < std::ssize(points); i++) {
        MNE_COMPARE(points2[i].kind, points[i].kind);
        MNE_COMPARE(points2[i].ident, points[i].ident);
        for (int j = 0; j < 3; j++) {
            MNE_VERIFY(std::abs(points2[i].r[j] - points[i].r[j]) < 1e-3f);
        }
    }
}

void TestToolConversionFunctions::testReadHptsCategories()
{
    std::string path = mne::utf8_from_path(m_tempDir.file_path("categories.hpts"));
    {
        std::ofstream out(mne::path_from_utf8(path));
        MNE_VERIFY(out.is_open());
        out << "cardinal 1 10.0 20.0 30.0\n"
            << "fiducial 2 40.0 50.0 60.0\n"
            << "hpi 1 70.0 80.0 90.0\n"
            << "eeg 1 100.0 110.0 120.0\n"
            << "extra 1 130.0 140.0 150.0\n"
            << "other 1 0.0 0.0 0.0\n";
        out.close();
    }

    std::vector<DigPt> points = readHpts(path);
    MNE_COMPARE(std::ssize(points), 6);
    MNE_COMPARE(points[0].kind, FIFFV_POINT_CARDINAL);
    MNE_COMPARE(points[1].kind, FIFFV_POINT_CARDINAL); // fiducial = cardinal
    MNE_COMPARE(points[2].kind, FIFFV_POINT_HPI);
    MNE_COMPARE(points[3].kind, FIFFV_POINT_EEG);
    MNE_COMPARE(points[4].kind, FIFFV_POINT_EXTRA);
    MNE_COMPARE(points[5].kind, FIFFV_POINT_EXTRA); // unknown → extra
}

void TestToolConversionFunctions::testReadHptsCoordinateConversion()
{
    // hpts coordinates are in mm, internal storage is in meters
    std::string path = mne::utf8_from_path(m_tempDir.file_path("coords.hpts"));
    {
        std::ofstream out(mne::path_from_utf8(path));
        MNE_VERIFY(out.is_open());
        out << "cardinal 1 100.0 200.0 300.0\n";
        out.close();
    }

    std::vector<DigPt> points = readHpts(path);
    MNE_COMPARE(std::ssize(points), 1);
    MNE_VERIFY(std::abs(points[0].r[0] - 0.100f) < 1e-5f); // 100 mm → 0.1 m
    MNE_VERIFY(std::abs(points[0].r[1] - 0.200f) < 1e-5f);
    MNE_VERIFY(std::abs(points[0].r[2] - 0.300f) < 1e-5f);
}

void TestToolConversionFunctions::testWriteHptsFormat()
{
    std::vector<DigPt> points;
    DigPt p;
    p.kind = FIFFV_POINT_CARDINAL;
    p.ident = 1;
    p.r[0] = 0.1f;
    p.r[1] = 0.2f;
    p.r[2] = 0.3f;
    points.push_back(p);

    std::string outPath = mne::utf8_from_path(m_tempDir.file_path("format_test.hpts"));
    MNE_VERIFY(writeHpts(outPath, points));

    // Verify output format
    std::ifstream file(mne::path_from_utf8(outPath));
    MNE_VERIFY(file.is_open());
    std::string first;
    std::getline(file, first);
    std::string line = std::string(mne::trimmed(first));
    file.close();
    // Should be: "cardinal 1 100.0 200.0 300.0" (back to mm)
    MNE_VERIFY(line.starts_with("cardinal"));
    MNE_VERIFY(line.contains("100.0"));
}

void TestToolConversionFunctions::testReadWriteFifDigRoundTrip()
{
    // Create digitization points
    std::vector<DigPt> original;
    for (int i = 0; i < 5; i++) {
        DigPt p;
        p.kind = (i < 3) ? FIFFV_POINT_CARDINAL : FIFFV_POINT_EEG;
        p.ident = i + 1;
        p.r[0] = 0.01f * (i + 1);
        p.r[1] = 0.02f * (i + 1);
        p.r[2] = 0.03f * (i + 1);
        original.push_back(p);
    }

    // Write FIFF
    std::string fifPath = mne::utf8_from_path(m_tempDir.file_path("dig.fif"));
    MNE_VERIFY(writeFifDig(fifPath, original));

    // Read back
    std::vector<DigPt> loaded = readFifDig(fifPath);
    MNE_COMPARE(std::ssize(loaded), std::ssize(original));
    for (int i = 0; i < std::ssize(original); i++) {
        MNE_COMPARE(loaded[i].kind, original[i].kind);
        MNE_COMPARE(loaded[i].ident, original[i].ident);
        for (int j = 0; j < 3; j++) {
            MNE_VERIFY(std::abs(loaded[i].r[j] - original[i].r[j]) < 1e-6f);
        }
    }
}

void TestToolConversionFunctions::testReadHptsEmpty()
{
    std::string path = mne::utf8_from_path(m_tempDir.file_path("empty.hpts"));
    {
        std::ofstream out(mne::path_from_utf8(path));
        MNE_VERIFY(out.is_open());
        out << "# This file contains only comments\n"
            << "# No actual data\n";
        out.close();
    }

    std::vector<DigPt> points = readHpts(path);
    MNE_COMPARE(std::ssize(points), 0);
}

void TestToolConversionFunctions::testReadHptsComments()
{
    std::string path = mne::utf8_from_path(m_tempDir.file_path("comments.hpts"));
    {
        std::ofstream out(mne::path_from_utf8(path));
        MNE_VERIFY(out.is_open());
        out << "# Header comment\n"
            << "cardinal 1 10.0 20.0 30.0\n"
            << "# Middle comment\n"
            << "eeg 1 40.0 50.0 60.0\n"
            << "\n" // Empty line
            << "extra 1 70.0 80.0 90.0\n";
        out.close();
    }

    std::vector<DigPt> points = readHpts(path);
    MNE_COMPARE(std::ssize(points), 3);
}

//=============================================================================================================
// Surface conversion tests
//=============================================================================================================

void TestToolConversionFunctions::testDetectFormatFif()
{
    MNE_COMPARE(detectFormat("test.fif"), FORMAT_FIF);
    MNE_COMPARE(detectFormat("/path/to/surface.fif"), FORMAT_FIF);
}

void TestToolConversionFunctions::testDetectFormatTri()
{
    MNE_COMPARE(detectFormat("test.tri"), FORMAT_TRI);
}

void TestToolConversionFunctions::testDetectFormatSmf()
{
    MNE_COMPARE(detectFormat("model.smf"), FORMAT_SMF);
}

void TestToolConversionFunctions::testDetectFormatFreeSurfer()
{
    MNE_COMPARE(detectFormat("lh.white"), FORMAT_FREESURFER);
    MNE_COMPARE(detectFormat("rh.pial"), FORMAT_FREESURFER);
    MNE_COMPARE(detectFormat("/path/to/lh.inflated"), FORMAT_FREESURFER);
}

void TestToolConversionFunctions::testDetectFormatUnknown()
{
    MNE_COMPARE(detectFormat("unknown.xyz"), FORMAT_UNKNOWN);
    MNE_COMPARE(detectFormat("noextension"), FORMAT_UNKNOWN);
}

void TestToolConversionFunctions::testTriFileRoundTrip()
{
    // Create a simple tetrahedron
    MatrixX3f rr(4, 3);
    rr << 0, 0, 0,
        1, 0, 0,
        0, 1, 0,
        0, 0, 1;

    MatrixX3i tris(4, 3);
    tris << 0, 1, 2,
        0, 1, 3,
        0, 2, 3,
        1, 2, 3;

    std::string triPath = mne::utf8_from_path(m_tempDir.file_path("test.tri"));
    MNE_VERIFY(writeTriFile(triPath, rr, tris));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(triPath)));

    MatrixX3f rr2;
    MatrixX3i tris2;
    MNE_VERIFY(readTriFile(triPath, rr2, tris2));

    MNE_COMPARE(rr2.rows(), rr.rows());
    MNE_COMPARE(tris2.rows(), tris.rows());

    // Verify vertices
    for (int i = 0; i < rr.rows(); i++) {
        for (int j = 0; j < 3; j++) {
            MNE_VERIFY(std::abs(rr2(i, j) - rr(i, j)) < 1e-4f);
        }
    }

    // Verify triangles
    for (int i = 0; i < tris.rows(); i++) {
        for (int j = 0; j < 3; j++) {
            MNE_COMPARE(tris2(i, j), tris(i, j));
        }
    }
}

void TestToolConversionFunctions::testTriFileIndexing()
{
    // Verify tri files use 1-based indexing externally, 0-based internally
    std::string triPath = mne::utf8_from_path(m_tempDir.file_path("index_test.tri"));
    {
        std::ofstream out(mne::path_from_utf8(triPath));
        MNE_VERIFY(out.is_open());
        out << "3\n"
            << "1 0.0 0.0 0.0\n"
            << "2 1.0 0.0 0.0\n"
            << "3 0.0 1.0 0.0\n"
            << "1\n"
            << "1 1 2 3\n"; // 1-based: vertices 1,2,3
        out.close();
    }

    MatrixX3f rr;
    MatrixX3i tris;
    MNE_VERIFY(readTriFile(triPath, rr, tris));
    MNE_COMPARE(rr.rows(), (Eigen::Index)3);
    MNE_COMPARE(tris.rows(), (Eigen::Index)1);
    // Internal: 0-based
    MNE_COMPARE(tris(0, 0), 0);
    MNE_COMPARE(tris(0, 1), 1);
    MNE_COMPARE(tris(0, 2), 2);
}

void TestToolConversionFunctions::testSmfFileRoundTrip()
{
    MatrixX3f rr(3, 3);
    rr << 0.0f, 0.0f, 0.0f,
        1.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f;

    MatrixX3i tris(1, 3);
    tris << 0, 1, 2;

    std::string smfPath = mne::utf8_from_path(m_tempDir.file_path("test.smf"));
    MNE_VERIFY(writeSmfFile(smfPath, rr, tris));

    MatrixX3f rr2;
    MatrixX3i tris2;
    MNE_VERIFY(readSmfFile(smfPath, rr2, tris2));

    MNE_COMPARE(rr2.rows(), rr.rows());
    MNE_COMPARE(tris2.rows(), tris.rows());
    for (int i = 0; i < rr.rows(); i++) {
        for (int j = 0; j < 3; j++) {
            MNE_VERIFY(std::abs(rr2(i, j) - rr(i, j)) < 1e-4f);
        }
    }
}

void TestToolConversionFunctions::testFifSurfaceRoundTrip()
{
    // Create a tetrahedron - a closed surface required by BEMSurfaceSet reader
    MatrixX3f rr(4, 3);
    rr << 0.01f, 0.01f, 0.01f,
        0.05f, 0.01f, 0.01f,
        0.03f, 0.05f, 0.01f,
        0.03f, 0.03f, 0.05f;

    MatrixX3i tris(4, 3);
    tris << 0, 1, 2,
        0, 1, 3,
        0, 2, 3,
        1, 2, 3;

    std::string fifPath = mne::utf8_from_path(m_tempDir.file_path("surf.fif"));
    MNE_VERIFY(writeFifSurface(fifPath, rr, tris, FIFFV_BEM_SURF_ID_BRAIN));

    MatrixX3f rr2;
    MatrixX3i tris2;
    MNE_VERIFY(readFifSurface(fifPath, rr2, tris2));

    MNE_COMPARE(rr2.rows(), rr.rows());
    MNE_COMPARE(tris2.rows(), tris.rows());
}

void TestToolConversionFunctions::testFifSurfaceWithRealBem()
{
    std::string bemPath = m_sResourcePath + "subjects/sample/bem/sample-5120-bem.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(bemPath)))
        MNE_SKIP("BEM test data not available");

    MatrixX3f rr;
    MatrixX3i tris;
    MNE_VERIFY(readFifSurface(bemPath, rr, tris));
    MNE_VERIFY(rr.rows() > 0);
    MNE_VERIFY(tris.rows() > 0);
    // BEM surface with 2562 nodes (sample BEM file)
    MNE_COMPARE(rr.rows(), (Eigen::Index)2562);
}

void TestToolConversionFunctions::testConvertTriToSmf()
{
    // Write as tri, read, write as smf, read, verify
    MatrixX3f rr(4, 3);
    rr << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
    MatrixX3i tris(4, 3);
    tris << 0, 1, 2, 0, 1, 3, 0, 2, 3, 1, 2, 3;

    std::string triPath = mne::utf8_from_path(m_tempDir.file_path("convert.tri"));
    MNE_VERIFY(writeTriFile(triPath, rr, tris));

    MatrixX3f rr_tri;
    MatrixX3i tris_tri;
    MNE_VERIFY(readTriFile(triPath, rr_tri, tris_tri));

    std::string smfPath = mne::utf8_from_path(m_tempDir.file_path("convert.smf"));
    MNE_VERIFY(writeSmfFile(smfPath, rr_tri, tris_tri));

    MatrixX3f rr_smf;
    MatrixX3i tris_smf;
    MNE_VERIFY(readSmfFile(smfPath, rr_smf, tris_smf));

    MNE_COMPARE(rr_smf.rows(), rr.rows());
    MNE_COMPARE(tris_smf.rows(), tris.rows());
}

void TestToolConversionFunctions::testSurfaceWithLargeMesh()
{
    // Create an icosahedron-like mesh (12 vertices, 20 faces)
    const float phi = (1.0f + std::sqrt(5.0f)) / 2.0f;
    MatrixX3f rr(12, 3);
    rr.row(0) = Vector3f(-1, phi, 0).normalized() * 0.1f;
    rr.row(1) = Vector3f(1, phi, 0).normalized() * 0.1f;
    rr.row(2) = Vector3f(-1, -phi, 0).normalized() * 0.1f;
    rr.row(3) = Vector3f(1, -phi, 0).normalized() * 0.1f;
    rr.row(4) = Vector3f(0, -1, phi).normalized() * 0.1f;
    rr.row(5) = Vector3f(0, 1, phi).normalized() * 0.1f;
    rr.row(6) = Vector3f(0, -1, -phi).normalized() * 0.1f;
    rr.row(7) = Vector3f(0, 1, -phi).normalized() * 0.1f;
    rr.row(8) = Vector3f(phi, 0, -1).normalized() * 0.1f;
    rr.row(9) = Vector3f(phi, 0, 1).normalized() * 0.1f;
    rr.row(10) = Vector3f(-phi, 0, -1).normalized() * 0.1f;
    rr.row(11) = Vector3f(-phi, 0, 1).normalized() * 0.1f;

    MatrixX3i tris(20, 3);
    tris << 0, 11, 5, 0, 5, 1, 0, 1, 7, 0, 7, 10, 0, 10, 11,
        1, 5, 9, 5, 11, 4, 11, 10, 2, 10, 7, 6, 7, 1, 8,
        3, 9, 4, 3, 4, 2, 3, 2, 6, 3, 6, 8, 3, 8, 9,
        4, 9, 5, 2, 4, 11, 6, 2, 10, 8, 6, 7, 9, 8, 1;

    // Round-trip through all formats
    // TRI
    std::string triPath = mne::utf8_from_path(m_tempDir.file_path("ico.tri"));
    MNE_VERIFY(writeTriFile(triPath, rr, tris));
    MatrixX3f rrT;
    MatrixX3i trisT;
    MNE_VERIFY(readTriFile(triPath, rrT, trisT));
    MNE_COMPARE(rrT.rows(), (Eigen::Index)12);
    MNE_COMPARE(trisT.rows(), (Eigen::Index)20);

    // SMF
    std::string smfPath = mne::utf8_from_path(m_tempDir.file_path("ico.smf"));
    MNE_VERIFY(writeSmfFile(smfPath, rr, tris));
    MatrixX3f rrS;
    MatrixX3i trisS;
    MNE_VERIFY(readSmfFile(smfPath, rrS, trisS));
    MNE_COMPARE(rrS.rows(), (Eigen::Index)12);

    // FIF
    std::string fifPath = mne::utf8_from_path(m_tempDir.file_path("ico.fif"));
    MNE_VERIFY(writeFifSurface(fifPath, rr, tris, FIFFV_BEM_SURF_ID_HEAD));
    MatrixX3f rrF;
    MatrixX3i trisF;
    MNE_VERIFY(readFifSurface(fifPath, rrF, trisF));
    MNE_COMPARE(rrF.rows(), (Eigen::Index)12);
}

//=============================================================================================================

void TestToolConversionFunctions::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestToolConversionFunctions, MNE_TEST(testParseBVHeaderBasic), MNE_TEST(testParseBVHeaderChannelInfo), MNE_TEST(testParseBVHeaderDefaults), MNE_TEST(testParseBVHeaderMissingChannels), MNE_TEST(testParseBVHeaderNonexistent), MNE_TEST(testParseBVMarkersBasic), MNE_TEST(testParseBVMarkersEmpty), MNE_TEST(testReadBVDataInt16Multiplexed), MNE_TEST(testReadBVDataFloat32Vectorized), MNE_TEST(testReadBVDataUint16), MNE_TEST(testReadBVDataWithRealFile), MNE_TEST(testBrainVisionRoundTrip), MNE_TEST(testReadWriteHptsRoundTrip), MNE_TEST(testReadHptsCategories), MNE_TEST(testReadHptsCoordinateConversion), MNE_TEST(testWriteHptsFormat), MNE_TEST(testReadWriteFifDigRoundTrip), MNE_TEST(testReadHptsEmpty), MNE_TEST(testReadHptsComments), MNE_TEST(testDetectFormatFif), MNE_TEST(testDetectFormatTri), MNE_TEST(testDetectFormatSmf), MNE_TEST(testDetectFormatFreeSurfer), MNE_TEST(testDetectFormatUnknown), MNE_TEST(testTriFileRoundTrip), MNE_TEST(testTriFileIndexing), MNE_TEST(testSmfFileRoundTrip), MNE_TEST(testFifSurfaceRoundTrip), MNE_TEST(testFifSurfaceWithRealBem), MNE_TEST(testConvertTriToSmf), MNE_TEST(testSurfaceWithLargeMesh))
