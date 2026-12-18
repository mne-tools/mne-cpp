//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     average_tfr.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Time-frequency power of channels, as mne.time_frequency.AverageTFR, by complex Morlet wavelets or by
 *           multitapers.
 *
 * The complex Morlet wavelet ψ(t) = π^{-1/4} · e^{i2πf₀t} · e^{-t²/2σ²}
 * is a Gaussian-modulated complex exponential and is by far the most
 * popular wavelet for electrophysiological time-frequency analysis. At each
 * analysis frequency @c f the wavelet is dilated so the number of cycles
 * inside the Gaussian envelope (parameter @c n_cycles, typically 5–7)
 * stays approximately constant; this gives a logarithmically scaled
 * resolution Δt ∝ 1/f, Δf ∝ f matching the wavelet uncertainty principle.
 *
 * The TFR is evaluated as a convolution of the signal with each wavelet
 * — implemented in the frequency domain via FFT × FFT multiplication —
 * yielding a complex time-frequency tensor whose squared magnitude is the
 * instantaneous power and whose argument is the instantaneous phase.
 * Trial-wise averaging of the complex tensor gives the inter-trial phase
 * coherence (ITPC / phase-locking factor); averaging the power gives the
 * event-related spectral perturbation (ERSP).
 *
 * The multitaper TFR replaces the wavelet by frequency-specific DPSS wavelets
 * (as mne.time_frequency.tfr_array_multitaper) or applies the multitaper PSD
 * to consecutive overlapping windows; its frequency resolution is set by the
 * time-half-bandwidth product rather than scaling with frequency, which suits
 * broadband or high-frequency activity such as high gamma.
 */

#ifndef DSP_AVERAGE_TFR_H
#define DSP_AVERAGE_TFR_H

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

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class Info;

//=============================================================================================================
/**
 * @brief Time-frequency power of channels (channels x frequencies x times), as mne.time_frequency.AverageTFR,
 * computed by morlet(), multitaper() or multitaperSlidingWindow().
 *
 * morlet() convolves each channel (via FFT) with a complex Morlet wavelet per centre frequency f whose
 * time-domain standard deviation is σ_t = nCycles / (2π·f); the power at every sample is |convolution|².
 *
 * @snippet ex_dsp_spectral/main.cpp morlet_tfr_compute
 */
class DSPSHARED_EXPORT AverageTFR
{
public:
    //=========================================================================================================
    /**
     * Compute the Morlet power of every (selected) channel of a data matrix, as
     * mne.time_frequency.tfr_array_morlet(..., output="power") for one epoch.
     *
     * @param[in] matData   Data matrix (n_channels × n_samples); a single channel is a 1 × n_samples row.
     * @param[in] dSFreq    Sampling frequency in Hz.
     * @param[in] freqs     Centre frequencies in Hz.
     * @param[in] dNCycles  Number of wavelet cycles (controls time–frequency trade-off; default 7).
     * @param[in] vecPicks  Channel row indices; empty = all channels.
     * @return              The AverageTFR: per selected channel n_freqs × n_samples, vecTimes = sample times.
     */
    static AverageTFR morlet(const Eigen::MatrixXd& matData,
                             double dSFreq,
                             const Eigen::RowVectorXd& freqs,
                             double dNCycles = 7.0,
                             const Eigen::RowVectorXi& vecPicks = Eigen::RowVectorXi());

    //=========================================================================================================
    /**
     * Compute multitaper power at every sample with frequency-specific DPSS wavelets, as
     * mne.time_frequency.tfr_array_multitaper(..., output="power") does for one epoch.
     *
     * @param[in] matData        Data matrix (n_channels × n_times).
     * @param[in] sfreq          Sampling frequency in Hz.
     * @param[in] freqs          Frequencies of interest in Hz.
     * @param[in] nCycles        Number of cycles in each wavelet (default 7).
     * @param[in] timeBandwidth  Time-bandwidth product; floor(timeBandwidth - 1) tapers (default 4).
     * @param[in] zeroMean       Make each wavelet zero mean (default true).
     * @return                   The AverageTFR: per channel n_freqs × n_times, vecTimes = sample times.
     */
    static AverageTFR multitaper(const Eigen::MatrixXd& matData,
                                 double sfreq,
                                 const Eigen::RowVectorXd& freqs,
                                 double nCycles = 7.0,
                                 double timeBandwidth = 4.0,
                                 bool zeroMean = true);

