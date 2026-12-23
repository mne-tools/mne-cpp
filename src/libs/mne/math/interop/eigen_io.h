//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eigen_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Optional text I/O overloads for applications that use Eigen.
 */

#ifndef INTEROP_EIGEN_IO_H
#define INTEROP_EIGEN_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "eigen.h"
#include <mne/math/matrix_io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <istream>
#include <string_view>
#include <utility>

namespace mne
{
/**
 * Write a dense expression. Contiguous columns are borrowed; other expressions are evaluated for serialization.
 *
 * @param[in] matrix Values to serialize.
 * @param[in] path Destination file, overwritten if present.
 * @param[in] description Optional description for the comment header.
 * @return True if the file was written successfully.
 * @since 3.0.0
 */
template<typename Derived>
bool write_matrix(const Eigen::DenseBase<Derived>& matrix, const std::filesystem::path& path, std::string_view description = {})
{
    if constexpr (!Derived::IsRowMajor && (Derived::Flags & Eigen::DirectAccessBit) != 0) {
        const auto& dense = matrix.derived();
        if (dense.innerStride() == 1 && dense.outerStride() == dense.rows()) {
            return write_matrix(interop::from_eigen(dense), path, description);
        }
    }
    const Eigen::Matrix<typename Derived::Scalar, Eigen::Dynamic, Eigen::Dynamic, Eigen::ColMajor> evaluated(matrix.derived());
    return write_matrix(interop::from_eigen(evaluated), path, description);
}

/**
 * Read into a fixed or dynamic matrix. Vector targets keep the first row or column, respectively.
 *
 * @param[out] out Destination, unchanged on failure.
 * @param[in] source Text file path or input stream.
 * @return True if the data could be read and fit the destination.
 * @since 3.0.0
 */
template<typename T, int Rows, int Cols, int Options, int MaxRows, int MaxCols, typename Source>
bool read_matrix(Eigen::Matrix<T, Rows, Cols, Options, MaxRows, MaxCols>& out, Source&& source)
{
    Matrix<T> parsed;
    if (!read_matrix(parsed, std::forward<Source>(source))) {
        return false;
    }
    const auto data = interop::to_eigen(parsed.view());
    const Eigen::Index rows = Rows == 1 ? 1 : data.rows();
    const Eigen::Index cols = Cols == 1 && Rows != 1 ? 1 : data.cols();
    if ((Rows != Eigen::Dynamic && rows != Rows) || (Cols != Eigen::Dynamic && cols != Cols) ||
        (MaxRows != Eigen::Dynamic && rows > MaxRows) || (MaxCols != Eigen::Dynamic && cols > MaxCols)) {
        return false;
    }
    out.resize(rows, cols);
    if (out.size()) {
        out = data.topLeftCorner(rows, cols);
    }
    return true;
}
} // namespace mne

#endif // INTEROP_EIGEN_IO_H
