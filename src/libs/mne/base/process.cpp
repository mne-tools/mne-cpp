//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     process.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    run_process() with posix_spawn or CreateProcess, and the host description.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "process.h"
#include "string_utils.h"

#if defined(_WIN32)
#include <cwchar>
#include <winsock2.h>
#include <windows.h>
#include <iphlpapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#elif !defined(__EMSCRIPTEN__)
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <libproc.h>
#include <net/if_dl.h>
#include <sys/sysctl.h>
#elif defined(__linux__)
#include <netpacket/packet.h>
#include <sys/socket.h>
#endif
extern char** environ; // NOLINT(readability-redundant-declaration): not declared by every libc header
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <fstream>
#include <string>
#include <system_error>
#include <thread>
#include <tuple>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::size_t kChunk = 65536;

#if !defined(__EMSCRIPTEN__) // WebAssembly cannot start processes

constexpr std::chrono::milliseconds kPoll{20};

/** Hands output to the callback or appends it to the result. */
void deliver(const ProcessOptions& options, ProcessResult& result, ProcessChannel channel, std::string_view data)
{
    if (data.empty())
        return;
    if (options.on_output)
        options.on_output(channel, data);
    else
        (channel == ProcessChannel::StdOut ? result.std_out : result.std_err).append(data);
}

#endif

#if defined(_WIN32)

std::wstring widen(std::string_view utf8)
{
    if (utf8.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), n);
    return wide;
}

/** Quotes one argument so that the C runtime's command-line parser gives it back unchanged. */
void append_quoted(std::wstring& line, const std::wstring& arg)
{
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
        line += arg;
        return;
    }
    line += L'"';
    std::size_t backslashes = 0;
    for (const wchar_t c : arg) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        line.append(c == L'"' ? (2 * backslashes) + 1 : backslashes, L'\\');
        backslashes = 0;
        line += c;
    }
    line.append(2 * backslashes, L'\\');
    line += L'"';
}

/** The caller's environment without @p removed and with @p overrides applied, as a CreateProcess block; empty when
 *  nothing changes. */
std::wstring environment_block(const std::vector<std::pair<std::string, std::string>>& overrides, const std::vector<std::string>& removed)
{
    if (overrides.empty() && removed.empty())
        return {};
    std::vector<std::wstring> entries;
    if (wchar_t* strings = GetEnvironmentStringsW()) {
        for (const wchar_t* p = strings; *p != L'\0'; p += std::wcslen(p) + 1)
            entries.emplace_back(p);
        FreeEnvironmentStringsW(strings);
    }
    for (const std::string& key : removed) {
        const std::wstring wkey = widen(key);
        std::erase_if(entries, [&](const std::wstring& entry) {
            return entry.size() > wkey.size() && entry[wkey.size()] == L'=' &&
                CompareStringOrdinal(entry.data(), static_cast<int>(wkey.size()), wkey.data(), static_cast<int>(wkey.size()), TRUE) == CSTR_EQUAL;
        });
    }
    for (const auto& [key, value] : overrides) {
        const std::wstring wkey = widen(key);
        std::erase_if(entries, [&](const std::wstring& entry) {
            return entry.size() > wkey.size() && entry[wkey.size()] == L'=' &&
                CompareStringOrdinal(entry.data(), static_cast<int>(wkey.size()), wkey.data(), static_cast<int>(wkey.size()), TRUE) == CSTR_EQUAL;
        });
        entries.push_back(wkey + L'=' + widen(value));
    }
    std::wstring block;
    for (const std::wstring& entry : entries) {
        block += entry;
        block += L'\0';
    }
    block += L'\0';
    return block;
}

/** Reads whatever @p pipe holds without blocking; closes it at end of file. */
void drain(HANDLE& pipe, ProcessChannel channel, const ProcessOptions& options, ProcessResult& result, std::array<char, kChunk>& buffer)
{
    while (pipe != nullptr) {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) {
            CloseHandle(pipe);
            pipe = nullptr;
            return;
        }
        if (available == 0)
            return;
        DWORD read = 0;
        if (!ReadFile(pipe, buffer.data(), static_cast<DWORD>(std::min<std::size_t>(available, buffer.size())), &read, nullptr) || read == 0)
            return;
        deliver(options, result, channel, std::string_view(buffer.data(), read));
    }
}

