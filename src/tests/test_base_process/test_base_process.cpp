//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_base_process.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Tests run_process() and start_detached_process() by running this executable as the child, the process id,
 *           the settings folder, and the host description against the system's own tools (as QSysInfo before the test
 *           left Qt Test, TASK 26).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/process.h>
#include <mne/base/running_process.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <process.h>
#else
#include <unistd.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <csignal>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std::chrono_literals;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::string_view kChild = "--child";
constexpr std::size_t kLarge = 1 << 20;
#ifdef _WIN32
constexpr const char* kSelf = "test_base_process.exe";
#else
constexpr const char* kSelf = "test_base_process";
#endif

std::filesystem::path self()
{
    return executable_dir() / kSelf;
}

std::string read_file(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream content;
    content << in.rdbuf();
    return content.str();
}

/** Sets or, with an empty @p value, removes the environment variable @p name. */
void set_environment(const char* name, const std::string& value)
{
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    if (value.empty()) {
        unsetenv(name);
    } else {
        setenv(name, value.c_str(), 1);
    }
#endif
}

ProcessResult runChild(std::vector<std::string> args, const ProcessOptions& options = {})
{
    args.insert(args.begin(), std::string(kChild));
    return run_process(self(), args, options);
}

void put(std::FILE* stream, std::string_view text)
{
    std::fwrite(text.data(), 1, text.size(), stream);
}

/** What this executable does when started with --child. */
int child(int argc, char* argv[])
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
#endif
    const std::string_view mode = argc > 2 ? argv[2] : "";
    if (mode == "cat") {
        std::array<char, 4096> chunk{};
        std::size_t n = 0;
        while ((n = std::fread(chunk.data(), 1, chunk.size(), stdin)) > 0) {
            std::fwrite(chunk.data(), 1, n, stdout);
        }
    } else if (mode == "lines") {
        std::string line;
        while (std::getline(std::cin, line)) {
            put(stdout, "echo: " + line + "\n");
            std::fflush(stdout);
        }
        put(stdout, "end\n");
    } else if (mode == "pid") {
        put(stdout, std::to_string(current_process_id()));
    } else if (mode == "args") {
        for (int i = 3; i < argc; ++i) {
            put(stdout, argv[i]);
            put(stdout, std::string_view("\0", 1));
        }
    } else if (mode == "streams") {
        put(stdout, std::string(kLarge, 'o'));
        put(stderr, std::string(kLarge, 'e'));
        return 3;
    } else if (mode == "env") {
        const char* value = std::getenv(argv[3]); // NOLINT(concurrency-mt-unsafe): single-threaded child
        put(stdout, value != nullptr ? value : "<unset>");
    } else if (mode == "cwd") {
        put(stdout, utf8_from_path(std::filesystem::current_path()));
    } else if (mode == "sleep") {
        std::this_thread::sleep_for(10s);
    } else if (mode == "crash") {
        // Ended by a signal without a crash report (std::abort() opens the system's crash dialog on macOS); Windows has no
        // SIGKILL and reportsACrash() is skipped there
#ifdef _WIN32
        std::_Exit(3);
#else
        std::raise(SIGKILL);
#endif
    } else if (mode == "touch") {
        put(stdout, "touched\n");
        std::fflush(stdout);
        std::FILE* file = std::fopen(argv[3], "wb"); // NOLINT(cppcoreguidelines-owning-memory): closed below
        if (file != nullptr) {
            put(file, std::to_string(current_process_id()));
            std::fclose(file);
        }
    }
    return 0;
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests run_process() and the host description.
 */
class TestBaseProcess
{
public:
    void capturesBothStreamsAndTheExitCode();
    void passesArgumentsVerbatim();
    void setsEnvironmentAndWorkingDirectory();
    void removesEnvironmentVariables();
    void reportsTheProcessId();
    void streamsOutputToTheCallback();
    void killsAProgramThatTimesOut();
    void killsAProgramThatIsCancelled();
    void reportsAMissingProgram();
    void reportsACrash();
    void writesTheStandardInput();
    void startsADetachedProgram();
    void reportsAMissingDetachedProgram();
    void knowsWhichProcessesRun();
    void listsTheRunningProgramsWithTheirExecutables();
    void terminatesAProcess();
    void findsTheSettingsFolder();
    void opensOnlyAPathThatExists();
    void describesTheHostLikeQSysInfo();
    void measuresThePeakMemory();
    void listsTheHardwareAddressesTheSystemReports();
};

