//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     project.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    JSON and CBOR codecs for @ref Project plus @ref read / @ref write thin façades that delegate to @ref MnaFile.
 *
 * The implementation serialises the project metadata
 * (name, description, @c mna_version, creation/modification
 * timestamps) followed by the @ref Subject list and the
 * @ref PipelineNode pipeline. The @c mna_version field is written from
 * @ref Project::CURRENT_SCHEMA_VERSION so older readers can
 * refuse projects from a future schema, while @c extras carries
 * forward-compatible additions through the round-trip without
 * loss.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "project.h"

#include "detail/struct_codec.h"
#include "mna_file.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** CBOR tag of a date and time as ISO 8601 text (RFC 8949 section 3.4.1). */
constexpr std::uint64_t kDateTimeTag = 0;

/** @return The JSON form without the dates, subjects, pipeline and setups. */
JSONObject metadata(const Project& project)
{
    JSONObject json = project.extras;
    json["mna_version"] = project.mna_version;
    json["name"] = project.name;
    json["description"] = project.description;
    return json;
}

/** @return The project described by @p json, without the dates, subjects, pipeline and setups. */
Project fromMetadata(const JSONObject& json)
{
    Project project;
    project.mna_version = json["mna_version"].to_std_string();
    project.name = json["name"].to_std_string();
    project.description = json["description"].to_std_string();
    project.extras = json.without({"mna_version", "name", "description", "created", "modified", "subjects", "pipeline", "setups"});
    return project;
}

/** @return A tag 0 date, or text; nothing for anything else. */
std::optional<UtcTime> timeFromCbor(const CBORValue& value)
{
    return parse_iso8601(value.is_tag() ? value.tagged_value().to_string() : value.to_string());
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Project::Project()
: mna_version(CURRENT_SCHEMA_VERSION)
, created(std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now()))
, modified(created)
{
}

//=============================================================================================================

JSONObject Project::to_json() const
{
    JSONObject json = metadata(*this);
    json["created"] = created ? format_iso8601(*created) : std::string();
    json["modified"] = modified ? format_iso8601(*modified) : std::string();
    json["subjects"] = detail::to_json_array(subjects);
    json["pipeline"] = detail::to_json_array(pipeline);
    if (!setups.empty()) {
        json["setups"] = detail::to_json_array(setups);
    }
    return json;
}

//=============================================================================================================

Project Project::from_json(const JSONObject& json)
{
    Project project = fromMetadata(json);
    project.created = parse_iso8601(json["created"].to_string());
    project.modified = parse_iso8601(json["modified"].to_string());
    project.subjects = detail::from_json_array<Subject>(json["subjects"]);
    project.pipeline = detail::from_json_array<PipelineNode>(json["pipeline"]);
    project.setups = detail::from_json_array<EngineSetup>(json["setups"]);
    return project;
}

//=============================================================================================================

CBORMap Project::to_cbor() const
{
    CBORMap cbor = CBORMap::from_json_object(metadata(*this));
    const auto date = [](const std::optional<UtcTime>& time) {
        return time ? CBORValue::tagged(kDateTimeTag, format_iso8601(*time, true)) : CBORValue(nullptr);
    };
    cbor.insert("created", date(created));
    cbor.insert("modified", date(modified));
    cbor.insert("subjects", detail::to_cbor_array(subjects));
    cbor.insert("pipeline", detail::to_cbor_array(pipeline));
    if (!setups.empty()) {
        cbor.insert("setups", detail::to_cbor_array(setups));
    }
    return cbor;
}

//=============================================================================================================

Project Project::from_cbor(const CBORMap& cbor)
{
    Project project = fromMetadata(cbor.to_json_object({"subjects", "pipeline", "setups"}));
    project.created = timeFromCbor(cbor["created"]);
    project.modified = timeFromCbor(cbor["modified"]);
    project.subjects = detail::from_cbor_array<Subject>(cbor["subjects"]);
    project.pipeline = detail::from_cbor_array<PipelineNode>(cbor["pipeline"]);
    project.setups = detail::from_cbor_array<EngineSetup>(cbor["setups"]);
    return project;
}

//=============================================================================================================

Expected<Project> Project::read(const std::filesystem::path& path)
{
    return MnaFile::read(path);
}

//=============================================================================================================

Expected<void> Project::write(const std::filesystem::path& path) const
{
    return MnaFile::write(*this, path);
}
