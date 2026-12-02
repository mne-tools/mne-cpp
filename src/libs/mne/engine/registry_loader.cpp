//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     registry_loader.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Implementation of the @c mna-registry.json manifest reader, drop-in directory merger and registry-to-manifest serialiser.
 *
 * @ref RegistryLoader::load_file parses one manifest JSON, walks
 * the @c ops array, deserialises each entry into a
 * @ref OperationSchema with its port and attribute lists, and calls
 * @ref OperationRegistry::register_op; missing or malformed entries
 * are skipped with a warning so a single broken op does not
 * abort the load. @ref load_directory loads @c mna-registry.json
 * first, then every @c *.json file under @c mna-registry.d/ in
 * alphabetical order so later files override earlier definitions,
 * which is how plug-in packages extend or shadow built-in ops.
 *
 * @ref save_file inverts the process: it walks every schema
 * currently registered with @ref OperationRegistry, emits the
 * canonical manifest header (@c mna_registry_version, @c provider)
 * and the @c ops array, and writes the file pretty-printed so the
 * output remains diff-friendly under version control.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "registry_loader.h"

#include "operation_registry.h"
#include "operation_schema.h"

#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <system_error>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

OperationAttributeType attrTypeFromString(std::string_view text)
{
    if (text == "double")
        return OperationAttributeType::Double;
    if (text == "float")
        return OperationAttributeType::Float;
    if (text == "int")
        return OperationAttributeType::Int;
    if (text == "bool")
        return OperationAttributeType::Bool;
    return OperationAttributeType::String; // also "string" and "path"
}

std::string_view attrTypeToString(OperationAttributeType type)
{
    switch (type) {
        case OperationAttributeType::Double:
            return "double";
        case OperationAttributeType::Float:
            return "float";
        case OperationAttributeType::Int:
            return "int";
        case OperationAttributeType::Bool:
            return "bool";
        case OperationAttributeType::String:
            break;
    }
    return "string";
}

OperationSchemaPort parsePort(const JSONObject& obj)
{
    OperationSchemaPort port;
    port.name = obj["name"].to_std_string();
    port.data_kind = data_kind_from_string(obj["kind"].to_string());
    port.required = obj["required"].to_bool(true);
    port.description = obj["description"].to_std_string();
    return port;
}

JSONObject portToJson(const OperationSchemaPort& port)
{
    JSONObject obj;
    obj["name"] = port.name;
    obj["kind"] = to_string(port.data_kind);
    obj["description"] = port.description;
    if (!port.required)
        obj["required"] = false;
    return obj;
}

OperationSchemaAttribute parseAttr(const JSONObject& obj)
{
    OperationSchemaAttribute attr;
    attr.name = obj["name"].to_std_string();
    attr.type = attrTypeFromString(obj["type"].to_string());
    attr.required = obj["required"].to_bool(false);
    attr.description = obj["description"].to_std_string();
    attr.default_value = obj["default"];
    return attr;
}

JSONObject attrToJson(const OperationSchemaAttribute& attr)
{
    JSONObject obj;
    obj["name"] = attr.name;
    obj["type"] = attrTypeToString(attr.type);
    if (attr.required)
        obj["required"] = true;
    if (!attr.description.empty())
        obj["description"] = attr.description;
    if (!attr.default_value.is_undefined())
        obj["default"] = attr.default_value;
    return obj;
}

template<class T, class Parse>
std::vector<T> parseList(const JSONValue& value, Parse parse)
{
    std::vector<T> items;
    for (const JSONValue& item : value.to_array()) {
        items.push_back(parse(item.to_object()));
    }
    return items;
}

template<class T, class Write>
JSONArray writeList(const std::vector<T>& items, Write write)
{
    JSONArray array;
    for (const T& item : items) {
        array.push_back(write(item));
    }
    return array;
}

