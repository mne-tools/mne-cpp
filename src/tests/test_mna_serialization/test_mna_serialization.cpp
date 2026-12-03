//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mna_serialization.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Serialization tests for all MNA data model classes: enum round-trips,
 *           embedded file data, PipelineScript, ProjectVerification, ParameterBinding,
 *           ParameterTree, OperationSchema, PipelineGraph, and edge cases.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/mna/mna_file.h>
#include <mne/mna/project.h>
#include <mne/mna/subject.h>
#include <mne/mna/session.h>
#include <mne/mna/recording.h>
#include <mne/mna/project_file_ref.h>
#include <mne/mna/pipeline_node.h>
#include <mne/mna/pipeline_port.h>
#include <mne/mna/pipeline_script.h>
#include <mne/mna/project_verification.h>
#include <mne/mna/parameter_binding.h>
#include <mne/mna/parameter_tree.h>
#include <mne/engine/operation_schema.h>
#include <mne/engine/operation_registry.h>
#include <mne/mna/pipeline_graph.h>
#include <mne/mna/mna_types.h>
#include <mne/base/json.h>
#include <mne/base/cbor.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QObject>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

UtcTime utc(int y, unsigned mo, unsigned d, int h, int mi, int sec, int ms = 0)
{
    using namespace std::chrono;
    return sys_days{year{y} / month{mo} / day{d}} + hours{h} + minutes{mi} + seconds{sec} + milliseconds{ms};
}

UtcTime now()
{
    return std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
}

std::vector<std::byte> bytes(std::initializer_list<unsigned char> values)
{
    std::vector<std::byte> out;
    out.reserve(values.size());
    for (const unsigned char v : values)
        out.push_back(static_cast<std::byte>(v));
    return out;
}

std::filesystem::path fs(const QString& path)
{
    return path_from_utf8(path.toStdString());
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMnaSerialization
 *
 * @brief Serialization tests for all MNA library data model classes.
 */
class TestMnaSerialization : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    // ── ProjectFileRole enum ─────────────────────────────────────────────
    void testFileRoleToString_data();
    void testFileRoleToString();
    void testFileRoleFromString_data();
    void testFileRoleFromString();
    void testFileRoleFromStringUnknown();

    // ── PortDataKind enum ─────────────────────────────────────────────
    void testDataKindToString_data();
    void testDataKindToString();
    void testDataKindFromString_data();
    void testDataKindFromString();
    void testDataKindFromStringUnknown();

    // ── ProjectFileRef with embedded data ────────────────────────────────
    void testFileRefEmbeddedJsonRoundTrip();
    void testFileRefEmbeddedCborRoundTrip();
    void testFileRefEmbeddedLargeData();
    void testFileRefNonEmbeddedHasNoData();

    // ── PipelinePort with stream fields ───────────────────────────────────
    void testPortStreamFieldsJson();
    void testPortStreamFieldsCbor();
    void testPortCachedResultFields();

    // ── PipelineScript ────────────────────────────────────────────────────
    void testScriptDefaults();
    void testScriptJsonRoundTrip();
    void testScriptCborRoundTrip();
    void testScriptWithAllFields();

    // ── ProjectVerificationCheck ─────────────────────────────────────────
    void testVerificationCheckJsonRoundTrip();
    void testVerificationCheckCborRoundTrip();
    void testVerificationCheckWithScript();

    // ── ProjectVerificationResult ────────────────────────────────────────
    void testVerificationResultJsonRoundTrip();
    void testVerificationResultCborRoundTrip();

    // ── Provenance ────────────────────────────────────────────────
    void testProvenanceJsonRoundTrip();
    void testProvenanceCborRoundTrip();
    void testProvenanceAllFields();

    // ── ProjectVerification (composite) ──────────────────────────────────
    void testVerificationJsonRoundTrip();
    void testVerificationCborRoundTrip();
    void testVerificationRoundTripsEveryField();

    // ── PipelineNode with IPC/Script/Verification ─────────────────────────
    void testNodeExecModeIpcJson();
    void testNodeExecModeScriptJson();
    void testNodeExecModeCbor_data();
    void testNodeExecModeCbor();
    void testNodeWithVerificationRoundTrip();
    void testNodeRoundTripsEveryField_data();
    void testNodeRoundTripsEveryField();

    // ── ParameterBinding ──────────────────────────────────────────────
    void testParamBindingDefaults();
    void testParamBindingJsonRoundTrip();
    void testParamBindingCborRoundTrip();

    // ── ParameterTree ─────────────────────────────────────────────────
    void testParamTreeSetGet();
    void testParamTreeHasParam();
    void testParamTreeAllPaths();
    void testParamTreeBindings();
    void testParamTreeEvaluateExpression();
    void testParamTreeEvaluateBindings();
    void testParamTreeJsonRoundTrip();

    // ── OperationSchema ──────────────────────────────────────────────────
    void testOpSchemaValidateValidNode();
    void testOpSchemaValidateMissingInput();
    void testOpSchemaValidateMissingAttribute();
    void testOpSchemaValidateExtraInputOk();

    // ── PipelineGraph serialization ───────────────────────────────────────
    void testGraphJsonRoundTrip();
    void testGraphCborRoundTrip();
    void testGraphWithParamTree();

    // ── Full project with embedded data → file round-trip ────────────
    void testProjectEmbeddedMnxRoundTrip();
    void testProjectEmbeddedMnaRoundTrip();
    void testProjectMultiSubjectRoundTrip();

    // ── Edge cases ───────────────────────────────────────────────────
    void testEmptyScriptRoundTrip();
    void testEmptyVerificationRoundTrip();
    void testEmptyProvenanceRoundTrip();
    void testNodeWithAllExecModes_data();
    void testNodeWithAllExecModes();

    void cleanupTestCase();

private:
    QTemporaryDir m_tempDir;
};

//=============================================================================================================
// INIT / CLEANUP
//=============================================================================================================

void TestMnaSerialization::initTestCase()
{
    QVERIFY(m_tempDir.isValid());
}

void TestMnaSerialization::cleanupTestCase()
{
}

//=============================================================================================================
// ProjectFileRole enum — data-driven
//=============================================================================================================

void TestMnaSerialization::testFileRoleToString_data()
{
    QTest::addColumn<int>("role");
    QTest::addColumn<QString>("expected");

    QTest::newRow("Raw") << static_cast<int>(ProjectFileRole::Raw) << "raw";
    QTest::newRow("Forward") << static_cast<int>(ProjectFileRole::Forward) << "forward";
    QTest::newRow("Inverse") << static_cast<int>(ProjectFileRole::Inverse) << "inverse";
    QTest::newRow("Covariance") << static_cast<int>(ProjectFileRole::Covariance) << "covariance";
    QTest::newRow("SourceEstimate") << static_cast<int>(ProjectFileRole::SourceEstimate) << "source_estimate";
    QTest::newRow("Bem") << static_cast<int>(ProjectFileRole::Bem) << "bem";
    QTest::newRow("Surface") << static_cast<int>(ProjectFileRole::Surface) << "surface";
    QTest::newRow("Annotation") << static_cast<int>(ProjectFileRole::Annotation) << "annotation";
    QTest::newRow("Digitizer") << static_cast<int>(ProjectFileRole::Digitizer) << "digitizer";
    QTest::newRow("Transform") << static_cast<int>(ProjectFileRole::Transform) << "transform";
    QTest::newRow("SourceSpace") << static_cast<int>(ProjectFileRole::SourceSpace) << "source_space";
    QTest::newRow("Evoked") << static_cast<int>(ProjectFileRole::Evoked) << "evoked";
    QTest::newRow("Custom") << static_cast<int>(ProjectFileRole::Custom) << "custom";
}

void TestMnaSerialization::testFileRoleToString()
{
    QFETCH(int, role);
    QFETCH(QString, expected);
    QCOMPARE(to_string(static_cast<ProjectFileRole>(role)), expected.toStdString());
}

