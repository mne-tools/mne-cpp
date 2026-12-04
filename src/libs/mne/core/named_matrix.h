//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     named_matrix.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Christof Pieloth <pieloth@labp.htwk-leipzig.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     September 2012
 * @brief    Matrix paired with row and column name lists, the on-disk form of FIFFB_PROJ_ITEM / FIFFB_MNE_NAMED_MATRIX payloads.
 *
 * Several FIFF blocks store a matrix whose rows and columns refer to
 * channel names (SSP projection vectors, CTF compensation matrices,
 * forward gain matrices, MNE noise-covariance whiteners, ...). The
 * on-disk representation is a @c FIFF_MNE_NROW + @c FIFF_MNE_NCOL pair
 * plus a dense or sparse matrix tag plus two string-list tags with the
 * row and column names. @ref mne::NamedMatrix bundles all of that into a
 * single object: the Eigen matrix and the two @c StringList name
 * vectors, with the same default-construction semantics as
 * @c numpy.zeros + name lists in @c mne.SourceEstimate / @c mne.Forward.
 */

#ifndef CORE_NAMED_MATRIX_H
#define CORE_NAMED_MATRIX_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "core_global.h"
#include "constants.h"
#include <mne/base/string_utils.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <algorithm>
#include <memory>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief FIFF named matrix: dense / sparse Eigen matrix plus row-name and column-name string lists.
 *
 * Used wherever the on-disk FIFF block pairs a matrix with channel-name
 * metadata: SSP projectors (@c FIFFB_PROJ_ITEM), CTF compensators
 * (@c FIFFB_MNE_CTF_COMP_DATA), forward gain matrices, MNE inverse
 * operators, noise covariances. The name lists let downstream code index
 * the matrix by name instead of by position, which is what the
 * @c pick_channels / @c apply_proj paths rely on.
 *
 * @snippet ex_core_api/main.cpp fiff_proj_usage
 */
class CORESHARED_EXPORT NamedMatrix
{
public:
    //=========================================================================================================
    /**
     * Default constructor.
     */
    NamedMatrix();

    //=========================================================================================================
    /**
     * Constructs named matrix with given parameters. (No plausibility check is performed)
     *
     * @param[in] p_nrow         Number of rows.
     * @param[in] p_ncol         Number of cols.
     * @param[in] p_row_names    Row names.
     * @param[in] p_col_names    Column names.
     * @param[in] p_data         Data of the named matrix.
     */
    explicit NamedMatrix(std::int32_t p_nrow,
                         std::int32_t p_ncol,
                         const StringList& p_row_names,
                         const StringList& p_col_names,
                         const Eigen::MatrixXd& p_data);

    //=========================================================================================================
    /**
     * Initializes the named matrix.
     */
    void clear();

    //=========================================================================================================
    /**
     * Returns true if named matrix contains no data.
     *
     * @return true if named matrix is empty.
     */
    inline bool empty() const;

    //ToDo return the transposed matrix instead of applying it to its members
    //=========================================================================================================
    /**
     * Transpose a named matrix (NamedMatrix)
     */
    void transpose_named_matrix();

    //=========================================================================================================
    /**
     * overloading the stream out operator<<
     *
     * @param[in] out                The stream to which the fiff projector should be assigned to.
     * @param[in] p_NamedMatrix  Fiff named matrix which should be assigned to the stream.
     *
     * @return the stream with the attached fiff named matrix.
     */
    friend std::ostream& operator<<(std::ostream& out, const mne::NamedMatrix& p_NamedMatrix);

