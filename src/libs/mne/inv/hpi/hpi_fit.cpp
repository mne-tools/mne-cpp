//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     hpi_fit.cpp
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Ruben Doerfel <doerfelruben@aol.com>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>
 * @since    0.1.0
 * @date     March 2017
 * @brief    Implementation of the per-fit HPI pipeline (coil localisation, ordering, transform estimation).
 *
 * Implements the per-coil dipole fit using @ref HPIDipoleFitter, the
 * optional re-ordering that matches the fitted dipoles to the
 * digitised coil layout when the input frequency assignment is
 * unknown, the rigid-body @c devHeadTrans solver via Procrustes
 * alignment, the head-movement-threshold check and the quaternion-
 * formatted position storage compatible with Neuromag MaxFilter
 * @c .pos files.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "hpi_fit.h"

#include "hpi_dipole_fitter.h"
#include "hpi_sensor_set.h"
#include "hpi_data_updater.h"
#include "hpi_signal_model.h"
#include "hpi_model_parameters.h"
#include <mne/base/log.h>
#include <mne/core/constants.h>
#include <mne/core/covariance.h>
#include <mne/core/dig_point_set.h>
#include <mne/fwd/compute/sensor_coil_set.h>
#include <mne/base/thread_pool.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <vector>
#include <numeric>
#include <fstream>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

//=============================================================================================================

HPIFit::HPIFit(const HPISensorSet& sensorSet)
: m_sensors(sensorSet)
, m_signalModel(HPISignalModel())
{
}

//=============================================================================================================

void HPIFit::checkForUpdate(const HPISensorSet& sensorSet)
{
    if (m_sensors != sensorSet) {
        m_sensors = sensorSet;
    }
}

//=============================================================================================================

void HPIFit::fit(const MatrixXd& matProjectedData,
                 const MatrixXd& matProjectors,
                 const HPIModelParameters& hpiModelParameters,
                 const MatrixXd& matCoilsHead,
                 const bool bOrderFrequencies)
{
    if (matProjectedData.rows() != matProjectors.rows()) {
        mne::Log::warning("HPIFit::fit - Projector and data dimensions do not match. Returning.");
        return;
    } else if (hpiModelParameters.iNHpiCoils() != matCoilsHead.rows()) {
        mne::Log::warning("HPIFit::fit - Number of coils and hpi digitizers do not match. Returning.");
        return;
    } else if (matProjectedData.rows() == 0 || matProjectors.rows() == 0) {
        mne::Log::warning("HPIFit::fit - No data or Projectors passed. Returning.");
        return;
    } else if (m_sensors.ncoils() != matProjectedData.rows()) {
        mne::Log::warning("HPIFit::fit - Number of channels in sensors and data do not match. Returning.");
        return;
    }

    const MatrixXd matAmplitudes = computeAmplitudes(matProjectedData,
                                                     hpiModelParameters);

    const MatrixXd matCoilsSeed = computeSeedPoints(matAmplitudes,
                                                    devHeadTrans,
                                                    errorDistances,
                                                    matCoilsHead);

    HPICoilFit fittedCoilParams = dipfit(matCoilsSeed,
                                         m_sensors,
                                         matAmplitudes,
                                         hpiModelParameters.iNHpiCoils(),
                                         matProjectors,
                                         500,
                                         1e-9f);

    if (bOrderFrequencies) {
        const std::vector<int> vecOrder = findCoilOrder(fittedCoilParams.pos,
                                                        matCoilsHead);

        fittedCoilParams.pos = order(vecOrder, fittedCoilParams.pos);
        fittedCoilParams.dpfiterror = order(vecOrder, fittedCoilParams.dpfiterror);
        hpiFreqs = order(vecOrder, hpiModelParameters.vecHpiFreqs());
    }

    GoF = computeGoF(fittedCoilParams.dpfiterror);

    fittedCoils = getFittedPointSet(fittedCoilParams.pos);

    devHeadTrans = computeDeviceHeadTransformation(fittedCoilParams.pos,
                                                   matCoilsHead);

    errorDistances = computeEstimationError(fittedCoilParams.pos,
                                            matCoilsHead,
                                            devHeadTrans);
}

//=============================================================================================================

