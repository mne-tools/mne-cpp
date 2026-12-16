//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hed_schema.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    HEDSchema: the vocabulary of Hierarchical Event Descriptors (HED) read from a HED XML schema.
 *
 * A HED schema is a tree of tags (Event/Sensory-event, Property/.../Frequency/#, ...) with attributes, unit
 * classes with their units, unit modifiers and value classes. HEDSchema reads the XML form of a standard
 * schema the way hedtools does (hed.load_schema_version), so HEDString finds and validates tags exactly as
 * mne.HEDAnnotations does. MNE-CPP bundles the standard schema 8.3.0 (resources/hed, CC BY 4.0), the default
 * of mne.HEDAnnotations.
 */

#ifndef CORE_HED_SCHEMA_H
#define CORE_HED_SCHEMA_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include <mne/base/error.h>
#include <mne/base/xml.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief One node of a HED schema: a tag, or the value node "#" of a tag that takes a value.
 *
 * @since 3.0.0
 */
struct CORESHARED_EXPORT HEDTagEntry
{
    std::string name;       /**< Path from the root as in the schema; a value node ends in "/#". */
    std::string long_name;  /**< The path without a trailing "/#". */
    std::string short_name; /**< The last term of long_name. */
    int parent = -1;        /**< Index of the parent node, -1 for a root tag. */
    int value_node = -1;    /**< Index of the child "#" if the tag takes a value, else -1. */
    /** The node's attributes with those it inherits, as hedtools' inherited_attributes; flags have empty values. */
    std::map<std::string, std::string, std::less<>> attributes;
    std::vector<int> unit_classes;          /**< Unit classes of a value node, as listed in its unitClass. */
    std::vector<std::string> value_classes; /**< Value classes of a value node, as listed in its valueClass. */

    /**
     * @param[in] attribute   Attribute name, e.g. "extensionAllowed".
     *
     * @return Whether the node has the attribute, itself or by inheritance.
     */
    bool has_attribute(std::string_view attribute) const;
};

//=============================================================================================================
/**
 * @brief A unit of a HED unit class.
 *
 * @since 3.0.0
 */
struct CORESHARED_EXPORT HEDUnit
{
    std::string name;         /**< The unit as written in the schema, e.g. "Hz" or "hertz". */
    bool si_unit = false;     /**< Whether it takes SI unit modifiers. */
    bool unit_symbol = false; /**< Whether it is a symbol (no plural, symbol modifiers). */
};

//=============================================================================================================
/**
 * @brief A unit class of a HED schema with its units and every form a value may use.
 *
 * @since 3.0.0
 */
struct CORESHARED_EXPORT HEDUnitClass
{
    std::string name;           /**< E.g. "frequencyUnits". */
    std::string default_units;  /**< The default unit, empty if none. */
    std::vector<HEDUnit> units; /**< The units in schema order. */
    /** Every accepted form (plural, with modifier, compound) and the index of its unit in units. */
    std::map<std::string, int, std::less<>> derived_units;
};

//=============================================================================================================
/**
 * @brief The vocabulary of a standard HED schema, read from its XML form.
 *
 * Tags are found by any form (short, long or in between) without regard to case, as hedtools finds them.
 * Only standard schemas of version 8.3.0 and later are read: older schemas follow other character rules and
 * library schemas need a partner, which mne.HEDAnnotations never uses.
 *
 * @since 3.0.0
 */
class CORESHARED_EXPORT HEDSchema
{
public:
    //=========================================================================================================
    /**
     * Reads a standard HED schema in XML form.
     *
     * @param[in] path   The schema, e.g. HED8.3.0.xml.
     *
     * @return The schema, or an Io, Format or Unsupported error.
     */
    static Expected<HEDSchema> read(const std::filesystem::path& path);

    //=========================================================================================================
    /**
     * Parses a standard HED schema in XML form.
     *
     * @param[in] xml   The XML document.
     *
     * @return The schema, or a Format or Unsupported error.
     */
    static Expected<HEDSchema> parse(std::string_view xml);

    /** @return The version of the schema, e.g. "8.3.0". */
    const std::string& version() const noexcept
    {
        return m_version;
    }

    /** @return Every tag and value node in schema order. */
    const std::vector<HEDTagEntry>& tags() const noexcept
    {
        return m_tags;
    }

    /** @return The unit classes in schema order. */
    const std::vector<HEDUnitClass>& unit_classes() const noexcept
    {
        return m_unitClasses;
    }

    //=========================================================================================================
    /**
     * @param[in] form   A tag in any form without extension, e.g. "Sensory-event", "event/sensory-event" or
     *                   "Frequency/#".
     *
     * @return The index of the tag in tags(), -1 if the schema has no tag of that form.
     */
    int find_tag(std::string_view form) const;

    //=========================================================================================================
    /**
     * @param[in] value_class   A value class, e.g. "nameClass".
     *
     * @return The names of the character sets a value of that class may use, as hedtools resolves them
     *         (hed/validator/data/character_sets.json): for schemas before 8.5.0 the defaults of the five
     *         standard value classes, otherwise the allowedCharacter names the class declares.
     */
    std::vector<std::string> allowed_character_sets(std::string_view value_class) const;

    //=========================================================================================================
    /**
     * @param[in] attribute   Attribute name, e.g. "unique".
     *
     * @return The long names of the tags that have the attribute themselves.
     */
    std::vector<std::string> tags_with_attribute(std::string_view attribute) const;

private:
    //=========================================================================================================
    /**
     * @param[in] root     The root element of the schema.
     * @param[in] source   What the schema was read from, for error messages.
     *
     * @return The schema, or a Format or Unsupported error.
     */
    static Expected<HEDSchema> from_xml(const XMLElement& root, std::string_view source);

    std::string m_version;                                          /**< Schema version. */
    std::vector<HEDTagEntry> m_tags;                                /**< Tags and value nodes. */
    std::map<std::string, int, std::less<>> m_tagForms;             /**< Every lower-case form to its tag. */
    std::vector<HEDUnitClass> m_unitClasses;                        /**< Unit classes. */
    std::map<std::string, std::string, std::less<>> m_valueClasses; /**< Value class to its allowedCharacter. */
};

//=============================================================================================================
/**
 * Loads a HED schema bundled with MNE-CPP, like hed.load_schema_version. The schema is read once and shared.
 *
 * @param[in] version   The schema version; MNE-CPP bundles "8.3.0", the default of mne.HEDAnnotations.
 *
 * @return The schema, or an Unsupported error for a version MNE-CPP does not bundle.
 *
 * @since 3.0.0
 */
CORESHARED_EXPORT Expected<std::shared_ptr<const HEDSchema>> load_hed_schema(std::string_view version = "8.3.0");

} // namespace mne

#endif // CORE_HED_SCHEMA_H
