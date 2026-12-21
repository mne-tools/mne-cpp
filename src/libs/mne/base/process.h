//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     process.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Runs external programs and describes the host, the standard C++ counterpart of QProcess, QSysInfo and
 *           the hardware addresses of Qt's network interface list.
 *
 * run_process() starts a program without a shell, so arguments reach it verbatim, reads its standard output and
 * error while it runs and waits for it to finish or time out. Standard input is empty.
 */

#ifndef BASE_PROCESS_H
#define BASE_PROCESS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "base_global.h"
#include "error.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** The output streams of a child process. */
enum class ProcessChannel
{
    StdOut, /**< Standard output. */
    StdErr  /**< Standard error. */
};

//=============================================================================================================
/**
 * @brief How run_process() starts a program and what it does with its output.
 *
 * @snippet ex_base/main.cpp process_usage
 */
struct BASESHARED_EXPORT ProcessOptions
{
    std::filesystem::path working_dir;                               /**< Working directory; empty keeps the caller's. */
    std::vector<std::pair<std::string, std::string>> environment;    /**< Variables added to or replacing the caller's. */
    std::vector<std::string> removed_environment;                    /**< Variables of the caller's left out (since 3.0.0). */
    std::optional<std::chrono::milliseconds> timeout;                /**< Kill the program after this long; none waits. */
    std::function<void(ProcessChannel, std::string_view)> on_output; /**< Receives output as it arrives instead of the result. */
    std::function<bool()> cancelled;                                 /**< Asked while the program runs; true kills it (since 3.0.0). */
    std::function<void(std::int64_t)> on_started;                    /**< Receives the process id once the program runs (since 3.0.0). */

    /**
     * The program's standard input, asked while it runs: appends what to write next to its argument and returns
     * whether more may follow. Once it has returned false and everything is written, the standard input closes. It is
     * asked again only when what it gave is written, and not after the program has closed its standard input. Without
     * it the standard input is empty (since 3.0.0).
     */
    std::function<bool(std::string&)> input;
};

//=============================================================================================================
/**
 * @brief What happened when run_process() ran a program.
 *
 * @snippet ex_base/main.cpp process_usage
 */
struct BASESHARED_EXPORT ProcessResult
{
    bool started = false;   /**< The program was found and started. */
    bool timed_out = false; /**< The program was killed after ProcessOptions::timeout. */
    bool crashed = false;   /**< The program was ended by a signal. */
    bool cancelled = false; /**< The program was killed because ProcessOptions::cancelled said so (since 3.0.0). */
    int exit_code = -1;     /**< The exit code, if the program exited normally. */
    std::string std_out;    /**< Standard output, unless ProcessOptions::on_output took it. */
    std::string std_err;    /**< Standard error, unless ProcessOptions::on_output took it. */
    std::string error;      /**< Why the program could not be started. */

    /** @return Whether the program ran to completion and exited with code 0. */
    [[nodiscard]] bool ok() const
    {
        return started && !timed_out && !crashed && exit_code == 0;
    }
};

//=============================================================================================================
/**
 * Runs a program and waits for it.
 *
 * @param[in] program   The program; a bare name is looked up in @c PATH.
 * @param[in] args      The arguments, passed verbatim (no shell).
 * @param[in] options   Working directory, environment, timeout and output callback.
 *
 * @return The exit status and the collected output.
 */
BASESHARED_EXPORT ProcessResult run_process(const std::filesystem::path& program, std::span<const std::string> args, const ProcessOptions& options = {});

//=============================================================================================================
/**
 * Starts a program that outlives the caller, e.g. a service process, and returns at once. It runs in a session of
 * its own (POSIX) or without a console window (Windows); its standard input is empty and its output goes to
 * @p log_file, or nowhere. The caller never waits for it: on POSIX a thread of the caller collects its exit status,
 * so it leaves no zombie behind.
 *
 * @param[in] program    The program; a bare name is looked up in @c PATH.
 * @param[in] args       The arguments, passed verbatim (no shell).
 * @param[in] log_file   File that receives its standard output and error (appended); empty for none.
 *
 * @return Its process id, or Io (it could not be started) or Unsupported (WebAssembly).
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT Expected<std::int64_t> start_detached_process(const std::filesystem::path& program, std::span<const std::string> args,
                                                                const std::filesystem::path& log_file = {});

//=============================================================================================================
/**
 * Opens a file or directory with the application the desktop associates with it, a directory in the file manager,
 * like QDesktopServices::openUrl(QUrl::fromLocalFile(path)): with @c open on macOS, @c explorer on Windows and
 * @c xdg-open elsewhere, started detached. Returns at once.
 *
 * @param[in] path   An existing file or directory.
 *
 * @return Nothing, or NotFound (@p path does not exist), Io (the opener could not be started) or Unsupported
 *         (WebAssembly, or the environment variable MNE_CPP_OPEN_URLS is 0, as for tests and unattended runs: then
 *         nothing opens on the desktop).
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT Expected<void> open_with_default_application(const std::filesystem::path& path);

//=============================================================================================================
/**
 * Opens a web page in the person's web browser (@c open on macOS, @c explorer on Windows, @c xdg-open elsewhere),
 * started detached. Returns at once.
 *
 * @param[in] url   An https or http address.
 *
 * @return Nothing, or InvalidArgument (not an https or http address), Io (the opener could not be started) or
 *         Unsupported (WebAssembly, or may_open_externally() is false: tests and unattended runs open nothing).
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT Expected<void> open_web_page(std::string_view url);

//=============================================================================================================
/**
 * Whether this process may open something outside itself on the person's desktop: a web browser, the file manager,
 * a dialog of the operating system or another application's window. False while MNE_CPP_OPEN_URLS is "0", which every
 * test (mne_add_test), the workflow runs and the UI sweep set, so that nothing they run opens a window of its own.
 *
 * @return Whether external openers may run.
 *
 * @since 3.0.0
 */