//=============================================================================================================

void TestBaseProcess::capturesBothStreamsAndTheExitCode()
{
    const ProcessResult result = runChild({"streams"});
    MNE_VERIFY(result.started);
    MNE_VERIFY(!result.ok());
    MNE_COMPARE(result.exit_code, 3);
    MNE_VERIFY(result.std_out == std::string(kLarge, 'o'));
    MNE_VERIFY(result.std_err == std::string(kLarge, 'e'));
}

//=============================================================================================================

void TestBaseProcess::passesArgumentsVerbatim()
{
    std::vector<std::string> args{"plain", "two words", "", "quote\"inside", "back\\slash", "trailing\\", "\\\"mixed\\\\\" end\\\\",
                                  "tab\there", "$HOME", "*", "a;b|c&d"};
#ifndef _WIN32 // the Windows C runtime decodes argv in the ANSI code page
    args.emplace_back("\xC2\xB5V \xE6\x97\xA5");
#endif
    std::vector<std::string> childArgs{"args"};
    childArgs.insert(childArgs.end(), args.begin(), args.end());
    const ProcessResult result = runChild(childArgs);
    MNE_VERIFY(result.ok());

    std::vector<std::string> received;
    for (std::size_t start = 0, end = 0; (end = result.std_out.find('\0', start)) != std::string::npos; start = end + 1)
        received.emplace_back(result.std_out.substr(start, end - start));
    MNE_COMPARE(received, args);
}

//=============================================================================================================

void TestBaseProcess::setsEnvironmentAndWorkingDirectory()
{
    ProcessOptions options;
    options.environment = {{"MNE_TEST_PROCESS_VALUE", "a=b c"}};
    MNE_COMPARE(runChild({"env", "MNE_TEST_PROCESS_VALUE"}, options).std_out, std::string("a=b c"));
    MNE_COMPARE(runChild({"env", "MNE_TEST_PROCESS_VALUE"}).std_out, std::string("<unset>"));

    const TemporaryDirectory dir("test_base_process");
    MNE_VERIFY(dir.is_valid());
    const std::filesystem::path expected = std::filesystem::canonical(dir.path());
    options.working_dir = expected;
    const ProcessResult result = runChild({"cwd"}, options);
    MNE_VERIFY(result.ok());
    MNE_COMPARE(std::filesystem::canonical(path_from_utf8(result.std_out)), expected);
}

//=============================================================================================================

void TestBaseProcess::removesEnvironmentVariables()
{
    set_environment("MNE_TEST_PROCESS_REMOVED", "inherited");
    MNE_COMPARE(runChild({"env", "MNE_TEST_PROCESS_REMOVED"}).std_out, std::string("inherited"));
    ProcessOptions options;
    options.removed_environment = {"MNE_TEST_PROCESS_REMOVED"};
    MNE_COMPARE(runChild({"env", "MNE_TEST_PROCESS_REMOVED"}, options).std_out, std::string("<unset>"));
    // A variable removed and set again has the new value
    options.environment = {{"MNE_TEST_PROCESS_REMOVED", "replaced"}};
    MNE_COMPARE(runChild({"env", "MNE_TEST_PROCESS_REMOVED"}, options).std_out, std::string("replaced"));
    set_environment("MNE_TEST_PROCESS_REMOVED", "");
}

//=============================================================================================================

void TestBaseProcess::reportsTheProcessId()
{
    std::int64_t started = 0;
    ProcessOptions options;
    options.on_started = [&started](std::int64_t pid) {
        started = pid;
    };
    const ProcessResult result = runChild({"pid"}, options);
    MNE_VERIFY(result.ok());
    MNE_VERIFY(started > 0);
    MNE_COMPARE(result.std_out, std::to_string(started));
}

//=============================================================================================================

void TestBaseProcess::streamsOutputToTheCallback()
{
    std::string out;
    std::string err;
    int calls = 0;
    ProcessOptions options;
    options.on_output = [&](ProcessChannel channel, std::string_view data) {
        ++calls;
        (channel == ProcessChannel::StdOut ? out : err).append(data);
    };
    const ProcessResult result = runChild({"streams"}, options);
    MNE_COMPARE(result.exit_code, 3);
    MNE_VERIFY(result.std_out.empty() && result.std_err.empty());
    MNE_VERIFY(out == std::string(kLarge, 'o'));
    MNE_VERIFY(err == std::string(kLarge, 'e'));
    MNE_VERIFY(calls > 2);
}

