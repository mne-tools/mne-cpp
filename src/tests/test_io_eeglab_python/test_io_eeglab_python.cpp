//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_eeglab_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests read_mat_v73, read_mat_v5, read_raw_eeglab and read_epochs_eeglab against MNE-Python 1.13.2.
 *
 * The expected values were generated with MNE-Python 1.13.2, pymatreader 1.3.2 and scipy 1.18.1
 * (data/make_eeglab_oracle.py, eeglab_oracle.json): what MNE-Python reads from EEGLAB .set files in MATLAB v7.3 and
 * v5 to v7 format (channels, positions in the head frame, digitization points, data bit for bit by SHA-256,
 * annotations, events) and what h5py and scipy.io.loadmat read from them as MAT-files. The committed files are
 * written in MATLAB's v7.3 layout and with scipy.io.savemat by the generator; the files of MNE-Python's testing data
 * (written by MATLAB) are read where MNE's testing data is (MNE_DATA, ~/mne_data).
 *
 * MNE-Python behaviour not implemented here: MNE-Python 1.13 takes the fiducials of EEG.chaninfo.nodatchans as
 * stored (EEGLAB's X anterior, Y left, in the file's unit) while it turns the channel positions into its head
 * frame and metres; MNE-CPP turns both alike (fiducials-h5.set, fiducials-v5.set, test_raw_chanloc_fids.set).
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
#include <mne/math/matrix.h>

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
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <initializer_list>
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
    Eigen::MatrixXd all(static_cast<Eigen::Index>(epochs->epochs.size()) * epochs->info.nchan, static_cast<Eigen::Index>(epochs->times.size()));
    for (std::size_t e = 0; e < epochs->epochs.size(); ++e) {
        all.middleRows(static_cast<Eigen::Index>(e) * epochs->info.nchan, epochs->info.nchan) = epochs->epochs[e]->data;
    }
    if (sha_of(all) != o["data"].to_object()["sha256"].to_string()) {
        return "the epochs differ";
    }
    const JSONArray& events = o["events"].to_array();
    if (epochs->events.extent(0) != epochs->epochs.size() || epochs->events.extent(1) != 3 || epochs->events.size() != events.size()) {
        return "the event table shape differs";
    }
    for (std::size_t i = 0; i < events.size(); ++i) {
        if (epochs->events[i / 3, i % 3] != events[i].to_integer()) {
            return std::format("event {} column {} differs", i / 3, i % 3);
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
    if (epochs->times.size() != times.size()) {
        return "the sample count differs";
    }
    for (std::size_t s = 0; s < times.size(); ++s) {
        if (epochs->times[s] != times[s].to_double()) {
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

/** A variable read_mat_v5 reads against scipy.io.loadmat's (an oracle "mat_v5" value). */
std::string check_value(const MATLABValue& v, const JSONObject& e, const std::string& where)
{
    if (v.className() != e["class"].to_string()) {
        return std::format("{}: class {} instead of {}", where, v.className(), e["class"].to_string());
    }
    std::vector<std::uint64_t> dims;
    for (const JSONValue& d : e["dims"].to_array()) {
        dims.push_back(static_cast<std::uint64_t>(d.to_integer()));
    }
    if (v.dims() != dims) {
        return std::format("{}: the dimensions differ", where);
    }
    if (e.contains("cells")) {
        const JSONArray& cells = e["cells"].to_array();
        if (v.cells().size() != cells.size()) {
            return std::format("{}: {} cells instead of {}", where, v.cells().size(), cells.size());
        }
        for (std::size_t i = 0; i < cells.size(); ++i) {
            if (std::string diff = check_value(v.cells()[i], cells[i].to_object(), std::format("{}{{{}}}", where, i + 1)); !diff.empty()) {
                return diff;
            }
        }
        return {};
    }
    if (e.contains("fields")) {
        std::vector<std::string> names;
        for (const JSONValue& f : e["fields"].to_array()) {
            names.emplace_back(f.to_string());
        }
        if (names != v.fieldNames()) {
            return std::format("{}: the fields differ", where);
        }
        const JSONArray& elements = e["elements"].to_array();
        for (std::size_t i = 0; i < elements.size(); ++i) {
            for (const auto& member : elements[i].to_object()) {
                const MATLABValue* f = v.field(member.key(), i);
                if (f == nullptr) {
                    return std::format("{}({}).{} is missing", where, i + 1, member.key());
                }
                if (std::string diff = check_value(*f, member.value().to_object(), std::format("{}({}).{}", where, i + 1, member.key())); !diff.empty()) {
                    return diff;
                }
            }
        }
        return {};
    }
    if (e.contains("rows")) {
        std::vector<std::string> rows;
        for (const JSONValue& r : e["rows"].to_array()) {
            rows.emplace_back(r.to_string());
        }
        return rows == v.textRows() ? std::string() : std::format("{}: the text differs", where);
    }
    const JSONArray& values = e["values"].to_array();
    if (v.numbers().size() != values.size() || v.isSparse() != e.contains("sparse")) {
        return std::format("{}: {} values instead of {}", where, v.numbers().size(), values.size());
    }
    const auto matrix = v.matrixView();
    if (matrix.has_value() != (dims.size() == 2) || (matrix && (matrix->extent(0) != dims[0] || matrix->extent(1) != dims[1]))) {
        return std::format("{}: the matrix shape differs", where);
    }
    for (std::size_t i = 0; i < values.size(); ++i) {
        const double expected = values[i].to_double();
        if (v.numbers()[i] != expected || (matrix && (*matrix)[i % dims[0], i / dims[0]] != expected)) {
            return std::format("{}: value {} differs", where, i);
        }
    }
    if (e.contains("imaginary")) {
        const JSONArray& imaginary = e["imaginary"].to_array();
        for (std::size_t i = 0; i < imaginary.size(); ++i) {
            if (i >= v.imaginary().size() || v.imaginary()[i] != imaginary[i].to_double()) {
                return std::format("{}: imaginary part {} differs", where, i);
            }
        }
    } else if (v.isComplex()) {
        return std::format("{}: complex", where);
    }
    return {};
}

/** The variables of a level 5 MAT-file against scipy's. */
std::string check_mat5(const std::filesystem::path& path, const JSONObject& o)
{
    auto variables = read_mat(path);
    if (!variables) {
        return variables.error().what();
    }
    const JSONArray& names = o["variables"].to_array();
    if (variables->size() != names.size()) {
        return std::format("{} variables instead of {}", variables->size(), names.size());
    }
    for (std::size_t i = 0; i < names.size(); ++i) {
        const auto& [name, value] = (*variables)[i];
        if (name != names[i].to_string()) {
            return std::format("variable {} is {}", i, name);
        }
        if (std::string diff = check_value(value, o["values"][name].to_object(), name); !diff.empty()) {
            return diff;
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

/** Writes MAT-files of level 5 by hand, in either byte order, for the cases scipy does not write. */
class Mat5Writer
{
public:
    explicit Mat5Writer(bool bigEndian = false)
    : m_big(bigEndian)
    {
        std::string text = "MATLAB 5.0 MAT-file, written by test_io_eeglab_python";
        text.resize(116, ' ');
        m_bytes.assign(text.begin(), text.end());
        m_bytes.resize(124, 0);
        put(std::uint16_t{0x0100});
        put(std::uint16_t{0x4D49}); // 'MI' as a number: "IM" in a little-endian file
    }

    template<typename T>
    static std::vector<char> raw(T value, bool big)
    {
        std::vector<char> out(sizeof(T));
        std::memcpy(out.data(), &value, sizeof(T));
        if (big) {
            std::reverse(out.begin(), out.end());
        }
        return out;
    }

    template<typename T>
    void put(T value)
    {
        const auto r = raw(value, m_big);
        m_bytes.insert(m_bytes.end(), r.begin(), r.end());
    }

    /** A data element: tag, data, padding to 8 bytes. */
    std::vector<char> element(std::uint32_t type, const std::vector<char>& data) const
    {
        std::vector<char> out = raw(type, m_big);
        const auto size = raw(static_cast<std::uint32_t>(data.size()), m_big);
        out.insert(out.end(), size.begin(), size.end());
        out.insert(out.end(), data.begin(), data.end());
        out.resize((out.size() + 7) & ~std::size_t{7}, 0);
        return out;
    }

    template<typename T>
    std::vector<char> values(std::initializer_list<T> list) const
    {
        std::vector<char> out;
        for (const T v : list) {
            const auto r = raw(v, m_big);
            out.insert(out.end(), r.begin(), r.end());
        }
        return out;
    }

    /** A miMATRIX of a class with flags, dimensions, a name and its data elements. */
    std::vector<char> matrix(std::uint32_t flags, std::initializer_list<std::int32_t> dims, const std::string& name, const std::vector<std::vector<char>>& parts) const
    {
        std::vector<char> body = element(6, values<std::uint32_t>({flags, 0}));
        const auto d = element(5, values(dims));
        body.insert(body.end(), d.begin(), d.end());
        const auto n = element(1, std::vector<char>(name.begin(), name.end()));
        body.insert(body.end(), n.begin(), n.end());
        for (const auto& part : parts) {
            body.insert(body.end(), part.begin(), part.end());
        }
        return element(14, body);
    }

    void add(const std::vector<char>& e)
    {
        m_bytes.insert(m_bytes.end(), e.begin(), e.end());
    }

    void write(const std::filesystem::path& path) const
    {
        std::ofstream out(path, std::ios::binary);
        out.write(m_bytes.data(), static_cast<std::streamsize>(m_bytes.size()));
    }

    std::vector<char>& bytes()
    {
        return m_bytes;
    }

private:
    bool m_big;
    std::vector<char> m_bytes;
};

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
    void readsMatV5LikeScipy();
    void refusesDamagedMatV5Files();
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

void TestIoEeglabPython::readsMatV5LikeScipy()
{
    try {
        const JSONDocument oracle = load("eeglab_oracle.json");
        const std::filesystem::path testing = testing_data();
        int checked = 0;
        for (const auto& member : oracle.object()["mat_v5"].to_object()) {
            const bool fromTesting = member.key().starts_with("test_");
            if (fromTesting && testing.empty()) {
                continue;
            }
            const std::string diff = check_mat5(fromTesting ? testing / member.key() : kData / member.key(), member.value().to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
            ++checked;
        }
        MNE_VERIFY(checked >= 4);
        std::printf("MAT-files of level 5: %d files read as scipy.io.loadmat reads them\n", checked);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIoEeglabPython::refusesDamagedMatV5Files()
{
    const TemporaryDirectory dir("test_io_eeglab_python");
    // A big-endian file (written on a big-endian machine): a double, a function handle, an object of the old class
    // system and an object of MATLAB's class system (a string)
    Mat5Writer big(true);
    big.add(big.matrix(6, {1, 1}, "x", {big.element(9, big.values({2.5}))}));
    big.add(big.matrix(16, {1, 1}, "f", {}));
    const auto fields = std::vector<std::vector<char>>{big.element(1, {'m', 'y', 'c', 'l', 'a', 's', 's'}), big.element(5, big.values<std::int32_t>({4})), big.element(1, {'a', 0, 0, 0}), big.matrix(6, {1, 1}, "", {big.element(9, big.values({1.0}))})};
    big.add(big.matrix(3, {1, 1}, "o", fields));
    {
        std::vector<char> opaque = big.element(6, big.values<std::uint32_t>({17, 0}));
        for (const std::string part : {"s", "MCOS", "string"}) {
            const auto e = big.element(1, std::vector<char>(part.begin(), part.end()));
            opaque.insert(opaque.end(), e.begin(), e.end());
        }
        big.add(big.element(14, opaque));
    }
    big.write(dir.file_path("big.mat"));
    auto variables = read_mat_v5(dir.file_path("big.mat"));
    MNE_VERIFY2(variables.has_value() && variables->size() == 4, variables ? std::format("{} variables", variables->size()).c_str() : variables.error().what());
    if (variables && variables->size() == 4) {
        MNE_COMPARE((*variables)[0].second.scalar(), 2.5);
        MNE_COMPARE((*variables)[1].second.className(), std::string("function_handle"));
        MNE_COMPARE((*variables)[2].second.className(), std::string("myclass"));
        MNE_VERIFY((*variables)[2].second.matlabClass() == MATLABClass::Unsupported);
        MNE_COMPARE((*variables)[3].first, std::string("s"));
        MNE_COMPARE((*variables)[3].second.className(), std::string("string"));
    }

    // Damaged files: each refused with Format (or Unsupported for a sparse matrix too large to hold dense)
    const auto refused = [&](const std::string& name, const std::function<void(Mat5Writer&)>& fill, ErrorCode code = ErrorCode::Format) {
        Mat5Writer w;
        fill(w);
        w.write(dir.file_path(name));
        const auto read = read_mat_v5(dir.file_path(name));
        return !read && read.error().code == code;
    };
    MNE_VERIFY(refused("cut.mat", [](Mat5Writer& w) { w.add(w.matrix(6, {1, 1}, "x", {w.element(9, w.values({1.0}))})); w.bytes().resize(w.bytes().size() - 12); }));
    MNE_VERIFY(refused("count.mat", [](Mat5Writer& w) { w.add(w.matrix(6, {1, 2}, "x", {w.element(9, w.values({1.0}))})); }));
    MNE_VERIFY(refused("class.mat", [](Mat5Writer& w) { w.add(w.matrix(99, {1, 1}, "x", {})); }));
    MNE_VERIFY(refused("type.mat", [](Mat5Writer& w) { w.add(w.matrix(6, {1, 1}, "x", {w.element(8, w.values({1.0}))})); }));
    MNE_VERIFY(refused("negative.mat", [](Mat5Writer& w) { w.add(w.matrix(6, {-1, 1}, "x", {})); }));
    MNE_VERIFY(refused("complex.mat", [](Mat5Writer& w) { w.add(w.matrix(6 | 0x0800, {1, 1}, "x", {w.element(9, w.values({1.0}))})); }));
    MNE_VERIFY(refused("cell.mat", [](Mat5Writer& w) { w.add(w.matrix(1, {1, 1}, "x", {w.element(9, w.values({1.0}))})); }));
    MNE_VERIFY(refused("struct.mat", [](Mat5Writer& w) { w.add(w.matrix(2, {1, 1}, "x", {})); }));
    MNE_VERIFY(refused("field.mat", [](Mat5Writer& w) { w.add(w.matrix(2, {1, 1}, "x", {w.element(5, w.values<std::int32_t>({4})), w.element(1, {'a', 0, 0, 0}), w.element(9, w.values({1.0}))})); }));
    MNE_VERIFY(refused("sparse.mat", [](Mat5Writer& w) { w.add(w.matrix(5, {1 << 20, 1 << 20}, "x", {w.element(5, w.values<std::int32_t>({0})), w.element(5, w.values<std::int32_t>({0, 1})), w.element(9, w.values({1.0}))})); }, ErrorCode::Unsupported));
    MNE_VERIFY(refused("sparse_cut.mat", [](Mat5Writer& w) { w.add(w.matrix(5, {2, 2}, "x", {w.element(5, w.values<std::int32_t>({0}))})); }));
    MNE_VERIFY(refused("flags.mat", [](Mat5Writer& w) { w.add(w.element(14, w.element(6, w.values<std::uint32_t>({6})))); }));
    MNE_VERIFY(refused("small.mat", [](Mat5Writer& w) { w.put(std::uint32_t{(8U << 16U) | 1U}); w.put(std::uint32_t{0}); }));
    MNE_VERIFY(refused("inflate.mat", [](Mat5Writer& w) { w.add(w.element(15, {1, 2, 3, 4, 5, 6, 7, 8})); }));
    MNE_VERIFY(refused("order.mat", [](Mat5Writer& w) { w.bytes()[126] = 'X'; }));
    MNE_VERIFY(refused("v4.mat", [](Mat5Writer& w) { w.bytes()[0] = 'X'; }));
    // An array without its name, with one dimension, cell and struct arrays too large to hold, a sparse matrix without
    // its values and cells nested deeper than any MATLAB file
    MNE_VERIFY(refused("noname.mat", [](Mat5Writer& w) { w.add(w.element(14, w.element(6, w.values<std::uint32_t>({6, 0})))); }));
    MNE_VERIFY(refused("onedim.mat", [](Mat5Writer& w) { w.add(w.matrix(6, {1}, "x", {w.element(9, w.values({1.0}))})); }));
    MNE_VERIFY(refused("cells.mat", [](Mat5Writer& w) { w.add(w.matrix(1, {1 << 20, 1 << 20}, "x", {})); }));
    MNE_VERIFY(refused("structs.mat", [](Mat5Writer& w) { w.add(w.matrix(2, {1 << 20, 1 << 20}, "x", {w.element(5, w.values<std::int32_t>({4})), w.element(1, {'a', 0, 0, 0})})); }));
    MNE_VERIFY(refused("sparse_values.mat", [](Mat5Writer& w) { w.add(w.matrix(5, {2, 2}, "x", {w.element(5, w.values<std::int32_t>({0})), w.element(5, w.values<std::int32_t>({0, 0, 1}))})); }));
    MNE_VERIFY(refused("deep.mat", [](Mat5Writer& w) {
        std::vector<char> inner = w.matrix(6, {1, 1}, "", {w.element(9, w.values({1.0}))});
        for (int level = 0; level < 200; ++level) {
            inner = w.matrix(1, {1, 1}, level == 199 ? "x" : "", {inner});
        }
        w.add(inner);
    }));
    // A sparse logical matrix [0 1; 0 0] and an empty element in a cell (an empty double)
    Mat5Writer ok;
    ok.add(ok.matrix(5 | 0x0200, {2, 2}, "sp", {ok.element(5, ok.values<std::int32_t>({0})), ok.element(5, ok.values<std::int32_t>({0, 0, 1})), ok.element(2, {1})}));
    ok.add(ok.matrix(1, {1, 1}, "c", {ok.element(14, {})}));
    // a data element at the top level that is no array is skipped
    ok.add(ok.element(9, ok.values({7.0})));
    ok.write(dir.file_path("ok.mat"));
    auto read = read_mat(dir.file_path("ok.mat"));
    MNE_VERIFY(read.has_value() && read->size() == 2);
    if (read && read->size() == 2) {
        const MATLABValue& sp = (*read)[0].second;
        MNE_VERIFY(sp.isSparse() && sp.className() == "logical" && sp.numbers() == std::vector<double>({0, 0, 1, 0}));
        MNE_VERIFY((*read)[1].second.cells().size() == 1 && (*read)[1].second.cells()[0].isEmpty());
    }
}

//=============================================================================================================

void TestIoEeglabPython::readsGeneratedEeglabFiles()
{
    try {
        const JSONDocument oracle = load("eeglab_oracle.json");
        const JSONObject& files = oracle.object()["generated"].to_object();
        MNE_COMPARE(files.size(), std::size_t{8});
        for (const auto& member : files) {
            const std::string diff = check_file(kData / member.key(), member.value().to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
        }
        // read_raw() opens .set files
        auto raw = read_raw(kData / "raw-h5.set");
        MNE_VERIFY(raw.has_value() && raw->info.nchan == 8);
        auto v5 = read_raw(kData / "raw-v5.set");
        MNE_VERIFY(v5.has_value() && v5->info.nchan == 8);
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
        MNE_COMPARE(files.size(), std::size_t{14});
        for (const auto& member : files) {
            const std::string diff = check_file(testing / member.key(), member.value().to_object());
            MNE_VERIFY2(diff.empty(), (member.key() + ": " + diff).c_str());
        }
        std::printf("MNE-Python's testing data %s: 14 EEGLAB files (5 of v7.3, 9 of v5) read as MNE-Python reads them\n", std::string(oracle.object()["testing_version"].to_string()).c_str());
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
        // read_mat_v5 refuses v7.3 files and files that are no MAT-files; read_mat chooses the reader
        MNE_COMPARE(read_mat_v5(kData / "raw-h5.set").error().code, ErrorCode::Unsupported);
        MNE_COMPARE(read_mat_v5(kData / "raw_fdt.fdt").error().code, ErrorCode::Format);
        MNE_COMPARE(read_mat(kData / "raw_fdt.fdt").error().code, ErrorCode::Format);
        MNE_VERIFY(read_mat(kData / "raw-h5.set").has_value() && read_mat(kData / "raw-v5.set").has_value());
        MNE_COMPARE(read_mat_v5(kData / "missing.mat").error().code, ErrorCode::Io);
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
    const MATLABValue& matrix = get("m");
    const auto view = matrix.matrixView().value();
    MNE_VERIFY(view.data_handle() == matrix.numbers().data());
    Matrix<double> m = matrix.toMatrix().value();
    MNE_VERIFY(m.extent(0) == 2 && m.extent(1) == 3);
    MNE_VERIFY((m[1, 2] == 6.0 && m[0, 1] == 3.0));
    m[0, 1] = -1.0;
    MNE_COMPARE((view[0, 1]), 3.0);
    MNE_COMPARE(get("u").text(), std::string("\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\xEF\xBF\xBD"));
    const MATLABValue& z = get("z");
    MNE_VERIFY(z.isComplex() && z.imaginary() == std::vector<double>({2.0, -4.0}) && z.numbers() == std::vector<double>({1.0, 3.0}));
    MNE_COMPARE((z.toMatrix().value()[0, 1]), 3.0);
    const auto empty = get("e").toMatrix().value();
    MNE_VERIFY(empty.extent(0) == 3 && empty.extent(1) == 0);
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
    MNE_COMPARE(read_raw_eeglab(v5).error().code, ErrorCode::Format); // a level 5 header without its endian indicator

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
    const auto stillLoaded = reader.read_raw_segment_double(1, 3);
    MNE_VERIFY(stillLoaded.rows() == 2 && stillLoaded.cols() == 2 && std::abs(stillLoaded(0, 0) - 3e-6) < 1e-15);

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
        MNE_COMPARE(epochs->times.size(), std::size_t{4});
        for (std::size_t s = 0; s < epochs->times.size(); ++s) {
            MNE_COMPARE(epochs->times[s], (static_cast<double>(s) - 1.0) / 100.0);
        }
        for (std::size_t trial = 0; trial < 2; ++trial) {
            MNE_COMPARE((epochs->events[trial, 0]), static_cast<int>(trial));
            MNE_COMPARE((epochs->events[trial, 1]), 0);
            MNE_COMPARE((epochs->events[trial, 2]), 1);
            MNE_COMPARE(epochs->epochs[trial]->eventSample, static_cast<int>(trial));
            MNE_COMPARE(epochs->epochs[trial]->event, 1);
        }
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

MNE_TEST_MAIN(TestIoEeglabPython, MNE_TEST(readsMatV73LikeH5py), MNE_TEST(readsMatV5LikeScipy), MNE_TEST(refusesDamagedMatV5Files), MNE_TEST(readsGeneratedEeglabFiles), MNE_TEST(readsMNETestingEeglabFiles), MNE_TEST(refusesOtherFiles), MNE_TEST(readsMatlabValuesOfEveryClass), MNE_TEST(readsEeglabFieldsAndDataFiles))
