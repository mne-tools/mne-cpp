//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     stim_artifact.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Declaration of fix_stim_artifact — stimulus artifact repair by interpolation, tapering or the baseline.
 *
 * Repairs stimulus artifacts in continuous data in a window around each stimulus event by linear interpolation,
 * a (1 - Hann) taper or the baseline mean, as mne.preprocessing.fix_stim_artifact().
 *
 * @snippet ex_dsp_artifacts/main.cpp fix_stim_artifact_usage
 */

#ifndef STIM_ARTIFACT_DSP_H
#define STIM_ARTIFACT_DSP_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>
#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <optional>
#include <utility>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Mode for stimulus artifact repair.
 */
enum class StimArtifactMode
{
    Linear,  /**< Linear interpolation between the first sample of the window and the sample after it ("linear"). */
    Window,  /**< Multiplication by 1 - hann(4) spread over the window: zero inside, tapered ends ("window"). */
    Constant /**< The mean of the baseline before the event ("constant"). */
};

//=============================================================================================================
/**
 * @brief Repairs stimulus artifacts around events as mne.preprocessing.fix_stim_artifact.
 *
 * For each event the samples event + ceil(sfreq * tmin) up to, but not including, event + ceil(sfreq * tmax) of
 * the picked rows are replaced, one event after the other.
 *
 * @param[in,out] data         Data matrix (n_channels x n_times), changed in place.
 * @param[in]     events       Events (n x 3: sample, before, after) in samples of the recording.
 * @param[in]     sfreq        Sampling frequency in Hz.
 * @param[in]     eventId      Only the events with this id (column 2); a negative id takes every event.
 * @param[in]     tmin         Start of the window in seconds relative to the event.
 * @param[in]     tmax         End of the window in seconds relative to the event.
 * @param[in]     mode         How the window is filled.
 * @param[in]     baseline     The baseline (from, to) in seconds relative to the event; needed by the constant mode.
 * @param[in]     first_samp   The sample of the recording at column 0 of @p data.
 * @param[in]     picks        The rows to repair; all rows if empty (MNE-Python takes the data channels).
 *
 * @return Nothing, or why nothing was changed: no events, a window of fewer than 4 samples in the window mode, no
 *         baseline in the constant mode, a pick outside the data, or a window or baseline outside the data.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> fix_stim_artifact(Eigen::MatrixXd& data,
                                                  const Eigen::MatrixXi& events,
                                                  double sfreq,
                                                  int eventId = -1,
                                                  double tmin = 0.0,
                                                  double tmax = 0.01,
                                                  StimArtifactMode mode = StimArtifactMode::Linear,
                                                  std::optional<std::pair<double, double>> baseline = std::nullopt,
                                                  int first_samp = 0,
                                                  const Eigen::RowVectorXi& picks = Eigen::RowVectorXi());

} // namespace mne

#endif // STIM_ARTIFACT_DSP_H
