//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_check_eeg_locations.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December, 2026
 * @brief    Runs mne_check_eeg_locations with --json on the sample montage and on copies of it with an undefined,
 *           a duplicate and misplaced electrodes, and checks the results and the error objects.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/process.h>
#include <mne/base/json.h>
#include <mne/core/constants.h>
#include <mne/core/raw.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <string>
#include <cmath>
#include <filesystem>
#include <chrono>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestToolCheckEegLocations
{
private:
    struct Run
    {
        int exitCode = -1;
        std::string out;
        std::string err;
    };

    std::string m_toolPath;
    std::string m_rawPath;
    mne::TemporaryDirectory m_dir;

    Run run(const mne::StringList& args) const
    {
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(60000);
        const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_toolPath), args, options);
        Run result;
        if (!proc.started || proc.timed_out || proc.crashed) {
            return result;
        }
        result.exitCode = proc.exit_code;
        result.out = proc.std_out;
        result.err = proc.std_err;
        return result;
    }

    /** @return The JSON object that makes up all of @p text, or an empty object. */
    static mne::JSONObject object(std::string_view text)
    {
        mne::JSONParseError error;
        const mne::JSONDocument doc = mne::JSONDocument::from_json(std::string(mne::trimmed(text)), &error);
        return error.error == mne::JSONParseError::NoError && doc.is_object() ? doc.object() : mne::JSONObject();
    }

    /** @return The error object on the last line of @p err, or an empty object. */
    static mne::JSONObject errorObject(std::string_view err)
    {
        const mne::StringList lines = mne::split(mne::trimmed(err), '\n');
        return lines.empty() ? mne::JSONObject() : object(lines.back());
    }

    /** Writes the first 100 samples of the channels @p picks of @p raw to @p name in the temporary directory. */
    std::string write(const Raw& raw, const std::vector<int>& picks, const std::string& name) const
    {
        const std::string path = mne::utf8_from_path(m_dir.file_path(name));
        const Eigen::RowVectorXi sel = Eigen::Map<const Eigen::RowVectorXi>(picks.data(), static_cast<Eigen::Index>(picks.size()));
        if (!write_raw_fif(path, raw, sel, 1, raw.first_samp, raw.first_samp + 99)) {
            return {};
        }
        return path;
    }

public:
    void initTestCase();
    void testValidMontage();
    void testProblems();
    void testNoEegChannels();
    void testUsageError();
    void testMissingFile();
    void testUnreadableFile();
    void testNoMeasurement();
};

//=============================================================================================================

void TestToolCheckEegLocations::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    const std::string binDir = mne::utf8_from_path(mne::executable_dir());
    m_toolPath = binDir + "/../bin/mne_check_eeg_locations";
#ifdef _WIN32
    m_toolPath += ".exe";
#endif
    if (!std::filesystem::exists(mne::path_from_utf8(m_toolPath))) {
        MNE_SKIP("mne_check_eeg_locations binary not found - build the tools first");
    }
    m_rawPath = binDir + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
}

//=============================================================================================================

void TestToolCheckEegLocations::testValidMontage()
{
    if (!std::filesystem::exists(mne::path_from_utf8(m_rawPath))) {
        MNE_SKIP("sample_audvis_trunc_raw.fif not available");
    }
    const Run result = run({"--meas", m_rawPath, "--json"});
    MNE_COMPARE(result.exitCode, 0);
    const mne::JSONObject json = object(result.out);
    MNE_VERIFY2(!json.empty(), result.out.c_str());
    MNE_COMPARE(json["file"].to_std_string(), m_rawPath);
    MNE_COMPARE(json["eeg_channels"].to_int(), 60);
    MNE_COMPARE(json["valid"].to_bool(), true);
    MNE_VERIFY(json["problems"].is_array());
    MNE_VERIFY(json["problems"].to_array().empty());
}

//=============================================================================================================

