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
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/base/json.h>
#include "../common/test_files.h"
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/process.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>
#include <vector>
#include <format>
#include <string>
#include <filesystem>
#include <memory>
#include <fstream>
#include <chrono>
#include <system_error>
#include <string_view>

//=============================================================================================================

class TestToolPreprocHelpers
{
public:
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
    void testInsert4DCompInvalidReference();
    void testMarkAndClearBadChannels();
    void testMarkBadChannelsJson();
    void testRenameChannelsReversedAndInvalidAliases();
    void testTriggerPlacement();
    void testCoilKinds();
    void testCovarianceProjectors();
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
    int runTool(const std::string& name, const mne::StringList& args, std::string* output = nullptr, const std::string& workDir = {}) const;
    /** @return A writable copy of the fixture @p name in the temporary directory, named @p target if given. */
    std::string copyFixture(const std::string& name, const std::string& target = {}) const;

    std::string m_sResourcePath;
    std::string m_binDir;
    mne::JSONObject m_oracle;
    mne::TemporaryDirectory m_tmpDir;
};

//=============================================================================================================

void TestToolPreprocHelpers::initTestCase()
{
    std::string binDir = mne::utf8_from_path(mne::executable_dir());
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
    m_binDir = binDir + "/../bin";
    MNE_VERIFY(m_tmpDir.is_valid());

    const std::optional<std::string> oracle = mne::test::read_file(std::string(TOOL_DATA_DIR "/preproc_oracle.json"));
    MNE_VERIFY(oracle.has_value());
    m_oracle = mne::JSONDocument::from_json(*oracle).object();
    MNE_VERIFY(!m_oracle.empty());
}

//=============================================================================================================
// readSensorPositions tests
//=============================================================================================================

void TestToolPreprocHelpers::testReadSensorPositionsBasic()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("sensors.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "CH01  10.0  20.0  30.0\n";
    out << "CH02  40.0  50.0  60.0\n";
    out << "CH03  70.0  80.0  90.0\n";
    out.close();

    MatrixX3f pos;
    StringList names;
    MNE_VERIFY(readSensorPositions(fname, pos, names));
    MNE_COMPARE(pos.rows(), (Eigen::Index)3);
    MNE_COMPARE(static_cast<int>(names.size()), 3);
    MNE_COMPARE(names[0], std::string("CH01"));
    MNE_COMPARE(names[1], std::string("CH02"));
    MNE_COMPARE(names[2], std::string("CH03"));
}

void TestToolPreprocHelpers::testReadSensorPositionsComments()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("sensors_comments.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "# comment line\n";
    out << "CH01  10.0  20.0  30.0\n";
    out << "\n";
    out << "# another comment\n";
    out << "CH02  40.0  50.0  60.0\n";
    out.close();

    MatrixX3f pos;
    StringList names;
    MNE_VERIFY(readSensorPositions(fname, pos, names));
    MNE_COMPARE(pos.rows(), (Eigen::Index)2);
    MNE_COMPARE(static_cast<int>(names.size()), 2);
}

void TestToolPreprocHelpers::testReadSensorPositionsMmToMeters()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("sensors_mm.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "CH01  1000.0  2000.0  3000.0\n";
    out.close();

    MatrixX3f pos;
    StringList names;
    MNE_VERIFY(readSensorPositions(fname, pos, names));
    // mm -> meters conversion: 1000mm = 1.0m
    MNE_VERIFY(std::abs(pos(0, 0) - 1.0f) < 1e-4f);
    MNE_VERIFY(std::abs(pos(0, 1) - 2.0f) < 1e-4f);
    MNE_VERIFY(std::abs(pos(0, 2) - 3.0f) < 1e-4f);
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
            MNE_VERIFY(std::abs(T(i, j) - (i == j ? 1.0f : 0.0f)) < 1e-4f);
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
    MNE_VERIFY(std::abs(T(0, 3) - 5.0f) < 1e-3f);
    MNE_VERIFY(std::abs(T(1, 3) - 10.0f) < 1e-3f);
    MNE_VERIFY(std::abs(T(2, 3) - 15.0f) < 1e-3f);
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
            MNE_VERIFY(std::abs(transformed(j) - tgt(i, j)) < 1e-3f);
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
            MNE_VERIFY(std::abs(product(i, j) - (i == j ? 1.0f : 0.0f)) < 1e-3f);
}

//=============================================================================================================
// readRefData tests
//=============================================================================================================

void TestToolPreprocHelpers::testReadRefDataBasic()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("refdata.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "1.0 2.0 3.0\n";
    out << "4.0 5.0 6.0\n";
    out << "7.0 8.0 9.0\n";
    out.close();

    MatrixXf refData;
    int nChan = 0;
    int nSamp = 0;
    MNE_VERIFY(readRefData(fname, refData, nChan, nSamp));
    MNE_COMPARE(nSamp, 3);
    MNE_COMPARE(nChan, 3);
}

void TestToolPreprocHelpers::testReadRefDataDimensions()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("refdata_dim.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "1.0 2.0\n";
    out << "3.0 4.0\n";
    out << "5.0 6.0\n";
    out << "7.0 8.0\n";
    out << "9.0 10.0\n";
    out.close();

    MatrixXf refData;
    int nChan = 0;
    int nSamp = 0;
    MNE_VERIFY(readRefData(fname, refData, nChan, nSamp));
    // 5 rows (samples), 2 columns (channels)
    MNE_COMPARE(nSamp, 5);
    MNE_COMPARE(nChan, 2);
    MNE_COMPARE(refData.rows(), (Eigen::Index)2);
    MNE_COMPARE(refData.cols(), (Eigen::Index)5);
}

void TestToolPreprocHelpers::testReadRefDataComments()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("refdata_comments.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "# comment\n";
    out << "1.0 2.0\n";
    out << "\n";
    out << "3.0 4.0\n";
    out.close();

    MatrixXf refData;
    int nChan = 0;
    int nSamp = 0;
    MNE_VERIFY(readRefData(fname, refData, nChan, nSamp));
    MNE_COMPARE(nSamp, 2);
    MNE_COMPARE(nChan, 2);
}

//=============================================================================================================
// explainKind tests
//=============================================================================================================

void TestToolPreprocHelpers::testExplainKindMEG()
{
    MNE_COMPARE(explainKind(FIFFV_MEG_CH), std::string("MEG"));
}

void TestToolPreprocHelpers::testExplainKindEEG()
{
    MNE_COMPARE(explainKind(FIFFV_EEG_CH), std::string("EEG"));
}

void TestToolPreprocHelpers::testExplainKindEOG()
{
    MNE_COMPARE(explainKind(FIFFV_EOG_CH), std::string("EOG"));
}

void TestToolPreprocHelpers::testExplainKindEMG()
{
    MNE_COMPARE(explainKind(FIFFV_EMG_CH), std::string("EMG"));
}

void TestToolPreprocHelpers::testExplainKindECG()
{
    MNE_COMPARE(explainKind(FIFFV_ECG_CH), std::string("ECG"));
}

void TestToolPreprocHelpers::testExplainKindMISC()
{
    MNE_COMPARE(explainKind(FIFFV_MISC_CH), std::string("MISC"));
}

void TestToolPreprocHelpers::testExplainKindSTIM()
{
    MNE_COMPARE(explainKind(FIFFV_STIM_CH), std::string("STI"));
}

void TestToolPreprocHelpers::testExplainKindUnknown()
{
    MNE_COMPARE(explainKind(9999), std::string("Unknown"));
}

//=============================================================================================================
// readAliases tests
//=============================================================================================================

void TestToolPreprocHelpers::testReadAliasesBasic()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("aliases.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "MEG 0111:MEG0111_new\n";
    out << "MEG 0121:MEG0121_new\n";
    out.close();

    std::vector<ChannelAlias> aliases = readAliases(fname, false);
    MNE_COMPARE(static_cast<int>(aliases.size()), 2);
    MNE_COMPARE(aliases[0].from, std::string("MEG 0111"));
    MNE_COMPARE(aliases[0].to, std::string("MEG0111_new"));
    MNE_COMPARE(aliases[0].toKind, -1);
    MNE_COMPARE(aliases[1].from, std::string("MEG 0121"));
    MNE_COMPARE(aliases[1].to, std::string("MEG0121_new"));
}

void TestToolPreprocHelpers::testReadAliasesReverse()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("aliases_rev.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "OLD_NAME:NEW_NAME\n";
    out.close();

    std::vector<ChannelAlias> aliases = readAliases(fname, true);
    MNE_COMPARE(static_cast<int>(aliases.size()), 1);
    // When reversed, from = NEW_NAME, to = OLD_NAME
    MNE_COMPARE(aliases[0].from, std::string("NEW_NAME"));
    MNE_COMPARE(aliases[0].to, std::string("OLD_NAME"));
}

void TestToolPreprocHelpers::testReadAliasesWithKind()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("aliases_kind.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "STI 014:TRIGGER:3" << "\n"; // kind = 3 (STIM)
    out.close();

    std::vector<ChannelAlias> aliases = readAliases(fname, false);
    MNE_COMPARE(static_cast<int>(aliases.size()), 1);
    MNE_COMPARE(aliases[0].from, std::string("STI 014"));
    MNE_COMPARE(aliases[0].to, std::string("TRIGGER"));
    MNE_COMPARE(aliases[0].toKind, 3);
}

void TestToolPreprocHelpers::testReadAliasesTruncation()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("aliases_long.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "SHORT:VERYLONGCHANNELNAME16\n";
    out.close();

    std::vector<ChannelAlias> aliases = readAliases(fname, false);
    MNE_COMPARE(static_cast<int>(aliases.size()), 1);
    // Name should be truncated to 15 chars
    MNE_COMPARE(static_cast<int>(aliases[0].to.length()), 15);
}

void TestToolPreprocHelpers::testReadAliasesComments()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("aliases_comments.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "# This is a comment\n";
    out << "CH1:CH1_NEW\n";
    out << "\n";
    out << "# Another comment\n";
    out << "CH2:CH2_NEW\n";
    out.close();

    std::vector<ChannelAlias> aliases = readAliases(fname, false);
    MNE_COMPARE(static_cast<int>(aliases.size()), 2);
}

