//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_epochs_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_epochs against mne.read_epochs and read_epochs_bids against mne_bids.read_epochs_bids.
 *
 * The expected values were generated with MNE-Python 1.13.2, pandas 3.1.2 and mne-bids 0.21.0
 * (data/make_epochs_oracle.py, epochs_oracle.json) from -epo.fif files MNE-Python wrote of mne-cpp-test-data's
 * sample_audvis_trunc_raw.fif and a BIDS dataset of epoched recordings (FIFF, EEGLAB and continuous EDF cut into
 * trials). Everything read is compared exactly (channels, events, event_id, times, baseline, selection, drop_log,
 * metadata, annotations, rejection limits, data read as stored by SHA-256); data MNE-CPP computes (projected with a
 * projector of its own, or read from EDF) is compared within a relative tolerance of 1e-9 of the largest magnitude
 * of the channels of a unit.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/epochs.h>
#include <mne/core/info.h>
#include <mne/io/bids/bids_epochs.h>
#include <mne/io/bids/bids_path.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_dir_entry.h>
#include <mne/io/fiff/fiff_epochs_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

const std::filesystem::path kData = EPOCHS_TEST_DATA_DIR;

const JSONDocument& oracle()
{
    static const JSONDocument doc = JSONDocument::from_json(read_text_file(kData / "epochs_oracle.json").value_or(std::string()));
    return doc;
}

/** The data of all epochs, epochs x channels x times in C order. */
std::vector<double> flat_data(const EpochsFile& e)
{
    std::vector<double> out;
    for (const auto& epoch : e.epochs) {
        for (Eigen::Index c = 0; c < epoch->data.rows(); ++c) {
            for (Eigen::Index s = 0; s < epoch->data.cols(); ++s) {
                out.push_back(epoch->data(c, s));
            }
        }
    }
    return out;
}

std::string sha_of(const std::vector<double>& values)
{
    SHA256 sha;
    for (const double v : values) {
        const auto bits = std::bit_cast<std::uint64_t>(v);
        std::array<std::byte, 8> bytes{};
        for (std::size_t i = 0; i < 8; ++i) {
            bytes[i] = static_cast<std::byte>((bits >> (8 * i)) & 0xFF);
        }
        sha.update(bytes);
    }
    return to_hex(sha.digest());
}

/** Two JSON values equal, objects with their keys in order. */
bool same_json(const JSONValue& a, const JSONValue& b)
{
    if (a.is_null() || b.is_null()) {
        return a.is_null() && b.is_null();
    }
    if (a.is_bool() || b.is_bool()) {
        return a.is_bool() && b.is_bool() && a.to_bool() == b.to_bool();
    }
    if (a.is_number() || b.is_number()) {
        return a.is_number() && b.is_number() && a.to_double() == b.to_double();
    }
    if (a.is_string() || b.is_string()) {
        return a.is_string() && b.is_string() && a.to_string() == b.to_string();
    }
    if (a.is_array() && b.is_array()) {
        const JSONArray& x = a.to_array();
        const JSONArray& y = b.to_array();
        if (x.size() != y.size()) {
            return false;
        }
        for (std::size_t i = 0; i < x.size(); ++i) {
            if (!same_json(x[i], y[i])) {
                return false;
            }
        }
        return true;
    }
    if (a.is_object() && b.is_object()) {
        const JSONObject& x = a.to_object();
        const JSONObject& y = b.to_object();
        if (x.size() != y.size()) {
            return false;
        }
        auto xi = x.begin();
        auto yi = y.begin();
        for (; xi != x.end(); ++xi, ++yi) {
            if (xi->key() != yi->key() || !same_json(xi->value(), yi->value())) {
                return false;
            }
        }
        return true;
    }
    return false;
}

std::map<std::string, double> limits(const JSONValue& value)
{
    std::map<std::string, double> out;
    if (value.is_object()) {
        for (const auto& member : value.to_object()) {
            out.emplace(std::string(member.key()), member.value().to_double());
        }
    }
    return out;
}

