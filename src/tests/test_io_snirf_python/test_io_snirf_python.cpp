//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_snirf_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_raw_snirf and write_raw_snirf against MNE-Python 1.13.2 and MNE-NIRS 0.7.3.
 *
 * The expected values were generated with MNE-Python 1.13.2 and h5py 3.16.0 (data/make_snirf_oracle.py,
 * snirf_oracle.json): what mne.io.read_raw_snirf reads from the SNIRF files of MNE-Python's testing data 0.176
 * (four small ones are committed, all fourteen are read where MNE's testing data is): sfreq, channels with their
 * kinds, coil types, calibrations, coordinate frames and positions (midpoint, source, detector, wavelength, time
 * delay or moment order), digitization points, the data bit for bit by SHA-256, annotations and meas_date; and
 * datasets as h5py reads them. MNE-CPP writes SNIRF files as mne_nirs.io.write_raw_snirf does; MNE-Python reads
 * the committed mnecpp_*.snirf back (make_snirf_oracle.py --verify, mnecpp_written_oracle.json).
 *
 * MNE-Python behaviour not implemented here: MNE-Python 1.13 divides landmarkPos3D by the length scale instead
 * of multiplying (fixed on MNE-Python's main branch), so landmarks of files in mm end up 10^6 times too far
 * away; MNE-CPP scales them as the optodes ("dig" of the oracle, MNE-Python's in "dig_mne_python").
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
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/raw.h>
#include <mne/io/hdf5/hdf5_file.h>
#include <mne/io/hdf5/hdf5_value.h>
#include <mne/io/hdf5/hdf5_writer.h>
#include <mne/io/raw_reader.h>
#include <mne/io/snirf/snirf_reader.h>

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
#include <functional>
#include <limits>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================

namespace
{

const std::filesystem::path kData = SNIRF_TEST_DATA_DIR;

JSONDocument load(const char* name)
{
    return JSONDocument::from_json(read_text_file(kData / name).value_or(std::string()));
}

/** SNIRF/ of MNE-Python's testing data (MNE_DATA or ~/mne_data), or an empty path. */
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
        if (std::filesystem::exists(root / "MNE-testing-data" / "SNIRF" / "Labnirs" / "labnirs_3wl_raw_recording.snirf")) {
            return root / "MNE-testing-data" / "SNIRF";
        }
    }
    return {};
}

template<typename T>
void append(SHA256& sha, T value)
{
    using Bits = std::conditional_t<sizeof(T) == 8, std::uint64_t, std::uint32_t>;
    const auto bits = std::bit_cast<Bits>(value);
    std::array<std::byte, sizeof(T)> bytes{};
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        bytes[i] = static_cast<std::byte>((bits >> (8 * i)) & 0xFF);
    }
    sha.update(bytes);
}

std::string hex(const SHA256& sha)
{
    return to_hex(sha.digest());
}

std::string sha_of(const Eigen::MatrixXd& m)
{
    SHA256 sha;
    for (Eigen::Index r = 0; r < m.rows(); ++r) {
        for (Eigen::Index c = 0; c < m.cols(); ++c) {
            append(sha, m(r, c));
        }
    }
    return hex(sha);
}

std::string sha_of(const std::vector<double>& v)
{
    SHA256 sha;
    for (const double x : v) {
        append(sha, x);
    }
    return hex(sha);
}

/** A value of the oracle (null for NaN) against one MNE-CPP holds in single precision. */
bool same_float(float mine, const JSONValue& expected)
{
    return expected.is_null() ? std::isnan(mine) : mine == static_cast<float>(expected.to_double());
}

Eigen::Matrix<float, 12, 1> loc_of(const ChannelInfo& ch)
{
    Eigen::Matrix<float, 12, 1> loc;
    loc << ch.chpos.r0, ch.chpos.ex, ch.chpos.ey, ch.chpos.ez;
    return loc;
}

std::string check_info(const Info& info, const JSONObject& o, const char* digKey)
{
    if (info.sfreq != static_cast<float>(o["sfreq"].to_double())) {
        return std::format("sfreq {} differs", info.sfreq);
    }
    if (std::ssize(info.chs) != o["n_chs"].to_integer() || std::ssize(info.dig) != o["n_dig"].to_integer()) {
        return std::format("{} channels and {} points instead of {} and {}", info.chs.size(), info.dig.size(), o["n_chs"].to_integer(), o["n_dig"].to_integer());
    }
    // Every channel by SHA-256, those the oracle lists in full one by one
    SHA256 channels;
    SHA256 locs;
    for (std::size_t i = 0; i < info.chs.size(); ++i) {
        const ChannelInfo& ch = info.chs[i];
        channels.update(std::format("{}{}\t{}\t{}\t{}\t{}", i == 0 ? "" : "\n", ch.ch_name, ch.kind, ch.chpos.coil_type, ch.unit, ch.coord_frame));
        const Eigen::Matrix<float, 12, 1> loc = loc_of(ch);
        for (int k = 0; k < 12; ++k) {
            append(locs, loc[k]);
        }
        bool calibrated = false;
        for (const JSONValue& cal : o["cals"].to_array()) {
            calibrated = calibrated || ch.cal == static_cast<float>(cal.to_double());
        }
        if (!calibrated) {
            return std::format("the calibration of {} differs", ch.ch_name);
        }
    }
    if (hex(channels) != o["channels_sha256"].to_string()) {
        return "the channels differ";
    }
    if (hex(locs) != o["loc_f32_sha256"].to_string()) {
        return "the channel positions differ";
    }
    const JSONArray& chs = o["chs"].to_array();
    for (std::size_t j = 0; j < chs.size(); ++j) {
        const JSONObject& c = chs[j].to_object();
        const std::size_t i = chs.size() == info.chs.size() || j < chs.size() / 2 ? j : info.chs.size() - (chs.size() - j);
        const ChannelInfo& ch = info.chs[i];
        if (ch.ch_name != c["name"].to_string() || ch.cal != static_cast<float>(c["cal"].to_double())) {
            return std::format("channel {} ({}) differs", i, ch.ch_name);
        }
        const Eigen::Matrix<float, 12, 1> loc = loc_of(ch);
        for (int k = 0; k < 12; ++k) {
            if (!same_float(loc[k], c["loc"].to_array()[static_cast<std::size_t>(k)])) {
                return std::format("the location of {} differs at {}: {}", ch.ch_name, k, loc[k]);
            }
        }
    }
    SHA256 heads;
    SHA256 points;
    for (std::size_t i = 0; i < info.dig.size(); ++i) {
        heads.update(std::format("{}{}\t{}\t{}", i == 0 ? "" : "\n", info.dig[i].kind, info.dig[i].ident, info.dig[i].coord_frame));
        for (int k = 0; k < 3; ++k) {
            append(points, info.dig[i].r[k]);
        }
    }
    if (hex(heads) != o["dig_head"].to_string()) {
        return "the kinds, idents or frames of the digitization points differ";
    }
    const JSONArray& dig = o[digKey].to_array();
    for (std::size_t j = 0; j < dig.size(); ++j) {
        const JSONObject& d = dig[j].to_object();
        const std::size_t i = dig.size() == info.dig.size() || j < 4 ? j : info.dig.size() - (dig.size() - j);
        const JSONArray& r = d["r"].to_array();
        if (!same_float(info.dig[i].r[0], r[0]) || !same_float(info.dig[i].r[1], r[1]) || !same_float(info.dig[i].r[2], r[2])) {
            return std::format("digitization point {} differs: ({}, {}, {})", i, info.dig[i].r[0], info.dig[i].r[1], info.dig[i].r[2]);
        }
    }
    if (std::string_view(digKey) == "dig" && hex(points) != o["dig_f32_sha256"].to_string()) {
        return "the digitization points differ";
    }
    if (info.meas_date[0] != o["meas_date"].to_array()[0].to_integer() || info.meas_date[1] != o["meas_date"].to_array()[1].to_integer()) {
        return std::format("meas_date {} {} differs", info.meas_date[0], info.meas_date[1]);
    }
    return {};
}

std::string check_raw(const Raw& raw, const JSONObject& o)
{
    const std::string info = check_info(raw.info, o, "dig");
    if (!info.empty()) {
        return info;
    }
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    if (!raw.read_raw_segment(data, times) || data.cols() != o["n_times"].to_integer()) {
        return "the data cannot be read";
    }
    if (sha_of(data) != o["data"].to_object()["sha256"].to_string()) {
        return "the data differ";
    }
    SHA256 annotations;
    std::string descriptions;
    for (std::size_t i = 0; i < raw.annotations.size(); ++i) {
        append(annotations, raw.annotations[i].onset);
        descriptions += (i == 0 ? "" : "\n") + raw.annotations[i].description;
    }
    for (std::size_t i = 0; i < raw.annotations.size(); ++i) {
        append(annotations, raw.annotations[i].duration);
    }
    annotations.update(descriptions);
    if (std::ssize(raw.annotations) != o["n_annotations"].to_integer() || hex(annotations) != o["annotations_sha256"].to_string()) {
        return std::format("the {} annotations differ", raw.annotations.size());
    }
    return {};
}

/** Datasets as h5py reads them (the T29.1 acceptance of SNIRF). */
std::string check_hdf5(const std::filesystem::path& path, const JSONObject& o)
{
    auto file = HDF5File::open(path);
    if (!file) {
        return file.error().what();
    }
    const HDF5Group root = file->root();
    auto values = [&](const char* name) {
        return root.dataset(name).value().read().value().toDoubles().value();
    };
    if (sha_of(values("nirs/data1/time")) != o["time_sha256"].to_string() || sha_of(values("nirs/data1/dataTimeSeries")) != o["series_sha256"].to_string()) {
        return "time or dataTimeSeries differ from h5py's";
    }
    const std::vector<double> wavelengths = values("nirs/probe/wavelengths");
    const JSONArray& expected = o["wavelengths"].to_array();
    if (wavelengths.size() != expected.size()) {
        return "the wavelengths differ from h5py's";
    }
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (wavelengths[i] != expected[i].to_double()) {
            return "the wavelengths differ from h5py's";
        }
    }
    if (root.dataset("formatVersion").value().read().value().strings().front() != o["formatVersion"].to_string()) {
        return "formatVersion differs from h5py's";
    }
    return {};
}

