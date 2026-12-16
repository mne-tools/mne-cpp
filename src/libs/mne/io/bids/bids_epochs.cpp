//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bids_epochs.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of read_epochs_bids(), after mne-bids 0.21 (mne_bids/read.py: read_epochs_bids,
 *           _read_epochs_from_continuous, _make_annotation_kwargs, _attach_sidecars, _handle_channels_reading,
 *           _handle_info_reading, _handle_scans_reading).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bids_epochs.h"
#include "bids_tsv_file.h"
#include <mne/io/channel_kinds_p.h>

#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/raw.h>
#include <mne/io/eeglab/eeglab_reader.h>
#include <mne/io/raw_reader.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <format>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The channel types of BIDS and MNE-Python's names of them (mne_bids.utils._get_ch_type_mapping). */
constexpr std::array<std::pair<std::string_view, std::string_view>, 21> kBidsToMne{{{"EEG", "eeg"},
                                                                                    {"MISC", "misc"},
                                                                                    {"TRIG", "stim"},
                                                                                    {"EMG", "emg"},
                                                                                    {"ECOG", "ecog"},
                                                                                    {"SEEG", "seeg"},
                                                                                    {"EOG", "eog"},
                                                                                    {"ECG", "ecg"},
                                                                                    {"RESP", "resp"},
                                                                                    {"GSR", "gsr"},
                                                                                    {"TEMP", "temperature"},
                                                                                    {"NIRSCWAMPLITUDE", "fnirs_cw_amplitude"},
                                                                                    {"NIRS", "fnirs_cw_amplitude"},
                                                                                    {"NIRSCWOPTICALDENSITY", "fnirs_od"},
                                                                                    {"NIRSCWHBO", "hbo"},
                                                                                    {"NIRSCWHBR", "hbr"},
                                                                                    {"VEOG", "eog"},
                                                                                    {"HEOG", "eog"},
                                                                                    {"DBS", "dbs"},
                                                                                    {"EYEGAZE", "eyegaze"},
                                                                                    {"PUPIL", "pupil"}}};

/** The FIFF units of the units of channels.tsv (mne_bids.config.UNITS_BIDS_TO_FIFF_MAP; 210 is FIFF_UNIT_PX). */
constexpr std::array<std::pair<std::string_view, int>, 13> kUnits{{{"V", FIFF_UNIT_V},
                                                                   {"\xC2\xB5V", FIFF_UNIT_V},
                                                                   {"uV", FIFF_UNIT_V},
                                                                   {"mV", FIFF_UNIT_V},
                                                                   {"T", FIFF_UNIT_T},
                                                                   {"T/m", FIFF_UNIT_T_M},
                                                                   {"rad", FIFF_UNIT_RAD},
                                                                   {"S", FIFF_UNIT_MHO},
                                                                   {"oC", FIFF_UNIT_CEL},
                                                                   {"M", FIFF_UNIT_MOL},
                                                                   {"px", 210},
                                                                   {"pixel", 210},
                                                                   {"arbitrary", FIFF_UNIT_NONE}}};

/** The BIDS channel types mne-bids leaves alone (MEG, cHPI). */
constexpr std::array<std::string_view, 8> kUntouched{"MEGGRADAXIAL", "MEGMAG", "MEGGRAD", "MEGREFGRADAXIAL", "MEGGRADPLANAR", "MEGREFMAG", "MEGOTHER", "HLU"};

std::string upper(std::string_view text)
{
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c); });
    return out;
}

/** The rows of a TSV file as columns (mne-bids' _from_tsv), with the order of the header. */
struct Columns
{
    std::vector<std::string> names;
    std::vector<BIDSTSVRow> rows;

    bool has(std::string_view column) const
    {
        return std::ranges::find(names, column) != names.end();
    }

    std::vector<std::string> column(std::string_view name) const
    {
        std::vector<std::string> out;
        for (const BIDSTSVRow& row : rows) {
            out.emplace_back(BIDSTSVFile::value(row, name, "n/a"));
        }
        return out;
    }
};

Columns read_columns(const std::filesystem::path& path)
{
    Columns c;
    c.rows = BIDSTSVFile::read_tsv(path, c.names);
    return c;
}

