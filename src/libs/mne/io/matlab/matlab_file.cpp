//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     matlab_file.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of MATLABValue and read_mat_v73(), after the layout MATLAB's save -v7.3 writes (as h5py and
 *           pymatreader read it).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "matlab_file.h"

#include <mne/base/byte_stream.h>
#include <mne/base/endian.h>
#include <mne/base/string_utils.h>
#include <mne/io/hdf5/hdf5_file.h>
#include <mne/io/hdf5/hdf5_value.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <numeric>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr int kMaxDepth = 64;

std::unexpected<Error> damaged(std::string what)
{
    return std::unexpected(Error(ErrorCode::Format, "MATLAB v7.3: " + std::move(what)));
}

MATLABClass class_of(std::string_view name)
{
    static const std::array<std::pair<std::string_view, MATLABClass>, 14> classes{{{"double", MATLABClass::Double},
                                                                                   {"single", MATLABClass::Single},
                                                                                   {"int8", MATLABClass::Int8},
                                                                                   {"uint8", MATLABClass::UInt8},
                                                                                   {"int16", MATLABClass::Int16},
                                                                                   {"uint16", MATLABClass::UInt16},
                                                                                   {"int32", MATLABClass::Int32},
                                                                                   {"uint32", MATLABClass::UInt32},
                                                                                   {"int64", MATLABClass::Int64},
                                                                                   {"uint64", MATLABClass::UInt64},
                                                                                   {"logical", MATLABClass::Logical},
                                                                                   {"char", MATLABClass::Char},
                                                                                   {"struct", MATLABClass::Struct},
                                                                                   {"cell", MATLABClass::Cell}}};
    for (const auto& [n, c] : classes) {
        if (n == name) {
            return c;
        }
    }
    return MATLABClass::Unsupported;
}

/** The text of a string attribute, also of a fixed-length one. */
std::string text_attribute(const HDF5Object& object, std::string_view name)
{
    if (!object.hasAttribute(name)) {
        return {};
    }
    auto value = object.readAttribute(name);
    if (!value) {
        return {};
    }
    auto text = value->toString();
    return text.value_or(std::string());
}

/** The most elements a sparse matrix (held dense) or a struct array may have. */
constexpr std::uint64_t kMaxElements = std::uint64_t{1} << 27;

/**
 * A count or index stored as a double, truncated, or @p fallback unless it is finite and within [0, 2^53]: a cast of
 * NaN or of a negative value to an unsigned type is undefined (and differs between x86 and ARM).
 */
std::uint64_t whole_of(double value, std::uint64_t fallback)
{
    return std::isfinite(value) && value >= 0.0 && value <= 9007199254740992.0 ? static_cast<std::uint64_t>(value) : fallback;
}

std::int64_t integer_attribute(const HDF5Object& object, std::string_view name, std::int64_t fallback)
{
    if (!object.hasAttribute(name)) {
        return fallback;
    }
    auto value = object.readAttribute(name);
    if (!value) {
        return fallback;
    }
    return value->toInteger().value_or(fallback);
}

/** UTF-8 of UTF-16 code units (unpaired surrogates as U+FFFD). */
std::string utf8_of(const std::vector<double>& units, std::size_t begin, std::size_t step, std::size_t count)
{
    std::string out;
    auto put = [&out](std::uint32_t c) {
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    };
    for (std::size_t k = 0; k < count; ++k) {
        const auto u = static_cast<std::uint32_t>(units[begin + k * step]);
        if (u >= 0xD800 && u < 0xDC00 && k + 1 < count) {
            const auto low = static_cast<std::uint32_t>(units[begin + (k + 1) * step]);
            if (low >= 0xDC00 && low < 0xE000) {
                put(0x10000 + ((u - 0xD800) << 10) + (low - 0xDC00));
                ++k;
                continue;
            }
        }
        put(u >= 0xD800 && u < 0xE000 ? 0xFFFD : u);
    }
    return out;
}

} // namespace

namespace mne
{

/** Reads the objects of one file; it owns the map from object addresses to paths that references need. */
struct MATLABReader
{
    HDF5File file;
    std::map<std::uint64_t, std::string> paths;

    void index(const HDF5Group& group, const std::string& prefix)
    {
        auto names = group.linkNames();
        if (!names) {
            return;
        }
        for (const std::string& name : *names) {
            auto kind = group.kindOf(name);
            if (!kind) {
                continue;
            }
            if (*kind == HDF5ObjectKind::Group) {
                if (auto g = group.group(name)) {
                    paths.emplace(g->address(), prefix + "/" + name);
                }
            } else if (*kind == HDF5ObjectKind::Dataset) {
                if (auto d = group.dataset(name)) {
                    paths.emplace(d->address(), prefix + "/" + name);
                }
            }
        }
    }

