//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     h5io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of H5ioValue, read_h5io() and write_h5io(), after h5io 0.2.6 (_h5io.py: _triage_write and
 *           _triage_read).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "h5io.h"
#include "hdf5_file.h"
#include "hdf5_writer.h"

#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <format>
#include <limits>
#include <utility>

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
constexpr std::string_view kSlash = "{FWDSLASH}";

std::unexpected<Error> damaged(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("h5io: {}", what)));
}

std::string replaced(std::string text, std::string_view from, std::string_view to)
{
    for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
        text.replace(at, from.size(), to);
    }
    return text;
}

const HDF5Value& empty_value()
{
    static const HDF5Value kEmpty;
    return kEmpty;
}

/** The TITLE attribute of an h5io node. */
Expected<std::string> title_of(const HDF5Object& object)
{
    auto title = object.readAttribute("TITLE");
    if (!title) {
        return damaged(std::format("{} has no TITLE (not written by h5io)", object.path()));
    }
    if (title->kind() == HDF5ValueKind::String && title->strings().size() == 1) {
        return title->strings().front();
    }
    return damaged(std::format("the TITLE of {} is not a string", object.path()));
}

/** The bytes of a uint8 dataset (h5io's str, datetime, json, ...) as text. */
Expected<std::string> bytes_of(const HDF5Value& value, const std::string& where)
{
    std::string text;
    if (value.kind() == HDF5ValueKind::Unsigned && value.datatype().size() == 1) {
        for (const std::uint64_t b : value.unsignedIntegers()) {
            text.push_back(static_cast<char>(b));
        }
        return text;
    }
    if (value.kind() == HDF5ValueKind::Integer && value.datatype().size() == 1) {
        for (const std::int64_t b : value.integers()) {
            text.push_back(static_cast<char>(b));
        }
        return text;
    }
    return damaged(std::format("{} is not text (bytes)", where));
}

H5ioValue from_json(const JSONValue& json, int depth)
{
    if (depth > kMaxDepth) {
        return H5ioValue::none();
    }
    if (json.is_bool()) {
        return H5ioValue::boolean(json.to_bool());
    }
    if (json.is_integer()) {
        return H5ioValue::integer(json.to_integer());
    }
    if (json.is_double()) {
        return H5ioValue::real(json.to_double());
    }
    if (json.is_string()) {
        return H5ioValue::string(json.to_std_string());
    }
    if (json.is_array()) {
        H5ioValue out = H5ioValue::list();
        for (const JSONValue& element : json.to_array()) {
            out.append(from_json(element, depth + 1));
        }
        return out;
    }
    if (json.is_object()) {
        H5ioValue out = H5ioValue::dict();
        for (const auto& member : json.to_object()) {
            out.insert(member.key(), from_json(member.value(), depth + 1));
        }
        return out;
    }
    return H5ioValue::none();
}

