//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     matrix_io.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ricky <rickytjen@yahoo.com>;
 *           liminsun <liminsun@nmr.mgh.harvard.edu>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>
 * @since    0.1.0
 * @date     March 2013
 * @brief    Dense numeric matrices to and from whitespace-separated text.
 *
 * @ref mne::write_matrix and @ref mne::read_matrix round-trip any
 * dense real matrix through plain text, one row per line, so
 * intermediate results can be compared with NumPy (@c numpy.loadtxt and
 * @c numpy.savetxt read and write the same layout) and reference data can be
 * checked into a test-data repository. Values are written with enough digits
 * to read back bit-identical; lines containing @c # are comments.
 *
 * @snippet ex_math/main.cpp matrix_io_usage
 */

#ifndef MATH_MATRIX_IO_H
#define MATH_MATRIX_IO_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "matrix.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <iosfwd>
#include <string_view>

namespace mne
{
/** Supported scalar types for NumPy-compatible text I/O. @since 3.0.0 */
template<typename T>
concept TextScalar = std::same_as<T, double> || std::same_as<T, float> || std::same_as<T, int>;

/**
 * Write one row per line with optional comment header, preserving round-trip precision.
 *
 * @param[in] matrix Values to serialize.
 * @param[in] path Destination file, overwritten if present.
 * @param[in] description Optional description for the comment header.
 * @return True if the file was written successfully.
 * @since 3.0.0
 */
template<TextScalar T>
bool MATHSHARED_EXPORT write_matrix(MatrixView<const T> matrix, const std::filesystem::path& path, std::string_view description = {});

template<TextScalar T>
bool write_matrix(MatrixView<T> matrix, const std::filesystem::path& path, std::string_view description = {})
{
    return write_matrix(MatrixView<const T>(matrix), path, description);
}

/**
 * Read a rectangular numeric table, skipping blank and comment lines. Failure leaves out unchanged.
 *
 * @param[out] out Resized destination.
 * @param[in] path Input file.
 * @return True if the file was read and parsed.
 * @since 3.0.0
 */
template<TextScalar T>
bool MATHSHARED_EXPORT read_matrix(Matrix<T>& out, const std::filesystem::path& path);

/**
 * Read the same layout from a stream. Failure leaves out unchanged.
 *
 * @param[out] out Resized destination.
 * @param[in] stream Input stream.
 * @return True if the stream was read and parsed.
 * @since 3.0.0
 */
template<TextScalar T>
bool MATHSHARED_EXPORT read_matrix(Matrix<T>& out, std::istream& stream);
} // namespace mne

#endif // MATH_MATRIX_IO_H
