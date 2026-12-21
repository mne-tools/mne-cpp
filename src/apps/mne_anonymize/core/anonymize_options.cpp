//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     anonymize_options.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnonymizeOptions definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "anonymize_options.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <regex>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

// A shift of more days moves any date out of the dates a FIFF file holds (seconds since 1970 as a 32-bit integer)
constexpr int kMaximumDays = 49'710;

// The first and last day a FIFF file holds at 00:00:00 UTC: 1901-12-14 and 2038-01-19
constexpr int kFirstFiffDay = -24'855;
constexpr int kLastFiffDay = 24'855;

JSONObject boolean_option(const char* title, const char* description)
{
    return JSONObject{{"type", "boolean"}, {"title", title}, {"description", description}};
}

JSONObject text_option(const char* title, const char* description)
{
    return JSONObject{{"type", "string"}, {"title", title}, {"description", description}};
}

JSONObject days_option(const char* title, const char* description)
{
    return JSONObject{{"type", "integer"}, {"title", title}, {"description", description}, {"minimum", -kMaximumDays}, {"maximum", kMaximumDays}, {"x-unit", "d"}};
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::chrono::year_month_day mne::parse_anonymize_date(std::string_view text)
{
    static const std::regex iso("^(-?\\d{4})-(\\d{2})-(\\d{2})$");
    static const std::regex digits("^(\\d{2})(\\d{2})(\\d{4})$");
    const std::string value(text);
    std::smatch match;
    if (std::regex_match(value, match, iso)) {
        return std::chrono::year_month_day{std::chrono::year{std::stoi(match[1].str())}, std::chrono::month{static_cast<unsigned>(std::stoi(match[2].str()))},
                                           std::chrono::day{static_cast<unsigned>(std::stoi(match[3].str()))}};
    }
    if (std::regex_match(value, match, digits)) {
        return std::chrono::year_month_day{std::chrono::year{std::stoi(match[3].str())}, std::chrono::month{static_cast<unsigned>(std::stoi(match[2].str()))},
                                           std::chrono::day{static_cast<unsigned>(std::stoi(match[1].str()))}};
    }
    return std::chrono::year_month_day{std::chrono::year{0}, std::chrono::month{0}, std::chrono::day{0}};
}

//=============================================================================================================

std::string mne::anonymize_date_text(const std::chrono::year_month_day& date)
{
    return std::format("{:04}-{:02}-{:02}", static_cast<int>(date.year()), static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()));
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject AnonymizeOptions::to_json() const
{
    return JSONObject{{"measurement_date", measurement_date},
                      {"shift_measurement_date", shift_measurement_date},
                      {"measurement_date_offset", measurement_date_offset},
                      {"his_id", his_id},
                      {"keep_his_id", keep_his_id},
                      {"keep_sex", keep_sex},
                      {"keep_hand", keep_hand},
                      {"keep_mne_environment", keep_mne_environment},
                      {"source_space_subject", source_space_subject},
                      {"verbose", verbose}};
}

//=============================================================================================================

bool AnonymizeOptions::apply(const JSONObject& params)
{
    bool any = false;
    const auto flag = [&](const char* key, bool& value) {
        if (params.contains(key)) {
            value = params[key].to_bool(value);
            any = true;
        }
    };
    const auto text = [&](const char* key, std::string& value) {
        if (params.contains(key)) {
            value = params[key].to_std_string();
            any = true;
        }
    };
    const auto days = [&](const char* key, int& value) {
        if (params.contains(key)) {
            value = params[key].to_int(value);
            any = true;
        }
    };
    text("measurement_date", measurement_date);
    flag("shift_measurement_date", shift_measurement_date);
    days("measurement_date_offset", measurement_date_offset);
    text("his_id", his_id);
    flag("keep_his_id", keep_his_id);
    flag("keep_sex", keep_sex);
    flag("keep_hand", keep_hand);
    flag("keep_mne_environment", keep_mne_environment);
    text("source_space_subject", source_space_subject);
    flag("verbose", verbose);
    return any;
}

//=============================================================================================================

void AnonymizeOptions::configure(MNEANONYMIZE::FiffAnonymizer& anonymizer) const
{
    anonymizer.setMeasurementDate(parse_anonymize_date(measurement_date));
    anonymizer.setUseMeasurementDateOffset(shift_measurement_date);
    anonymizer.setMeasurementDateOffset(measurement_date_offset);
    anonymizer.setSubjectHisId(his_id);
    anonymizer.setKeepHisId(keep_his_id);
    anonymizer.setKeepSex(keep_sex);
    anonymizer.setKeepHand(keep_hand);
    anonymizer.setKeepMNEEnvironment(keep_mne_environment);
    anonymizer.setSourceSpaceSubject(source_space_subject);
    anonymizer.setVerboseMode(verbose);
}

//=============================================================================================================

std::vector<std::string> AnonymizeOptions::errors() const
{
    std::vector<std::string> found;
    if (shift_measurement_date) {
        if (measurement_date_offset < -kMaximumDays || measurement_date_offset > kMaximumDays) {
            found.push_back(std::format("The measurement date offset {} days moves every date out of the dates a FIFF file holds; give at most {} days.", measurement_date_offset, kMaximumDays));
        }
    } else {
        const std::chrono::year_month_day date = parse_anonymize_date(measurement_date);
        if (!date.ok() || date.year() == std::chrono::year{0}) {
            found.push_back(std::format("The measurement date '{}' names no day; give it as YYYY-MM-DD or DDMMYYYY.", measurement_date));
        } else if (const int day = std::chrono::sys_days{date}.time_since_epoch().count(); day < kFirstFiffDay || day > kLastFiffDay) {
            found.push_back(std::format("The measurement date {} is not a date a FIFF file holds; give a day from 1901-12-14 to 2038-01-19.", anonymize_date_text(date)));
        }
    }
    if (source_space_subject.find_first_of("/\\") != std::string::npos) {
        found.push_back(std::format("The FreeSurfer subject '{}' names a folder of the subjects directory and cannot contain a folder separator.", source_space_subject));
    }
    return found;
}

//=============================================================================================================

JSONObject AnonymizeOptions::schema()
{
    return JSONObject{
        {"measurement_date", text_option("Measurement date", "The day the measurement date moves to, at 00:00:00 UTC, YYYY-MM-DD or DDMMYYYY; every other date (IDs, birthday, helium info, processing history, annotations) moves by the same time span, so the age is kept. 2000-01-01 by default, as MNE-Python's anonymize_info (--measurement_date).")},
        {"shift_measurement_date", boolean_option("Shift by days", "Shift every date back by measurement_date_offset days instead, as MNE-Python's daysback (--measurement_date_offset).")},
        {"measurement_date_offset", days_option("Days back", "Days every date is shifted back, keeping the time of day in UTC and the age.")},
        {"his_id", text_option("Hospital ID", "The subject's ID in the hospital information system written; 0 by default, as MNE-Python (--his).")},
        {"keep_his_id", boolean_option("Keep the hospital ID", "Keep the subject's ID in the hospital information system (MNE-Python's keep_his, --keep_his his_id).")},
        {"keep_sex", boolean_option("Keep the sex", "Keep the subject's sex (MNE-Python's keep_his, --keep_his sex).")},
        {"keep_hand", boolean_option("Keep the handedness", "Keep the subject's handedness (MNE-Python's keep_his, --keep_his hand).")},
        {"keep_mne_environment", boolean_option("Keep the MNE environment", "Keep the working directory and command line of the MNE tools that wrote the file and the paths of the files a forward or inverse solution was computed from, which may name people (--keep_mne_environment).")},
        {"source_space_subject", text_option("FreeSurfer subject", "The FreeSurfer subject written into the source spaces of forward and inverse solutions; it names the subject's folder of the subjects directory, which must be renamed alike. Empty keeps it, as MNE-Python (--source_space_subject).")},
        {"verbose", boolean_option("Verbose", "Log every field changed (--verbose).")}};
}
