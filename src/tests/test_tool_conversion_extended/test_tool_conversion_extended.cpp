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
 *           and compare the output with data/conversion_oracle.json, which mne.io.read_raw_ctf,
 *           mne.coreg.fit_matched_points, mne.transforms.get_ras_to_neuromag_trans and mne.Covariance give for the
 *           same inputs. testReadBackWithMnePython then reads the converted files with MNE-Python itself.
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
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>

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

//=============================================================================================================

class TestToolConversionExtended : public QObject
{
    Q_OBJECT

private slots:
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
    void testCtfDig2FiffMatchesNeuromagHeadFrame();
    void testCtfDig2FiffErrors();
    void testMakeCorSetFromMgh();
    void testMakeCorSetFromCorDirectory();
    void testMakeCorSetErrors();
    void testConvertLspcovMatchesMneCovariance();
    void testConvertLspcovErrors();
    void testReadBackWithMnePython();

    void cleanupTestCase();

private:
    /** Runs the tool @p name of the build with @p args; returns its exit code, -1 if it did not finish. */
    int runTool(const QString& name, const QStringList& args, QString* output = nullptr) const;
    /** @return The fixture @p name of data/. */
    static QString dataPath(const QString& name);
    /** @return The path of @p name in the temporary directory. */
    QString outPath(const QString& name) const;

    QString m_sResourcePath;
    QString m_binDir;
    QJsonObject m_oracle;
    QTemporaryDir m_tempDir;
};

//=============================================================================================================

void TestToolConversionExtended::initTestCase()
{
    QString binDir = QCoreApplication::applicationDirPath();
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
    m_binDir = binDir + "/../bin";
    QVERIFY(m_tempDir.isValid());

    QFile oracle(dataPath("conversion_oracle.json"));
    QVERIFY(oracle.open(QIODevice::ReadOnly));
    m_oracle = QJsonDocument::fromJson(oracle.readAll()).object();
    QVERIFY(!m_oracle.isEmpty());
}

//=============================================================================================================
// Additional converter tests
//=============================================================================================================

void TestToolConversionExtended::testCtfChannelMappingAndData()
{
    CtfSensorInfo sensor{};
    qstrncpy(sensor.name, "MLC11", CTF_SENSOR_NAME_SIZE);
    sensor.sensorType = CTF_SEN_TYPE_MEG;
    sensor.nCoils = 2;
    sensor.coils[0] = {1.0, 2.0, 3.0, 0.0, 0.0, 1.0, 0.01};
    sensor.properGain = 2.0;
    sensor.qGain = 5.0;
    sensor.ioGain = 10.0;

    ChannelInfo channel;
    mapCtfToFiff(sensor, channel);
    QCOMPARE(channel.ch_name, std::string("MLC11"));
    QCOMPARE(channel.kind, FIFFV_MEG_CH);
    QCOMPARE(channel.chpos.coil_type, FIFFV_COIL_CTF_GRAD);
    QCOMPARE(channel.chpos.r0, Vector3f(1.0f, 2.0f, 3.0f));

    const QString meg4Path = m_tempDir.filePath("synthetic.meg4");
    QFile meg4(meg4Path);
    QVERIFY(meg4.open(QIODevice::WriteOnly));
    meg4.write("MEG41CP", 8);
    QDataStream stream(&meg4);
    stream.setByteOrder(QDataStream::BigEndian);
    stream << qint32(100) << qint32(-200);
    meg4.close();

    CtfDatasetInfo info;
    info.meg4Path = meg4Path.toStdString();
    info.nChannels = 1;
    info.nSamples = 2;
    info.nTrials = 1;
    info.sensors.push_back(sensor);
    MatrixXd data;
    QVERIFY(readMeg4Data(info, data));
    QCOMPARE(data.rows(), 1);
    QCOMPARE(data.cols(), 2);
    // Calibrated with 1 / (properGain * qGain) as MNE-C and MNE-Python; the I/O gain is not applied
    QCOMPARE(data(0, 0), 10.0);
    QCOMPARE(data(0, 1), -20.0);
}

void TestToolConversionExtended::testKitHeaderLayoutTransformAndData()
{
    const QString sqdPath = m_tempDir.filePath("synthetic.sqd");
    QFile sqd(sqdPath);
    QVERIFY(sqd.open(QIODevice::WriteOnly));
    sqd.resize(KIT_HEADER_SIZE + 12);
    QDataStream stream(&sqd);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream.setFloatingPointPrecision(QDataStream::DoublePrecision);
    sqd.seek(KIT_SYSTEM_ID_OFFSET);
    stream << qint32(1234);
    sqd.seek(KIT_NCHAN_OFFSET);
    stream << qint32(2);
    sqd.seek(KIT_SFREQ_OFFSET);
    stream << 1000.0;
    sqd.seek(KIT_NSAMP_OFFSET);
    stream << qint32(3);
    sqd.seek(KIT_DATA_OFFSET_OFFSET);
    stream << qint32(KIT_HEADER_SIZE);
    sqd.seek(KIT_HEADER_SIZE);
    stream << qint16(1) << qint16(2) << qint16(3)
           << qint16(4) << qint16(5) << qint16(6);
    sqd.close();

    KitDatasetInfo info;
    QVERIFY(parseSqdHeader(sqdPath.toStdString(), info));
    QCOMPARE(info.systemId, 1234);
    QCOMPARE(info.nChannels, 2);
    QCOMPARE(info.nSamples, 3);
    QCOMPARE(info.sfreq, 1000.0);

    const QString sensorPath = m_tempDir.filePath("synthetic.sns");
    QFile sensors(sensorPath);
    QVERIFY(sensors.open(QIODevice::WriteOnly | QIODevice::Text));
    sensors.write("# index x y z ox oy oz\n1 10 20 30 0 0 1\n2 -10 0 40 0 1 0\n");
    sensors.close();
    QVERIFY(readSensorLayout(sensorPath.toStdString(), info));
    QCOMPARE(info.sensors[0].coil.position, Vector3d(0.01, 0.02, 0.03));

    const QString hpiPath = m_tempDir.filePath("synthetic.hpi");
    QFile hpi(hpiPath);
    QVERIFY(hpi.open(QIODevice::WriteOnly | QIODevice::Text));
    hpi.write("0 0 0 10 20 30\n10 0 0 20 20 30\n0 10 0 10 30 30\n");
    hpi.close();
    mne::Transform transform;
    QVERIFY(computeDevHeadTransform(hpiPath.toStdString(), transform));
    QCOMPARE(transform.from, FIFFV_COORD_DEVICE);
    QCOMPARE(transform.to, FIFFV_COORD_HEAD);
    QVERIFY((transform.trans.block<3, 1>(0, 3) - Vector3f(0.01f, 0.02f, 0.03f)).norm() < 1e-6f);

    info.sensors[0].gain = 2.0;
    info.sensors[1].gain = 0.5;
    MatrixXd data;
    QVERIFY(readSqdData(sqdPath.toStdString(), info, data));
    QCOMPARE(data(0, 0), 2.0);
    QCOMPARE(data(1, 0), 1.0);
    QCOMPARE(data(0, 2), 10.0);
    QCOMPARE(data(1, 2), 3.0);
}