    //=========================================================================================================
    /**
     * Compute a sliding-window multitaper TFR for every channel of a data matrix: the multitaper PSD of
     * consecutive overlapping windows.
     *
     * @param[in] matData         Data matrix (n_channels × n_times).
     * @param[in] sfreq           Sampling frequency in Hz.
     * @param[in] windowSize      Analysis window length in samples (default 256).
     * @param[in] stepSize        Step size in samples; -1 → windowSize / 2.
     * @param[in] halfBandwidth   Half-bandwidth parameter (NW); default 4.0.
     * @param[in] nTapers         Number of DPSS tapers; -1 → floor(2*halfBandwidth - 1).
     * @return                    The AverageTFR: per channel n_freqs × n_windows, vecTimes = window centres.
     */
    static AverageTFR multitaperSlidingWindow(const Eigen::MatrixXd& matData,
                                              double sfreq,
                                              int windowSize = 256,
                                              int stepSize = -1,
                                              double halfBandwidth = 4.0,
                                              int nTapers = -1);

    //=========================================================================================================
    /**
     * Build a complex Morlet wavelet for a given frequency, as mne.time_frequency.morlet does:
     * sampled out to 5 σ_t on either side of a sample at t = 0 and scaled to norm √2.
     *
     * @param[in]  dFreq     Centre frequency in Hz.
     * @param[in]  dSFreq    Sampling frequency in Hz.
     * @param[in]  dNCycles  Number of cycles.
     * @param[out] halfLen   Half-length of the returned wavelet in samples.
     * @param[in]  bZeroMean Subtract the admissibility offset (zero_mean in MNE-Python).
     * @return               Complex wavelet column vector of length 2·halfLen+1.
     */
    static Eigen::VectorXcd morletWavelet(double dFreq, double dSFreq, double dNCycles, int& halfLen, bool bZeroMean = false);

    //=========================================================================================================
    // Results of morlet(), multitaper() and multitaperSlidingWindow()

    std::vector<Eigen::MatrixXd> tfrData; ///< One matrix per channel, each n_freqs × n_times (power)
    Eigen::RowVectorXd vecFreqs;          ///< Frequency axis in Hz
    Eigen::RowVectorXd vecTimes;          ///< Time axis in seconds (sample times, or window centres)

    //=========================================================================================================
    // What MNE-Python's AverageTFR (and RawTFR) keeps with the power, read and written by read_tfrs() and
    // write_tfr() (tfr_io.h)

    std::shared_ptr<const mne::Info> info;            ///< Measurement info of the channels (tfr.info); null when not known. @since 3.0.0
    std::optional<int> nave;                          ///< Number of averaged epochs; none for the TFR of continuous data (MNE-Python's RawTFR). @since 3.0.0
    std::string comment;                              ///< Comment, e.g. the condition. @since 3.0.0
    std::string method = "morlet";                    ///< The estimator ("morlet", "multitaper", "stockwell"). @since 3.0.0
    std::string instType = "Evoked";                  ///< The data it was computed from ("Raw", "Epochs" or "Evoked"). @since 3.0.0
    std::string dataType = "Average Power Estimates"; ///< MNE-Python's description of the values. @since 3.0.0
    double sfreq = 0.0;                               ///< Sampling frequency of the time axis in Hz (after decimation). @since 3.0.0
    int decim = 1;                                    ///< Decimation of the time axis. @since 3.0.0

private:
    /** The Morlet power (n_freqs × n_samples) of one channel. */
    static Eigen::MatrixXd morletPower(const Eigen::RowVectorXd& vecData,
                                       double dSFreq,
                                       const Eigen::RowVectorXd& freqs,
                                       double dNCycles);

