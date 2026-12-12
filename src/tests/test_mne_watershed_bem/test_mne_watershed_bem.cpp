//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_watershed_bem.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Integration tests for the mne_watershed_bem application.
 *
 *           Tests cover:
 *             - Running with --help exits cleanly and produces expected output
 *             - Running without required environment/args produces an error
 *             - The orchestration against a stubbed mri_watershed (common/freesurfer_stub): the command line
 *               matches the one of MNE-C's mne_watershed_bem script and mne.bem.make_watershed_bem, and the head
 *               BEM equals the one MNE-Python's mne_surf2bem port makes of the same surface (data/)
 *             - Full execution with sample data (requires FreeSurfer)
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/process.h>
#include "../common/test_files.h"
#include "../common/freesurfer_stub.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <string>
#include <filesystem>
#include <chrono>
#include <cstdint>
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
 * DECLARE CLASS TestMneWatershedBem
 *
 * @brief Integration tests for the mne_watershed_bem application.
 */
class TestMneWatershedBem
{
public:
    TestMneWatershedBem();

public:
    void initTestCase();

    void testHelp();
    void testVersion();
    void testMissingSubject();
    void testMissingSubjectsDir();
    void testMissingFreeSurferHome();
    void testNonExistentSubjectDir();
    void testStubMgzRun();
    void testStubCorDirGcaAtlas();
    void testStubExistingOutput();
    void testStubFailures();
    void testFullRun();

    void cleanupTestCase();

private:
    std::string findApplication();
    std::string findSubjectsDir();
    bool hasFreeSurfer();
    std::string makeSubject(const std::string& subjectsDir, bool mgz);
    int runStubbed(const FreeSurferStub& stub, const mne::StringList& args, const std::string& fail = std::string(), const std::string& omit = std::string());

    std::string m_sAppPath;            /**< Path to the mne_watershed_bem executable. */
    bool m_bAppAvailable;              /**< Whether the app is found. */
    bool m_bDataAvailable;             /**< Whether sample data is found. */
    bool m_bFreeSurferAvailable;       /**< Whether FreeSurfer is installed. */
    std::string m_sSubjectsDir;        /**< Path to subjects dir. */
    std::string m_sFreeSurferHome;     /**< Path to FreeSurfer home. */
    mne::TemporaryDirectory m_tempDir; /**< Temporary directory for test output. */
    std::string m_sLastOutput;         /**< Standard output and error of the last runStubbed(). */
};

//=============================================================================================================

TestMneWatershedBem::TestMneWatershedBem()
: m_bAppAvailable(false)
, m_bDataAvailable(false)
, m_bFreeSurferAvailable(false)
{
}

//=============================================================================================================

