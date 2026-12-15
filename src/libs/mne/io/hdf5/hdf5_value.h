//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     hdf5_value.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    HDF5Value: the typed, n-dimensional content of an HDF5 dataset or attribute.
 */

#ifndef IO_HDF5_VALUE_H
#define IO_HDF5_VALUE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_datatype.h"

#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** What an HDF5Value holds, by the meaning of its datatype. @since 3.0.0 */
enum class HDF5ValueKind : std::uint8_t
{
    Integer,   /**< Signed fixed-point numbers of any size, in integers(). */
    Unsigned,  /**< Unsigned fixed-point numbers and bit fields, in unsignedIntegers(). */
    Float,     /**< Floating-point numbers of any size, exactly widened to double, in floats(). */
    Complex,   /**< h5py's complex numbers, in complexes(). */
    Bool,      /**< h5py's bool, as 0 and 1 in integers(). */
    Enum,      /**< Enum values in integers(); the names are in the datatype. */
    String,    /**< Fixed- and variable-length strings (their bytes, padding removed), in strings(). */
    Opaque,    /**< Opaque values, each as its bytes, in strings(). */
    Compound,  /**< Records, as one value per member of the same shape (columns), in fields(). */
    Reference, /**< Object references: the addresses of the object headers, in unsignedIntegers(). */
    Sequence   /**< Variable-length sequences: one one-dimensional value per element, in elements(). */
};

//=============================================================================================================
/**
 * The content of a dataset or attribute: its datatype, its shape (C order, as numpy; the dimensions of an array
 * datatype appended, as h5py does) and its elements, decoded by meaning. Numbers keep their exact value: integers of
 * up to 64 bits as std::int64_t or std::uint64_t, floating-point numbers of 2, 4 or 8 bytes widened to double, which
 * is exact. A value of a null dataspace has no elements and isNull().
 *
 * The factories make the values the writer stores, with the datatype they are stored as.
 *
 * @brief The typed, n-dimensional content of an HDF5 dataset or attribute.
 *
 * @snippet ex_decoding/main.cpp hdf5_inspect
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT HDF5Value
{
public:
    HDF5Value() = default;

    /** @param[in] values   The numbers (C order). @param[in] shape   The shape. @param[in] type   The stored type. @return Floating-point numbers. */
    static HDF5Value fromFloats(std::vector<double> values, std::vector<std::uint64_t> shape, HDF5Datatype type = HDF5Datatype::floatingPoint(8));
    /** @param[in] values   The numbers (C order). @param[in] shape   The shape. @param[in] type   The stored type (an enum makes an Enum or Bool value). @return Signed integers. */
    static HDF5Value fromIntegers(std::vector<std::int64_t> values, std::vector<std::uint64_t> shape, HDF5Datatype type = HDF5Datatype::integer(8, true));
    /** @param[in] values   The numbers (C order). @param[in] shape   The shape. @param[in] type   The stored type. @return Unsigned integers. */
    static HDF5Value fromUnsigned(std::vector<std::uint64_t> values, std::vector<std::uint64_t> shape, HDF5Datatype type = HDF5Datatype::integer(8, false));
    /** @param[in] values   The numbers (C order). @param[in] shape   The shape. @param[in] componentSize   4 or 8 bytes per part. @return Complex numbers. */
    static HDF5Value fromComplex(std::vector<std::complex<double>> values, std::vector<std::uint64_t> shape, std::size_t componentSize = 8);
    /** @param[in] values   The bools (C order). @param[in] shape   The shape. @return h5py's bools. */
    static HDF5Value fromBools(const std::vector<bool>& values, std::vector<std::uint64_t> shape);
    /** @param[in] values   The strings (C order). @param[in] shape   The shape. @param[in] type   A string or opaque type. @return Strings (opaque values with an opaque type). */
    static HDF5Value fromStrings(std::vector<std::string> values, std::vector<std::uint64_t> shape, HDF5Datatype type = HDF5Datatype::variableString());
    /** @param[in] value   The string. @param[in] type   The string type. @return A scalar string. */
    static HDF5Value fromString(std::string value, HDF5Datatype type = HDF5Datatype::variableString());
    /** @param[in] matrix   The matrix. @return A rows x columns float64 array, as numpy stores it. */
    static HDF5Value fromMatrix(const Eigen::MatrixXd& matrix);
    /** @param[in] vector   The vector. @return A one-dimensional float64 array. */
    static HDF5Value fromVector(const Eigen::VectorXd& vector);
    /** @param[in] type   The datatype. @return A value of a null dataspace. */
    static HDF5Value null(HDF5Datatype type);

    HDF5ValueKind kind() const;                      /**< @return What the value holds. */
    const HDF5Datatype& datatype() const;            /**< @return The datatype it is stored as. */
    const std::vector<std::uint64_t>& shape() const; /**< @return The shape (empty for a scalar). */
    std::uint64_t size() const;                      /**< @return The number of elements (0 for a null value). */
    bool isNull() const;                             /**< @return Whether the value has a null dataspace. */
    bool isScalar() const;                           /**< @return Whether the value has no dimensions and one element. */

    const std::vector<std::int64_t>& integers() const;          /**< @return Integer, Bool and Enum elements. */
    const std::vector<std::uint64_t>& unsignedIntegers() const; /**< @return Unsigned and Reference elements. */
    const std::vector<double>& floats() const;                  /**< @return Float elements. */
    std::vector<std::complex<double>> complexes() const;        /**< @return Complex elements. */
    const std::vector<std::string>& strings() const;            /**< @return String and Opaque elements. */
    const std::vector<HDF5Value>& fields() const;               /**< @return The member columns of a Compound value. */
    /** @param[in] name   A member name. @return The column of member @p name, or nullptr. */
    const HDF5Value* field(std::string_view name) const;
    const std::vector<HDF5Value>& elements() const; /**< @return The sequences of a Sequence value. */

    /** @return The elements of an Integer, Unsigned, Bool, Enum or Float value as doubles (integers beyond 2^53 round). */
    Expected<std::vector<double>> toDoubles() const;
    /** @return A one- or two-dimensional numeric value as a matrix (a one-dimensional one as one column). */
    Expected<Eigen::MatrixXd> toMatrix() const;
    /** @return A one-dimensional (or scalar) numeric value as a vector. */
    Expected<Eigen::VectorXd> toVector() const;
    /** @return The string of a scalar or one-element String value. */
    Expected<std::string> toString() const;
    /** @return The integer of a scalar or one-element Integer, Unsigned, Bool or Enum value. */
    Expected<std::int64_t> toInteger() const;

    /** @param[in] other   Another value. @return Whether both have the same datatype, shape and elements (NaNs compared by their bits). */
    bool operator==(const HDF5Value& other) const;

private:
    friend struct HDF5ValueCodec;

    HDF5ValueKind m_kind = HDF5ValueKind::Float;
    HDF5Datatype m_type = HDF5Datatype::floatingPoint(8);
    std::vector<std::uint64_t> m_shape;
    bool m_null = false;
    std::vector<std::int64_t> m_integers;
    std::vector<std::uint64_t> m_unsigned;
    std::vector<double> m_floats; // complex: real and imaginary part interleaved
    std::vector<std::string> m_strings;
    std::vector<HDF5Value> m_children; // compound fields or sequence elements
};

} // namespace mne

#endif // IO_HDF5_VALUE_H