    /** Return the smallest power of 2 ≥ n. */
    static int nextPow2(int n);
};

//=============================================================================================================
/**
 * @brief Time-frequency power of each epoch (epochs x channels x frequencies x times), as
 * mne.time_frequency.EpochsTFR, with the events of the epochs; average() gives the AverageTFR.
 *
 * @since 3.0.0
 */
class DSPSHARED_EXPORT EpochsTFR
{
public:
    //=========================================================================================================
    /**
     * Build the power of epochs from an array and an info, as mne.time_frequency.EpochsTFRArray: method
     * "unknown", data type "TFR", the sampling frequency of the info and, for what is not given, MNE-Python's
     * defaults: one event with id 1 every n_times samples (at n_times, 2 n_times, ...), the event ids "<id>" of the
     * distinct ids of the events, the selection 0, ..., n_epochs - 1 and a drop log that marks every event not
     * selected IGNORED.
     *
     * @param[in] info       Measurement info of the channels: one channel per channel of each epoch.
     * @param[in] data       Per epoch, per channel n_freqs × n_times (power).
     * @param[in] times      Time axis in seconds: one time per column of the data.
     * @param[in] freqs      Frequency axis in Hz: one frequency per row of the data.
     * @param[in] events     Sample, previous value and event id of each epoch; empty for the defaults.
     * @param[in] eventId    Event names and their ids; empty for the defaults.
     * @param[in] selection  Index of each epoch among the events of the original data; empty for the defaults.
     * @param[in] dropLog    Why each event of the original data was dropped; empty for the defaults.
     * @return The power of the epochs, or ErrorCode::InvalidArgument if there is no info or the shapes do not agree.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<EpochsTFR> fromArray(std::shared_ptr<const mne::Info> info,
                                                       std::vector<std::vector<Eigen::MatrixXd>> data,
                                                       Eigen::RowVectorXd times,
                                                       Eigen::RowVectorXd freqs,
                                                       Eigen::Matrix<std::int64_t, Eigen::Dynamic, 3> events = {},
                                                       std::vector<std::pair<std::string, std::int64_t>> eventId = {},
                                                       std::vector<std::int64_t> selection = {},
                                                       std::vector<std::vector<std::string>> dropLog = {});

    /** @return The mean power over the epochs, as EpochsTFR.average(): nave the number of epochs. */
    AverageTFR average() const;

    std::vector<std::vector<Eigen::MatrixXd>> epochData;       ///< Per epoch, per channel n_freqs × n_times (power).
    Eigen::RowVectorXd vecFreqs;                               ///< Frequency axis in Hz.
    Eigen::RowVectorXd vecTimes;                               ///< Time axis in seconds.
    std::shared_ptr<const mne::Info> info;                     ///< Measurement info of the channels; null when not known.
    std::string method = "morlet";                             ///< The estimator.
    std::string dataType = "Power Estimates";                  ///< MNE-Python's description of the values.
    double sfreq = 0.0;                                        ///< Sampling frequency of the time axis in Hz.
    int decim = 1;                                             ///< Decimation of the time axis.
    Eigen::Matrix<std::int64_t, Eigen::Dynamic, 3> events;     ///< Sample, previous value and event id of each epoch.
    std::vector<std::pair<std::string, std::int64_t>> eventId; ///< Event names and their ids.
    std::vector<std::int64_t> selection;                       ///< Index of each epoch among the events of the original data.
    std::vector<std::vector<std::string>> dropLog;             ///< Why each event of the original data was dropped (empty: kept).
};

} // namespace mne

#endif // DSP_AVERAGE_TFR_H