void TestMnaSerialization::testFileRoleFromString_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<int>("expected");

    QTest::newRow("Raw") << "raw" << static_cast<int>(ProjectFileRole::Raw);
    QTest::newRow("Forward") << "forward" << static_cast<int>(ProjectFileRole::Forward);
    QTest::newRow("Inverse") << "inverse" << static_cast<int>(ProjectFileRole::Inverse);
    QTest::newRow("Covariance") << "covariance" << static_cast<int>(ProjectFileRole::Covariance);
    QTest::newRow("SourceEstimate") << "source_estimate" << static_cast<int>(ProjectFileRole::SourceEstimate);
    QTest::newRow("Bem") << "bem" << static_cast<int>(ProjectFileRole::Bem);
    QTest::newRow("Surface") << "surface" << static_cast<int>(ProjectFileRole::Surface);
    QTest::newRow("Annotation") << "annotation" << static_cast<int>(ProjectFileRole::Annotation);
    QTest::newRow("Digitizer") << "digitizer" << static_cast<int>(ProjectFileRole::Digitizer);
    QTest::newRow("Transform") << "transform" << static_cast<int>(ProjectFileRole::Transform);
    QTest::newRow("SourceSpace") << "source_space" << static_cast<int>(ProjectFileRole::SourceSpace);
    QTest::newRow("Evoked") << "evoked" << static_cast<int>(ProjectFileRole::Evoked);
    QTest::newRow("Custom") << "custom" << static_cast<int>(ProjectFileRole::Custom);
}

void TestMnaSerialization::testFileRoleFromString()
{
    QFETCH(QString, input);
    QFETCH(int, expected);
    QCOMPARE(static_cast<int>(file_role_from_string(input.toStdString())), expected);
}

void TestMnaSerialization::testFileRoleFromStringUnknown()
{
    QCOMPARE(file_role_from_string("NonExistentRole"), ProjectFileRole::Custom);
}

//=============================================================================================================
// PortDataKind enum — data-driven
//=============================================================================================================

void TestMnaSerialization::testDataKindToString_data()
{
    QTest::addColumn<int>("kind");
    QTest::addColumn<QString>("expected");

    QTest::newRow("FiffRaw") << static_cast<int>(PortDataKind::FiffRaw) << "FiffRaw";
    QTest::newRow("Forward") << static_cast<int>(PortDataKind::Forward) << "Forward";
    QTest::newRow("Inverse") << static_cast<int>(PortDataKind::Inverse) << "Inverse";
    QTest::newRow("Covariance") << static_cast<int>(PortDataKind::Covariance) << "Covariance";
    QTest::newRow("SourceEstimate") << static_cast<int>(PortDataKind::SourceEstimate) << "SourceEstimate";
    QTest::newRow("Epochs") << static_cast<int>(PortDataKind::Epochs) << "Epochs";
    QTest::newRow("Evoked") << static_cast<int>(PortDataKind::Evoked) << "Evoked";
    QTest::newRow("Matrix") << static_cast<int>(PortDataKind::Matrix) << "Matrix";
    QTest::newRow("Volume") << static_cast<int>(PortDataKind::Volume) << "Volume";
    QTest::newRow("Surface") << static_cast<int>(PortDataKind::Surface) << "Surface";
    QTest::newRow("Bem") << static_cast<int>(PortDataKind::Bem) << "Bem";
    QTest::newRow("Annotation") << static_cast<int>(PortDataKind::Annotation) << "Annotation";
    QTest::newRow("Label") << static_cast<int>(PortDataKind::Label) << "Label";
    QTest::newRow("RealTimeStream") << static_cast<int>(PortDataKind::RealTimeStream) << "RealTimeStream";
    QTest::newRow("Custom") << static_cast<int>(PortDataKind::Custom) << "Custom";
}

void TestMnaSerialization::testDataKindToString()
{
    QFETCH(int, kind);
    QFETCH(QString, expected);
    QCOMPARE(to_string(static_cast<PortDataKind>(kind)), expected.toStdString());
}

void TestMnaSerialization::testDataKindFromString_data()
{
    QTest::addColumn<QString>("input");
    QTest::addColumn<int>("expected");

    QTest::newRow("FiffRaw") << "FiffRaw" << static_cast<int>(PortDataKind::FiffRaw);
    QTest::newRow("Forward") << "Forward" << static_cast<int>(PortDataKind::Forward);
    QTest::newRow("Inverse") << "Inverse" << static_cast<int>(PortDataKind::Inverse);
    QTest::newRow("Covariance") << "Covariance" << static_cast<int>(PortDataKind::Covariance);
    QTest::newRow("SourceEstimate") << "SourceEstimate" << static_cast<int>(PortDataKind::SourceEstimate);
    QTest::newRow("Epochs") << "Epochs" << static_cast<int>(PortDataKind::Epochs);
    QTest::newRow("Evoked") << "Evoked" << static_cast<int>(PortDataKind::Evoked);
    QTest::newRow("Matrix") << "Matrix" << static_cast<int>(PortDataKind::Matrix);
    QTest::newRow("Volume") << "Volume" << static_cast<int>(PortDataKind::Volume);
    QTest::newRow("Surface") << "Surface" << static_cast<int>(PortDataKind::Surface);
    QTest::newRow("Bem") << "Bem" << static_cast<int>(PortDataKind::Bem);
    QTest::newRow("Annotation") << "Annotation" << static_cast<int>(PortDataKind::Annotation);
    QTest::newRow("Label") << "Label" << static_cast<int>(PortDataKind::Label);
    QTest::newRow("RealTimeStream") << "RealTimeStream" << static_cast<int>(PortDataKind::RealTimeStream);
    QTest::newRow("Custom") << "Custom" << static_cast<int>(PortDataKind::Custom);
}

void TestMnaSerialization::testDataKindFromString()
{
    QFETCH(QString, input);
    QFETCH(int, expected);
    QCOMPARE(static_cast<int>(data_kind_from_string(input.toStdString())), expected);
}

void TestMnaSerialization::testDataKindFromStringUnknown()
{
    QCOMPARE(data_kind_from_string("NonExistentKind"), PortDataKind::Custom);
    for (const char* other : {"Info", "FilePath", "DirectoryPath"})
        QCOMPARE(data_kind_from_string(other), PortDataKind::Custom);

    // Every role and kind survives its string form; kinds also read back from their snake_case spelling
    for (int r = static_cast<int>(ProjectFileRole::Raw); r <= static_cast<int>(ProjectFileRole::Custom); ++r) {
        const auto role = static_cast<ProjectFileRole>(r);
        QCOMPARE(file_role_from_string(to_string(role)), role);
    }
    for (int k = static_cast<int>(PortDataKind::FiffRaw); k <= static_cast<int>(PortDataKind::Custom); ++k) {
        const auto kind = static_cast<PortDataKind>(k);
        QCOMPARE(data_kind_from_string(to_string(kind)), kind);
        QCOMPARE(data_kind_from_string(data_kind_key(kind)), kind);
    }
}

//=============================================================================================================
// ProjectFileRef — embedded data
//=============================================================================================================

void TestMnaSerialization::testFileRefEmbeddedJsonRoundTrip()
{
    ProjectFileRef original;
    original.role = ProjectFileRole::Surface;
    original.path = "sub-01/anat/lh.pial";
    original.format = "pial";
    original.size_bytes = 12345;
    original.embedded = true;
    original.data = bytes({0x00, 0x01, 0x02, 0x03, 0xFF, 0xFE, 0xFD});
    original.sha256 = "abc123def456";

    JSONObject json = original.to_json();
    QVERIFY(json.contains("data"));
    QVERIFY(json["embedded"].to_bool());

    ProjectFileRef restored = ProjectFileRef::from_json(json);
    QCOMPARE(restored.role, original.role);
    QCOMPARE(restored.path, original.path);
    QCOMPARE(restored.embedded, true);
    QCOMPARE(restored.data, original.data);
    QCOMPARE(restored.size_bytes, original.size_bytes);
    QCOMPARE(restored.sha256, original.sha256);
}

void TestMnaSerialization::testFileRefEmbeddedCborRoundTrip()
{
    ProjectFileRef original;
    original.role = ProjectFileRole::Bem;
    original.path = "sub-01/bem/sample-bem.fif";
    original.format = "fif";
    original.size_bytes = 99999;
    original.embedded = true;
    original.data.assign(1024, std::byte{'X'}); // 1KB of 'X'

    CBORMap cbor = original.to_cbor();
    ProjectFileRef restored = ProjectFileRef::from_cbor(cbor);
    QCOMPARE(restored.role, original.role);
    QCOMPARE(restored.path, original.path);
    QCOMPARE(restored.embedded, true);
    QCOMPARE(restored.data.size(), std::size_t(1024));
    QCOMPARE(restored.data, original.data);
}

