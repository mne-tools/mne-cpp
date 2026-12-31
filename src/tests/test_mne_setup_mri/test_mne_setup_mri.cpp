//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_setup_mri.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Integration tests for the mne_setup_mri application.
 *
 *           Tests cover:
 *             - Running with --help exits cleanly
 *             - Running without required args produces an error
 *             - Full execution with sample data producing COR.fif output
 *             - Small .mgz, .mgh and COR inputs (data/, and COR slices written by the test): every COR.fif pixel
 *               against the voxel values, which MNE-C's mne_make_cor_set keeps unchanged; every input error
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/process.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <vector>
#include <string>
#include <filesystem>
#include <utility>
#include <optional>
#include <chrono>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================


namespace
{

/** The arguments of @p a followed by those of @p b, as QStringList::operator+(). */
mne::StringList operator+(mne::StringList a, const mne::StringList& b)
{
    a.insert(a.end(), b.begin(), b.end());
    return a;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMneSetupMri
 *
 * @brief Integration tests for the mne_setup_mri application.
 */
class TestMneSetupMri
{
public:
    TestMneSetupMri();

public:
    void initTestCase();

    void testHelp();
    void testMissingArgs();
    void testFullRun();
    void testOverwrite();
    void testVolumeFixtures();
    void testCorSlices();
    void testInputErrors();

    void cleanupTestCase();

private:
    std::string findApplication();
    std::string findSubjectsDir();
    int run(const mne::StringList& args, const mne::ProcessOptions& options = {});
    static std::vector<std::string> corFifSlices(const std::string& corFif);

    /**
     * Link or copy a file. On Unix uses symlink; on Windows copies the file
     * since QFile::link creates .lnk shortcuts that are not real symlinks.
     */
    static bool linkOrCopy(const std::string& src, const std::string& dst);

    /**
     * Link or copy a directory. On Unix uses symlink; on Windows copies recursively.
     */
    static bool linkOrCopyDir(const std::string& src, const std::string& dst);

    std::string m_sAppPath;            /**< Path to the mne_setup_mri executable. */
    bool m_bAppAvailable;              /**< Whether the app is found. */
    bool m_bDataAvailable;             /**< Whether sample data is found. */
    std::string m_sSubjectsDir;        /**< Path to subjects dir. */
    mne::TemporaryDirectory m_tempDir; /**< Temporary subjects dir for test output. */
    std::string m_sLastOutput;         /**< Standard output and error of the last run(). */
};

//=============================================================================================================

TestMneSetupMri::TestMneSetupMri()
: m_bAppAvailable(false)
, m_bDataAvailable(false)
{
}

//=============================================================================================================

bool TestMneSetupMri::linkOrCopy(const std::string& src, const std::string& dst)
{
#ifdef _WIN32
    return mne::test::copy_file(src, dst);
#else
    std::error_code error;
    std::filesystem::create_symlink(mne::path_from_utf8(src), mne::path_from_utf8(dst), error);
    return !error;
#endif
}

//=============================================================================================================

bool TestMneSetupMri::linkOrCopyDir(const std::string& src, const std::string& dst)
{
#ifdef _WIN32
    // Recursively copy directory on Windows
    if (!std::filesystem::is_directory(mne::path_from_utf8(src)))
        return false;
    std::filesystem::create_directories(mne::path_from_utf8(dst));
    for (const std::filesystem::directory_entry& fi : std::filesystem::directory_iterator(mne::path_from_utf8(src))) {
        std::string srcPath = mne::utf8_from_path(std::filesystem::absolute(fi.path()));
        std::string dstPath = dst + "/" + mne::utf8_from_path(fi.path().filename());
        if (fi.is_directory()) {
            if (!linkOrCopyDir(srcPath, dstPath))
                return false;
        } else {
            if (!mne::test::copy_file(srcPath, dstPath))
                return false;
        }
    }
    return true;
#else
    std::error_code error;
    std::filesystem::create_directory_symlink(mne::path_from_utf8(src), mne::path_from_utf8(dst), error);
    return !error;
#endif
}

//=============================================================================================================

std::string TestMneSetupMri::findApplication()
{
    // Try multiple locations relative to test binary
    std::string appDir = mne::utf8_from_path(mne::executable_dir());

    // Standard location: same directory as test binary (both in out/Release/tests or out/Release/apps)
    mne::StringList candidates;
#ifdef _WIN32
    candidates.push_back(appDir + "/../apps/mne_setup_mri.exe");
    candidates.push_back(appDir + "/mne_setup_mri.exe");
#else
    candidates.push_back(appDir + "/../apps/mne_setup_mri");
    candidates.push_back(appDir + "/mne_setup_mri");
    candidates.push_back(appDir + "/../bin/mne_setup_mri");
#endif

    for (const std::string& path : candidates) {
        std::error_code fiError;
        if (std::filesystem::is_regular_file(mne::path_from_utf8(path), fiError)) {
            return mne::utf8_from_path(std::filesystem::canonical(mne::path_from_utf8(path), fiError));
        }
    }

    return std::string();
}

//=============================================================================================================

std::string TestMneSetupMri::findSubjectsDir()
{
    std::string envDir = mne::test::environment_variable("SUBJECTS_DIR");
    if (!envDir.empty() && std::filesystem::is_directory(mne::path_from_utf8(envDir + "/sample/mri"))) {
        return envDir;
    }

    std::string home = mne::test::home_path();
    std::string stdPath = home + "/mne_data/MNE-sample-data/subjects";
    if (std::filesystem::is_directory(mne::path_from_utf8(stdPath + "/sample/mri"))) {
        return stdPath;
    }

    return std::string();
}

//=============================================================================================================

void TestMneSetupMri::initTestCase()
{
    MNE_VERIFY(m_tempDir.is_valid());

    m_sAppPath = findApplication();
    m_bAppAvailable = !m_sAppPath.empty();
    if (m_bAppAvailable) {
        mne::Log::debug("Application found at {}", m_sAppPath);
    } else {
        mne::Log::debug("mne_setup_mri executable not found — skipping app tests");
    }

    m_sSubjectsDir = findSubjectsDir();
    m_bDataAvailable = !m_sSubjectsDir.empty();
    if (m_bDataAvailable) {
        mne::Log::debug("Sample data found at {}", m_sSubjectsDir);
    } else {
        mne::Log::debug("MNE sample data not found — skipping data-dependent tests");
    }
}

//=============================================================================================================

void TestMneSetupMri::testHelp()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_setup_mri executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList{"--help"}, procOptions);
    MNE_VERIFY(!proc.timed_out);

