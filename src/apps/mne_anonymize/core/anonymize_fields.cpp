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

/** @return The date of an ID as utc_text(); "none" for MNE's placeholder of an unknown date (0 s, 2^31 - 1 us). */
std::string id_time_text(const FIFFId& id)
{
    return id.time.secs == 0 && id.time.usecs == 2147483647 ? std::string("none") : utc_text(id.time.secs);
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
        if (*secs == 0 && tag.size() >= 2 * sizeof(std::int32_t)) {
            std::int32_t usecs = 0;
            std::memcpy(&usecs, static_cast<const std::byte*>(tag.data()) + sizeof(std::int32_t), sizeof(usecs));
            if (usecs == 2147483647) {
                return "none";
            }
        }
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
                                                       field("file.references", "File", "Other parts (split recording)"),
                                                       field("source_space.subject", "Source space", "FreeSurfer subject"),
                                                       field("mne.working_dir", "MNE environment", "Working directory"),
                                                       field("mne.command_line", "MNE environment", "Command line"),
                                                       field("mne.parent_files", "MNE environment", "Files the solution was computed from")};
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
    callbacks.censoredTag = [this](std::int32_t block, const FIFFTag& before, const FIFFTag* after) {
        record(block, before, after);
    };
    return callbacks;
}

//=============================================================================================================

void AnonymizeFieldRecorder::record(std::int32_t block, const FIFFTag& before, const FIFFTag* after)
{
    // A tag that is not written shows as removed
    const auto text = [after](const auto& show) {
        return after != nullptr ? show(*after) : std::string("removed");
    };
    const auto afterText = [&text]() {
        return text([](const FIFFTag& tag) { return text_of(tag); });
    };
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
            add("file.mac", in.toMachidString(), text([](const FIFFTag& tag) { return tag.to_fiff_id().toMachidString(); }));
            add("file.id_time", id_time_text(in), text([](const FIFFTag& tag) { return id_time_text(tag.to_fiff_id()); }));
            return;
        }
        case FIFF_MEAS_DATE:
            add(block == FIFFB_MEAS_INFO ? "measurement.date" : "measurement.other_dates", date_text(before), text([](const FIFFTag& tag) { return date_text(tag); }));
            return;
        case FIFF_COMMENT:
            add("measurement.description", text_of(before), afterText());
            return;
        case FIFF_EXPERIMENTER:
            add("measurement.experimenter", text_of(before), afterText());
            return;
        case FIFF_UTC_OFFSET:
            add("measurement.utc_offset", text_of(before), afterText());
            return;
        case FIFF_SUBJ_ID:
            add("subject.id", int_text(before), text([](const FIFFTag& tag) { return int_text(tag); }));
            return;
        case FIFF_SUBJ_FIRST_NAME:
            add("subject.first_name", text_of(before), afterText());
            return;
        case FIFF_SUBJ_MIDDLE_NAME:
            add("subject.middle_name", text_of(before), afterText());
            return;
        case FIFF_SUBJ_LAST_NAME:
            add("subject.last_name", text_of(before), afterText());
            return;
        case FIFF_SUBJ_BIRTH_DAY: {
            const auto julian = [](const FIFFTag& tag) {
                const std::optional<std::int32_t> day = first_value<std::int32_t>(tag, FIFFT_JULIAN);
                return day ? julian_text(*day) : std::string("?");
            };
            add("subject.birthday", julian(before), text(julian));
            return;
        }
        case FIFF_SUBJ_SEX: {
            const auto sex = [](const FIFFTag& tag) {
                const std::optional<std::int32_t> code = first_value<std::int32_t>(tag, FIFFT_INT);
                return code ? sex_text(*code) : std::string("?");
            };
            add("subject.sex", sex(before), text(sex));
            return;
        }
        case FIFF_SUBJ_HAND: {
            const auto hand = [](const FIFFTag& tag) {
                const std::optional<std::int32_t> code = first_value<std::int32_t>(tag, FIFFT_INT);
                return code ? hand_text(*code) : std::string("?");
            };
            add("subject.hand", hand(before), text(hand));
            return;
        }
        case FIFF_SUBJ_WEIGHT:
            add("subject.weight", float_text(before), text([](const FIFFTag& tag) { return float_text(tag); }));
            return;
        case FIFF_SUBJ_HEIGHT:
            add("subject.height", float_text(before), text([](const FIFFTag& tag) { return float_text(tag); }));
            return;
        case FIFF_SUBJ_COMMENT:
            add("subject.comment", text_of(before), afterText());
            return;
        case FIFF_SUBJ_HIS_ID:
            // In a source space it names the FreeSurfer subject, not a hospital ID
            add(block == FIFFB_MNE_SOURCE_SPACE ? "source_space.subject" : "subject.his_id", text_of(before), afterText());
            return;
        case FIFF_PROJ_ID:
            add("project.id", int_text(before), text([](const FIFFTag& tag) { return int_text(tag); }));
            return;
        case FIFF_PROJ_NAME:
            add("project.name", text_of(before), afterText());
            return;
        case FIFF_PROJ_AIM:
            add("project.aim", text_of(before), afterText());
            return;
        case FIFF_PROJ_PERSONS:
            add("project.persons", text_of(before), afterText());
            return;
        case FIFF_PROJ_COMMENT:
            add("project.comment", text_of(before), afterText());
            return;
        case FIFF_DEVICE_SERIAL:
            add("device.serial", text_of(before), afterText());
            return;
        case FIFF_DEVICE_SITE:
            add("device.site", text_of(before), afterText());
            return;
        case kFiffOrigFileGuid:
            add("device.helium_guid", text_of(before), afterText());
            return;
        case FIFF_REF_FILE_NAME:
            add("file.references", text_of(before), afterText());
            return;
        case FIFF_MNE_ENV_WORKING_DIR:
            add("mne.working_dir", text_of(before), afterText());
            return;
        case FIFF_MNE_ENV_COMMAND_LINE:
            add("mne.command_line", text_of(before), afterText());
            return;
        case FIFF_MNE_FILE_NAME:
            add("mne.parent_files", text_of(before), afterText());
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
