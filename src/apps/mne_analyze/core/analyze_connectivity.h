//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_connectivity.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The connectivity of label time courses of MNE Analyze, from single trials as mne_connectivity computes it.
 *
 * Spectral connectivity is a statistic over trials: of one averaged time course the phase locking value and the
 * coherence are 1 for every pair by construction. analyze_label_epochs() cuts the epochs of the raw data, applies the
 * inverse operator to each, as mne.minimum_norm.apply_inverse_epochs, and reduces each estimate to label time courses,
 * as mne.extract_label_time_course; analyze_spectral_connectivity() computes their connectivity over the epochs in a
 * frequency band, as mne_connectivity.spectral_connectivity_epochs(..., faverage=True), and
 * analyze_time_connectivity() the connectivity of their band-passed time courses: the envelope correlation, as
 * mne_connectivity.envelope_correlation(...).combine(), the Pearson correlation or the peak normalised
 * cross-correlation, each epoch's averaged over the epochs.
 */

#ifndef MNE_ANALYZE_CONNECTIVITY_H
#define MNE_ANALYZE_CONNECTIVITY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/connectivity/connectivity.h>
#include <mne/dsp/dsp.h>
#include <mne/fs/fs.h>
#include <mne/inv/inv.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief What analyze_label_epochs() reduces: the epochs of the raw data around events, their estimates and the
 * labels.
 *
 * @since 3.0.0
 */
struct AnalyzeLabelEpochsRequest
{
    std::filesystem::path raw;                      /**< The raw data. */
    std::vector<int> events;                        /**< The event ids of the epochs (of the stimulus channel mne.find_events takes). */
    EpochParameters epochs;                         /**< Window, baseline and rejection, as mne.Epochs(proj=True). */
    std::shared_ptr<const InverseOperator> inverse; /**< The inverse operator. */
    std::string method = "dSPM";                    /**< "MNE", "dSPM" or "sLORETA". */
    double snr = 3.0;                               /**< lambda2 = 1 / snr^2. */
    bool normal = true;                             /**< pick_ori="normal" (signed), else the norm of the orientations. */
    std::vector<Label> labels;                      /**< The labels, of the subject of the inverse operator. */
    std::string label_mode = "mean_flip";           /**< "mean", "mean_flip", "pca_flip" or "max". */
    double l_freq = 0.0;                            /**< The data channels filtered first as raw.filter(l_freq, h_freq) (MNE-Python's default FIR); 0 for none. */
    double h_freq = 0.0;                            /**< The upper edge of the filter; 0 for none. */
};

//=============================================================================================================
/**
 * @brief The label time courses of every epoch.
 *
 * @since 3.0.0
 */
struct AnalyzeLabelEpochs
{
    std::vector<Eigen::MatrixXd> courses; /**< One matrix per kept epoch: labels x samples. */
    double sfreq = 0.0;                   /**< Sampling frequency, Hz. */
    double tmin = 0.0;                    /**< Time of the first sample, s. */
    int dropped = 0;                      /**< Epochs rejected or outside the data. */
};

//=============================================================================================================
/**
 * Cuts the epochs of the raw data as mne.Epochs(raw, events, ids, tmin, tmax, baseline, reject, proj=True), applies
 * the inverse operator to each as mne.minimum_norm.apply_inverse_epochs(epochs, inv, 1 / snr^2, method, pick_ori)
 * (nave 1) and reduces each estimate to the time courses of the labels as mne.extract_label_time_course.
 *
 * @param[in] request    What to compute.
 * @param[in] progress   Called with the fraction done and what runs; returns false to cancel. Empty for none.
 *
 * @return The label time courses; NotFound without a stimulus channel or epochs, InvalidArgument for a method the
 *         epochs are not computed with (eLORETA), EEG without the average reference projector or a label without a
 *         source, Cancelled.
 *
 * @since 3.0.0
 */
Expected<AnalyzeLabelEpochs> analyze_label_epochs(const AnalyzeLabelEpochsRequest& request, const std::function<bool(double, const std::string&)>& progress = {});

//=============================================================================================================
/**
 * @return The spectral connectivity methods by mne_connectivity's names: "coh", "imcoh", "plv", "pli", "wpli",
 *         "wpli2_debiased" and "pli2_unbiased".
 *
 * @since 3.0.0
 */
const std::vector<std::string>& analyze_spectral_methods();

//=============================================================================================================
/**
 * @return The connectivity methods of band-passed time courses: "envelope_correlation" (mne_connectivity's), "pearson"
 *         (the Pearson correlation, MNE-CPP's COR) and "xcorr_peak" (the peak normalised cross-correlation, MNE-CPP's
 *         XCOR).
 *
 * @since 3.0.0
 */
const std::vector<std::string>& analyze_time_methods();

//=============================================================================================================
/**
 * @return The connectivity methods: analyze_spectral_methods() then analyze_time_methods().
 *
 * @since 3.0.0
 */
const std::vector<std::string>& analyze_connectivity_methods();

//=============================================================================================================
/**
 * @brief The Morlet wavelets of mode "cwt_morlet", as spectral_connectivity_epochs(cwt_freqs, cwt_n_cycles).
 *
 * @since 3.0.0
 */
