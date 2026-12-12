//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_flash_bem.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Integration tests for the mne_flash_bem application.
 *
 *           Tests cover:
 *             - Running with --help exits cleanly and produces expected output
 *             - Running with --version exits cleanly
 *             - Running without FREESURFER_HOME fails gracefully
 *             - Running without SUBJECTS_DIR fails gracefully
 *             - Running without SUBJECT fails gracefully
 *             - The orchestration against stubbed FreeSurfer programs (common/freesurfer_stub): the command lines
 *               match MNE-C's mne_flash_bem script and mne.bem.convert_flash_mris / make_flash_bem, and the
 *               surfaces converted from the mri_make_bem_surfaces triangulations equal the ones MNE-Python's
 *               make_flash_bem writes (mne.read_tri(swap=True), data/)
 *             - Full execution requires FreeSurfer + flash data (skipped if not available)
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
#include <mne/fs/freesurfer_surface.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <vector>
#include <string>
#include <filesystem>
#include <chrono>
#include <cstdint>
#include <system_error>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================


//=============================================================================================================
/**
 * DECLARE CLASS TestMneFlashBem
 *
 * @brief Integration tests for the mne_flash_bem application.
 */
class TestMneFlashBem
{
public:
    TestMneFlashBem();

public:
    void initTestCase();

    void testHelp();
    void testVersion();
    void testMissingFreeSurferHome();
    void testMissingSubjectsDir();
    void testMissingSubject();
    void testNonExistentSubjectDir();
    void testStubNoFlash30();
    void testStubConvertFlash30Unwarp();
    void testStubFailures();
    void testFullRun();

    void cleanupTestCase();

private:
    std::string findApplication();
    bool hasFreeSurfer();
    std::string makeSubject(const std::string& subjectsDir, const std::string& subject, bool withBrain = true);
    int runStubbed(const FreeSurferStub& stub, const std::string& subjectsDir, const mne::StringList& args,
                   const std::string& fail = std::string(), const std::string& omit = std::string(), const std::string& mneBinDir = std::string());
    void compareSurfaces(const std::string& bemFlashDir);

    std::string m_sAppPath;            /**< Path to the mne_flash_bem executable. */
    bool m_bAppAvailable;              /**< Whether the app is found. */
    bool m_bFreeSurferAvailable;       /**< Whether FreeSurfer is installed. */
    std::string m_sFreeSurferHome;     /**< Path to FreeSurfer home. */
    mne::TemporaryDirectory m_tempDir; /**< Temporary directory for test output. */
    std::string m_sLastOutput;         /**< Standard output and error of the last runStubbed(). */
};

//=============================================================================================================

TestMneFlashBem::TestMneFlashBem()
: m_bAppAvailable(false)
, m_bFreeSurferAvailable(false)
{
}

//=============================================================================================================

std::string TestMneFlashBem::findApplication()
{
    std::string appDir = mne::utf8_from_path(mne::executable_dir());

    mne::StringList candidates;
#ifdef _WIN32
    candidates.push_back(appDir + "/../apps/mne_flash_bem.exe");
    candidates.push_back(appDir + "/mne_flash_bem.exe");
    candidates.push_back(appDir + "/../bin/mne_flash_bem.exe");
#else
    candidates.push_back(appDir + "/../apps/mne_flash_bem");
    candidates.push_back(appDir + "/mne_flash_bem");
    candidates.push_back(appDir + "/../bin/mne_flash_bem");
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

bool TestMneFlashBem::hasFreeSurfer()
{
    m_sFreeSurferHome = mne::test::environment_variable("FREESURFER_HOME");
    if (!m_sFreeSurferHome.empty()) {
        return std::filesystem::is_regular_file(mne::path_from_utf8(m_sFreeSurferHome + "/bin/mri_convert"));
    }
    return false;
}

//=============================================================================================================

void TestMneFlashBem::initTestCase()
{
    MNE_VERIFY(m_tempDir.is_valid());

    m_sAppPath = findApplication();
    m_bAppAvailable = !m_sAppPath.empty();
    if (m_bAppAvailable) {
        mne::Log::debug("Application found at {}", m_sAppPath);
    } else {
        mne::Log::debug("mne_flash_bem executable not found — skipping app tests");
    }

    m_bFreeSurferAvailable = hasFreeSurfer();
    if (m_bFreeSurferAvailable) {
        mne::Log::debug("FreeSurfer found at {}", m_sFreeSurferHome);
    } else {
        mne::Log::debug("FreeSurfer not found — skipping full-run test");
    }
}

//=============================================================================================================

void TestMneFlashBem::testHelp()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_flash_bem executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList{"--help"}, procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_COMPARE(proc.exit_code, 0);

    std::string output = proc.std_out;
    MNE_VERIFY2(output.contains("mne_flash_bem") || output.contains("flash"),
                "Help output should mention the application or flash");
    MNE_VERIFY2(output.contains("--noflash30"),
                "Help output should mention --noflash30 option");
    MNE_VERIFY2(output.contains("--noconvert"),
                "Help output should mention --noconvert option");
    MNE_VERIFY2(output.contains("--subject"),
                "Help output should mention --subject option");
    MNE_VERIFY2(output.contains("--subjects-dir"),
                "Help output should mention --subjects-dir option");
    MNE_VERIFY2(output.contains("FREESURFER_HOME") || output.contains("FreeSurfer"),
                "Help output should mention FreeSurfer");
}