/** What a crafted SNIRF file holds: two channels (S1_D1 at both wavelengths) of three samples. */
struct SnirfSpec
{
    int dataType = 1;
    std::string timeUnit = "s";
    std::string lengthUnit = "mm";
    std::vector<double> times = {0.0, 0.1, 0.2};
    std::vector<double> wavelengths = {760, 850};
    bool positions3D = true;
    bool positions2D = false;
    int lists = 2;
    int source = 1;
    int firstWavelength = 1; /**< The wavelengthIndex of the first list, one more for each next. */
    std::string dataUnit;
    std::vector<std::string> labels = {"HbO", "HbR"};
    std::vector<int> typeIndex = {1, 2};
    std::vector<double> delays;
    std::vector<double> moments;
    std::string date = "2021-03-04";
    std::string time = "05:06:07.25+01:30";
    std::string manufacturer;
    std::vector<std::string> landmarkLabels;
    std::vector<double> landmarks;
    bool secondBlock = false;
};

void snirf_text(HDF5WriteGroup& group, const std::string& name, const std::string& text)
{
    group.createDataset(name, HDF5Value::fromString(text));
}

void snirf_number(HDF5WriteGroup& group, const std::string& name, std::int64_t value)
{
    group.createDataset(name, HDF5Value::fromIntegers({value}, {}, HDF5Datatype::integer(4, true)));
}