    Expected<MATLABValue> referenced(std::uint64_t address, int depth)
    {
        std::string path;
        if (const auto it = paths.find(address); it != paths.end()) {
            path = it->second;
        } else {
            auto found = file.pathOf(address);
            if (!found) {
                return std::unexpected(found.error());
            }
            path = *std::move(found);
        }
        return object(path, depth);
    }

    Expected<MATLABValue> object(const std::string& path, int depth)
    {
        if (depth > kMaxDepth) {
            return damaged(std::format("{} nests too deep", path));
        }
        const HDF5Group root = file.root();
        auto kind = root.kindOf(path);
        if (!kind) {
            return std::unexpected(kind.error());
        }
        if (*kind == HDF5ObjectKind::Group) {
            auto group = root.group(path);
            if (!group) {
                return std::unexpected(group.error());
            }
            return fromGroup(*group, depth);
        }
        if (*kind == HDF5ObjectKind::Dataset) {
            auto dataset = root.dataset(path);
            if (!dataset) {
                return std::unexpected(dataset.error());
            }
            return fromDataset(*dataset, depth);
        }
        return damaged(std::format("{} is a link", path));
    }

    Expected<std::vector<MATLABValue>> dereference(const HDF5Value& refs, int depth)
    {
        std::vector<MATLABValue> out;
        for (const std::uint64_t address : refs.unsignedIntegers()) {
            auto value = referenced(address, depth + 1);
            if (!value) {
                return std::unexpected(value.error());
            }
            out.push_back(*std::move(value));
        }
        return out;
    }

    static std::vector<std::uint64_t> matlab_dims(const std::vector<std::uint64_t>& shape)
    {
        std::vector<std::uint64_t> dims(shape.rbegin(), shape.rend());
        while (dims.size() < 2) {
            dims.push_back(1);
        }
        return dims;
    }

    Expected<MATLABValue> fromDataset(const HDF5Dataset& dataset, int depth)
    {
        MATLABValue v;
        v.m_className = text_attribute(dataset, "MATLAB_class");
        v.m_class = class_of(v.m_className);
        auto value = dataset.read();
        if (!value) {
            return std::unexpected(value.error());
        }
        if (integer_attribute(dataset, "MATLAB_empty", 0) != 0) {
            // An empty array stores its dimensions
            const std::vector<double> d = value->toDoubles().value_or(std::vector<double>());
            v.m_dims.clear();
            for (auto it = d.rbegin(); it != d.rend(); ++it) {
                v.m_dims.push_back(whole_of(*it, 0));
            }
            if (v.m_dims.size() < 2) {
                v.m_dims = {0, 0};
            }
            if (v.numel() != 0) {
                v.m_dims = {0, 0};
            }
            return v;
        }
        v.m_dims = matlab_dims(value->shape());
        if (value->kind() == HDF5ValueKind::Reference) {
            auto elements = dereference(*value, depth);
            if (!elements) {
                return std::unexpected(elements.error());
            }
            if (v.m_class == MATLABClass::Cell || v.m_className.empty()) {
                v.m_class = MATLABClass::Cell;
                v.m_className = "cell";
            }
            v.m_cells = *std::move(elements);
            return v;
        }
        if (v.m_class == MATLABClass::Unsupported || v.m_class == MATLABClass::Struct || v.m_class == MATLABClass::Cell) {
            // Objects (string, function_handle, classdef) are stored as opaque uint32 data
            v.m_class = MATLABClass::Unsupported;
            return v;
        }
        if (value->kind() == HDF5ValueKind::Compound) {
            const HDF5Value* real = value->field("real");
            const HDF5Value* imag = value->field("imag");
            if (real == nullptr || imag == nullptr) {
                return damaged(std::format("{} is a compound that is not complex", dataset.path()));
            }
            v.m_real = real->toDoubles().value_or(std::vector<double>());
            v.m_imag = imag->toDoubles().value_or(std::vector<double>());
            return v;
        }
        if (value->kind() == HDF5ValueKind::Complex) {
            for (const std::complex<double> c : value->complexes()) {
                v.m_real.push_back(c.real());
                v.m_imag.push_back(c.imag());
            }
            return v;
        }
        auto numbers = value->toDoubles();
        if (!numbers) {
            return damaged(std::format("{} is not numeric", dataset.path()));
        }
        v.m_real = *std::move(numbers);
        return v;
    }

