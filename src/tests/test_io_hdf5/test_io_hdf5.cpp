//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_hdf5.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Tests the HDF5 reader and writer of mne_io (TASK 29, T29.1) against h5py: the fixtures of
 *           data/make_hdf5_fixtures.py (h5py 3.16.0 with HDF5 2.0.0, h5io 0.2.6) and what h5py reads from them
 *           (data/hdf5_oracle.json), bit for bit; and the files MNE-CPP writes against what h5py read from them
 *           (data/mnecpp_written_oracle.json, make_hdf5_fixtures.py --verify).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/temporary_directory.h>
#include <mne/io/hdf5/hdf5_datatype.h>
#include <mne/io/hdf5/hdf5_file.h>
#include <mne/io/hdf5/hdf5_value.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <bit>
#include <cstdint>
#include <filesystem>
#include <format>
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

const std::filesystem::path kData = HDF5_TEST_DATA_DIR;

JSONDocument load_json(const std::filesystem::path& path)
{
    return JSONDocument::from_json(read_text_file(path).value());
}

std::string hex_of(std::string_view bytes)
{
    std::string out;
    for (const char c : bytes) {
        out += std::format("{:02x}", static_cast<unsigned char>(c));
    }
    return out;
}

std::string kind_name(HDF5ValueKind kind)
{
    switch (kind) {
        case HDF5ValueKind::Integer:
            return "integer";
        case HDF5ValueKind::Unsigned:
            return "unsigned";
        case HDF5ValueKind::Float:
            return "float";
        case HDF5ValueKind::Complex:
            return "complex";
        case HDF5ValueKind::Bool:
            return "bool";
        case HDF5ValueKind::Enum:
            return "enum";
        case HDF5ValueKind::String:
            return "string";
        case HDF5ValueKind::Opaque:
            return "opaque";
        case HDF5ValueKind::Compound:
            return "compound";
        case HDF5ValueKind::Reference:
            return "reference";
        case HDF5ValueKind::Sequence:
            return "sequence";
    }
    return "?";
}

std::string bits_of(double value)
{
    return std::format("{:016x}", std::bit_cast<std::uint64_t>(value));
}

/** The first difference between what MNE-CPP read and what h5py read (the oracle), or nothing. */
std::string compare(const HDF5Value& value, const JSONValue& oracle, const HDF5File& file, const std::string& where)
{
    const JSONObject& o = oracle.to_object();
    if (o["kind"].to_std_string() != kind_name(value.kind())) {
        return std::format("{}: kind {} instead of {}", where, kind_name(value.kind()), o["kind"].to_std_string());
    }
    if (o["shape"].is_null()) {
        return value.isNull() ? std::string() : where + ": not null";
    }
    std::vector<std::uint64_t> shape;
    for (const JSONValue& d : o["shape"].to_array()) {
        shape.push_back(static_cast<std::uint64_t>(d.to_integer()));
    }
    if (shape != value.shape() || value.isNull()) {
        return where + ": shape differs";
    }
    if (value.kind() == HDF5ValueKind::Compound) {
        const JSONArray& names = o["names"].to_array();
        if (names.size() != value.datatype().memberCount()) {
            return where + ": member count differs";
        }
        for (std::size_t i = 0; i < names.size(); ++i) {
            const std::string name = names[i].to_std_string();
            const HDF5Value* field = value.field(name);
            if (field == nullptr) {
                return where + ": no member " + name;
            }
            const std::string diff = compare(*field, o["fields"].to_object()[name], file, where + "." + name);
            if (!diff.empty()) {
                return diff;
            }
        }
        return {};
    }
    const JSONArray& data = o["data"].to_array();
    if (data.size() != value.size()) {
        return std::format("{}: {} elements instead of {}", where, value.size(), data.size());
    }
    for (std::size_t i = 0; i < data.size(); ++i) {
        std::string got;
        std::string want = data[i].is_string() ? data[i].to_std_string() : "";
        switch (value.kind()) {
            case HDF5ValueKind::Integer:
            case HDF5ValueKind::Enum:
                got = std::to_string(value.integers()[i]);
                break;
            case HDF5ValueKind::Unsigned:
                got = std::to_string(value.unsignedIntegers()[i]);
                break;
            case HDF5ValueKind::Bool:
                got = value.integers()[i] != 0 ? "true" : "false";
                want = data[i].to_bool() ? "true" : "false";
                break;
            case HDF5ValueKind::Float:
                got = bits_of(value.floats()[i]);
                break;
            case HDF5ValueKind::Complex:
                got = bits_of(value.complexes()[i].real()) + bits_of(value.complexes()[i].imag());
                want = data[i].to_array()[0].to_std_string() + data[i].to_array()[1].to_std_string();
                break;
            case HDF5ValueKind::String:
            case HDF5ValueKind::Opaque:
                got = hex_of(value.strings()[i]);
                break;
            case HDF5ValueKind::Reference:
                got = file.pathOf(value.unsignedIntegers()[i]).value_or("?");
                break;
            case HDF5ValueKind::Sequence: {
                const std::string diff = compare(value.elements()[i], data[i], file, std::format("{}[{}]", where, i));
                if (!diff.empty()) {
                    return diff;
                }
                continue;
            }
            case HDF5ValueKind::Compound:
                break;
        }
        if (got != want) {
            return std::format("{}[{}]: {} instead of {}", where, i, got, want);
        }
    }
    return {};
}

