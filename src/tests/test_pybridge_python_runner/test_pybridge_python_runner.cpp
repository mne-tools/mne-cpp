//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_pybridge_python_runner.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for PythonRunner and PythonTestHelper.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include "../common/python_test_helper.h"
#include "../common/python_guard.h"
#include <mne/base/log.h>
#include <mne/base/temporary_directory.h>
#include <mne/pybridge/python_runner.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cctype>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <cmath>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
/**
 * @brief Tests for PythonRunner and PythonTestHelper.
 */
class TestPythonRunner
{
public:
    void initTestCase();

    // PythonRunner
    void testParseProgressLine();
    void testPythonVersion();
    void testRunCodeHelloWorld();
    void testRunCodeStdErr();
    void testRunCodeExitCode();
    void testRunCodeTimeout();
    void testRunCodeArgumentsAndMultiline();
    void testRunCodeWindowsLineEnds();
    void testRunCodeEnvironmentVars();
    void testIsPackageAvailable();
    void testCallbacks();
    void testEnsureVenvStartFailure();
    void testEnsureVenvCreateInstallAndRun();

    // PythonTestHelper
    void testHelperIsAvailable();
    void testHelperEval();
    void testHelperEvalTimeout();
    void testHelperEvalDouble();
    void testHelperEvalVector();
    void testHelperEvalMatrix();
    void testHelperTestDataPath();

private:
    static PythonRunner runner();

    bool m_bPythonAvailable = false;
};

//=============================================================================================================

PythonRunner TestPythonRunner::runner()
{
    PythonRunnerConfig config = PythonTestHelper::interpreter_config();
    config.timeout = 10s;
    return PythonRunner(config);
}

//=============================================================================================================

void TestPythonRunner::initTestCase()
{
    m_bPythonAvailable = runner().is_python_available();
    Log::debug("Python detection: available= {} MNE_REQUIRE_PYTHON= {}", m_bPythonAvailable, PythonTestHelper::is_python_required());
}

//=============================================================================================================

void TestPythonRunner::testParseProgressLine()
{
    const auto plain = parse_progress_line("[progress] 42.5%");
    MNE_VERIFY(plain);
    MNE_COMPARE(plain->first, 42.5f);
    MNE_VERIFY(plain->second.empty());

    const auto message = parse_progress_line("  [PROGRESS]   7 %  Training epoch 10/50  ");
    MNE_VERIFY(message);
    MNE_COMPARE(message->first, 7.0f);
    MNE_COMPARE(message->second, std::string("Training epoch 10/50"));

    MNE_VERIFY(!parse_progress_line("progress 42%"));
    MNE_VERIFY(!parse_progress_line("[progress]42%"));
    MNE_VERIFY(!parse_progress_line("[progress] 42"));
    MNE_VERIFY(!parse_progress_line("[progress] -5%"));
    MNE_VERIFY(!parse_progress_line("[progress] half%"));
    MNE_VERIFY(!parse_progress_line(""));
}

//=============================================================================================================

void TestPythonRunner::testPythonVersion()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    const std::string version = runner().python_version();
    MNE_VERIFY(!version.empty());
    MNE_VERIFY(std::isdigit(static_cast<unsigned char>(version.front()))); // e.g. "3.12.4"
}

//=============================================================================================================

void TestPythonRunner::testRunCodeHelloWorld()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    const PythonRunnerResult result = runner().run_code("print('Hello World')");
    MNE_VERIFY(result.success);
    MNE_COMPARE(result.exit_code, 0);
    MNE_COMPARE(result.std_out, std::string("Hello World"));
}

//=============================================================================================================

void TestPythonRunner::testRunCodeStdErr()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    const PythonRunnerResult result = runner().run_code("import sys; sys.stderr.write('error msg\\n')");
    MNE_VERIFY(result.success);
    MNE_COMPARE(result.std_err, std::string("error msg"));
}

//=============================================================================================================

void TestPythonRunner::testRunCodeExitCode()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    const PythonRunnerResult result = runner().run_code("import sys; sys.exit(42)");
    MNE_VERIFY(!result.success);
    MNE_COMPARE(result.exit_code, 42);
}

