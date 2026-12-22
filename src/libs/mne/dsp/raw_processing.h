//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_processing.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Computations on raw data in memory - projector, epochs, evoked responses, noise covariance and SSP
 *           projectors - each defined as its MNE-Python counterpart computes it (MNE Browse, MNE Analyze); the filter
 *           of raw data is in raw_filter.h.
 *
 * Every function works on the whole recording held in memory (channels x samples, column 0 the first sample of the
 * file) and its measurement info, so the result equals MNE-Python's on a preloaded Raw:
 *
 * | Function | MNE-Python |
 * |---|---|
 * | ssp_projector() | the SSP operator of mne.Epochs(proj=True) and raw.apply_proj() |
 * | cut_epochs() | mne.Epochs(raw, events, id, tmin, tmax, baseline, reject, flat, proj) |
 * | average_epochs() | Epochs.average() |
 * | epochs_covariance() | mne.compute_covariance(epochs, tmin, tmax, method, method_params, cv, scalings, rank) |
 * | raw_covariance() | mne.compute_raw_covariance(raw, tmin, tmax, tstep, reject, flat, method, method_params, cv, scalings, rank) |
 * | raw_projectors() | mne.compute_proj_raw(raw, start, stop, duration, n_grad, n_mag, n_eeg, reject, flat) |
 * | default_stim_channel() | the stim_channel=None of mne.find_events |
 * | fixed_length_events() | mne.make_fixed_length_events(raw, id, start, stop, duration) |
 * | resample_raw() | raw.resample(sfreq, events=events) (method "fft" or "polyphase") |
 */

#ifndef DSP_RAW_PROCESSING_H
#define DSP_RAW_PROCESSING_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dsp_global.h"

#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Covariance;
class Evoked;
class Info;
class Projection;
struct CovarianceEstimate;
struct CovarianceEstimation;

//=============================================================================================================
/**
 * @brief How epochs are cut around events, as the parameters of mne.Epochs: the time window, the baseline, the
 * peak-to-peak rejection and flatness limits per channel type and the SSP projection.
 *
 * @since 3.0.0
 */
struct EpochParameters
{
    double tmin = -0.2;                                                                        /**< Start of the epoch relative to the event in s. */
    double tmax = 0.5;                                                                         /**< End of the epoch relative to the event in s (inclusive). */
    bool baseline = true;                                                                      /**< Whether the mean of the baseline is subtracted. */
    std::optional<double> baseline_min{};                                                      /**< Start of the baseline in s; none for the start of the epoch. */
    std::optional<double> baseline_max{0.0};                                                   /**< End of the baseline in s; none for the end of the epoch. */
    std::map<std::string, double> reject{{"grad", 4000e-13}, {"mag", 4e-12}, {"eog", 150e-6}}; /**< Peak-to-peak rejection by channel type ("grad", "mag", "eeg", "eog", "ecg"). */
    std::map<std::string, double> flat{};                                                      /**< Peak-to-peak minimum by channel type. */
    bool proj = true;                                                                          /**< Whether the active SSP projectors are applied. */
};

//=============================================================================================================
/**
 * @brief The epochs of one event id: the sum of the good epochs, their events, why the others were dropped and,
 * when asked for, the good epochs themselves.
 *
 * @since 3.0.0
 */
struct EpochGroup
{
    int event_id = 0;                                              /**< The event id. */
    int first = 0;                                                 /**< The first sample of the window relative to the event, round(tmin sfreq). */
    Eigen::RowVectorXd times;                                      /**< Time of each epoch sample relative to the event in s. */
    Eigen::MatrixXd sum;                                           /**< The sum of the good epochs, every channel of the info x times. */
    std::vector<Eigen::MatrixXd> data;                             /**< The good epochs, if kept. */
    std::vector<int> events;                                       /**< The event sample of each good epoch. */
    std::vector<std::pair<int, std::vector<std::string>>> dropped; /**< The event sample and drop_log entry of each dropped epoch, as mne.Epochs.drop_log: ("NO_DATA",) before the data, the description of a bad annotation, ("TOO_SHORT",) past the end of the data, or the channels beyond a reject or below a flat limit. */
    bool projected = false;                                        /**< Whether the projector was applied. */
};

