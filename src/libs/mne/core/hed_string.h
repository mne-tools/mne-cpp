//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hed_string.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    HEDString: a HED annotation string split into tags and groups, validated and sorted as hedtools does.
 *
 * A HED string is a comma-separated list of tags and parenthesized groups, e.g.
 * "Sensory-event, (Tone, Frequency/550 Hz)". HEDString splits it like hed.HedString, finds each tag in a
 * HEDSchema, validates it with the rules hed.HedString.validate applies for mne.HEDAnnotations (no placeholders,
 * no definitions, errors only) and sorts it like hed.HedString.sort.
 */

#ifndef CORE_HED_STRING_H
#define CORE_HED_STRING_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include "hed_schema.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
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
 * @brief One problem a HED string has, with the code and message hedtools reports.
 *
 * @since 3.0.0
 */
struct CORESHARED_EXPORT HEDIssue
{
    std::string code;    /**< The HED error code, e.g. "TAG_INVALID". */
    std::string message; /**< What is wrong, worded as hedtools words it. */

    /** @return Whether both issues hold the same values. */
    bool operator==(const HEDIssue&) const = default;
};

//=============================================================================================================
/**
 * @param[in] issues   Issues of a HED string.
 *
 * @return The issues one per line as "CODE: message", like hed.get_printable_issue_string.
 *
 * @since 3.0.0
 */
CORESHARED_EXPORT std::string printable_hed_issues(const std::vector<HEDIssue>& issues);

//=============================================================================================================
/**
 * @brief A HED string split into tags and groups against a schema, the counterpart of hed.HedString.
 *
 * Validation covers what mne.HEDAnnotations asks hedtools for: characters, delimiters and parentheses, the tags
 * and their extensions, values with their value and unit classes, placeholders (never allowed), the group rules
 * of the reserved tags (Definition, Delay, Duration, Event-context, Inset, Offset, Onset), unique tags and
 * repeated tags or groups. Definitions are never allowed and no definitions are known, so every Def and Def-expand
 * is reported as unmatched, as hedtools does without definition dictionaries; warnings are not reported.
 *
 * @since 3.0.0
 */
class CORESHARED_EXPORT HEDString
{
public:
    //=========================================================================================================
    /**
     * Splits a HED string into tags and groups and finds its tags in the schema; strings with unbalanced
     * parentheses have no tags.
     *
     * @param[in] text     The HED string in UTF-8.
     * @param[in] schema   The schema; must not be null.
     */
    HEDString(std::string_view text, std::shared_ptr<const HEDSchema> schema);

    /** @return The string as given. */
    const std::string& original() const noexcept
    {
        return m_original;
    }

    /** @return The schema the tags were found in. */
    const std::shared_ptr<const HEDSchema>& schema() const noexcept
    {
        return m_schema;
    }

    //=========================================================================================================
    /**
     * Validates the string as hed.HedString.validate(allow_placeholders=False) with warnings left out.
     *
     * @return The errors in the order hedtools reports them; none if the string is valid.
     */
    std::vector<HEDIssue> validate() const;

    //=========================================================================================================
    /** Sorts the tags of every group by their short form and puts them before the groups, like hed.HedString.sort. */
    void sort();

    //=========================================================================================================
    /** @return The string with every tag in its short form, like hed.HedString.get_as_short. */
    std::string short_form() const;

    //=========================================================================================================
    /** @return The string with every tag in its long form, like hed.HedString.get_as_long. */
    std::string long_form() const;

    //=========================================================================================================
    /**
     * @param[in] other   Another HED string.
     *
     * @return Whether both have the same tags and groups in the same order, tags compared by their short form or
     *         without regard to case, like hed.HedString.__eq__.
     */
    bool operator==(const HEDString& other) const;

private:
    /** A tag or a group of the string. */
    struct Node
    {
        bool group = false;         /**< Whether the node is a group; tags have no children. */
        std::size_t begin = 0;      /**< First code point of the tag or group in the string. */
        std::size_t end = 0;        /**< Past the last code point of the tag or group. */
        std::size_t prefix = 0;     /**< Length of the tag's namespace prefix, e.g. 3 for "sc:". */
        int entry = -1;             /**< Index of the tag's schema node, -1 if it has none. */
        std::size_t extension = 0;  /**< Length of the tag's extension with its leading slash. */
        std::vector<Node> children; /**< Tags and groups of a group. */
    };
    friend struct HEDStringAccess;

    std::string m_original;                    /**< The string as given (UTF-8). */
    std::u32string m_text;                     /**< The string as code points, which the spans index. */
    bool m_utf8 = true;                        /**< Whether the string was valid UTF-8. */
    std::shared_ptr<const HEDSchema> m_schema; /**< The schema. */
    Node m_root;                               /**< The tags and groups at the top level. */
};

} // namespace mne

#endif // CORE_HED_STRING_H
