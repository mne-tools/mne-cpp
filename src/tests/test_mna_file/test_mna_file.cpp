//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mna_file.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for MNA I/O, Project, and data model serialization (JSON/CBOR).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/mna/mna_file.h>
#include <mne/mna/project.h>
#include <mne/mna/pipeline_node.h>
#include <mne/mna/pipeline_port.h>
#include <mne/mna/mna_types.h>

#include <mne/base/string_utils.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCborArray>
#include <QCborMap>
#include <QCborValue>
#include <QDateTime>
#include <QFile>
#include <QtTest>
#include <QObject>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
/**
 * DECLARE CLASS TestMnaFile
 *
 * @brief The TestMnaFile class provides tests for MNA I/O and data model serialization.
 */
class TestMnaFile : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    // Project construction
    void testProjectDefault();
    void testProjectFieldAssignment();

    // Subject / Session / Recording / ProjectFileRef
    void testSubjectConstruction();
    void testSessionConstruction();
    void testRecordingConstruction();
    void testFileRefConstruction();
    void testFileRoleEnumRoundTrip();

    // PipelineNode (pipeline node)
    void testNodeConstruction();

    // JSON serialization
    void testProjectJsonRoundTrip();
    void testSubjectJsonRoundTrip();
    void testSessionJsonRoundTrip();
    void testRecordingJsonRoundTrip();
    void testFileRefJsonRoundTrip();
    void testNodeJsonRoundTrip();

    // CBOR serialization
    void testProjectCborRoundTrip();

    // File I/O — .mna (JSON) and .mnx (CBOR)
    void testWriteReadJsonFile();
    void testWriteReadCborFile();
    void testMnaIoStaticRead();
    void testMnaIoStaticWrite();

    // Edge cases
    void testEmptyProject();
    void testReadNonexistentFile();
    void testWriteInvalidPath();

    // Compatibility with files written and read by Qt
    void testCborFileIsReadableByQt();
    void testReadsCborWrittenByQt();
    void testEmbeddedDataJsonIsStandardBase64();

    void cleanupTestCase();

private:
    Project createSampleProject();
    std::filesystem::path tempPath(const QString& name) const
    {
        return path_from_utf8(m_tempDir.filePath(name).toStdString());
    }
    QTemporaryDir m_tempDir;
};

//=============================================================================================================

void TestMnaFile::initTestCase()
{
    QVERIFY(m_tempDir.isValid());
}

//=============================================================================================================

Project TestMnaFile::createSampleProject()
{
    Project project;
    project.name = "TestProject";
    project.description = "A test MNA project for unit testing";
    project.mna_version = Project::CURRENT_SCHEMA_VERSION;
    project.created = mne::UtcTime(std::chrono::milliseconds(1'800'000'000'000));
    project.modified = mne::UtcTime(std::chrono::milliseconds(1'800'000'000'000));

    // Add a subject with a session and recording
    ProjectFileRef fileRef;
    fileRef.role = ProjectFileRole::Raw;
    fileRef.path = "sub-01/ses-01/meg/sub-01_task-rest_meg.fif";
    fileRef.format = "fif";
    fileRef.size_bytes = 123456;

    Recording recording;
    recording.id = "rec-01";
    recording.files.push_back(fileRef);

    Session session;
    session.id = "ses-01";
    session.recordings.push_back(recording);

    Subject subject;
    subject.id = "sub-01";
    subject.freesurfer_dir = "/data/subjects/sub-01";
    subject.sessions.push_back(session);

    project.subjects.push_back(subject);

    // Add a pipeline node
    PipelineNode node;
    node.id = "step-01";
    node.op_type = "mne_compute_raw_inverse";
    node.tool_version = "2.2.0";
    node.attributes.insert("method", "dSPM");
    node.attributes.insert("snr", 3.0);

    PipelinePort inPort;
    inPort.name = "raw";
    inPort.data_kind = PortDataKind::Matrix;
    inPort.direction = PortDirection::Input;
    node.inputs.push_back(inPort);

    PipelinePort outPort;
    outPort.name = "stc";
    outPort.data_kind = PortDataKind::Matrix;
    outPort.direction = PortDirection::Output;
    node.outputs.push_back(outPort);

    node.executed_at = mne::UtcTime(std::chrono::milliseconds(1'800'000'000'000));

    project.pipeline.push_back(node);

    return project;
}