    Expected<MATLABValue> fromGroup(const HDF5Group& group, int depth)
    {
        MATLABValue v;
        v.m_className = text_attribute(group, "MATLAB_class");
        v.m_class = class_of(v.m_className);
        // A sparse matrix: data, row indices ir and column pointers jc
        if (group.hasAttribute("MATLAB_sparse")) {
            const std::int64_t storedRows = integer_attribute(group, "MATLAB_sparse", 0);
            auto jcSet = group.dataset("jc");
            if (!jcSet) {
                return std::unexpected(jcSet.error());
            }
            auto jc = jcSet->read();
            if (!jc) {
                return std::unexpected(jc.error());
            }
            const std::vector<double> pointers = jc->toDoubles().value_or(std::vector<double>());
            const std::uint64_t cols = pointers.empty() ? 0 : pointers.size() - 1;
            // Held dense: the size is bounded before it is allocated
            if (storedRows < 0 || (cols > 0 && static_cast<std::uint64_t>(storedRows) > kMaxElements / cols)) {
                return std::unexpected(Error(ErrorCode::Unsupported, std::format("MATLAB: {} is a sparse matrix of {} x {}, larger than MNE-CPP holds dense", group.path(), storedRows, cols)));
            }
            const auto rows = static_cast<std::uint64_t>(storedRows);
            v.m_dims = {rows, cols};
            v.m_sparse = true;
            v.m_real.assign(rows * cols, 0.0);
            if (group.contains("data") && group.contains("ir")) {
                auto read = [&group](std::string_view name) -> Expected<HDF5Value> {
                    auto d = group.dataset(name);
                    if (!d) {
                        return std::unexpected(d.error());
                    }
                    return d->read();
                };
                auto data = read("data");
                auto ir = read("ir");
                if (!data || !ir) {
                    return damaged(std::format("{} is a damaged sparse matrix", group.path()));
                }
                const std::vector<double> values = data->toDoubles().value_or(std::vector<double>());
                const std::vector<double> rowIndex = ir->toDoubles().value_or(std::vector<double>());
                for (std::uint64_t c = 0; c < cols; ++c) {
                    for (std::uint64_t k = whole_of(pointers[c], 0); k < whole_of(pointers[c + 1], 0) && k < values.size() && k < rowIndex.size(); ++k) {
                        const std::uint64_t r = whole_of(rowIndex[k], rows);
                        if (r < rows) {
                            v.m_real[c * rows + r] = values[k];
                        }
                    }
                }
            }
            return v;
        }
        if (v.m_class != MATLABClass::Struct) {
            v.m_class = MATLABClass::Unsupported;
            v.m_dims = {1, 1};
            return v;
        }
        // The fields in MATLAB's order (MATLAB_fields), else by name
        std::vector<std::string> names;
        if (group.hasAttribute("MATLAB_fields")) {
            if (auto fields = group.readAttribute("MATLAB_fields")) {
                for (const HDF5Value& element : fields->elements()) {
                    std::string name;
                    if (!element.strings().empty()) {
                        for (const std::string& s : element.strings()) {
                            name += s;
                        }
                    } else {
                        for (const double c : element.toDoubles().value_or(std::vector<double>())) {
                            name += c >= 0.0 && c < 256.0 ? static_cast<char>(static_cast<unsigned char>(c)) : '?';
                        }
                    }
                    names.push_back(std::move(name));
                }
            }
        }
        if (names.empty()) {
            names = group.linkNames().value_or(std::vector<std::string>());
        }
        // A struct array keeps each field as references to the elements, without a MATLAB_class of its own
        std::vector<std::uint64_t> arrayDims;
        for (const std::string& name : names) {
            if (auto kind = group.kindOf(name); kind && *kind == HDF5ObjectKind::Dataset) {
                auto d = group.dataset(name);
                if (d && d->datatype().typeClass() == HDF5TypeClass::Reference && !d->hasAttribute("MATLAB_class")) {
                    arrayDims = matlab_dims(d->dataspace().dims());
                    break;
                }
            }
        }
        v.m_fieldNames = names;
        v.m_dims = arrayDims.empty() ? std::vector<std::uint64_t>{1, 1} : arrayDims;
        const std::uint64_t n = v.numel();
        if (n > kMaxElements) {
            return damaged(std::format("{} is a struct array of {} elements", group.path(), n));
        }
        for (const std::string& name : names) {
            std::vector<MATLABValue> perElement;
            if (!group.contains(name)) {
                perElement.resize(n);
            } else if (!arrayDims.empty()) {
                auto d = group.dataset(name);
                if (!d) {
                    return std::unexpected(d.error());
                }
                auto refs = d->read();
                if (!refs || refs->kind() != HDF5ValueKind::Reference || refs->size() != n) {
                    return damaged(std::format("{}/{} does not hold one reference per element", group.path(), name));
                }
                auto elements = dereference(*refs, depth);
                if (!elements) {
                    return std::unexpected(elements.error());
                }
                perElement = *std::move(elements);
            } else {
                auto child = object(group.path() == "/" ? "/" + name : group.path() + "/" + name, depth + 1);
                if (!child) {
                    return std::unexpected(child.error());
                }
                perElement.push_back(*std::move(child));
            }
            v.m_fields.push_back(std::move(perElement));
        }
        return v;
    }
};


/**
 * Reads the variables of a MAT-file of level 5 (MATLAB v5 to v7: the MAT-File Format of MathWorks, chapter 1): data
 * elements of a type, a size and the data (small elements packed in 8 bytes), each variable a miMATRIX element,
 * compressed ones in a miCOMPRESSED element (a zlib stream of the miMATRIX element).
 */
struct MATLABv5Reader
{
    bool swap = false;

