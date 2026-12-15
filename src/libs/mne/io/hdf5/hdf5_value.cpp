//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_value.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of HDF5Value and of the decoding of stored elements (HDF5 File Format Specification 3.0,
 *           IV.A.2.d: the encoding of each datatype class).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_value.h"
#include "hdf5_format_p.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <limits>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::hdf5_detail;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

std::unexpected<Error> damaged(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("HDF5: damaged {}", what)));
}

std::unexpected<Error> wrong_kind(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("HDF5: the value is not {}", what)));
}

/** The bytes of one element as an unsigned number, in the byte order of @p type. */
std::uint64_t raw_bits(const std::byte* data, std::size_t size, HDF5ByteOrder order)
{
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < size && i < 8; ++i) {
        const std::size_t shift = 8 * (order == HDF5ByteOrder::BigEndian ? size - 1 - i : i);
        value |= std::uint64_t{std::to_integer<std::uint8_t>(data[i])} << shift;
    }
    return value;
}

std::uint64_t mask_of(unsigned bits)
{
    return bits >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << bits) - 1;
}

/** A power of two for ldexp(), clamped where the result is 0 or infinite anyway (a damaged bias). */
int scale(std::int64_t exponent)
{
    return static_cast<int>(std::clamp<std::int64_t>(exponent, -4096, 4096));
}

/** An IEEE-like floating-point number of any layout, exactly as a double (HDF5 File Format Specification IV.A.2.d). */
double decode_float(std::uint64_t raw, const HDF5Datatype& type)
{
    const std::vector<std::uint32_t>& f = type.floatLayout();
    const unsigned signLocation = static_cast<unsigned>(type.size() * 8 - 1);
    if (f == std::vector<std::uint32_t>{0, 64, 52, 11, 0, 52, 1023}) {
        return std::bit_cast<double>(raw);
    }
    if (f == std::vector<std::uint32_t>{0, 32, 23, 8, 0, 23, 127} && type.size() == 4) {
        return static_cast<double>(std::bit_cast<float>(static_cast<std::uint32_t>(raw)));
    }
    const unsigned expLocation = f[2];
    const unsigned expSize = f[3];
    const unsigned mantLocation = f[4];
    const unsigned mantSize = f[5];
    const std::int64_t bias = f[6];
    const bool negative = ((raw >> signLocation) & 1u) != 0;
    const std::uint64_t exponent = (raw >> expLocation) & mask_of(expSize);
    const std::uint64_t mantissa = (raw >> mantLocation) & mask_of(mantSize);
    double value = 0.0;
    if (exponent == mask_of(expSize)) {
        if (mantissa == 0) {
            value = std::numeric_limits<double>::infinity();
        } else {
            // Keep the payload as a float-to-double conversion does
            const std::uint64_t payload = mantSize <= 52 ? mantissa << (52 - mantSize) : mantissa >> (mantSize - 52);
            return std::bit_cast<double>((negative ? std::uint64_t{1} << 63 : 0) | (std::uint64_t{0x7FF} << 52) | (payload != 0 ? payload : 1));
        }
    } else if (exponent == 0) {
        value = std::ldexp(static_cast<double>(mantissa), scale(1 - bias - static_cast<std::int64_t>(mantSize)));
    } else {
        value = std::ldexp(static_cast<double>(mantissa | (std::uint64_t{1} << mantSize)), scale(static_cast<std::int64_t>(exponent) - bias - static_cast<std::int64_t>(mantSize)));
    }
    return negative ? -value : value;
}

