//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_eeglab_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_mat_v73, read_raw_eeglab and read_epochs_eeglab against MNE-Python 1.13.2.
 *
 * The expected values were generated with MNE-Python 1.13.2 and pymatreader 1.3.2 (data/make_eeglab_oracle.py,
 * eeglab_oracle.json): what MNE-Python reads from EEGLAB .set files in MATLAB v7.3 format (channels, positions in
 * the head frame, digitization points, data bit for bit by SHA-256, annotations, events) and what h5py reads
 * from them as MAT-files. The committed files are written in MATLAB's v7.3 layout by the generator; the files of
 * MNE-Python's testing data (written by MATLAB) are read where MNE's testing data is (MNE_DATA, ~/mne_data).
 *
 * MNE-Python behaviour not implemented here: MNE-Python 1.13 takes the fiducials of EEG.chaninfo.nodatchans as
 * stored (EEGLAB's X anterior, Y left, in the file's unit) while it turns the channel positions into its head
 * frame and metres; MNE-CPP turns both alike (fiducials-h5.set).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/io/eeglab/eeglab_reader.h>
#include <mne/io/matlab/matlab_file.h>
#include <mne/io/raw_reader.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

const std::filesystem::path kData = EEGLAB_TEST_DATA_DIR;

JSONDocument load(const char* name)
{
    return JSONDocument::from_json(read_text_file(kData / name).value_or(std::string()));
}

/** EEGLAB/ of MNE-Python's testing data (MNE_DATA or ~/mne_data), or an empty path. */
std::filesystem::path testing_data()
{
    std::vector<std::filesystem::path> roots;
    if (const char* env = std::getenv("MNE_DATA"); env != nullptr && *env != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        roots.emplace_back(env);
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') { // NOLINT(concurrency-mt-unsafe): read-only
        roots.emplace_back(std::filesystem::path(home) / "mne_data");
    }
    for (const auto& root : roots) {
        if (std::filesystem::exists(root / "MNE-testing-data" / "EEGLAB" / "test_raw_h5.set")) {
            return root / "MNE-testing-data" / "EEGLAB";
        }
    }
    return {};
}

std::string sha_of(const Eigen::MatrixXd& m)
{
    SHA256 sha;
    for (Eigen::Index r = 0; r < m.rows(); ++r) {
        for (Eigen::Index c = 0; c < m.cols(); ++c) {
            const auto bits = std::bit_cast<std::uint64_t>(m(r, c));
            std::array<std::byte, 8> bytes{};
            for (std::size_t i = 0; i < 8; ++i) {
                bytes[i] = static_cast<std::byte>((bits >> (8 * i)) & 0xFF);
            }
            sha.update(bytes);
        }
    }
    std::string out;
    for (const std::byte b : sha.digest()) {
        out += std::format("{:02x}", static_cast<unsigned>(b));
    }
    return out;
}

/** A value of the oracle (null for NaN) against one MNE-CPP holds in single precision. */
bool same_float(float mine, const JSONValue& expected)
{
    return expected.is_null() ? std::isnan(mine) : mine == static_cast<float>(expected.to_double());
}

std::string check_info(const Info& info, const JSONObject& o)
{
    if (info.sfreq != static_cast<float>(o["sfreq"].to_double())) {
        return "sfreq differs";
    }
    const JSONArray& chs = o["chs"].to_array();
    if (std::ssize(info.chs) != std::ssize(chs)) {
        return std::format("{} channels instead of {}", info.chs.size(), chs.size());
    }
    for (std::size_t i = 0; i < chs.size(); ++i) {
        const ChannelInfo& ch = info.chs[i];
        const JSONObject& c = chs[i].to_object();
        if (ch.ch_name != c["name"].to_string() || ch.kind != c["kind"].to_integer() || ch.chpos.coil_type != c["coil_type"].to_integer() || ch.unit != c["unit"].to_integer() || ch.coord_frame != c["coord_frame"].to_integer() || ch.cal != static_cast<float>(c["cal"].to_double())) {
            return std::format("channel {} ({}) differs", i, ch.ch_name);
        }
        const JSONArray& loc = c["loc"].to_array();
        Eigen::Matrix<float, 12, 1> mine;
        mine << ch.chpos.r0, ch.chpos.ex, ch.chpos.ey, ch.chpos.ez;
        for (int k = 0; k < 12; ++k) {
            if (!same_float(mine[k], loc[static_cast<std::size_t>(k)])) {
                return std::format("the location of {} differs at {}", ch.ch_name, k);
            }
        }
    }
    const JSONArray& dig = o["dig"].to_array();
    if (std::ssize(info.dig) != std::ssize(dig)) {
        return std::format("{} digitization points instead of {}", info.dig.size(), dig.size());
    }
    for (std::size_t i = 0; i < dig.size(); ++i) {
        const JSONObject& d = dig[i].to_object();
        const JSONArray& r = d["r"].to_array();
        if (info.dig[i].kind != d["kind"].to_integer() || info.dig[i].ident != d["ident"].to_integer() || info.dig[i].coord_frame != d["coord_frame"].to_integer() || !same_float(info.dig[i].r[0], r[0]) || !same_float(info.dig[i].r[1], r[1]) || !same_float(info.dig[i].r[2], r[2])) {
            return std::format("digitization point {} differs: {} {} ({}, {}, {})", i, info.dig[i].kind, info.dig[i].ident, info.dig[i].r[0], info.dig[i].r[1], info.dig[i].r[2]);
        }
    }
    return {};
}