/** Drops the epochs' rows of the channels not in @p keep. */
void keep_channels(EpochsFile& epochs, const std::vector<bool>& keep)
{
    Info& info = epochs.info;
    std::vector<int> rows;
    for (std::size_t i = 0; i < keep.size(); ++i) {
        if (keep[i]) {
            rows.push_back(static_cast<int>(i));
        }
    }
    const Eigen::RowVectorXi sel = Eigen::Map<const Eigen::RowVectorXi>(rows.data(), static_cast<Eigen::Index>(rows.size()));
    epochs.epochs.pick_channels(sel);
    std::vector<ChannelInfo> chs;
    StringList names;
    for (const int r : rows) {
        chs.push_back(info.chs[static_cast<std::size_t>(r)]);
        names.push_back(info.ch_names[static_cast<std::size_t>(r)]);
    }
    info.chs = std::move(chs);
    info.ch_names = std::move(names);
    info.nchan = static_cast<std::int32_t>(info.chs.size());
    std::erase_if(info.bads, [&info](const std::string& b) { return std::ranges::find(info.ch_names, b) == info.ch_names.end(); });
}

/** channels.tsv: types (but MEG), units and bad channels, as mne-bids' _handle_channels_reading. */
Expected<void> apply_channels(EpochsFile& epochs, const std::filesystem::path& path)
{
    const Columns tsv = read_columns(path);
    if (!tsv.has("name")) {
        if (!tsv.names.empty()) {
            Log::warning("{} has no 'name' column; skipping channel metadata", utf8_from_path(path.filename()));
        }
        return {};
    }
    const std::vector<std::string> names = tsv.column("name");
    if (std::set<std::string>(names.begin(), names.end()).size() != names.size()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("duplicate channel names in {}", utf8_from_path(path.filename()))));
    }
    Info& info = epochs.info;
    if (std::ranges::find(info.ch_names, "STI 014") != info.ch_names.end() && std::ranges::find(names, "STI 014") == names.end()) {
        std::vector<bool> keep;
        for (const std::string& n : info.ch_names) {
            keep.push_back(n != "STI 014");
        }
        keep_channels(epochs, keep);
    }
    if (names.size() != info.ch_names.size()) {
        Log::warning("{} lists {} channels, the data has {}", utf8_from_path(path.filename()), names.size(), info.ch_names.size());
    } else if (!std::ranges::equal(names, info.ch_names)) {
        // mne-bids with on_ch_mismatch="raise": the names must be the same set; then the sidecar's are kept by name
        std::vector<std::string> a = names;
        std::vector<std::string> b(info.ch_names.begin(), info.ch_names.end());
        std::ranges::sort(a);
        std::ranges::sort(b);
        if (a != b) {
            return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("the channels of {} are not those of the data", utf8_from_path(path.filename()))));
        }
    }
    const std::vector<std::string> types = tsv.column("type");
    for (std::size_t i = 0; i < names.size(); ++i) {
        const std::string type = upper(types[i]);
        if (std::ranges::find(kUntouched, type) != kUntouched.end()) {
            continue;
        }
        const auto mapped = std::ranges::find_if(kBidsToMne, [&type](const auto& m) { return m.first == type; });
        const std::string_view mneType = mapped != kBidsToMne.end() ? mapped->second : std::string_view("misc");
        if (mapped == kBidsToMne.end()) {
            Log::warning("No BIDS -> MNE mapping found for channel type \"{}\"; {} is set to misc", types[i], names[i]);
        }
        const auto at = std::ranges::find(info.ch_names, names[i]);
        if (at == info.ch_names.end()) {
            continue;
        }
        ChannelInfo& ch = info.chs[static_cast<std::size_t>(at - info.ch_names.begin())];
        const std::optional<detail::ChannelKind> kind = detail::channel_kind(mneType);
        if (!kind) {
            continue;
        }
        // set_channel_types: kind, unit (its multiplier reset when the unit changes) and coil
        ch.kind = kind->kind;
        if (ch.unit != kind->unit) {
            ch.unit_mul = 0;
        }
        ch.unit = kind->unit;
        ch.chpos.coil_type = kind->coil;
    }
    if (tsv.has("units")) {
        const std::vector<std::string> units = tsv.column("units");
        for (std::size_t i = 0; i < names.size(); ++i) {
            const auto at = std::ranges::find(info.ch_names, names[i]);
            const auto unit = std::ranges::find_if(kUnits, [&units, i](const auto& u) { return u.first == units[i]; });
            if (at != info.ch_names.end() && unit != kUnits.end()) {
                info.chs[static_cast<std::size_t>(at - info.ch_names.begin())].unit = unit->second;
            }
        }
    }
    if (tsv.has("status")) {
        const std::vector<std::string> status = tsv.column("status");
        info.bads.clear();
        for (std::size_t i = 0; i < names.size(); ++i) {
            if (iequals(status[i], "bad") && std::ranges::find(info.ch_names, names[i]) != info.ch_names.end()) {
                info.bads.push_back(names[i]);
            }
        }
    }
    return {};
}

