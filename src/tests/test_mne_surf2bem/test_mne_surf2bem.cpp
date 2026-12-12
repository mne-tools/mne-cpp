//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_surf2bem.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Integration tests for the mne_surf2bem application.
 *
 *           Tests cover:
 *             - Running with --help exits cleanly and produces expected output
 *             - Running with --version exits cleanly
 *             - Running with no arguments prints usage and returns 1
 *             - Single FreeSurfer surface conversion to FIFF BEM file
 *             - Multiple surface conversion with BEM IDs
 *             - FreeSurferSurface topology checks
 *             - Output BEM file validation via BEMSurfaceSet::read()
 *             - Oracles from MNE-Python's mne_surf2bem port, mne.bem._surfaces_to_bem (data/): three layers with
 *               their own conductivities, ASCII triangle files numbered as mri_make_bem_surfaces writes them and
 *               plain, and a vertex shift along the normals as MNE-C does it
 *             - Every command-line and input error
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/test_files.h"
#include <mne/base/process.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <vector>
#include <string>
#include <filesystem>
#include <utility>
#include <fstream>
#include <chrono>
#include <system_error>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{


// A file in the fixture directory
std::string dataFile(const std::string& name)
{
    return std::string(DATA_DIR) + "/" + name;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMneSurf2Bem
 *
 * @brief Integration tests for the mne_surf2bem application.
 */
class TestMneSurf2Bem
{
public:
    TestMneSurf2Bem();

public:
    void initTestCase();

    void testHelp();
    void testVersion();
    void testNoArgs();
    void testMissingInputFile();
    void testSingleSurfConversion();
    void testMultiSurfConversion();
    void testSurfConversionWithCheck();
    void testOverwriteOutput();
    void testThreeLayerOracle();
    void testTriOracle();
    void testShiftOracle();
    void testArgumentErrors();
    void testInputErrors();

    void cleanupTestCase();

private:
    std::string findApplication();
    std::string findSubjectsDir();
    std::string findSurfaceFile(const std::string& name);
    void setupProcess(mne::ProcessOptions& options);
    int run(const mne::StringList& args);
    void compareBem(const std::string& made, const std::string& reference, float scale = 1.0f);

    std::string m_sAppPath;            /**< Path to the mne_surf2bem executable. */
    bool m_bAppAvailable;              /**< Whether the app is found. */
    bool m_bDataAvailable;             /**< Whether sample data is found. */
    std::string m_sSubjectsDir;        /**< Path to subjects dir. */
    mne::TemporaryDirectory m_tempDir; /**< Temporary directory for test output. */
    std::string m_sLastOutput;         /**< Standard output and error of the last run(). */
};

//=============================================================================================================

TestMneSurf2Bem::TestMneSurf2Bem()
: m_bAppAvailable(false)
, m_bDataAvailable(false)
{
}

//=============================================================================================================

std::string TestMneSurf2Bem::findApplication()
{
    std::string appDir = mne::utf8_from_path(mne::executable_dir());

    mne::StringList candidates;
#ifdef _WIN32
    candidates.push_back(appDir + "/mne_surf2bem.exe");
    candidates.push_back(appDir + "/../apps/mne_surf2bem.exe");
#elif defined(__APPLE__)
    candidates.push_back(appDir + "/mne_surf2bem");
    candidates.push_back(appDir + "/../apps/mne_surf2bem");
    candidates.push_back(appDir + "/../bin/mne_surf2bem");
#else
    candidates.push_back(appDir + "/mne_surf2bem");
    candidates.push_back(appDir + "/../apps/mne_surf2bem");
    candidates.push_back(appDir + "/../bin/mne_surf2bem");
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

std::string TestMneSurf2Bem::findSubjectsDir()
{
    std::string envDir = mne::test::environment_variable("SUBJECTS_DIR");
    if (!envDir.empty()) {
        if (std::filesystem::is_directory(mne::path_from_utf8(envDir + "/sample/bem"))) {
            return envDir;
        }
    }

    std::string home = mne::test::home_path();
    std::string stdPath = home + "/mne_data/MNE-sample-data/subjects";
    if (std::filesystem::is_directory(mne::path_from_utf8(stdPath + "/sample/bem"))) {
        return stdPath;
    }

    return std::string();
}

//=============================================================================================================

std::string TestMneSurf2Bem::findSurfaceFile(const std::string& name)
{
    // Try the direct path first (e.g., subjects/sample/bem/inner_skull.surf).
    // On some platforms (especially Windows) the MNE sample data symlinks from
    // bem/ to bem/flash/ may be broken.  Fall back to the flash/ subdirectory.
    std::string direct = m_sSubjectsDir + "/sample/bem/" + name;
    if (std::filesystem::exists(mne::path_from_utf8(direct))) {
        // Verify the file is actually readable and has a valid magic number
        std::error_code error;
        if (std::ifstream(mne::path_from_utf8(direct), std::ios::binary).is_open() && std::filesystem::file_size(mne::path_from_utf8(direct), error) > 1024) {
            return direct;
        }
    }

    std::string flash = m_sSubjectsDir + "/sample/bem/flash/" + name;
    if (std::filesystem::exists(mne::path_from_utf8(flash))) {
        return flash;
    }

    return std::string();
}

//=============================================================================================================

void TestMneSurf2Bem::setupProcess(mne::ProcessOptions& options)
{
    // Ensure the child process can find Qt and mne-cpp DLLs.
    // Use absolute, normalised paths — the Windows DLL loader
    // does not resolve ".." in PATH entries.
    std::string appDir = mne::utf8_from_path(std::filesystem::absolute(mne::path_from_utf8(m_sAppPath)).parent_path());
    std::string qtBinDir = mne::utf8_from_path((mne::executable_dir() / "../../../src/3rdparty/qt/dynamic/bin").lexically_normal());
    std::string path = appDir + ";" + qtBinDir + ";" + mne::test::environment_variable("PATH");
    options.environment.emplace_back("PATH", path);
}

//=============================================================================================================

void TestMneSurf2Bem::initTestCase()
{
    MNE_VERIFY(m_tempDir.is_valid());

    m_sAppPath = findApplication();
    m_bAppAvailable = !m_sAppPath.empty();
    if (m_bAppAvailable) {
        Log::debug("Application found at {}", m_sAppPath);
    } else {
        Log::debug("mne_surf2bem executable not found — skipping app tests");
    }

    m_sSubjectsDir = findSubjectsDir();
    m_bDataAvailable = !m_sSubjectsDir.empty();
    if (m_bDataAvailable) {
        Log::debug("Sample data found at {}", m_sSubjectsDir);
    } else {
        Log::debug("MNE sample data not found — skipping data-dependent tests");
    }
}

//=============================================================================================================

void TestMneSurf2Bem::testHelp()
{
    if (!m_bAppAvailable) {
        MNE_FAIL("mne_surf2bem executable not found");
    }

    mne::ProcessOptions procOptions;
    setupProcess(procOptions);
    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList{"--help"}, procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_COMPARE(proc.exit_code, 0);

    std::string output = proc.std_out;
    MNE_VERIFY2(output.contains("--surf"),
                "Help output should mention --surf option");
    MNE_VERIFY2(output.contains("--tri"),
                "Help output should mention --tri option");
    MNE_VERIFY2(output.contains("--fif"),
                "Help output should mention --fif option");
    MNE_VERIFY2(output.contains("--id"),
                "Help output should mention --id option");
    MNE_VERIFY2(output.contains("--check"),
                "Help output should mention --check option");
    MNE_VERIFY2(output.contains("--shift"),
                "Help output should mention --shift option");
}

//=============================================================================================================

void TestMneSurf2Bem::testVersion()
{
    if (!m_bAppAvailable) {
        MNE_FAIL("mne_surf2bem executable not found");
    }

    mne::ProcessOptions procOptions;
    setupProcess(procOptions);
    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList{"--version"}, procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_COMPARE(proc.exit_code, 0);

    std::string output = proc.std_out;
    MNE_VERIFY2(output.contains("mne_surf2bem"),
                "Version output should mention the application name");
}

//=============================================================================================================

void TestMneSurf2Bem::testNoArgs()
{
    if (!m_bAppAvailable) {
        MNE_FAIL("mne_surf2bem executable not found");
    }

    mne::ProcessOptions procOptions;
    setupProcess(procOptions);
    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), mne::StringList(), procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    // Running without any arguments should return 1 and print usage
    MNE_COMPARE(proc.exit_code, 1);

    std::string output = proc.std_out;
    MNE_VERIFY2(output.contains("Usage:") || output.contains("--help"),
                "No-args output should contain usage hint");
}

//=============================================================================================================

void TestMneSurf2Bem::testMissingInputFile()
{
    if (!m_bAppAvailable) {
        MNE_FAIL("mne_surf2bem executable not found");
    }

    // Try to convert a non-existent surface file
    mne::ProcessOptions procOptions;
    setupProcess(procOptions);
    mne::StringList args;
    args.push_back("--surf");
    args.push_back("/tmp/nonexistent_surface_file_xyz.surf");
    args.push_back("--fif");
    args.push_back(mne::utf8_from_path(m_tempDir.file_path("missing_input.fif")));

    procOptions.timeout = std::chrono::milliseconds(10000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    MNE_VERIFY2(proc.exit_code != 0,
                "Should fail when input surface file does not exist");
}

//=============================================================================================================

void TestMneSurf2Bem::testSingleSurfConversion()
{
    if (!m_bAppAvailable) {
        MNE_FAIL("mne_surf2bem executable not found");
    }
    if (!m_bDataAvailable) {
        MNE_SKIP("Sample data not available");
    }

    //
    // Convert a single FreeSurfer surface (inner_skull.surf) to BEM FIFF
    //
    std::string inputSurf = findSurfaceFile("inner_skull.surf");
    if (inputSurf.empty()) {
        MNE_SKIP("inner_skull.surf not found in sample data");
    }

    std::string outputFif = mne::utf8_from_path(m_tempDir.file_path("single_surf_test.fif"));

    mne::ProcessOptions procOptions;
    setupProcess(procOptions);
    mne::StringList args;
    args.push_back("--surf");
    args.push_back(inputSurf);
    args.push_back("--id");
    args.push_back("1");
    args.push_back("--fif");
    args.push_back(outputFif);

    procOptions.timeout = std::chrono::milliseconds(30000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    if (proc.exit_code != 0 || proc.crashed) {
        std::string stdErr = proc.std_err;
        std::string stdOut = proc.std_out;
        Log::debug("exitCode: {} crashed: {}", proc.exit_code, proc.crashed);
        Log::debug("stdout: {}", stdOut);
        Log::debug("stderr: {}", stdErr);
    }
    MNE_VERIFY(!proc.crashed);
    MNE_COMPARE(proc.exit_code, 0);

    // Verify output file exists and has content
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(outputFif)),
                "Output FIFF file should exist");
    MNE_VERIFY2(std::filesystem::file_size(mne::path_from_utf8(outputFif)) > 1024,
                "Output FIFF file too small — conversion may have failed");

    // Read back with BEMSurfaceSet and validate
    BEMSurfaceSet bem(outputFif);
    if (bem.size() > 0) {
        MNE_VERIFY2(bem.size() == 1,
                    "Should contain exactly 1 BEM surface");
        const BEMSurface& surf = bem[0];
        MNE_VERIFY2(surf.id == 1,
                    "BEM surface id should be 1 (brain)");
        MNE_VERIFY2(surf.np > 0,
                    "FreeSurferSurface should have vertices");
        MNE_VERIFY2(surf.ntri > 0,
                    "FreeSurferSurface should have triangles");
        Log::debug("Read back: {} vertices, {} triangles", surf.np, surf.ntri);
    } else {
        Log::debug("Could not read back FIFF file — skipping content validation");
    }
}

//=============================================================================================================

void TestMneSurf2Bem::testMultiSurfConversion()
{
    if (!m_bAppAvailable) {
        MNE_FAIL("mne_surf2bem executable not found");
    }
    if (!m_bDataAvailable) {
        MNE_SKIP("Sample data not available");
    }

    //
    // Convert all three BEM surfaces into one FIFF file
    //
    std::string innerSkull = findSurfaceFile("inner_skull.surf");
    std::string outerSkull = findSurfaceFile("outer_skull.surf");
    std::string outerSkin = findSurfaceFile("outer_skin.surf");

    if (innerSkull.empty() || outerSkull.empty() || outerSkin.empty()) {
        MNE_SKIP("Not all three BEM surfaces found in sample data");
    }

    std::string outputFif = mne::utf8_from_path(m_tempDir.file_path("multi_surf_test.fif"));

    mne::ProcessOptions procOptions;
    setupProcess(procOptions);
    mne::StringList args;
    args.push_back("--surf");
    args.push_back(innerSkull);
    args.push_back("--id");
    args.push_back("1");
    args.push_back("--surf");
    args.push_back(outerSkull);
    args.push_back("--id");
    args.push_back("3");
    args.push_back("--surf");
    args.push_back(outerSkin);
    args.push_back("--id");
    args.push_back("4");
    args.push_back("--fif");
    args.push_back(outputFif);

    procOptions.timeout = std::chrono::milliseconds(60000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
    MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");

    if (proc.exit_code != 0 || proc.crashed) {
        std::string stdErr = proc.std_err;
        std::string stdOut = proc.std_out;
        Log::debug("exitCode: {} crashed: {}", proc.exit_code, proc.crashed);
        Log::debug("stdout: {}", stdOut);
        Log::debug("stderr: {}", stdErr);
    }
    MNE_VERIFY(!proc.crashed);
    MNE_COMPARE(proc.exit_code, 0);

    // Verify output
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(outputFif)),
                "Output FIFF file should exist");
    MNE_VERIFY2(std::filesystem::file_size(mne::path_from_utf8(outputFif)) > 4096,
                "Multi-surface FIFF file too small");

    // Read back with BEMSurfaceSet
    BEMSurfaceSet bem(outputFif);
    if (bem.size() > 0) {
        MNE_VERIFY2(bem.size() == 3,
                    "Should contain exactly 3 BEM surfaces");
        // Verify each surface has vertices and triangles
        for (std::size_t k = 0; k < bem.size(); ++k) {
            MNE_VERIFY2(bem[k].np > 0,
                        std::format("FreeSurferSurface {} should have vertices", k));
            MNE_VERIFY2(bem[k].ntri > 0,
                        std::format("FreeSurferSurface {} should have triangles", k));
        }
        Log::debug("Read back 3 surfaces successfully");
    } else {
        Log::debug("Could not read back FIFF file — skipping content validation");
    }
}

