//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2021-2026 MNE-CPP Authors
 *
 * @file     hpi_signal_model.cpp
 * @author   Ruben Doerfel <doerfelruben@aol.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>
 * @since    2.0.0
 * @date     December 2021
 * @brief    Implementation of the basic / advanced HPI signal-model builders and the cached pseudo-inverse.
 *
 * Implements the basic model (sin/cos pairs for the HPI drive
 * frequencies only), the advanced model (extra sin/cos pairs for the
 * line frequency and harmonics), the cache invalidator that detects
 * when the model has to be rebuilt, and the SVD-based pseudo-inverse
 * that projects raw MEG samples onto per-coil drive amplitudes.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hpi_signal_model.h"

#include "hpi_model_parameters.h"
#include <mne/base/log.h>
#include <mne/math/linalg.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <numbers>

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

MatrixXd HPISignalModel::fitData(const HPIModelParameters& hpiModelParameters, const MatrixXd& matData)
{
    if (checkEmpty(hpiModelParameters)) {
        return MatrixXd();
    }

    const bool bParametersChanged = m_modelParameters != hpiModelParameters;
    const bool bDimensionsChanged = m_iCurrentModelCols != matData.cols();

    if (bDimensionsChanged || bParametersChanged) {
        m_iCurrentModelCols = matData.cols();
        m_modelParameters = hpiModelParameters;
        selectModelAndCompute();
    }

    return m_matInverseSignalModel * matData.transpose();
}

//=============================================================================================================

bool HPISignalModel::checkEmpty(const HPIModelParameters& hpiModelParameters)
{
    if (hpiModelParameters.vecHpiFreqs().empty()) {
        mne::Log::warning("HPISignalModel::checkEmpty - no Hpi frequencies set");
        return true;
    } else if (hpiModelParameters.iSampleFreq() == 0) {
        mne::Log::warning("HPISignalModel::checkEmpty - no sampling frequencies set");
        return true;
    }
    return false;
}

//=============================================================================================================

void HPISignalModel::selectModelAndCompute()
{
    if (m_modelParameters.bBasic()) {
        computeInverseBasicModel();
    } else {
        computeInverseAdvancedModel();
    }
}

//=============================================================================================================

void HPISignalModel::computeInverseBasicModel()
{
    const int iNumCoils = m_modelParameters.iNHpiCoils();
    MatrixXd matSimsig;
    const VectorXd vecTime = VectorXd::LinSpaced(m_iCurrentModelCols, 0, m_iCurrentModelCols - 1) * 1.0 / m_modelParameters.iSampleFreq();

    // Generate simulated data Matrix
    matSimsig.conservativeResize(m_iCurrentModelCols, iNumCoils * 2);

    for (int i = 0; i < iNumCoils; ++i) {
        matSimsig.col(i) = sin(2 * std::numbers::pi * m_modelParameters.vecHpiFreqs()[i] * vecTime.array());
        matSimsig.col(i + iNumCoils) = cos(2 * std::numbers::pi * m_modelParameters.vecHpiFreqs()[i] * vecTime.array());
    }
    static_assert(!Eigen::MatrixXd::IsRowMajor);
    const auto inverse = Linalg::pinv(MatrixView<const double>(matSimsig.data(), matSimsig.rows(), matSimsig.cols()));
    m_matInverseSignalModel = Eigen::Map<const Eigen::MatrixXd>(inverse.data_handle(), static_cast<Eigen::Index>(inverse.extent(0)), static_cast<Eigen::Index>(inverse.extent(1)));
}

//=============================================================================================================

void HPISignalModel::computeInverseAdvancedModel()
{
    const int iNumCoils = m_modelParameters.iNHpiCoils();
    const int iSampleFreq = m_modelParameters.iSampleFreq();
    MatrixXd matSimsig;

    const VectorXd vecTime = VectorXd::LinSpaced(m_iCurrentModelCols, 0, m_iCurrentModelCols - 1) * 1.0 / iSampleFreq;

    // add linefreq + harmonics + DC part to model
    matSimsig.conservativeResize(m_iCurrentModelCols, iNumCoils * 4 + 2);
    for (int i = 0; i < iNumCoils; ++i) {
        matSimsig.col(i) = sin(2 * std::numbers::pi * m_modelParameters.vecHpiFreqs()[i] * vecTime.array());
        matSimsig.col(i + iNumCoils) = cos(2 * std::numbers::pi * m_modelParameters.vecHpiFreqs()[i] * vecTime.array());
        matSimsig.col(i + 2 * iNumCoils) = sin(2 * std::numbers::pi * m_modelParameters.iLineFreq() * (i + 1) * vecTime.array());
        matSimsig.col(i + 3 * iNumCoils) = cos(2 * std::numbers::pi * m_modelParameters.iLineFreq() * (i + 1) * vecTime.array());
    }
    matSimsig.col(iNumCoils * 4) = RowVectorXd::LinSpaced(m_iCurrentModelCols, -0.5, 0.5);
    matSimsig.col(iNumCoils * 4 + 1).fill(1);
    static_assert(!Eigen::MatrixXd::IsRowMajor);
    const auto inverse = Linalg::pinv(MatrixView<const double>(matSimsig.data(), matSimsig.rows(), matSimsig.cols()));
    m_matInverseSignalModel = Eigen::Map<const Eigen::MatrixXd>(inverse.data_handle(), static_cast<Eigen::Index>(inverse.extent(0)), static_cast<Eigen::Index>(inverse.extent(1))).topRows(iNumCoils * 2);
}