//=============================================================================================================
// readBadChannelList tests
//=============================================================================================================

void TestToolPreprocHelpers::testReadBadChannelListBasic()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("bads.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "MEG 0111\n";
    out << "MEG 0121\n";
    out << "MEG 0131\n";
    out.close();

    const auto bads = readBadChannelList(fname).value();
    MNE_COMPARE(static_cast<int>(bads.size()), 3);
    MNE_COMPARE(bads[0], std::string("MEG 0111"));
    MNE_COMPARE(bads[1], std::string("MEG 0121"));
    MNE_COMPARE(bads[2], std::string("MEG 0131"));
}

void TestToolPreprocHelpers::testReadBadChannelListComments()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("bads_comments.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "# Bad channels\n";
    out << "MEG 0111\n";
    out << "\n";
    out << "# More bads\n";
    out << "MEG 0121\n";
    out.close();

    const auto bads = readBadChannelList(fname).value();
    MNE_COMPARE(static_cast<int>(bads.size()), 2);
}

void TestToolPreprocHelpers::testReadBadChannelListEmpty()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("bads_empty.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "# Only comments\n";
    out << "\n";
    out.close();

    const auto bads = readBadChannelList(fname).value();
    MNE_COMPARE(static_cast<int>(bads.size()), 0);
}

//=============================================================================================================
// readAsciiMatrix tests
//=============================================================================================================

void TestToolPreprocHelpers::testReadAsciiMatrixBasic()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("matrix.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "3 2\n";
    out << "col1 col2\n";
    out << "row1 1.0 2.0\n";
    out << "row2 3.0 4.0\n";
    out << "row3 5.0 6.0\n";
    out.close();

    MatrixXd data;
    StringList rowNames, colNames;
    MNE_VERIFY(readAsciiMatrix(fname, data, rowNames, colNames));
    MNE_COMPARE(data.rows(), (Eigen::Index)3);
    MNE_COMPARE(data.cols(), (Eigen::Index)2);
}

void TestToolPreprocHelpers::testReadAsciiMatrixNames()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("matrix_names.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "2 3\n";
    out << "A B C\n";
    out << "X 1.0 2.0 3.0\n";
    out << "Y 4.0 5.0 6.0\n";
    out.close();

    MatrixXd data;
    StringList rowNames, colNames;
    MNE_VERIFY(readAsciiMatrix(fname, data, rowNames, colNames));
    MNE_COMPARE(static_cast<int>(colNames.size()), 3);
    MNE_COMPARE(colNames[0], std::string("A"));
    MNE_COMPARE(colNames[1], std::string("B"));
    MNE_COMPARE(colNames[2], std::string("C"));
    MNE_COMPARE(static_cast<int>(rowNames.size()), 2);
    MNE_COMPARE(rowNames[0], std::string("X"));
    MNE_COMPARE(rowNames[1], std::string("Y"));
}

void TestToolPreprocHelpers::testReadAsciiMatrixValues()
{
    std::string fname = mne::utf8_from_path(m_tmpDir.file_path("matrix_vals.txt"));
    std::ofstream out(mne::path_from_utf8(fname));
    MNE_VERIFY(out.is_open());
    out << "2 2\n";
    out << "c1 c2\n";
    out << "r1  1.5  -2.5\n";
    out << "r2  3.14  0.0\n";
    out.close();

    MatrixXd data;
    StringList rowNames, colNames;
    MNE_VERIFY(readAsciiMatrix(fname, data, rowNames, colNames));
    MNE_VERIFY(std::abs(data(0, 0) - 1.5) < 1e-10);
    MNE_VERIFY(std::abs(data(0, 1) - (-2.5)) < 1e-10);
    MNE_VERIFY(std::abs(data(1, 0) - 3.14) < 1e-10);
    MNE_VERIFY(std::abs(data(1, 1) - 0.0) < 1e-10);
}

//=============================================================================================================
// Tool runs against the MNE-Python oracle
//=============================================================================================================