/** The standard input of the child: the write end of a pipe in non-blocking mode, fed from ProcessOptions::input. */
struct InputPipe
{
    HANDLE handle = nullptr; /**< The write end; nullptr once closed. */
    std::string pending;     /**< Given by ProcessOptions::input, not written yet. */
    bool more = true;        /**< Whether ProcessOptions::input may give more. */

    void close_pipe()
    {
        if (handle != nullptr)
            CloseHandle(handle);
        handle = nullptr;
        pending.clear();
        more = false;
    }

    /** Writes what the pipe takes; closes it when the input has ended or the child has closed its end. */
    void feed(const ProcessOptions& options)
    {
        while (handle != nullptr) {
            if (pending.empty() && more)
                more = options.input(pending);
            if (pending.empty()) {
                if (!more)
                    close_pipe();
                return;
            }
            // A pipe in PIPE_NOWAIT mode takes what fits and returns at once
            DWORD written = 0;
            if (!WriteFile(handle, pending.data(), static_cast<DWORD>(std::min<std::size_t>(pending.size(), 4096)), &written, nullptr)) {
                close_pipe();
                return;
            }
            if (written == 0)
                return;
            pending.erase(0, written);
        }
    }
};

#elif !defined(__EMSCRIPTEN__)

bool make_pipe(std::array<int, 2>& fds)
{
    if (pipe(fds.data()) != 0)
        return false;
    for (const int fd : fds)
        fcntl(fd, F_SETFD, FD_CLOEXEC);
    return true;
}

/** Makes the child start in @p dir. */
void add_chdir(posix_spawn_file_actions_t& actions, const char* dir)
{
#if defined(__APPLE__)
    posix_spawn_file_actions_addchdir(&actions, dir); // macOS 26, the deployment target
#else
    posix_spawn_file_actions_addchdir_np(&actions, dir);
#endif
}

/** Reads whatever @p fd holds; closes it at end of file. */
void drain(int& fd, ProcessChannel channel, const ProcessOptions& options, ProcessResult& result, std::array<char, kChunk>& buffer)
{
    const ssize_t n = read(fd, buffer.data(), buffer.size());
    if (n > 0) {
        deliver(options, result, channel, std::string_view(buffer.data(), static_cast<std::size_t>(n)));
    } else if (n == 0 || errno != EINTR) {
        close(fd);
        fd = -1;
    }
}

/** Writes to a pipe whose reader may have gone without raising SIGPIPE: the pipe has F_SETNOSIGPIPE where the
 *  platform knows it, elsewhere SIGPIPE is blocked for the call and taken back if the write raised it. */
ssize_t write_without_sigpipe(int fd, const char* data, std::size_t size)
{
#if defined(F_SETNOSIGPIPE)
    return write(fd, data, size);
#else
    sigset_t pipeSignal{};
    sigemptyset(&pipeSignal);
    sigaddset(&pipeSignal, SIGPIPE);
    sigset_t pending{};
    sigemptyset(&pending);
    sigpending(&pending);
    const bool alreadyPending = sigismember(&pending, SIGPIPE) == 1;
    sigset_t previous{};
    sigemptyset(&previous);
    pthread_sigmask(SIG_BLOCK, &pipeSignal, &previous);
    const ssize_t written = write(fd, data, size);
    const int error = errno;
    if (written < 0 && error == EPIPE && !alreadyPending) {
        const timespec immediately{0, 0};
        while (sigtimedwait(&pipeSignal, nullptr, &immediately) < 0 && errno == EINTR) {
        }
    }
    pthread_sigmask(SIG_SETMASK, &previous, nullptr);
    errno = error;
    return written;
#endif
}

/** The standard input of the child: the non-blocking write end of a pipe, fed from ProcessOptions::input. */
struct InputPipe
{
    int fd = -1;         /**< The write end; -1 once closed. */
    std::string pending; /**< Given by ProcessOptions::input, not written yet. */
    bool more = true;    /**< Whether ProcessOptions::input may give more. */

    void close_pipe()
    {
        if (fd >= 0)
            close(fd);
        fd = -1;
        pending.clear();
        more = false;
    }

    /** Writes what the pipe takes; closes it when the input has ended or the child has closed its end. */
    void feed(const ProcessOptions& options)
    {
        while (fd >= 0) {
            if (pending.empty() && more)
                more = options.input(pending);
            if (pending.empty()) {
                if (!more)
                    close_pipe();
                return;
            }
            const ssize_t n = write_without_sigpipe(fd, pending.data(), pending.size());
            if (n > 0) {
                pending.erase(0, static_cast<std::size_t>(n));
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                return;
            } else if (n == 0 || errno != EINTR) {
                close_pipe(); // the child has closed its standard input
                return;
            }
        }
    }
};