/** Epochs read by MNE-CPP against an oracle entry. */
std::string check(const EpochsFile& e, const JSONObject& o, bool exactData)
{
    const Info& info = e.info;
    const JSONArray& names = o["ch_names"].to_array();
    if (info.ch_names.size() != names.size() || info.sfreq != static_cast<float>(o["sfreq"].to_double())) {
        return std::format("{} channels at {} Hz instead of {}", info.ch_names.size(), info.sfreq, names.size());
    }
    for (std::size_t i = 0; i < names.size(); ++i) {
        const ChannelInfo& ch = info.chs[i];
        if (ch.ch_name != names[i].to_string() || ch.kind != o["kinds"][i].to_integer() || ch.chpos.coil_type != o["coil_types"][i].to_integer() || ch.unit != o["units"][i].to_integer()) {
            return std::format("channel {} ({}) differs: kind {} coil {} unit {}", i, ch.ch_name, ch.kind, ch.chpos.coil_type, ch.unit);
        }
    }
    StringList bads;
    for (const JSONValue& b : o["bads"].to_array()) {
        bads.emplace_back(b.to_string());
    }
    if (info.bads != bads) {
        return "the bad channels differ";
    }
    if (!o["line_freq"].is_null() && info.linefreq != static_cast<float>(o["line_freq"].to_double())) {
        return std::format("line frequency {}", info.linefreq);
    }
    if (o["meas_date_us"].is_number() && static_cast<std::int64_t>(info.meas_date[0]) * 1000000 + info.meas_date[1] != o["meas_date_us"].to_integer()) {
        return std::format("meas_date {} {}", info.meas_date[0], info.meas_date[1]);
    }
    const JSONArray& projs = o["projs"].to_array();
    if (info.projs.size() != projs.size()) {
        return "the projectors differ";
    }
    for (std::size_t i = 0; i < projs.size(); ++i) {
        if (info.projs[i].desc != projs[i]["desc"].to_string() || info.projs[i].active != projs[i]["active"].to_bool()) {
            return std::format("projector {} differs", i);
        }
    }
    const JSONArray& events = o["events"].to_array();
    if (e.events.extent(0) != e.epochs.size() || e.events.extent(1) != 3 || e.events.size() != events.size()) {
        return std::format("{} x {} events instead of {} x 3", e.events.extent(0), e.events.extent(1), events.size() / 3);
    }
    for (std::size_t row = 0; row < e.epochs.size(); ++row) {
        for (std::size_t col = 0; col < 3; ++col) {
            if (e.events[row, col] != events[3 * row + col].to_integer()) {
                return std::format("event {} column {} differs", row, col);
            }
        }
        const auto& epoch = *e.epochs[row];
        if (epoch.eventSample != e.events[row, 0] || epoch.event != e.events[row, 2] || epoch.tmin != e.tmin || epoch.tmax != e.tmax) {
            return std::format("epoch {} is not aligned to its event and time window", row);
        }
    }
    const JSONArray& ids = o["event_id"].to_array();
    if (e.eventId.size() != ids.size()) {
        return "event_id differs in size";
    }
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (e.eventId[i].first != ids[i][0].to_string() || e.eventId[i].second != ids[i][1].to_integer()) {
            return std::format("event_id {} differs: {} {}", i, e.eventId[i].first, e.eventId[i].second);
        }
    }
    if (e.tmin != o["tmin"].to_double() || e.tmax != o["tmax"].to_double()) {
        return std::format("tmin {} tmax {}", e.tmin, e.tmax);
    }
    const JSONArray& times = o["times"].to_array();
    if (e.times.size() != times.size()) {
        return "the times differ in number";
    }
    for (std::size_t i = 0; i < times.size(); ++i) {
        if (e.times[i] != times[i].to_double()) {
            return std::format("time {} differs", i);
        }
    }
    const JSONValue& baseline = o["baseline"];
    if (baseline.is_null() ? (e.baselineMin || e.baselineMax) : (e.baselineMin.value_or(-1e300) != baseline[0].to_double() || e.baselineMax.value_or(-1e300) != baseline[1].to_double())) {
        return "the baseline differs";
    }
    const JSONArray& selection = o["selection"].to_array();
    if (e.epochs.selection.size() != selection.size()) {
        return "the selection differs";
    }
    for (std::size_t i = 0; i < selection.size(); ++i) {
        if (e.epochs.selection[i] != selection[i].to_integer()) {
            return "the selection differs";
        }
    }
    const JSONArray& dropLog = o["drop_log"].to_array();
    if (e.epochs.drop_log.size() != dropLog.size()) {
        return std::format("{} drop log entries instead of {}", e.epochs.drop_log.size(), dropLog.size());
    }
    for (std::size_t i = 0; i < dropLog.size(); ++i) {
        std::vector<std::string> reasons;
        for (const JSONValue& r : dropLog[i].to_array()) {
            reasons.emplace_back(r.to_string());
        }
        if (e.epochs.drop_log[i] != reasons) {
            return std::format("drop log entry {} differs", i);
        }
    }
    if (o["metadata"].is_null() != !e.metadata.has_value()) {
        return "the metadata differ";
    }
    if (e.metadata) {
        const JSONArray& mine = e.metadata->array();
        const JSONArray& expected = o["metadata"].to_array();
        if (mine.size() != expected.size()) {
            return "the metadata differ in rows";
        }
        for (std::size_t i = 0; i < mine.size(); ++i) {
            if (!same_json(mine[i], expected[i])) {
                return std::format("metadata record {} differs", i);
            }
        }
    }
    const JSONArray& annotations = o["annotations"].to_array();
    if (e.annotations.size() != annotations.size()) {
        return std::format("{} annotations instead of {}", e.annotations.size(), annotations.size());
    }
    for (std::size_t i = 0; i < annotations.size(); ++i) {
        const Annotation& a = e.annotations[i];
        if (a.onset != annotations[i]["onset"].to_double() || a.duration != annotations[i]["duration"].to_double() || a.description != annotations[i]["description"].to_string()) {
            return std::format("annotation {} differs: {} {} {}", i, a.onset, a.duration, a.description);
        }
    }
    if (e.reject != limits(o["reject"]) || e.flat != limits(o["flat"])) {
        return "reject or flat differ";
    }

    // The data: as stored bit for bit, as computed within 1e-9 of the largest magnitude of a unit
    const std::vector<double> data = flat_data(e);
    if (exactData) {
        return sha_of(data) == o["sha256"].to_string() ? std::string() : std::string("the data differ");
    }
    const std::size_t nchan = names.size();
    const std::size_t nsamp = times.size();
    std::map<std::int64_t, double> largest;
    for (std::size_t c = 0; c < nchan; ++c) {
        double& l = largest[o["units"][c].to_integer()];
        l = std::max(l, o["channel_absmax"][c].to_double());
    }
    const auto tolerance = [&](std::size_t c) {
        return 1e-9 * largest[o["units"][c].to_integer()] + 1e-300;
    };
    const JSONArray& head = o["data_head"].to_array();
    for (std::size_t i = 0; i < head.size(); ++i) {
        const std::size_t c = (i / nsamp) % nchan;
        if (!(std::abs(data[i] - head[i].to_double()) <= tolerance(c))) {
            return std::format("value {} (channel {}) differs: {} instead of {}", i, c, data[i], head[i].to_double());
        }
    }
    for (std::size_t c = 0; c < nchan; ++c) {
        double sum = 0.0;
        for (std::size_t ep = 0; ep < e.epochs.size(); ++ep) {
            for (std::size_t s = 0; s < nsamp; ++s) {
                sum += data[((ep * nchan) + c) * nsamp + s];
            }
        }
        if (!(std::abs(sum - o["channel_sum"][c].to_double()) <= tolerance(c) * static_cast<double>(e.epochs.size() * nsamp))) {
            return std::format("the sum of channel {} differs: {} instead of {}", c, sum, o["channel_sum"][c].to_double());
        }
    }
    return {};
}

