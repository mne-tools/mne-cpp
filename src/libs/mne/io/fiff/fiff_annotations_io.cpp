//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fiff_annotations_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Annotation files (-annot.fif, MNE text, MNE CSV, JSON), annotations in a recording, and the JSON helpers of
 *           their extras (mne/annotations.py: Annotations.save, read_annotations, _write_annotations_txt,
 *           _read_annotations_txt, _write_annotations_csv, _read_annotations_csv; mne/io/base.py: set_annotations).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fiff_annotations_io.h"

#include "fiff_annotations_json.h"
#include "fiff_stream.h"
#include <mne/base/byte_stream.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <format>
#include <iterator>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using mne::ErrorCode;
using mne::Expected;
using mne::fail;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

using Microseconds = TimedAnnotations::Time;

/** The columns every annotation file has. */
constexpr std::array<std::string_view, 4> kColumns{"onset", "duration", "description", "ch_names"};

std::string lower_name(const std::filesystem::path& path)
{
    return mne::to_lower(mne::utf8_from_path(path.filename()));
}

//=============================================================================================================
/** @return @p value as Python's repr() writes a float, as numpy.savetxt and pandas.to_csv write them (e.g. "10.0", "1e-05"). */
std::string python_float(double value)
{
    if (std::isnan(value)) {
        return "nan";
    }
    if (std::isinf(value)) {
        return value < 0.0 ? "-inf" : "inf";
    }
    if (value == 0.0) {
        return std::signbit(value) ? "-0.0" : "0.0";
    }
    std::array<char, 64> buffer{};
    const std::to_chars_result result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), std::abs(value), std::chars_format::scientific);
    const std::string_view text(buffer.data(), static_cast<std::size_t>(result.ptr - buffer.data()));
    const std::size_t e = text.find('e');
    std::string digits;
    for (const char c : text.substr(0, e)) {
        if (c != '.') {
            digits += c;
        }
    }
    int exponent = 0;
    std::from_chars(text.data() + e + (text[e + 1] == '+' ? 2 : 1), text.data() + text.size(), exponent);
    std::string out = value < 0.0 ? "-" : "";
    // Python switches to the exponent form below 1e-4 and from 1e16 on
    if (exponent < -4 || exponent >= 16) {
        out += digits.substr(0, 1);
        if (digits.size() > 1) {
            out += "." + digits.substr(1);
        }
        out += std::format("e{}{:02}", exponent < 0 ? '-' : '+', std::abs(exponent));
    } else if (exponent >= 0) {
        const auto whole = static_cast<std::size_t>(exponent) + 1;
        if (digits.size() <= whole) {
            out += digits + std::string(whole - digits.size(), '0') + ".0";
        } else {
            out += digits.substr(0, whole) + "." + digits.substr(whole);
        }
    } else {
        out += "0." + std::string(static_cast<std::size_t>(-exponent - 1), '0') + digits;
    }
    return out;
}

//=============================================================================================================
/** @return @p time as "YYYY-MM-DD hh:mm:ss" followed by @p decimals digits of the second (0, 3 or 6). */
std::string format_date(Microseconds time, int decimals)
{
    const auto day = std::chrono::floor<std::chrono::days>(time);
    const std::chrono::year_month_day date{day};
    const std::chrono::hh_mm_ss clock{time - day};
    std::string text = std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                                   static_cast<unsigned>(date.day()), clock.hours().count(), clock.minutes().count(), clock.seconds().count());
    const std::int64_t fraction = clock.subseconds().count();
    if (decimals == 6) {
        text += std::format(".{:06}", fraction);
    } else if (decimals == 3) {
        text += std::format(".{:03}", fraction / 1000);
    }
    return text;
}

//=============================================================================================================
/**
 * @return Nanoseconds since 1970-01-01 UTC of "YYYY-MM-DD hh:mm:ss[.fraction]" ('T' also separates date and time;
 *         a trailing 'Z' or +hh:mm offset is applied), or nothing.
 */
std::optional<std::int64_t> parse_date(std::string_view text)
{
    text = mne::trimmed(text);
    const auto number = [&](std::size_t at, std::size_t count) -> std::optional<int> {
        int value = 0;
        if (at + count > text.size()) {
            return std::nullopt;
        }
        for (std::size_t i = at; i < at + count; ++i) {
            if (text[i] < '0' || text[i] > '9') {
                return std::nullopt;
            }
            value = value * 10 + (text[i] - '0');
        }
        return value;
    };
    const std::optional<int> year = number(0, 4);
    const std::optional<int> month = number(5, 2);
    const std::optional<int> day = number(8, 2);
    const std::optional<int> hour = number(11, 2);
    const std::optional<int> minute = number(14, 2);
    const std::optional<int> second = number(17, 2);
    if (!year || !month || !day || !hour || !minute || !second || text[4] != '-' || text[7] != '-' || (text[10] != ' ' && text[10] != 'T') || text[13] != ':' ||
        text[16] != ':') {
        return std::nullopt;
    }
    const std::chrono::year_month_day date{std::chrono::year(*year), std::chrono::month(static_cast<unsigned>(*month)), std::chrono::day(static_cast<unsigned>(*day))};
    if (!date.ok() || *hour > 23 || *minute > 59 || *second > 60) {
        return std::nullopt;
    }
    std::int64_t nanoseconds = 0;
    std::size_t at = 19;
    if (at < text.size() && text[at] == '.') {
        std::int64_t scale = 100'000'000;
        ++at;
        const std::size_t first = at;
        for (; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at) {
            nanoseconds += scale * (text[at] - '0');
            scale /= 10;
        }
        if (at == first) {
            return std::nullopt;
        }
    }
    std::int64_t offset = 0;
    if (at < text.size() && text[at] == 'Z') {
        ++at;
    } else if (at < text.size() && (text[at] == '+' || text[at] == '-')) {
        const std::optional<int> offsetHours = number(at + 1, 2);
        const std::optional<int> offsetMinutes = number(at + 4, 2);
        if (!offsetHours || !offsetMinutes || text[at + 3] != ':') {
            return std::nullopt;
        }
        offset = (text[at] == '+' ? 1 : -1) * (std::int64_t{*offsetHours} * 3600 + *offsetMinutes * 60);
        at += 6;
    }
    if (at != text.size()) {
        return std::nullopt;
    }
    const std::int64_t days = std::chrono::sys_days(date).time_since_epoch().count();
    return ((days * 86400 + *hour * 3600 + *minute * 60 + *second) - offset) * 1'000'000'000 + nanoseconds;
}