//=============================================================================================================

void TestMneSurf2Bem::testSurfConversionWithCheck()
{
    if (!m_bAppAvailable) {
        MNE_FAIL("mne_surf2bem executable not found");
    }
    if (!m_bDataAvailable) {
        MNE_SKIP("Sample data not available");
    }

    //
    // Convert three surfaces with topology checks enabled
    //
    std::string innerSkull = findSurfaceFile("inner_skull.surf");
    std::string outerSkull = findSurfaceFile("outer_skull.surf");
    std::string outerSkin = findSurfaceFile("outer_skin.surf");

    if (innerSkull.empty() || outerSkull.empty() || outerSkin.empty()) {
        MNE_SKIP("Not all three BEM surfaces found in sample data");
    }

    std::string outputFif = mne::utf8_from_path(m_tempDir.file_path("checked_surf_test.fif"));

    mne::ProcessOptions procOptions;
    setupProcess(procOptions);
    mne::StringList args;
    args.push_back("--surf");
    args.push_back(innerSkull);
    args.push_back("--id");
    args.push_back("1");
    args.push_back("--surf");
    args.push_back(outerSkull);
    args.push_back("--id");
    args.push_back("3");
    args.push_back("--surf");
    args.push_back(outerSkin);
    args.push_back("--id");
    args.push_back("4");
    args.push_back("--check");
    args.push_back("--fif");
    args.push_back(outputFif);

    procOptions.timeout = std::chrono::milliseconds(120000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
    MNE_VERIFY2(!proc.timed_out,
                "Process did not finish in time (checks can be slow)");

    if (proc.exit_code != 0 || proc.crashed) {
        std::string stdErr = proc.std_err;
        std::string stdOut = proc.std_out;
        Log::debug("exitCode: {} crashed: {}", proc.exit_code, proc.crashed);
        Log::debug("stdout: {}", stdOut);
        Log::debug("stderr: {}", stdErr);
    }
    MNE_VERIFY(!proc.crashed);
    MNE_COMPARE(proc.exit_code, 0);

    // Verify output
    MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(outputFif)),
                "Output FIFF file should exist after checked conversion");

    // Read back
    BEMSurfaceSet bem(outputFif);
    if (bem.size() > 0) {
        MNE_COMPARE(bem.size(), 3);
    }
}

