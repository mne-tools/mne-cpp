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
#include <mne/base/temporary_directory.h>
#include <mne/io/eeglab/eeglab_reader.h>
#include <mne/io/hdf5/hdf5_value.h>
#include <mne/io/hdf5/hdf5_writer.h>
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
#include <fstream>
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

/** A MATLAB array of @p rows x @p cols doubles (column-major), as MATLAB stores it: the HDF5 shape reversed. */
void mat_double(HDF5WriteGroup& group, const std::string& name, std::vector<double> values, std::uint64_t rows, std::uint64_t cols)
{
    group.createDataset(name, HDF5Value::fromFloats(std::move(values), {cols, rows})).setAttribute("MATLAB_class", HDF5Value::fromString("double"));
}

/** A MATLAB char row vector of UTF-16 code units. */
void mat_char(HDF5WriteGroup& group, const std::string& name, const std::vector<std::uint64_t>& units)
{
    group.createDataset(name, HDF5Value::fromUnsigned(units, {units.size(), 1}, HDF5Datatype::integer(2, false))).setAttribute("MATLAB_class", HDF5Value::fromString("char"));
}

void mat_text(HDF5WriteGroup& group, const std::string& name, std::string_view text)
{
    std::vector<std::uint64_t> units;
    for (const char c : text) {
        units.push_back(static_cast<unsigned char>(c));
    }
    mat_char(group, name, units);
}

/** Writes an HDF5 file filled by @p fill to @p path. */
void write_mat(const std::filesystem::path& path, const std::function<void(HDF5WriteGroup&)>& fill)
{
    HDF5Writer writer;
    fill(writer.root());
    MNE_VERIFY(writer.write(path).has_value());
}

