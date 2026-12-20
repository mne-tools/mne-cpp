//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     windows_children.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Lets copies of a test that it starts from another folder find MNE-CPP's libraries; on Windows they fail
 *           rather than wait for a dialog.
 */

#ifndef TESTS_COMMON_WINDOWS_CHILDREN_H
#define TESTS_COMMON_WINDOWS_CHILDREN_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/string_utils.h>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cstdlib>
#endif

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>

namespace mne::test
{

//=============================================================================================================
/**
 * On Windows, a copy of a test's executable that the test starts from another folder (an installed component)
 * finds MNE-CPP's DLLs through the PATH, to which the test's folder is prepended; a child that cannot load a DLL
 * ends at once instead of waiting for the system's error dialog. On macOS and Linux its rpath (relative to the
 * executable) does not reach them from there: the libraries next to the test's are the fallback of the dynamic
 * loader (DYLD_FALLBACK_LIBRARY_PATH, LD_LIBRARY_PATH); on macOS the copy aborted with "Library missing" and a
 * crash report. The children inherit them.
 *
 * @since 3.0.0
 */
inline void let_children_find_the_libraries()
{
#if defined(_WIN32)
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    const std::wstring folder = mne::executable_dir().wstring();
    std::wstring path = folder;
    if (const wchar_t* current = _wgetenv(L"PATH"); current != nullptr && *current != L'\0') { // NOLINT(concurrency-mt-unsafe): before any thread
        path += L";";
        path += current;
    }
    _wputenv_s(L"PATH", path.c_str());
#else
#if defined(__APPLE__)
    const char* const variable = "DYLD_FALLBACK_LIBRARY_PATH";
#else
    const char* const variable = "LD_LIBRARY_PATH";
#endif
    std::string path = utf8_from_path((mne::executable_dir() / ".." / "lib").lexically_normal());
    if (const char* current = std::getenv(variable); current != nullptr && *current != '\0') { // NOLINT(concurrency-mt-unsafe): before any thread
        path += ":";
        path += current;
    }
    setenv(variable, path.c_str(), 1); // NOLINT(concurrency-mt-unsafe): before any thread
#endif
}

} // namespace mne::test

#endif // TESTS_COMMON_WINDOWS_CHILDREN_H