void TestMnaSerialization::testFileRefEmbeddedLargeData()
{
    // Test with 100KB of random-ish data to verify base64/cbor handling at scale
    std::vector<std::byte> largeData(100 * 1024);
    for (std::size_t i = 0; i < largeData.size(); ++i)
        largeData[i] = static_cast<std::byte>(i % 256);

    ProjectFileRef ref;
    ref.role = ProjectFileRole::Raw;
    ref.path = "large_file.fif";
    ref.embedded = true;
    ref.data = largeData;
    ref.size_bytes = static_cast<std::int64_t>(largeData.size());

    // JSON round-trip
    JSONObject json = ref.to_json();
    ProjectFileRef fromJ = ProjectFileRef::from_json(json);
    QCOMPARE(fromJ.data.size(), largeData.size());
    QCOMPARE(fromJ.data, largeData);

    // CBOR round-trip
    CBORMap cbor = ref.to_cbor();
    ProjectFileRef fromC = ProjectFileRef::from_cbor(cbor);
    QCOMPARE(fromC.data.size(), largeData.size());
    QCOMPARE(fromC.data, largeData);
}

void TestMnaSerialization::testFileRefNonEmbeddedHasNoData()
{
    ProjectFileRef ref;
    ref.role = ProjectFileRole::Forward;
    ref.path = "fwd.fif";
    ref.embedded = false;
    ref.data.clear();

    JSONObject json = ref.to_json();
    QVERIFY(!json.contains("data"));

    ProjectFileRef restored = ProjectFileRef::from_json(json);
    QCOMPARE(restored.embedded, false);
    QVERIFY(restored.data.empty());
}

//=============================================================================================================
// PipelinePort — stream and cached result fields
//=============================================================================================================

void TestMnaSerialization::testPortStreamFieldsJson()
{
    PipelinePort port;
    port.name = "raw_stream";
    port.data_kind = PortDataKind::RealTimeStream;
    port.direction = PortDirection::Input;
    port.stream_protocol = "lsl";
    port.stream_endpoint = "type='EEG'";
    port.stream_buffer_ms = 5000;

    JSONObject json = port.to_json();
    PipelinePort restored = PipelinePort::from_json(json);

    QCOMPARE(restored.stream_protocol, "lsl");
    QCOMPARE(restored.stream_endpoint, "type='EEG'");
    QCOMPARE(restored.stream_buffer_ms, 5000);
}

void TestMnaSerialization::testPortStreamFieldsCbor()
{
    PipelinePort port;
    port.name = "fiff_rt";
    port.data_kind = PortDataKind::RealTimeStream;
    port.direction = PortDirection::Output;
    port.stream_protocol = "fiff-rt";
    port.stream_endpoint = "localhost:4217";
    port.stream_buffer_ms = 2000;

    CBORMap cbor = port.to_cbor();
    PipelinePort restored = PipelinePort::from_cbor(cbor);

    QCOMPARE(restored.stream_protocol, "fiff-rt");
    QCOMPARE(restored.stream_endpoint, "localhost:4217");
    QCOMPARE(restored.stream_buffer_ms, 2000);
}

void TestMnaSerialization::testPortCachedResultFields()
{
    PipelinePort port;
    port.name = "inverse";
    port.data_kind = PortDataKind::Inverse;
    port.direction = PortDirection::Output;
    port.cached_result_path = "/tmp/inv_cache.fif";
    port.cached_result_hash = "sha256:aabbccdd";

    JSONObject json = port.to_json();
    PipelinePort restored = PipelinePort::from_json(json);

    QCOMPARE(restored.cached_result_path, "/tmp/inv_cache.fif");
    QCOMPARE(restored.cached_result_hash, "sha256:aabbccdd");
}

//=============================================================================================================
// PipelineScript
//=============================================================================================================

void TestMnaSerialization::testScriptDefaults()
{
    PipelineScript script;
    QVERIFY(script.language.empty());
    QVERIFY(script.interpreter.empty());
    QVERIFY(script.interpreter_args.empty());
    QVERIFY(script.code.empty());
    QVERIFY(script.source_uri.empty());
    QVERIFY(script.code_sha256.empty());
    QCOMPARE(script.keep_temp_file, false);
}

void TestMnaSerialization::testScriptJsonRoundTrip()
{
    PipelineScript original;
    original.language = "python";
    original.interpreter = "python3";
    original.interpreter_args = {"-u", "--no-site"};
    original.code = "import mne\nprint('hello')";
    original.source_uri = "file:///lab/scripts/hello.py";
    original.code_sha256 = "deadbeef1234";
    original.keep_temp_file = true;

    JSONObject json = original.to_json();
    PipelineScript restored = PipelineScript::from_json(json);

    QCOMPARE(restored.language, original.language);
    QCOMPARE(restored.interpreter, original.interpreter);
    QCOMPARE(restored.interpreter_args, original.interpreter_args);
    QCOMPARE(restored.code, original.code);
    QCOMPARE(restored.source_uri, original.source_uri);
    QCOMPARE(restored.code_sha256, original.code_sha256);
    QCOMPARE(restored.keep_temp_file, true);
}

void TestMnaSerialization::testScriptCborRoundTrip()
{
    PipelineScript original;
    original.language = "shell";
    original.interpreter = "/bin/bash";
    original.code = "echo 'test'";
    original.keep_temp_file = false;

    CBORMap cbor = original.to_cbor();
    PipelineScript restored = PipelineScript::from_cbor(cbor);

    QCOMPARE(restored.language, original.language);
    QCOMPARE(restored.interpreter, original.interpreter);
    QCOMPARE(restored.code, original.code);
    QCOMPARE(restored.keep_temp_file, false);
}

void TestMnaSerialization::testScriptWithAllFields()
{
    PipelineScript script;
    script.language = "r";
    script.interpreter = "Rscript";
    script.interpreter_args = {"--vanilla"};
    script.code = "library(tidyverse)\nprint('R script')";
    script.source_uri = "file:///scripts/analysis.R";
    script.code_sha256 = "abcdef0123456789";
    script.keep_temp_file = true;

    // JSON
    JSONObject json = script.to_json();
    PipelineScript rJ = PipelineScript::from_json(json);
    QCOMPARE(rJ.language, "r");
    QCOMPARE(rJ.interpreter_args.size(), std::size_t(1));
    QCOMPARE(rJ.interpreter_args.front(), "--vanilla");

    // CBOR
    CBORMap cbor = script.to_cbor();
    PipelineScript rC = PipelineScript::from_cbor(cbor);
    QCOMPARE(rC.language, "r");
    QCOMPARE(rC.code_sha256, "abcdef0123456789");
}

//=============================================================================================================
// ProjectVerificationCheck
//=============================================================================================================

void TestMnaSerialization::testVerificationCheckJsonRoundTrip()
{
    ProjectVerificationCheck check;
    check.id = "cov_posdef";
    check.description = "Covariance matrix must be positive-definite";
    check.phase = "post";
    check.expression = "rank(covariance) > 0";
    check.severity = "error";
    check.on_fail = "Recompute noise covariance with longer data";

    JSONObject json = check.to_json();
    ProjectVerificationCheck restored = ProjectVerificationCheck::from_json(json);

    QCOMPARE(restored.id, check.id);
    QCOMPARE(restored.description, check.description);
    QCOMPARE(restored.phase, "post");
    QCOMPARE(restored.expression, check.expression);
    QCOMPARE(restored.severity, "error");
    QCOMPARE(restored.on_fail, check.on_fail);
}

void TestMnaSerialization::testVerificationCheckCborRoundTrip()
{
    ProjectVerificationCheck check;
    check.id = "snr_threshold";
    check.description = "SNR must be above 3";
    check.phase = "post";
    check.expression = "snr >= 3.0";
    check.severity = "warning";

    CBORMap cbor = check.to_cbor();
    ProjectVerificationCheck restored = ProjectVerificationCheck::from_cbor(cbor);

    QCOMPARE(restored.id, "snr_threshold");
    QCOMPARE(restored.severity, "warning");
    QCOMPARE(restored.expression, "snr >= 3.0");
}

void TestMnaSerialization::testVerificationCheckWithScript()
{
    ProjectVerificationCheck check;
    check.id = "custom_validation";
    check.phase = "post";
    check.severity = "error";
    check.script.language = "python";
    check.script.code = "import sys; sys.exit(0)";

    JSONObject json = check.to_json();
    ProjectVerificationCheck restored = ProjectVerificationCheck::from_json(json);

    QCOMPARE(restored.script.language, "python");
    QCOMPARE(restored.script.code, "import sys; sys.exit(0)");
}

//=============================================================================================================
// ProjectVerificationResult
//=============================================================================================================