#endif

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

ProcessResult mne::run_process(const std::filesystem::path& program, std::span<const std::string> args, const ProcessOptions& options)
{
    ProcessResult result;
    using Clock = std::chrono::steady_clock;
    // No std::optional: GCC's -Wmaybe-uninitialized misreads one that is set on both branches
    const bool hasDeadline = options.timeout.has_value();
    const Clock::time_point deadline = Clock::now() + std::chrono::duration_cast<Clock::duration>(options.timeout.value_or(std::chrono::milliseconds(0)));
    std::array<char, kChunk> buffer{};

#if defined(__EMSCRIPTEN__)
    static_cast<void>(program);
    static_cast<void>(args);
    static_cast<void>(hasDeadline);
    static_cast<void>(deadline);
    static_cast<void>(buffer);
    result.error = "processes are not available in WebAssembly";
    return result;

#elif defined(_WIN32)
    std::wstring line;
    append_quoted(line, program.wstring());
    for (const std::string& arg : args) {
        line += L' ';
        append_quoted(line, widen(arg));
    }
    std::wstring environment = environment_block(options.environment, options.removed_environment);

    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE outRead = nullptr;
    HANDLE outWrite = nullptr;
    HANDLE errRead = nullptr;
    HANDLE errWrite = nullptr;
    HANDLE input = nullptr;
    InputPipe stdIn;
    bool opened = false;
    if (options.input) {
        opened = CreatePipe(&input, &stdIn.handle, &inherit, 0) != FALSE;
    } else {
        input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
        opened = input != INVALID_HANDLE_VALUE;
    }
    if (!opened || !CreatePipe(&outRead, &outWrite, &inherit, 0) || !CreatePipe(&errRead, &errWrite, &inherit, 0)) {
        result.error = std::system_category().message(static_cast<int>(GetLastError()));
        for (HANDLE h : {input, stdIn.handle, outRead, outWrite, errRead, errWrite}) {
            if (h != nullptr && h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
        }
        return result;
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);
    if (stdIn.handle != nullptr) {
        SetHandleInformation(stdIn.handle, HANDLE_FLAG_INHERIT, 0);
        DWORD mode = PIPE_READMODE_BYTE | PIPE_NOWAIT;
        SetNamedPipeHandleState(stdIn.handle, &mode, nullptr, nullptr);
    }

    // Only these three handles reach the child, so concurrent runs cannot keep each other's pipes open
    std::array<HANDLE, 3> inherited{input, outWrite, errWrite};
    SIZE_T attributeSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
    std::vector<std::byte> attributeStorage(attributeSize);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
    InitializeProcThreadAttributeList(attributes, 1, 0, &attributeSize);
    UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(), sizeof(inherited), nullptr, nullptr);

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input;
    startup.StartupInfo.hStdOutput = outWrite;
    startup.StartupInfo.hStdError = errWrite;
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION info{};
    const std::wstring workingDir = options.working_dir.wstring();
    const BOOL created = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                                        environment.empty() ? nullptr : environment.data(), workingDir.empty() ? nullptr : workingDir.c_str(),
                                        &startup.StartupInfo, &info);
    const DWORD createError = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    CloseHandle(input);
    CloseHandle(outWrite);
    CloseHandle(errWrite);
    if (!created) {
        result.error = std::system_category().message(static_cast<int>(createError));
        CloseHandle(outRead);
        CloseHandle(errRead);
        stdIn.close_pipe();
        return result;
    }
    CloseHandle(info.hThread);
    result.started = true;
    if (options.on_started)
        options.on_started(static_cast<std::int64_t>(info.dwProcessId));

    for (;;) {
        stdIn.feed(options);
        drain(outRead, ProcessChannel::StdOut, options, result, buffer);
        drain(errRead, ProcessChannel::StdErr, options, result, buffer);
        if (WaitForSingleObject(info.hProcess, static_cast<DWORD>(kPoll.count())) == WAIT_OBJECT_0)
            break;
        const bool cancelled = options.cancelled && options.cancelled();
        if (cancelled || (hasDeadline && Clock::now() >= deadline)) {
            TerminateProcess(info.hProcess, 1);
            WaitForSingleObject(info.hProcess, INFINITE);
            result.cancelled = cancelled;
            result.timed_out = !cancelled;
            break;
        }
    }
    drain(outRead, ProcessChannel::StdOut, options, result, buffer);
    drain(errRead, ProcessChannel::StdErr, options, result, buffer);
    for (HANDLE h : {outRead, errRead}) {
        if (h != nullptr)
            CloseHandle(h);
    }
    stdIn.close_pipe();
    DWORD exitCode = 0;
    GetExitCodeProcess(info.hProcess, &exitCode);
    CloseHandle(info.hProcess);
    if (!result.timed_out && !result.cancelled)
        result.exit_code = static_cast<int>(exitCode);
    return result;

