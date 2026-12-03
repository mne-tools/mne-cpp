//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_preproc_helpers.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Tests for preprocessing tool helper functions and runs of the preprocessing tools.
 *
 *           The tool runs use the fixtures of data/ (make_preproc_oracle.py) and compare the outputs with what
 *           MNE-Python gives for the same inputs (mne.find_events, mne.Epochs.average, mne.compute_covariance,
 *           mne.compute_proj_epochs, mne.Evoked.apply_baseline, read_raw_fif of skipped data) and with the
 *           conventions of the MNE-C tools. mne_compensate_data is compared with the CTF fixtures of
 *           test_fwd_ctf_comp_python, written by apply_gradient_compensation.
 */

//=============================================================================================================
// Include tool sources
//=============================================================================================================

// --- mne_insert_4D_comp ---
#define main _insert_4d_main_unused
#include "../../tools/preprocessing/mne_insert_4D_comp/main.cpp"
#undef main

// --- mne_rename_channels ---
#define main _rename_ch_main_unused
#include "../../tools/preprocessing/mne_rename_channels/main.cpp"
#undef main

// --- mne_mark_bad_channels ---
#define main _mark_bad_main_unused
#include "../../tools/preprocessing/mne_mark_bad_channels/main.cpp"
#undef main

// --- mne_create_comp_data ---
#define main _create_comp_main_unused
#include "../../tools/preprocessing/mne_create_comp_data/main.cpp"
#undef main

#include <mne/core/channel_name.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/core/events.h>
#include <mne/io/fiff/fiff_events_io.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_sparse_matrix.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>
#include <QTemporaryFile>
#include <QTemporaryDir>
#include <QTextStream>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>

//=============================================================================================================

class TestToolPreprocHelpers : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    // --- readSensorPositions tests ---
    void testReadSensorPositionsBasic();
    void testReadSensorPositionsComments();
    void testReadSensorPositionsMmToMeters();

    // --- procrustes tests ---
    void testProcrustesIdentity();
    void testProcrustesTranslation();
    void testProcrustesRotation();
    void testProcrustesOrthogonal();

    // --- readRefData tests ---
    void testReadRefDataBasic();
    void testReadRefDataDimensions();
    void testReadRefDataComments();

    // --- explainKind tests ---
    void testExplainKindMEG();
    void testExplainKindEEG();
    void testExplainKindEOG();
    void testExplainKindEMG();
    void testExplainKindECG();
    void testExplainKindMISC();
    void testExplainKindSTIM();
    void testExplainKindUnknown();

    // --- readAliases tests ---
    void testReadAliasesBasic();
    void testReadAliasesReverse();
    void testReadAliasesWithKind();
    void testReadAliasesTruncation();
    void testReadAliasesComments();

    // --- readBadChannelList tests ---
    void testReadBadChannelListBasic();
    void testReadBadChannelListComments();
    void testReadBadChannelListEmpty();

    // --- readAsciiMatrix tests ---
    void testReadAsciiMatrixBasic();
    void testReadAsciiMatrixNames();
    void testReadAsciiMatrixValues();

    // --- Tool runs against the MNE-Python oracle and MNE-C conventions ---
    void testProcessRawAveragesCovAndEvents();
    void testProcessRawEventFilesAndDecimation();
    void testProcessRawProjections();
    void testProcessRawOptionsAndErrors();
    void testProcessRawCompensation();
    void testCompensateDataMatchesMnePython();
    void testCompensateDataErrors();
    void testChangeBaselinesMatchesApplyBaseline();
    void testDacqAnnotatorStimChannelMatchesFindEvents();
    void testDacqAnnotatorEditsEvents();
    void testDacqAnnotatorErrors();
    void testFixStim14KeepsLowBits();
    void testFixStim14Errors();
    void testToggleSkipsMatchesMnePython();
    void testAddToMeasInfoInsertsIntoMeasInfo();
    void testAddToMeasInfoErrors();
    void testMakeDerivationsMatchesMneC();
    void testCreateCompDataMatchesMneC();
    void testCreateCompDataErrors();

    void cleanupTestCase();

private:
    /** Runs the tool @p name of the build with @p args in @p workDir; returns its exit code, -1 if it did not finish. */
    int runTool(const QString& name, const QStringList& args, QString* output = nullptr, const QString& workDir = {}) const;
    /** @return A writable copy of the fixture @p name in the temporary directory, named @p target if given. */
    QString copyFixture(const QString& name, const QString& target = {}) const;

    QString m_sResourcePath;
    QString m_binDir;
    QJsonObject m_oracle;
    QTemporaryDir m_tmpDir;
};

//=============================================================================================================

void TestToolPreprocHelpers::initTestCase()
{
    QString binDir = QCoreApplication::applicationDirPath();
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
    m_binDir = binDir + "/../bin";
    QVERIFY(m_tmpDir.isValid());

    QFile oracle(QStringLiteral(TOOL_DATA_DIR "/preproc_oracle.json"));
    QVERIFY(oracle.open(QIODevice::ReadOnly));
    m_oracle = QJsonDocument::fromJson(oracle.readAll()).object();
    QVERIFY(!m_oracle.isEmpty());
}

//=============================================================================================================
// readSensorPositions tests
//=============================================================================================================

void TestToolPreprocHelpers::testReadSensorPositionsBasic()
{
    QString fname = m_tmpDir.path() + "/sensors.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "CH01  10.0  20.0  30.0\n";
    out << "CH02  40.0  50.0  60.0\n";
    out << "CH03  70.0  80.0  90.0\n";
    f.close();

    MatrixX3f pos;
    StringList names;
    QVERIFY(readSensorPositions(fname.toStdString(), pos, names));
    QCOMPARE(pos.rows(), (Eigen::Index)3);
    QCOMPARE(static_cast<int>(names.size()), 3);
    QCOMPARE(names[0], std::string("CH01"));
    QCOMPARE(names[1], std::string("CH02"));
    QCOMPARE(names[2], std::string("CH03"));
}

void TestToolPreprocHelpers::testReadSensorPositionsComments()
{
    QString fname = m_tmpDir.path() + "/sensors_comments.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "# comment line\n";
    out << "CH01  10.0  20.0  30.0\n";
    out << "\n";
    out << "# another comment\n";
    out << "CH02  40.0  50.0  60.0\n";
    f.close();

    MatrixX3f pos;
    StringList names;
    QVERIFY(readSensorPositions(fname.toStdString(), pos, names));
    QCOMPARE(pos.rows(), (Eigen::Index)2);
    QCOMPARE(static_cast<int>(names.size()), 2);
}

void TestToolPreprocHelpers::testReadSensorPositionsMmToMeters()
{
    QString fname = m_tmpDir.path() + "/sensors_mm.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "CH01  1000.0  2000.0  3000.0\n";
    f.close();

    MatrixX3f pos;
    StringList names;
    QVERIFY(readSensorPositions(fname.toStdString(), pos, names));
    // mm -> meters conversion: 1000mm = 1.0m
    QVERIFY(qAbs(pos(0, 0) - 1.0f) < 1e-4f);
    QVERIFY(qAbs(pos(0, 1) - 2.0f) < 1e-4f);
    QVERIFY(qAbs(pos(0, 2) - 3.0f) < 1e-4f);
}

//=============================================================================================================
// procrustes tests
//=============================================================================================================

void TestToolPreprocHelpers::testProcrustesIdentity()
{
    MatrixX3f src(4, 3);
    src << 1, 0, 0,
        0, 1, 0,
        0, 0, 1,
        1, 1, 1;

    Matrix4f T = procrustes(src, src);
    // Should be identity
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            QVERIFY(qAbs(T(i, j) - (i == j ? 1.0f : 0.0f)) < 1e-4f);
}

void TestToolPreprocHelpers::testProcrustesTranslation()
{
    MatrixX3f src(3, 3);
    src << 0, 0, 0,
        1, 0, 0,
        0, 1, 0;

    Vector3f offset(5.0f, 10.0f, 15.0f);
    MatrixX3f tgt = src.rowwise() + offset.transpose();

    Matrix4f T = procrustes(src, tgt);
    // Translation should be (5, 10, 15)
    QVERIFY(qAbs(T(0, 3) - 5.0f) < 1e-3f);
    QVERIFY(qAbs(T(1, 3) - 10.0f) < 1e-3f);
    QVERIFY(qAbs(T(2, 3) - 15.0f) < 1e-3f);
}

