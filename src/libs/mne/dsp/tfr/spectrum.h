//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     spectrum.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Power spectral density of channels, as mne.time_frequency.Spectrum, estimated by Welch's method or by
 *           multitapers.
 *
 * Welch's method (1967) splits the signal into overlapping segments,
 * applies a window function (Hann by default) to each segment, takes the
 * squared magnitude FFT, and averages the resulting periodograms. Compared
 * with a single FFT of the full record, the segment averaging reduces the
 * variance of the estimate by approximately the number of segments at the
 * cost of a coarser frequency resolution proportional to the inverse of
 * the window length. Standard overlap is 50% with a Hann window, which
 * gives an effectively independent sample count of @c ≈0.36 · (n_segments).
 *
 * The multitaper estimator (Thomson, 1982) computes @c K independent
 * eigenspectra by tapering the input with the first @c K Discrete Prolate
 * Spheroidal Sequences (@ref mne::DPSS) of time-half-bandwidth product @c NW,
 * then averages them weighted by their concentrations. Because each Slepian
 * taper concentrates almost all of its energy inside the design bandwidth,
 * the estimate has much lower spectral leakage than a single-tapered
 * periodogram; it mirrors MNE-Python's @c mne.time_frequency.psd_array_multitaper.
 */

#ifndef DSP_SPECTRUM_H
#define DSP_SPECTRUM_H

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
 * @brief Power spectral density of channels (channels x frequencies), as mne.time_frequency.Spectrum, estimated by
 * welch() or multitaper().
 *
 * welch() divides each channel into overlapping windowed segments, computes the FFT of each
 * segment, and averages the squared magnitudes; multitaper() averages the periodograms of the
 * data tapered with DPSS tapers, weighted by their concentrations. Both give a one-sided PSD
 * normalised so that integrating over frequency recovers the mean signal power.
 *
 * @snippet ex_dsp_analysis/main.cpp welch_psd_compute
 */
class DSPSHARED_EXPORT Spectrum
{
public:
    /** Window function applied to each segment before the FFT. */
    enum WindowType
    {
        Hann = 0,
        Hamming = 1,
        Blackman = 2,
        FlatTop = 3
    };

    //=========================================================================================================
    /**
     * Compute Welch PSD for every (selected) channel of a data matrix.
     *
     * @param[in] matData   Data matrix (n_channels × n_samples).
     * @param[in] dSFreq    Sampling frequency in Hz.
     * @param[in] iNfft     FFT length / segment length in samples (default 256).
     * @param[in] dOverlap  Fractional overlap between adjacent segments, in [0, 1) (default 0.5).
     * @param[in] window    Window function (default Hann).
     * @param[in] vecPicks  Channel row indices to process; empty = all channels.
     * @param[in] bRemoveDc Subtract each segment's mean first (remove_dc of mne.time_frequency.psd_array_welch).
     * @return              The Spectrum with matPsd (n_picks × iNfft/2+1) and vecFreqs.
     */
    static Spectrum welch(const Eigen::MatrixXd& matData,
                          double dSFreq,
                          int iNfft = 256,
                          double dOverlap = 0.5,
                          WindowType window = Hann,
                          const Eigen::RowVectorXi& vecPicks = Eigen::RowVectorXi(),
                          bool bRemoveDc = true);

    //=========================================================================================================
    /**
     * Compute Welch PSD for a single channel row vector.
     *
     * @param[in] vecData   Single-channel data (1 × n_samples row vector).
     * @param[in] dSFreq    Sampling frequency in Hz.
     * @param[in] iNfft     FFT / segment length in samples.
     * @param[in] dOverlap  Fractional segment overlap in [0, 1).
     * @param[in] window    Window function (periodic, as scipy's get_window).
     * @param[in] bRemoveDc Subtract each segment's mean first (remove_dc of mne.time_frequency.psd_array_welch).
     * @return              One-sided PSD row vector of length iNfft/2+1.
     */
    static Eigen::RowVectorXd welchVector(const Eigen::RowVectorXd& vecData,
                                          double dSFreq,
                                          int iNfft = 256,
                                          double dOverlap = 0.5,
                                          WindowType window = Hann,
                                          bool bRemoveDc = true);

    //=========================================================================================================
    /**
     * Build the frequency axis for a given FFT length and sampling frequency.
     *
     * @param[in] iNfft   FFT length.
     * @param[in] dSFreq  Sampling frequency in Hz.
     * @return            Row vector of length iNfft/2+1 with frequencies in Hz.
     */
    static Eigen::RowVectorXd freqAxis(int iNfft, double dSFreq);

