//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     resolution_matrix.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of the resolution-matrix analytics declared in @c resolution_matrix.h.
 *
 * Implements the @c K·L product, per-source PSF / CTF extraction,
 * distance-weighted spatial spread and peak-localisation error against
 * a 3-D position table. All operations are dense Eigen matmuls — no
 * iteration is needed because the resolution matrix is computed once
 * per inverse operator and re-used to characterise every source point.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "resolution_matrix.h"
#include "inverse_operator.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/channel_name.h>
#include <mne/core/info.h>
#include <mne/core/named_matrix.h>
#include <mne/fwd/forward.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

MatrixXd ResolutionMatrix::compute(const MatrixXd& matInverseKernel,
                                   const MatrixXd& matLeadField)
{
    if (matInverseKernel.cols() != matLeadField.rows()) {
        mne::Log::warning("[ResolutionMatrix::compute] Dimension mismatch: inverse kernel cols {} != lead field rows {}", matInverseKernel.cols(), matLeadField.rows());
        return MatrixXd();
    }

    return matInverseKernel * matLeadField;
}

//=============================================================================================================

VectorXd ResolutionMatrix::getPsf(const MatrixXd& matResolution, int iSourceIdx)
{
    if (iSourceIdx < 0 || iSourceIdx >= matResolution.cols()) {
        mne::Log::warning("[ResolutionMatrix::getPsf] Index out of range: {}", iSourceIdx);
        return VectorXd();
    }

    return matResolution.col(iSourceIdx);
}

//=============================================================================================================

VectorXd ResolutionMatrix::getCtf(const MatrixXd& matResolution, int iSourceIdx)
{
    if (iSourceIdx < 0 || iSourceIdx >= matResolution.rows()) {
        mne::Log::warning("[ResolutionMatrix::getCtf] Index out of range: {}", iSourceIdx);
        return VectorXd();
    }

    return matResolution.row(iSourceIdx).transpose();
}

//=============================================================================================================

MatrixXd ResolutionMatrix::getPsfs(const MatrixXd& matResolution,
                                   const VectorXi& vecSourceIdx)
{
    const int nIdx = static_cast<int>(vecSourceIdx.size());
    MatrixXd result(matResolution.rows(), nIdx);

    for (int i = 0; i < nIdx; ++i) {
        if (vecSourceIdx[i] >= 0 && vecSourceIdx[i] < matResolution.cols())
            result.col(i) = matResolution.col(vecSourceIdx[i]);
        else
            result.col(i).setZero();
    }

    return result;
}

//=============================================================================================================

MatrixXd ResolutionMatrix::getCtfs(const MatrixXd& matResolution,
                                   const VectorXi& vecSourceIdx)
{
    const int nIdx = static_cast<int>(vecSourceIdx.size());
    MatrixXd result(nIdx, matResolution.cols());

    for (int i = 0; i < nIdx; ++i) {
        if (vecSourceIdx[i] >= 0 && vecSourceIdx[i] < matResolution.rows())
            result.row(i) = matResolution.row(vecSourceIdx[i]);
        else
            result.row(i).setZero();
    }

    return result;
}

//=============================================================================================================

VectorXd ResolutionMatrix::spatialSpread(const MatrixXd& matResolution,
                                         const MatrixX3d& matPositions)
{
    const int nSrc = static_cast<int>(matResolution.rows());
    VectorXd spread(nSrc);

    for (int s = 0; s < nSrc; ++s) {
        // PSF = column s (or row s for CTF-based; here we use PSF convention)
        VectorXd psf = matResolution.col(s).cwiseAbs2();
        double psfSum = psf.sum();
        if (psfSum < 1e-30) {
            spread[s] = 0.0;
            continue;
        }

        double weighted = 0.0;
        for (int j = 0; j < nSrc; ++j)
            weighted += psf[j] * (matPositions.row(j) - matPositions.row(s)).squaredNorm();
        spread[s] = std::sqrt(weighted / psfSum);
    }

    return spread;
}

//=============================================================================================================

