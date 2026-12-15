//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_datatype.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of HDF5Datatype and HDF5Dataspace, and their messages (HDF5 File Format Specification 3.0,
 *           IV.A.2.b and IV.A.2.d).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_datatype.h"
#include "hdf5_format_p.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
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

const HDF5Datatype& empty_type()
{
    static const HDF5Datatype kEmpty;
    return kEmpty;
}

const std::string& empty_string()
{
    static const std::string kEmpty;
    return kEmpty;
}

std::unexpected<Error> damaged(std::string_view what)
{
    return std::unexpected(Error(ErrorCode::Format, std::format("HDF5: damaged {}", what)));
}

/** Appends @p value little-endian in @p bytes bytes; bytes beyond its eight are zero. */
void put(std::vector<std::byte>& out, std::uint64_t value, std::size_t bytes)
{
    for (std::size_t i = 0; i < bytes; ++i) {
        out.push_back(i < 8 ? static_cast<std::byte>((value >> (8 * i)) & 0xFFu) : std::byte{0});
    }
}

void pad_to(std::vector<std::byte>& out, std::size_t start, std::size_t multiple)
{
    while ((out.size() - start) % multiple != 0) {
        out.push_back(std::byte{0});
    }
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5Datatype
//=============================================================================================================

HDF5Datatype HDF5Datatype::integer(std::size_t size, bool isSigned, HDF5ByteOrder order)
{
    HDF5Datatype t;
    t.m_class = HDF5TypeClass::FixedPoint;
    t.m_size = size;
    t.m_bits = (order == HDF5ByteOrder::BigEndian ? 0x1u : 0u) | (isSigned ? 0x8u : 0u);
    t.m_float = {0, static_cast<std::uint32_t>(8 * size)};
    return t;
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::floatingPoint(std::size_t size, HDF5ByteOrder order)
{
    HDF5Datatype t;
    t.m_class = HDF5TypeClass::FloatingPoint;
    t.m_size = size;
    // Sign bit position in bits 8-15, implied leading mantissa bit (normalization 2) in bits 4-5
    const std::uint32_t sign = static_cast<std::uint32_t>(8 * size - 1);
    t.m_bits = (order == HDF5ByteOrder::BigEndian ? 0x1u : 0u) | (2u << 4) | (sign << 8);
    switch (size) {
        case 2:
            t.m_float = {0, 16, 10, 5, 0, 10, 15};
            break;
        case 4:
            t.m_float = {0, 32, 23, 8, 0, 23, 127};
            break;
        default:
            t.m_size = 8;
            t.m_bits = (order == HDF5ByteOrder::BigEndian ? 0x1u : 0u) | (2u << 4) | (63u << 8);
            t.m_float = {0, 64, 52, 11, 0, 52, 1023};
            break;
    }
    return t;
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::fixedString(std::size_t size, HDF5StringPadding padding, HDF5CharacterSet charset)
{
    HDF5Datatype t;
    t.m_class = HDF5TypeClass::String;
    t.m_size = size;
    t.m_bits = static_cast<std::uint32_t>(padding) | (static_cast<std::uint32_t>(charset) << 4);
    return t;
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::variableString(HDF5CharacterSet charset)
{
    HDF5Datatype t;
    t.m_class = HDF5TypeClass::VariableLength;
    t.m_size = 16;
    // Type 1 (string), padding NUL-terminated, character set
    t.m_bits = 0x1u | (static_cast<std::uint32_t>(HDF5StringPadding::NullTerminated) << 4) | (static_cast<std::uint32_t>(charset) << 8);
    t.m_base = {integer(1, false)};
    return t;
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::complex(std::size_t componentSize)
{
    const HDF5Datatype part = floatingPoint(componentSize == 4 ? 4 : 8);
    return compound(2 * part.size(), {"r", "i"}, {0, part.size()}, {part, part});
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::boolean()
{
    return enumeration(integer(1, true), {"FALSE", "TRUE"}, {0, 1});
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::enumeration(const HDF5Datatype& base, std::vector<std::string> names, std::vector<std::int64_t> values)
{
    HDF5Datatype t;
    t.m_class = HDF5TypeClass::Enum;
    t.m_size = base.size();
    t.m_names = std::move(names);
    t.m_values = std::move(values);
    t.m_values.resize(t.m_names.size());
    t.m_bits = static_cast<std::uint32_t>(t.m_names.size());
    t.m_base = {base};
    return t;
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::compound(std::size_t size, std::vector<std::string> names, std::vector<std::uint64_t> offsets, std::vector<HDF5Datatype> types)
{
    HDF5Datatype t;
    t.m_class = HDF5TypeClass::Compound;
    t.m_size = size;
    t.m_names = std::move(names);
    t.m_offsets = std::move(offsets);
    t.m_members = std::move(types);
    const std::size_t n = std::min({t.m_names.size(), t.m_offsets.size(), t.m_members.size()});
    t.m_names.resize(n);
    t.m_offsets.resize(n);
    t.m_members.resize(n);
    t.m_bits = static_cast<std::uint32_t>(n);
    return t;
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::sequence(const HDF5Datatype& base)
{
    HDF5Datatype t;
    t.m_class = HDF5TypeClass::VariableLength;
    t.m_size = 16;
    t.m_base = {base};
    return t;
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::array(const HDF5Datatype& base, std::vector<std::uint64_t> dims)
{
    HDF5Datatype t;
    t.m_class = HDF5TypeClass::Array;
    t.m_dims = std::move(dims);
    std::uint64_t count = 1;
    for (const std::uint64_t d : t.m_dims) {
        count *= d;
    }
    t.m_size = static_cast<std::size_t>(count * base.size());
    t.m_base = {base};
    return t;
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::opaque(std::size_t size, std::string tag)
{
    HDF5Datatype t;
    t.m_class = HDF5TypeClass::Opaque;
    t.m_size = size;
    t.m_tag = std::move(tag);
    return t;
}

//=============================================================================================================

HDF5Datatype HDF5Datatype::objectReference()
{
    HDF5Datatype t;
    t.m_class = HDF5TypeClass::Reference;
    t.m_size = 8;
    return t;
}

//=============================================================================================================

HDF5TypeClass HDF5Datatype::typeClass() const
{
    return m_class;
}

//=============================================================================================================

std::size_t HDF5Datatype::size() const
{
    return m_size;
}

//=============================================================================================================

HDF5ByteOrder HDF5Datatype::byteOrder() const
{
    if (m_class == HDF5TypeClass::Enum && !m_base.empty()) {
        return m_base.front().byteOrder();
    }
    return (m_bits & 0x1u) != 0 ? HDF5ByteOrder::BigEndian : HDF5ByteOrder::LittleEndian;
}

//=============================================================================================================

bool HDF5Datatype::isSigned() const
{
    if (m_class == HDF5TypeClass::Enum && !m_base.empty()) {
        return m_base.front().isSigned();
    }
    return m_class == HDF5TypeClass::FixedPoint && (m_bits & 0x8u) != 0;
}

//=============================================================================================================

bool HDF5Datatype::isVariableString() const
{
    return m_class == HDF5TypeClass::VariableLength && (m_bits & 0xFu) == 1;
}

//=============================================================================================================

bool HDF5Datatype::isString() const
{
    return m_class == HDF5TypeClass::String || isVariableString();
}

//=============================================================================================================

HDF5StringPadding HDF5Datatype::padding() const
{
    const std::uint32_t pad = isVariableString() ? (m_bits >> 4) & 0xFu : m_bits & 0xFu;
    return pad <= 2 ? static_cast<HDF5StringPadding>(pad) : HDF5StringPadding::NullTerminated;
}

//=============================================================================================================

HDF5CharacterSet HDF5Datatype::characterSet() const
{
    const std::uint32_t set = isVariableString() ? (m_bits >> 8) & 0xFu : (m_bits >> 4) & 0xFu;
    return set == 1 ? HDF5CharacterSet::Utf8 : HDF5CharacterSet::Ascii;
}

//=============================================================================================================

bool HDF5Datatype::isComplex() const
{
    if (m_class != HDF5TypeClass::Compound || m_members.size() != 2) {
        return false;
    }
    const bool named = (m_names[0] == "r" && m_names[1] == "i") || (m_names[0] == "real" && m_names[1] == "imag");
    return named && m_members[0].typeClass() == HDF5TypeClass::FloatingPoint && m_members[0] == m_members[1] && m_offsets[0] == 0 && m_offsets[1] == m_members[0].size() && m_size == 2 * m_members[0].size();
}

//=============================================================================================================

bool HDF5Datatype::isBoolean() const
{
    if (m_class != HDF5TypeClass::Enum || m_names.size() != 2 || m_size != 1) {
        return false;
    }
    return m_names[0] == "FALSE" && m_names[1] == "TRUE" && m_values[0] == 0 && m_values[1] == 1;
}

//=============================================================================================================

std::size_t HDF5Datatype::memberCount() const
{
    return m_names.size();
}

//=============================================================================================================

const std::string& HDF5Datatype::memberName(std::size_t i) const
{
    return i < m_names.size() ? m_names[i] : empty_string();
}

//=============================================================================================================

std::uint64_t HDF5Datatype::memberOffset(std::size_t i) const
{
    return i < m_offsets.size() ? m_offsets[i] : 0;
}

//=============================================================================================================

const HDF5Datatype& HDF5Datatype::memberType(std::size_t i) const
{
    return i < m_members.size() ? m_members[i] : empty_type();
}

//=============================================================================================================

std::int64_t HDF5Datatype::enumValue(std::size_t i) const
{
    return i < m_values.size() ? m_values[i] : 0;
}

//=============================================================================================================

std::optional<std::size_t> HDF5Datatype::memberIndex(std::string_view name) const
{
    for (std::size_t i = 0; i < m_names.size(); ++i) {
        if (m_names[i] == name) {
            return i;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

const HDF5Datatype& HDF5Datatype::baseType() const
{
    return m_base.empty() ? empty_type() : m_base.front();
}

//=============================================================================================================

const std::vector<std::uint64_t>& HDF5Datatype::arrayDims() const
{
    return m_dims;
}

//=============================================================================================================

const std::string& HDF5Datatype::tag() const
{
    return m_tag;
}

//=============================================================================================================

const std::vector<std::uint32_t>& HDF5Datatype::floatLayout() const
{
    return m_float;
}

//=============================================================================================================

std::string HDF5Datatype::description() const
{
    const char* order = byteOrder() == HDF5ByteOrder::BigEndian ? " big-endian" : " little-endian";
    switch (m_class) {
        case HDF5TypeClass::FixedPoint:
            return std::format("{}int{}{}", isSigned() ? "" : "u", 8 * m_size, m_size > 1 ? order : "");
        case HDF5TypeClass::FloatingPoint:
            return std::format("float{}{}", 8 * m_size, order);
        case HDF5TypeClass::String:
            return std::format("string[{}]", m_size);
        case HDF5TypeClass::VariableLength:
            return isVariableString() ? std::string("variable-length string") : std::format("sequence of {}", baseType().description());
        case HDF5TypeClass::Enum:
            return isBoolean() ? std::string("bool") : std::format("enum of {}", baseType().description());
        case HDF5TypeClass::Compound: {
            if (isComplex()) {
                return std::format("complex{}", 16 * m_members[0].size());
            }
            std::string out = "compound {";
            for (std::size_t i = 0; i < m_members.size(); ++i) {
                out += std::format("{}{}: {}", i > 0 ? ", " : "", m_names[i], m_members[i].description());
            }
            return out + "}";
        }
        case HDF5TypeClass::Array:
            return std::format("array[{}] of {}", m_dims.size(), baseType().description());
        case HDF5TypeClass::Opaque:
            return std::format("opaque[{}]", m_size);
        case HDF5TypeClass::Reference:
            return "object reference";
        case HDF5TypeClass::Bitfield:
            return std::format("bitfield{}", 8 * m_size);
        case HDF5TypeClass::Time:
            return "time";
    }
    return "unknown";
}

//=============================================================================================================

bool HDF5Datatype::operator==(const HDF5Datatype& other) const
{
    return m_class == other.m_class && m_size == other.m_size && m_bits == other.m_bits && m_float == other.m_float && m_names == other.m_names && m_offsets == other.m_offsets && m_values == other.m_values && m_members == other.m_members && m_base == other.m_base && m_dims == other.m_dims && m_tag == other.m_tag;
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5Dataspace
//=============================================================================================================

HDF5Dataspace HDF5Dataspace::scalar()
{
    return {};
}

//=============================================================================================================

HDF5Dataspace HDF5Dataspace::null()
{
    HDF5Dataspace s;
    s.m_kind = HDF5DataspaceKind::Null;
    return s;
}

//=============================================================================================================

HDF5Dataspace HDF5Dataspace::simple(std::vector<std::uint64_t> dims, std::vector<std::uint64_t> maxDims)
{
    HDF5Dataspace s;
    s.m_kind = HDF5DataspaceKind::Simple;
    s.m_maxDims = maxDims.size() == dims.size() ? std::move(maxDims) : dims;
    s.m_dims = std::move(dims);
    return s;
}

//=============================================================================================================

HDF5DataspaceKind HDF5Dataspace::kind() const
{
    return m_kind;
}

//=============================================================================================================

const std::vector<std::uint64_t>& HDF5Dataspace::dims() const
{
    return m_dims;
}

//=============================================================================================================

const std::vector<std::uint64_t>& HDF5Dataspace::maxDims() const
{
    return m_maxDims;
}

//=============================================================================================================

std::uint64_t HDF5Dataspace::elementCount() const
{
    if (m_kind == HDF5DataspaceKind::Null) {
        return 0;
    }
    std::uint64_t count = 1;
    for (const std::uint64_t d : m_dims) {
        if (d != 0 && count > ~std::uint64_t{0} / d) {
            return ~std::uint64_t{0};
        }
        count *= d;
    }
    return count;
}

//=============================================================================================================
// DEFINE MEMBER METHODS HDF5DatatypeCodec
//=============================================================================================================

Expected<HDF5Datatype> HDF5DatatypeCodec::decode(Cursor& cursor, int depth)
{
    if (depth > kMaxNesting) {
        return damaged("datatype: nested too deeply");
    }
    const std::uint8_t classAndVersion = cursor.u8();
    // One read per statement: the operands of | are unsequenced, and MSVC reads them in another order than clang
    const std::uint32_t bits0 = cursor.u8();
    const std::uint32_t bits1 = cursor.u8();
    const std::uint32_t bits2 = cursor.u8();
    const std::uint32_t bits = bits0 | (bits1 << 8) | (bits2 << 16);
    const std::uint32_t size = cursor.u32();
    if (!cursor.ok()) {
        return damaged("datatype message");
    }
    const int version = classAndVersion >> 4;
    const auto typeClass = static_cast<HDF5TypeClass>(classAndVersion & 0x0Fu);
    if (version < 1 || version > 5) {
        return damaged(std::format("datatype message (version {})", version));
    }
    HDF5Datatype t;
    t.m_class = typeClass;
    t.m_size = size;
    t.m_bits = bits;
    switch (typeClass) {
        case HDF5TypeClass::FixedPoint:
        case HDF5TypeClass::Bitfield: {
            const std::uint16_t bitOffset = cursor.u16();
            const std::uint16_t precision = cursor.u16();
            if (size < 1 || size > 8 || std::uint32_t{bitOffset} + precision > 8 * size || precision == 0) {
                return damaged(std::format("fixed-point datatype of {} bytes", size));
            }
            t.m_float = {bitOffset, precision};
            break;
        }
        case HDF5TypeClass::FloatingPoint: {
            const std::uint16_t bitOffset = cursor.u16();
            const std::uint16_t precision = cursor.u16();
            const std::uint8_t expLocation = cursor.u8();
            const std::uint8_t expSize = cursor.u8();
            const std::uint8_t mantLocation = cursor.u8();
            const std::uint8_t mantSize = cursor.u8();
            const std::uint32_t bias = cursor.u32();
            const std::uint32_t sign = (bits >> 8) & 0xFFu;
            if (size < 1 || size > 8 || expSize == 0 || expSize > 16 || mantSize == 0 || mantSize > 63 || std::uint32_t{expLocation} + expSize > 8 * size || std::uint32_t{mantLocation} + mantSize > 8 * size || sign >= 8 * size || std::uint32_t{bitOffset} + precision > 8 * size) {
                return damaged(std::format("floating-point datatype of {} bytes", size));
            }
            if ((bits & 0x40u) != 0) {
                return std::unexpected(Error(ErrorCode::Unsupported, "HDF5: VAX byte order is not supported"));
            }
            t.m_float = {bitOffset, precision, expLocation, expSize, mantLocation, mantSize, bias};
            break;
        }
        case HDF5TypeClass::String:
            if (size == 0) {
                return damaged("string datatype of 0 bytes");
            }
            break;
        case HDF5TypeClass::Opaque: {
            const std::size_t tagLength = bits & 0xFFu;
            t.m_tag = cursor.text(tagLength);
            break;
        }
        case HDF5TypeClass::Compound: {
            const std::size_t count = bits & 0xFFFFu;
            for (std::size_t i = 0; i < count && cursor.ok(); ++i) {
                std::string name;
                std::uint64_t offset = 0;
                if (version >= 3) {
                    name = cursor.cstring();
                    offset = cursor.unsignedOf(bytes_needed(size));
                } else {
                    const std::size_t start = cursor.position();
                    name = cursor.cstring();
                    // The name with its NUL is padded to a multiple of 8
                    cursor.seek(start + (cursor.position() - start + 7) / 8 * 8);
                    offset = cursor.u32();
                }
                std::vector<std::uint64_t> arrayDims;
                if (version == 1) {
                    const std::uint8_t rank = cursor.u8();
                    cursor.skip(3 + 4 + 4);
                    for (int k = 0; k < 4; ++k) {
                        const std::uint32_t d = cursor.u32();
                        if (k < rank) {
                            arrayDims.push_back(d);
                        }
                    }
                    if (rank > 4) {
                        return damaged("compound member of rank above 4");
                    }
                }
                auto member = decode(cursor, depth + 1);
                if (!member) {
                    return std::unexpected(member.error());
                }
                HDF5Datatype memberType = *std::move(member);
                if (!arrayDims.empty()) {
                    memberType = HDF5Datatype::array(memberType, arrayDims);
                }
                if (offset > size || memberType.size() > size - offset) {
                    return damaged(std::format("compound member {} outside its record", name));
                }
                t.m_names.push_back(std::move(name));
                t.m_offsets.push_back(offset);
                t.m_members.push_back(std::move(memberType));
            }
            break;
        }
        case HDF5TypeClass::Reference:
            if (version >= 4) {
                return std::unexpected(Error(ErrorCode::Unsupported, "HDF5: references of datatype version 4 (H5R_ref_t) are not supported"));
            }
            if ((bits & 0xFu) == 0 && size != 8 && size != 4 && size != 2) {
                return damaged("object reference size");
            }
            break;
        case HDF5TypeClass::Enum: {
            auto base = decode(cursor, depth + 1);
            if (!base) {
                return std::unexpected(base.error());
            }
            if (base->typeClass() != HDF5TypeClass::FixedPoint || base->size() != size) {
                return damaged("enum base type");
            }
            const std::size_t count = bits & 0xFFFFu;
            for (std::size_t i = 0; i < count && cursor.ok(); ++i) {
                if (version >= 3) {
                    t.m_names.push_back(cursor.cstring());
                } else {
                    const std::size_t start = cursor.position();
                    t.m_names.push_back(cursor.cstring());
                    cursor.seek(start + (cursor.position() - start + 7) / 8 * 8);
                }
            }
            for (std::size_t i = 0; i < count && cursor.ok(); ++i) {
                Cursor value(cursor.bytes(size));
                std::uint64_t raw = 0;
                for (std::size_t b = 0; b < size && value.ok(); ++b) {
                    const std::uint64_t byte = value.u8();
                    raw |= byte << (8 * (base->byteOrder() == HDF5ByteOrder::BigEndian ? size - 1 - b : b));
                }
                if (base->isSigned() && size < 8 && (raw >> (8 * size - 1)) != 0) {
                    raw |= ~std::uint64_t{0} << (8 * size);
                }
                t.m_values.push_back(static_cast<std::int64_t>(raw));
            }
            t.m_base = {*std::move(base)};
            break;
        }
        case HDF5TypeClass::VariableLength: {
            auto base = decode(cursor, depth + 1);
            if (!base) {
                return std::unexpected(base.error());
            }
            t.m_base = {*std::move(base)};
            if ((bits & 0xFu) > 1) {
                return damaged("variable-length type");
            }
            break;
        }
        case HDF5TypeClass::Array: {
            const std::uint8_t rank = cursor.u8();
            if (rank == 0 || rank > kMaxRank) {
                return damaged("array datatype rank");
            }
            if (version < 3) {
                cursor.skip(3);
            }
            std::vector<std::uint64_t> dims;
            for (std::uint8_t k = 0; k < rank; ++k) {
                dims.push_back(cursor.u32());
            }
            if (version < 3) {
                cursor.skip(4u * rank);
            }
            auto base = decode(cursor, depth + 1);
            if (!base) {
                return std::unexpected(base.error());
            }
            const auto count = checked_product(dims);
            if (!count || *count * base->size() != size) {
                return damaged("array datatype size");
            }
            t.m_dims = std::move(dims);
            t.m_base = {*std::move(base)};
            break;
        }
        case HDF5TypeClass::Time:
            return std::unexpected(Error(ErrorCode::Unsupported, "HDF5: the time datatype is not supported"));
        default:
            return damaged(std::format("datatype (class {})", static_cast<int>(typeClass)));
    }
    if (!cursor.ok()) {
        return damaged("datatype message");
    }
    return t;
}

//=============================================================================================================

Expected<HDF5Dataspace> HDF5DatatypeCodec::decodeSpace(Cursor& cursor)
{
    const std::uint8_t version = cursor.u8();
    const std::uint8_t rank = cursor.u8();
    const std::uint8_t flags = cursor.u8();
    HDF5Dataspace s;
    if (version == 1) {
        cursor.skip(5);
        s.m_kind = rank == 0 ? HDF5DataspaceKind::Scalar : HDF5DataspaceKind::Simple;
    } else if (version == 2) {
        const std::uint8_t type = cursor.u8();
        if (type > 2) {
            return damaged("dataspace type");
        }
        s.m_kind = static_cast<HDF5DataspaceKind>(type);
    } else {
        return damaged(std::format("dataspace message (version {})", version));
    }
    if (rank > kMaxRank || (s.m_kind != HDF5DataspaceKind::Simple && rank != 0)) {
        return damaged("dataspace rank");
    }
    for (std::uint8_t k = 0; k < rank; ++k) {
        s.m_dims.push_back(cursor.length());
    }
    if ((flags & 0x1u) != 0) {
        for (std::uint8_t k = 0; k < rank; ++k) {
            const std::uint64_t m = cursor.length();
            // Unlimited is all bits set in the length size
            s.m_maxDims.push_back(cursor.lengthSize() < 8 && m == (std::uint64_t{1} << (8 * cursor.lengthSize())) - 1 ? ~std::uint64_t{0} : m);
        }
    } else {
        s.m_maxDims = s.m_dims;
    }
    if (!cursor.ok()) {
        return damaged("dataspace message");
    }
    return s;
}

//=============================================================================================================

std::vector<std::byte> HDF5DatatypeCodec::encode(const HDF5Datatype& type)
{
    std::vector<std::byte> out;
    const int version = type.m_class == HDF5TypeClass::Array ? 2 : 1;
    out.push_back(static_cast<std::byte>((version << 4) | static_cast<int>(type.m_class)));
    put(out, type.m_bits, 3);
    put(out, type.m_size, 4);
    switch (type.m_class) {
        case HDF5TypeClass::FixedPoint:
        case HDF5TypeClass::Bitfield:
            put(out, 0, 2);
            put(out, 8 * type.m_size, 2);
            break;
        case HDF5TypeClass::FloatingPoint:
            put(out, type.m_float[0], 2);
            put(out, type.m_float[1], 2);
            put(out, type.m_float[2], 1);
            put(out, type.m_float[3], 1);
            put(out, type.m_float[4], 1);
            put(out, type.m_float[5], 1);
            put(out, type.m_float[6], 4);
            break;
        case HDF5TypeClass::Opaque: {
            // The tag is NUL-padded to a multiple of 8; its padded length is in the bit field
            const std::size_t start = out.size();
            for (const char c : type.m_tag) {
                out.push_back(static_cast<std::byte>(c));
            }
            if (!type.m_tag.empty()) {
                out.push_back(std::byte{0});
                pad_to(out, start, 8);
            }
            const std::size_t tagLength = out.size() - start;
            out[1] = static_cast<std::byte>(tagLength & 0xFFu);
            break;
        }
        case HDF5TypeClass::Compound:
            for (std::size_t i = 0; i < type.m_members.size(); ++i) {
                const std::size_t start = out.size();
                for (const char c : type.m_names[i]) {
                    out.push_back(static_cast<std::byte>(c));
                }
                out.push_back(std::byte{0});
                pad_to(out, start, 8);
                put(out, type.m_offsets[i], 4);
                // Version 1 members: dimensionality 0, reserved, permutation, reserved, four dimension sizes
                put(out, 0, 1 + 3 + 4 + 4 + 16);
                const std::vector<std::byte> member = encode(type.m_members[i]);
                out.insert(out.end(), member.begin(), member.end());
            }
            break;
        case HDF5TypeClass::Enum: {
            const std::vector<std::byte> base = encode(type.m_base.front());
            out.insert(out.end(), base.begin(), base.end());
            for (const std::string& name : type.m_names) {
                const std::size_t start = out.size();
                for (const char c : name) {
                    out.push_back(static_cast<std::byte>(c));
                }
                out.push_back(std::byte{0});
                pad_to(out, start, 8);
            }
            const bool big = type.m_base.front().byteOrder() == HDF5ByteOrder::BigEndian;
            for (const std::int64_t v : type.m_values) {
                for (std::size_t b = 0; b < type.m_size; ++b) {
                    const std::size_t shift = 8 * (big ? type.m_size - 1 - b : b);
                    out.push_back(static_cast<std::byte>((static_cast<std::uint64_t>(v) >> shift) & 0xFFu));
                }
            }
            break;
        }
        case HDF5TypeClass::VariableLength: {
            const std::vector<std::byte> base = encode(type.m_base.empty() ? HDF5Datatype::integer(1, false) : type.m_base.front());
            out.insert(out.end(), base.begin(), base.end());
            break;
        }
        case HDF5TypeClass::Array: {
            put(out, type.m_dims.size(), 1);
            put(out, 0, 3);
            for (const std::uint64_t d : type.m_dims) {
                put(out, d, 4);
            }
            for (std::size_t k = 0; k < type.m_dims.size(); ++k) {
                put(out, k, 4);
            }
            const std::vector<std::byte> base = encode(type.m_base.front());
            out.insert(out.end(), base.begin(), base.end());
            break;
        }
        default:
            break;
    }
    return out;
}

//=============================================================================================================

std::vector<std::byte> HDF5DatatypeCodec::encodeSpace(const HDF5Dataspace& space)
{
    // Version 1: scalar is rank 0; a null dataspace needs version 2
    std::vector<std::byte> out;
    const bool null = space.m_kind == HDF5DataspaceKind::Null;
    const bool maxDiffers = space.m_maxDims != space.m_dims;
    out.push_back(std::byte{static_cast<std::uint8_t>(null ? 2 : 1)});
    out.push_back(static_cast<std::byte>(space.m_dims.size()));
    out.push_back(std::byte{static_cast<std::uint8_t>(maxDiffers ? 1 : 0)});
    if (null) {
        out.push_back(std::byte{2});
    } else {
        put(out, 0, 5);
    }
    for (const std::uint64_t d : space.m_dims) {
        put(out, d, 8);
    }
    if (maxDiffers) {
        for (const std::uint64_t d : space.m_maxDims) {
            put(out, d, 8);
        }
    }
    return out;
}