namespace
{

/** @return The fixture @p name of data/. */
std::string dataPath(const std::string& name)
{
    return std::string(TOOL_DATA_DIR "/") + name;
}

/** @return The raw file of test_fwd_ctf_comp_python at the compensation grade @p grade, written by MNE-Python. */
std::string ctfPath(int grade)
{
    return std::format(CTF_COMP_DATA_DIR "/ctf_grade{}_raw.fif", grade);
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
MatrixXi oracleEvents(const mne::JSONValue& value)
{
    const mne::JSONArray rows = value.to_array();
    MatrixXi events(rows.size(), 3);
    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
        for (int c = 0; c < 3; ++c) {
            events(r, c) = rows[r].to_array()[c].to_int();
        }
    }
    return events;
}

/** @return The matrix of the oracle entry @p value. */
MatrixXd oracleMatrix(const mne::JSONValue& value)
{
    const mne::JSONArray rows = value.to_array();
    MatrixXd matrix(rows.size(), rows.empty() ? 0 : rows[0].to_array().size());
    for (int r = 0; r < static_cast<int>(rows.size()); ++r) {
        for (int c = 0; c < matrix.cols(); ++c) {
            matrix(r, c) = rows[r].to_array()[c].to_double();
        }
    }
    return matrix;
}

/** @return The strings of the oracle entry @p value. */
StringList oracleStrings(const mne::JSONValue& value)
{
    const mne::JSONArray items = value.to_array();
    StringList strings;
    strings.reserve(static_cast<std::size_t>(items.size()));
    for (std::size_t k = 0; k < items.size(); ++k) {
        strings.push_back(items[k].to_std_string());
    }
    return strings;
}

/** @return The events of an mne_dacq_annotator text file, events x [sample, before, after], and their comments. */
MatrixXi readTextEvents(const std::string& path, mne::StringList* comments = nullptr)
{
    std::optional<std::string> text = mne::test::read_file(path);
    if (!text) {
        return {};
    }
    std::erase(*text, '\r'); // read as text
    std::vector<std::array<int, 3>> rows;
    for (const std::string& line : mne::split(*text, '\n')) {
        if (std::string(mne::trimmed(line)).empty() || line.starts_with('#')) {
            continue;
        }
        const mne::StringList fields = mne::split(line, '\t');
        rows.push_back({mne::to_int(fields[0]).value_or(0), mne::to_int(fields[1]).value_or(0), mne::to_int(fields[2]).value_or(0)});
        if (comments) {
            comments->push_back(fields.size() > 3 ? fields[3] : std::string());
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
void compareAverages(const std::string& actualPath, const std::string& expectedPath, float bmin, float bmax)
{
    auto actual = read_evokeds(actualPath, {}, {}, false);
    auto expected = read_evokeds(expectedPath, {}, {}, false);
    MNE_VERIFY2(actual, actualPath);
    MNE_VERIFY(expected);
    MNE_COMPARE(actual->evoked.size(), expected->evoked.size());
    for (std::size_t k = 0; k < expected->evoked.size(); ++k) {
        const Evoked& a = actual->evoked[k];
        const Evoked& e = expected->evoked[k];
        MNE_COMPARE(a.comment, e.comment);
        MNE_COMPARE(a.nave, e.nave);
        MNE_COMPARE(a.first, e.first);
        MNE_COMPARE(a.last, e.last);
        const double scale = e.data.topRows(4).cwiseAbs().maxCoeff();
        for (int c = 0; c < e.info.nchan; ++c) {
            const int row = channel_index(a.info.ch_names, e.info.ch_names[c]);
            MNE_VERIFY2(row >= 0, e.info.ch_names[c].c_str());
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
            MNE_VERIFY2((a.data.row(row) - want).cwiseAbs().maxCoeff() <= tolerance, e.info.ch_names[c].c_str());
        }
    }
}

/** @return The events of the FIFF event file @p path, events x [sample, before, after]; none if it cannot be read. */
MatrixXi readFifEvents(const std::string& path)
{
    auto events = read_events_fif(path);
    return events ? events->events : MatrixXi();
}

/** Compares the events @p actual with @p expected. */
void compareEvents(const MatrixXi& actual, const MatrixXi& expected)
{
    MNE_COMPARE(actual.rows(), expected.rows());
    MNE_COMPARE(actual.cols(), expected.cols());
    for (Index r = 0; r < expected.rows(); ++r) {
        MNE_VERIFY2(actual.row(r) == expected.row(r), std::format("event {} at {}", r, expected(r, 0)));
    }
}

/** @return The SSP projectors of the FIFF file @p path. */
std::vector<Projection> readProjectors(const std::string& path)
{
    FIFFStream stream(path);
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
int countTags(const std::string& path, fiff_int_t kind)
{
    FIFFStream stream(path);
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
bool writeText(const std::string& path, std::string_view text)
{
    return mne::test::write_file(path, text);
}

/** @return The contents of the file @p path. */
std::string fileBytes(const std::string& path)
{
    return mne::test::read_file(path).value_or(std::string());
}

} // namespace

//=============================================================================================================

int TestToolPreprocHelpers::runTool(const std::string& name, const mne::StringList& args, std::string* output, const std::string& workDir) const
{
    std::string path = m_binDir + "/" + name;
#ifdef _WIN32
    path += ".exe";
#endif
    mne::ProcessOptions options;
    if (!workDir.empty()) {
        options.working_dir = mne::path_from_utf8(workDir);
    }
    options.timeout = std::chrono::milliseconds(30000);
    const mne::ProcessResult process = mne::test::run_process_merged(mne::path_from_utf8(path), args, options);
    if (!process.started || process.timed_out || process.crashed) {
        return -1;
    }
    if (output) {
        *output = process.std_out;
    }
    return process.exit_code;
}

//=============================================================================================================

std::string TestToolPreprocHelpers::copyFixture(const std::string& name, const std::string& target) const
{
    std::string path = mne::utf8_from_path(m_tmpDir.file_path(target.empty() ? name : target));
    std::filesystem::remove(mne::path_from_utf8(path));
    if (!mne::test::copy_file(dataPath(name), path)) {
        return {};
    }
    std::error_code error;
    std::filesystem::permissions(mne::path_from_utf8(path), std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, std::filesystem::perm_options::replace,
                                 error);
    return path;
}

//=============================================================================================================

void TestToolPreprocHelpers::testProcessRawAveragesCovAndEvents()
{
    // Two runs, averaged and covariance per run and over both, against mne.Epochs.average,
    // mne.compute_covariance(keep_sample_mean=False), mne.combine_evoked(weights='nave') and mne.find_events
    const std::string dir = mne::utf8_from_path(m_tmpDir.file_path("process"));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(dir)));
    for (const char* run : {"run1_raw.fif", "run2_raw.fif"}) {
        MNE_VERIFY(mne::test::copy_file(dataPath(run), dir + "/" + run));
    }
    MNE_VERIFY(writeText(dir + "/codes.ave",
                         "average {\n"
                         "    category {\n        name \"Code 1\"\n        event 1\n        tmin -0.1\n        tmax 0.3\n"
                         "        bmin -0.1\n        bmax 0.0\n    }\n"
                         "    category {\n        name \"Code 2\"\n        event 2\n        tmin -0.1\n        tmax 0.3\n"
                         "        bmin -0.1\n        bmax 0.0\n    }\n"
                         "}\n"));
    // The two codes are two definitions of one covariance, as the two event types of mne.compute_covariance
    MNE_VERIFY(writeText(dir + "/codes.cov",
                         "cov {\n"
                         "    def {\n        event 1\n        tmin -0.1\n        tmax 0.3\n        bmin -0.1\n        bmax 0.0\n    }\n"
                         "    def {\n        event 2\n        tmin -0.1\n        tmax 0.3\n        bmin -0.1\n        bmax 0.0\n    }\n"
                         "}\n"));

    std::string output;
    MNE_COMPARE(runTool("mne_process_raw",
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
    if (mne::test::current_test_failed()) {
        return;
    }
    compareAverages(dir + "/grand-ave.fif", dataPath("expected_grand-ave.fif"), -0.1f, 0.0f);
    if (mne::test::current_test_failed()) {
        return;
    }

    // MNE-C picks the MEG and EEG channels and normalises by the samples of all definitions
    auto cov1 = read_cov((dir + "/run1-tag-cov.fif"));
    auto cov2 = read_cov((dir + "/run2-tag-cov.fif"));
    auto expected = read_cov(dataPath("expected_run1-cov.fif"));
    MNE_VERIFY(cov1 && cov2 && expected);
    MNE_COMPARE(cov1->names, expected->names);
    MNE_COMPARE(cov1->nfree, expected->nfree);
    MNE_VERIFY((cov1->data - expected->data).cwiseAbs().maxCoeff() <= 1e-6 * expected->data.cwiseAbs().maxCoeff());

    // MNE-C grand_average.c: the runs weighted by their degrees of freedom
    auto grand = read_cov((dir + "/grand-cov.fif"));
    MNE_VERIFY(grand);
    MNE_COMPARE(grand->nfree, cov1->nfree + cov2->nfree);
    const MatrixXd weighted = (cov1->data * cov1->nfree + cov2->data * cov2->nfree) / static_cast<double>(cov1->nfree + cov2->nfree);
    MNE_VERIFY((grand->data - weighted).cwiseAbs().maxCoeff() <= 1e-9 * weighted.cwiseAbs().maxCoeff());
}

//=============================================================================================================

void TestToolPreprocHelpers::testProcessRawEventFilesAndDecimation()
{
    const std::string dir = mne::utf8_from_path(m_tmpDir.file_path("process_events"));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(dir + "/here")));
    const std::string raw = dir + "/run1_raw.fif";
    MNE_VERIFY(mne::test::copy_file(dataPath("run1_raw.fif"), raw));

    // --allevents saves every transition, as mne.find_events(output='step', consecutive=True); underscores in
    // --digtrig stand for spaces
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", raw, "--allevents", "--digtrig", "STI_014", "--digtrigmask", "0xff", "--eventsout", dir + "/all-eve.fif"}), 0);
    compareEvents(readFifEvents(dir + "/all-eve.fif"), oracleEvents(m_oracle["run1_events_all"]));

    // Averages of events read from that file, saved where the description says
    MNE_VERIFY(writeText(dir + "/code1.ave",
                         std::format("average {{\n    outfile {}/described-ave.fif\n    category {{\n        name \"Code 1\"\n        event 1\n        tmin -0.1\n        tmax 0.3\n        bmin -0.1\n        bmax 0.0\n    }}\n    category {{\n        name \"Code 2\"\n        event 2\n        tmin -0.1\n        tmax 0.3\n        bmin -0.1\n        bmax 0.0\n    }}\n}}\n", dir)));
    MNE_VERIFY(writeText(dir + "/code1.cov",
                         std::format("cov {{\n    outfile {}/described-cov.fif\n    def {{\n        event 1\n        event 2\n        tmin -0.1\n        tmax 0.3\n        bmin -0.1\n        bmax 0.0\n    }}\n}}\n", dir)));
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", raw, "--events", dir + "/all-eve.fif", "--ave", dir + "/code1.ave", "--cov", dir + "/code1.cov"}), 0);
    compareAverages(dir + "/described-ave.fif", dataPath("expected_run1-ave.fif"), -0.1f, 0.0f);
    // One definition of both codes is the covariance of the two event types of mne.compute_covariance
    auto described = read_cov((dir + "/described-cov.fif"));
    auto expected = read_cov(dataPath("expected_run1-cov.fif"));
    MNE_VERIFY(described && expected);
    MNE_COMPARE(described->names, expected->names);
    MNE_VERIFY((described->data - expected->data).cwiseAbs().maxCoeff() <= 1e-6 * expected->data.cwiseAbs().maxCoeff());

    // Decimation keeps every fourth sample; the first sample is divided by the factor, as in MNE-C
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", raw, "--decim", "4", "--save", dir + "/decim_raw.fif", "--filteroff"}), 0);
    const Raw input = read_raw_fif(raw).value();
    const Raw decimated = read_raw_fif((dir + "/decim_raw.fif")).value();
    MNE_COMPARE(decimated.info.sfreq, input.info.sfreq / 4.0f);
    MNE_COMPARE(decimated.first_samp, input.first_samp / 4);
    const MatrixXd original = rawSamples(input);
    const MatrixXd kept = rawSamples(decimated);
    MNE_COMPARE(kept.cols(), (original.cols() + 3) / 4);
    for (Index s = 0; s < kept.cols(); ++s) {
        MNE_VERIFY((kept.col(s) - original.col(4 * s)).cwiseAbs().maxCoeff() <= 1e-12);
    }

    // --savehere writes the tagged output to the working directory given by --cd
    MNE_COMPARE(runTool("mne_process_raw", {"--cd", dir + "/here", "--raw", raw, "--ave", dir + "/code1.ave", "--saveavetag", "-here-ave", "--savehere"}), 0);
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(dir + "/here/run1-here-ave.fif")));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(dir + "/here/run1-here-ave.log")));
}

//=============================================================================================================

void TestToolPreprocHelpers::testProcessRawProjections()
{
    const std::string dir = mne::utf8_from_path(m_tmpDir.file_path("process_proj"));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(dir)));
    const std::string raw = dir + "/run1_raw.fif";
    MNE_VERIFY(mne::test::copy_file(dataPath("run1_raw.fif"), raw));
    const StringList eeg{"EEG 001", "EEG 002", "EEG 003", "EEG 004"};

    // SSP vectors of the epochs of code 1 against mne.compute_proj_epochs (equal up to the sign)
    MNE_COMPARE(runTool("mne_process_raw",
                        {"--raw", raw, "--makeproj", "--projevent", "1", "--projtmin", "-0.1", "--projtmax", "0.3",
                         "--projngrad", "0", "--projnmag", "0", "--projneeg", "2", "--projeegrej", "1000", "--saveprojtag", "-tag-proj"}),
                0);
    const std::vector<Projection> made = readProjectors(dir + "/run1-tag-proj.fif");
    const std::vector<Projection> expected = readProjectors(dataPath("expected_run1-proj.fif"));
    MNE_COMPARE(made.size(), std::size_t(2));
    MNE_COMPARE(expected.size(), std::size_t(2));
    MatrixXd basis(4, 2);
    for (std::size_t k = 0; k < 2; ++k) {
        const VectorXd a = projectorWeights(made[k], eeg);
        const VectorXd e = projectorWeights(expected[k], eeg);
        MNE_VERIFY2(std::abs(a.dot(e)) / (a.norm() * e.norm()) > 1.0 - 1e-6, made[k].desc.c_str());
        basis.col(static_cast<Index>(k)) = e / e.norm();
    }

    // --projon saves the data projected and the projectors active: (I - U U^T) x on the EEG channels
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", raw, "--proj", dataPath("expected_run1-proj.fif"), "--projon", "--save", dir + "/on_raw.fif", "--filteroff"}), 0);
    const Raw input = read_raw_fif(raw).value();
    const MatrixXd original = rawSamples(input);
    const Raw on = read_raw_fif((dir + "/on_raw.fif")).value();
    MNE_COMPARE(on.info.projs.size(), std::size_t(2));
    MNE_VERIFY(on.info.projs[0].active && on.info.projs[1].active);
    const MatrixXd projected = rawSamples(on);
    const MatrixXd want = (MatrixXd::Identity(4, 4) - basis * basis.transpose()) * original.topRows(4);
    MNE_VERIFY((projected.topRows(4) - want).cwiseAbs().maxCoeff() <= 1e-6 * original.topRows(4).cwiseAbs().maxCoeff());
    MNE_VERIFY((projected.row(4) - original.row(4)).cwiseAbs().maxCoeff() <= 1e-12);

    // --projoff keeps the data and the projectors inactive
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", raw, "--proj", dataPath("expected_run1-proj.fif"), "--projoff", "--save", dir + "/off_raw.fif", "--filteroff"}), 0);
    const Raw off = read_raw_fif((dir + "/off_raw.fif")).value();
    MNE_COMPARE(off.info.projs.size(), std::size_t(2));
    MNE_VERIFY(!off.info.projs[0].active && !off.info.projs[1].active);
    MNE_VERIFY((rawSamples(off) - original).cwiseAbs().maxCoeff() <= 1e-12);
}

