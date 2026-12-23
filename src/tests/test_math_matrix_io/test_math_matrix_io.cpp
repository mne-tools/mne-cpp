//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_math_matrix_io.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Tests for mne::write_matrix and mne::read_matrix.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/math/mat_file.h>
#include <mne/math/matrix_io.h>
#include <mne/base/log.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <span>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
/**
 * @brief Tests for native text matrix I/O (round trips, vectors, comments, malformed input) and the MAT-file writer.
 */
class TestMatrixIo
{
public:
    void initTestCase();
    void roundTripIsExact();
    void vectorsAndExpressions();
    void commentsAndBlankLinesAreSkipped();
    void nonFiniteValuesRoundTrip();
    void malformedInputFails();
    void zeroCopyMaps();
    void matFileLayout();
    void matFileErrors();

private:
    std::filesystem::path file(const std::string& name) const;
    void writeText(const std::string& name, const std::string& text) const;

    mne::TemporaryDirectory m_tempDir{"test_math_matrix_io"};
};

//=============================================================================================================

std::filesystem::path TestMatrixIo::file(const std::string& name) const
{
    return m_tempDir.file_path(name);
}

//=============================================================================================================

void TestMatrixIo::writeText(const std::string& name, const std::string& text) const
{
    std::ofstream(file(name)) << text;
}

//=============================================================================================================

void TestMatrixIo::initTestCase()
{
    MNE_VERIFY(m_tempDir.is_valid());
}

//=============================================================================================================

void TestMatrixIo::roundTripIsExact()
{
    const double values[]{0.1, 5.5, 9.9, 2.0 / 3.0, 6.6, 10.1, -3.3e-12, 7.7, 11.2, 4.4, 8.8, 1e300};
    const MatrixView<const double> a(values, 3, 4);
    MNE_VERIFY(write_matrix(a, file("a.txt"), "three by four"));

    Matrix<double> b;
    MNE_VERIFY(read_matrix(b, file("a.txt")));
    MNE_COMPARE(b.extent(0), a.extent(0));
    MNE_COMPARE(b.extent(1), a.extent(1));
    MNE_VERIFY(std::memcmp(b.data_handle(), values, sizeof values) == 0);

    Matrix<float> f(2, 2);
    for (std::size_t j = 0; j < 2; ++j) {
        for (std::size_t i = 0; i < 2; ++i) {
            f[i, j] = static_cast<float>(a[i, j]);
        }
    }
    MNE_VERIFY(write_matrix(f.view(), file("f.txt")));
    Matrix<float> g;
    MNE_VERIFY(read_matrix(g, file("f.txt")));
    MNE_VERIFY(g.extent(0) == 2 && g.extent(1) == 2);
    MNE_VERIFY(std::memcmp(g.data_handle(), f.data_handle(), f.size() * sizeof(float)) == 0);

    mne::Matrix<int> native(2, 3);
    native[1, 0] = 3;
    native[0, 2] = -8;
    MNE_VERIFY(write_matrix(native.view(), file("native.txt")));
    mne::Matrix<int> restored;
    MNE_VERIFY(read_matrix(restored, file("native.txt")));
    MNE_VERIFY(restored.extent(0) == 2 && restored.extent(1) == 3);
    MNE_VERIFY((restored[1, 0] == 3 && restored[0, 2] == -8));
    std::istringstream broken("1 2\n3\n");
    MNE_VERIFY(!read_matrix(restored, broken));
    MNE_VERIFY((restored[1, 0] == 3 && restored[0, 2] == -8));
}

//=============================================================================================================