#else
    std::array<int, 2> in{-1, -1};
    std::array<int, 2> out{-1, -1};
    std::array<int, 2> err{-1, -1};
    if ((options.input && !make_pipe(in)) || !make_pipe(out) || !make_pipe(err)) {
        result.error = std::generic_category().message(errno);
        for (const int fd : {in[0], in[1], out[0], out[1], err[0], err[1]}) {
            if (fd >= 0)
                close(fd);
        }
        return result;
    }
    InputPipe stdIn;
    stdIn.fd = in[1];
    if (stdIn.fd >= 0) {
        fcntl(stdIn.fd, F_SETFL, fcntl(stdIn.fd, F_GETFL) | O_NONBLOCK);
#if defined(F_SETNOSIGPIPE)
        fcntl(stdIn.fd, F_SETNOSIGPIPE, 1);
#endif
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (in[0] >= 0)
        posix_spawn_file_actions_adddup2(&actions, in[0], STDIN_FILENO);
    else
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, out[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, err[1], STDERR_FILENO);
    const std::string workingDir = options.working_dir.string();
    if (!workingDir.empty())
        add_chdir(actions, workingDir.c_str());

    const std::string path = program.string();
    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char*>(path.c_str())); // NOLINT(cppcoreguidelines-pro-type-const-cast): posix_spawn takes char* const[]
    for (const std::string& arg : args)
        argv.push_back(const_cast<char*>(arg.c_str())); // NOLINT(cppcoreguidelines-pro-type-const-cast): posix_spawn takes char* const[]
    argv.push_back(nullptr);

    std::vector<std::string> environment;
    std::vector<char*> envp;
    char** env = environ;
    if (!options.environment.empty() || !options.removed_environment.empty()) {
        for (char** p = environ; *p != nullptr; ++p) {
            const std::string_view entry(*p);
            const auto named = [&entry](std::string_view key) {
                return entry.size() > key.size() && entry.starts_with(key) && entry[key.size()] == '=';
            };
            const bool replaced = std::ranges::any_of(options.environment, [&](const auto& kv) { return named(kv.first); }) ||
                std::ranges::any_of(options.removed_environment, named);
            if (!replaced)
                environment.emplace_back(entry);
        }
        for (const auto& [key, value] : options.environment)
            environment.push_back(std::format("{}={}", key, value));
        envp.reserve(environment.size() + 1);
        for (std::string& entry : environment)
            envp.push_back(entry.data());
        envp.push_back(nullptr);
        env = envp.data();
    }

    pid_t pid = 0;
    const int spawned = posix_spawnp(&pid, path.c_str(), &actions, nullptr, argv.data(), env);
    posix_spawn_file_actions_destroy(&actions);
    if (in[0] >= 0)
        close(in[0]);
    close(out[1]);
    close(err[1]);
    if (spawned != 0) {
        result.error = std::generic_category().message(spawned);
        close(out[0]);
        close(err[0]);
        stdIn.close_pipe();
        return result;
    }
    result.started = true;
    if (options.on_started)
        options.on_started(static_cast<std::int64_t>(pid));

    std::array<int, 2> fds{out[0], err[0]};
    int status = 0;
    bool exited = false;
    while (!exited) {
        stdIn.feed(options);
        // The standard input is polled while it holds more than the pipe took
        std::array<pollfd, 3> polled{pollfd{fds[0], POLLIN, 0}, pollfd{fds[1], POLLIN, 0},
                                     pollfd{stdIn.pending.empty() ? -1 : stdIn.fd, POLLOUT, 0}};
        // Poll in short steps: a grandchild that inherited the pipes must not hold us after the child exits
        if (poll(polled.data(), polled.size(), static_cast<int>(kPoll.count())) > 0) {
            for (std::size_t i = 0; i < fds.size(); ++i) {
                if (fds[i] >= 0 && (polled[i].revents & (POLLIN | POLLHUP | POLLERR)) != 0)
                    drain(fds[i], i == 0 ? ProcessChannel::StdOut : ProcessChannel::StdErr, options, result, buffer);
            }
        }
        exited = waitpid(pid, &status, WNOHANG) == pid;
        const bool cancelled = !exited && options.cancelled && options.cancelled();
        if (!exited && (cancelled || (hasDeadline && Clock::now() >= deadline))) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
            result.cancelled = cancelled;
            result.timed_out = !cancelled;
            break;
        }
    }
    stdIn.close_pipe();
    for (int& fd : fds) {
        if (fd < 0)
            continue;
        fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
        while (fd >= 0) {
            const ssize_t n = read(fd, buffer.data(), buffer.size());
            if (n <= 0) {
                close(fd);
                fd = -1;
                break;
            }
            deliver(options, result, &fd == fds.data() ? ProcessChannel::StdOut : ProcessChannel::StdErr, std::string_view(buffer.data(), static_cast<std::size_t>(n)));
        }
    }
    if (result.timed_out || result.cancelled)
        return result;
    if (WIFEXITED(status))
        result.exit_code = WEXITSTATUS(status);
    else
        result.crashed = WIFSIGNALED(status);
    return result;
