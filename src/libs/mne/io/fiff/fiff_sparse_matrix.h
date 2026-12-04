//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     fiff_sparse_matrix.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     January 2017
 * @brief    FIFF sparse matrix: column / row-compressed sparse storage backed by Eigen::SparseMatrix.
 *
 * The FIFF matrix tag format supports three storage modes encoded in the
 * type word (see @ref fiff_tag.h): dense, column-compressed sparse
 * (@c MATRIX_CODING_CCS) and row-compressed sparse (@c MATRIX_CODING_RCS).
 * @ref mne::FIFFSparseMatrix is the in-memory representation of the two sparse
 * forms. It owns the value array, the index array and the pointer array
 * in the layout the FIFF stream produced, and exposes a conversion to
 * @c Eigen::SparseMatrix so downstream linear-algebra code can operate
 * on it directly. This is what backs large sparse blocks such as the
 * source-space adjacency, the SourceSpace patch matrices and the
 * volume-source-space neighbourhood matrices.
 */

#ifndef IO_FIFF_SPARSE_MATRIX_H
#define IO_FIFF_SPARSE_MATRIX_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io_global.h>
#include "fiff_types.h"
#include "fiff_tag.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SparseCore>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Sparse FIFF matrix: CCS or RCS storage with the value / index / pointer triple as written by FIFFStream::write_float_sparse_*.
 *
 * Holds the three arrays the FIFF sparse-matrix tag stores on disk
 * (values, inner indices, outer pointers) and the (nrow, ncol, nnz)
 * shape, so it can be streamed in and out without conversion. Convert to
 * an @c Eigen::SparseMatrix for arithmetic and back for serialization.
 *
 * @snippet ex_core_api/main.cpp fiff_sparse_matrix_usage
 */
class IOSHARED_EXPORT FIFFSparseMatrix
{
public:
    //=========================================================================================================
    /**
     * Constructs an empty FIFFSparseMatrix.
     */
    FIFFSparseMatrix();

    //=========================================================================================================
    /**
     * Constructs a FIFFSparseMatrix wrapping an existing Eigen sparse matrix.
     *
     * @param[in] mat     Eigen sparse matrix to wrap (moved in).
     * @param[in] storage FIFF storage coding (FIFFTS_MC_RCS or FIFFTS_MC_CCS).
     */
    explicit FIFFSparseMatrix(Eigen::SparseMatrix<float>&& mat,
                              mne::fiff_int_t storage = FIFFTS_MC_RCS);

    //=========================================================================================================
    /**
     * Default copy constructor.
     *
     * @param[in] mat   Sparse matrix to copy.
     */
    FIFFSparseMatrix(const FIFFSparseMatrix& mat) = default;

    //=========================================================================================================
    /**
     * Default move constructor.
     *
     * @param[in] mat   Sparse matrix to move from; left in a valid but unspecified state.
     */
    FIFFSparseMatrix(FIFFSparseMatrix&& mat) = default;

    //=========================================================================================================
    /**
     * Default copy-assignment operator.
     *
     * @return Reference to this object.
     */
    FIFFSparseMatrix& operator=(const FIFFSparseMatrix&) = default;

    //=========================================================================================================
    /**
     * Default move-assignment operator.
     *
     * @return Reference to this object.
     */
    FIFFSparseMatrix& operator=(FIFFSparseMatrix&&) = default;

    //=========================================================================================================
    /**
     * Default destructor.
     */
    ~FIFFSparseMatrix() = default;

    //============================= Eigen access =============================

    /**
     * Mutable access to the underlying Eigen sparse matrix.
     * @return Reference to the internal Eigen::SparseMatrix<float>.
     */
    inline Eigen::SparseMatrix<float>& eigen()
    {
        return m_eigen;
    }

    /**
     * Const access to the underlying Eigen sparse matrix.
     * @return Const reference to the internal Eigen::SparseMatrix<float>.
     */
    inline const Eigen::SparseMatrix<float>& eigen() const
    {
        return m_eigen;
    }

    /**
     * Implicit conversion to const Eigen::SparseMatrix<float>&.
     */
    inline operator const Eigen::SparseMatrix<float>&() const
    {
        return m_eigen;
    }

    /**
     * Number of rows.
     * @return Row count of the underlying Eigen sparse matrix.
     */
    inline int rows() const
    {
        return static_cast<int>(m_eigen.rows());
    }