namespace
{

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
    const QString mghPath = m_tempDir.filePath("float.mgh");
    const QString mgzPath = m_tempDir.filePath("float.mgz");
    QVERIFY(mne::write_file_bytes(mghPath.toStdString(), mgh).has_value());
    QVERIFY(mne::write_file_bytes(mgzPath.toStdString(), gzipStored(mgh)).has_value());

    const std::vector<unsigned char> expected = {0, 100, 254, 255};
    for (const QString& path : {mghPath, mgzPath}) {
        std::vector<std::vector<unsigned char>> slices;
        int width = 0, height = 0, nslice = 0;
        QVERIFY2(readMghVolume(path.toStdString(), slices, width, height, nslice), qPrintable(path));
        QCOMPARE(width, 2);
        QCOMPARE(height, 2);
        QCOMPARE(nslice, 1);
        QVERIFY(slices.size() == 1 && slices[0] == expected);
    }
}

//=============================================================================================================

void TestToolConversionExtended::testWriteCorDescription()
{
    const std::vector<std::vector<unsigned char>> slices = {{0, 1, 2, 3}};
    const QString outputPath = m_tempDir.filePath("cor-description.fif");
    QVERIFY(writeMriDescription(outputPath.toStdString(), slices, 2, 2, 1));
    QVERIFY(QFileInfo(outputPath).size() > 0);
}

void TestToolConversionExtended::testParseLspMatrix()
{
    std::istringstream validStream("; covariance\n((1 2) (2 4))\n");
    MatrixXd matrix;
    QVERIFY(parseLspMatrix(validStream, matrix));
    QCOMPARE(matrix.rows(), 2);
    QCOMPARE(matrix.cols(), 2);
    QCOMPARE(matrix(0, 1), 2.0);
    QCOMPARE(matrix(1, 1), 4.0);

    std::istringstream invalidStream("((1 2 3) (4 5))\n");
    QVERIFY(!parseLspMatrix(invalidStream, matrix));
}

void TestToolConversionExtended::testParseCtfMarkers()
{
    const QString markerPath = m_tempDir.filePath("MarkerFile.mrk");
    QFile markerFile(markerPath);
    QVERIFY(markerFile.open(QIODevice::WriteOnly | QIODevice::Text));
    markerFile.write(
        "MARKER CLASSIFICATION\nNAME: auditory\nCLASSID: 7\nNUMBER OF MARKERS: 2\n"
        "LIST OF MARKERS:\nTRIAL NUMBER TIME\n12 0.1\n34 0.2\n"
        "MARKER CLASSIFICATION\nNAME: visual\nCLASSID: 9\nNUMBER OF MARKERS: 1\n"
        "LIST OF MARKERS:\nTRIAL NUMBER TIME\n56 0.3\n");
    markerFile.close();

    const std::vector<CtfMarker> markers = parseCtfMarkers(markerPath.toStdString());
    QCOMPARE(std::ssize(markers), 2);
    QCOMPARE(markers[0].name, std::string("auditory"));
    QCOMPARE(markers[0].eventId, 7);
    QCOMPARE(std::ssize(markers[0].samples), 2);
    QCOMPARE(markers[0].samples[1].trial, 34);
    QCOMPARE(markers[0].samples[1].time, 0.2);
    QCOMPARE(std::ssize(markers[1].samples), 1);
    QCOMPARE(markers[1].samples[0].trial, 56);
    QCOMPARE(markers[1].samples[0].time, 0.3);
}

//=============================================================================================================
// CTF digitizer tests
//=============================================================================================================

void TestToolConversionExtended::testReadCtfDigBasic()
{
    // Create a CTF digitizer text file (coordinates in cm)
    QString digPath = m_tempDir.path() + "/test.pos";
    QFile file(digPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&file);
    // Nasion, LPA, RPA (first 3 points are fiducials)
    out << "0.0 8.0 0.0\n"  // Nasion (cm)
        << "-7.0 0.0 0.0\n" // LPA
        << "7.0 0.0 0.0\n"  // RPA
        << "0.0 5.0 5.0\n"  // Extra point
        << "1.0 2.0 3.0\n"; // Extra point
    file.close();

    std::vector<CtfDigPoint> points = readCtfDig(digPath.toStdString(), true);
    QCOMPARE(std::ssize(points), 5);
    // First 3 should be fiducials
    QCOMPARE(points[0].kind, FIFFV_POINT_CARDINAL);
    QCOMPARE(points[1].kind, FIFFV_POINT_CARDINAL);
    QCOMPARE(points[2].kind, FIFFV_POINT_CARDINAL);
    // Remaining are extra
    QCOMPARE(points[3].kind, FIFFV_POINT_EXTRA);
}

void TestToolConversionExtended::testReadCtfDigFiducials()
{
    QString digPath = m_tempDir.path() + "/fids.pos";
    QFile file(digPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&file);
    out << "0.0 10.0 0.0\n"
        << "-8.0 0.0 0.0\n"
        << "8.0 0.0 0.0\n";
    file.close();

    // The fiducials get their FIFF identifiers with and without --numfids
    for (const bool numFids : {true, false}) {
        std::vector<CtfDigPoint> points = readCtfDig(digPath.toStdString(), numFids);
        QCOMPARE(std::ssize(points), 3);
        QCOMPARE(points[0].ident, FIFFV_POINT_NASION);
        QCOMPARE(points[1].ident, FIFFV_POINT_LPA);
        QCOMPARE(points[2].ident, FIFFV_POINT_RPA);
    }
}