/**
 * An acquisition time of scans.tsv in µs since the epoch, as datetime.fromisoformat reads it ("YYYY-MM-DDTHH:MM:SS"
 * with up to 6 digits of a second, and Z or an offset; a time without one is local time, as mne-bids takes it).
 */
std::optional<std::int64_t> acquisition_us(std::string_view text)
{
    const auto digits = [&text](std::size_t at, std::size_t n) -> std::optional<int> {
        if (at + n > text.size()) {
            return std::nullopt;
        }
        int v = 0;
        for (std::size_t i = at; i < at + n; ++i) {
            if (text[i] < '0' || text[i] > '9') {
                return std::nullopt;
            }
            v = v * 10 + (text[i] - '0');
        }
        return v;
    };
    const auto year = digits(0, 4);
    const auto month = digits(5, 2);
    const auto day = digits(8, 2);
    const auto hour = digits(11, 2);
    const auto minute = digits(14, 2);
    const auto second = digits(17, 2);
    if (!year || !month || !day || !hour || !minute || !second || text.size() < 19 || text[4] != '-' || text[7] != '-' || (text[10] != 'T' && text[10] != ' ') || text[13] != ':' || text[16] != ':') {
        return std::nullopt;
    }
    std::size_t at = 19;
    std::int64_t micro = 0;
    if (at < text.size() && text[at] == '.') {
        std::size_t n = 0;
        for (++at; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at, ++n) {
            if (n < 6) {
                micro = micro * 10 + (text[at] - '0');
            }
        }
        for (; n < 6; ++n) {
            micro *= 10;
        }
    }
    const std::chrono::year_month_day date{std::chrono::year(*year), std::chrono::month(static_cast<unsigned>(*month)), std::chrono::day(static_cast<unsigned>(*day))};
    if (!date.ok() || *hour > 23 || *minute > 59 || *second > 59) {
        return std::nullopt;
    }
    const std::int64_t seconds = std::chrono::sys_days(date).time_since_epoch().count() * 86400LL + *hour * 3600LL + *minute * 60LL + *second;
    if (at == text.size()) {
        // local time: the offset of the system's time zone at that time
        std::tm local{};
        local.tm_year = *year - 1900;
        local.tm_mon = *month - 1;
        local.tm_mday = *day;
        local.tm_hour = *hour;
        local.tm_min = *minute;
        local.tm_sec = *second;
        local.tm_isdst = -1;
        const std::time_t t = std::mktime(&local);
        return t == static_cast<std::time_t>(-1) ? std::nullopt : std::optional<std::int64_t>(static_cast<std::int64_t>(t) * 1000000 + micro);
    }
    if (text[at] == 'Z' && at + 1 == text.size()) {
        return seconds * 1000000 + micro;
    }
    const auto oh = digits(at + 1, 2);
    const auto om = digits(at + 4, 2);
    if ((text[at] != '+' && text[at] != '-') || !oh || !om || at + 6 != text.size() || text[at + 3] != ':') {
        return std::nullopt;
    }
    const std::int64_t offset = (*oh * 3600LL + *om * 60LL) * (text[at] == '-' ? -1 : 1);
    return (seconds - offset) * 1000000 + micro;
}

