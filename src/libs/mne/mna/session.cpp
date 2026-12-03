//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    JSON and CBOR codecs for @ref Session — ordered @ref Recording list plus opaque id and forward-compatible @c extras.
 *
 * Implementation mirrors the rest of the project tree: each
 * recording is serialised through @ref Recording::to_json /
 * @c to_cbor, ordering is preserved to keep run numbering stable,
 * and any unknown sidecar metadata supplied by newer tooling is
 * captured into @c extras on read and re-emitted on write so the
 * round-trip stays lossless across mne_mna versions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "session.h"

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

/** @return The JSON form without the recordings, which differ between JSON and CBOR. */
JSONObject metadata(const Session& item)
{
    JSONObject json = item.extras;
    json["id"] = item.id;
    return json;
}

/** @return The session described by @p json, without the recordings. */
Session from_metadata(const JSONObject& json)
{
    Session item;
    item.id = json["id"].to_std_string();
    item.extras = json.without({"id", "recordings"});
    return item;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject Session::to_json() const
{
    JSONObject json = metadata(*this);
    json["recordings"] = detail::to_json_array(recordings);
    return json;
}

//=============================================================================================================

Session Session::from_json(const JSONObject& json)
{
    Session item = from_metadata(json);
    item.recordings = detail::from_json_array<Recording>(json["recordings"]);
    return item;
}

//=============================================================================================================

CBORMap Session::to_cbor() const
{
    CBORMap cbor = CBORMap::from_json_object(metadata(*this));
    cbor.insert("recordings", detail::to_cbor_array(recordings));
    return cbor;
}

//=============================================================================================================

Session Session::from_cbor(const CBORMap& cbor)
{
    Session item = from_metadata(cbor.to_json_object({"recordings"}));
    item.recordings = detail::from_cbor_array<Recording>(cbor["recordings"]);
    return item;
}