    /**
     * Overloaded == operator to compare an object to this instance.
     *
     * @param[in] a    The object which should be compared to.
     * @param[in] b Right-hand named matrix.
     *
     * @return true if equal, false otherwise.
     */
    friend bool operator==(const NamedMatrix& a, const NamedMatrix& b);

public:
    std::int32_t nrow;    /**< Number of rows. */
    std::int32_t ncol;    /**< Number of columns. */
    StringList row_names; /**< Row names. */
    StringList col_names; /**< Column names. */
    Eigen::MatrixXd data; /**< Matrix data. */
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================

inline bool NamedMatrix::empty() const
{
    return !(this->data.size() > 0);
}

//=============================================================================================================

inline std::ostream& operator<<(std::ostream& out, const mne::NamedMatrix& p_NamedMatrix)
{
    bool t_bIsShort = true;
    out << "#### Fiff Named Matrix ####\n";
    out << "\tnrow: " << p_NamedMatrix.nrow << std::endl;
    out << "\tncol: " << p_NamedMatrix.ncol << std::endl;

    Eigen::MatrixXd data; /**< Matrix data. */

    out << "\trow_names " << p_NamedMatrix.row_names.size() << ":\n\t";
    if (t_bIsShort) {
        const std::size_t nchan = std::min<std::size_t>(p_NamedMatrix.row_names.size(), 6);
        for (std::size_t i = 0; i < nchan / 2; ++i)
            out << p_NamedMatrix.row_names[i].c_str() << " ";
        out << "... ";
        for (std::size_t i = p_NamedMatrix.row_names.size() - nchan / 2; i < p_NamedMatrix.row_names.size(); ++i)
            out << p_NamedMatrix.row_names[i].c_str() << " ";
        out << std::endl;
    }

    out << "\tcol_names " << p_NamedMatrix.col_names.size() << ":\n\t";
    if (t_bIsShort) {
        const std::size_t nchan = std::min<std::size_t>(p_NamedMatrix.col_names.size(), 6);
        for (std::size_t i = 0; i < nchan / 2; ++i)
            out << p_NamedMatrix.col_names[i].c_str() << " ";
        out << "... ";
        for (std::size_t i = p_NamedMatrix.col_names.size() - nchan / 2; i < p_NamedMatrix.col_names.size(); ++i)
            out << p_NamedMatrix.col_names[i].c_str() << " ";
        out << std::endl;
    }

    out << "\tdata " << p_NamedMatrix.data.rows() << " x " << p_NamedMatrix.data.cols() << ":\n\t";
    if (t_bIsShort) {
        const Eigen::Index nrows = std::min<Eigen::Index>(p_NamedMatrix.data.rows(), 6);
        const Eigen::Index ncols = std::min<Eigen::Index>(p_NamedMatrix.data.cols(), 6);
        if (nrows == 1) {
            for (Eigen::Index i = 0; i < nrows; ++i) {
                for (Eigen::Index j = 0; j < ncols / 2; ++j)
                    out << p_NamedMatrix.data(i, j) << " ";
                out << "... ";
                for (Eigen::Index j = p_NamedMatrix.data.cols() - ncols / 2; j < p_NamedMatrix.data.cols(); ++j)
                    out << p_NamedMatrix.data(i, j) << " ";
                out << "\n\t";
            }
        } else {
            for (Eigen::Index i = 0; i < nrows / 2; ++i) {
                for (Eigen::Index j = 0; j < ncols / 2; ++j)
                    out << p_NamedMatrix.data(i, j) << " ";
                out << "... ";
                for (Eigen::Index j = p_NamedMatrix.data.cols() - ncols / 2; j < p_NamedMatrix.data.cols(); ++j)
                    out << p_NamedMatrix.data(i, j) << " ";
                out << "\n\t";
            }
            out << "...\n\t";
            for (Eigen::Index i = p_NamedMatrix.data.rows() - nrows / 2; i < p_NamedMatrix.data.rows(); ++i) {
                for (Eigen::Index j = 0; j < ncols / 2; ++j)
                    out << p_NamedMatrix.data(i, j) << " ";
                out << "... ";
                for (Eigen::Index j = p_NamedMatrix.data.cols() - ncols / 2; j < p_NamedMatrix.data.cols(); ++j)
                    out << p_NamedMatrix.data(i, j) << " ";
                out << "\n\t";
            }
        }
        out << "\n";
    }

    return out;
}

//=============================================================================================================

inline bool operator==(const NamedMatrix& a, const NamedMatrix& b)
{
    return (a.nrow == b.nrow &&
            a.ncol == b.ncol &&
            a.row_names == b.row_names &&
            a.col_names == b.col_names &&
            a.data.isApprox(b.data, 0.0001));
}
} // NAMESPACE

#endif // CORE_NAMED_MATRIX_H