void TestToolCheckEegLocations::testProblems()
{
    if (!std::filesystem::exists(mne::path_from_utf8(m_rawPath))) {
        MNE_SKIP("sample_audvis_trunc_raw.fif not available");
    }
    auto read = read_raw_fif(m_rawPath);
    MNE_VERIFY(read.has_value());
    Raw& raw = *read;

    std::vector<int> eeg;
    for (int k = 0; k < raw.info.nchan; ++k) {
        if (raw.info.chs[k].kind == FIFFV_EEG_CH) {
            eeg.push_back(k);
        }
    }
    MNE_COMPARE(eeg.size(), std::size_t(60));
    const auto name = [&raw](int k) {
        return raw.info.chs[k].ch_name;
    };
    // One electrode without a location, one on top of another, one 200 mm and one 30 mm from the origin
    raw.info.chs[eeg[2]].chpos.r0.setZero();
    raw.info.chs[eeg[10]].chpos.r0 = raw.info.chs[eeg[5]].chpos.r0;
    raw.info.chs[eeg[20]].chpos.r0 = Eigen::Vector3f(0.0f, 0.0f, 0.2f);
    raw.info.chs[eeg[30]].chpos.r0 = Eigen::Vector3f(0.0f, 0.03f, 0.0f);
    const std::string path = write(raw, eeg, "problems_raw.fif");
    MNE_VERIFY(!path.empty());

    const Run result = run({"--meas", path, "--json"});
    MNE_COMPARE(result.exitCode, 1);
    const mne::JSONObject json = object(result.out);
    MNE_VERIFY2(!json.empty(), result.out.c_str());
    MNE_COMPARE(json["file"].to_std_string(), path);
    MNE_COMPARE(json["eeg_channels"].to_int(), 60);
    MNE_COMPARE(json["valid"].to_bool(), false);

    // The checks run in this order: undefined, duplicates, distance from the origin
    const mne::JSONArray problems = json["problems"].to_array();
    MNE_COMPARE(problems.size(), 4);
    const mne::JSONObject undefined = problems[0].to_object();
    MNE_COMPARE(undefined["problem"].to_std_string(), std::string("undefined"));
    MNE_COMPARE(undefined["channel"].to_std_string(), name(eeg[2]));
    const mne::JSONObject duplicate = problems[1].to_object();
    MNE_COMPARE(duplicate["problem"].to_std_string(), std::string("duplicate"));
    MNE_COMPARE(duplicate["channel"].to_std_string(), name(eeg[5]));
    MNE_COMPARE(duplicate["other"].to_std_string(), name(eeg[10]));
    MNE_COMPARE(duplicate["distance_mm"].to_double(), 0.0);
    const mne::JSONObject tooFar = problems[2].to_object();
    MNE_COMPARE(tooFar["problem"].to_std_string(), std::string("distance"));
    MNE_COMPARE(tooFar["channel"].to_std_string(), name(eeg[20]));
    MNE_VERIFY(std::abs(tooFar["distance_mm"].to_double() - 200.0) < 1e-4);
    const mne::JSONObject tooNear = problems[3].to_object();
    MNE_COMPARE(tooNear["problem"].to_std_string(), std::string("distance"));
    MNE_COMPARE(tooNear["channel"].to_std_string(), name(eeg[30]));
    MNE_VERIFY(std::abs(tooNear["distance_mm"].to_double() - 30.0) < 1e-4);

    // Without --json the same file fails as well
    MNE_COMPARE(run({"--meas", path}).exitCode, 1);
}

//=============================================================================================================

void TestToolCheckEegLocations::testNoEegChannels()
{
    if (!std::filesystem::exists(mne::path_from_utf8(m_rawPath))) {
        MNE_SKIP("sample_audvis_trunc_raw.fif not available");
    }
    auto read = read_raw_fif(m_rawPath);
    MNE_VERIFY(read.has_value());
    std::vector<int> other;
    for (int k = 0; k < read->info.nchan && other.size() < 5; ++k) {
        if (read->info.chs[k].kind != FIFFV_EEG_CH) {
            other.push_back(k);
        }
    }
    const std::string path = write(*read, other, "no_eeg_raw.fif");
    MNE_VERIFY(!path.empty());

    const Run result = run({"--meas", path, "--json"});
    MNE_COMPARE(result.exitCode, 0);
    const mne::JSONObject json = object(result.out);
    MNE_VERIFY2(!json.empty(), result.out.c_str());
    MNE_COMPARE(json["eeg_channels"].to_int(), 0);
    MNE_COMPARE(json["valid"].to_bool(), true);
    MNE_VERIFY(json["problems"].to_array().empty());
}

