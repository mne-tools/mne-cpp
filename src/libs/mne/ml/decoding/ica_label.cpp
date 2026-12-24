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
 * statistic across ECG channels) and against a muscle heuristic based
 * on second differences. Components labelled @c Eog,
 * @c Ecg or @c Muscle are reported by @ref ICALabel::artifactComponents
 * in the order required by the ICA reconstruction code so the calling
 * pipeline can pass them straight through @c apply / @c exclude.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "ica_label.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

// Subtracting the first value keeps a constant trace exactly constant even with a non-binary DC offset.
double trace_mean(std::size_t n, const auto& sample)
{
    const double origin = sample(0);
    double sum = 0.0;
    for (std::size_t i = 1; i < n; ++i) {
        sum += sample(i) - origin;
    }
    return origin + sum / static_cast<double>(n);
}

} // namespace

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

ICALabel ICALabel::classify(MatrixView<const double> matSources,
                            MatrixView<const double> matEog,
                            MatrixView<const double> matEcg,
                            double dSFreq,
                            double dEogThresh,
                            double dEcgThresh)
{
    ICALabel result;

    const auto nComp = matSources.extent(0);
    if (nComp == 0)
        return result;

    const double dMuscleThresh = 0.7;
    result.m_labels.reserve(nComp);
    result.m_confidences.reserve(nComp);
    std::vector<double> source(matSources.extent(1));

    for (std::size_t k = 0; k < nComp; ++k) {
        ICAComponentLabel label = ICAComponentLabel::Brain;
        double confidence = 0.0;

        for (std::size_t t = 0; t < source.size(); ++t) {
            source[t] = matSources[k, t];
        }
        const double eogCorr = maxAbsCorrelation(source, matEog);
        const double ecgCorr = maxAbsCorrelation(source, matEcg);
        const double muscle = muscleScore(source, dSFreq);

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

double ICALabel::maxAbsCorrelation(VectorView<const double> source, MatrixView<const double> matRef)
{
    const auto n = source.size();
    if (n < 2 || matRef.extent(0) == 0 || matRef.extent(1) != n)
        return 0.0;

    const double srcMean = trace_mean(n, [&](std::size_t t) { return source[t]; });
    double srcSum = 0.0;
    for (const double value : source) {
        const double centered = value - srcMean;
        srcSum += centered * centered;
    }
    const double minSum = 1e-30 * static_cast<double>(n - 1);
    if (srcSum < minSum)
        return 0.0;

    double maxCorr = 0.0;
    for (std::size_t r = 0; r < matRef.extent(0); ++r) {
        const double refMean = trace_mean(n, [&](std::size_t t) { return matRef[r, t]; });
        double refSum = 0.0;
        double cross = 0.0;
        for (std::size_t t = 0; t < n; ++t) {
            const double centered = matRef[r, t] - refMean;
            refSum += centered * centered;
            cross += (source[t] - srcMean) * centered;
        }
        if (refSum >= minSum) {
            maxCorr = std::max(maxCorr, std::abs(cross) / (std::sqrt(srcSum) * std::sqrt(refSum)));
        }
    }
    return std::min(maxCorr, 1.0);
}

//=============================================================================================================

double ICALabel::muscleScore(VectorView<const double> source, double dSFreq)
{
    const auto n = source.size();
    if (n < 3 || dSFreq <= 0.0)
        return 0.0;

    double totalVar = 0.0;
    const double srcMean = trace_mean(n, [&](std::size_t t) { return source[t]; });
    for (const double value : source) {
        const double d = value - srcMean;
        totalVar += d * d;
    }
    totalVar /= static_cast<double>(n - 1);

    if (totalVar < 1e-30)
        return 0.0;

    // Compute variance of second difference (approximates d²/dt²)
    double hfVar = 0.0;
    for (std::size_t i = 1; i < n - 1; ++i) {
        double d2 = source[i + 1] - 2.0 * source[i] + source[i - 1];
        hfVar += d2 * d2;
    }
    hfVar /= static_cast<double>(n - 2);

    // Normalize: for white noise, hfVar/totalVar → 6.0 (analytical result for second diff of white noise)
    // So ratio = hfVar / (6 * totalVar) gives ~1 for white noise, <1 for smooth signals
    double ratio = hfVar / (6.0 * totalVar);

    return std::min(ratio, 1.0);
}
