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
#include <sys/types.h>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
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