//=============================================================================================================

void TestToolPreprocHelpers::testProcessRawOptionsAndErrors()
{
    const std::string dir = mne::utf8_from_path(m_tmpDir.file_path("process_errors"));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(dir)));
    const std::string raw = dir + "/run1_raw.fif";
    MNE_VERIFY(mne::test::copy_file(dataPath("run1_raw.fif"), raw));
    std::string output;

    MNE_COMPARE(runTool("mne_process_raw", {"--help"}, &output), 0);
    MNE_VERIFY(output.contains("Usage: mne_process_raw"));
    MNE_COMPARE(runTool("mne_process_raw", {"--version"}, &output), 0);
    MNE_VERIFY(output.contains("mne_process_raw"));
    MNE_COMPARE(runTool("mne_process_raw", {}, &output), 1);
    MNE_VERIFY(output.contains("At least one --raw"));
    MNE_COMPARE(runTool("mne_process_raw", {"--no-such-option"}, &output), 1);
    MNE_VERIFY(output.contains("Unknown option: no-such-option"));
    // A missing value of the last option is ignored, as MNE-C does
    MNE_COMPARE(runTool("mne_process_raw", {"--raw"}, &output), 1);
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", dir + "/missing_raw.fif"}, &output), 1);
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", raw, "--ave", dir + "/missing.ave"}, &output), 1);
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", raw, "--cov", dir + "/missing.cov"}, &output), 1);

    // An unreadable event file falls back to the trigger channel
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", raw, "--events", dir + "/missing-eve.fif", "--eventsout", dir + "/found-eve.fif", "--grad", "0", "--allowmaxshield", "--anon", "--split", "100", "--filtersize", "4096", "--highpass", "1", "--lowpass", "40", "--highpassw", "0.5", "--lowpassw", "5"},
                        &output),
                0);
    compareEvents(readFifEvents(dir + "/found-eve.fif"), oracleEvents(m_oracle["run1_events"]));

    // No covariance and no projector without the events they need; a missing trigger channel finds no events
    MNE_VERIFY(writeText(dir + "/none.cov", "cov {\n    def {\n        event 9\n        tmin -0.1\n        tmax 0.3\n    }\n}\n"));
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", raw, "--cov", dir + "/none.cov", "--savecovtag", "-none-cov", "--makeproj", "--projevent", "9", "--saveprojtag", "-none-proj", "--digtrig", "STI 999"},
                        &output),
                0);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(dir + "/run1-none-cov.fif")));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(dir + "/run1-none-proj.fif")));
}

//=============================================================================================================

