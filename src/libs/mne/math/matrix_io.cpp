//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     matrix_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ricky <rickytjen@yahoo.com>;
 *           liminsun <liminsun@nmr.mgh.harvard.edu>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>
 * @since    0.1.0
 * @date     March 2013
 * @brief    Compiled whitespace-separated matrix reader and writer.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "matrix_io.h"
#include <mne/base/log.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cctype>
#include <charconv>
#include <cstddef>
#include <fstream>
#include <istream>
#include <string>
#include <utility>
#include <vector>

namespace mne
{
template<TextScalar T>
bool write_matrix(MatrixView<const T> matrix, const std::filesystem::path& path, std::string_view description)
{
    std::ofstream file(path, std::ios::binary);
    if (!file) {
        mne::Log::warning("write_matrix: cannot open {} for writing", path.string());
        return false;
    }
    if (!description.empty()) {
        file << "# Dimensions (rows x cols): " << matrix.extent(0) << " x " << matrix.extent(1) << "\n";
        file << "# Description: " << description << "\n";
    }
    std::string line;
    std::array<char, 64> buffer{};
    for (std::size_t row = 0; row < matrix.extent(0); ++row) {
        line.clear();
        for (std::size_t col = 0; col < matrix.extent(1); ++col) {
            if (col > 0) {
                line += ' ';
            }
            // Shortest representation that reads back to the identical value
            const auto result = std::to_chars(buffer.data(), buffer.data() + buffer.size(), matrix[row, col]);
            line.append(buffer.data(), result.ptr);
        }
        line += '\n';
        file << line;
    }
    return static_cast<bool>(file);
}

//=============================================================================================================

namespace
{
template<TextScalar Scalar>
bool parse_matrix(Matrix<Scalar>& out, std::istream& file, std::string_view source)
{
    std::vector<Scalar> values;
    std::size_t rows = 0;
    std::size_t cols = 0;
    std::string line;
    while (std::getline(file, line)) {
        if (line.find('#') != std::string::npos) {
            continue;
        }
        std::size_t count = 0;
        const char* pos = line.data();
        const char* const end = line.data() + line.size();
        while (true) {
            while (pos != end && std::isspace(static_cast<unsigned char>(*pos))) {
                ++pos;
            }
            if (pos == end) {
                break;
            }
            Scalar value{};
            const auto [next, ec] = std::from_chars(pos, end, value);
            if (ec != std::errc{} || (next != end && !std::isspace(static_cast<unsigned char>(*next)))) {
                mne::Log::warning("read_matrix: non-numeric value in row {} of {}", rows + 1, source);
                return false;
            }
            values.push_back(value);
            ++count;
            pos = next;
        }
        if (count == 0) {
            continue;
        }
        if (rows > 0 && count != cols) {
            mne::Log::warning("read_matrix: row {} of {} has {} values, expected {}", rows + 1, source, count, cols);
            return false;
        }
        cols = count;
        ++rows;
    }

    if (file.bad() || (file.fail() && !file.eof())) {
        return false;
    }
    Matrix<Scalar> result(rows, cols);
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t c = 0; c < cols; ++c) {
            result[r, c] = values[r * cols + c];
        }
    }
    out = std::move(result);
    return true;
}
} // namespace

template<TextScalar T>
bool read_matrix(Matrix<T>& out, const std::filesystem::path& path)
{
    std::ifstream file(path);
    if (!file) {
        mne::Log::warning("read_matrix: cannot open {}", path.string());
        return false;
    }
    return parse_matrix(out, file, path.string());
}

template<TextScalar T>
bool read_matrix(Matrix<T>& out, std::istream& stream)
{
    return parse_matrix(out, stream, "stream");
}

template bool write_matrix(MatrixView<const float>, const std::filesystem::path&, std::string_view);
template bool read_matrix(Matrix<float>&, const std::filesystem::path&);
template bool read_matrix(Matrix<float>&, std::istream&);
template bool write_matrix(MatrixView<const double>, const std::filesystem::path&, std::string_view);
template bool read_matrix(Matrix<double>&, const std::filesystem::path&);
template bool read_matrix(Matrix<double>&, std::istream&);
template bool write_matrix(MatrixView<const int>, const std::filesystem::path&, std::string_view);
template bool read_matrix(Matrix<int>&, const std::filesystem::path&);
template bool read_matrix(Matrix<int>&, std::istream&);
} // namespace mne
