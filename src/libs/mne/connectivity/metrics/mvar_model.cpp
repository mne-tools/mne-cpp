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
#include <numbers>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void MVARModel::fit(const MatrixXd& data, int p)
{
    m_nChannels = static_cast<int>(data.rows());

    if (p <= 0) {
        p = selectOrderBIC(data);
    }

    fitLevinsonDurbin(data, p);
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

void MVARModel::fitLevinsonDurbin(const MatrixXd& data, int p)
{
    m_order = p;
    m_nChannels = static_cast<int>(data.rows());

    const int nCh = m_nChannels;
    const int nSamples = static_cast<int>(data.cols());
    const int nObs = nSamples - p;

    if (nObs <= 0) {
        mne::Log::warning("MVARModel::fitLevinsonDurbin - Not enough samples for model order {}", p);
        m_order = 0;
        m_coeffs.clear();
        m_noiseCov = MatrixXd::Identity(nCh, nCh);
        return;
    }

    // Subtract mean from each channel
    MatrixXd dataCentered = data;
    for (int i = 0; i < nCh; ++i) {
        dataCentered.row(i).array() -= dataCentered.row(i).mean();
    }

    // Build regression matrices for OLS solution of Yule-Walker equations
    // Y = data(:, p:end)              -> nCh x nObs
    // Z = [data(:, p-1:end-1);        -> nCh*p x nObs
    //      data(:, p-2:end-2);
    //      ...
    //      data(:, 0:end-p)]
    MatrixXd matY = dataCentered.rightCols(nObs);
    const Eigen::Index nRegressors = static_cast<Eigen::Index>(nCh) * p;
    MatrixXd matZ(nRegressors, nObs);

    for (int k = 0; k < p; ++k) {
        matZ.middleRows(static_cast<Eigen::Index>(k) * nCh, nCh) = dataCentered.middleCols(p - 1 - k, nObs);
    }

    // Solve Y = A * Z via least squares: A = Y * Z^T * (Z * Z^T)^{-1}
    MatrixXd matZZT = matZ * matZ.transpose();
    MatrixXd matYZT = matY * matZ.transpose();
    MatrixXd matA = matYZT * matZZT.ldlt().solve(MatrixXd::Identity(nRegressors, nRegressors));

    // Extract coefficient matrices A_1..A_p
    m_coeffs.clear();
    m_coeffs.reserve(p);
    for (int k = 0; k < p; ++k) {
        m_coeffs.push_back(matA.middleCols(static_cast<Eigen::Index>(k) * nCh, nCh));
    }

    // Compute noise covariance from residuals
    MatrixXd matE = matY - matA * matZ;
    m_noiseCov = (matE * matE.transpose()) / static_cast<double>(nObs);
}

//=============================================================================================================

int MVARModel::selectOrderBIC(const MatrixXd& data, int maxOrder) const
{
    const int nCh = static_cast<int>(data.rows());
    const int nSamples = static_cast<int>(data.cols());

    // Limit max order to avoid underdetermined systems
    maxOrder = std::min(maxOrder, nSamples / (nCh + 1));
    if (maxOrder < 1) {
        maxOrder = 1;
    }

    // Subtract mean
    MatrixXd dataCentered = data;
    for (int i = 0; i < nCh; ++i) {
        dataCentered.row(i).array() -= dataCentered.row(i).mean();
    }

    double bestBIC = std::numeric_limits<double>::max();
    int bestOrder = 1;

    for (int p = 1; p <= maxOrder; ++p) {
        const int nObs = nSamples - p;
        if (nObs <= nCh * p) {
            break;
        }

        // Build regression matrices
        MatrixXd matY = dataCentered.rightCols(nObs);
        const Eigen::Index nRegressors = static_cast<Eigen::Index>(nCh) * p;
        MatrixXd matZ(nRegressors, nObs);

        for (int k = 0; k < p; ++k) {
            matZ.middleRows(static_cast<Eigen::Index>(k) * nCh, nCh) = dataCentered.middleCols(p - 1 - k, nObs);
        }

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
        double bic = nObs * std::log(detSigma) + nParams * std::log(static_cast<double>(nObs));

        if (bic < bestBIC) {
            bestBIC = bic;
            bestOrder = p;
        }
    }

    return bestOrder;
}