void TestToolPreprocHelpers::testProcessRawCompensation()
{
    // --grad reads the data at another compensation grade, as mne apply_gradient_compensation does
    const std::string out = mne::utf8_from_path(m_tmpDir.file_path("process_grade0_raw.fif"));
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", ctfPath(3), "--grad", "0", "--save", out, "--filteroff"}), 0);
    Raw compensated = read_raw_fif(out).value();
    MNE_COMPARE(compensated.info.get_current_comp(), 0);
    const MatrixXd a = rawSamples(compensated);
    const MatrixXd e = rawSamples(read_raw_fif(ctfPath(0)).value());
    const MatrixXd input = rawSamples(read_raw_fif(ctfPath(3)).value());
    MNE_COMPARE(a.rows(), e.rows());
    MNE_COMPARE(a.cols(), e.cols());
    for (Index c = 0; c < e.rows(); ++c) {
        const double scale = std::max(e.row(c).cwiseAbs().maxCoeff(), input.row(c).cwiseAbs().maxCoeff());
        MNE_VERIFY((a.row(c) - e.row(c)).cwiseAbs().maxCoeff() <= 1e-6 * scale);
    }
    MNE_COMPARE(runTool("mne_process_raw", {"--raw", ctfPath(3), "--grad", "7", "--save", out, "--filteroff"}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testCompensateDataMatchesMnePython()
{
    // The same CTF data at the grades 0, 1 and 3, written by mne apply_gradient_compensation
    const std::array<std::pair<int, int>, 4> changes{{{3, 0}, {0, 3}, {1, 3}, {3, 1}}};
    for (const auto& [from, to] : changes) {
        const std::string out = mne::utf8_from_path(m_tmpDir.file_path(std::format("comp_{}_{}_raw.fif", from, to)));
        std::string output;
        MNE_COMPARE(runTool("mne_compensate_data", {"--in", ctfPath(from), "--out", out, "--grade", std::to_string(to)}, &output), 0);
        Raw compensated = read_raw_fif(out).value();
        const Raw expected = read_raw_fif(ctfPath(to)).value();
        const MatrixXd input = rawSamples(read_raw_fif(ctfPath(from)).value());
        MNE_COMPARE(compensated.info.get_current_comp(), to);
        MNE_COMPARE(compensated.info.ch_names, expected.info.ch_names);
        const MatrixXd a = rawSamples(compensated);
        const MatrixXd e = rawSamples(expected);
        MNE_COMPARE(a.cols(), e.cols());
        for (Index c = 0; c < e.rows(); ++c) {
            // Compensation cancels most of a channel; float samples carry the precision of the input
            const double scale = std::max(e.row(c).cwiseAbs().maxCoeff(), input.row(c).cwiseAbs().maxCoeff());
            MNE_VERIFY2((a.row(c) - e.row(c)).cwiseAbs().maxCoeff() <= 1e-6 * scale,
                        std::format("{} -> {}, channel {}", from, to, c));
        }
    }

    // At the requested grade already, the file is copied
    const std::string same = mne::utf8_from_path(m_tmpDir.file_path("comp_same_raw.fif"));
    MNE_COMPARE(runTool("mne_compensate_data", {"--in", ctfPath(3), "--out", same, "--grade", "3"}), 0);
    MNE_COMPARE(fileBytes(same), fileBytes(ctfPath(3)));
}

//=============================================================================================================

void TestToolPreprocHelpers::testCompensateDataErrors()
{
    const std::string out = mne::utf8_from_path(m_tmpDir.file_path("comp_error_raw.fif"));
    MNE_COMPARE(runTool("mne_compensate_data", {"--out", out, "--grade", "1"}), 1);
    MNE_COMPARE(runTool("mne_compensate_data", {"--in", ctfPath(3), "--grade", "1"}), 1);
    MNE_COMPARE(runTool("mne_compensate_data", {"--in", ctfPath(3), "--out", out}), 1);
    MNE_COMPARE(runTool("mne_compensate_data", {"--in", mne::utf8_from_path(m_tmpDir.file_path("missing_raw.fif")), "--out", out, "--grade", "1"}), 1);
    MNE_COMPARE(runTool("mne_compensate_data", {"--in", ctfPath(3), "--out", out, "--grade", "invalid"}), 1);
    // There is no compensation of the grade 7
    MNE_COMPARE(runTool("mne_compensate_data", {"--in", ctfPath(3), "--out", out, "--grade", "7"}), 1);

    // An interrupted recording has compensation metadata and a first sample but no buffers.
    const auto empty = m_tmpDir.file_path("no_buffers_raw.fif");
    auto input = read_raw_fif(ctfPath(3));
    MNE_VERIFY(input);
    auto stream = FIFFStream::start_writing_raw(empty, input->info, input->cals);
    MNE_VERIFY(stream);
    stream->write_int(FIFF_FIRST_SAMPLE, &input->first_samp);
    stream->finish_writing_raw();
    std::string output;
    MNE_COMPARE(runTool("mne_compensate_data", {"--in", mne::utf8_from_path(empty), "--out", out, "--grade", "0"}, &output), 1);
    MNE_VERIFY2(output.contains("Cannot read raw data segment"), output);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(out)));

    const auto blocked = m_tmpDir.file_path("missing/comp_raw.fif");
    MNE_COMPARE(runTool("mne_compensate_data", {"--in", ctfPath(3), "--out", mne::utf8_from_path(blocked), "--grade", "0"}, &output), 1);
    MNE_VERIFY2(output.contains("Cannot open output file") && output.contains("comp_raw.fif"), output);
    MNE_VERIFY(!std::filesystem::exists(blocked));
}

//=============================================================================================================

void TestToolPreprocHelpers::testInsert4DCompInvalidReference()
{
    const std::string ref = mne::utf8_from_path(m_tmpDir.file_path("reference.txt"));
    const auto out = m_tmpDir.file_path("merged_raw.fif");
    const StringList args{"--in", ctfPath(0), "--ref", ref, "--out", mne::utf8_from_path(out)};
    std::string output;
    MNE_COMPARE(runTool("mne_insert_4D_comp", args, &output), 1);
    MNE_VERIFY2(output.contains("Cannot open reference data file") && output.contains("reference.txt"), output);
    MNE_VERIFY(!std::filesystem::exists(out));

    // Neither overflow nor underflow to zero is a usable float sample.
    MNE_VERIFY(writeText(ref, "# Reference channels (T)\nN/A 1e50 1e-50\n"));
    MNE_COMPARE(runTool("mne_insert_4D_comp", args, &output), 1);
    MNE_VERIFY2(output.contains("No data in reference file"), output);
    MNE_VERIFY(!std::filesystem::exists(out));
}

//=============================================================================================================

void TestToolPreprocHelpers::testMarkAndClearBadChannels()
{
    const std::string raw = copyFixture("run1_raw.fif", "marked_raw.fif");
    const std::string list = mne::utf8_from_path(m_tmpDir.file_path("channels.bad"));
    const StringList args{"--fif", raw, "--bad", list};
    MNE_VERIFY(writeText(list, "EEG 002\n"));
    std::string output;
    const auto missing = m_tmpDir.file_path("absent_raw.fif");
    MNE_COMPARE(runTool("mne_mark_bad_channels", {"--fif", mne::utf8_from_path(missing), "--bad", list}, &output), 1);
    MNE_VERIFY2(output.contains("Cannot read FIFF file") && output.contains("absent_raw.fif"), output);
    MNE_VERIFY(!std::filesystem::exists(missing));

    MNE_COMPARE(runTool("mne_mark_bad_channels", args), 0);
    const auto marked = read_raw_fif(raw);
    MNE_VERIFY(marked);
    MNE_COMPARE(marked->info.bads, StringList{"EEG 002"});
    const auto before = fileBytes(raw);
    MNE_VERIFY(writeText(list, "EEG 003\nEEG 999\n"));
    MNE_COMPARE(runTool("mne_mark_bad_channels", args, &output), 1);
    MNE_VERIFY2(output.contains("there is no channel called EEG 999"), output);
    MNE_COMPARE(fileBytes(raw), before);

    MNE_VERIFY(writeText(list, "# All channels recovered\n"));
    MNE_COMPARE(runTool("mne_mark_bad_channels", args, &output), 0);
    MNE_VERIFY2(output.contains("Bad channel list is empty"), output);
    const auto cleared = read_raw_fif(raw);
    MNE_VERIFY(cleared && cleared->info.bads.empty());
    MNE_COMPARE(rawSamples(*cleared), rawSamples(read_raw_fif(dataPath("run1_raw.fif")).value()));
}

//=============================================================================================================

void TestToolPreprocHelpers::testMarkBadChannelsJson()
{
    const std::string raw = copyFixture("run1_raw.fif", "marked_json_raw.fif");
    const std::string list = mne::utf8_from_path(m_tmpDir.file_path("json.bad"));
    std::string program = m_binDir + "/mne_mark_bad_channels";
#ifdef _WIN32
    program += ".exe";
#endif
    const auto invoke = [&](const StringList& args) {
        ProcessOptions options;
        options.timeout = std::chrono::seconds(30);
        return run_process(path_from_utf8(program), args, options);
    };
    const auto description = invoke({"--describe-json"});
    MNE_COMPARE(description.exit_code, 0);
    const auto schema = JSONDocument::from_json(description.std_out)["result_schema"];
    MNE_VERIFY(schema["properties"]["bad_channels"]["items"]["type"].to_string() == "string");
    MNE_VERIFY((schema["required"].to_array() == JSONArray{"file", "bad_file", "bad_channels", "count"}));

    const StringList args{"--json", "--fif", raw, "--bad", list};
    MNE_VERIFY(writeText(list, "# Reviewed channels\n  EEG 003  \n\nEEG 002\n"));
    const auto marked = invoke(args);
    MNE_COMPARE(marked.exit_code, 0);
    const auto result = JSONDocument::from_json(marked.std_out);
    MNE_VERIFY(result["file"].to_string() == raw && result["bad_file"].to_string() == list);
    MNE_COMPARE(result["count"].to_integer(-1), 2);
    MNE_VERIFY((result["bad_channels"].to_array() == JSONArray{"EEG 003", "EEG 002"}));
    const auto reopened = read_raw_fif(raw);
    MNE_VERIFY((reopened && reopened->info.bads == StringList{"EEG 003", "EEG 002"}));

    const auto before = fileBytes(raw);
    const auto reject = [&](const StringList& input, std::string_view code) {
        const auto error = invoke(input);
        MNE_VERIFY(error.started && !error.crashed && !error.timed_out && error.exit_code == 1 && error.std_out.empty());
        const auto lines = split(trimmed(error.std_err), '\n');
        MNE_VERIFY2(!lines.empty() && JSONDocument::from_json(lines.back())["code"].to_string() == code, error.std_err);
        MNE_COMPARE(fileBytes(raw), before);
    };
    reject({"--json", "--fif", raw}, "usage");
    reject({"--json", "--fif", raw, "--bad", raw}, "usage");
    reject({"--json", "--fif", raw, "--bad", list + ".missing"}, "io");
    reject({"--json", "--fif", raw, "--bad", utf8_from_path(path_from_utf8(list).parent_path())}, "io");
    MNE_VERIFY(writeText(list, "EEG 999\n"));
    reject(args, "invalid_argument");

    MNE_VERIFY(writeText(list, "# All channels recovered\n"));
    const auto cleared = invoke(args);
    MNE_COMPARE(cleared.exit_code, 0);
    const auto empty = JSONDocument::from_json(cleared.std_out);
    MNE_COMPARE(empty["count"].to_integer(-1), 0);
    MNE_VERIFY(empty["bad_channels"].is_array() && empty["bad_channels"].to_array().empty());
    const auto recovered = read_raw_fif(raw);
    MNE_VERIFY(recovered && recovered->info.bads.empty());
    MNE_COMPARE(rawSamples(*recovered), rawSamples(read_raw_fif(dataPath("run1_raw.fif")).value()));
}

//=============================================================================================================

void TestToolPreprocHelpers::testRenameChannelsReversedAndInvalidAliases()
{
    const std::string raw = copyFixture("run1_raw.fif", "renamed_raw.fif");
    const std::string aliases = mne::utf8_from_path(m_tmpDir.file_path("channels.alias"));
    const StringList args{"--fif", raw, "--alias", aliases};
    const auto before = fileBytes(raw);
    std::string output;
    // A bad second line must not leave the first rename in the file.
    for (const auto& [line, message] : {std::pair{"EEG 002", "should contain a colon"},
                                        std::pair{"EEG 002:EOG:EOG", "Cannot interpret new kind"},
                                        std::pair{"EEG 002:", "Destination name missing"}}) {
        MNE_VERIFY(writeText(aliases, std::format("EEG 001:Cz\n{}\n", line)));
        MNE_COMPARE(runTool("mne_rename_channels", args, &output), 1);
        MNE_VERIFY2(output.contains(message), output);
        MNE_COMPARE(fileBytes(raw), before);
    }

    MNE_VERIFY(writeText(aliases, std::format("Breathing:EEG 002:{}\n", FIFFV_RESP_CH)));
    MNE_COMPARE(runTool("mne_rename_channels", {"--fif", raw, "--alias", aliases, "--reverse"}, &output), 0);
    MNE_VERIFY2(output.contains("EEG 002 -> Breathing (EEG -> RESP)"), output);
    const auto renamed = read_raw_fif(raw);
    MNE_VERIFY(renamed && renamed->info.chs.size() == 5);
    MNE_COMPARE(renamed->info.chs[1].ch_name, std::string("Breathing"));
    MNE_COMPARE(renamed->info.chs[1].kind, FIFFV_RESP_CH);
    MNE_COMPARE(rawSamples(*renamed), rawSamples(read_raw_fif(dataPath("run1_raw.fif")).value()));
}

//=============================================================================================================

void TestToolPreprocHelpers::testTriggerPlacement()
{
    const auto triggers = mne::utf8_from_path(m_tmpDir.file_path("triggers.txt"));
    const auto out = mne::utf8_from_path(m_tmpDir.file_path("triggers_raw.fif"));
    const StringList args{"--raw", dataPath("run1_raw.fif"), "--trg", triggers, "--out", out};
    MNE_VERIFY(writeText(triggers, "50 42\n1649 99\n"));
    const auto inputCopy = copyFixture("run1_raw.fif", "trigger_input_raw.fif");
    const auto original = fileBytes(inputCopy);
    MNE_COMPARE(runTool("mne_add_triggers", {"--raw", inputCopy, "--trg", triggers, "--out", inputCopy}), 1);
    MNE_COMPARE(fileBytes(inputCopy), original);
    MNE_COMPARE(runTool("mne_add_triggers", args), 0);
    const auto raw = read_raw_fif(out);
    MNE_VERIFY(raw);
    MNE_COMPARE(raw->first_samp, 50);
    MNE_COMPARE(raw->last_samp, 1649);
    const auto data = rawSamples(*raw);
    const int row = channel_index(raw->info.ch_names, "STI 014");
    MNE_VERIFY(row >= 0);
    MNE_COMPARE(data(row, 0), 42.0);
    MNE_COMPARE(data(row, 1599), 99.0);
    const auto before = fileBytes(out);
    for (const auto& invalid : StringList{"50 1\n49 2\n", "1650 2\n", "50 bad\n", "invalid 1\n", "50 1\n50 2\n", "50 16777217\n"}) {
        MNE_VERIFY(writeText(triggers, invalid));
        MNE_COMPARE(runTool("mne_add_triggers", args), 1);
        MNE_COMPARE(fileBytes(out), before);
    }
}

//=============================================================================================================

void TestToolPreprocHelpers::testCoilKinds()
{
    const auto path = m_tmpDir.file_path("coil-kinds.fif");
    auto writer = FIFFStream::start_file(path);
    MNE_VERIFY(writer);
    for (const auto& [kind, coil] : std::array{std::pair{FIFFV_MEG_CH, FIFFV_COIL_VV_MAG_T1}, std::pair{FIFFV_MEG_CH, FIFFV_COIL_VV_MAG_T2}, std::pair{FIFFV_FNIRS_CH, FIFFV_COIL_FNIRS_HBO}}) {
        ChannelInfo channel;
        channel.kind = kind;
        channel.chpos.coil_type = coil;
        channel.ch_name = std::format("channel {}", coil);
        writer->write_ch_info(channel);
    }
    writer->end_file();
    writer->close();
    MNE_COMPARE(runTool("mne_fix_mag_coil_types", {mne::utf8_from_path(path)}), 0);
    auto stream = FIFFStream::open(path);
    MNE_VERIFY(stream);
    std::vector<int> kinds;
    for (const auto& entry : stream->dir()) {
        if (entry.kind != FIFF_CH_INFO)
            continue;
        const auto tag = stream->read_tag(entry.pos);
        MNE_VERIFY(tag);
        kinds.push_back(tag->to_ch_info().chpos.coil_type);
    }
    const std::vector<int> expected{FIFFV_COIL_VV_MAG_T3, FIFFV_COIL_VV_MAG_T3, FIFFV_COIL_FNIRS_HBO};
    MNE_VERIFY(kinds == expected);
}

//=============================================================================================================

void TestToolPreprocHelpers::testCovarianceProjectors()
{
    const std::string input = dataPath("expected_run1-cov.fif");
    const auto cov = read_cov(input);
    MNE_VERIFY(cov);
    const auto output = mne::utf8_from_path(m_tmpDir.file_path("cov-proj.fif"));
    for (const auto& count : StringList{"0", "-1", "invalid"}) {
        MNE_COMPARE(runTool("mne_cov2proj", {"--cov", input, "--nproj", count, "--out", output}), 1);
        MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(output)));
    }
    MNE_COMPARE(runTool("mne_cov2proj", {"--cov", input, "--nproj", "2", "--out", output}), 0);
    const auto projectors = readProjectors(output);
    MNE_COMPARE(projectors.size(), std::size_t(2));
    // Independent eigvalsh of the MNE-Python fixture. Check the actual FIFF vectors up to sign.
    const double eigenvalues[] = {4.384476741062258e-12, 4.189084052994179e-12};
    for (std::size_t i = 0; i < projectors.size(); ++i) {
        const auto& item = projectors[i];
        MNE_COMPARE(item.kind, FIFFV_PROJ_ITEM_FIELD);
        MNE_VERIFY(!item.active);
        MNE_COMPARE(item.data.col_names, cov->names);
        const auto v = item.data.data.transpose();
        MNE_VERIFY(std::abs(v.norm() - 1.0) < 1e-7);
        MNE_VERIFY((cov->data * v - eigenvalues[i] * v).norm() < 1e-7 * eigenvalues[i]);
    }
}