/** A string element without its padding. */
std::string unpadded(const std::byte* data, std::size_t size, HDF5StringPadding padding)
{
    std::string s(reinterpret_cast<const char*>(data), size);
    if (padding == HDF5StringPadding::NullTerminated) {
        const std::size_t nul = s.find('\0');
        if (nul != std::string::npos) {
            s.resize(nul);
        }
    } else {
        const char pad = padding == HDF5StringPadding::SpacePadded ? ' ' : '\0';
        while (!s.empty() && s.back() == pad) {
            s.pop_back();
        }
    }
    return s;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5ValueCodec
//=============================================================================================================

Expected<HDF5Value> HDF5ValueCodec::decode(std::span<const std::byte> raw, const HDF5Datatype& type, std::vector<std::uint64_t> shape, bool isNull, HDF5FileData* file, int depth)
{
    if (depth > kMaxNesting) {
        return damaged("value (nested too deeply)");
    }
    HDF5Value v;
    v.m_type = type;
    v.m_null = isNull;
    const auto counted = checked_product(shape);
    const std::uint64_t count = isNull ? 0 : counted.value_or(~std::uint64_t{0});
    const std::size_t size = type.size();
    if (!counted || (count > 0 && (size == 0 || count > raw.size() / size))) {
        return damaged(std::format("value ({} elements of {} bytes in {} bytes)", count, size, raw.size()));
    }
    v.m_shape = std::move(shape);
    const auto element = [&raw, size](std::uint64_t i) {
        return raw.data() + static_cast<std::size_t>(i) * size;
    };

    switch (type.typeClass()) {
        case HDF5TypeClass::FixedPoint:
        case HDF5TypeClass::Bitfield: {
            const std::vector<std::uint32_t>& f = type.floatLayout();
            const unsigned offset = f.size() >= 2 ? f[0] : 0;
            const unsigned precision = f.size() >= 2 ? f[1] : static_cast<unsigned>(8 * size);
            const bool isSigned = type.typeClass() == HDF5TypeClass::FixedPoint && type.isSigned();
            v.m_kind = isSigned ? HDF5ValueKind::Integer : HDF5ValueKind::Unsigned;
            for (std::uint64_t i = 0; i < count; ++i) {
                std::uint64_t bits = (raw_bits(element(i), size, type.byteOrder()) >> offset) & mask_of(precision);
                if (isSigned && precision < 64 && ((bits >> (precision - 1)) & 1u) != 0) {
                    bits |= ~mask_of(precision);
                }
                if (isSigned) {
                    v.m_integers.push_back(static_cast<std::int64_t>(bits));
                } else {
                    v.m_unsigned.push_back(bits);
                }
            }
            return v;
        }
        case HDF5TypeClass::FloatingPoint:
            v.m_kind = HDF5ValueKind::Float;
            v.m_floats.reserve(static_cast<std::size_t>(count));
            for (std::uint64_t i = 0; i < count; ++i) {
                v.m_floats.push_back(decode_float(raw_bits(element(i), size, type.byteOrder()), type));
            }
            return v;
        case HDF5TypeClass::String:
            v.m_kind = HDF5ValueKind::String;
            for (std::uint64_t i = 0; i < count; ++i) {
                v.m_strings.push_back(unpadded(element(i), size, type.padding()));
            }
            return v;
        case HDF5TypeClass::Opaque:
            v.m_kind = HDF5ValueKind::Opaque;
            for (std::uint64_t i = 0; i < count; ++i) {
                v.m_strings.emplace_back(reinterpret_cast<const char*>(element(i)), size);
            }
            return v;
        case HDF5TypeClass::Enum: {
            auto values = decode(raw, type.baseType(), v.m_shape, isNull, file, depth + 1);
            if (!values) {
                return std::unexpected(values.error());
            }
            v.m_kind = type.isBoolean() ? HDF5ValueKind::Bool : HDF5ValueKind::Enum;
            v.m_integers = values->m_integers;
            for (const std::uint64_t u : values->m_unsigned) {
                v.m_integers.push_back(static_cast<std::int64_t>(u));
            }
            return v;
        }
        case HDF5TypeClass::Compound: {
            if (type.isComplex()) {
                v.m_kind = HDF5ValueKind::Complex;
                const HDF5Datatype& part = type.memberType(0);
                const std::size_t partSize = part.size();
                for (std::uint64_t i = 0; i < count; ++i) {
                    v.m_floats.push_back(decode_float(raw_bits(element(i), partSize, part.byteOrder()), part));
                    v.m_floats.push_back(decode_float(raw_bits(element(i) + partSize, partSize, part.byteOrder()), part));
                }
                return v;
            }
            v.m_kind = HDF5ValueKind::Compound;
            for (std::size_t m = 0; m < type.memberCount(); ++m) {
                const HDF5Datatype& memberType = type.memberType(m);
                const std::uint64_t offset = type.memberOffset(m);
                const std::size_t memberSize = memberType.size();
                if (offset > size || memberSize > size - offset) {
                    return damaged("compound member");
                }
                std::vector<std::byte> column(static_cast<std::size_t>(count) * memberSize);
                for (std::uint64_t i = 0; i < count; ++i) {
                    std::copy_n(element(i) + offset, memberSize, column.begin() + static_cast<std::ptrdiff_t>(i * memberSize));
                }
                auto field = decode(column, memberType, v.m_shape, isNull, file, depth + 1);
                if (!field) {
                    return std::unexpected(field.error());
                }
                v.m_children.push_back(*std::move(field));
            }
            return v;
        }
        case HDF5TypeClass::Array: {
            std::vector<std::uint64_t> expanded = v.m_shape;
            expanded.insert(expanded.end(), type.arrayDims().begin(), type.arrayDims().end());
            return decode(raw.first(static_cast<std::size_t>(count * size)), type.baseType(), std::move(expanded), isNull, file, depth + 1);
        }
        case HDF5TypeClass::Reference: {
            v.m_kind = HDF5ValueKind::Reference;
            for (std::uint64_t i = 0; i < count; ++i) {
                std::uint64_t address = raw_bits(element(i), std::min<std::size_t>(size, 8), HDF5ByteOrder::LittleEndian);
                if (size < 8 && address == mask_of(static_cast<unsigned>(8 * size))) {
                    address = kUndefinedAddress;
                }
                v.m_unsigned.push_back(address);
            }
            return v;
        }
        case HDF5TypeClass::VariableLength: {
            if (file == nullptr) {
                return damaged("variable-length value without its file");
            }
            const bool isString = type.isVariableString();
            v.m_kind = isString ? HDF5ValueKind::String : HDF5ValueKind::Sequence;
            const HDF5Datatype& base = type.baseType();
            for (std::uint64_t i = 0; i < count; ++i) {
                Cursor c(std::span<const std::byte>(element(i), size), file->offsetSize, file->lengthSize);
                const std::uint32_t length = c.u32();
                const std::uint64_t collection = c.offset();
                const std::uint32_t index = c.u32();
                if (!c.ok()) {
                    return damaged("variable-length element");
                }
                std::vector<std::byte> bytes;
                if (length > 0 && collection != kUndefinedAddress && collection != 0) {
                    auto object = file->globalHeapObject(collection, index);
                    if (!object) {
                        return std::unexpected(object.error());
                    }
                    bytes = *std::move(object);
                }
                if (isString) {
                    if (length > bytes.size()) {
                        return damaged("variable-length string (beyond its heap object)");
                    }
                    v.m_strings.push_back(unpadded(bytes.data(), length, type.padding()));
                    continue;
                }
                if (base.size() == 0 || length > bytes.size() / base.size()) {
                    if (length == 0) {
                        bytes.clear();
                    } else {
                        return damaged("variable-length sequence (beyond its heap object)");
                    }
                }
                auto sequence = decode(std::span<const std::byte>(bytes).first(static_cast<std::size_t>(length) * base.size()), base, {length}, false, file, depth + 1);
                if (!sequence) {
                    return std::unexpected(sequence.error());
                }
                v.m_children.push_back(*std::move(sequence));
            }
            return v;
        }
        case HDF5TypeClass::Time:
            break;
    }
    return std::unexpected(Error(ErrorCode::Unsupported, std::format("HDF5: values of {} are not supported", type.description())));
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5Value
//=============================================================================================================

HDF5Value HDF5Value::fromFloats(std::vector<double> values, std::vector<std::uint64_t> shape, HDF5Datatype type)
{
    HDF5Value v;
    v.m_kind = HDF5ValueKind::Float;
    v.m_type = std::move(type);
    v.m_shape = std::move(shape);
    v.m_floats = std::move(values);
    return v;
}

//=============================================================================================================

HDF5Value HDF5Value::fromIntegers(std::vector<std::int64_t> values, std::vector<std::uint64_t> shape, HDF5Datatype type)
{
    HDF5Value v;
    v.m_kind = type.typeClass() == HDF5TypeClass::Enum ? (type.isBoolean() ? HDF5ValueKind::Bool : HDF5ValueKind::Enum) : HDF5ValueKind::Integer;
    v.m_type = std::move(type);
    v.m_shape = std::move(shape);
    v.m_integers = std::move(values);
    return v;
}

//=============================================================================================================

HDF5Value HDF5Value::fromUnsigned(std::vector<std::uint64_t> values, std::vector<std::uint64_t> shape, HDF5Datatype type)
{
    HDF5Value v;
    v.m_kind = HDF5ValueKind::Unsigned;
    v.m_type = std::move(type);
    v.m_shape = std::move(shape);
    v.m_unsigned = std::move(values);
    return v;
}

//=============================================================================================================

HDF5Value HDF5Value::fromComplex(std::vector<std::complex<double>> values, std::vector<std::uint64_t> shape, std::size_t componentSize)
{
    HDF5Value v;
    v.m_kind = HDF5ValueKind::Complex;
    v.m_type = HDF5Datatype::complex(componentSize);
    v.m_shape = std::move(shape);
    for (const std::complex<double>& z : values) {
        v.m_floats.push_back(z.real());
        v.m_floats.push_back(z.imag());
    }
    return v;
}

//=============================================================================================================

HDF5Value HDF5Value::fromBools(const std::vector<bool>& values, std::vector<std::uint64_t> shape)
{
    HDF5Value v;
    v.m_kind = HDF5ValueKind::Bool;
    v.m_type = HDF5Datatype::boolean();
    v.m_shape = std::move(shape);
    for (const bool b : values) {
        v.m_integers.push_back(b ? 1 : 0);
    }
    return v;
}

//=============================================================================================================

HDF5Value HDF5Value::fromStrings(std::vector<std::string> values, std::vector<std::uint64_t> shape, HDF5Datatype type)
{
    HDF5Value v;
    v.m_kind = type.typeClass() == HDF5TypeClass::Opaque ? HDF5ValueKind::Opaque : HDF5ValueKind::String;
    v.m_type = std::move(type);
    v.m_shape = std::move(shape);
    v.m_strings = std::move(values);
    return v;
}

//=============================================================================================================

HDF5Value HDF5Value::fromString(std::string value, HDF5Datatype type)
{
    return fromStrings({std::move(value)}, {}, std::move(type));
}

//=============================================================================================================

HDF5Value HDF5Value::fromMatrix(const Eigen::MatrixXd& matrix)
{
    std::vector<double> values;
    values.reserve(static_cast<std::size_t>(matrix.size()));
    for (Eigen::Index r = 0; r < matrix.rows(); ++r) {
        for (Eigen::Index c = 0; c < matrix.cols(); ++c) {
            values.push_back(matrix(r, c));
        }
    }
    return fromFloats(std::move(values), {static_cast<std::uint64_t>(matrix.rows()), static_cast<std::uint64_t>(matrix.cols())});
}

//=============================================================================================================

HDF5Value HDF5Value::fromVector(const Eigen::VectorXd& vector)
{
    return fromFloats(std::vector<double>(vector.data(), vector.data() + vector.size()), {static_cast<std::uint64_t>(vector.size())});
}

//=============================================================================================================

HDF5Value HDF5Value::null(HDF5Datatype type)
{
    HDF5Value v;
    switch (type.typeClass()) {
        case HDF5TypeClass::FixedPoint:
            v.m_kind = type.isSigned() ? HDF5ValueKind::Integer : HDF5ValueKind::Unsigned;
            break;
        case HDF5TypeClass::Enum:
            v.m_kind = type.isBoolean() ? HDF5ValueKind::Bool : HDF5ValueKind::Enum;
            break;
        case HDF5TypeClass::Compound:
            v.m_kind = type.isComplex() ? HDF5ValueKind::Complex : HDF5ValueKind::Compound;
            break;
        case HDF5TypeClass::String:
            v.m_kind = HDF5ValueKind::String;
            break;
        case HDF5TypeClass::VariableLength:
            v.m_kind = type.isVariableString() ? HDF5ValueKind::String : HDF5ValueKind::Sequence;
            break;
        default:
            v.m_kind = HDF5ValueKind::Float;
            break;
    }
    v.m_type = std::move(type);
    v.m_null = true;
    return v;
}

//=============================================================================================================

HDF5ValueKind HDF5Value::kind() const
{
    return m_kind;
}

//=============================================================================================================

const HDF5Datatype& HDF5Value::datatype() const
{
    return m_type;
}

//=============================================================================================================

const std::vector<std::uint64_t>& HDF5Value::shape() const
{
    return m_shape;
}

//=============================================================================================================

std::uint64_t HDF5Value::size() const
{
    return m_null ? 0 : checked_product(m_shape, ~std::uint64_t{0}).value_or(0);
}

//=============================================================================================================

bool HDF5Value::isNull() const
{
    return m_null;
}

//=============================================================================================================

bool HDF5Value::isScalar() const
{
    return !m_null && m_shape.empty();
}

//=============================================================================================================

const std::vector<std::int64_t>& HDF5Value::integers() const
{
    return m_integers;
}

//=============================================================================================================

const std::vector<std::uint64_t>& HDF5Value::unsignedIntegers() const
{
    return m_unsigned;
}

//=============================================================================================================

const std::vector<double>& HDF5Value::floats() const
{
    return m_floats;
}

//=============================================================================================================

std::vector<std::complex<double>> HDF5Value::complexes() const
{
    std::vector<std::complex<double>> out;
    if (m_kind != HDF5ValueKind::Complex) {
        return out;
    }
    for (std::size_t i = 0; i + 1 < m_floats.size(); i += 2) {
        out.emplace_back(m_floats[i], m_floats[i + 1]);
    }
    return out;
}

//=============================================================================================================

const std::vector<std::string>& HDF5Value::strings() const
{
    return m_strings;
}

//=============================================================================================================

const std::vector<HDF5Value>& HDF5Value::fields() const
{
    static const std::vector<HDF5Value> kNone;
    return m_kind == HDF5ValueKind::Compound ? m_children : kNone;
}

//=============================================================================================================

const HDF5Value* HDF5Value::field(std::string_view name) const
{
    if (m_kind != HDF5ValueKind::Compound) {
        return nullptr;
    }
    const std::optional<std::size_t> index = m_type.memberIndex(name);
    return index && *index < m_children.size() ? &m_children[*index] : nullptr;
}

//=============================================================================================================

const std::vector<HDF5Value>& HDF5Value::elements() const
{
    static const std::vector<HDF5Value> kNone;
    return m_kind == HDF5ValueKind::Sequence ? m_children : kNone;
}

//=============================================================================================================

Expected<std::vector<double>> HDF5Value::toDoubles() const
{
    switch (m_kind) {
        case HDF5ValueKind::Float:
            return m_floats;
        case HDF5ValueKind::Integer:
        case HDF5ValueKind::Bool:
        case HDF5ValueKind::Enum:
            return std::vector<double>(m_integers.begin(), m_integers.end());
        case HDF5ValueKind::Unsigned:
            return std::vector<double>(m_unsigned.begin(), m_unsigned.end());
        default:
            return wrong_kind(std::format("real numbers ({})", m_type.description()));
    }
}

//=============================================================================================================

Expected<Eigen::MatrixXd> HDF5Value::toMatrix() const
{
    if (m_shape.size() > 2) {
        return wrong_kind(std::format("one- or two-dimensional ({} dimensions)", m_shape.size()));
    }
    auto values = toDoubles();
    if (!values) {
        return std::unexpected(values.error());
    }
    const auto rows = static_cast<Eigen::Index>(m_shape.empty() ? (m_null ? 0 : 1) : m_shape[0]);
    const auto cols = static_cast<Eigen::Index>(m_shape.size() == 2 ? m_shape[1] : (rows > 0 || !m_shape.empty() ? 1 : 0));
    if (static_cast<std::size_t>(rows * cols) != values->size()) {
        return wrong_kind("consistent in shape and elements");
    }
    Eigen::MatrixXd matrix(rows, cols);
    for (Eigen::Index r = 0; r < rows; ++r) {
        for (Eigen::Index c = 0; c < cols; ++c) {
            matrix(r, c) = (*values)[static_cast<std::size_t>(r * cols + c)];
        }
    }
    return matrix;
}

//=============================================================================================================

Expected<Eigen::VectorXd> HDF5Value::toVector() const
{
    if (m_shape.size() > 1) {
        return wrong_kind(std::format("one-dimensional ({} dimensions)", m_shape.size()));
    }
    auto values = toDoubles();
    if (!values) {
        return std::unexpected(values.error());
    }
    return Eigen::VectorXd(Eigen::Map<const Eigen::VectorXd>(values->data(), static_cast<Eigen::Index>(values->size())));
}

//=============================================================================================================

Expected<std::string> HDF5Value::toString() const
{
    if (m_kind != HDF5ValueKind::String || m_strings.size() != 1) {
        return wrong_kind(std::format("one string ({})", m_type.description()));
    }
    return m_strings.front();
}

//=============================================================================================================

Expected<std::int64_t> HDF5Value::toInteger() const
{
    if ((m_kind == HDF5ValueKind::Integer || m_kind == HDF5ValueKind::Bool || m_kind == HDF5ValueKind::Enum) && m_integers.size() == 1) {
        return m_integers.front();
    }
    if (m_kind == HDF5ValueKind::Unsigned && m_unsigned.size() == 1 && m_unsigned.front() <= static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
        return static_cast<std::int64_t>(m_unsigned.front());
    }
    return wrong_kind(std::format("one integer ({})", m_type.description()));
}

//=============================================================================================================

bool HDF5Value::operator==(const HDF5Value& other) const
{
    if (m_kind != other.m_kind || !(m_type == other.m_type) || m_shape != other.m_shape || m_null != other.m_null || m_integers != other.m_integers || m_unsigned != other.m_unsigned || m_strings != other.m_strings || m_children != other.m_children || m_floats.size() != other.m_floats.size()) {
        return false;
    }
    for (std::size_t i = 0; i < m_floats.size(); ++i) {
        if (std::bit_cast<std::uint64_t>(m_floats[i]) != std::bit_cast<std::uint64_t>(other.m_floats[i])) {
            return false;
        }
    }
    return true;
}
