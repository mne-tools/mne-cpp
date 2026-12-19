//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_schema.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The parts of the analyze.* command schemas every step uses.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_schema.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <system_error>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

JSONObject mne::analyze_object_schema(JSONObject properties, const std::vector<std::string>& required)
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

//=============================================================================================================

JSONObject mne::analyze_result_schema(std::string_view description)
{
    return JSONObject{{"type", "object"}, {"description", std::string(description)}};
}

//=============================================================================================================

JSONObject mne::analyze_enum_schema(const std::vector<std::string>& values, const std::string& description, const std::string& fallback)
{
    JSONObject schema{{"type", "string"}, {"enum", JSONArray::from_string_list(values)}, {"description", description}};
    if (!fallback.empty()) {
        schema.insert("default", fallback);
    }
    return schema;
}

//=============================================================================================================

JSONObject mne::analyze_number_property(const std::string& title, const std::string& description, double fallback, double minimum, double maximum,
                                        const std::string& unit)
{
    JSONObject schema{{"type", "number"}, {"title", title}, {"default", fallback}, {"minimum", minimum}, {"maximum", maximum}, {"description", description}};
    if (!unit.empty()) {
        schema.insert("x-unit", unit);
    }
    return schema;
}

//=============================================================================================================

JSONObject mne::analyze_bool_property(const std::string& title, const std::string& description, bool fallback)
{
    return JSONObject{{"type", "boolean"}, {"title", title}, {"default", fallback}, {"description", description}};
}

//=============================================================================================================

JSONObject mne::analyze_file_property(const std::string& title, const std::string& description)
{
    return JSONObject{{"type", "string"}, {"title", title}, {"default", ""}, {"description", description}};
}

//=============================================================================================================

JSONObject mne::analyze_overwrite_property()
{
    return analyze_bool_property("Overwrite", "Replace the file if it exists.", false);
}

//=============================================================================================================

CommandError mne::analyze_error_of(const Error& error, std::string hint)
{
    std::string code = "failed";
    // Without a hint of the caller, what helps with this kind of error
    std::string fallback = "see the log of MNE Analyze";
    switch (error.code) {
        case ErrorCode::NotFound:
            code = "not_found";
            fallback = "analyze.files lists the opened files; analyze.status what is open";
            break;
        case ErrorCode::InvalidArgument:
            code = "invalid_params";
            fallback = "check the parameters against the command's schema (analyze.status shows what is open)";
            break;
        case ErrorCode::Io:
            code = "io_error";
            fallback = "give a file that exists and can be read (an opened file by its id, analyze.files), and a folder you may write in";
            break;
        case ErrorCode::Cancelled:
            code = "cancelled";
            fallback = "run it again";
            break;
        case ErrorCode::Format:
        case ErrorCode::Unsupported:
            fallback = "give a file of the kind the command reads (analyze.file.inspect tells the kind of an opened file)";
            break;
    }
    return CommandError{code, error.what(), hint.empty() ? fallback : std::move(hint)};
}

//=============================================================================================================

std::expected<std::filesystem::path, CommandError> mne::analyze_output_file(const JSONObject& params, const std::filesystem::path& fallback)
{
    const std::string given = params["file"].to_std_string();
    const std::filesystem::path file = given.empty() ? fallback : path_from_utf8(given);
    std::error_code error;
    if (std::filesystem::exists(file, error) && !params["overwrite"].to_bool(false)) {
        return std::unexpected(CommandError{"exists", std::format("{} exists", utf8_from_path(file)), "Allow overwrite, or give another file."});
    }
    if (!file.parent_path().empty()) {
        std::filesystem::create_directories(file.parent_path(), error);
        if (!std::filesystem::is_directory(file.parent_path(), error)) {
            return std::unexpected(CommandError{"io_error", std::format("cannot make the folder {}", utf8_from_path(file.parent_path())), "Write into a folder you may write in."});
        }
    }
    return file;
}