std::filesystem::path write_snirf(const TemporaryDirectory& dir, const std::string& name, const SnirfSpec& spec)
{
    HDF5Writer writer;
    HDF5WriteGroup& nirs = writer.root().createGroup("nirs");
    HDF5WriteGroup& tags = nirs.createGroup("metaDataTags");
    snirf_text(tags, "TimeUnit", spec.timeUnit);
    snirf_text(tags, "LengthUnit", spec.lengthUnit);
    snirf_text(tags, "MeasurementDate", spec.date);
    snirf_text(tags, "MeasurementTime", spec.time);
    if (!spec.manufacturer.empty()) {
        snirf_text(tags, "ManufacturerName", spec.manufacturer);
    }
    for (int block = 1; block <= (spec.secondBlock ? 2 : 1); ++block) {
        HDF5WriteGroup& data = nirs.createGroup(std::format("data{}", block));
        const std::uint64_t samples = spec.times.size();
        std::vector<double> values;
        for (std::uint64_t k = 0; k < samples * 2; ++k) {
            values.push_back(1.0 + static_cast<double>(k));
        }
        data.createDataset("dataTimeSeries", HDF5Value::fromFloats(values, {samples, 2}));
        data.createDataset("time", HDF5Value::fromFloats(spec.times, {samples}));
        for (int l = 0; l < spec.lists; ++l) {
            HDF5WriteGroup& list = data.createGroup(std::format("measurementList{}", l + 1));
            snirf_number(list, "sourceIndex", spec.source);
            snirf_number(list, "detectorIndex", 1);
            snirf_number(list, "wavelengthIndex", l + spec.firstWavelength);
            snirf_number(list, "dataType", spec.dataType);
            snirf_number(list, "dataTypeIndex", spec.typeIndex[static_cast<std::size_t>(l)]);
            if (spec.dataType == 99999) {
                snirf_text(list, "dataTypeLabel", spec.labels[static_cast<std::size_t>(l)]);
            }
            if (!spec.dataUnit.empty()) {
                snirf_text(list, "dataUnit", spec.dataUnit);
            }
        }
    }
    HDF5WriteGroup& probe = nirs.createGroup("probe");
    probe.createDataset("wavelengths", HDF5Value::fromFloats(spec.wavelengths, {spec.wavelengths.size()}));
    if (spec.positions3D) {
        probe.createDataset("sourcePos3D", HDF5Value::fromFloats({10, 20, 30}, {1, 3}));
        probe.createDataset("detectorPos3D", HDF5Value::fromFloats({30, 20, 10}, {1, 3}));
    }
    if (spec.positions2D) {
        probe.createDataset("sourcePos2D", HDF5Value::fromFloats({10, 20}, {1, 2}));
        probe.createDataset("detectorPos2D", HDF5Value::fromFloats({30, 20}, {1, 2}));
    }
    if (!spec.delays.empty()) {
        probe.createDataset("timeDelays", HDF5Value::fromFloats(spec.delays, {spec.delays.size()}));
        probe.createDataset("timeDelayWidths", HDF5Value::fromFloats(std::vector<double>(spec.delays.size(), 2.0), {spec.delays.size()}));
    }
    if (!spec.moments.empty()) {
        probe.createDataset("momentOrders", HDF5Value::fromFloats(spec.moments, {spec.moments.size()}));
    }
    if (!spec.landmarks.empty()) {
        probe.createDataset("landmarkPos3D", HDF5Value::fromFloats(spec.landmarks, {spec.landmarks.size() / 3, 3}));
        probe.createDataset("landmarkLabels", HDF5Value::fromStrings(spec.landmarkLabels, {spec.landmarkLabels.size()}));
    }
    HDF5WriteGroup& stim = nirs.createGroup("stim1");
    stim.createDataset("data", HDF5Value::fromFloats({0.1, 0.05, 1.0}, {1, 3}));
    snirf_text(stim, "name", "tap");
    const std::filesystem::path path = dir.file_path(name);
    return writer.write(path) ? path : std::filesystem::path();
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIoSnirfPython
 *
 * @brief Tests MNE-CPP's SNIRF reader and writer against MNE-Python and h5py.
 */
class TestIoSnirfPython
{
public:
    void readsCommittedFilesLikeMNEPython();
    void readsMNETestingSnirfFiles();
    void writesFilesMNEPythonReads();
    void refusesOtherData();
    void readsEveryKindOfSnirfData();
};

//=============================================================================================================

void TestIoSnirfPython::readsCommittedFilesLikeMNEPython()
{
    try {
        const JSONDocument oracle = load("snirf_oracle.json");
        const JSONObject& files = oracle.object()["committed"].to_object();
        MNE_COMPARE(files.size(), std::size_t{4});
        for (const auto& member : files) {
            const std::filesystem::path path = kData / member.key();
            const JSONObject& o = member.value().to_object();
            auto raw = read_raw(path);
            MNE_VERIFY2(raw.has_value(), (member.key() + ": " + (raw ? std::string() : std::string(raw.error().what()))).c_str());
            std::string diff = check_raw(*raw, o);
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
            diff = check_hdf5(path, o["hdf5"].to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
            SNIRFReader reader;
            MNE_VERIFY(reader.load(path).has_value());
            MNE_COMPARE(reader.sampling_rate(), o["sfreq"].to_double());
            if (o.contains("dig_mne_python")) {
                // MNE-Python 1.13 differs from MNE-CPP here only by the length scale squared
                const std::string mne = check_info(raw->info, o, "dig_mne_python");
                MNE_VERIFY2(mne.starts_with("digitization point"), (member.key() + ": " + mne).c_str());
            }
        }
        // Landmarks in mm land where the optodes are: the nasion of kernel_hb.snirf is 8.6 cm in front of the origin
        const Raw hb = read_raw_snirf(kData / "kernel_hb.snirf").value();
        MNE_COMPARE(hb.info.dig[1].ident, 2);
        MNE_VERIFY(std::abs(hb.info.dig[1].r[1] - 0.086f) < 1e-7f);
        MNE_VERIFY(hb.info.chs[0].chpos.ex.norm() < 0.12f);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIoSnirfPython::readsMNETestingSnirfFiles()
{
    try {
        const std::filesystem::path testing = testing_data();
        if (testing.empty()) {
            MNE_SKIP("MNE-Python's testing data (SNIRF) is not here");
        }
        const JSONDocument oracle = load("snirf_oracle.json");
        const JSONObject& files = oracle.object()["testing"].to_object();
        MNE_COMPARE(files.size(), std::size_t{14});
        for (const auto& member : files) {
            auto raw = read_raw_snirf(testing / member.key());
            MNE_VERIFY2(raw.has_value(), (member.key() + ": " + (raw ? std::string() : std::string(raw.error().what()))).c_str());
            std::string diff = check_raw(*raw, member.value().to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
            diff = check_hdf5(testing / member.key(), member.value().to_object()["hdf5"].to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
        }
        std::printf("MNE-Python's testing data %s: 14 SNIRF files read as MNE-Python reads them\n", std::string(oracle.object()["testing_version"].to_string()).c_str());
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIoSnirfPython::writesFilesMNEPythonReads()
{
    try {
        const TemporaryDirectory dir("test_io_snirf_python");
        const char* fixtures = std::getenv("MNE_CPP_SNIRF_FIXTURE_DIR"); // NOLINT(concurrency-mt-unsafe): read-only
        const std::filesystem::path out = fixtures != nullptr ? std::filesystem::path(fixtures) : dir.path();
        const JSONDocument read = load("mnecpp_written_oracle.json");
        const JSONDocument oracle = load("snirf_oracle.json");
        const JSONObject& original = oracle.object()["committed"].to_object();
        const std::array<const char*, 3> sources{"kernel_hb.snirf", "mne_nirs_cw.snirf", "labnirs_3wl_cw.snirf"};
        for (const char* source : sources) {
            SNIRFReader reader;
            MNE_VERIFY(reader.load(kData / source).has_value());
            const Raw raw = read_raw_snirf(kData / source).value();
            MNE_VERIFY2(write_raw_snirf(out / (std::string("mnecpp_") + source), raw, reader.sampling_rate()).has_value(), source);
        }
        for (const char* source : sources) {
            const std::string name = std::string("mnecpp_") + source;
            MNE_VERIFY2(read_file_bytes(out / name).value() == read_file_bytes(kData / name).value(), (name + ": the bytes changed; rerun make_snirf_oracle.py --verify").c_str());
            // MNE-Python reads from MNE-CPP's file what MNE-CPP read from the original: the same data and
            // annotations bit for bit, channels and positions
            const JSONObject& mne = read.object()["files"].to_object()[name].to_object();
            const JSONObject& before = original[source].to_object();
            MNE_COMPARE(std::string(mne["data"].to_object()["sha256"].to_string()), std::string(before["data"].to_object()["sha256"].to_string()));
            MNE_COMPARE(std::string(mne["annotations_sha256"].to_string()), std::string(before["annotations_sha256"].to_string()));
            MNE_COMPARE(std::string(mne["dig_head"].to_string()), std::string(before["dig_head"].to_string()));
            // MNE-CPP keeps positions in single precision (so midpoints may move by an ulp) and the time stamps
            // i / sfreq give MNE-Python back the sampling rate to the last bits
            MNE_VERIFY(std::abs(mne["sfreq"].to_double() - before["sfreq"].to_double()) <= 1e-14 * before["sfreq"].to_double());
            // MNE-NIRS stores the frame of the first digitization point as MNE_coordFrame, which the channels then
            // take (channels without a frame next to fsaverage fiducials in the head frame come back in it)
            const JSONArray& chs = mne["chs"].to_array();
            MNE_COMPARE(chs.size(), before["chs"].to_array().size());
            for (std::size_t i = 0; i < chs.size(); ++i) {
                const JSONObject& a = chs[i].to_object();
                const JSONObject& b = before["chs"].to_array()[i].to_object();
                MNE_VERIFY(a["name"].to_string() == b["name"].to_string() && a["kind"].to_integer() == b["kind"].to_integer() && a["coil_type"].to_integer() == b["coil_type"].to_integer() && a["unit"].to_integer() == b["unit"].to_integer());
                MNE_COMPARE(a["coord_frame"].to_integer(), before["dig"].to_array()[0].to_object()["coord_frame"].to_integer());
            }
            for (std::size_t i = 0; i < chs.size(); ++i) {
                for (std::size_t k = 0; k < 12; ++k) {
                    const JSONValue& a = chs[i].to_object()["loc"].to_array()[k];
                    const JSONValue& b = before["chs"].to_array()[i].to_object()["loc"].to_array()[k];
                    MNE_VERIFY(a.is_null() == b.is_null() && (a.is_null() || std::abs(a.to_double() - b.to_double()) <= (k < 9 ? 1e-8 : 0.0)));
                }
            }
            const std::string diff = check_raw(read_raw_snirf(out / name).value(), mne);
            MNE_VERIFY2(diff.empty(), (name + " read back: " + diff).c_str());
        }
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIoSnirfPython::refusesOtherData()
{
    try {
        const auto notSnirf = read_raw_snirf(kData / "snirf_oracle.json");
        MNE_VERIFY(!notSnirf);
        const auto missing = read_raw_snirf(kData / "absent.snirf");
        MNE_VERIFY(!missing);
        // Time-domain moments are read but not written (MNE-NIRS writes continuous-wave and processed data)
        const Raw moments = read_raw_snirf(kData / "kernel_td_moments.snirf").value();
        const TemporaryDirectory dir("test_io_snirf_python");
        const auto written = write_raw_snirf(dir.file_path("moments.snirf"), moments);
        MNE_VERIFY(!written && written.error().code == ErrorCode::InvalidArgument);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIoSnirfPython::readsEveryKindOfSnirfData()
{
    const TemporaryDirectory dir("test_io_snirf_python");
    // Continuous wave, the time in ms, the date with its offset, two data blocks of which the first is read
    SnirfSpec cw;
    cw.timeUnit = "ms";
    cw.times = {0.0, 100.0, 200.0};
    cw.dataUnit = "uV";
    cw.secondBlock = true;
    cw.manufacturer = "Gowerlabs";
    cw.landmarkLabels = {"Nz", "AL", "AR", "Cz"};
    cw.landmarks = {0, 90, 0, -80, 0, 0, 80, 0, 0, 0, 0, 100};
    const auto raw = read_raw_snirf(write_snirf(dir, "cw.snirf", cw));
    MNE_VERIFY(raw.has_value());
    if (raw) {
        MNE_VERIFY(raw->info.ch_names == std::vector<std::string>({"S1_D1 760", "S1_D1 850"}) && std::abs(raw->info.sfreq - 10.0f) < 1e-5f);
        MNE_VERIFY(std::abs(raw->info.chs[0].cal - 1e-6f) < 1e-12f && raw->info.chs[0].coord_frame == FIFFV_COORD_HEAD);
        // 2021-03-04 05:06:07.25 at +01:30 is 03:36:07.25 UTC
        MNE_COMPARE(raw->info.meas_date[0], 1614828967);
        MNE_COMPARE(raw->info.meas_date[1], 250000);
        MNE_COMPARE(raw->info.dig.size(), std::size_t{4});
        MNE_COMPARE(raw->annotations.size(), std::size_t{1});
    }
    // Head points without fiducials get fiducials on their mean radius
    SnirfSpec head = cw;
    head.landmarkLabels = {"Cz", "Oz"};
    head.landmarks = {0, 0, 100, 0, -100, 0};
    head.lengthUnit = "cm";
    const auto headRaw = read_raw_snirf(write_snirf(dir, "head.snirf", head));
    MNE_VERIFY(headRaw.has_value() && headRaw->info.dig.size() == 5);
    // Time domain, gated and moments; processed: optical density and haemoglobin; 2D positions
    SnirfSpec gated;
    gated.dataType = 201;
    gated.delays = {100, 200};
    gated.lengthUnit = "m";
    gated.positions3D = false;
    gated.positions2D = true;
    gated.time = "05:06:07Z";
    const auto gatedRaw = read_raw_snirf(write_snirf(dir, "gated.snirf", gated));
    MNE_VERIFY(gatedRaw.has_value() && gatedRaw->info.ch_names[1] == "S1_D1 850 bin200.0");
    SnirfSpec moments;
    moments.dataType = 301;
    moments.moments = {1, 2};
    moments.time = "05:06:07-0200";
    const auto momentRaw = read_raw_snirf(write_snirf(dir, "moments.snirf", moments));
    MNE_VERIFY(momentRaw.has_value() && momentRaw->info.ch_names[0] == "S1_D1 760 moment1");
    SnirfSpec od;
    od.dataType = 99999;
    od.labels = {"dOD", "dOD"};
    od.dataUnit = "mM";
    const auto odRaw = read_raw_snirf(write_snirf(dir, "od.snirf", od));
    MNE_VERIFY(odRaw.has_value() && odRaw->info.ch_names[0] == "S1_D1 760");
    SnirfSpec hb;
    hb.dataType = 99999;
    hb.dataUnit = "umol/L";
    hb.date = "2021-13-45";
    const auto hbRaw = read_raw_snirf(write_snirf(dir, "hb.snirf", hb));
    MNE_VERIFY(hbRaw.has_value() && hbRaw->info.ch_names[1] == "S1_D1 hbr" && hbRaw->info.meas_date[0] == 946684800);
    // The reader as read_raw() uses it
    SNIRFReader reader;
    MNE_VERIFY(reader.open(dir.file_path("cw.snirf")) && reader.open(dir.file_path("cw.snirf")));
    MNE_VERIFY(reader.channel_count() == 2 && reader.sample_count() == 3 && reader.format_name() == "SNIRF" && reader.supports_extension(".SNIRF"));
    MNE_VERIFY(std::abs(reader.sfreq() - 10.0f) < 1e-5f && reader.read_raw_segment(0, 2).cols() == 2 && reader.read_raw_segment(2, 1).size() == 0);

    // What MNE-Python does not read either
    const auto fails = [&](const std::string& name, const std::function<void(SnirfSpec&)>& change, ErrorCode code) {
        SnirfSpec spec;
        change(spec);
        const auto read = read_raw_snirf(write_snirf(dir, name, spec));
        return !read && read.error().code == code;
    };
    MNE_VERIFY(fails("type.snirf", [](SnirfSpec& s) { s.dataType = 2; }, ErrorCode::Unsupported));
    MNE_VERIFY(fails("timeunit.snirf", [](SnirfSpec& s) { s.timeUnit = "min"; }, ErrorCode::Unsupported));
    MNE_VERIFY(fails("rate.snirf", [](SnirfSpec& s) { s.times = {0.0}; }, ErrorCode::Format));
    MNE_VERIFY(fails("one.snirf", [](SnirfSpec& s) { s.wavelengths = {760}; }, ErrorCode::Format));
    MNE_VERIFY(fails("lists.snirf", [](SnirfSpec& s) { s.lists = 1; }, ErrorCode::Format));
    MNE_VERIFY(fails("nopos.snirf", [](SnirfSpec& s) { s.positions3D = false; }, ErrorCode::Format));
    MNE_VERIFY(fails("lengthunit.snirf", [](SnirfSpec& s) { s.lengthUnit = "in"; }, ErrorCode::Unsupported));
    MNE_VERIFY(fails("dataunit.snirf", [](SnirfSpec& s) { s.dataUnit = "furlong"; }, ErrorCode::Unsupported));
    MNE_VERIFY(fails("source.snirf", [](SnirfSpec& s) { s.source = 0; }, ErrorCode::Format));
    MNE_VERIFY(fails("delay.snirf", [](SnirfSpec& s) { s.dataType = 201; }, ErrorCode::Format));
    MNE_VERIFY(fails("moment.snirf", [](SnirfSpec& s) { s.dataType = 301; }, ErrorCode::Format));
    MNE_VERIFY(fails("order.snirf", [](SnirfSpec& s) { s.dataType = 301; s.moments = {3, 4}; }, ErrorCode::Unsupported));
    MNE_VERIFY(fails("label.snirf", [](SnirfSpec& s) { s.dataType = 99999; s.labels = {"mua", "mua"}; }, ErrorCode::Unsupported));
    // A wavelength index beyond the wavelengths and a wavelength that is no number: the channel name has no wavelength
    MNE_VERIFY(fails("wavelength.snirf", [](SnirfSpec& s) { s.firstWavelength = 2; }, ErrorCode::Format));
    MNE_VERIFY(fails("odwavelength.snirf", [](SnirfSpec& s) { s.dataType = 99999; s.labels = {"dOD", "dOD"}; s.firstWavelength = 0; }, ErrorCode::Format));
    MNE_VERIFY(fails("nanwavelength.snirf", [](SnirfSpec& s) { s.wavelengths = {760, std::numeric_limits<double>::quiet_NaN()}; }, ErrorCode::Format));
    const std::filesystem::path notSnirf = dir.file_path("empty.snirf");
    HDF5Writer empty;
    empty.root().createGroup("nirs");
    MNE_VERIFY(empty.write(notSnirf).has_value());
    MNE_COMPARE(read_raw_snirf(notSnirf).error().code, ErrorCode::Format);
    MNE_VERIFY(!reader.open(notSnirf));
}

//=============================================================================================================

MNE_TEST_MAIN(TestIoSnirfPython, MNE_TEST(readsCommittedFilesLikeMNEPython), MNE_TEST(readsMNETestingSnirfFiles), MNE_TEST(writesFilesMNEPythonReads), MNE_TEST(refusesOtherData), MNE_TEST(readsEveryKindOfSnirfData))
