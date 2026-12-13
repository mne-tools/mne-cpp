//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_test.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The test framework of MNE-CPP (src/tests/common/mne_test.h, T26.1): its checks, data tables and hooks in
 *           a passing suite, and a failing suite run as a second process whose output and exit code are checked.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"

#include <mne/base/process.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

//=============================================================================================================
// DEFINE LOCAL CLASSES
//=============================================================================================================

namespace
{

#ifdef _WIN32
constexpr const char* kSelf = "test_mne_test.exe";
#else
constexpr const char* kSelf = "test_mne_test";
#endif

/** Every check that passes, the hooks in their order and the data tables. */
class TestFramework
{
public:
    void initTestCase()
    {
        m_events.emplace_back("initTestCase");
    }

    void init()
    {
        m_events.emplace_back("init");
    }

    void cleanup()
    {
        m_events.emplace_back("cleanup");
    }

    /** Qt Test's comparison of floating-point values: relative 1e-12 (double) and 1e-5 (float), absolute near zero. */
    void floatingPoint()
    {
        MNE_VERIFY(mne::test::detail::equal(1.0, 1.0 + 1e-13));
        MNE_VERIFY(!mne::test::detail::equal(1.0, 1.0 + 1e-11));
        MNE_VERIFY(mne::test::detail::equal(1.0f, 1.0f + 1e-6f));
        MNE_VERIFY(!mne::test::detail::equal(1.0f, 1.0f + 1e-4f));
        MNE_VERIFY(mne::test::detail::equal(0.0, 1e-13));
        MNE_VERIFY(!mne::test::detail::equal(0.0, 1e-11));
        const double nan = std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        MNE_VERIFY(mne::test::detail::equal(nan, nan));
        MNE_VERIFY(mne::test::detail::equal(inf, inf));
        MNE_VERIFY(!mne::test::detail::equal(-inf, inf));
        MNE_VERIFY(!mne::test::detail::equal(1.0, nan));
        MNE_COMPARE(0.1 + 0.2, 0.3);
        // Qt's qFuzzyCompare and qFuzzyIsNull
        MNE_VERIFY(mne::test::fuzzy_compare(1.0, 1.0 + 1e-13));
        MNE_VERIFY(!mne::test::fuzzy_compare(1.0, 1.0 + 1e-11));
        MNE_VERIFY(mne::test::fuzzy_compare(-59.5238f, -59.5238f * (1.0f + 1e-6f)));
        MNE_VERIFY(!mne::test::fuzzy_compare(0.0, 1e-300));
        MNE_VERIFY(mne::test::fuzzy_is_null(1e-13));
        MNE_VERIFY(!mne::test::fuzzy_is_null(1e-11));
        MNE_VERIFY(mne::test::fuzzy_is_null(-1e-6f));
        MNE_VERIFY(!mne::test::fuzzy_is_null(1e-4f));
    }

    /** QDir::homePath(): the home folder with forward slashes. */
    void homePath()
    {
        const std::string home = mne::test::home_path();
        MNE_VERIFY(!home.empty());
        MNE_VERIFY(home.find('\\') == std::string::npos);
        MNE_VERIFY(std::filesystem::is_directory(std::filesystem::path(home)));
    }

    /** qputenv() and qunsetenv(). */
    void environment()
    {
        MNE_VERIFY(mne::test::set_environment("MNE_TEST_ENVIRONMENT", "value 1"));
        const char* value = std::getenv("MNE_TEST_ENVIRONMENT");
        MNE_VERIFY(value != nullptr);
        MNE_COMPARE(std::string(value), std::string("value 1"));
        MNE_VERIFY(mne::test::unset_environment("MNE_TEST_ENVIRONMENT"));
        MNE_VERIFY(std::getenv("MNE_TEST_ENVIRONMENT") == nullptr);
    }

