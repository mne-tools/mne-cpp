//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     linalg.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     July 2012
 * @brief    Static linear-algebra helpers: SVD-based conditioning, block-diagonal assembly, sorted index pairs.
 *
 * Dense inputs borrow contiguous, column-major storage. Sparse results own their compressed columns.
 * Numerical decompositions are compiled into the library rather than instantiated by each caller.
 */

#ifndef LINALG_H
#define LINALG_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "math_global.h"
#include "matrix.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Native linear-algebra helpers for signal processing and the forward and inverse solvers.
 *
 * @snippet ex_math/main.cpp linalg_usage
 */
class MATHSHARED_EXPORT Linalg
{
public:
    typedef std::pair<int, int> IdxIntValue; /**< Typedef of a pair of ints. */

    //=========================================================================================================
    /**
     * Destroys the Linalg object.
     */
    ~Linalg() = default;

    //=========================================================================================================
    /**
     * Compute the three Cartesian components of a vector together.
     *
     * @param[in] vec    Input row vector [ x1 y1 z1 ... x_n y_n z_n ].
     *
     * @return Output vector [x1^2+y1^2+z1^2 ... x_n^2+y_n^2+z_n^2 ].
     */
    static Vector<double> combine_xyz(VectorView<const double> vec);

    //=========================================================================================================
    /**
     * Returns the condition number of a given matrix.
     *
     * @param[in] A      Matrix to compute the condition number from.
     * @param[out] s     Singular values of A.
     *
     * @return the condition number.
     */
    static double getConditionNumber(MatrixView<const double> A, Vector<double>& s);

    //=========================================================================================================
    /**
     * Returns the condition slope of a given matrix.
     *
     * @param[in] A      Matrix to compute the condition number from.
     * @param[out] s     Singular values of A.
     *
     * @return the condition slope.
     */
    static double getConditionSlope(MatrixView<const double> A, Vector<double>& s);

    //=========================================================================================================
    /**
     * Returns the whitener of a given matrix.
     *
     * @param[in] A         Matrix to compute the whitener from.
     * @param[in] pca       Perform a PCA.
     * @param[in] ch_type   Channel type string.
     * @param[out] eig      Eigenvalues.
     * @param[out] eigvec   Eigenvectors (transposed).
     */
    static void get_whitener(MatrixView<const double> A, bool pca, const std::string& ch_type, Vector<double>& eig, Matrix<double>& eigvec);

    //=========================================================================================================
    /**
     * Find the intersection of two vectors.
     *
     * @param[in] v1         Input vector 1.
     * @param[in] v2         Input vector 2.
     * @param[out] idx_sel   Index of intersection based on v1.
     *
     * @return Matches from v2 ordered by their first index in v1, retaining repeated queries.
     */
    static Vector<int> intersect(VectorView<const int> v1, VectorView<const int> v2, Vector<int>& idx_sel);

    //=========================================================================================================
    /**
     * Make a sparse block diagonal matrix.
     *
     * Returns a sparse block diagonal, diagonalized from the elements in "A". "A" is ma x na, comprising
     * bdn=(na/"n") blocks of submatrices. Each submatrix is ma x "n", and these submatrices are placed down
     * the diagonal of the matrix.
     *
     * @param[in] A Matrix which should be diagonalized.
     * @param[in] n Columns of the submatrices.
     *
     * @return A sparse block diagonal, diagonalized from the elements in "A".
     */
    static SparseMatrix<double> make_block_diag(MatrixView<const double> A, std::int32_t n);

    //=========================================================================================================
    /**
     * Compute the Moore-Penrose pseudoinverse using the compiled SVD backend. Singular values at or below
     * machine epsilon times the larger dimension times the largest singular value are discarded.
     *
     * @param[in] a   Finite, column-major matrix.
     * @return The pseudoinverse with the dimensions reversed, including for empty inputs.
     * @throws std::runtime_error if the decomposition fails.
     * @since 3.0.0
     */
    [[nodiscard]] static Matrix<double> pinv(MatrixView<const double> a);

    //=========================================================================================================
    /**
     * Returns the rank of a matrix A.
     *
     * @param[in] A      Matrix to get the rank from.
     * @param[in] tol    Relative threshold: biggest singular value multiplied with tol is smallest singular value considered non-zero.
     *
     * @return rank of matrix A.
     */
    static std::int32_t rank(MatrixView<const double> A, double tol = 1e-8);