Eigen::MatrixXd HPIFit::computeAmplitudes(const Eigen::MatrixXd& matProjectedData,
                                          const HPIModelParameters& hpiModelParameters)
{
    // fit model
    MatrixXd matTopo = m_signalModel.fitData(hpiModelParameters, matProjectedData);
    matTopo.transposeInPlace();

    // split into sine and cosine amplitudes
    const int iNumCoils = hpiModelParameters.iNHpiCoils();

    MatrixXd matAmpSine(matProjectedData.cols(), iNumCoils);
    MatrixXd matAmpCosine(matProjectedData.cols(), iNumCoils);

    matAmpSine = matTopo.leftCols(iNumCoils);
    matAmpCosine = matTopo.middleCols(iNumCoils, iNumCoils);

    // Select sine or cosine component depending on their contributions to the amplitudes
    for (int j = 0; j < iNumCoils; ++j) {
        float fNS = 0.0;
        float fNC = 0.0;
        fNS = matAmpSine.col(j).array().square().sum();
        fNC = matAmpCosine.col(j).array().square().sum();
        if (fNC > fNS) {
            matAmpSine.col(j) = matAmpCosine.col(j);
        }
    }

    return matAmpSine;
}

//=============================================================================================================

Eigen::MatrixXd HPIFit::computeSeedPoints(const Eigen::MatrixXd& matAmplitudes,
                                          const mne::Transform& transDevHead,
                                          const std::vector<double>& vecError,
                                          const Eigen::MatrixXd& matCoilsHead)
{
    const int iNumCoils = matCoilsHead.rows();
    MatrixXd matCoilsSeed = MatrixXd::Zero(iNumCoils, 3);

    const double dError = std::accumulate(vecError.begin(), vecError.end(), .0) / vecError.size();

    if (transDevHead.trans != MatrixXd::Identity(4, 4).cast<float>() && dError < 0.010) {
        // if good last fit, use old trafo
        matCoilsSeed = transDevHead.apply_inverse_trans(matCoilsHead.cast<float>()).cast<double>();
    } else {
        // if not, find max amplitudes in channels
        VectorXi vecChIdcs(iNumCoils);

        for (int j = 0; j < iNumCoils; j++) {
            int iChIdx = 0;
            VectorXd::Index indMax;
            matAmplitudes.col(j).maxCoeff(&indMax);
            if (indMax < m_sensors.ncoils()) {
                iChIdx = indMax;
            }
            vecChIdcs(j) = iChIdx;
        }
        // and go 3 cm inwards from max channels
        for (int j = 0; j < vecChIdcs.rows(); ++j) {
            if (vecChIdcs(j) < m_sensors.ncoils()) {
                Vector3d r0 = m_sensors.r0(vecChIdcs(j));
                Vector3d ez = m_sensors.ez(vecChIdcs(j));
                matCoilsSeed.row(j) = (-1 * ez * 0.03 + r0).transpose();
            }
        }
    }
    return matCoilsSeed;
}

//=============================================================================================================

HPICoilFit HPIFit::dipfit(const MatrixXd matCoilsSeed,
                          const HPISensorSet& sensors,
                          const MatrixXd& matData,
                          const int iNumCoils,
                          const MatrixXd& matProjectors,
                          const int iMaxIterations,
                          const float fAbortError)
{
    // One fit per coil, run in parallel
    std::vector<HPIDipoleFitter> lCoilData;

    for (int i = 0; i < iNumCoils; ++i) {
        HPIDipoleFitter coilData;
        coilData.m_coilPos = matCoilsSeed.row(i);
        coilData.m_sensorData = matData.col(i);
        coilData.m_sensors = sensors;
        coilData.m_matProjector = matProjectors;
        coilData.m_iMaxIterations = iMaxIterations;
        coilData.m_fAbortError = fAbortError;

        lCoilData.push_back(coilData);
    }
    //Do the concurrent filtering
    HPICoilFit coil(iNumCoils);

    if (!lCoilData.empty()) {
        mne::ThreadPool::global().parallel_for(0, lCoilData.size(), [&lCoilData](std::size_t i) { lCoilData[i].doDipfitConcurrent(); });

        //Transform results to final coil information
        for (Eigen::Index i = 0; i < std::ssize(lCoilData); ++i) {
            const HPIDipoleFitter& fitted = lCoilData[static_cast<std::size_t>(i)];
            coil.pos.row(i) = fitted.m_coilPos;
            coil.mom = fitted.m_errorInfo.moment.transpose();
            coil.dpfiterror(i) = fitted.m_errorInfo.error;
            coil.dpfitnumitr(i) = fitted.m_errorInfo.numIterations;
        }
    }
    return coil;
}