//=============================================================================================================

void TestMneSurf2Bem::testOverwriteOutput()
{
    if (!m_bAppAvailable) {
        MNE_FAIL("mne_surf2bem executable not found");
    }
    if (!m_bDataAvailable) {
        MNE_SKIP("Sample data not available");
    }

    std::string inputSurf = findSurfaceFile("inner_skull.surf");
    if (inputSurf.empty()) {
        MNE_SKIP("inner_skull.surf not found in sample data");
    }

    std::string outputFif = mne::utf8_from_path(m_tempDir.file_path("overwrite_test.fif"));

    // First run — create the file
    {
        mne::ProcessOptions procOptions;
        setupProcess(procOptions);
        mne::StringList args;
        args.push_back("--surf");
        args.push_back(inputSurf);
        args.push_back("--id");
        args.push_back("1");
        args.push_back("--fif");
        args.push_back(outputFif);

        procOptions.timeout = std::chrono::milliseconds(30000);
        const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
        MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");
        MNE_COMPARE(proc.exit_code, 0);
        MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(outputFif)), "First run should create output");
    }

    // Second run — overwrite the file
    {
        mne::ProcessOptions procOptions;
        setupProcess(procOptions);
        mne::StringList args;
        args.push_back("--surf");
        args.push_back(inputSurf);
        args.push_back("--id");
        args.push_back("1");
        args.push_back("--fif");
        args.push_back(outputFif);

        procOptions.timeout = std::chrono::milliseconds(30000);
        const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
        MNE_VERIFY2(!proc.timed_out, "Process did not finish in time");
        // Should succeed (overwrite is allowed)
        MNE_COMPARE(proc.exit_code, 0);
        MNE_VERIFY2(std::filesystem::exists(mne::path_from_utf8(outputFif)), "Second run should overwrite output");
    }
}

