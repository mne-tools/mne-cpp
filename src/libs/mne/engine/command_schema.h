//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     command_schema.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    JSON Schema 2020-12 for the command registry: generated from parameter descriptions, and a validator.
 *
 * The parameters and results of every registry entry are described by JSON Schema 2020-12 (T15.1, D40), so palettes,
 * generated dialogs, the control channel and agents know them without code for each command. The schemas are
 * generated from the C++ descriptions (NodeParameterInfo, DeviceControlInfo, OperationSchema) and use a small subset
 * of the standard, which check_json_schema() validates completely:
 *
 * | Keyword | Meaning |
 * |---|---|
 * | type | "object", "array", "string", "number", "integer", "boolean", "null", or an array of these |
 * | properties, required, additionalProperties (false) | objects |
 * | items, prefixItems, minItems, maxItems | arrays |
 * | enum | one of the listed values |
 * | oneOf | exactly one matching schema from a nonempty array of object schemas |
 * | minimum, maximum | numbers |
 * | exclusiveMinimum, exclusiveMaximum | numbers (since 3.0.0) |
 * | default, description, title, x-unit, x-step | annotations: not checked; apply_schema_defaults() fills defaults in |
 *
 * Any other keyword is an annotation for this validator; generated schemas use no other one.
 */

#ifndef ENGINE_COMMAND_SCHEMA_H
#define ENGINE_COMMAND_SCHEMA_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "engine_global.h"
#include "node_parameter.h"
#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @param[in] info   A node parameter.
 *
 * @return The JSON Schema of its value: its type, range, options and unit, its description and default.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT JSONObject node_parameter_schema(const NodeParameterInfo& info);

//=============================================================================================================
/**
 * Validates a value against a schema of the subset described in command_schema.h.
 *
 * @param[in] value    The value, e.g. the parameters of an invocation.
 * @param[in] schema   The schema.
 *
 * @return The problems found, each with the JSON pointer of the value it concerns ("/value: ..."); empty if the
 *         value is valid.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::vector<std::string> check_json_schema(const JSONValue& value, const JSONObject& schema);

//=============================================================================================================
/**
 * Says what a schema allows where a value does not match it, for the hint of a refused invocation: for every value
 * check_json_schema() finds a problem with, its JSON pointer and what it may be ("spacing: one of 'oct4', 'oct6'",
 * "snr: a number from 0.1 to 100", "count: give it, an integer from 1 to 10", "the properties are 'a', 'b'").
 *
 * @param[in] value    The value, e.g. the parameters of an invocation.
 * @param[in] schema   The schema.
 *
 * @return The hint, its parts separated by "; "; empty if the value matches the schema.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT std::string json_schema_hint(const JSONValue& value, const JSONObject& schema);

//=============================================================================================================
/**
 * @param[in] object   An object, e.g. the parameters of an invocation.
 * @param[in] schema   Its schema.
 *
 * @return The object with the "default" of every property it does not have.
 *
 * @since 3.0.0
 */
ENGINESHARED_EXPORT JSONObject apply_schema_defaults(const JSONObject& object, const JSONObject& schema);

} // namespace mne

#endif // ENGINE_COMMAND_SCHEMA_H
