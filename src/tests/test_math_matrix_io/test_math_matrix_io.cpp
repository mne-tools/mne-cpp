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
#include <mne/math/interop/eigen.h>
#include <mne/math/mat_file.h>
#include <mne/math/interop/eigen_io.h>
#include <mne/math/matrix_io.h>
#include <mne/base/log.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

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
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Tests for the Eigen text matrix I/O (round trips, vectors, comments, malformed input) and the MAT-file writer.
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
    MatrixXd a(3, 4);
    a << 0.1, 2.0 / 3.0, -3.3e-12, 4.4,
        5.5, 6.6, 7.7, 8.8,
        9.9, 10.1, 11.2, 1e300;
    MNE_VERIFY(write_matrix(a, file("a.txt"), "three by four"));

    MatrixXd b;
    MNE_VERIFY(read_matrix(b, file("a.txt")));
    MNE_COMPARE(b.rows(), a.rows());
    MNE_COMPARE(b.cols(), a.cols());
    MNE_VERIFY(b == a); // shortest round-trip representation: bit-identical

    MatrixXf f = a.cast<float>().topLeftCorner(2, 2);
    MNE_VERIFY(write_matrix(f, file("f.txt")));
    MatrixXf g;
    MNE_VERIFY(read_matrix(g, file("f.txt")));
    MNE_VERIFY(g == f);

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
    MatrixXd m(2, 3);
    m << 1, 2, 3, 4, 5, 6;
    MNE_VERIFY(write_matrix(m.transpose(), file("t.txt"))); // any dense expression
    MatrixXd t;
    MNE_VERIFY(read_matrix(t, file("t.txt")));
    MNE_VERIFY(t == m.transpose());

    MNE_VERIFY(write_matrix(m, file("m.txt")));
    RowVectorXd firstRow;
    MNE_VERIFY(read_matrix(firstRow, file("m.txt")));
    MNE_VERIFY(firstRow == m.row(0));
    VectorXd firstCol;
    MNE_VERIFY(read_matrix(firstCol, file("m.txt")));
    MNE_VERIFY(firstCol == m.col(0));

    Eigen::Matrix<double, 2, 3> fixed;
    MNE_VERIFY(read_matrix(fixed, file("m.txt")));
    MNE_VERIFY(fixed == m);
    Matrix3d wrongSize = Matrix3d::Zero();
    MNE_VERIFY(!read_matrix(wrongSize, file("m.txt")));
    MNE_VERIFY(wrongSize.isZero());

    writeText("empty.txt", "");
    MatrixXd empty(2, 2);
    MNE_VERIFY(read_matrix(empty, file("empty.txt")));
    MNE_COMPARE(empty.size(), Index(0));
    VectorXd emptyVector(3);
    MNE_VERIFY(read_matrix(emptyVector, file("empty.txt")));
    MNE_COMPARE(emptyVector.size(), Index(0));
}

//=============================================================================================================

void TestMatrixIo::commentsAndBlankLinesAreSkipped()
{
    writeText("c.txt", "# header\n\n 1\t2  3 \n# middle\n4 5 6\n\n");
    MatrixXd c;
    MNE_VERIFY(read_matrix(c, file("c.txt")));
    MNE_COMPARE(c.rows(), Index(2));
    MNE_COMPARE(c.cols(), Index(3));
    MNE_COMPARE(c(1, 2), 6.0);

    std::istringstream text("0.5 -1e3\n2 3\n");
    Matrix2d fromStream;
    MNE_VERIFY(read_matrix(fromStream, text));
    MNE_COMPARE(fromStream(0, 1), -1000.0);
    std::istringstream ragged("1 2\n3\n");
    MNE_VERIFY(!read_matrix(c, ragged));
}

//=============================================================================================================

void TestMatrixIo::nonFiniteValuesRoundTrip()
{
    RowVector3d v(std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -1.5);
    MNE_VERIFY(write_matrix(v, file("nan.txt")));
    RowVectorXd w;
    MNE_VERIFY(read_matrix(w, file("nan.txt")));
    MNE_COMPARE(w.size(), Index(3));
    MNE_VERIFY(std::isnan(w(0)));
    MNE_VERIFY(std::isinf(w(1)) && w(1) > 0);
    MNE_COMPARE(w(2), -1.5);
}

//=============================================================================================================

void TestMatrixIo::malformedInputFails()
{
    MatrixXd untouched = MatrixXd::Ones(1, 1);
    MNE_VERIFY(!read_matrix(untouched, file("missing.txt")));

    writeText("ragged.txt", "1 2 3\n4 5\n");
    MNE_VERIFY(!read_matrix(untouched, file("ragged.txt")));

    writeText("text.txt", "1 2 x\n");
    MNE_VERIFY(!read_matrix(untouched, file("text.txt")));

    writeText("comma.txt", "1,5 2\n");
    MNE_VERIFY(!read_matrix(untouched, file("comma.txt")));

    MNE_VERIFY(untouched == MatrixXd::Ones(1, 1));
    MNE_VERIFY(!write_matrix(untouched, file("no_such_dir") / "out.txt"));
}

//=============================================================================================================

void TestMatrixIo::zeroCopyMaps()
{
    MatrixXd matrix = MatrixXd::Zero(3, 2);
    auto borrowed = interop::from_eigen(matrix);
    auto mapped = interop::to_eigen(borrowed);
    mapped(1, 1) = 7.0;
    MNE_VERIFY(mapped.data() == matrix.data());
    MNE_COMPARE(matrix(1, 1), 7.0);
    auto strided = matrix.topRows(2);
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, static_cast<void>(interop::from_eigen(strided)));
    Eigen::Matrix<double, 2, 2, Eigen::RowMajor> rowMajor;
    MNE_VERIFY_THROWS_EXCEPTION(std::invalid_argument, static_cast<void>(interop::from_eigen(rowMajor)));
    mne::SparseMatrix<double> sparse(3, {1.0, 2.0}, {0, 2}, {0, 1, 1, 2});
    const auto sparseMap = interop::to_eigen(sparse);
    sparse.values()[1] = 9.0;
    MNE_COMPARE(sparseMap.coeff(2, 2), 9.0);
    MNE_COMPARE(sparseMap.coeff(2, 1), 0.0);
}

//=============================================================================================================

void TestMatrixIo::matFileLayout()
{
    MatrixXd x(2, 3);
    x << 1, 2, 3, 4, 5, 6;
    MatrixXd times(1, 2);
    times << 0.5, -0.25;
    MNE_VERIFY(write_mat_file(file("out.mat"), "test", {{"x", interop::from_eigen(x)}, {"times_long", interop::from_eigen(times)}}));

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