/**
 * A copy of the FIFF file @p from in which @p change gives what replaces each tag: the tag itself, others, or nothing.
 * Blocks are tags too; the copy has no directory, so it is read tag by tag.
 */
void rewrite(const std::filesystem::path& from, const std::filesystem::path& to, const std::function<std::vector<FIFFTag>(FIFFTag&)>& change)
{
    auto in = FIFFStream::open(from);
    auto out = FIFFStream::start_file(to);
    if (!in || !out) {
        return;
    }
    for (const FIFFDirEntry& entry : in->dir()) {
        if (entry.kind == FIFF_FILE_ID || entry.kind == FIFF_DIR_POINTER || entry.kind == FIFF_DIR || entry.kind == FIFF_FREE_LIST) {
            continue;
        }
        std::optional<FIFFTag> tag = in->read_tag(entry.pos);
        if (!tag) {
            continue;
        }
        for (const FIFFTag& written : change(*tag)) {
            out->write_tag(written);
        }
    }
    out->end_file();
}

/** A tag of one 32-bit integer. */
FIFFTag int_tag(fiff_int_t kind, std::int32_t value)
{
    FIFFTag tag;
    tag.kind = kind;
    tag.type = FIFFT_INT;
    tag.next = FIFFV_NEXT_SEQ;
    tag.resize(4);
    std::memcpy(tag.data(), &value, 4);
    return tag;
}

