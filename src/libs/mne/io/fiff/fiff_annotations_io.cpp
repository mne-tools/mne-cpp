//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_annotations_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Reading and writing annotations as JSON and CSV files, and the JSON helpers of their extras.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_annotations_io.h"

#include "fiff_annotations_json.h"
#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using mne::ErrorCode;
using mne::Expected;
using mne::fail;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

std::string lowerExtension(const std::filesystem::path& path)
{
    return mne::to_lower(mne::utf8_from_path(path.extension()));
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::JsonArray mne::names_to_json(const std::vector<std::string>& names)
{
    mne::JsonArray array;
    array.reserve(names.size());
    for (const std::string& name : names) {
        array.push_back(name);
    }
    return array;
}

//=============================================================================================================

std::vector<std::string> mne::names_from_json(const mne::JsonArray& array)
{
    std::vector<std::string> names;
    names.reserve(array.size());
    for (const mne::JsonValue& name : array) {
        names.push_back(name.to_std_string());
    }
    return names;
}

//=============================================================================================================

mne::JsonObject mne::extras_to_json(const Annotation::Extras& extras)
{
    mne::JsonObject object;
    object.reserve(extras.size());
    for (const auto& [key, value] : extras) {
        object.insert(key, std::visit([](const auto& v) -> mne::JsonValue {
                          if constexpr (std::is_same_v<std::decay_t<decltype(v)>, std::monostate>) {
                              return nullptr;
                          } else {
                              return v;
                          }
                      },
                                      value));
    }
    return object;
}

//=============================================================================================================

Annotation::Extras mne::extras_from_json(const mne::JsonObject& object)
{
    Annotation::Extras extras;
    for (const auto& [key, value] : object) {
        Annotation::Extra extra;
        if (value.is_bool()) {
            extra = value.to_bool();
        } else if (value.is_integer()) {
            extra = value.to_integer();
        } else if (value.is_number()) {
            const double number = value.to_double();
            // JSON has one number type; integral values come back as int, as from Python's json
            if (std::trunc(number) == number && std::abs(number) < 9.007199254740992e15) {
                extra = static_cast<std::int64_t>(number);
            } else {
                extra = number;
            }
        } else if (value.is_string()) {
            extra = value.to_std_string();
        } else if (!value.is_null()) {
            continue;
        }
        extras.insert_or_assign(key, std::move(extra));
    }
    return extras;
}

//=============================================================================================================


//=============================================================================================================

Expected<Annotations> mne::read_annotations_json(const std::filesystem::path& path)
{
    const Expected<std::string> bytes = mne::read_text_file(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    mne::JsonParseError parseError;
    const mne::JsonDocument doc = mne::JsonDocument::from_json(*bytes, &parseError);
    if (parseError.error != mne::JsonParseError::NoError || !doc.is_object()) {
        return fail(ErrorCode::Format, "{} is not an annotation JSON file: {}", mne::utf8_from_path(path), parseError.error_string());
    }

    Annotations annot;
    for (const mne::JsonValue& entry : doc.object().value("annotations").to_array()) {
        const mne::JsonObject& obj = entry.to_object();
        annot.push_back({obj.value("onset").to_double(0.0),
                         obj.value("duration").to_double(0.0),
                         obj.value("description").to_std_string(),
                         names_from_json(obj.value("channel_names").to_array()),
                         obj.value("comment").to_std_string(),
                         extras_from_json(obj.value("extras").to_object())});
    }
    return annot;
}

//=============================================================================================================

Expected<void> mne::write_annotations_json(const std::filesystem::path& path, const Annotations& annotations)
{
    mne::JsonArray arr;
    arr.reserve(annotations.size());
    for (const Annotation& a : annotations) {
        arr.push_back(mne::JsonObject{{"onset", a.onset},
                                      {"duration", a.duration},
                                      {"description", a.description},
                                      {"channel_names", names_to_json(a.ch_names)},
                                      {"comment", a.comment},
                                      {"extras", extras_to_json(a.extras)}});
    }
    return mne::write_text_file(path, mne::JsonDocument(mne::JsonObject{{"annotations", std::move(arr)}}).to_json());
}

//=============================================================================================================

Expected<Annotations> mne::read_annotations_csv(const std::filesystem::path& path)
{
    const Expected<std::string> bytes = mne::read_text_file(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    Annotations annot;
    const mne::StringList lines = mne::split(*bytes, '\n');
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const std::string_view line = mne::trimmed(lines[i]);
        // The description may hold commas, so only the first two separate fields
        const std::size_t first = line.find(',');
        const std::size_t second = first == std::string_view::npos ? first : line.find(',', first + 1);
        if (second == std::string_view::npos) {
            continue;
        }
        const std::optional<double> onset = mne::to_double(line.substr(0, first));
        const std::optional<double> duration = mne::to_double(line.substr(first + 1, second - first - 1));
        if (onset && duration) {
            annot.append(*onset, *duration, std::string(line.substr(second + 1)));
        }
    }
    return annot;
}

//=============================================================================================================

Expected<void> mne::write_annotations_csv(const std::filesystem::path& path, const Annotations& annotations)
{
    // std::format writes the shortest text that reads back to the same double
    std::string text = "onset,duration,description\n";
    for (const Annotation& a : annotations) {
        std::format_to(std::back_inserter(text), "{},{},{}\n", a.onset, a.duration, a.description);
    }
    return mne::write_text_file(path, text);
}

//=============================================================================================================

Expected<Annotations> mne::read_annotations(const std::filesystem::path& path)
{
    const std::string extension = lowerExtension(path);
    if (extension == ".json") {
        return read_annotations_json(path);
    }
    if (extension == ".csv") {
        return read_annotations_csv(path);
    }
    if (Expected<Annotations> json = read_annotations_json(path); json || json.error().code == ErrorCode::Io) {
        return json;
    }
    return read_annotations_csv(path);
}

//=============================================================================================================

Expected<void> mne::write_annotations(const std::filesystem::path& path, const Annotations& annotations)
{
    return lowerExtension(path) == ".csv" ? write_annotations_csv(path, annotations) : write_annotations_json(path, annotations);
}