    // --help should exit with code 0 and produce output
    MNE_COMPARE(proc.exit_code, 0);
    std::string output = proc.std_out;
    MNE_VERIFY2(output.contains("mne_setup_mri"), "Help output should mention mne_setup_mri");
    MNE_VERIFY2(output.contains("--subject"), "Help output should mention --subject option");
    MNE_VERIFY2(output.contains("--subjects-dir"), "Help output should mention --subjects-dir option");
}

//=============================================================================================================

void TestMneSetupMri::testMissingArgs()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_setup_mri executable not found");
    }

    // Running with no args should produce an error (non-zero exit code or error output)
    mne::ProcessOptions procOptions;
    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList(), procOptions);
    MNE_VERIFY(!proc.timed_out);

    // Should fail because --subject is required
    MNE_VERIFY2(proc.exit_code != 0, "Should fail without required --subject");
}

//=============================================================================================================

void TestMneSetupMri::testFullRun()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_setup_mri executable not found");
    }
    if (!m_bDataAvailable) {
        MNE_SKIP("Sample data not available");
    }

    // Create a temporary subject directory structure replicating the expected layout
    // Copy (or symlink) the mri directory from sample data
    std::string tempSubjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_run1"));
    std::string tempSubjectDir = tempSubjectsDir + "/sample";
    std::string tempMriDir = tempSubjectDir + "/mri";
    std::filesystem::create_directories(mne::path_from_utf8(tempMriDir));

    // Symlink (or copy on Windows) the T1.mgz from sample data
    std::string srcT1 = m_sSubjectsDir + "/sample/mri/T1.mgz";
    std::string dstT1 = tempMriDir + "/T1.mgz";
    if (std::filesystem::exists(mne::path_from_utf8(srcT1))) {
        MNE_VERIFY2(linkOrCopy(srcT1, dstT1), "Failed to link/copy T1.mgz");
    } else {
        MNE_SKIP("T1.mgz not found in sample data");
    }

    // Also need the transforms directory for talairach xfm
    std::string srcTransforms = m_sSubjectsDir + "/sample/mri/transforms";
    std::string dstTransforms = tempMriDir + "/transforms";
    if (std::filesystem::is_directory(mne::path_from_utf8(srcTransforms))) {
        MNE_VERIFY2(linkOrCopyDir(srcTransforms, dstTransforms),
                    "Failed to link/copy transforms dir");
    }

    // Run mne_setup_mri
    mne::ProcessOptions procOptions;
    mne::StringList args;
    args.push_back("--subjects-dir");
    args.push_back(tempSubjectsDir);
    args.push_back("--subject");
    args.push_back("sample");
    args.push_back("--mri");
    args.push_back("T1");
    args.push_back("--overwrite");
    args.push_back("--verbose");

    procOptions.timeout = std::chrono::milliseconds(60000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
    MNE_VERIFY2(!proc.timed_out, "mne_setup_mri timed out");

    if (proc.exit_code != 0) {
        std::string stdErr = proc.std_err;
        std::string stdOut = proc.std_out;
        mne::Log::debug("stdout: {}", stdOut);
        mne::Log::debug("stderr: {}", stdErr);
    }
    MNE_COMPARE(proc.exit_code, 0);

    // Verify COR.fif was created in the neuromag sets directory
    std::string corFif = tempMriDir + "/T1-neuromag/sets/COR.fif";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(corFif)), ("COR.fif not found at: " + corFif));

    // Check file size (256×256×256 bytes of pixel data + FIFF overhead ≈ 16MB)
    const std::uintmax_t size = std::filesystem::file_size(mne::path_from_utf8(corFif));
    MNE_VERIFY2(size > 10 * 1024 * 1024, "COR.fif too small");
    MNE_VERIFY2(size < 30 * 1024 * 1024, "COR.fif too large");
}