std::string TestMneWatershedBem::findApplication()
{
    std::string appDir = mne::utf8_from_path(mne::executable_dir());

    mne::StringList candidates;
#ifdef _WIN32
    candidates.push_back(appDir + "/../apps/mne_watershed_bem.exe");
    candidates.push_back(appDir + "/mne_watershed_bem.exe");
#elif defined(__APPLE__)
    candidates.push_back(appDir + "/../apps/mne_watershed_bem");
    candidates.push_back(appDir + "/mne_watershed_bem");
    candidates.push_back(appDir + "/../bin/mne_watershed_bem");
#else
    candidates.push_back(appDir + "/../apps/mne_watershed_bem");
    candidates.push_back(appDir + "/mne_watershed_bem");
    candidates.push_back(appDir + "/../bin/mne_watershed_bem");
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

std::string TestMneWatershedBem::findSubjectsDir()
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

bool TestMneWatershedBem::hasFreeSurfer()
{
    m_sFreeSurferHome = mne::test::environment_variable("FREESURFER_HOME");
    if (!m_sFreeSurferHome.empty()) {
        return std::filesystem::is_regular_file(mne::path_from_utf8(m_sFreeSurferHome + "/bin/mri_watershed"));
    }
    return false;
}

//=============================================================================================================

void TestMneWatershedBem::initTestCase()
{
    MNE_VERIFY(m_tempDir.is_valid());

    m_sAppPath = findApplication();
    m_bAppAvailable = !m_sAppPath.empty();
    if (m_bAppAvailable) {
        mne::Log::debug("Application found at {}", m_sAppPath);
    } else {
        mne::Log::debug("mne_watershed_bem executable not found — skipping app tests");
    }

    m_sSubjectsDir = findSubjectsDir();
    m_bDataAvailable = !m_sSubjectsDir.empty();
    if (m_bDataAvailable) {
        mne::Log::debug("Sample data found at {}", m_sSubjectsDir);
    } else {
        mne::Log::debug("MNE sample data not found — skipping data-dependent tests");
    }

    m_bFreeSurferAvailable = hasFreeSurfer();
    if (m_bFreeSurferAvailable) {
        mne::Log::debug("FreeSurfer found at {}", m_sFreeSurferHome);
    } else {
        mne::Log::debug("FreeSurfer not found — skipping full-run test");
    }
}

//=============================================================================================================

void TestMneWatershedBem::testHelp()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList{"--help"}, procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_COMPARE(proc.exit_code, 0);

    std::string output = proc.std_out;
    MNE_VERIFY2(output.contains("mne_watershed_bem"),
                "Help output should mention the application name");
    MNE_VERIFY2(output.contains("--subject"),
                "Help output should mention --subject option");
    MNE_VERIFY2(output.contains("--overwrite"),
                "Help output should mention --overwrite option");
    MNE_VERIFY2(output.contains("--volume"),
                "Help output should mention --volume option");
    MNE_VERIFY2(output.contains("--atlas"),
                "Help output should mention --atlas option");
    MNE_VERIFY2(output.contains("--preflood"),
                "Help output should mention --preflood option");
}

//=============================================================================================================

void TestMneWatershedBem::testVersion()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList{"--version"}, procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_COMPARE(proc.exit_code, 0);

    std::string output = proc.std_out;
    MNE_VERIFY2(!std::string(mne::trimmed(output)).empty(),
                "Version output should not be empty");
}

//=============================================================================================================

void TestMneWatershedBem::testMissingSubject()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }

    // Run without SUBJECT set and without --subject flag
    mne::ProcessOptions procOptions;
    procOptions.environment = {{"SUBJECTS_DIR", mne::utf8_from_path(m_tempDir.path())}, {"FREESURFER_HOME", "/tmp/fake_freesurfer_home"}};
    procOptions.removed_environment = {"SUBJECT"};

    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList(), procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_VERIFY2(proc.exit_code != 0,
                "Should fail when SUBJECT is not set");
}

//=============================================================================================================

void TestMneWatershedBem::testMissingSubjectsDir()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.environment = {{"SUBJECT", "test_subject"}, {"FREESURFER_HOME", "/tmp/fake_freesurfer_home"}};
    procOptions.removed_environment = {"SUBJECTS_DIR"};

    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList(), procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_VERIFY2(proc.exit_code != 0,
                "Should fail when SUBJECTS_DIR is not set");
}

//=============================================================================================================

void TestMneWatershedBem::testMissingFreeSurferHome()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.environment = {{"SUBJECTS_DIR", mne::utf8_from_path(m_tempDir.path())}, {"SUBJECT", "test_subject"}};
    procOptions.removed_environment = {"FREESURFER_HOME"};

    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList(), procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_VERIFY2(proc.exit_code != 0,
                "Should fail when FREESURFER_HOME is not set");
}

//=============================================================================================================

void TestMneWatershedBem::testNonExistentSubjectDir()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.environment = {{"FREESURFER_HOME", "/tmp/fake_freesurfer_home"}};

    mne::StringList args;
    args.push_back("--subject");
    args.push_back("nonexistent_subject");
    args.push_back("--subjects-dir");
    args.push_back("/tmp/nonexistent_subjects_dir");

    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_VERIFY2(proc.exit_code != 0,
                "Should fail when subject directory does not exist");
}

//=============================================================================================================

