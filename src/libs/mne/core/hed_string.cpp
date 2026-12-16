//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hed_string.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Splits, validates and sorts HED strings as hedtools 1.3 does (hed/models/hed_string.py and
 *           hed/validator), for mne.HEDAnnotations: no placeholders, no definitions, errors only.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hed_string.h"

#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <utility>

//=============================================================================================================
// DEFINE LOCAL FUNCTIONS
//=============================================================================================================

namespace
{

using Text = std::u32string;
using TextView = std::u32string_view;

/** The code points of a UTF-8 string; invalid bytes become U+FFFD. */
Text decode(std::string_view utf8)
{
    Text text;
    std::size_t i = 0;
    while (i < utf8.size()) {
        const auto byte = static_cast<unsigned char>(utf8[i]);
        std::size_t length = 1;
        char32_t code = 0xFFFD;
        if (byte < 0x80) {
            code = byte;
        } else if ((byte & 0xE0) == 0xC0) {
            length = 2;
            code = byte & 0x1F;
        } else if ((byte & 0xF0) == 0xE0) {
            length = 3;
            code = byte & 0x0F;
        } else if ((byte & 0xF8) == 0xF0) {
            length = 4;
            code = byte & 0x07;
        } else {
            text.push_back(0xFFFD);
            ++i;
            continue;
        }
        if (i + length > utf8.size()) {
            text.push_back(0xFFFD);
            ++i;
            continue;
        }
        bool valid = true;
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(utf8[i + k]);
            valid = valid && (next & 0xC0) == 0x80;
            code = (code << 6) | (next & 0x3F);
        }
        text.push_back(valid ? code : char32_t(0xFFFD));
        i += valid ? length : 1;
    }
    return text;
}

