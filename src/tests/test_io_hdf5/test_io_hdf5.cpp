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
#include <mne/base/string_utils.h>
#include <mne/base/json.h>
#include <mne/base/temporary_directory.h>
#include <mne/io/hdf5/h5io.h>
#include <mne/io/hdf5/hdf5_datatype.h>
#include <mne/io/hdf5/hdf5_file.h>
#include <mne/io/hdf5/hdf5_value.h>
#include <mne/io/hdf5/hdf5_writer.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <bit>
#include <exception>
#include <complex>
#include <cstdlib>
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
std::string compare(const HDF5Value& value, const JSONValue& oracle, const HDF5File* file, const std::string& where)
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
                got = file != nullptr ? file->pathOf(value.unsignedIntegers()[i]).value_or("?") : "?";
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

std::string compare_attributes(const HDF5Object& object, const JSONValue& oracle, const HDF5File* file)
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
        return utf8_from_path(path.filename()) + ": " + file.error().what();
    }
    const JSONObject& o = oracle.to_object();
    if (file->superblockVersion() != o["superblock"].to_int() || static_cast<std::int64_t>(file->superblockOffset()) != o["superblock_offset"].to_integer()) {
        return utf8_from_path(path.filename()) + ": superblock differs";
    }
    const HDF5Group root = file->root();
    for (const auto& member : o["objects"].to_object()) {
        const std::string& objectPath = member.key();
        const JSONObject& entry = member.value().to_object();
        const std::string where = utf8_from_path(path.filename()) + ":" + objectPath;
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
            const std::string diff = compare_attributes(*group, entry["attrs"], &*file);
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
        std::string diff = compare(*value, entry["value"], &*file, where);
        if (diff.empty()) {
            diff = compare_attributes(*dataset, entry["attrs"], &*file);
        }
        if (!diff.empty()) {
            return diff;
        }
    }
    return {};
}

/** The first difference between an h5io object MNE-CPP read and what h5io.read_hdf5 returned, or nothing. */
std::string compare_h5io(const H5ioValue& value, const JSONValue& oracle, const std::string& where)
{
    const JSONObject& o = oracle.to_object();
    const std::string type = o["type"].to_std_string();
    const auto fail = [&where](const std::string& what) {
        return where + ": " + what;
    };
    if (type == "None") {
        return value.isNone() ? std::string() : fail("not None");
    }
    if (type == "bool") {
        return value.kind() == H5ioKind::Bool && value.toBool() == o["value"].to_bool() ? std::string() : fail("bool differs");
    }
    if (type == "int") {
        // h5io reads a bool back as int; MNE-CPP keeps the bool
        const bool kindMatches = value.kind() == H5ioKind::Int || value.kind() == H5ioKind::Bool;
        return kindMatches && std::to_string(value.toInteger()) == o["value"].to_std_string() ? std::string() : fail("int differs");
    }
    if (type == "float") {
        return value.kind() == H5ioKind::Float && bits_of(value.toDouble()) == o["value"].to_std_string() ? std::string() : fail("float differs");
    }
    if (type == "str") {
        return value.kind() == H5ioKind::String && hex_of(value.text()) == o["value"].to_std_string() ? std::string() : fail("str differs");
    }
    if (type == "datetime" || type == "date" || type == "timezone") {
        const H5ioKind kind = type == "datetime" ? H5ioKind::Datetime : (type == "date" ? H5ioKind::Date : H5ioKind::Timezone);
        return value.kind() == kind && value.text() == o["value"].to_std_string() ? std::string() : fail(type + " differs");
    }
    if (type == "dict") {
        const JSONArray& items = o["items"].to_array();
        if (value.kind() != H5ioKind::Dict || value.items().size() != items.size()) {
            return fail("dict differs");
        }
        for (std::size_t i = 0; i < items.size(); ++i) {
            const std::string key = items[i].to_array()[0].to_std_string();
            const H5ioValue* member = value.find(key);
            if (member == nullptr) {
                return fail("no key " + key);
            }
            const std::string diff = compare_h5io(*member, items[i].to_array()[1], where + "/" + key);
            if (!diff.empty()) {
                return diff;
            }
        }
        return {};
    }
    if (type == "list" || type == "tuple") {
        const JSONArray& elements = o["elements"].to_array();
        if (value.kind() != (type == "list" ? H5ioKind::List : H5ioKind::Tuple) || value.elements().size() != elements.size()) {
            return fail(type + " differs");
        }
        for (std::size_t i = 0; i < elements.size(); ++i) {
            const std::string diff = compare_h5io(value.elements()[i], elements[i], std::format("{}[{}]", where, i));
            if (!diff.empty()) {
                return diff;
            }
        }
        return {};
    }
    if (type == "ndarray") {
        return value.kind() == H5ioKind::Array ? compare(value.array(), o["value"], nullptr, where) : fail("not an ndarray");
    }
    if (type.starts_with("np_")) {
        return value.kind() == H5ioKind::NumpyScalar && value.typeName() == type.substr(3) ? compare(value.array(), o["value"], nullptr, where) : fail("numpy scalar differs");
    }
    if (value.kind() != H5ioKind::Sparse || value.typeName() != type || value.sparseShape().first != o["shape"].to_array()[0].to_integer() || value.sparseShape().second != o["shape"].to_array()[1].to_integer()) {
        return fail("sparse matrix differs");
    }
    std::string diff = compare(value.array(), o["data"], nullptr, where + ".data");
    diff = diff.empty() ? compare(value.sparseIndices(), o["indices"], nullptr, where + ".indices") : diff;
    return diff.empty() ? compare(value.sparseIndptr(), o["indptr"], nullptr, where + ".indptr") : diff;
}