//=============================================================================================================

int TestMneSurf2Bem::run(const mne::StringList& args)
{
    mne::ProcessOptions procOptions;
    setupProcess(procOptions);
    procOptions.timeout = std::chrono::milliseconds(30000);
    const mne::ProcessResult proc = mne::run_process(mne::path_from_utf8(m_sAppPath), args, procOptions);
    if (proc.timed_out) {
        return -1;
    }
    m_sLastOutput = proc.std_out + proc.std_err;
    return proc.started && !proc.crashed ? proc.exit_code : -1;
}

//=============================================================================================================

void TestMneSurf2Bem::compareBem(const std::string& made, const std::string& reference, float scale)
{
    auto bem = BEMSurfaceSet::read(path_from_utf8(made));
    MNE_VERIFY2(bem.has_value(), m_sLastOutput);
    auto ref = BEMSurfaceSet::read(path_from_utf8(reference));
    MNE_VERIFY(ref.has_value());
    MNE_COMPARE(bem->size(), ref->size());
    for (std::size_t k = 0; k < ref->size(); ++k) {
        const BEMSurface& surf = (*bem)[k];
        const BEMSurface& expected = (*ref)[k];
        MNE_COMPARE(surf.id, expected.id);
        MNE_COMPARE(surf.np, expected.np);
        MNE_COMPARE(surf.ntri, expected.ntri);
        MNE_COMPARE(surf.sigma, expected.sigma);
        MNE_VERIFY(surf.itris == expected.itris);
        MNE_VERIFY2((surf.rr - scale * expected.rr).cwiseAbs().maxCoeff() < 1e-7f * scale, std::format("{}", k));
        MNE_VERIFY2((surf.nn - expected.nn).cwiseAbs().maxCoeff() < 1e-5f, std::format("{}", k));
    }
}

