//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     command_schema.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    JSON Schema generation and validation definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "command_schema.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** Whether @p value is of the JSON Schema type @p type. */
bool of_type(const JSONValue& value, std::string_view type)
{
    if (type == "object") {
        return value.is_object();
    }
    if (type == "array") {
        return value.is_array();
    }
    if (type == "string") {
        return value.is_string();
    }
    if (type == "number") {
        return value.is_number();
    }
    if (type == "integer") {
        return value.is_number() && std::floor(value.to_double()) == value.to_double();
    }
    if (type == "boolean") {
        return value.is_bool();
    }
    if (type == "null") {
        return value.is_null();
    }
    return false;
}

std::string describe(const JSONValue& value)
{
    if (value.is_string()) {
        return std::format("'{}'", value.to_string());
    }
    if (value.is_number()) {
        return std::format("{}", value.to_double());
    }
    if (value.is_bool()) {
        return value.to_bool() ? "true" : "false";
    }
    return value.is_null() ? "null" : (value.is_array() ? "an array" : "an object");
}

void check(const JSONValue& value, const JSONObject& schema, const std::string& path, std::vector<std::string>& problems)
{
    const std::string where = path.empty() ? std::string("/") : path;
    const JSONValue& type = schema["type"];
    if (type.is_string() && !of_type(value, type.to_string())) {
        problems.push_back(std::format("{}: {} is not of type {}", where, describe(value), type.to_string()));
        return;
    }
    if (type.is_array()) {
        bool any = false;
        for (const JSONValue& one : type.to_array()) {
            any = any || of_type(value, one.to_string());
        }
        if (!any) {
            problems.push_back(std::format("{}: {} is of none of the allowed types", where, describe(value)));
            return;
        }
    }
    if (schema.contains("enum")) {
        bool listed = false;
        for (const JSONValue& option : schema["enum"].to_array()) {
            listed = listed || option == value || (option.is_number() && value.is_number() && option.to_double() == value.to_double());
        }
        if (!listed) {
            problems.push_back(std::format("{}: {} is not one of the allowed values", where, describe(value)));
        }
    }
    if (value.is_number()) {
        if (schema["minimum"].is_number() && value.to_double() < schema["minimum"].to_double()) {
            problems.push_back(std::format("{}: {} is below the minimum {}", where, value.to_double(), schema["minimum"].to_double()));
        }
        if (schema["maximum"].is_number() && value.to_double() > schema["maximum"].to_double()) {
            problems.push_back(std::format("{}: {} is above the maximum {}", where, value.to_double(), schema["maximum"].to_double()));
        }
    }
    if (value.is_object()) {
        const JSONObject& object = value.to_object();
        const JSONObject properties = schema["properties"].to_object(JSONObject());
        for (const JSONValue& name : schema["required"].to_array(JSONArray())) {
            if (!object.contains(name.to_string())) {
                problems.push_back(std::format("{}: the property '{}' is required", where, name.to_string()));
            }
        }
        for (const std::string& key : object.keys()) {
            if (properties.contains(key)) {
                check(object[key], properties[key].to_object(), std::format("{}/{}", path, key), problems);
            } else if (schema["additionalProperties"].is_bool() && !schema["additionalProperties"].to_bool()) {
                problems.push_back(std::format("{}: the property '{}' is not allowed", where, key));
            }
        }
    }
    if (value.is_array()) {
        const JSONArray& array = value.to_array();
        if (schema["minItems"].is_number() && static_cast<double>(array.size()) < schema["minItems"].to_double()) {
            problems.push_back(std::format("{}: {} items are fewer than {}", where, array.size(), schema["minItems"].to_double()));
        }
        if (schema["maxItems"].is_number() && static_cast<double>(array.size()) > schema["maxItems"].to_double()) {
            problems.push_back(std::format("{}: {} items are more than {}", where, array.size(), schema["maxItems"].to_double()));
        }
        const JSONArray prefix = schema["prefixItems"].to_array(JSONArray());
        for (std::size_t i = 0; i < array.size(); ++i) {
            const std::string item = std::format("{}/{}", path, i);
            if (i < prefix.size()) {
                check(array[i], prefix[i].to_object(), item, problems);
            } else if (schema["items"].is_object()) {
                check(array[i], schema["items"].to_object(), item, problems);
            }
        }
    }
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

JSONObject mne::node_parameter_schema(const NodeParameterInfo& info)
{
    JSONObject schema;
    switch (info.type) {
        case NodeParameterType::Bool:
            schema.insert("type", "boolean");
            break;
        case NodeParameterType::Int:
            schema.insert("type", "integer");
            break;
        case NodeParameterType::Double:
            schema.insert("type", "number");
            break;
        case NodeParameterType::Choice: {
            schema.insert("type", "string");
            schema.insert("enum", JSONArray::from_string_list(info.options));
            break;
        }
        case NodeParameterType::Text:
            schema.insert("type", "string");
            break;
        case NodeParameterType::List:
            schema.insert("type", "array");
            break;
    }
    JSONObject number;
    if (std::isfinite(info.minimum)) {
        number.insert("minimum", info.minimum);
    }
    if (std::isfinite(info.maximum)) {
        number.insert("maximum", info.maximum);
    }
    if (info.type == NodeParameterType::List) {
        number.insert("type", "number");
        schema.insert("items", number);
    } else if (info.type == NodeParameterType::Int || info.type == NodeParameterType::Double) {
        for (const std::string& key : number.keys()) {
            schema.insert(key, number[key]);
        }
    }
    if (!info.label.empty()) {
        schema.insert("title", info.label);
    }
    if (!info.description.empty()) {
        schema.insert("description", info.description);
    }
    if (!info.unit.empty()) {
        schema.insert("x-unit", info.unit);
    }
    if (info.step > 0.0) {
        schema.insert("x-step", info.step);
    }
    if (!std::holds_alternative<std::monostate>(info.default_value)) {
        schema.insert("default", parameter_to_json(info.default_value));
    }
    return schema;
}

//=============================================================================================================

std::vector<std::string> mne::check_json_schema(const JSONValue& value, const JSONObject& schema)
{
    std::vector<std::string> problems;
    check(value, schema, std::string(), problems);
    return problems;
}

//=============================================================================================================

JSONObject mne::apply_schema_defaults(const JSONObject& object, const JSONObject& schema)
{
    JSONObject filled = object;
    const JSONObject properties = schema["properties"].to_object(JSONObject());
    for (const std::string& key : properties.keys()) {
        const JSONObject property = properties[key].to_object();
        if (!filled.contains(key) && property.contains("default")) {
            filled.insert(key, property["default"]);
        }
    }
    return filled;
}