//=============================================================================================================

void TestMneSetupMri::testOverwrite()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_setup_mri executable not found");
    }
    if (!m_bDataAvailable) {
        MNE_SKIP("Sample data not available");
    }

    // Setup temp directory
    std::string tempSubjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_run2"));
    std::string tempSubjectDir = tempSubjectsDir + "/sample";
    std::string tempMriDir = tempSubjectDir + "/mri";
    std::filesystem::create_directories(mne::path_from_utf8(tempMriDir));

    std::string srcT1 = m_sSubjectsDir + "/sample/mri/T1.mgz";
    std::string dstT1 = tempMriDir + "/T1.mgz";
    MNE_VERIFY2(linkOrCopy(srcT1, dstT1), "Failed to link/copy T1.mgz");

    std::string srcTransforms = m_sSubjectsDir + "/sample/mri/transforms";
    std::string dstTransforms = tempMriDir + "/transforms";
    if (std::filesystem::is_directory(mne::path_from_utf8(srcTransforms))) {
        MNE_VERIFY2(linkOrCopyDir(srcTransforms, dstTransforms),
                    "Failed to link/copy transforms dir");
    }

    mne::StringList baseArgs;
    baseArgs.push_back("--subjects-dir");
    baseArgs.push_back(tempSubjectsDir);
    baseArgs.push_back("--subject");
    baseArgs.push_back("sample");
    baseArgs.push_back("--mri");
    baseArgs.push_back("T1");

    // First run — should succeed
    {
        mne::ProcessOptions procOptions;
        procOptions.timeout = std::chrono::milliseconds(60000);
        const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), baseArgs + mne::StringList{"--overwrite"}, procOptions);
        MNE_VERIFY(!proc.timed_out);
        MNE_COMPARE(proc.exit_code, 0);
    }

    // Second run WITHOUT --overwrite — should fail because COR.fif already exists
    {
        mne::ProcessOptions procOptions;
        procOptions.timeout = std::chrono::milliseconds(60000);
        const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), baseArgs, procOptions);
        MNE_VERIFY(!proc.timed_out);
        MNE_VERIFY2(proc.exit_code != 0, "Should fail without --overwrite when COR.fif exists");
    }

    // Third run WITH --overwrite — should succeed again
    {
        mne::ProcessOptions procOptions;
        procOptions.timeout = std::chrono::milliseconds(60000);
        const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), baseArgs + mne::StringList{"--overwrite"}, procOptions);
        MNE_VERIFY(!proc.timed_out);
        MNE_COMPARE(proc.exit_code, 0);
    }
}

