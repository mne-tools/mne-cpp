//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     child_process.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    A child process that runs while a test goes on, and the programs a test starts (TASK 26, D60).
 *
 * The tests that started a server, a recorder or a second instance with QProcess and talked to it while it ran use
 * ChildProcess: mne::run_process() on a thread of its own, the output collected as it arrives, a kill that ends the
 * program (SIGKILL, on Windows TerminateProcess) and the result of run_process() once it has ended. A test that only
 * waits for a program calls mne::run_process() itself.
 *
 * @code
 * mne::test::ChildProcess server(mne::test::sibling_executable("mne_rt_server"), {"--port", "4217"});
 * MNE_VERIFY(server.wait_for_output("listening", std::chrono::seconds(30)));
 * // ... talk to the server ...
 * server.kill();
 * @endcode
 *
 * It links mne_base.
 */

#ifndef MNE_TESTS_CHILD_PROCESS_H
#define MNE_TESTS_CHILD_PROCESS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/process.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne::test
//=============================================================================================================

namespace mne::test
{

//=============================================================================================================
/**
 * Looks a program up in PATH, as Qt's QStandardPaths::findExecutable(); on Windows with the extension .exe.
 *
 * @param[in] name   The program, without a folder.
 *
 * @return Its full path, or an empty path if no folder of PATH holds it.
 *
 * @since 3.0.0
 */
inline std::filesystem::path find_executable(std::string_view name)
{
    const char* path = std::getenv("PATH"); // NOLINT(concurrency-mt-unsafe): read-only
    if (path == nullptr || name.empty()) {
        return {};
    }
#ifdef _WIN32
    constexpr char separator = ';';
    const std::string file = std::string(name).ends_with(".exe") ? std::string(name) : std::string(name) + ".exe";
#else
    constexpr char separator = ':';
    const std::string file(name);
#endif
    for (const std::string& dir : mne::split(path, separator, true)) {
        const std::filesystem::path candidate = mne::path_from_utf8(dir) / mne::path_from_utf8(file);
        std::error_code error;
        if (std::filesystem::is_regular_file(candidate, error)) {
#ifndef _WIN32
            const auto permissions = std::filesystem::status(candidate, error).permissions();
            if ((permissions & (std::filesystem::perms::owner_exec | std::filesystem::perms::group_exec | std::filesystem::perms::others_exec)) ==
                std::filesystem::perms::none) {
                continue;
            }
#endif
            return candidate;
        }
    }
    return {};
}

//=============================================================================================================
/**
 * A program built beside the running test, the test itself or a tool it starts, as Qt's
 * QCoreApplication::applicationDirPath() + "/" + name; on Windows with the extension .exe.
 *
 * @param[in] name   The program, without a folder.
 *
 * @return Its path in the folder of the running test.
 *
 * @since 3.0.0
 */
inline std::filesystem::path sibling_executable(std::string_view name)
{
#ifdef _WIN32
    return mne::executable_dir() / mne::path_from_utf8(std::string(name) + ".exe");
#else
    return mne::executable_dir() / mne::path_from_utf8(name);
#endif
}

//=============================================================================================================
/**
 * Runs a program and waits for it, as QProcess with QProcess::MergedChannels: its standard output and error arrive
 * in one text, in the order the program wrote them.
 *
 * @param[in] program   The program; a bare name is looked up in PATH.
 * @param[in] args      The arguments, passed verbatim.
 * @param[in] options   Working directory, environment, timeout and standard input; ProcessOptions::on_output is
 *                      replaced.
 *
 * @return What run_process() returned, with the merged output in ProcessResult::std_out.
 *
 * @since 3.0.0
 */
inline mne::ProcessResult run_process_merged(const std::filesystem::path& program, std::span<const std::string> args, mne::ProcessOptions options = {})
{
    std::string merged;
    options.on_output = [&merged](mne::ProcessChannel, std::string_view data) {
        merged.append(data);
    };
    mne::ProcessResult result = mne::run_process(program, args, options);
    result.std_out = std::move(merged);
    result.std_err.clear();
    return result;
}

//=============================================================================================================
/** The standard input of a ChildProcess. */
enum class ChildInput
{
    Empty,   /**< Empty, or what ProcessOptions::input gives. */
    Writable /**< What the test writes with ChildProcess::write() until ChildProcess::close_input(). */
};

//=============================================================================================================
/**
 * A program that runs while the test goes on, as a QProcess the test started: mne::run_process() on a thread of its
 * own. The output is collected as it arrives (also when ProcessOptions::on_output is set, which receives it as
 * well); with ChildInput::Writable the test writes to its standard input while it runs; kill() and the destructor
 * end the program.
 *
 * @since 3.0.0
 */
class ChildProcess
{
public:
    //=========================================================================================================
    /**
     * Starts the program.
     *
     * @param[in] program   The program; a bare name is looked up in PATH.
     * @param[in] args      The arguments, passed verbatim.
     * @param[in] options   Working directory, environment and timeout; ProcessOptions::cancelled is asked as well.
     * @param[in] input     Whether the test writes to the program's standard input (write(), close_input()).
     */
    ChildProcess(std::filesystem::path program, std::vector<std::string> args, mne::ProcessOptions options = {}, ChildInput input = ChildInput::Empty)
    {
        mne::ProcessOptions own = std::move(options);
        if (input == ChildInput::Writable) {
            own.input = [this](std::string& data) {
                const std::scoped_lock lock(m_mutex);
                data += m_input;
                m_input.clear();
                return !m_inputClosed;
            };
        }
        auto forward = std::move(own.on_output);
        own.on_output = [this, forward](mne::ProcessChannel channel, std::string_view data) {
            {
                const std::scoped_lock lock(m_mutex);
                (channel == mne::ProcessChannel::StdOut ? m_stdOut : m_stdErr).append(data);
                m_output.append(data);
            }
            m_changed.notify_all();
            if (forward) {
                forward(channel, data);
            }
        };
        auto started = std::move(own.on_started);
        own.on_started = [this, started](std::int64_t pid) {
            {
                const std::scoped_lock lock(m_mutex);
                m_pid = pid;
            }
            m_changed.notify_all();
            if (started) {
                started(pid);
            }
        };
        auto cancelled = std::move(own.cancelled);
        own.cancelled = [this, cancelled] {
            return m_kill.load() || (cancelled && cancelled());
        };
        m_thread = std::thread([this, program = std::move(program), args = std::move(args), own = std::move(own)] {
            mne::ProcessResult result = mne::run_process(program, args, own);
            {
                const std::scoped_lock lock(m_mutex);
                m_result = std::move(result);
                m_result.std_out = m_stdOut;
                m_result.std_err = m_stdErr;
                m_finished = true;
            }
            m_changed.notify_all();
        });
    }

    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    ChildProcess(ChildProcess&&) = delete;
    ChildProcess& operator=(ChildProcess&&) = delete;