    /** A data element: its type and its data. */
    struct Element
    {
        std::uint32_t type = 0;
        std::span<const std::byte> data;
    };

    template<Swappable T>
    T get(std::span<const std::byte> bytes, std::size_t offset) const
    {
        T value{};
        std::memcpy(&value, bytes.data() + offset, sizeof(T));
        return swap ? byte_swap(value) : value;
    }

    static std::unexpected<Error> v5_damaged(std::string what)
    {
        return std::unexpected(Error(ErrorCode::Format, "MAT-file (v5): " + std::move(what)));
    }

    /** The element at @p at, which is moved past it and its padding to 8 bytes. */
    Expected<Element> element(std::span<const std::byte> bytes, std::size_t& at) const
    {
        if (at + 8 > bytes.size()) {
            return v5_damaged("a data element is cut short");
        }
        const auto first = get<std::uint32_t>(bytes, at);
        Element e;
        if ((first >> 16U) != 0) {
            // small data element: type and size in the first 4 bytes, up to 4 bytes of data in the next
            e.type = first & 0xFFFFU;
            const std::uint32_t size = first >> 16U;
            if (size > 4) {
                return v5_damaged("a small data element claims more than 4 bytes");
            }
            e.data = bytes.subspan(at + 4, size);
            at += 8;
            return e;
        }
        e.type = first;
        const auto size = get<std::uint32_t>(bytes, at + 4);
        if (size > bytes.size() - at - 8) {
            return v5_damaged(std::format("a data element claims {} bytes, {} remain", size, bytes.size() - at - 8));
        }
        e.data = bytes.subspan(at + 8, size);
        // compressed elements are not padded
        at += 8 + (e.type == 15 ? size : ((static_cast<std::size_t>(size) + 7) & ~std::size_t{7}));
        at = std::min(at, bytes.size());
        return e;
    }

    /** The numbers of a numeric element of any type, as doubles. */
    Expected<std::vector<double>> numbers(const Element& e) const
    {
        const auto convert = [&]<typename T>(std::type_identity<T>) {
            std::vector<double> out(e.data.size() / sizeof(T));
            for (std::size_t i = 0; i < out.size(); ++i) {
                out[i] = static_cast<double>(get<T>(e.data, i * sizeof(T)));
            }
            return out;
        };
        switch (e.type) {
            case 1:
                return convert(std::type_identity<std::int8_t>{});
            case 2:
            case 16: // miUTF8 as bytes
                return convert(std::type_identity<std::uint8_t>{});
            case 3:
                return convert(std::type_identity<std::int16_t>{});
            case 4:
            case 17: // miUTF16
                return convert(std::type_identity<std::uint16_t>{});
            case 5:
                return convert(std::type_identity<std::int32_t>{});
            case 6:
            case 18: // miUTF32
                return convert(std::type_identity<std::uint32_t>{});
            case 7:
                return convert(std::type_identity<float>{});
            case 9:
                return convert(std::type_identity<double>{});
            case 12:
                return convert(std::type_identity<std::int64_t>{});
            case 13:
                return convert(std::type_identity<std::uint64_t>{});
            default:
                return v5_damaged(std::format("a numeric element of type {}", e.type));
        }
    }