Expected<H5ioValue> read_node(const HDF5Group& parent, std::string_view name, int depth)
{
    if (depth > kMaxDepth) {
        return damaged("objects nested too deeply");
    }
    auto kind = parent.kindOf(name);
    if (!kind) {
        return std::unexpected(kind.error());
    }
    if (*kind == HDF5ObjectKind::Group) {
        auto group = parent.group(name);
        if (!group) {
            return std::unexpected(group.error());
        }
        auto title = title_of(*group);
        if (!title) {
            return std::unexpected(title.error());
        }
        if (*title == "dict") {
            H5ioValue out = H5ioValue::dict();
            auto links = group->linkNames();
            if (!links) {
                return std::unexpected(links.error());
            }
            for (const std::string& link : *links) {
                auto member = read_node(*group, link, depth + 1);
                if (!member) {
                    return std::unexpected(member.error());
                }
                const std::string key = replaced(link, kSlash, "/");
                out.insert(key.size() >= 4 ? key.substr(4) : key, *std::move(member));
            }
            return out;
        }
        if (*title == "list" || *title == "tuple") {
            H5ioValue out = *title == "list" ? H5ioValue::list() : H5ioValue::tuple();
            for (std::size_t i = 0;; ++i) {
                const std::string link = std::format("idx_{}", i);
                if (!group->contains(link)) {
                    break;
                }
                auto element = read_node(*group, link, depth + 1);
                if (!element) {
                    return std::unexpected(element.error());
                }
                out.append(*std::move(element));
            }
            return out;
        }
        if (*title == "csc_matrix" || *title == "csr_matrix" || *title == "csc_array" || *title == "csr_array") {
            auto data = read_node(*group, "data", depth + 1);
            auto indices = read_node(*group, "indices", depth + 1);
            auto indptr = read_node(*group, "indptr", depth + 1);
            if (!data || !indices || !indptr) {
                return std::unexpected(!data ? data.error() : (!indices ? indices.error() : indptr.error()));
            }
            const bool csc = title->starts_with("csc");
            std::int64_t rows = 0;
            std::int64_t cols = 0;
            const std::uint64_t pointers = indptr->array().size();
            const std::int64_t outer = pointers > 0 ? static_cast<std::int64_t>(pointers - 1) : 0;
            if (group->contains("shape")) {
                auto shape = read_node(*group, "shape", depth + 1);
                if (!shape) {
                    return std::unexpected(shape.error());
                }
                if (shape->elements().size() != 2) {
                    return damaged(std::format("{}: the shape of a sparse matrix is not a pair", group->path()));
                }
                rows = shape->elements()[0].toInteger();
                cols = shape->elements()[1].toInteger();
            } else {
                // Old h5io wrote no shape: scipy infers it from the indices
                std::int64_t inner = 0;
                for (const double i : indices->array().toDoubles().value_or(std::vector<double>())) {
                    // NaN and values beyond an int64 are no index (the cast would be undefined)
                    if (!(i >= 0.0 && i < 9.2e18)) {
                        return damaged(std::format("{}: a sparse index is not an index", group->path()));
                    }
                    inner = std::max(inner, static_cast<std::int64_t>(i) + 1);
                }
                rows = csc ? inner : outer;
                cols = csc ? outer : inner;
            }
            return H5ioValue::sparse(*title, rows, cols, data->array(), indices->array(), indptr->array());
        }
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("h5io: {} ({}) is a {}, which h5io reads only with allow_pickle=True or as a multiarray", group->path(), name, *title)));
    }
    if (*kind != HDF5ObjectKind::Dataset) {
        return damaged(std::format("{} is neither a group nor a dataset", name));
    }
    auto dataset = parent.dataset(name);
    if (!dataset) {
        return std::unexpected(dataset.error());
    }
    auto title = title_of(*dataset);
    if (!title) {
        return std::unexpected(title.error());
    }
    auto value = dataset->read();
    if (!value) {
        return std::unexpected(value.error());
    }
    const std::string& t = *title;
    if (t == "ndarray" || t == "ndarray_str" || t == "void") {
        return H5ioValue::array(*std::move(value));
    }
    if (t == "None") {
        return H5ioValue::none();
    }
    if (t == "int" || t == "float") {
        if (value->size() < 1) {
            return damaged(std::format("{} has no value", dataset->path()));
        }
        if (t == "int" && value->kind() == HDF5ValueKind::Bool) {
            return H5ioValue::boolean(value->integers().front() != 0);
        }
        if (t == "int") {
            if (value->kind() == HDF5ValueKind::Unsigned) {
                return H5ioValue::integer(static_cast<std::int64_t>(value->unsignedIntegers().front()));
            }
            if (value->kind() != HDF5ValueKind::Integer) {
                return damaged(std::format("{} is not an integer", dataset->path()));
            }
            return H5ioValue::integer(value->integers().front());
        }
        auto numbers = value->toDoubles();
        if (!numbers) {
            return std::unexpected(numbers.error());
        }
        return H5ioValue::real(numbers->front());
    }
    if (t.starts_with("np_")) {
        return H5ioValue::numpyScalar(*std::move(value), t.substr(3));
    }
    auto text = bytes_of(*value, dataset->path());
    if (!text) {
        return std::unexpected(text.error());
    }
    if (t == "unicode" || t == "ascii" || t == "str") {
        return H5ioValue::string(*std::move(text));
    }
    if (t == "datetime") {
        return H5ioValue::datetime(*std::move(text));
    }
    if (t == "date") {
        return H5ioValue::date(*std::move(text));
    }
    if (t == "timezone") {
        return H5ioValue::timezone(*std::move(text));
    }
    if (t == "json") {
        JSONParseError error;
        const JSONDocument document = JSONDocument::from_json(*text, &error);
        if (error.error != JSONParseError::NoError) {
            return damaged(std::format("{}: invalid JSON", dataset->path()));
        }
        return from_json(document.is_array() ? JSONValue(document.array()) : JSONValue(document.object()), 0);
    }
    if (t == "class") {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("h5io: {} is a Python class, which h5io reads only with allow_pickle=True", dataset->path())));
    }
    return damaged(std::format("{}: unknown h5io type {}", dataset->path(), t));
}