std::string check_file(const std::filesystem::path& path, const JSONObject& o)
{
    if (o["kind"].to_string() == "raw") {
        auto raw = read_raw_eeglab(path);
        if (!raw) {
            return raw.error().what();
        }
        const std::string info = check_info(raw->info, o["info"].to_object());
        if (!info.empty()) {
            return info;
        }
        Eigen::MatrixXd data;
        Eigen::MatrixXd times;
        if (!raw->read_raw_segment(data, times) || data.cols() != o["n_times"].to_integer()) {
            return "the data cannot be read";
        }
        if (sha_of(data) != o["data"].to_object()["sha256"].to_string()) {
            return "the data differ";
        }
        const JSONObject& a = o["annotations"].to_object();
        const JSONArray& onset = a["onset"].to_array();
        if (raw->annotations.size() != onset.size()) {
            return std::format("{} annotations instead of {}", raw->annotations.size(), onset.size());
        }
        for (std::size_t i = 0; i < onset.size(); ++i) {
            const Annotation& an = raw->annotations[i];
            const double duration = a["duration"].to_array()[i].is_null() ? NAN : a["duration"].to_array()[i].to_double();
            if (an.onset != onset[i].to_double() || an.description != a["description"].to_array()[i].to_string() || !(an.duration == duration || (std::isnan(an.duration) && std::isnan(duration)))) {
                return std::format("annotation {} differs: {} {} {}", i, an.onset, an.duration, an.description);
            }
        }
        return {};
    }
    auto epochs = read_epochs_eeglab(path);
    if (!epochs) {
        return epochs.error().what();
    }
    const std::string info = check_info(epochs->info, o["info"].to_object());
    if (!info.empty()) {
        return info;
    }
    Eigen::MatrixXd all(static_cast<Eigen::Index>(epochs->epochs.size()) * epochs->info.nchan, epochs->times.size());
    for (std::size_t e = 0; e < epochs->epochs.size(); ++e) {
        all.middleRows(static_cast<Eigen::Index>(e) * epochs->info.nchan, epochs->info.nchan) = epochs->epochs[e]->data;
    }
    if (sha_of(all) != o["data"].to_object()["sha256"].to_string()) {
        return "the epochs differ";
    }
    const JSONArray& events = o["events"].to_array();
    if (epochs->events.size() != std::ssize(events)) {
        return "the events differ";
    }
    for (Eigen::Index i = 0; i < epochs->events.size(); ++i) {
        if (epochs->events(i / 3, i % 3) != events[static_cast<std::size_t>(i)].to_integer()) {
            return "the events differ";
        }
    }
    const JSONObject& ids = o["event_id"].to_object();
    if (ids.size() != epochs->eventId.size()) {
        return "event_id differs";
    }
    for (const auto& [name, id] : epochs->eventId) {
        if (!ids.contains(name) || ids[name].to_integer() != id) {
            return "event_id differs";
        }
    }
    const JSONArray& times = o["times"].to_array();
    for (Eigen::Index s = 0; s < epochs->times.size(); ++s) {
        if (epochs->times[s] != times[static_cast<std::size_t>(s)].to_double()) {
            return "the times differ";
        }
    }
    return {};
}