    void stringsAndIntegers()
    {
        const std::string text = "abc";
        MNE_COMPARE(text, "abc");
        MNE_COMPARE(std::string_view("x"), std::string("x"));
        MNE_COMPARE(static_cast<int>(text.size()), 3);
        // Integers of different signedness compare by value
        MNE_COMPARE(text.size(), 3);
        MNE_VERIFY(!mne::test::detail::equal(-1, static_cast<std::size_t>(-1)));
        // A flag compares with 0 and 1 by value
        MNE_COMPARE(false, 0);
        MNE_COMPARE(1, true);
        MNE_VERIFY(!mne::test::detail::equal(true, 2) && !mne::test::detail::equal(0u, true));
        MNE_VERIFY2(text.size() == 3, "three letters");
        MNE_VERIFY2(text.size() == 3, std::string("three letters"));
    }

    void square_data()
    {
        mne::test::add_column<double>("x");
        mne::test::add_column<double>("expected");
        mne::test::add_column<std::string>("name");
        // Integer literals become doubles in a double column
        mne::test::new_row("two") << 2 << 4.0 << "two";
        mne::test::add_row("x=%d", 3) << 3.0 << 9 << std::string("three");
    }

    void square()
    {
        MNE_FETCH(double, x);
        MNE_FETCH(double, expected);
        MNE_FETCH(std::string, name);
        MNE_COMPARE(x * x, expected);
        MNE_VERIFY(!name.empty());
        MNE_VERIFY(mne::test::current_data_tag() == name || mne::test::current_data_tag() == "x=3");
        m_rows.push_back(mne::test::current_data_tag());
    }

    void skipped()
    {
        MNE_SKIP("the framework's skip");
    }

    void hooksAndRows()
    {
        // initTestCase, then init and cleanup around every function and row before this one
        MNE_COMPARE(m_events.front(), std::string("initTestCase"));
        MNE_COMPARE(static_cast<int>(m_events.size()), 1 + 2 * 5 + 1);
        MNE_COMPARE(m_rows, (std::vector<std::string>{"two", "x=3"}));
    }

    /** Polling until a value arrives, and the statements that must throw. */
    void pollingAndExceptions()
    {
        std::atomic<int> value = 0;
        std::thread writer([&value] {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            value = 3;
        });
        MNE_TRY_COMPARE(value.load(), 3);
        writer.join();
        MNE_TRY_COMPARE_WITH_TIMEOUT(value.load() * 0.5, 1.5, 100);
        std::thread second([&value] {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
            value = 4;
        });
        MNE_TRY_VERIFY2(value.load() == 4, "the second value did not arrive");
        second.join();
        MNE_TRY_VERIFY2_WITH_TIMEOUT(value.load() == 4, std::string("value ") + std::to_string(value.load()), 100);
        MNE_VERIFY_THROWS_EXCEPTION(std::out_of_range, (void)std::vector<int>().at(1));
        MNE_VERIFY_THROWS_EXCEPTION(std::exception, throw std::runtime_error("any std::exception"));
    }