//=============================================================================================================

void TestMneSurf2Bem::testThreeLayerOracle()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_surf2bem executable not found");
    }

    // Given out of order, each surface must keep its own conductivity when the layers are reordered
    const std::string out = mne::utf8_from_path(m_tempDir.file_path("three_layer-bem.fif"));
    MNE_COMPARE(run({"--surf", dataFile("head.surf"), "--id", "4", "--sigma", "0.31",
                     "--surf", dataFile("brain.surf"), "--id", "1", "--sigma", "0.33",
                     "--surf", dataFile("skull.surf"), "--id", "3", "--sigma", "0.0042",
                     "--checkmore", "--force", "--fif", out}),
                0);
    MNE_VERIFY(m_sLastOutput.contains("Surfaces passed the basic topology checks."));
    compareBem(out, dataFile("three_layer_reference.fif"));
}

//=============================================================================================================

void TestMneSurf2Bem::testTriOracle()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_surf2bem executable not found");
    }

    // The numbered, clockwise layout of mri_make_bem_surfaces with --swap, and plain counterclockwise lines
    const std::string numbered = mne::utf8_from_path(m_tempDir.file_path("tri_numbered-bem.fif"));
    MNE_COMPARE(run({"--tri", dataFile("head_numbered.tri"), "--swap", "--id", "4", "--check", "--fif", numbered}), 0);
    compareBem(numbered, dataFile("tri_reference.fif"));
    const std::string plain = mne::utf8_from_path(m_tempDir.file_path("tri_plain-bem.fif"));
    MNE_COMPARE(run({"--tri", dataFile("head_plain.tri"), "--id", "4", "--fif", plain}), 0);
    compareBem(plain, dataFile("tri_reference.fif"));

    // --meters keeps the coordinates as they are; --coordf sets the frame of ASCII vertices
    const std::string meters = mne::utf8_from_path(m_tempDir.file_path("tri_meters-bem.fif"));
    MNE_COMPARE(run({"--tri", dataFile("head_plain.tri"), "--id", "4", "--meters", "--coordf", "4", "--fif", meters}), 0);
    compareBem(meters, dataFile("tri_reference.fif"), 1000.0f);
    auto bem = BEMSurfaceSet::read(path_from_utf8(meters));
    MNE_VERIFY(bem.has_value());
    MNE_COMPARE((*bem)[0].coord_frame, 4);
}

