//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     evoked_values.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    The measured values of a dipole fit, picked from an Evoked in MNE-C's single precision.
 *
 * The dipole fit (MNE-C @c fit_dipoles.c) reads the measured field at each fit time from the
 * averaged data in single precision: @ref mne::detail::EvokedValues holds the fit channels of an
 * @ref mne::Evoked as floats and interpolates or integrates them in time as MNE-C's
 * @c mne_get_values_from_data did; @ref mne::detail::adjust_baseline corrects the baseline in
 * single precision as MNE-C's @c mne_adjust_baselines. Both are private to mne_inv; the tests compile them.
 */

#ifndef INV_EVOKED_VALUES_H
#define INV_EVOKED_VALUES_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/inv_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <span>
#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne::detail
//=============================================================================================================

namespace mne
{
class Evoked;
}

namespace mne::detail
{

//=============================================================================================================
/**
 * The fit channels of an evoked response in single precision, time-major (MNE-C @c mneMeasDataSet).
 *
 * @brief Measured values of a dipole fit.
 */
struct EvokedValues
{
    using RowMajorMatrixXf = Eigen::Matrix<float, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>;

    //=========================================================================================================
    /**
     * Picks channels of an evoked response, in the order of @p names, as MNE-C's @c mne_read_meas_data.
     *
     * @param[in] evoked   The evoked response.
     * @param[in] names    The channels to pick; all MEG and EEG channels if empty.
     *
     * @return The values, or nullopt if a channel is missing.
     *
     * @since 3.0.0
     */
    static std::optional<EvokedValues> pick(const mne::Evoked& evoked, std::span<const std::string> names);

    //=========================================================================================================
    /**
     * The values of all channels at a time, interpolated between samples or integrated over a window.
     *
     * @param[in]  time      Time (s).
     * @param[in]  integ     Integration window (s); 0 for a single time point.
     * @param[in]  use_abs   Take absolute values.
     * @param[out] value     One value per channel (at most the number of channels).
     *
     * @return 0 on success, -1 if the time is outside the data.
     *
     * @since 3.0.0
     */
    int values_at_time(float time, float integ, bool use_abs, Eigen::Ref<Eigen::VectorXf> value) const;

    //=========================================================================================================
    /**
     * The values of all channels of a channel-major data segment at a time, interpolated or integrated.
     *
     * @param[in]  time      Time (s).
     * @param[in]  integ     Integration window (s); 0 for a single time point.
     * @param[in]  data      The segment, one row per channel.
     * @param[in]  tmin      Time of the first sample (s).
     * @param[in]  sfreq     Sampling frequency (Hz).
     * @param[in]  use_abs   Take absolute values.
     * @param[out] value     One value per row of @p data.
     *
     * @return 0 on success, -1 if the time is outside the segment or @p value has the wrong size.
     *
     * @since 3.0.0
     */
    static int values_from_channel_data(float time, float integ, const Eigen::Ref<const RowMajorMatrixXf>& data,
                                        float tmin, float sfreq, bool use_abs, Eigen::Ref<Eigen::VectorXf> value);

    Eigen::MatrixXf data; /**< The values, one row per sample and one column per channel. */
    float tmin = 0.0f;    /**< Time of the first sample (s). */
    float tstep = 0.0f;   /**< Sampling interval (s). */
    int np = 0;           /**< Number of samples. */
    int nave = 1;         /**< Number of averaged responses. */
};

//=============================================================================================================
/**
 * Subtracts the mean of a baseline window from every channel of an evoked response, in single
 * precision as MNE-C's @c mne_adjust_baselines; the data are left as floats.
 *
 * @param[in, out] evoked   The evoked response.
 * @param[in]      bmin     Start of the baseline (s).
 * @param[in]      bmax     End of the baseline (s).
 *
 * @since 3.0.0
 */
void adjust_baseline(mne::Evoked& evoked, float bmin, float bmax);

} // namespace mne::detail

#endif // INV_EVOKED_VALUES_H
