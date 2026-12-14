//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_participants.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of read_participants().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bids_participants.h"

#include <mne/base/log.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cctype>
#include <cmath>
#include <ctime>
#include <format>
#include <fstream>
#include <optional>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

using Microseconds = std::chrono::sys_time<std::chrono::microseconds>;

//=============================================================================================================
/**
 * An integer of exactly @p digits digits at @p at; the position moves past it.
 */
std::optional<int> digits_at(std::string_view text, std::size_t& at, std::size_t digits)
{
    if (at + digits > text.size()) {
        return std::nullopt;
    }
    int value = 0;
    for (std::size_t k = 0; k < digits; ++k) {
        const char c = text[at + k];
        if (!std::isdigit(static_cast<unsigned char>(c))) {
            return std::nullopt;
        }
        value = value * 10 + (c - '0');
    }
    at += digits;
    return value;
}

//=============================================================================================================
/**
 * datetime.fromisoformat(value).astimezone(UTC) of an ISO 8601 time: YYYY-MM-DD, then optionally T or a space and
 * HH:MM[:SS[.ffffff]], then optionally Z or +-HH:MM; without a time zone the local time of this computer.
 */
std::optional<Microseconds> iso_time(std::string_view text)
{
    text = mne::trimmed(text);
    std::size_t at = 0;
    const std::optional<int> year = digits_at(text, at, 4);
    if (!year || at >= text.size() || text[at++] != '-') {
        return std::nullopt;
    }
    const std::optional<int> month = digits_at(text, at, 2);
    if (!month || at >= text.size() || text[at++] != '-') {
        return std::nullopt;
    }
    const std::optional<int> day = digits_at(text, at, 2);
    if (!day) {
        return std::nullopt;
    }
    int hour = 0;
    int minute = 0;
    int second = 0;
    long micro = 0;
    if (at < text.size() && (text[at] == 'T' || text[at] == ' ')) {
        ++at;
        const std::optional<int> h = digits_at(text, at, 2);
        if (!h || at >= text.size() || text[at++] != ':') {
            return std::nullopt;
        }
        const std::optional<int> m = digits_at(text, at, 2);
        if (!m) {
            return std::nullopt;
        }
        hour = *h;
        minute = *m;
        if (at < text.size() && text[at] == ':') {
            ++at;
            const std::optional<int> s = digits_at(text, at, 2);
            if (!s) {
                return std::nullopt;
            }
            second = *s;
            if (at < text.size() && (text[at] == '.' || text[at] == ',')) {
                ++at;
                std::size_t count = 0;
                while (at < text.size() && std::isdigit(static_cast<unsigned char>(text[at]))) {
                    if (count < 6) {
                        micro = micro * 10 + (text[at] - '0');
                    }
                    ++count;
                    ++at;
                }
                if (count == 0) {
                    return std::nullopt;
                }
                for (std::size_t k = count; k < 6; ++k) {
                    micro *= 10;
                }
            }
        }
    }
    const std::chrono::year_month_day date{std::chrono::year(*year), std::chrono::month(static_cast<unsigned>(*month)), std::chrono::day(static_cast<unsigned>(*day))};
    if (!date.ok() || hour > 23 || minute > 59 || second > 59) {
        return std::nullopt;
    }
    const Microseconds wall = std::chrono::sys_days(date) + std::chrono::hours(hour) + std::chrono::minutes(minute) + std::chrono::seconds(second) + std::chrono::microseconds(micro);
    if (at == text.size()) {
        // A naive time is local time (MNE-BIDS's _convert_dt_to_utc)
        std::tm local{};
        local.tm_year = *year - 1900;
        local.tm_mon = *month - 1;
        local.tm_mday = *day;
        local.tm_hour = hour;
        local.tm_min = minute;
        local.tm_sec = second;
        local.tm_isdst = -1;
        const std::time_t seconds = std::mktime(&local);
        if (seconds == static_cast<std::time_t>(-1)) {
            return std::nullopt;
        }
        return Microseconds(std::chrono::seconds(seconds)) + std::chrono::microseconds(micro);
    }
    if (text[at] == 'Z' && at + 1 == text.size()) {
        return wall;
    }
    if (text[at] != '+' && text[at] != '-') {
        return std::nullopt;
    }
    const int sign = text[at++] == '-' ? -1 : 1;
    const std::optional<int> offsetHours = digits_at(text, at, 2);
    if (!offsetHours) {
        return std::nullopt;
    }
    int offsetMinutes = 0;
    if (at < text.size()) {
        if (text[at] == ':') {
            ++at;
        }
        const std::optional<int> m = digits_at(text, at, 2);
        if (!m || at != text.size()) {
            return std::nullopt;
        }
        offsetMinutes = *m;
    }
    return wall - sign * (std::chrono::hours(*offsetHours) + std::chrono::minutes(offsetMinutes));
}