    /** The characters of a char array: UTF-16 code units, or code points for UTF-8 and UTF-32 text. */
    Expected<std::vector<double>> characters(const Element& e) const
    {
        auto values = numbers(e);
        if (!values || (e.type != 16 && e.type != 18)) {
            return values;
        }
        std::vector<std::uint32_t> codes;
        if (e.type == 18) {
            for (const double v : *values) {
                codes.push_back(static_cast<std::uint32_t>(v));
            }
        } else {
            // UTF-8 to code points
            const std::vector<double>& b = *values;
            for (std::size_t i = 0; i < b.size();) {
                const auto c = static_cast<std::uint32_t>(b[i]);
                const std::size_t length = c < 0x80 ? 1 : (c >> 5U) == 0x6 ? 2
                    : (c >> 4U) == 0xE                                     ? 3
                    : (c >> 3U) == 0x1E                                    ? 4
                                                                           : 1;
                std::uint32_t code = length == 1 ? (c < 0x80 ? c : 0xFFFD) : (c & (0x7FU >> length));
                for (std::size_t k = 1; k < length; ++k) {
                    code = i + k < b.size() ? (code << 6U) | (static_cast<std::uint32_t>(b[i + k]) & 0x3FU) : 0xFFFD;
                }
                codes.push_back(code);
                i += length;
            }
        }
        // code points: one element each (scipy counts the characters so), UTF-8 of them as MATLABValue::text() gives
        std::vector<double> units(codes.begin(), codes.end());
        return units;
    }

    static std::string ascii(const Element& e)
    {
        std::string out;
        for (const std::byte b : e.data) {
            if (b == std::byte{0}) {
                break;
            }
            out += static_cast<char>(std::to_integer<unsigned char>(b));
        }
        return out;
    }

    /** The field names of a struct or object: their length, then the names padded to it. */
    Expected<std::vector<std::string>> fieldNames(std::span<const std::byte> bytes, std::size_t& at) const
    {
        auto length = element(bytes, at);
        auto names = length ? element(bytes, at) : length;
        if (!length || !names || length->data.size() < 4) {
            return v5_damaged("a struct without field names");
        }
        const auto width = static_cast<std::size_t>(get<std::int32_t>(length->data, 0));
        std::vector<std::string> out;
        if (width == 0) {
            return out;
        }
        for (std::size_t f = 0; f + width <= names->data.size(); f += width) {
            out.push_back(ascii(Element{1, names->data.subspan(f, width)}));
        }
        return out;
    }