//=============================================================================================================

void TestBaseProcess::killsAProgramThatTimesOut()
{
    ProcessOptions options;
    options.timeout = 200ms;
    const auto start = std::chrono::steady_clock::now();
    const ProcessResult result = runChild({"sleep"}, options);
    MNE_VERIFY(result.started);
    MNE_VERIFY(result.timed_out);
    MNE_VERIFY(!result.ok());
    MNE_VERIFY(std::chrono::steady_clock::now() - start < 5s);
}

//=============================================================================================================

void TestBaseProcess::killsAProgramThatIsCancelled()
{
    ProcessOptions options;
    int asked = 0;
    options.cancelled = [&asked]() {
        return ++asked > 3;
    };
    const auto start = std::chrono::steady_clock::now();
    const ProcessResult result = runChild({"sleep"}, options);
    MNE_VERIFY(result.started);
    MNE_VERIFY(result.cancelled);
    MNE_VERIFY(!result.timed_out);
    MNE_COMPARE(result.exit_code, -1);
    MNE_VERIFY(!result.ok());
    MNE_VERIFY(std::chrono::steady_clock::now() - start < 5s);
}

//=============================================================================================================

void TestBaseProcess::reportsAMissingProgram()
{
    const ProcessResult result = run_process("mne-cpp-no-such-program", {});
    MNE_VERIFY(!result.started);
    MNE_VERIFY(!result.ok());
    MNE_VERIFY(!result.error.empty());
}

//=============================================================================================================

void TestBaseProcess::reportsACrash()
{
#ifdef _WIN32
    MNE_SKIP("Windows reports a crash as an exit code");
#else
    const ProcessResult result = runChild({"crash"});
    MNE_VERIFY(result.started);
    MNE_VERIFY(result.crashed);
    MNE_VERIFY(!result.ok());
#endif
}

//=============================================================================================================

void TestBaseProcess::writesTheStandardInput()
{
    // More than a pipe holds, given at once: the program receives every byte and then the end of its input
    std::string data(kLarge, '\0');
    for (std::size_t i = 0; i < data.size(); ++i) {
        data[i] = static_cast<char>(i * 7);
    }
    ProcessOptions options;
    options.timeout = 60s;
    options.input = [&data, given = false](std::string& next) mutable {
        if (!given) {
            next = data;
            given = true;
        }
        return false;
    };
    ProcessResult result = runChild({"cat"}, options);
    MNE_VERIFY(result.ok());
    MNE_VERIFY(result.std_out == data);

    // A conversation: each line is written once the program has answered the one before
    const std::vector<std::string> lines{"first", "second line", "third"};
    std::size_t written = 0;
    std::string expected;
    std::string answers;
    options.on_output = [&answers](ProcessChannel channel, std::string_view text) {
        if (channel == ProcessChannel::StdOut) {
            answers.append(text);
        }
    };
    options.input = [&](std::string& next) {
        if (answers == expected && written < lines.size()) {
            next = lines[written] + "\n";
            expected += "echo: " + lines[written] + "\n";
            ++written;
        }
        return written < lines.size() || answers != expected;
    };
    result = runChild({"lines"}, options);
    MNE_VERIFY(result.ok());
    MNE_COMPARE(written, lines.size());
    MNE_COMPARE(answers, expected + "end\n");

    // A program that ends without reading: the rest of the input is dropped and nothing ends the caller
    options = {};
    options.timeout = 60s;
    options.input = [&data](std::string& next) {
        next = data;
        return true;
    };
    result = runChild({"args"}, options);
    MNE_VERIFY(result.ok());

    // Without ProcessOptions::input the standard input is empty
    result = runChild({"cat"});
    MNE_VERIFY(result.ok());
    MNE_VERIFY(result.std_out.empty());
}

//=============================================================================================================