//=============================================================================================================

std::vector<int> HPIFit::findCoilOrder(const MatrixXd& matCoilsDev,
                                       const MatrixXd& matCoilsHead)
{
    // extract digitized and fitted coils
    MatrixXd matCoilTemp = matCoilsDev;
    const int iNumCoils = matCoilsDev.rows();

    std::vector<int> vecOrder(iNumCoils);
    std::iota(vecOrder.begin(), vecOrder.end(), 0);
    ;

    // maximum 10 mm mean error
    const double dErrorMin = 0.010;
    double dErrorActual = 0.0;
    double dErrorBest = dErrorMin;

    MatrixXd matTrans(4, 4);
    std::vector<int> vecOrderBest = vecOrder;

    // permutation
    do {
        for (int i = 0; i < iNumCoils; i++) {
            matCoilTemp.row(i) = matCoilsDev.row(vecOrder[i]);
        }
        matTrans = computeTransformation(matCoilsHead, matCoilTemp);
        dErrorActual = objectTrans(matCoilsHead, matCoilTemp, matTrans);
        if (dErrorActual < dErrorMin && dErrorActual < dErrorBest) {
            // exit
            dErrorBest = dErrorActual;
            vecOrderBest = vecOrder;
        }
    } while (std::next_permutation(vecOrder.begin(), vecOrder.end()));
    return vecOrderBest;
}

//=============================================================================================================

double HPIFit::objectTrans(const MatrixXd& matHeadCoil,
                           const MatrixXd& matCoil,
                           const MatrixXd& matTrans)
{
    // Compute the fiducial registration error - the lower, the better.
    const int iNumCoils = matHeadCoil.rows();
    MatrixXd matTemp = matCoil;

    // homogeneous coordinates
    matTemp.conservativeResize(matCoil.rows(), matCoil.cols() + 1);
    matTemp.block(0, 3, iNumCoils, 1).setOnes();
    matTemp.transposeInPlace();

    // apply transformation
    MatrixXd matTestPos = matTrans * matTemp;

    // remove
    MatrixXd matDiff = matTestPos.block(0, 0, 3, iNumCoils) - matHeadCoil.transpose();
    VectorXd vecError = matDiff.colwise().norm();

    // compute error
    double dError = matDiff.colwise().norm().mean();
    ;

    return dError;
}

//=============================================================================================================

Eigen::MatrixXd HPIFit::order(const std::vector<int>& vecOrder,
                              const Eigen::MatrixXd& matToOrder)
{
    const int iNumCoils = static_cast<int>(vecOrder.size());
    MatrixXd matToOrderTemp = matToOrder;

    for (int i = 0; i < iNumCoils; i++) {
        matToOrderTemp.row(i) = matToOrder.row(vecOrder[i]);
    }
    return matToOrderTemp;
}

//=============================================================================================================

std::vector<int> HPIFit::order(const std::vector<int>& vecOrder,
                               const std::vector<int>& vecToOrder)
{
    const int iNumCoils = static_cast<int>(vecOrder.size());
    std::vector<int> vecToOrderTemp = vecToOrder;

    for (int i = 0; i < iNumCoils; i++) {
        vecToOrderTemp[i] = vecToOrder[vecOrder[i]];
    }
    return vecToOrderTemp;
}

//=============================================================================================================

Eigen::VectorXd HPIFit::computeGoF(const Eigen::VectorXd& vecDipFitError)
{
    VectorXd vecGoF(vecDipFitError.size());
    for (int i = 0; i < vecDipFitError.size(); ++i) {
        vecGoF(i) = 1 - vecDipFitError(i);
    }
    return vecGoF;
}

//=============================================================================================================

mne::Transform HPIFit::computeDeviceHeadTransformation(const Eigen::MatrixXd& matCoilsDev,
                                                       const Eigen::MatrixXd& matCoilsHead)
{
    const MatrixXd matTrans = computeTransformation(matCoilsHead, matCoilsDev);
    return mne::Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, matTrans.cast<float>(), true);
}

//=============================================================================================================

Eigen::Matrix4d HPIFit::computeTransformation(const MatrixXd& matCoilsHead, const MatrixXd& matCoilsDev)
{
    // Umeyama takes points in columns. Both frames are in metres: fit a proper rotation and translation only.
    return Eigen::umeyama(matCoilsDev.transpose(), matCoilsHead.transpose(), false);
}