void TestToolConversionExtended::testReadCtfDigCoordConversion()
{
    // CTF coordinates in cm, internal storage in meters
    QString digPath = m_tempDir.path() + "/cm2m.pos";
    QFile file(digPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&file);
    out << "10.0 20.0 30.0\n"
        << "-5.0 0.0 0.0\n"
        << "5.0 0.0 0.0\n";
    file.close();

    std::vector<CtfDigPoint> points = readCtfDig(digPath.toStdString(), true);
    QVERIFY(!points.empty());
    // 10 cm = 0.10 m
    QVERIFY(qAbs(points[0].r[0] - 0.10f) < 1e-4f);
    QVERIFY(qAbs(points[0].r[1] - 0.20f) < 1e-4f);
    QVERIFY(qAbs(points[0].r[2] - 0.30f) < 1e-4f);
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
    QVERIFY(computeHeadTransform(nasion, lpa, rpa, trans));

    // Transform should be close to identity for aligned fiducials
    // The origin should be between LPA and RPA
    QVERIFY(trans.determinant() > 0.0f); // Right-handed

    // Apply to nasion → should be on +X axis in head coordinates
    Vector4f nasHead = trans * Vector4f(nasion.r[0], nasion.r[1], nasion.r[2], 1.0f);
    // Nasion should be positive on some axis
    QVERIFY(nasHead.head<3>().norm() > 0.0f);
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
    QVERIFY(computeHeadTransform(nasion, lpa, rpa, trans));

    // Rotation component (3x3 upper-left) should be orthogonal
    Matrix3f R = trans.block<3, 3>(0, 0);
    Matrix3f RtR = R.transpose() * R;
    Matrix3f I = Matrix3f::Identity();
    QVERIFY((RtR - I).norm() < 1e-4f);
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
    QVERIFY(computeHeadTransform(nasion, lpa, rpa, trans));
    // Should still produce orthogonal rotation
    Matrix3f R = trans.block<3, 3>(0, 0);
    QVERIFY(qAbs(R.determinant() - 1.0f) < 1e-3f);
}

//=============================================================================================================
// Tufts converter tests
//=============================================================================================================

void TestToolConversionExtended::testReadElpFileBasic()
{
    // Create an ELP file (electrode position file)
    QString elpPath = m_tempDir.path() + "/test.elp";
    QFile file(elpPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&file);
    out << "3\n"
        << "Fp1\t-3.0\t5.0\t8.0\n"
        << "Fp2\t3.0\t5.0\t8.0\n"
        << "Cz\t0.0\t0.0\t10.0\n";
    file.close();

    MatrixX3f positions;
    StringList names;
    QVERIFY(readElpFile(elpPath.toStdString(), positions, names));
    QCOMPARE(std::ssize(names), 3);
    QCOMPARE(names[0], std::string("Fp1"));
    QCOMPARE(names[2], std::string("Cz"));
    QCOMPARE(positions.rows(), (Eigen::Index)3);
}

void TestToolConversionExtended::testReadElpFileCoordinates()
{
    QString elpPath = m_tempDir.path() + "/coords.elp";
    QFile file(elpPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&file);
    out << "1\n"
        << "TestCh\t10.5\t20.3\t30.7\n";
    file.close();

    MatrixX3f positions;
    StringList names;
    QVERIFY(readElpFile(elpPath.toStdString(), positions, names));
    QCOMPARE(positions.rows(), (Eigen::Index)1);
    // readElpFile converts mm to meters (x0.001)
    QVERIFY(qAbs(positions(0, 0) - 10.5f * 0.001f) < 0.001f);
    QVERIFY(qAbs(positions(0, 1) - 20.3f * 0.001f) < 0.001f);
    QVERIFY(qAbs(positions(0, 2) - 30.7f * 0.001f) < 0.001f);
}

void TestToolConversionExtended::testReadCalibrationBasic()
{
    QString calPath = m_tempDir.path() + "/test.cal";
    QFile file(calPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&file);
    out << "1.5\n"
        << "2.0\n"
        << "0.5\n";
    file.close();

    VectorXf cals;
    QVERIFY(readCalibration(calPath.toStdString(), cals));
    QCOMPARE(cals.size(), (Eigen::Index)3);
    QVERIFY(qAbs(cals(0) - 1.5f) < 0.01f);
    QVERIFY(qAbs(cals(1) - 2.0f) < 0.01f);
    QVERIFY(qAbs(cals(2) - 0.5f) < 0.01f);
}

void TestToolConversionExtended::testReadCalibrationValues()
{
    // Test with various calibration values including very small
    QString calPath = m_tempDir.path() + "/precise.cal";
    QFile file(calPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&file);
    out << "1e-6\n"
        << "3.14159\n";
    file.close();

    VectorXf cals;
    QVERIFY(readCalibration(calPath.toStdString(), cals));
    QCOMPARE(cals.size(), (Eigen::Index)2);
    QVERIFY(cals(0) > 0);
    QVERIFY(qAbs(cals(1) - 3.14159f) < 0.001f);
}

//=============================================================================================================
// Tool runs against the MNE-Python oracle
//=============================================================================================================

int TestToolConversionExtended::runTool(const QString& name, const QStringList& args, QString* output) const
{
    QString path = m_binDir + "/" + name;
#ifdef Q_OS_WIN
    path += ".exe";
#endif
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(path, args);
    if (!process.waitForFinished(30000) || process.exitStatus() != QProcess::NormalExit)
        return -1;
    if (output)
        *output = QString::fromUtf8(process.readAll());
    return process.exitCode();
}

QString TestToolConversionExtended::dataPath(const QString& name)
{
    return QStringLiteral(TOOL_DATA_DIR "/") + name;
}

QString TestToolConversionExtended::outPath(const QString& name) const
{
    return m_tempDir.filePath(name);
}

