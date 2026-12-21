//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     anonymize_fields.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnonymizeField and AnonymizeFieldRecorder: the personal information of a FIFF file as FiffAnonymizer
 *           reads and writes it, before and after, for the window, the anonymize.* commands and agents.
 */

#ifndef MNE_ANONYMIZE_FIELDS_H
#define MNE_ANONYMIZE_FIELDS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiffanonymizer.h"

#include <mne/base/base.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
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
 * @brief One piece of personal or site information of a FIFF file: what it is, its value in the file and in the
 * anonymized file. A field found in several tags (the time of the file and block IDs) shows the first value and
 * counts the tags.
 *
 * @since 3.0.0
 */
struct AnonymizeField
{
    std::string id;     /**< Stable id, e.g. "subject.last_name". */
    std::string group;  /**< "File", "Measurement", "Subject", "Project", "Device", "Source space" or "MNE environment". */
    std::string label;  /**< Shown name, e.g. "Last name". */
    std::string before; /**< The value in the file. */
    std::string after;  /**< The value written; "removed" if the tag is not written. */
    int count = 0;      /**< Tags of this field in the file. */
    int changed = 0;    /**< Tags whose value is replaced. */

    /** @return The field as JSON: {"id", "group", "label", "before", "after", "count", "changed"}. */
    [[nodiscard]] JSONObject to_json() const;
};

//=============================================================================================================
/**
 * @return The fields FiffAnonymizer knows, in the order the window shows them, with their groups and labels and no
 *         values: what MNE Anonymize may change.
 *
 * @since 3.0.0
 */
const std::vector<AnonymizeField>& anonymize_field_catalogue();

//=============================================================================================================
/**
 * @brief Records the fields of one run of a FiffAnonymizer from its callbacks: every tag it censors, before and
 * after, the FIFF version and whether the file holds MRI data from which a face can be reconstructed.
 *
 * @since 3.0.0
 */
class AnonymizeFieldRecorder
{
public:
    //=========================================================================================================
    /**
     * @return Callbacks that record into this recorder; it must outlive the run.
     */
    [[nodiscard]] MNEANONYMIZE::FiffAnonymizerCallbacks callbacks();

    //=========================================================================================================
    /**
     * Records one censored tag.
     *
     * @param[in] block     The type of the block the tag is in; -1 at the top.
     * @param[in] before    The tag as read.
     * @param[in] after     The tag as written; nullptr if it is not written.
     */
    void record(std::int32_t block, const FIFFTag& before, const FIFFTag* after);

    /** @return The fields found, in the order of anonymize_field_catalogue(). */
    [[nodiscard]] std::vector<AnonymizeField> fields() const;

    /** @return Whether the file holds MRI pixel data, which FiffAnonymizer cannot anonymize. */
    [[nodiscard]] bool mri() const
    {
        return m_mri;
    }

    /** @return The FIFF version of the file ID; 0 if the file starts with no ID. */
    [[nodiscard]] double fiff_version() const
    {
        return m_version;
    }

private:
    void add(std::string_view id, std::string before, std::string after);

    std::vector<AnonymizeField> m_fields;
    bool m_mri = false;
    double m_version = 0.0;
};

} // namespace mne

#endif // MNE_ANONYMIZE_FIELDS_H