    /** A miMATRIX element (its data), with its name. */
    Expected<MATLABValue> matrix(std::span<const std::byte> bytes, std::string& name, int depth) const
    {
        if (depth > kMaxDepth) {
            return v5_damaged("the variables nest too deep");
        }
        MATLABValue v;
        if (bytes.empty()) {
            return v; // an empty element is an empty double array
        }
        std::size_t at = 0;
        auto flags = element(bytes, at);
        if (!flags || flags->data.size() < 8) {
            return v5_damaged("an array without its flags");
        }
        const auto word = get<std::uint32_t>(flags->data, 0);
        const std::uint32_t mxClass = word & 0xFFU;
        const bool complex = (word & 0x0800U) != 0;
        const bool logical = (word & 0x0200U) != 0;
        if (mxClass == 17) {
            // an object of MATLAB's class system (string, table, ...): its name, "MCOS" and its class
            v.m_class = MATLABClass::Unsupported;
            v.m_className = "opaque";
            v.m_dims = {1, 1};
            auto n = element(bytes, at);
            auto system = n ? element(bytes, at) : n;
            auto cls = system ? element(bytes, at) : system;
            if (n && cls) {
                name = ascii(*n);
                v.m_className = ascii(*cls);
            }
            return v;
        }
        auto dims = element(bytes, at);
        auto label = dims ? element(bytes, at) : dims;
        if (!dims || !label) {
            return v5_damaged("an array without its dimensions or name");
        }
        name = ascii(*label);
        auto shape = numbers(*dims);
        if (!shape || shape->size() < 2) {
            return v5_damaged(std::format("{} has no dimensions", name));
        }
        v.m_dims.clear();
        for (const double d : *shape) {
            if (d < 0) {
                return v5_damaged(std::format("{} has a negative dimension", name));
            }
            v.m_dims.push_back(static_cast<std::uint64_t>(d));
        }
        const std::uint64_t n = v.numel();
        if (mxClass == 16) {
            v.m_class = MATLABClass::Unsupported;
            v.m_className = "function_handle";
            v.m_dims = {1, 1};
            return v;
        }
        static constexpr std::array<std::string_view, 16> kNames{"", "cell", "struct", "object", "char", "sparse", "double", "single", "int8", "uint8", "int16", "uint16", "int32", "uint32", "int64", "uint64"};
        if (mxClass == 0 || mxClass >= kNames.size()) {
            return v5_damaged(std::format("{} is of the unknown class {}", name, mxClass));
        }
        v.m_className = std::string(kNames[mxClass]);
        v.m_class = class_of(v.m_className);
        if (mxClass == 1) {
            if (n > kMaxElements) {
                return v5_damaged(std::format("{} is a cell array of {} elements", name, n));
            }
            for (std::uint64_t i = 0; i < n; ++i) {
                auto cell = element(bytes, at);
                if (!cell || cell->type != 14) {
                    return v5_damaged(std::format("cell {} of {} is not an array", i, name));
                }
                std::string unused;
                auto value = matrix(cell->data, unused, depth + 1);
                if (!value) {
                    return std::unexpected(value.error());
                }
                v.m_cells.push_back(*std::move(value));
            }
            return v;
        }
        if (mxClass == 2 || mxClass == 3) {
            std::string objectClass;
            if (mxClass == 3) {
                auto cls = element(bytes, at);
                if (!cls) {
                    return std::unexpected(cls.error());
                }
                objectClass = ascii(*cls);
            }
            auto names = fieldNames(bytes, at);
            if (!names) {
                return std::unexpected(names.error());
            }
            if (n > kMaxElements || (!names->empty() && n > kMaxElements / names->size())) {
                return v5_damaged(std::format("{} is a struct array of {} elements", name, n));
            }
            v.m_fieldNames = *names;
            v.m_fields.assign(names->size(), {});
            for (std::uint64_t i = 0; i < n; ++i) {
                for (std::size_t f = 0; f < names->size(); ++f) {
                    auto field = element(bytes, at);
                    if (!field || field->type != 14) {
                        return v5_damaged(std::format("field {} of {} is not an array", (*names)[f], name));
                    }
                    std::string unused;
                    auto value = matrix(field->data, unused, depth + 1);
                    if (!value) {
                        return std::unexpected(value.error());
                    }
                    v.m_fields[f].push_back(*std::move(value));
                }
            }
            if (mxClass == 3) {
                // an object of a class of MATLAB's old class system: read as its class name only
                v = MATLABValue();
                v.m_class = MATLABClass::Unsupported;
                v.m_className = objectClass;
                v.m_dims = {1, 1};
            }
            return v;
        }
        if (mxClass == 5) {
            auto ir = element(bytes, at);
            auto jc = ir ? element(bytes, at) : ir;
            auto pr = jc ? element(bytes, at) : jc;
            if (!pr || v.m_dims.size() != 2) {
                return v5_damaged(std::format("{} is a damaged sparse matrix", name));
            }
            const std::uint64_t rows = v.m_dims[0];
            const std::uint64_t cols = v.m_dims[1];
            if (cols > 0 && rows > kMaxElements / cols) {
                return std::unexpected(Error(ErrorCode::Unsupported, std::format("MATLAB: {} is a sparse matrix of {} x {}, larger than MNE-CPP holds dense", name, rows, cols)));
            }
            auto rowIndex = numbers(*ir);
            auto pointers = numbers(*jc);
            auto values = numbers(*pr);
            if (!rowIndex || !pointers || !values || pointers->size() < cols + 1) {
                return v5_damaged(std::format("{} is a damaged sparse matrix", name));
            }
            v.m_className = logical ? "logical" : "double";
            v.m_class = class_of(v.m_className);
            v.m_sparse = true;
            v.m_real.assign(rows * cols, 0.0);
            for (std::uint64_t c = 0; c < cols; ++c) {
                for (std::uint64_t k = whole_of((*pointers)[c], 0); k < whole_of((*pointers)[c + 1], 0) && k < values->size() && k < rowIndex->size(); ++k) {
                    const std::uint64_t r = whole_of((*rowIndex)[k], rows);
                    if (r < rows) {
                        v.m_real[c * rows + r] = (*values)[k];
                    }
                }
            }
            return v;
        }
        // numeric, logical and char arrays: the real part, then the imaginary part
        auto real = element(bytes, at);
        if (!real) {
            return std::unexpected(real.error());
        }
        auto values = mxClass == 4 ? characters(*real) : numbers(*real);
        if (!values) {
            return std::unexpected(values.error());
        }
        if (values->size() != n) {
            return v5_damaged(std::format("{} holds {} values for {} elements", name, values->size(), n));
        }
        v.m_real = *std::move(values);
        if (logical) {
            v.m_className = "logical";
            v.m_class = MATLABClass::Logical;
        }
        if (complex) {
            auto imaginary = element(bytes, at);
            auto parts = imaginary ? numbers(*imaginary) : Expected<std::vector<double>>(std::unexpected(imaginary.error()));
            if (!parts || parts->size() != n) {
                return v5_damaged(std::format("{} lacks its imaginary part", name));
            }
            v.m_imag = *std::move(parts);
        }
        return v;
    }
};
} // namespace mne

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MATLABClass MATLABValue::matlabClass() const
{
    return m_class;
}