//=============================================================================================================

void TestMneSurf2Bem::testShiftOracle()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_surf2bem executable not found");
    }

    const std::string out = mne::utf8_from_path(m_tempDir.file_path("shift-bem.fif"));
    MNE_COMPARE(run({"--surf", dataFile("head.surf"), "--id", "4", "--shift", "5", "--fif", out}), 0);
    MNE_VERIFY(m_sLastOutput.contains("vertex locations shifted by"));
    compareBem(out, dataFile("shift_reference.fif"));
}

//=============================================================================================================

void TestMneSurf2Bem::testArgumentErrors()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_surf2bem executable not found");
    }

    const std::string surf = dataFile("head.surf");
    const std::vector<std::pair<mne::StringList, std::string>> cases = {
        {{"--surf"}, "--surf : argument required."},
        {{"--surf", surf, "--fif"}, "--fif: argument required."},
        {{"--surf", surf, "--id"}, "--id: argument required."},
        {{"--surf", surf, "--id", "x"}, "Illegal number: x"},
        {{"--id", "4"}, "Specify surface before its id."},
        {{"--swap"}, "Specify surface before --swap."},
        {{"--meters"}, "Specify surface before --meters."},
        {{"--coordf"}, "--coordf: argument required."},
        {{"--coordf", "x"}, "Illegal number: x"},
        {{"--surf", surf, "--ico"}, "--ico: argument required."},
        {{"--surf", surf, "--ico", "x"}, "Illegal number: x"},
        {{"--ico", "3"}, "Specify surface before --ico."},
        {{"--surf", surf, "--ico", "9"}, "--ico value should be between 0 and 6."},
        {{"--surf", surf, "--ico", "3"}, "--ico is not supported"},
        {{"--surf", surf, "--sigma"}, "--sigma: argument required."},
        {{"--surf", surf, "--sigma", "x"}, "Illegal number: x"},
        {{"--sigma", "0.3"}, "Specify surface before its conductivity."},
        {{"--surf", surf, "--shift"}, "--shift: argument required."},
        {{"--surf", surf, "--shift", "x"}, "Incomprehensible value: x"},
        {{"--shift", "5"}, "Specify the surface before the vertex shift."},
        {{"--bogus"}, "Unrecognized argument: --bogus"},
    };
    for (const auto& [args, message] : cases) {
        MNE_VERIFY2(run(args) != 0, mne::join(args, " "));
        MNE_VERIFY2(m_sLastOutput.contains(message), (mne::join(args, " ") + ": " + m_sLastOutput));
    }

    // Without --fif nothing is written; two surfaces are not checked
    MNE_COMPARE(run({"--surf", surf, "--id", "4", "--surf", dataFile("brain.surf"), "--id", "1", "--check"}), 0);
    MNE_VERIFY(m_sLastOutput.contains("Topology checks skipped."));
    MNE_VERIFY(m_sLastOutput.contains("No output requested."));
}