//=============================================================================================================

void TestMnaFile::testProjectDefault()
{
    Project project;
    QVERIFY(project.name.empty());
    QVERIFY(project.subjects.empty());
    QVERIFY(project.pipeline.empty());
}

//=============================================================================================================

void TestMnaFile::testProjectFieldAssignment()
{
    Project project;
    project.name = "MyProject";
    project.description = "Test description";
    QCOMPARE(project.name, std::string("MyProject"));
    QCOMPARE(project.description, std::string("Test description"));
}

//=============================================================================================================

void TestMnaFile::testSubjectConstruction()
{
    Subject subject;
    subject.id = "sub-01";
    subject.freesurfer_dir = "/path/to/fs";
    QCOMPARE(subject.id, std::string("sub-01"));
    QVERIFY(subject.sessions.empty());
}

//=============================================================================================================

void TestMnaFile::testSessionConstruction()
{
    Session session;
    session.id = "ses-01";
    QCOMPARE(session.id, std::string("ses-01"));
    QVERIFY(session.recordings.empty());
}

//=============================================================================================================

void TestMnaFile::testRecordingConstruction()
{
    Recording recording;
    recording.id = "rec-01";
    QCOMPARE(recording.id, std::string("rec-01"));
    QVERIFY(recording.files.empty());
}

//=============================================================================================================

void TestMnaFile::testFileRefConstruction()
{
    ProjectFileRef ref;
    ref.role = ProjectFileRole::Forward;
    ref.path = "test.fif";
    ref.sha256 = "abc123";
    ref.format = "fif";
    ref.size_bytes = 42;

    QCOMPARE(ref.role, ProjectFileRole::Forward);
    QCOMPARE(ref.path, std::string("test.fif"));
    QCOMPARE(ref.size_bytes, std::int64_t(42));
    QVERIFY(!ref.embedded);
}

//=============================================================================================================

void TestMnaFile::testFileRoleEnumRoundTrip()
{
    // Test enum ↔ string conversion
    const std::vector<ProjectFileRole> roles = {
        ProjectFileRole::Raw, ProjectFileRole::Forward, ProjectFileRole::Inverse,
        ProjectFileRole::Covariance, ProjectFileRole::SourceEstimate,
        ProjectFileRole::Bem, ProjectFileRole::Surface, ProjectFileRole::Annotation,
        ProjectFileRole::Custom};

    for (ProjectFileRole role : roles) {
        const std::string_view str = to_string(role);
        QVERIFY(!str.empty());
        ProjectFileRole restored = file_role_from_string(str);
        QCOMPARE(restored, role);
    }
}

//=============================================================================================================

void TestMnaFile::testNodeConstruction()
{
    PipelineNode node;
    node.id = "step-01";
    node.op_type = "filter";
    node.tool_version = "1.0";
    node.attributes.insert("lowpass", 40.0);

    PipelinePort inPort;
    inPort.name = "raw";
    inPort.data_kind = PortDataKind::Matrix;
    inPort.direction = PortDirection::Input;
    node.inputs.push_back(inPort);

    PipelinePort outPort;
    outPort.name = "filtered";
    outPort.data_kind = PortDataKind::Matrix;
    outPort.direction = PortDirection::Output;
    node.outputs.push_back(outPort);

    QCOMPARE(node.id, std::string("step-01"));
    QCOMPARE(node.attributes["lowpass"].to_double(), 40.0);
    QCOMPARE(node.inputs.size(), std::size_t(1));
    QCOMPARE(node.outputs.size(), std::size_t(1));
}