const std::string& MATLABValue::className() const
{
    return m_className;
}

const std::vector<std::uint64_t>& MATLABValue::dims() const
{
    return m_dims;
}

std::uint64_t MATLABValue::numel() const
{
    // Saturated: a product of damaged dimensions that wraps around would pass for a small array
    return std::accumulate(m_dims.begin(), m_dims.end(), std::uint64_t{1}, [](std::uint64_t a, std::uint64_t b) {
        return b != 0 && a > std::numeric_limits<std::uint64_t>::max() / b ? std::numeric_limits<std::uint64_t>::max() : a * b;
    });
}

bool MATLABValue::isEmpty() const
{
    return numel() == 0;
}

bool MATLABValue::isNumeric() const
{
    return m_class <= MATLABClass::Logical;
}

bool MATLABValue::isComplex() const
{
    return !m_imag.empty();
}

bool MATLABValue::isSparse() const
{
    return m_sparse;
}

const std::vector<double>& MATLABValue::numbers() const
{
    return m_real;
}

const std::vector<double>& MATLABValue::imaginary() const
{
    return m_imag;
}

double MATLABValue::scalar(double fallback) const
{
    return isNumeric() && !m_real.empty() ? m_real.front() : fallback;
}

Expected<MatrixView<const double>> MATLABValue::matrixView() const&
{
    if (!isNumeric() || m_dims.size() != 2 || m_real.size() != numel() || !std::in_range<std::size_t>(m_dims[0]) || !std::in_range<std::size_t>(m_dims[1])) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("MATLAB: a {} of {} dimensions is not a matrix", m_className, m_dims.size())));
    }
    return MatrixView<const double>(m_real.data(), static_cast<std::size_t>(m_dims[0]), static_cast<std::size_t>(m_dims[1]));
}

Expected<Matrix<double>> MATLABValue::toMatrix() const
{
    const auto view = matrixView();
    if (!view) {
        return std::unexpected(view.error());
    }
    Matrix<double> result(view->extent(0), view->extent(1));
    std::ranges::copy(m_real, result.data_handle());
    return result;
}

std::string MATLABValue::text() const
{
    std::string out;
    for (const std::string& row : textRows()) {
        out += row;
    }
    return out;
}

std::vector<std::string> MATLABValue::textRows() const
{
    std::vector<std::string> rows;
    if (m_class != MATLABClass::Char || m_dims.size() != 2 || m_real.size() != numel()) {
        return rows;
    }
    const auto r = static_cast<std::size_t>(m_dims[0]);
    const auto c = static_cast<std::size_t>(m_dims[1]);
    for (std::size_t i = 0; i < r; ++i) {
        rows.push_back(utf8_of(m_real, i, r, c));
    }
    return rows;
}

const std::vector<std::string>& MATLABValue::fieldNames() const
{
    return m_fieldNames;
}

const MATLABValue* MATLABValue::field(std::string_view name, std::size_t index) const
{
    for (std::size_t f = 0; f < m_fieldNames.size(); ++f) {
        if (m_fieldNames[f] == name) {
            return index < m_fields[f].size() ? &m_fields[f][index] : nullptr;
        }
    }
    return nullptr;
}

const std::vector<MATLABValue>& MATLABValue::cells() const
{
    return m_cells;
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

bool mne::is_mat_v73(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::array<char, 128> header{};
    if (!in.read(header.data(), header.size())) {
        return false;
    }
    return std::string_view(header.data(), header.size()).starts_with("MATLAB 7.3 MAT-file");
}

//=============================================================================================================

Expected<std::vector<std::pair<std::string, MATLABValue>>> mne::read_mat_v73(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::unexpected(Error(ErrorCode::Io, std::format("cannot open {}", utf8_from_path(path))));
    }
    std::array<char, 128> header{};
    in.read(header.data(), header.size());
    const std::string_view text(header.data(), static_cast<std::size_t>(in.gcount()));
    if (text.starts_with("MATLAB 5.0 MAT-file") || (text.starts_with("MATLAB") && !text.starts_with("MATLAB 7.3"))) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("{} is a MAT-file before v7.3, which is not HDF5", utf8_from_path(path.filename()))));
    }
    auto file = HDF5File::open(path);
    if (!file) {
        return std::unexpected(Error(ErrorCode::Format, std::format("{} is not a MATLAB v7.3 MAT-file: {}", utf8_from_path(path.filename()), file.error().what())));
    }
    MATLABReader reader{*std::move(file), {}};
    const HDF5Group root = reader.file.root();
    if (root.contains("#refs#")) {
        if (auto refs = root.group("#refs#")) {
            reader.index(*refs, "/#refs#");
        }
    }
    reader.index(root, "");
    auto names = root.linkNames();
    if (!names) {
        return std::unexpected(names.error());
    }
    std::vector<std::pair<std::string, MATLABValue>> variables;
    for (const std::string& name : *names) {
        if (name.starts_with("#")) {
            continue;
        }
        auto value = reader.object("/" + name, 0);
        if (!value) {
            return std::unexpected(value.error());
        }
        variables.emplace_back(name, *std::move(value));
    }
    return variables;
}

