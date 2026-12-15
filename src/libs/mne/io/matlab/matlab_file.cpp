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

#include <mne/base/string_utils.h>
#include <mne/io/hdf5/hdf5_file.h>
#include <mne/io/hdf5/hdf5_value.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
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

Expected<Eigen::MatrixXd> MATLABValue::toMatrix() const
{
    if (!isNumeric() || m_dims.size() != 2 || m_real.size() != numel()) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("MATLAB: a {} of {} dimensions is not a matrix", m_className, m_dims.size())));
    }
    return Eigen::Map<const Eigen::MatrixXd>(m_real.data(), static_cast<Eigen::Index>(m_dims[0]), static_cast<Eigen::Index>(m_dims[1]));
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