void TestBaseProcess::startsADetachedProgram()
{
    const TemporaryDirectory dir("test_base_process");
    MNE_VERIFY(dir.is_valid());
    const std::filesystem::path marker = dir.file_path("pid");
    const std::filesystem::path log = dir.file_path("child.log");
    const auto pid = start_detached_process(self(), std::vector<std::string>{std::string(kChild), "touch", utf8_from_path(marker)}, log);
    MNE_VERIFY2(pid, pid ? "" : pid.error().what());
    MNE_VERIFY(*pid > 0);
    // The call returns at once; the program writes its id and ends on its own
    MNE_TRY_VERIFY_WITH_TIMEOUT(std::filesystem::exists(marker) && std::filesystem::file_size(marker) > 0, 20000);
    MNE_TRY_VERIFY_WITH_TIMEOUT(!process_running(*pid), 20000);
    const std::string written = read_file(marker);
    MNE_VERIFY(!written.empty());
    MNE_COMPARE(std::stoll(written), static_cast<long long>(*pid));
    const std::string output = read_file(log);
    MNE_VERIFY(!output.empty());
    MNE_VERIFY(output.find("touched") != std::string::npos);
}

//=============================================================================================================

void TestBaseProcess::reportsAMissingDetachedProgram()
{
#ifdef __EMSCRIPTEN__
    MNE_SKIP("No processes in WebAssembly");
#else
    const auto pid = start_detached_process("mne-cpp-no-such-program", {});
    MNE_VERIFY(!pid);
    MNE_COMPARE(pid.error().code, ErrorCode::Io);
#endif
}

//=============================================================================================================

void TestBaseProcess::knowsWhichProcessesRun()
{
#ifdef _WIN32
    MNE_COMPARE(current_process_id(), static_cast<std::int64_t>(_getpid()));
#else
    MNE_COMPARE(current_process_id(), static_cast<std::int64_t>(getpid()));
#endif
    MNE_VERIFY(process_running(current_process_id()));
    MNE_VERIFY(!process_running(0));
    MNE_VERIFY(!process_running(-5));
}

//=============================================================================================================

void TestBaseProcess::listsTheRunningProgramsWithTheirExecutables()
{
#ifdef __EMSCRIPTEN__
    MNE_SKIP("No processes in WebAssembly");
#else
    const auto runs_from = [](std::int64_t pid) {
        std::filesystem::path executable;
        for (const RunningProcess& process : running_processes()) {
            if (process.pid == pid) {
                executable = process.executable;
            }
        }
        return executable;
    };
    std::error_code ec;
    MNE_VERIFY(std::filesystem::equivalent(runs_from(current_process_id()), self(), ec));
    const auto pid = start_detached_process(self(), std::vector<std::string>{std::string(kChild), "sleep"});
    MNE_VERIFY2(pid, pid ? "" : pid.error().what());
    MNE_TRY_VERIFY(std::filesystem::equivalent(runs_from(*pid), self(), ec));
    // The CPU time: a sleeping child uses next to none; this process uses some when it works
    const std::optional<std::chrono::microseconds> sleeping = process_cpu_time(*pid);
    MNE_VERIFY(sleeping.has_value());
    const std::optional<std::chrono::microseconds> before = process_cpu_time(current_process_id());
    MNE_VERIFY(before.has_value());
    volatile double sink = 0.0;
    for (const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(200); std::chrono::steady_clock::now() < until;) {
        for (int i = 0; i < 10000; ++i) {
            sink = sink + std::sqrt(static_cast<double>(i));
        }
    }
    const std::optional<std::chrono::microseconds> after = process_cpu_time(current_process_id());
    MNE_VERIFY(after.has_value() && *after > *before);
    MNE_VERIFY(terminate_process(*pid, true));
    MNE_TRY_VERIFY_WITH_TIMEOUT(!process_running(*pid), 20000);
    MNE_VERIFY(runs_from(*pid).empty());
    MNE_VERIFY(!process_cpu_time(0).has_value());
    MNE_VERIFY(!process_cpu_time(*pid).has_value());
#endif
}

//=============================================================================================================

void TestBaseProcess::terminatesAProcess()
{
#ifdef __EMSCRIPTEN__
    MNE_SKIP("No processes in WebAssembly");
#else
    MNE_VERIFY(!terminate_process(0));
    MNE_VERIFY(!terminate_process(-5));
    for (const bool force : {false, true}) {
        const auto pid = start_detached_process(self(), std::vector<std::string>{std::string(kChild), "sleep"});
        MNE_VERIFY2(pid, pid ? "" : pid.error().what());
        MNE_VERIFY(process_running(*pid));
        MNE_VERIFY(terminate_process(*pid, force));
        MNE_TRY_VERIFY_WITH_TIMEOUT(!process_running(*pid), 20000);
    }
#endif
}

//=============================================================================================================

