//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     split_gof.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Implementation of split_gof (MNE-Python's _split_gof).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "split_gof.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SVD>

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Eigen::MatrixXd mne::detail::split_gof(const Eigen::MatrixXd& data, const Eigen::MatrixXd& x, const Eigen::MatrixXd& gain)
{
    const Eigen::Index times = data.cols();
    const Eigen::Index columns = gain.cols();
    const Eigen::MatrixXd residual = data - gain * x;
    const Eigen::JacobiSVD<Eigen::MatrixXd> svd(gain, Eigen::ComputeThinU);
    const Eigen::VectorXd& s = svd.singularValues();
    Eigen::Index kept = 0;
    while (kept < s.size() && s(kept) >= s(0) * 1e-6) {
        ++kept;
    }
    const Eigen::MatrixXd basis = svd.matrixU().leftCols(kept);
    const Eigen::MatrixXd fit = basis.transpose() * data;
    const Eigen::MatrixXd rest = basis.transpose() * residual;
    const Eigen::MatrixXd parts = basis.transpose() * gain;
    Eigen::MatrixXd gof = Eigen::MatrixXd::Zero(columns, times);
    for (Eigen::Index t = 0; t < times; ++t) {
        const double norm = data.col(t).squaredNorm();
        for (Eigen::Index i = 0; i < kept; ++i) {
            // The weights of the columns in this direction of the basis, of unit norm
            Eigen::VectorXd w = parts.row(i).transpose().cwiseProduct(x.col(t));
            const double wNorm = w.norm();
            w /= wNorm == 0.0 ? 1.0 : wNorm;
            for (Eigen::Index j = 0; j < columns; ++j) {
                const double f = fit(i, t) * w(j);
                const double r = rest(i, t) * w(j);
                gof(j, t) += f * f - r * r;
            }
        }
        gof.col(t) *= norm == 0.0 ? 0.0 : 100.0 / norm;
    }
    return gof;
}