//=============================================================================================================
/** @return @p nanoseconds since 1970 as microseconds, cut off as pandas.Timestamp.isoformat(timespec="microseconds"). */
Microseconds microseconds_of(std::int64_t nanoseconds)
{
    const std::int64_t whole = nanoseconds / 1000 - (nanoseconds % 1000 < 0 ? 1 : 0);
    return Microseconds(std::chrono::microseconds(whole));
}

//=============================================================================================================
/** @return @p names joined by ':' with ':' in a name as "{COLON}", as mne._fiff.write._safe_write_name_list. */
std::string join_names(const std::vector<std::string>& names)
{
    std::string joined;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i > 0) {
            joined += ':';
        }
        for (const char c : names[i]) {
            joined += c == ':' ? std::string_view("{COLON}") : std::string_view(&c, 1);
        }
    }
    return joined;
}

//=============================================================================================================
/** @return The names of @p text split at ':' with "{COLON}" as ':', as mne._fiff.write._safe_read_name_list. */
std::vector<std::string> split_names(std::string_view text)
{
    std::vector<std::string> names;
    if (text.empty()) {
        return names;
    }
    for (std::string& name : mne::split(text, ':')) {
        for (std::size_t at = name.find("{COLON}"); at != std::string::npos; at = name.find("{COLON}", at + 1)) {
            name.replace(at, 7, ":");
        }
        names.push_back(std::move(name));
    }
    return names;
}

//=============================================================================================================
/** @return @p value as str() writes it in Python; None as "". */
std::string extra_text(const Annotation::Extra& value)
{
    return std::visit(
        [](const auto& v) -> std::string {
            using Value = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<Value, std::monostate>) {
                return {};
            } else if constexpr (std::is_same_v<Value, bool>) {
                return v ? "True" : "False";
            } else if constexpr (std::is_same_v<Value, std::int64_t>) {
                return std::to_string(v);
            } else if constexpr (std::is_same_v<Value, double>) {
                return python_float(v);
            } else {
                return v;
            }
        },
        value);
}

//=============================================================================================================
/** @return @p text as json.dumps writes a str: quoted, ASCII only (ensure_ascii), other characters as \\uXXXX. */
std::string python_json_string(std::string_view text)
{
    std::string out = "\"";
    for (std::size_t i = 0; i < text.size();) {
        const auto byte = static_cast<unsigned char>(text[i]);
        char32_t code = byte;
        std::size_t length = 1;
        if (byte >= 0xF0 && i + 3 < text.size() + 0) {
            code = ((byte & 0x07U) << 18) | ((static_cast<unsigned char>(text[i + 1]) & 0x3FU) << 12) | ((static_cast<unsigned char>(text[i + 2]) & 0x3FU) << 6) |
                (static_cast<unsigned char>(text[i + 3]) & 0x3FU);
            length = 4;
        } else if (byte >= 0xE0 && i + 2 < text.size()) {
            code = ((byte & 0x0FU) << 12) | ((static_cast<unsigned char>(text[i + 1]) & 0x3FU) << 6) | (static_cast<unsigned char>(text[i + 2]) & 0x3FU);
            length = 3;
        } else if (byte >= 0xC0 && i + 1 < text.size()) {
            code = ((byte & 0x1FU) << 6) | (static_cast<unsigned char>(text[i + 1]) & 0x3FU);
            length = 2;
        }
        i += length;
        switch (code) {
            case U'"':
                out += "\\\"";
                break;
            case U'\\':
                out += "\\\\";
                break;
            case U'\n':
                out += "\\n";
                break;
            case U'\r':
                out += "\\r";
                break;
            case U'\t':
                out += "\\t";
                break;
            case U'\b':
                out += "\\b";
                break;
            case U'\f':
                out += "\\f";
                break;
            default:
                if (code >= 0x20 && code < 0x7F) {
                    out += static_cast<char>(code);
                } else if (code > 0xFFFF) {
                    const char32_t v = code - 0x10000;
                    out += std::format("\\u{:04x}\\u{:04x}", 0xD800 + (v >> 10), 0xDC00 + (v & 0x3FF));
                } else {
                    out += std::format("\\u{:04x}", static_cast<unsigned>(code));
                }
        }
    }
    return out + "\"";
}