std::string TestMneWatershedBem::makeSubject(const std::string& subjectsDir, bool mgz)
{
    // A subject with either mri/T1.mgz or a COR directory mri/T1, and no bem directory yet
    const std::string mriDir = subjectsDir + "/sample/mri";
    if (mgz) {
        std::filesystem::create_directories(mne::path_from_utf8(mriDir));
        mne::test::copy_file(std::string(DATA_DIR "/T1.mgz"), mriDir + "/T1.mgz");
    } else {
        std::filesystem::create_directories(mne::path_from_utf8(mriDir + "/T1"));
        static_cast<void>(mne::test::write_file(mriDir + "/T1/COR-001", std::string(256 * 256, '\0')));
    }
    return subjectsDir + "/sample";
}

//=============================================================================================================

int TestMneWatershedBem::runStubbed(const FreeSurferStub& stub, const mne::StringList& args, const std::string& fail, const std::string& omit)
{
    mne::ProcessOptions options = stub.processOptions(fail, omit);
    options.removed_environment.emplace_back("SUBJECT");
    options.removed_environment.emplace_back("SUBJECTS_DIR");
    options.timeout = std::chrono::milliseconds(30000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, options);
    if (proc.timed_out) {
        return -1;
    }
    m_sLastOutput = proc.std_out + proc.std_err;
    return proc.started && !proc.crashed ? proc.exit_code : -1;
}

//=============================================================================================================

void TestMneWatershedBem::testStubMgzRun()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }

    FreeSurferStub stub(mne::utf8_from_path(m_tempDir.file_path("fs_mgz")), DATA_DIR);
    MNE_VERIFY(stub.install({"mri_watershed"}));
    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_mgz"));
    const std::string subjectDir = makeSubject(subjectsDir, true);
    const std::string wsDir = subjectDir + "/bem/watershed";

    MNE_COMPARE(runStubbed(stub, {"--subject", "sample", "--subjects-dir", subjectsDir, "--atlas", "--preflood", "15", "--verbose"}), 0);

    // The command line of the mne_watershed_bem script and of mne.bem.make_watershed_bem
    const std::vector<mne::StringList> calls = stub.calls();
    MNE_COMPARE(calls.size(), 1);
    const mne::StringList expected = {"mri_watershed", "-h", "15", "-atlas", "-useSRAS", "-surf", wsDir + "/sample",
                                      subjectDir + "/mri/T1.mgz", wsDir + "/ws"};
    MNE_COMPARE(calls.front(), expected);
    for (const std::string& surface : mne::StringList{"brain", "inner_skull", "outer_skull", "outer_skin"})
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(wsDir + "/sample_" + surface + "_surface")));

    // The head BEM against mne.bem._surfaces_to_bem of the outer skin surface
    auto made = mne::BEMSurfaceSet::read(mne::path_from_utf8((subjectDir + "/bem/sample-head.fif")));
    MNE_VERIFY2(made.has_value(), m_sLastOutput);
    auto reference = mne::BEMSurfaceSet::read(mne::path_from_utf8(DATA_DIR "/head_bem_reference.fif"));
    MNE_VERIFY(reference.has_value());
    MNE_COMPARE(made->size(), std::size_t(1));
    const mne::BEMSurface& surf = (*made)[0];
    const mne::BEMSurface& ref = (*reference)[0];
    MNE_COMPARE(surf.id, FIFFV_BEM_SURF_ID_HEAD);
    MNE_COMPARE(surf.coord_frame, ref.coord_frame);
    MNE_COMPARE(surf.np, ref.np);
    MNE_COMPARE(surf.ntri, ref.ntri);
    MNE_VERIFY(surf.itris == ref.itris);
    MNE_VERIFY((surf.rr - ref.rr).cwiseAbs().maxCoeff() < 1e-7f);
    MNE_VERIFY((surf.nn - ref.nn).cwiseAbs().maxCoeff() < 1e-5f);
}

//=============================================================================================================