void TestBaseProcess::findsTheSettingsFolder()
{
    const char* set = std::getenv("MNE_CPP_SETTINGS_DIR"); // NOLINT(concurrency-mt-unsafe): one thread
    const std::string previous = set != nullptr ? set : "";
    const TemporaryDirectory dir("test_base_process");
    MNE_VERIFY(dir.is_valid());
    set_environment("MNE_CPP_SETTINGS_DIR", utf8_from_path(dir.path()));
    MNE_COMPARE(user_settings_dir(), dir.path());
    set_environment("MNE_CPP_SETTINGS_DIR", "");
    const std::filesystem::path folder = user_settings_dir();
    MNE_VERIFY(folder.filename() == "MNE-CPP" || folder.filename() == "mne-cpp");
    // The cache: its own variable, else beside the settings a test points elsewhere, else the platform's folder
    const char* cacheSet = std::getenv("MNE_CPP_CACHE_DIR"); // NOLINT(concurrency-mt-unsafe): one thread
    const std::string previousCache = cacheSet != nullptr ? cacheSet : "";
    set_environment("MNE_CPP_CACHE_DIR", utf8_from_path(dir.path() / "own"));
    MNE_COMPARE(user_cache_dir(), dir.path() / "own");
    set_environment("MNE_CPP_CACHE_DIR", "");
    set_environment("MNE_CPP_SETTINGS_DIR", utf8_from_path(dir.path()));
    MNE_COMPARE(user_cache_dir(), dir.path() / "cache");
    set_environment("MNE_CPP_SETTINGS_DIR", "");
    const std::filesystem::path cache = user_cache_dir();
    MNE_VERIFY(cache != user_settings_dir());
    MNE_VERIFY(cache.filename() == "MNE-CPP" || cache.filename() == "mne-cpp" || cache.filename() == "Cache");
    set_environment("MNE_CPP_CACHE_DIR", previousCache);
    if (!previous.empty()) {
        set_environment("MNE_CPP_SETTINGS_DIR", previous);
    }
}

//=============================================================================================================

void TestBaseProcess::opensOnlyAPathThatExists()
{
    // Opening an existing path would show it on the desktop of the machine running the test; a missing one fails
    // before any program starts
    const TemporaryDirectory dir("test_base_process");
    MNE_VERIFY(dir.is_valid());
    const Expected<void> opened = open_with_default_application(dir.path() / "missing" / "file.fif");
    MNE_VERIFY(!opened);
    MNE_VERIFY(opened.error().code == ErrorCode::NotFound);
    // Tests run with MNE_CPP_OPEN_URLS=0 (mne_add_test): an existing folder opens no file manager either
    set_environment("MNE_CPP_OPEN_URLS", "0");
    MNE_VERIFY(!may_open_externally());
    const Expected<void> folder = open_with_default_application(dir.path());
    MNE_VERIFY(!folder && folder.error().code == ErrorCode::Unsupported);
    set_environment("MNE_CPP_OPEN_URLS", "1");
    MNE_VERIFY(may_open_externally());
    set_environment("MNE_CPP_OPEN_URLS", "0");
}

//=============================================================================================================

void TestBaseProcess::describesTheHostLikeQSysInfo()
{
    // The host name as the hostname tool prints it
    const ProcessResult hostname = run_process("hostname", std::vector<std::string>{});
    MNE_VERIFY2(hostname.ok(), hostname.error.c_str());
#ifdef _WIN32
    MNE_VERIFY2(iequals(host_name(), trimmed(hostname.std_out)), (host_name() + " vs " + hostname.std_out).c_str());
#else
    MNE_COMPARE(host_name(), std::string(trimmed(hostname.std_out)));
#endif

    // The architecture of this process as the system names it (arm64 for aarch64 and ARM64, x86_64 for AMD64)
#ifdef _WIN32
    const char* processor = std::getenv("PROCESSOR_ARCHITECTURE"); // NOLINT(concurrency-mt-unsafe): read-only
    std::string machine = to_lower(processor != nullptr ? processor : "");
#else
    const ProcessResult uname = run_process("uname", std::vector<std::string>{"-m"});
    MNE_VERIFY2(uname.ok(), uname.error.c_str());
    std::string machine(trimmed(uname.std_out));
#endif
    machine = machine == "aarch64" ? "arm64" : machine == "amd64" ? "x86_64"
        : machine == "x86"                                        ? "i386"
                                                                  : machine;
    MNE_COMPARE(std::string(cpu_architecture()), machine);

    const std::string ours = os_pretty_name();
#if defined(__linux__)
    // PRETTY_NAME of os-release, as QSysInfo::prettyProductName()
    std::string pretty;
    for (const char* file : {"/etc/os-release", "/usr/lib/os-release"}) {
        std::ifstream in(file);
        for (std::string line; pretty.empty() && std::getline(in, line);) {
            if (line.starts_with("PRETTY_NAME=")) {
                pretty = line.substr(12);
                if (pretty.size() >= 2 && (pretty.front() == '"' || pretty.front() == '\'') && pretty.back() == pretty.front()) {
                    pretty = pretty.substr(1, pretty.size() - 2);
                }
            }
        }
        if (!pretty.empty()) {
            break;
        }
    }
    MNE_COMPARE(ours, pretty);
#elif defined(__APPLE__)
    const ProcessResult version = run_process("sw_vers", std::vector<std::string>{"-productVersion"});
    MNE_VERIFY2(version.ok(), version.error.c_str());
    MNE_COMPARE(ours, "macOS " + std::string(trimmed(version.std_out)));
#else
    // "Windows Server 2025 (10.0.26100)" or "Windows 11 (10.0.26100)"
    MNE_VERIFY2(ours.starts_with("Windows ") && ours.find(" (10.") != std::string::npos, ours.c_str());
#endif
}

