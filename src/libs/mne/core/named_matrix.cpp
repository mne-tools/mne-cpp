//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     named_matrix.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    0.1.0
 * @date     October 2012
 * @brief    Implementation of @ref NamedMatrix: FIFF-serializable matrix paired with row / column name lists.
 *
 * Used by SSP projectors, CTF compensators, forward gain matrices and
 * covariance / inverse operators.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "named_matrix.h"

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

NamedMatrix::NamedMatrix()
: nrow(-1)
, ncol(-1)
{
}

//=============================================================================================================

NamedMatrix::NamedMatrix(std::int32_t p_nrow, std::int32_t p_ncol, const StringList& p_row_names, const StringList& p_col_names, const MatrixXd& p_data)
: nrow(p_nrow)
, ncol(p_ncol)
, row_names(p_row_names)
, col_names(p_col_names)
, data(p_data)
{
}

//=============================================================================================================

void NamedMatrix::clear()
{
    nrow = -1;
    ncol = -1;
    row_names.clear();
    col_names.clear();
    data = MatrixXd();
}

//=============================================================================================================

void NamedMatrix::transpose_named_matrix()
{
    StringList col_names_old = this->col_names;
    this->col_names = this->row_names;
    this->row_names = col_names_old;

    this->data.transposeInPlace();

    this->nrow = this->data.rows();
    this->ncol = this->data.cols();
}