void TestMnaSerialization::testVerificationResultJsonRoundTrip()
{
    ProjectVerificationResult result;
    result.check_id = "cov_posdef";
    result.passed = true;
    result.severity = "error";
    result.message = "PASS: covariance is positive-definite";
    result.actual_value = 64;
    result.evaluated_at = utc(2026, 4, 19, 12, 0, 0);

    JSONObject json = result.to_json();
    ProjectVerificationResult restored = ProjectVerificationResult::from_json(json);

    QCOMPARE(restored.check_id, "cov_posdef");
    QCOMPARE(restored.passed, true);
    QCOMPARE(restored.severity, "error");
    QCOMPARE(restored.message, result.message);
    QCOMPARE(restored.actual_value.to_int(), 64);
}

void TestMnaSerialization::testVerificationResultCborRoundTrip()
{
    ProjectVerificationResult result;
    result.check_id = "snr_check";
    result.passed = false;
    result.severity = "warning";
    result.message = "FAIL [warning]: SNR = 1.5 < 3.0";
    result.actual_value = 1.5;
    result.evaluated_at = now();

    CBORMap cbor = result.to_cbor();
    ProjectVerificationResult restored = ProjectVerificationResult::from_cbor(cbor);

    QCOMPARE(restored.check_id, "snr_check");
    QCOMPARE(restored.passed, false);
    QCOMPARE(restored.severity, "warning");
}

//=============================================================================================================
// Provenance
//=============================================================================================================

void TestMnaSerialization::testProvenanceJsonRoundTrip()
{
    Provenance prov;
    prov.mne_cpp_version = "2.2.0";
    prov.compiler_info = "AppleClang 16.0.0";
    prov.os_info = "macOS 15.4 arm64";
    prov.host_name = "lab-workstation";
    prov.wall_time_ms = 12345;
    prov.peak_memory_bytes = 256 * 1024 * 1024;
    prov.random_seed = 42;
    prov.started_at = utc(2026, 4, 19, 10, 0, 0);
    prov.finished_at = utc(2026, 4, 19, 10, 0, 12);

    prov.input_hashes["raw"] = "sha256:aabb";
    prov.input_hashes["noise_cov"] = "sha256:ccdd";
    prov.resolved_attributes["lambda2"] = 0.111;
    prov.resolved_attributes["method"] = "dSPM";

    JSONObject json = prov.to_json();
    Provenance restored = Provenance::from_json(json);

    QCOMPARE(restored.mne_cpp_version, "2.2.0");
    QCOMPARE(restored.compiler_info, "AppleClang 16.0.0");
    QCOMPARE(restored.host_name, "lab-workstation");
    QCOMPARE(restored.wall_time_ms, std::int64_t(12345));
    QCOMPARE(restored.peak_memory_bytes, std::int64_t(256 * 1024 * 1024));
    QCOMPARE(restored.random_seed, std::int64_t(42));
    QCOMPARE(restored.input_hashes.size(), std::size_t(2));
    QCOMPARE(restored.input_hashes["raw"], "sha256:aabb");
    QCOMPARE(restored.resolved_attributes["method"].to_std_string(), std::string("dSPM"));
}

void TestMnaSerialization::testProvenanceCborRoundTrip()
{
    Provenance prov;
    prov.mne_cpp_version = "2.2.0";
    prov.wall_time_ms = 9876;
    prov.external_tool_version = "FreeSurfer 7.4.1";

    CBORMap cbor = prov.to_cbor();
    Provenance restored = Provenance::from_cbor(cbor);

    QCOMPARE(restored.mne_cpp_version, "2.2.0");
    QCOMPARE(restored.wall_time_ms, std::int64_t(9876));
    QCOMPARE(restored.external_tool_version, "FreeSurfer 7.4.1");
}

void TestMnaSerialization::testProvenanceAllFields()
{
    Provenance prov;
    prov.mne_cpp_version = "2.2.0";
    prov.compiler_info = "GCC 13.2";
    prov.os_info = "Ubuntu 24.04 x86_64";
    prov.host_name = "cluster-node-01";
    prov.external_tool_version = "Python 3.11.5";
    prov.started_at = now();
    prov.finished_at = now() + std::chrono::seconds(60);
    prov.wall_time_ms = 60000;
    prov.peak_memory_bytes = 1024 * 1024 * 1024;
    prov.random_seed = 12345;
    prov.input_hashes["epochs"] = "sha256:1111";
    prov.resolved_attributes["n_components"] = 20;

    // JSON round-trip
    JSONObject json = prov.to_json();
    Provenance rJ = Provenance::from_json(json);
    QCOMPARE(rJ.host_name, "cluster-node-01");
    QCOMPARE(rJ.external_tool_version, "Python 3.11.5");
    QCOMPARE(rJ.peak_memory_bytes, std::int64_t(1024 * 1024 * 1024));

    // CBOR round-trip
    CBORMap cbor = prov.to_cbor();
    Provenance rC = Provenance::from_cbor(cbor);
    QCOMPARE(rC.os_info, "Ubuntu 24.04 x86_64");
    QCOMPARE(rC.random_seed, std::int64_t(12345));
}

//=============================================================================================================
// ProjectVerification (composite)
//=============================================================================================================

void TestMnaSerialization::testVerificationJsonRoundTrip()
{
    ProjectVerification verif;
    verif.explanation = "Compute dSPM inverse solution";

    ProjectVerificationCheck check1;
    check1.id = "cov_check";
    check1.phase = "pre";
    check1.expression = "has_cov == true";
    check1.severity = "error";
    verif.checks.push_back(check1);

    ProjectVerificationResult preRes;
    preRes.check_id = "cov_check";
    preRes.passed = true;
    preRes.severity = "error";
    preRes.message = "PASS";
    verif.pre_results.push_back(preRes);

    verif.provenance.mne_cpp_version = "2.2.0";
    verif.provenance.wall_time_ms = 5000;

    JSONObject json = verif.to_json();
    ProjectVerification restored = ProjectVerification::from_json(json);

    QCOMPARE(restored.explanation, "Compute dSPM inverse solution");
    QCOMPARE(restored.checks.size(), std::size_t(1));
    QCOMPARE(restored.checks[0].id, "cov_check");
    QCOMPARE(restored.pre_results.size(), std::size_t(1));
    QCOMPARE(restored.pre_results[0].passed, true);
    QCOMPARE(restored.provenance.mne_cpp_version, "2.2.0");
}

void TestMnaSerialization::testVerificationCborRoundTrip()
{
    ProjectVerification verif;
    verif.explanation = "BEM solution check";

    ProjectVerificationCheck check;
    check.id = "mesh_closed";
    check.phase = "post";
    check.severity = "error";
    verif.checks.push_back(check);

    ProjectVerificationResult postRes;
    postRes.check_id = "mesh_closed";
    postRes.passed = true;
    postRes.severity = "error";
    verif.post_results.push_back(postRes);

    CBORMap cbor = verif.to_cbor();
    ProjectVerification restored = ProjectVerification::from_cbor(cbor);

    QCOMPARE(restored.explanation, "BEM solution check");
    QCOMPARE(restored.checks.size(), std::size_t(1));
    QCOMPARE(restored.post_results.size(), std::size_t(1));
}