    //=========================================================================================================
    /**
     * Ends the program if it still runs and waits for it.
     */
    ~ChildProcess()
    {
        kill();
        if (m_thread.joinable()) {
            m_thread.join();
        }
    }

    //=========================================================================================================
    /**
     * Waits a moment for the program to start, as QProcess::waitForStarted(): a program that cannot be started
     * ends at once.
     *
     * @param[in] timeout   How long to wait at most.
     *
     * @return Whether the program started (it runs, or it has ended after it started).
     */
    bool wait_for_started(std::chrono::milliseconds timeout = std::chrono::milliseconds(30000))
    {
        std::unique_lock lock(m_mutex);
        m_changed.wait_for(lock, std::min(timeout, std::chrono::milliseconds(200)), [this] { return m_finished; });
        return !m_finished || m_result.started;
    }

    //=========================================================================================================
    /**
     * Waits until the program has started, as QProcess::processId() after waitForStarted().
     *
     * @return The process id, or 0 if it could not be started.
     */
    [[nodiscard]] std::int64_t process_id()
    {
        std::unique_lock lock(m_mutex);
        m_changed.wait(lock, [this] { return m_pid != 0 || m_finished; });
        return m_pid;
    }

    //=========================================================================================================
    /**
     * @return Whether the program has not ended yet, as QProcess::state() != QProcess::NotRunning.
     */
    [[nodiscard]] bool running() const
    {
        const std::scoped_lock lock(m_mutex);
        return !m_finished;
    }

