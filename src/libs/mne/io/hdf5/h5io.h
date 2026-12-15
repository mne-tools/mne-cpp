//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     h5io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    H5ioValue, read_h5io() and write_h5io(): the Python objects h5io stores in HDF5 (TASK 29, T29.2).
 */

#ifndef IO_HDF5_H5IO_H
#define IO_HDF5_H5IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hdf5_value.h"

#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class HDF5Group;
class HDF5WriteGroup;

/** The Python types h5io maps to HDF5, by the TITLE h5io gives their group or dataset. @since 3.0.0 */
enum class H5ioKind : std::uint8_t
{
    None,        /**< None ("None": a one-element bool dataset). */
    Bool,        /**< bool ("int" of a bool dataset; h5io itself reads it back as the int 0 or 1). */
    Int,         /**< int ("int": a one-element int64 dataset). */
    Float,       /**< float ("float": a one-element float64 dataset). */
    String,      /**< str ("unicode": its UTF-8 bytes as uint8). */
    Datetime,    /**< datetime.datetime ("datetime": its isoformat()). */
    Date,        /**< datetime.date ("date": its isoformat()). */
    Timezone,    /**< datetime.timezone ("timezone": its repr()). */
    Dict,        /**< dict ("dict": a group of "key_<key>" members, "/" in keys as "{FWDSLASH}"). */
    List,        /**< list ("list": a group of "idx_<i>" members). */
    Tuple,       /**< tuple ("tuple": as list). */
    Array,       /**< numpy.ndarray ("ndarray", "ndarray_str"): an HDF5Value with its dtype and shape. */
    NumpyScalar, /**< A numpy scalar ("np_<type>", e.g. np_float64): a one-element HDF5Value. */
    Sparse       /**< scipy.sparse csc/csr matrix or array: data, indices, indptr and shape. */
};

//=============================================================================================================
/**
 * A Python object as h5io stores it, read from or written to HDF5: None, bool, int, float, str, datetime, date,
 * timezone, dict (keys in the order h5py iterates them, sorted), list, tuple, numpy arrays and scalars and
 * scipy.sparse matrices. h5io's JSON datasets (use_json=True) are read into the same tree.
 *
 * mne::JSONValue does not fit: it has no n-dimensional numeric arrays, no dtypes (an int8 array and a float64 array
 * are the same to it), no complex numbers, no tuple, date or sparse matrix; MNE-Python's objects in h5io files are
 * mostly numpy arrays, which this tree keeps as HDF5Value with their dtype and shape, so that what MNE-CPP writes
 * reads back in MNE-Python with identical values and types.
 *
 * @brief A Python object in h5io's HDF5 mapping.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT H5ioValue
{
public:
    /** None. */
    H5ioValue() = default;

    static H5ioValue none(); /**< @return None. */
    /** @param[in] value   The bool. @return A bool. */
    static H5ioValue boolean(bool value);
    /** @param[in] value   The int. @return An int. */
    static H5ioValue integer(std::int64_t value);
    /** @param[in] value   The float. @return A float. */
    static H5ioValue real(double value);
    /** @param[in] value   UTF-8 text. @return A str. */
    static H5ioValue string(std::string value);
    /** @param[in] isoformat   Its isoformat(). @return A datetime.datetime. */
    static H5ioValue datetime(std::string isoformat);
    /** @param[in] isoformat   Its isoformat(). @return A datetime.date. */
    static H5ioValue date(std::string isoformat);
    /** @param[in] repr   Its repr(). @return A datetime.timezone. */
    static H5ioValue timezone(std::string repr);
    static H5ioValue dict();  /**< @return An empty dict. */
    static H5ioValue list();  /**< @return An empty list. */
    static H5ioValue tuple(); /**< @return An empty tuple. */
    /** @param[in] value   The array with its dtype and shape. @return A numpy array. */
    static H5ioValue array(HDF5Value value);
    /** @param[in] value   A one-element value. @param[in] typeName   The numpy type ("float64"; empty: from the datatype). @return A numpy scalar. */
    static H5ioValue numpyScalar(HDF5Value value, std::string typeName = {});
    /** @param[in] matrix   The matrix. @return A float64 numpy array of shape (rows, cols). */
    static H5ioValue matrix(const Eigen::MatrixXd& matrix);
    /** @param[in] vector   The vector. @return A one-dimensional float64 numpy array. */
    static H5ioValue vector(const Eigen::VectorXd& vector);
    /**
     * @param[in] format    "csc_matrix", "csr_matrix", "csc_array" or "csr_array".
     * @param[in] rows      The number of rows.
     * @param[in] cols      The number of columns.
     * @param[in] data      The stored values.
     * @param[in] indices   Row (csc) or column (csr) indices.
     * @param[in] indptr    Column (csc) or row (csr) pointers.
     *
     * @return A scipy.sparse matrix.
     */
    static H5ioValue sparse(std::string format, std::int64_t rows, std::int64_t cols, HDF5Value data, HDF5Value indices, HDF5Value indptr);

    H5ioKind kind() const; /**< @return The Python type. */
    bool isNone() const;   /**< @return Whether this is None. */

    bool toBool() const;             /**< @return A bool or int as bool. */
    std::int64_t toInteger() const;  /**< @return An int or bool, or a one-element integer array. */
    double toDouble() const;         /**< @return A float, int or bool, or a one-element numeric array. */
    const std::string& text() const; /**< @return A str, the isoformat() of a date or datetime, or the repr() of a timezone. */

    std::size_t size() const;                                            /**< @return The members of a dict, list or tuple. */
    const std::vector<std::pair<std::string, H5ioValue>>& items() const; /**< @return The members of a dict, by key. */
    const std::vector<H5ioValue>& elements() const;                      /**< @return The elements of a list or tuple. */
    /** @param[in] key   A key. @return The member @p key of a dict, or nullptr. */
    const H5ioValue* find(std::string_view key) const;
    /** @param[in] key   The key. @param[in] value   The member. @return The member, added to or replaced in a dict. */
    H5ioValue& insert(std::string key, H5ioValue value);
    /** @param[in] value   The element. @return The element, appended to a list or tuple. */
    H5ioValue& append(H5ioValue value);

    const HDF5Value& array() const;                               /**< @return The values of an array, numpy scalar or sparse matrix. */
    const std::string& typeName() const;                          /**< @return The numpy type of a numpy scalar ("float64") or the sparse format ("csc_matrix"). */
    Expected<Eigen::MatrixXd> toMatrix() const;                   /**< @return A numeric array of one or two dimensions (or a scalar) as a matrix. */
    Expected<Eigen::VectorXd> toVector() const;                   /**< @return A numeric array of one dimension (or a scalar) as a vector. */
    Expected<Eigen::SparseMatrix<double>> toSparseMatrix() const; /**< @return A real sparse matrix. */
    const HDF5Value& sparseIndices() const;                       /**< @return The indices of a sparse matrix. */
    const HDF5Value& sparseIndptr() const;                        /**< @return The index pointers of a sparse matrix. */
    std::pair<std::int64_t, std::int64_t> sparseShape() const;    /**< @return The shape of a sparse matrix. */

    /** @param[in] other   Another object. @return Whether both are the same Python object (dicts in any key order, arrays by dtype, shape and bits). */
    bool operator==(const H5ioValue& other) const;

