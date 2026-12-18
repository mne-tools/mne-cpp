//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_processing.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Computations on raw data in memory - filter, projector, epochs, evoked responses, noise covariance and SSP
 *           projectors - each defined as its MNE-Python counterpart computes it (MNE Browse, MNE Analyze).
 *
 * Every function works on the whole recording held in memory (channels x samples, column 0 the first sample of the
 * file) and its measurement info, so the result equals MNE-Python's on a preloaded Raw:
 *
 * | Function | MNE-Python |
 * |---|---|
 * | filter_raw() | raw.filter(l_freq, h_freq, filter_length, l_trans_bandwidth, h_trans_bandwidth, method, iir_params, phase, fir_window, fir_design) then raw.notch_filter(freqs, notch_widths, trans_bandwidth, method, phase) |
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
#include "filter/filter_design.h"

#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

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
class JSONObject;
class JSONValue;
class Projection;
struct CovarianceEstimate;
struct CovarianceEstimation;

//=============================================================================================================
/**
 * @brief A filter of raw data as raw.filter(l_freq=highpass, h_freq=lowpass, ...) followed by
 * raw.notch_filter(notch, ...): a low-pass, high-pass, band-pass (highpass < lowpass) or band-stop (highpass >
 * lowpass, passing below lowpass and above highpass) of the design @ref design, and a notch filter of the design
 * @ref notch_design at the line frequencies. The default designs are MNE-Python's defaults (FIR, firwin, Hamming
 * window, zero phase, automatic length and transition bandwidths; notch stop bands of f / 200 with 1 Hz of
 * transitions), which is what a filter stored without a design meant before 3.0.0.
 *
 * @snippet ex_dsp_filter/main.cpp raw_filter_usage
 *
 * @since 3.0.0
 */
struct RawFilter
{
    double highpass = 0.0;       /**< High-pass edge in Hz (MNE-Python's l_freq); 0 for none. */
    double lowpass = 0.0;        /**< Low-pass edge in Hz (MNE-Python's h_freq); 0 for none. */
    std::vector<double> notch{}; /**< Line frequencies of the notch filter in Hz; empty for none. */
    bool active = false;         /**< Whether the traces, averages, covariances and saved data are filtered. */
    FilterDesign design{};       /**< The family and parameters of the band filter. @since 3.0.0 */
    NotchDesign notch_design{};  /**< The method and parameters of the notch filter. @since 3.0.0 */

    /** @return Whether it filters nothing (no band and no notch). @since 3.0.0 */
    [[nodiscard]] bool empty() const
    {
        return highpass <= 0.0 && lowpass <= 0.0 && notch.empty();
    }

    /** @return Whether it is active and filters something. @since 3.0.0 */
    [[nodiscard]] bool applies() const
    {
        return active && !empty();
    }

    friend bool operator==(const RawFilter&, const RawFilter&) = default;
};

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
    int event_id = 0;                                 /**< The event id. */
    int first = 0;                                    /**< The first sample of the window relative to the event, round(tmin sfreq). */
    Eigen::RowVectorXd times;                         /**< Time of each epoch sample relative to the event in s. */
    Eigen::MatrixXd sum;                              /**< The sum of the good epochs, every channel of the info x times. */
    std::vector<Eigen::MatrixXd> data;                /**< The good epochs, if kept. */
    std::vector<int> events;                          /**< The event sample of each good epoch. */
    std::vector<std::pair<int, std::string>> dropped; /**< The event sample and reason of each dropped epoch ("NO_DATA", "BAD_..." or the channels). */
    bool projected = false;                           /**< Whether the projector was applied. */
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
 * @brief The designed filters of a RawFilter: the band filter and the notch filter, each if there is one.
 *
 * @snippet ex_dsp_filter/main.cpp raw_filter_usage
 *
 * @since 3.0.0
 */