/** A tag of a string. */
FIFFTag string_tag(fiff_int_t kind, std::string_view text)
{
    FIFFTag tag;
    tag.kind = kind;
    tag.type = FIFFT_STRING;
    tag.next = FIFFV_NEXT_SEQ;
    tag.assign(std::as_bytes(std::span(text.data(), text.size())));
    return tag;
}

/** Whether @p tag starts or ends a block of @p block. */
bool bounds(const FIFFTag& tag, fiff_int_t block)
{
    return (tag.kind == FIFF_BLOCK_START || tag.kind == FIFF_BLOCK_END) && tag.size() >= 4 && *tag.to_int() == block;
}

BIDSPath bids_path(const std::string& key)
{
    // "datatype/task.ext"
    const std::size_t slash = key.find('/');
    const std::size_t dot = key.find('.');
    BIDSPath path;
    path.set_root(kData / "bids");
    path.set_subject("01");
    path.set_datatype(key.substr(0, slash));
    path.set_task(key.substr(slash + 1, dot - slash - 1));
    path.set_suffix(key.substr(0, slash));
    path.set_extension(key.substr(dot));
    return path;
}

} // namespace

//=============================================================================================================

class TestIoEpochsPython
{
public:
    void readsEpochsLikeMnePython()
    {
        const JSONObject& files = oracle()["files"].to_object();
        MNE_COMPARE(files.size(), std::size_t{4});
        for (const auto& member : files) {
            const std::string key(member.key());
            const std::string name = key.substr(0, key.find(':'));
            const bool proj = key.ends_with(":proj");
            auto read = read_epochs(kData / name, proj);
            MNE_VERIFY2(read.has_value(), (key + ": " + (read ? std::string() : read.error().what())).c_str());
            if (read) {
                const std::string diff = check(*read, member.value().to_object(), !proj);
                MNE_VERIFY2(diff.empty(), (key + ": " + diff).c_str());
            }
        }
    }

    void readsBidsEpochsLikeMneBids()
    {
        const JSONObject& recordings = oracle()["bids"].to_object();
        MNE_COMPARE(recordings.size(), std::size_t{4});
        for (const auto& member : recordings) {
            const std::string key(member.key());
            auto read = read_epochs_bids(bids_path(key));
            MNE_VERIFY2(read.has_value(), (key + ": " + (read ? std::string() : read.error().what())).c_str());
            if (read) {
                const std::string diff = check(*read, member.value().to_object(), false);
                MNE_VERIFY2(diff.empty(), (key + ": " + diff).c_str());
            }
        }
    }

