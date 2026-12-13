//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     windows_children.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Lets the children of a test on Windows find MNE-CPP's DLLs and fail rather than wait for a dialog.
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
 * ends at once instead of waiting for the system's error dialog. Both are inherited by the children. Elsewhere it
 * does nothing (the children find the libraries through their rpath).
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
#endif
}

} // namespace mne::test

#endif // TESTS_COMMON_WINDOWS_CHILDREN_H
