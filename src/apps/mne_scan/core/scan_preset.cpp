//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_preset.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of ScanPreset and ScanPresetTable.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_preset.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <fstream>
#include <iterator>
#include <set>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kSchema = "mne-cpp.scan-presets/1";

/** @return A JSON value as the text it stands for in a URI: strings as they are, booleans as 1 or 0, numbers. */
std::string value_text(const JSONValue& value)
{
    if (value.is_bool()) {
        return value.to_bool() ? "1" : "0";
    }
    if (value.is_integer()) {
        return std::to_string(value.to_integer());
    }
    if (value.is_number()) {
        return format_number(value.to_double(), 'g', 15);
    }
    return value.to_std_string();
}

/** @return @p text with the characters that would change the meaning of a URI percent-encoded. */
std::string percent_encode(std::string_view text, bool query)
{
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        const bool special = c == '%' || c == '?' || c == '#' || c == ' ' || (query && (c == '&' || c == '=' || c == '+'));
        if (special || static_cast<unsigned char>(c) < 0x20) {
            out += std::format("%{:02X}", static_cast<unsigned>(static_cast<unsigned char>(c)));
        } else {
            out += c;
        }
    }
    return out;
}

/** @return The URI without the query parameters whose value is empty. */
std::string drop_empty_parameters(const std::string& uri)
{
    const std::size_t question = uri.find('?');
    if (question == std::string::npos) {
        return uri;
    }
    std::string kept;
    std::size_t start = question + 1;
    while (start <= uri.size()) {
        std::size_t end = uri.find('&', start);
        if (end == std::string::npos) {
            end = uri.size();
        }
        const std::string_view pair(uri.data() + start, end - start);
        const std::size_t equals = pair.find('=');
        if (!pair.empty() && equals != std::string_view::npos && equals + 1 < pair.size()) {
            kept += kept.empty() ? "" : "&";
            kept += pair;
        }
        start = end + 1;
    }
    return kept.empty() ? uri.substr(0, question) : uri.substr(0, question + 1) + kept;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject ScanPreset::to_json() const
{
    JSONArray list;
    for (const ScanPresetParameter& parameter : parameters) {
        JSONObject entry{{"name", parameter.name},
                         {"label", parameter.label},
                         {"type", parameter.type},
                         {"default", parameter.default_value},
                         {"description", parameter.description}};
        if (!parameter.options.empty()) {
            entry["options"] = JSONArray::from_string_list(parameter.options);
        }
        list.append(entry);
    }
    return JSONObject{{"id", id},
                      {"name", name},
                      {"modality", modality},
                      {"description", description},
                      {"scheme", scheme},
                      {"uri", uri},
                      {"parameters", list},
                      {"panels", JSONArray::from_string_list(panels)},
                      {"setup", setup},
                      {"layout", layout},
                      {"hardware", hardware}};
}

//=============================================================================================================

ScanPreset ScanPreset::from_json(const JSONObject& json)
{
    ScanPreset preset;
    preset.id = json["id"].to_std_string();
    preset.name = json["name"].to_std_string();
    preset.modality = json["modality"].to_std_string();
    preset.description = json["description"].to_std_string();
    preset.scheme = json["scheme"].to_std_string();
    preset.uri = json["uri"].to_std_string();
    for (const JSONValue& item : json["parameters"].to_array()) {
        const JSONObject& entry = item.to_object();
        ScanPresetParameter parameter;
        parameter.name = entry["name"].to_std_string();
        parameter.label = entry["label"].to_std_string();
        parameter.type = entry.contains("type") ? entry["type"].to_std_string() : std::string("string");
        parameter.default_value = value_text(entry["default"]);
        parameter.description = entry["description"].to_std_string();
        parameter.options = entry["options"].to_array().to_string_list();
        preset.parameters.push_back(std::move(parameter));
    }
    preset.panels = json["panels"].to_array().to_string_list();
    preset.setup = json["setup"].to_std_string();
    preset.layout = json["layout"].to_std_string();
    preset.hardware = json["hardware"].to_bool(false);
    return preset;
}

//=============================================================================================================

EngineExpected<std::string> ScanPreset::expand(const JSONObject& values) const
{
    for (const std::string& key : values.keys()) {
        if (std::ranges::none_of(parameters, [&](const ScanPresetParameter& parameter) { return parameter.name == key; })) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("the preset '{}' has no parameter '{}'", id, key));
        }
    }
    std::string out;
    out.reserve(uri.size() + 64);
    bool inQuery = false;
    for (std::size_t i = 0; i < uri.size(); ++i) {
        const char c = uri[i];
        if (c != '{') {
            inQuery = inQuery || c == '?';
            out += c;
            continue;
        }
        const std::size_t close = uri.find('}', i);
        if (close == std::string::npos) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("the URI template of '{}' has an open brace", id));
        }
        const std::string key = uri.substr(i + 1, close - i - 1);
        const auto parameter = std::ranges::find(parameters, key, &ScanPresetParameter::name);
        if (parameter == parameters.end()) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("the URI template of '{}' names no parameter '{}'", id, key));
        }
        const std::string value = values.contains(key) ? value_text(values[key]) : parameter->default_value;
        if (value.empty() && parameter->type == "file") {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("the preset '{}' needs a value for '{}' ({})", id, key, parameter->label));
        }
        if (parameter->type == "choice" && !value.empty() && std::ranges::find(parameter->options, value) == parameter->options.end()) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("'{}' is no option of '{}' of the preset '{}'", value, key, id));
        }
        out += percent_encode(value, inQuery);
        i = close;
    }
    return drop_empty_parameters(out);
}