    void readsBidsVariantsLikeMneBids()
    {
        // Copies of bids/ with other events.tsv, scans.tsv and channels.tsv, read as mne-bids reads them (or refused)
        const JSONObject& variants = oracle()["bids_variants"].to_object();
        MNE_VERIFY(variants.size() >= std::size_t{10});
        for (const auto& member : variants) {
            const std::string key(member.key());
            const JSONObject& variant = member.value().to_object();
            const TemporaryDirectory dir;
            std::filesystem::copy(kData / "bids", dir.path() / "bids", std::filesystem::copy_options::recursive);
            for (const auto& file : variant["files"].to_object()) {
                std::ofstream(dir.path() / "bids" / path_from_utf8(std::string(file.key())), std::ios::binary) << file.value().to_string();
            }
            BIDSPath path = bids_path(variant["recording"].to_std_string());
            path.set_root(dir.path() / "bids");
            auto read = read_epochs_bids(path);
            const JSONObject& expected = variant["expected"].to_object();
            if (expected.contains("error")) {
                MNE_VERIFY2(!read.has_value(), (key + ": read, mne-bids refuses it: " + expected["message"].to_std_string()).c_str());
                continue;
            }
            MNE_VERIFY2(read.has_value(), (key + ": " + (read ? std::string() : read.error().what())).c_str());
            if (read) {
                const std::string diff = check(*read, expected, false);
                MNE_VERIFY2(diff.empty(), (key + ": " + diff).c_str());
            }
        }
    }

