//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     anonymize_fields.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnonymizeField and AnonymizeFieldRecorder definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "anonymize_fields.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <optional>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr std::int64_t kJulianDayOfEpoch = 2440588;
constexpr fiff_int_t kFiffOrigFileGuid = 158;

AnonymizeField field(const char* id, const char* group, const char* label)
{
    AnonymizeField made;
    made.id = id;
    made.group = group;
    made.label = label;
    return made;
}

/** @return The first value of a tag of the FIFF data type @p type. */
template<typename T>
std::optional<T> first_value(const FIFFTag& tag, fiff_int_t type)
{
    if (tag.is_matrix() || tag.data_type() != type || tag.size() < sizeof(T)) {
        return std::nullopt;
    }
    T value{};
    std::memcpy(&value, tag.data(), sizeof(T));
    return value;
}

/** @return The text of a tag up to its first zero; bytes that are no UTF-8 as '?'. */
std::string text_of(const FIFFTag& tag)
{
    const auto* data = reinterpret_cast<const char*>(tag.data());
    std::string text(data, static_cast<std::size_t>(std::find(data, data + tag.size(), '\0') - data));
    std::size_t i = 0;
    while (i < text.size()) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t length = lead < 0x80 ? 1 : (lead >= 0xC2 && lead <= 0xDF ? 2 : (lead >= 0xE0 && lead <= 0xEF ? 3 : (lead >= 0xF0 && lead <= 0xF4 ? 4 : 0)));
        bool valid = length > 0 && i + length <= text.size();
        for (std::size_t k = 1; valid && k < length; ++k) {
            valid = (static_cast<unsigned char>(text[i + k]) & 0xC0) == 0x80;
        }
        if (!valid) {
            text[i] = '?';
            ++i;
            continue;
        }
        i += length;
    }
    return text;
}

/** @return Seconds since the epoch as an ISO date and time in UTC. */
std::string utc_text(std::int64_t secs)
{
    const std::chrono::sys_seconds time{std::chrono::seconds{secs}};
    return std::format("{:%Y-%m-%d %H:%M:%S} UTC", time);
}

/** @return A Julian day number as an ISO date. */
std::string julian_text(std::int64_t julian)
{
    const std::chrono::year_month_day date{std::chrono::sys_days{std::chrono::days{julian - kJulianDayOfEpoch}}};
    return std::format("{:04}-{:02}-{:02}", static_cast<int>(date.year()), static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()));
}

std::string sex_text(std::int32_t code)
{
    switch (code) {
        case 0:
            return "unknown";
        case 1:
            return "male";
        case 2:
            return "female";
        default:
            return std::format("code {}", code);
    }
}

std::string hand_text(std::int32_t code)
{
    switch (code) {
        case 0:
            return "unknown";
        case 1:
            return "right";
        case 2:
            return "left";
        case 3:
            return "ambidextrous";
        default:
            return std::format("code {}", code);
    }
}

std::string int_text(const FIFFTag& tag)
{
    const std::optional<std::int32_t> value = first_value<std::int32_t>(tag, FIFFT_INT);
    return value ? std::to_string(*value) : std::string("?");
}

std::string float_text(const FIFFTag& tag)
{
    const std::optional<float> value = first_value<float>(tag, FIFFT_FLOAT);
    return value ? std::format("{:g}", static_cast<double>(*value)) : std::string("?");
}