//=============================================================================================================

void TestBaseProcess::measuresThePeakMemory()
{
    // 64 MiB written page by page are resident at once, so the peak is at least that and never decreases
    constexpr std::size_t bytes = std::size_t{64} << 20U;
    const std::uint64_t before = peak_memory_bytes();
    std::vector<char> block(bytes);
    for (std::size_t i = 0; i < block.size(); i += 4096) {
        block[i] = static_cast<char>(i);
    }
    const std::uint64_t after = peak_memory_bytes();
    MNE_VERIFY(after >= before);
    MNE_VERIFY2(after >= bytes, std::to_string(after).c_str());
    MNE_VERIFY(block[4096] == static_cast<char>(4096));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    if (argc > 1 && std::string_view(argv[1]) == kChild)
        return child(argc, argv);
    using MneTestSuite = TestBaseProcess;
    return mne::test::run<TestBaseProcess>("TestBaseProcess", {MNE_TEST(capturesBothStreamsAndTheExitCode), MNE_TEST(passesArgumentsVerbatim), MNE_TEST(setsEnvironmentAndWorkingDirectory), MNE_TEST(removesEnvironmentVariables), MNE_TEST(reportsTheProcessId), MNE_TEST(streamsOutputToTheCallback), MNE_TEST(killsAProgramThatTimesOut), MNE_TEST(killsAProgramThatIsCancelled), MNE_TEST(reportsAMissingProgram), MNE_TEST(reportsACrash), MNE_TEST(writesTheStandardInput), MNE_TEST(startsADetachedProgram), MNE_TEST(reportsAMissingDetachedProgram), MNE_TEST(knowsWhichProcessesRun), MNE_TEST(listsTheRunningProgramsWithTheirExecutables), MNE_TEST(terminatesAProcess), MNE_TEST(findsTheSettingsFolder), MNE_TEST(opensOnlyAPathThatExists), MNE_TEST(describesTheHostLikeQSysInfo), MNE_TEST(measuresThePeakMemory), MNE_TEST(listsTheHardwareAddressesTheSystemReports)}, argc, argv);
}

//=============================================================================================================

void TestBaseProcess::listsTheHardwareAddressesTheSystemReports()
{
    // Every address is a real 48-bit address and one the system's own tool reports
    std::vector<std::string> ours;
    for (const HardwareAddress& address : hardware_addresses()) {
        MNE_VERIFY(address != HardwareAddress{});
        ours.push_back(std::format("{:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}", address[0], address[1], address[2], address[3], address[4], address[5]));
    }
#if defined(__linux__)
    const ProcessResult listing = run_process("ip", std::vector<std::string>{"-o", "link"});
#elif defined(__APPLE__)
    const ProcessResult listing = run_process("ifconfig", std::vector<std::string>{});
#else
    const ProcessResult listing;
#endif
    if (!listing.ok()) {
        MNE_SKIP("No system tool lists the network interfaces here");
    }
    const std::string reported = to_lower(listing.std_out);
    for (const std::string& address : ours) {
        MNE_VERIFY2(reported.find(address) != std::string::npos, address.c_str());
    }
}
