//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     parameter_binding.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    JSON and CBOR codecs for @ref ParameterBinding — target path, expression, trigger, period and dependency list.
 *
 * The implementation is a straightforward field-for-field codec
 * pair that keeps the expression body unchanged so future
 * evaluators with extended grammar can still consume bindings
 * written by this build. The @c dependencies list is written
 * explicitly (rather than re-derived from @c expression) so the
 * @ref ParameterTree triggering logic can avoid parsing formulas
 * at every check, and unknown fields round-trip through the
 * standard @c extras pattern.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "parameter_binding.h"

#include "detail/struct_codec.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject ParameterBinding::to_json() const
{
    JSONObject json;
    json["target"] = target_path;
    json["expression"] = expression;
    json["trigger"] = trigger;
    if (trigger == "periodic" && period_ms > 0) {
        json["period_ms"] = period_ms;
    }
    if (!dependencies.empty()) {
        json["dependencies"] = JSONArray::from_string_list(dependencies);
    }
    return json;
}

//=============================================================================================================

ParameterBinding ParameterBinding::from_json(const JSONObject& json)
{
    ParameterBinding b;
    b.target_path = json["target"].to_std_string();
    b.expression = json["expression"].to_std_string();
    b.trigger = json["trigger"].to_std_string();
    b.period_ms = json["period_ms"].to_int(0);
    b.dependencies = json["dependencies"].to_array().to_string_list();
    return b;
}

//=============================================================================================================

CBORMap ParameterBinding::to_cbor() const
{
    return detail::to_cbor_via_json(*this);
}

//=============================================================================================================

ParameterBinding ParameterBinding::from_cbor(const CBORMap& cbor)
{
    return from_json(cbor.to_json_object());
}