    //=========================================================================================================
    /**
     * Result of thin_svd(): A = U * diag(singularValues) * V^T.
     *
     * @since 3.0.0
     */
    struct ThinSvd
    {
        Vector<double> singularValues; /**< min(rows, cols) singular values in descending order. */
        Matrix<double> U;              /**< Left singular vectors, rows x min(rows, cols). */
        Matrix<double> V;              /**< Right singular vectors, cols x min(rows, cols). */
    };

    //=========================================================================================================
    /**
     * Thin singular value decomposition that uses all cores for strongly rectangular matrices, such as
     * whitened lead fields with a few hundred channels and tens of thousands of sources.
     *
     * The long dimension is split into blocks that are QR-factorised in parallel (tall-skinny QR); the stacked
     * triangular factors are reduced by a second QR, whose small square factor goes to a divide-and-conquer SVD.
     * Every step is Householder based, so the result is as accurate as a direct divide-and-conquer SVD; only the
     * signs of singular vector pairs may differ. Nearly square or small matrices use the direct SVD. The number of
     * blocks does not depend on the number of cores, so every machine computes the same result.
     *
     * @param[in] A   Matrix to decompose.
     *
     * @return The singular values and vectors.
     *
     * @since 3.0.0
     */
    static ThinSvd thin_svd(MatrixView<const double> A);

    //=========================================================================================================
    /**
     * Matrix product A * B computed on all cores, by splitting B into a fixed number of column blocks, so the
     * result does not depend on the number of cores.
     *
     * @param[in] A   Left factor.
     * @param[in] B   Right factor; A.cols() must equal B.rows().
     *
     * @return The product A * B.
     *
     * @since 3.0.0
     */
    static Matrix<double> parallel_product(MatrixView<const double> A, MatrixView<const double> B);

    //=========================================================================================================
    /**
     * The symmetric product A * A^T computed on all cores, for a wide A such as a weighted lead field with a few
     * hundred channels and tens of thousands of sources: the columns of A are split into a fixed number of blocks
     * whose symmetric rank updates (half the work of a general product) are summed in a fixed order, so the result
     * does not depend on the number of cores.
     *
     * @param[in] A   The factor.
     *
     * @return A * A^T, symmetric.
     *
     * @since 3.0.0
     */
    static Matrix<double> parallel_gram(MatrixView<const double> A);

    //=========================================================================================================
    /**
     * Sorts a vector (ascending order) in place and returns the track of the original indices.
     *
     * @param[in, out] v     Vector to sort; it's sorted in place.
     * @param[in] desc       If true its sorted in a descending order, otherwise ascending (default = true).
     *
     * @return Vector of the original indices in the new order.
     */
    template<typename T>
    static Vector<int> sort(VectorView<T> v, bool desc = true);

    //=========================================================================================================
    /**
     * Sorts a vector and a corresponding matrix in place and returns the track of the original indices.
     * The matrix is sorted along the columns using the vector values for comparison.
     *
     * @param[in, out] v_prime   Vector to sort (sorted in place).
     * @param[in, out] mat       Matrix to sort (sorted in place).
     * @param[in] desc           If true its sorted in a descending order, otherwise ascending (default = true).
     *
     * @return Vector of the original indices in the new order.
     */
    template<typename T>
    static Vector<int> sort(VectorView<T> v_prime, MatrixView<T> mat, bool desc = true);

    //=========================================================================================================
    /**
     * Sort rows in ascending order.
     *
     * @param[in] A          Triplet vector to sort.
     * @param[in] column     Sorts the triplet vector based on the column specified.
     *
     * @return Sorted copy of the triplet vector.
     */
    template<typename T>
    static std::vector<T> sortrows(const std::vector<T>& A, std::int32_t column = 0);

    //=========================================================================================================
    /**
     * Compares two index-value-pairs (greater-than).
     *
     * @param[in] lhs    Left index-value pair.
     * @param[in] rhs    Right index-value pair.
     * @return True if the value of lhs is greater than the value of rhs.
     */
    template<typename T>
    static inline bool compareIdxValuePairBiggerThan(const std::pair<int, T>& lhs,
                                                     const std::pair<int, T>& rhs);