VectorXd ResolutionMatrix::peakLocalisationError(const MatrixXd& matResolution,
                                                 const MatrixX3d& matPositions)
{
    const int nSrc = static_cast<int>(matResolution.rows());
    VectorXd ple(nSrc);

    for (int s = 0; s < nSrc; ++s) {
        // Find peak of PSF (column s)
        VectorXd psf = matResolution.col(s).cwiseAbs();
        Index peakIdx = 0;
        psf.maxCoeff(&peakIdx);

        ple[s] = (matPositions.row(peakIdx) - matPositions.row(s)).norm();
    }

    return ple;
}

//=============================================================================================================

MatrixXd ResolutionMatrix::compute(const Forward& fwd,
                                   const InverseOperator& inv,
                                   [[maybe_unused]] const Info& info)
{
    // Get the inverse kernel (nSources x nChannels)
    const MatrixXd& kernel = const_cast<InverseOperator&>(inv).getKernel();
    if (kernel.rows() == 0 || kernel.cols() == 0) {
        mne::Log::warning("[ResolutionMatrix::compute] Inverse kernel is empty. Make sure the inverse operator has been prepared (assemble_kernel).");
        return MatrixXd();
    }

    if (fwd.sol.data.rows() == 0) {
        mne::Log::warning("[ResolutionMatrix::compute] Forward solution is empty.");
        return MatrixXd();
    }
    // A loose inverse kernel is in surface coordinates; rotate a Cartesian free forward to match
    // (mne-python _convert_forward_match_inv).
    Forward matched = fwd;
    const bool looseInverse = inv.orient_prior.data.size() > 0 && (inv.orient_prior.data.array() < 1.0).any();
    if (looseInverse && !matched.isFixedOrient())
        matched.convert_to_surf_ori();

    // The kernel's columns are the inverse operator's channels; pick those rows of the gain by name, as
    // mne-python's make_inverse_resolution_matrix does.
    MatrixXd gain = matched.sol.data;
    const StringList& invChannels = inv.eigen_fields.col_names;
    if (static_cast<int>(invChannels.size()) == kernel.cols() && static_cast<int>(matched.sol.row_names.size()) == gain.rows()) {
        MatrixXd picked(kernel.cols(), gain.cols());
        for (int c = 0; c < static_cast<int>(invChannels.size()); ++c) {
            const int row = static_cast<int>(mne::channel_index(matched.sol.row_names, invChannels[c]));
            if (row < 0) {
                mne::Log::warning("[ResolutionMatrix::compute] Channel {} is not in the forward solution.", invChannels[c]);
                return MatrixXd();
            }
            picked.row(c) = gain.row(row);
        }
        gain = picked;
    }

    // Verify dimension compatibility
    if (kernel.cols() != gain.rows()) {
        mne::Log::warning("[ResolutionMatrix::compute] Dimension mismatch: kernel is {} x {}, gain is {} x {}", kernel.rows(), kernel.cols(), gain.rows(), gain.cols());
        return MatrixXd();
    }

    return kernel * gain;
}

//=============================================================================================================

double ResolutionMatrix::peakLocalisationError(
    const Vector3d& truePos,
    const Vector3d& estimatedPos)
{
    return (truePos - estimatedPos).norm();
}

//=============================================================================================================

double ResolutionMatrix::spatialDispersion(
    const VectorXd& sourceAmplitudes,
    const MatrixXd& sourcePositions,
    int peakIndex)
{
    const auto nSources = static_cast<int>(sourceAmplitudes.size());
    Vector3d peakPos = sourcePositions.row(peakIndex);

    double weightedSum = 0.0;
    double totalWeight = 0.0;

    for (int k = 0; k < nSources; ++k) {
        double absAmp = std::abs(sourceAmplitudes(k));
        double dist = (sourcePositions.row(k).transpose() - peakPos).norm();
        weightedSum += dist * absAmp;
        totalWeight += absAmp;
    }

    if (totalWeight < 1e-10) {
        return 0.0;
    }

    return weightedSum / totalWeight;
}

//=============================================================================================================

int ResolutionMatrix::findPeakIndex(const VectorXd& sourceAmplitudes)
{
    int peakIdx = 0;
    sourceAmplitudes.cwiseAbs().maxCoeff(&peakIdx);
    return peakIdx;
}