void TestMatrixIo::vectorsAndExpressions()
{
    Matrix<double> m(2, 3);
    const double values[]{1, 4, 2, 5, 3, 6};
    std::ranges::copy(values, m.data_handle());
    const auto transposed = m.transpose();
    MNE_VERIFY(write_matrix(transposed.view(), file("t.txt")));
    Matrix<double> t;
    MNE_VERIFY(read_matrix(t, file("t.txt")));
    MNE_VERIFY(t.extent(0) == 3 && t.extent(1) == 2);
    for (std::size_t j = 0; j < 2; ++j) {
        for (std::size_t i = 0; i < 3; ++i) {
            MNE_COMPARE((t[i, j]), (m[j, i]));
        }
    }

    // The first row is contiguous in the transpose, the first column in the original.
    MNE_VERIFY(write_matrix(MatrixView<const double>(transposed.data_handle(), 1, 3), file("row.txt")));
    Matrix<double> firstRow;
    MNE_VERIFY(read_matrix(firstRow, file("row.txt")));
    MNE_VERIFY(firstRow.extent(0) == 1 && firstRow.extent(1) == 3);
    for (std::size_t j = 0; j < 3; ++j) {
        MNE_COMPARE((firstRow[0, j]), (m[0, j]));
    }
    MNE_VERIFY(write_matrix(MatrixView<const double>(m.data_handle(), 2, 1), file("column.txt")));
    Matrix<double> firstCol;
    MNE_VERIFY(read_matrix(firstCol, file("column.txt")));
    MNE_VERIFY(firstCol.extent(0) == 2 && firstCol.extent(1) == 1);
    for (std::size_t i = 0; i < 2; ++i) {
        MNE_COMPARE((firstCol[i, 0]), (m[i, 0]));
    }

    MNE_VERIFY(write_matrix(m.view(), file("m.txt")));
    Matrix<double> parsed;
    MNE_VERIFY(read_matrix(parsed, file("m.txt")));
    const auto storage = std::span(parsed.data_handle(), parsed.size());
    const auto fixed = mne::checked_matrix_view(storage, 2, 3, 1, 2);
    MNE_VERIFY(fixed && std::ranges::equal(storage, values));
    MNE_VERIFY(!mne::checked_matrix_view(storage, 3, 3, 1, 3));
    MNE_VERIFY(std::ranges::equal(storage, values));

    writeText("empty.txt", "");
    Matrix<double> empty(2, 2);
    MNE_VERIFY(read_matrix(empty, file("empty.txt")));
    MNE_COMPARE(empty.size(), std::size_t{0});
    Matrix<double> emptyVector(3, 1);
    MNE_VERIFY(read_matrix(emptyVector, file("empty.txt")));
    MNE_COMPARE(emptyVector.size(), std::size_t{0});
}

//=============================================================================================================

void TestMatrixIo::commentsAndBlankLinesAreSkipped()
{
    writeText("c.txt", "# header\n\n 1\t2  3 \n# middle\n4 5 6\n\n");
    Matrix<double> c;
    MNE_VERIFY(read_matrix(c, file("c.txt")));
    MNE_COMPARE(c.extent(0), std::size_t{2});
    MNE_COMPARE(c.extent(1), std::size_t{3});
    MNE_COMPARE((c[1, 2]), 6.0);

    std::istringstream text("0.5 -1e3\n2 3\n");
    Matrix<double> fromStream;
    MNE_VERIFY(read_matrix(fromStream, text));
    MNE_VERIFY(fromStream.extent(0) == 2 && fromStream.extent(1) == 2);
    MNE_COMPARE((fromStream[0, 1]), -1000.0);
    std::istringstream ragged("1 2\n3\n");
    MNE_VERIFY(!read_matrix(c, ragged));
}

//=============================================================================================================

void TestMatrixIo::nonFiniteValuesRoundTrip()
{
    const double values[]{std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -1.5};
    MNE_VERIFY(write_matrix(MatrixView<const double>(values, 1, 3), file("nan.txt")));
    Matrix<double> w;
    MNE_VERIFY(read_matrix(w, file("nan.txt")));
    MNE_VERIFY(w.extent(0) == 1 && w.extent(1) == 3);
    MNE_VERIFY(std::isnan(w[0, 0]));
    MNE_VERIFY((std::isinf(w[0, 1]) && w[0, 1] > 0));
    MNE_COMPARE((w[0, 2]), -1.5);
}

//=============================================================================================================

void TestMatrixIo::malformedInputFails()
{
    Matrix<double> untouched(1, 1);
    untouched[0, 0] = 1;
    MNE_VERIFY(!read_matrix(untouched, file("missing.txt")));

    writeText("ragged.txt", "1 2 3\n4 5\n");
    MNE_VERIFY(!read_matrix(untouched, file("ragged.txt")));

    writeText("text.txt", "1 2 x\n");
    MNE_VERIFY(!read_matrix(untouched, file("text.txt")));

    writeText("comma.txt", "1,5 2\n");
    MNE_VERIFY(!read_matrix(untouched, file("comma.txt")));

    MNE_VERIFY((untouched.extent(0) == 1 && untouched.extent(1) == 1 && untouched[0, 0] == 1));
    MNE_VERIFY(!write_matrix(untouched.view(), file("no_such_dir") / "out.txt"));
}

//=============================================================================================================