    //=========================================================================================================
    /**
     * Waits until the output holds @p text or the program has ended.
     *
     * @param[in] text      What to wait for in the standard output and error.
     * @param[in] timeout   How long to wait at most.
     *
     * @return Whether the output holds @p text.
     */
    bool wait_for_output(std::string_view text, std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(m_mutex);
        return m_changed.wait_for(lock, timeout, [this, text] { return m_output.contains(text) || m_finished; }) && m_output.contains(text);
    }

    //=========================================================================================================
    /**
     * Waits until the output holds more than @p size characters or the program has ended, as
     * QProcess::waitForReadyRead().
     *
     * @param[in] size      The size of the output the caller has seen.
     * @param[in] timeout   How long to wait at most.
     *
     * @return Whether there is more output.
     */
    bool wait_for_more_output(std::size_t size, std::chrono::milliseconds timeout)
    {
        std::unique_lock lock(m_mutex);
        return m_changed.wait_for(lock, timeout, [this, size] { return m_output.size() > size || m_finished; }) && m_output.size() > size;
    }

    //=========================================================================================================
    /**
     * Waits until the program has ended, as QProcess::waitForFinished().
     *
     * @param[in] timeout   How long to wait at most.
     *
     * @return Whether it has ended.
     */
    bool wait_for_finished(std::chrono::milliseconds timeout = std::chrono::milliseconds(30000))
    {
        std::unique_lock lock(m_mutex);
        return m_changed.wait_for(lock, timeout, [this] { return m_finished; });
    }

    //=========================================================================================================
    /**
     * Ends the program (SIGKILL, on Windows TerminateProcess) and waits for it, as QProcess::kill() and
     * waitForFinished().
     */
    void kill()
    {
        m_kill = true;
        wait_for_finished(std::chrono::milliseconds(60000));
    }

    //=========================================================================================================
    /**
     * Writes to the program's standard input, as QProcess::write(); for a program started with ChildInput::Writable.
     * The data is handed to the program while it runs, in the order written.
     *
     * @param[in] data   What to write.
     */
    void write(std::string_view data)
    {
        const std::scoped_lock lock(m_mutex);
        m_input.append(data);
    }

    //=========================================================================================================
    /**
     * Closes the program's standard input once everything written has reached it, as QProcess::closeWriteChannel().
     */
    void close_input()
    {
        const std::scoped_lock lock(m_mutex);
        m_inputClosed = true;
    }

    //=========================================================================================================
    /**
     * @return The standard output so far.
     */
    [[nodiscard]] std::string std_out() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_stdOut;
    }

    //=========================================================================================================
    /**
     * @param[in] offset   How much of the standard output the caller has read.
     *
     * @return The standard output after @p offset: what a caller that reads it piece by piece has not read yet,
     *         without copying what it has.
     */
    [[nodiscard]] std::string std_out_after(std::size_t offset) const
    {
        const std::scoped_lock lock(m_mutex);
        return offset < m_stdOut.size() ? m_stdOut.substr(offset) : std::string();
    }

    //=========================================================================================================
    /**
     * @return The size of the standard output and error so far, for wait_for_more_output().
     */
    [[nodiscard]] std::size_t output_size() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_output.size();
    }

    //=========================================================================================================
    /**
     * @return The standard error so far.
     */
    [[nodiscard]] std::string std_err() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_stdErr;
    }

    //=========================================================================================================
    /**
     * @return The standard output and error so far, in the order they arrived (QProcess::MergedChannels).
     */
    [[nodiscard]] std::string output() const
    {
        const std::scoped_lock lock(m_mutex);
        return m_output;
    }

    //=========================================================================================================
    /**
     * Waits until the program has ended.
     *
     * @return What run_process() returned, with the whole standard output and error.
     */
    [[nodiscard]] mne::ProcessResult result()
    {
        std::unique_lock lock(m_mutex);
        m_changed.wait(lock, [this] { return m_finished; });
        return m_result;
    }

private:
    mutable std::mutex m_mutex;
    std::condition_variable m_changed;
    std::atomic<bool> m_kill = false;
    bool m_finished = false;
    std::int64_t m_pid = 0;
    mne::ProcessResult m_result;
    std::string m_stdOut;
    std::string m_stdErr;
    std::string m_output;
    std::string m_input;
    bool m_inputClosed = false;
    std::thread m_thread;
};

} // namespace mne::test

#endif // MNE_TESTS_CHILD_PROCESS_H