struct AnalyzeCwtParameters
{
    std::vector<double> freqs;         /**< The frequencies of the wavelets, Hz (cwt_freqs), up to the Nyquist frequency. */
    std::vector<double> n_cycles{7.0}; /**< Their cycles (cwt_n_cycles): one for all or one per frequency. */
};

//=============================================================================================================
/**
 * @brief How analyze_time_connectivity() computes the envelope correlation, as mne_connectivity.envelope_correlation.
 *
 * @since 3.0.0
 */
struct AnalyzeEnvelopeParameters
{
    bool orthogonalize = true; /**< orthogonalize="pairwise", else False. */
    bool log = false;          /**< Whether the envelopes are squared and logged. */
    bool absolute = true;      /**< Whether the orthogonalised correlations are made absolute before they are made symmetric. */
};

//=============================================================================================================
/**
 * @brief The connectivity of label time courses in a frequency band.
 *
 * @since 3.0.0
 */
struct AnalyzeConnectivity
{
    ConnectivityNetwork network;    /**< The network: one node per label, the edges weighted by the mean over the band. */
    std::vector<double> freqs;      /**< The frequencies of the band, Hz; of the wavelets in mode "cwt_morlet"; empty for a time-course method. */
    int tapers = 1;                 /**< The tapers of the spectra; 0 for wavelets and time-course methods. */
    int times = 0;                  /**< The time points the connectivity of mode "cwt_morlet" is averaged over; 0 else. */
    std::vector<std::string> notes; /**< What makes the estimate unreliable, as mne_connectivity warns (fmin below 5 cycles of the epoch). */
};

//=============================================================================================================
/**
 * Computes the connectivity of epochs as mne_connectivity.spectral_connectivity_epochs(epochs, method, mode, sfreq,
 * fmin, fmax, faverage=True, cwt_freqs, cwt_n_cycles): the spectra of each epoch (mode "multitaper": the DPSS of half
 * bandwidth 4 with low bias, weighted by the square roots of their eigenvalues; "fourier": the Hann window), the metric
 * over the epochs at every frequency of the FFT of an epoch from fmin to fmax, averaged over them. Mode "cwt_morlet"
 * convolves each epoch with the Morlet wavelets of the frequencies of @p cwt from fmin to fmax (mne.time_frequency.morlet
 * with zero_mean=True, mne.time_frequency.tfr.cwt(use_fft=True, mode="same")), computes the metric over the epochs at
 * every frequency and time point, and averages it over the frequencies (faverage) and the time points of the epoch.
 *
 * @param[in] epochs      The epochs, each signals x samples, all as long.
 * @param[in] sfreq       Sampling frequency, Hz.
 * @param[in] method      A method of analyze_spectral_methods().
 * @param[in] mode        "multitaper", "fourier" or "cwt_morlet".
 * @param[in] fmin        Lower edge of the band, Hz.
 * @param[in] fmax        Upper edge of the band, Hz.
 * @param[in] positions   The position of each signal's node (MRI surface RAS, m); empty for none.
 * @param[in] cwt         The wavelets of mode "cwt_morlet".
 *
 * @return The connectivity; InvalidArgument for fewer than 2 epochs, an unknown method or mode, a band without a
 *         frequency, wavelet frequencies above the Nyquist frequency, cycles neither one nor one per frequency, or a
 *         wavelet longer than the epochs.
 *
 * @since 3.0.0
 */
Expected<AnalyzeConnectivity> analyze_spectral_connectivity(const std::vector<Eigen::MatrixXd>& epochs,
                                                            double sfreq,
                                                            const std::string& method,
                                                            const std::string& mode,
                                                            double fmin,
                                                            double fmax,
                                                            const Eigen::MatrixX3f& positions,
                                                            const AnalyzeCwtParameters& cwt = {});

//=============================================================================================================
/**
 * Computes the connectivity of band-passed epochs (analyze_label_epochs() with l_freq and h_freq) from their time
 * courses: "envelope_correlation" as mne_connectivity.envelope_correlation(epochs, orthogonalize, log,
 * absolute).combine() (AmplitudeEnvelopeCorrelation::envelopeCorrelation()), "pearson" the Pearson correlation of each
 * epoch (numpy.corrcoef) and "xcorr_peak" the peak over the lags of the absolute normalised cross-correlation of each
 * epoch (scipy.signal.correlate(x, y, "full") / (|x| |y|) of the demeaned courses), each averaged over the epochs.
 *
 * @param[in] epochs      The epochs, each signals x samples, all as long.
 * @param[in] sfreq       Sampling frequency, Hz.
 * @param[in] method      A method of analyze_time_methods().
 * @param[in] envelope    How the envelope correlation is computed.
 * @param[in] positions   The position of each signal's node (MRI surface RAS, m); empty for none.
 *
 * @return The connectivity; InvalidArgument for fewer than 2 epochs, an unknown method, or epochs that differ.
 *
 * @since 3.0.0
 */
Expected<AnalyzeConnectivity> analyze_time_connectivity(const std::vector<Eigen::MatrixXd>& epochs,
                                                        double sfreq,
                                                        const std::string& method,
                                                        const AnalyzeEnvelopeParameters& envelope,
                                                        const Eigen::MatrixX3f& positions);

} // namespace mne

#endif // MNE_ANALYZE_CONNECTIVITY_H