[[nodiscard]] BASESHARED_EXPORT bool may_open_externally();

//=============================================================================================================
/**
 * @return The id of this process.
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT std::int64_t current_process_id() noexcept;

//=============================================================================================================
/**
 * Asks a process to end (SIGTERM on POSIX, so it can close its files and instance file) or ends it at once
 * (@p force: SIGKILL; on Windows always TerminateProcess).
 *
 * @param[in] pid     A process id, e.g. of start_detached_process().
 * @param[in] force   Whether to end it without asking.
 *
 * @return Whether the request was delivered; false for an unknown process and in WebAssembly.
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT bool terminate_process(std::int64_t pid, bool force = false) noexcept;

//=============================================================================================================
/**
 * @param[in] pid   A process id.
 *
 * @return Whether a process of this id runs, e.g. to tell a stale instance file from a live one; false in
 *         WebAssembly.
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT bool process_running(std::int64_t pid) noexcept;

//=============================================================================================================
/**
 * The per-user folder of MNE-CPP's settings and run-time files (instance files of running applications): the
 * variable MNE_CPP_SETTINGS_DIR if it is set (tests point it at a temporary folder), else
 * %APPDATA%\\MNE-CPP on Windows, ~/Library/Application Support/MNE-CPP on macOS and
 * $XDG_CONFIG_HOME/mne-cpp (default ~/.config/mne-cpp) elsewhere. The folder is not created.
 *
 * @return The folder.
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT std::filesystem::path user_settings_dir();

//=============================================================================================================
/**
 * The per-user folder of what MNE-CPP programs cache and can make again, e.g. the previews of MNE Inspect: the
 * variable MNE_CPP_CACHE_DIR if it is set, else the folder "cache" of user_settings_dir() when MNE_CPP_SETTINGS_DIR
 * is set (so a test that points its settings at a temporary folder caches there too), else
 * %LOCALAPPDATA%\\MNE-CPP\\Cache on Windows, ~/Library/Caches/MNE-CPP on macOS and $XDG_CACHE_HOME/mne-cpp (default
 * ~/.cache/mne-cpp) elsewhere. The folder is not created.
 *
 * @return The folder.
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT std::filesystem::path user_cache_dir();

//=============================================================================================================
/**
 * @return The name of this machine, like QSysInfo::machineHostName().
 */
BASESHARED_EXPORT std::string host_name();

//=============================================================================================================
/**
 * @return The operating system with its version, e.g. "macOS 15.3" or "Ubuntu 24.04.1 LTS".
 */
BASESHARED_EXPORT std::string os_pretty_name();

//=============================================================================================================
/**
 * @return The CPU architecture this code was built for, with the names QSysInfo::currentCpuArchitecture() uses.
 */
BASESHARED_EXPORT std::string_view cpu_architecture();

//=============================================================================================================
/**
 * The most physical memory this process has held at once: the peak resident set size (getrusage on macOS and Linux)
 * or peak working set (Windows), e.g. to measure what loading and running a model costs.
 *
 * @return Bytes; 0 where the platform does not tell (WebAssembly).
 *
 * @since 3.0.0
 */
BASESHARED_EXPORT std::uint64_t peak_memory_bytes() noexcept;

/** A 48-bit hardware (MAC) address, most significant byte first. */
using HardwareAddress = std::array<std::uint8_t, 6>;

//=============================================================================================================
/**
 * Lists the hardware addresses of the network interfaces that are up and running and are neither loopback nor
 * point-to-point, in interface order, as the operating system lists them.
 * Interfaces without a 48-bit address are left out.
 *
 * @return The addresses; empty where the platform has no network interfaces (WebAssembly).
 */
BASESHARED_EXPORT std::vector<HardwareAddress> hardware_addresses();

} // namespace mne

#endif // BASE_PROCESS_H