//=============================================================================================================
/** @return @p value as json.dumps writes it. */
std::string python_json_value(const Annotation::Extra& value)
{
    return std::visit(
        [](const auto& v) -> std::string {
            using Value = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<Value, std::monostate>) {
                return "null";
            } else if constexpr (std::is_same_v<Value, bool>) {
                return v ? "true" : "false";
            } else if constexpr (std::is_same_v<Value, std::int64_t>) {
                return std::to_string(v);
            } else if constexpr (std::is_same_v<Value, double>) {
                return std::isnan(v) ? "NaN" : std::isinf(v) ? (v < 0.0 ? "-Infinity" : "Infinity")
                                                             : python_float(v);
            } else {
                return python_json_string(v);
            }
        },
        value);
}

//=============================================================================================================
/** @return The values of one extras column with the type pandas infers for it: bool, int, float, else text. */
std::vector<Annotation::Extra> infer_column(const std::vector<std::string>& cells)
{
    const auto integer = [](std::string_view cell) -> std::optional<std::int64_t> {
        cell = mne::trimmed(cell);
        std::int64_t value = 0;
        const char* begin = cell.data() + (!cell.empty() && cell.front() == '+' ? 1 : 0);
        const std::from_chars_result result = std::from_chars(begin, cell.data() + cell.size(), value);
        return !cell.empty() && result.ec == std::errc() && result.ptr == cell.data() + cell.size() ? std::optional(value) : std::nullopt;
    };
    const auto boolean = [](std::string_view cell) -> std::optional<bool> {
        if (cell == "True" || cell == "TRUE" || cell == "true") {
            return true;
        }
        if (cell == "False" || cell == "FALSE" || cell == "false") {
            return false;
        }
        return std::nullopt;
    };
    std::vector<Annotation::Extra> values;
    values.reserve(cells.size());
    if (std::ranges::all_of(cells, [&](const std::string& cell) { return boolean(cell).has_value(); })) {
        for (const std::string& cell : cells) {
            values.emplace_back(*boolean(cell));
        }
    } else if (std::ranges::all_of(cells, [&](const std::string& cell) { return integer(cell).has_value(); })) {
        for (const std::string& cell : cells) {
            values.emplace_back(*integer(cell));
        }
    } else if (std::ranges::all_of(cells, [](const std::string& cell) { return mne::to_double(cell).has_value(); })) {
        for (const std::string& cell : cells) {
            values.emplace_back(*mne::to_double(cell));
        }
    } else {
        for (const std::string& cell : cells) {
            values.emplace_back(cell);
        }
    }
    return values;
}

//=============================================================================================================
/** @return @p annotations sorted by onset, then duration, as mne.Annotations._sort. */
Annotations sorted(const Annotations& annotations)
{
    std::vector<std::size_t> order(annotations.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) {
        if (annotations[a].onset != annotations[b].onset) {
            return annotations[a].onset < annotations[b].onset;
        }
        return annotations[a].duration < annotations[b].duration;
    });
    Annotations out;
    for (const std::size_t i : order) {
        out.push_back(annotations[i]);
    }
    return out;
}

//=============================================================================================================
/** @return The extras columns of @p annotations, in key order. */
std::vector<std::string> extras_columns(const Annotations& annotations)
{
    std::set<std::string, std::less<>> keys;
    for (const Annotation& annotation : annotations) {
        for (const auto& [key, value] : annotation.extras) {
            keys.insert(key);
        }
    }
    return {keys.begin(), keys.end()};
}

//=============================================================================================================
/** @return The microseconds since 1970 of @p time split into FIFF's (seconds, microseconds). */
std::array<fiff_int_t, 2> stamp_of(Microseconds time)
{
    const auto seconds = std::chrono::floor<std::chrono::seconds>(time);
    return {static_cast<fiff_int_t>(seconds.time_since_epoch().count()), static_cast<fiff_int_t>((time - seconds).count())};
}

//=============================================================================================================
/** @return Why @p text cannot stand in a field of an MNE text annotation file, or nothing. */
std::optional<std::string> text_field_problem(std::string_view what, std::string_view text)
{
    if (text.find_first_of(",#\r\n") != std::string_view::npos) {
        return std::format("the {} '{}' holds a comma, '#' or a line break, which MNE's text annotation files cannot hold; save as -annot.fif or .csv", what, text);
    }
    return std::nullopt;
}

//=============================================================================================================

Expected<TimedAnnotations> read_fif(const std::filesystem::path& path)
{
    FIFFStream stream(path);
    if (!stream.open()) {
        return fail(ErrorCode::Io, "cannot read {} as a FIFF file", mne::utf8_from_path(path));
    }
    Annotations annotations;
    fiff_int_t origTime[2] = {-1, 0};
    if (!stream.read_annotations(stream.dirtree(), annotations, origTime)) {
        return fail(ErrorCode::NotFound, "no annotation data in {}", mne::utf8_from_path(path));
    }
    TimedAnnotations timed{sorted(annotations), std::nullopt};
    if (origTime[0] != -1) {
        timed.orig_time = Microseconds(std::chrono::seconds(origTime[0]) + std::chrono::microseconds(origTime[1]));
    }
    return timed;
}