//=============================================================================================================

void TestMneFlashBem::testVersion()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_flash_bem executable not found");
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

void TestMneFlashBem::testMissingFreeSurferHome()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_flash_bem executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.environment = {{"SUBJECTS_DIR", mne::utf8_from_path(m_tempDir.path())}, {"SUBJECT", "test_subject"}};
    procOptions.removed_environment = {"FREESURFER_HOME"};

    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList(), procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_VERIFY2(proc.exit_code != 0,
                "Should fail when FREESURFER_HOME is not set");

    std::string stdErr = proc.std_err;
    MNE_VERIFY2(stdErr.contains("FREESURFER_HOME") || stdErr.contains("FreeSurfer"),
                "Error message should mention FREESURFER_HOME");
}

//=============================================================================================================

void TestMneFlashBem::testMissingSubjectsDir()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_flash_bem executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.environment = {{"FREESURFER_HOME", "/tmp/fake_freesurfer_home"}, {"SUBJECT", "test_subject"}};
    procOptions.removed_environment = {"SUBJECTS_DIR"};

    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList(), procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_VERIFY2(proc.exit_code != 0,
                "Should fail when SUBJECTS_DIR is not set");

    std::string stdErr = proc.std_err;
    MNE_VERIFY2(stdErr.contains("SUBJECTS_DIR"),
                "Error message should mention SUBJECTS_DIR");
}

//=============================================================================================================

void TestMneFlashBem::testMissingSubject()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_flash_bem executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.environment = {{"FREESURFER_HOME", "/tmp/fake_freesurfer_home"}, {"SUBJECTS_DIR", mne::utf8_from_path(m_tempDir.path())}};
    procOptions.removed_environment = {"SUBJECT"};

    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList(), procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_VERIFY2(proc.exit_code != 0,
                "Should fail when SUBJECT is not set");

    std::string stdErr = proc.std_err;
    MNE_VERIFY2(stdErr.contains("SUBJECT"),
                "Error message should mention SUBJECT");
}

//=============================================================================================================

void TestMneFlashBem::testNonExistentSubjectDir()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_flash_bem executable not found");
    }

    mne::ProcessOptions procOptions;
    procOptions.environment = {{"FREESURFER_HOME", "/tmp/fake_freesurfer_home"}};

    mne::StringList args;
    args.push_back("--subject");
    args.push_back("nonexistent_subject");
    args.push_back("--subjects-dir");
    args.push_back("/tmp/nonexistent_subjects_dir_xyz");
    args.push_back("--noconvert");

    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_VERIFY2(proc.exit_code != 0,
                "Should fail when subject directory does not exist");
}

//=============================================================================================================

