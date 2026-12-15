//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_datatype.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    HDF5Datatype and HDF5Dataspace: the element type and the shape of HDF5 datasets and attributes.
 */

#ifndef IO_HDF5_DATATYPE_H
#define IO_HDF5_DATATYPE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** The datatype classes of the HDF5 File Format Specification 3.0, section IV.A.2.d, with their numbers. @since 3.0.0 */
enum class HDF5TypeClass : std::uint8_t
{
    FixedPoint = 0,     /**< Integers of 1 to 8 bytes, signed or unsigned. */
    FloatingPoint = 1,  /**< IEEE 754 numbers of 2, 4 or 8 bytes. */
    Time = 2,           /**< Time (not written by h5py; not read). */
    String = 3,         /**< Fixed-length strings. */
    Bitfield = 4,       /**< Bit fields, read as unsigned integers. */
    Opaque = 5,         /**< Uninterpreted bytes with a tag. */
    Compound = 6,       /**< Records of named members (also h5py's complex numbers). */
    Reference = 7,      /**< Object or region references. */
    Enum = 8,           /**< Named integer values (also h5py's bool). */
    VariableLength = 9, /**< Variable-length sequences and strings, stored in the global heap. */
    Array = 10          /**< Fixed-size arrays of a base type (a compound member of shape (3,), for example). */
};

/** The byte order of a numeric datatype. @since 3.0.0 */
enum class HDF5ByteOrder : std::uint8_t
{
    LittleEndian, /**< Least significant byte first. */
    BigEndian     /**< Most significant byte first. */
};

/** How a string fills its fixed size. @since 3.0.0 */
enum class HDF5StringPadding : std::uint8_t
{
    NullTerminated = 0, /**< Ends at the first NUL. */
    NullPadded = 1,     /**< Trailing NULs pad it. */
    SpacePadded = 2     /**< Trailing spaces pad it. */
};

/** The character set of a string. @since 3.0.0 */
enum class HDF5CharacterSet : std::uint8_t
{
    Ascii = 0, /**< US-ASCII. */
    Utf8 = 1   /**< UTF-8. */
};

//=============================================================================================================
/**
 * The datatype of HDF5 elements, as the datatype message of the HDF5 File Format Specification 3.0 (IV.A.2.d)
 * describes it: its class, size and properties, and for compounds, enums, variable-length types and arrays the
 * member and base types. The reader decodes it from files; the writer encodes the types the factories make.
 *
 * @brief The element type of an HDF5 dataset or attribute.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5Datatype
{
public:
    /** An empty opaque type of size 0, the type of nothing. */
    HDF5Datatype() = default;

    /**
     * @param[in] size       Bytes per value: 1, 2, 4 or 8.
     * @param[in] isSigned   Whether the integer is signed (two's complement).
     * @param[in] order      The byte order.
     *
     * @return A fixed-point type.
     */
    static HDF5Datatype integer(std::size_t size, bool isSigned, HDF5ByteOrder order = HDF5ByteOrder::LittleEndian);

    /**
     * @param[in] size    Bytes per value: 2 (IEEE half), 4 (single) or 8 (double).
     * @param[in] order   The byte order.
     *
     * @return An IEEE 754 floating-point type.
     */
    static HDF5Datatype floatingPoint(std::size_t size, HDF5ByteOrder order = HDF5ByteOrder::LittleEndian);

    /**
     * @param[in] size      Bytes per string.
     * @param[in] padding   How shorter strings are padded.
     * @param[in] charset   The character set.
     *
     * @return A fixed-length string type.
     */
    static HDF5Datatype fixedString(std::size_t size, HDF5StringPadding padding = HDF5StringPadding::NullPadded, HDF5CharacterSet charset = HDF5CharacterSet::Ascii);

    /** @param[in] charset   The character set (h5py writes Python's str as UTF-8). @return A NUL-terminated variable-length string type. */
    static HDF5Datatype variableString(HDF5CharacterSet charset = HDF5CharacterSet::Utf8);

    /** @param[in] componentSize   4 (numpy complex64) or 8 (complex128). @return h5py's complex type, a compound of the floats "r" and "i". */
    static HDF5Datatype complex(std::size_t componentSize = 8);

    /** @return h5py's bool: an enum of int8 with FALSE = 0 and TRUE = 1. */
    static HDF5Datatype boolean();

    /**
     * @param[in] base     The integer type of the values.
     * @param[in] names    The names of the members.
     * @param[in] values   The value of each member.
     *
     * @return An enum type.
     */
    static HDF5Datatype enumeration(const HDF5Datatype& base, std::vector<std::string> names, std::vector<std::int64_t> values);

    /**
     * @param[in] size      Bytes per record.
     * @param[in] names     Member names.
     * @param[in] offsets   Byte offset of each member in the record.
     * @param[in] types     Type of each member.
     *
     * @return A compound type.
     */
    static HDF5Datatype compound(std::size_t size, std::vector<std::string> names, std::vector<std::uint64_t> offsets, std::vector<HDF5Datatype> types);

    /** @param[in] base   The element type. @return A variable-length sequence of @p base. */
    static HDF5Datatype sequence(const HDF5Datatype& base);

    /** @param[in] base   The element type. @param[in] dims   The array shape. @return A fixed-size array of @p base. */
    static HDF5Datatype array(const HDF5Datatype& base, std::vector<std::uint64_t> dims);

    /** @param[in] size   Bytes per value. @param[in] tag   The ASCII tag. @return An opaque type. */
    static HDF5Datatype opaque(std::size_t size, std::string tag = {});

    /** @return An object reference (the address of the referenced object header). */
    static HDF5Datatype objectReference();

    HDF5TypeClass typeClass() const; /**< @return The datatype class. */
    std::size_t size() const;        /**< @return Bytes per element as stored (16 for a variable-length element). */
    HDF5ByteOrder byteOrder() const; /**< @return The byte order of a numeric type (of the base type of an enum). */
    bool isSigned() const;           /**< @return Whether a fixed-point type (or the base type of an enum) is signed. */

    bool isVariableString() const;         /**< @return Whether this is a variable-length string. */
    bool isString() const;                 /**< @return Whether this is a string, of fixed or variable length. */
    HDF5StringPadding padding() const;     /**< @return The padding of a string type. */
    HDF5CharacterSet characterSet() const; /**< @return The character set of a string type. */

    /** @return Whether this is h5py's complex number: a compound of two equal floating-point members r and i. */
    bool isComplex() const;
    /** @return Whether this is h5py's bool: an enum of a 1-byte integer with FALSE = 0 and TRUE = 1. */
    bool isBoolean() const;

    std::size_t memberCount() const; /**< @return The members of a compound or enum. */
    /** @param[in] i   A member. @return The name of member @p i. */
    const std::string& memberName(std::size_t i) const;
    /** @param[in] i   A member. @return The byte offset of compound member @p i. */
    std::uint64_t memberOffset(std::size_t i) const;
    /** @param[in] i   A member. @return The type of compound member @p i. */
    const HDF5Datatype& memberType(std::size_t i) const;
    /** @param[in] i   A member. @return The value of enum member @p i. */
    std::int64_t enumValue(std::size_t i) const;
    /** @param[in] name   A member name. @return The member of that name. */
    std::optional<std::size_t> memberIndex(std::string_view name) const;

    const HDF5Datatype& baseType() const;                /**< @return The base type of an enum, variable-length type or array. */
    const std::vector<std::uint64_t>& arrayDims() const; /**< @return The shape of an array type. */
    const std::string& tag() const;                      /**< @return The tag of an opaque type. */

    /** @return The floating-point layout: bit offset, precision, exponent location and size, mantissa location and size, bias. */
    const std::vector<std::uint32_t>& floatLayout() const;

    /** @return A short description such as "int32 little-endian" or "compound {r: float64, i: float64}". */
    std::string description() const;

    /** @param[in] other   Another type. @return Whether both describe the same type. */
    bool operator==(const HDF5Datatype& other) const;

