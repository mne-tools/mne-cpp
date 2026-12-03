//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     recording.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    JSON and CBOR codecs for @ref Recording — ordered @ref ProjectFileRef list plus opaque id and forward-compatible @c extras.
 *
 * The implementation defers to @ref ProjectFileRef::to_json and the
 * matching @c from_cbor for each file entry, preserving order so
 * the first @c ProjectFileRole::Raw element keeps its conventional
 * meaning as the canonical recording artefact. Unknown keys are
 * routed through @c extras on read/write so newer fields added by
 * tooling round-trip cleanly through this build.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "recording.h"

#include "detail/struct_codec.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The JSON form without the files, which differ between JSON and CBOR. */
JSONObject metadata(const Recording& item)
{
    JSONObject json = item.extras;
    json["id"] = item.id;
    return json;
}

/** @return The recording described by @p json, without the files. */
Recording from_metadata(const JSONObject& json)
{
    Recording item;
    item.id = json["id"].to_std_string();
    item.extras = json.without({"id", "files"});
    return item;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject Recording::to_json() const
{
    JSONObject json = metadata(*this);
    json["files"] = detail::to_json_array(files);
    return json;
}

//=============================================================================================================

Recording Recording::from_json(const JSONObject& json)
{
    Recording item = from_metadata(json);
    item.files = detail::from_json_array<ProjectFileRef>(json["files"]);
    return item;
}

//=============================================================================================================

CBORMap Recording::to_cbor() const
{
    CBORMap cbor = CBORMap::from_json_object(metadata(*this));
    cbor.insert("files", detail::to_cbor_array(files));
    return cbor;
}

//=============================================================================================================

Recording Recording::from_cbor(const CBORMap& cbor)
{
    Recording item = from_metadata(cbor.to_json_object({"files"}));
    item.files = detail::from_cbor_array<ProjectFileRef>(cbor["files"]);
    return item;
}