    /** The failing suite as a second process: its output lines and its exit code. */
    void failingSuite()
    {
        const std::filesystem::path self = mne::executable_dir() / kSelf;
        mne::ProcessOptions options;
        options.environment = {{"MNE_TEST_RUN_FAILING", "1"}};
        options.timeout = std::chrono::seconds(60);
        const mne::ProcessResult run = mne::run_process(self, std::vector<std::string>{}, options);
        MNE_VERIFY2(run.started, run.error);
        MNE_COMPARE(run.exit_code, 7);
        const std::string& out = run.std_out;
        MNE_VERIFY2(out.find("FAIL!  : TestFailing::comparison() Compared values are not the same") != std::string::npos, out);
        MNE_VERIFY2(out.find("Actual   (1 + 1): 2") != std::string::npos, out);
        MNE_VERIFY2(out.find("FAIL!  : TestFailing::verified() 'false' returned FALSE. (with a reason)") != std::string::npos, out);
        MNE_VERIFY2(out.find("FAIL!  : TestFailing::rows(bad)") != std::string::npos, out);
        MNE_VERIFY2(out.find("PASS   : TestFailing::rows(good)") != std::string::npos, out);
        MNE_VERIFY2(out.find("FAIL!  : TestFailing::checked() CHECK(false) failed") != std::string::npos, out);
        MNE_VERIFY2(out.find("SKIP   : TestFailing::skipped() why") != std::string::npos, out);
        MNE_VERIFY2(out.find("FAIL!  : TestFailing::notThrown() Expected exception of type std::runtime_error to be thrown but no "
                             "exception caught") != std::string::npos,
                    out);
        MNE_VERIFY2(out.find("FAIL!  : TestFailing::otherThrown() Expected exception of type std::runtime_error to be thrown but "
                             "another exception caught") != std::string::npos,
                    out);
        MNE_VERIFY2(out.find("FAIL!  : TestFailing::polled() 'false' returned FALSE. (never true)") != std::string::npos, out);
        MNE_VERIFY2(out.find("Totals: 2 passed, 7 failed, 1 skipped") != std::string::npos, out);
        // A failed check ends the function: the line after it never ran
        MNE_VERIFY2(out.find("after the failure") == std::string::npos, out);
    }

    /** A child process the test talks to while it runs (QProcess): its output as it arrives, kill() and its result. */
    void childProcess()
    {
        mne::ProcessOptions options;
        options.environment = {{"MNE_TEST_RUN_CHILD", "1"}};
        mne::test::ChildProcess child(mne::test::sibling_executable("test_mne_test"), {}, options);
        MNE_VERIFY(child.wait_for_started());
        MNE_VERIFY(child.process_id() > 0);
        MNE_VERIFY2(child.wait_for_output("ready", std::chrono::seconds(30)), child.output());
        MNE_VERIFY(child.running());
        MNE_VERIFY(child.wait_for_more_output(0, std::chrono::milliseconds(10)));
        MNE_VERIFY(!child.wait_for_finished(std::chrono::milliseconds(50)));
        child.kill();
        MNE_VERIFY(!child.running());
        const mne::ProcessResult result = child.result();
        MNE_VERIFY(result.started);
        MNE_VERIFY(result.cancelled);
        // The child writes text: Windows ends its lines with "\r\n"
        const auto lines = [](std::string text) {
            std::erase(text, '\r');
            return text;
        };
        MNE_COMPARE(lines(result.std_out), std::string("ready\n"));
        MNE_COMPARE(lines(child.std_err()), std::string("error output\n"));
        MNE_COMPARE(lines(child.output()).size(), std::string("ready\nerror output\n").size());

        mne::test::ChildProcess missing(mne::executable_dir() / "no_such_program", {});
        MNE_VERIFY(!missing.wait_for_started());
        MNE_VERIFY(!missing.result().started);
    }

    /** A child process the test writes to while it runs (QProcess::write(), closeWriteChannel()). */
    void childProcessInput()
    {
        mne::ProcessOptions options;
        options.environment = {{"MNE_TEST_RUN_ECHO", "1"}};
        mne::test::ChildProcess child(mne::test::sibling_executable("test_mne_test"), {}, options, mne::test::ChildInput::Writable);
        MNE_VERIFY(child.wait_for_started());
        child.write("hello\n");
        MNE_VERIFY2(child.wait_for_output("echo: hello", std::chrono::seconds(30)), child.output());
        MNE_VERIFY(child.running());
        child.write("second ");
        child.write("line\n");
        MNE_VERIFY2(child.wait_for_output("echo: second line", std::chrono::seconds(30)), child.output());
        child.close_input();
        MNE_VERIFY(child.wait_for_finished(std::chrono::seconds(30)));
        const mne::ProcessResult result = child.result();
        MNE_VERIFY(result.ok());
        std::string out = result.std_out;
        std::erase(out, '\r'); // text mode on Windows
        MNE_COMPARE(out, std::string("echo: hello\necho: second line\nend\n"));
    }

