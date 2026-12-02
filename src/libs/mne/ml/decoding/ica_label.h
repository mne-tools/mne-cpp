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
 * The strategy is the same as the classic correlation-with-references
 * approach used in @c mne.preprocessing.ICA.find_bads_eog /
 * @c find_bads_ecg: for each component the maximum absolute Pearson
 * correlation with the (possibly multi-channel) EOG and ECG reference
 * traces is computed and compared against per-modality thresholds. A
 * spectral heuristic estimating the fraction of power above 30 Hz is
 * additionally used to flag muscle components, which dominate the
 * high-frequency end of the EEG spectrum. The output is an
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

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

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
 * Spans the four artefact families that account for essentially all
 * non-brain variance in scalp M/EEG — ocular, cardiac and muscular —
 * plus a generic @c Other bucket for components that fail every
 * specific check (line noise, channel pops, residual sensor jumps).
 * @c Brain is the default and means "keep this component in the
 * reconstruction".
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
 * @brief Labels of ICA components against EOG/ECG references and a muscle spectral heuristic.
 *
 * @ref classify walks the rows of the source matrix and applies, in
 * order, the EOG correlation test, the ECG correlation test and the
 * high-frequency muscle test; the first one whose score exceeds its
 * threshold wins, otherwise the component is labelled @c Brain. The
 * thresholds default to the canonical 0.3 used by the MNE-Python
 * helpers and can be tightened or loosened per call. The returned
 * ICALabel holds, per component, the winning @ref ICAComponentLabel and
 * a confidence score in @f$[0, 1]@f$ derived from the underlying
 * statistic (for EOG/ECG: the maximum absolute Pearson correlation with
 * the reference traces; for muscle: the fraction of high-frequency
 * power), as mne_icalabel.label_components returns the labels and their
 * probabilities. @ref artifactComponents returns the indices of the
 * rejected components in the order expected by the ICA reconstruction
 * code, making it a one-liner to wire automatic cleaning into a
 * real-time pipeline.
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
     * Classify each ICA component using reference signals and spectral heuristics.
     *
     * @param[in] matSources   ICA sources (n_components x n_samples).
     * @param[in] matEog       EOG reference channels (n_eog x n_samples). Can be empty.
     * @param[in] matEcg       ECG reference channels (n_ecg x n_samples). Can be empty.
     * @param[in] dSFreq       Sampling frequency in Hz.
     * @param[in] dEogThresh   Correlation threshold for EOG classification (default 0.3).
     * @param[in] dEcgThresh   Correlation threshold for ECG classification (default 0.3).
     *
     * @return The label and confidence of each component.
     *
     * @since 3.0.0
     */
    static ICALabel classify(const Eigen::MatrixXd& matSources,
                             const Eigen::MatrixXd& matEog,
                             const Eigen::MatrixXd& matEcg,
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
     * @return Maximum |r| across reference channels.
     */
    static double maxAbsCorrelation(const Eigen::VectorXd& source,
                                    const Eigen::MatrixXd& matRef);

    //=========================================================================================================
    /**
     * Compute a simple spectral power ratio heuristic for muscle artifact detection.
     * Muscle artifacts typically have high power above 30 Hz.
     *
     * @param[in] source   Source time course (n_samples).
     * @param[in] dSFreq   Sampling frequency in Hz.
     *
     * @return Ratio of high-frequency to total power (0 = no muscle, 1 = all muscle).
     */
    static double muscleScore(const Eigen::VectorXd& source, double dSFreq);

private:
    std::vector<ICAComponentLabel> m_labels; /**< The label of each component. */
    std::vector<double> m_confidences;       /**< The confidence of each component's label. */
};

} // namespace mne

#endif // ML_DECODING_ICA_LABEL_H