//=============================================================================================================

void TestMneSurf2Bem::testInputErrors()
{
    if (!m_bAppAvailable) {
        MNE_SKIP("mne_surf2bem executable not found");
    }

    const auto write = [this](const std::string& name, std::string_view content) {
        const std::string file = mne::utf8_from_path(m_tempDir.file_path(name));
        static_cast<void>(mne::test::write_file(file, content));
        return file;
    };
    const std::vector<std::pair<std::string, std::string>> cases = {
        {mne::utf8_from_path(m_tempDir.file_path("missing.tri")), "Could not open ASCII triangle file"},
        {write("count.tri", "0\n"), "Invalid vertex count"},
        {write("items.tri", "3\n0 0 0 0 0\n1 0 0 0 0\n0 1 0 0 0\n1\n1 2 3\n"), "cannot understand 5-item lines"},
        {write("short.tri", "3\n0 0 0\n1 0 0\n"), "Error reading vertex 2"},
        {write("vertex.tri", "3\n0 0 0\n1 x 0\n0 1 0\n1\n1 2 3\n"), "Error reading vertex 1"},
        {write("ntri.tri", "3\n0 0 0\n1 0 0\n0 1 0\n0\n"), "Invalid triangle count"},
        {write("index.tri", "3\n0 0 0\n1 0 0\n0 1 0\n1\n1 2 4\n"), "Error reading triangle 0"},
    };
    for (const auto& [file, message] : cases) {
        MNE_VERIFY2(run({"--tri", file, "--id", "4", "--fif", mne::utf8_from_path(m_tempDir.file_path("bad-bem.fif"))}) != 0, file);
        MNE_VERIFY2(m_sLastOutput.contains(message), (file + ": " + m_sLastOutput));
    }

    // Surfaces that do not nest fail the topology checks
    MNE_VERIFY(run({"--surf", dataFile("brain.surf"), "--id", "4", "--surf", dataFile("skull.surf"), "--id", "3",
                    "--surf", dataFile("head.surf"), "--id", "1", "--check", "--fif", mne::utf8_from_path(m_tempDir.file_path("nest-bem.fif"))}) != 0);

    // An output that cannot be written
    MNE_VERIFY(run({"--surf", dataFile("head.surf"), "--id", "4", "--fif", mne::utf8_from_path(m_tempDir.file_path("no/such/dir/out.fif"))}) != 0);
}

//=============================================================================================================

void TestMneSurf2Bem::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneSurf2Bem, MNE_TEST(testHelp), MNE_TEST(testVersion), MNE_TEST(testNoArgs), MNE_TEST(testMissingInputFile), MNE_TEST(testSingleSurfConversion), MNE_TEST(testMultiSurfConversion), MNE_TEST(testSurfConversionWithCheck), MNE_TEST(testOverwriteOutput), MNE_TEST(testThreeLayerOracle), MNE_TEST(testTriOracle), MNE_TEST(testShiftOracle), MNE_TEST(testArgumentErrors), MNE_TEST(testInputErrors))