void TestToolPreprocHelpers::testProcrustesRotation()
{
    // 90 degree rotation about Z axis
    MatrixX3f src(3, 3);
    src << 1, 0, 0,
        0, 1, 0,
        0, 0, 1;

    MatrixX3f tgt(3, 3);
    tgt << 0, 1, 0,
        -1, 0, 0,
        0, 0, 1;

    Matrix4f T = procrustes(src, tgt);

    // Apply rotation to source, check it matches target
    for (int i = 0; i < 3; i++) {
        Vector3f transformed = T.block<3, 3>(0, 0) * src.row(i).transpose() + T.block<3, 1>(0, 3);
        for (int j = 0; j < 3; j++)
            QVERIFY(qAbs(transformed(j) - tgt(i, j)) < 1e-3f);
    }
}

void TestToolPreprocHelpers::testProcrustesOrthogonal()
{
    // Result rotation matrix should be orthogonal (R^T * R = I)
    MatrixX3f src(4, 3);
    src << 1, 0, 0,
        0, 2, 0,
        0, 0, 3,
        1, 1, 1;

    MatrixX3f tgt(4, 3);
    tgt << 0, 1, 0,
        -2, 0, 0,
        0, 0, 3,
        -1, 1, 1;

    Matrix4f T = procrustes(src, tgt);
    Matrix3f R = T.block<3, 3>(0, 0);
    Matrix3f product = R.transpose() * R;

    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            QVERIFY(qAbs(product(i, j) - (i == j ? 1.0f : 0.0f)) < 1e-3f);
}

//=============================================================================================================
// readRefData tests
//=============================================================================================================

void TestToolPreprocHelpers::testReadRefDataBasic()
{
    QString fname = m_tmpDir.path() + "/refdata.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "1.0 2.0 3.0\n";
    out << "4.0 5.0 6.0\n";
    out << "7.0 8.0 9.0\n";
    f.close();

    MatrixXf refData;
    int nChan, nSamp;
    QVERIFY(readRefData(fname.toStdString(), refData, nChan, nSamp));
    QCOMPARE(nSamp, 3);
    QCOMPARE(nChan, 3);
}

void TestToolPreprocHelpers::testReadRefDataDimensions()
{
    QString fname = m_tmpDir.path() + "/refdata_dim.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "1.0 2.0\n";
    out << "3.0 4.0\n";
    out << "5.0 6.0\n";
    out << "7.0 8.0\n";
    out << "9.0 10.0\n";
    f.close();

    MatrixXf refData;
    int nChan, nSamp;
    QVERIFY(readRefData(fname.toStdString(), refData, nChan, nSamp));
    // 5 rows (samples), 2 columns (channels)
    QCOMPARE(nSamp, 5);
    QCOMPARE(nChan, 2);
    QCOMPARE(refData.rows(), (Eigen::Index)2);
    QCOMPARE(refData.cols(), (Eigen::Index)5);
}

void TestToolPreprocHelpers::testReadRefDataComments()
{
    QString fname = m_tmpDir.path() + "/refdata_comments.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "# comment\n";
    out << "1.0 2.0\n";
    out << "\n";
    out << "3.0 4.0\n";
    f.close();

    MatrixXf refData;
    int nChan, nSamp;
    QVERIFY(readRefData(fname.toStdString(), refData, nChan, nSamp));
    QCOMPARE(nSamp, 2);
    QCOMPARE(nChan, 2);
}

//=============================================================================================================
// explainKind tests
//=============================================================================================================

void TestToolPreprocHelpers::testExplainKindMEG()
{
    QCOMPARE(explainKind(FIFFV_MEG_CH), std::string("MEG"));
}

void TestToolPreprocHelpers::testExplainKindEEG()
{
    QCOMPARE(explainKind(FIFFV_EEG_CH), std::string("EEG"));
}

void TestToolPreprocHelpers::testExplainKindEOG()
{
    QCOMPARE(explainKind(FIFFV_EOG_CH), std::string("EOG"));
}

void TestToolPreprocHelpers::testExplainKindEMG()
{
    QCOMPARE(explainKind(FIFFV_EMG_CH), std::string("EMG"));
}

void TestToolPreprocHelpers::testExplainKindECG()
{
    QCOMPARE(explainKind(FIFFV_ECG_CH), std::string("ECG"));
}

void TestToolPreprocHelpers::testExplainKindMISC()
{
    QCOMPARE(explainKind(FIFFV_MISC_CH), std::string("MISC"));
}

void TestToolPreprocHelpers::testExplainKindSTIM()
{
    QCOMPARE(explainKind(FIFFV_STIM_CH), std::string("STI"));
}

void TestToolPreprocHelpers::testExplainKindUnknown()
{
    QCOMPARE(explainKind(9999), std::string("Unknown"));
}

//=============================================================================================================
// readAliases tests
//=============================================================================================================

void TestToolPreprocHelpers::testReadAliasesBasic()
{
    QString fname = m_tmpDir.path() + "/aliases.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "MEG 0111:MEG0111_new\n";
    out << "MEG 0121:MEG0121_new\n";
    f.close();

    std::vector<ChannelAlias> aliases = readAliases(fname.toStdString(), false);
    QCOMPARE(static_cast<int>(aliases.size()), 2);
    QCOMPARE(aliases[0].from, std::string("MEG 0111"));
    QCOMPARE(aliases[0].to, std::string("MEG0111_new"));
    QCOMPARE(aliases[0].toKind, -1);
    QCOMPARE(aliases[1].from, std::string("MEG 0121"));
    QCOMPARE(aliases[1].to, std::string("MEG0121_new"));
}

void TestToolPreprocHelpers::testReadAliasesReverse()
{
    QString fname = m_tmpDir.path() + "/aliases_rev.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "OLD_NAME:NEW_NAME\n";
    f.close();

    std::vector<ChannelAlias> aliases = readAliases(fname.toStdString(), true);
    QCOMPARE(static_cast<int>(aliases.size()), 1);
    // When reversed, from = NEW_NAME, to = OLD_NAME
    QCOMPARE(aliases[0].from, std::string("NEW_NAME"));
    QCOMPARE(aliases[0].to, std::string("OLD_NAME"));
}

void TestToolPreprocHelpers::testReadAliasesWithKind()
{
    QString fname = m_tmpDir.path() + "/aliases_kind.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "STI 014:TRIGGER:3" << "\n"; // kind = 3 (STIM)
    f.close();

    std::vector<ChannelAlias> aliases = readAliases(fname.toStdString(), false);
    QCOMPARE(static_cast<int>(aliases.size()), 1);
    QCOMPARE(aliases[0].from, std::string("STI 014"));
    QCOMPARE(aliases[0].to, std::string("TRIGGER"));
    QCOMPARE(aliases[0].toKind, 3);
}

void TestToolPreprocHelpers::testReadAliasesTruncation()
{
    QString fname = m_tmpDir.path() + "/aliases_long.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "SHORT:VERYLONGCHANNELNAME16\n";
    f.close();

    std::vector<ChannelAlias> aliases = readAliases(fname.toStdString(), false);
    QCOMPARE(static_cast<int>(aliases.size()), 1);
    // Name should be truncated to 15 chars
    QCOMPARE(static_cast<int>(aliases[0].to.length()), 15);
}

void TestToolPreprocHelpers::testReadAliasesComments()
{
    QString fname = m_tmpDir.path() + "/aliases_comments.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "# This is a comment\n";
    out << "CH1:CH1_NEW\n";
    out << "\n";
    out << "# Another comment\n";
    out << "CH2:CH2_NEW\n";
    f.close();

    std::vector<ChannelAlias> aliases = readAliases(fname.toStdString(), false);
    QCOMPARE(static_cast<int>(aliases.size()), 2);
}

//=============================================================================================================
// readBadChannelList tests
//=============================================================================================================

void TestToolPreprocHelpers::testReadBadChannelListBasic()
{
    QString fname = m_tmpDir.path() + "/bads.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "MEG 0111\n";
    out << "MEG 0121\n";
    out << "MEG 0131\n";
    f.close();

    std::vector<std::string> bads = readBadChannelList(fname.toStdString());
    QCOMPARE(static_cast<int>(bads.size()), 3);
    QCOMPARE(bads[0], std::string("MEG 0111"));
    QCOMPARE(bads[1], std::string("MEG 0121"));
    QCOMPARE(bads[2], std::string("MEG 0131"));
}

void TestToolPreprocHelpers::testReadBadChannelListComments()
{
    QString fname = m_tmpDir.path() + "/bads_comments.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "# Bad channels\n";
    out << "MEG 0111\n";
    out << "\n";
    out << "# More bads\n";
    out << "MEG 0121\n";
    f.close();

    std::vector<std::string> bads = readBadChannelList(fname.toStdString());
    QCOMPARE(static_cast<int>(bads.size()), 2);
}