namespace
{

// The FreeSurfer programs mne_flash_bem runs, and the surfaces it makes
mne::StringList fsPrograms()
{
    return {"mri_convert", "mri_ms_fitparms", "mri_synthesize", "mri_average", "fsl_rigid_register", "mri_make_bem_surfaces", "grad_unwarp"};
}

mne::StringList bemSurfaces()
{
    return {"inner_skull", "outer_skull", "outer_skin"};
}

void touch(const std::string& path, std::string_view content = "x")
{
    std::filesystem::create_directories(mne::path_from_utf8(path).parent_path());
    static_cast<void>(mne::test::write_file(path, content));
}

// The program names of the recorded calls
mne::StringList programs(const std::vector<mne::StringList>& calls)
{
    mne::StringList names;
    for (const mne::StringList& call : calls)
        names.push_back(call.front());
    return names;
}

} // namespace

//=============================================================================================================

std::string TestMneFlashBem::makeSubject(const std::string& subjectsDir, const std::string& subject, bool withBrain)
{
    const std::string mriDir = subjectsDir + "/" + subject + "/mri";
    std::filesystem::create_directories(mne::path_from_utf8(mriDir + "/flash"));
    mne::test::copy_file(std::string(DATA_DIR "/volume.mgz"), mriDir + "/T1.mgz");
    if (withBrain)
        mne::test::copy_file(std::string(DATA_DIR "/volume.mgz"), mriDir + "/brain.mgz");
    return subjectsDir + "/" + subject;
}

//=============================================================================================================

int TestMneFlashBem::runStubbed(const FreeSurferStub& stub, const std::string& subjectsDir, const mne::StringList& args,
                                const std::string& fail, const std::string& omit, const std::string& mneBinDir)
{
    mne::ProcessOptions options = stub.processOptions(fail, omit);
    options.environment.emplace_back("SUBJECTS_DIR", subjectsDir);
    options.environment.emplace_back("SUBJECT", "synthetic");
    if (!mneBinDir.empty())
        options.environment.emplace_back("MNE_BIN_DIR", mneBinDir);
    options.timeout = std::chrono::milliseconds(30000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, options);
    if (proc.timed_out) {
        return -1;
    }
    m_sLastOutput = proc.std_out + proc.std_err;
    return proc.started && !proc.crashed ? proc.exit_code : -1;
}

//=============================================================================================================

void TestMneFlashBem::compareSurfaces(const std::string& bemFlashDir)
{
    // The .surf files against mne.read_tri(swap=True) of the same .tri, written in millimetres as make_flash_bem does
    for (const std::string& surface : bemSurfaces()) {
        MNE_VERIFY(static_cast<std::int64_t>(std::filesystem::file_size(mne::path_from_utf8(bemFlashDir + "/" + surface + ".tri"))) > 0);
        const auto made = mne::FreeSurferSurface::read_geometry(mne::path_from_utf8((bemFlashDir + "/" + surface + ".surf")));
        MNE_VERIFY2(made.has_value(), surface);
        const auto reference = mne::FreeSurferSurface::read_geometry(mne::path_from_utf8((std::string(DATA_DIR "/") + surface + ".surf")));
        MNE_VERIFY(reference.has_value());
        MNE_COMPARE(made->rr.rows(), reference->rr.rows());
        MNE_VERIFY(made->tris == reference->tris);
        MNE_VERIFY2((made->rr - reference->rr).cwiseAbs().maxCoeff() < 1e-7f, surface);
    }
}

//=============================================================================================================