    /**
     * Number of columns.
     * @return Column count of the underlying Eigen sparse matrix.
     */
    inline int cols() const
    {
        return static_cast<int>(m_eigen.cols());
    }

    /**
     * Number of stored non-zero elements.
     * @return Count of explicitly stored entries in the underlying Eigen sparse matrix.
     */
    inline int nonZeros() const
    {
        return static_cast<int>(m_eigen.nonZeros());
    }

    //============================= fiff_sparse.c =============================

    /**
     * Interpret dimensions and nz from matrix data.
     *
     * @param[in] tag   The tag containing sparse matrix data.
     *
     * @return A vector with the matrix dimension info, or empty on error.
     */
    static std::vector<int> fiff_get_matrix_sparse_dims(const mne::FIFFTag& tag);

    /**
     * Conversion of tag data into the standard sparse representation.
     *
     * @param[in] tag   The tag containing sparse matrix data.
     *
     * @return A unique pointer to the newly constructed FIFFSparseMatrix, or nullptr on error.
     */
    static std::unique_ptr<FIFFSparseMatrix> fiff_get_float_sparse_matrix(const mne::FIFFTag& tag);

    //============================= mne_sparse_matop.c =============================

    /**
     * Create a sparse RCS matrix from row-based data.
     *
     * @param[in] nrow      Number of rows.
     * @param[in] ncol      Number of columns.
     * @param[in] nnz       Number of non-zero elements on each row.
     * @param[in] colindex  Column indices of non-zero elements on each row.
     * @param[in] vals      Values of non-zero elements on each row.
     *
     * @return A unique pointer to the newly constructed FIFFSparseMatrix, or nullptr on error.
     */
    static std::unique_ptr<FIFFSparseMatrix> create_sparse_rcs(int nrow,
                                                               int ncol,
                                                               int* nnz,
                                                               int** colindex,
                                                               float** vals);

    /**
     * Add the upper triangle to a lower-triangular sparse RCS matrix.
     *
     * @return A unique pointer to the newly constructed FIFFSparseMatrix with both triangles.
     */
    std::unique_ptr<FIFFSparseMatrix> mne_add_upper_triangle_rcs();

    /**
     * Extract only the lower triangle (including diagonal) from a square RCS matrix.
     *
     * @return A unique pointer to the newly constructed FIFFSparseMatrix with lower-triangle elements.
     */
    std::unique_ptr<FIFFSparseMatrix> pickLowerTriangleRcs() const;

    /**
     * Check whether this sparse matrix is empty (no non-zero elements).
     *
     * @return true if the matrix has no data.
     */
    inline bool empty() const;

    /**
     * Convert to Eigen::SparseMatrix<double> (cast from float).
     *
     * @return A double-precision copy of the internal sparse matrix.
     */
    inline Eigen::SparseMatrix<double> toEigenSparse() const;

    /**
     * Create a FIFFSparseMatrix from an Eigen::SparseMatrix<double>.
     * The data is cast to float for internal storage.
     *
     * @param[in] mat  The Eigen sparse matrix to convert.
     *
     * @return The equivalent FIFFSparseMatrix.
     */
    static FIFFSparseMatrix fromEigenSparse(const Eigen::SparseMatrix<double>& mat);

    /**
     * Create a FIFFSparseMatrix from an Eigen::SparseMatrix<float>.
     *
     * @param[in] mat  The Eigen sparse matrix to wrap.
     *
     * @return The equivalent FIFFSparseMatrix.
     */
    static FIFFSparseMatrix fromEigenSparse(const Eigen::SparseMatrix<float>& mat);

public:
    mne::fiff_int_t coding; /**< FIFF coding type (FIFFTS_MC_RCS or FIFFTS_MC_CCS). Used for serialization only. */

private:
    Eigen::SparseMatrix<float> m_eigen; /**< The sparse matrix data. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline bool FIFFSparseMatrix::empty() const
{
    return m_eigen.nonZeros() <= 0;
}

inline Eigen::SparseMatrix<double> FIFFSparseMatrix::toEigenSparse() const
{
    return m_eigen.cast<double>();
}

} // NAMESPACE mne_io

#endif // IO_FIFF_SPARSE_MATRIX_H
