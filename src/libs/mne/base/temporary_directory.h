//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     temporary_directory.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    TemporaryDirectory: a directory of its own under the system's temporary directory, removed with its
 *           contents when it goes out of scope; the standard C++ counterpart of QTemporaryDir.
 */

#ifndef BASE_TEMPORARY_DIRECTORY_H
#define BASE_TEMPORARY_DIRECTORY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "base_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string_view>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Makes a new, empty directory with a unique name under std::filesystem::temp_directory_path() (TMPDIR, TMP or
 * TEMP), so programs running at the same time never share files, and removes it with everything in it when it is
 * destroyed.
 *
 * @snippet ex_fiff_io/main.cpp temporary_directory_usage
 *
 * @brief A temporary directory removed with its contents at the end of its scope.
 *
 * @since 3.0.0
 */
class BASESHARED_EXPORT TemporaryDirectory
{
public:
    //=========================================================================================================
    /**
     * Makes the directory `TEMP/PREFIX-XXXXXX` in the temporary directory of the system, where `PREFIX` is @p prefix and `XXXXXX` random letters and digits.
     *
     * @param[in] prefix   Start of the directory's name, e.g. the program's name.
     *
     * @since 3.0.0
     */
    explicit TemporaryDirectory(std::string_view prefix = "mne-cpp");

    //=========================================================================================================
    /**
     * Removes the directory and its contents, unless set_auto_remove(false) was called.
     *
     * @since 3.0.0
     */
    ~TemporaryDirectory();

    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    TemporaryDirectory(TemporaryDirectory&&) = delete;
    TemporaryDirectory& operator=(TemporaryDirectory&&) = delete;

    //=========================================================================================================
    /**
     * @return Whether the directory could be made.
     *
     * @since 3.0.0
     */
    [[nodiscard]] bool is_valid() const noexcept
    {
        return !m_path.empty();
    }

    //=========================================================================================================
    /**
     * @return The directory; empty if it could not be made.
     *
     * @since 3.0.0
     */
    [[nodiscard]] const std::filesystem::path& path() const noexcept
    {
        return m_path;
    }

    //=========================================================================================================
    /**
     * @param[in] name   A file or directory name in UTF-8, e.g. "test_raw.fif".
     *
     * @return The path of @p name in the directory.
     *
     * @since 3.0.0
     */
    [[nodiscard]] std::filesystem::path file_path(std::string_view name) const;

    //=========================================================================================================
    /**
     * @param[in] remove   Whether the destructor removes the directory and its contents (the default).
     *
     * @since 3.0.0
     */
    void set_auto_remove(bool remove) noexcept
    {
        m_autoRemove = remove;
    }

private:
    std::filesystem::path m_path; /**< The directory, empty if it could not be made. */
    bool m_autoRemove = true;     /**< Whether the destructor removes the directory. */
};

} // namespace mne

#endif // BASE_TEMPORARY_DIRECTORY_H