HDF5Value bytes_value(const std::string& text)
{
    std::vector<std::uint64_t> bytes;
    for (const char c : text) {
        bytes.push_back(static_cast<unsigned char>(c));
    }
    return HDF5Value::fromUnsigned(std::move(bytes), {text.size()}, HDF5Datatype::integer(1, false));
}

void titled_dataset(HDF5WriteGroup& group, const std::string& name, const char* title, HDF5Value value, HDF5DatasetOptions options = {})
{
    group.createDataset(name, std::move(value), std::move(options)).setAttribute("TITLE", HDF5Value::fromString(title));
}

Expected<void> write_node(HDF5WriteGroup& group, const std::string& name, const H5ioValue& value, const H5ioWriteOptions& options, int depth)
{
    if (depth > kMaxDepth) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "h5io: objects nested too deeply"));
    }
    // Compressed as h5io: chunked with gzip where the data has at least one element
    const auto compressed = [&options](const HDF5Value& v) {
        HDF5DatasetOptions storage;
        if (options.compression > 0 && !v.shape().empty() && v.size() > 0) {
            storage.deflate_level = std::min(options.compression, 9);
        }
        return storage;
    };
    switch (value.kind()) {
        case H5ioKind::None:
            titled_dataset(group, name, "None", HDF5Value::fromBools({false}, {1}));
            return {};
        case H5ioKind::Bool:
            titled_dataset(group, name, "int", HDF5Value::fromBools({value.toBool()}, {1}));
            return {};
        case H5ioKind::Int:
            titled_dataset(group, name, "int", HDF5Value::fromIntegers({value.toInteger()}, {1}));
            return {};
        case H5ioKind::Float:
            titled_dataset(group, name, "float", HDF5Value::fromFloats({value.toDouble()}, {1}));
            return {};
        case H5ioKind::String: {
            HDF5Value bytes = bytes_value(value.text());
            HDF5DatasetOptions storage = compressed(bytes);
            titled_dataset(group, name, "unicode", std::move(bytes), std::move(storage));
            return {};
        }
        case H5ioKind::Datetime:
            titled_dataset(group, name, "datetime", bytes_value(value.text()));
            return {};
        case H5ioKind::Date:
            titled_dataset(group, name, "date", bytes_value(value.text()));
            return {};
        case H5ioKind::Timezone:
            titled_dataset(group, name, "timezone", bytes_value(value.text()));
            return {};
        case H5ioKind::Array: {
            const HDF5Value& array = value.array();
            if (array.datatype().isVariableString()) {
                titled_dataset(group, name, "ndarray_str", array, compressed(array));
            } else {
                titled_dataset(group, name, "ndarray", array);
            }
            return {};
        }
        case H5ioKind::NumpyScalar:
            titled_dataset(group, name, ("np_" + value.typeName()).c_str(), value.array());
            return {};
        case H5ioKind::Dict:
        case H5ioKind::List:
        case H5ioKind::Tuple:
        case H5ioKind::Sparse:
            break;
    }
    HDF5WriteGroup& child = group.createGroup(name);
    if (value.kind() == H5ioKind::Dict) {
        child.setAttribute("TITLE", HDF5Value::fromString("dict"));
        for (const auto& [key, member] : value.items()) {
            auto written = write_node(child, "key_" + replaced(key, "/", kSlash), member, options, depth + 1);
            if (!written) {
                return written;
            }
        }
        return {};
    }
    if (value.kind() == H5ioKind::Sparse) {
        child.setAttribute("TITLE", HDF5Value::fromString(value.typeName()));
        titled_dataset(child, "data", "ndarray", value.array());
        titled_dataset(child, "indices", "ndarray", value.sparseIndices());
        titled_dataset(child, "indptr", "ndarray", value.sparseIndptr());
        H5ioValue shape = H5ioValue::tuple();
        shape.append(H5ioValue::integer(value.sparseShape().first));
        shape.append(H5ioValue::integer(value.sparseShape().second));
        return write_node(child, "shape", shape, options, depth + 1);
    }
    child.setAttribute("TITLE", HDF5Value::fromString(value.kind() == H5ioKind::List ? "list" : "tuple"));
    for (std::size_t i = 0; i < value.elements().size(); ++i) {
        auto written = write_node(child, std::format("idx_{}", i), value.elements()[i], options, depth + 1);
        if (!written) {
            return written;
        }
    }
    return {};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS H5ioValue
