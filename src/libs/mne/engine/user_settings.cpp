//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     user_settings.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The shared settings file and the policy files: definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "user_settings.h"
#include <mne/base/byte_stream.h>
#include <mne/base/process.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cstdlib>
#include <system_error>
#include <thread>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::filesystem::path mne::user_settings_file()
{
    return user_settings_dir() / "settings.json";
}

//=============================================================================================================

std::vector<std::filesystem::path> mne::policy_files()
{
    std::vector<std::filesystem::path> files;
    if (const char* overridden = std::getenv("MNE_CPP_POLICY"); overridden != nullptr && *overridden != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        files.push_back(path_from_utf8(overridden));
    }
#if defined(_WIN32)
    const char* data = std::getenv("ProgramData"); // NOLINT(concurrency-mt-unsafe): read-only
    files.push_back(std::filesystem::path(data != nullptr && *data != '\0' ? path_from_utf8(data) : std::filesystem::path("C:/ProgramData")) / "MNE-CPP" / "policy.json");
#elif defined(__APPLE__)
    files.emplace_back("/Library/Application Support/MNE-CPP/policy.json");
#else
    files.emplace_back("/etc/mne-cpp/policy.json");
#endif
    return files;
}

//=============================================================================================================

JSONObject mne::read_settings_object(const std::filesystem::path& file)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(file, ec)) {
        return {};
    }
    const auto content = read_text_file(file);
    if (!content) {
        return {};
    }
    const JSONDocument document = JSONDocument::from_json(*content);
    return document.is_object() ? document.object() : JSONObject{};
}

//=============================================================================================================

std::optional<JSONValue> mne::read_setting(const std::filesystem::path& file, std::string_view section, std::string_view key)
{
    const JSONObject settings = read_settings_object(file);
    const JSONValue& value = settings[section][key];
    if (value.is_undefined() || value.is_null()) {
        return std::nullopt;
    }
    return value;
}

//=============================================================================================================

Expected<void> mne::write_json_object_file(const std::filesystem::path& file, const JSONObject& object)
{
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    const std::filesystem::path temporary = path_from_utf8(utf8_from_path(file) + ".tmp");
    if (auto written = write_text_file(temporary, JSONDocument(object).to_json()); !written) {
        return written;
    }
    // Windows refuses to replace a file that another process has open, as a program polling the file does for a moment:
    // the rename is tried again for up to a second
    for (int attempt = 0; attempt < 50; ++attempt) {
        ec.clear();
        std::filesystem::rename(temporary, file, ec);
        if (!ec) {
            return {};
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    std::filesystem::remove(temporary, ec);
    return fail(ErrorCode::Io, "cannot write {}", utf8_from_path(file));
}

//=============================================================================================================

Expected<void> mne::write_setting(const std::filesystem::path& file, std::string_view section, std::string_view key, const JSONValue& value)
{
    std::error_code ec;
    JSONObject settings;
    if (std::filesystem::exists(file, ec)) {
        const auto content = read_text_file(file);
        if (!content) {
            return std::unexpected(content.error());
        }
        const JSONDocument document = JSONDocument::from_json(*content);
        if (!document.is_object()) {
            return fail(ErrorCode::Format, "{} is no JSON object; it is left as it is", utf8_from_path(file));
        }
        settings = document.object();
    }
    JSONObject part = std::as_const(settings)[section].to_object(JSONObject{});
    if (value.is_null() || value.is_undefined()) {
        part.remove(key);
    } else {
        part.insert(key, value);
    }
    settings.insert(section, part);
    return write_json_object_file(file, settings);
}

//=============================================================================================================

std::optional<PolicyValue> mne::read_policy(std::span<const std::filesystem::path> files, std::string_view section, std::string_view key)
{
    for (const std::filesystem::path& file : files) {
        const JSONObject policy = read_settings_object(file);
        const JSONValue& value = policy[section][key];
        if (!value.is_undefined() && !value.is_null()) {
            return PolicyValue{.value = value, .file = file};
        }
    }
    return std::nullopt;
}