void TestToolPreprocHelpers::testReadBadChannelListEmpty()
{
    QString fname = m_tmpDir.path() + "/bads_empty.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "# Only comments\n";
    out << "\n";
    f.close();

    std::vector<std::string> bads = readBadChannelList(fname.toStdString());
    QCOMPARE(static_cast<int>(bads.size()), 0);
}

//=============================================================================================================
// readAsciiMatrix tests
//=============================================================================================================

void TestToolPreprocHelpers::testReadAsciiMatrixBasic()
{
    QString fname = m_tmpDir.path() + "/matrix.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "3 2\n";
    out << "col1 col2\n";
    out << "row1 1.0 2.0\n";
    out << "row2 3.0 4.0\n";
    out << "row3 5.0 6.0\n";
    f.close();

    MatrixXd data;
    StringList rowNames, colNames;
    QVERIFY(readAsciiMatrix(fname.toStdString(), data, rowNames, colNames));
    QCOMPARE(data.rows(), (Eigen::Index)3);
    QCOMPARE(data.cols(), (Eigen::Index)2);
}

void TestToolPreprocHelpers::testReadAsciiMatrixNames()
{
    QString fname = m_tmpDir.path() + "/matrix_names.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "2 3\n";
    out << "A B C\n";
    out << "X 1.0 2.0 3.0\n";
    out << "Y 4.0 5.0 6.0\n";
    f.close();

    MatrixXd data;
    StringList rowNames, colNames;
    QVERIFY(readAsciiMatrix(fname.toStdString(), data, rowNames, colNames));
    QCOMPARE(static_cast<int>(colNames.size()), 3);
    QCOMPARE(colNames[0], std::string("A"));
    QCOMPARE(colNames[1], std::string("B"));
    QCOMPARE(colNames[2], std::string("C"));
    QCOMPARE(static_cast<int>(rowNames.size()), 2);
    QCOMPARE(rowNames[0], std::string("X"));
    QCOMPARE(rowNames[1], std::string("Y"));
}

void TestToolPreprocHelpers::testReadAsciiMatrixValues()
{
    QString fname = m_tmpDir.path() + "/matrix_vals.txt";
    QFile f(fname);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
    QTextStream out(&f);
    out << "2 2\n";
    out << "c1 c2\n";
    out << "r1  1.5  -2.5\n";
    out << "r2  3.14  0.0\n";
    f.close();

    MatrixXd data;
    StringList rowNames, colNames;
    QVERIFY(readAsciiMatrix(fname.toStdString(), data, rowNames, colNames));
    QVERIFY(qAbs(data(0, 0) - 1.5) < 1e-10);
    QVERIFY(qAbs(data(0, 1) - (-2.5)) < 1e-10);
    QVERIFY(qAbs(data(1, 0) - 3.14) < 1e-10);
    QVERIFY(qAbs(data(1, 1) - 0.0) < 1e-10);
}

//=============================================================================================================
// Tool runs against the MNE-Python oracle
//=============================================================================================================

namespace
{

/** @return The fixture @p name of data/. */
QString dataPath(const QString& name)
{
    return QStringLiteral(TOOL_DATA_DIR "/") + name;
}

/** @return The raw file of test_fwd_ctf_comp_python at the compensation grade @p grade, written by MNE-Python. */
QString ctfPath(int grade)
{
    return QStringLiteral(CTF_COMP_DATA_DIR "/ctf_grade%1_raw.fif").arg(grade);
}

/** @return All samples of @p raw, channels x samples. */
MatrixXd rawSamples(const Raw& raw)
{
    MatrixXd data;
    MatrixXd times;
    if (!raw.read_raw_segment(data, times)) {
        return {};
    }
    return data;
}

/** @return The events of the oracle entry @p value, events x [sample, before, after]. */
MatrixXi oracleEvents(const QJsonValue& value)
{
    const QJsonArray rows = value.toArray();
    MatrixXi events(rows.size(), 3);
    for (int r = 0; r < rows.size(); ++r) {
        for (int c = 0; c < 3; ++c) {
            events(r, c) = rows[r].toArray()[c].toInt();
        }
    }
    return events;
}

/** @return The matrix of the oracle entry @p value. */
MatrixXd oracleMatrix(const QJsonValue& value)
{
    const QJsonArray rows = value.toArray();
    MatrixXd matrix(rows.size(), rows.isEmpty() ? 0 : rows[0].toArray().size());
    for (int r = 0; r < rows.size(); ++r) {
        for (int c = 0; c < matrix.cols(); ++c) {
            matrix(r, c) = rows[r].toArray()[c].toDouble();
        }
    }
    return matrix;
}

/** @return The strings of the oracle entry @p value. */
StringList oracleStrings(const QJsonValue& value)
{
    const QJsonArray items = value.toArray();
    StringList strings;
    strings.reserve(static_cast<std::size_t>(items.size()));
    for (qsizetype k = 0; k < items.size(); ++k) {
        strings.push_back(items[k].toString().toStdString());
    }
    return strings;
}

/** @return The events of an mne_dacq_annotator text file, events x [sample, before, after], and their comments. */
MatrixXi readTextEvents(const QString& path, QStringList* comments = nullptr)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    std::vector<std::array<int, 3>> rows;
    for (const QString& line : QString::fromUtf8(file.readAll()).split('\n')) {
        if (line.trimmed().isEmpty() || line.startsWith('#')) {
            continue;
        }
        const QStringList fields = line.split('\t');
        rows.push_back({fields[0].toInt(), fields[1].toInt(), fields[2].toInt()});
        if (comments) {
            comments->append(fields.size() > 3 ? fields[3] : QString());
        }
    }
    MatrixXi events(static_cast<Index>(rows.size()), 3);
    for (std::size_t r = 0; r < rows.size(); ++r) {
        events.row(static_cast<Index>(r)) << rows[r][0], rows[r][1], rows[r][2];
    }
    return events;
}

/**
 * Compares the averages of @p actualPath with the MNE-Python averages of @p expectedPath: the data channels as they
 * are, the stimulus channel with the baseline [@p bmin, @p bmax] subtracted, which MNE-C subtracts from every channel.
 */
void compareAverages(const QString& actualPath, const QString& expectedPath, float bmin, float bmax)
{
    auto actual = read_evokeds(actualPath.toStdString(), {}, {}, false);
    auto expected = read_evokeds(expectedPath.toStdString(), {}, {}, false);
    QVERIFY2(actual, qPrintable(actualPath));
    QVERIFY(expected);
    QCOMPARE(actual->evoked.size(), expected->evoked.size());
    for (std::size_t k = 0; k < expected->evoked.size(); ++k) {
        const Evoked& a = actual->evoked[k];
        const Evoked& e = expected->evoked[k];
        QCOMPARE(a.comment, e.comment);
        QCOMPARE(a.nave, e.nave);
        QCOMPARE(a.first, e.first);
        QCOMPARE(a.last, e.last);
        const double scale = e.data.topRows(4).cwiseAbs().maxCoeff();
        for (int c = 0; c < e.info.nchan; ++c) {
            const int row = channel_index(a.info.ch_names, e.info.ch_names[c]);
            QVERIFY2(row >= 0, e.info.ch_names[c].c_str());
            RowVectorXd want = e.data.row(c);
            double tolerance = 1e-5 * scale;
            if (e.info.chs[c].kind == FIFFV_STIM_CH) {
                const Array<bool, 1, Dynamic> base = (e.times.array() >= bmin - 1e-4f) && (e.times.array() <= bmax + 1e-4f);
                double sum = 0.0;
                for (Index s = 0; s < want.size(); ++s) {
                    sum += base(s) ? want(s) : 0.0;
                }
                want.array() -= sum / static_cast<double>(base.count());
                tolerance = 1e-5;
            }
            QVERIFY2((a.data.row(row) - want).cwiseAbs().maxCoeff() <= tolerance, e.info.ch_names[c].c_str());
        }
    }
}

/** @return The events of the FIFF event file @p path, events x [sample, before, after]; none if it cannot be read. */
MatrixXi readFifEvents(const QString& path)
{
    auto events = read_events_fif(path.toStdString());
    return events ? events->events : MatrixXi();
}

/** Compares the events @p actual with @p expected. */
void compareEvents(const MatrixXi& actual, const MatrixXi& expected)
{
    QCOMPARE(actual.rows(), expected.rows());
    QCOMPARE(actual.cols(), expected.cols());
    for (Index r = 0; r < expected.rows(); ++r) {
        QVERIFY2(actual.row(r) == expected.row(r), qPrintable(QStringLiteral("event %1 at %2").arg(r).arg(expected(r, 0))));
    }
}

