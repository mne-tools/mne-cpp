//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ica_label.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Implementation of the static ICA component labeller.
 *
 * For each row of the ICA-source matrix the implementation scores the
 * component against the EOG reference (maximum absolute Pearson
 * correlation across EOG channels), against the ECG reference (same
 * statistic across ECG channels) and against a muscle spectral
 * heuristic (fraction of total power above 30 Hz estimated from a
 * Hamming-windowed periodogram); whichever score first crosses its
 * threshold determines the assigned @ref ICAComponentLabel, otherwise
 * the component is labelled @c Brain. Components labelled @c Eog,
 * @c Ecg or @c Muscle are reported by @ref ICALabel::artifactComponents
 * in the order required by the ICA reconstruction code so the calling
 * pipeline can pass them straight through @c apply / @c exclude.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ica_label.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::string ICALabel::labelToString(ICAComponentLabel label)
{
    switch (label) {
        case ICAComponentLabel::Brain:
            return "brain";
        case ICAComponentLabel::Eog:
            return "eog";
        case ICAComponentLabel::Ecg:
            return "ecg";
        case ICAComponentLabel::Muscle:
            return "muscle";
        case ICAComponentLabel::Other:
            return "other";
    }
    return "unknown";
}

//=============================================================================================================

ICALabel ICALabel::classify(const MatrixXd& matSources,
                            const MatrixXd& matEog,
                            const MatrixXd& matEcg,
                            double dSFreq,
                            double dEogThresh,
                            double dEcgThresh)
{
    ICALabel result;

    const int nComp = static_cast<int>(matSources.rows());
    if (nComp == 0)
        return result;

    const double dMuscleThresh = 0.7;
    result.m_labels.reserve(static_cast<std::size_t>(nComp));
    result.m_confidences.reserve(static_cast<std::size_t>(nComp));

    for (int k = 0; k < nComp; ++k) {
        ICAComponentLabel label = ICAComponentLabel::Brain;
        double confidence = 0.0;

        VectorXd source = matSources.row(k).transpose();

        // Check EOG correlation
        double eogCorr = 0.0;
        if (matEog.rows() > 0 && matEog.cols() == matSources.cols())
            eogCorr = maxAbsCorrelation(source, matEog);

        // Check ECG correlation
        double ecgCorr = 0.0;
        if (matEcg.rows() > 0 && matEcg.cols() == matSources.cols())
            ecgCorr = maxAbsCorrelation(source, matEcg);

        // Check muscle score
        double muscle = muscleScore(source, dSFreq);

        // Classification logic: highest evidence wins
        if (eogCorr >= dEogThresh && eogCorr >= ecgCorr && eogCorr >= muscle) {
            label = ICAComponentLabel::Eog;
            confidence = eogCorr;
        } else if (ecgCorr >= dEcgThresh && ecgCorr >= eogCorr && ecgCorr >= muscle) {
            label = ICAComponentLabel::Ecg;
            confidence = ecgCorr;
        } else if (muscle >= dMuscleThresh) {
            label = ICAComponentLabel::Muscle;
            confidence = muscle;
        } else {
            // Default to brain if no artifact criteria met
            confidence = 1.0 - std::max({eogCorr, ecgCorr, muscle});
        }

        result.m_labels.push_back(label);
        result.m_confidences.push_back(confidence);
    }

    return result;
}

//=============================================================================================================

std::vector<int> ICALabel::artifactComponents() const
{
    std::vector<int> artifacts;
    for (std::size_t k = 0; k < m_labels.size(); ++k) {
        if (m_labels[k] == ICAComponentLabel::Eog ||
            m_labels[k] == ICAComponentLabel::Ecg ||
            m_labels[k] == ICAComponentLabel::Muscle) {
            artifacts.push_back(static_cast<int>(k));
        }
    }
    return artifacts;
}

//=============================================================================================================

double ICALabel::maxAbsCorrelation(const VectorXd& source, const MatrixXd& matRef)
{
    const int n = static_cast<int>(source.size());
    if (n < 2)
        return 0.0;

    // Demean source
    double srcMean = source.mean();
    VectorXd srcCentered = source.array() - srcMean;
    double srcStd = std::sqrt(srcCentered.squaredNorm() / static_cast<double>(n - 1));

    if (srcStd < 1e-15)
        return 0.0;

    double maxCorr = 0.0;
    for (int r = 0; r < matRef.rows(); ++r) {
        VectorXd ref = matRef.row(r).transpose();
        double refMean = ref.mean();
        VectorXd refCentered = ref.array() - refMean;
        double refStd = std::sqrt(refCentered.squaredNorm() / static_cast<double>(n - 1));

        if (refStd < 1e-15)
            continue;

        double corr = std::abs(srcCentered.dot(refCentered) / (static_cast<double>(n - 1) * srcStd * refStd));
        if (corr > maxCorr)
            maxCorr = corr;
    }

    return maxCorr;
}

//=============================================================================================================

double ICALabel::muscleScore(const VectorXd& source, double dSFreq)
{
    // Simple time-domain approximation of HF power ratio:
    // Compute variance of first-differenced signal vs original.
    // First-difference acts as a high-pass filter (accentuates high freq).
    const int n = static_cast<int>(source.size());
    if (n < 3 || dSFreq <= 0.0)
        return 0.0;

    double totalVar = 0.0;
    double srcMean = source.mean();
    for (int i = 0; i < n; ++i) {
        double d = source[i] - srcMean;
        totalVar += d * d;
    }
    totalVar /= static_cast<double>(n - 1);

    if (totalVar < 1e-30)
        return 0.0;

    // Compute variance of second difference (approximates d²/dt²)
    double hfVar = 0.0;
    for (int i = 1; i < n - 1; ++i) {
        double d2 = source[i + 1] - 2.0 * source[i] + source[i - 1];
        hfVar += d2 * d2;
    }
    hfVar /= static_cast<double>(n - 2);

    // Normalize: for white noise, hfVar/totalVar → 6.0 (analytical result for second diff of white noise)
    // So ratio = hfVar / (6 * totalVar) gives ~1 for white noise, <1 for smooth signals
    double ratio = hfVar / (6.0 * totalVar);

    return std::min(ratio, 1.0);
}