//=============================================================================================================

int TestMneSetupMri::run(const mne::StringList& args, const mne::ProcessOptions& options)
{
    mne::ProcessOptions withTimeout = options;
    withTimeout.timeout = std::chrono::milliseconds(60000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, withTimeout);
    if (proc.timed_out) {
        return -1;
    }
    m_sLastOutput = proc.std_out + proc.std_err;
    return proc.started && !proc.crashed ? proc.exit_code : -1;
}

//=============================================================================================================

std::vector<std::string> TestMneSetupMri::corFifSlices(const std::string& corFif)
{
    // The pixel data of every FIFFB_MRI_SLICE, in file order
    std::vector<std::string> slices;
    mne::FIFFStream stream(corFif);
    if (!stream.open())
        return slices;
    stream.byte_stream().seek(0);
    while (!stream.byte_stream().at_end()) {
        const std::optional<mne::FIFFTag> tag = stream.read_tag();
        if (!tag)
            break;
        if (tag->kind == FIFF_MRI_PIXEL_DATA)
            slices.emplace_back(reinterpret_cast<const char*>(tag->data()), static_cast<std::size_t>(tag->size())); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): raw bytes
    }
    stream.close();
    return slices;
}

//=============================================================================================================

void TestMneSetupMri::testVolumeFixtures()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_setup_mri executable not found");
    }

    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_fixtures"));
    const std::string mriDir = subjectsDir + "/small/mri";
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(mriDir)));
    MNE_VERIFY(mne::test::copy_file(DATA_DIR "/T1.mgz", mriDir + "/T1.mgz"));
    MNE_VERIFY(mne::test::copy_file(DATA_DIR "/brain.mgh", mriDir + "/brain.mgh"));

    // Subject and subjects directory from the environment, both default sets (.mgz, and .mgh in place of .mgz)
    mne::ProcessOptions env;
    env.environment = {{"SUBJECTS_DIR", subjectsDir}, {"SUBJECT", "small"}};
    MNE_COMPARE(run({"--verbose"}, env), 0);

    const int nx = 8, ny = 6, nz = 5;
    const std::vector<std::string> t1 = corFifSlices(mriDir + "/T1-neuromag/sets/COR.fif");
    const std::vector<std::string> brain = corFifSlices(mriDir + "/brain-neuromag/sets/COR.fif");
    MNE_COMPARE(t1.size(), nz);
    MNE_COMPARE(brain.size(), nz);
    for (int k = 0; k < nz; ++k) {
        MNE_COMPARE(t1[k].size(), nx * ny);
        MNE_COMPARE(brain[k].size(), nx * ny);
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                MNE_COMPARE(static_cast<unsigned char>(t1[k][j * nx + i]), static_cast<unsigned char>((i + 8 * j + 3 * k) % 256));
                MNE_COMPARE(static_cast<unsigned char>(brain[k][j * nx + i]), static_cast<unsigned char>((200 - i - j - k) % 256));
            }
        }
    }

    // A set given as a path: the -neuromag directory goes next to it
    const std::string elsewhere = mne::utf8_from_path(m_tempDir.file_path("elsewhere"));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(elsewhere)));
    MNE_VERIFY(mne::test::copy_file(DATA_DIR "/T1.mgz", elsewhere + "/vol.mgz"));
    MNE_COMPARE(run({"--subjects-dir", subjectsDir, "--subject", "small", "--mri", elsewhere + "/vol"}), 0);
    MNE_COMPARE(corFifSlices(elsewhere + "/vol-neuromag/sets/COR.fif"), t1);

    // An existing destination is kept without --overwrite
    MNE_VERIFY(run({"--subjects-dir", subjectsDir, "--subject", "small", "--mri", "T1"}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("already exists"));
}

