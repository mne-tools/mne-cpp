//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     matlab_file.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MATLABValue, read_mat_v73(), read_mat_v5() and read_mat(): the variables of MATLAB MAT-files, those of
 *           v7.3 (HDF5 files, TASK 29, T29.3) and of level 5 (MATLAB v5 to v7).
 */

#ifndef IO_MATLAB_MATLAB_FILE_H
#define IO_MATLAB_MATLAB_FILE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>

#include <mne/base/error.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

/** The MATLAB class of a variable, as its MATLAB_class attribute names it. @since 3.0.0 */
enum class MATLABClass : std::uint8_t
{
    Double,
    Single,
    Int8,
    UInt8,
    Int16,
    UInt16,
    Int32,
    UInt32,
    Int64,
    UInt64,
    Logical,
    Char,
    Struct,
    Cell,
    Unsupported /**< Function handles, objects (string, table, classdef instances): read as their class name only. */
};

//=============================================================================================================
/**
 * A MATLAB variable of a MAT-file (v5 to v7.3): a numeric, logical or char array (its elements in MATLAB's column-major
 * order, complex ones with their imaginary parts), a struct or struct array (the fields of each element) or a
 * cell array, with MATLAB's dimensions. Sparse matrices are read dense (isSparse()). Char arrays are UTF-16 (or
 * UTF-8 in level 5 files) in the file and UTF-8 here.
 *
 * @brief A variable of a MATLAB MAT-file.
 *
 * @since 3.0.0
 */
class IOSHARED_EXPORT MATLABValue
{
public:
    MATLABValue() = default;

    MATLABClass matlabClass() const;                /**< @return The class. */
    const std::string& className() const;           /**< @return The MATLAB class name ("double", "struct", "string", ...). */
    const std::vector<std::uint64_t>& dims() const; /**< @return MATLAB's dimensions (at least two). */
    std::uint64_t numel() const;                    /**< @return The number of elements. */
    bool isEmpty() const;                           /**< @return Whether it has no elements. */
    bool isNumeric() const;                         /**< @return Whether it is a numeric or logical array. */
    bool isComplex() const;                         /**< @return Whether a numeric array has imaginary parts. */
    bool isSparse() const;                          /**< @return Whether it was stored as a sparse matrix. */
    const std::vector<double>& numbers() const;     /**< @return The (real parts of the) elements, column-major; char code units for char. */
    const std::vector<double>& imaginary() const;   /**< @return The imaginary parts, column-major; empty if real. */
    double scalar(double fallback = 0.0) const;     /**< @param[in] fallback   For an empty or non-numeric value. @return The first element. */

    /**
     * @return A column-major view of a 2-D numeric or logical array (real parts only), or InvalidArgument.
     *         The view borrows numbers() and is valid until this value is moved, assigned or destroyed.
     * @since 3.0.0
     */
    [[nodiscard]] Expected<MatrixView<const double>> matrixView() const&;

    /**
     * A view cannot outlive a temporary MATLAB value. Use toMatrix() to retain an independent copy.
     * @since 3.0.0
     */
    Expected<MatrixView<const double>> matrixView() const&& = delete;

    /**
     * @return An independent copy of matrixView(), preserving MATLAB's rows and columns, or InvalidArgument.
     * @since 3.0.0
     */
    [[nodiscard]] Expected<Matrix<double>> toMatrix() const;

    std::string text() const;                           /**< @return A char array as UTF-8, its rows one after another. */
    std::vector<std::string> textRows() const;          /**< @return The rows of a char matrix as UTF-8. */
    const std::vector<std::string>& fieldNames() const; /**< @return The fields of a struct, in MATLAB's order. */
    /**
     * @param[in] name    A field name.
     * @param[in] index   The element of a struct array (column-major).
     * @return The field of that element, or nullptr.
     */
    const MATLABValue* field(std::string_view name, std::size_t index = 0) const;
    const std::vector<MATLABValue>& cells() const; /**< @return The elements of a cell array, column-major. */

private:
    friend struct MATLABReader;
    friend struct MATLABv5Reader;
    MATLABClass m_class = MATLABClass::Double;
    std::string m_className = "double";
    std::vector<std::uint64_t> m_dims{0, 0};
    std::vector<double> m_real;
    std::vector<double> m_imag;
    bool m_sparse = false;
    std::vector<std::string> m_fieldNames;
    std::vector<std::vector<MATLABValue>> m_fields; // per field, per element
    std::vector<MATLABValue> m_cells;
};

//=============================================================================================================
/**
 * Whether @p path is a MATLAB v7.3 MAT-file: an HDF5 file after MATLAB's 512-byte header that names the version.
 *
 * @param[in] path   The file.
 *
 * @return True for a v7.3 MAT-file; false for other files, older MAT-files (v4 to v7) included.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT bool is_mat_v73(const std::filesystem::path& path);

/**
 * Reads the variables of a MATLAB v7.3 MAT-file (MATLAB's save -v7.3), as pymatreader and h5py see them.
 * Variables of classes MATLAB keeps as objects (string, table, classdef instances, function handles) are
 * MATLABClass::Unsupported values with their class name.
 *
 * @param[in] path   The MAT-file.
 *
 * @return The variables in the order of their names; Format for a file that is not a v7.3 MAT-file (older
 *         MAT-files give Unsupported).
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<std::vector<std::pair<std::string, MATLABValue>>> read_mat_v73(const std::filesystem::path& path);

/**
 * Reads the variables of a MAT-file of level 5, as MATLAB v5 to v7 save them (save -v6, -v7; the default before
 * v7.3) and scipy.io.loadmat reads them: data elements in either byte order, compressed variables (zlib, v7), numeric
 * arrays of every class, logical, char (UTF-16, UTF-8, UTF-32), sparse (read dense), struct (and struct arrays),
 * cell arrays; function handles and objects are MATLABClass::Unsupported values with their class name.
 *
 * @param[in] path   The MAT-file.
 *
 * @return The variables in the order of the file; Format for a file that is not a level 5 MAT-file (MAT v4
 *         included), Unsupported for a v7.3 MAT-file.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<std::vector<std::pair<std::string, MATLABValue>>> read_mat_v5(const std::filesystem::path& path);

/**
 * Reads the variables of a MAT-file of any version MATLAB writes since v5, as pymatreader.read_mat: read_mat_v73()
 * for v7.3 files (HDF5), read_mat_v5() for the others.
 *
 * @param[in] path   The MAT-file.
 *
 * @return The variables, or why the file cannot be read.
 *
 * @since 3.0.0
 */
IOSHARED_EXPORT Expected<std::vector<std::pair<std::string, MATLABValue>>> read_mat(const std::filesystem::path& path);

} // namespace mne

#endif // IO_MATLAB_MATLAB_FILE_H