//=============================================================================================================

Expected<void> write_fif(const std::filesystem::path& path, const TimedAnnotations& timed)
{
    std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(path);
    if (!stream) {
        return fail(ErrorCode::Io, "cannot write {}", mne::utf8_from_path(path));
    }
    if (timed.orig_time) {
        const std::array<fiff_int_t, 2> stamp = stamp_of(*timed.orig_time);
        stream->write_annotations(timed.annotations, stamp.data());
    } else {
        stream->write_annotations(timed.annotations);
    }
    stream->end_file();
    return {};
}

//=============================================================================================================

Expected<TimedAnnotations> read_txt(const std::filesystem::path& path)
{
    const Expected<std::string> bytes = mne::read_text_file(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    const std::string name = mne::utf8_from_path(path);
    const mne::StringList lines = mne::split(*bytes, '\n');
    TimedAnnotations timed;
    std::vector<std::string> columns;
    std::size_t row = 0;
    for (; row < lines.size() && lines[row].starts_with('#'); ++row) {
        std::string_view line = lines[row];
        if (line.ends_with('\r')) {
            line.remove_suffix(1);
        }
        if (line.starts_with("# orig_time :") && !timed.orig_time) {
            if (const std::optional<std::int64_t> date = parse_date(line.substr(13))) {
                timed.orig_time = microseconds_of(*date);
            }
        } else if (line.starts_with("# onset, duration, description") && columns.empty()) {
            for (const std::string& column : mne::split(line.substr(2), ',')) {
                columns.emplace_back(mne::trimmed(column));
            }
        }
    }
    // numpy.loadtxt: '#' starts a comment anywhere, blank lines are skipped, every row has the same columns
    std::vector<std::vector<std::string>> cells;
    for (; row < lines.size(); ++row) {
        const std::string_view line = std::string_view(lines[row]).substr(0, lines[row].find('#'));
        if (mne::trimmed(line).empty()) {
            continue;
        }
        cells.push_back(mne::split(line, ','));
        if (cells.back().back().ends_with('\r')) {
            cells.back().back().pop_back();
        }
    }
    if (cells.empty()) {
        return timed;
    }
    const std::size_t width = cells.front().size();
    if (std::ranges::any_of(cells, [&](const std::vector<std::string>& r) { return r.size() != width; })) {
        return fail(ErrorCode::Format, "{}: the number of columns changes between rows", name);
    }
    if (columns.empty()) {
        if (width != 3 && width != 4) {
            return fail(ErrorCode::Format, "{} has {} columns without a header naming them; MNE's text annotations have 3 or 4", name, width);
        }
        columns = {"onset", "duration", "description"};
        if (width == 4) {
            columns.emplace_back("ch_names");
        }
    }
    if (columns.size() != width || std::set<std::string>(columns.begin(), columns.end()).size() != columns.size()) {
        return fail(ErrorCode::Format, "{}: the header names {} columns, the rows have {} (or names one twice)", name, columns.size(), width);
    }
    const auto column = [&](std::string_view wanted) -> std::optional<std::size_t> {
        const auto it = std::ranges::find(columns, wanted);
        return it == columns.end() ? std::nullopt : std::optional(static_cast<std::size_t>(it - columns.begin()));
    };
    const std::optional<std::size_t> onsetColumn = column("onset");
    const std::optional<std::size_t> durationColumn = column("duration");
    const std::optional<std::size_t> descriptionColumn = column("description");
    if (!onsetColumn || !durationColumn || !descriptionColumn) {
        return fail(ErrorCode::Format, "{}: the header names no onset, duration or description column", name);
    }
    const std::optional<std::size_t> channelColumn = column("ch_names");
    Annotations annotations;
    for (const std::vector<std::string>& r : cells) {
        const std::optional<double> onset = mne::to_double(r[*onsetColumn]);
        const std::optional<double> duration = mne::to_double(r[*durationColumn]);
        if (!onset || !duration) {
            return fail(ErrorCode::Format, "{}: '{}' or '{}' is no number of seconds", name, r[*onsetColumn], r[*durationColumn]);
        }
        annotations.push_back({*onset,
                               *duration,
                               std::string(mne::trimmed(r[*descriptionColumn])),
                               channelColumn ? split_names(mne::trimmed(r[*channelColumn])) : std::vector<std::string>{},
                               {},
                               {}});
    }
    for (std::size_t c = 0; c < columns.size(); ++c) {
        if (std::ranges::find(kColumns, columns[c]) != kColumns.end()) {
            continue;
        }
        std::vector<std::string> values;
        for (const std::vector<std::string>& r : cells) {
            values.push_back(r[c]);
        }
        const std::vector<Annotation::Extra> typed = infer_column(values);
        for (std::size_t i = 0; i < annotations.size(); ++i) {
            annotations[i].extras.insert_or_assign(columns[c], typed[i]);
        }
    }
    timed.annotations = sorted(annotations);
    return timed;
}

//=============================================================================================================

Expected<void> write_txt(const std::filesystem::path& path, const TimedAnnotations& timed)
{
    const Annotations& annotations = timed.annotations;
    const bool channels = std::ranges::any_of(annotations, [](const Annotation& a) { return !a.ch_names.empty(); });
    const std::vector<std::string> extras = extras_columns(annotations);
    std::string text = "# MNE-Annotations\n";
    if (timed.orig_time) {
        // Always with microseconds: MNE-Python ignores an orig_time without them
        text += "# orig_time : " + format_date(std::chrono::floor<std::chrono::microseconds>(*timed.orig_time), 6) + "\n";
    }
    text += "# onset, duration, description";
    if (channels) {
        text += ", ch_names";
    }
    for (const std::string& key : extras) {
        if (const std::optional<std::string> problem = text_field_problem("extras column", key)) {
            return fail(ErrorCode::InvalidArgument, "{}", *problem);
        }
        text += ", " + key;
    }
    text += "\n";
    for (const Annotation& a : annotations) {
        std::string line = python_float(a.onset) + "," + python_float(a.duration) + ",";
        if (const std::optional<std::string> problem = text_field_problem("description", a.description)) {
            return fail(ErrorCode::InvalidArgument, "{}", *problem);
        }
        line += a.description;
        if (channels) {
            const std::string names = join_names(a.ch_names);
            if (const std::optional<std::string> problem = text_field_problem("channel name", names)) {
                return fail(ErrorCode::InvalidArgument, "{}", *problem);
            }
            line += "," + names;
        }
        for (const std::string& key : extras) {
            const auto it = a.extras.find(key);
            const std::string value = it == a.extras.end() ? std::string() : extra_text(it->second);
            if (const std::optional<std::string> problem = text_field_problem("extra", value)) {
                return fail(ErrorCode::InvalidArgument, "{}", *problem);
            }
            line += "," + value;
        }
        text += line + "\n";
    }
    return mne::write_text_file(path, text);
}

//=============================================================================================================
/** @return The rows of a CSV text as pandas.read_csv splits them: quoted fields with doubled quotes, blank lines skipped. */
std::vector<std::vector<std::string>> csv_rows(std::string_view text)
{
    std::vector<std::vector<std::string>> rows;
    std::vector<std::string> row;
    std::string field;
    bool quoted = false;
    bool any = false;
    const auto end_row = [&]() {
        if (any || !field.empty() || !row.empty()) {
            row.push_back(std::move(field));
            rows.push_back(std::move(row));
        }
        row.clear();
        field.clear();
        any = false;
    };
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (quoted) {
            if (c == '"' && i + 1 < text.size() && text[i + 1] == '"') {
                field += '"';
                ++i;
            } else if (c == '"') {
                quoted = false;
            } else {
                field += c;
            }
        } else if (c == '"') {
            quoted = true;
            any = true;
        } else if (c == ',') {
            row.push_back(std::move(field));
            field.clear();
            any = true;
        } else if (c == '\n') {
            end_row();
        } else if (c != '\r') {
            field += c;
        }
    }
    end_row();
    return rows;
}