void TestMneFlashBem::testStubNoFlash30()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_flash_bem executable not found");
    }

    FreeSurferStub stub(mne::utf8_from_path(m_tempDir.file_path("fs_noflash30")), DATA_DIR);
    MNE_VERIFY(stub.install(fsPrograms()));
    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_noflash30"));
    const std::string subjectDir = makeSubject(subjectsDir, "synthetic");
    const std::string mriDir = subjectDir + "/mri";
    const std::string paramDir = mriDir + "/flash/parameter_maps";
    MNE_VERIFY(mne::test::copy_file(DATA_DIR "/volume.mgz", mriDir + "/flash/mef05_001.mgz"));
    MNE_VERIFY(mne::test::copy_file(DATA_DIR "/volume.mgz", mriDir + "/flash/mef05_002.mgz"));

    MNE_COMPARE(runStubbed(stub, subjectsDir, {"--noconvert", "--noflash30"}), 0);

    // The commands of the mne_flash_bem script for already converted flash-5 echoes
    const std::vector<mne::StringList> calls = stub.calls();
    MNE_COMPARE(programs(calls), mne::StringList({"mri_average", "fsl_rigid_register", "mri_convert", "mri_convert", "mri_convert", "mri_make_bem_surfaces"}));
    MNE_COMPARE(calls[0], mne::StringList({"mri_average", "-noconform", mriDir + "/flash/mef05_001.mgz", mriDir + "/flash/mef05_002.mgz", paramDir + "/flash5.mgz"}));
    MNE_COMPARE(calls[1], mne::StringList({"fsl_rigid_register", "-r", mriDir + "/T1.mgz", "-i", paramDir + "/flash5.mgz", "-o", paramDir + "/flash5_reg.mgz"}));
    MNE_COMPARE(calls[2], mne::StringList({"mri_convert", paramDir + "/flash5_reg.mgz", mriDir + "/flash5"}));
    MNE_COMPARE(calls[3], mne::StringList({"mri_convert", mriDir + "/T1.mgz", mriDir + "/T1"}));
    MNE_COMPARE(calls[4], mne::StringList({"mri_convert", mriDir + "/brain.mgz", mriDir + "/brain"}));
    MNE_COMPARE(calls[5], mne::StringList({"mri_make_bem_surfaces", "synthetic"}));

    compareSurfaces(subjectDir + "/bem/flash");
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(subjectDir + "/bem/inner_skull_tmp.tri")));
    MNE_VERIFY(!std::filesystem::is_directory(mne::path_from_utf8(mriDir + "/flash5")));
    MNE_VERIFY(!std::filesystem::is_directory(mne::path_from_utf8(mriDir + "/T1")));
    MNE_VERIFY(!std::filesystem::is_directory(mne::path_from_utf8(mriDir + "/brain")));
}

//=============================================================================================================