/** The acquisition time of scans.tsv as meas_date, as mne-bids' _handle_scans_reading. */
void apply_scans(EpochsFile& epochs, const BIDSPath& bidsPath)
{
    const std::filesystem::path dir = bidsPath.root() / path_from_utf8("sub-" + bidsPath.subject()) / (bidsPath.session().empty() ? std::filesystem::path() : path_from_utf8("ses-" + bidsPath.session()));
    const std::string base = "sub-" + bidsPath.subject() + (bidsPath.session().empty() ? std::string() : "_ses-" + bidsPath.session());
    const std::filesystem::path path = dir / path_from_utf8(base + "_scans.tsv");
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return;
    }
    const Columns tsv = read_columns(path);
    const std::string wanted = bidsPath.datatype() + "/" + utf8_from_path(bidsPath.file_path().filename());
    const std::vector<std::string> files = tsv.column("filename");
    const std::vector<std::string> times = tsv.column("acq_time");
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (files[i] != wanted || times[i] == "n/a") {
            continue;
        }
        const std::optional<std::int64_t> time = acquisition_us(trimmed(times[i]));
        if (!time) {
            Log::warning("The scans.tsv file {} contains an invalid acq_time {}; meas_date is left unchanged", utf8_from_path(path.filename()), times[i]);
            return;
        }
        epochs.info.set_meas_date(std::chrono::sys_time<std::chrono::microseconds>(std::chrono::microseconds(*time)));
        return;
    }
    Log::warning("{} is not listed in {}; meas_date is left unchanged", wanted, utf8_from_path(path.filename()));
}

/** The descriptions and the event_id of events.tsv, as mne-bids' _make_annotation_kwargs. */
struct TrialEvents
{
    std::vector<std::string> descriptions;
    std::vector<std::pair<std::string, int>> eventId;
    std::vector<double> onsets;
    std::vector<std::string> samples;
    std::vector<std::string> begSamples;
};

TrialEvents trial_events(const Columns& tsv)
{
    TrialEvents out;
    std::vector<BIDSTSVRow> rows;
    for (const BIDSTSVRow& row : tsv.rows) {
        const std::string_view onset = BIDSTSVFile::value(row, "onset", "n/a");
        if (onset != "n/a" && onset != "nan" && onset != "NaN" && !onset.empty()) {
            rows.push_back(row);
        }
    }
    std::string column;
    if (tsv.has("trial_type")) {
        column = "trial_type";
    } else if (tsv.has("stim_type")) {
        column = "stim_type";
    } else if (tsv.has("value")) {
        column = "value";
    }
    const auto all_na = [&rows](std::string_view c) {
        return std::ranges::all_of(rows, [c](const BIDSTSVRow& r) { return BIDSTSVFile::value(r, c, "n/a") == "n/a"; });
    };
    if ((column == "trial_type" || column == "stim_type") && tsv.has("value") && all_na(column) && !all_na("value")) {
        column = "value";
    }
    if (column.empty()) {
        for (const BIDSTSVRow& row : rows) {
            out.descriptions.emplace_back("n/a");
            out.onsets.push_back(to_double(BIDSTSVFile::value(row, "onset")).value_or(0.0));
            out.samples.emplace_back(BIDSTSVFile::value(row, "sample", "n/a"));
            out.begSamples.emplace_back(BIDSTSVFile::value(row, "begSample", "n/a"));
        }
        out.eventId = {{"n/a", 1}};
        return out;
    }
    std::erase_if(rows, [&column](const BIDSTSVRow& r) { return BIDSTSVFile::value(r, column, "n/a") == "n/a"; });
    std::vector<std::string> types;
    for (const BIDSTSVRow& row : rows) {
        types.emplace_back(BIDSTSVFile::value(row, column, "n/a"));
    }
    const auto put = [&out](const std::string& name, int id) {
        const auto at = std::ranges::find_if(out.eventId, [&name](const auto& e) { return e.first == name; });
        if (at == out.eventId.end()) {
            out.eventId.emplace_back(name, id);
        } else {
            at->second = id; // dict(zip(...)): the last value of a name
        }
    };
    if (tsv.has("value")) {
        // a type of several values becomes "type/value" (hierarchical event names)
        const std::vector<std::string> original = types;
        for (const std::string& t : original) {
            std::vector<std::string> values;
            for (std::size_t i = 0; i < rows.size(); ++i) {
                if (original[i] == t) {
                    values.emplace_back(BIDSTSVFile::value(rows[i], "value", "n/a"));
                }
            }
            std::ranges::sort(values);
            if (std::unique(values.begin(), values.end()) - values.begin() > 1) {
                for (std::size_t i = 0; i < rows.size(); ++i) {
                    if (original[i] == t) {
                        const std::string_view v = BIDSTSVFile::value(rows[i], "value", "n/a");
                        types[i] = t + "/" + (v == "n/a" ? std::string("na") : std::string(v));
                    }
                }
            }
        }
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const std::string_view v = BIDSTSVFile::value(rows[i], "value", "n/a");
            if (v == "n/a") {
                continue;
            }
            const std::optional<double> number = to_double(v);
            put(types[i], number ? static_cast<int>(*number) : 0);
        }
    } else {
        for (std::size_t i = 0; i < types.size(); ++i) {
            put(types[i], static_cast<int>(i));
        }
    }
    for (std::size_t i = 0; i < rows.size(); ++i) {
        out.descriptions.push_back(types[i]);
        out.onsets.push_back(to_double(BIDSTSVFile::value(rows[i], "onset")).value_or(0.0));
        out.samples.emplace_back(BIDSTSVFile::value(rows[i], "sample", "n/a"));
        out.begSamples.emplace_back(BIDSTSVFile::value(rows[i], "begSample", "n/a"));
    }
    return out;
}