struct RawFilterDesign
{
    std::optional<DesignedFilter> band{};  /**< The low-pass, high-pass, band-pass or band-stop. */
    std::optional<DesignedFilter> notch{}; /**< The notch filter at the line frequencies. */
};

//=============================================================================================================
/**
 * Designs the filters of @p filter with create_filter() and create_notch_filter().
 *
 * @param[in] sfreq     Sampling frequency in Hz.
 * @param[in] filter    The filter.
 * @param[in] samples   The length of the data, for the warnings about filters longer than it; 0 for none.
 *
 * @return The designed filters (none for an empty filter), or InvalidArgument with why they cannot be realised.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<RawFilterDesign> design_raw_filter(double sfreq, const RawFilter& filter, Eigen::Index samples = 0);

//=============================================================================================================
/**
 * @return The rows of @p data filtered as raw.filter(highpass, lowpass, ...) followed by raw.notch_filter(notch, ...)
 *         do with the designs of @p filter (apply_filter()); the filter is applied whether it is active or not; an
 *         empty filter, or one that cannot be realised (raw_filter_problem()), returns the data.
 *
 * @param[in] data      Data, one row per channel.
 * @param[in] sfreq     Sampling frequency in Hz.
 * @param[in] filter    The filter.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Eigen::MatrixXd filter_raw(const Eigen::MatrixXd& data, double sfreq, const RawFilter& filter);

//=============================================================================================================
/**
 * @return The samples of data needed on either side of a segment so that filtering the segment with them gives the
 *         samples of the whole recording filtered: the taps of the FIR filters (twice for "zero-double") and three
 *         times the ringing (padlen) of the IIR filters, where the response has decayed below 1e-9 of its peak; 0 for
 *         an empty filter or one that cannot be realised.
 *
 * @param[in] sfreq     Sampling frequency in Hz.
 * @param[in] filter    The filter.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT int raw_filter_margin(double sfreq, const RawFilter& filter);

//=============================================================================================================
/**
 * @return Why the filter cannot be realised at @p sfreq (an edge at or beyond Nyquist, a negative edge, a stop
 *         band beyond 0 Hz or Nyquist, an FIR length too short for its transitions, an unstable IIR filter, ...: the
 *         message of design_raw_filter()); empty if it can.
 *
 * @param[in] sfreq     Sampling frequency in Hz.
 * @param[in] filter    The filter.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT std::string raw_filter_problem(double sfreq, const RawFilter& filter);

//=============================================================================================================
/**
 * @return The filter as JSON, as MNE Browse stores it in its sessions and its commands report it:
 *         {"highpass", "lowpass", "notch": [...], "active", "design": {"family", "phase", "fir_design", "window",
 *         "kaiser_beta", "length", "l_trans_bandwidth", "h_trans_bandwidth", "passband_ripple",
 *         "stopband_attenuation", "order"}, "notch_design": {"method", "notch_width", "trans_bandwidth", "length",
 *         "quality", "phase"}}, the names of the enumerations as filter_family_name(), filter_phase_name(),
 *         filter_window_name() and notch_method_name() spell them.
 *
 * @param[in] filter    The filter.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT JSONObject raw_filter_json(const RawFilter& filter);

//=============================================================================================================
/**
 * Reads a filter written by raw_filter_json(); what it does not hold keeps the value of @p base, so a filter stored
 * before 3.0.0 (edges, notch and active only) reads as MNE-Python's FIR defaults, what it meant.
 *
 * @param[in] json      The filter, or a part of it.
 * @param[in] base      The values of what @p json does not hold.
 *
 * @return The filter, or InvalidArgument for an unknown family, phase, window or notch method.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<RawFilter> raw_filter_from_json(const JSONValue& json, const RawFilter& base = RawFilter());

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
                                                     bool keep = false);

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
                                                                      std::vector<CovarianceEstimate>* estimates = nullptr);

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
                                                                   std::vector<CovarianceEstimate>* estimates = nullptr);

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
                                                                                     const std::vector<BadSpan>& bad_spans = {});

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