#endif
}

//=============================================================================================================

Expected<std::int64_t> mne::start_detached_process(const std::filesystem::path& program, std::span<const std::string> args,
                                                   const std::filesystem::path& log_file)
{
#if defined(__EMSCRIPTEN__)
    static_cast<void>(args);
    static_cast<void>(log_file);
    return fail(ErrorCode::Unsupported, "processes are not available in WebAssembly ({})", program.string());
#elif defined(_WIN32)
    std::wstring line;
    append_quoted(line, program.wstring());
    for (const std::string& arg : args) {
        line += L' ';
        append_quoted(line, widen(arg));
    }
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    HANDLE output = log_file.empty() ? CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr)
                                     : CreateFileW(log_file.wstring().c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit,
                                                   OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (input == INVALID_HANDLE_VALUE || output == INVALID_HANDLE_VALUE) {
        const std::string error = std::system_category().message(static_cast<int>(GetLastError()));
        for (HANDLE h : {input, output}) {
            if (h != INVALID_HANDLE_VALUE)
                CloseHandle(h);
        }
        return fail(ErrorCode::Io, "cannot start {}: {}", program.string(), error);
    }
    std::array<HANDLE, 2> inherited{input, output};
    SIZE_T attributeSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attributeSize);
    std::vector<std::byte> attributeStorage(attributeSize);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
    InitializeProcThreadAttributeList(attributes, 1, 0, &attributeSize);
    UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(), sizeof(inherited), nullptr, nullptr);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input;
    startup.StartupInfo.hStdOutput = output;
    startup.StartupInfo.hStdError = output;
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION info{};
    const BOOL created = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE,
                                        CREATE_NO_WINDOW | CREATE_NEW_PROCESS_GROUP | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                                        nullptr, &startup.StartupInfo, &info);
    const DWORD createError = GetLastError();
    DeleteProcThreadAttributeList(attributes);
    CloseHandle(input);
    CloseHandle(output);
    if (!created) {
        return fail(ErrorCode::Io, "cannot start {}: {}", program.string(), std::system_category().message(static_cast<int>(createError)));
    }
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    return static_cast<std::int64_t>(info.dwProcessId);
#else
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    const std::string logPath = log_file.empty() ? std::string("/dev/null") : log_file.string();
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, logPath.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
    posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    short flags = 0;
#if defined(POSIX_SPAWN_SETSID)
    flags |= POSIX_SPAWN_SETSID; // a session of its own: a signal to the caller's terminal does not reach it
#endif
#if defined(__APPLE__)
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT; // only the three standard descriptors reach it
#endif
    posix_spawnattr_setflags(&attributes, flags);

    const std::string path = program.string();
    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char*>(path.c_str())); // NOLINT(cppcoreguidelines-pro-type-const-cast): posix_spawn takes char* const[]
    for (const std::string& arg : args)
        argv.push_back(const_cast<char*>(arg.c_str())); // NOLINT(cppcoreguidelines-pro-type-const-cast): posix_spawn takes char* const[]
    argv.push_back(nullptr);
    pid_t pid = 0;
    const int spawned = posix_spawnp(&pid, path.c_str(), &actions, &attributes, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (spawned != 0) {
        return fail(ErrorCode::Io, "cannot start {}: {}", path, std::generic_category().message(spawned));
    }
    std::thread([pid] {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
        }
    }).detach();
    return static_cast<std::int64_t>(pid);