//=============================================================================================================

void TestMnaFile::testProjectJsonRoundTrip()
{
    Project original = createSampleProject();
    JSONObject json = original.to_json();
    Project restored = Project::from_json(json);

    QCOMPARE(restored.name, original.name);
    QCOMPARE(restored.description, original.description);
    QCOMPARE(restored.mna_version, original.mna_version);
    QCOMPARE(restored.subjects.size(), original.subjects.size());
    QCOMPARE(restored.pipeline.size(), original.pipeline.size());

    // Verify nested data survived
    QCOMPARE(restored.subjects[0].id, original.subjects[0].id);
    QCOMPARE(restored.subjects[0].sessions[0].id, original.subjects[0].sessions[0].id);
    QCOMPARE(restored.pipeline[0].op_type, original.pipeline[0].op_type);
}

//=============================================================================================================

void TestMnaFile::testSubjectJsonRoundTrip()
{
    Subject original;
    original.id = "sub-02";
    original.freesurfer_dir = "/data/fs/sub-02";

    JSONObject json = original.to_json();
    Subject restored = Subject::from_json(json);

    QCOMPARE(restored.id, original.id);
    QCOMPARE(restored.freesurfer_dir, original.freesurfer_dir);
}

//=============================================================================================================

void TestMnaFile::testSessionJsonRoundTrip()
{
    Session original;
    original.id = "ses-03";

    Recording rec;
    rec.id = "rec-01";
    original.recordings.push_back(rec);

    JSONObject json = original.to_json();
    Session restored = Session::from_json(json);

    QCOMPARE(restored.id, original.id);
    QCOMPARE(restored.recordings.size(), std::size_t(1));
}

//=============================================================================================================

void TestMnaFile::testRecordingJsonRoundTrip()
{
    Recording original;
    original.id = "rec-02";

    ProjectFileRef ref;
    ref.role = ProjectFileRole::Covariance;
    ref.path = "cov.fif";
    original.files.push_back(ref);

    JSONObject json = original.to_json();
    Recording restored = Recording::from_json(json);

    QCOMPARE(restored.id, original.id);
    QCOMPARE(restored.files.size(), std::size_t(1));
    QCOMPARE(restored.files[0].role, ProjectFileRole::Covariance);
}

//=============================================================================================================

void TestMnaFile::testFileRefJsonRoundTrip()
{
    ProjectFileRef original;
    original.role = ProjectFileRole::SourceEstimate;
    original.path = "stc.stc";
    original.sha256 = "deadbeef";
    original.format = "stc";
    original.size_bytes = 999999;
    original.embedded = false;

    JSONObject json = original.to_json();
    ProjectFileRef restored = ProjectFileRef::from_json(json);

    QCOMPARE(restored.role, original.role);
    QCOMPARE(restored.path, original.path);
    QCOMPARE(restored.sha256, original.sha256);
    QCOMPARE(restored.size_bytes, original.size_bytes);
}

//=============================================================================================================

void TestMnaFile::testNodeJsonRoundTrip()
{
    PipelineNode original;
    original.id = "step-02";
    original.op_type = "csd_compute";
    original.tool_version = "2.2.0";
    original.attributes.insert("fmin", 7.0);
    original.attributes.insert("fmax", 30.0);

    PipelinePort in1;
    in1.name = "epochs";
    in1.data_kind = PortDataKind::Epochs;
    in1.direction = PortDirection::Input;
    original.inputs.push_back(in1);

    PipelinePort in2;
    in2.name = "noise_cov";
    in2.data_kind = PortDataKind::Matrix;
    in2.direction = PortDirection::Input;
    original.inputs.push_back(in2);

    PipelinePort out;
    out.name = "csd";
    out.data_kind = PortDataKind::Custom;
    out.direction = PortDirection::Output;
    original.outputs.push_back(out);

    original.executed_at = mne::UtcTime(std::chrono::milliseconds(1'800'000'000'000));

    JSONObject json = original.to_json();
    PipelineNode restored = PipelineNode::from_json(json);

    QCOMPARE(restored.id, original.id);
    QCOMPARE(restored.op_type, original.op_type);
    QCOMPARE(restored.inputs.size(), std::size_t(2));
    QCOMPARE(restored.outputs.size(), std::size_t(1));
    QCOMPARE(restored.attributes["fmin"].to_double(), 7.0);
}

