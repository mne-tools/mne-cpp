//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_compute_raw_inverse.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February 2026
 * @brief    Integration test for the mne_compute_raw_inverse application.
 *           Runs the application executable and verifies its STC output
 *           against mne-python reference data.
 *
 *           Coverage: When built with -DWITH_CODE_COV=ON the application
 *           binary is instrumented by gcov. Running it via QProcess from
 *           this test generates .gcda profiling data that is picked up by
 *           the coverage toolchain, giving line-level coverage for the
 *           application's main.cpp.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/inv/source_estimate.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/process.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <string>
#include <algorithm>
#include <filesystem>
#include <utility>
#include <cstdlib>
#include <chrono>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
/**
 * DECLARE CLASS TestMneComputeRawInverse
 *
 * @brief Integration test that exercises the mne_compute_raw_inverse CLI
 *        application by running it as a subprocess with various flag
 *        combinations. Each test writes STC output to a temporary directory
 *        and verifies the result.
 *
 * Test methods:
 *  1. testDSPM          – full source space dSPM (the standard use case)
 *  2. testSLORETA        – full source space sLORETA
 *  3. testMNE            – full source space MNE
 *  4. testWithBaseline   – dSPM with explicit baseline correction
 *  5. testHelp           – --help flag returns exit code 0
 *  6. testMissingArgs    – missing --in/--inv returns non-zero exit code
 *  7. testMatchesMnePython – compare dSPM output against mne-python STCs
 */
class TestMneComputeRawInverse
{
public:
    TestMneComputeRawInverse();

public:
    void initTestCase();
    void testDSPM();
    void testSLORETA();
    void testMNE();
    void testWithBaseline();
    void testHelp();
    void testMissingArgs();
    void testMatchesMnePython();
    void cleanupTestCase();

private:
    /** Locate MNE sample data directory. */
    std::string findDataPath();
    /** Locate the mne_compute_raw_inverse executable. */
    std::string findExecutable();
    /** Locate python with mne installed. */
    std::string findPython();
    /** Locate the generate_reference_stc.py helper. */
    std::string findGenerateScript();

    /** Run the application with the given arguments. Returns exit code. */
    int runApp(const mne::StringList& args, std::string& stdoutStr, int timeoutMs = 300000);

    /** Read an STC file and return a SourceEstimate. */
    static bool readStc(const std::string& path, SourceEstimate& stc);

    /**
     * Discover the LH/RH STC file pair produced by an application run.
     *
     * The application names output files as
     *   <outBase>-<sanitized_comment>-lh.stc
     *   <outBase>-<sanitized_comment>-rh.stc
     * where <sanitized_comment> depends on the evoked set's comment field.
     *
     * This helper scans the directory for files matching <prefix>*-lh.stc
     * and <prefix>*-rh.stc and returns the first match.  Because each test
     * writes to its own QTemporaryDir with --set 0, there will be exactly
     * one pair.
     *
     * @param[in]  outBase  The --out value passed to the app (dir + prefix).
     * @param[out] lhPath   Receives the discovered LH path.
     * @param[out] rhPath   Receives the discovered RH path.
     * @return true if both files were found.
     */
    static bool findStcPair(const std::string& outBase, std::string& lhPath, std::string& rhPath);

    std::string m_sDataPath;   /**< Path to MNE-sample-data. */
    std::string m_sEvokedFile; /**< sample_audvis-ave.fif */
    std::string m_sInvFile;    /**< Inverse operator file. */
    std::string m_sExecutable; /**< Path to mne_compute_raw_inverse binary. */
    bool m_bDataAvailable;     /**< Whether sample data was found. */
    bool m_bExeAvailable;      /**< Whether the executable was found. */
};

//=============================================================================================================

TestMneComputeRawInverse::TestMneComputeRawInverse()
: m_bDataAvailable(false)
, m_bExeAvailable(false)
{
}

//=============================================================================================================