#endif
}

//=============================================================================================================

Expected<void> mne::open_with_default_application(const std::filesystem::path& path)
{
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        return fail(ErrorCode::NotFound, "cannot open {}: it does not exist", path.string());
    }
#if defined(__APPLE__)
    const std::filesystem::path opener = "/usr/bin/open";
#elif defined(_WIN32)
    const std::filesystem::path opener = "explorer.exe";
#else
    const std::filesystem::path opener = "xdg-open";
#endif
    const std::array<std::string, 1> args{utf8_from_path(std::filesystem::absolute(path, error))};
    if (const Expected<std::int64_t> started = start_detached_process(opener, args); !started) {
        return std::unexpected(started.error());
    }
    return {};
}

//=============================================================================================================

std::int64_t mne::current_process_id() noexcept
{
#if defined(_WIN32)
    return static_cast<std::int64_t>(GetCurrentProcessId());
#elif defined(__EMSCRIPTEN__)
    return 1;
#else
    return static_cast<std::int64_t>(getpid());
#endif
}

//=============================================================================================================

bool mne::terminate_process(std::int64_t pid, bool force) noexcept
{
    if (pid <= 0) {
        return false;
    }
#if defined(_WIN32)
    static_cast<void>(force);
    HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) {
        return false;
    }
    const bool ended = TerminateProcess(process, 1) != 0;
    CloseHandle(process);
    return ended;
#elif defined(__EMSCRIPTEN__)
    static_cast<void>(force);
    return false;
#else
    return kill(static_cast<pid_t>(pid), force ? SIGKILL : SIGTERM) == 0;
#endif
}

//=============================================================================================================

bool mne::process_running(std::int64_t pid) noexcept
{
    if (pid <= 0) {
        return false;
    }
#if defined(_WIN32)
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) {
        return GetLastError() == ERROR_ACCESS_DENIED;
    }
    DWORD exitCode = 0;
    const bool running = GetExitCodeProcess(process, &exitCode) && exitCode == STILL_ACTIVE;
    CloseHandle(process);
    return running;
#elif defined(__EMSCRIPTEN__)
    return pid == 1;
#else
    return kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#endif
}

//=============================================================================================================

std::vector<RunningProcess> mne::running_processes()
{
    std::vector<RunningProcess> processes;
#if defined(_WIN32)
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return processes;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more != FALSE; more = Process32NextW(snapshot, &entry)) {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ProcessID);
        if (process == nullptr) {
            continue;
        }
        std::array<wchar_t, 32768> name{};
        DWORD length = static_cast<DWORD>(name.size());
        if (QueryFullProcessImageNameW(process, 0, name.data(), &length) != FALSE) {
            processes.push_back(RunningProcess{.pid = static_cast<std::int64_t>(entry.th32ProcessID), .executable = std::filesystem::path(std::wstring(name.data(), length))});
        }
        CloseHandle(process);
    }
    CloseHandle(snapshot);
#elif defined(__APPLE__)
    const int count = proc_listallpids(nullptr, 0);
    if (count <= 0) {
        return processes;
    }
    // Room for processes started meanwhile
    std::vector<pid_t> pids(static_cast<std::size_t>(count) + 64);
    const int listed = proc_listallpids(pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
    for (int i = 0; i < listed && i < static_cast<int>(pids.size()); ++i) {
        std::array<char, PROC_PIDPATHINFO_MAXSIZE> path{};
        if (pids[static_cast<std::size_t>(i)] > 0 && proc_pidpath(pids[static_cast<std::size_t>(i)], path.data(), static_cast<std::uint32_t>(path.size())) > 0) {
            processes.push_back(RunningProcess{.pid = pids[static_cast<std::size_t>(i)], .executable = std::filesystem::path(path.data())});
        }
    }
#elif defined(__linux__)
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator("/proc", ec)) {
        const std::string name = entry.path().filename().string();
        if (name.empty() || !std::ranges::all_of(name, [](char c) { return c >= '0' && c <= '9'; })) {
            continue;
        }
        std::error_code linkError;
        std::filesystem::path executable = std::filesystem::read_symlink(entry.path() / "exe", linkError);
        if (!linkError) {
            processes.push_back(RunningProcess{.pid = std::stoll(name), .executable = std::move(executable)});
        }
    }