//=============================================================================================================

H5ioValue H5ioValue::none()
{
    return {};
}

//=============================================================================================================

H5ioValue H5ioValue::boolean(bool value)
{
    H5ioValue v;
    v.m_kind = H5ioKind::Bool;
    v.m_bool = value;
    v.m_int = value ? 1 : 0;
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::integer(std::int64_t value)
{
    H5ioValue v;
    v.m_kind = H5ioKind::Int;
    v.m_int = value;
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::real(double value)
{
    H5ioValue v;
    v.m_kind = H5ioKind::Float;
    v.m_float = value;
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::string(std::string value)
{
    H5ioValue v;
    v.m_kind = H5ioKind::String;
    v.m_text = std::move(value);
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::datetime(std::string isoformat)
{
    H5ioValue v = string(std::move(isoformat));
    v.m_kind = H5ioKind::Datetime;
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::date(std::string isoformat)
{
    H5ioValue v = string(std::move(isoformat));
    v.m_kind = H5ioKind::Date;
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::timezone(std::string repr)
{
    H5ioValue v = string(std::move(repr));
    v.m_kind = H5ioKind::Timezone;
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::dict()
{
    H5ioValue v;
    v.m_kind = H5ioKind::Dict;
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::list()
{
    H5ioValue v;
    v.m_kind = H5ioKind::List;
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::tuple()
{
    H5ioValue v;
    v.m_kind = H5ioKind::Tuple;
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::array(HDF5Value value)
{
    H5ioValue v;
    v.m_kind = H5ioKind::Array;
    v.m_arrays.push_back(std::move(value));
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::numpyScalar(HDF5Value value, std::string typeName)
{
    H5ioValue v = array(std::move(value));
    v.m_kind = H5ioKind::NumpyScalar;
    if (!typeName.empty()) {
        v.m_text = std::move(typeName);
        return v;
    }
    const HDF5Datatype& t = v.m_arrays.front().datatype();
    switch (t.typeClass()) {
        case HDF5TypeClass::FixedPoint:
            v.m_text = std::format("{}int{}", t.isSigned() ? "" : "u", 8 * t.size());
            break;
        case HDF5TypeClass::FloatingPoint:
            v.m_text = std::format("float{}", 8 * t.size());
            break;
        case HDF5TypeClass::Enum:
            v.m_text = t.isBoolean() ? "bool" : "int8";
            break;
        case HDF5TypeClass::Compound:
            v.m_text = std::format("complex{}", 8 * t.size());
            break;
        default:
            v.m_text = "void";
            break;
    }
    return v;
}

//=============================================================================================================

H5ioValue H5ioValue::matrix(const Eigen::MatrixXd& matrix)
{
    return array(HDF5Value::fromMatrix(matrix));
}

//=============================================================================================================

H5ioValue H5ioValue::vector(const Eigen::VectorXd& vector)
{
    return array(HDF5Value::fromVector(vector));
}

//=============================================================================================================

H5ioValue H5ioValue::sparse(std::string format, std::int64_t rows, std::int64_t cols, HDF5Value data, HDF5Value indices, HDF5Value indptr)
{
    H5ioValue v;
    v.m_kind = H5ioKind::Sparse;
    v.m_text = std::move(format);
    v.m_rows = rows;
    v.m_cols = cols;
    v.m_arrays = {std::move(data), std::move(indices), std::move(indptr)};
    return v;
}

//=============================================================================================================

H5ioKind H5ioValue::kind() const
{
    return m_kind;
}

//=============================================================================================================

bool H5ioValue::isNone() const
{
    return m_kind == H5ioKind::None;
}

//=============================================================================================================

bool H5ioValue::toBool() const
{
    return m_kind == H5ioKind::Bool ? m_bool : toInteger() != 0;
}

//=============================================================================================================

std::int64_t H5ioValue::toInteger() const
{
    switch (m_kind) {
        case H5ioKind::Bool:
        case H5ioKind::Int:
            return m_int;
        case H5ioKind::Float:
            return static_cast<std::int64_t>(m_float);
        case H5ioKind::Array:
        case H5ioKind::NumpyScalar:
            if (auto i = m_arrays.front().toInteger()) {
                return *i;
            }
            return static_cast<std::int64_t>(toDouble());
        default:
            return 0;
    }
}

//=============================================================================================================

double H5ioValue::toDouble() const
{
    switch (m_kind) {
        case H5ioKind::Bool:
        case H5ioKind::Int:
            return static_cast<double>(m_int);
        case H5ioKind::Float:
            return m_float;
        case H5ioKind::Array:
        case H5ioKind::NumpyScalar: {
            auto values = m_arrays.front().toDoubles();
            return values && values->size() == 1 ? values->front() : 0.0;
        }
        default:
            return 0.0;
    }
}

//=============================================================================================================

const std::string& H5ioValue::text() const
{
    return m_text;
}

//=============================================================================================================

std::size_t H5ioValue::size() const
{
    return m_kind == H5ioKind::Dict ? m_items.size() : m_elements.size();
}

//=============================================================================================================

const std::vector<std::pair<std::string, H5ioValue>>& H5ioValue::items() const
{
    return m_items;
}

//=============================================================================================================

const std::vector<H5ioValue>& H5ioValue::elements() const
{
    return m_elements;
}

//=============================================================================================================

const H5ioValue* H5ioValue::find(std::string_view key) const
{
    for (const auto& [name, value] : m_items) {
        if (name == key) {
            return &value;
        }
    }
    return nullptr;
}

//=============================================================================================================

H5ioValue& H5ioValue::insert(std::string key, H5ioValue value)
{
    for (auto& [name, existing] : m_items) {
        if (name == key) {
            existing = std::move(value);
            return existing;
        }
    }
    m_items.emplace_back(std::move(key), std::move(value));
    return m_items.back().second;
}

//=============================================================================================================

H5ioValue& H5ioValue::append(H5ioValue value)
{
    m_elements.push_back(std::move(value));
    return m_elements.back();
}

//=============================================================================================================

const HDF5Value& H5ioValue::array() const
{
    return m_arrays.empty() ? empty_value() : m_arrays.front();
}

//=============================================================================================================

const std::string& H5ioValue::typeName() const
{
    return m_text;
}

//=============================================================================================================

Expected<Eigen::MatrixXd> H5ioValue::toMatrix() const
{
    if (m_kind != H5ioKind::Array && m_kind != H5ioKind::NumpyScalar) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "h5io: the value is not an array"));
    }
    return m_arrays.front().toMatrix();
}

//=============================================================================================================

Expected<Eigen::VectorXd> H5ioValue::toVector() const
{
    if (m_kind != H5ioKind::Array && m_kind != H5ioKind::NumpyScalar) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "h5io: the value is not an array"));
    }
    return m_arrays.front().toVector();
}

//=============================================================================================================

Expected<Eigen::SparseMatrix<double>> H5ioValue::toSparseMatrix() const
{
    if (m_kind != H5ioKind::Sparse) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "h5io: the value is not a sparse matrix"));
    }
    auto data = m_arrays[0].toDoubles();
    auto indices = m_arrays[1].toDoubles();
    auto indptr = m_arrays[2].toDoubles();
    if (!data || !indices || !indptr) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "h5io: the sparse matrix is not real"));
    }
    const bool csc = m_text.starts_with("csc");
    const std::int64_t outer = csc ? m_cols : m_rows;
    const std::int64_t inner = csc ? m_rows : m_cols;
    // Eigen's sparse matrix indexes in an int
    constexpr std::int64_t kMaxIndex = std::numeric_limits<int>::max();
    if (m_rows < 0 || m_cols < 0 || m_rows > kMaxIndex || m_cols > kMaxIndex) {
        return std::unexpected(Error(ErrorCode::Unsupported, std::format("h5io: a sparse matrix of {} x {} is beyond what Eigen indexes", m_rows, m_cols)));
    }
    if (static_cast<std::int64_t>(indptr->size()) != outer + 1 || data->size() != indices->size()) {
        return damaged("the sparse matrix is inconsistent");
    }
    // NaN and negative values are no position (their cast to an unsigned type would be undefined)
    const auto position = [](double value) {
        return value >= 0.0 && value < 9.2e18 ? static_cast<std::size_t>(value) : std::numeric_limits<std::size_t>::max();
    };
    std::vector<Eigen::Triplet<double>> triplets;
    for (std::int64_t o = 0; o < outer; ++o) {
        const std::size_t begin = position((*indptr)[static_cast<std::size_t>(o)]);
        const std::size_t end = position((*indptr)[static_cast<std::size_t>(o) + 1]);
        if (begin > end || end > data->size()) {
            return damaged("the sparse matrix is inconsistent");
        }
        for (std::size_t k = begin; k < end; ++k) {
            const double index = (*indices)[k];
            if (!(index >= 0.0 && index < static_cast<double>(inner))) {
                return damaged("a sparse index is outside the matrix");
            }
            const auto i = static_cast<std::int64_t>(index);
            if (i >= inner) {
                return damaged("a sparse index is outside the matrix");
            }
            triplets.emplace_back(static_cast<Eigen::Index>(csc ? i : o), static_cast<Eigen::Index>(csc ? o : i), (*data)[k]);
        }
    }
    Eigen::SparseMatrix<double> matrix(static_cast<Eigen::Index>(m_rows), static_cast<Eigen::Index>(m_cols));
    matrix.setFromTriplets(triplets.begin(), triplets.end());
    return matrix;
}