//=============================================================================================================

void TestToolPreprocHelpers::testChangeBaselinesMatchesApplyBaseline()
{
    // Against mne.Evoked.apply_baseline((-0.05, 0.0))
    const std::string out = mne::utf8_from_path(m_tmpDir.file_path("baselined-ave.fif"));
    MNE_COMPARE(runTool("mne_change_baselines", {"--meas", dataPath("evoked_nobase-ave.fif"), "--bmin", "-0.05", "--bmax", "0", "--out", out}), 0);
    auto actual = read_evokeds(out, {}, {}, false);
    auto expected = read_evokeds(dataPath("expected_baseline-ave.fif"), {}, {}, false);
    MNE_VERIFY(actual && expected);
    MNE_COMPARE(actual->evoked.size(), expected->evoked.size());
    for (std::size_t k = 0; k < expected->evoked.size(); ++k) {
        MNE_COMPARE(actual->evoked[k].comment, expected->evoked[k].comment);
        const MatrixXd& e = expected->evoked[k].data;
        MNE_VERIFY((actual->evoked[k].data - e).cwiseAbs().maxCoeff() <= 1e-5 * e.cwiseAbs().maxCoeff());
    }

    const std::string in = dataPath("evoked_nobase-ave.fif");
    const auto original = fileBytes(out);
    for (const auto& bounds : std::vector<StringList>{{"nan", "0"}, {"0.01", "-0.01"}, {"-1", "0"}, {"0.001", "0.002"}, {"0", "0"}}) {
        MNE_COMPARE(runTool("mne_change_baselines", {"--meas", in, "--bmin", bounds[0], "--bmax", bounds[1], "--out", out}), 1);
        MNE_COMPARE(fileBytes(out), original);
    }
    MNE_COMPARE(runTool("mne_change_baselines", {"--bmin", "0", "--bmax", "0.1", "--out", out}), 1);
    MNE_COMPARE(runTool("mne_change_baselines", {"--meas", in, "--bmax", "0.1", "--out", out}), 1);
    MNE_COMPARE(runTool("mne_change_baselines", {"--meas", in, "--bmin", "0", "--out", out}), 1);
    MNE_COMPARE(runTool("mne_change_baselines", {"--meas", in, "--bmin", "0", "--bmax", "0.1"}), 1);
    MNE_COMPARE(runTool("mne_change_baselines", {"--meas", dataPath("run1_raw.fif"), "--bmin", "0", "--bmax", "0.1", "--out", out}), 1);
    MNE_COMPARE(runTool("mne_change_baselines", {"--meas", in, "--bmin", "0", "--bmax", "0.1", "--out", mne::utf8_from_path(m_tmpDir.file_path("no/such/dir-ave.fif"))}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testDacqAnnotatorStimChannelMatchesFindEvents()
{
    // Rising edges of STI 014 against mne.find_events: [sample, 0, code]
    const std::string out = mne::utf8_from_path(m_tmpDir.file_path("stim.eve"));
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--meas", dataPath("run1_raw.fif"), "--stim-ch", "STI 014", "--thresh", "0.5", "--out", out}), 0);
    compareEvents(readTextEvents(out), oracleEvents(m_oracle["run1_events"]));

    // Without --out, next to the measurement as <meas>.eve
    const std::string meas = copyFixture("run1_raw.fif", "annotated_raw.fif");
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--meas", meas, "--stim-ch", "STI 014"}), 0);
    compareEvents(readTextEvents(mne::utf8_from_path(m_tmpDir.file_path("annotated_raw.eve"))), oracleEvents(m_oracle["run1_events"]));

    // A threshold beyond double range is above every pulse and replaces the previous events with an empty list.
    std::string output;
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--meas", meas, "--stim-ch", "STI 014", "--thresh", "1e400", "--out", out}, &output), 0);
    MNE_VERIFY2(output.contains("Found 0 events"), output);
    MNE_VERIFY(fileBytes(out).starts_with("# MNE event file"));
    MNE_COMPARE(readTextEvents(out).rows(), 0);
}

//=============================================================================================================

void TestToolPreprocHelpers::testDacqAnnotatorEditsEvents()
{
    const std::string events = mne::utf8_from_path(m_tmpDir.file_path("edit.eve"));
    MNE_VERIFY(writeText(events, "# existing\n200\t0\t1\tfirst\n\n400 0 2\n1 2\n"));
    const std::string out = mne::utf8_from_path(m_tmpDir.file_path("edited.eve"));
    std::string output;
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--meas", dataPath("run1_raw.fif"), "--events", events, "--add", "300:0:5:button:left", "--add", "100:0:3", "--remove", "400", "--list", "--out", out},
                        &output),
                0);
    mne::StringList comments;
    MatrixXi want(3, 3);
    want << 100, 0, 3, 200, 0, 1, 300, 0, 5;
    compareEvents(readTextEvents(out, &comments), want);
    MNE_COMPARE(comments, mne::StringList({"", "first", "button:left"}));
    // The list gives the times at 200 Hz
    MNE_VERIFY(output.contains("(t=1.500 s)"));
    MNE_VERIFY(output.contains("Total: 3 event(s)"));

    // Edits without a measurement, written back to the event file
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--events", out, "--remove", "200"}), 0);
    want.resize(2, 3);
    want << 100, 0, 3, 300, 0, 5;
    compareEvents(readTextEvents(out), want);
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--events", out, "--list"}, &output), 0);
    MNE_VERIFY(output.contains("Total: 2 event(s)"));
}

//=============================================================================================================

void TestToolPreprocHelpers::testDacqAnnotatorErrors()
{
    const std::string meas = dataPath("run1_raw.fif");
    const auto scratch = copyFixture("run1_raw.fif", "event_input_raw.fif");
    const auto original = fileBytes(scratch);
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--meas", scratch, "--stim-ch", "STI 014", "--out", scratch}), 1);
    MNE_COMPARE(fileBytes(scratch), original);
    const auto broken = mne::utf8_from_path(m_tmpDir.file_path("broken.eve"));
    for (const auto& text : StringList{"100 0 2\n200 1\n", "x 0 3\n", "100 0 bad\n"}) {
        MNE_VERIFY(writeText(broken, text));
        const auto before = fileBytes(broken);
        MNE_COMPARE(runTool("mne_dacq_annotator", {"--events", broken, "--add", "300:0:1"}), 1);
        MNE_COMPARE(fileBytes(broken), before);
    }
    MNE_COMPARE(runTool("mne_dacq_annotator", {}), 1);
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--meas", mne::utf8_from_path(m_tmpDir.file_path("missing_raw.fif")), "--list"}), 1);
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--events", mne::utf8_from_path(m_tmpDir.file_path("x.eve")), "--stim-ch", "STI 014"}), 1);
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--meas", meas, "--stim-ch", "STI 999", "--out", mne::utf8_from_path(m_tmpDir.file_path("x.eve"))}), 1);
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--events", mne::utf8_from_path(m_tmpDir.file_path("x.eve")), "--add", "12:3"}), 1);
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--add", "12:0:3"}), 1);
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--events", mne::utf8_from_path(m_tmpDir.file_path("x.eve")), "--add", "12:0:3", "--out", mne::utf8_from_path(m_tmpDir.file_path("no/such/dir.eve"))}), 1);
    MNE_COMPARE(runTool("mne_dacq_annotator", {"--meas", meas, "--stim-ch", "STI 014", "--out", mne::utf8_from_path(m_tmpDir.file_path("no/such/dir.eve"))}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testFixStim14KeepsLowBits()
{
    // MNE-C: STI 014 gets the range 1 and keeps the low byte of its stored 16-bit samples (stored = value / 2
    // at the range 2 of the fixture); STI101 and STI201 keep the low 16 bits of their 32-bit samples
    const std::string stim16 = copyFixture("stim16_raw.fif");
    const std::string stim32 = copyFixture("stim32_raw.fif");
    std::string output;
    MNE_COMPARE(runTool("mne_fix_stim14", {stim16}, &output), 0);
    MNE_COMPARE(runTool("mne_fix_stim14", {"--32", stim32}, &output), 0);

    const Raw fixed16 = read_raw_fif(stim16).value();
    const int sti014 = channel_index(fixed16.info.ch_names, "STI 014");
    MNE_COMPARE(fixed16.info.chs[static_cast<std::size_t>(sti014)].range, 1.0f);
    const MatrixXd data16 = rawSamples(fixed16);
    const mne::JSONArray input16 = m_oracle["stim16_input"].to_array();
    MNE_COMPARE(data16.cols(), static_cast<Index>(input16.size()));
    for (int s = 0; s < static_cast<int>(input16.size()); ++s) {
        MNE_COMPARE(data16(sti014, s), static_cast<double>(std::llround(input16[s].to_double() / 2.0) & 0xFF));
    }

    const Raw fixed32 = read_raw_fif(stim32).value();
    const MatrixXd data32 = rawSamples(fixed32);
    const MatrixXd input32 = oracleMatrix(m_oracle["stim32_input"]);
    for (int k = 0; k < 2; ++k) {
        const int row = channel_index(fixed32.info.ch_names, k == 0 ? "STI101" : "STI201");
        for (Index s = 0; s < input32.cols(); ++s) {
            MNE_COMPARE(data32(row, s), static_cast<double>(std::llround(input32(k, s)) & 0xFFFF));
        }
    }
    // Fixed files are left as they are
    MNE_COMPARE(runTool("mne_fix_stim14", {stim16}, &output), 0);
    MNE_VERIFY(output.contains("0 samples fixed"));
}

//=============================================================================================================

void TestToolPreprocHelpers::testFixStim14Errors()
{
    std::string output;
    MNE_COMPARE(runTool("mne_fix_stim14", {}, &output), 1);
    MNE_VERIFY(output.contains("No input files"));

    // Float buffers are refused and stay as they were; one refused file fails the run but the others are fixed
    const std::string floats = copyFixture("run1_raw.fif", "floats_raw.fif");
    const std::string before = fileBytes(floats);
    const std::string stim16 = copyFixture("stim16_raw.fif", "stim16_second_raw.fif");
    MNE_COMPARE(runTool("mne_fix_stim14", {floats, stim16}, &output), 1);
    MNE_VERIFY(output.contains("16-bit buffers only"));
    MNE_COMPARE(fileBytes(floats), before);
    MNE_VERIFY(output.contains("samples fixed"));

    MNE_COMPARE(runTool("mne_fix_stim14", {"--32", copyFixture("stim16_raw.fif", "no_sti101_raw.fif")}, &output), 1);
    MNE_VERIFY(output.contains("Neither STI101 nor STI201"));
    MNE_COMPARE(runTool("mne_fix_stim14", {"--32", floats}, &output), 1);
    MNE_COMPARE(runTool("mne_fix_stim14", {copyFixture("stim32_raw.fif", "no_sti014_raw.fif")}, &output), 1);
    MNE_VERIFY(output.contains("STI 014 not found"));
    MNE_COMPARE(runTool("mne_fix_stim14", {mne::utf8_from_path(m_tmpDir.file_path("missing_raw.fif"))}, &output), 1);
    MNE_COMPARE(runTool("mne_fix_stim14", {copyFixture("meas_add.fif", "no_info.fif")}, &output), 1);
    MNE_VERIFY(output.contains("no measurement info"));
}

//=============================================================================================================

void TestToolPreprocHelpers::testToggleSkipsMatchesMnePython()
{
    // MNE-Python reads 600 samples with the skip and 500 once it is a FIFF_MNE_DATA_SKIP_NOP
    const mne::JSONObject skip = m_oracle["skip"].to_object();
    const std::string raw = copyFixture("skip_raw.fif");
    const auto samples = [](const std::string& path) {
        const Raw skipped = read_raw_fif(path).value();
        return skipped.last_samp - skipped.first_samp + 1;
    };
    MNE_COMPARE(samples(raw), skip["n_times"].to_int());
    MNE_COMPARE(countTags(raw, FIFF_DATA_SKIP), skip["n_skips"].to_int());

    std::string output;
    MNE_COMPARE(runTool("mne_toggle_skips", {"--raw", raw}, &output), 0);
    MNE_VERIFY(output.contains("1 skips turned off, 0 skips turned on"));
    MNE_COMPARE(countTags(raw, FIFF_DATA_SKIP), 0);
    MNE_COMPARE(countTags(raw, FIFF_MNE_DATA_SKIP_NOP), skip["n_skips"].to_int());
    MNE_COMPARE(samples(raw), skip["toggled_n_times"].to_int());

    MNE_COMPARE(runTool("mne_toggle_skips", {"--raw", raw}, &output), 0);
    MNE_VERIFY(output.contains("0 skips turned off, 1 skips turned on"));
    MNE_COMPARE(countTags(raw, FIFF_DATA_SKIP), skip["n_skips"].to_int());
    MNE_COMPARE(samples(raw), skip["n_times"].to_int());

    MNE_COMPARE(runTool("mne_toggle_skips", {}), 1);
    MNE_COMPARE(runTool("mne_toggle_skips", {"--raw", mne::utf8_from_path(m_tmpDir.file_path("missing_raw.fif"))}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testAddToMeasInfoInsertsIntoMeasInfo()
{
    // As MNE-C, the tags, blocks included, go into the measurement info, where mne.io.read_info finds them
    const std::string dest = copyFixture("run1_raw.fif", "added_raw.fif");
    const MatrixXd before = rawSamples(read_raw_fif(dest).value());
    std::string output;
    MNE_COMPARE(runTool("mne_add_to_meas_info", {"--add", dataPath("meas_add.fif"), "--dest", dest}, &output), 0);

    const mne::JSONObject added = m_oracle["meas_add"].to_object();
    const Raw raw = read_raw_fif(dest).value();
    MNE_COMPARE(raw.info.description, added["description"].to_std_string());
    MNE_COMPARE(raw.info.experimenter, added["experimenter"].to_std_string());
    const mne::JSONArray dig = added["dig"].to_array();
    MNE_COMPARE(raw.info.dig.size(), static_cast<std::size_t>(dig.size()));
    for (int k = 0; k < static_cast<int>(dig.size()); ++k) {
        const mne::JSONArray point = dig[k].to_array();
        MNE_COMPARE(raw.info.dig[static_cast<std::size_t>(k)].kind, point[0].to_int());
        MNE_COMPARE(raw.info.dig[static_cast<std::size_t>(k)].ident, point[1].to_int());
        for (int i = 0; i < 3; ++i) {
            MNE_VERIFY(std::abs(raw.info.dig[static_cast<std::size_t>(k)].r[i] - point[2 + i].to_double()) < 1e-7);
        }
    }
    const MatrixXd after = rawSamples(raw);
    MNE_COMPARE(after.rows(), before.rows());
    MNE_COMPARE(after.cols(), before.cols());
    MNE_VERIFY(after == before);

    FIFFStream stream(dest);
    MNE_VERIFY(stream.open());
    const std::vector<std::shared_ptr<FIFFDirNode>> infos = stream.dirtree()->dir_tree_find(FIFFB_MEAS_INFO);
    MNE_COMPARE(infos.size(), std::size_t(1));
    MNE_VERIFY(infos.front()->has_tag(FIFF_DESCRIPTION));
    MNE_COMPARE(infos.front()->dir_tree_find(FIFFB_ISOTRAK).size(), std::size_t(1));
}

//=============================================================================================================

void TestToolPreprocHelpers::testAddToMeasInfoErrors()
{
    const std::string dest = copyFixture("run1_raw.fif", "add_errors_raw.fif");
    std::string output;
    MNE_COMPARE(runTool("mne_add_to_meas_info", {"--add", dataPath("meas_add.fif")}, &output), 1);
    MNE_VERIFY(output.contains("Both --add and --dest are required"));
    MNE_COMPARE(runTool("mne_add_to_meas_info", {"--add", mne::utf8_from_path(m_tmpDir.file_path("missing.fif")), "--dest", dest}), 1);
    MNE_COMPARE(runTool("mne_add_to_meas_info", {"--add", dataPath("meas_add.fif"), "--dest", mne::utf8_from_path(m_tmpDir.file_path("missing_raw.fif"))}), 1);
    MNE_COMPARE(runTool("mne_add_to_meas_info", {"--add", dataPath("meas_add.fif"), "--dest", copyFixture("meas_add.fif", "no_meas_info.fif")}, &output), 1);
    MNE_VERIFY(output.contains("Meas info block not found"));

    // A file without tags adds nothing
    const std::string empty = mne::utf8_from_path(m_tmpDir.file_path("empty.fif"));
    {
        auto stream = FIFFStream::start_file(empty);
        MNE_VERIFY(stream);
        stream->end_file();
        stream->close();
    }
    const std::string before = fileBytes(dest);
    MNE_COMPARE(runTool("mne_add_to_meas_info", {"--add", empty, "--dest", dest}, &output), 0);
    MNE_VERIFY2(output.contains("No tags to add"), output);
    MNE_COMPARE(fileBytes(dest), before);

    // The last tag header is intact but its payload is short. Even the preceding description must not be added.
    const auto damaged = m_tmpDir.file_path("interrupted.fif");
    auto source = FIFFStream::start_file(damaged);
    MNE_VERIFY(source);
    source->write_string(FIFF_DESCRIPTION, "incomplete acquisition");
    const fiff_int_t project = 42;
    source->write_int(FIFF_PROJ_ID, &project, 1, FIFFV_NEXT_NONE);
    source->close();
    std::filesystem::resize_file(damaged, std::filesystem::file_size(damaged) - 1);
    MNE_COMPARE(runTool("mne_add_to_meas_info", {"--add", mne::utf8_from_path(damaged), "--dest", dest}, &output), 1);
    MNE_VERIFY2(output.contains("Cannot read a tag of") && output.contains("interrupted.fif"), output);
    MNE_COMPARE(fileBytes(dest), before);
}

//=============================================================================================================

void TestToolPreprocHelpers::testMakeDerivationsMatchesMneC()
{
    // MNE-C interpret.c: channels in the order of their first use, repeated weights summed, empty derivations omitted
    const std::string out = mne::utf8_from_path(m_tmpDir.file_path("derivations.fif"));
    MNE_COMPARE(runTool("mne_make_derivations", {"--in", dataPath("derivations.txt"), "--out", out}), 0);
    FIFFStream stream(out);
    MNE_VERIFY(stream.open());
    const std::vector<std::shared_ptr<FIFFDirNode>> blocks = stream.dirtree()->dir_tree_find(FIFFB_MNE_DERIVATIONS);
    MNE_COMPARE(blocks.size(), std::size_t(1));
    const std::vector<std::shared_ptr<FIFFDirNode>> matrices = blocks.front()->dir_tree_find(FIFFB_MNE_NAMED_MATRIX);
    MNE_COMPARE(matrices.size(), std::size_t(1));
    const std::optional<FIFFTag> rows = matrices.front()->find_tag(stream, FIFF_MNE_ROW_NAMES);
    const std::optional<FIFFTag> cols = matrices.front()->find_tag(stream, FIFF_MNE_COL_NAMES);
    const std::optional<FIFFTag> values = matrices.front()->find_tag(stream, FIFF_MNE_DERIVATION_DATA);
    MNE_VERIFY(rows && cols && values);
    const mne::JSONObject oracle = m_oracle["derivations"].to_object();
    MNE_COMPARE(FIFFStream::split_name_list(rows->to_string()), oracleStrings(oracle["names"]));
    MNE_COMPARE(FIFFStream::split_name_list(cols->to_string()), oracleStrings(oracle["channels"]));
    MNE_COMPARE(nodeInt(stream, matrices.front(), FIFF_MNE_NROW), static_cast<int>(oracleStrings(oracle["names"]).size()));
    MNE_COMPARE(nodeInt(stream, matrices.front(), FIFF_MNE_NCOL), static_cast<int>(oracleStrings(oracle["channels"]).size()));
    const std::unique_ptr<FIFFSparseMatrix> matrix = FIFFSparseMatrix::fiff_get_float_sparse_matrix(*values);
    MNE_VERIFY(matrix);
    const MatrixXd dense = matrix->eigen().cast<double>().toDense();
    MNE_VERIFY((dense - oracleMatrix(oracle["data"])).cwiseAbs().maxCoeff() < 1e-6);

    MNE_COMPARE(runTool("mne_make_derivations", {"--out", out}), 1);
    MNE_COMPARE(runTool("mne_make_derivations", {"--in", dataPath("derivations.txt")}), 1);
    MNE_COMPARE(runTool("mne_make_derivations", {"--in", mne::utf8_from_path(m_tmpDir.file_path("missing.txt")), "--out", out}), 1);
    MNE_COMPARE(runTool("mne_make_derivations", {"--in", dataPath("derivations.txt"), "--out", mne::utf8_from_path(m_tmpDir.file_path("no/such/dir.fif"))}), 1);
}

//=============================================================================================================

void TestToolPreprocHelpers::testCreateCompDataMatchesMneC()
{
    // MNE-C read_ascii_data.c: comments skipped, the weights stored with the opposite sign and marked calibrated
    const std::string out = mne::utf8_from_path(m_tmpDir.file_path("comp.fif"));
    MNE_COMPARE(runTool("mne_create_comp_data", {"--in", dataPath("comp_matrix.txt"), "--kind", "101", "--out", out}), 0);
    FIFFStream stream(out);
    MNE_VERIFY(stream.open());
    const std::vector<std::shared_ptr<FIFFDirNode>> nodes = stream.dirtree()->dir_tree_find(FIFFB_MNE_CTF_COMP_DATA);
    MNE_COMPARE(nodes.size(), std::size_t(1));
    MNE_COMPARE(nodeInt(stream, nodes.front(), FIFF_MNE_CTF_COMP_KIND), 101);
    MNE_COMPARE(nodeInt(stream, nodes.front(), FIFF_MNE_CTF_COMP_CALIBRATED), 1);
    NamedMatrix matrix;
    MNE_VERIFY(stream.read_named_matrix(nodes.front(), FIFF_MNE_CTF_COMP_DATA, matrix));
    const mne::JSONObject oracle = m_oracle["comp_matrix"].to_object();
    MNE_COMPARE(matrix.row_names, oracleStrings(oracle["rows"]));
    MNE_COMPARE(matrix.col_names, oracleStrings(oracle["cols"]));
    MNE_VERIFY((matrix.data - oracleMatrix(oracle["data"])).cwiseAbs().maxCoeff() < 1e-6);
}

//=============================================================================================================

void TestToolPreprocHelpers::testCreateCompDataErrors()
{
    const std::string in = dataPath("comp_matrix.txt");
    const std::string out = mne::utf8_from_path(m_tmpDir.file_path("comp_error.fif"));
    MNE_COMPARE(runTool("mne_create_comp_data", {"--kind", "101", "--out", out}), 1);
    MNE_COMPARE(runTool("mne_create_comp_data", {"--in", in, "--out", out}), 1);
    MNE_COMPARE(runTool("mne_create_comp_data", {"--in", in, "--kind", "101"}), 1);
    std::string output;
    MNE_COMPARE(runTool("mne_create_comp_data", {"--in", in, "--kind", "0", "--out", out}, &output), 1);
    MNE_VERIFY(output.contains("positive number"));
    MNE_COMPARE(runTool("mne_create_comp_data", {"--in", mne::utf8_from_path(m_tmpDir.file_path("missing.txt")), "--kind", "101", "--out", out}), 1);
    MNE_COMPARE(runTool("mne_create_comp_data", {"--in", in, "--kind", "101", "--out", mne::utf8_from_path(m_tmpDir.file_path("no/such/dir.fif"))}), 1);

    const std::string bad = mne::utf8_from_path(m_tmpDir.file_path("bad_matrix.txt"));
    MNE_VERIFY(writeText(bad, "0 3\nA B C\n"));
    MNE_COMPARE(runTool("mne_create_comp_data", {"--in", bad, "--kind", "101", "--out", out}, &output), 1);
    MNE_VERIFY(output.contains("Invalid dimensions"));
    MNE_VERIFY(writeText(bad, "2 3\nA B C\nR1 1 2 3\n"));
    MNE_COMPARE(runTool("mne_create_comp_data", {"--in", bad, "--kind", "101", "--out", out}, &output), 1);
    MNE_VERIFY(output.contains("Unexpected end"));
    MNE_VERIFY(writeText(bad, "2 3\nA B C\nR1 1 2 3\nR2 1\n"));
    MNE_COMPARE(runTool("mne_create_comp_data", {"--in", bad, "--kind", "101", "--out", out}, &output), 1);
    MNE_VERIFY(output.contains("instead of 3"));
    for (const auto& coefficient : StringList{"nan", "inf", "invalid"}) {
        MNE_VERIFY(writeText(bad, "1 1\nA\nR1 " + coefficient + "\n"));
        MNE_COMPARE(runTool("mne_create_comp_data", {"--in", bad, "--kind", "101", "--out", out}, &output), 1);
        MNE_VERIFY(output.contains("Invalid compensation coefficient"));
    }
}

//=============================================================================================================

void TestToolPreprocHelpers::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestToolPreprocHelpers, MNE_TEST(testReadSensorPositionsBasic), MNE_TEST(testReadSensorPositionsComments), MNE_TEST(testReadSensorPositionsMmToMeters), MNE_TEST(testProcrustesIdentity), MNE_TEST(testProcrustesTranslation), MNE_TEST(testProcrustesRotation), MNE_TEST(testProcrustesOrthogonal), MNE_TEST(testReadRefDataBasic), MNE_TEST(testReadRefDataDimensions), MNE_TEST(testReadRefDataComments), MNE_TEST(testExplainKindMEG), MNE_TEST(testExplainKindEEG), MNE_TEST(testExplainKindEOG), MNE_TEST(testExplainKindEMG), MNE_TEST(testExplainKindECG), MNE_TEST(testExplainKindMISC), MNE_TEST(testExplainKindSTIM), MNE_TEST(testExplainKindUnknown), MNE_TEST(testReadAliasesBasic), MNE_TEST(testReadAliasesReverse), MNE_TEST(testReadAliasesWithKind), MNE_TEST(testReadAliasesTruncation), MNE_TEST(testReadAliasesComments), MNE_TEST(testReadBadChannelListBasic), MNE_TEST(testReadBadChannelListComments), MNE_TEST(testReadBadChannelListEmpty), MNE_TEST(testReadAsciiMatrixBasic), MNE_TEST(testReadAsciiMatrixNames), MNE_TEST(testReadAsciiMatrixValues), MNE_TEST(testProcessRawAveragesCovAndEvents), MNE_TEST(testProcessRawEventFilesAndDecimation), MNE_TEST(testProcessRawProjections), MNE_TEST(testProcessRawOptionsAndErrors), MNE_TEST(testProcessRawCompensation), MNE_TEST(testCompensateDataMatchesMnePython), MNE_TEST(testCompensateDataErrors), MNE_TEST(testInsert4DCompInvalidReference), MNE_TEST(testMarkAndClearBadChannels), MNE_TEST(testMarkBadChannelsJson), MNE_TEST(testRenameChannelsReversedAndInvalidAliases), MNE_TEST(testTriggerPlacement), MNE_TEST(testCoilKinds), MNE_TEST(testCovarianceProjectors), MNE_TEST(testChangeBaselinesMatchesApplyBaseline), MNE_TEST(testDacqAnnotatorStimChannelMatchesFindEvents), MNE_TEST(testDacqAnnotatorEditsEvents), MNE_TEST(testDacqAnnotatorErrors), MNE_TEST(testFixStim14KeepsLowBits), MNE_TEST(testFixStim14Errors), MNE_TEST(testToggleSkipsMatchesMnePython), MNE_TEST(testAddToMeasInfoInsertsIntoMeasInfo), MNE_TEST(testAddToMeasInfoErrors), MNE_TEST(testMakeDerivationsMatchesMneC), MNE_TEST(testCreateCompDataMatchesMneC), MNE_TEST(testCreateCompDataErrors))