#endif
    return processes;
}

//=============================================================================================================

std::filesystem::path mne::user_settings_dir()
{
    const auto variable = [](const char* name) -> std::string {
        const char* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read-only
        return value == nullptr ? std::string() : std::string(value);
    };
    if (const std::string overridden = variable("MNE_CPP_SETTINGS_DIR"); !overridden.empty()) {
        return std::filesystem::path(overridden);
    }
#if defined(_WIN32)
    if (const wchar_t* appData = _wgetenv(L"APPDATA"); appData != nullptr && *appData != L'\0') { // NOLINT(concurrency-mt-unsafe): read-only
        return std::filesystem::path(appData) / "MNE-CPP";
    }
    return std::filesystem::temp_directory_path() / "MNE-CPP";
#else
    const std::string home = variable("HOME");
#if defined(__APPLE__)
    return std::filesystem::path(home.empty() ? "/tmp" : home) / "Library" / "Application Support" / "MNE-CPP";
#else
    if (const std::string config = variable("XDG_CONFIG_HOME"); !config.empty()) {
        return std::filesystem::path(config) / "mne-cpp";
    }
    return std::filesystem::path(home.empty() ? "/tmp" : home) / ".config" / "mne-cpp";
#endif
#endif
}

//=============================================================================================================

std::filesystem::path mne::user_cache_dir()
{
    const auto variable = [](const char* name) -> std::string {
        const char* value = std::getenv(name); // NOLINT(concurrency-mt-unsafe): read-only
        return value == nullptr ? std::string() : std::string(value);
    };
    if (const std::string overridden = variable("MNE_CPP_CACHE_DIR"); !overridden.empty()) {
        return path_from_utf8(overridden);
    }
    if (!variable("MNE_CPP_SETTINGS_DIR").empty()) {
        return user_settings_dir() / "cache";
    }
#if defined(_WIN32)
    if (const wchar_t* local = _wgetenv(L"LOCALAPPDATA"); local != nullptr && *local != L'\0') { // NOLINT(concurrency-mt-unsafe): read-only
        return std::filesystem::path(local) / "MNE-CPP" / "Cache";
    }
    return std::filesystem::temp_directory_path() / "MNE-CPP" / "Cache";
#else
    const std::string home = variable("HOME");
#if defined(__APPLE__)
    return std::filesystem::path(home.empty() ? "/tmp" : home) / "Library" / "Caches" / "MNE-CPP";
#else
    if (const std::string cache = variable("XDG_CACHE_HOME"); !cache.empty()) {
        return std::filesystem::path(cache) / "mne-cpp";
    }
    return std::filesystem::path(home.empty() ? "/tmp" : home) / ".cache" / "mne-cpp";
#endif
#endif
}

//=============================================================================================================

std::string mne::host_name()
{
#if defined(_WIN32)
    std::array<wchar_t, 256> name{};
    DWORD size = static_cast<DWORD>(name.size());
    if (!GetComputerNameExW(ComputerNameDnsHostname, name.data(), &size))
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, name.data(), static_cast<int>(size), nullptr, 0, nullptr, nullptr);
    std::string utf8(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, name.data(), static_cast<int>(size), utf8.data(), n, nullptr, nullptr);
    return utf8;
#elif defined(__EMSCRIPTEN__)
    return {};
#else
    std::array<char, 256> name{};
    if (gethostname(name.data(), name.size()) != 0)
        return {};
    name.back() = '\0';
    return name.data();
#endif
}

//=============================================================================================================