void TestMatrixIo::zeroCopyMaps()
{
    Matrix<double> matrix(3, 2);
    const auto storage = std::span(matrix.data_handle(), matrix.size());
    const auto mapped = mne::checked_matrix_view(storage, 3, 2, 1, 3);
    MNE_VERIFY(mapped && mapped->data_handle() == matrix.data_handle());
    (*mapped)[1, 1] = 7.0;
    MNE_COMPARE((matrix[1, 1]), 7.0);
    MNE_VERIFY(!mne::checked_matrix_view(storage, 2, 2, 1, 3)); // padded columns
    MNE_VERIFY(!mne::checked_matrix_view(storage, 2, 2, 2, 1)); // row major
    SparseMatrix<double> sparse(3, {1.0, 2.0}, {0, 2}, {0, 1, 1, 2});
    const auto values = sparse.values();
    const auto starts = sparse.outer_starts();
    sparse.values()[1] = 9.0;
    MNE_COMPARE(sparse.inner_indices()[starts[2]], 2);
    MNE_COMPARE(values[starts[2]], 9.0);
    MNE_COMPARE(starts[1], starts[2]); // empty column
}

//=============================================================================================================

void TestMatrixIo::matFileLayout()
{
    const double x[]{1, 4, 2, 5, 3, 6};
    const double times[]{0.5, -0.25};
    MNE_VERIFY(write_mat_file(file("out.mat"), "test", {{"x", MatrixView<const double>(x, 2, 3)}, {"times_long", MatrixView<const double>(times, 1, 2)}}));

    std::ifstream in(file("out.mat"), std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    // Header 128, 'x' 8 + 96 (short name packed into its tag), 'times_long' 8 + 80 (name padded to 16)
    MNE_COMPARE(bytes.size(), std::size_t{320});
    MNE_VERIFY(bytes.starts_with("MATLAB 5.0 MAT-file, created by test "));
    MNE_COMPARE(bytes.substr(124, 4), std::string("\x00\x01IM", 4));

    auto u32 = [&](std::size_t at) {
        std::uint32_t v = 0;
        for (int i = 3; i >= 0; --i) {
            v = (v << 8) | static_cast<unsigned char>(bytes[at + static_cast<std::size_t>(i)]);
        }
        return v;
    };
    auto f64 = [&](std::size_t at) {
        std::uint64_t v = 0;
        for (int i = 7; i >= 0; --i) {
            v = (v << 8) | static_cast<unsigned char>(bytes[at + static_cast<std::size_t>(i)]);
        }
        double d = 0.0;
        std::memcpy(&d, &v, sizeof d);
        return d;
    };
    MNE_COMPARE(u32(128), 14u);             // miMATRIX
    MNE_COMPARE(u32(132), 96u);             // payload
    MNE_COMPARE(u32(144), 6u);              // mxDOUBLE_CLASS
    MNE_COMPARE(u32(160), 2u);              // rows
    MNE_COMPARE(u32(164), 3u);              // cols
    MNE_COMPARE(u32(168), (1u << 16) | 1u); // small miINT8 element of 1 byte
    MNE_COMPARE(bytes[172], 'x');
    MNE_COMPARE(u32(176), 9u); // miDOUBLE
    MNE_COMPARE(u32(180), 48u);
    const double columnMajor[] = {1, 4, 2, 5, 3, 6};
    for (std::size_t i = 0; i < 6; ++i) {
        MNE_COMPARE(f64(184 + 8 * i), columnMajor[i]);
    }
    MNE_COMPARE(u32(232), 14u);
    MNE_COMPARE(u32(236), 80u);
    MNE_COMPARE(u32(272), 1u); // miINT8 with a full tag
    MNE_COMPARE(u32(276), 10u);
    MNE_COMPARE(bytes.substr(280, 10), std::string("times_long"));
    MNE_COMPARE(f64(304), 0.5);
    MNE_COMPARE(f64(312), -0.25);
}

//=============================================================================================================

void TestMatrixIo::matFileErrors()
{
    const double scalar = 1.0;
    const MatrixView<const double> one(&scalar, 1, 1);
    const auto unnamed = write_mat_file(file("unnamed.mat"), "test", {{"", one}});
    MNE_VERIFY(!unnamed);
    MNE_VERIFY(unnamed.error().code == ErrorCode::Format);
    const auto unwritable = write_mat_file(file("no_such_dir") / "out.mat", "test", {{"one", one}});
    MNE_VERIFY(!unwritable);
    MNE_VERIFY(unwritable.error().code == ErrorCode::Io);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMatrixIo, MNE_TEST(roundTripIsExact), MNE_TEST(vectorsAndExpressions), MNE_TEST(commentsAndBlankLinesAreSkipped), MNE_TEST(nonFiniteValuesRoundTrip), MNE_TEST(malformedInputFails), MNE_TEST(zeroCopyMaps), MNE_TEST(matFileLayout), MNE_TEST(matFileErrors))