//=============================================================================================================
/**
 * @brief A segment of the recording marked bad, e.g. by an annotation "BAD_...", in seconds from the first sample. An
 * epoch of samples [start, stop) overlaps it when onset < stop / sfreq and end > start / sfreq, as MNE-Python's
 * reject_by_annotation decides.
 *
 * @since 3.0.0
 */
struct BadSpan
{
    double onset = 0.0;      /**< Start in s from the first sample. */
    double end = 0.0;        /**< End in s from the first sample. */
    std::string description; /**< Why, e.g. "BAD_blink"; the reason an epoch overlapping it is dropped. */
};

//=============================================================================================================
/**
 * @return The data channels as MNE-Python picks them for filtering, averaging and covariance (MEG without the
 *         reference sensors, EEG, sEEG, ECoG, DBS, fNIRS), including or excluding the bad channels.
 *
 * @param[in] info          The measurement info.
 * @param[in] with_bads     Whether the bad channels are included.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT std::vector<int> data_channel_picks(const Info& info, bool with_bads);

//=============================================================================================================
/**
 * @return The SSP operator of the active projectors over every channel of @p info, the bad channels left out of
 *         the projection vectors, as MNE-Python's make_projector; the identity if no projector is active.
 *
 * @param[in] info      The measurement info with the projectors; their active flags select them.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Eigen::MatrixXd ssp_projector(const Info& info);

//=============================================================================================================
/**
 * Cuts the epochs of one event id as mne.Epochs(raw, events, {id}, tmin, tmax, baseline, reject, flat, proj): an
 * epoch spans round(tmin sfreq) to round(tmax sfreq) samples around its event, is dropped if it leaves the data,
 * has the baseline mean subtracted and the projector applied, and is rejected when the peak-to-peak value of a
 * good channel of a type exceeds its reject limit or stays below its flat limit.
 *
 * @param[in] data          The recording, every channel of @p info x samples.
 * @param[in] info          The measurement info; its bads are ignored by the rejection.
 * @param[in] first_samp    The sample of column 0.
 * @param[in] events        The events [sample, before, id].
 * @param[in] event_id      The event id.
 * @param[in] parameters    The epoch parameters.
 * @param[in] projector     The SSP operator applied when parameters.proj is set (ssp_projector()).
 * @param[in] bad_spans     Segments marked bad; an epoch overlapping one is dropped (reject_by_annotation).
 * @param[in] keep          Whether the good epochs are kept besides their sum.
 * @param[in] reader        Optional synchronous alternative to slicing @p data. For each in-bounds epoch, given the
 *                          zero-based start column and ordered channel indices, fill the destination before baseline,
 *                          projection or rejection. Requests can overlap or move backwards.
 *
 * @return The epochs.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT EpochGroup cut_epochs(const Eigen::MatrixXd& data,
                                                     const Info& info,
                                                     int first_samp,
                                                     const Eigen::MatrixXi& events,
                                                     int event_id,
                                                     const EpochParameters& parameters,
                                                     const Eigen::MatrixXd& projector,
                                                     const std::vector<BadSpan>& bad_spans = {},
                                                     bool keep = false,
                                                     const std::function<void(Eigen::Index, const std::vector<int>&, Eigen::Ref<Eigen::MatrixXd>)>& reader = {});

//=============================================================================================================
/**
 * @return The average of the good epochs over the data channels (bads included), as Epochs.average(): nave the
 *         number of good epochs, the projectors marked active when they were applied, the baseline recorded; the
 *         data are zero without a good epoch.
 *
 * @param[in] epochs        The epochs.
 * @param[in] info          The measurement info of the recording.
 * @param[in] parameters    The parameters the epochs were cut with.
 * @param[in] comment       The name of the condition.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Evoked average_epochs(const EpochGroup& epochs, const Info& info, const EpochParameters& parameters, const std::string& comment);

//=============================================================================================================
/**
 * @return The noise covariance of epochs within [tmin, tmax] of their time window, as
 *         mne.compute_covariance(mne.Epochs(...), tmin, tmax, keep_sample_mean=True, method, method_params, cv,
 *         scalings, rank): the samples of the good epochs of every event id, one after the other, over the good data
 *         channels, estimated by estimate_covariance(); the best estimate, its method and, with more than one method,
 *         its log-likelihood set; an error if fewer than two samples are left or the estimation fails.
 *
 * @param[in] data          The recording, every channel of @p info x samples.
 * @param[in] info          The measurement info.
 * @param[in] first_samp    The sample of column 0.
 * @param[in] events        The events [sample, before, id].
 * @param[in] event_ids     The event ids whose epochs count.
 * @param[in] parameters    The epoch parameters.
 * @param[in] projector     The SSP operator applied when parameters.proj is set.
 * @param[in] bad_spans     Segments marked bad.
 * @param[in] tmin          Start of the window in s; none for the start of the epoch.
 * @param[in] tmax          End of the window in s (inclusive); none for the end of the epoch.
 * @param[in] estimation    The methods and their parameters; nullptr for the empirical covariance.
 * @param[out] epochs       If given, the number of epochs used.
 * @param[out] estimates    If given, the estimate of every method, best first (return_estimators=True).
 * @param[in] reader        Optional synchronous alternative to slicing @p data. For each in-bounds epoch, given the
 *                          zero-based start column and ordered channel indices, fill the destination before baseline,
 *                          projection or rejection. Requests can overlap or move backwards.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<Covariance> epochs_covariance(const Eigen::MatrixXd& data,
                                                                      const Info& info,
                                                                      int first_samp,
                                                                      const Eigen::MatrixXi& events,
                                                                      const std::vector<int>& event_ids,
                                                                      const EpochParameters& parameters,
                                                                      const Eigen::MatrixXd& projector,
                                                                      const std::vector<BadSpan>& bad_spans,
                                                                      std::optional<double> tmin,
                                                                      std::optional<double> tmax,
                                                                      const CovarianceEstimation* estimation = nullptr,
                                                                      int* epochs = nullptr,
                                                                      std::vector<CovarianceEstimate>* estimates = nullptr,
                                                                      const std::function<void(Eigen::Index, const std::vector<int>&, Eigen::Ref<Eigen::MatrixXd>)>& reader = {});

//=============================================================================================================
/**
 * @return The noise covariance of continuous data, as mne.compute_raw_covariance(raw, tmin, tmax, tstep, reject,
 *         flat, method, method_params, cv, scalings, rank): segments of tstep seconds from tmin to tmax, rejected as
 *         epochs are, the mean over all used samples removed, over the good data channels, without projection; the
 *         empirical one divided by the number of samples minus one, other methods estimated by estimate_covariance();
 *         an error if no segment is left or the estimation fails.
 *
 * @param[in] data          The recording, every channel of @p info x samples.
 * @param[in] info          The measurement info.
 * @param[in] first_samp    The sample of column 0.
 * @param[in] tmin          Start in s from the first sample.
 * @param[in] tmax          End in s from the first sample; none for the end of the recording.
 * @param[in] tstep         Length of the segments in s.
 * @param[in] reject        Peak-to-peak rejection by channel type.
 * @param[in] flat          Peak-to-peak minimum by channel type.
 * @param[in] bad_spans     Segments marked bad; a segment overlapping one is left out.
 * @param[in] estimation    The methods and their parameters; nullptr for the empirical covariance.
 * @param[out] segments     If given, the number of segments used.
 * @param[out] estimates    If given, the estimate of every method, best first; empty for the empirical one alone.
 * @param[in] reader        Optional synchronous alternative to slicing @p data. For each in-bounds epoch, given the
 *                          zero-based start column and ordered channel indices, fill the destination before baseline,
 *                          projection or rejection. Requests can overlap or move backwards.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<Covariance> raw_covariance(const Eigen::MatrixXd& data,
                                                                   const Info& info,
                                                                   int first_samp,
                                                                   double tmin,
                                                                   std::optional<double> tmax,
                                                                   double tstep,
                                                                   const std::map<std::string, double>& reject,
                                                                   const std::map<std::string, double>& flat,
                                                                   const std::vector<BadSpan>& bad_spans = {},
                                                                   const CovarianceEstimation* estimation = nullptr,
                                                                   int* segments = nullptr,
                                                                   std::vector<CovarianceEstimate>* estimates = nullptr,
                                                                   const std::function<void(Eigen::Index, const std::vector<int>&, Eigen::Ref<Eigen::MatrixXd>)>& reader = {});

//=============================================================================================================
/**
 * @return SSP projectors of continuous data, as mne.compute_proj_raw(raw, start, stop, duration, n_grad, n_mag,
 *         n_eeg, reject, flat): the covariance of segments of duration seconds of the good MEG, EEG, EOG, ECG and
 *         EMG channels without projection, and per channel type the leading left singular vectors of its block,
 *         named "<planar|axial|eeg>-Raw-<start>-<stop>-PCA-<k>", inactive; none if no segment is left.
 *
 * @param[in] data          The recording, every channel of @p info x samples.
 * @param[in] info          The measurement info.
 * @param[in] first_samp    The sample of column 0.
 * @param[in] start         Start in s from the first sample.
 * @param[in] stop          End in s from the first sample; none for the end of the recording.
 * @param[in] duration      Length of the segments in s.
 * @param[in] n_grad        Number of gradiometer vectors.
 * @param[in] n_mag         Number of magnetometer vectors.
 * @param[in] n_eeg         Number of EEG vectors.
 * @param[in] reject        Peak-to-peak rejection by channel type.
 * @param[in] flat          Peak-to-peak minimum by channel type.
 * @param[in] bad_spans     Segments marked bad; a segment overlapping one is left out.
 * @param[in] reader        Optional synchronous alternative to slicing @p data. For each in-bounds epoch, given the
 *                          zero-based start column and ordered channel indices, fill the destination before baseline,
 *                          projection or rejection. Requests can overlap or move backwards.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT std::optional<std::vector<Projection>> raw_projectors(const Eigen::MatrixXd& data,
                                                                                     const Info& info,
                                                                                     int first_samp,
                                                                                     double start,
                                                                                     std::optional<double> stop,
                                                                                     double duration,
                                                                                     int n_grad,
                                                                                     int n_mag,
                                                                                     int n_eeg,
                                                                                     const std::map<std::string, double>& reject,
                                                                                     const std::map<std::string, double>& flat,
                                                                                     const std::vector<BadSpan>& bad_spans = {},
                                                                                     const std::function<void(Eigen::Index, const std::vector<int>&, Eigen::Ref<Eigen::MatrixXd>)>& reader = {});

//=============================================================================================================
/**
 * @return The stimulus channel mne.find_events(stim_channel=None) reads: STI101, STI 101, STI 014 or STI014, else the
 *         first stimulus channel; empty if @p info has none.
 *
 * @param[in] info  The measurement info.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT std::string default_stim_channel(const Info& info);

//=============================================================================================================
/**
 * @return The fixed-length events of mne.make_fixed_length_events(raw, id, start, stop, duration): from start to
 *         stop (seconds from the first sample, stop none for the end) every duration seconds, truncated to samples,
 *         the last one ending within the recording; absolute samples [sample, 0, id].
 *
 * @param[in] first_samp    The first sample of the recording.
 * @param[in] last_samp     The last sample of the recording.
 * @param[in] sfreq         Sampling frequency in Hz.
 * @param[in] id            The event id.
 * @param[in] start         Start in s.
 * @param[in] stop          End in s; none for the end of the recording.
 * @param[in] duration      Spacing in s.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Eigen::MatrixXi fixed_length_events(int first_samp, int last_samp, double sfreq, int id, double start, std::optional<double> stop, double duration);

//=============================================================================================================
/**
 * Resamples a recording in place as raw.resample(sfreq, events=events, method=method) with its defaults: the
 * channels by Resample::resampleFft() ("fft") or Resample::resamplePolyphase() ("polyphase") to
 * round(samples · sfreq / old sfreq) samples, the stimulus channels by taking the first non-zero value of each new
 * sample's span (as MNE-C's decimate_stimch), first_samp scaled and rounded, the info's sfreq set and its lowpass
 * limited to the new Nyquist frequency, and the events' samples scaled and rounded (at most the last sample).
 *
 * @param[in, out] info         The measurement info.
 * @param[in, out] data         The recording, one row per channel of @p info.
 * @param[in, out] first_samp   The first sample of the recording.
 * @param[in]      sfreq        The new sampling frequency in Hz.
 * @param[in, out] events       If given, the events (sample, before, id) to resample with the recording.
 * @param[in]      method       "fft" or "polyphase".
 *
 * @return Nothing, or why it cannot be resampled (a sampling frequency not above 0, an unknown method, rows that
 *         are not the channels).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<void> resample_raw(Info& info, Eigen::MatrixXd& data, int& first_samp, double sfreq, Eigen::MatrixXi* events = nullptr, const std::string& method = "fft");

} // namespace mne

#endif // DSP_RAW_PROCESSING_H