    void readsAndRefusesChangedFiffFiles()
    {
        // sample-epo.fif rewritten tag by tag: the forms MNE-Python reads (old block kinds, no event names, no
        // selection or drop log, events with negative samples) and damaged files
        const TemporaryDirectory dir;
        const std::filesystem::path original = kData / "sample-epo.fif";
        const auto want = read_epochs(original);
        MNE_VERIFY(want.has_value());
        int n = 0;
        const auto changed = [&](const std::function<std::vector<FIFFTag>(FIFFTag&)>& change) {
            const std::filesystem::path path = dir.file_path(std::format("changed{}-epo.fif", n++));
            rewrite(original, path, change);
            return read_epochs(path);
        };
        const auto keep = [](FIFFTag& tag) {
            return std::vector<FIFFTag>{tag};
        };
        // The same epochs: the data, calibrated and projected by MNE-CPP, within 1e-12 of the largest magnitude
        const auto same = [&want](const Expected<EpochsFile>& got) {
            if (!got || got->epochs.size() != want->epochs.size() || got->info.ch_names != want->info.ch_names || got->eventId != want->eventId || got->epochs.selection != want->epochs.selection) {
                return false;
            }
            if (got->events.extent(0) != want->events.extent(0) || got->events.extent(1) != 3 || !std::ranges::equal(got->times.view(), want->times.view())) {
                return false;
            }
            for (std::size_t row = 0; row < got->events.extent(0); ++row) {
                for (std::size_t col = 0; col < 3; ++col) {
                    if (got->events[row, col] != want->events[row, col]) {
                        return false;
                    }
                }
            }
            const std::vector<double> mine = flat_data(*got);
            const std::vector<double> theirs = flat_data(*want);
            double largest = 0.0;
            double worst = 0.0;
            for (std::size_t i = 0; i < mine.size() && i < theirs.size(); ++i) {
                largest = std::max(largest, std::abs(theirs[i]));
                worst = std::max(worst, std::abs(mine[i] - theirs[i]));
            }
            return mine.size() == theirs.size() && worst <= 1e-12 * largest;
        };
        MNE_VERIFY(same(changed(keep)));

        // MNE-Python before 0.11: the epochs block 122 and the baseline tags 304 and 305
        const auto read122 = changed([](FIFFTag& tag) {
            if (bounds(tag, FIFFB_MNE_EPOCHS)) {
                return std::vector<FIFFTag>{int_tag(tag.kind, 122)};
            }
            if (tag.kind == FIFF_MNE_BASELINE_MIN || tag.kind == FIFF_MNE_BASELINE_MAX) {
                tag.kind = tag.kind == FIFF_MNE_BASELINE_MIN ? 304 : 305;
            }
            return std::vector<FIFFTag>{tag};
        });
        MNE_VERIFY(same(read122) && read122->baselineMin == want->baselineMin && read122->baselineMax == want->baselineMax);

        // Without names the ids name the events (str(id), sorted); without selection and drop log: every epoch kept
        bool inEvents = false;
        const auto plain = changed([&inEvents](FIFFTag& tag) {
            if (bounds(tag, FIFFB_MNE_EVENTS)) {
                inEvents = tag.kind == FIFF_BLOCK_START;
            }
            if ((inEvents && tag.kind == FIFF_DESCRIPTION) || tag.kind == FIFF_MNE_EPOCHS_SELECTION || tag.kind == FIFF_MNE_EPOCHS_DROP_LOG) {
                return std::vector<FIFFTag>{};
            }
            return std::vector<FIFFTag>{tag};
        });
        MNE_VERIFY(plain.has_value());
        if (plain) {
            std::vector<std::pair<std::string, int>> ids;
            for (const auto& [name, id] : want->eventId) {
                ids.emplace_back(std::to_string(id), id);
            }
            std::ranges::sort(ids, {}, &std::pair<std::string, int>::second);
            MNE_VERIFY(plain->eventId == ids);
            MNE_COMPARE(plain->epochs.selection.size(), want->epochs.size());
            MNE_COMPARE(plain->epochs.selection.back(), static_cast<int>(want->epochs.size()) - 1);
            MNE_VERIFY(std::ranges::all_of(plain->epochs.drop_log, [](const auto& reasons) { return reasons.empty(); }));
        }

        // FIFF stores successive triples. Keep a nonzero previous id and adjacent samples beyond float precision.
        const auto adjacent = changed([](FIFFTag& tag) {
            constexpr std::array<std::int32_t, 6> triples{16777216, 0, 1, 16777217, 1, 2};
            if (tag.kind == FIFF_MNE_EVENT_LIST && tag.size() >= sizeof(triples)) {
                std::memcpy(tag.data() + tag.size() - sizeof(triples), triples.data(), sizeof(triples));
            }
            return std::vector<FIFFTag>{tag};
        });
        MNE_VERIFY(adjacent && adjacent->epochs.size() >= 2);
        const std::size_t lastRow = adjacent->epochs.size() - 1;
        MNE_COMPARE(adjacent->epochs[lastRow - 1]->eventSample, 16777216);
        MNE_COMPARE(adjacent->epochs[lastRow]->eventSample, 16777217);
        MNE_COMPARE((adjacent->events[lastRow, 1]), 1);
        MNE_COMPARE(adjacent->epochs[lastRow]->event, 2);

        // Events with a negative sample: numbered 1, 2, ... as MNE-Python does ("Incorrect events detected on disk")
        const auto negative = changed([](FIFFTag& tag) {
            if (tag.kind == FIFF_MNE_EVENT_LIST && tag.size() >= 12) {
                const std::int32_t below = -5;
                std::memcpy(tag.data(), &below, 4);
            }
            return std::vector<FIFFTag>{tag};
        });
        MNE_VERIFY(negative.has_value());
        if (negative) {
            MNE_COMPARE(negative->events.extent(0), want->epochs.size());
            for (std::size_t i = 0; i < negative->events.extent(0); ++i) {
                MNE_COMPARE((negative->events[i, 0]), static_cast<int>(i) + 1);
                MNE_COMPARE(negative->epochs[i]->eventSample, static_cast<int>(i) + 1);
                MNE_COMPARE((negative->events[i, 1]), (want->events[i, 1]));
                MNE_COMPARE((negative->events[i, 2]), (want->events[i, 2]));
            }
        }

        // Damaged or not read: no measurement info, continued in another file, a broken event list, metadata or drop
        // log, no epochs block, no first sample, complex or integer epochs, fewer samples than the epochs need
        int skip = 0;
        const auto noInfo = changed([&skip](FIFFTag& tag) {
            if (bounds(tag, FIFFB_MEAS_INFO)) {
                skip += tag.kind == FIFF_BLOCK_START ? 1 : -1;
                return std::vector<FIFFTag>{};
            }
            return skip > 0 ? std::vector<FIFFTag>{} : std::vector<FIFFTag>{tag};
        });
        MNE_COMPARE(noInfo.error().code, ErrorCode::Format);
        bool referenced = false;
        const auto continued = changed([&referenced](FIFFTag& tag) {
            if (!referenced && bounds(tag, FIFFB_MEAS) && tag.kind == FIFF_BLOCK_START) {
                referenced = true;
                return std::vector<FIFFTag>{tag, int_tag(FIFF_BLOCK_START, FIFFB_REF), int_tag(FIFF_REF_ROLE, FIFFV_ROLE_NEXT_FILE), int_tag(FIFF_BLOCK_END, FIFFB_REF)};
            }
            return std::vector<FIFFTag>{tag};
        });
        MNE_COMPARE(continued.error().code, ErrorCode::Unsupported);
        const auto broken = [&](fiff_int_t kind, const std::function<void(FIFFTag&)>& damage) {
            return changed([kind, &damage](FIFFTag& tag) {
                if (tag.kind == kind) {
                    damage(tag);
                }
                return std::vector<FIFFTag>{tag};
            });
        };
        MNE_COMPARE(broken(FIFF_MNE_EVENT_LIST, [](FIFFTag& tag) { tag.resize(8); }).error().code, ErrorCode::Format);
        MNE_COMPARE(broken(FIFF_MNE_EPOCHS_DROP_LOG, [](FIFFTag& tag) { tag = string_tag(tag.kind, "{}"); }).error().code, ErrorCode::Format);
        MNE_COMPARE(broken(FIFF_FIRST_SAMPLE, [](FIFFTag& tag) { tag.kind = FIFF_NOP; }).error().code, ErrorCode::Format);
        MNE_COMPARE(broken(FIFF_LAST_SAMPLE, [](FIFFTag& tag) { *reinterpret_cast<std::int32_t*>(tag.data()) += 1; }).error().code, ErrorCode::Format);
        MNE_COMPARE(broken(FIFF_EPOCH, [](FIFFTag& tag) {
                        // a consistent complex matrix: every value followed by an imaginary part of zero
                        std::int32_t ndim = 0;
                        std::memcpy(&ndim, tag.data() + tag.size() - sizeof(ndim), sizeof(ndim));
                        const std::size_t values = tag.size() - ((static_cast<std::size_t>(ndim) + 1) * sizeof(std::int32_t));
                        std::vector<std::byte> bytes(tag.data(), tag.data() + tag.size());
                        std::vector<std::byte> complex;
                        complex.reserve(bytes.size() + values);
                        for (std::size_t at = 0; at < values; at += sizeof(float)) {
                            complex.insert(complex.end(), bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.begin() + static_cast<std::ptrdiff_t>(at + sizeof(float)));
                            complex.insert(complex.end(), sizeof(float), std::byte{0});
                        }
                        complex.insert(complex.end(), bytes.begin() + static_cast<std::ptrdiff_t>(values), bytes.end());
                        tag.resize(complex.size());
                        std::memcpy(tag.data(), complex.data(), complex.size());
                        tag.type = FIFFT_MATRIX | FIFFT_COMPLEX_FLOAT;
                    }).error()
                        .code,
                    ErrorCode::Unsupported);
        MNE_COMPARE(broken(FIFF_EPOCH, [](FIFFTag& tag) { tag.type = FIFFT_MATRIX | FIFFT_INT; }).error().code, ErrorCode::Format);
        bool inMetadata = false;
        const auto metadata = changed([&inMetadata](FIFFTag& tag) {
            if (bounds(tag, FIFFB_MNE_METADATA)) {
                inMetadata = tag.kind == FIFF_BLOCK_START;
            } else if (inMetadata && tag.kind == FIFF_DESCRIPTION) {
                return std::vector<FIFFTag>{string_tag(FIFF_DESCRIPTION, "{\"trial\": 1}")};
            }
            return std::vector<FIFFTag>{tag};
        });
        MNE_COMPARE(metadata.error().code, ErrorCode::Format);
        const auto noEpochs = changed([](FIFFTag& tag) { return bounds(tag, FIFFB_MNE_EPOCHS) ? std::vector<FIFFTag>{int_tag(tag.kind, 999)} : std::vector<FIFFTag>{tag}; });
        MNE_COMPARE(noEpochs.error().code, ErrorCode::Format);
    }