/** The keys of two dicts whose values differ. */
std::string differing_keys(const H5ioValue& a, const H5ioValue& b)
{
    std::string out;
    for (const auto& [key, value] : a.items()) {
        const H5ioValue* other = b.find(key);
        if (other == nullptr || !(*other == value)) {
            out += key + " ";
        }
    }
    return out;
}

/** The objects of make_hdf5_fixtures.py's h5io_objects(), built in MNE-CPP. */
H5ioValue h5io_objects()
{
    using T = HDF5Datatype;
    H5ioValue d = H5ioValue::dict();
    d.insert("none", H5ioValue::none());
    d.insert("true", H5ioValue::boolean(true));
    d.insert("false", H5ioValue::boolean(false));
    d.insert("int", H5ioValue::integer(42));
    d.insert("negative", H5ioValue::integer(-7));
    d.insert("float", H5ioValue::real(0.1));
    d.insert("str", H5ioValue::string("h\xc3\xa9llo / w\xc3\xb6rld"));
    d.insert("empty_str", H5ioValue::string(""));
    d.insert("datetime", H5ioValue::datetime("2026-12-15T10:17:16.463000"));
    d.insert("datetime_tz", H5ioValue::datetime("2002-12-03T19:01:10.720100+00:00"));
    d.insert("date", H5ioValue::date("2026-12-15"));
    d.insert("timezone", H5ioValue::timezone("datetime.timezone(datetime.timedelta(seconds=3600), 'CET')"));
    H5ioValue inner = H5ioValue::list();
    inner.append(H5ioValue::integer(4));
    inner.append(H5ioValue::list()).append(H5ioValue::integer(5));
    H5ioValue list = H5ioValue::list();
    list.append(H5ioValue::integer(1));
    list.append(H5ioValue::string("two"));
    list.append(H5ioValue::real(3.0));
    list.append(H5ioValue::none());
    list.append(inner);
    d.insert("list", list);
    H5ioValue tuple = H5ioValue::tuple();
    tuple.append(H5ioValue::real(1.5));
    tuple.append(H5ioValue::string("x"));
    d.insert("tuple", tuple);
    d.insert("empty_list", H5ioValue::list());
    d.insert("empty_dict", H5ioValue::dict());
    H5ioValue nested = H5ioValue::dict();
    nested.insert("a", H5ioValue::dict()).insert("b", H5ioValue::dict()).insert("c", H5ioValue::array(HDF5Value::fromIntegers({0, 1, 2}, {3})));
    nested.insert("with/slash", H5ioValue::integer(1));
    d.insert("nested", nested);
    d.insert("array_f8", H5ioValue::array(HDF5Value::fromFloats({0.0, 1.0 / 3.0, 2.0 / 3.0, 3.0 / 3.0, 4.0 / 3.0, 5.0 / 3.0}, {2, 3})));
    d.insert("array_f4", H5ioValue::array(HDF5Value::fromFloats({1.5, -2.25}, {2}, T::floatingPoint(4))));
    d.insert("array_i8", H5ioValue::array(HDF5Value::fromIntegers({1, -2, 3, -4}, {2, 2})));
    d.insert("array_u1", H5ioValue::array(HDF5Value::fromUnsigned({0, 255}, {2}, T::integer(1, false))));
    d.insert("array_bool", H5ioValue::array(HDF5Value::fromBools({true, false, true}, {3})));
    d.insert("array_c16", H5ioValue::array(HDF5Value::fromComplex({{1.0, 1.0}, {-0.0, -2.5}}, {2})));
    d.insert("array_empty", H5ioValue::array(HDF5Value::fromFloats({}, {0, 3})));
    d.insert("array_scalar", H5ioValue::array(HDF5Value::fromFloats({3.5}, {})));
    d.insert("array_str", H5ioValue::array(HDF5Value::fromStrings({"ab", "\xc3\xa7"
                                                                         "d"},
                                                                  {2})));
    // numpy.float64 is a Python float, which h5io stores as "float"
    d.insert("np_float64", H5ioValue::real(2.5));
    d.insert("np_int32", H5ioValue::numpyScalar(HDF5Value::fromIntegers({-3}, {1}, T::integer(4, true)), "int32"));
    d.insert("np_bool", H5ioValue::numpyScalar(HDF5Value::fromBools({true}, {1}), "bool"));
    d.insert("csc", H5ioValue::sparse("csc_matrix", 2, 3, HDF5Value::fromFloats({1, 2, 3}, {3}), HDF5Value::fromIntegers({0, 0, 1}, {3}, T::integer(4, true)), HDF5Value::fromIntegers({0, 1, 1, 3}, {4}, T::integer(4, true))));
    d.insert("csr", H5ioValue::sparse("csr_array", 3, 3, HDF5Value::fromFloats({1.5, 2, -3}, {3}), HDF5Value::fromIntegers({1, 0, 2}, {3}, T::integer(4, true)), HDF5Value::fromIntegers({0, 1, 2, 3}, {4}, T::integer(4, true))));
    return d;
}

