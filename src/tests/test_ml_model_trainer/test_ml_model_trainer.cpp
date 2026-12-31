//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_ml_model_trainer.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for ModelTrainer — Python training bridge wrapper.
 *           Tests prerequisite checking and trivial script execution.
 *           Requires Python on the system; tests degrade gracefully if absent.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/log.h>
#include <mne/base/temporary_directory.h>
#ifndef WASMBUILD
#include <mne/ml/model_trainer.h>
#include <mne/pybridge/python_runner.h>
#include "../common/python_test_helper.h"

#include "../common/python_guard.h"
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <format>
#include <fstream>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

#ifndef WASMBUILD
using namespace mne;
#endif

//=============================================================================================================
/**
 * DECLARE CLASS TestMLModelTrainer
 *
 * @brief Tests for ModelTrainer Python bridge.
 */
class TestMLModelTrainer
{
public:
    void initTestCase();

    void testConstruction();
    void testCheckPrerequisitesStdlib();
    void testCheckPrerequisitesNonexistent();
    void testRunTrivialScript();
    void testRunnerAccess();

    void cleanupTestCase();

private:
    mne::TemporaryDirectory m_tempDir{"test_ml_model_trainer"};
    bool m_pythonAvailable = false;
};

//=============================================================================================================

void TestMLModelTrainer::initTestCase()
{
#ifndef WASMBUILD
    ModelTrainer trainer(PythonTestHelper::interpreter_config());
    m_pythonAvailable = trainer.runner().is_python_available();
    Log::debug("Python detection: available= {} MNE_REQUIRE_PYTHON= {}", m_pythonAvailable, PythonTestHelper::is_python_required());
#endif
    MNE_VERIFY(m_tempDir.is_valid());
}

//=============================================================================================================

void TestMLModelTrainer::testConstruction()
{
#ifndef WASMBUILD
    // Default construction should not crash
    ModelTrainer trainer;

    // Construction with config
    PythonRunnerConfig config;
    config.python_exe = "python3";
    ModelTrainer trainerWithConfig(config);
#endif
}

//=============================================================================================================

void TestMLModelTrainer::testCheckPrerequisitesStdlib()
{
#ifndef WASMBUILD
    GUARD_PYTHON(m_pythonAvailable, "Python not available for ModelTrainer");

    ModelTrainer trainer(PythonTestHelper::interpreter_config());

    // "os" is always available in Python standard library
    const mne::StringList missing = trainer.check_prerequisites({"os"});
    MNE_VERIFY2(missing.empty(), ("Expected 'os' to be importable, missing: " + mne::join(missing, ", ")).c_str());
#endif
}

//=============================================================================================================

void TestMLModelTrainer::testCheckPrerequisitesNonexistent()
{
#ifndef WASMBUILD
    GUARD_PYTHON(m_pythonAvailable, "Python not available for ModelTrainer");

    ModelTrainer trainer(PythonTestHelper::interpreter_config());

    // A nonexistent package should appear in the missing list
    const mne::StringList missing = trainer.check_prerequisites({"os", "nonexistent_xyz_package_12345"});
    MNE_VERIFY2(missing == mne::StringList{"nonexistent_xyz_package_12345"},
                "Nonexistent package should be reported as missing");
#endif
}

//=============================================================================================================

void TestMLModelTrainer::testRunTrivialScript()
{
#ifndef WASMBUILD
    GUARD_PYTHON(m_pythonAvailable, "Python not available for ModelTrainer");

    // Write a trivial Python script
    const std::filesystem::path scriptPath = m_tempDir.file_path("trivial.py");
    std::ofstream file(scriptPath);
    MNE_VERIFY(file.is_open());
    file << "print('hello from trainer')\n";
    file.close();

    ModelTrainer trainer(PythonTestHelper::interpreter_config());
    const PythonRunnerResult result = trainer.run(scriptPath, {});

    MNE_VERIFY2(result.success, std::format("Script failed: exit={}, stderr={}", result.exit_code, result.std_err).c_str());
    MNE_COMPARE(result.std_out, std::string("hello from trainer"));
#endif
}

//=============================================================================================================

void TestMLModelTrainer::testRunnerAccess()
{
#ifndef WASMBUILD
    ModelTrainer trainer;

    // The runner() accessor should return a valid reference
    PythonRunner& runner = trainer.runner();
    // The accessor returns the trainer's own runner, so configuration changes reach the next run
    PythonRunnerConfig config = runner.config();
    config.python_exe = "python-that-does-not-exist";
    runner.set_config(config);
    MNE_VERIFY(!trainer.run("unused.py").success);
#endif
}

//=============================================================================================================

void TestMLModelTrainer::cleanupTestCase()
{
}

//=============================================================================================================

MNE_TEST_MAIN(TestMLModelTrainer, MNE_TEST(testConstruction), MNE_TEST(testCheckPrerequisitesStdlib), MNE_TEST(testCheckPrerequisitesNonexistent), MNE_TEST(testRunTrivialScript), MNE_TEST(testRunnerAccess))