    void refusesOtherFiles()
    {
        const TemporaryDirectory dir;
        MNE_VERIFY(!read_epochs(kData / "missing-epo.fif"));
        // A FIFF file without epochs, and epochs cut short
        const std::filesystem::path raw = std::filesystem::path(MNE_TEST_DATA_ROOT) / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
        if (std::filesystem::exists(raw)) {
            MNE_COMPARE(read_epochs(raw).error().code, ErrorCode::Format);
        }
        std::filesystem::copy_file(kData / "sample-epo.fif", dir.file_path("cut-epo.fif"));
        std::filesystem::resize_file(dir.file_path("cut-epo.fif"), 30000);
        MNE_VERIFY(!read_epochs(dir.file_path("cut-epo.fif")));
        MNE_VERIFY(!read_epochs(kData / "epochs_oracle.json"));

        // BIDS: a missing recording, an unsupported format, a continuous file without EpochLength, channels.tsv of
        // other channels and with duplicates
        BIDSPath missing = bids_path("eeg/none.edf");
        MNE_COMPARE(read_epochs_bids(missing).error().code, ErrorCode::NotFound);
        std::filesystem::copy(kData / "bids", dir.path() / "bids", std::filesystem::copy_options::recursive);
        const std::filesystem::path eeg = dir.path() / "bids" / "sub-01" / "eeg";
        BIDSPath path = bids_path("eeg/tiles.edf");
        path.set_root(dir.path() / "bids");
        std::filesystem::copy_file(eeg / "sub-01_task-tiles_eeg.edf", eeg / "sub-01_task-tiles_eeg.xyz");
        BIDSPath other(path);
        other.set_extension(".xyz");
        MNE_COMPARE(read_epochs_bids(other).error().code, ErrorCode::InvalidArgument);
        std::ofstream(eeg / "sub-01_task-tiles_eeg.json") << "{\"RecordingType\": \"epoched\"}";
        MNE_COMPARE(read_epochs_bids(path).error().code, ErrorCode::InvalidArgument);
        BIDSPath fixed = bids_path("eeg/fixed.edf");
        fixed.set_root(dir.path() / "bids");
        std::ofstream(eeg / "sub-01_task-fixed_channels.tsv") << "name\ttype\nFz\tEEG\nCz\tEEG\nPz\tEEG\nO1\tEEG\n";
        MNE_COMPARE(read_epochs_bids(fixed).error().code, ErrorCode::InvalidArgument);
        std::ofstream(eeg / "sub-01_task-fixed_channels.tsv") << "name\ttype\nFz\tEEG\nFz\tEEG\nPz\tEEG\nEOG\tEOG\n";
        MNE_COMPARE(read_epochs_bids(fixed).error().code, ErrorCode::InvalidArgument);
        // channels.tsv of other length and without names: its metadata are skipped; types BIDS does not know: misc
        std::ofstream(eeg / "sub-01_task-fixed_channels.tsv") << "name\ttype\tstatus\nFz\tWHAT\tbad\nCz\tEEG\tgood\n";
        auto skipped = read_epochs_bids(fixed);
        MNE_VERIFY(skipped.has_value() && skipped->info.chs[0].kind == FIFFV_MISC_CH && skipped->info.bads == StringList({"Fz"}));
        std::ofstream(eeg / "sub-01_task-fixed_channels.tsv") << "type\nEEG\n";
        MNE_VERIFY(read_epochs_bids(fixed).has_value());
    }
};

//=============================================================================================================

MNE_TEST_MAIN(TestIoEpochsPython, MNE_TEST(readsEpochsLikeMnePython), MNE_TEST(readsBidsEpochsLikeMneBids), MNE_TEST(readsBidsVariantsLikeMneBids), MNE_TEST(readsAndRefusesChangedFiffFiles), MNE_TEST(refusesOtherFiles))