//=============================================================================================================

const HDF5Value& H5ioValue::sparseIndices() const
{
    return m_arrays.size() == 3 ? m_arrays[1] : empty_value();
}

//=============================================================================================================

const HDF5Value& H5ioValue::sparseIndptr() const
{
    return m_arrays.size() == 3 ? m_arrays[2] : empty_value();
}

//=============================================================================================================

std::pair<std::int64_t, std::int64_t> H5ioValue::sparseShape() const
{
    return {m_rows, m_cols};
}

//=============================================================================================================

bool H5ioValue::operator==(const H5ioValue& other) const
{
    if (m_kind != other.m_kind || m_bool != other.m_bool || m_int != other.m_int || std::bit_cast<std::uint64_t>(m_float) != std::bit_cast<std::uint64_t>(other.m_float) || m_text != other.m_text || m_elements != other.m_elements || m_arrays != other.m_arrays || m_rows != other.m_rows || m_cols != other.m_cols || m_items.size() != other.m_items.size()) {
        return false;
    }
    // Dicts compare as Python's: by key, in any order
    return std::all_of(m_items.begin(), m_items.end(), [&other](const auto& item) {
        const H5ioValue* match = other.find(item.first);
        return match != nullptr && *match == item.second;
    });
}

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<H5ioValue> mne::read_h5io(const std::filesystem::path& path, std::string_view title)
{
    auto file = HDF5File::open(path);
    if (!file) {
        return std::unexpected(file.error());
    }
    const HDF5Group root = file->root();
    if (!root.contains(title)) {
        return std::unexpected(Error(ErrorCode::NotFound, std::format("h5io: no \"{}\" data in the file", title)));
    }
    return read_h5io(root, title);
}

//=============================================================================================================

Expected<H5ioValue> mne::read_h5io(const HDF5Group& group, std::string_view name)
{
    return read_node(group, name, 0);
}

//=============================================================================================================

Expected<void> mne::write_h5io(const std::filesystem::path& path, const H5ioValue& value, std::string_view title, H5ioWriteOptions options)
{
    HDF5Writer writer;
    auto added = write_h5io(writer.root(), title, value, options);
    if (!added) {
        return added;
    }
    return writer.write(path);
}

//=============================================================================================================

Expected<void> mne::write_h5io(HDF5WriteGroup& group, std::string_view name, const H5ioValue& value, H5ioWriteOptions options)
{
    return write_node(group, std::string(name), value, options, 0);
}