//=============================================================================================================

Expected<std::vector<std::pair<std::string, MATLABValue>>> mne::read_mat_v5(const std::filesystem::path& path)
{
    auto file = read_file_bytes(path);
    if (!file) {
        return std::unexpected(file.error());
    }
    const std::span<const std::byte> bytes(*file);
    const std::string_view text(reinterpret_cast<const char*>(bytes.data()), std::min<std::size_t>(bytes.size(), 116));
    if (bytes.size() < 128 || !text.starts_with("MATLAB 5.0 MAT-file")) {
        if (text.starts_with("MATLAB 7.3 MAT-file")) {
            return std::unexpected(Error(ErrorCode::Unsupported, std::format("{} is a MATLAB v7.3 MAT-file (HDF5); read it with read_mat_v73", utf8_from_path(path.filename()))));
        }
        return std::unexpected(Error(ErrorCode::Format, std::format("{} is not a MAT-file of level 5 (MATLAB v5 to v7; MAT v4 is not read)", utf8_from_path(path.filename()))));
    }
    MATLABv5Reader reader;
    const auto order = std::to_integer<char>(bytes[126]);
    if (order != 'I' && order != 'M') {
        return MATLABv5Reader::v5_damaged("the header has no endian indicator");
    }
    // "IM" read in the order of the writer: the file is in the other byte order if it reads "MI"
    reader.swap = (order == 'M') == (std::endian::native == std::endian::little);
    std::vector<std::pair<std::string, MATLABValue>> variables;
    std::size_t at = 128;
    while (at + 8 <= bytes.size()) {
        auto e = reader.element(bytes, at);
        if (!e) {
            return std::unexpected(e.error());
        }
        std::vector<std::byte> inflated;
        MATLABv5Reader::Element matrix = *e;
        if (e->type == 15) {
            // computed in 64 bits, so 32-bit targets (WebAssembly) neither shift nor multiply past size_t
            const std::uint64_t limit = std::min<std::uint64_t>(std::uint64_t{1} << 32, std::numeric_limits<std::size_t>::max());
            const auto bound = static_cast<std::size_t>(std::min<std::uint64_t>(limit, (static_cast<std::uint64_t>(e->data.size()) * 1032) + 1024));
            auto out = deflate_decompress(e->data, 0, bound);
            if (!out) {
                return MATLABv5Reader::v5_damaged(std::format("a compressed variable cannot be inflated: {}", out.error().what()));
            }
            inflated = *std::move(out);
            std::size_t inner = 0;
            auto unpacked = reader.element(inflated, inner);
            if (!unpacked) {
                return std::unexpected(unpacked.error());
            }
            matrix = *unpacked;
        }
        if (matrix.type != 14) {
            continue; // not a variable
        }
        std::string name;
        auto value = reader.matrix(matrix.data, name, 0);
        if (!value) {
            return std::unexpected(value.error());
        }
        if (!name.empty()) { // the subsystem data has no name
            variables.emplace_back(std::move(name), *std::move(value));
        }
    }
    return variables;
}

//=============================================================================================================

Expected<std::vector<std::pair<std::string, MATLABValue>>> mne::read_mat(const std::filesystem::path& path)
{
    // level 5 files name MATLAB 5.0 in their header; v7.3 files are HDF5 (with or without MATLAB's header)
    std::ifstream in(path, std::ios::binary);
    std::array<char, 128> header{};
    in.read(header.data(), header.size());
    const std::string_view text(header.data(), static_cast<std::size_t>(in.gcount()));
    if (text.starts_with("MATLAB") && !text.starts_with("MATLAB 7.3")) {
        return read_mat_v5(path);
    }
    return read_mat_v73(path);
}