//=============================================================================================================

void TestPythonRunner::testRunCodeTimeout()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    PythonRunnerConfig config = PythonTestHelper::interpreter_config();
    config.timeout = 500ms;
    const PythonRunnerResult result = PythonRunner(config).run_code("import time; time.sleep(30)");
    MNE_VERIFY(!result.success);
    MNE_VERIFY(result.timed_out);
    MNE_VERIFY(result.std_err.find("timed out") != std::string::npos);
}

//=============================================================================================================

void TestPythonRunner::testRunCodeArgumentsAndMultiline()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    const PythonRunnerResult result = runner().run_code("import sys\n"
                                                        "x = int(sys.argv[1])\n"
                                                        "print(x * 3, end='')", // no trailing newline
                                                        {"2"});
    MNE_VERIFY(result.success);
    MNE_COMPARE(result.std_out, std::string("6"));
}

//=============================================================================================================

void TestPythonRunner::testRunCodeWindowsLineEnds()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    // Python on Windows writes text with CR LF; the lines come back without the CR, as on the other platforms
    std::vector<std::string> lines;
    PythonRunner python = runner();
    python.set_line_callback([&lines](PythonChannel, std::string_view line) { lines.emplace_back(line); });
    python.set_progress_callback([](float, std::string_view) {});
    const PythonRunnerResult result = python.run_code("import sys\n"
                                                      "sys.stdout.buffer.write(b'[progress] 50% half\\r\\n7\\r\\n')\n"
                                                      "sys.stderr.buffer.write(b'error msg\\r\\n')");
    MNE_VERIFY(result.success);
    MNE_COMPARE(result.std_out, std::string("[progress] 50% half\n7"));
    MNE_COMPARE(result.std_err, std::string("error msg"));
    MNE_COMPARE(lines, (std::vector<std::string>{"[progress] 50% half", "7", "error msg"}));
    MNE_COMPARE(result.progress_pct, 50.0f);
}

//=============================================================================================================

void TestPythonRunner::testRunCodeEnvironmentVars()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    PythonRunnerConfig config = PythonTestHelper::interpreter_config();
    config.timeout = 10s;
    config.extra_env["MNE_CPP_TEST_VAR"] = "test_value_42";
    const PythonRunnerResult result = PythonRunner(config).run_code("import os; print(os.environ.get('MNE_CPP_TEST_VAR', 'missing'))");
    MNE_VERIFY(result.success);
    MNE_COMPARE(result.std_out, std::string("test_value_42"));
}

//=============================================================================================================

void TestPythonRunner::testIsPackageAvailable()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    const PythonRunner python = runner();
    MNE_VERIFY(python.is_package_available("sys"));
    MNE_VERIFY(python.is_package_available("importlib.util"));
    MNE_VERIFY(!python.is_package_available("nonexistent_package_xyz_12345"));
    MNE_VERIFY(!python.is_package_available("nonexistent_package_xyz_12345.sub"));
    MNE_VERIFY(!python.is_package_available("os'); import shutil; ('")); // not an identifier: never executed
    MNE_VERIFY(!python.is_package_available(""));
}

//=============================================================================================================

void TestPythonRunner::testCallbacks()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    PythonRunner python = runner();
    std::vector<std::string> outLines;
    std::vector<std::string> errLines;
    std::vector<float> progress;
    std::string lastMessage;
    python.set_line_callback([&](PythonChannel channel, std::string_view line) {
        (channel == PythonChannel::StdOut ? outLines : errLines).emplace_back(line);
    });
    python.set_progress_callback([&](float pct, std::string_view message) {
        progress.push_back(pct);
        lastMessage = message;
    });

    const PythonRunnerResult result = python.run_code("import sys\n"
                                                      "print('[progress] 25.0%')\n"
                                                      "print('[progress] 50.0%')\n"
                                                      "sys.stderr.write('warn\\n')\n"
                                                      "print('[progress] 100% finished')\n"
                                                      "print('done')");
    MNE_VERIFY(result.success);
    MNE_COMPARE(progress, (std::vector<float>{25.0f, 50.0f, 100.0f}));
    MNE_COMPARE(lastMessage, std::string("finished"));
    MNE_COMPARE(result.progress_pct, 100.0f);
    MNE_COMPARE(outLines.size(), std::size_t(4));
    MNE_COMPARE(outLines.back(), std::string("done"));
    MNE_COMPARE(errLines, (std::vector<std::string>{"warn"}));
}