/** @return The SSP projectors of the FIFF file @p path. */
std::vector<Projection> readProjectors(const QString& path)
{
    FIFFStream stream(path.toStdString());
    if (!stream.open()) {
        return {};
    }
    const std::vector<std::shared_ptr<FIFFDirNode>> nodes = stream.dirtree()->dir_tree_find(FIFFB_PROJ);
    return nodes.empty() ? std::vector<Projection>() : stream.read_proj(nodes.front());
}

/** @return The weights of the projector @p proj on the channels @p names. */
VectorXd projectorWeights(const Projection& proj, const StringList& names)
{
    VectorXd weights = VectorXd::Zero(static_cast<Index>(names.size()));
    for (std::size_t c = 0; c < names.size(); ++c) {
        const int col = channel_index(proj.data.col_names, names[c]);
        if (col >= 0) {
            weights(static_cast<Index>(c)) = proj.data.data(0, col);
        }
    }
    return weights;
}

/** @return The number of tags of @p kind in the FIFF file @p path. */
int countTags(const QString& path, fiff_int_t kind)
{
    FIFFStream stream(path.toStdString());
    if (!stream.open()) {
        return -1;
    }
    return static_cast<int>(std::ranges::count_if(stream.dir(), [kind](const FIFFDirEntry& entry) { return entry.kind == kind; }));
}

/** @return The integer of the tag @p kind in @p node. */
int nodeInt(FIFFStream& stream, const std::shared_ptr<FIFFDirNode>& node, fiff_int_t kind)
{
    const std::optional<FIFFTag> tag = node->find_tag(stream, kind);
    return tag && tag->to_int() ? *tag->to_int() : -1;
}

/** Writes @p text to @p path. */
bool writeText(const QString& path, const QByteArray& text)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Text) && file.write(text) == text.size();
}

/** @return The contents of the file @p path. */
QByteArray fileBytes(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

} // namespace

//=============================================================================================================

int TestToolPreprocHelpers::runTool(const QString& name, const QStringList& args, QString* output, const QString& workDir) const
{
    QString path = m_binDir + "/" + name;
#ifdef Q_OS_WIN
    path += ".exe";
#endif
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    if (!workDir.isEmpty()) {
        process.setWorkingDirectory(workDir);
    }
    process.start(path, args);
    if (!process.waitForFinished(30000) || process.exitStatus() != QProcess::NormalExit) {
        return -1;
    }
    if (output) {
        *output = QString::fromUtf8(process.readAll());
    }
    return process.exitCode();
}

//=============================================================================================================

QString TestToolPreprocHelpers::copyFixture(const QString& name, const QString& target) const
{
    QString path = m_tmpDir.filePath(target.isEmpty() ? name : target);
    QFile::remove(path);
    if (!QFile::copy(dataPath(name), path)) {
        return {};
    }
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);
    return path;
}

//=============================================================================================================

void TestToolPreprocHelpers::testProcessRawAveragesCovAndEvents()
{
    // Two runs, averaged and covariance per run and over both, against mne.Epochs.average,
    // mne.compute_covariance(keep_sample_mean=False), mne.combine_evoked(weights='nave') and mne.find_events
    const QString dir = m_tmpDir.filePath("process");
    QVERIFY(QDir().mkpath(dir));
    for (const char* run : {"run1_raw.fif", "run2_raw.fif"}) {
        QVERIFY(QFile::copy(dataPath(run), dir + "/" + run));
    }
    QVERIFY(writeText(dir + "/codes.ave",
                      "average {\n"
                      "    category {\n        name \"Code 1\"\n        event 1\n        tmin -0.1\n        tmax 0.3\n"
                      "        bmin -0.1\n        bmax 0.0\n    }\n"
                      "    category {\n        name \"Code 2\"\n        event 2\n        tmin -0.1\n        tmax 0.3\n"
                      "        bmin -0.1\n        bmax 0.0\n    }\n"
                      "}\n"));
    // The two codes are two definitions of one covariance, as the two event types of mne.compute_covariance
    QVERIFY(writeText(dir + "/codes.cov",
                      "cov {\n"
                      "    def {\n        event 1\n        tmin -0.1\n        tmax 0.3\n        bmin -0.1\n        bmax 0.0\n    }\n"
                      "    def {\n        event 2\n        tmin -0.1\n        tmax 0.3\n        bmin -0.1\n        bmax 0.0\n    }\n"
                      "}\n"));

    QString output;
    QCOMPARE(runTool("mne_process_raw",
                     {"--raw", dir + "/run1_raw.fif", "--raw", dir + "/run2_raw.fif",
                      "--eventsout", dir + "/run1-eve.fif", "--eventsout", dir + "/run2-eve.fif",
                      "--ave", dir + "/codes.ave", "--saveavetag", "-tag-ave",
                      "--cov", dir + "/codes.cov", "--savecovtag", "-tag-cov",
                      "--gave", dir + "/grand-ave.fif", "--gcov", dir + "/grand-cov.fif", "--filteroff"},
                     &output),
             0);

    compareEvents(readFifEvents(dir + "/run1-eve.fif"), oracleEvents(m_oracle["run1_events"]));
    compareEvents(readFifEvents(dir + "/run2-eve.fif"), oracleEvents(m_oracle["run2_events"]));

    compareAverages(dir + "/run1-tag-ave.fif", dataPath("expected_run1-ave.fif"), -0.1f, 0.0f);
    if (QTest::currentTestFailed()) {
        return;
    }
    compareAverages(dir + "/grand-ave.fif", dataPath("expected_grand-ave.fif"), -0.1f, 0.0f);
    if (QTest::currentTestFailed()) {
        return;
    }

    // MNE-C picks the MEG and EEG channels and normalises by the samples of all definitions
    auto cov1 = read_cov((dir + "/run1-tag-cov.fif").toStdString());
    auto cov2 = read_cov((dir + "/run2-tag-cov.fif").toStdString());
    auto expected = read_cov(dataPath("expected_run1-cov.fif").toStdString());
    QVERIFY(cov1 && cov2 && expected);
    QCOMPARE(cov1->names, expected->names);
    QCOMPARE(cov1->nfree, expected->nfree);
    QVERIFY((cov1->data - expected->data).cwiseAbs().maxCoeff() <= 1e-6 * expected->data.cwiseAbs().maxCoeff());

    // MNE-C grand_average.c: the runs weighted by their degrees of freedom
    auto grand = read_cov((dir + "/grand-cov.fif").toStdString());
    QVERIFY(grand);
    QCOMPARE(grand->nfree, cov1->nfree + cov2->nfree);
    const MatrixXd weighted = (cov1->data * cov1->nfree + cov2->data * cov2->nfree) / static_cast<double>(cov1->nfree + cov2->nfree);
    QVERIFY((grand->data - weighted).cwiseAbs().maxCoeff() <= 1e-9 * weighted.cwiseAbs().maxCoeff());
}

//=============================================================================================================