void TestMnaSerialization::testVerificationRoundTripsEveryField()
{
    const UtcTime t0 = utc(2026, 10, 12, 9, 30, 15, 250);
    ProjectVerification full;
    full.explanation = "Inverse operator checks";
    ProjectVerificationCheck check;
    check.id = "cov_posdef";
    check.description = "Covariance matrix must be positive-definite";
    check.phase = "pre";
    check.expression = "rank > 0";
    check.script.language = "python";
    check.script.interpreter = "python3";
    check.script.interpreter_args = {"-u"};
    check.script.code = "import sys; sys.exit(0)";
    check.script.source_uri = "file:///lab/check.py";
    check.script.code_sha256 = "abc123";
    check.script.keep_temp_file = true;
    check.severity = "warning";
    check.on_fail = "Regularize the covariance";
    full.checks = {check, ProjectVerificationCheck()};
    ProjectVerificationResult pre;
    pre.check_id = "cov_posdef";
    pre.passed = true;
    pre.severity = "warning";
    pre.message = "PASS: rank > 0";
    pre.actual_value = 305;
    pre.evaluated_at = t0;
    ProjectVerificationResult post;
    post.check_id = "sol_finite";
    post.message = "FAIL [error]: not finite";
    post.actual_value = "nan";
    full.pre_results = {pre};
    full.post_results = {post, ProjectVerificationResult()};
    Provenance& prov = full.provenance;
    prov.input_hashes = {{"fwd", "sha256:1"}, {"cov", "sha256:2"}};
    prov.resolved_attributes = {{"snr", 3.0}, {"method", "dSPM"}, {"pick_ori", nullptr}};
    prov.mne_cpp_version = "2.4.0";
    prov.compiler_info = "AppleClang 17";
    prov.os_info = "macOS 26 arm64";
    prov.host_name = "lab-01";
    prov.external_tool_version = "mne 1.11.0";
    prov.started_at = t0;
    prov.finished_at = t0 + std::chrono::milliseconds(1500);
    prov.wall_time_ms = 1500;
    prov.peak_memory_bytes = 123456789;
    prov.random_seed = 0;

    const auto same = [](const ProjectVerification& a, const ProjectVerification& b) {
        QCOMPARE(b.explanation, a.explanation);
        QCOMPARE(b.checks.size(), a.checks.size());
        for (std::size_t i = 0; i < a.checks.size(); ++i) {
            const ProjectVerificationCheck &x = a.checks[i], &y = b.checks[i];
            QCOMPARE(y.id, x.id);
            QCOMPARE(y.description, x.description);
            QCOMPARE(y.phase, x.phase);
            QCOMPARE(y.expression, x.expression);
            QCOMPARE(y.severity, x.severity);
            QCOMPARE(y.on_fail, x.on_fail);
            QCOMPARE(y.script.language, x.script.language);
            QCOMPARE(y.script.interpreter, x.script.interpreter);
            QCOMPARE(y.script.interpreter_args, x.script.interpreter_args);
            QCOMPARE(y.script.code, x.script.code);
            QCOMPARE(y.script.source_uri, x.script.source_uri);
            QCOMPARE(y.script.code_sha256, x.script.code_sha256);
            QCOMPARE(y.script.keep_temp_file, x.script.keep_temp_file);
        }
        for (const auto& [as, bs] : {std::pair{&a.pre_results, &b.pre_results}, std::pair{&a.post_results, &b.post_results}}) {
            QCOMPARE(bs->size(), as->size());
            for (std::size_t i = 0; i < as->size(); ++i) {
                const ProjectVerificationResult &x = as->at(i), &y = bs->at(i);
                QCOMPARE(y.check_id, x.check_id);
                QCOMPARE(y.passed, x.passed);
                QCOMPARE(y.severity, x.severity);
                QCOMPARE(y.message, x.message);
                QCOMPARE(y.actual_value, x.actual_value);
                QCOMPARE(y.evaluated_at, x.evaluated_at);
            }
        }
        const Provenance &x = a.provenance, &y = b.provenance;
        QCOMPARE(y.input_hashes, x.input_hashes);
        QCOMPARE(y.resolved_attributes, x.resolved_attributes);
        QCOMPARE(y.mne_cpp_version, x.mne_cpp_version);
        QCOMPARE(y.compiler_info, x.compiler_info);
        QCOMPARE(y.os_info, x.os_info);
        QCOMPARE(y.host_name, x.host_name);
        QCOMPARE(y.external_tool_version, x.external_tool_version);
        QCOMPARE(y.started_at, x.started_at);
        QCOMPARE(y.finished_at, x.finished_at);
        QCOMPARE(y.wall_time_ms, x.wall_time_ms);
        QCOMPARE(y.peak_memory_bytes, x.peak_memory_bytes);
        QCOMPARE(y.random_seed, x.random_seed);
    };
    for (const ProjectVerification& v : {full, ProjectVerification()}) {
        same(v, ProjectVerification::from_json(v.to_json()));
        if (QTest::currentTestFailed())
            return;
        same(v, ProjectVerification::from_cbor(v.to_cbor()));
        if (QTest::currentTestFailed())
            return;
    }
}

//=============================================================================================================
// PipelineNode with IPC / Script exec modes and verification
//=============================================================================================================

void TestMnaSerialization::testNodeExecModeIpcJson()
{
    PipelineNode node;
    node.id = "freesurfer_recon";
    node.op_type = "recon_all";
    node.exec_mode = ExecutionMode::Ipc;
    node.ipc_command = "recon-all";
    node.ipc_args = {"-s", "sub-01", "-all"};
    node.ipc_work_dir = "/data/freesurfer";
    node.ipc_transport = "subprocess";

    JSONObject json = node.to_json();
    PipelineNode restored = PipelineNode::from_json(json);

    QCOMPARE(restored.exec_mode, ExecutionMode::Ipc);
    QCOMPARE(restored.ipc_command, "recon-all");
    QCOMPARE(restored.ipc_args.size(), std::size_t(3));
    QCOMPARE(restored.ipc_work_dir, "/data/freesurfer");
    QCOMPARE(restored.ipc_transport, "subprocess");
}

void TestMnaSerialization::testNodeExecModeScriptJson()
{
    PipelineNode node;
    node.id = "py_bandpass";
    node.op_type = "custom_filter";
    node.exec_mode = ExecutionMode::Script;
    node.script.language = "python";
    node.script.interpreter = "python3";
    node.script.code = "import mne\nraw.filter(1, 40)";

    JSONObject json = node.to_json();
    PipelineNode restored = PipelineNode::from_json(json);

    QCOMPARE(restored.exec_mode, ExecutionMode::Script);
    QCOMPARE(restored.script.language, "python");
    QCOMPARE(restored.script.code, "import mne\nraw.filter(1, 40)");
}

void TestMnaSerialization::testNodeExecModeCbor_data()
{
    QTest::addColumn<int>("exec_mode");
    QTest::addColumn<QString>("label");

    QTest::newRow("Batch") << static_cast<int>(ExecutionMode::Batch) << "Batch";
    QTest::newRow("Stream") << static_cast<int>(ExecutionMode::Stream) << "Stream";
    QTest::newRow("Ipc") << static_cast<int>(ExecutionMode::Ipc) << "Ipc";
    QTest::newRow("Script") << static_cast<int>(ExecutionMode::Script) << "Script";
}

void TestMnaSerialization::testNodeExecModeCbor()
{
    QFETCH(int, exec_mode);

    PipelineNode node;
    node.id = "test_node";
    node.op_type = "test_op";
    node.exec_mode = static_cast<ExecutionMode>(exec_mode);

    CBORMap cbor = node.to_cbor();
    PipelineNode restored = PipelineNode::from_cbor(cbor);

    QCOMPARE(static_cast<int>(restored.exec_mode), exec_mode);
}

void TestMnaSerialization::testNodeRoundTripsEveryField_data()
{
    QTest::addColumn<int>("exec_mode");
    QTest::addColumn<bool>("cbor");

    const std::pair<const char*, ExecutionMode> modes[] = {{"batch", ExecutionMode::Batch},
                                                           {"stream", ExecutionMode::Stream},
                                                           {"ipc", ExecutionMode::Ipc},
                                                           {"script", ExecutionMode::Script}};
    for (const auto& [name, mode] : modes) {
        QTest::addRow("%s-json", name) << static_cast<int>(mode) << false;
        QTest::addRow("%s-cbor", name) << static_cast<int>(mode) << true;
    }
}

void TestMnaSerialization::testNodeRoundTripsEveryField()
{
    QFETCH(int, exec_mode);
    QFETCH(bool, cbor);

    PipelineNode node;
    node.id = "node";
    node.op_type = "op";
    node.exec_mode = static_cast<ExecutionMode>(exec_mode);
    node.attributes = {{"lambda", 0.1}, {"method", "dSPM"}};
    node.ipc_command = "tool";
    node.ipc_args = {"--in", "{{input}}"};
    node.ipc_work_dir = "/tmp";
    node.ipc_transport = "stdio";
    node.script.language = "python";
    node.script.interpreter = "python3";
    node.script.code = "print(1)";
    node.tool_version = "2.4.0";
    node.executed_at = utc(2026, 10, 19, 12, 30, 0);
    node.dirty = false;
    node.extras.insert("x_custom", 42);

    for (int kind = 0; kind <= static_cast<int>(PortDataKind::Custom); ++kind) {
        PipelinePort port;
        port.name = std::format("p{}", kind);
        port.data_kind = static_cast<PortDataKind>(kind);
        port.direction = kind % 2 ? PortDirection::Output : PortDirection::Input;
        port.source_node_id = "upstream";
        port.source_port_name = "out";
        port.stream_protocol = "lsl";
        port.stream_endpoint = "type='EEG'";
        port.stream_buffer_ms = 100 + kind;
        port.cached_result_path = "cache.fif";
        port.cached_result_hash = "sha256:abc";
        port.extras.insert("x_port", kind);
        (kind % 2 ? node.outputs : node.inputs).push_back(port);
    }

    const PipelineNode restored = cbor ? PipelineNode::from_cbor(node.to_cbor()) : PipelineNode::from_json(node.to_json());

    // Fields that are only written for the matching exec mode do not survive the others.
    const bool ipc = node.exec_mode == ExecutionMode::Ipc;
    QCOMPARE(restored.ipc_args, ipc ? node.ipc_args : StringList());
    QCOMPARE(restored.script.code, node.exec_mode == ExecutionMode::Script ? node.script.code : std::string());
    QCOMPARE(restored.executed_at, node.executed_at);
    QCOMPARE(restored.dirty, false);
    QCOMPARE(restored.extras["x_custom"].to_int(), 42);
    QCOMPARE(restored.attributes, node.attributes);
    QCOMPARE(restored.inputs.size() + restored.outputs.size(), static_cast<std::size_t>(PortDataKind::Custom) + 1);
    for (const std::vector<PipelinePort>* ports : {&node.inputs, &node.outputs}) {
        const std::vector<PipelinePort>& got = ports == &node.inputs ? restored.inputs : restored.outputs;
        for (std::size_t i = 0; i < ports->size(); ++i)
            QCOMPARE(got[i].to_json(), (*ports)[i].to_json());
    }
}