/** The variables read_mat_v73 reads against h5py's (an oracle "mat" entry). */
std::string check_mat(const std::filesystem::path& path, const JSONObject& o)
{
    if (!is_mat_v73(path)) {
        return "not recognised as a v7.3 MAT-file";
    }
    auto variables = read_mat_v73(path);
    if (!variables) {
        return variables.error().what();
    }
    const MATLABValue* eeg = nullptr;
    for (const auto& [name, value] : *variables) {
        if (name == "EEG") {
            eeg = &value;
        }
    }
    if (eeg == nullptr || eeg->matlabClass() != MATLABClass::Struct) {
        return "no struct EEG";
    }
    std::vector<std::string> fields;
    for (const JSONValue& f : o["EEG.fields"].to_array()) {
        fields.emplace_back(f.to_string());
    }
    if (fields != eeg->fieldNames()) {
        return "the fields of EEG differ";
    }
    for (const char* key : {"srate", "nbchan", "pnts", "trials", "xmin"}) {
        const MATLABValue* v = eeg->field(key);
        const JSONObject& e = o[key].to_object();
        if (v == nullptr || v->className() != e["class"].to_string() || v->dims() != std::vector<std::uint64_t>{static_cast<std::uint64_t>(e["dims"].to_array()[0].to_integer()), static_cast<std::uint64_t>(e["dims"].to_array()[1].to_integer())} || v->scalar() != e["values"].to_array()[0].to_double()) {
            return std::format("EEG.{} differs", key);
        }
    }
    for (const char* key : {"setname", "filename"}) {
        if (!o.contains(key)) {
            continue;
        }
        const MATLABValue* v = eeg->field(key);
        if (v == nullptr || v->matlabClass() != MATLABClass::Char || v->text() != o[key].to_object()["text"].to_string()) {
            return std::format("EEG.{} differs", key);
        }
    }
    if (o.contains("event.type")) {
        const MATLABValue* events = eeg->field("event");
        const JSONArray& types = o["event.type"].to_object()["values"].to_array();
        if (events == nullptr || events->numel() != types.size()) {
            return "EEG.event differs in size";
        }
        for (std::size_t i = 0; i < types.size(); ++i) {
            const MATLABValue* t = events->field("type", i);
            const bool same = types[i].is_string() ? t->text() == types[i].to_string() : t->scalar() == types[i].to_double();
            if (!same) {
                return std::format("EEG.event({}).type differs", i + 1);
            }
        }
    }
    return {};
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIoEeglabPython
 *
 * @brief Tests MNE-CPP's MATLAB v7.3 and EEGLAB readers against MNE-Python and h5py.
 */
class TestIoEeglabPython
{
public:
    void readsMatV73LikeH5py();
    void readsGeneratedEeglabFiles();
    void readsMNETestingEeglabFiles();
    void refusesOtherFiles();
};

//=============================================================================================================

void TestIoEeglabPython::readsMatV73LikeH5py()
{
    try {
        const JSONDocument oracle = load("eeglab_oracle.json");
        const std::filesystem::path testing = testing_data();
        int checked = 0;
        for (const auto& member : oracle.object()["mat"].to_object()) {
            const std::filesystem::path path = member.key().starts_with("test_") ? testing / member.key() : kData / member.key();
            if (member.key().starts_with("test_") && testing.empty()) {
                continue;
            }
            const std::string diff = check_mat(path, member.value().to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
            ++checked;
        }
        std::printf("MATLAB v7.3: %d files read as h5py reads them\n", checked);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIoEeglabPython::readsGeneratedEeglabFiles()
{
    try {
        const JSONDocument oracle = load("eeglab_oracle.json");
        const JSONObject& files = oracle.object()["generated"].to_object();
        MNE_COMPARE(files.size(), std::size_t{4});
        for (const auto& member : files) {
            const std::string diff = check_file(kData / member.key(), member.value().to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
        }
        // read_raw() opens .set files
        auto raw = read_raw(kData / "raw-h5.set");
        MNE_VERIFY(raw.has_value() && raw->info.nchan == 8);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIoEeglabPython::readsMNETestingEeglabFiles()
{
    try {
        const std::filesystem::path testing = testing_data();
        if (testing.empty()) {
            MNE_SKIP("MNE-Python's testing data (EEGLAB) is not here");
        }
        const JSONDocument oracle = load("eeglab_oracle.json");
        const JSONObject& files = oracle.object()["testing"].to_object();
        MNE_COMPARE(files.size(), std::size_t{5});
        for (const auto& member : files) {
            const std::string diff = check_file(testing / member.key(), member.value().to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
        }
        std::printf("MNE-Python's testing data %s: 5 EEGLAB v7.3 files read as MNE-Python reads them\n", std::string(oracle.object()["testing_version"].to_string()).c_str());
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIoEeglabPython::refusesOtherFiles()
{
    try {
        MNE_VERIFY(!is_mat_v73(kData / "raw_fdt.fdt"));
        const auto notMat = read_mat_v73(kData / "raw_fdt.fdt");
        MNE_VERIFY(!notMat && notMat.error().code == ErrorCode::Format);
        const auto epochsAsRaw = read_raw_eeglab(kData / "epochs-h5.set");
        MNE_VERIFY(!epochsAsRaw && epochsAsRaw.error().code == ErrorCode::Unsupported);
        const auto rawAsEpochs = read_epochs_eeglab(kData / "raw-h5.set");
        MNE_VERIFY(!rawAsEpochs && rawAsEpochs.error().code == ErrorCode::InvalidArgument);
        const std::filesystem::path testing = testing_data();
        if (!testing.empty()) {
            // A .set file before v7.3 (MAT v5)
            const auto v5 = read_raw_eeglab(testing / "test_raw.set");
            MNE_VERIFY(!v5 && v5.error().code == ErrorCode::Unsupported);
        }
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

MNE_TEST_MAIN(TestIoEeglabPython, MNE_TEST(readsMatV73LikeH5py), MNE_TEST(readsGeneratedEeglabFiles), MNE_TEST(readsMNETestingEeglabFiles), MNE_TEST(refusesOtherFiles))