void TestToolPreprocHelpers::testProcessRawEventFilesAndDecimation()
{
    const QString dir = m_tmpDir.filePath("process_events");
    QVERIFY(QDir().mkpath(dir + "/here"));
    const QString raw = dir + "/run1_raw.fif";
    QVERIFY(QFile::copy(dataPath("run1_raw.fif"), raw));

    // --allevents saves every transition, as mne.find_events(output='step', consecutive=True); underscores in
    // --digtrig stand for spaces
    QCOMPARE(runTool("mne_process_raw", {"--raw", raw, "--allevents", "--digtrig", "STI_014", "--digtrigmask", "0xff", "--eventsout", dir + "/all-eve.fif"}), 0);
    compareEvents(readFifEvents(dir + "/all-eve.fif"), oracleEvents(m_oracle["run1_events_all"]));

    // Averages of events read from that file, saved where the description says
    QVERIFY(writeText(dir + "/code1.ave",
                      QStringLiteral("average {\n    outfile %1/described-ave.fif\n"
                                     "    category {\n        name \"Code 1\"\n        event 1\n        tmin -0.1\n"
                                     "        tmax 0.3\n        bmin -0.1\n        bmax 0.0\n    }\n"
                                     "    category {\n        name \"Code 2\"\n        event 2\n        tmin -0.1\n"
                                     "        tmax 0.3\n        bmin -0.1\n        bmax 0.0\n    }\n}\n")
                          .arg(dir)
                          .toUtf8()));
    QVERIFY(writeText(dir + "/code1.cov",
                      QStringLiteral("cov {\n    outfile %1/described-cov.fif\n    def {\n        event 1\n        event 2\n"
                                     "        tmin -0.1\n        tmax 0.3\n        bmin -0.1\n        bmax 0.0\n    }\n}\n")
                          .arg(dir)
                          .toUtf8()));
    QCOMPARE(runTool("mne_process_raw", {"--raw", raw, "--events", dir + "/all-eve.fif", "--ave", dir + "/code1.ave", "--cov", dir + "/code1.cov"}), 0);
    compareAverages(dir + "/described-ave.fif", dataPath("expected_run1-ave.fif"), -0.1f, 0.0f);
    // One definition of both codes is the covariance of the two event types of mne.compute_covariance
    auto described = read_cov((dir + "/described-cov.fif").toStdString());
    auto expected = read_cov(dataPath("expected_run1-cov.fif").toStdString());
    QVERIFY(described && expected);
    QCOMPARE(described->names, expected->names);
    QVERIFY((described->data - expected->data).cwiseAbs().maxCoeff() <= 1e-6 * expected->data.cwiseAbs().maxCoeff());

    // Decimation keeps every fourth sample; the first sample is divided by the factor, as in MNE-C
    QCOMPARE(runTool("mne_process_raw", {"--raw", raw, "--decim", "4", "--save", dir + "/decim_raw.fif", "--filteroff"}), 0);
    const Raw input = read_raw_fif(raw.toStdString()).value();
    const Raw decimated = read_raw_fif((dir + "/decim_raw.fif").toStdString()).value();
    QCOMPARE(decimated.info.sfreq, input.info.sfreq / 4.0f);
    QCOMPARE(decimated.first_samp, input.first_samp / 4);
    const MatrixXd original = rawSamples(input);
    const MatrixXd kept = rawSamples(decimated);
    QCOMPARE(kept.cols(), (original.cols() + 3) / 4);
    for (Index s = 0; s < kept.cols(); ++s) {
        QVERIFY((kept.col(s) - original.col(4 * s)).cwiseAbs().maxCoeff() <= 1e-12);
    }

    // --savehere writes the tagged output to the working directory given by --cd
    QCOMPARE(runTool("mne_process_raw", {"--cd", dir + "/here", "--raw", raw, "--ave", dir + "/code1.ave", "--saveavetag", "-here-ave", "--savehere"}), 0);
    QVERIFY(QFile::exists(dir + "/here/run1-here-ave.fif"));
    QVERIFY(QFile::exists(dir + "/here/run1-here-ave.log"));
}

//=============================================================================================================

void TestToolPreprocHelpers::testProcessRawProjections()
{
    const QString dir = m_tmpDir.filePath("process_proj");
    QVERIFY(QDir().mkpath(dir));
    const QString raw = dir + "/run1_raw.fif";
    QVERIFY(QFile::copy(dataPath("run1_raw.fif"), raw));
    const StringList eeg{"EEG 001", "EEG 002", "EEG 003", "EEG 004"};

    // SSP vectors of the epochs of code 1 against mne.compute_proj_epochs (equal up to the sign)
    QCOMPARE(runTool("mne_process_raw",
                     {"--raw", raw, "--makeproj", "--projevent", "1", "--projtmin", "-0.1", "--projtmax", "0.3",
                      "--projngrad", "0", "--projnmag", "0", "--projneeg", "2", "--projeegrej", "1000", "--saveprojtag", "-tag-proj"}),
             0);
    const std::vector<Projection> made = readProjectors(dir + "/run1-tag-proj.fif");
    const std::vector<Projection> expected = readProjectors(dataPath("expected_run1-proj.fif"));
    QCOMPARE(made.size(), std::size_t(2));
    QCOMPARE(expected.size(), std::size_t(2));
    MatrixXd basis(4, 2);
    for (std::size_t k = 0; k < 2; ++k) {
        const VectorXd a = projectorWeights(made[k], eeg);
        const VectorXd e = projectorWeights(expected[k], eeg);
        QVERIFY2(std::abs(a.dot(e)) / (a.norm() * e.norm()) > 1.0 - 1e-6, made[k].desc.c_str());
        basis.col(static_cast<Index>(k)) = e / e.norm();
    }

    // --projon saves the data projected and the projectors active: (I - U U^T) x on the EEG channels
    QCOMPARE(runTool("mne_process_raw", {"--raw", raw, "--proj", dataPath("expected_run1-proj.fif"), "--projon", "--save", dir + "/on_raw.fif", "--filteroff"}), 0);
    const Raw input = read_raw_fif(raw.toStdString()).value();
    const MatrixXd original = rawSamples(input);
    const Raw on = read_raw_fif((dir + "/on_raw.fif").toStdString()).value();
    QCOMPARE(on.info.projs.size(), std::size_t(2));
    QVERIFY(on.info.projs[0].active && on.info.projs[1].active);
    const MatrixXd projected = rawSamples(on);
    const MatrixXd want = (MatrixXd::Identity(4, 4) - basis * basis.transpose()) * original.topRows(4);
    QVERIFY((projected.topRows(4) - want).cwiseAbs().maxCoeff() <= 1e-6 * original.topRows(4).cwiseAbs().maxCoeff());
    QVERIFY((projected.row(4) - original.row(4)).cwiseAbs().maxCoeff() <= 1e-12);

    // --projoff keeps the data and the projectors inactive
    QCOMPARE(runTool("mne_process_raw", {"--raw", raw, "--proj", dataPath("expected_run1-proj.fif"), "--projoff", "--save", dir + "/off_raw.fif", "--filteroff"}), 0);
    const Raw off = read_raw_fif((dir + "/off_raw.fif").toStdString()).value();
    QCOMPARE(off.info.projs.size(), std::size_t(2));
    QVERIFY(!off.info.projs[0].active && !off.info.projs[1].active);
    QVERIFY((rawSamples(off) - original).cwiseAbs().maxCoeff() <= 1e-12);
}

//=============================================================================================================

void TestToolPreprocHelpers::testProcessRawOptionsAndErrors()
{
    const QString dir = m_tmpDir.filePath("process_errors");
    QVERIFY(QDir().mkpath(dir));
    const QString raw = dir + "/run1_raw.fif";
    QVERIFY(QFile::copy(dataPath("run1_raw.fif"), raw));
    QString output;

    QCOMPARE(runTool("mne_process_raw", {"--help"}, &output), 0);
    QVERIFY(output.contains("Usage: mne_process_raw"));
    QCOMPARE(runTool("mne_process_raw", {"--version"}, &output), 0);
    QVERIFY(output.contains("mne_process_raw"));
    QCOMPARE(runTool("mne_process_raw", {}, &output), 1);
    QVERIFY(output.contains("At least one --raw"));
    QCOMPARE(runTool("mne_process_raw", {"--no-such-option"}, &output), 1);
    QVERIFY(output.contains("Unknown option: no-such-option"));
    // A missing value of the last option is ignored, as MNE-C does
    QCOMPARE(runTool("mne_process_raw", {"--raw"}, &output), 1);
    QCOMPARE(runTool("mne_process_raw", {"--raw", dir + "/missing_raw.fif"}, &output), 1);
    QCOMPARE(runTool("mne_process_raw", {"--raw", raw, "--ave", dir + "/missing.ave"}, &output), 1);
    QCOMPARE(runTool("mne_process_raw", {"--raw", raw, "--cov", dir + "/missing.cov"}, &output), 1);

    // An unreadable event file falls back to the trigger channel
    QCOMPARE(runTool("mne_process_raw", {"--raw", raw, "--events", dir + "/missing-eve.fif", "--eventsout", dir + "/found-eve.fif", "--grad", "0", "--allowmaxshield", "--anon", "--split", "100", "--filtersize", "4096", "--highpass", "1", "--lowpass", "40", "--highpassw", "0.5", "--lowpassw", "5"},
                     &output),
             0);
    compareEvents(readFifEvents(dir + "/found-eve.fif"), oracleEvents(m_oracle["run1_events"]));

    // No covariance and no projector without the events they need; a missing trigger channel finds no events
    QVERIFY(writeText(dir + "/none.cov", "cov {\n    def {\n        event 9\n        tmin -0.1\n        tmax 0.3\n    }\n}\n"));
    QCOMPARE(runTool("mne_process_raw", {"--raw", raw, "--cov", dir + "/none.cov", "--savecovtag", "-none-cov", "--makeproj", "--projevent", "9", "--saveprojtag", "-none-proj", "--digtrig", "STI 999"},
                     &output),
             0);
    QVERIFY(!QFile::exists(dir + "/run1-none-cov.fif"));
    QVERIFY(!QFile::exists(dir + "/run1-none-proj.fif"));
}

//=============================================================================================================