void TestMneFlashBem::testStubConvertFlash30Unwarp()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_flash_bem executable not found");
    }

    FreeSurferStub stub(mne::utf8_from_path(m_tempDir.file_path("fs_flash30")), DATA_DIR);
    MNE_VERIFY(stub.install(fsPrograms()));
    MNE_VERIFY(stub.install({"mne_convert_surface"}));
    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_flash30"));
    const std::string subjectDir = makeSubject(subjectsDir, "synthetic");
    const std::string mriDir = subjectDir + "/mri";
    const std::string paramDir = mriDir + "/flash/parameter_maps";
    touch(mriDir + "/T1/COR-001");

    // DICOM directories numbered 002-009, the second numbering the script accepts
    const std::string dicomDir = mne::utf8_from_path(m_tempDir.file_path("dicom"));
    for (const std::string& flash : mne::StringList{"05", "30"}) {
        for (int echo = 2; echo <= 9; ++echo) {
            const std::string dir = std::format("{}/flash{}/{:03}", dicomDir, flash, echo);
            touch(dir + "/b.dcm");
            touch(dir + "/a.dcm");
        }
    }

    const mne::StringList args = {"--flash-dir", dicomDir, "--unwarp", "allegra"};
    MNE_COMPARE(runStubbed(stub, subjectsDir, args, std::string(), std::string(), stub.binDir()), 0);

    const std::vector<mne::StringList> calls = stub.calls();
    mne::StringList expected;
    for (int k = 0; k < 16; ++k)
        expected.push_back("mri_convert");
    for (int k = 0; k < 16; ++k)
        expected.push_back("grad_unwarp");
    expected.push_back("mri_ms_fitparms");
    expected.push_back("mri_synthesize");
    expected.push_back("fsl_rigid_register");
    expected.push_back("mri_convert");
    expected.push_back("mri_convert");
    expected.push_back("mri_make_bem_surfaces");
    expected.push_back("mne_convert_surface");
    expected.push_back("mne_convert_surface");
    expected.push_back("mne_convert_surface");
    MNE_COMPARE(programs(calls), expected);
    // Each echo is converted from the first file of its directory
    MNE_COMPARE(calls[0], mne::StringList({"mri_convert", dicomDir + "/flash05/002/a.dcm", mriDir + "/flash/mef05_002.mgz"}));
    MNE_COMPARE(calls[15], mne::StringList({"mri_convert", dicomDir + "/flash30/009/a.dcm", mriDir + "/flash/mef30_009.mgz"}));
    MNE_COMPARE(calls[16], mne::StringList({"grad_unwarp", "-i", mriDir + "/flash/mef05_002.mgz", "-o", mriDir + "/flash/mef05_002u.mgz", "-unwarp", "allegra"}));
    // mri_ms_fitparms gets the unwarped echoes of both flip angles and the parameter map directory
    MNE_COMPARE(calls[32].size(), 1 + 16 + 1);
    MNE_COMPARE(calls[32][1], mriDir + "/flash/mef05_002u.mgz");
    MNE_COMPARE(calls[32][16], mriDir + "/flash/mef30_009u.mgz");
    MNE_COMPARE(calls[32][17], paramDir);
    MNE_COMPARE(calls[33], mne::StringList({"mri_synthesize", "20", "5", "5", paramDir + "/T1.mgz", paramDir + "/PD.mgz", paramDir + "/flash5.mgz"}));
    // The T1 volume is already in COR format; only brain needs a conversion
    MNE_COMPARE(calls[36], mne::StringList({"mri_convert", mriDir + "/brain.mgz", mriDir + "/brain"}));
    const std::string bemFlashDir = subjectDir + "/bem/flash";
    MNE_COMPARE(calls[38], mne::StringList({"mne_convert_surface", "--tri", bemFlashDir + "/inner_skull.tri", "--surfout", bemFlashDir + "/inner_skull.surf", "--swap", "--mghmri", paramDir + "/flash5_reg.mgz"}));
    compareSurfaces(bemFlashDir);
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(mriDir + "/T1/COR-001")));
    MNE_VERIFY(!std::filesystem::is_directory(mne::path_from_utf8(mriDir + "/brain")));

    // A second run reuses the converted echoes, the parameter maps and the flash-5 volumes; unwarping is repeated
    stub.clearCalls();
    MNE_COMPARE(runStubbed(stub, subjectsDir, args), 0);
    MNE_VERIFY(m_sLastOutput.contains("is already there"));
    MNE_VERIFY(m_sLastOutput.contains("Parameter maps were already computed"));
    MNE_VERIFY(m_sLastOutput.contains("Synthesized flash 5 volume is already there"));
    MNE_VERIFY(m_sLastOutput.contains("Registered flash 5 image is already there"));
    expected.clear();
    for (int k = 0; k < 16; ++k)
        expected.push_back("grad_unwarp");
    expected.push_back("mri_convert");
    expected.push_back("mri_convert");
    expected.push_back("mri_make_bem_surfaces");
    expected.push_back("mne_convert_surface");
    expected.push_back("mne_convert_surface");
    expected.push_back("mne_convert_surface");
    MNE_COMPARE(programs(stub.calls()), expected);
    compareSurfaces(bemFlashDir);
}

//=============================================================================================================