private:
    friend struct HDF5DatatypeCodec;

    HDF5TypeClass m_class = HDF5TypeClass::Opaque;
    std::size_t m_size = 0;
    std::uint32_t m_bits = 0;             // the class bit field
    std::vector<std::uint32_t> m_float;   // bit offset, precision, exponent location, size, mantissa location, size, bias
    std::vector<std::string> m_names;     // compound and enum members
    std::vector<std::uint64_t> m_offsets; // compound member offsets
    std::vector<std::int64_t> m_values;   // enum values
    std::vector<HDF5Datatype> m_members;  // compound member types
    std::vector<HDF5Datatype> m_base;     // enum, variable-length and array base type (0 or 1)
    std::vector<std::uint64_t> m_dims;    // array shape
    std::string m_tag;                    // opaque tag
};

/** The kinds of dataspaces. @since 3.0.0 */
enum class HDF5DataspaceKind : std::uint8_t
{
    Scalar, /**< One element, no dimensions. */
    Simple, /**< An n-dimensional array. */
    Null    /**< No elements (h5py.Empty). */
};

//=============================================================================================================
/**
 * The shape of a dataset or attribute: scalar, an n-dimensional array with current and maximum dimensions (unlimited
 * is ~0), or null.
 *
 * @brief The shape of an HDF5 dataset or attribute.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5Dataspace
{
public:
    /** A scalar dataspace. */
    HDF5Dataspace() = default;

    static HDF5Dataspace scalar(); /**< @return A scalar dataspace. */
    static HDF5Dataspace null();   /**< @return A null dataspace (no elements). */
    /**
     * @param[in] dims      The current dimensions, the slowest varying first (C order, as numpy).
     * @param[in] maxDims   The maximum dimensions (empty: equal to @p dims); unlimited is ~0.
     *
     * @return An n-dimensional dataspace.
     */
    static HDF5Dataspace simple(std::vector<std::uint64_t> dims, std::vector<std::uint64_t> maxDims = {});

    HDF5DataspaceKind kind() const;                    /**< @return The kind. */
    const std::vector<std::uint64_t>& dims() const;    /**< @return The current dimensions (empty for scalar and null). */
    const std::vector<std::uint64_t>& maxDims() const; /**< @return The maximum dimensions. */
    std::uint64_t elementCount() const;                /**< @return The number of elements: 1 for scalar, 0 for null. */

    /** @param[in] other   Another dataspace. @return Whether both describe the same shape. */
    bool operator==(const HDF5Dataspace& other) const = default;

private:
    friend struct HDF5DatatypeCodec;

    HDF5DataspaceKind m_kind = HDF5DataspaceKind::Scalar;
    std::vector<std::uint64_t> m_dims;
    std::vector<std::uint64_t> m_maxDims;
};

} // namespace mne

#endif // IO_HDF5_DATATYPE_H
