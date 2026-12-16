//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hed_annotations.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    HEDAnnotations: annotations with a validated HED string each, the counterpart of mne.HEDAnnotations.
 *
 * Every annotation carries a Hierarchical Event Descriptor string (e.g. "Sensory-event, (Tone, Frequency/550 Hz)")
 * that is validated against a HED schema whenever it is set, as mne.HEDAnnotations validates it with hedtools.
 * The strings are kept as given; a sorted copy of each (HEDString) gives their short form for summaries.
 */

#ifndef CORE_HED_ANNOTATIONS_H
#define CORE_HED_ANNOTATIONS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "annotations.h"
#include "core_global.h"
#include "hed_schema.h"
#include "hed_string.h"
#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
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
 * @brief Annotations with a HED string each, validated against a HED schema, like mne.HEDAnnotations.
 *
 * The annotations are kept sorted by onset and then duration, as mne.Annotations keeps them. Setting a HED string
 * that fails validation fails with InvalidArgument and the message of mne.HEDAnnotations ("A HED string failed to
 * validate: ..."), and leaves the object unchanged.
 *
 * @snippet ex_core_api/main.cpp hed_annotations_usage
 *
 * @since 3.0.0
 */
class CORESHARED_EXPORT HEDAnnotations
{
public:
    //=========================================================================================================
    /**
     * Creates HED annotations, like mne.HEDAnnotations(onset, duration, description, hed_string, hed_version).
     *
     * @param[in] annotations   The annotations; their extras must not use the reserved keys onset, duration,
     *                          description, ch_names and hed_string.
     * @param[in] hed_strings   One HED string per annotation.
     * @param[in] hed_version   The HED schema version (see load_hed_schema()).
     *
     * @return The annotations sorted by onset, or an InvalidArgument error if the numbers differ, an extra uses a
     *         reserved key or a HED string fails to validate, or the error of load_hed_schema().
     */
    static Expected<HEDAnnotations> create(Annotations annotations, std::vector<std::string> hed_strings, std::string_view hed_version = "8.3.0");

    //=========================================================================================================
    /**
     * Creates HED annotations with the same HED string for every annotation.
     *
     * @param[in] annotations   The annotations.
     * @param[in] hed_string    The HED string of every annotation.
     * @param[in] hed_version   The HED schema version.
     *
     * @return As create() with one string per annotation.
     */
    static Expected<HEDAnnotations> create(Annotations annotations, const std::string& hed_string, std::string_view hed_version = "8.3.0");

    /** @return The number of annotations. */
    std::size_t size() const noexcept
    {
        return m_annotations.size();
    }

    /** @return Whether there is no annotation. */
    bool empty() const noexcept
    {
        return m_annotations.empty();
    }

    /** @return The annotations without their HED strings. */
    const Annotations& annotations() const noexcept
    {
        return m_annotations;
    }

    /** @return The HED strings as given, one per annotation. */
    const std::vector<std::string>& hed_strings() const noexcept
    {
        return m_hedStrings;
    }

    /**
     * @param[in] index   Index below size().
     *
     * @return The HED string of annotation @p index parsed and sorted.
     */
    const HEDString& sorted_hed_string(std::size_t index) const
    {
        return m_sorted[index];
    }

    /** @return The version of the HED schema the strings are validated against. */
    const std::string& hed_version() const noexcept
    {
        return m_schema->version();
    }

    //=========================================================================================================
    /**
     * Replaces the HED string of one annotation, like assigning hed_string[index].
     *
     * @param[in] index        Index below size().
     * @param[in] hed_string   The new HED string.
     *
     * @return Nothing, or an InvalidArgument error if the string fails to validate or the index is out of range.
     */
    Expected<void> set_hed_string(std::size_t index, std::string hed_string);

    //=========================================================================================================
    /**
     * Adds an annotation and keeps the annotations sorted, like mne.HEDAnnotations.append.
     *
     * @param[in] annotation   The annotation.
     * @param[in] hed_string   Its HED string.
     *
     * @return Nothing, or an InvalidArgument error if the string fails to validate or an extra uses a reserved key.
     */
    Expected<void> append(Annotation annotation, std::string hed_string);

    //=========================================================================================================
    /**
     * Adds the annotations of another HEDAnnotations, like HEDAnnotations += HEDAnnotations.
     *
     * @param[in] other   HED annotations of the same schema version.
     *
     * @return Nothing, or an InvalidArgument error if the schema versions differ.
     */
    Expected<void> append(const HEDAnnotations& other);

    //=========================================================================================================
    /**
     * Removes annotations, like mne.HEDAnnotations.delete.
     *
     * @param[in] indices   Indices below size(); repeated indices are removed once.
     */
    void erase(std::vector<std::size_t> indices);

    //=========================================================================================================
    /**
     * Removes the annotations outside [tmin, tmax] and clips the others to it, like mne.HEDAnnotations.crop.
     *
     * @param[in] tmin   Start time in seconds.
     * @param[in] tmax   End time in seconds.
     */
    void crop(double tmin, double tmax);

    //=========================================================================================================
    /** @return How often each HED string occurs, like mne.HEDAnnotations.count. */
    std::map<std::string, int, std::less<>> count() const;

    //=========================================================================================================
    /**
     * @return A summary like repr(mne.HEDAnnotations): the number of segments and up to five distinct sorted HED
     *         strings in short form with their counts, each shortened at a comma to fit 74 characters.
     */
    std::string summary() const;

    //=========================================================================================================
    /** @return The annotations with each HED string in the extra "HED", as HEDAnnotations + Annotations keeps them. */
    Annotations to_annotations() const;

    //=========================================================================================================
    /**
     * @param[in] other   Plain annotations.
     *
     * @return Both sets of annotations sorted by onset, the HED strings in the extra "HED", like
     *         HEDAnnotations + Annotations and Annotations + HEDAnnotations.
     */
    Annotations merged_with(const Annotations& other) const;

    //=========================================================================================================
    /**
     * @param[in] other   The annotations to compare with.
     *
     * @return Whether both hold the same annotations, HED strings and schema version.
     */
    bool operator==(const HEDAnnotations& other) const;

private:
    HEDAnnotations() = default;

    /** Sorts by onset, then duration, then position, like mne.Annotations._sort. */
    void sort();

    /** Parses, validates and sorts a HED string; InvalidArgument with hedtools' issues if it is not valid. */
    Expected<HEDString> validated(const std::string& hed_string) const;

    Annotations m_annotations;                 /**< The annotations. */
    std::vector<std::string> m_hedStrings;     /**< The HED strings as given. */
    std::vector<HEDString> m_sorted;           /**< The HED strings parsed and sorted. */
    std::shared_ptr<const HEDSchema> m_schema; /**< The schema the strings are validated against. */
};

} // namespace mne

#endif // CORE_HED_ANNOTATIONS_H