    //=========================================================================================================
    /**
     * Compares two index-value-pairs (less-than).
     *
     * @param[in] lhs    Left index-value pair.
     * @param[in] rhs    Right index-value pair.
     * @return True if the value of lhs is less than the value of rhs.
     */
    template<typename T>
    static inline bool compareIdxValuePairSmallerThan(const std::pair<int, T>& lhs,
                                                      const std::pair<int, T>& rhs);

    //=========================================================================================================
    /**
     * Compares triplet first entry (row).
     *
     * @param[in] lhs    Left triplet.
     * @param[in] rhs    Right triplet.
     * @return True if the row index of lhs is less than that of rhs.
     */
    template<typename T>
    static inline bool compareTripletFirstEntry(const T& lhs, const T& rhs);

    //=========================================================================================================
    /**
     * Compares triplet second entry (column).
     *
     * @param[in] lhs    Left triplet.
     * @param[in] rhs    Right triplet.
     * @return True if the column index of lhs is less than that of rhs.
     */
    template<typename T>
    static inline bool compareTripletSecondEntry(const T& lhs, const T& rhs);
};

//=============================================================================================================
// INLINE & TEMPLATE DEFINITIONS
//=============================================================================================================

template<typename T>
Vector<int> Linalg::sort(VectorView<T> v, bool desc)
{
    if (!std::in_range<int>(v.size())) {
        throw std::length_error("Sort indices exceed the supported range");
    }
    std::vector<std::pair<int, T>> order;
    order.reserve(v.size());
    for (std::size_t i = 0; i < v.size(); ++i) {
        order.emplace_back(static_cast<int>(i), v[i]);
    }
    std::sort(order.begin(), order.end(), desc ? compareIdxValuePairBiggerThan<T> : compareIdxValuePairSmallerThan<T>);
    Vector<int> indices(v.size());
    for (std::size_t i = 0; i < v.size(); ++i) {
        indices[i] = order[i].first;
        v[i] = order[i].second;
    }
    return indices;
}

//=============================================================================================================

template<typename T>
Vector<int> Linalg::sort(VectorView<T> v_prime, MatrixView<T> mat, bool desc)
{
    if (v_prime.size() != mat.extent(1)) {
        throw std::invalid_argument("Expected one sorting key per column");
    }
    auto indices = sort<T>(v_prime, desc);
    if (!mat.empty()) {
        const auto rows = mat.extent(0);
        std::vector<T> copy(mat.data_handle(), mat.data_handle() + mat.size());
        for (std::size_t col = 0; col < indices.size(); ++col) {
            std::copy_n(copy.data() + static_cast<std::size_t>(indices[col]) * rows, rows, mat.data_handle() + col * rows);
        }
    }
    return indices;
}

//=============================================================================================================

template<typename T>
std::vector<T> Linalg::sortrows(const std::vector<T>& A, std::int32_t column)
{
    auto p_ASorted = A;

    if (column == 0)
        std::sort(p_ASorted.begin(), p_ASorted.end(), Linalg::compareTripletFirstEntry<T>);
    if (column == 1)
        std::sort(p_ASorted.begin(), p_ASorted.end(), Linalg::compareTripletSecondEntry<T>);

    return p_ASorted;
}

//=============================================================================================================

template<typename T>
inline bool Linalg::compareIdxValuePairBiggerThan(const std::pair<int, T>& lhs,
                                                  const std::pair<int, T>& rhs)
{
    return lhs.second > rhs.second;
}

//=============================================================================================================

template<typename T>
inline bool Linalg::compareIdxValuePairSmallerThan(const std::pair<int, T>& lhs,
                                                   const std::pair<int, T>& rhs)
{
    return lhs.second < rhs.second;
}

//=============================================================================================================

template<typename T>
inline bool Linalg::compareTripletFirstEntry(const T& lhs, const T& rhs)
{
    return lhs.row() < rhs.row();
}

//=============================================================================================================

template<typename T>
inline bool Linalg::compareTripletSecondEntry(const T& lhs, const T& rhs)
{
    return lhs.col() < rhs.col();
}

//=============================================================================================================

} // NAMESPACE

#endif // LINALG_H