void TestToolPreprocHelpers::testProcessRawCompensation()
{
    // --grad reads the data at another compensation grade, as mne apply_gradient_compensation does
    const QString out = m_tmpDir.filePath("process_grade0_raw.fif");
    QCOMPARE(runTool("mne_process_raw", {"--raw", ctfPath(3), "--grad", "0", "--save", out, "--filteroff"}), 0);
    Raw compensated = read_raw_fif(out.toStdString()).value();
    QCOMPARE(compensated.info.get_current_comp(), 0);
    const MatrixXd a = rawSamples(compensated);
    const MatrixXd e = rawSamples(read_raw_fif(ctfPath(0).toStdString()).value());
    const MatrixXd input = rawSamples(read_raw_fif(ctfPath(3).toStdString()).value());
    QCOMPARE(a.rows(), e.rows());
    QCOMPARE(a.cols(), e.cols());
    for (Index c = 0; c < e.rows(); ++c) {
        const double scale = std::max(e.row(c).cwiseAbs().maxCoeff(), input.row(c).cwiseAbs().maxCoeff());
        QVERIFY((a.row(c) - e.row(c)).cwiseAbs().maxCoeff() <= 1e-6 * scale);
    }
    QCOMPARE(runTool("mne_process_raw", {"--raw", ctfPath(3), "--grad", "7", "--save", out, "--filteroff"}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testCompensateDataMatchesMnePython()
{
    // The same CTF data at the grades 0, 1 and 3, written by mne apply_gradient_compensation
    const std::array<std::pair<int, int>, 4> changes{{{3, 0}, {0, 3}, {1, 3}, {3, 1}}};
    for (const auto& [from, to] : changes) {
        const QString out = m_tmpDir.filePath(QStringLiteral("comp_%1_%2_raw.fif").arg(from).arg(to));
        QString output;
        QCOMPARE(runTool("mne_compensate_data", {"--in", ctfPath(from), "--out", out, "--grade", QString::number(to)}, &output), 0);
        Raw compensated = read_raw_fif(out.toStdString()).value();
        const Raw expected = read_raw_fif(ctfPath(to).toStdString()).value();
        const MatrixXd input = rawSamples(read_raw_fif(ctfPath(from).toStdString()).value());
        QCOMPARE(compensated.info.get_current_comp(), to);
        QCOMPARE(compensated.info.ch_names, expected.info.ch_names);
        const MatrixXd a = rawSamples(compensated);
        const MatrixXd e = rawSamples(expected);
        QCOMPARE(a.cols(), e.cols());
        for (Index c = 0; c < e.rows(); ++c) {
            // Compensation cancels most of a channel; float samples carry the precision of the input
            const double scale = std::max(e.row(c).cwiseAbs().maxCoeff(), input.row(c).cwiseAbs().maxCoeff());
            QVERIFY2((a.row(c) - e.row(c)).cwiseAbs().maxCoeff() <= 1e-6 * scale,
                     qPrintable(QStringLiteral("%1 -> %2, channel %3").arg(from).arg(to).arg(c)));
        }
    }

    // At the requested grade already, the file is copied
    const QString same = m_tmpDir.filePath("comp_same_raw.fif");
    QCOMPARE(runTool("mne_compensate_data", {"--in", ctfPath(3), "--out", same, "--grade", "3"}), 0);
    QCOMPARE(fileBytes(same), fileBytes(ctfPath(3)));
}

//=============================================================================================================

void TestToolPreprocHelpers::testCompensateDataErrors()
{
    const QString out = m_tmpDir.filePath("comp_error_raw.fif");
    QCOMPARE(runTool("mne_compensate_data", {"--out", out, "--grade", "1"}), 1);
    QCOMPARE(runTool("mne_compensate_data", {"--in", ctfPath(3), "--grade", "1"}), 1);
    QCOMPARE(runTool("mne_compensate_data", {"--in", ctfPath(3), "--out", out}), 1);
    QCOMPARE(runTool("mne_compensate_data", {"--in", m_tmpDir.filePath("missing_raw.fif"), "--out", out, "--grade", "1"}), 1);
    // There is no compensation of the grade 7
    QCOMPARE(runTool("mne_compensate_data", {"--in", ctfPath(3), "--out", out, "--grade", "7"}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testChangeBaselinesMatchesApplyBaseline()
{
    // Against mne.Evoked.apply_baseline((-0.05, 0.0))
    const QString out = m_tmpDir.filePath("baselined-ave.fif");
    QCOMPARE(runTool("mne_change_baselines", {"--meas", dataPath("evoked_nobase-ave.fif"), "--bmin", "-0.05", "--bmax", "0", "--out", out}), 0);
    auto actual = read_evokeds(out.toStdString(), {}, {}, false);
    auto expected = read_evokeds(dataPath("expected_baseline-ave.fif").toStdString(), {}, {}, false);
    QVERIFY(actual && expected);
    QCOMPARE(actual->evoked.size(), expected->evoked.size());
    for (std::size_t k = 0; k < expected->evoked.size(); ++k) {
        QCOMPARE(actual->evoked[k].comment, expected->evoked[k].comment);
        const MatrixXd& e = expected->evoked[k].data;
        QVERIFY((actual->evoked[k].data - e).cwiseAbs().maxCoeff() <= 1e-5 * e.cwiseAbs().maxCoeff());
    }

    const QString in = dataPath("evoked_nobase-ave.fif");
    QCOMPARE(runTool("mne_change_baselines", {"--bmin", "0", "--bmax", "0.1", "--out", out}), 1);
    QCOMPARE(runTool("mne_change_baselines", {"--meas", in, "--bmax", "0.1", "--out", out}), 1);
    QCOMPARE(runTool("mne_change_baselines", {"--meas", in, "--bmin", "0", "--out", out}), 1);
    QCOMPARE(runTool("mne_change_baselines", {"--meas", in, "--bmin", "0", "--bmax", "0.1"}), 1);
    QCOMPARE(runTool("mne_change_baselines", {"--meas", dataPath("run1_raw.fif"), "--bmin", "0", "--bmax", "0.1", "--out", out}), 1);
    QCOMPARE(runTool("mne_change_baselines", {"--meas", in, "--bmin", "0", "--bmax", "0.1", "--out", m_tmpDir.filePath("no/such/dir-ave.fif")}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testDacqAnnotatorStimChannelMatchesFindEvents()
{
    // Rising edges of STI 014 against mne.find_events: [sample, 0, code]
    const QString out = m_tmpDir.filePath("stim.eve");
    QCOMPARE(runTool("mne_dacq_annotator", {"--meas", dataPath("run1_raw.fif"), "--stim-ch", "STI 014", "--thresh", "0.5", "--out", out}), 0);
    compareEvents(readTextEvents(out), oracleEvents(m_oracle["run1_events"]));

    // Without --out, next to the measurement as <meas>.eve
    const QString meas = copyFixture("run1_raw.fif", "annotated_raw.fif");
    QCOMPARE(runTool("mne_dacq_annotator", {"--meas", meas, "--stim-ch", "STI 014"}), 0);
    compareEvents(readTextEvents(m_tmpDir.filePath("annotated_raw.eve")), oracleEvents(m_oracle["run1_events"]));
}

//=============================================================================================================

void TestToolPreprocHelpers::testDacqAnnotatorEditsEvents()
{
    const QString events = m_tmpDir.filePath("edit.eve");
    QVERIFY(writeText(events, "# existing\n200\t0\t1\tfirst\n\n400 0 2\n1 2\n"));
    const QString out = m_tmpDir.filePath("edited.eve");
    QString output;
    QCOMPARE(runTool("mne_dacq_annotator", {"--meas", dataPath("run1_raw.fif"), "--events", events, "--add", "300:0:5:button:left", "--add", "100:0:3", "--remove", "400", "--list", "--out", out},
                     &output),
             0);
    QStringList comments;
    MatrixXi want(3, 3);
    want << 100, 0, 3, 200, 0, 1, 300, 0, 5;
    compareEvents(readTextEvents(out, &comments), want);
    QCOMPARE(comments, QStringList({"", "first", "button:left"}));
    // The list gives the times at 200 Hz
    QVERIFY(output.contains("(t=1.500 s)"));
    QVERIFY(output.contains("Total: 3 event(s)"));

    // Edits without a measurement, written back to the event file
    QCOMPARE(runTool("mne_dacq_annotator", {"--events", out, "--remove", "200"}), 0);
    want.resize(2, 3);
    want << 100, 0, 3, 300, 0, 5;
    compareEvents(readTextEvents(out), want);
    QCOMPARE(runTool("mne_dacq_annotator", {"--events", out, "--list"}, &output), 0);
    QVERIFY(output.contains("Total: 2 event(s)"));
}

//=============================================================================================================

void TestToolPreprocHelpers::testDacqAnnotatorErrors()
{
    const QString meas = dataPath("run1_raw.fif");
    QCOMPARE(runTool("mne_dacq_annotator", {}), 1);
    QCOMPARE(runTool("mne_dacq_annotator", {"--meas", m_tmpDir.filePath("missing_raw.fif"), "--list"}), 1);
    QCOMPARE(runTool("mne_dacq_annotator", {"--events", m_tmpDir.filePath("x.eve"), "--stim-ch", "STI 014"}), 1);
    QCOMPARE(runTool("mne_dacq_annotator", {"--meas", meas, "--stim-ch", "STI 999", "--out", m_tmpDir.filePath("x.eve")}), 1);
    QCOMPARE(runTool("mne_dacq_annotator", {"--events", m_tmpDir.filePath("x.eve"), "--add", "12:3"}), 1);
    QCOMPARE(runTool("mne_dacq_annotator", {"--add", "12:0:3"}), 1);
    QCOMPARE(runTool("mne_dacq_annotator", {"--events", m_tmpDir.filePath("x.eve"), "--add", "12:0:3", "--out", m_tmpDir.filePath("no/such/dir.eve")}), 1);
    QCOMPARE(runTool("mne_dacq_annotator", {"--meas", meas, "--stim-ch", "STI 014", "--out", m_tmpDir.filePath("no/such/dir.eve")}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testFixStim14KeepsLowBits()
{
    // MNE-C: STI 014 gets the range 1 and keeps the low byte of its stored 16-bit samples (stored = value / 2
    // at the range 2 of the fixture); STI101 and STI201 keep the low 16 bits of their 32-bit samples
    const QString stim16 = copyFixture("stim16_raw.fif");
    const QString stim32 = copyFixture("stim32_raw.fif");
    QString output;
    QCOMPARE(runTool("mne_fix_stim14", {stim16}, &output), 0);
    QCOMPARE(runTool("mne_fix_stim14", {"--32", stim32}, &output), 0);

    const Raw fixed16 = read_raw_fif(stim16.toStdString()).value();
    const int sti014 = channel_index(fixed16.info.ch_names, "STI 014");
    QCOMPARE(fixed16.info.chs[static_cast<std::size_t>(sti014)].range, 1.0f);
    const MatrixXd data16 = rawSamples(fixed16);
    const QJsonArray input16 = m_oracle["stim16_input"].toArray();
    QCOMPARE(data16.cols(), static_cast<Index>(input16.size()));
    for (int s = 0; s < input16.size(); ++s) {
        QCOMPARE(data16(sti014, s), static_cast<double>(std::llround(input16[s].toDouble() / 2.0) & 0xFF));
    }

    const Raw fixed32 = read_raw_fif(stim32.toStdString()).value();
    const MatrixXd data32 = rawSamples(fixed32);
    const MatrixXd input32 = oracleMatrix(m_oracle["stim32_input"]);
    for (int k = 0; k < 2; ++k) {
        const int row = channel_index(fixed32.info.ch_names, k == 0 ? "STI101" : "STI201");
        for (Index s = 0; s < input32.cols(); ++s) {
            QCOMPARE(data32(row, s), static_cast<double>(std::llround(input32(k, s)) & 0xFFFF));
        }
    }
    // Fixed files are left as they are
    QCOMPARE(runTool("mne_fix_stim14", {stim16}, &output), 0);
    QVERIFY(output.contains("0 samples fixed"));
}

//=============================================================================================================

void TestToolPreprocHelpers::testFixStim14Errors()
{
    QString output;
    QCOMPARE(runTool("mne_fix_stim14", {}, &output), 1);
    QVERIFY(output.contains("No input files"));

    // Float buffers are refused and stay as they were; one refused file fails the run but the others are fixed
    const QString floats = copyFixture("run1_raw.fif", "floats_raw.fif");
    const QByteArray before = fileBytes(floats);
    const QString stim16 = copyFixture("stim16_raw.fif", "stim16_second_raw.fif");
    QCOMPARE(runTool("mne_fix_stim14", {floats, stim16}, &output), 1);
    QVERIFY(output.contains("16-bit buffers only"));
    QCOMPARE(fileBytes(floats), before);
    QVERIFY(output.contains("samples fixed"));

    QCOMPARE(runTool("mne_fix_stim14", {"--32", copyFixture("stim16_raw.fif", "no_sti101_raw.fif")}, &output), 1);
    QVERIFY(output.contains("Neither STI101 nor STI201"));
    QCOMPARE(runTool("mne_fix_stim14", {"--32", floats}, &output), 1);
    QCOMPARE(runTool("mne_fix_stim14", {copyFixture("stim32_raw.fif", "no_sti014_raw.fif")}, &output), 1);
    QVERIFY(output.contains("STI 014 not found"));
    QCOMPARE(runTool("mne_fix_stim14", {m_tmpDir.filePath("missing_raw.fif")}, &output), 1);
    QCOMPARE(runTool("mne_fix_stim14", {copyFixture("meas_add.fif", "no_info.fif")}, &output), 1);
    QVERIFY(output.contains("no measurement info"));
}

//=============================================================================================================

void TestToolPreprocHelpers::testToggleSkipsMatchesMnePython()
{
    // MNE-Python reads 600 samples with the skip and 500 once it is a FIFF_MNE_DATA_SKIP_NOP
    const QJsonObject skip = m_oracle["skip"].toObject();
    const QString raw = copyFixture("skip_raw.fif");
    const auto samples = [](const QString& path) {
        const Raw skipped = read_raw_fif(path.toStdString()).value();
        return skipped.last_samp - skipped.first_samp + 1;
    };
    QCOMPARE(samples(raw), skip["n_times"].toInt());
    QCOMPARE(countTags(raw, FIFF_DATA_SKIP), skip["n_skips"].toInt());

    QString output;
    QCOMPARE(runTool("mne_toggle_skips", {"--raw", raw}, &output), 0);
    QVERIFY(output.contains("1 skips turned off, 0 skips turned on"));
    QCOMPARE(countTags(raw, FIFF_DATA_SKIP), 0);
    QCOMPARE(countTags(raw, FIFF_MNE_DATA_SKIP_NOP), skip["n_skips"].toInt());
    QCOMPARE(samples(raw), skip["toggled_n_times"].toInt());

    QCOMPARE(runTool("mne_toggle_skips", {"--raw", raw}, &output), 0);
    QVERIFY(output.contains("0 skips turned off, 1 skips turned on"));
    QCOMPARE(countTags(raw, FIFF_DATA_SKIP), skip["n_skips"].toInt());
    QCOMPARE(samples(raw), skip["n_times"].toInt());

    QCOMPARE(runTool("mne_toggle_skips", {}), 1);
    QCOMPARE(runTool("mne_toggle_skips", {"--raw", m_tmpDir.filePath("missing_raw.fif")}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testAddToMeasInfoInsertsIntoMeasInfo()
{
    // As MNE-C, the tags, blocks included, go into the measurement info, where mne.io.read_info finds them
    const QString dest = copyFixture("run1_raw.fif", "added_raw.fif");
    const MatrixXd before = rawSamples(read_raw_fif(dest.toStdString()).value());
    QString output;
    QCOMPARE(runTool("mne_add_to_meas_info", {"--add", dataPath("meas_add.fif"), "--dest", dest}, &output), 0);

    const QJsonObject added = m_oracle["meas_add"].toObject();
    const Raw raw = read_raw_fif(dest.toStdString()).value();
    QCOMPARE(QString::fromStdString(raw.info.description), added["description"].toString());
    QCOMPARE(QString::fromStdString(raw.info.experimenter), added["experimenter"].toString());
    const QJsonArray dig = added["dig"].toArray();
    QCOMPARE(raw.info.dig.size(), static_cast<std::size_t>(dig.size()));
    for (int k = 0; k < dig.size(); ++k) {
        const QJsonArray point = dig[k].toArray();
        QCOMPARE(raw.info.dig[static_cast<std::size_t>(k)].kind, point[0].toInt());
        QCOMPARE(raw.info.dig[static_cast<std::size_t>(k)].ident, point[1].toInt());
        for (int i = 0; i < 3; ++i) {
            QVERIFY(std::abs(raw.info.dig[static_cast<std::size_t>(k)].r[i] - point[2 + i].toDouble()) < 1e-7);
        }
    }
    const MatrixXd after = rawSamples(raw);
    QCOMPARE(after.rows(), before.rows());
    QCOMPARE(after.cols(), before.cols());
    QVERIFY(after == before);

    FIFFStream stream(dest.toStdString());
    QVERIFY(stream.open());
    const std::vector<std::shared_ptr<FIFFDirNode>> infos = stream.dirtree()->dir_tree_find(FIFFB_MEAS_INFO);
    QCOMPARE(infos.size(), std::size_t(1));
    QVERIFY(infos.front()->has_tag(FIFF_DESCRIPTION));
    QCOMPARE(infos.front()->dir_tree_find(FIFFB_ISOTRAK).size(), std::size_t(1));
}

//=============================================================================================================

void TestToolPreprocHelpers::testAddToMeasInfoErrors()
{
    const QString dest = copyFixture("run1_raw.fif", "add_errors_raw.fif");
    QString output;
    QCOMPARE(runTool("mne_add_to_meas_info", {"--add", dataPath("meas_add.fif")}, &output), 1);
    QVERIFY(output.contains("Both --add and --dest are required"));
    QCOMPARE(runTool("mne_add_to_meas_info", {"--add", m_tmpDir.filePath("missing.fif"), "--dest", dest}), 1);
    QCOMPARE(runTool("mne_add_to_meas_info", {"--add", dataPath("meas_add.fif"), "--dest", m_tmpDir.filePath("missing_raw.fif")}), 1);
    QCOMPARE(runTool("mne_add_to_meas_info", {"--add", dataPath("meas_add.fif"), "--dest", copyFixture("meas_add.fif", "no_meas_info.fif")}, &output), 1);
    QVERIFY(output.contains("Meas info block not found"));

    // A file without tags adds nothing
    const QString empty = m_tmpDir.filePath("empty.fif");
    {
        auto stream = FIFFStream::start_file(empty.toStdString());
        QVERIFY(stream);
        stream->end_file();
        stream->close();
    }
    const QByteArray before = fileBytes(dest);
    QCOMPARE(runTool("mne_add_to_meas_info", {"--add", empty, "--dest", dest}, &output), 0);
    QVERIFY2(output.contains("No tags to add"), qPrintable(output));
    QCOMPARE(fileBytes(dest), before);
}

//=============================================================================================================

void TestToolPreprocHelpers::testMakeDerivationsMatchesMneC()
{
    // MNE-C interpret.c: channels in the order of their first use, repeated weights summed, empty derivations omitted
    const QString out = m_tmpDir.filePath("derivations.fif");
    QCOMPARE(runTool("mne_make_derivations", {"--in", dataPath("derivations.txt"), "--out", out}), 0);
    FIFFStream stream(out.toStdString());
    QVERIFY(stream.open());
    const std::vector<std::shared_ptr<FIFFDirNode>> blocks = stream.dirtree()->dir_tree_find(FIFFB_MNE_DERIVATIONS);
    QCOMPARE(blocks.size(), std::size_t(1));
    const std::vector<std::shared_ptr<FIFFDirNode>> matrices = blocks.front()->dir_tree_find(FIFFB_MNE_NAMED_MATRIX);
    QCOMPARE(matrices.size(), std::size_t(1));
    const std::optional<FIFFTag> rows = matrices.front()->find_tag(stream, FIFF_MNE_ROW_NAMES);
    const std::optional<FIFFTag> cols = matrices.front()->find_tag(stream, FIFF_MNE_COL_NAMES);
    const std::optional<FIFFTag> values = matrices.front()->find_tag(stream, FIFF_MNE_DERIVATION_DATA);
    QVERIFY(rows && cols && values);
    const QJsonObject oracle = m_oracle["derivations"].toObject();
    QCOMPARE(FIFFStream::split_name_list(rows->to_string()), oracleStrings(oracle["names"]));
    QCOMPARE(FIFFStream::split_name_list(cols->to_string()), oracleStrings(oracle["channels"]));
    QCOMPARE(nodeInt(stream, matrices.front(), FIFF_MNE_NROW), static_cast<int>(oracleStrings(oracle["names"]).size()));
    QCOMPARE(nodeInt(stream, matrices.front(), FIFF_MNE_NCOL), static_cast<int>(oracleStrings(oracle["channels"]).size()));
    const std::unique_ptr<FIFFSparseMatrix> matrix = FIFFSparseMatrix::fiff_get_float_sparse_matrix(*values);
    QVERIFY(matrix);
    const MatrixXd dense = matrix->eigen().cast<double>().toDense();
    QVERIFY((dense - oracleMatrix(oracle["data"])).cwiseAbs().maxCoeff() < 1e-6);

    QCOMPARE(runTool("mne_make_derivations", {"--out", out}), 1);
    QCOMPARE(runTool("mne_make_derivations", {"--in", dataPath("derivations.txt")}), 1);
    QCOMPARE(runTool("mne_make_derivations", {"--in", m_tmpDir.filePath("missing.txt"), "--out", out}), 1);
    QCOMPARE(runTool("mne_make_derivations", {"--in", dataPath("derivations.txt"), "--out", m_tmpDir.filePath("no/such/dir.fif")}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testCreateCompDataMatchesMneC()
{
    // MNE-C read_ascii_data.c: comments skipped, the weights stored with the opposite sign and marked calibrated
    const QString out = m_tmpDir.filePath("comp.fif");
    QCOMPARE(runTool("mne_create_comp_data", {"--in", dataPath("comp_matrix.txt"), "--kind", "101", "--out", out}), 0);
    FIFFStream stream(out.toStdString());
    QVERIFY(stream.open());
    const std::vector<std::shared_ptr<FIFFDirNode>> nodes = stream.dirtree()->dir_tree_find(FIFFB_MNE_CTF_COMP_DATA);
    QCOMPARE(nodes.size(), std::size_t(1));
    QCOMPARE(nodeInt(stream, nodes.front(), FIFF_MNE_CTF_COMP_KIND), 101);
    QCOMPARE(nodeInt(stream, nodes.front(), FIFF_MNE_CTF_COMP_CALIBRATED), 1);
    NamedMatrix matrix;
    QVERIFY(stream.read_named_matrix(nodes.front(), FIFF_MNE_CTF_COMP_DATA, matrix));
    const QJsonObject oracle = m_oracle["comp_matrix"].toObject();
    QCOMPARE(matrix.row_names, oracleStrings(oracle["rows"]));
    QCOMPARE(matrix.col_names, oracleStrings(oracle["cols"]));
    QVERIFY((matrix.data - oracleMatrix(oracle["data"])).cwiseAbs().maxCoeff() < 1e-6);
}

//=============================================================================================================

void TestToolPreprocHelpers::testCreateCompDataErrors()
{
    const QString in = dataPath("comp_matrix.txt");
    const QString out = m_tmpDir.filePath("comp_error.fif");
    QCOMPARE(runTool("mne_create_comp_data", {"--kind", "101", "--out", out}), 1);
    QCOMPARE(runTool("mne_create_comp_data", {"--in", in, "--out", out}), 1);
    QCOMPARE(runTool("mne_create_comp_data", {"--in", in, "--kind", "101"}), 1);
    QString output;
    QCOMPARE(runTool("mne_create_comp_data", {"--in", in, "--kind", "0", "--out", out}, &output), 1);
    QVERIFY(output.contains("positive number"));
    QCOMPARE(runTool("mne_create_comp_data", {"--in", m_tmpDir.filePath("missing.txt"), "--kind", "101", "--out", out}), 1);
    QCOMPARE(runTool("mne_create_comp_data", {"--in", in, "--kind", "101", "--out", m_tmpDir.filePath("no/such/dir.fif")}), 1);

    const QString bad = m_tmpDir.filePath("bad_matrix.txt");
    QVERIFY(writeText(bad, "0 3\nA B C\n"));
    QCOMPARE(runTool("mne_create_comp_data", {"--in", bad, "--kind", "101", "--out", out}, &output), 1);
    QVERIFY(output.contains("Invalid dimensions"));
    QVERIFY(writeText(bad, "2 3\nA B C\nR1 1 2 3\n"));
    QCOMPARE(runTool("mne_create_comp_data", {"--in", bad, "--kind", "101", "--out", out}, &output), 1);
    QVERIFY(output.contains("Unexpected end"));
    QVERIFY(writeText(bad, "2 3\nA B C\nR1 1 2 3\nR2 1\n"));
    QCOMPARE(runTool("mne_create_comp_data", {"--in", bad, "--kind", "101", "--out", out}, &output), 1);
    QVERIFY(output.contains("instead of 3"));
}

//=============================================================================================================

void TestToolPreprocHelpers::cleanupTestCase()
{
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestToolPreprocHelpers)
#include "test_tool_preproc_helpers.moc"