//=============================================================================================================

void TestPythonRunner::testEnsureVenvStartFailure()
{
    const TemporaryDirectory dir("test_pybridge_python_runner");
    MNE_VERIFY(dir.is_valid());
    PythonRunnerConfig config;
    config.python_exe = (dir.path() / "no_such_python").string();
    PythonRunner runner(config);

    // Without a venv, setup is a no-op and only launching the configured interpreter fails.
    MNE_VERIFY(runner.venv_python_path().empty());
    MNE_VERIFY(runner.ensure_venv().success);
    MNE_VERIFY(runner.python_version().empty());
    const PythonRunnerResult direct = runner.run_in_venv(dir.path() / "script.py");
    MNE_VERIFY(!direct.success && !direct.timed_out);
    MNE_COMPARE(direct.exit_code, -1);
    MNE_VERIFY(direct.std_err.starts_with("Failed to start Python process:"));

    config.venv_dir = dir.path() / "venv";
    runner.set_config(config);
    const PythonRunnerResult result = runner.ensure_venv();
    MNE_VERIFY(!result.success);
    MNE_VERIFY(result.std_err.starts_with("Failed to start venv creation"));
    MNE_VERIFY(!runner.run_in_venv(dir.path() / "script.py").success);
}

//=============================================================================================================

void TestPythonRunner::testEnsureVenvCreateInstallAndRun()
{
    GUARD_PYTHON(m_bPythonAvailable, "Python not available");

    const TemporaryDirectory dir("test_pybridge_python_runner");
    MNE_VERIFY(dir.is_valid());
    const std::filesystem::path& root = dir.path();
    PythonRunnerConfig config = PythonTestHelper::interpreter_config();
    config.timeout = 60s;
    config.venv_dir = root / "venv";
    config.package_dir = root;                       // no pyproject.toml: skipped with a warning
    config.requirements_file = root / "missing.txt"; // not found: skipped with a warning
    PythonRunner runner(config);

    const PythonRunnerResult created = runner.ensure_venv();
    if (!created.success) {
        MNE_SKIP("The interpreter cannot create virtual environments (no ensurepip)");
    }
    MNE_COMPARE(std::filesystem::path(runner.config().python_exe), runner.venv_python_path());

    const std::filesystem::path script = root / "prefix.py";
    std::ofstream(script) << "import sys\nprint(sys.prefix != sys.base_prefix)\n";
    const PythonRunnerResult inVenv = runner.run_in_venv(script);
    MNE_VERIFY(inVenv.success);
    MNE_COMPARE(inVenv.std_out, std::string("True"));

    // The venv exists now; an unparsable requirement makes pip fail without touching the network.
    std::ofstream(root / "bad.txt") << "this is ==not a requirement\n";
    PythonRunnerConfig badConfig = config;
    badConfig.package_dir.clear();
    badConfig.requirements_file = root / "bad.txt";
    PythonRunner badRunner(badConfig);
    const PythonRunnerResult failed = badRunner.ensure_venv();
    MNE_VERIFY(!failed.success);
    MNE_VERIFY(failed.exit_code != 0);
}

//=============================================================================================================

void TestPythonRunner::testHelperIsAvailable()
{
    // The test helper finds an interpreter exactly when the runner does
    MNE_COMPARE(PythonTestHelper().is_python_available(), runner().is_python_available());
}

//=============================================================================================================