//=============================================================================================================

void TestToolCheckEegLocations::testUsageError()
{
    const Run result = run({"--json"});
    MNE_COMPARE(result.exitCode, 1);
    MNE_VERIFY(result.out.empty());
    const mne::JSONObject error = errorObject(result.err);
    MNE_VERIFY2(!error.empty(), result.err.c_str());
    MNE_COMPARE(error["type"].to_std_string(), std::string("error"));
    MNE_COMPARE(error["code"].to_std_string(), std::string("usage"));
    MNE_COMPARE(error["exit_code"].to_int(), 1);
    MNE_VERIFY(error["message"].to_std_string().contains("--meas"));
    MNE_VERIFY(!error["hint"].to_std_string().empty());
}

//=============================================================================================================

void TestToolCheckEegLocations::testMissingFile()
{
    const Run result = run({"--meas", mne::utf8_from_path(m_dir.file_path("missing_raw.fif")), "--json"});
    MNE_COMPARE(result.exitCode, 1);
    MNE_VERIFY(result.out.empty());
    const mne::JSONObject error = errorObject(result.err);
    MNE_VERIFY2(!error.empty(), result.err.c_str());
    MNE_COMPARE(error["type"].to_std_string(), std::string("error"));
    MNE_COMPARE(error["code"].to_std_string(), std::string("io"));
    MNE_COMPARE(error["exit_code"].to_int(), 1);
    MNE_VERIFY(error["message"].to_std_string().contains("missing_raw.fif"));
}

//=============================================================================================================

void TestToolCheckEegLocations::testUnreadableFile()
{
    const std::string path = mne::utf8_from_path(m_dir.file_path("text_raw.fif"));
    {
        MNE_VERIFY(mne::test::write_file(path, "not a FIFF file\n"));
    }
    const Run result = run({"--meas", path, "--json"});
    MNE_COMPARE(result.exitCode, 1);
    MNE_VERIFY(result.out.empty());
    const mne::JSONObject error = errorObject(result.err);
    MNE_VERIFY2(!error.empty(), result.err.c_str());
    MNE_COMPARE(error["type"].to_std_string(), std::string("error"));
    MNE_COMPARE(error["code"].to_std_string(), std::string("io"));
    MNE_COMPARE(error["exit_code"].to_int(), 1);
    MNE_VERIFY(error["message"].to_std_string().contains("text_raw.fif"));
}

//=============================================================================================================

void TestToolCheckEegLocations::testNoMeasurement()
{
    // A FIFF file with a transform but no measurement
    const std::string path = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/all-trans.fif";
    if (!std::filesystem::exists(mne::path_from_utf8(path))) {
        MNE_SKIP("all-trans.fif not available");
    }
    const Run result = run({"--meas", path, "--json"});
    MNE_COMPARE(result.exitCode, 1);
    MNE_VERIFY(result.out.empty());
    const mne::JSONObject error = errorObject(result.err);
    MNE_VERIFY2(!error.empty(), result.err.c_str());
    MNE_COMPARE(error["type"].to_std_string(), std::string("error"));
    MNE_COMPARE(error["code"].to_std_string(), std::string("not_found"));
    MNE_VERIFY(error["message"].to_std_string().contains("all-trans.fif"));
}

//=============================================================================================================

MNE_TEST_MAIN(TestToolCheckEegLocations, MNE_TEST(testValidMontage), MNE_TEST(testProblems), MNE_TEST(testNoEegChannels), MNE_TEST(testUsageError), MNE_TEST(testMissingFile), MNE_TEST(testUnreadableFile), MNE_TEST(testNoMeasurement))