/** A continuous recording cut into trials of EpochLength, as mne-bids' _read_epochs_from_continuous. */
Expected<EpochsFile> read_continuous(const BIDSPath& bidsPath)
{
    const JSONDocument sidecar = JSONDocument::from_json(read_text_file(bidsPath.sidecar_json_path().file_path()).value_or(std::string()));
    const JSONValue& length = sidecar.object().value("EpochLength");
    if (!length.is_number()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("{} sidecar is missing 'EpochLength'; required to slice an 'epoched' continuous file", utf8_from_path(bidsPath.file_path().filename()))));
    }
    const double duration = length.to_double();
    auto raw = read_raw(bidsPath.file_path());
    if (!raw) {
        return std::unexpected(raw.error());
    }
    const double sfreq = static_cast<double>(raw->info.sfreq);
    const long nTimes = raw->last_samp - raw->first_samp + 1;
    const auto perTrial = static_cast<long>(std::lround(duration * sfreq));
    if (perTrial < 1) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("EpochLength {} s is shorter than a sample", duration)));
    }
    EpochsFile out;
    std::vector<long> onsets;
    std::vector<int> ids;
    const std::filesystem::path eventsPath = bidsPath.events_tsv_path().file_path();
    std::error_code ec;
    if (std::filesystem::is_regular_file(eventsPath, ec)) {
        const Columns tsv = read_columns(eventsPath);
        const TrialEvents events = trial_events(tsv);
        const bool bySample = tsv.has("sample") && !events.samples.empty() && std::ranges::none_of(events.samples, [](const std::string& s) { return s == "n/a"; });
        const bool byBegSample = !bySample && tsv.has("begSample") && !events.begSamples.empty();
        for (std::size_t i = 0; i < events.descriptions.size(); ++i) {
            long onset = 0;
            if (bySample) {
                onset = static_cast<long>(to_double(events.samples[i]).value_or(0.0));
            } else if (byBegSample) {
                onset = static_cast<long>(to_double(events.begSamples[i]).value_or(1.0)) - 1;
            } else {
                onset = std::lround(events.onsets[i] * sfreq);
            }
            const auto id = std::ranges::find_if(events.eventId, [&](const auto& e) { return e.first == events.descriptions[i]; });
            if (onset < 0 || onset + perTrial > nTimes) {
                continue;
            }
            onsets.push_back(onset);
            ids.push_back(id == events.eventId.end() ? 1 : id->second);
        }
        const std::size_t dropped = events.descriptions.size() - onsets.size();
        if (dropped > 0) {
            Log::warning("{}: {} of {} trials extend beyond the recording and are dropped", utf8_from_path(eventsPath.filename()), dropped, events.descriptions.size());
        }
        out.eventId = events.eventId;
    } else {
        // mne.make_fixed_length_epochs: trials one after another, id 1
        for (long onset = 0; onset + perTrial <= nTimes; onset += perTrial) {
            onsets.push_back(onset);
            ids.push_back(1);
        }
        out.eventId = {{"1", 1}};
    }
    out.info = raw->info;
    out.events.resize(static_cast<Eigen::Index>(onsets.size()), 3);
    out.tmin = 0.0;
    out.times.resize(perTrial);
    for (long s = 0; s < perTrial; ++s) {
        out.times[s] = static_cast<double>(s) / sfreq;
    }
    out.tmax = out.times[perTrial - 1];
    for (std::size_t e = 0; e < onsets.size(); ++e) {
        const auto first = static_cast<std::int32_t>(raw->first_samp + onsets[e]);
        Eigen::MatrixXd data;
        Eigen::MatrixXd times;
        if (!raw->read_raw_segment(data, times, first, first + static_cast<std::int32_t>(perTrial) - 1)) {
            return std::unexpected(Error(ErrorCode::Io, std::format("cannot read trial {} of {}", e, utf8_from_path(bidsPath.file_path().filename()))));
        }
        auto epoch = std::make_shared<EpochData>();
        epoch->data = std::move(data);
        epoch->event = ids[e];
        epoch->eventSample = first;
        epoch->tmin = out.tmin;
        epoch->tmax = out.tmax;
        out.epochs.push_back(std::move(epoch));
        out.events.row(static_cast<Eigen::Index>(e)) << first, 0, ids[e];
        out.epochs.selection.push_back(static_cast<int>(e));
    }
    out.epochs.drop_log.assign(onsets.size(), {});
    out.rawSfreq = sfreq;
    return out;
}