void TestMnaSerialization::testNodeWithVerificationRoundTrip()
{
    PipelineNode node;
    node.id = "inverse_compute";
    node.op_type = "mne_compute_mne";
    node.tool_version = "2.2.0";
    node.executed_at = now();
    node.dirty = true;

    // Add verification
    ProjectVerificationCheck check;
    check.id = "inv_rank";
    check.phase = "post";
    check.expression = "rank > 0";
    check.severity = "error";
    node.verification.checks.push_back(check);
    node.verification.explanation = "MNE inverse computation";
    node.verification.provenance.mne_cpp_version = "2.2.0";

    // JSON
    JSONObject json = node.to_json();
    PipelineNode rJ = PipelineNode::from_json(json);
    QCOMPARE(rJ.verification.explanation, "MNE inverse computation");
    QCOMPARE(rJ.verification.checks.size(), std::size_t(1));
    QCOMPARE(rJ.dirty, true);

    // CBOR
    CBORMap cbor = node.to_cbor();
    PipelineNode rC = PipelineNode::from_cbor(cbor);
    QCOMPARE(rC.verification.checks[0].id, "inv_rank");
    QCOMPARE(rC.verification.provenance.mne_cpp_version, "2.2.0");
}

//=============================================================================================================
// ParameterBinding
//=============================================================================================================

void TestMnaSerialization::testParamBindingDefaults()
{
    ParameterBinding binding;
    QVERIFY(binding.target_path.empty());
    QVERIFY(binding.expression.empty());
    QVERIFY(binding.trigger.empty());
    QCOMPARE(binding.period_ms, 0);
    QVERIFY(binding.dependencies.empty());
}

void TestMnaSerialization::testParamBindingJsonRoundTrip()
{
    ParameterBinding binding;
    binding.target_path = "inverse_compute/lambda2";
    binding.expression = "clamp(ref('noise_est/snr') * 0.1, 0.01, 1.0)";
    binding.trigger = "on_change";
    binding.period_ms = 0;
    binding.dependencies = {"noise_est/snr"};

    JSONObject json = binding.to_json();
    ParameterBinding restored = ParameterBinding::from_json(json);

    QCOMPARE(restored.target_path, binding.target_path);
    QCOMPARE(restored.expression, binding.expression);
    QCOMPARE(restored.trigger, "on_change");
    QCOMPARE(restored.dependencies.size(), std::size_t(1));
    QCOMPARE(restored.dependencies.front(), "noise_est/snr");
}

void TestMnaSerialization::testParamBindingCborRoundTrip()
{
    ParameterBinding binding;
    binding.target_path = "filter/cutoff_hz";
    binding.expression = "40.0";
    binding.trigger = "periodic";
    binding.period_ms = 1000;
    binding.dependencies = {"input/sfreq", "input/nfft"};

    CBORMap cbor = binding.to_cbor();
    ParameterBinding restored = ParameterBinding::from_cbor(cbor);

    QCOMPARE(restored.target_path, "filter/cutoff_hz");
    QCOMPARE(restored.trigger, "periodic");
    QCOMPARE(restored.period_ms, 1000);
    QCOMPARE(restored.dependencies.size(), std::size_t(2));

    // Both encodings store a period only for a periodic trigger with one, and dependencies only when there are some
    binding.dependencies.clear();
    for (const std::string trigger : {"periodic", "on_change"}) {
        binding.trigger = trigger;
        for (const int period : {0, 250}) {
            binding.period_ms = period;
            const int stored = trigger == "periodic" ? period : 0;
            QCOMPARE(binding.to_cbor().contains("period_ms"), stored > 0);
            QCOMPARE(binding.to_json().contains("period_ms"), stored > 0);
            QCOMPARE(ParameterBinding::from_cbor(binding.to_cbor()).period_ms, stored);
            QCOMPARE(ParameterBinding::from_json(binding.to_json()).period_ms, stored);
            QVERIFY(!binding.to_cbor().contains("dependencies"));
            QVERIFY(!binding.to_json().contains("dependencies"));
        }
    }
}

//=============================================================================================================
// ParameterTree
//=============================================================================================================

void TestMnaSerialization::testParamTreeSetGet()
{
    ParameterTree tree;
    tree.set_param("inverse/lambda2", 0.111);
    tree.set_param("inverse/method", "dSPM");
    tree.set_param("filter/lfreq", 1.0);

    QCOMPARE(tree.param("inverse/lambda2").to_double(), 0.111);
    QCOMPARE(tree.param("inverse/method").to_std_string(), std::string("dSPM"));
    QCOMPARE(tree.param("filter/lfreq").to_double(), 1.0);
    QVERIFY(tree.param("nonexistent").is_undefined());
}

void TestMnaSerialization::testParamTreeHasParam()
{
    ParameterTree tree;
    QVERIFY(!tree.has_param("x"));
    tree.set_param("x", 42);
    QVERIFY(tree.has_param("x"));
}

void TestMnaSerialization::testParamTreeAllPaths()
{
    ParameterTree tree;
    tree.set_param("a/b", 1);
    tree.set_param("a/c", 2);
    tree.set_param("d", 3);

    QCOMPARE(tree.all_paths(), (StringList{"a/b", "a/c", "d"}));
}

void TestMnaSerialization::testParamTreeBindings()
{
    ParameterTree tree;

    ParameterBinding b1;
    b1.target_path = "node1/attr1";
    b1.expression = "42";
    b1.trigger = "manual";
    tree.add_binding(b1);

    QVERIFY(tree.has_binding("node1/attr1"));
    QCOMPARE(tree.bindings().size(), 1);

    tree.remove_binding("node1/attr1");
    QVERIFY(!tree.has_binding("node1/attr1"));
    QCOMPARE(tree.bindings().size(), 0);
}

void TestMnaSerialization::testParamTreeEvaluateExpression()
{
    ParameterTree tree;

    // ref() expression that looks up from results map
    JSONObject results;
    results["step1::output"] = 42;

    const JSONValue val = tree.evaluate_expression("ref('step1::output')", results);
    QCOMPARE(val.to_int(), 42);

    // An unresolved ref stays unresolved inside functions instead of evaluating as 0
    QVERIFY(tree.evaluate_expression("clamp(ref('missing::out') * 2, 1, 5)", results).is_undefined());

    tree.set_param("p/gain", 2.0);
    results["a::x"] = 3.0;
    results["zero"] = 0.0;
    auto eval = [&](std::string_view expr) {
        return tree.evaluate_expression(expr, results);
    };

    const std::pair<std::string_view, bool> comparisons[] = {
        {"1 < 2", true}, {"4 < 3", false}, {"2 <= 2", true}, {"3 >= 4", false}, {"2 == 2", true}, {"2 != 2", false}, {"5 > 4", true}, {"ref('a::x') > 2", true}, {"p/gain >= 2.5", false}, {" true ", true}, {"false", false}};
    for (const auto& c : comparisons) {
        const JSONValue v = eval(c.first);
        QVERIFY(v.is_bool());
        QCOMPARE(v.to_bool(), c.second);
    }
    QVERIFY(eval("ref('nope') > 1").is_undefined());
    QVERIFY(eval("1 < ref('nope')").is_undefined());

    const std::pair<std::string_view, double> numeric[] = {
        {"ref('p/gain')", 2.0}, {"clamp(ref('a::x'), 0, 1)", 1.0}, {"clamp(-5, 0, 1)", 0.0}, {"clamp(0.5, 0, 1)", 0.5}, {"scale(ref('a::x'), 0.5)", 1.5}, {"threshold(ref('a::x'), 2.5, 10, 20)", 10.0}, {"threshold(ref('a::x'), 3.5, 10, 20)", 20.0}, {"lerp(0, 10, 0.25)", 2.5}, {" 1e-3 ", 1e-3}, {"p/gain", 2.0}, {"a::x", 3.0}, {"ref('a::x') * 4", 12.0}, {"1 / (ref('a::x') + 1)", 0.25}, {"ref('a::x') + 0.5", 3.5}};
    for (const auto& n : numeric) {
        const JSONValue v = eval(n.first);
        QVERIFY2(v.is_number(), n.first.data());
        QCOMPARE(v.to_double(), n.second);
    }

    const std::string_view invalid[] = {"scale(ref('nope'), 2)", "threshold(ref('nope'), 1, 2, 3)", "lerp(0, 10, ref('nope'))", "unknown_name",
                                        "ref('nope') * 4", "2 / (ref('zero'))", "2 / (ref('nope'))", "ref('nope') + 1", "foo bar"};
    for (const std::string_view expr : invalid) {
        QVERIFY2(eval(expr).is_undefined(), expr.data());
    }
}

