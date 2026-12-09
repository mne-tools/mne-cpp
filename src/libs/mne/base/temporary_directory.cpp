//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     temporary_directory.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the TemporaryDirectory class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "temporary_directory.h"
#include "string_utils.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <random>
#include <string>
#include <system_error>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

TemporaryDirectory::TemporaryDirectory(std::string_view prefix)
{
    std::error_code error;
    const std::filesystem::path base = std::filesystem::temp_directory_path(error);
    if (error) {
        return;
    }
    static constexpr std::string_view kLetters = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    std::random_device seed;
    std::mt19937_64 random((static_cast<std::uint64_t>(seed()) << 32U) ^ static_cast<std::uint64_t>(seed()));
    std::uniform_int_distribution<std::size_t> pick(0, kLetters.size() - 1);
    for (int attempt = 0; attempt < 100; ++attempt) {
        std::string name(prefix);
        name += '-';
        for (int i = 0; i < 8; ++i) {
            name += kLetters[pick(random)];
        }
        const std::filesystem::path candidate = base / path_from_utf8(name);
        // create_directory() is false without an error when the name is taken, so another process never shares it
        if (std::filesystem::create_directory(candidate, error)) {
            m_path = candidate;
            return;
        }
        if (error) {
            return;
        }
    }
}

//=============================================================================================================

TemporaryDirectory::~TemporaryDirectory()
{
    if (m_autoRemove && !m_path.empty()) {
        std::error_code error;
        std::filesystem::remove_all(m_path, error);
    }
}

//=============================================================================================================

std::filesystem::path TemporaryDirectory::file_path(std::string_view name) const
{
    return m_path / path_from_utf8(name);
}
