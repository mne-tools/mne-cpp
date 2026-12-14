//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     annotate_artifact.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Continuous-data annotation of muscle and amplitude artefacts.
 *
 * The detectors in this header scan continuous MEG / EEG data and emit
 * @ref mne::Annotation intervals marking time segments that
 * should be excluded from downstream averaging, ICA fitting or PSD
 * estimation. @c annotate_muscle_zscore band-pass filters the signal in
 * the 110–140 Hz range (typical EMG band), z-scores the Hilbert envelope
 * of every channel, combines and smooths the scores and marks samples
 * above a threshold as BAD_muscle. @ref mne::annotate_amplitude "annotate_amplitude" marks
 * spans where consecutive samples jump by more than a "peak" threshold or
 * change by less than a "flat" one, and returns channels for which that
 * holds too often as bad.
 *
 * Both routines reproduce their MNE-Python counterparts
 * @c mne.preprocessing.annotate_muscle_zscore and
 * @c mne.preprocessing.annotate_amplitude onset for onset.
 *
 * @snippet ex_dsp_artifacts/main.cpp annotate_amplitude_usage
 *
 * @snippet ex_dsp_artifacts/main.cpp annotate_muscle_zscore_usage
 */

#ifndef ANNOTATE_ARTIFACT_DSP_H
#define ANNOTATE_ARTIFACT_DSP_H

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

#include <string>
#include <vector>
#include <limits>
#include <optional>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Annotations;
class Info;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Parameters for muscle artifact annotation.
 *
 * @snippet ex_dsp_artifacts/main.cpp annotate_muscle_zscore_usage
 */
