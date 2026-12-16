//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hed_schema.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Reads HED XML schemas as hedtools 1.3 does (hed/schema/hed_schema*.py).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hed_schema.h"

#include <mne/base/string_utils.h>
#include <mne/base/xml.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <mutex>
#include <optional>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL FUNCTIONS
//=============================================================================================================

namespace
{

using Attributes = std::map<std::string, std::string, std::less<>>;

/** The attributes of a schema element; several values join with commas, a flag has an empty value. */
Attributes element_attributes(const XMLElement& element, std::string_view tag)
{
    Attributes attributes;
    for (const XMLElement& child : element.children) {
        if (child.local_name() != tag) {
            continue;
        }
        const XMLElement* name = child.child("name");
        if (name == nullptr || name->text.empty()) {
            continue;
        }
        std::string value;
        for (const XMLElement& part : child.children) {
            if (part.local_name() == "value" && !part.text.empty()) {
                value += value.empty() ? part.text : "," + part.text;
            }
        }
        attributes[name->text] = std::move(value);
    }
    return attributes;
}

/** The name of a schema element. */
std::string element_name(const XMLElement& element)
{
    const XMLElement* name = element.child("name");
    return name == nullptr ? std::string() : std::string(trimmed(name->text));
}

/** Major, minor and patch of a semantic version, -1 for a part that is not a number. */
std::array<int, 3> version_parts(std::string_view version)
{
    std::array<int, 3> parts = {-1, -1, -1};
    const StringList fields = split(version, '.');
    for (std::size_t i = 0; i < std::min<std::size_t>(fields.size(), parts.size()); ++i) {
        parts[i] = to_int(fields[i]).value_or(-1);
    }
    return parts;
}

bool version_at_least(std::string_view version, std::string_view minimum)
{
    return version_parts(version) >= version_parts(minimum);
}

/** The plural of a unit name as the inflect package forms it for the units of the standard schemas. */
std::string plural(const std::string& unit)
{
    if (unit == "hertz") {
        return unit;
    }
    if (unit == "foot") {
        return "feet";
    }
    const std::size_t space = unit.find(' ');
    if (space != std::string::npos) {
        return plural(unit.substr(0, space)) + unit.substr(space);
    }
    const auto ends_with = [&unit](std::string_view suffix) {
        return unit.ends_with(suffix);
    };
    if (ends_with("s") || ends_with("x") || ends_with("z") || ends_with("ch") || ends_with("sh")) {
        return unit + "es";
    }
    if (unit.size() > 1 && unit.back() == 'y' && std::string_view("aeiou").find(unit[unit.size() - 2]) == std::string_view::npos) {
        return unit.substr(0, unit.size() - 1) + "ies";
    }
    return unit + "s";
}

/** A unit modifier of the schema. */
struct Modifier
{
    std::string name;
    bool si_unit_modifier = false;
    bool si_unit_symbol_modifier = false;
};

/** Every form of a unit, as UnitEntry.finalize_entry derives them. */
std::vector<std::string> derived_forms(const HEDUnit& unit, const std::vector<Modifier>& modifiers)
{
    std::vector<std::string> prefixes;
    if (unit.si_unit) {
        for (const Modifier& modifier : modifiers) {
            if (unit.unit_symbol ? modifier.si_unit_symbol_modifier : modifier.si_unit_modifier) {
                prefixes.push_back(modifier.name);
            }
        }
    }
    std::vector<std::string> forms;
    const bool compound = unit.si_unit && (unit.name.find("-per-") != std::string::npos || unit.name.find('^') != std::string::npos);
    if (compound) {
        std::vector<std::pair<std::string, std::string>> components;
        std::string rest = unit.name;
        bool valid = true;
        while (valid) {
            const std::size_t per = rest.find("-per-");
            const std::string component = rest.substr(0, per);
            const std::size_t caret = component.find('^');
            const std::string base = component.substr(0, caret);
            const std::string exponent = caret == std::string::npos ? std::string() : component.substr(caret + 1);
            const std::optional<int> power = exponent.empty() ? std::optional<int>(1) : to_int(exponent);
            valid = !base.empty() && power.has_value();
            if (valid) {
                components.emplace_back(base, *power == 1 ? std::string() : "^" + std::to_string(*power));
            }
            if (per == std::string::npos) {
                break;
            }
            rest = rest.substr(per + 5);
        }
        if (valid) {
            std::vector<std::string> choices = {std::string()};
            choices.insert(choices.end(), prefixes.begin(), prefixes.end());
            std::vector<std::size_t> pick(components.size(), 0);
            while (true) {
                std::string form;
                for (std::size_t i = 0; i < components.size(); ++i) {
                    form += (i == 0 ? "" : "-per-") + choices[pick[i]] + components[i].first + components[i].second;
                }
                forms.push_back(std::move(form));
                std::size_t digit = components.size();
                while (digit > 0) {
                    --digit;
                    if (++pick[digit] < choices.size()) {
                        break;
                    }
                    pick[digit] = 0;
                    if (digit == 0) {
                        digit = components.size() + 1;
                        break;
                    }
                }
                if (digit > components.size()) {
                    break;
                }
            }
            return forms;
        }
    }
    std::vector<std::string> bases = {unit.name};
    if (!unit.unit_symbol && plural(unit.name) != unit.name) {
        bases.push_back(plural(unit.name));
    }
    for (const std::string& base : bases) {
        forms.push_back(base);
        for (const std::string& prefix : prefixes) {
            forms.push_back(prefix + base);
        }
    }
    return forms;
}

/** The value-class defaults of hedtools' character_sets.json for standard schemas from 8.3.0 to before 8.5.0. */
std::vector<std::string> default_character_sets(std::string_view value_class)
{
    if (value_class == "dateTimeClass") {
        return {"digits", "T", "hyphen", "colon", "period", "plus", "Z"};
    }
    if (value_class == "nameClass") {
        return {"letters", "digits", "hyphen", "underscore", "nonascii"};
    }
    if (value_class == "numericClass") {
        return {"digits", "E", "e", "plus", "hyphen", "period"};
    }
    if (value_class == "posixPath") {
        return {"digits", "letters", "forward-slash", "colon"};
    }
    if (value_class == "textClass") {
        return {"text"};
    }
    return {};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

bool HEDTagEntry::has_attribute(std::string_view attribute) const
{
    return attributes.contains(attribute);
}

//=============================================================================================================

Expected<HEDSchema> HEDSchema::read(const std::filesystem::path& path)
{
    Expected<XMLElement> root = read_xml_file(path);
    if (!root) {
        return std::unexpected(root.error());
    }
    return from_xml(*root, utf8_from_path(path));
}

//=============================================================================================================

Expected<HEDSchema> HEDSchema::parse(std::string_view xml)
{
    Expected<XMLElement> root = parse_xml(xml);
    if (!root) {
        return std::unexpected(root.error());
    }
    return from_xml(*root, "The document");
}

//=============================================================================================================

Expected<HEDSchema> HEDSchema::from_xml(const XMLElement& root, std::string_view source)
{
    HEDSchema schema;
    const std::string* version = root.attribute("version");
    const std::string* library = root.attribute("library");
    if (root.local_name() != "HED" || version == nullptr) {
        return fail(ErrorCode::Format, "{} is not a HED XML schema", source);
    }
    if (library != nullptr && !library->empty()) {
        return fail(ErrorCode::Unsupported, "{} is the library schema {}; only standard HED schemas are read", source, *library);
    }
    if (!version_at_least(*version, "8.3.0")) {
        return fail(ErrorCode::Unsupported, "{} is HED {}; only standard schemas from 8.3.0 on are read", source, *version);
    }
    schema.m_version = *version;

    // Attributes that pass to child tags: every schema attribute but the annotation properties and inLibrary.
    std::vector<std::string> inheritable;
    if (const XMLElement* definitions = root.child("schemaAttributeDefinitions")) {
        for (const XMLElement& definition : definitions->children) {
            if (definition.local_name() != "schemaAttributeDefinition") {
                continue;
            }
            const std::string name = element_name(definition);
            if (!element_attributes(definition, "property").contains("annotationProperty") && name != "inLibrary") {
                inheritable.push_back(name);
            }
        }
    }

    std::vector<Modifier> modifiers;
    if (const XMLElement* definitions = root.child("unitModifierDefinitions")) {
        for (const XMLElement& definition : definitions->children) {
            if (definition.local_name() == "unitModifierDefinition") {
                const Attributes attributes = element_attributes(definition, "attribute");
                modifiers.push_back({element_name(definition), attributes.contains("SIUnitModifier"), attributes.contains("SIUnitSymbolModifier")});
            }
        }
    }
    if (const XMLElement* definitions = root.child("unitClassDefinitions")) {
        for (const XMLElement& definition : definitions->children) {
            if (definition.local_name() != "unitClassDefinition") {
                continue;
            }
            HEDUnitClass unit_class;
            unit_class.name = element_name(definition);
            const Attributes attributes = element_attributes(definition, "attribute");
            if (auto found = attributes.find("defaultUnits"); found != attributes.end()) {
                unit_class.default_units = found->second;
            }
            for (const XMLElement& element : definition.children) {
                if (element.local_name() != "unit") {
                    continue;
                }
                const Attributes unit_attributes = element_attributes(element, "attribute");
                unit_class.units.push_back({element_name(element), unit_attributes.contains("SIUnit"), unit_attributes.contains("unitSymbol")});
            }
            for (std::size_t i = 0; i < unit_class.units.size(); ++i) {
                for (std::string& form : derived_forms(unit_class.units[i], modifiers)) {
                    unit_class.derived_units[std::move(form)] = static_cast<int>(i);
                }
            }
            schema.m_unitClasses.push_back(std::move(unit_class));
        }
    }
    if (const XMLElement* definitions = root.child("valueClassDefinitions")) {
        for (const XMLElement& definition : definitions->children) {
            if (definition.local_name() == "valueClassDefinition") {
                const Attributes attributes = element_attributes(definition, "attribute");
                const auto found = attributes.find("allowedCharacter");
                schema.m_valueClasses[element_name(definition)] = found == attributes.end() ? std::string() : found->second;
            }
        }
    }

    // The tag tree, depth first in schema order; every form of a path is a lookup key as in HedTagSection.
    const XMLElement* tree = root.child("schema");
    if (tree == nullptr) {
        return fail(ErrorCode::Format, "{} has no schema section", source);
    }
    std::vector<Attributes> own;
    std::function<void(const XMLElement&, std::string, int)> add_nodes = [&](const XMLElement& parent, std::string prefix, int parent_index) {
        for (const XMLElement& node : parent.children) {
            if (node.local_name() != "node") {
                continue;
            }
            const std::string term = element_name(node);
            HEDTagEntry entry;
            entry.name = prefix.empty() ? term : prefix + "/" + term;
            entry.long_name = term == "#" ? prefix : entry.name;
            entry.short_name = term == "#" && parent_index >= 0 ? schema.m_tags[static_cast<std::size_t>(parent_index)].short_name : term;
            entry.parent = parent_index;
            const int index = static_cast<int>(schema.m_tags.size());
            std::string forms = to_lower(entry.name);
            if (term == "#" || !schema.m_tagForms.contains(to_lower(term))) {
                while (!forms.empty() && forms != "#") {
                    schema.m_tagForms.emplace(forms, index);
                    const std::size_t slash = forms.find('/');
                    if (slash == std::string::npos) {
                        break;
                    }
                    forms = forms.substr(slash + 1);
                }
            }
            if (term == "#" && parent_index >= 0) {
                schema.m_tags[static_cast<std::size_t>(parent_index)].value_node = index;
            }
            schema.m_tags.push_back(std::move(entry));
            own.push_back(element_attributes(node, "attribute"));
            add_nodes(node, schema.m_tags[static_cast<std::size_t>(index)].name, index);
        }
    };
    add_nodes(*tree, std::string(), -1);

    // Inherited attributes: up the tree until a tag that takes a value, as _check_inherited_attribute.
    for (std::size_t i = 0; i < schema.m_tags.size(); ++i) {
        HEDTagEntry& entry = schema.m_tags[i];
        entry.attributes = own[i];
        for (const std::string& attribute : inheritable) {
            std::string joined;
            bool found = false;
            for (int at = static_cast<int>(i); at >= 0; at = schema.m_tags[static_cast<std::size_t>(at)].parent) {
                const HEDTagEntry& ancestor = schema.m_tags[static_cast<std::size_t>(at)];
                if (ancestor.value_node >= 0) {
                    break;
                }
                if (auto value = own[static_cast<std::size_t>(at)].find(attribute); value != own[static_cast<std::size_t>(at)].end()) {
                    joined += found && !value->second.empty() ? "," + value->second : value->second;
                    found = true;
                }
            }
            if (found) {
                entry.attributes[attribute] = joined;
            }
        }
        if (entry.name.ends_with("/#")) {
            const auto classes = [&entry](std::string_view key) {
                auto value = entry.attributes.find(key);
                return value == entry.attributes.end() ? StringList() : split(value->second, ',', true);
            };
            for (const std::string& name : classes("unitClass")) {
                const auto unit_class = std::ranges::find(schema.m_unitClasses, name, &HEDUnitClass::name);
                if (unit_class != schema.m_unitClasses.end()) {
                    entry.unit_classes.push_back(static_cast<int>(unit_class - schema.m_unitClasses.begin()));
                }
            }
            for (const std::string& name : classes("valueClass")) {
                if (schema.m_valueClasses.contains(name)) {
                    entry.value_classes.push_back(name);
                }
            }
        }
    }
    return schema;
}

//=============================================================================================================

int HEDSchema::find_tag(std::string_view form) const
{
    const auto found = m_tagForms.find(to_lower(form));
    return found == m_tagForms.end() ? -1 : found->second;
}

//=============================================================================================================

std::vector<std::string> HEDSchema::allowed_character_sets(std::string_view value_class) const
{
    std::vector<std::string> defaults = default_character_sets(value_class);
    const auto declared = m_valueClasses.find(value_class);
    if (declared != m_valueClasses.end() && !declared->second.empty() && (version_at_least(m_version, "8.5.0") || defaults.empty())) {
        return split(declared->second, ',', true);
    }
    return defaults;
}

//=============================================================================================================

std::vector<std::string> HEDSchema::tags_with_attribute(std::string_view attribute) const
{
    std::vector<std::string> names;
    for (const HEDTagEntry& entry : m_tags) {
        if (entry.has_attribute(attribute)) {
            names.push_back(entry.long_name);
        }
    }
    return names;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<std::shared_ptr<const HEDSchema>> mne::load_hed_schema(std::string_view version)
{
    static std::mutex mutex;
    static std::map<std::string, std::shared_ptr<const HEDSchema>, std::less<>> loaded;
    if (version != "8.3.0") {
        return fail(ErrorCode::Unsupported, "HED schema {} is not bundled with MNE-CPP; the bundled version is 8.3.0", version);
    }
    const std::lock_guard<std::mutex> lock(mutex);
    if (auto found = loaded.find(version); found != loaded.end()) {
        return found->second;
    }
    Expected<HEDSchema> schema = HEDSchema::read(resource_path(std::format("hed/HED{}.xml", version)));
    if (!schema) {
        return std::unexpected(schema.error());
    }
    auto shared = std::make_shared<const HEDSchema>(std::move(*schema));
    loaded.emplace(std::string(version), shared);
    return shared;
}