//=============================================================================================================

void TestMnaFile::testProjectCborRoundTrip()
{
    Project original = createSampleProject();
    CBORMap cbor = original.to_cbor();
    Project restored = Project::from_cbor(cbor);

    QCOMPARE(restored.name, original.name);
    QCOMPARE(restored.description, original.description);
    QCOMPARE(restored.subjects.size(), original.subjects.size());
    QCOMPARE(restored.pipeline.size(), original.pipeline.size());
}

//=============================================================================================================

void TestMnaFile::testWriteReadJsonFile()
{
    Project original = createSampleProject();
    const std::filesystem::path filePath = tempPath("test_project.mna");

    QVERIFY(original.write(filePath));
    QVERIFY(std::filesystem::exists(filePath));

    const Project restored = Project::read(filePath).value();
    QCOMPARE(restored.name, original.name);
    QCOMPARE(restored.subjects.size(), original.subjects.size());
}

//=============================================================================================================

void TestMnaFile::testWriteReadCborFile()
{
    Project original = createSampleProject();
    const std::filesystem::path filePath = tempPath("test_project.mnx");

    QVERIFY(original.write(filePath));
    QVERIFY(std::filesystem::exists(filePath));

    const Project restored = Project::read(filePath).value();
    QCOMPARE(restored.name, original.name);
    QCOMPARE(restored.subjects.size(), original.subjects.size());
}

//=============================================================================================================

void TestMnaFile::testMnaIoStaticRead()
{
    // Write with Project, read with MnaFile
    Project original = createSampleProject();
    const std::filesystem::path filePath = tempPath("test_io_read.mna");
    QVERIFY(original.write(filePath));

    const Project restored = MnaFile::read(filePath).value();
    QCOMPARE(restored.name, original.name);
}

//=============================================================================================================

void TestMnaFile::testMnaIoStaticWrite()
{
    // Write with MnaFile, read with Project
    Project original = createSampleProject();
    const std::filesystem::path filePath = tempPath("test_io_write.mna");

    QVERIFY(MnaFile::write(original, filePath));

    const Project restored = Project::read(filePath).value();
    QCOMPARE(restored.name, original.name);
}

//=============================================================================================================

void TestMnaFile::testEmptyProject()
{
    Project empty;
    JSONObject json = empty.to_json();
    Project restored = Project::from_json(json);

    QVERIFY(restored.subjects.empty());
    QVERIFY(restored.pipeline.empty());
}

//=============================================================================================================

void TestMnaFile::testReadNonexistentFile()
{
    const Expected<Project> project = MnaFile::read("/nonexistent/path/file.mna");
    QVERIFY(!project);
    QCOMPARE(project.error().code, ErrorCode::Io);
}

//=============================================================================================================

void TestMnaFile::testWriteInvalidPath()
{
    Project project = createSampleProject();
    // Writing to an invalid path should return false
    QVERIFY(!MnaFile::write(project, "/nonexistent/directory/file.mna"));
}

//=============================================================================================================

