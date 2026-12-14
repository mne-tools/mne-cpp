//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     gradient_remover.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Removal of the fMRI gradient artifact from EEG recorded during MRI by average artifact subtraction.
 *
 * The scanner's switching gradients add an artifact one to two orders of magnitude larger than the EEG that repeats
 * with every imaging volume (TR). Average artifact subtraction (Allen et al. 2000), as
 * mne.preprocessing.GradientRemover and remove_fmri_gradient_artifact of MNE-Python 1.13 implement it: every TR epoch
 * is detrended, the template of a TR is the weighted mean of the detrended epochs of its neighbouring TRs, and the
 * template is subtracted from the detrended epoch.
 */

#ifndef DSP_GRADIENT_REMOVER_H
#define DSP_GRADIENT_REMOVER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Info;

//=============================================================================================================
/**
 * @brief The neighbouring TRs averaged into the template of a TR (window of mne.preprocessing.GradientRemover; an
 *        even integer n of MNE-Python is {n / 2, n / 2}).
 *
 * @snippet ex_dsp_artifacts/main.cpp gradient_remover_usage
 *
 * @since 3.0.0
 */
struct DSPSHARED_EXPORT GradientTemplateWindow
{
    int before = 4; /**< TRs before the TR. */
    int after = 4;  /**< TRs after the TR. */
};

//=============================================================================================================
/**
 * Average artifact subtraction of the fMRI gradient artifact on a (channels x samples) matrix, as
 * mne.preprocessing.GradientRemover: the TR epochs start at their own onsets and last the median TR spacing; a TR
 * with a full window of neighbours gets the template window.before / total times the mean of the detrended epochs
 * before it plus window.after / total times the mean of those after it; the first window.before and last
 * window.after TRs have no template and are only detrended.
 *
 * @brief Removes the fMRI gradient artifact from EEG by average artifact subtraction.
 *
 * @snippet ex_dsp_artifacts/main.cpp gradient_remover_usage
 *
 * @since 3.0.0
 */
class DSPSHARED_EXPORT GradientRemover
{
public:
    //=========================================================================================================
    /**
     * Prepares the removal.
     *
     * @param[in] data           The EEG (channels x samples).
     * @param[in] tr_onsets      The sample (from 0) at which every TR begins, in increasing order.
     * @param[in] window         The neighbouring TRs of a template.
     * @param[in] tr_tolerance   The largest deviation in samples of a TR spacing from the median spacing.
     *
     * @return The remover, or why the arguments do not fit (fewer than two TRs, onsets not increasing or outside the
     *         data, spacings that deviate more than the tolerance, an empty or negative window).
     */
    static Expected<GradientRemover> create(const Eigen::MatrixXd& data,
                                            const std::vector<Eigen::Index>& tr_onsets,
                                            GradientTemplateWindow window = {},
                                            int tr_tolerance = 0);

    /** @return The template window. */
    GradientTemplateWindow window() const
    {
        return m_window;
    }

    /** @return The samples of a TR epoch: the median TR spacing, rounded half to even. */
    Eigen::Index trSpacing() const
    {
        return m_spacing;
    }

    /** @return The number of TRs. */
    int trCount() const
    {
        return static_cast<int>(m_onsets.size());
    }

    /** @return The number of channels. */
    Eigen::Index channelCount() const
    {
        return m_data.rows();
    }

    //=========================================================================================================
    /**
     * @param[in] n   The TR, from 0.
     *
     * @return The data of TR @p n (channels x trSpacing()), or why there is none (out of range).
     */
    Expected<Eigen::MatrixXd> trData(int n) const;

    //=========================================================================================================
    /**
     * @param[in] n   The TR, from 0.
     *
     * @return The data of TR @p n with the least-squares line of every channel removed (scipy.signal.detrend).
     */
    Expected<Eigen::MatrixXd> detrendedTr(int n) const;

    //=========================================================================================================
    /**
     * @param[in] n   The TR, from 0.
     *
     * @return The artifact template of TR @p n; zero for a TR without a full window of neighbours.
     */
    Expected<Eigen::MatrixXd> trTemplate(int n) const;

    //=========================================================================================================
    /**
     * @param[in] n   The TR, from 0.
     *
     * @return The detrended data of TR @p n minus its template.
     */
    Expected<Eigen::MatrixXd> correctedTr(int n) const;

    //=========================================================================================================
    /**
     * @return The data with every TR epoch replaced by its corrected epoch, in the order of the TRs (a later TR
     *         overwrites the overlap of an earlier one); the samples outside the TRs are unchanged.
     */
    Eigen::MatrixXd correct() const;

private:
    GradientRemover() = default;

    Eigen::MatrixXd templateOf(int n, const std::vector<Eigen::MatrixXd>& detrended) const;

    Eigen::MatrixXd m_data;
    std::vector<Eigen::Index> m_onsets;
    GradientTemplateWindow m_window;
    Eigen::Index m_spacing = 0;
};

//=============================================================================================================
/**
 * Removes the fMRI gradient artifact from data channels in place, as
 * mne.preprocessing.remove_fmri_gradient_artifact(raw, tr_events, window, tr_tol, picks, method="AAS"): the picked
 * rows are replaced by GradientRemover::correct() of them.
 *
 * @param[in, out] data           The recording (channels x samples).
 * @param[in]      info           Its measurement info.
 * @param[in]      tr_onsets      The sample (from the first sample of @p data) at which every TR begins.
 * @param[in]      window         The neighbouring TRs of a template.
 * @param[in]      tr_tolerance   The largest deviation in samples of a TR spacing from the median spacing.
 * @param[in]      picks          The rows to correct; empty for the good data channels (MEG without the reference
 *                                sensors, EEG, sEEG, ECoG, DBS, fNIRS).
 *
 * @return Nothing, or why the artifact cannot be removed (see GradientRemover::create(); a pick outside the data).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> remove_fmri_gradient_artifact(Eigen::MatrixXd& data,
                                                              const mne::Info& info,
                                                              const std::vector<Eigen::Index>& tr_onsets,
                                                              GradientTemplateWindow window = {},
                                                              int tr_tolerance = 0,
                                                              const std::vector<int>& picks = {});

} // namespace mne

#endif // DSP_GRADIENT_REMOVER_H
