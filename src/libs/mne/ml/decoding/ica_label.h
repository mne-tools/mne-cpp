//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ica_label.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Automatic ICA component labelling for artefact identification on M/EEG.
 *
 * After an independent-component analysis decomposition of an M/EEG
 * recording the analyst is left with one source time course per
 * component and must decide which sources represent brain activity and
 * which are physiological or technical artefacts (eye blinks, lateral
 * eye movements, heart-beat, muscle tonus, line noise). Doing that by
 * hand is the dominant bottleneck of the cleaning pipeline; this
 * module replaces it with a deterministic, reference-driven
 * classifier that is fast enough to run in the GUI on every fit.
 *
 * Each component is scored by its maximum absolute Pearson correlation
 * with the EOG and ECG references and by a second-difference heuristic
 * for muscle activity. These are deterministic scores, not probabilities
 * from a trained model or measurements of power above a fixed frequency.
 * The output is an
 * @ref mne::ICALabel holding the assigned
 * @ref mne::ICAComponentLabel "ICAComponentLabel" and a confidence score in @f$[0, 1]@f$ per
 * component that the higher-level workflow can threshold or visualise.
 * There is no learned model file, which makes the labelling fully
 * reproducible.
 */

#ifndef ML_DECODING_ICA_LABEL_H
#define ML_DECODING_ICA_LABEL_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/ml/ml_global.h>
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>


//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Categorical label assigned to a single ICA component.
 *
 * The classifier flags ocular, cardiac and muscle artefacts. Its default
 * @c Brain means "keep this component", not proof of a neural origin.
 * @c Other is reserved for externally assigned labels.
 */
enum class ICAComponentLabel
{
    Brain,
    Eog,
    Ecg,
    Muscle,
    Other
};

//=============================================================================================================
/**
 * @brief Labels of ICA components against EOG/ECG references and a muscle activity heuristic.
 *
 * A reference wins if its absolute correlation reaches its threshold and
 * is at least as large as both other scores. Ties favour EOG over ECG.
 * Otherwise a muscle score of at least 0.7 gives @c Muscle. Remaining
 * components receive @c Brain with confidence one minus the largest score.
 * @ref artifactComponents returns the rejected indices in component order.
 *
 * The two scoring primitives — @ref maxAbsCorrelation and
 * @ref muscleScore — are exposed publicly so an interactive viewer can
 * display the per-component evidence behind each decision and let the
 * user override the label without having to recompute the ICA itself.
 *
 * @snippet ex_decoding/main.cpp ica_label_classify
 */
class MLSHARED_EXPORT ICALabel
{
public:
    //=========================================================================================================
    /**
     * Classify each ICA component using reference signals and second differences.
     * All views are column-major. Empty or length-mismatched references contribute zero.
     *
     * @param[in] matSources   ICA sources (n_components x n_samples).
     * @param[in] matEog       EOG reference channels (n_eog x n_samples).
     * @param[in] matEcg       ECG reference channels (n_ecg x n_samples).
     * @param[in] dSFreq       Sampling frequency in Hz.
     * @param[in] dEogThresh   Correlation threshold for EOG classification (default 0.3).
     * @param[in] dEcgThresh   Correlation threshold for ECG classification (default 0.3).
     *
     * @return The label and confidence of each component.
     *
     * @since 3.0.0
     */
    static ICALabel classify(MatrixView<const double> matSources,
                             MatrixView<const double> matEog,
                             MatrixView<const double> matEcg,
                             double dSFreq,
                             double dEogThresh = 0.3,
                             double dEcgThresh = 0.3);

    //=========================================================================================================
    /**
     * @return The number of labelled components.
     *
     * @since 3.0.0
     */
    std::size_t size() const noexcept
    {
        return m_labels.size();
    }

    //=========================================================================================================
    /**
     * @return The label of each component, in component order.
     *
     * @since 3.0.0
     */
    const std::vector<ICAComponentLabel>& labels() const noexcept
    {
        return m_labels;
    }

    //=========================================================================================================
    /**
     * @return The confidence score in [0, 1] of each component's label, in component order.
     *
     * @since 3.0.0
     */
    const std::vector<double>& confidences() const noexcept
    {
        return m_confidences;
    }

    //=========================================================================================================
    /**
     * Extract indices of artifact components (EOG, ECG, muscle).
     *
     * @return 0-based indices of artifact components.
     *
     * @since 3.0.0
     */
    std::vector<int> artifactComponents() const;

    //=========================================================================================================
    /**
     * The name of a label, as mne_icalabel writes it.
     *
     * @param[in] label   The label.
     *
     * @return "brain", "eog", "ecg", "muscle" or "other".
     *
     * @since 3.0.0
     */
    static std::string labelToString(ICAComponentLabel label);

    //=========================================================================================================
    /**
     * Compute the maximum absolute Pearson correlation between a source and reference channels.
     *
     * @param[in] source   Source time course (n_samples).
     * @param[in] matRef   Reference channels (n_ref x n_samples).
     *
     * @return Maximum absolute correlation, or zero for mismatched lengths or no usable pairs.
     * @since 3.0.0
     */
    static double maxAbsCorrelation(VectorView<const double> source, MatrixView<const double> matRef);

    //=========================================================================================================
    /**
     * Divide the mean squared second difference by six times the sample variance.
     * This measures roughness relative to white noise, not power in a fixed band.
     *
     * @param[in] source   Source time course (n_samples).
     * @param[in] dSFreq   Sampling frequency in Hz. A nonpositive value disables scoring.
     *
     * @return Roughness capped at one, or zero for a constant or too short signal.
     * @since 3.0.0
     */
    static double muscleScore(VectorView<const double> source, double dSFreq);

private:
    std::vector<ICAComponentLabel> m_labels; /**< The label of each component. */
    std::vector<double> m_confidences;       /**< The confidence of each component's label. */
};

} // namespace mne

#endif // ML_DECODING_ICA_LABEL_H