void TestMneFlashBem::testStubFailures()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_flash_bem executable not found");
    }

    FreeSurferStub stub(mne::utf8_from_path(m_tempDir.file_path("fs_fail")), DATA_DIR);
    MNE_VERIFY(stub.install(fsPrograms()));
    const std::string subjectsDir = mne::utf8_from_path(m_tempDir.file_path("subjects_fail"));
    const std::string mriDir = makeSubject(subjectsDir, "synthetic") + "/mri";
    MNE_VERIFY(mne::test::copy_file(DATA_DIR "/volume.mgz", mriDir + "/flash/mef05_001.mgz"));
    const mne::StringList noConvert = {"--noconvert", "--noflash30"};

    // Missing and empty DICOM echo directories
    const std::string dicomDir = mne::utf8_from_path(m_tempDir.file_path("dicom_fail"));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(dicomDir + "/flash05/001")));
    MNE_VERIFY(runStubbed(stub, subjectsDir, {"--noflash30", "--flash-dir", dicomDir}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("is missing"));
    for (int echo = 1; echo <= 8; ++echo)
        MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(std::format("{}/flash05/{:03}", dicomDir, echo))));
    MNE_VERIFY(runStubbed(stub, subjectsDir, {"--noflash30", "--flash-dir", dicomDir}) != 0);
    MNE_VERIFY(m_sLastOutput.contains("No files found"));

    // Every FreeSurfer step that fails stops the run; each run starts from the converted flash-5 echo only
    const std::string paramDir = mriDir + "/flash/parameter_maps";
    const auto reset = [&]() {
        for (const std::string& dir : {mriDir + "/T1", mriDir + "/brain", mriDir + "/flash5", paramDir, subjectsDir + "/synthetic/bem"})
            std::filesystem::remove_all(mne::path_from_utf8(dir));
    };
    for (const std::string& program : mne::StringList{"mri_average", "fsl_rigid_register", "mri_convert", "mri_make_bem_surfaces"}) {
        reset();
        MNE_VERIFY2(runStubbed(stub, subjectsDir, noConvert, program) != 0, program);
        MNE_VERIFY2(m_sLastOutput.contains(program + " failed with exit code 3"), m_sLastOutput);
    }
    reset();
    MNE_VERIFY(runStubbed(stub, subjectsDir, {"--noflash30", "--noconvert", "--unwarp", "x"}, "grad_unwarp") != 0);
    MNE_VERIFY(m_sLastOutput.contains("Could not unwarp with option x"));
    reset();
    MNE_VERIFY(runStubbed(stub, subjectsDir, {"--noconvert"}, "mri_ms_fitparms") != 0);
    MNE_VERIFY(m_sLastOutput.contains("mri_ms_fitparms failed with exit code 3"));

    // A missing .tri file
    reset();
    MNE_VERIFY(runStubbed(stub, subjectsDir, noConvert, std::string(), "outer_skin.tri") != 0);
    MNE_VERIFY(m_sLastOutput.contains("Could not find outer_skin .tri file"));

    // No registered flash-5 volume to read the conversion from
    reset();
    MNE_VERIFY(runStubbed(stub, subjectsDir, noConvert, std::string(), "flash5_reg.mgz") != 0);
    MNE_VERIFY(m_sLastOutput.contains("Could not read MGH file"));

    // No brain volume, and no T1 volume at all
    reset();
    MNE_VERIFY(std::filesystem::remove(mne::path_from_utf8(mriDir + "/brain.mgz")));
    MNE_VERIFY(runStubbed(stub, subjectsDir, noConvert) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Both brain mgz and brain COR volumes missing"));
    reset();
    MNE_VERIFY(std::filesystem::remove(mne::path_from_utf8(mriDir + "/T1.mgz")));
    MNE_VERIFY(mne::test::make_path(mne::path_from_utf8(mriDir + "/T1")));
    MNE_VERIFY(runStubbed(stub, subjectsDir, noConvert) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Both T1 mgz and T1 COR volumes missing"));
    reset();
    MNE_VERIFY(runStubbed(stub, subjectsDir, noConvert) != 0);
    MNE_VERIFY(m_sLastOutput.contains("Could not find T1 reference volume"));
}

//=============================================================================================================

void TestMneFlashBem::testFullRun()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_flash_bem executable not found");
    }
    if (!m_bFreeSurferAvailable) {
        MNE_SKIP("FreeSurfer not available — mri_convert and mri_watershed required");
    }

    //
    // Full flash_bem run requires:
    //  1. FreeSurfer installation (mri_convert, mri_watershed, etc.)
    //  2. Flash MRI data (multi-echo DICOM or pre-converted MGZ)
    //  3. T1 structural data
    //
    // This test is expected to be skipped in most CI environments.
    // It is provided for local development testing when FreeSurfer
    // and appropriate data are available.
    //
    MNE_SKIP("Full flash_bem run requires FreeSurfer and flash MRI data — "
             "enable manually for local testing");
}

//=============================================================================================================

void TestMneFlashBem::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneFlashBem, MNE_TEST(testHelp), MNE_TEST(testVersion), MNE_TEST(testMissingFreeSurferHome), MNE_TEST(testMissingSubjectsDir), MNE_TEST(testMissingSubject), MNE_TEST(testNonExistentSubjectDir), MNE_TEST(testStubNoFlash30), MNE_TEST(testStubConvertFlash30Unwarp), MNE_TEST(testStubFailures), MNE_TEST(testFullRun))