/** The UTF-8 form of code points. */
std::string encode(TextView text)
{
    std::string utf8;
    utf8.reserve(text.size());
    for (const char32_t code : text) {
        if (code < 0x80) {
            utf8.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
            utf8.push_back(static_cast<char>(0xC0 | (code >> 6)));
            utf8.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code < 0x10000) {
            utf8.push_back(static_cast<char>(0xE0 | (code >> 12)));
            utf8.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            utf8.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            utf8.push_back(static_cast<char>(0xF0 | (code >> 18)));
            utf8.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            utf8.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            utf8.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }
    return utf8;
}

Text widen(std::string_view ascii)
{
    return Text(ascii.begin(), ascii.end());
}

/** Whether Python's str.isspace holds for the code point. */
bool is_space(char32_t c)
{
    return c == 0x20 || (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x1F) || c == 0x85 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x2028 || c == 0x2029 || c == 0x202F || c == 0x205F || c == 0x3000;
}

/** Whether Python's str.isalpha holds for the code point (ASCII, Latin, Greek, Cyrillic, Hebrew, Arabic, CJK and Hangul letters). */
bool is_alpha(char32_t c)
{
    if ((c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z')) {
        return true;
    }
    return c == 0xAA || c == 0xB5 || c == 0xBA || (c >= 0xC0 && c <= 0x24F && c != 0xD7 && c != 0xF7) || (c >= 0x370 && c <= 0x3FF && c != 0x37E && c != 0x387) || (c >= 0x400 && c <= 0x481) || (c >= 0x48A && c <= 0x52F) || (c >= 0x5D0 && c <= 0x5EA) || (c >= 0x620 && c <= 0x64A) || (c >= 0x3041 && c <= 0x30FF && c != 0x30FB) || (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xAC00 && c <= 0xD7A3);
}

/** Python's str.casefold for ASCII, Latin-1, Greek and Cyrillic letters. */
Text casefold(TextView text)
{
    Text folded;
    folded.reserve(text.size());
    for (const char32_t c : text) {
        if ((c >= U'A' && c <= U'Z') || (c >= 0xC0 && c <= 0xDE && c != 0xD7) || (c >= 0x391 && c <= 0x3AB && c != 0x3A2) || (c >= 0x410 && c <= 0x42F)) {
            folded.push_back(c + 0x20);
        } else if (c >= 0x400 && c <= 0x40F) {
            folded.push_back(c + 0x50);
        } else if (c == 0xDF) {
            folded += U"ss";
        } else {
            folded.push_back(c);
        }
    }
    return folded;
}

/** Python's text[start:start + length], empty where it starts past the end. */
TextView slice(TextView text, std::size_t start, std::size_t length)
{
    return start >= text.size() ? TextView() : text.substr(start, length);
}

/** Python's str.strip(). */
TextView strip(TextView text)
{
    while (!text.empty() && is_space(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_space(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

/** "U+XXXX" as hedtools names a code point. */
std::string code_point(char32_t c)
{
    return std::format("U+{:04X}", static_cast<unsigned>(c));
}

//=============================================================================================================
// Character sets of hed/validator/data/character_sets.json
//=============================================================================================================

/** Whether the code point belongs to the named set; a one-character name is the character itself. */
bool in_set(std::string_view name, char32_t c)
{
    const bool digit = c >= U'0' && c <= U'9';
    const bool letter = (c >= U'a' && c <= U'z') || (c >= U'A' && c <= U'Z');
    const bool text = !(c <= 0x1F || (c >= 0x7F && c <= 0x9F) || c == U',' || c == U'[' || c == U']' || c == U'{' || c == U'}');
    if (name == "alphanumeric") {
        return letter || digit;
    }
    if (name == "letters") {
        return letter;
    }
    if (name == "digits") {
        return digit;
    }
    if (name == "nonascii") {
        return c >= 0xA0;
    }
    if (name == "text") {
        return text;
    }
    if (name == "value-text") {
        return text && c != U'(' && c != U')' && c != U'#' && c != U'~';
    }
    static const std::map<std::string_view, char32_t> single = {
        {"hyphen", U'-'}, {"underscore", U'_'}, {"forward-slash", U'/'}, {"slash", U'/'}, {"colon", U':'}, {"period", U'.'}, {"plus", U'+'}, {"caret", U'^'}, {"blank", U' '}, {"number-sign", U'#'}, {"tab", U'\t'}, {"comma", U','}, {"dollar", U'$'}, {"percent-sign", U'%'}, {"asterisk", U'*'}, {"ampersand", U'&'}, {"at-sign", U'@'}, {"equals", U'='}, {"exclamation", U'!'}, {"question-mark", U'?'}, {"semicolon", U';'}, {"tilde", U'~'}, {"backslash", U'\\'}, {"vertical-bar", U'|'}, {"single-quote", U'\''}, {"double-quote", U'"'}, {"left-paren", U'('}, {"right-paren", U')'}, {"less-than", U'<'}, {"greater-than", U'>'}, {"newline", U'\n'}};
    if (auto found = single.find(name); found != single.end()) {
        return c == found->second;
    }
    if (name == "lowercase") {
        return c >= U'a' && c <= U'z';
    }
    if (name == "uppercase") {
        return c >= U'A' && c <= U'Z';
    }
    if (name == "printable") {
        return c >= 0x20 && c <= 0x7E;
    }
    if (name == "ascii") {
        return c <= 0x7F;
    }
    if (name == "numeric") {
        return digit || c == U'.' || c == U'-' || c == U'+' || c == U'^' || c == U'E' || c == U'e';
    }
    if (name == "name") {
        return letter || digit || c == U'_' || c == U'-' || c >= 0xA0;
    }
    return decode(name).size() == 1 && decode(name).front() == c;
}

/** The characters of @p text in none of the sets, with their indices. */
std::vector<std::pair<std::size_t, char32_t>> problem_characters(TextView text, const std::vector<std::string>& sets)
{
    std::vector<std::pair<std::size_t, char32_t>> problems;
    if (sets.empty()) {
        return problems;
    }
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (std::ranges::none_of(sets, [&](const std::string& set) { return in_set(set, text[i]); })) {
            problems.emplace_back(i, text[i]);
        }
    }
    return problems;
}

/** The sets as CharacterSets.describe lists them. */
std::string describe_sets(const std::vector<std::string>& sets)
{
    if (sets.size() == 1) {
        if (sets.front() == "text") {
            return "text (printable and/or nonascii excluding comma, square brackets, and curly braces)";
        }
        if (sets.front() == "value-text") {
            return "value-text (text excluding left and right parentheses, number sign, and tilde)";
        }
    }
    std::string described;
    for (const std::string& set : sets) {
        const bool literal = set.size() == 1 && !std::isalnum(static_cast<unsigned char>(set.front()));
        described += (described.empty() ? "" : ", ") + (literal ? "\"" + set + "\"" : set);
    }
    return described;
}

const std::vector<std::string> TAG_PATH_SETS = {"alphanumeric", "hyphen", "underscore", "forward-slash", "colon", "nonascii"};
const std::vector<std::string> EXTENSION_SETS = {"alphanumeric", "hyphen", "underscore", "forward-slash", "period", "plus", "caret", "blank", "number-sign", "colon", "nonascii"};
const std::vector<std::string> UNCLASSED_VALUE_SETS = {"value-text"};

const char* const NUMERIC_RULE = "an optionally signed decimal number, with optional scientific-notation exponent";
const char* const DATE_TIME_RULE = "the BIDS Datetime format, RFC 3339 with an optional offset: YYYY-MM-DDThh:mm:ss[.ffffff][Z|+hh:mm|-hh:mm], "
                                   "fraction 1 to 6 digits, hour 00-23, seconds 00-60; after the expression the date must exist in the "
                                   "Gregorian calendar (2026-02-31 and 2027-02-29 are invalid, 2028-02-29 is valid), which the regex alone does "
                                   "not check";

bool is_digit(char32_t c)
{
    return c >= U'0' && c <= U'9';
}

/** ^[+-]?([0-9]+(\.[0-9]*)?|\.[0-9]+)([eE][+-]?[0-9]+)?$ */
bool is_numeric_word(TextView value)
{
    std::size_t i = 0;
    const auto digits = [&]() {
        const std::size_t start = i;
        while (i < value.size() && is_digit(value[i])) {
            ++i;
        }
        return i - start;
    };
    if (i < value.size() && (value[i] == U'+' || value[i] == U'-')) {
        ++i;
    }
    if (digits() > 0) {
        if (i < value.size() && value[i] == U'.') {
            ++i;
            digits();
        }
    } else if (i < value.size() && value[i] == U'.') {
        ++i;
        if (digits() == 0) {
            return false;
        }
    } else {
        return false;
    }
    if (i < value.size() && (value[i] == U'e' || value[i] == U'E')) {
        ++i;
        if (i < value.size() && (value[i] == U'+' || value[i] == U'-')) {
            ++i;
        }
        if (digits() == 0) {
            return false;
        }
    }
    return i == value.size();
}

/** The dateTimeClass expression of character_sets.json. */
bool is_date_time_word(TextView value)
{
    const auto number = [&value](std::size_t at, std::size_t count) -> int {
        if (at + count > value.size()) {
            return -1;
        }
        int result = 0;
        for (std::size_t k = at; k < at + count; ++k) {
            if (!is_digit(value[k])) {
                return -1;
            }
            result = result * 10 + static_cast<int>(value[k] - U'0');
        }
        return result;
    };
    const auto is = [&value](std::size_t at, char32_t c) {
        return at < value.size() && value[at] == c;
    };
    const int month = number(5, 2);
    const int day = number(8, 2);
    const int hour = number(11, 2);
    const int minute = number(14, 2);
    const int second = number(17, 2);
    if (number(0, 4) < 0 || !is(4, U'-') || month < 1 || month > 12 || !is(7, U'-') || day < 1 || day > 31 || !is(10, U'T') || hour < 0 || hour > 23 || !is(13, U':') || minute < 0 || minute > 59 || !is(16, U':') || second < 0 || second > 60) {
        return false;
    }
    std::size_t i = 19;
    if (is(i, U'.')) {
        std::size_t fraction = 0;
        ++i;
        while (i < value.size() && is_digit(value[i])) {
            ++i;
            ++fraction;
        }
        if (fraction < 1 || fraction > 6) {
            return false;
        }
    }
    if (is(i, U'Z')) {
        ++i;
    } else if (is(i, U'+') || is(i, U'-')) {
        const int offset_hour = number(i + 1, 2);
        const int offset_minute = number(i + 4, 2);
        if (offset_hour < 0 || offset_hour > 23 || !is(i + 3, U':') || offset_minute < 0 || offset_minute > 59) {
            return false;
        }
        i += 6;
    }
    return i == value.size();
}

/** Whether the date of a date-time word exists, as datetime.date accepts it. */
bool date_exists(TextView value)
{
    const auto number = [&value](std::size_t at, std::size_t count) {
        int result = 0;
        for (std::size_t k = at; k < at + count; ++k) {
            result = result * 10 + static_cast<int>(value[k] - U'0');
        }
        return result;
    };
    const int year = number(0, 4);
    const int month = number(5, 2);
    const int day = number(8, 2);
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    static constexpr std::array<int, 12> days = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const int last = days[static_cast<std::size_t>(month - 1)] + (month == 2 && leap ? 1 : 0);
    return year >= 1 && day <= last;
}

//=============================================================================================================
// The structural reserved tags of hed/validator/data/reserved_tags.json
//=============================================================================================================

struct ReservedRow
{
    std::string_view name;
    bool require_value;
    int min_groups;
    int max_groups; // -1: no limit
    bool requires_def;
    std::vector<std::string_view> other_allowed;
    std::vector<std::string_view> secondary_with;
    std::string_view error_code;
};

const std::vector<ReservedRow>& reserved_rows()
{
    static const std::vector<ReservedRow> rows = {
        {"Definition", true, 0, 1, false, {}, {}, "DEFINITION_INVALID"},
        {"Delay", true, 1, 1, false, {"Duration", "Onset", "Offset", "Inset"}, {"Duration", "Onset", "Offset", "Inset"}, "TEMPORAL_TAG_ERROR"},
        {"Duration", true, 1, 1, false, {"Delay"}, {}, "TEMPORAL_TAG_ERROR"},
        {"Event-context", false, 0, -1, false, {}, {}, "TAG_GROUP_ERROR"},
        {"Inset", false, 0, 1, true, {"Delay"}, {}, "TEMPORAL_TAG_ERROR"},
        {"Offset", false, 0, 0, true, {"Delay"}, {}, "TEMPORAL_TAG_ERROR"},
        {"Onset", false, 0, 1, true, {"Delay"}, {}, "TEMPORAL_TAG_ERROR"},
    };
    return rows;
}

const ReservedRow* reserved_row(std::string_view short_base_tag)
{
    const auto& rows = reserved_rows();
    const auto found = std::ranges::find(rows, short_base_tag, &ReservedRow::name);
    return found == rows.end() ? nullptr : &*found;
}

bool contains(const std::vector<std::string_view>& names, std::string_view name)
{
    return std::ranges::find(names, name) != names.end();
}

} // namespace

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The validator: hed/validator/hed_validator.py and its helpers applied to a parsed HEDString.
 */
struct HEDStringAccess
{
    using Node = HEDString::Node;

    const HEDString& string;
    const HEDSchema& schema;

    //=========================================================================================================
    // Parsing: HedString.split_hed_string and split_into_groups
    //=========================================================================================================

    static std::vector<std::pair<bool, std::pair<std::size_t, std::size_t>>> split(TextView text)
    {
        // Python's None is npos here
        constexpr std::size_t none = TextView::npos;
        std::vector<std::pair<bool, std::pair<std::size_t, std::size_t>>> positions;
        std::size_t spacing = 0;
        bool found_symbol = true;
        std::size_t tag_start = none;
        std::size_t last_end = 0;
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char32_t c = text[i];
            if (c == U' ') {
                ++spacing;
                continue;
            }
            if (c == U',' || c == U'(' || c == U')') {
                if (found_symbol) {
                    if (last_end != i) {
                        positions.push_back({false, {last_end, i}});
                    }
                    last_end = i;
                } else {
                    found_symbol = true;
                    last_end = i - spacing;
                    positions.push_back({true, {tag_start, last_end}});
                    spacing = 0;
                    tag_start = none;
                }
                continue;
            }
            if (found_symbol && last_end != none) {
                if (last_end != i) {
                    positions.push_back({false, {last_end, i}});
                }
                last_end = none;
            }
            found_symbol = false;
            spacing = 0;
            if (tag_start == none) {
                tag_start = i;
            }
        }
        if (last_end != none && text.size() != last_end) {
            positions.push_back({false, {last_end, text.size()}});
        }
        if (tag_start != none) {
            positions.push_back({true, {tag_start, text.size() - spacing}});
            if (spacing > 0) {
                positions.push_back({false, {text.size() - spacing, text.size()}});
            }
        }
        return positions;
    }

    static std::vector<Node> split_into_groups(TextView text, bool& balanced)
    {
        std::vector<Node> stack(1);
        balanced = true;
        for (const auto& [is_tag, span] : split(text)) {
            if (is_tag) {
                Node tag;
                tag.begin = span.first;
                tag.end = span.second;
                stack.back().children.push_back(std::move(tag));
                continue;
            }
            const TextView portion = text.substr(span.first, span.second - span.first);
            std::size_t delimiter = 0;
            for (std::size_t i = 0; i < portion.size(); ++i) {
                if (!is_space(portion[i])) {
                    delimiter = i;
                    break;
                }
            }
            if (portion[delimiter] == U'(') {
                Node group;
                group.group = true;
                group.begin = span.first + delimiter;
                stack.push_back(std::move(group));
            } else if (portion[delimiter] == U')') {
                if (stack.size() < 2) {
                    balanced = false;
                    return {};
                }
                Node group = std::move(stack.back());
                stack.pop_back();
                group.end = span.first + delimiter + 1;
                stack.back().children.push_back(std::move(group));
            }
        }
        if (stack.size() != 1) {
            balanced = false;
            return {};
        }
        return std::move(stack.front().children);
    }

    //=========================================================================================================
    // Tag properties: hed/models/hed_tag.py
    //=========================================================================================================

    TextView org_tag(const Node& tag) const
    {
        return TextView(string.m_text).substr(tag.begin, tag.end - tag.begin);
    }

    const HEDTagEntry* entry(const Node& tag) const
    {
        return tag.entry < 0 ? nullptr : &schema.tags()[static_cast<std::size_t>(tag.entry)];
    }

    TextView namespace_prefix(const Node& tag) const
    {
        return org_tag(tag).substr(0, tag.prefix);
    }

    TextView extension_value(const Node& tag) const
    {
        const TextView org = org_tag(tag);
        return org.substr(org.size() - tag.extension);
    }

    /** The extension without its leading slash. */
    TextView extension(const Node& tag) const
    {
        const TextView value = extension_value(tag);
        return value.empty() ? value : value.substr(1);
    }

    TextView org_base_tag(const Node& tag) const
    {
        const TextView org = org_tag(tag);
        return entry(tag) == nullptr ? org : org.substr(0, org.size() - tag.extension);
    }

    Text short_tag(const Node& tag) const
    {
        const HEDTagEntry* found = entry(tag);
        return found == nullptr ? Text(org_tag(tag)) : Text(namespace_prefix(tag)) + widen(found->short_name) + Text(extension_value(tag));
    }

    Text long_tag(const Node& tag) const
    {
        const HEDTagEntry* found = entry(tag);
        return found == nullptr ? Text(org_tag(tag)) : Text(namespace_prefix(tag)) + widen(found->long_name) + Text(extension_value(tag));
    }

    Text short_base_tag(const Node& tag) const
    {
        const HEDTagEntry* found = entry(tag);
        return found == nullptr ? Text(org_tag(tag)) : widen(found->short_name);
    }

    bool short_base_is(const Node& tag, std::string_view name) const
    {
        return short_base_tag(tag) == widen(name);
    }

    std::string short_base_utf8(const Node& tag) const
    {
        return encode(short_base_tag(tag));
    }

    bool has_attribute(const Node& tag, std::string_view attribute) const
    {
        const HEDTagEntry* found = entry(tag);
        return found != nullptr && found->has_attribute(attribute);
    }

    bool takes_value(const Node& tag) const
    {
        return has_attribute(tag, "takesValue");
    }

    bool is_basic(const Node& tag) const
    {
        return entry(tag) != nullptr && extension(tag).empty();
    }

    bool base_tag_has_attribute(const Node& tag, std::string_view attribute) const
    {
        const HEDTagEntry* found = entry(tag);
        if (found == nullptr) {
            return false;
        }
        if (found->has_attribute("takesValue") && found->parent >= 0) {
            found = &schema.tags()[static_cast<std::size_t>(found->parent)];
        }
        return found->has_attribute(attribute);
    }

    Text normalized(const Node& tag) const
    {
        const HEDTagEntry* found = entry(tag);
        return found == nullptr ? casefold(org_tag(tag)) : Text(namespace_prefix(tag)) + casefold(widen(found->short_name)) + casefold(extension_value(tag));
    }

    /** HedTag.__eq__ and HedGroup.__eq__ within the string. */
    bool equal(const Node& a, const Node& b) const
    {
        if (a.group != b.group) {
            return false;
        }
        if (!a.group) {
            return short_tag(a) == short_tag(b) || casefold(org_tag(a)) == casefold(org_tag(b));
        }
        return std::ranges::equal(a.children, b.children, [this](const Node& x, const Node& y) { return equal(x, y); });
    }

    /** str(): short tags joined by commas, groups in parentheses. */
    Text form(const Node& node, bool is_root, bool long_form = false) const
    {
        if (!node.group && !is_root) {
            return long_form ? long_tag(node) : short_tag(node);
        }
        Text joined;
        for (std::size_t i = 0; i < node.children.size(); ++i) {
            joined += (i == 0 ? U"" : U",") + form(node.children[i], false, long_form);
        }
        return node.group ? U"(" + joined + U")" : joined;
    }

    std::string str(const Node& node) const
    {
        return encode(form(node, &node == &string.m_root));
    }

    //=========================================================================================================
    // Tree walks: get_all_tags, get_all_groups, tags, groups
    //=========================================================================================================

    static void all_tags(const Node& node, std::vector<const Node*>& tags)
    {
        for (const Node& child : node.children) {
            if (child.group) {
                all_tags(child, tags);
            } else {
                tags.push_back(&child);
            }
        }
    }

    static void all_groups(const Node& node, std::vector<const Node*>& groups)
    {
        groups.push_back(&node);
        for (const Node& child : node.children) {
            if (child.group) {
                all_groups(child, groups);
            }
        }
    }

    static std::vector<const Node*> direct(const Node& node, bool groups)
    {
        std::vector<const Node*> found;
        for (const Node& child : node.children) {
            if (child.group == groups) {
                found.push_back(&child);
            }
        }
        return found;
    }

    //=========================================================================================================
    // Issues
    //=========================================================================================================

    std::string org(const Node& tag) const
    {
        return encode(org_tag(tag));
    }

    static void add(std::vector<HEDIssue>& issues, std::string_view code, std::string message)
    {
        issues.push_back({std::string(code), std::move(message)});
    }

    std::string invalid_character(char32_t c, std::size_t index, TextView source, std::string_view allows) const
    {
        return std::format("Invalid character \"{}\" ({}) at index {} of \"{}\": {}", encode(Text(1, c)), code_point(c), index, encode(source), allows);
    }

    //=========================================================================================================
    // Finding tags: HedSchema.find_tag_entry
    //=========================================================================================================

    /** Finds the schema node of a tag and the length of its extension; reports why a tag is not found. */
    static void resolve(Node& tag, TextView text, const HEDSchema& schema, std::vector<HEDIssue>* issues)
    {
        const TextView org = text.substr(tag.begin, tag.end - tag.begin);
        tag.entry = -1;
        tag.extension = 0;
        tag.prefix = 0;
        const std::size_t colon = org.find(U':');
        const std::size_t slash = org.find(U'/');
        if (colon != TextView::npos && (slash == TextView::npos || colon < slash)) {
            tag.prefix = colon + 1;
            if (issues != nullptr) {
                add(*issues, "TAG_NAMESPACE_PREFIX_INVALID",
                    std::format("Tag '{} has unknown namespace '{}'. Valid prefixes: ['']", encode(org), encode(org.substr(0, tag.prefix))));
            }
            return;
        }
        const std::string working = encode(casefold(org));
        if (const int direct = schema.find_tag(working); direct >= 0) {
            tag.entry = direct;
            tag.extension = working.ends_with("/#") ? 2 : 0;
            return;
        }
        // Left to right, term by term, as _find_tag_subfunction.
        const Text folded = casefold(org);
        std::size_t slash_index = 0;
        std::size_t from = 0;
        int current = -1;
        while (true) {
            std::size_t next = folded.find(U'/', from);
            if (next == Text::npos) {
                next = folded.size();
            }
            const int parent = schema.find_tag(encode(folded.substr(0, next)));
            if (parent < 0) {
                if (current < 0) {
                    if (issues != nullptr) {
                        add(*issues, "TAG_INVALID", std::format("'{}' in {} is not a valid base HED tag.", encode(org.substr(0, next)), encode(org)));
                    }
                    return;
                }
                if (schema.tags()[static_cast<std::size_t>(current)].value_node < 0) {
                    std::size_t start = slash_index + 1;
                    for (const std::string& name : mne::split(encode(folded.substr(slash_index + 1)), '/')) {
                        const std::size_t length = decode(name).size();
                        if (const int existing = schema.find_tag(name); existing >= 0) {
                            if (issues != nullptr) {
                                add(*issues, "TAG_EXTENSION_INVALID",
                                    std::format("In '{}', '{}' appears as '{}' and cannot be used as an extension.", encode(org), encode(slice(org, start, length)),
                                                schema.tags()[static_cast<std::size_t>(existing)].name));
                            }
                            return;
                        }
                        start += length + 1;
                    }
                }
                break;
            }
            current = parent;
            slash_index = next;
            from = next + 1;
            if (next == folded.size()) {
                break;
            }
        }
        tag.entry = current;
        tag.extension = slash_index < org.size() ? org.size() - slash_index : 0;
        const int value_node = schema.tags()[static_cast<std::size_t>(current)].value_node;
        if (tag.extension > 0 && value_node >= 0) {
            tag.entry = value_node;
        }
    }

    //=========================================================================================================
    // Basic checks: run_basic_checks
    //=========================================================================================================

    void check_characters(std::vector<HEDIssue>& issues) const
    {
        const Text& text = string.m_text;
        if (!string.m_utf8) {
            add(issues, "CHARACTER_INVALID", std::format("\"{}\" is not valid UTF-8", string.m_original));
        }
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char32_t c = text[i];
            if (c == U'~') {
                add(issues, "CHARACTER_INVALID", std::format("Tildes not supported. Replace (a ~ b ~ c) with (a, (b, c)). '~' at index {}'", i));
            } else if (c == U'[' || c == U']' || c == U'"' || c <= 31 || (c >= 127 && c <= 159)) {
                add(issues, "CHARACTER_INVALID", invalid_character(c, i, text, "no HED string may contain [ ] ~ \" or a control character (codes 0-31, 127-159)"));
            } else if (c == U'{' || c == U'}') {
                add(issues, "CHARACTER_INVALID", invalid_character(c, i, text, "curly braces may appear only in a sidecar column reference"));
            }
        }
    }

    void check_delimiters(std::vector<HEDIssue>& issues) const
    {
        const Text& text = string.m_text;
        const auto opening = std::ranges::count(text, U'(');
        const auto closing = std::ranges::count(text, U')');
        if (opening != closing) {
            add(issues, "PARENTHESES_MISMATCH",
                std::format("Number of opening and closing parentheses are unequal. {} opening parentheses. {} closing parentheses", opening, closing));
        }
        const auto empty_tag = [&](std::size_t index) {
            add(issues, "TAG_EMPTY", std::format("HED tags cannot be empty. Extra delimiter found: '{}' at index {}'", encode(Text(1, text[index])), index));
        };
        char32_t last = 0;
        std::size_t last_index = 0;
        Text current;
        for (std::size_t i = 0; i < text.size(); ++i) {
            const char32_t c = text[i];
            current.push_back(c);
            if (is_space(c)) {
                continue;
            }
            if (c == U',') {
                if (strip(current) == U",") {
                    empty_tag(i);
                    current.clear();
                    continue;
                }
                current.clear();
            } else if (c == U'(') {
                if (strip(current) == U"(") {
                    current.clear();
                } else {
                    add(issues, "COMMA_MISSING", std::format("Comma missing after - '{}'", encode(current)));
                }
            } else if (last == U',' && c == U')') {
                empty_tag(i);
            } else if (last == U')' && c != U',' && c != U')') {
                add(issues, "COMMA_MISSING", std::format("Comma missing after - '{}'", encode(TextView(current).substr(0, current.size() - 1))));
                break;
            }
            last = c;
            last_index = i;
        }
        if (last == U',') {
            empty_tag(last_index);
        }
    }

    /** Runs of slashes, spaces and tabs, and slashes at either end: ([ \t/]{2,}|^/|/$). */
    void check_formatting(const Node& tag, std::vector<HEDIssue>& issues) const
    {
        const TextView text = org_tag(tag);
        std::size_t i = 0;
        while (i < text.size()) {
            std::size_t run = 0;
            while (i + run < text.size() && (text[i + run] == U' ' || text[i + run] == U'\t' || text[i + run] == U'/')) {
                ++run;
            }
            std::size_t length = 0;
            if (run >= 2) {
                length = run;
            } else if (text[i] == U'/' && (i == 0 || i + 1 == text.size())) {
                length = 1;
            }
            if (length == 0) {
                ++i;
                continue;
            }
            add(issues, "TAG_INVALID", std::format("Extra slashes or spaces '{}' in tag '{}'", encode(text.substr(i, length)), encode(text)));
            i += length;
        }
    }

    void check_tag_characters(const Node& tag, std::vector<HEDIssue>& issues) const
    {
        const TextView prefix = namespace_prefix(tag);
        if (!prefix.empty()) {
            const TextView name = prefix.substr(0, prefix.size() - 1);
            if (name.empty() || !std::ranges::all_of(name, is_alpha)) {
                add(issues, "TAG_NAMESPACE_PREFIX_INVALID", std::format("Prefixes can only contain alpha characters. - '{}'", encode(prefix)));
            }
        }
        const std::string allows = "a tag path allows " + describe_sets(TAG_PATH_SETS);
        for (const auto& [index, c] : problem_characters(org_base_tag(tag), TAG_PATH_SETS)) {
            add(issues, "CHARACTER_INVALID", invalid_character(c, index, org_tag(tag), allows));
        }
    }

    void check_tag_in_schema(const Node& tag, std::vector<HEDIssue>& issues) const
    {
        if (is_basic(tag) || takes_value(tag)) {
            return;
        }
        static const std::vector<std::string_view> no_extension = {"Definition", "Delay", "Duration", "Event-context", "Inset", "Offset", "Onset"};
        const TextView ext = extension(tag);
        if (contains(no_extension, short_base_utf8(tag))) {
            add(issues, "TAG_EXTENSION_INVALID", std::format("Invalid extension on tag - \"{}\"", org(tag)));
        } else if (ext.find(U'#') != TextView::npos) {
            return;
        } else if (!has_attribute(tag, "extensionAllowed")) {
            add(issues, "TAG_EXTENSION_INVALID", std::format("Invalid extension on tag - \"{}\"", org(tag)));
        } else {
            std::size_t start = org_base_tag(tag).size() + 1;
            std::size_t term_start = 0;
            while (term_start <= ext.size()) {
                const std::size_t term_end = std::min(ext.find(U'/', term_start), ext.size());
                const TextView term = ext.substr(term_start, term_end - term_start);
                if (!term.empty() && std::ranges::none_of(term, is_alpha)) {
                    add(issues, "TAG_EXTENSION_INVALID",
                        std::format("In '{}', the extension term '{}' contains no letter; an extension term must contain at least one letter.", org(tag),
                                    encode(org_tag(tag).substr(start, term.size()))));
                }
                start += term.size() + 1;
                term_start = term_end + 1;
            }
        }
    }

    void check_placeholders(const Node& tag, std::vector<HEDIssue>& issues) const
    {
        for (const char32_t c : extension(tag)) {
            if (c == U'#') {
                add(issues, "PLACEHOLDER_INVALID", std::format("Invalid character '#' in tag '{}'", org(tag)));
            }
        }
    }

    void check_requires_child(const Node& tag, std::vector<HEDIssue>& issues) const
    {
        static const std::vector<std::string_view> require_value = {"Definition", "Delay", "Duration"};
        if (has_attribute(tag, "requireChild") || (is_basic(tag) && contains(require_value, short_base_utf8(tag)))) {
            add(issues, "TAG_REQUIRES_CHILD", std::format("Descendant tag required - '{}'", org(tag)));
        }
    }

    /** UnitValueValidator._check_value_class. */
    void check_value_class(const Node& tag, TextView value, TextView validate_text, std::vector<HEDIssue>& issues) const
    {
        if (!takes_value(tag)) {
            return;
        }
        const HEDTagEntry& found = *entry(tag);
        const std::size_t offset = validate_text.find(value);
        const std::ptrdiff_t start = static_cast<std::ptrdiff_t>(org_base_tag(tag).size()) + 1 + (offset == TextView::npos ? -1 : static_cast<std::ptrdiff_t>(offset));
        const auto char_errors = [&](const std::vector<std::string>& sets, std::string_view subject) {
            const std::string allows = std::format("{} allows {}", subject, describe_sets(sets));
            for (const auto& [index, c] : problem_characters(value, sets)) {
                add(issues, "CHARACTER_INVALID", invalid_character(c, static_cast<std::size_t>(start + static_cast<std::ptrdiff_t>(index)), org_tag(tag), allows));
            }
        };
        if (found.value_classes.empty()) {
            char_errors(UNCLASSED_VALUE_SETS, "a value with no value class");
            return;
        }
        std::vector<std::string> failures(found.value_classes.size());
        for (std::size_t i = 0; i < found.value_classes.size(); ++i) {
            const std::string& name = found.value_classes[i];
            if (name == "numericClass" && !is_numeric_word(value)) {
                failures[i] = NUMERIC_RULE;
            } else if (name == "dateTimeClass" && !is_date_time_word(value)) {
                failures[i] = DATE_TIME_RULE;
            } else if (name == "dateTimeClass" && !date_exists(value)) {
                failures[i] = std::format("an existing Gregorian calendar date; {} does not exist", encode(value.substr(0, 10)));
            }
        }
        for (std::size_t i = 0; i < found.value_classes.size(); ++i) {
            if (failures[i].empty() && problem_characters(value, schema.allowed_character_sets(found.value_classes[i])).empty()) {
                return;
            }
        }
        for (std::size_t i = 0; i < found.value_classes.size(); ++i) {
            const std::string& name = found.value_classes[i];
            if (!failures[i].empty()) {
                add(issues, "VALUE_INVALID", std::format("'{}' has an invalid value portion for value class '{}': {} requires {}", org(tag), name, name, failures[i]));
            } else {
                char_errors(schema.allowed_character_sets(name), name);
            }
        }
    }

    /** HedValidator.validate_units. */
    void check_units(const Node& tag, TextView text, std::vector<HEDIssue>& issues) const
    {
        const HEDTagEntry* found = entry(tag);
        if (found != nullptr && !found->unit_classes.empty()) {
            // HedTag.get_stripped_unit_value: the value before the first blank if the rest is a unit of the tag.
            const std::size_t space = text.find(U' ');
            std::optional<TextView> value = text;
            if (space != TextView::npos && space + 1 < text.size()) {
                const std::string units = encode(text.substr(space + 1));
                const bool known = std::ranges::any_of(found->unit_classes, [&](int index) {
                    return schema.unit_classes()[static_cast<std::size_t>(index)].derived_units.contains(units);
                });
                if (!known) {
                    value.reset();
                } else if (space > 0) {
                    value = text.substr(0, space);
                }
            }
            if (!value.has_value() || value->empty()) {
                std::vector<std::string> names;
                for (const int index : found->unit_classes) {
                    for (const HEDUnit& unit : schema.unit_classes()[static_cast<std::size_t>(index)].units) {
                        names.push_back(unit.name);
                    }
                }
                std::ranges::sort(names);
                add(issues, "UNITS_INVALID", std::format("Invalid unit - \"{}\" valid units are \"{}\"", org(tag), join(names, ",")));
                return;
            }
            check_value_class(tag, *value, text, issues);
        } else if (found != nullptr && (!found->value_classes.empty() || found->has_attribute("takesValue"))) {
            check_value_class(tag, text, extension(tag), issues);
        } else if (!extension(tag).empty()) {
            const std::string allows = "a tag extension allows " + describe_sets(EXTENSION_SETS);
            const std::size_t start = org_base_tag(tag).size() + 1;
            for (const auto& [index, c] : problem_characters(text, EXTENSION_SETS)) {
                add(issues, "CHARACTER_INVALID", invalid_character(c, start + index, org_tag(tag), allows));
            }
        }
    }

    void check_individual_tags(std::vector<HEDIssue>& issues) const
    {
        std::vector<const Node*> definition_groups;
        for (const Node* group : direct(string.m_root, true)) {
            const auto tags = direct(*group, false);
            if (std::ranges::any_of(tags, [this](const Node* tag) { return casefold(short_base_tag(*tag)) == U"definition"; })) {
                all_groups(*group, definition_groups);
            }
        }
        std::vector<const Node*> groups;
        all_groups(string.m_root, groups);
        for (const Node* group : groups) {
            const bool is_definition = std::ranges::any_of(definition_groups, [&](const Node* definition) { return equal(*definition, *group); });
            for (const Node* tag : direct(*group, false)) {
                if (short_base_is(*tag, "Definition")) {
                    add(issues, "DEFINITION_INVALID", std::format("Tag '{}' is found in a location it is not allowed to be.", org(*tag)));
                }
                check_tag_in_schema(*tag, issues);
                if (!is_definition) {
                    check_placeholders(*tag, issues);
                }
                check_requires_child(*tag, issues);
                if (short_base_is(*tag, "Def") || short_base_is(*tag, "Def-expand")) {
                    continue;
                }
                if (short_base_is(*tag, "Definition")) {
                    const TextView ext = extension(*tag);
                    const std::size_t slash = ext.find(U'/');
                    const TextView name = ext.substr(0, slash);
                    if (slash != TextView::npos && ext.substr(slash + 1) != U"#") {
                        add(issues, "DEFINITION_INVALID", std::format("Tag '{}' has an invalid placeholder in definition '{}'", org(*tag), encode(name)));
                        continue;
                    }
                    check_units(*tag, name, issues);
                    continue;
                }
                check_units(*tag, extension(*tag), issues);
            }
        }
    }

    void check_def_tags(std::vector<HEDIssue>& issues) const
    {
        std::vector<const Node*> groups;
        all_groups(string.m_root, groups);
        for (const Node* group : groups) {
            for (const Node& child : group->children) {
                if (!child.group && short_base_is(child, "Def")) {
                    add(issues, "DEF_INVALID", std::format("A data-recording's Def tag cannot be matched to definition. Tag: '{}'", org(child)));
                } else if (child.group) {
                    for (const Node* tag : direct(child, false)) {
                        if (short_base_is(*tag, "Def-expand")) {
                            add(issues, "DEF_EXPAND_INVALID", std::format("A data-recording's Def-expand tag cannot be matched to definition. Tag: '{}'", org(*tag)));
                        }
                    }
                }
            }
        }
    }

    std::vector<HEDIssue> basic_checks() const
    {
        std::vector<HEDIssue> issues;
        check_characters(issues);
        check_delimiters(issues);
        std::vector<const Node*> tags;
        all_tags(string.m_root, tags);
        for (const Node* tag : tags) {
            check_formatting(*tag, issues);
        }
        if (!issues.empty() || str(string.m_root) == "n/a") {
            return issues;
        }
        for (const Node* tag : tags) {
            check_tag_characters(*tag, issues);
        }
        for (const Node* tag : tags) {
            Node copy = *tag;
            resolve(copy, string.m_text, schema, &issues);
        }
        if (!issues.empty()) {
            return issues;
        }
        check_individual_tags(issues);
        check_def_tags(issues);
        return issues;
    }

    //=========================================================================================================
    // Full string checks: run_full_string_checks
    //=========================================================================================================

    void check_unique(std::vector<HEDIssue>& issues) const
    {
        std::vector<const Node*> tags;
        all_tags(string.m_root, tags);
        for (const std::string& prefix : schema.tags_with_attribute("unique")) {
            const Text folded = casefold(decode(prefix));
            const auto count = std::ranges::count_if(tags, [&](const Node* tag) { return casefold(long_tag(*tag)).starts_with(folded); });
            if (count > 1) {
                add(issues, "TAG_NOT_UNIQUE", std::format("Multiple unique tags with namespace - '{}'", prefix));
            }
        }
    }

    std::string_view reserved_code(const Node& tag) const
    {
        const ReservedRow* row = reserved_row(short_base_utf8(tag));
        return row == nullptr ? "TAG_GROUP_ERROR" : row->error_code;
    }

    const Node* governing(const std::vector<const Node*>& reserved) const
    {
        if (reserved.size() == 1) {
            return reserved.front();
        }
        if (reserved.size() == 2) {
            const ReservedRow* first = reserved_row(short_base_utf8(*reserved[0]));
            const ReservedRow* second = reserved_row(short_base_utf8(*reserved[1]));
            if (contains(first->secondary_with, second->name)) {
                return reserved[1];
            }
            if (contains(second->secondary_with, first->name)) {
                return reserved[0];
            }
        }
        return nullptr;
    }

    void check_reserved(const Node& group, std::vector<HEDIssue>& issues) const
    {
        std::vector<const Node*> reserved;
        for (const Node* tag : direct(group, false)) {
            if (reserved_row(short_base_utf8(*tag)) != nullptr) {
                reserved.push_back(tag);
            }
        }
        if (reserved.empty()) {
            return;
        }
        for (std::size_t i = 0; i < reserved.size(); ++i) {
            for (std::size_t k = i + 1; k < reserved.size(); ++k) {
                if (short_base_tag(*reserved[i]) == short_base_tag(*reserved[k])) {
                    add(issues, "TAG_GROUP_ERROR", std::format("Repeated reserved tag \"{}\" or multiple reserved tags in group \"{}\"", encode(short_tag(*reserved[k])), str(group)));
                    return;
                }
            }
        }
        const Node* rule = governing(reserved);
        const auto not_allowed = [&](const Node& tag, std::string_view code) {
            add(issues, code, std::format("Tag \"{}\" is not allowed with the other tag(s) or Def-expand sub-group in group \"{}\"", org(tag), str(group)));
        };
        if (rule == nullptr) {
            const Node* incompatible = reserved.back();
            for (const Node* tag : reserved) {
                const ReservedRow* row = reserved_row(short_base_utf8(*tag));
                const auto other = std::ranges::find_if(reserved, [&](const Node* candidate) { return candidate != tag && !contains(row->other_allowed, short_base_utf8(*candidate)); });
                if (other != reserved.end()) {
                    incompatible = *other;
                    break;
                }
            }
            not_allowed(*incompatible, "TAG_GROUP_ERROR");
            return;
        }
        const ReservedRow& row = *reserved_row(short_base_utf8(*rule));
        std::vector<const Node*> anchors;
        for (const Node& child : group.children) {
            if (!child.group && short_base_is(child, "Def")) {
                anchors.push_back(&child);
            } else if (child.group && std::ranges::any_of(direct(child, false), [this](const Node* tag) { return short_base_is(*tag, "Def-expand"); })) {
                anchors.push_back(&child);
            }
        }
        if (row.requires_def && anchors.size() != 1) {
            add(issues, row.error_code, std::format("'{}' tag has no def tag or def-expand group or too many when 1 is required in string.", org(*rule)));
            return;
        }
        if (!row.requires_def && !anchors.empty()) {
            not_allowed(*rule, row.error_code);
            return;
        }
        const auto in_anchors = [&](const Node* node) {
            return std::ranges::any_of(anchors, [&](const Node* anchor) { return anchor == node || equal(*anchor, *node); });
        };
        for (const Node* tag : direct(group, false)) {
            const std::string name = short_base_utf8(*tag);
            if (!in_anchors(tag) && name != row.name && !contains(row.other_allowed, name)) {
                not_allowed(*tag, "TAG_GROUP_ERROR");
                return;
            }
        }
        const auto inner = std::ranges::count_if(direct(group, true), [&](const Node* subgroup) { return !in_anchors(subgroup); });
        if (inner < row.min_groups || (row.max_groups >= 0 && inner > row.max_groups)) {
            std::string tag_list;
            for (const Node* tag : reserved) {
                tag_list += (tag_list.empty() ? "" : ", ") + encode(short_tag(*tag));
            }
            add(issues, row.error_code,
                std::format("The number of non-def-expand subgroups for group \"{}\" is {}, \"which does not meet reserved tags [{}] requirements.\"", str(group), inner, tag_list));
        }
    }

    void check_group_relationships(std::vector<HEDIssue>& issues) const
    {
        static const std::vector<std::string_view> reserved_names = {"Definition", "Delay", "Duration", "Event-context", "Inset", "Offset", "Onset"};
        std::vector<const Node*> groups;
        all_groups(string.m_root, groups);
        const std::vector<const Node*> top = direct(string.m_root, true);
        for (const Node* group : groups) {
            const bool top_level = std::ranges::find(top, group) != top.end();
            if (group->group && group->children.empty()) {
                add(issues, "TAG_EMPTY", std::format("HED tags cannot be empty. Extra delimiters found: '{}'", encode(TextView(string.m_text).substr(group->begin, group->end - group->begin))));
                return;
            }
            const std::vector<const Node*> tags = direct(*group, false);
            if (!group->group) {
                for (const Node* tag : tags) {
                    if (base_tag_has_attribute(*tag, "tagGroup") || contains(reserved_names, short_base_utf8(*tag))) {
                        add(issues, reserved_code(*tag), std::format("Tag \"{}\" that must be in a group was found in another location.", org(*tag)));
                    }
                }
                if (!issues.empty()) {
                    return;
                }
            }
            if (!top_level) {
                for (const Node* tag : tags) {
                    if (base_tag_has_attribute(*tag, "topLevelTagGroup") || contains(reserved_names, short_base_utf8(*tag))) {
                        add(issues, reserved_code(*tag), std::format("Tag \"{}\" must be in a top level group but was found in another location.", org(*tag)));
                    }
                }
                if (!issues.empty()) {
                    return;
                }
            }
            check_reserved(*group, issues);
            if (!issues.empty()) {
                return;
            }
        }
    }

    /** DuplicateChecker: the normalized form of a node, empty once a repetition is reported. */
    std::optional<Text> duplicate_key(const Node& group, std::vector<HEDIssue>& issues) const
    {
        std::set<Text> keys;
        for (const Node& child : group.children) {
            std::optional<Text> key = child.group ? duplicate_key(child, issues) : std::optional<Text>(normalized(child));
            if (!key.has_value()) {
                return std::nullopt;
            }
            if (keys.contains(*key)) {
                if (child.group) {
                    add(issues, "TAG_EXPRESSION_REPEATED", std::format("Repeated group - \"{}\"", str(child)));
                } else {
                    add(issues, "TAG_EXPRESSION_REPEATED", std::format("Repeated tag - \"{}\"", org(child)));
                }
                return std::nullopt;
            }
            keys.insert(std::move(*key));
        }
        Text joined = U"(";
        for (const Text& key : keys) {
            joined += key + U"\x1F";
        }
        return joined + U")";
    }

    std::vector<HEDIssue> full_checks() const
    {
        std::vector<HEDIssue> issues;
        check_unique(issues);
        if (!issues.empty()) {
            return issues;
        }
        check_group_relationships(issues);
        if (!issues.empty()) {
            return issues;
        }
        duplicate_key(string.m_root, issues);
        // The onset checks of DefValidator.validate_onset_offset need a Def tag in a temporal group; without
        // definitions every Def is an error of the basic checks, so they never run for mne.HEDAnnotations.
        return issues;
    }

    //=========================================================================================================
    // Sorting: HedGroup._sorted
    //=========================================================================================================

    void sort(Node& node) const
    {
        std::vector<Node> tags;
        std::vector<std::pair<std::string, Node>> groups;
        for (Node& child : node.children) {
            if (child.group) {
                sort(child);
                std::string key = str(child);
                groups.emplace_back(std::move(key), std::move(child));
            } else {
                tags.push_back(std::move(child));
            }
        }
        std::vector<std::pair<std::string, Node>> keyed_tags;
        for (Node& tag : tags) {
            std::string key = encode(short_tag(tag));
            keyed_tags.emplace_back(std::move(key), std::move(tag));
        }
        std::ranges::stable_sort(keyed_tags, {}, &std::pair<std::string, Node>::first);
        std::ranges::stable_sort(groups, {}, &std::pair<std::string, Node>::first);
        node.children.clear();
        for (auto& [key, child] : keyed_tags) {
            node.children.push_back(std::move(child));
        }
        for (auto& [key, child] : groups) {
            node.children.push_back(std::move(child));
        }
    }
};

} // namespace mne

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

HEDString::HEDString(std::string_view text, std::shared_ptr<const HEDSchema> schema)
: m_original(text)
, m_text(decode(text))
, m_utf8(is_utf8(text))
, m_schema(std::move(schema))
{
    bool balanced = true;
    m_root.end = m_text.size();
    m_root.children = HEDStringAccess::split_into_groups(m_text, balanced);
    std::vector<Node*> pending = {&m_root};
    while (!pending.empty()) {
        Node* node = pending.back();
        pending.pop_back();
        for (Node& child : node->children) {
            if (child.group) {
                pending.push_back(&child);
            } else {
                HEDStringAccess::resolve(child, m_text, *m_schema, nullptr);
            }
        }
    }
}

//=============================================================================================================

std::vector<HEDIssue> HEDString::validate() const
{
    const HEDStringAccess access{*this, *m_schema};
    std::vector<HEDIssue> issues = access.basic_checks();
    if (!issues.empty()) {
        return issues;
    }
    return access.full_checks();
}

//=============================================================================================================

void HEDString::sort()
{
    const HEDStringAccess access{*this, *m_schema};
    access.sort(m_root);
}

//=============================================================================================================

std::string HEDString::short_form() const
{
    const HEDStringAccess access{*this, *m_schema};
    return encode(access.form(m_root, true));
}

//=============================================================================================================

std::string HEDString::long_form() const
{
    const HEDStringAccess access{*this, *m_schema};
    return encode(access.form(m_root, true, true));
}

//=============================================================================================================

bool HEDString::operator==(const HEDString& other) const
{
    const HEDStringAccess access{*this, *m_schema};
    const HEDStringAccess other_access{other, *other.m_schema};
    std::function<bool(const Node&, const Node&)> same = [&](const Node& a, const Node& b) {
        if (a.group != b.group) {
            return false;
        }
        if (!a.group) {
            return access.short_tag(a) == other_access.short_tag(b) || casefold(access.org_tag(a)) == casefold(other_access.org_tag(b));
        }
        return std::ranges::equal(a.children, b.children, same);
    };
    return std::ranges::equal(m_root.children, other.m_root.children, same);
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string mne::printable_hed_issues(const std::vector<HEDIssue>& issues)
{
    std::string printable;
    for (const HEDIssue& issue : issues) {
        printable += issue.code + ": " + issue.message + "\n";
    }
    return printable;
}
