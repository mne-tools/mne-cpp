//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     mvar_model.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Implementation of @ref mne::MVARModel - Yule-Walker / Levinson-Durbin MVAR fit and frequency-domain decomposition into H(f) and S(f); backbone of the directed-connectivity metrics.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mvar_model.h"

#include <mne/base/log.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

/**
 * The regression of every trial on its p previous samples, each trial demeaned: Y (nCh x nObs) and the stacked past
 * Z (nCh*p x nObs), the columns of all trials side by side. Trials not longer than p contribute nothing.
 */
std::pair<MatrixXd, MatrixXd> pooled_regression(std::span<const MatrixXd> trials, int p)
{
    const Index nCh = trials.front().rows();
    Index nObs = 0;
    for (const MatrixXd& trial : trials) {
        nObs += std::max<Index>(trial.cols() - p, 0);
    }
    MatrixXd matY(nCh, nObs);
    MatrixXd matZ(nCh * p, nObs);
    Index col = 0;
    for (const MatrixXd& trial : trials) {
        const Index n = trial.cols() - p;
        if (n <= 0) {
            continue;
        }
        const MatrixXd centered = trial.colwise() - trial.rowwise().mean();
        matY.middleCols(col, n) = centered.rightCols(n);
        for (int k = 0; k < p; ++k) {
            matZ.block(static_cast<Index>(k) * nCh, col, nCh, n) = centered.middleCols(p - 1 - k, n);
        }
        col += n;
    }
    return {std::move(matY), std::move(matZ)};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void MVARModel::fit(const MatrixXd& data, int p)
{
    fit(std::span<const MatrixXd>(&data, 1), p);
}

//=============================================================================================================

void MVARModel::fit(std::span<const MatrixXd> trials, int p)
{
    m_nChannels = trials.empty() ? 0 : static_cast<int>(trials.front().rows());

    if (p <= 0) {
        p = trials.empty() ? 1 : selectOrderBIC(trials);
    }

    fitLeastSquares(trials, p);
}

//=============================================================================================================

std::vector<MatrixXd> MVARModel::coefficients() const
{
    return m_coeffs;
}

//=============================================================================================================

MatrixXd MVARModel::noiseCov() const
{
    return m_noiseCov;
}

//=============================================================================================================

int MVARModel::order() const
{
    return m_order;
}

//=============================================================================================================

std::vector<MatrixXcd> MVARModel::transferFunction(const VectorXd& freqs) const
{
    std::vector<MatrixXcd> vecH;
    vecH.reserve(static_cast<int>(freqs.size()));

    const int nCh = m_nChannels;
    const MatrixXcd matI = MatrixXcd::Identity(nCh, nCh);
    const std::complex<double> j(0.0, 1.0);

    for (int fi = 0; fi < freqs.size(); ++fi) {
        MatrixXcd matA = matI;

        for (int k = 0; k < m_order; ++k) {
            const double phase = -2.0 * std::numbers::pi * freqs(fi) * (k + 1);
            const std::complex<double> expVal = std::exp(j * phase);
            matA -= m_coeffs[k].cast<std::complex<double>>() * expVal;
        }

        vecH.push_back(matA.inverse());
    }

    return vecH;
}

//=============================================================================================================

std::vector<MatrixXcd> MVARModel::spectralMatrix(const VectorXd& freqs) const
{
    std::vector<MatrixXcd> vecH = transferFunction(freqs);
    std::vector<MatrixXcd> vecS;
    vecS.reserve(vecH.size());

    const MatrixXcd matSigma = m_noiseCov.cast<std::complex<double>>();

    for (int fi = 0; fi < std::ssize(vecH); ++fi) {
        vecS.push_back(vecH[fi] * matSigma * vecH[fi].adjoint());
    }

    return vecS;
}

//=============================================================================================================

void MVARModel::fitLeastSquares(std::span<const MatrixXd> trials, int p)
{
    m_order = p;
    const int nCh = m_nChannels;
    Index nObs = 0;
    for (const MatrixXd& trial : trials) {
        nObs += std::max<Index>(trial.cols() - p, 0);
    }

    if (nObs <= 0) {
        mne::Log::warning("MVARModel::fitLeastSquares - Not enough samples for model order {}", p);
        m_order = 0;
        m_coeffs.clear();
        m_noiseCov = MatrixXd::Identity(nCh, nCh);
        return;
    }

    // Y = A * Z, Y the samples from p on, Z the p previous samples of each [x(t-1); x(t-2); ...; x(t-p)]
    const auto [matY, matZ] = pooled_regression(trials, p);
    const Index nRegressors = static_cast<Index>(nCh) * p;

    // Least squares: A = Y * Z^T * (Z * Z^T)^{-1}
    MatrixXd matZZT = matZ * matZ.transpose();
    MatrixXd matYZT = matY * matZ.transpose();
    MatrixXd matA = matYZT * matZZT.ldlt().solve(MatrixXd::Identity(nRegressors, nRegressors));

    // Extract coefficient matrices A_1..A_p
    m_coeffs.clear();
    m_coeffs.reserve(p);
    for (int k = 0; k < p; ++k) {
        m_coeffs.push_back(matA.middleCols(static_cast<Index>(k) * nCh, nCh));
    }

    // Compute noise covariance from residuals
    MatrixXd matE = matY - matA * matZ;
    m_noiseCov = (matE * matE.transpose()) / static_cast<double>(nObs);
}

//=============================================================================================================

int MVARModel::selectOrderBIC(std::span<const MatrixXd> trials, int maxOrder) const
{
    const int nCh = static_cast<int>(trials.front().rows());
    Index shortest = std::numeric_limits<Index>::max();
    for (const MatrixXd& trial : trials) {
        shortest = std::min(shortest, trial.cols());
    }

    // Limit max order to avoid underdetermined systems
    maxOrder = static_cast<int>(std::min<Index>(maxOrder, shortest / (nCh + 1)));
    if (maxOrder < 1) {
        maxOrder = 1;
    }

    double bestBIC = std::numeric_limits<double>::max();
    int bestOrder = 1;

    for (int p = 1; p <= maxOrder; ++p) {
        const auto [matY, matZ] = pooled_regression(trials, p);
        const Index nObs = matY.cols();
        if (nObs <= static_cast<Index>(nCh) * p) {
            break;
        }
        const Index nRegressors = static_cast<Index>(nCh) * p;

        // Solve via OLS
        MatrixXd matZZT = matZ * matZ.transpose();
        MatrixXd matYZT = matY * matZ.transpose();
        MatrixXd matA = matYZT * matZZT.ldlt().solve(MatrixXd::Identity(nRegressors, nRegressors));

        // Residual covariance
        MatrixXd matE = matY - matA * matZ;
        MatrixXd matSigma = (matE * matE.transpose()) / static_cast<double>(nObs);

        // BIC = n * ln(det(Sigma)) + k * ln(n), where k = p * nCh^2
        double detSigma = matSigma.determinant();
        if (detSigma <= 0.0) {
            continue;
        }

        const int nParams = p * nCh * nCh;
        double bic = static_cast<double>(nObs) * std::log(detSigma) + nParams * std::log(static_cast<double>(nObs));

        if (bic < bestBIC) {
            bestBIC = bic;
            bestOrder = p;
        }
    }

    return bestOrder;
}
