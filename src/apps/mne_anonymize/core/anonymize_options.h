//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     anonymize_options.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnonymizeOptions: what MNE Anonymize writes in place of the personal information of a FIFF file, the
 *           options of mne_anonymize, of the anonymize.* commands and of the window of MNE Anonymize.
 */

#ifndef MNE_ANONYMIZE_OPTIONS_H
#define MNE_ANONYMIZE_OPTIONS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiffanonymizer.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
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
 * @param[in] text  A date as YYYY-MM-DD or as mne_anonymize's DDMMYYYY.
 *
 * @return The date; not ok() if @p text is neither or names no day (e.g. 31022001).
 *
 * @since 3.0.0
 */
std::chrono::year_month_day parse_anonymize_date(std::string_view text);

//=============================================================================================================
/**
 * @param[in] date  A date, also one that is not ok().
 *
 * @return It as YYYY-MM-DD, with the fields it has (e.g. 2001-02-31), so parse_anonymize_date() gives it back.
 *
 * @since 3.0.0
 */
std::string anonymize_date_text(const std::chrono::year_month_day& date);

//=============================================================================================================
/**
 * @brief The options of an anonymization, as mne_anonymize has them on its command line. By default they are
 * MNE-Python's mne.io.anonymize_info: every date is shifted by one time span, so that the measurement date becomes
 * 2000-01-01 00:00:00 UTC (or another day, or every date moves back by a number of days, MNE-Python's daysback) and
 * the subject's age is kept; the hospital ID becomes "0" and sex, handedness, weight, height and the project are
 * cleared. keep_his_id, keep_sex and keep_hand are MNE-Python's keep_his. The MNE environment is replaced too unless
 * it is kept; the FreeSurfer subject of source spaces is kept unless a pseudonym is given. JSON (to_json(), apply())
 * is what the anonymize.* commands take; configure() sets up a FiffAnonymizer.
 *
 * @since 3.0.0
 */
struct AnonymizeOptions
{
    std::string measurement_date{"2000-01-01"}; /**< The day the measurement date moves to, at 00:00:00 UTC, YYYY-MM-DD or DDMMYYYY; every other date moves with it. */
    bool shift_measurement_date = false;        /**< Shift every date back by measurement_date_offset days instead. */
    int measurement_date_offset = 0;            /**< Days every date is shifted back (MNE-Python's daysback). */
    std::string his_id{"0"};                    /**< The subject's ID in the hospital information system written. */
    bool keep_his_id = false;                   /**< Keep the subject's hospital ID. */
    bool keep_sex = false;                      /**< Keep the subject's sex. */
    bool keep_hand = false;                     /**< Keep the subject's handedness. */
    bool keep_mne_environment = false;          /**< Keep the working directory and command line of the MNE tools and the files a solution was computed from. */
    std::string source_space_subject;           /**< The FreeSurfer subject written into source spaces; empty keeps it. */
    bool verbose = false;                       /**< Log every field changed. */

    /** @return The options as JSON, every property of schema(). */
    [[nodiscard]] JSONObject to_json() const;

    //=========================================================================================================
    /**
     * Sets the options present in @p params; the others stay.
     *
     * @param[in] params    Properties of schema(); other keys are ignored.
     *
     * @return Whether any option is set by @p params.
     */
    bool apply(const JSONObject& params);

    /** Sets up @p anonymizer with these options. */
    void configure(MNEANONYMIZE::FiffAnonymizer& anonymizer) const;

    /** @return What is wrong with the options, e.g. a measurement date that names no day; nothing is written then. */
    [[nodiscard]] std::vector<std::string> errors() const;

    /** @return The JSON Schema of the properties of the options, without defaults, so a partial update is possible. */
    [[nodiscard]] static JSONObject schema();

    bool operator==(const AnonymizeOptions& other) const = default;
};

} // namespace mne

#endif // MNE_ANONYMIZE_OPTIONS_H