/** The EEGLAB epochs as EpochsFile. */
Expected<EpochsFile> read_eeglab(const std::filesystem::path& path)
{
    auto read = read_epochs_eeglab(path);
    if (!read) {
        return std::unexpected(read.error());
    }
    EpochsFile out;
    out.info = std::move(read->info);
    out.epochs = std::move(read->epochs);
    out.events = std::move(read->events);
    out.eventId = std::move(read->eventId);
    out.times = std::move(read->times);
    out.tmin = out.times.size() > 0 ? out.times[0] : 0.0;
    out.tmax = out.times.size() > 0 ? out.times[out.times.size() - 1] : 0.0;
    out.rawSfreq = static_cast<double>(out.info.sfreq);
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<EpochsFile> mne::read_epochs_bids(const BIDSPath& bidsPath)
{
    const std::filesystem::path path = bidsPath.file_path();
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) {
        return std::unexpected(Error(ErrorCode::NotFound, std::format("{} does not exist", utf8_from_path(path))));
    }
    const std::string extension = to_lower(bidsPath.extension());
    Expected<EpochsFile> read = std::unexpected(Error(ErrorCode::InvalidArgument, std::format("read_epochs_bids does not support '{}' epoched files; supported: .bdf, .edf, .fif, .set, .vhdr", bidsPath.extension())));
    if (extension == ".fif") {
        read = read_epochs(path);
    } else if (extension == ".set") {
        read = read_eeglab(path);
    } else if (extension == ".edf" || extension == ".bdf" || extension == ".vhdr") {
        read = read_continuous(bidsPath);
    }
    if (!read) {
        return read;
    }
    // The sidecars, as mne-bids' _attach_sidecars
    if (const std::filesystem::path channels = bidsPath.channels_tsv_path().file_path(); std::filesystem::is_regular_file(channels, ec)) {
        if (auto applied = apply_channels(*read, channels); !applied) {
            return std::unexpected(applied.error());
        }
    }
    if (const std::filesystem::path sidecar = bidsPath.sidecar_json_path().file_path(); std::filesystem::is_regular_file(sidecar, ec)) {
        const JSONDocument json = JSONDocument::from_json(read_text_file(sidecar).value_or(std::string()));
        const JSONValue& lineFreq = json.object().value("PowerLineFrequency");
        if (lineFreq.is_number()) {
            if (read->info.linefreq > 0.0F && read->info.linefreq != static_cast<float>(lineFreq.to_double())) {
                Log::warning("Line frequency in sidecar JSON ({}) does not match the data ({}); using the sidecar's", lineFreq.to_double(), read->info.linefreq);
            }
            read->info.linefreq = static_cast<float>(lineFreq.to_double());
        }
    }
    if (!read->annotations.empty()) {
        apply_scans(*read, bidsPath);
    }
    return read;
}