//=============================================================================================================
/**
 * mne_bids' _typed: n/a is none, acq_time a time, age, height and weight finite numbers; what cannot be parsed stays
 * text.
 */
BIDSParticipantValue typed(std::string_view column, const std::string& value)
{
    if (value == "n/a") {
        return std::monostate{};
    }
    if (column == "acq_time") {
        if (const std::optional<Microseconds> time = iso_time(value)) {
            return *time;
        }
    } else if (column == "age" || column == "height" || column == "weight") {
        if (const std::optional<double> number = mne::to_double(value); number && std::isfinite(*number)) {
            return *number;
        }
    }
    return value;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<std::map<std::string, BIDSParticipant, std::less<>>> mne::read_participants(const std::filesystem::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return std::unexpected(Error(ErrorCode::Io, std::format("read_participants: cannot read {}", mne::utf8_from_path(path))));
    }
    std::vector<std::string> headers;
    std::vector<std::vector<std::string>> rows;
    for (std::string line; std::getline(file, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (headers.empty() && line.starts_with("\xEF\xBB\xBF")) {
            line.erase(0, 3); // the UTF-8 byte order mark (utf-8-sig)
        }
        if (line.empty()) {
            continue;
        }
        std::vector<std::string> fields;
        std::istringstream cells(line);
        for (std::string cell; std::getline(cells, cell, '\t');) {
            fields.push_back(cell);
        }
        if (line.back() == '\t') {
            fields.emplace_back();
        }
        (headers.empty() ? headers : rows.emplace_back()) = std::move(fields);
    }
    const auto key = std::ranges::find(headers, "participant_id");
    if (key == headers.end()) {
        return std::unexpected(Error(ErrorCode::Format, std::format("read_participants: {} has no participant_id column", mne::utf8_from_path(path))));
    }
    const std::size_t keyColumn = static_cast<std::size_t>(std::distance(headers.begin(), key));
    std::map<std::string, BIDSParticipant, std::less<>> participants;
    std::map<std::string, bool, std::less<>> seen; // participant_id -> already read
    for (const std::vector<std::string>& row : rows) {
        if (row.size() != headers.size()) {
            return std::unexpected(Error(ErrorCode::Format, std::format("read_participants: a row of {} has {} values for {} columns", mne::utf8_from_path(path), row.size(), headers.size())));
        }
        const std::string& id = row[keyColumn];
        if (seen.contains(id)) {
            mne::Log::warning("read_participants: duplicate participant_id {} in {}; keeping the first row", id, mne::utf8_from_path(path));
            continue;
        }
        seen[id] = true;
        const std::string subject = id.starts_with("sub-") ? id.substr(4) : id;
        if (participants.contains(subject)) {
            mne::Log::warning("read_participants: duplicate subject {} in {}; preferring the sub- prefix", subject, mne::utf8_from_path(path));
            if (!id.starts_with("sub-")) {
                continue;
            }
        }
        BIDSParticipant participant;
        for (std::size_t c = 0; c < headers.size(); ++c) {
            participant[headers[c]] = typed(headers[c], row[c]);
        }
        participants[subject] = std::move(participant);
    }
    return participants;
}
