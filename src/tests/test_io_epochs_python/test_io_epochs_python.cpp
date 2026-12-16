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
#include <mne/io/fiff/fiff_epochs_io.h>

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
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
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
    if (static_cast<std::size_t>(e.events.size()) != events.size() || e.epochs.size() * 3 != events.size()) {
        return std::format("{} events instead of {}", e.events.rows(), events.size() / 3);
    }
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (e.events(static_cast<Eigen::Index>(i / 3), static_cast<Eigen::Index>(i % 3)) != events[i].to_integer()) {
            return std::format("event {} differs", i / 3);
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
    if (static_cast<std::size_t>(e.times.size()) != times.size()) {
        return "the times differ in number";
    }
    for (std::size_t i = 0; i < times.size(); ++i) {
        if (e.times[static_cast<Eigen::Index>(i)] != times[i].to_double()) {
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

MNE_TEST_MAIN(TestIoEpochsPython, MNE_TEST(readsEpochsLikeMnePython), MNE_TEST(readsBidsEpochsLikeMneBids), MNE_TEST(refusesOtherFiles))