struct DSPSHARED_EXPORT AnnotateMuscleZscoreParams
{
    double dThreshold = 4.0;     /**< Z-score threshold for marking as muscle artifact. */
    double dFilterLow = 110.0;   /**< Lower edge of the muscle band (Hz). */
    double dFilterHigh = 140.0;  /**< Upper edge of the muscle band (Hz). */
    double dMinLengthGood = 0.1; /**< Good stretches shorter than this (seconds) between annotations become bad. */
    std::string sChType;         /**< "mag", "grad" or "eeg"; empty takes the first of them in the data (ch_type=None). @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief Parameters for amplitude-based annotation.
 *
 * @snippet ex_dsp_artifacts/main.cpp annotate_amplitude_usage
 */
struct DSPSHARED_EXPORT AnnotateAmplitudeParams
{
    std::optional<double> peak;  /**< Annotate where consecutive samples differ by at least this much (mne's peak); unset = off. */
    std::optional<double> flat;  /**< Annotate where consecutive samples differ by at most this much (mne's flat); unset = off. */
    double dBadPercent = 5.0;    /**< A channel above or below a threshold for at least this percentage of the recording is returned as bad. */
    double dMinDuration = 0.005; /**< Runs of supra- or sub-threshold differences shorter than this (seconds) are ignored. */
};

//=============================================================================================================
/**
 * @brief Detect muscle artifacts via high-frequency z-score and annotate bad segments.
 *
 * Algorithm of @c mne.preprocessing.annotate_muscle_zscore:
 * 1. Pick the channels of params.sChType or, if empty, the magnetometers, else the gradiometers, else the EEG
 *    channels; as raw.pick(ch_type) of MNE-Python the bad channels are kept.
 * 2. Band-pass them with mne's default FIR filter (@ref FIRFilter::filterData).
 * 3. Take the Hilbert envelope (FFT length padded to the next 5-smooth size).
 * 4. Z-score every channel over time, sum over channels and divide by sqrt(n_channels).
 * 5. Low-pass the score at 4 Hz with the same FIR filter.
 * 6. Mark samples above the threshold; good stretches shorter than dMinLengthGood become bad.
 *
 * @param[in] data    Raw data matrix (n_channels × n_times).
 * @param[in] info    Measurement info.
 * @param[in] sfreq   Sampling frequency in Hz.
 * @param[in] params  Detection parameters.
 * @param[out] scores If not null, receives the smoothed score per sample (mne's scores_muscle).
 * @return Annotations with "BAD_muscle" entries.
 */
DSPSHARED_EXPORT mne::Annotations annotate_muscle_zscore(
    const Eigen::MatrixXd& data,
    const mne::Info& info,
    double sfreq,
    const AnnotateMuscleZscoreParams& params = AnnotateMuscleZscoreParams(),
    Eigen::RowVectorXd* scores = nullptr);

//=============================================================================================================
/**
 * @brief Annotate spans where consecutive samples jump or stay flat, as mne.preprocessing.annotate_amplitude.
 *
 * For every data channel that is not bad, the absolute differences between consecutive samples
 * are compared with params.peak (at least) and params.flat (at most); runs shorter than
 * params.dMinDuration are ignored. A channel whose runs cover at least params.dBadPercent of the
 * recording is returned in @p bads; the runs of the other channels are merged into "BAD_flat"
 * and "BAD_peak" annotations. Unlike mne, a channel that is bad for both reasons is listed once,
 * and BAD_ACQ_SKIP spans are not skipped (the data matrix carries no annotations).
 *
 * @param[in]  data    Raw data matrix (n_channels × n_times).
 * @param[in]  info    Measurement info (channel types, names and bads).
 * @param[in]  sfreq   Sampling frequency in Hz.
 * @param[in]  params  Thresholds; at least one of peak and flat must be set.
 * @param[out] bads    If not null, receives the channels annotated for too long, in channel order.
 * @return "BAD_flat" and "BAD_peak" annotations.
 */
DSPSHARED_EXPORT mne::Annotations annotate_amplitude(
    const Eigen::MatrixXd& data,
    const mne::Info& info,
    double sfreq,
    const AnnotateAmplitudeParams& params,
    mne::StringList* bads = nullptr);

//=============================================================================================================
/**
 * @brief Parameters of find_blinks() (chs_src, dropout_value, description and chs_dest of
 *        mne.preprocessing.eyetracking.find_blinks).
 *
 * @snippet ex_dsp_artifacts/main.cpp find_blinks_usage
 *
 * @since 3.0.0
 */
struct DSPSHARED_EXPORT FindBlinksParams
{
    std::vector<std::string> sources;                    /**< Channels searched for dropouts; empty for every pupil channel. */
    std::optional<double> dropout;                       /**< The value of a dropout (0 in EyeLink data); none for NaN. */
    std::string description = "BAD_blink";               /**< Description of the annotations. */
    std::optional<std::vector<std::string>> destination; /**< Channels of the annotations; none for the sources, empty for all channels. */
};

//=============================================================================================================
/**
 * Annotates the spans of NaN of every channel as mne.preprocessing.annotate_nan(raw): one "BAD_NAN" annotation per
 * run of NaN samples of a channel, for that channel, from the first NaN sample to the sample after the run (to the
 * last sample for a run at the end), in the order of their onsets.
 *
 * @param[in] data    Raw data matrix (n_channels × n_times).
 * @param[in] info    Measurement info (the channel names).
 * @param[in] sfreq   Sampling frequency in Hz.
 *
 * @return The annotations, onsets in s from the first sample.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT mne::Annotations annotate_nan(const Eigen::MatrixXd& data, const mne::Info& info, double sfreq);

//=============================================================================================================
/**
 * Annotates the breaks between the annotated (or event) spans as mne.preprocessing.annotate_break(raw, events,
 * min_break_duration, t_start_after_previous, t_stop_before_next, ignore): the spans merged where they overlap,
 * every gap of at least @p min_break_duration (also before the first and after the last span) annotated
 * "BAD_break", from @p t_start_after_previous after the span before it to @p t_stop_before_next before the span
 * after it (from the first sample, to the last one at the ends).
 *
 * @param[in] annotations              The annotations (onsets in s from the first sample); with @p events none.
 * @param[in] events                   If not empty, the events (absolute sample, before, id) instead of the
 *                                     annotations, as annotations of duration 0.
 * @param[in] sfreq                    Sampling frequency in Hz.
 * @param[in] first_samp               The first sample of the recording.
 * @param[in] n_times                  The samples of the recording.
 * @param[in] min_break_duration       The shortest break in s.
 * @param[in] t_start_after_previous   The time in s after the preceding span the break starts.
 * @param[in] t_stop_before_next       The time in s before the next span the break ends.
 * @param[in] ignore                   The description prefixes (case-insensitive) of annotations that are no span
 *                                     (not used with events).
 *
 * @return The "BAD_break" annotations, onsets in s from the first sample, or why there are none (no span, a
 *         break shorter than its margins).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<mne::Annotations> annotate_break(const mne::Annotations& annotations,
                                                           const Eigen::MatrixXi& events,
                                                           double sfreq,
                                                           int first_samp,
                                                           Eigen::Index n_times,
                                                           double min_break_duration = 15.0,
                                                           double t_start_after_previous = 5.0,
                                                           double t_stop_before_next = 5.0,
                                                           const std::vector<std::string>& ignore = {"bad", "edge"});

//=============================================================================================================
/**
 * Finds the blinks of eye-tracking data as mne.preprocessing.eyetracking.find_blinks(raw, chs_src, method="dropout",
 * dropout_value, description, chs_dest): the samples at which any source channel holds the dropout value, merged over
 * the channels, one annotation per run from its first sample to the sample after it (to the last sample for a run at
 * the end), for the destination channels.
 *
 * @param[in] data     Raw data matrix (n_channels × n_times).
 * @param[in] info     Measurement info (channel names and types).
 * @param[in] sfreq    Sampling frequency in Hz.
 * @param[in] params   Source channels, dropout value, description and destination channels.
 *
 * @return The blink annotations, onsets in s from the first sample, or why there are none (no pupil channel, an
 *         unknown channel).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<mne::Annotations> find_blinks(const Eigen::MatrixXd& data, const mne::Info& info, double sfreq, const FindBlinksParams& params = {});

} // namespace mne
#endif // ANNOTATE_ARTIFACT_DSP_H