void TestMnaSerialization::testParamTreeEvaluateBindings()
{
    ParameterTree tree;
    tree.set_param("out/d", 5.0);

    const std::vector<StringList> specs = {{"out/a", "ref('a::x') * 2", "on_change"},
                                           {"out/b", "ref('nope')", "on_change"},
                                           {"out/c", "7", "manual"},
                                           {"out/d", "5", "periodic"}};
    for (const StringList& s : specs) {
        ParameterBinding b;
        b.target_path = s[0];
        b.expression = s[1];
        b.trigger = s[2];
        tree.add_binding(b);
    }

    JSONObject results;
    results["a::x"] = 3.0;
    QCOMPARE(tree.evaluate(results), StringList{"out/a"});
    QCOMPARE(tree.param("out/a").to_double(), 6.0);
    QVERIFY(!tree.has_param("out/b"));
    QVERIFY(!tree.has_param("out/c"));
    QCOMPARE(tree.param("out/d").to_double(), 5.0);
    QVERIFY(tree.evaluate(results).empty());
}

void TestMnaSerialization::testParamTreeJsonRoundTrip()
{
    ParameterTree tree;
    tree.set_param("inverse/lambda2", 0.111);
    tree.set_param("inverse/method", "dSPM");

    ParameterBinding b;
    b.target_path = "inverse/snr";
    b.expression = "3.0";
    b.trigger = "manual";
    tree.add_binding(b);

    JSONObject json = tree.to_json();
    ParameterTree restored = ParameterTree::from_json(json);

    // Unbound params survive round-trip
    QCOMPARE(restored.param("inverse/lambda2").to_double(), 0.111);
    QCOMPARE(restored.param("inverse/method").to_std_string(), std::string("dSPM"));
    // Binding survives round-trip
    QVERIFY(restored.has_binding("inverse/snr"));
}

//=============================================================================================================
// OperationSchema
//=============================================================================================================

void TestMnaSerialization::testOpSchemaValidateValidNode()
{
    OperationSchema schema;
    schema.op_type = "my_filter";

    OperationSchemaPort inPort;
    inPort.name = "raw";
    inPort.data_kind = PortDataKind::FiffRaw;
    inPort.required = true;
    schema.input_ports.push_back(inPort);

    OperationSchemaPort outPort;
    outPort.name = "filtered";
    outPort.data_kind = PortDataKind::FiffRaw;
    outPort.required = true;
    schema.output_ports.push_back(outPort);

    OperationSchemaAttribute attr;
    attr.name = "cutoff_hz";
    attr.type = OperationAttributeType::Double;
    attr.required = true;
    schema.attributes.push_back(attr);

    // Build a valid node
    PipelineNode node;
    node.op_type = "my_filter";
    PipelinePort in;
    in.name = "raw";
    in.data_kind = PortDataKind::FiffRaw;
    in.direction = PortDirection::Input;
    PipelinePort out;
    out.name = "filtered";
    out.data_kind = PortDataKind::FiffRaw;
    out.direction = PortDirection::Output;
    node.inputs.push_back(in);
    node.outputs.push_back(out);
    node.attributes["cutoff_hz"] = 40.0;

    QCOMPARE(schema.validate(node), StringList());
}

void TestMnaSerialization::testOpSchemaValidateMissingInput()
{
    OperationSchema schema;
    schema.op_type = "my_op";

    OperationSchemaPort reqPort;
    reqPort.name = "epochs";
    reqPort.data_kind = PortDataKind::Epochs;
    reqPort.required = true;
    schema.input_ports.push_back(reqPort);

    PipelineNode node;
    node.op_type = "my_op";
    // No inputs

    QVERIFY(!schema.validate(node).empty());
}

void TestMnaSerialization::testOpSchemaValidateMissingAttribute()
{
    OperationSchema schema;
    schema.op_type = "my_op";

    OperationSchemaAttribute reqAttr;
    reqAttr.name = "n_components";
    reqAttr.type = OperationAttributeType::Int;
    reqAttr.required = true;
    schema.attributes.push_back(reqAttr);

    PipelineNode node;
    node.op_type = "my_op";
    // Missing required attribute

    QVERIFY(!schema.validate(node).empty());
}

void TestMnaSerialization::testOpSchemaValidateExtraInputOk()
{
    // Extra inputs beyond schema should not fail validation
    OperationSchema schema;
    schema.op_type = "simple_op";

    PipelineNode node;
    node.op_type = "simple_op";
    PipelinePort extra;
    extra.name = "extra_input";
    extra.direction = PortDirection::Input;
    node.inputs.push_back(extra);

    QVERIFY(schema.validate(node).empty());
}

//=============================================================================================================
// PipelineGraph serialization
//=============================================================================================================

void TestMnaSerialization::testGraphJsonRoundTrip()
{
    PipelineGraph graph;

    PipelineNode n1;
    n1.id = "read_raw";
    n1.op_type = "fiff_read_raw";
    PipelinePort n1out;
    n1out.name = "raw";
    n1out.data_kind = PortDataKind::FiffRaw;
    n1out.direction = PortDirection::Output;
    n1.outputs.push_back(n1out);
    graph.add_node(n1);

    PipelineNode n2;
    n2.id = "filter";
    n2.op_type = "bandpass_filter";
    PipelinePort n2in;
    n2in.name = "raw";
    n2in.data_kind = PortDataKind::FiffRaw;
    n2in.direction = PortDirection::Input;
    n2.inputs.push_back(n2in);
    PipelinePort n2out;
    n2out.name = "filtered";
    n2out.data_kind = PortDataKind::FiffRaw;
    n2out.direction = PortDirection::Output;
    n2.outputs.push_back(n2out);
    graph.add_node(n2);

    graph.connect("read_raw", "raw", "filter", "raw");

    JSONObject json = graph.to_json();
    PipelineGraph restored = PipelineGraph::from_json(json);

    QCOMPARE(restored.nodes().size(), 2);
    QVERIFY(restored.has_node("read_raw"));
    QVERIFY(restored.has_node("filter"));
}

void TestMnaSerialization::testGraphCborRoundTrip()
{
    PipelineGraph graph;

    PipelineNode n1;
    n1.id = "src";
    n1.op_type = "source_op";
    PipelinePort n1out;
    n1out.name = "data";
    n1out.direction = PortDirection::Output;
    n1.outputs.push_back(n1out);
    graph.add_node(n1);

    CBORMap cbor = graph.to_cbor();
    PipelineGraph restored = PipelineGraph::from_cbor(cbor);

    QCOMPARE(restored.nodes().size(), 1);
    QVERIFY(restored.has_node("src"));
}

void TestMnaSerialization::testGraphWithParamTree()
{
    PipelineGraph graph;
    graph.param_tree.set_param("global/sfreq", 1000.0);
    graph.param_tree.set_param("global/n_channels", 306);

    PipelineNode n1;
    n1.id = "node1";
    n1.op_type = "op1";
    graph.add_node(n1);

    PipelinePort in;
    in.name = "raw";
    graph.graph_inputs.push_back(in);
    PipelinePort out;
    out.name = "stc";
    out.direction = PortDirection::Output;
    graph.graph_outputs.push_back(out);

    // The parameter tree and the graph ports survive both encodings
    for (const PipelineGraph& restored : {PipelineGraph::from_json(graph.to_json()), PipelineGraph::from_cbor(graph.to_cbor())}) {
        QCOMPARE(restored.param_tree.param("global/sfreq").to_double(), 1000.0);
        QCOMPARE(restored.param_tree.param("global/n_channels").to_int(), 306);
        QCOMPARE(restored.graph_inputs.size(), std::size_t(1));
        QCOMPARE(restored.graph_inputs[0].name, std::string("raw"));
        QCOMPARE(restored.graph_outputs.size(), std::size_t(1));
        QCOMPARE(restored.graph_outputs[0].name, std::string("stc"));
    }
}