//=============================================================================================================
/** @return @p field quoted as Python's csv module (QUOTE_MINIMAL) writes it. */
std::string csv_field(std::string_view field)
{
    if (field.find_first_of(",\"\r\n") == std::string_view::npos) {
        return std::string(field);
    }
    std::string quoted = "\"";
    for (const char c : field) {
        quoted += c == '"' ? std::string_view("\"\"") : std::string_view(&c, 1);
    }
    return quoted + "\"";
}

//=============================================================================================================

Expected<TimedAnnotations> read_csv(const std::filesystem::path& path)
{
    const Expected<std::string> bytes = mne::read_text_file(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    const std::string name = mne::utf8_from_path(path);
    const std::vector<std::vector<std::string>> rows = csv_rows(*bytes);
    TimedAnnotations timed;
    if (rows.empty()) {
        return fail(ErrorCode::Format, "{} is empty; MNE's CSV annotations start with the header onset,duration,description", name);
    }
    const std::vector<std::string>& columns = rows.front();
    const auto column = [&](std::string_view wanted) -> std::optional<std::size_t> {
        const auto it = std::ranges::find(columns, wanted);
        return it == columns.end() ? std::nullopt : std::optional(static_cast<std::size_t>(it - columns.begin()));
    };
    const std::optional<std::size_t> onsetColumn = column("onset");
    const std::optional<std::size_t> durationColumn = column("duration");
    const std::optional<std::size_t> descriptionColumn = column("description");
    if (!onsetColumn || !durationColumn || !descriptionColumn) {
        return fail(ErrorCode::Format, "{} has no onset, duration and description columns", name);
    }
    if (std::any_of(rows.begin() + 1, rows.end(), [&](const std::vector<std::string>& r) { return r.size() != columns.size(); })) {
        return fail(ErrorCode::Format, "{}: a row has another number of fields than the header", name);
    }
    if (rows.size() == 1) {
        return timed;
    }
    // Onsets as dates; numbers are taken as seconds from the first sample (MNE-Python reads them as nanoseconds)
    const bool seconds = mne::to_double(rows[1][*onsetColumn]).has_value();
    std::vector<std::int64_t> dates;
    Annotations annotations;
    for (std::size_t r = 1; r < rows.size(); ++r) {
        const std::vector<std::string>& cells = rows[r];
        const std::optional<double> duration = mne::to_double(cells[*durationColumn]);
        if (!duration) {
            return fail(ErrorCode::Format, "{}: the duration '{}' is no number", name, cells[*durationColumn]);
        }
        double onset = 0.0;
        if (seconds) {
            const std::optional<double> number = mne::to_double(cells[*onsetColumn]);
            if (!number) {
                return fail(ErrorCode::Format, "{}: the onset '{}' is no number like the first", name, cells[*onsetColumn]);
            }
            onset = *number;
        } else {
            const std::optional<std::int64_t> date = parse_date(cells[*onsetColumn]);
            if (!date) {
                return fail(ErrorCode::Format, "{}: the onset '{}' is no date (YYYY-MM-DD hh:mm:ss.ffffff)", name, cells[*onsetColumn]);
            }
            dates.push_back(*date);
            // pandas: (onset_dt - onset_dt[0]).dt.total_seconds()
            onset = static_cast<double>(*date - dates.front()) / 1e9;
        }
        std::optional<std::size_t> channelColumn = column("ch_names");
        annotations.push_back({onset, *duration, cells[*descriptionColumn], channelColumn ? split_names(cells[*channelColumn]) : std::vector<std::string>{}, {}, {}});
    }
    if (!dates.empty()) {
        const Microseconds first = microseconds_of(dates.front());
        // The first date is the time origin; 1970-01-01 00:00:00 means none
        if (dates.front() != 0) {
            timed.orig_time = first;
        }
    }
    for (std::size_t c = 0; c < columns.size(); ++c) {
        if (std::ranges::find(kColumns, columns[c]) != kColumns.end()) {
            continue;
        }
        std::vector<std::string> values;
        for (std::size_t r = 1; r < rows.size(); ++r) {
            values.push_back(rows[r][c]);
        }
        const std::vector<Annotation::Extra> typed = infer_column(values);
        for (std::size_t i = 0; i < annotations.size(); ++i) {
            annotations[i].extras.insert_or_assign(columns[c], typed[i]);
        }
    }
    timed.annotations = sorted(annotations);
    return timed;
}

//=============================================================================================================

Expected<void> write_csv(const std::filesystem::path& path, const TimedAnnotations& timed)
{
    if (!timed.orig_time) {
        return fail(ErrorCode::InvalidArgument,
                    "MNE's CSV annotation files store onsets as dates and take the first as time origin, so annotations without orig_time (a recording "
                    "without measurement date) cannot be stored in them; save as .txt or -annot.fif");
    }
    const Annotations& annotations = timed.annotations;
    const bool channels = std::ranges::any_of(annotations, [](const Annotation& a) { return !a.ch_names.empty(); });
    const std::vector<std::string> extras = extras_columns(annotations);
    // mne.utils._convert_times: pandas.to_timedelta(onset, unit="s") + orig_time, cut off to microseconds
    const std::int64_t origin = std::chrono::floor<std::chrono::microseconds>(*timed.orig_time).time_since_epoch().count();
    std::vector<std::int64_t> dates;
    for (const Annotation& a : annotations) {
        const double whole = std::trunc(a.onset);
        const double fraction = std::nearbyint((a.onset - whole) * 1e9) / 1e9;
        const std::int64_t nanoseconds = static_cast<std::int64_t>(whole) * 1'000'000'000 + static_cast<std::int64_t>(fraction * 1e9);
        const std::int64_t total = origin * 1000 + nanoseconds;
        dates.push_back(total / 1000 - (total % 1000 < 0 ? 1 : 0));
    }
    // pandas writes a date column with the fewest decimals that keep every date
    int decimals = 0;
    if (std::ranges::any_of(dates, [](std::int64_t d) { return d % 1000 != 0; })) {
        decimals = 6;
    } else if (std::ranges::any_of(dates, [](std::int64_t d) { return d % 1'000'000 != 0; })) {
        decimals = 3;
    }
    std::string text = "onset,duration,description";
    if (channels) {
        text += ",ch_names";
    }
    for (const std::string& key : extras) {
        text += "," + csv_field(key);
    }
    text += "\n";
    for (std::size_t i = 0; i < annotations.size(); ++i) {
        const Annotation& a = annotations[i];
        text += format_date(Microseconds(std::chrono::microseconds(dates[i])), decimals) + "," + python_float(a.duration) + "," + csv_field(a.description);
        if (channels) {
            text += "," + csv_field(join_names(a.ch_names));
        }
        for (const std::string& key : extras) {
            const auto it = a.extras.find(key);
            text += "," + csv_field(it == a.extras.end() ? std::string() : extra_text(it->second));
        }
        text += "\n";
    }
    return mne::write_text_file(path, text);
}

//=============================================================================================================

Expected<TimedAnnotations> read_json(const std::filesystem::path& path)
{
    const Expected<std::string> bytes = mne::read_text_file(path);
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    mne::JSONParseError parseError;
    const mne::JSONDocument doc = mne::JSONDocument::from_json(*bytes, &parseError);
    if (parseError.error != mne::JSONParseError::NoError || !doc.is_object()) {
        return fail(ErrorCode::Format, "{} is not an annotation JSON file: {}", mne::utf8_from_path(path), parseError.error_string());
    }
    TimedAnnotations timed;
    if (const std::string orig = doc.object().value("orig_time").to_std_string(); !orig.empty()) {
        const std::optional<std::int64_t> date = parse_date(orig);
        if (!date) {
            return fail(ErrorCode::Format, "{}: orig_time '{}' is no date", mne::utf8_from_path(path), orig);
        }
        timed.orig_time = microseconds_of(*date);
    }
    Annotations annotations;
    for (const mne::JSONValue& entry : doc.object().value("annotations").to_array()) {
        const mne::JSONObject& obj = entry.to_object();
        annotations.push_back({obj.value("onset").to_double(0.0),
                               obj.value("duration").to_double(0.0),
                               obj.value("description").to_std_string(),
                               names_from_json(obj.value("channel_names").to_array()),
                               obj.value("comment").to_std_string(),
                               extras_from_json(obj.value("extras").to_object())});
    }
    timed.annotations = sorted(annotations);
    return timed;
}

//=============================================================================================================

Expected<void> write_json(const std::filesystem::path& path, const TimedAnnotations& timed)
{
    mne::JSONArray arr;
    arr.reserve(timed.annotations.size());
    for (const Annotation& a : timed.annotations) {
        arr.push_back(mne::JSONObject{{"onset", a.onset},
                                      {"duration", a.duration},
                                      {"description", a.description},
                                      {"channel_names", names_to_json(a.ch_names)},
                                      {"comment", a.comment},
                                      {"extras", extras_to_json(a.extras)}});
    }
    mne::JSONObject object{{"annotations", std::move(arr)}};
    if (timed.orig_time) {
        object.insert("orig_time", format_date(std::chrono::floor<std::chrono::microseconds>(*timed.orig_time), 6));
    }
    return mne::write_text_file(path, mne::JSONDocument(std::move(object)).to_json());
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

mne::JSONArray mne::names_to_json(const std::vector<std::string>& names)
{
    mne::JSONArray array;
    array.reserve(names.size());
    for (const std::string& name : names) {
        array.push_back(name);
    }
    return array;
}

//=============================================================================================================

std::vector<std::string> mne::names_from_json(const mne::JSONArray& array)
{
    std::vector<std::string> names;
    names.reserve(array.size());
    for (const mne::JSONValue& name : array) {
        names.push_back(name.to_std_string());
    }
    return names;
}

//=============================================================================================================

mne::JSONObject mne::extras_to_json(const Annotation::Extras& extras)
{
    mne::JSONObject object;
    object.reserve(extras.size());
    for (const auto& [key, value] : extras) {
        object.insert(key, std::visit([](const auto& v) -> mne::JSONValue {
                          if constexpr (std::is_same_v<std::decay_t<decltype(v)>, std::monostate>) {
                              return nullptr;
                          } else {
                              return v;
                          }
                      },
                                      value));
    }
    return object;
}

//=============================================================================================================

Annotation::Extras mne::extras_from_json(const mne::JSONObject& object)
{
    Annotation::Extras extras;
    for (const auto& [key, value] : object) {
        Annotation::Extra extra;
        if (value.is_bool()) {
            extra = value.to_bool();
        } else if (value.is_integer()) {
            extra = value.to_integer();
        } else if (value.is_number()) {
            // A number with a fraction or exponent, e.g. 1.0, is a float, as json.loads reads it
            extra = value.to_double();
        } else if (value.is_string()) {
            extra = value.to_std_string();
        } else if (!value.is_null()) {
            continue;
        }
        extras.insert_or_assign(key, std::move(extra));
    }
    return extras;
}

//=============================================================================================================

std::string mne::channel_names_python_json(const Annotations& annotations)
{
    std::string text = "[";
    for (std::size_t i = 0; i < annotations.size(); ++i) {
        text += i > 0 ? ", [" : "[";
        for (std::size_t k = 0; k < annotations[i].ch_names.size(); ++k) {
            text += (k > 0 ? ", " : "") + python_json_string(annotations[i].ch_names[k]);
        }
        text += "]";
    }
    return text + "]";
}

//=============================================================================================================

std::string mne::extras_python_json(const Annotations& annotations)
{
    std::string text = "[";
    for (std::size_t i = 0; i < annotations.size(); ++i) {
        text += i > 0 ? ", {" : "{";
        bool first = true;
        for (const auto& [key, value] : annotations[i].extras) {
            text += (first ? "" : ", ") + python_json_string(key) + ": " + python_json_value(value);
            first = false;
        }
        text += "}";
    }
    return text + "]";
}

//=============================================================================================================

Expected<TimedAnnotations> mne::read_annotations(const std::filesystem::path& path)
{
    const std::string name = lower_name(path);
    if (name.ends_with(".fif")) {
        return read_fif(path);
    }
    if (name.ends_with(".txt")) {
        return read_txt(path);
    }
    if (name.ends_with(".csv")) {
        return read_csv(path);
    }
    if (name.ends_with(".json")) {
        return read_json(path);
    }
    return fail(ErrorCode::Format, "unknown annotation file format of {}: MNE reads -annot.fif, .txt and .csv files (and MNE-CPP .json)", mne::utf8_from_path(path));
}

//=============================================================================================================

Expected<void> mne::write_annotations(const std::filesystem::path& path, const TimedAnnotations& annotations)
{
    for (const Annotation& a : annotations.annotations) {
        if (a.description.find("{COLON}") != std::string::npos || std::ranges::any_of(a.ch_names, [](const std::string& n) { return n.find("{COLON}") != std::string::npos; })) {
            return fail(ErrorCode::InvalidArgument, "the text {{COLON}} in the description or channels of '{}' is not supported, as in MNE-Python", a.description);
        }
    }
    // Sorted as mne.Annotations always is: the first CSV date is the time origin MNE-Python reads
    const TimedAnnotations ordered{sorted(annotations.annotations), annotations.orig_time};
    const std::string name = lower_name(path);
    if (name.ends_with(".fif")) {
        return write_fif(path, ordered);
    }
    if (name.ends_with(".txt")) {
        return write_txt(path, ordered);
    }
    if (name.ends_with(".csv")) {
        return write_csv(path, ordered);
    }
    if (name.ends_with(".json")) {
        return write_json(path, ordered);
    }
    return fail(ErrorCode::InvalidArgument, "annotations are written as -annot.fif, .txt or .csv (as mne.Annotations.save) or .json, not as {}",
                mne::utf8_from_path(path.filename()));
}

//=============================================================================================================

std::optional<TimedAnnotations::Time> mne::measurement_date(const Info& info)
{
    // MNE-Python's DATE_NONE and MNE-CPP's default (-1, 0)
    if ((info.meas_date[0] == 0 && info.meas_date[1] == 2147483647) || (info.meas_date[0] == -1 && info.meas_date[1] == 0)) {
        return std::nullopt;
    }
    return Microseconds(std::chrono::seconds(info.meas_date[0]) + std::chrono::microseconds(info.meas_date[1]));
}

//=============================================================================================================

Expected<Annotations> mne::annotations_in_recording(const TimedAnnotations& annotations, const Info& info, int first_sample, int samples, std::size_t* omitted)
{
    const std::optional<Microseconds> measDate = measurement_date(info);
    if (annotations.orig_time && !measDate) {
        return fail(ErrorCode::InvalidArgument,
                    "the annotations count from {} (orig_time) but the recording has no measurement date, so where they lie is ambiguous (as in "
                    "Raw.set_annotations)",
                    format_date(std::chrono::floor<std::chrono::microseconds>(*annotations.orig_time), 6));
    }
    std::vector<std::string> unknown;
    for (const Annotation& a : annotations.annotations) {
        for (const std::string& channel : a.ch_names) {
            if (std::ranges::find(info.ch_names, channel) == info.ch_names.end() && std::ranges::find(unknown, channel) == unknown.end()) {
                unknown.push_back(channel);
            }
        }
    }
    if (!unknown.empty()) {
        return fail(ErrorCode::InvalidArgument, "the annotations name channels the recording does not have: {}", mne::join(unknown, ", "));
    }
    const double sfreq = static_cast<double>(info.sfreq);
    const double firstTime = first_sample / sfreq;
    const double end = (samples - 1) / sfreq + 1.0 / sfreq;
    // mne.Annotations.crop works on datetime.timedelta, i.e. whole microseconds relative to the time origin
    const auto microseconds = [](double seconds) {
        return static_cast<std::int64_t>(std::nearbyint(seconds * 1e6));
    };
    std::int64_t origin = 0;
    std::int64_t tmin = 0;
    double shift = 0.0;
    if (annotations.orig_time) {
        origin = std::chrono::floor<std::chrono::microseconds>(*annotations.orig_time).time_since_epoch().count();
        const std::int64_t meas = measDate->time_since_epoch().count();
        tmin = meas + microseconds(firstTime);
        // Raw.set_annotations: onset -= (meas_date - orig_time).total_seconds(); then from the first sample
        shift = static_cast<double>(meas - origin) / 1e6;
    }
    const std::int64_t tmax = tmin + microseconds(end);
    Annotations placed;
    std::size_t dropped = 0;
    for (const Annotation& a : annotations.annotations) {
        const double duration = std::isnan(a.duration) ? 0.0 : a.duration;
        std::int64_t onset = origin + microseconds(a.onset);
        std::int64_t offset = onset + microseconds(duration);
        if (onset > tmax || offset < tmin) {
            ++dropped;
            continue;
        }
        const bool left = onset < tmin;
        const bool right = offset > tmax;
        onset = left ? tmin : onset;
        offset = right ? tmax : offset;
        Annotation kept = a;
        kept.duration = left || right ? static_cast<double>(offset - onset) / 1e6 : duration;
        kept.onset = static_cast<double>(onset - origin) / 1e6;
        if (annotations.orig_time) {
            kept.onset = kept.onset - shift - firstTime;
        }
        placed.push_back(std::move(kept));
    }
    if (omitted != nullptr) {
        *omitted = dropped;
    }
    return placed;
}

//=============================================================================================================

TimedAnnotations mne::annotations_of_recording(const Annotations& annotations, const Info& info, int first_sample)
{
    TimedAnnotations timed{annotations, measurement_date(info)};
    if (timed.orig_time) {
        const double firstTime = first_sample / static_cast<double>(info.sfreq);
        for (Annotation& a : timed.annotations) {
            a.onset = firstTime + a.onset;
        }
    }
    return timed;
}
