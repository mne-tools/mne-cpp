//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_copyfiles.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of copyfile_mef().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bids_copyfiles.h"

#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
namespace fs = std::filesystem;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<void> mne::copyfile_mef(const fs::path& src, const fs::path& dest)
{
    std::error_code ec;
    if (!fs::is_directory(src, ec)) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("copyfile_mef: {} is no MEF3 session directory", mne::utf8_from_path(src))));
    }
    if (fs::exists(dest, ec)) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("copyfile_mef: {} exists already", mne::utf8_from_path(dest))));
    }
    // shutil.copytree: the parents of the copy created
    if (dest.has_parent_path()) {
        fs::create_directories(dest.parent_path(), ec);
        if (ec) {
            return std::unexpected(Error(ErrorCode::Io, std::format("copyfile_mef: cannot create {}: {}", mne::utf8_from_path(dest.parent_path()), ec.message())));
        }
    }
    // The directories first without the permissions of the source (a read-only one could not be filled), then the files
    fs::create_directory(dest, ec);
    for (fs::recursive_directory_iterator it(src, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::path target = dest / fs::relative(it->path(), src, ec);
        if (it->is_directory(ec)) {
            fs::create_directory(target, ec);
        } else if (!ec) {
            fs::copy_file(it->path(), target, ec);
        }
    }
    if (ec) {
        return std::unexpected(Error(ErrorCode::Io, std::format("copyfile_mef: cannot copy {} to {}: {}", mne::utf8_from_path(src), mne::utf8_from_path(dest), ec.message())));
    }
    // mne_bids' _chmod_rw_R: readable and writable by user and group; the session directory keeps the permissions of
    // the source (copytree's copystat) plus those
    constexpr fs::perms userAndGroup = fs::perms::owner_all | fs::perms::group_all;
    constexpr fs::perms readWrite = fs::perms::owner_read | fs::perms::owner_write | fs::perms::group_read | fs::perms::group_write;
    for (fs::recursive_directory_iterator it(dest, ec), end; !ec && it != end; it.increment(ec)) {
        fs::permissions(it->path(), it->is_directory(ec) ? userAndGroup : readWrite, fs::perm_options::replace, ec);
    }
    if (!ec) {
        fs::permissions(dest, fs::status(src, ec).permissions() | userAndGroup, fs::perm_options::replace, ec);
    }
    if (ec) {
        return std::unexpected(Error(ErrorCode::Io, std::format("copyfile_mef: cannot make {} writable: {}", mne::utf8_from_path(dest), ec.message())));
    }
    return {};
}