void TestMneWatershedBem::testStubCorDirGcaAtlas()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }

    FreeSurferStub stub(mne::utf8_from_path(m_tempDir.file_path("fs_cor")), DATA_DIR);
    MNE_VERIFY(stub.install({"mri_watershed"}));
    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_cor"));
    const std::string subjectDir = makeSubject(subjectsDir, false);
    const std::string wsDir = subjectDir + "/bem/watershed";

    // A COR directory is passed as is and needs no surface conversion; --gcaatlas adds the atlas and transform
    MNE_COMPARE(runStubbed(stub, {"--subject", "sample", "--subjects-dir", subjectsDir, "--gcaatlas", "--preflood", "x"}), 0);
    const mne::StringList expected = {"mri_watershed", "-atlas", "-T1", "-brain_atlas",
                                      stub.home() + "/average/RB_all_withskull_2007-08-08.gca",
                                      subjectDir + "/mri/transforms/talairach_with_skull.lta",
                                      "-useSRAS", "-surf", wsDir + "/sample", subjectDir + "/mri/T1", wsDir + "/ws"};
    MNE_COMPARE(stub.call(0), expected);
    MNE_VERIFY(m_sLastOutput.contains("Invalid preflood value"));
    MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(subjectDir + "/bem/sample-head.fif"))) > 0);
}

//=============================================================================================================

void TestMneWatershedBem::testStubExistingOutput()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }

    FreeSurferStub stub(mne::utf8_from_path(m_tempDir.file_path("fs_existing")), DATA_DIR);
    MNE_VERIFY(stub.install({"mri_watershed"}));
    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_existing"));
    const std::string subjectDir = makeSubject(subjectsDir, true);
    const std::string wsDir = subjectDir + "/bem/watershed";
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(wsDir)));
    MNE_VERIFY(mne::test::write_file(wsDir + "/stale", ""));

    // An existing watershed directory is kept without --overwrite and replaced with it
    const mne::StringList args = {"--subject", "sample", "--subjects-dir", subjectsDir};
    MNE_VERIFY(runStubbed(stub, args) != 0);
    MNE_VERIFY(m_sLastOutput.contains("--overwrite"));
    MNE_VERIFY(stub.calls().empty());
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(wsDir + "/stale")));

    MNE_COMPARE(runStubbed(stub, (args + mne::StringList{"--overwrite"})), 0);
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(wsDir + "/stale")));
    MNE_COMPARE(stub.calls().size(), 1);
}

//=============================================================================================================