std::string TestMneComputeRawInverse::findDataPath()
{
    mne::StringList candidates;

    // 1. mne-cpp-test-data (CI / submodule)
    candidates.push_back(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data");

    // 2. MNE sample data (standard mne-python location)
    candidates.push_back(mne::test::home_path() + "/mne_data/MNE-sample-data");

    // 3. Local resources
    candidates.push_back(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/MNE-sample-data");

    // 4. Environment variable
    const char* envValue = std::getenv("MNE_DATA");
    std::string envPath = envValue != nullptr ? envValue : "";
    if (!envPath.empty()) {
        candidates.insert(candidates.begin(), envPath + "/MNE-sample-data");
        candidates.insert(candidates.begin(), envPath);
    }

    for (const std::string& path : candidates) {
        std::string evokedFile = path + "/MEG/sample/sample_audvis-ave.fif";
        std::string invFile = path + "/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
        if (std::filesystem::exists(mne::path_from_utf8(evokedFile)) && std::filesystem::exists(mne::path_from_utf8(invFile))) {
            return path;
        }
    }
    return std::string();
}

//=============================================================================================================

std::string TestMneComputeRawInverse::findExecutable()
{
    mne::StringList candidates;
    std::string appDir = mne::utf8_from_path(mne::executable_dir());

    // The test binary is in out/<config>/tests/, the app in out/<config>/apps/
#ifdef _WIN32
    std::string exeName = "mne_compute_raw_inverse.exe";
#else
    std::string exeName = "mne_compute_raw_inverse";
#endif

    // Relative to test binary
    candidates.push_back(appDir + "/../apps/" + exeName);
    candidates.push_back(appDir + "/../bin/" + exeName);
    candidates.push_back(appDir + "/" + exeName); // Windows: tests and apps share same dir

    // Absolute fallbacks
    candidates.push_back(appDir + "/../../Release/apps/" + exeName);
    candidates.push_back(mne::test::home_path() + "/Programming/mne-cpp/out/Release/apps/" + exeName);

    for (const std::string& path : candidates) {
        if (std::filesystem::exists(mne::path_from_utf8(path))) {
            return mne::utf8_from_path(std::filesystem::absolute(mne::path_from_utf8(path)));
        }
    }
    return std::string();
}

//=============================================================================================================

std::string TestMneComputeRawInverse::findPython()
{
    mne::StringList candidates;
    candidates.push_back("python3");
    candidates.push_back("python");
    candidates.push_back("python3.14");
    candidates.push_back("python3.13");
    candidates.push_back("python3.12");
    candidates.push_back("python3.11");
    candidates.push_back("python3.10");

    for (const std::string& py : candidates) {
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(10000);
        const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(py), mne::StringList{"-c", "import mne; print(mne.__version__)"}, options);
        if (proc.ok()) {
            return py;
        }
    }
    return std::string();
}

//=============================================================================================================

std::string TestMneComputeRawInverse::findGenerateScript()
{
    mne::StringList candidates;
    std::string appDir = mne::utf8_from_path(mne::executable_dir());

    // Relative to test executable (several levels up into source tree)
    candidates.push_back(appDir + "/../../../src/tests/test_compute_raw_inverse/generate_reference_stc.py");
    candidates.push_back(appDir + "/../../../../src/tests/test_compute_raw_inverse/generate_reference_stc.py");

    // Relative to this source file at compile time
    std::string thisFile(__FILE__);
    const std::string_view name = "test_mne_compute_raw_inverse/test_mne_compute_raw_inverse.cpp";
    if (const std::size_t at = thisFile.find(name); at != std::string::npos) {
        thisFile.replace(at, name.size(), "test_compute_raw_inverse/generate_reference_stc.py");
    }
    candidates.push_back(thisFile);

    // Absolute fallback
    candidates.push_back(mne::test::home_path() + "/Programming/mne-cpp/src/tests/test_compute_raw_inverse/generate_reference_stc.py");

    for (const std::string& path : candidates) {
        if (std::filesystem::exists(mne::path_from_utf8(path))) {
            return mne::utf8_from_path(std::filesystem::absolute(mne::path_from_utf8(path)));
        }
    }
    return std::string();
}

//=============================================================================================================

int TestMneComputeRawInverse::runApp(const mne::StringList& args, std::string& stdoutStr, int timeoutMs)
{
    // The environment is the test's, so gcov .gcda files are written properly
    mne::ProcessOptions options;
    options.timeout = std::chrono::milliseconds(timeoutMs);
    const mne::ProcessResult proc = mne::test::run_process_merged(mne::path_from_utf8(m_sExecutable), args, options);
    stdoutStr = proc.std_out;

    if (proc.timed_out) {
        printf("  WARNING: Process timed out after %d ms\n", timeoutMs);
        return -1;
    }
    return proc.exit_code;
}

//=============================================================================================================

bool TestMneComputeRawInverse::readStc(const std::string& path, SourceEstimate& stc)
{
    auto read = SourceEstimate::read(path);
    if (read) {
        stc = std::move(*read);
    }
    return read.has_value();
}

//=============================================================================================================

void TestMneComputeRawInverse::initTestCase()
{
    printf(">>>>>>>>>>>>>>>>>>>>>>>>> mne_compute_raw_inverse Integration Test Init >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    m_sDataPath = findDataPath();
    if (m_sDataPath.empty()) {
        MNE_SKIP("MNE sample data not found. Set MNE_DATA or download sample data.");
        return;
    }

    m_sEvokedFile = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
    m_sInvFile = m_sDataPath + "/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif";
    m_bDataAvailable = true;

    m_sExecutable = findExecutable();
    if (m_sExecutable.empty()) {
        MNE_SKIP("mne_compute_raw_inverse executable not found. Build the application first.");
        return;
    }
    m_bExeAvailable = true;

    printf("  Data path  : %s\n", m_sDataPath.c_str());
    printf("  Executable : %s\n", m_sExecutable.c_str());
}

//=============================================================================================================

bool TestMneComputeRawInverse::findStcPair(const std::string& outBase, std::string& lhPath, std::string& rhPath)
{
    const std::filesystem::path base = std::filesystem::absolute(mne::path_from_utf8(outBase));
    std::string dir = mne::utf8_from_path(base.parent_path());
    std::string prefix = mne::utf8_from_path(base.filename()); // e.g. "dspm_out"

    // The files "<prefix>*-lh.stc" and "<prefix>*-rh.stc", sorted by name as QDir::entryList() sorts them
    mne::StringList lhFiles;
    mne::StringList rhFiles;
    std::error_code error;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(mne::path_from_utf8(dir), error)) {
        const std::string name = mne::utf8_from_path(entry.path().filename());
        if (!entry.is_regular_file() || !name.starts_with(prefix))
            continue;
        if (name.ends_with("-lh.stc"))
            lhFiles.push_back(name);
        else if (name.ends_with("-rh.stc"))
            rhFiles.push_back(name);
    }
    std::ranges::sort(lhFiles);
    std::ranges::sort(rhFiles);

    if (lhFiles.empty() || rhFiles.empty())
        return false;

    lhPath = dir + "/" + lhFiles.front();
    rhPath = dir + "/" + rhFiles.front();
    return true;
}

//=============================================================================================================

void TestMneComputeRawInverse::testDSPM()
{
    if (!m_bDataAvailable || !m_bExeAvailable)
        MNE_SKIP("Prerequisites missing");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test dSPM (application) >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY2(tmpDir.is_valid(), "Failed to create temp dir");

    std::string outBase = mne::utf8_from_path(tmpDir.file_path("dspm_out"));
    mne::StringList args;
    args.push_back("--in");
    args.push_back(m_sEvokedFile);
    args.push_back("--inv");
    args.push_back(m_sInvFile);
    args.push_back("--snr");
    args.push_back("3");
    args.push_back("--spm");
    args.push_back("--set");
    args.push_back("0");
    args.push_back("--out");
    args.push_back(outBase);

    std::string output;
    int exitCode = runApp(args, output);

    printf("  Exit code: %d\n", exitCode);
    MNE_COMPARE(exitCode, 0);

    // Discover output files (the comment tag depends on the evoked data)
    std::string lhPath, rhPath;
    MNE_VERIFY2(findStcPair(outBase, lhPath, rhPath),
                ("STC pair not found for prefix: " + outBase));

    // Read and validate
    SourceEstimate stcLh, stcRh;
    MNE_VERIFY2(readStc(lhPath, stcLh), "Failed to read LH STC");
    MNE_VERIFY2(readStc(rhPath, stcRh), "Failed to read RH STC");

    printf("  LH: %d sources, %d times\n", (int)stcLh.data.rows(), (int)stcLh.data.cols());
    printf("  RH: %d sources, %d times\n", (int)stcRh.data.rows(), (int)stcRh.data.cols());

    // Expected sizes for oct-6 MEG+EEG inverse
    MNE_COMPARE((int)stcLh.data.rows(), 3732);
    MNE_COMPARE((int)stcRh.data.rows(), 3766);
    MNE_VERIFY2(stcLh.data.cols() > 400, "Too few time points (LH)");
    MNE_VERIFY2(stcRh.data.cols() > 400, "Too few time points (RH)");

    // dSPM values should be non-negative and finite
    MNE_VERIFY2(stcLh.data.allFinite(), "LH contains NaN/Inf");
    MNE_VERIFY2(stcRh.data.allFinite(), "RH contains NaN/Inf");
    MNE_VERIFY2(stcLh.data.minCoeff() >= 0.0, "LH has negative dSPM values");
    MNE_VERIFY2(stcRh.data.minCoeff() >= 0.0, "RH has negative dSPM values");

    // Peak should be reasonable
    double maxLh = stcLh.data.maxCoeff();
    double maxRh = stcRh.data.maxCoeff();
    printf("  LH max: %.4f, RH max: %.4f\n", maxLh, maxRh);
    MNE_VERIFY2(maxLh > 1.0 && maxLh < 1000.0, "LH peak out of range");
    MNE_VERIFY2(maxRh > 1.0 && maxRh < 1000.0, "RH peak out of range");

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test dSPM Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestMneComputeRawInverse::testSLORETA()
{
    if (!m_bDataAvailable || !m_bExeAvailable)
        MNE_SKIP("Prerequisites missing");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test sLORETA (application) >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY2(tmpDir.is_valid(), "Failed to create temp dir");

    std::string outBase = mne::utf8_from_path(tmpDir.file_path("sloreta_out"));
    mne::StringList args;
    args.push_back("--in");
    args.push_back(m_sEvokedFile);
    args.push_back("--inv");
    args.push_back(m_sInvFile);
    args.push_back("--snr");
    args.push_back("3");
    args.push_back("--sloreta");
    args.push_back("--set");
    args.push_back("0");
    args.push_back("--out");
    args.push_back(outBase);

    std::string output;
    int exitCode = runApp(args, output);

    printf("  Exit code: %d\n", exitCode);
    MNE_COMPARE(exitCode, 0);

    // Discover and verify output files
    std::string lhPath, rhPath;
    MNE_VERIFY2(findStcPair(outBase, lhPath, rhPath),
                ("STC pair not found for prefix: " + outBase));

    SourceEstimate stcLh, stcRh;
    MNE_VERIFY2(readStc(lhPath, stcLh), "Failed to read LH STC");
    MNE_VERIFY2(readStc(rhPath, stcRh), "Failed to read RH STC");

    printf("  LH: %d sources, %d times\n", (int)stcLh.data.rows(), (int)stcLh.data.cols());
    printf("  RH: %d sources, %d times\n", (int)stcRh.data.rows(), (int)stcRh.data.cols());

    MNE_COMPARE((int)stcLh.data.rows(), 3732);
    MNE_COMPARE((int)stcRh.data.rows(), 3766);
    MNE_VERIFY2(stcLh.data.allFinite(), "LH contains NaN/Inf");
    MNE_VERIFY2(stcRh.data.allFinite(), "RH contains NaN/Inf");
    MNE_VERIFY2(stcLh.data.minCoeff() >= 0.0, "LH has negative sLORETA values");

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test sLORETA Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestMneComputeRawInverse::testMNE()
{
    if (!m_bDataAvailable || !m_bExeAvailable)
        MNE_SKIP("Prerequisites missing");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test MNE (application) >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY2(tmpDir.is_valid(), "Failed to create temp dir");

    std::string outBase = mne::utf8_from_path(tmpDir.file_path("mne_out"));
    mne::StringList args;
    args.push_back("--in");
    args.push_back(m_sEvokedFile);
    args.push_back("--inv");
    args.push_back(m_sInvFile);
    args.push_back("--snr");
    args.push_back("3");
    args.push_back("--set");
    args.push_back("0");
    args.push_back("--out");
    args.push_back(outBase);

    // Neither --spm nor --sloreta → MNE method
    std::string output;
    int exitCode = runApp(args, output);

    printf("  Exit code: %d\n", exitCode);
    MNE_COMPARE(exitCode, 0);

    std::string lhPath, rhPath;
    MNE_VERIFY2(findStcPair(outBase, lhPath, rhPath),
                ("STC pair not found for prefix: " + outBase));

    SourceEstimate stcLh, stcRh;
    MNE_VERIFY2(readStc(lhPath, stcLh), "Failed to read LH STC");
    MNE_VERIFY2(readStc(rhPath, stcRh), "Failed to read RH STC");

    printf("  LH: %d sources, %d times\n", (int)stcLh.data.rows(), (int)stcLh.data.cols());
    printf("  RH: %d sources, %d times\n", (int)stcRh.data.rows(), (int)stcRh.data.cols());

    MNE_COMPARE((int)stcLh.data.rows(), 3732);
    MNE_COMPARE((int)stcRh.data.rows(), 3766);
    MNE_VERIFY2(stcLh.data.allFinite(), "LH contains NaN/Inf");
    MNE_VERIFY2(stcRh.data.allFinite(), "RH contains NaN/Inf");

    // MNE values can be negative (current estimate, not noise-normalized)
    double maxVal = std::max(stcLh.data.maxCoeff(), stcRh.data.maxCoeff());
    printf("  Combined max: %.6e\n", maxVal);
    MNE_VERIFY2(maxVal > 0.0, "MNE has no positive signal");

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test MNE Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestMneComputeRawInverse::testWithBaseline()
{
    if (!m_bDataAvailable || !m_bExeAvailable)
        MNE_SKIP("Prerequisites missing");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test dSPM with Baseline (application) >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY2(tmpDir.is_valid(), "Failed to create temp dir");

    // Run without baseline
    std::string outNobl = mne::utf8_from_path(tmpDir.file_path("nobl"));
    {
        mne::StringList args;
        args.push_back("--in");
        args.push_back(m_sEvokedFile);
        args.push_back("--inv");
        args.push_back(m_sInvFile);
        args.push_back("--snr");
        args.push_back("3");
        args.push_back("--spm");
        args.push_back("--set");
        args.push_back("0");
        args.push_back("--out");
        args.push_back(outNobl);
        std::string output;
        int exitCode = runApp(args, output);
        MNE_COMPARE(exitCode, 0);
    }

    // Run with baseline
    std::string outBl = mne::utf8_from_path(tmpDir.file_path("withbl"));
    {
        mne::StringList args;
        args.push_back("--in");
        args.push_back(m_sEvokedFile);
        args.push_back("--inv");
        args.push_back(m_sInvFile);
        args.push_back("--snr");
        args.push_back("3");
        args.push_back("--spm");
        args.push_back("--set");
        args.push_back("0");
        args.push_back("--bmin");
        args.push_back("-200");
        args.push_back("--bmax");
        args.push_back("0");
        args.push_back("--out");
        args.push_back(outBl);
        std::string output;
        int exitCode = runApp(args, output);
        MNE_COMPARE(exitCode, 0);
    }

    // Discover & read both LH outputs and compare
    std::string noblLh, noblRh;
    MNE_VERIFY2(findStcPair(outNobl, noblLh, noblRh),
                ("STC pair not found for: " + outNobl));
    std::string blLh, blRh;
    MNE_VERIFY2(findStcPair(outBl, blLh, blRh),
                ("STC pair not found for: " + outBl));

    SourceEstimate stcNobl, stcBl;
    MNE_VERIFY2(readStc(noblLh, stcNobl), "Failed to read no-baseline LH");
    MNE_VERIFY2(readStc(blLh, stcBl), "Failed to read baseline LH");

    MNE_COMPARE((int)stcNobl.data.rows(), (int)stcBl.data.rows());
    MNE_COMPARE((int)stcNobl.data.cols(), (int)stcBl.data.cols());

    // Baseline correction should change the values
    double diff = (stcNobl.data - stcBl.data).norm();
    double norm = stcNobl.data.norm();
    double relDiff = diff / norm;
    printf("  Relative difference (no-baseline vs baseline): %.6e\n", relDiff);
    MNE_VERIFY2(relDiff > 1e-3, "Baseline correction had no effect on dSPM output");

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test Baseline Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestMneComputeRawInverse::testHelp()
{
    if (!m_bExeAvailable)
        MNE_SKIP("Executable not found");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test --help >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    std::string output;
    int exitCode = runApp(mne::StringList{"--help"}, output);

    printf("  Exit code: %d\n", exitCode);
    MNE_COMPARE(exitCode, 0);

    // Check that help text contains expected keywords
    MNE_VERIFY2(output.contains("--in"), "Help missing --in option");
    MNE_VERIFY2(output.contains("--inv"), "Help missing --inv option");
    MNE_VERIFY2(output.contains("--snr"), "Help missing --snr option");
    MNE_VERIFY2(output.contains("--spm"), "Help missing --spm option");
    MNE_VERIFY2(output.contains("--sloreta"), "Help missing --sloreta option");
    MNE_VERIFY2(mne::to_lower(output).contains("inverse"), "Help missing 'inverse' keyword");

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test --help Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestMneComputeRawInverse::testMissingArgs()
{
    if (!m_bExeAvailable)
        MNE_SKIP("Executable not found");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test Missing Arguments >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    // No arguments at all → should fail
    {
        std::string output;
        int exitCode = runApp(mne::StringList(), output);
        printf("  No args:        exit code = %d\n", exitCode);
        MNE_VERIFY2(exitCode != 0, "Should fail with no arguments");
    }

    // Only --in, missing --inv → should fail
    {
        std::string output;
        int exitCode = runApp(mne::StringList{"--in", "dummy.fif"}, output);
        printf("  Missing --inv:  exit code = %d\n", exitCode);
        MNE_VERIFY2(exitCode != 0, "Should fail without --inv");
    }

    // Only --inv, missing --in → should fail
    {
        std::string output;
        int exitCode = runApp(mne::StringList{"--inv", "dummy.fif"}, output);
        printf("  Missing --in:   exit code = %d\n", exitCode);
        MNE_VERIFY2(exitCode != 0, "Should fail without --in");
    }

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test Missing Args Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestMneComputeRawInverse::testMatchesMnePython()
{
    if (!m_bDataAvailable || !m_bExeAvailable)
        MNE_SKIP("Prerequisites missing");

    printf(">>>>>>>>>>>>>>>>>>>>>>>>> Test Matches MNE-Python >>>>>>>>>>>>>>>>>>>>>>>>>\n");

    // --- 1. Find Python with MNE ---
    std::string python = findPython();
    if (python.empty()) {
        MNE_SKIP("Python with MNE not found. Install mne-python to run this test.");
        return;
    }

    std::string script = findGenerateScript();
    if (script.empty()) {
        MNE_SKIP("generate_reference_stc.py not found.");
        return;
    }
    printf("  Python: %s\n", python.c_str());
    printf("  Script: %s\n", script.c_str());

    // --- 2. Create temp directory ---
    mne::TemporaryDirectory tmpDir;
    MNE_VERIFY2(tmpDir.is_valid(), "Failed to create temp dir");

    std::string cppDir = mne::utf8_from_path(tmpDir.file_path("cpp"));
    std::string pyDir = mne::utf8_from_path(tmpDir.file_path("python"));
    std::filesystem::create_directories(mne::path_from_utf8(cppDir));
    std::filesystem::create_directories(mne::path_from_utf8(pyDir));

    // --- 3. Run mne_compute_raw_inverse (dSPM, SNR=3, set 0, no baseline) ---
    std::string outBase = cppDir + "/result";
    {
        mne::StringList args;
        args.push_back("--in");
        args.push_back(m_sEvokedFile);
        args.push_back("--inv");
        args.push_back(m_sInvFile);
        args.push_back("--snr");
        args.push_back("3");
        args.push_back("--spm");
        args.push_back("--set");
        args.push_back("0");
        args.push_back("--out");
        args.push_back(outBase);
        std::string output;
        int exitCode = runApp(args, output);
        MNE_COMPARE(exitCode, 0);
    }

    std::string cppLhPath, cppRhPath;
    MNE_VERIFY2(findStcPair(outBase, cppLhPath, cppRhPath),
                ("C++ STC pair not found for prefix: " + outBase));

    // --- 4. Generate mne-python reference ---
    printf("  Generating mne-python reference STCs...\n");
    {
        mne::ProcessOptions options;
        options.timeout = std::chrono::milliseconds(120000);
        const mne::ProcessResult proc = mne::test::run_process_merged(mne::path_from_utf8(python), mne::StringList{script, pyDir, m_sDataPath}, options);
        const std::string& pyOut = proc.std_out;
        for (const std::string& line : mne::split(pyOut, '\n')) {
            printf("    %s\n", line.c_str());
        }
        if (proc.timed_out || proc.exit_code != 0) {
            MNE_SKIP("mne-python reference generation failed");
            return;
        }
    }

    // --- 5. Read both sets of STCs ---
    SourceEstimate cppLh, cppRh, pyLh, pyRh;
    MNE_VERIFY2(readStc(cppLhPath, cppLh), "Failed to read C++ LH");
    MNE_VERIFY2(readStc(cppRhPath, cppRh), "Failed to read C++ RH");
    MNE_VERIFY2(readStc(pyDir + "/ref-lh.stc", pyLh), "Failed to read Python LH");
    MNE_VERIFY2(readStc(pyDir + "/ref-rh.stc", pyRh), "Failed to read Python RH");

    // --- 6. Compare LH ---
    printf("\n  === Left Hemisphere ===\n");
    printf("  C++:    %d vertices, %d times\n", (int)cppLh.data.rows(), (int)cppLh.data.cols());
    printf("  Python: %d vertices, %d times\n", (int)pyLh.data.rows(), (int)pyLh.data.cols());

    MNE_COMPARE((int)cppLh.data.rows(), (int)pyLh.data.rows());
    MNE_COMPARE((int)cppLh.data.cols(), (int)pyLh.data.cols());
    MNE_VERIFY2(cppLh.vertices == pyLh.vertices, "LH vertex indices mismatch");

    VectorXd cppFlatLh = Map<const VectorXd>(cppLh.data.data(), cppLh.data.size());
    VectorXd pyFlatLh = Map<const VectorXd>(pyLh.data.data(), pyLh.data.size());
    VectorXd centCppLh = cppFlatLh.array() - cppFlatLh.mean();
    VectorXd centPyLh = pyFlatLh.array() - pyFlatLh.mean();
    double corrLh = centCppLh.dot(centPyLh) / (centCppLh.norm() * centPyLh.norm());
    double relErrLh = (cppLh.data - pyLh.data).cwiseAbs().maxCoeff() / pyLh.data.cwiseAbs().maxCoeff();

    printf("  Correlation: %.10f\n", corrLh);
    printf("  Rel error:   %.2e\n", relErrLh);

    MNE_VERIFY2(corrLh > 0.999, std::format("LH correlation too low: {}", corrLh));
    MNE_VERIFY2(relErrLh < 0.01, std::format("LH relative error too high: {}", relErrLh));

    // --- 7. Compare RH ---
    printf("\n  === Right Hemisphere ===\n");
    printf("  C++:    %d vertices, %d times\n", (int)cppRh.data.rows(), (int)cppRh.data.cols());
    printf("  Python: %d vertices, %d times\n", (int)pyRh.data.rows(), (int)pyRh.data.cols());

    MNE_COMPARE((int)cppRh.data.rows(), (int)pyRh.data.rows());
    MNE_COMPARE((int)cppRh.data.cols(), (int)pyRh.data.cols());
    MNE_VERIFY2(cppRh.vertices == pyRh.vertices, "RH vertex indices mismatch");

    VectorXd cppFlatRh = Map<const VectorXd>(cppRh.data.data(), cppRh.data.size());
    VectorXd pyFlatRh = Map<const VectorXd>(pyRh.data.data(), pyRh.data.size());
    VectorXd centCppRh = cppFlatRh.array() - cppFlatRh.mean();
    VectorXd centPyRh = pyFlatRh.array() - pyFlatRh.mean();
    double corrRh = centCppRh.dot(centPyRh) / (centCppRh.norm() * centPyRh.norm());
    double relErrRh = (cppRh.data - pyRh.data).cwiseAbs().maxCoeff() / pyRh.data.cwiseAbs().maxCoeff();

    printf("  Correlation: %.10f\n", corrRh);
    printf("  Rel error:   %.2e\n", relErrRh);

    MNE_VERIFY2(corrRh > 0.999, std::format("RH correlation too low: {}", corrRh));
    MNE_VERIFY2(relErrRh < 0.01, std::format("RH relative error too high: {}", relErrRh));

    printf("\n  === Summary ===\n");
    printf("  LH: corr=%.10f, relErr=%.2e\n", corrLh, relErrLh);
    printf("  RH: corr=%.10f, relErr=%.2e\n", corrRh, relErrRh);

    printf("<<<<<<<<<<<<<<<<<<<<<<<<< Test Matches MNE-Python Finished <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================

void TestMneComputeRawInverse::cleanupTestCase()
{
    printf("<<<<<<<<<<<<<<<<<<<<<<<<< mne_compute_raw_inverse Integration Test Cleanup <<<<<<<<<<<<<<<<<<<<<<<<<\n");
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneComputeRawInverse, MNE_TEST(testDSPM), MNE_TEST(testSLORETA), MNE_TEST(testMNE), MNE_TEST(testWithBaseline), MNE_TEST(testHelp), MNE_TEST(testMissingArgs), MNE_TEST(testMatchesMnePython))
