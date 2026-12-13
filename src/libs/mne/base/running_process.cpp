//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     running_process.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    running_processes() definition.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "running_process.h"
#if defined(_WIN32)
#include <windows.h>
#include <tlhelp32.h>
#elif defined(__APPLE__)
#include <libproc.h>
#include <mach/mach_time.h>
#include <sys/types.h>
#elif defined(__linux__)
#include <unistd.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <system_error>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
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
        // A process that ended stays in the snapshot while a handle to it is open: it runs no more
        DWORD exitCode = 0;
        const bool running = GetExitCodeProcess(process, &exitCode) != FALSE && exitCode == STILL_ACTIVE;
        std::array<wchar_t, 32768> name{};
        DWORD length = static_cast<DWORD>(name.size());
        if (running && QueryFullProcessImageNameW(process, 0, name.data(), &length) != FALSE) {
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

std::optional<std::chrono::microseconds> mne::process_cpu_time(std::int64_t pid)
{
    if (pid <= 0) {
        return std::nullopt;
    }
#if defined(_WIN32)
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (process == nullptr) {
        return std::nullopt;
    }
    FILETIME created{};
    FILETIME ended{};
    FILETIME kernel{};
    FILETIME user{};
    DWORD exitCode = 0;
    // An ended process, kept by an open handle, is gone as on the other systems
    const bool running = GetExitCodeProcess(process, &exitCode) != FALSE && exitCode == STILL_ACTIVE;
    const BOOL read = running ? GetProcessTimes(process, &created, &ended, &kernel, &user) : FALSE;
    CloseHandle(process);
    if (read == FALSE) {
        return std::nullopt;
    }
    // Units of 100 ns
    const auto ticks = [](const FILETIME& time) {
        return (static_cast<std::uint64_t>(time.dwHighDateTime) << 32U) | time.dwLowDateTime;
    };
    return std::chrono::microseconds(static_cast<std::int64_t>((ticks(kernel) + ticks(user)) / 10U));
#elif defined(__APPLE__)
    proc_taskinfo info{};
    if (proc_pidinfo(static_cast<int>(pid), PROC_PIDTASKINFO, 0, &info, sizeof(info)) != static_cast<int>(sizeof(info))) {
        return std::nullopt;
    }
    // In units of the Mach clock (nanoseconds on Intel, not on Apple silicon)
    mach_timebase_info_data_t timebase{};
    mach_timebase_info(&timebase);
    const long double nanoseconds = static_cast<long double>(info.pti_total_user + info.pti_total_system) * timebase.numer / timebase.denom;
    return std::chrono::microseconds(static_cast<std::int64_t>(nanoseconds / 1000.0L));
#elif defined(__linux__)
    const auto text = [&]() -> std::string {
        std::string content;
        if (std::FILE* file = std::fopen(("/proc/" + std::to_string(pid) + "/stat").c_str(), "r")) { // NOLINT(cppcoreguidelines-owning-memory): closed below
            std::array<char, 1024> buffer{};
            const std::size_t read = std::fread(buffer.data(), 1, buffer.size() - 1, file);
            std::fclose(file);
            content.assign(buffer.data(), read);
        }
        return content;
    }();
    // The fields after the name in parentheses: state is the 3rd, utime the 14th and stime the 15th
    const std::size_t close = text.rfind(')');
    if (close == std::string::npos) {
        return std::nullopt;
    }
    std::vector<std::string> fields;
    std::string field;
    for (const char c : text.substr(close + 2)) {
        if (c == ' ') {
            fields.push_back(std::exchange(field, {}));
        } else {
            field += c;
        }
    }
    fields.push_back(field);
    if (fields.size() < 13) {
        return std::nullopt;
    }
    const long ticksPerSecond = sysconf(_SC_CLK_TCK);
    const long long ticks = std::stoll(fields[11]) + std::stoll(fields[12]);
    return std::chrono::microseconds(ticks * 1000000LL / (ticksPerSecond > 0 ? ticksPerSecond : 100));
#else
    return std::nullopt;
#endif
}