void TestPythonRunner::testHelperEval()
{
    const PythonTestHelper helper;
    GUARD_PYTHON(helper.is_python_available(), "Python not available");

    const PythonRunnerResult result = helper.eval("print(2 + 3)");
    MNE_VERIFY(result.success);
    MNE_COMPARE(result.std_out, std::string("5"));
}

//=============================================================================================================

void TestPythonRunner::testHelperEvalTimeout()
{
    const PythonTestHelper helper;
    GUARD_PYTHON(helper.is_python_available(), "Python not available");

    const PythonRunnerResult result = helper.eval("import time; time.sleep(30)", 500ms);
    MNE_VERIFY(result.timed_out);
    MNE_VERIFY(!helper.eval_double("import time; time.sleep(30); print(1)", 500ms));
}

//=============================================================================================================

void TestPythonRunner::testHelperEvalDouble()
{
    const PythonTestHelper helper;
    GUARD_PYTHON(helper.is_python_available(), "Python not available");

    const std::optional<double> value = helper.eval_double("import math; print(repr(math.pi))");
    MNE_VERIFY(value);
    MNE_COMPARE(*value, 3.141592653589793);
    MNE_VERIFY(!helper.eval_double("print('not a number')"));
}

//=============================================================================================================

void TestPythonRunner::testHelperEvalVector()
{
    const PythonTestHelper helper;
    GUARD_PYTHON(helper.is_python_available(), "Python not available");

    const auto lines = helper.eval_vector("for x in [1.0, 2.0, 3.0, 4.0, 5.0]: print(x)");
    MNE_VERIFY(lines);
    MNE_COMPARE(lines->size(), std::size_t{5});
    MNE_COMPARE((*lines)[0], 1.0);
    MNE_COMPARE((*lines)[4], 5.0);

    const auto mixed = helper.eval_vector("print('1 2 3')\nprint('4')");
    MNE_VERIFY(mixed);
    MNE_COMPARE(mixed->size(), std::size_t{4});
    MNE_COMPARE((*mixed)[2], 3.0);
    MNE_COMPARE((*mixed)[3], 4.0);

    MNE_VERIFY(!helper.eval_vector("print('')"));
}

//=============================================================================================================

void TestPythonRunner::testHelperEvalMatrix()
{
    const PythonTestHelper helper;
    GUARD_PYTHON(helper.is_python_available(), "Python not available");

    const auto mat = helper.eval_matrix("print('1.0 2.0 3.0')\n"
                                        "print('4.0 5.0 6.0')");
    MNE_VERIFY(mat);
    MNE_COMPARE(mat->extent(0), std::size_t{2});
    MNE_COMPARE(mat->extent(1), std::size_t{3});
    MNE_COMPARE(((*mat)[0, 0]), 1.0);
    MNE_COMPARE(((*mat)[1, 2]), 6.0);

    MNE_VERIFY(!helper.eval_matrix("print('1 2')\nprint('3')"));
}

//=============================================================================================================

void TestPythonRunner::testHelperTestDataPath()
{
    const std::filesystem::path path = PythonTestHelper::test_data_path();
    MNE_COMPARE(path.filename().string(), std::string("mne-cpp-test-data"));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestPythonRunner, MNE_TEST(testParseProgressLine), MNE_TEST(testPythonVersion), MNE_TEST(testRunCodeHelloWorld), MNE_TEST(testRunCodeStdErr), MNE_TEST(testRunCodeExitCode), MNE_TEST(testRunCodeTimeout), MNE_TEST(testRunCodeArgumentsAndMultiline), MNE_TEST(testRunCodeWindowsLineEnds), MNE_TEST(testRunCodeEnvironmentVars), MNE_TEST(testIsPackageAvailable), MNE_TEST(testCallbacks), MNE_TEST(testEnsureVenvStartFailure), MNE_TEST(testEnsureVenvCreateInstallAndRun), MNE_TEST(testHelperIsAvailable), MNE_TEST(testHelperEval), MNE_TEST(testHelperEvalTimeout), MNE_TEST(testHelperEvalDouble), MNE_TEST(testHelperEvalVector), MNE_TEST(testHelperEvalMatrix), MNE_TEST(testHelperTestDataPath))