void TestMnaFile::testCborFileIsReadableByQt()
{
    Project project = createSampleProject();
    project.created = parse_iso8601("2026-11-15T09:30:05.250Z");
    ProjectFileRef& ref = project.subjects[0].sessions[0].recordings[0].files[0];
    ref.embedded = true;
    ref.data = {std::byte{0}, std::byte{0xFF}, std::byte{'M'}};
    const std::filesystem::path path = tempPath("qt_reads.mnx");
    QVERIFY(project.write(path));

    QFile file(QString::fromStdString(utf8_from_path(path)));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.read(4), QByteArray("MNX1"));
    QCborParserError error;
    const QCborMap root = QCborValue::fromCbor(file.readAll(), &error).toMap();
    QCOMPARE(error.error, QCborError::NoError);
    QCOMPARE(root[QLatin1String("name")].toString(), QStringLiteral("TestProject"));
    QVERIFY(root[QLatin1String("created")].isDateTime());
    QCOMPARE(root[QLatin1String("created")].toDateTime(), QDateTime::fromString("2026-11-15T09:30:05.250Z", Qt::ISODateWithMs));
    const QCborValue data = root[QLatin1String("subjects")][0][QLatin1String("sessions")][0][QLatin1String("recordings")][0][QLatin1String("files")][0][QLatin1String("data")];
    QVERIFY(data.isByteArray());
    QCOMPARE(data.toByteArray(), QByteArray("\x00\xFFM", 3));
}

//=============================================================================================================

void TestMnaFile::testReadsCborWrittenByQt()
{
    QCborMap file{{QLatin1String("role"), QStringLiteral("raw")}, {QLatin1String("path"), QStringLiteral("raw.fif")}, {QLatin1String("embedded"), true}, {QLatin1String("data"), QByteArray("\x01\x02", 2)}, {QLatin1String("size_bytes"), 2}};
    QCborMap recording{{QLatin1String("id"), QStringLiteral("run-01")}, {QLatin1String("files"), QCborArray{file}}};
    QCborMap session{{QLatin1String("id"), QStringLiteral("ses-01")}, {QLatin1String("recordings"), QCborArray{recording}}};
    QCborMap subject{{QLatin1String("id"), QStringLiteral("sub-01")}, {QLatin1String("sessions"), QCborArray{session}}};
    QCborMap root{{QLatin1String("mna_version"), QStringLiteral("1.0")},
                  {QLatin1String("name"), QStringLiteral("from Qt")},
                  {QLatin1String("created"), QCborValue(QDateTime::fromString("2025-01-02T03:04:05.006Z", Qt::ISODateWithMs))},
                  {QLatin1String("subjects"), QCborArray{subject}},
                  {QLatin1String("future_key"), 42}};
    const std::filesystem::path path = tempPath("qt_wrote.mnx");
    QFile out(QString::fromStdString(utf8_from_path(path)));
    QVERIFY(out.open(QIODevice::WriteOnly));
    out.write("MNX1");
    out.write(QCborValue(root).toCbor());
    out.close();

    const Project project = Project::read(path).value();
    QCOMPARE(project.name, std::string("from Qt"));
    QCOMPARE(project.created, parse_iso8601("2025-01-02T03:04:05.006Z"));
    QCOMPARE(project.extras["future_key"].to_int(), 42);
    const ProjectFileRef& ref = project.subjects.at(0).sessions.at(0).recordings.at(0).files.at(0);
    QCOMPARE(ref.path, std::string("raw.fif"));
    QVERIFY(ref.data == (std::vector<std::byte>{std::byte{1}, std::byte{2}}));
}

//=============================================================================================================

void TestMnaFile::testEmbeddedDataJsonIsStandardBase64()
{
    ProjectFileRef ref;
    ref.embedded = true;
    for (int i = 0; i < 64; ++i) {
        ref.data.push_back(static_cast<std::byte>(250 + i)); // bytes that differ between base64 and base64url
    }
    const QByteArray qtBytes(reinterpret_cast<const char*>(ref.data.data()), qsizetype(ref.data.size()));
    QCOMPARE(std::string(ref.to_json()["data"].to_string()), qtBytes.toBase64().toStdString());
    QVERIFY(ProjectFileRef::from_json(ref.to_json()).data == ref.data);
    QVERIFY(ProjectFileRef::from_cbor(ref.to_cbor()).data == ref.data);
}

//=============================================================================================================

void TestMnaFile::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMnaFile)
#include "test_mna_file.moc"