//=============================================================================================================

void TestMneSetupMri::testCorSlices()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_setup_mri executable not found");
    }

    // 256 COR slices of 256 x 256 bytes; slice k holds (k + 3 * row + column) % 256
    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_cor"));
    const std::string corDir = subjectsDir + "/small/mri/cor";
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(corDir)));
    for (int k = 0; k < 256; ++k) {
        std::string pixels(256 * 256, '\0');
        for (int row = 0; row < 256; ++row) {
            for (int column = 0; column < 256; ++column)
                pixels[row * 256 + column] = static_cast<char>((k + 3 * row + column) % 256);
        }
        const std::string slice = std::format("{}/COR-{:03}", corDir, k + 1);
        MNE_VERIFY(mne::test::write_file(slice, pixels));
        MNE_COMPARE(std::filesystem::file_size(mne::path_from_utf8(slice)), pixels.size());
    }

    MNE_COMPARE(run({"--subjects-dir", subjectsDir, "--subject", "small", "--mri", "cor"}), 0);
    const std::vector<std::string> slices = corFifSlices(subjectsDir + "/small/mri/cor-neuromag/sets/COR.fif");
    MNE_COMPARE(slices.size(), 256);
    for (int k : {0, 1, 128, 255}) {
        const std::optional<std::string> slice = mne::test::read_file(std::format("{}/COR-{:03}", corDir, k + 1));
        MNE_VERIFY(slice.has_value());
        MNE_VERIFY2(slices[k] == *slice, std::format("{}", k));
    }
    // The slices directory links the COR files, as the mne_setup_mri script does
    const auto linkedSlice = mne::path_from_utf8(subjectsDir + "/small/mri/cor-neuromag/slices/COR-001");
    MNE_VERIFY(std::filesystem::exists(linkedSlice));
    MNE_VERIFY(std::filesystem::equivalent(linkedSlice, mne::path_from_utf8(corDir + "/COR-001")));

    // A truncated COR slice cannot be read
    MNE_VERIFY(mne::test::write_file(corDir + "/COR-100", "short"));
    MNE_VERIFY(run({"--subjects-dir", subjectsDir, "--subject", "small", "--mri", "cor", "--overwrite"}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Failed to read COR slices"));
}

//=============================================================================================================

void TestMneSetupMri::testInputErrors()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_setup_mri executable not found");
    }

    mne::ProcessOptions env;
    env.removed_environment = {"SUBJECTS_DIR", "SUBJECT"};
    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_errors"));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(subjectsDir + "/nomri")));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(subjectsDir + "/small/mri")));
    MNE_VERIFY(mne::test::write_file(subjectsDir + "/small/mri/bad.mgz", "not a gzip-compressed MGH volume"));

    const std::vector<std::pair<mne::StringList, std::string>> cases = {
        {{"--subject", "small"}, "SUBJECTS_DIR"},
        {{"--subjects-dir", subjectsDir}, "The subject name is not set"},
        {{"--subjects-dir", subjectsDir, "--subject", "nobody"}, "Could not find the MRI data directory"},
        {{"--subjects-dir", subjectsDir, "--subject", "nomri"}, "Could not find the MRI directory"},
        {{"--subjects-dir", subjectsDir, "--subject", "small", "--mri", "T2"}, "Could not find the MRI data for T2"},
        {{"--subjects-dir", subjectsDir, "--subject", "small", "--mri", "bad"}, "Failed to read MGZ/MGH file"},
    };
    for (const auto& [args, message] : cases) {
        MNE_VERIFY2(run(args, env) != 0, mne::join(args, " "));
        MNE_VERIFY2(m_sLastOutput.contains(message), (mne::join(args, " ") + ": " + m_sLastOutput));
    }
}

//=============================================================================================================

void TestMneSetupMri::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneSetupMri, MNE_TEST(testHelp), MNE_TEST(testMissingArgs), MNE_TEST(testFullRun), MNE_TEST(testOverwrite), MNE_TEST(testVolumeFixtures), MNE_TEST(testCorSlices), MNE_TEST(testInputErrors))