namespace
{

/** @return A JSON array of arrays of numbers as a matrix. */
MatrixXd jsonMatrix(const QJsonValue& value)
{
    const QJsonArray rows = value.toArray();
    const qsizetype cols = rows.isEmpty() ? 0 : rows.first().toArray().size();
    MatrixXd matrix(rows.size(), cols);
    for (qsizetype i = 0; i < rows.size(); ++i) {
        const QJsonArray row = rows[i].toArray();
        for (qsizetype j = 0; j < cols; ++j)
            matrix(i, j) = row[j].toDouble();
    }
    return matrix;
}

/** @return A JSON array of numbers as a vector. */
VectorXd jsonVector(const QJsonValue& value)
{
    const QJsonArray items = value.toArray();
    VectorXd vector(items.size());
    for (qsizetype i = 0; i < items.size(); ++i)
        vector(i) = items[i].toDouble();
    return vector;
}

/** @return A JSON array of strings. */
StringList jsonStrings(const QJsonValue& value)
{
    const QJsonArray items = value.toArray();
    StringList strings;
    strings.reserve(static_cast<std::size_t>(items.size()));
    for (const auto& item : items)
        strings.push_back(item.toString().toStdString());
    return strings;
}

/** Writes @p text to @p path. */
bool writeText(const QString& path, const QByteArray& text)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(text) == text.size();
}