//=============================================================================================================

EngineExpected<ScanPresetTable> ScanPresetTable::read(const std::filesystem::path& file)
{
    const std::filesystem::path path = file.empty() ? default_file() : file;
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return engine_error(EngineErrorCode::Source, std::format("cannot read the presets {}", path.string()));
    }
    const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    JSONParseError error;
    const JSONDocument document = JSONDocument::from_json(text, &error);
    if (!document.is_object()) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("{} is no JSON object: {}", path.string(), error.error_string()));
    }
    return from_json(document.object());
}

//=============================================================================================================

EngineExpected<ScanPresetTable> ScanPresetTable::from_json(const JSONObject& json)
{
    if (json["schema"].to_string() != kSchema) {
        return engine_error(EngineErrorCode::InvalidParameter, std::format("not a presets file: the schema is not {}", kSchema));
    }
    ScanPresetTable table;
    std::set<std::string, std::less<>> ids;
    for (const JSONValue& item : json["presets"].to_array()) {
        ScanPreset preset = ScanPreset::from_json(item.to_object());
        if (preset.id.empty() || (preset.uri.empty() && preset.setup.empty())) {
            return engine_error(EngineErrorCode::InvalidParameter, "a preset needs an id and a URI template or a setup");
        }
        if (!ids.insert(preset.id).second) {
            return engine_error(EngineErrorCode::InvalidParameter, std::format("two presets are called '{}'", preset.id));
        }
        table.m_presets.push_back(std::move(preset));
    }
    return table;
}

//=============================================================================================================

std::filesystem::path ScanPresetTable::default_file()
{
    return resource_path("mne_scan/presets.json");
}

//=============================================================================================================

const std::vector<ScanPreset>& ScanPresetTable::presets() const noexcept
{
    return m_presets;
}

//=============================================================================================================

const ScanPreset* ScanPresetTable::find(std::string_view id) const noexcept
{
    const auto it = std::ranges::find(m_presets, id, &ScanPreset::id);
    return it == m_presets.end() ? nullptr : &*it;
}

//=============================================================================================================

JSONObject ScanPresetTable::to_json() const
{
    JSONArray list;
    list.reserve(m_presets.size());
    for (const ScanPreset& preset : m_presets) {
        list.append(preset.to_json());
    }
    return JSONObject{{"schema", kSchema}, {"presets", list}};
}
