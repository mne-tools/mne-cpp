//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     project_file_ref.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    JSON and CBOR codecs for @ref ProjectFileRef, including base64 framing of embedded payloads and preservation of unknown keys in @c extras.
 *
 * The implementation is symmetric: every field declared in the
 * struct round-trips losslessly through both the JSON and CBOR
 * paths, embedded bytes are encoded as base64 in JSON (for
 * human-editability) and as a native byte string in CBOR (for
 * compactness), and any key not recognised by the current build
 * is shovelled into @c extras on read and re-emitted verbatim on
 * write to keep forward compatibility intact.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "project_file_ref.h"

#include "detail/struct_codec.h"

#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The JSON form without the embedded data. */
JSONObject metadata(const ProjectFileRef& ref)
{
    JSONObject json = ref.extras;
    json["role"] = to_string(ref.role);
    json["path"] = ref.path;
    json["sha256"] = ref.sha256;
    json["format"] = ref.format;
    json["size_bytes"] = ref.size_bytes;
    json["embedded"] = ref.embedded;
    return json;
}

/** @return The reference described by @p json, without the embedded data. */
ProjectFileRef from_metadata(const JSONObject& json)
{
    ProjectFileRef ref;
    ref.role = file_role_from_string(json["role"].to_string());
    ref.path = json["path"].to_std_string();
    ref.sha256 = json["sha256"].to_std_string();
    ref.format = json["format"].to_std_string();
    ref.size_bytes = static_cast<std::int64_t>(json["size_bytes"].to_double());
    ref.embedded = json["embedded"].to_bool();
    ref.extras = json.without({"role", "path", "sha256", "format", "size_bytes", "embedded", "data"});
    return ref;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject ProjectFileRef::to_json() const
{
    JSONObject json = metadata(*this);
    if (embedded && !data.empty()) {
        json["data"] = to_base64(data);
    }
    return json;
}

//=============================================================================================================

ProjectFileRef ProjectFileRef::from_json(const JSONObject& json)
{
    ProjectFileRef ref = from_metadata(json);
    if (ref.embedded) {
        ref.data = from_base64(json["data"].to_string()).value_or(std::vector<std::byte>{});
    }
    return ref;
}

//=============================================================================================================

CBORMap ProjectFileRef::to_cbor() const
{
    CBORMap cbor = CBORMap::from_json_object(metadata(*this));
    if (embedded && !data.empty()) {
        cbor.insert("data", data);
    }
    return cbor;
}

//=============================================================================================================

ProjectFileRef ProjectFileRef::from_cbor(const CBORMap& cbor)
{
    ProjectFileRef ref = from_metadata(cbor.to_json_object({"data"})); // the payload stays binary
    if (ref.embedded) {
        ref.data = cbor["data"].to_byte_array();
    }
    return ref;
}

//=============================================================================================================

Expected<void> ProjectFileRef::embed(const std::filesystem::path& file)
{
    Expected<std::vector<std::byte>> bytes = read_file_bytes(file);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    data = std::move(*bytes);
    size_bytes = static_cast<std::int64_t>(data.size());
    embedded = true;
    return {};
}

//=============================================================================================================

Expected<void> ProjectFileRef::extract(const std::filesystem::path& file)
{
    if (Expected<void> written = write_file_bytes(file, data); !written) {
        return written;
    }
    data.clear();
    embedded = false;
    return {};
}