//=============================================================================================================

std::vector<double> HPIFit::computeEstimationError(const Eigen::MatrixXd& matCoilsDev,
                                                   const Eigen::MatrixXd& matCoilsHead,
                                                   const mne::Transform& transDevHead)
{
    //Calculate Error
    MatrixXd matTemp = matCoilsDev;
    MatrixXd matTestPos = transDevHead.apply_trans(matTemp.cast<float>()).cast<double>();
    MatrixXd matDiffPos = matTestPos - matCoilsHead;

    // compute error
    int iNumCoils = matCoilsDev.rows();
    std::vector<double> vecError(iNumCoils);
    for (int i = 0; i < matDiffPos.rows(); ++i) {
        vecError[i] = matDiffPos.row(i).norm();
    }
    return vecError;
}

//=============================================================================================================

mne::DigPointSet HPIFit::getFittedPointSet(const Eigen::MatrixXd& matCoilsDev)
{
    DigPointSet fittedPointSet;
    const int iNumCoils = matCoilsDev.rows();

    for (int i = 0; i < iNumCoils; ++i) {
        DigPoint digPoint;
        digPoint.kind = FIFFV_POINT_HPI;
        digPoint.coord_frame = FIFFV_COORD_DEVICE;
        digPoint.ident = i + 1;
        digPoint.r[0] = matCoilsDev(i, 0);
        digPoint.r[1] = matCoilsDev(i, 1);
        digPoint.r[2] = matCoilsDev(i, 2);

        fittedPointSet.push_back(digPoint);
    }
    return fittedPointSet;
}

//=============================================================================================================

void HPIFit::storeHeadPosition(float fTime,
                               const Eigen::MatrixXf& transDevHead,
                               Eigen::MatrixXd& matPosition,
                               const Eigen::VectorXd& vecGoF,
                               const std::vector<double>& vecError)

{
    Matrix3f matRot = transDevHead.block(0, 0, 3, 3);

    Eigen::Quaternionf quatHPI(matRot);
    double dError = std::accumulate(vecError.begin(), vecError.end(), .0) / vecError.size(); // HPI estimation Error

    matPosition.conservativeResize(matPosition.rows() + 1, 10);
    matPosition(matPosition.rows() - 1, 0) = fTime;
    matPosition(matPosition.rows() - 1, 1) = quatHPI.x();
    matPosition(matPosition.rows() - 1, 2) = quatHPI.y();
    matPosition(matPosition.rows() - 1, 3) = quatHPI.z();
    matPosition(matPosition.rows() - 1, 4) = transDevHead(0, 3);
    matPosition(matPosition.rows() - 1, 5) = transDevHead(1, 3);
    matPosition(matPosition.rows() - 1, 6) = transDevHead(2, 3);
    matPosition(matPosition.rows() - 1, 7) = vecGoF.mean();
    matPosition(matPosition.rows() - 1, 8) = dError;
    matPosition(matPosition.rows() - 1, 9) = 0;
}

//=============================================================================================================

bool HPIFit::compareTransformation(const MatrixX4f& mDevHeadT,
                                   const MatrixX4f& mDevHeadDest,
                                   const float& fThreshRot,
                                   const float& fThreshTrans)
{
    bool bState = false;

    Matrix3f mRot = mDevHeadT.block(0, 0, 3, 3);
    Matrix3f mRotDest = mDevHeadDest.block(0, 0, 3, 3);

    VectorXf vTrans = mDevHeadT.block(0, 3, 3, 1);
    VectorXf vTransDest = mDevHeadDest.block(0, 3, 3, 1);

    Quaternionf quat(mRot);
    Quaternionf quatNew(mRotDest);

    // Compare Rotation
    float fAngle = quat.angularDistance(quatNew);
    fAngle = fAngle * 180 / std::numbers::pi;

    // Compare translation
    float fMove = (vTrans - vTransDest).norm();

    // compare to thresholds and update
    if (fMove > fThreshTrans) {
        mne::Log::info("Large movement: {} mm", fMove * 1000);
        bState = true;
    } else if (fAngle > fThreshRot) {
        mne::Log::info("Large rotation: {} degree", fAngle);
        bState = true;
    } else {
        bState = false;
    }

    return bState;
}