/** @return The calibrated data of a raw FIFF file. */
MatrixXd readRawData(const QString& path, Info& info)
{
    Raw raw = read_raw_fif(path.toStdString()).value();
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

bool readMriSet(const QString& path, MriSet& set)
{
    auto stream = FiffStream::open(path.toStdString());
    if (!stream)
        return false;
    const auto nodes = stream->dirtree()->dir_tree_find(FIFFB_MRI);
    if (nodes.size() != 1)
        return false;
    for (const FiffDirEntry& entry : nodes[0]->dir) {
        const std::optional<FiffTag> tag = stream->read_tag(entry.pos);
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

/** @return The lines "sample 0 id" of an event text file as (sample, id) pairs. */
std::vector<std::array<int, 2>> readEventText(const QString& path)
{
    std::vector<std::array<int, 2>> events;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return events;
    const QList<QByteArray> lines = file.readAll().split('\n');
    events.reserve(static_cast<std::size_t>(lines.size()));
    for (const QByteArray& line : lines) {
        const QList<QByteArray> parts = line.simplified().split(' ');
        if (parts.size() == 3)
            events.push_back({parts[0].toInt(), parts[2].toInt()});
    }
    return events;
}

} // namespace

//=============================================================================================================

void TestToolConversionExtended::testCtf2FiffMatchesReadRawCtf()
{
    // synth.ds: two trials of seven channels with every sensor type, a filter, a run description and one
    // compensation record in the res4 layout; the oracle is mne.io.read_raw_ctf on the same dataset
    const QJsonObject ctf = m_oracle["ctf"].toObject();
    QString log;
    QCOMPARE(runTool("mne_ctf2fiff", {"--ds", dataPath("synth.ds"), "--out", outPath("ctf_raw.fif")}, &log), 0);

    Info info;
    const MatrixXd data = readRawData(outPath("ctf_raw.fif"), info);
    QCOMPARE(static_cast<double>(info.sfreq), ctf["sfreq"].toDouble());
    QVERIFY(info.ch_names == jsonStrings(ctf["ch_names"]));
    const MatrixXd expected = jsonMatrix(ctf["data"]);
    QCOMPARE(static_cast<qint64>(data.cols()), ctf["n_times"].toInteger());
    // float32 samples; the oracle is double
    QVERIFY2(allClose(data, expected, 1e-6, 1e-20), qPrintable(log));

    const MatrixXd r0 = jsonMatrix(ctf["r0"]);
    const MatrixXd ez = jsonMatrix(ctf["ez"]);
    for (int c = 0; c < info.nchan; ++c) {
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(c)];
        QCOMPARE(ch.kind, ctf["kinds"].toArray()[c].toInt());
        QCOMPARE(ch.chpos.coil_type, ctf["coil_types"].toArray()[c].toInt());
        QCOMPARE(ch.unit, ctf["units"].toArray()[c].toInt());
        // The coil location stays in the CTF device frame (read_raw_ctf moves it to the Neuromag device frame)
        QVERIFY((ch.chpos.r0.cast<double>() - r0.row(c).transpose()).norm() < 1e-7);
        QVERIFY((ch.chpos.ez.cast<double>() - ez.row(c).transpose()).norm() < 1e-7);
    }
}

void TestToolConversionExtended::testCtf2FiffErrors()
{
    QCOMPARE(runTool("mne_ctf2fiff", {"--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_ctf2fiff", {"--ds", dataPath("synth.ds")}), 1);
    QCOMPARE(runTool("mne_ctf2fiff", {"--ds", outPath("missing.ds"), "--out", outPath("x.fif")}), 1);

    // A dataset without res4, one without meg4 and one with a truncated res4
    QDir temp(m_tempDir.path());
    QVERIFY(temp.mkpath("empty.ds") && temp.mkpath("nomeg4.ds") && temp.mkpath("short.ds"));
    QVERIFY(QFile::copy(dataPath("synth.ds/synth.res4"), outPath("nomeg4.ds/nomeg4.res4")));
    QVERIFY(writeText(outPath("nomeg4.ds/.hidden.meg4"), "MEG41CP"));
    QVERIFY(writeText(outPath("short.ds/short.res4"), "MEG42RS"));
    QVERIFY(QFile::copy(dataPath("synth.ds/synth.meg4"), outPath("short.ds/short.meg4")));
    QCOMPARE(runTool("mne_ctf2fiff", {"--ds", outPath("empty.ds"), "--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_ctf2fiff", {"--ds", outPath("nomeg4.ds"), "--out", outPath("x.fif")}), 1);
    QString log;
    QCOMPARE(runTool("mne_ctf2fiff", {"--ds", outPath("short.ds"), "--out", outPath("x.fif")}, &log), 1);
    QVERIFY2(log.contains("Invalid res4 header"), qPrintable(log));

    // An output that cannot be created
    QCOMPARE(runTool("mne_ctf2fiff", {"--ds", dataPath("synth.ds"), "--out", outPath("no/such/dir/x.fif")}), 1);
}

//=============================================================================================================

void TestToolConversionExtended::testConvertCtfMarkersMatchesReadRawCtf()
{
    // The events of the read_raw_ctf annotations of synth.ds: trial * samples per trial + pre-trigger + time * sfreq
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--ds", dataPath("synth.ds"), "--out", outPath("ctf-eve.txt")}), 0);
    const std::vector<std::array<int, 2>> events = readEventText(outPath("ctf-eve.txt"));
    const QJsonArray expected = m_oracle["ctf_markers"].toObject()["events"].toArray();
    QCOMPARE(static_cast<qsizetype>(events.size()), expected.size());
    for (qsizetype i = 0; i < expected.size(); ++i) {
        QCOMPARE(events[static_cast<std::size_t>(i)][0], expected[i].toArray()[0].toInt());
        QCOMPARE(events[static_cast<std::size_t>(i)][1], expected[i].toArray()[1].toInt());
    }

    // --markers with --ds reads the same file explicitly
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--markers", dataPath("synth.ds/MarkerFile.mrk"), "--ds", dataPath("synth.ds") + "/", "--out", outPath("ctf-eve2.txt")}),
             0);
    QVERIFY(readEventText(outPath("ctf-eve2.txt")) == events);
}

void TestToolConversionExtended::testConvertCtfMarkersSfreqAndErrors()
{
    // Continuous data: --sfreq alone; one malformed sample line is skipped
    const QString continuous = outPath("continuous.mrk");
    QVERIFY(writeText(continuous, "MARKER CLASSIFICATION\nNAME: blink\nCLASSID: 4\nNUMBER OF MARKERS: 3\n"
                                  "LIST OF MARKERS:\nTRIAL NUMBER TIME\n+0 +0.25\nbad line\n0 1.004\n"));
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--markers", continuous, "--sfreq", "1000", "--out", outPath("c-eve.txt")}), 0);
    const std::vector<std::array<int, 2>> events = readEventText(outPath("c-eve.txt"));
    QVERIFY(events == (std::vector<std::array<int, 2>>{{250, 4}, {1004, 4}}));

    // Markers of a later trial need the samples per trial of --ds
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--markers", dataPath("synth.ds/MarkerFile.mrk"), "--sfreq", "600", "--out", outPath("x-eve.txt")}),
             1);
    // No sampling frequency, no markers, no input, no output, unreadable res4, unwritable output
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--markers", continuous, "--out", outPath("x-eve.txt")}), 1);
    QVERIFY(writeText(outPath("none.mrk"), "NAME: empty\nCLASSID: 1\n"));
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--markers", outPath("none.mrk"), "--sfreq", "100", "--out", outPath("x-eve.txt")}), 1);
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--markers", outPath("missing.mrk"), "--sfreq", "100", "--out", outPath("x-eve.txt")}), 1);
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--out", outPath("x-eve.txt")}), 1);
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--markers", continuous}), 1);
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--ds", outPath("missing.ds"), "--out", outPath("x-eve.txt")}), 1);
    QCOMPARE(runTool("mne_convert_ctf_markers", {"--markers", continuous, "--sfreq", "100", "--out", outPath("no/such/dir/x-eve.txt")}),
             1);
}

//=============================================================================================================

void TestToolConversionExtended::testKit2FiffMatchesOracle()
{
    const QJsonObject kit = m_oracle["kit"].toObject();
    QString log;
    QCOMPARE(runTool("mne_kit2fiff", {"--sqd", dataPath("synth.sqd"), "--sns", dataPath("synth.sns"), "--hpi", dataPath("synth.hpi"), "--stim", "161,-1,999", "--out", outPath("kit_raw.fif")},
                     &log),
             0);
    QVERIFY2(log.contains("system=4321"), qPrintable(log));

    Info info;
    const MatrixXd data = readRawData(outPath("kit_raw.fif"), info);
    QCOMPARE(static_cast<double>(info.sfreq), kit["sfreq"].toDouble());
    QCOMPARE(info.nchan, 162);
    QCOMPARE(info.ch_names.front(), std::string("MEG 001"));
    QCOMPARE(info.ch_names.back(), std::string("MEG 162"));
    QVERIFY(allClose(data, jsonMatrix(kit["data"]), 0.0, 0.0));

    // The first 160 channels are MEG, then MISC; the layout makes 161 (1-based) MEG and --stim 161 (0-based) STIM
    QCOMPARE(info.chs[0].kind, FIFFV_MEG_CH);
    QCOMPARE(info.chs[0].chpos.coil_type, FIFFV_COIL_KIT_GRAD);
    QCOMPARE(info.chs[159].kind, FIFFV_MEG_CH);
    QCOMPARE(info.chs[160].kind, FIFFV_MEG_CH);
    QCOMPARE(info.chs[161].kind, FIFFV_STIM_CH);
    const QJsonObject sensors = kit["sensors"].toObject();
    for (auto it = sensors.begin(); it != sensors.end(); ++it) {
        const VectorXd expected = jsonVector(it.value());
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(it.key().toInt() - 1)];
        QVERIFY((ch.chpos.r0.cast<double>() - expected.head<3>()).norm() < 1e-7);
        QVERIFY((ch.chpos.ez.cast<double>() - expected.tail<3>()).norm() < 1e-7);
    }

    // The device-to-head transform of the HPI pairs is the one mne.coreg.fit_matched_points fits
    QCOMPARE(info.dev_head_t.from, FIFFV_COORD_DEVICE);
    QCOMPARE(info.dev_head_t.to, FIFFV_COORD_HEAD);
    const MatrixXd trans = info.dev_head_t.trans.cast<double>();
    QVERIFY(allClose(trans, jsonMatrix(kit["dev_head_t"]), 0.0, 1e-6));
    QVERIFY(allClose(info.dev_head_t.invtrans.cast<double>(), trans.inverse(), 0.0, 1e-6));
}