/** @return A measurement date tag, [secs, usecs] as integers or (in annotations) as doubles, in UTC. */
std::string date_text(const FIFFTag& tag)
{
    if (const std::optional<std::int32_t> secs = first_value<std::int32_t>(tag, FIFFT_INT)) {
        return utc_text(*secs);
    }
    if (const std::optional<double> secs = first_value<double>(tag, FIFFT_DOUBLE)) {
        return utc_text(static_cast<std::int64_t>(std::floor(*secs)));
    }
    return "?";
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

const std::vector<AnonymizeField>& mne::anonymize_field_catalogue()
{
    static const std::vector<AnonymizeField> catalogue{field("file.mac", "File", "MAC address"),
                                                       field("file.id_time", "File", "Time of the file IDs"),
                                                       field("measurement.date", "Measurement", "Measurement date"),
                                                       field("measurement.other_dates", "Measurement", "Other dates (helium, annotations)"),
                                                       field("measurement.utc_offset", "Measurement", "UTC offset"),
                                                       field("measurement.description", "Measurement", "Description"),
                                                       field("measurement.experimenter", "Measurement", "Experimenter"),
                                                       field("subject.id", "Subject", "Subject ID"),
                                                       field("subject.his_id", "Subject", "Hospital ID"),
                                                       field("subject.first_name", "Subject", "First name"),
                                                       field("subject.middle_name", "Subject", "Middle name"),
                                                       field("subject.last_name", "Subject", "Last name"),
                                                       field("subject.birthday", "Subject", "Birthday"),
                                                       field("subject.sex", "Subject", "Sex"),
                                                       field("subject.hand", "Subject", "Handedness"),
                                                       field("subject.weight", "Subject", "Weight"),
                                                       field("subject.height", "Subject", "Height"),
                                                       field("subject.comment", "Subject", "Comment"),
                                                       field("project.id", "Project", "Project ID"),
                                                       field("project.name", "Project", "Project name"),
                                                       field("project.aim", "Project", "Aim"),
                                                       field("project.persons", "Project", "Persons"),
                                                       field("project.comment", "Project", "Comment"),
                                                       field("device.serial", "Device", "Serial number"),
                                                       field("device.site", "Device", "Site"),
                                                       field("device.helium_guid", "Device", "Original file GUID (helium)"),
                                                       field("mne.working_dir", "MNE environment", "Working directory"),
                                                       field("mne.command_line", "MNE environment", "Command line")};
    return catalogue;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject AnonymizeField::to_json() const
{
    return JSONObject{{"id", id}, {"group", group}, {"label", label}, {"before", before}, {"after", after}, {"count", count}, {"changed", changed}};
}

//=============================================================================================================

MNEANONYMIZE::FiffAnonymizerCallbacks AnonymizeFieldRecorder::callbacks()
{
    MNEANONYMIZE::FiffAnonymizerCallbacks callbacks;
    callbacks.readingIdFileVersion = [this](double version) {
        m_version = version;
    };
    callbacks.mriDataFoundInFile = [this](bool found) {
        m_mri = m_mri || found;
    };
    callbacks.censoredTag = [this](std::int32_t block, const FIFFTag& before, const FIFFTag& after) {
        record(block, before, after);
    };
    return callbacks;
}

//=============================================================================================================

void AnonymizeFieldRecorder::record(std::int32_t block, const FIFFTag& before, const FIFFTag& after)
{
    switch (before.kind) {
        case FIFF_FILE_ID:
        case FIFF_BLOCK_ID:
        case FIFF_PARENT_FILE_ID:
        case FIFF_PARENT_BLOCK_ID:
        case FIFF_REF_FILE_ID:
        case FIFF_REF_BLOCK_ID: {
            if (before.data_type() != FIFFT_ID_STRUCT) {
                return;
            }
            const FIFFId in = before.to_fiff_id();
            const FIFFId out = after.to_fiff_id();
            add("file.mac", in.toMachidString(), out.toMachidString());
            add("file.id_time", utc_text(in.time.secs), utc_text(out.time.secs));
            return;
        }
        case FIFF_MEAS_DATE:
            add(block == FIFFB_MEAS_INFO ? "measurement.date" : "measurement.other_dates", date_text(before), date_text(after));
            return;
        case FIFF_COMMENT:
            // Only the description of the measurement is replaced
            if (block == FIFFB_MEAS_INFO) {
                add("measurement.description", text_of(before), text_of(after));
            }
            return;
        case FIFF_EXPERIMENTER:
            add("measurement.experimenter", text_of(before), text_of(after));
            return;
        case FIFF_UTC_OFFSET:
            // Not written
            add("measurement.utc_offset", text_of(before), "removed");
            return;
        case FIFF_SUBJ_ID:
            add("subject.id", int_text(before), int_text(after));
            return;
        case FIFF_SUBJ_FIRST_NAME:
            add("subject.first_name", text_of(before), text_of(after));
            return;
        case FIFF_SUBJ_MIDDLE_NAME:
            add("subject.middle_name", text_of(before), text_of(after));
            return;
        case FIFF_SUBJ_LAST_NAME:
            add("subject.last_name", text_of(before), text_of(after));
            return;
        case FIFF_SUBJ_BIRTH_DAY: {
            const std::optional<std::int32_t> in = first_value<std::int32_t>(before, FIFFT_JULIAN);
            const std::optional<std::int32_t> out = first_value<std::int32_t>(after, FIFFT_JULIAN);
            add("subject.birthday", in ? julian_text(*in) : std::string("?"), out ? julian_text(*out) : std::string("?"));
            return;
        }
        case FIFF_SUBJ_SEX: {
            const std::optional<std::int32_t> in = first_value<std::int32_t>(before, FIFFT_INT);
            const std::optional<std::int32_t> out = first_value<std::int32_t>(after, FIFFT_INT);
            add("subject.sex", in ? sex_text(*in) : std::string("?"), out ? sex_text(*out) : std::string("?"));
            return;
        }
        case FIFF_SUBJ_HAND: {
            const std::optional<std::int32_t> in = first_value<std::int32_t>(before, FIFFT_INT);
            const std::optional<std::int32_t> out = first_value<std::int32_t>(after, FIFFT_INT);
            add("subject.hand", in ? hand_text(*in) : std::string("?"), out ? hand_text(*out) : std::string("?"));
            return;
        }
        case FIFF_SUBJ_WEIGHT:
            add("subject.weight", float_text(before), float_text(after));
            return;
        case FIFF_SUBJ_HEIGHT:
            add("subject.height", float_text(before), float_text(after));
            return;
        case FIFF_SUBJ_COMMENT:
            add("subject.comment", text_of(before), text_of(after));
            return;
        case FIFF_SUBJ_HIS_ID:
            add("subject.his_id", text_of(before), text_of(after));
            return;
        case FIFF_PROJ_ID:
            add("project.id", int_text(before), int_text(after));
            return;
        case FIFF_PROJ_NAME:
            add("project.name", text_of(before), text_of(after));
            return;
        case FIFF_PROJ_AIM:
            add("project.aim", text_of(before), text_of(after));
            return;
        case FIFF_PROJ_PERSONS:
            add("project.persons", text_of(before), text_of(after));
            return;
        case FIFF_PROJ_COMMENT:
            add("project.comment", text_of(before), text_of(after));
            return;
        case FIFF_DEVICE_SERIAL:
            add("device.serial", text_of(before), text_of(after));
            return;
        case FIFF_DEVICE_SITE:
            add("device.site", text_of(before), text_of(after));
            return;
        case kFiffOrigFileGuid:
            add("device.helium_guid", text_of(before), text_of(after));
            return;
        case FIFF_MNE_ENV_WORKING_DIR:
            add("mne.working_dir", text_of(before), text_of(after));
            return;
        case FIFF_MNE_ENV_COMMAND_LINE:
            add("mne.command_line", text_of(before), text_of(after));
            return;
        default:
            return;
    }
}

//=============================================================================================================

void AnonymizeFieldRecorder::add(std::string_view id, std::string before, std::string after)
{
    auto found = std::ranges::find(m_fields, id, &AnonymizeField::id);
    if (found == m_fields.end()) {
        const std::vector<AnonymizeField>& catalogue = anonymize_field_catalogue();
        const auto known = std::ranges::find(catalogue, id, &AnonymizeField::id);
        m_fields.push_back(known != catalogue.end() ? *known : field(std::string(id).c_str(), "Other", std::string(id).c_str()));
        found = m_fields.end() - 1;
        found->before = before;
        found->after = after;
    }
    ++found->count;
    if (before != after) {
        ++found->changed;
        // The first value that changes is the one shown, e.g. of the file ID rather than of an unchanged block ID
        if (found->before == found->after) {
            found->before = std::move(before);
            found->after = std::move(after);
        }
    }
}

//=============================================================================================================

std::vector<AnonymizeField> AnonymizeFieldRecorder::fields() const
{
    std::vector<AnonymizeField> ordered = m_fields;
    const std::vector<AnonymizeField>& catalogue = anonymize_field_catalogue();
    const auto rank = [&catalogue](const AnonymizeField& item) {
        return std::ranges::find(catalogue, item.id, &AnonymizeField::id) - catalogue.begin();
    };
    std::ranges::stable_sort(ordered, {}, rank);
    return ordered;
}