/** An EEGLAB data set of 2 channels and 4 samples per trial saved with its fields as variables (pop_saveset's onefile). */
void eeglab_fields(HDF5WriteGroup& root, double srate, double trials)
{
    mat_double(root, "srate", {srate}, 1, 1);
    mat_double(root, "nbchan", {2}, 1, 1);
    mat_double(root, "pnts", {4}, 1, 1);
    mat_double(root, "trials", {trials}, 1, 1);
    mat_double(root, "xmin", {-0.01}, 1, 1);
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
    void readsMatlabValuesOfEveryClass();
    void readsEeglabFieldsAndDataFiles();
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

void TestIoEeglabPython::readsMatlabValuesOfEveryClass()
{
    const TemporaryDirectory dir("test_io_eeglab_python");
    const std::filesystem::path file = dir.file_path("classes.mat");
    write_mat(file, [](HDF5WriteGroup& root) {
        mat_double(root, "m", {1, 2, 3, 4, 5, 6}, 2, 3);
        // "é€😀" and an unpaired surrogate (U+FFFD), as MATLAB stores char: UTF-16 code units
        mat_char(root, "u", {0xE9, 0x20AC, 0xD83D, 0xDE00, 0xD800});
        root.createDataset("z", HDF5Value::fromComplex({{1.0, 2.0}, {3.0, -4.0}}, {2, 1})).setAttribute("MATLAB_class", HDF5Value::fromString("double"));
        HDF5WriteDataset& empty = root.createDataset("e", HDF5Value::fromUnsigned({0, 3}, {2}));
        empty.setAttribute("MATLAB_class", HDF5Value::fromString("double"));
        empty.setAttribute("MATLAB_empty", HDF5Value::fromUnsigned({1}, {}, HDF5Datatype::integer(1, false)));
        root.createDataset("f", HDF5Value::fromUnsigned({1, 2}, {2}, HDF5Datatype::integer(4, false))).setAttribute("MATLAB_class", HDF5Value::fromString("function_handle"));
        // A 3 x 2 sparse matrix [0 5; 7 0; 0 0]
        HDF5WriteGroup& sparse = root.createGroup("s");
        sparse.setAttribute("MATLAB_class", HDF5Value::fromString("double"));
        sparse.setAttribute("MATLAB_sparse", HDF5Value::fromUnsigned({3}, {}));
        sparse.createDataset("jc", HDF5Value::fromUnsigned({0, 1, 2}, {3}));
        sparse.createDataset("ir", HDF5Value::fromUnsigned({1, 0}, {2}));
        sparse.createDataset("data", HDF5Value::fromFloats({7, 5}, {2}));
        HDF5WriteGroup& structure = root.createGroup("st");
        structure.setAttribute("MATLAB_class", HDF5Value::fromString("struct"));
        mat_double(structure, "b", {2}, 1, 1);
        mat_text(structure, "a", "x");
        root.createGroup("obj").setAttribute("MATLAB_class", HDF5Value::fromString("containers.Map"));
    });
    const auto variables = read_mat_v73(file);
    MNE_VERIFY(variables.has_value());
    if (!variables) {
        return;
    }
    const auto get = [&variables](std::string_view name) -> const MATLABValue& {
        for (const auto& [n, v] : *variables) {
            if (n == name) {
                return v;
            }
        }
        static const MATLABValue kNone;
        return kNone;
    };
    const Eigen::MatrixXd m = get("m").toMatrix().value();
    MNE_VERIFY(m.rows() == 2 && m.cols() == 3 && m(1, 2) == 6.0 && m(0, 1) == 3.0);
    MNE_COMPARE(get("u").text(), std::string("\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xEF\xBF\xBD"));
    const MATLABValue& z = get("z");
    MNE_VERIFY(z.isComplex() && z.imaginary() == std::vector<double>({2.0, -4.0}) && z.numbers() == std::vector<double>({1.0, 3.0}));
    MNE_VERIFY(get("e").isEmpty() && get("e").isNumeric());
    MNE_VERIFY(get("f").matlabClass() == MATLABClass::Unsupported && !get("f").toMatrix().has_value());
    const MATLABValue& s = get("s");
    MNE_VERIFY(s.isSparse() && s.dims() == std::vector<std::uint64_t>({3, 2}));
    MNE_VERIFY(s.numbers() == std::vector<double>({0, 7, 0, 5, 0, 0}));
    const MATLABValue& st = get("st");
    MNE_VERIFY(st.matlabClass() == MATLABClass::Struct && st.fieldNames() == std::vector<std::string>({"a", "b"}));
    MNE_VERIFY(st.field("a") != nullptr && st.field("a")->text() == "x" && st.field("b")->scalar() == 2.0 && st.field("b", 3) == nullptr);
    MNE_VERIFY(get("obj").matlabClass() == MATLABClass::Unsupported && get("obj").className() == "containers.Map");

    // A number that is text, a missing file, and a MAT-file before v7.3 (not HDF5)
    write_mat(dir.file_path("text.mat"), [](HDF5WriteGroup& root) { root.createDataset("x", HDF5Value::fromString("abc")).setAttribute("MATLAB_class", HDF5Value::fromString("double")); });
    MNE_COMPARE(read_mat_v73(dir.file_path("text.mat")).error().code, ErrorCode::Format);
    MNE_COMPARE(read_mat_v73(dir.file_path("absent.mat")).error().code, ErrorCode::Io);
    const std::filesystem::path v5 = dir.file_path("v5.set");
    {
        std::ofstream out(v5, std::ios::binary);
        out << "MATLAB 5.0 MAT-file, Platform: GLNXA64" << std::string(200, ' ');
    }
    MNE_VERIFY(!is_mat_v73(v5));
    MNE_COMPARE(read_mat_v73(v5).error().code, ErrorCode::Unsupported);
    MNE_COMPARE(read_raw_eeglab(v5).error().code, ErrorCode::Unsupported);

    // Damaged sizes are not allocated: a sparse matrix of 2^40 rows (held dense), an empty array whose dimensions
    // multiply past 2^64 to zero
    write_mat(dir.file_path("huge.mat"), [](HDF5WriteGroup& root) {
        HDF5WriteGroup& huge = root.createGroup("s");
        huge.setAttribute("MATLAB_class", HDF5Value::fromString("double"));
        huge.setAttribute("MATLAB_sparse", HDF5Value::fromUnsigned({std::uint64_t{1} << 40}, {}));
        huge.createDataset("jc", HDF5Value::fromUnsigned({0, 0, 0}, {3}));
    });
    MNE_COMPARE(read_mat_v73(dir.file_path("huge.mat")).error().code, ErrorCode::Unsupported);
    write_mat(dir.file_path("wraps.mat"), [](HDF5WriteGroup& root) {
        HDF5WriteDataset& wraps = root.createDataset("e", HDF5Value::fromFloats({4294967296.0, 4294967296.0}, {2}));
        wraps.setAttribute("MATLAB_class", HDF5Value::fromString("double"));
        wraps.setAttribute("MATLAB_empty", HDF5Value::fromUnsigned({1}, {}, HDF5Datatype::integer(1, false)));
    });
    const auto wraps = read_mat_v73(dir.file_path("wraps.mat"));
    MNE_VERIFY(wraps && wraps->size() == 1 && wraps->front().second.isEmpty() && wraps->front().second.dims() == std::vector<std::uint64_t>({0, 0}));
}

//=============================================================================================================

void TestIoEeglabPython::readsEeglabFieldsAndDataFiles()
{
    const TemporaryDirectory dir("test_io_eeglab_python");
    const std::vector<double> samples = {1, 2, 3, 4, 5, 6, 7, 8}; // channels x samples, column-major
    // The fields of EEG as variables of the file, the data in it
    const std::filesystem::path inFile = dir.file_path("fields.set");
    write_mat(inFile, [&](HDF5WriteGroup& root) {
        eeglab_fields(root, 100.0, 1);
        mat_double(root, "data", samples, 2, 4);
    });
    EEGLABOptions eog;
    eog.eog = {"EEG 001"};
    const auto raw = read_raw_eeglab(inFile, eog);
    MNE_VERIFY(raw.has_value());
    if (raw) {
        MNE_VERIFY(raw->info.ch_names == std::vector<std::string>({"EEG 000", "EEG 001"}) && raw->info.sfreq == 100.0f);
        MNE_VERIFY(raw->info.chs[1].kind == FIFFV_EOG_CH && raw->info.chs[0].kind == FIFFV_EEG_CH);
    }
    EEGLABReader reader;
    MNE_VERIFY(reader.open(inFile) && reader.open(inFile));
    MNE_VERIFY(reader.sfreq() == 100.0f && reader.channel_count() == 2 && reader.sample_count() == 4 && reader.format_name() == "EEGLAB" && reader.supports_extension(".SET"));
    const Eigen::MatrixXf block = reader.read_raw_segment(1, 3);
    // EEGLAB stores µV
    MNE_VERIFY(block.rows() == 2 && block.cols() == 2 && std::abs(block(1, 1) - 6e-6f) < 1e-12f);
    MNE_VERIFY(reader.read_raw_segment(3, 3).size() == 0 && reader.read_raw_segment(0, 9).size() == 0);

    // The data in a .fdt file: the one EEG.data names, else the one beside the .set file
    std::vector<float> floats(samples.begin(), samples.end());
    const auto write_fdt = [&floats](const std::filesystem::path& path, std::size_t count) {
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(floats.data()), static_cast<std::streamsize>(count * sizeof(float)));
    };
    const std::filesystem::path named = dir.file_path("named.set");
    write_mat(named, [&](HDF5WriteGroup& root) {
        eeglab_fields(root, 100.0, 1);
        mat_text(root, "data", "renamed.fdt");
    });
    MNE_COMPARE(read_raw_eeglab(named).error().code, ErrorCode::Io);
    write_fdt(dir.file_path("named.fdt"), 8);
    MNE_VERIFY(read_raw_eeglab(named).has_value());
    EEGLABReader fromFdt;
    MNE_VERIFY(fromFdt.open(named));
    const Eigen::MatrixXd fdtBlock = fromFdt.read_raw_segment_double(1, 3);
    MNE_VERIFY(fdtBlock.cols() == 2 && std::abs(fdtBlock(1, 1) - 6e-6) < 1e-15);
    write_fdt(dir.file_path("named.fdt"), 3);
    MNE_COMPARE(read_raw_eeglab(named).error().code, ErrorCode::Format);
    MNE_VERIFY(!reader.open(named));

    // Data sets that are not one
    const auto fails = [&](const std::string& name, const std::function<void(HDF5WriteGroup&)>& fill, ErrorCode code, bool epochs) {
        write_mat(dir.file_path(name), fill);
        if (epochs) {
            const auto read = read_epochs_eeglab(dir.file_path(name));
            return !read && read.error().code == code;
        }
        const auto read = read_raw_eeglab(dir.file_path(name));
        return !read && read.error().code == code;
    };
    MNE_VERIFY(fails("nosrate.set", [&](HDF5WriteGroup& root) { eeglab_fields(root, 0.0, 1); }, ErrorCode::Format, false));
    MNE_VERIFY(fails("nodata.set", [&](HDF5WriteGroup& root) { eeglab_fields(root, 100.0, 1); }, ErrorCode::Format, false));
    MNE_VERIFY(fails("baddata.set", [&](HDF5WriteGroup& root) { eeglab_fields(root, 100.0, 1); mat_double(root, "data", {1, 2, 3}, 1, 3); }, ErrorCode::Format, false));
    MNE_VERIFY(fails("alleeg.set", [&](HDF5WriteGroup& root) { eeglab_fields(root, 100.0, 1); mat_double(root, "ALLEEG", {1}, 1, 1); }, ErrorCode::Unsupported, false));
    MNE_VERIFY(fails("nosrate_epochs.set", [&](HDF5WriteGroup& root) { eeglab_fields(root, 0.0, 2); }, ErrorCode::Format, true));
    MNE_VERIFY(fails("nodata_epochs.set", [&](HDF5WriteGroup& root) { eeglab_fields(root, 100.0, 2); }, ErrorCode::Format, true));
    MNE_VERIFY(fails("baddata_epochs.set", [&](HDF5WriteGroup& root) { eeglab_fields(root, 100.0, 2); mat_double(root, "data", samples, 2, 4); }, ErrorCode::Format, true));
    MNE_VERIFY(fails("nofdt_epochs.set", [&](HDF5WriteGroup& root) { eeglab_fields(root, 100.0, 2); mat_text(root, "data", "none.fdt"); }, ErrorCode::Io, true));
    // Counts that are no counts or far beyond the data: refused before anything is sized from them
    const auto counts = [](double nbchan, double pnts, double trials) {
        return [=](HDF5WriteGroup& root) {
            mat_double(root, "srate", {100.0}, 1, 1);
            mat_double(root, "nbchan", {nbchan}, 1, 1);
            mat_double(root, "pnts", {pnts}, 1, 1);
            mat_double(root, "trials", {trials}, 1, 1);
            mat_double(root, "data", {1, 2, 3, 4, 5, 6, 7, 8}, 2, 4);
        };
    };
    const double nan = std::numeric_limits<double>::quiet_NaN();
    MNE_VERIFY(fails("nan_nbchan.set", counts(nan, 4, 1), ErrorCode::Format, false));
    MNE_VERIFY(fails("huge_nbchan.set", counts(1e12, 4, 1), ErrorCode::Format, false));
    MNE_VERIFY(fails("nan_pnts.set", counts(2, nan, 1), ErrorCode::Format, false));
    MNE_VERIFY(fails("huge_pnts.set", counts(2, 1e300, 1), ErrorCode::Format, false));
    MNE_VERIFY(fails("huge_trials.set", counts(2, 4, 1e12), ErrorCode::Format, true));
    MNE_VERIFY(fails("huge_pnts_epochs.set", counts(2, 1e15, 2), ErrorCode::Format, true));
    MNE_VERIFY(fails("nan_trials.set", counts(2, 4, nan), ErrorCode::InvalidArgument, true));

    // Epochs without events get the event "unknown", as MNE-Python's; their data in the file and in a .fdt file
    std::vector<double> trials = samples;
    trials.insert(trials.end(), samples.begin(), samples.end());
    const std::filesystem::path epochFile = dir.file_path("epochs.set");
    write_mat(epochFile, [&](HDF5WriteGroup& root) {
        eeglab_fields(root, 100.0, 2);
        mat_double(root, "data", trials, 2, 8);
    });
    const auto epochs = read_epochs_eeglab(epochFile);
    MNE_VERIFY(epochs.has_value());
    if (epochs) {
        MNE_VERIFY(epochs->eventId.size() == 1 && epochs->eventId.front().first == "unknown" && epochs->epochs.size() == 2);
        MNE_VERIFY(epochs->times.size() == 4 && std::abs(epochs->times[0] + 0.01) < 1e-12);
        MNE_VERIFY(std::abs(epochs->epochs[1]->data(1, 3) - 8e-6) < 1e-15);
    }
    const std::filesystem::path epochFdt = dir.file_path("epochs_fdt.set");
    write_mat(epochFdt, [&](HDF5WriteGroup& root) {
        eeglab_fields(root, 100.0, 2);
        mat_text(root, "data", "epochs_fdt.fdt");
    });
    write_fdt(dir.file_path("epochs_fdt.fdt"), 8);
    MNE_COMPARE(read_epochs_eeglab(epochFdt).error().code, ErrorCode::Format);
    floats.insert(floats.end(), floats.begin(), floats.end());
    write_fdt(dir.file_path("epochs_fdt.fdt"), 16);
    MNE_VERIFY(read_epochs_eeglab(epochFdt).has_value());
}

//=============================================================================================================

MNE_TEST_MAIN(TestIoEeglabPython, MNE_TEST(readsMatV73LikeH5py), MNE_TEST(readsGeneratedEeglabFiles), MNE_TEST(readsMNETestingEeglabFiles), MNE_TEST(refusesOtherFiles), MNE_TEST(readsMatlabValuesOfEveryClass), MNE_TEST(readsEeglabFieldsAndDataFiles))