    //=========================================================================================================
    /**
     * Compute the multitaper PSD of every channel of a data matrix, as mne.time_frequency.psd_array_multitaper.
     *
     * @param[in] matData         Data matrix (n_channels × n_times).
     * @param[in] sfreq           Sampling frequency in Hz.
     * @param[in] halfBandwidth   Half-bandwidth parameter (NW); default 4.0.
     * @param[in] nTapers         Number of DPSS tapers; -1 → as MNE-Python: those of the first floor(2*halfBandwidth)
     *                            with concentration > 0.9.
     * @param[in] nFft            FFT length; -1 → n_times.
     * @return                    The Spectrum with matPsd (n_channels × nFft/2+1) and vecFreqs.
     */
    static Spectrum multitaper(const Eigen::MatrixXd& matData,
                               double sfreq,
                               double halfBandwidth = 4.0,
                               int nTapers = -1,
                               int nFft = -1);

    //=========================================================================================================
    // Results of welch() and multitaper()

    Eigen::MatrixXd matPsd;      ///< n_channels × n_freqs; one-sided PSD in unit²/Hz
    Eigen::RowVectorXd vecFreqs; ///< Frequency axis in Hz

    //=========================================================================================================
    // What MNE-Python's Spectrum keeps with the PSD, read and written by read_spectrum() and write_spectrum()
    // (tfr_io.h)

    std::shared_ptr<const mne::Info> info;   ///< Measurement info of the channels (spectrum.info); null when not known. @since 3.0.0
    std::string method = "welch";            ///< The estimator ("welch" or "multitaper"). @since 3.0.0
    std::string instType = "Raw";            ///< The data it was computed from ("Raw", "Epochs" or "Evoked"). @since 3.0.0
    std::string dataType = "Power Spectrum"; ///< MNE-Python's description of the values. @since 3.0.0
    std::optional<int> nave;                 ///< Number of averaged epochs; none for continuous data. @since 3.0.0
    double sfreq = 0.0;                      ///< Sampling frequency of the data in Hz. @since 3.0.0

private:
    static Eigen::VectorXd buildWindow(int iN, WindowType window);
};

//=============================================================================================================
/**
 * @brief Power spectral density of each epoch (epochs x channels x frequencies), as
 * mne.time_frequency.EpochsSpectrum, with the events of the epochs; average() gives the Spectrum.
 *
 * @since 3.0.0
 */
class DSPSHARED_EXPORT EpochsSpectrum
{
public:
    //=========================================================================================================
    /**
     * Build the spectra of epochs from an array and an info, as mne.time_frequency.EpochsSpectrumArray: method
     * "unknown", instType "Array", data type "Power Spectrum", the sampling frequency of the info, the selection
     * 0, ..., n_epochs - 1 and an empty drop log. The events and event ids stay as given: none unless given, as
     * in MNE-Python.
     *
     * @param[in] data     The PSD of each epoch, n_channels × n_freqs.
     * @param[in] info     Measurement info of the channels: one channel per row of the data.
     * @param[in] freqs    Frequency axis in Hz: one frequency per column of the data.
     * @param[in] events   Sample, previous value and event id of each epoch; empty for none.
     * @param[in] eventId  Event names and their ids; empty for none.
     * @return The spectra, or ErrorCode::InvalidArgument if there is no info or the shapes do not agree.
     *
     * @since 3.0.0
     */
    [[nodiscard]] static Expected<EpochsSpectrum> fromArray(std::vector<Eigen::MatrixXd> data,
                                                            std::shared_ptr<const mne::Info> info,
                                                            Eigen::RowVectorXd freqs,
                                                            Eigen::Matrix<std::int64_t, Eigen::Dynamic, 3> events = {},
                                                            std::vector<std::pair<std::string, std::int64_t>> eventId = {});

    /** @return The mean PSD over the epochs, as EpochsSpectrum.average(): nave the number of epochs. */
    Spectrum average() const;

    std::vector<Eigen::MatrixXd> epochPsd;                     ///< Per epoch n_channels × n_freqs.
    Eigen::RowVectorXd vecFreqs;                               ///< Frequency axis in Hz.
    std::shared_ptr<const mne::Info> info;                     ///< Measurement info of the channels; null when not known.
    std::string method = "welch";                              ///< The estimator.
    std::string dataType = "Power Spectrum";                   ///< MNE-Python's description of the values.
    std::string instType = "Epochs";                           ///< The data it came from ("Epochs", or "Array" from fromArray()). @since 3.0.0
    double sfreq = 0.0;                                        ///< Sampling frequency of the data in Hz.
    Eigen::Matrix<std::int64_t, Eigen::Dynamic, 3> events;     ///< Sample, previous value and event id of each epoch.
    std::vector<std::pair<std::string, std::int64_t>> eventId; ///< Event names and their ids.
    std::vector<std::int64_t> selection;                       ///< Index of each epoch among the events of the original data.
    std::vector<std::vector<std::string>> dropLog;             ///< Why each event of the original data was dropped (empty: kept).
};

} // namespace mne

#endif // DSP_SPECTRUM_H