std::string compare_attributes(const HDF5Object& object, const JSONValue& oracle, const HDF5File& file)
{
    const JSONObject& attrs = oracle.to_object();
    auto names = object.attributeNames();
    if (!names) {
        return object.path() + ": " + names.error().what();
    }
    if (*names != attrs.keys()) {
        return object.path() + ": attribute names differ";
    }
    for (const std::string& name : *names) {
        auto value = object.readAttribute(name);
        if (!value) {
            return object.path() + "@" + name + ": " + value.error().what();
        }
        const std::string diff = compare(*value, attrs[name], file, object.path() + "@" + name);
        if (!diff.empty()) {
            return diff;
        }
    }
    return {};
}

std::string layout_name(HDF5Layout layout)
{
    switch (layout) {
        case HDF5Layout::Compact:
            return "compact";
        case HDF5Layout::Contiguous:
            return "contiguous";
        case HDF5Layout::Chunked:
            return "chunked";
        case HDF5Layout::Virtual:
            return "virtual";
    }
    return "?";
}

/** Compares a whole file with what h5py read from it. */
std::string compare_file(const std::filesystem::path& path, const JSONValue& oracle)
{
    auto file = HDF5File::open(path);
    if (!file) {
        return path.filename().string() + ": " + file.error().what();
    }
    const JSONObject& o = oracle.to_object();
    if (file->superblockVersion() != o["superblock"].to_int() || static_cast<std::int64_t>(file->superblockOffset()) != o["superblock_offset"].to_integer()) {
        return path.filename().string() + ": superblock differs";
    }
    const HDF5Group root = file->root();
    for (const auto& member : o["objects"].to_object()) {
        const std::string& objectPath = member.key();
        const JSONObject& entry = member.value().to_object();
        const std::string where = path.filename().string() + ":" + objectPath;
        const std::string kind = entry["kind"].to_std_string();
        if (kind == "soft") {
            const std::size_t slash = objectPath.rfind('/');
            auto parent = root.group(objectPath.substr(0, slash));
            auto target = parent ? parent->softLinkTarget(objectPath.substr(slash + 1)) : Expected<std::string>(std::unexpected(parent.error()));
            if (!target || *target != entry["target"].to_std_string() || !root.contains(objectPath)) {
                return where + ": soft link differs";
            }
            continue;
        }
        if (kind == "group") {
            auto group = objectPath == "/" ? Expected<HDF5Group>(root) : root.group(objectPath);
            if (!group) {
                return where + ": " + group.error().what();
            }
            auto links = group->linkNames();
            if (!links || *links != entry["links"].to_array().to_string_list()) {
                return where + ": links differ" + (links ? "" : std::string(" (") + links.error().what() + ")");
            }
            const std::string diff = compare_attributes(*group, entry["attrs"], *file);
            if (!diff.empty()) {
                return where + ": " + diff;
            }
            continue;
        }
        auto dataset = root.dataset(objectPath);
        if (!dataset) {
            return where + ": " + dataset.error().what();
        }
        if (layout_name(dataset->layout()) != entry["layout"].to_std_string()) {
            return where + ": layout " + layout_name(dataset->layout());
        }
        std::vector<std::uint64_t> chunks;
        for (const JSONValue& d : entry["chunks"].to_array()) {
            chunks.push_back(static_cast<std::uint64_t>(d.to_integer()));
        }
        if (dataset->chunkShape() != chunks) {
            return where + ": chunk shape differs";
        }
        std::vector<std::string> filters;
        for (const HDF5Filter f : dataset->filters()) {
            filters.push_back(f == HDF5Filter::Deflate ? "deflate" : (f == HDF5Filter::Shuffle ? "shuffle" : (f == HDF5Filter::Fletcher32 ? "fletcher32" : "other")));
        }
        std::sort(filters.begin(), filters.end());
        std::vector<std::string> expectedFilters = entry["filters"].to_array().to_string_list();
        std::sort(expectedFilters.begin(), expectedFilters.end());
        if (filters != expectedFilters) {
            return where + ": filters differ";
        }
        auto value = dataset->read();
        if (!value) {
            return where + ": " + value.error().what();
        }
        std::string diff = compare(*value, entry["value"], *file, where);
        if (diff.empty()) {
            diff = compare_attributes(*dataset, entry["attrs"], *file);
        }
        if (!diff.empty()) {
            return diff;
        }
    }
    return {};
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIOHDF5
 *
 * @brief Tests HDF5File, HDF5Value and HDF5Writer against h5py.
 */
class TestIOHDF5
{
public:
    void readsWhatH5pyReads_data();
    void readsWhatH5pyReads();
    void findsTheChunkIndexesHDF5Writes();
    void readsBlocksOfDatasets();
    void reportsMissingObjectsAndForeignFiles();
};

//=============================================================================================================

void TestIOHDF5::readsWhatH5pyReads_data()
{
    mne::test::add_column<std::string>("name");
    const JSONDocument oracle = load_json(kData / "hdf5_oracle.json");
    for (const std::string& name : oracle.object()["files"].to_object().keys()) {
        mne::test::new_row(name.c_str()) << name;
    }
}

//=============================================================================================================

void TestIOHDF5::readsWhatH5pyReads()
{
    MNE_FETCH(std::string, name);
    const JSONDocument oracle = load_json(kData / "hdf5_oracle.json");
    const std::string diff = compare_file(kData / name, oracle.object()["files"].to_object()[name]);
    MNE_VERIFY2(diff.empty(), diff.c_str());
}

//=============================================================================================================

void TestIOHDF5::findsTheChunkIndexesHDF5Writes()
{
    // libver earliest: version 1 B-trees; libver latest: the index HDF5 picks by the dataset's maximum shape
    const auto index = [](const char* file, const char* dataset) {
        return HDF5File::open(kData / file).value().root().dataset(dataset).value().chunkIndex();
    };
    MNE_COMPARE(index("h5py_layouts_earliest.h5", "extensible"), HDF5ChunkIndex::BTreeV1);
    MNE_COMPARE(index("h5py_layouts_earliest.h5", "many_chunks"), HDF5ChunkIndex::BTreeV1);
    MNE_COMPARE(index("h5py_layouts_latest.h5", "single_chunk"), HDF5ChunkIndex::SingleChunk);
    MNE_COMPARE(index("h5py_layouts_latest.h5", "single_chunk_plain"), HDF5ChunkIndex::SingleChunk);
    MNE_COMPARE(index("h5py_layouts_latest.h5", "chunked"), HDF5ChunkIndex::FixedArray);
    MNE_COMPARE(index("h5py_layouts_latest.h5", "many_chunks"), HDF5ChunkIndex::FixedArray);
    MNE_COMPARE(index("h5py_layouts_latest.h5", "many_chunks_deflate"), HDF5ChunkIndex::FixedArray);
    MNE_COMPARE(index("h5py_layouts_latest.h5", "extensible"), HDF5ChunkIndex::ExtensibleArray);
    MNE_COMPARE(index("h5py_layouts_latest.h5", "many_chunks_extensible"), HDF5ChunkIndex::ExtensibleArray);
    MNE_COMPARE(index("h5py_layouts_latest.h5", "btree2"), HDF5ChunkIndex::BTreeV2);
}

//=============================================================================================================

void TestIOHDF5::readsBlocksOfDatasets()
{
    for (const char* name : {"h5py_layouts_earliest.h5", "h5py_layouts_latest.h5"}) {
        const HDF5File file = HDF5File::open(kData / name).value();
        for (const char* path : {"contiguous", "chunked", "deflate", "all_filters", "extensible", "btree2", "compact", "cube", "many_chunks", "unallocated"}) {
            const HDF5Dataset dataset = file.root().dataset(path).value();
            const HDF5Value whole = dataset.read().value();
            const std::vector<std::uint64_t>& dims = dataset.dataspace().dims();
            // Every block of a small dataset, a few of a large one
            std::vector<std::uint64_t> start(dims.size(), 0);
            std::vector<std::uint64_t> count(dims.size(), 0);
            for (std::size_t d = 0; d < dims.size(); ++d) {
                start[d] = dims[d] / 3;
                count[d] = dims[d] - start[d] - (dims[d] > 4 ? 1 : 0);
            }
            const HDF5Value block = dataset.read(start, count).value();
            MNE_COMPARE(block.shape(), count);
            // The block's elements are those of the whole dataset at the same indices
            std::vector<double> expected;
            const std::vector<double> all = whole.toDoubles().value();
            std::vector<std::uint64_t> at(dims.size(), 0);
            const std::uint64_t n = block.size();
            for (std::uint64_t i = 0; i < n; ++i) {
                std::uint64_t rest = i;
                std::uint64_t flat = 0;
                for (std::size_t d = dims.size(); d-- > 0;) {
                    at[d] = start[d] + rest % count[d];
                    rest /= count[d];
                }
                for (std::size_t d = 0; d < dims.size(); ++d) {
                    flat = flat * dims[d] + at[d];
                }
                expected.push_back(all[flat]);
            }
            MNE_VERIFY2(block.toDoubles().value() == expected, std::format("{}:{}", name, path).c_str());
        }
    }
}

//=============================================================================================================

void TestIOHDF5::reportsMissingObjectsAndForeignFiles()
{
    const HDF5File file = HDF5File::open(kData / "h5py_types_earliest.h5").value();
    const auto missing = file.root().dataset("int/no_such");
    MNE_VERIFY(!missing && missing.error().code == ErrorCode::NotFound);
    const auto notGroup = file.root().group("int/int8_le");
    MNE_VERIFY(!notGroup && notGroup.error().code == ErrorCode::NotFound);
    const auto notDataset = file.root().dataset("int");
    MNE_VERIFY(!notDataset);
    const auto outside = file.root().dataset("float/f8_2d").value().read(std::vector<std::uint64_t>{2, 0}, std::vector<std::uint64_t>{2, 4});
    MNE_VERIFY(!outside && outside.error().code == ErrorCode::InvalidArgument);
    const auto foreign = HDF5File::open(kData / "make_hdf5_fixtures.py");
    MNE_VERIFY(!foreign && foreign.error().code == ErrorCode::Format);
    const auto absent = HDF5File::open(kData / "absent.h5");
    MNE_VERIFY(!absent && absent.error().code == ErrorCode::Io);
}

//=============================================================================================================

MNE_TEST_MAIN(TestIOHDF5, MNE_TEST_DATA(readsWhatH5pyReads), MNE_TEST(findsTheChunkIndexesHDF5Writes), MNE_TEST(readsBlocksOfDatasets), MNE_TEST(reportsMissingObjectsAndForeignFiles))