    /** QStandardPaths::findExecutable() and the programs beside the test. */
    void executables()
    {
        MNE_COMPARE(mne::test::sibling_executable("test_mne_test"), mne::executable_dir() / kSelf);
        MNE_VERIFY(std::filesystem::exists(mne::test::sibling_executable("test_mne_test")));
#ifdef _WIN32
        const std::filesystem::path shell = mne::test::find_executable("cmd");
#else
        const std::filesystem::path shell = mne::test::find_executable("sh");
#endif
        MNE_VERIFY(!shell.empty());
        MNE_VERIFY(shell.is_absolute() || shell.has_parent_path());
        MNE_VERIFY(mne::test::find_executable("no_such_program_of_mne_cpp").empty());
    }

private:
    std::vector<std::string> m_events;
    std::vector<std::string> m_rows;
};

bool helper_that_checks()
{
    MNE_CHECK(false);
    return true;
}

/** Fails in every way the framework reports. */
class TestFailing
{
public:
    void comparison()
    {
        MNE_COMPARE(1 + 1, 3);
        std::printf("after the failure\n");
    }

    void verified()
    {
        MNE_VERIFY2(false, "with a reason");
    }

    void rows_data()
    {
        mne::test::add_column<int>("value");
        mne::test::new_row("good") << 1;
        mne::test::new_row("bad") << 2;
    }

    void rows()
    {
        MNE_FETCH(int, value);
        MNE_COMPARE(value, 1);
    }

    void checked()
    {
        MNE_VERIFY(helper_that_checks());
    }

    void skipped()
    {
        MNE_SKIP("why");
    }

    void passes()
    {
        MNE_COMPARE(1 + 1, 2);
    }

    void notThrown()
    {
        MNE_VERIFY_THROWS_EXCEPTION(std::runtime_error, (void)0);
    }

    void otherThrown()
    {
        MNE_VERIFY_THROWS_EXCEPTION(std::runtime_error, throw 1);
    }

    void polled()
    {
        MNE_TRY_VERIFY2_WITH_TIMEOUT(false, "never true", 20);
    }
};

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char** argv)
{
    if (std::getenv("MNE_TEST_RUN_CHILD") != nullptr) {
        // Runs until the test kills it
        std::printf("ready\n");
        std::fflush(stdout);
        std::fprintf(stderr, "error output\n");
        std::fflush(stderr);
        std::this_thread::sleep_for(std::chrono::seconds(60));
        return 0;
    }
    if (std::getenv("MNE_TEST_RUN_ECHO") != nullptr) {
        // Answers each line of its standard input until it ends
        std::string line;
        while (std::getline(std::cin, line)) {
            std::printf("echo: %s\n", line.c_str());
            std::fflush(stdout);
        }
        std::printf("end\n");
        return 0;
    }
    if (std::getenv("MNE_TEST_RUN_FAILING") != nullptr) {
        using MneTestSuite = TestFailing;
        return mne::test::run<TestFailing>("TestFailing",
                                           {MNE_TEST(comparison), MNE_TEST(verified), MNE_TEST_DATA(rows), MNE_TEST(checked), MNE_TEST(skipped), MNE_TEST(passes),
                                            MNE_TEST(notThrown), MNE_TEST(otherThrown), MNE_TEST(polled)},
                                           argc, argv);
    }
    using MneTestSuite = TestFramework;
    return mne::test::run<TestFramework>("TestFramework",
                                         {MNE_TEST(floatingPoint), MNE_TEST(stringsAndIntegers), MNE_TEST_DATA(square), MNE_TEST(skipped),
                                          MNE_TEST(hooksAndRows), MNE_TEST(pollingAndExceptions), MNE_TEST(homePath), MNE_TEST(environment), MNE_TEST(failingSuite),
                                          MNE_TEST(childProcess), MNE_TEST(childProcessInput), MNE_TEST(executables)},
                                         argc, argv);
}