OperationSchema parseOp(const JSONObject& obj)
{
    OperationSchema schema;
    schema.op_type = obj["type"].to_std_string();
    schema.version = obj["version"].to_std_string();
    schema.binding = obj["binding"].to_string("internal");
    schema.category = obj["category"].to_std_string();
    schema.description = obj["description"].to_std_string();
    schema.library = obj["library"].to_std_string();
    schema.executable = obj["executable"].to_std_string();
    schema.cli_template = obj["cli_template"].to_std_string();
    schema.input_ports = parseList<OperationSchemaPort>(obj["inputs"], parsePort);
    schema.output_ports = parseList<OperationSchemaPort>(obj["outputs"], parsePort);
    schema.attributes = parseList<OperationSchemaAttribute>(obj["parameters"], parseAttr);
    return schema;
}

JSONObject opToJson(const OperationSchema& schema)
{
    JSONObject obj;
    obj["type"] = schema.op_type;
    obj["description"] = schema.description;
    if (!schema.version.empty())
        obj["version"] = schema.version;
    if (!schema.binding.empty())
        obj["binding"] = schema.binding;
    if (!schema.category.empty())
        obj["category"] = schema.category;
    if (!schema.library.empty())
        obj["library"] = schema.library;
    if (!schema.executable.empty())
        obj["executable"] = schema.executable;
    if (!schema.cli_template.empty())
        obj["cli_template"] = schema.cli_template;
    obj["inputs"] = writeList(schema.input_ports, portToJson);
    obj["outputs"] = writeList(schema.output_ports, portToJson);
    obj["parameters"] = writeList(schema.attributes, attrToJson);
    return obj;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

int RegistryLoader::load_file(const std::filesystem::path& path, OperationRegistry& registry)
{
    const Expected<std::string> text = read_text_file(path);
    if (!text) {
        Log::warning("RegistryLoader: Cannot open {}", utf8_from_path(path));
        return -1;
    }
    JSONParseError parseError;
    const JSONDocument doc = JSONDocument::from_json(*text, &parseError);
    if (parseError.error != JSONParseError::NoError) {
        Log::warning("RegistryLoader: JSON parse error in {} : {}", utf8_from_path(path), parseError.error_string());
        return -1;
    }
    const JSONObject& root = doc.object();
    if (!root.contains("mna_registry_version")) {
        Log::warning("RegistryLoader: Missing 'mna_registry_version' in {}", utf8_from_path(path));
        return -1;
    }

    int count = 0;
    for (const JSONValue& op : root["ops"].to_array()) {
        OperationSchema schema = parseOp(op.to_object());
        if (!schema.op_type.empty()) {
            registry.register_op(schema);
            ++count;
        }
    }
    Log::info("RegistryLoader: Loaded {} ops from {} (provider: {} )", count, utf8_from_path(path), root["provider"].to_string());
    return count;
}

//=============================================================================================================

int RegistryLoader::load_directory(const std::filesystem::path& dir, OperationRegistry& registry)
{
    int total = 0;
    std::error_code ec;
    if (const std::filesystem::path master = dir / "mna-registry.json"; std::filesystem::exists(master, ec)) {
        total += std::max(load_file(master, registry), 0);
    }

    std::vector<std::filesystem::path> dropIns;
    for (const auto& entry : std::filesystem::directory_iterator(dir / "mna-registry.d", ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".json") {
            dropIns.push_back(entry.path());
        }
    }
    std::ranges::sort(dropIns);
    for (const std::filesystem::path& file : dropIns) {
        total += std::max(load_file(file, registry), 0);
    }
    return total;
}

//=============================================================================================================

bool RegistryLoader::save_file(const std::filesystem::path& path, std::string_view provider, const OperationRegistry& registry)
{
    JSONObject root;
    root["mna_registry_version"] = "1.0";
    root["provider"] = provider;
    JSONArray ops;
    for (const std::string& op : registry.registered_ops()) {
        ops.push_back(opToJson(registry.schema(op)));
    }
    root["ops"] = std::move(ops);

    if (!write_text_file(path, JSONDocument(root).to_json(JSONDocument::Indented))) {
        Log::warning("RegistryLoader: Cannot write {}", utf8_from_path(path));
        return false;
    }
    return true;
}
