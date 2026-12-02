//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bad_channel_detector.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Implementation of BadChannelDetector.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "bad_channel_detector.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <cmath>
#include <algorithm>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// PRIVATE
//=============================================================================================================

double BadChannelDetector::pearsonCorr(const RowVectorXd& a, const RowVectorXd& b)
{
    if (a.size() != b.size() || a.size() == 0)
        return 0.0;

    RowVectorXd ac = a.array() - a.mean();
    RowVectorXd bc = b.array() - b.mean();

    double normA = ac.norm();
    double normB = bc.norm();
    if (normA < 1e-30 || normB < 1e-30)
        return 0.0;

    return ac.dot(bc) / (normA * normB);
}

//=============================================================================================================

double BadChannelDetector::median(std::vector<double> values)
{
    if (values.empty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const int n = static_cast<int>(values.size());
    if (n % 2 == 1)
        return values[n / 2];
    return 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

//=============================================================================================================
// PUBLIC
//=============================================================================================================

std::vector<int> BadChannelDetector::detect(const MatrixXd& matData,
                                            const Params& params)
{
    std::vector<int> flat = detectFlat(matData, params.dFlatThreshold);
    std::vector<int> noisy = detectHighVariance(matData, params.dVarZThresh);
    std::vector<int> low = detectLowCorrelation(matData, params.dCorrThresh, params.iNeighbours);

    // Union without duplicates
    std::vector<bool> flagged(static_cast<int>(matData.rows()), false);
    for (int i : flat)
        if (i >= 0 && i < matData.rows())
            flagged[i] = true;
    for (int i : noisy)
        if (i >= 0 && i < matData.rows())
            flagged[i] = true;
    for (int i : low)
        if (i >= 0 && i < matData.rows())
            flagged[i] = true;

    std::vector<int> result;
    for (int i = 0; i < static_cast<int>(matData.rows()); ++i) {
        if (flagged[i])
            result.push_back(i);
    }
    return result;
}

//=============================================================================================================

std::vector<int> BadChannelDetector::detectFlat(const MatrixXd& matData,
                                                double dThreshold)
{
    std::vector<int> bad;
    for (int ch = 0; ch < matData.rows(); ++ch) {
        const RowVectorXd row = matData.row(ch);
        double ptp = row.maxCoeff() - row.minCoeff();
        if (ptp < dThreshold)
            bad.push_back(ch);
    }
    return bad;
}

//=============================================================================================================

std::vector<int> BadChannelDetector::detectHighVariance(const MatrixXd& matData,
                                                        double dZThresh)
{
    const int nCh = static_cast<int>(matData.rows());
    if (nCh < 3)
        return {}; // Cannot compute meaningful statistics with < 3 channels

    // Compute per-channel standard deviation
    std::vector<double> stds(nCh);
    for (int ch = 0; ch < nCh; ++ch) {
        const RowVectorXd row = matData.row(ch);
        double mean = row.mean();
        double var = (row.array() - mean).square().mean();
        stds[ch] = std::sqrt(var);
    }

    // Median and MAD of std across channels
    double med = median(stds);

    std::vector<double> absDevs(nCh);
    for (int ch = 0; ch < nCh; ++ch)
        absDevs[ch] = std::abs(stds[ch] - med);
    double mad = median(absDevs);

    // Consistency factor: MAD -> sigma for Gaussian = 1.4826
    double sigma = 1.4826 * mad;

    // If the robust scale collapses because most channels are identical and only
    // a few are outliers, fall back to the classical std-dev across channel stds.
    if (sigma < 1e-30) {
        double meanStd = 0.0;
        for (double value : stds) {
            meanStd += value;
        }
        meanStd /= static_cast<double>(nCh);

        double varStd = 0.0;
        for (double value : stds) {
            const double diff = value - meanStd;
            varStd += diff * diff;
        }
        sigma = std::sqrt(varStd / static_cast<double>(nCh));
    }

    if (sigma < 1e-30)
        return {}; // All channels identical (e.g. all zeros)

    std::vector<int> bad;
    for (int ch = 0; ch < nCh; ++ch) {
        double z = (stds[ch] - med) / sigma;
        if (z > dZThresh)
            bad.push_back(ch);
    }
    return bad;
}

//=============================================================================================================

std::vector<int> BadChannelDetector::detectLowCorrelation(const MatrixXd& matData,
                                                          double dCorrThresh,
                                                          int iNeighbours)
{
    const int nCh = static_cast<int>(matData.rows());
    if (nCh < 2)
        return {};

    std::vector<int> bad;

    for (int ch = 0; ch < nCh; ++ch) {
        int nValid = 0;
        double sumC = 0.0;

        int lo = std::max(0, ch - iNeighbours);
        int hi = std::min(nCh - 1, ch + iNeighbours);

        for (int nb = lo; nb <= hi; ++nb) {
            if (nb == ch)
                continue;
            double c = std::abs(pearsonCorr(matData.row(ch), matData.row(nb)));
            sumC += c;
            ++nValid;
        }

        if (nValid == 0)
            continue;

        double meanCorr = sumC / static_cast<double>(nValid);
        if (meanCorr < dCorrThresh)
            bad.push_back(ch);
    }

    return bad;
}
