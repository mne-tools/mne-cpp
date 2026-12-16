//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hed_annotations.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of HEDAnnotations (mne/annotations.py, class HEDAnnotations).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hed_annotations.h"

#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <functional>
#include <numeric>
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

/** InvalidArgument if an extra uses a key mne.Annotations reserves. */
Expected<void> check_extras(const Annotation& annotation)
{
    for (const std::string_view key : {"onset", "duration", "description", "ch_names", "hed_string"}) {
        if (annotation.extras.contains(key)) {
            return fail(ErrorCode::InvalidArgument, "Key '{}' is reserved and cannot be used in extras.", key);
        }
    }
    return {};
}

/** The order that sorts annotations by onset, then duration, then position, like sorted(zip(onset, duration, range)). */
std::vector<std::size_t> onset_order(const Annotations& annotations)
{
    std::vector<std::size_t> order(annotations.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, [&annotations](std::size_t a, std::size_t b) {
        if (annotations[a].onset != annotations[b].onset) {
            return annotations[a].onset < annotations[b].onset;
        }
        return annotations[a].duration < annotations[b].duration;
    });
    return order;
}

/** Text shortened at a comma to fit @p width with " ..." appended where something was cut. */
std::string shorten(const std::string& text, std::size_t width)
{
    const std::string placeholder = " ...";
    const StringList parts = split(text, ',');
    std::string shortened = parts.front();
    for (std::size_t i = 1; i < parts.size(); ++i) {
        if (width < shortened.size() + 1 + parts[i].size() + placeholder.size()) {
            return shortened + placeholder;
        }
        shortened += "," + parts[i];
    }
    return shortened;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Expected<HEDAnnotations> HEDAnnotations::create(Annotations annotations, std::vector<std::string> hed_strings, std::string_view hed_version)
{
    if (hed_strings.size() != annotations.size()) {
        return fail(ErrorCode::InvalidArgument, "Onset, duration, description, ch_names, hed_string, and extras must be equal in sizes, got {} != {}.",
                    annotations.size(), hed_strings.size());
    }
    Expected<std::shared_ptr<const HEDSchema>> schema = load_hed_schema(hed_version);
    if (!schema) {
        return std::unexpected(schema.error());
    }
    HEDAnnotations result;
    result.m_schema = *schema;
    for (const Annotation& annotation : annotations) {
        if (Expected<void> checked = check_extras(annotation); !checked) {
            return std::unexpected(checked.error());
        }
    }
    for (const std::string& hed_string : hed_strings) {
        Expected<HEDString> parsed = result.validated(hed_string);
        if (!parsed) {
            return std::unexpected(parsed.error());
        }
        result.m_sorted.push_back(std::move(*parsed));
    }
    result.m_annotations = std::move(annotations);
    result.m_hedStrings = std::move(hed_strings);
    result.sort();
    return result;
}

//=============================================================================================================

Expected<HEDAnnotations> HEDAnnotations::create(Annotations annotations, const std::string& hed_string, std::string_view hed_version)
{
    std::vector<std::string> hed_strings(annotations.size(), hed_string);
    return create(std::move(annotations), std::move(hed_strings), hed_version);
}

//=============================================================================================================

Expected<HEDString> HEDAnnotations::validated(const std::string& hed_string) const
{
    HEDString parsed(hed_string, m_schema);
    const std::vector<HEDIssue> issues = parsed.validate();
    if (!issues.empty()) {
        return fail(ErrorCode::InvalidArgument, "A HED string failed to validate:\n  {}", printable_hed_issues(issues));
    }
    parsed.sort();
    return parsed;
}

//=============================================================================================================

Expected<void> HEDAnnotations::set_hed_string(std::size_t index, std::string hed_string)
{
    if (index >= m_hedStrings.size()) {
        return fail(ErrorCode::InvalidArgument, "Annotation {} does not exist; there are {}", index, m_hedStrings.size());
    }
    Expected<HEDString> parsed = validated(hed_string);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    m_sorted[index] = std::move(*parsed);
    m_hedStrings[index] = std::move(hed_string);
    return {};
}

//=============================================================================================================

Expected<void> HEDAnnotations::append(Annotation annotation, std::string hed_string)
{
    if (Expected<void> checked = check_extras(annotation); !checked) {
        return checked;
    }
    Expected<HEDString> parsed = validated(hed_string);
    if (!parsed) {
        return std::unexpected(parsed.error());
    }
    m_annotations.push_back(std::move(annotation));
    m_hedStrings.push_back(std::move(hed_string));
    m_sorted.push_back(std::move(*parsed));
    sort();
    return {};
}

//=============================================================================================================

Expected<void> HEDAnnotations::append(const HEDAnnotations& other)
{
    if (other.hed_version() != hed_version()) {
        return fail(ErrorCode::InvalidArgument, "HED annotations of schema {} cannot be added to those of schema {}", other.hed_version(), hed_version());
    }
    for (std::size_t i = 0; i < other.size(); ++i) {
        m_annotations.push_back(other.m_annotations[i]);
        m_hedStrings.push_back(other.m_hedStrings[i]);
        m_sorted.push_back(other.m_sorted[i]);
    }
    sort();
    return {};
}

//=============================================================================================================

void HEDAnnotations::erase(std::vector<std::size_t> indices)
{
    std::ranges::sort(indices, std::greater<>());
    const auto [first, last] = std::ranges::unique(indices);
    indices.erase(first, last);
    for (const std::size_t index : indices) {
        if (index < size()) {
            m_annotations.erase(m_annotations.begin() + static_cast<std::ptrdiff_t>(index));
            m_hedStrings.erase(m_hedStrings.begin() + static_cast<std::ptrdiff_t>(index));
            m_sorted.erase(m_sorted.begin() + static_cast<std::ptrdiff_t>(index));
        }
    }
}

//=============================================================================================================

void HEDAnnotations::crop(double tmin, double tmax)
{
    std::vector<std::size_t> outside;
    for (std::size_t i = 0; i < size(); ++i) {
        if (m_annotations[i].onset > tmax || m_annotations[i].onset + m_annotations[i].duration < tmin) {
            outside.push_back(i);
        }
    }
    m_annotations = m_annotations.crop(tmin, tmax);
    for (auto index = outside.rbegin(); index != outside.rend(); ++index) {
        m_hedStrings.erase(m_hedStrings.begin() + static_cast<std::ptrdiff_t>(*index));
        m_sorted.erase(m_sorted.begin() + static_cast<std::ptrdiff_t>(*index));
    }
}

//=============================================================================================================

std::map<std::string, int, std::less<>> HEDAnnotations::count() const
{
    std::map<std::string, int, std::less<>> counts;
    for (const std::string& hed_string : m_hedStrings) {
        ++counts[hed_string];
    }
    return counts;
}

//=============================================================================================================

std::string HEDAnnotations::summary() const
{
    std::map<std::string, int, std::less<>> kinds;
    for (const HEDString& hed_string : m_sorted) {
        ++kinds[hed_string.short_form()];
    }
    std::vector<std::string> lines;
    for (const auto& [kind, number] : kinds) {
        if (lines.size() == 5) {
            lines.push_back(std::format("... and {} more", kinds.size() - 5));
            break;
        }
        lines.push_back(std::format("{:<74} ({})", shorten(kind, 74), number));
    }
    const bool channel_specific = std::ranges::any_of(m_annotations, [](const Annotation& annotation) { return !annotation.ch_names.empty(); });
    std::string text = std::format("<HEDAnnotations | {} segment{}{}", size(), size() == 1 ? "" : "s", channel_specific ? ", channel-specific" : "");
    if (!lines.empty()) {
        text += ":\n " + join(lines, "\n ") + "\n";
    }
    return text + ">";
}

//=============================================================================================================

Annotations HEDAnnotations::to_annotations() const
{
    Annotations result = m_annotations;
    for (std::size_t i = 0; i < result.size(); ++i) {
        result[i].extras["HED"] = m_hedStrings[i];
    }
    return result;
}

//=============================================================================================================

Annotations HEDAnnotations::merged_with(const Annotations& other) const
{
    Annotations merged = to_annotations();
    for (const Annotation& annotation : other) {
        merged.push_back(annotation);
    }
    Annotations sorted;
    for (const std::size_t index : onset_order(merged)) {
        sorted.push_back(merged[index]);
    }
    return sorted;
}

//=============================================================================================================

bool HEDAnnotations::operator==(const HEDAnnotations& other) const
{
    return hed_version() == other.hed_version() && m_hedStrings == other.m_hedStrings && std::ranges::equal(m_annotations, other.m_annotations);
}

//=============================================================================================================

void HEDAnnotations::sort()
{
    const std::vector<std::size_t> order = onset_order(m_annotations);
    Annotations annotations;
    std::vector<std::string> hed_strings;
    std::vector<HEDString> sorted;
    for (const std::size_t index : order) {
        annotations.push_back(m_annotations[index]);
        hed_strings.push_back(std::move(m_hedStrings[index]));
        sorted.push_back(std::move(m_sorted[index]));
    }
    m_annotations = std::move(annotations);
    m_hedStrings = std::move(hed_strings);
    m_sorted = std::move(sorted);
}