//=============================================================================================================
// Full project with embedded data → file round-trip
//=============================================================================================================

void TestMnaSerialization::testProjectEmbeddedMnxRoundTrip()
{
    Project proj;
    proj.name = "Embedded Test";

    ProjectFileRef ref;
    ref.role = ProjectFileRole::Surface;
    ref.path = "sub-01/anat/lh.pial";
    ref.format = "pial";
    ref.embedded = true;
    ref.data.assign(512, std::byte{0xAA});
    ref.size_bytes = static_cast<std::int64_t>(ref.data.size());

    Recording rec;
    rec.id = "rec-01";
    rec.files.push_back(ref);

    Session sess;
    sess.id = "ses-01";
    sess.recordings.push_back(rec);

    Subject subj;
    subj.id = "sample";
    subj.sessions.push_back(sess);
    proj.subjects.push_back(subj);

    // Write as .mnx
    const QString mnxPath = m_tempDir.filePath("embedded_test.mnx");
    QVERIFY(MnaFile::write(proj, fs(mnxPath)));

    // Read back
    Project restored = MnaFile::read(fs(mnxPath)).value();
    QCOMPARE(restored.name, "Embedded Test");
    QCOMPARE(restored.subjects.size(), std::size_t(1));
    QCOMPARE(restored.subjects[0].sessions[0].recordings[0].files.size(), std::size_t(1));

    const ProjectFileRef& rRef = restored.subjects[0].sessions[0].recordings[0].files[0];
    QCOMPARE(rRef.embedded, true);
    QCOMPARE(rRef.data, std::vector<std::byte>(512, std::byte{0xAA}));
    QCOMPARE(rRef.role, ProjectFileRole::Surface);
}

void TestMnaSerialization::testProjectEmbeddedMnaRoundTrip()
{
    Project proj;
    proj.name = "JSON Embedded Test";

    ProjectFileRef ref;
    ref.role = ProjectFileRole::Annotation;
    ref.path = "lh.aparc.annot";
    ref.embedded = true;
    ref.data = bytes({0x00, 0x01, 0x02, 0x03, 0x04, 0x05});
    ref.size_bytes = static_cast<std::int64_t>(ref.data.size());

    Recording rec;
    rec.id = "rec-01";
    rec.files.push_back(ref);

    Session sess;
    sess.id = "ses-01";
    sess.recordings.push_back(rec);

    Subject subj;
    subj.id = "s01";
    subj.sessions.push_back(sess);
    proj.subjects.push_back(subj);

    const QString mnaPath = m_tempDir.filePath("embedded_test.mna");
    QVERIFY(MnaFile::write(proj, fs(mnaPath)));

    Project restored = MnaFile::read(fs(mnaPath)).value();
    QCOMPARE(restored.subjects[0].sessions[0].recordings[0].files[0].embedded, true);
    QCOMPARE(restored.subjects[0].sessions[0].recordings[0].files[0].data, bytes({0x00, 0x01, 0x02, 0x03, 0x04, 0x05}));
}

void TestMnaSerialization::testProjectMultiSubjectRoundTrip()
{
    Project proj;
    proj.name = "Multi-Subject";

    // Create 3 subjects, each with 2 sessions, each with 2 files
    for (int si = 0; si < 3; ++si) {
        Subject subj;
        subj.id = std::format("sub-{:02}", si + 1);

        for (int sei = 0; sei < 2; ++sei) {
            Session sess;
            sess.id = std::format("ses-{:02}", sei + 1);

            Recording rec;
            rec.id = "rec-01";

            ProjectFileRef raw;
            raw.role = ProjectFileRole::Raw;
            raw.path = std::format("sub-{:02}/ses-{:02}/meg/raw.fif", si + 1, sei + 1);
            raw.embedded = true;
            raw.data.assign(64, static_cast<std::byte>(si * 10 + sei));
            raw.size_bytes = static_cast<std::int64_t>(raw.data.size());
            rec.files.push_back(raw);

            ProjectFileRef stc;
            stc.role = ProjectFileRole::SourceEstimate;
            stc.path = std::format("sub-{:02}/ses-{:02}/source/result.stc", si + 1, sei + 1);
            stc.embedded = true;
            stc.data.assign(32, static_cast<std::byte>(si * 10 + sei + 100));
            stc.size_bytes = static_cast<std::int64_t>(stc.data.size());
            rec.files.push_back(stc);

            sess.recordings.push_back(rec);
            subj.sessions.push_back(sess);
        }
        proj.subjects.push_back(subj);
    }

    // MNX round-trip
    const QString mnxPath = m_tempDir.filePath("multi_subj.mnx");
    QVERIFY(MnaFile::write(proj, fs(mnxPath)));
    Project restored = MnaFile::read(fs(mnxPath)).value();

    QCOMPARE(restored.subjects.size(), std::size_t(3));
    for (std::size_t si = 0; si < 3; ++si) {
        QCOMPARE(restored.subjects[si].sessions.size(), std::size_t(2));
        for (std::size_t sei = 0; sei < 2; ++sei) {
            QCOMPARE(restored.subjects[si].sessions[sei].recordings[0].files.size(), std::size_t(2));
            const auto& files = restored.subjects[si].sessions[sei].recordings[0].files;
            QCOMPARE(files[0].role, ProjectFileRole::Raw);
            QCOMPARE(files[0].data.size(), std::size_t(64));
            QCOMPARE(files[1].role, ProjectFileRole::SourceEstimate);
            QCOMPARE(files[1].data.size(), std::size_t(32));
        }
    }
}

//=============================================================================================================
// Edge cases — empty structs
//=============================================================================================================

void TestMnaSerialization::testEmptyScriptRoundTrip()
{
    PipelineScript empty;
    JSONObject json = empty.to_json();
    PipelineScript restored = PipelineScript::from_json(json);
    QVERIFY(restored.language.empty());
    QVERIFY(restored.code.empty());
    QCOMPARE(restored.keep_temp_file, false);

    CBORMap cbor = empty.to_cbor();
    PipelineScript rC = PipelineScript::from_cbor(cbor);
    QVERIFY(rC.language.empty());
}

void TestMnaSerialization::testEmptyVerificationRoundTrip()
{
    ProjectVerification empty;
    JSONObject json = empty.to_json();
    ProjectVerification restored = ProjectVerification::from_json(json);
    QVERIFY(restored.explanation.empty());
    QVERIFY(restored.checks.empty());
    QVERIFY(restored.pre_results.empty());
    QVERIFY(restored.post_results.empty());
}

void TestMnaSerialization::testEmptyProvenanceRoundTrip()
{
    Provenance empty;
    JSONObject json = empty.to_json();
    Provenance restored = Provenance::from_json(json);
    QVERIFY(restored.mne_cpp_version.empty());
    QCOMPARE(restored.wall_time_ms, std::int64_t(0));
    QCOMPARE(restored.peak_memory_bytes, std::int64_t(0));
    QCOMPARE(restored.random_seed, std::int64_t(-1));
}

void TestMnaSerialization::testNodeWithAllExecModes_data()
{
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("modeStr");

    QTest::newRow("Batch") << static_cast<int>(ExecutionMode::Batch) << "Batch";
    QTest::newRow("Stream") << static_cast<int>(ExecutionMode::Stream) << "Stream";
    QTest::newRow("Ipc") << static_cast<int>(ExecutionMode::Ipc) << "Ipc";
    QTest::newRow("Script") << static_cast<int>(ExecutionMode::Script) << "Script";
}

void TestMnaSerialization::testNodeWithAllExecModes()
{
    QFETCH(int, mode);

    PipelineNode node;
    node.id = "test_node";
    node.op_type = "test_op";
    node.exec_mode = static_cast<ExecutionMode>(mode);

    // JSON
    JSONObject json = node.to_json();
    PipelineNode rJ = PipelineNode::from_json(json);
    QCOMPARE(static_cast<int>(rJ.exec_mode), mode);

    // CBOR
    CBORMap cbor = node.to_cbor();
    PipelineNode rC = PipelineNode::from_cbor(cbor);
    QCOMPARE(static_cast<int>(rC.exec_mode), mode);
}

//=============================================================================================================
// TEST MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMnaSerialization)
#include "test_mna_serialization.moc"
