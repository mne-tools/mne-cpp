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
#include <string>
#include <string_view>
#include <vector>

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
    if (schema.contains("oneOf")) {
        int matches = 0;
        for (const auto& alternative : schema["oneOf"].to_array()) {
            if (!alternative.is_object()) {
                problems.push_back(std::format("{}: expected an object schema in oneOf", where));
                return;
            }
            std::vector<std::string> errors;
            check(value, alternative.to_object(), path, errors);
            if (errors.empty() && ++matches > 1) {
                break;
            }
        }
        if (matches != 1) {
            problems.push_back(std::format("{}: expected exactly one matching schema in oneOf", where));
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
        if (schema["exclusiveMinimum"].is_number() && value.to_double() <= schema["exclusiveMinimum"].to_double()) {
            problems.push_back(std::format("{}: {} is not above {}", where, value.to_double(), schema["exclusiveMinimum"].to_double()));
        }
        if (schema["exclusiveMaximum"].is_number() && value.to_double() >= schema["exclusiveMaximum"].to_double()) {
            problems.push_back(std::format("{}: {} is not below {}", where, value.to_double(), schema["exclusiveMaximum"].to_double()));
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

/** @return A number of a schema as text, without trailing zeros. */
std::string number_text(const JSONValue& number)
{
    return std::format("{}", number.to_double());
}

/** @return What a schema allows, in words: "one of 'a', 'b'", "an integer from 1 to 10", "true or false", ... */
std::string allowed(const JSONObject& schema)
{
    if (schema.contains("enum")) {
        std::string options;
        for (const JSONValue& option : schema["enum"].to_array()) {
            options += (options.empty() ? "" : ", ") + describe(option);
        }
        return "one of " + options;
    }
    const JSONValue& type = schema["type"];
    if (type.is_array()) {
        std::string types;
        for (const JSONValue& one : type.to_array()) {
            types += (types.empty() ? "" : ", ") + std::string(one.to_string());
        }
        return "of the types " + types;
    }
    const std::string_view name = type.is_string() ? type.to_string() : std::string_view();
    if (name == "number" || name == "integer") {
        std::vector<std::string> bounds;
        if (schema["minimum"].is_number() && schema["maximum"].is_number()) {
            bounds.push_back(std::format("from {} to {}", number_text(schema["minimum"]), number_text(schema["maximum"])));
        } else if (schema["minimum"].is_number()) {
            bounds.push_back(std::format("of at least {}", number_text(schema["minimum"])));
        } else if (schema["maximum"].is_number()) {
            bounds.push_back(std::format("of at most {}", number_text(schema["maximum"])));
        }
        if (schema["exclusiveMinimum"].is_number()) {
            bounds.push_back(std::format("above {}", number_text(schema["exclusiveMinimum"])));
        }
        if (schema["exclusiveMaximum"].is_number()) {
            bounds.push_back(std::format("below {}", number_text(schema["exclusiveMaximum"])));
        }
        std::string text = name == "integer" ? "an integer" : "a number";
        for (std::size_t i = 0; i < bounds.size(); ++i) {
            text += (i == 0 ? " " : " and ") + bounds[i];
        }
        if (schema["x-unit"].is_string()) {
            text += std::format(" ({})", schema["x-unit"].to_string());
        }
        return text;
    }
    if (name == "boolean") {
        return "true or false";
    }
    if (name == "array") {
        std::string text = "an array";
        if (schema["minItems"].is_number() && schema["maxItems"].is_number()) {
            text += std::format(" of {} to {} items", number_text(schema["minItems"]), number_text(schema["maxItems"]));
        } else if (schema["minItems"].is_number()) {
            text += std::format(" of at least {} items", number_text(schema["minItems"]));
        } else if (schema["maxItems"].is_number()) {
            text += std::format(" of at most {} items", number_text(schema["maxItems"]));
        }
        return schema["items"].is_object() ? text + ", each " + allowed(schema["items"].to_object()) : text;
    }
    if (name == "object") {
        return "an object";
    }
    return name == "string" ? "a string" : "any value";
}

/** Adds to @p hints what the schema allows where @p value does not match it, as check() walks them. */
void hint(const JSONValue& value, const JSONObject& schema, const std::string& path, std::vector<std::string>& hints)
{
    const std::string where = path.empty() ? std::string("/") : path.substr(1);
    std::vector<std::string> problems;
    if (value.is_object() && schema["type"].is_string() && schema["type"].to_string() == "object") {
        const JSONObject& object = value.to_object();
        const JSONObject properties = schema["properties"].to_object(JSONObject());
        for (const JSONValue& name : schema["required"].to_array(JSONArray())) {
            if (!object.contains(name.to_string())) {
                const std::string property(name.to_string());
                hints.push_back(std::format("{}{}: give it, {}", path.empty() ? "" : where + "/", property, allowed(properties[property].to_object(JSONObject()))));
            }
        }
        bool unknown = false;
        for (const std::string& key : object.keys()) {
            if (properties.contains(key)) {
                hint(object[key], properties[key].to_object(), std::format("{}/{}", path, key), hints);
            } else {
                unknown = unknown || (schema["additionalProperties"].is_bool() && !schema["additionalProperties"].to_bool());
            }
        }
        if (unknown) {
            std::string names;
            for (const std::string& key : properties.keys()) {
                names += (names.empty() ? "'" : ", '") + key + "'";
            }
            hints.push_back(std::format("{}the properties are {}", path.empty() ? "" : where + ": ", names.empty() ? std::string("none") : names));
        }
        return;
    }
    if (value.is_array() && schema["type"].is_string() && schema["type"].to_string() == "array" && !schema.contains("prefixItems") &&
        schema["items"].is_object()) {
        // The items in turn, once their number is right
        JSONObject bounds = schema;
        bounds.remove("items");
        if (!check_json_schema(value, bounds).empty()) {
            hints.push_back(std::format("{}: {}", where, allowed(schema)));
            return;
        }
        const JSONArray& array = value.to_array();
        for (std::size_t i = 0; i < array.size(); ++i) {
            hint(array[i], schema["items"].to_object(), std::format("{}/{}", path, i), hints);
        }
        return;
    }
    if (!check_json_schema(value, schema).empty()) {
        hints.push_back(std::format("{}: {}", where, allowed(schema)));
    }
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string mne::json_schema_hint(const JSONValue& value, const JSONObject& schema)
{
    std::vector<std::string> hints;
    hint(value, schema, {}, hints);
    std::string text;
    for (const std::string& part : hints) {
        text += (text.empty() ? "" : "; ") + part;
    }
    return text;
}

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