/** The tree MNE-CPP writes to data/mnecpp_written.h5: every type, layout and filter the writer supports. */
void fill_written_tree(HDF5WriteGroup& root)
{
    using T = HDF5Datatype;
    root.setAttribute("title", HDF5Value::fromString("MNE-CPP HDF5 writer"));
    root.setAttribute("version", HDF5Value::fromUnsigned({3, 0, 0}, {3}, T::integer(1, false)));
    Eigen::MatrixXd matrix(3, 4);
    matrix << 1.0, -2.5, 3.25, 1e-300, 0.0, -0.0, 1e300, 7.0 / 3.0, -1.0, 2.0, 3.0, 4.0;
    HDF5WriteDataset& f8 = root.createDataset("float64_2d", HDF5Value::fromMatrix(matrix));
    f8.setAttribute("unit", HDF5Value::fromString("V"));
    f8.setAttribute("complex", HDF5Value::fromComplex({{1.0, -1.0}}, {}));
    f8.setAttribute("bool", HDF5Value::fromBools({true}, {}));
    f8.setAttribute("null", HDF5Value::null(T::floatingPoint(8)));
    f8.setAttribute("strings", HDF5Value::fromStrings({"a", "", "\xc3\xa9t\xc3\xa9"}, {3}));
    f8.setAttribute("float32", HDF5Value::fromFloats({0.5f, -1.25f}, {2}, T::floatingPoint(4)));
    root.createDataset("float32", HDF5Value::fromFloats({1.5, -2.25, static_cast<double>(3.0e38f), static_cast<double>(1e-40f)}, {4}, T::floatingPoint(4)));
    root.createDataset("float64_be", HDF5Value::fromFloats({1.0, -0.125, 6.02e23}, {3}, T::floatingPoint(8, HDF5ByteOrder::BigEndian)));
    root.createDataset("int8", HDF5Value::fromIntegers({-128, 0, 127}, {3}, T::integer(1, true)));
    root.createDataset("int16_be", HDF5Value::fromIntegers({-32768, 1, 32767}, {3}, T::integer(2, true, HDF5ByteOrder::BigEndian)));
    root.createDataset("int32", HDF5Value::fromIntegers({-2147483648LL, -1, 2147483647}, {3}, T::integer(4, true)));
    root.createDataset("int64", HDF5Value::fromIntegers({std::numeric_limits<std::int64_t>::min(), 0, std::numeric_limits<std::int64_t>::max()}, {3}));
    root.createDataset("uint8", HDF5Value::fromUnsigned({0, 255}, {2}, T::integer(1, false)));
    root.createDataset("uint16", HDF5Value::fromUnsigned({0, 65535}, {2}, T::integer(2, false)));
    root.createDataset("uint32", HDF5Value::fromUnsigned({0, 4294967295ULL}, {2}, T::integer(4, false)));
    root.createDataset("uint64", HDF5Value::fromUnsigned({0, std::numeric_limits<std::uint64_t>::max()}, {2}));
    root.createDataset("complex128", HDF5Value::fromComplex({{1, 2}, {-3.5, 0.25}, {0, -0.0}, {1e300, -1e-300}}, {2, 2}));
    root.createDataset("complex64", HDF5Value::fromComplex({{1.5, -2}}, {1}, 4));
    root.createDataset("bool", HDF5Value::fromBools({true, false, true}, {3}));
    HDF5Value colours = HDF5Value::fromIntegers({0, 5, 5}, {3}, T::enumeration(T::integer(1, true), {"RED", "BLUE"}, {0, 5}));
    root.createDataset("string_fixed", HDF5Value::fromStrings({"abc", "", "abcdef"}, {3}, T::fixedString(6)));
    root.createDataset("strings", HDF5Value::fromStrings({"", "alpha", "\xc3\xbcml\xc3\xa4ut", "\xe6\x97\xa5\xe6\x9c\xac"}, {2, 2}));
    root.createDataset("string_scalar", HDF5Value::fromString("a scalar string"));
    root.createDataset("scalar_int", HDF5Value::fromIntegers({-42}, {}));
    root.createDataset("null", HDF5Value::null(T::floatingPoint(8)));
    root.createDataset("empty", HDF5Value::fromFloats({}, {0}));
    root.createDataset("empty_2d", HDF5Value::fromIntegers({}, {3, 0}, T::integer(2, true)));
    root.createDataset("opaque", HDF5Value::fromStrings({std::string("\x00\x01\x02\x03", 4), "\xff\xfe\xfd\xfc"}, {2}, T::opaque(4)));
    std::vector<double> grid;
    for (int i = 0; i < 70; ++i) {
        grid.push_back(i * 1.25 - 3);
    }
    root.createDataset("chunked", HDF5Value::fromFloats(grid, {10, 7}), {.chunk_shape = {4, 3}, .deflate_level = -1, .shuffle = false});
    root.createDataset("deflate", HDF5Value::fromFloats(grid, {10, 7}), {.chunk_shape = {4, 3}, .deflate_level = 4, .shuffle = false});
    std::vector<std::int64_t> ramp;
    for (int i = 0; i < 3000; ++i) {
        ramp.push_back(i % 1000 - 500);
    }
    root.createDataset("shuffle_deflate", HDF5Value::fromIntegers(std::vector<std::int64_t>(ramp.begin(), ramp.begin() + 100), {100}, T::integer(4, true)), {.chunk_shape = {30}, .deflate_level = 6, .shuffle = true});
    root.createDataset("many_chunks", HDF5Value::fromIntegers(ramp, {3000}, T::integer(2, true)), {.chunk_shape = {10}, .deflate_level = 1, .shuffle = false});
    root.createDataset("single_chunk", HDF5Value::fromFloats(grid, {10, 7}), {.chunk_shape = {}, .deflate_level = 9, .shuffle = false});
    root.createDataset("chunked_strings", HDF5Value::fromStrings({"one", "two", "", "four", "five"}, {5}), {.chunk_shape = {2}, .deflate_level = 4, .shuffle = false});
    root.createDataset("enum_values", colours);
    HDF5WriteGroup& deep = root.createGroup("group").createGroup("nested").createGroup("deep");
    deep.setAttribute("depth", HDF5Value::fromIntegers({3}, {}, T::integer(4, true)));
    root.createGroup("empty_group");
    HDF5WriteGroup& big = root.createGroup("big");
    for (int i = 0; i < 300; ++i) {
        HDF5WriteDataset& d = big.createDataset(std::format("key_{:03d}", i), HDF5Value::fromIntegers({i}, {1}));
        d.setAttribute("TITLE", HDF5Value::fromString("int"));
    }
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
    void writesWhatItReads();
    void writesWhatH5pyReads();
    void refusesWhatItCannotWrite();
    void readsWhatH5ioReads();
    void writesWhatH5ioReads();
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
    try {
        MNE_FETCH(std::string, name);
        const JSONDocument oracle = load_json(kData / "hdf5_oracle.json");
        const std::string diff = compare_file(kData / name, oracle.object()["files"].to_object()[name]);
        MNE_VERIFY2(diff.empty(), diff.c_str());
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIOHDF5::findsTheChunkIndexesHDF5Writes()
{
    try {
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
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIOHDF5::readsBlocksOfDatasets()
{
    try {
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
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIOHDF5::reportsMissingObjectsAndForeignFiles()
{
    try {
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
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIOHDF5::writesWhatItReads()
{
    try {
        HDF5Writer writer;
        fill_written_tree(writer.root());
        const std::vector<std::byte> bytes = writer.toBytes().value();
        // MNE_CPP_HDF5_FIXTURE_DIR set: also write the fixture that make_hdf5_fixtures.py --verify reads with h5py
        if (const char* dir = std::getenv("MNE_CPP_HDF5_FIXTURE_DIR")) {
            MNE_VERIFY(writer.write(std::filesystem::path(dir) / "mnecpp_written.h5").has_value());
        }
        MNE_COMPARE(writer.toBytes().value(), bytes);
        const HDF5File file = HDF5File::fromBytes(bytes).value();
        MNE_COMPARE(file.superblockVersion(), 0);
        const HDF5Group root = file.root();
        // Every dataset and attribute reads back as written, datatype and shape included
        const auto check = [&root](const HDF5WriteGroup& group, const std::string& prefix, auto& self) -> std::string {
            for (const auto& [name, dataset] : group.datasets()) {
                auto read = root.dataset(prefix + name);
                if (!read) {
                    return prefix + name + ": " + read.error().what();
                }
                if (!(read->read().value() == dataset->value())) {
                    return prefix + name + ": value differs";
                }
                for (const auto& [attributeName, value] : dataset->attributes()) {
                    if (!(read->readAttribute(attributeName).value() == value)) {
                        return prefix + name + "@" + attributeName + ": value differs";
                    }
                }
            }
            for (const auto& [name, child] : group.groups()) {
                auto read = root.group(prefix + name);
                if (!read) {
                    return prefix + name + ": " + read.error().what();
                }
                for (const auto& [attributeName, value] : child->attributes()) {
                    if (!(read->readAttribute(attributeName).value() == value)) {
                        return prefix + name + "@" + attributeName + ": value differs";
                    }
                }
                const std::string diff = self(*child, prefix + name + "/", self);
                if (!diff.empty()) {
                    return diff;
                }
            }
            return {};
        };
        HDF5Writer expected;
        fill_written_tree(expected.root());
        const std::string diff = check(expected.root(), "/", check);
        MNE_VERIFY2(diff.empty(), diff.c_str());
        MNE_COMPARE(root.group("big").value().linkNames().value().size(), std::size_t{300});
        MNE_COMPARE(root.dataset("many_chunks").value().chunkIndex(), HDF5ChunkIndex::BTreeV1);
        MNE_COMPARE(root.dataset("shuffle_deflate").value().filters(), (std::vector<HDF5Filter>{HDF5Filter::Shuffle, HDF5Filter::Deflate}));
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIOHDF5::writesWhatH5pyReads()
{
    try {
        // The committed file is what MNE-CPP writes today, and h5py read what MNE-CPP wrote into it
        HDF5Writer writer;
        fill_written_tree(writer.root());
        const std::vector<std::byte> committed = read_file_bytes(kData / "mnecpp_written.h5").value();
        MNE_VERIFY2(writer.toBytes().value() == committed, "the writer's bytes changed: rerun the fixture generation (make_hdf5_fixtures.py --verify)");
        const JSONDocument oracle = load_json(kData / "mnecpp_written_oracle.json");
        for (const auto& member : oracle.object()["files"].to_object()) {
            const std::string diff = compare_file(kData / member.key(), member.value());
            MNE_VERIFY2(diff.empty(), diff.c_str());
        }
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIOHDF5::refusesWhatItCannotWrite()
{
    try {
        const auto fails = [](auto fill, ErrorCode code) {
            HDF5Writer writer;
            fill(writer.root());
            const auto bytes = writer.toBytes();
            return !bytes && bytes.error().code == code;
        };
        MNE_VERIFY(fails([](HDF5WriteGroup& g) { g.createGroup("a/b"); }, ErrorCode::InvalidArgument));
        MNE_VERIFY(fails([](HDF5WriteGroup& g) { g.createGroup(""); }, ErrorCode::InvalidArgument));
        MNE_VERIFY(fails([](HDF5WriteGroup& g) { g.createGroup("x"); g.createDataset("x", HDF5Value::fromString("y")); }, ErrorCode::InvalidArgument));
        MNE_VERIFY(fails([](HDF5WriteGroup& g) { g.createDataset("x", HDF5Value::fromFloats({1, 2}, {3})); }, ErrorCode::InvalidArgument));
        MNE_VERIFY(fails([](HDF5WriteGroup& g) { g.createDataset("x", HDF5Value::fromIntegers({300}, {1}, HDF5Datatype::integer(1, true))); }, ErrorCode::InvalidArgument));
        MNE_VERIFY(fails([](HDF5WriteGroup& g) { g.createDataset("x", HDF5Value::fromStrings({"toolong"}, {1}, HDF5Datatype::fixedString(3))); }, ErrorCode::InvalidArgument));
        MNE_VERIFY(fails([](HDF5WriteGroup& g) { g.createDataset("x", HDF5Value::fromFloats({1}, {1}), {.chunk_shape = {1, 1}, .deflate_level = -1, .shuffle = false}); }, ErrorCode::InvalidArgument));
        MNE_VERIFY(fails([](HDF5WriteGroup& g) { g.setAttribute("big", HDF5Value::fromFloats(std::vector<double>(9000, 1.0), {9000})); }, ErrorCode::Unsupported));
        MNE_VERIFY(fails([](HDF5WriteGroup& g) { g.createDataset("x", HDF5Value::fromFloats({1}, {1}, HDF5Datatype::floatingPoint(2))); }, ErrorCode::Unsupported));
        const TemporaryDirectory dir("test_io_hdf5");
        HDF5Writer writer;
        writer.root().createDataset("x", HDF5Value::fromString("y"));
        const auto missingFolder = writer.write(dir.file_path("no/such/folder.h5"));
        MNE_VERIFY(!missingFolder && missingFolder.error().code == ErrorCode::Io);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIOHDF5::readsWhatH5ioReads()
{
    try {
        const JSONDocument oracle = load_json(kData / "hdf5_oracle.json");
        const JSONObject& objects = oracle.object()["h5io_objects"].to_object();
        const H5ioValue objectsRead = read_h5io(kData / "h5io_objects.h5", "h5io").value();
        std::string diff = compare_h5io(objectsRead, objects["h5io_objects.h5"], "h5io_objects.h5");
        MNE_VERIFY2(diff.empty(), diff.c_str());
        diff = compare_h5io(read_h5io(kData / "h5io_json.h5", "mnepython").value(), objects["h5io_json.h5"], "h5io_json.h5");
        MNE_VERIFY2(diff.empty(), diff.c_str());
        // The objects as MNE-CPP builds them are the ones h5io wrote
        MNE_VERIFY2(objectsRead == h5io_objects(), differing_keys(objectsRead, h5io_objects()).c_str());
        const Eigen::SparseMatrix<double> csc = objectsRead.find("csc")->toSparseMatrix().value();
        MNE_COMPARE(Eigen::MatrixXd(csc), (Eigen::MatrixXd(2, 3) << 1, 0, 2, 0, 0, 3).finished());
        MNE_COMPARE(objectsRead.find("array_f8")->toMatrix().value()(1, 2), 5.0 / 3.0);
        const auto missing = read_h5io(kData / "h5io_objects.h5", "mnepython");
        MNE_VERIFY(!missing && missing.error().code == ErrorCode::NotFound);
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

void TestIOHDF5::writesWhatH5ioReads()
{
    try {
        HDF5Writer writer;
        MNE_VERIFY(write_h5io(writer.root(), "h5io", h5io_objects()).has_value());
        const std::vector<std::byte> bytes = writer.toBytes().value();
        if (const char* dir = std::getenv("MNE_CPP_HDF5_FIXTURE_DIR")) {
            MNE_VERIFY(write_h5io(std::filesystem::path(dir) / "mnecpp_h5io.h5", h5io_objects()).has_value());
        }
        // MNE-CPP reads back what it wrote, and still writes the committed file
        MNE_VERIFY(read_h5io(HDF5File::fromBytes(bytes).value().root(), "h5io").value() == h5io_objects());
        MNE_VERIFY2(bytes == read_file_bytes(kData / "mnecpp_h5io.h5").value(), "the h5io bytes changed: rerun the fixture generation (make_hdf5_fixtures.py --verify)");
        // h5io read the same objects from MNE-CPP's file as from its own
        const JSONDocument oracle = load_json(kData / "mnecpp_written_oracle.json");
        MNE_COMPARE(oracle.object()["h5io_difference"].to_std_string(), std::string());
        const std::string diff = compare_h5io(h5io_objects(), oracle.object()["h5io_objects"].to_object()["mnecpp_h5io.h5"], "mnecpp_h5io.h5");
        MNE_VERIFY2(diff.empty(), diff.c_str());
    } catch (const std::exception& e) {
        MNE_FAIL(e.what());
    }
}

//=============================================================================================================

MNE_TEST_MAIN(TestIOHDF5, MNE_TEST_DATA(readsWhatH5pyReads), MNE_TEST(findsTheChunkIndexesHDF5Writes), MNE_TEST(readsBlocksOfDatasets), MNE_TEST(reportsMissingObjectsAndForeignFiles), MNE_TEST(writesWhatItReads), MNE_TEST(writesWhatH5pyReads), MNE_TEST(refusesWhatItCannotWrite), MNE_TEST(readsWhatH5ioReads), MNE_TEST(writesWhatH5ioReads))