private:
    H5ioKind m_kind = H5ioKind::None;
    bool m_bool = false;
    std::int64_t m_int = 0;
    double m_float = 0.0;
    std::string m_text; // str, isoformat, repr, numpy type or sparse format
    std::vector<std::pair<std::string, H5ioValue>> m_items;
    std::vector<H5ioValue> m_elements;
    std::vector<HDF5Value> m_arrays; // array/scalar: 1; sparse: data, indices, indptr
    std::int64_t m_rows = 0;
    std::int64_t m_cols = 0;
};

/** How write_h5io() stores the objects. @since 3.0.0 */
struct IOSHARED_EXPORT H5ioWriteOptions
{
    int compression = 4; /**< h5io's gzip level of strings and string arrays (0: none), as write_hdf5(compression=4). */
};

//=============================================================================================================
/**
 * Reads what h5io.write_hdf5() wrote (read_hdf5(fname, title, slash="replace")).
 *
 * @param[in] path    The HDF5 file.
 * @param[in] title   The top-level name (MNE-Python uses "mnepython").
 *
 * @return The object; NotFound if the file has no @p title, Unsupported for objects h5io only reads with
 *         allow_pickle=True (classes, objects of use_state=True, pandas) and for multiarrays.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<H5ioValue> read_h5io(const std::filesystem::path& path, std::string_view title = "h5io");

/**
 * Reads the h5io object stored under @p name in @p group.
 *
 * @param[in] group   The group that holds it.
 * @param[in] name    Its link name.
 *
 * @return The object.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<H5ioValue> read_h5io(const HDF5Group& group, std::string_view name);

/**
 * Writes @p value as h5io.write_hdf5(fname, value, title=title, slash="replace") does, so h5io reads it back.
 *
 * @param[in] path      The HDF5 file (replaced if it exists).
 * @param[in] value     The object.
 * @param[in] title     The top-level name.
 * @param[in] options   The compression.
 *
 * @return Nothing, or the error.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<void> write_h5io(const std::filesystem::path& path, const H5ioValue& value, std::string_view title = "h5io", H5ioWriteOptions options = {});

/**
 * Adds @p value under @p name to a group of a file being written, as h5io does.
 *
 * @param[in] group     The group.
 * @param[in] name      The link name.
 * @param[in] value     The object.
 * @param[in] options   The compression.
 *
 * @return Nothing, or InvalidArgument for a key with a NUL character.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<void> write_h5io(HDF5WriteGroup& group, std::string_view name, const H5ioValue& value, H5ioWriteOptions options = {});

} // namespace mne

#endif // IO_HDF5_H5IO_H