void TestMneWatershedBem::testStubFailures()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }

    FreeSurferStub stub(mne::utf8_from_path(m_tempDir.file_path("fs_fail")), DATA_DIR);
    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_fail"));
    const std::string subjectDir = makeSubject(subjectsDir, true);
    const std::string headFif = subjectDir + "/bem/sample-head.fif";
    const mne::StringList args = {"--subject", "sample", "--subjects-dir", subjectsDir, "--overwrite"};

    // No mri_watershed in $FREESURFER_HOME/bin
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(stub.binDir())));
    MNE_VERIFY(runStubbed(stub, args) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Could not find mri_watershed"));

    // mri_watershed fails
    MNE_VERIFY(stub.install({"mri_watershed"}));
    MNE_VERIFY(runStubbed(stub, args, "mri_watershed") != 0);
    MNE_VERIFY(m_sLastOutput.contains("mri_watershed failed with exit code 3"));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(headFif)));

    // A missing inner surface is reported, but only the outer skin is needed for the head BEM
    MNE_COMPARE(runStubbed(stub, args, std::string(), "sample_brain_surface"), 0);
    MNE_VERIFY(m_sLastOutput.contains("Watershed surface not found"));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(headFif)));

    MNE_VERIFY(runStubbed(stub, args, std::string(), "sample_outer_skin_surface") != 0);
    MNE_VERIFY(m_sLastOutput.contains("Failed to read surface"));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(headFif)));

    // No MRI data in the subject
    const std::string emptySubjects = mne::utf8_from_path(m_tempDir.file_path("subjects_nomri"));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(emptySubjects + "/sample")));
    MNE_VERIFY(runStubbed(stub, {"--subject", "sample", "--subjects-dir", emptySubjects}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Could not find the MRI data"));
}

//=============================================================================================================

void TestMneWatershedBem::testFullRun()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_watershed_bem executable not found");
    }
    if (!m_bDataAvailable) {
        MNE_SKIP("Sample data not available");
    }
    if (!m_bFreeSurferAvailable) {
        MNE_SKIP("FreeSurfer not available — mri_watershed required for full run");
    }

    //
    // Set up a temporary subject directory with symlinked MRI data
    //
    std::string tempSubjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_ws"));
    std::string tempSubjectDir = tempSubjectsDir + "/sample";
    std::string tempMriDir = tempSubjectDir + "/mri";
    std::filesystem::create_directories(mne::path_from_utf8(tempMriDir));

    // Symlink T1.mgz
    std::string srcT1 = m_sSubjectsDir + "/sample/mri/T1.mgz";
    if (!std::filesystem::exists(mne::path_from_utf8(srcT1))) {
        MNE_SKIP("T1.mgz not found in sample data");
    }
    std::error_code linkError;
    std::filesystem::create_symlink(mne::path_from_utf8(srcT1), mne::path_from_utf8(tempMriDir + "/T1.mgz"), linkError);

    // Symlink transforms directory if present
    std::string srcTransforms = m_sSubjectsDir + "/sample/mri/transforms";
    if (std::filesystem::is_directory(mne::path_from_utf8(srcTransforms))) {
        std::filesystem::create_directory_symlink(mne::path_from_utf8(srcTransforms), mne::path_from_utf8(tempMriDir + "/transforms"), linkError);
    }

    // Run mne_watershed_bem
    mne::ProcessOptions procOptions;
    procOptions.environment = {{"FREESURFER_HOME", m_sFreeSurferHome}};

    mne::StringList args;
    args.push_back("--subject");
    args.push_back("sample");
    args.push_back("--subjects-dir");
    args.push_back(tempSubjectsDir);
    args.push_back("--overwrite");

    procOptions.timeout = std::chrono::milliseconds(300000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
    MNE_VERIFY2(!proc.timed_out,
                "mne_watershed_bem timed out (5 min limit)");

    if (proc.exit_code != 0) {
        std::string stdErr = proc.std_err;
        std::string stdOut = proc.std_out;
        mne::Log::debug("stdout: {}", stdOut);
        mne::Log::debug("stderr: {}", stdErr);
    }
    MNE_COMPARE(proc.exit_code, 0);

    // Verify watershed surfaces were created
    std::string wsDir = tempSubjectDir + "/bem/watershed";
    MNE_VERIFY2(std::filesystem::is_directory(mne::path_from_utf8(wsDir)),
                "Watershed directory should be created");

    mne::StringList expectedSurfaces;
    expectedSurfaces.push_back("sample_brain_surface");
    expectedSurfaces.push_back("sample_inner_skull_surface");
    expectedSurfaces.push_back("sample_outer_skull_surface");
    expectedSurfaces.push_back("sample_outer_skin_surface");

    for (const std::string& surfName : expectedSurfaces) {
        std::string surfPath = wsDir + "/" + surfName;
        MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(surfPath)),
                    ("FreeSurferSurface not found: " + surfPath));
        MNE_VERIFY2(std::filesystem::file_size(mne::path_from_utf8(surfPath)) > 0,
                    ("Surface file is empty: " + surfPath));
    }

    // Verify head BEM FIFF file was created
    std::string headFif = tempSubjectDir + "/bem/sample-head.fif";
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(headFif)),
                ("Head BEM FIFF not found: " + headFif));
    MNE_VERIFY2(std::filesystem::file_size(mne::path_from_utf8(headFif)) > 1024,
                "Head BEM FIFF file too small");
}

//=============================================================================================================

void TestMneWatershedBem::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneWatershedBem, MNE_TEST(testHelp), MNE_TEST(testVersion), MNE_TEST(testMissingSubject), MNE_TEST(testMissingSubjectsDir), MNE_TEST(testMissingFreeSurferHome), MNE_TEST(testNonExistentSubjectDir), MNE_TEST(testStubMgzRun), MNE_TEST(testStubCorDirGcaAtlas), MNE_TEST(testStubExistingOutput), MNE_TEST(testStubFailures), MNE_TEST(testFullRun))