std::string mne::os_pretty_name()
{
#if defined(_WIN32)
    // RtlGetVersion reports the real version; GetVersionEx is capped by the application manifest
    using RtlGetVersion = LONG(WINAPI*)(OSVERSIONINFOEXW*);
    OSVERSIONINFOEXW version{};
    version.dwOSVersionInfoSize = sizeof(version);
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        if (auto get = reinterpret_cast<RtlGetVersion>(reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion"))))
            get(&version);
    }
    const auto [major, minor, build] = std::tuple(version.dwMajorVersion, version.dwMinorVersion, version.dwBuildNumber);
    if (version.wProductType != VER_NT_WORKSTATION && major == 10) {
        // Server releases are named by year, told apart by their build, as QSysInfo does
        const char* year = build >= 26100 ? "2025" : build >= 20348 ? "2022"
            : build >= 17763                                        ? "2019"
                                                                    : "2016";
        return std::format("Windows Server {} ({}.{}.{})", year, major, minor, build);
    }
    const ULONG product = major == 10 && build >= 22000 ? 11 : major;
    return std::format("Windows {} ({}.{}.{})", product, major, minor, build);
#elif defined(__APPLE__)
    std::array<char, 64> version{};
    std::size_t size = version.size();
    if (sysctlbyname("kern.osproductversion", version.data(), &size, nullptr, 0) != 0)
        return "macOS";
    return std::string("macOS ") + version.data();
#elif defined(__EMSCRIPTEN__)
    return "WebAssembly";
#else
    for (const char* file : {"/etc/os-release", "/usr/lib/os-release"}) {
        std::ifstream in(file);
        for (std::string line; std::getline(in, line);) {
            if (!line.starts_with("PRETTY_NAME="))
                continue;
            std::string_view value = std::string_view(line).substr(12);
            if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
                value = value.substr(1, value.size() - 2);
            return std::string(value);
        }
    }
    utsname system{};
    if (uname(&system) != 0)
        return {};
    return std::string(system.sysname) + ' ' + system.release;
#endif
}

//=============================================================================================================

std::string_view mne::cpu_architecture()
{
#if defined(__aarch64__) || defined(_M_ARM64)
    return "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    return "x86_64";
#elif defined(__i386__) || defined(_M_IX86)
    return "i386";
#elif defined(__arm__) || defined(_M_ARM)
    return "arm";
#elif defined(__wasm__)
    return "wasm";
#elif defined(__riscv) && __riscv_xlen == 64
    return "riscv64";
#else
    return "unknown";
#endif
}

//=============================================================================================================

std::uint64_t mne::peak_memory_bytes() noexcept
{
#if defined(_WIN32)
    PROCESS_MEMORY_COUNTERS counters{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &counters, sizeof(counters)) == 0)
        return 0;
    return static_cast<std::uint64_t>(counters.PeakWorkingSetSize);
#elif defined(__EMSCRIPTEN__)
    return 0;
#else
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) != 0)
        return 0;
#if defined(__APPLE__)
    return static_cast<std::uint64_t>(usage.ru_maxrss); // bytes on macOS
#else
    return static_cast<std::uint64_t>(usage.ru_maxrss) * 1024U; // KiB on Linux
#endif
#endif
}

//=============================================================================================================

std::vector<HardwareAddress> mne::hardware_addresses()
{
    std::vector<HardwareAddress> addresses;
    [[maybe_unused]] const auto add = [&addresses](const unsigned char* bytes, std::size_t length) {
        if (length != 6)
            return;
        HardwareAddress address{};
        std::copy_n(bytes, address.size(), address.begin());
        if (std::ranges::any_of(address, [](std::uint8_t b) { return b != 0; }))
            addresses.push_back(address);
    };
#if defined(_WIN32)
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buffer;
    ULONG status = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && status == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(size);
        status = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (status != NO_ERROR)
        return addresses;
    for (const IP_ADAPTER_ADDRESSES* adapter = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK || adapter->IfType == IF_TYPE_PPP)
            continue;
        add(adapter->PhysicalAddress, adapter->PhysicalAddressLength);
    }
#elif defined(__APPLE__) || defined(__linux__)
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0)
        return addresses;
    for (const ifaddrs* entry = list; entry; entry = entry->ifa_next) {
        const unsigned int flags = entry->ifa_flags;
        if (!entry->ifa_addr || !(flags & IFF_UP) || !(flags & IFF_RUNNING) || (flags & IFF_LOOPBACK) || (flags & IFF_POINTOPOINT))
            continue;
#if defined(__APPLE__)
        if (entry->ifa_addr->sa_family == AF_LINK) {
            const auto* link = reinterpret_cast<const sockaddr_dl*>(entry->ifa_addr);
            add(reinterpret_cast<const unsigned char*>(LLADDR(link)), link->sdl_alen);
        }
#else
        if (entry->ifa_addr->sa_family == AF_PACKET) {
            const auto* link = reinterpret_cast<const sockaddr_ll*>(entry->ifa_addr);
            add(link->sll_addr, link->sll_halen);
        }
#endif
    }
    freeifaddrs(list);
#endif
    return addresses;
}