void TestToolConversionExtended::testKit2FiffOptionsAndErrors()
{
    // Without a layout every channel above 160 is MISC; too few HPI points or a missing HPI file keep the identity
    QVERIFY(writeText(outPath("two.hpi"), "0 0 0 1 1 1\n10 0 0 11 1 1\n"));
    for (const QString& hpi : {outPath("two.hpi"), outPath("missing.hpi")}) {
        QCOMPARE(runTool("mne_kit2fiff", {"--sqd", dataPath("synth.sqd"), "--hpi", hpi, "--out", outPath("kit2_raw.fif")}), 0);
        Info info;
        readRawData(outPath("kit2_raw.fif"), info);
        QCOMPARE(info.chs[160].kind, FIFFV_MISC_CH);
        QCOMPARE(info.chs[161].kind, FIFFV_MISC_CH);
        QVERIFY(info.dev_head_t.trans.isIdentity());
    }

    // A header whose samples do not fit in the file (as with KIT/Ricoh files of the directory layout) is rejected
    QFile sqd(dataPath("synth.sqd"));
    QVERIFY(sqd.open(QIODevice::ReadOnly));
    QVERIFY(writeText(outPath("truncated.sqd"), sqd.read(KIT_HEADER_SIZE + 100)));
    QString log;
    QCOMPARE(runTool("mne_kit2fiff", {"--sqd", outPath("truncated.sqd"), "--out", outPath("x.fif")}, &log), 1);
    QVERIFY2(log.contains("Unsupported SQD header"), qPrintable(log));

    QCOMPARE(runTool("mne_kit2fiff", {"--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_kit2fiff", {"--sqd", dataPath("synth.sqd")}), 1);
    QCOMPARE(runTool("mne_kit2fiff", {"--sqd", outPath("missing.sqd"), "--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_kit2fiff", {"--sqd", dataPath("synth.sqd"), "--sns", outPath("missing.sns"), "--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_kit2fiff", {"--sqd", dataPath("synth.sqd"), "--out", outPath("no/such/dir/x.fif")}), 1);
}

//=============================================================================================================

void TestToolConversionExtended::testTufts2FiffMatchesOracle()
{
    // 250 samples at 10 Hz: three 10 s buffers; the data read back is the A/D value times the calibration
    const QJsonObject tufts = m_oracle["tufts"].toObject();
    QCOMPARE(runTool("mne_tufts2fiff", {"--raw", dataPath("synth.tufts"), "--cal", dataPath("synth.cal"), "--elp", dataPath("synth.elp"), "--out", outPath("tufts_raw.fif")}),
             0);

    Info info;
    const MatrixXd data = readRawData(outPath("tufts_raw.fif"), info);
    QCOMPARE(static_cast<double>(info.sfreq), tufts["sfreq"].toDouble());
    QVERIFY(info.ch_names == jsonStrings(tufts["names"]));
    QVERIFY(allClose(data, jsonMatrix(tufts["data"]), 1e-6, 0.0));

    const MatrixXd positions = jsonMatrix(tufts["positions"]);
    const VectorXd cals = jsonVector(tufts["cals"]);
    QCOMPARE(static_cast<Index>(info.dig.size()), positions.rows());
    for (int k = 0; k < positions.rows(); ++k) {
        const ChannelInfo& ch = info.chs[static_cast<std::size_t>(k)];
        QCOMPARE(ch.kind, FIFFV_EEG_CH);
        QVERIFY(std::abs(ch.cal - cals(k)) <= 1e-6 * cals(k));
        QVERIFY((ch.chpos.r0.cast<double>() - positions.row(k).transpose()).norm() < 1e-7);
        const DigPoint& dig = info.dig[static_cast<std::size_t>(k)];
        QCOMPARE(dig.kind, k < 3 ? FIFFV_POINT_CARDINAL : FIFFV_POINT_EEG);
        QVERIFY((Vector3d(dig.r[0], dig.r[1], dig.r[2]) - positions.row(k).transpose()).norm() < 1e-7);
    }
}

void TestToolConversionExtended::testTufts2FiffDefaultsAndErrors()
{
    // Without calibration and positions: unit calibration and generated names; --sfreq overrides the header
    QCOMPARE(runTool("mne_tufts2fiff", {"--raw", dataPath("synth.tufts"), "--sfreq", "20", "--out", outPath("tufts2_raw.fif")}), 0);
    Info info;
    const MatrixXd data = readRawData(outPath("tufts2_raw.fif"), info);
    QCOMPARE(info.sfreq, 20.0f);
    QCOMPARE(info.ch_names.front(), std::string("EEG001"));
    const MatrixXd calibrated = jsonMatrix(m_oracle["tufts"].toObject()["data"]);
    const VectorXd cals = jsonVector(m_oracle["tufts"].toObject()["cals"]);
    QVERIFY(allClose(data, cals.cwiseInverse().asDiagonal() * calibrated, 1e-6, 1e-9));

    // A header with a zero sampling period falls back to 250 Hz
    QFile header(dataPath("synth.tufts"));
    QVERIFY(header.open(QIODevice::ReadOnly));
    QByteArray bytes = header.readAll();
    bytes[8] = 0;
    bytes[9] = 0;
    QVERIFY(writeText(outPath("noperiod.tufts"), bytes));
    QCOMPARE(runTool("mne_tufts2fiff", {"--raw", outPath("noperiod.tufts"), "--cal", outPath("missing.cal"), "--elp", outPath("missing.elp"), "--out", outPath("tufts3_raw.fif")}),
             0);
    readRawData(outPath("tufts3_raw.fif"), info);
    QCOMPARE(info.sfreq, 250.0f);

    QCOMPARE(runTool("mne_tufts2fiff", {"--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_tufts2fiff", {"--raw", dataPath("synth.tufts")}), 1);
    QCOMPARE(runTool("mne_tufts2fiff", {"--raw", outPath("missing.tufts"), "--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_tufts2fiff", {"--raw", dataPath("synth.tufts"), "--out", outPath("no/such/dir/x.fif")}), 1);
}

//=============================================================================================================

void TestToolConversionExtended::testCtfDig2FiffMatchesNeuromagHeadFrame()
{
    // The head frame of the fiducials is the one of mne.transforms.get_ras_to_neuromag_trans
    const QJsonObject dig = m_oracle["ctf_dig"].toObject();
    const MatrixXd head = jsonMatrix(dig["head"]);
    for (const QStringList& extra : {QStringList{}, QStringList{"--numfids"}}) {
        QCOMPARE(runTool("mne_ctf_dig2fiff", QStringList{"--ctf", dataPath("synth_dig.txt"), "--fif", outPath("synth-dig.fif"), "--hpts", outPath("dig.hpts")} + extra),
                 0);

        auto points = read_dig_fif(path_from_utf8(outPath("synth-dig.fif").toStdString()));
        QVERIFY(points);
        QCOMPARE(static_cast<Index>(points->size()), head.rows());
        for (int k = 0; k < head.rows(); ++k) {
            const DigPoint& point = (*points)[static_cast<std::size_t>(k)];
            QCOMPARE(point.kind, dig["kinds"].toArray()[k].toInt());
            QCOMPARE(point.ident, dig["idents"].toArray()[k].toInt());
            QCOMPARE(point.coord_frame, FIFFV_COORD_HEAD);
            QVERIFY((Vector3d(point.r[0], point.r[1], point.r[2]) - head.row(k).transpose()).norm() < 1e-6);
        }

        // hpts: category, identifier and millimetres with one decimal
        QFile hpts(outPath("dig.hpts"));
        QVERIFY(hpts.open(QIODevice::ReadOnly | QIODevice::Text));
        const QStringList lines = QString::fromUtf8(hpts.readAll()).split('\n', Qt::SkipEmptyParts);
        QCOMPARE(static_cast<Index>(lines.size()), head.rows());
        for (int k = 0; k < head.rows(); ++k) {
            const QStringList parts = lines[k].split(' ');
            QCOMPARE(parts.size(), 5);
            QCOMPARE(parts[0], QString(k < 3 ? "cardinal" : "extra"));
            QCOMPARE(parts[1].toInt(), dig["idents"].toArray()[k].toInt());
            for (int j = 0; j < 3; ++j)
                QVERIFY(std::abs(parts[2 + j].toDouble() - 1000.0 * head(k, j)) <= 0.05 + 1e-3);
        }
    }
}

void TestToolConversionExtended::testCtfDig2FiffErrors()
{
    QVERIFY(writeText(outPath("two.txt"), "1 2 3\n4 5 6\n"));
    QCOMPARE(runTool("mne_ctf_dig2fiff", {"--fif", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_ctf_dig2fiff", {"--ctf", dataPath("synth_dig.txt")}), 1);
    QCOMPARE(runTool("mne_ctf_dig2fiff", {"--ctf", outPath("two.txt"), "--fif", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_ctf_dig2fiff", {"--ctf", outPath("missing.txt"), "--fif", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_ctf_dig2fiff", {"--ctf", dataPath("synth_dig.txt"), "--fif", outPath("no/such/dir/x.fif")}), 1);
    QCOMPARE(runTool("mne_ctf_dig2fiff", {"--ctf", dataPath("synth_dig.txt"), "--hpts", outPath("no/such/dir/x.hpts")}), 1);
}

//=============================================================================================================

void TestToolConversionExtended::testMakeCorSetFromMgh()
{
    // Every voxel type, clipped to [0, 255]; the transform is FreeSurfer's vox2ras-tkr of a COR volume, in m
    const QJsonObject mgh = m_oracle["mgh"].toObject();
    const MatrixXd vox2mri = jsonMatrix(m_oracle["cor"].toObject()["vox2mri"]);
    const QStringList inputs = {"uchar.mgh", "int.mgh", "float.mgh", "short.mgh", "float.mgz"};
    for (const QString& input : inputs) {
        const QString out = input == "uchar.mgh" ? outPath("cor.fif") : outPath("cor-" + input + ".fif");
        QCOMPARE(runTool("mne_make_cor_set", {"--mgh", dataPath(input), "--out", out}), 0);
        MriSet set;
        QVERIFY2(readMriSet(out, set), qPrintable(input));
        const QJsonObject expected = mgh[input.section('.', 0, 0)].toObject();
        const QJsonArray shape = expected["shape"].toArray();
        QCOMPARE(set.width, shape[0].toInt());
        QCOMPARE(set.height, shape[1].toInt());
        QCOMPARE(set.depth, shape[2].toInt());
        QCOMPARE(set.encoding, 1);
        QCOMPARE(static_cast<qint64>(set.slices.size()), shape[2].toInteger());
        for (std::size_t k = 0; k < set.slices.size(); ++k) {
            const QJsonArray slice = expected["slices"].toArray()[static_cast<qsizetype>(k)].toArray();
            QCOMPARE(static_cast<qsizetype>(set.slices[k].size()), slice.size());
            for (qsizetype i = 0; i < slice.size(); ++i)
                QCOMPARE(static_cast<int>(set.slices[k][static_cast<std::size_t>(i)]), slice[i].toInt());
        }
        QCOMPARE(set.trans.from, FIFFV_MNE_COORD_MRI_VOXEL);
        QCOMPARE(set.trans.to, FIFFV_COORD_MRI);
        QVERIFY(allClose(set.trans.trans.cast<double>(), vox2mri, 0.0, 1e-7));
        QVERIFY(allClose(set.trans.invtrans.cast<double>(), vox2mri.inverse(), 0.0, 1e-4));
    }
}

void TestToolConversionExtended::testMakeCorSetFromCorDirectory()
{
    // 256 COR-nnn slices of 256 x 256 bytes; slice k holds (k + row + column) % 256
    QDir temp(m_tempDir.path());
    QVERIFY(temp.mkpath("cor"));
    QByteArray slice(256 * 256, '\0');
    for (int k = 0; k < 256; ++k) {
        for (int i = 0; i < slice.size(); ++i)
            slice[i] = static_cast<char>((k + i / 256 + i % 256) % 256);
        QVERIFY(writeText(outPath(QString("cor/COR-%1").arg(k + 1, 3, 10, QChar('0'))), slice));
    }
    QCOMPARE(runTool("mne_make_cor_set", {"--dir", outPath("cor"), "--out", outPath("cor-dir.fif")}), 0);
    MriSet set;
    QVERIFY(readMriSet(outPath("cor-dir.fif"), set));
    QCOMPARE(set.width, 256);
    QCOMPARE(set.height, 256);
    QCOMPARE(set.depth, 256);
    QCOMPARE(std::ssize(set.slices), 256);
    for (const int k : {0, 17, 255}) {
        const std::vector<unsigned char>& pixels = set.slices[static_cast<std::size_t>(k)];
        QCOMPARE(std::ssize(pixels), 256 * 256);
        for (const int i : {0, 1, 256, 65535})
            QCOMPARE(static_cast<int>(pixels[static_cast<std::size_t>(i)]), (k + i / 256 + i % 256) % 256);
    }
    // Voxel (128, 128, 128) is the origin of the surface RAS
    const Vector4f center = set.trans.trans * Vector4f(128.0f, 128.0f, 128.0f, 1.0f);
    QVERIFY(center.head<3>().norm() < 1e-6f);

    // A truncated slice and a missing one
    QVERIFY(writeText(outPath("cor/COR-200"), "short"));
    QCOMPARE(runTool("mne_make_cor_set", {"--dir", outPath("cor"), "--out", outPath("x.fif")}), 1);
    QVERIFY(QFile::remove(outPath("cor/COR-200")));
    QCOMPARE(runTool("mne_make_cor_set", {"--dir", outPath("cor"), "--out", outPath("x.fif")}), 1);
}

void TestToolConversionExtended::testMakeCorSetErrors()
{
    // MRI_LONG voxels and format version 2 are not supported
    QCOMPARE(runTool("mne_make_cor_set", {"--mgh", dataPath("long.mgh"), "--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_make_cor_set", {"--mgh", dataPath("version2.mgh"), "--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_make_cor_set", {"--mgh", outPath("missing.mgh"), "--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_make_cor_set", {"--out", outPath("x.fif")}), 1);
    QCOMPARE(runTool("mne_make_cor_set", {"--mgh", dataPath("uchar.mgh")}), 1);
    QCOMPARE(runTool("mne_make_cor_set", {"--mgh", dataPath("uchar.mgh"), "--out", outPath("no/such/dir/x.fif")}), 1);
}

//=============================================================================================================

void TestToolConversionExtended::testConvertLspcovMatchesMneCovariance()
{
    // lspcov.lsp is the MNE-C LISP array #2A((...)); the oracle is the same matrix saved by mne.Covariance
    QCOMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--meas", dataPath("lspcov-meas-raw.fif"), "--out", outPath("lspcov-cov.fif"), "--outasc", outPath("lspcov.txt")}),
             0);
    const Covariance cov = read_cov(path_from_utf8(outPath("lspcov-cov.fif").toStdString())).value();
    const Covariance expected = read_cov(path_from_utf8(dataPath("lspcov-expected-cov.fif").toStdString())).value();
    QCOMPARE(cov.kind, expected.kind);
    QCOMPARE(cov.dim, expected.dim);
    QCOMPARE(cov.diag, expected.diag);
    QCOMPARE(cov.nfree, expected.nfree);
    QVERIFY(cov.names == expected.names);
    QVERIFY(cov.names == jsonStrings(m_oracle["lspcov"].toObject()["names"]));
    QVERIFY(allClose(cov.data, expected.data, 1e-12, 0.0));

    // The text output: two comment lines, then the matrix
    QFile text(outPath("lspcov.txt"));
    QVERIFY(text.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList lines = QString::fromUtf8(text.readAll()).split('\n', Qt::SkipEmptyParts);
    QCOMPARE(lines.size(), static_cast<qsizetype>(2 + expected.dim));
    for (int i = 0; i < expected.dim; ++i) {
        const QStringList values = lines[2 + i].split('\t');
        QCOMPARE(values.size(), expected.dim);
        for (int j = 0; j < expected.dim; ++j)
            QVERIFY(std::abs(values[j].toDouble() - expected.data(i, j)) <= 1e-8 * std::abs(expected.data(i, j)));
    }
}

void TestToolConversionExtended::testConvertLspcovErrors()
{
    const QString meas = dataPath("lspcov-meas-raw.fif");
    QVERIFY(writeText(outPath("small.lsp"), "#2A((1 0) (0 1))\n"));
    QVERIFY(writeText(outPath("ragged.lsp"), "((1 2 3) (4 5) (6 7 8))\n"));
    QVERIFY(writeText(outPath("empty.lsp"), "; nothing\n"));
    QVERIFY(writeText(outPath("text.fif"), "not a FIFF file"));
    const QString x = outPath("x.fif");
    QCOMPARE(runTool("mne_convert_lspcov", {"--meas", meas, "--out", x}), 1);
    QCOMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--out", x}), 1);
    QCOMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--meas", meas}), 1);
    QCOMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--meas", outPath("text.fif"), "--out", x}), 1);
    QCOMPARE(runTool("mne_convert_lspcov", {"--lspcov", outPath("missing.lsp"), "--meas", meas, "--out", x}), 1);
    QCOMPARE(runTool("mne_convert_lspcov", {"--lspcov", outPath("empty.lsp"), "--meas", meas, "--out", x}), 1);
    QCOMPARE(runTool("mne_convert_lspcov", {"--lspcov", outPath("ragged.lsp"), "--meas", meas, "--out", x}), 1);
    QCOMPARE(runTool("mne_convert_lspcov", {"--lspcov", outPath("small.lsp"), "--meas", meas, "--out", x}), 1);
    QCOMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--meas", meas, "--outasc", outPath("no/such/dir/x.txt")}),
             1);
    QCOMPARE(runTool("mne_convert_lspcov", {"--lspcov", dataPath("lspcov.lsp"), "--meas", meas, "--out", outPath("no/such/dir/x.fif")}),
             1);
}

//=============================================================================================================

void TestToolConversionExtended::testReadBackWithMnePython()
{
    // Reads the outputs of the tests above with MNE-Python (read_raw_fif, read_events, read_dig_fif,
    // read_dig_hpts, read_cov and the FIFF tag reader) and compares them with the oracle
    QString python;
    for (const QString& candidate : {QStringLiteral("python3"), QStringLiteral("python")}) {
        QProcess probe;
        probe.start(candidate, {"-c", "import mne"});
        if (probe.waitForFinished(30000) && probe.exitStatus() == QProcess::NormalExit && probe.exitCode() == 0) {
            python = candidate;
            break;
        }
    }
    if (python.isEmpty())
        QSKIP("No Python with mne on PATH");
    if (!QFile::exists(outPath("cor.fif")) || !QFile::exists(outPath("lspcov-cov.fif")))
        QSKIP("Reads the outputs of the other tool tests; run the whole test case");

    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(python, {dataPath("readback_mne_python.py"), m_tempDir.path(), dataPath("conversion_oracle.json")});
    QVERIFY(process.waitForFinished(50000));
    const QString output = QString::fromUtf8(process.readAll());
    QVERIFY2(process.exitCode() == 0, qPrintable(output));
}

//=============================================================================================================

void TestToolConversionExtended::cleanupTestCase()
{
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestToolConversionExtended)
#include "test_tool_conversion_extended.moc"
