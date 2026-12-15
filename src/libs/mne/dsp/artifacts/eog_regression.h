//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eog_regression.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Declaration of EOGRegression — EOG artifact removal via linear regression.
 *
 * Fits a least-squares model from EOG channels to all other channels and subtracts the
 * predicted EOG contribution. This mirrors MNE-Python's mne.preprocessing.EOGRegression.
 */

#ifndef EOG_REGRESSION_DSP_H
#define EOG_REGRESSION_DSP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Remove EOG artifacts via linear regression.
 *
 * As mne.preprocessing.EOGRegression: fits data_ch = beta * EOG + residual on time-demeaned
 * signals for every good data channel and subtracts beta times the demeaned EOG.
 *
 * @snippet ex_dsp_artifacts/main.cpp eog_regression_usage
 */
class DSPSHARED_EXPORT EOGRegression
{
public:
    //=========================================================================================================
    /**
     * Constructs a default EOGRegression object.
     */
    EOGRegression() = default;

    //=========================================================================================================
    /**
     * @brief Fit regression coefficients from EOG to all other channels.
     *
     * Ordinary least squares on demeaned signals: beta = T * E^T * (E * E^T)^{-1}, T being the
     * good data channels (InfoBase::pick_data_channels without the bads).
     *
     * @param[in] data         Data matrix (n_channels x n_times).
     * @param[in] info         Measurement info (identifies EOG channels by kind == FIFFV_EOG_CH).
     * @param[in] eogChannels  Optional explicit EOG channel names. If empty, the good channels of kind FIFFV_EOG_CH.
     */
    void fit(const Eigen::MatrixXd& data,
             const mne::Info& info,
             const mne::StringList& eogChannels = {});

    //=========================================================================================================
    /**
     * @brief Apply the fitted regression to remove EOG artifacts in-place.
     *
     * Subtracts beta times the demeaned EOG from the channels fit() regressed, found by name in @p info.
     * fit() must be called first; data missing a fitted channel stays unchanged.
     *
     * @param[in,out] data   Data matrix (n_channels x n_times). Modified in-place.
     * @param[in]     info   Measurement info of the data.
     */
    void apply(Eigen::MatrixXd& data,
               const mne::Info& info) const;

    //=========================================================================================================
    /**
     * @brief Convenience: fit and apply in one step.
     *
     * @param[in,out] data         Data matrix (n_channels x n_times). Modified in-place.
     * @param[in]     info         Measurement info.
     * @param[in]     eogChannels  Optional explicit EOG channel names.
     */
    static void fitApply(Eigen::MatrixXd& data,
                         const mne::Info& info,
                         const mne::StringList& eogChannels = {});

    //=========================================================================================================
    /**
     * @brief Returns the fitted regression coefficients.
     * @return Matrix (n_non_eog_channels x n_eog_channels).
     */
    const Eigen::MatrixXd& coefficients() const
    {
        return m_matBeta;
    }

    //=========================================================================================================
    /**
     * @brief Returns true if fit() has been called successfully.
     *
     * @return True if regression coefficients are available, false otherwise.
     */
    bool isFitted() const
    {
        return m_bFitted;
    }

    //=========================================================================================================
    /**
     * A fitted regression from its coefficients, as read_eog_regression() restores MNE-Python's EOGRegression.
     *
     * @param[in] coefficients   coef_: one row per data channel, one column per artifact channel.
     * @param[in] targetNames    The data channels, in the order of the rows.
     * @param[in] eogNames       The artifact channels, in the order of the columns.
     * @param[in] info           The measurement info the regression was fitted on (info_); may be null.
     *
     * @return The regression, or one that is not fitted if the names do not match the coefficients.
     *
     * @since 3.0.0
     */
    static EOGRegression fromCoefficients(Eigen::MatrixXd coefficients, mne::StringList targetNames, mne::StringList eogNames, std::shared_ptr<const mne::Info> info = nullptr);

    /** @return The regressed data channels, in the order of the rows of coefficients(). @since 3.0.0 */
    const mne::StringList& targetNames() const
    {
        return m_targetNames;
    }

    /** @return The artifact (EOG) channels, in the order of the columns of coefficients(). @since 3.0.0 */
    const mne::StringList& eogNames() const
    {
        return m_eogNames;
    }

    /** @return The measurement info the regression was fitted on, as MNE-Python's info_; null when not known. @since 3.0.0 */
    const std::shared_ptr<const mne::Info>& info() const
    {
        return m_info;
    }

private:
    Eigen::MatrixXd m_matBeta;               /**< Regression coefficients (n_targets x n_eog). */
    mne::StringList m_eogNames;              /**< Names of the fitted EOG channels. */
    mne::StringList m_targetNames;           /**< Names of the regressed data channels. */
    bool m_bFitted = false;                  /**< Whether fit() has been called. */
    std::shared_ptr<const mne::Info> m_info; /**< The info of the fitted data (MNE-Python's info_). */
};

} // namespace mne

#endif // EOG_REGRESSION_DSP_H
