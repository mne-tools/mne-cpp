//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     fir_filter.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Discoverable design / apply façade over the @ref mne::FilterKernel FIR engine.
 *
 * FIRFilter mirrors the @ref mne::IIRFilter API surface (design, apply,
 * applyZeroPhase, applyZeroPhaseMatrix) so callers see one consistent
 * way of building and running FIR or IIR filters in mne-cpp. Internally
 * every call delegates to @ref mne::FilterKernel, which executes the actual
 * frequency-domain overlap-add convolution against the precomputed FFT
 * of the impulse response.
 *
 * All cutoff / bandwidth parameters are specified in Hz; normalisation
 * against the sampling frequency happens inside the design step. Because
 * the underlying kernels are linear-phase Type-I FIRs, the zero-phase
 * helpers simply remove the deterministic @c (NumTaps-1)/2 group delay
 * after a single forward pass — no forward / backward filtering is
 * required.
 */

#ifndef DSP_FIR_FILTER_H
#define DSP_FIR_FILTER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>
#include "filter_kernel.h"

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

//=============================================================================================================
/**
 * @brief Discoverable façade over the FilterKernel FIR-filter engine.
 *
 * Mirrors the IIRFilter API:
 *
 * @snippet ex_dsp_analysis/main.cpp fir_filter_usage
 *
 * designMne / filterData reproduce mne.filter.create_filter / filter_data:
 *
 * @snippet ex_dsp_analysis/main.cpp fir_filter_mne_usage
 */
class DSPSHARED_EXPORT FIRFilter
{
public:
    //=========================================================================================================
    /**
     * @brief FIR filter type — mirrors IIRFilter::FilterType for a uniform API.
     */
    enum FilterType
    {
        LowPass = 0,  /**< Low-pass filter. */
        HighPass = 1, /**< High-pass filter. */
        BandPass = 2, /**< Band-pass filter. */
        BandStop = 3  /**< Band-stop (notch) filter. */
    };

    //=========================================================================================================
    /**
     * @brief FIR design method — wraps FilterKernel's iDesignMethod integer codes.
     */
    enum DesignMethod
    {
        Cosine = 0,        /**< Cosine window (fast, moderate roll-off). */
        ParksMcClellan = 1 /**< Equiripple Parks-McClellan (optimal minimax). */
    };

    //=========================================================================================================
    /**
     * Design a linear-phase FIR filter using FilterKernel as the backend.
     *
     * Frequencies are given in Hz; the method converts them to the Nyquist-normalised form
     * expected by FilterKernel internally.
     *
     * @param[in] iOrder        Filter order (number of taps − 1).  Must be even for linear phase.
     * @param[in] type          Filter type (LowPass, HighPass, BandPass, BandStop).
     * @param[in] dCutoffLow    Lower cutoff frequency in Hz.
     *                          For LowPass/HighPass: the single cutoff.
     *                          For BandPass/BandStop: lower edge of the transition band.
     * @param[in] dCutoffHigh   Upper cutoff frequency in Hz (ignored for LowPass/HighPass).
     * @param[in] dSFreq        Sampling frequency in Hz.
     * @param[in] dTransition   Width of the transition band in Hz (Parks-McClellan steepness /
     *                          Cosine roll-off width).  Defaults to 5 Hz.
     * @param[in] method        Design method (Cosine or ParksMcClellan).
     *
     * @return A ready-to-use FilterKernel object.
     */
    static FilterKernel design(int iOrder,
                               FilterType type,
                               double dCutoffLow,
                               double dCutoffHigh,
                               double dSFreq,
                               double dTransition = 5.0,
                               DesignMethod method = Cosine);

    //=========================================================================================================
    /**
     * Apply the filter to a single row vector.
     *
     * Uses overlap-add FFT convolution.  The group delay of a symmetric FIR is removed by the
     * FilterKernel engine (it takes the output segment starting at order/2), so the result is
     * already approximately zero-phase for symmetric designs.
     *
     * @param[in]     vecData   Input row vector.
     * @param[in,out] kernel    FilterKernel (prepareFilter is called if needed).
     *
     * @return Filtered row vector (same length as input).
     */
    static Eigen::RowVectorXd apply(const Eigen::RowVectorXd& vecData,
                                    FilterKernel& kernel);

    //=========================================================================================================
    /**
     * Apply the filter in a zero-phase forward-backward pass to a single row vector.
     *
     * Runs the filter twice (forward then reverse) to achieve exactly zero phase shift.
     * Effective order is doubled; transition bandwidth is halved.
     *
     * @param[in]     vecData   Input row vector.
     * @param[in,out] kernel    FilterKernel.
     *
     * @return Zero-phase filtered row vector.
     */
    static Eigen::RowVectorXd applyZeroPhase(const Eigen::RowVectorXd& vecData,
                                             FilterKernel& kernel);

    //=========================================================================================================
    /**
     * Apply the filter in a zero-phase forward-backward pass to every row of a matrix.
     *
     * @param[in]     matData   Input matrix (n_channels × n_samples).
     * @param[in,out] kernel    FilterKernel.
     * @param[in]     vecPicks  Optional row indices to filter; if empty, all rows are filtered.
     *
     * @return Zero-phase filtered matrix (same dimensions as input).
     */
    static Eigen::MatrixXd applyZeroPhaseMatrix(const Eigen::MatrixXd& matData,
                                                FilterKernel& kernel,
                                                const Eigen::RowVectorXi& vecPicks = Eigen::RowVectorXi());

    //=========================================================================================================
    /**
     * Designs the zero-phase FIR filter of @c mne.filter.create_filter with its defaults: firwin
     * design with a Hamming window, "auto" transition bands (min(max(0.25 f, 2 Hz), f) below,
     * min(max(0.25 f, 2 Hz), Nyquist - f) above) and "auto" length 3.3 / narrowest band.
     *
     * With @p dLFreq above @p dHFreq it is the band-stop of create_filter(l_freq > h_freq), which passes below
     * @p dHFreq and above @p dLFreq (since 3.0.0).
     *
     * @param[in] dSFreq   Sampling frequency in Hz.
     * @param[in] dLFreq   High-pass edge in Hz, or a negative value for a low-pass.
     * @param[in] dHFreq   Low-pass edge in Hz, or a negative value for a high-pass.
     *
     * @return The odd-length impulse response.
     */
    static Eigen::RowVectorXd designMne(double dSFreq, double dLFreq, double dHFreq);

    //=========================================================================================================
    /**
     * Filters every row like @c mne.filter.filter_data with its FIR defaults: the designMne
     * kernel applied by overlap-save with zero phase, each row padded by reflecting it about
     * its end samples ("reflect_limited").
     *
     * @param[in] matData   Data, one row per channel.
     * @param[in] dSFreq    Sampling frequency in Hz.
     * @param[in] dLFreq    High-pass edge in Hz, or a negative value for a low-pass.
     * @param[in] dHFreq    Low-pass edge in Hz, or a negative value for a high-pass.
     *
     * @return The filtered data.
     */
    static Eigen::MatrixXd filterData(const Eigen::MatrixXd& matData, double dSFreq, double dLFreq, double dHFreq);

    //=========================================================================================================
    /**
     * Designs the zero-phase FIR band-stop filter of @c mne.filter.notch_filter with its defaults (method
     * "fir"): firwin design with a Hamming window, a stop band of width f / 200 around each line frequency f,
     * transition bands of 0.5 Hz on both sides and the "auto" length 3.3 / 0.5 Hz.
     *
     * @param[in] dSFreq   Sampling frequency in Hz.
     * @param[in] freqs    Line frequencies in Hz, e.g. 60, 120, 180; those outside (0, Nyquist) are skipped.
     *
     * @return The odd-length impulse response; the unit impulse without a frequency.
     *
     * @since 3.0.0
     */
    static Eigen::RowVectorXd designMneNotch(double dSFreq, const std::vector<double>& freqs);

    //=========================================================================================================
    /**
     * Filters every row like @c mne.filter.notch_filter with its FIR defaults: the designMneNotch kernel
     * applied by overlap-save with zero phase and "reflect_limited" padding.
     *
     * @param[in] matData   Data, one row per channel.
     * @param[in] dSFreq    Sampling frequency in Hz.
     * @param[in] freqs     Line frequencies in Hz.
     *
     * @return The filtered data.
     *
     * @since 3.0.0
     */
    static Eigen::MatrixXd notchData(const Eigen::MatrixXd& matData, double dSFreq, const std::vector<double>& freqs);

    //=========================================================================================================
    /**
     * Filters every row with an odd-length zero-phase kernel, e.g. of designMne() or designMneNotch(), as
     * filterData() does: overlap-save with "reflect_limited" padding of min(length of @p h, samples) - 1.
     *
     * @param[in] matData   Data, one row per channel.
     * @param[in] h         The odd-length (centred) impulse response.
     *
     * @return The filtered data.
     *
     * @since 3.0.0
     */
    static Eigen::MatrixXd filterKernel(const Eigen::MatrixXd& matData, const Eigen::RowVectorXd& h);

    /** Window of firwin2 / filterDataZeroDouble (scipy / MNE-Python fir_window). */
    enum class FirWindow
    {
        Hann,   /**< "hann" (MNE-Python ECG/EOG event detection). */
        Hamming /**< "hamming" (MNE-Python filter default). */
    };

    //=========================================================================================================
    /**
     * Frequency-sampling FIR design, as @c scipy.signal.firwin2(nTaps, freq, gain, window=...).
     *
     * @param[in] nTaps   Number of taps; an even count needs zero gain at Nyquist.
     * @param[in] freq    Increasing frequencies from 0 to 1 (Nyquist).
     * @param[in] gain    Gain at each frequency.
     * @param[in] window  The window.
     *
     * @return The impulse response.
     */
    static Eigen::RowVectorXd firwin2(int nTaps, const std::vector<double>& freq, const std::vector<double>& gain,
                                      FirWindow window = FirWindow::Hann);

    //=========================================================================================================
    /**
     * Band-pass every row like @c mne.filter.filter_data(x, sfreq, l_freq, h_freq, None, "10s", 0.5, 0.5,
     * phase="zero-double", fir_window=..., fir_design="firwin2"): Hann for MNE-Python's ECG and EOG
     * event detection, Hamming for the data filter of compute_proj_ecg / compute_proj_eog.
     *
     * @param[in] matData   Data, one row per channel.
     * @param[in] dSFreq    Sampling frequency in Hz.
     * @param[in] dLFreq    High-pass edge in Hz.
     * @param[in] dHFreq    Low-pass edge in Hz.
     * @param[in] window    The FIR window.
     *
     * @return The filtered data.
     */
    static Eigen::MatrixXd filterDataZeroDouble(const Eigen::MatrixXd& matData, double dSFreq, double dLFreq, double dHFreq,
                                                FirWindow window = FirWindow::Hann);

private:
    /** The firwin design of mne.filter._firwin_design (Hamming) from piecewise-constant gain points up to Nyquist. */
    static Eigen::RowVectorXd firwinGains(double nyquist, const std::vector<double>& freq, const std::vector<double>& gain, int nTaps);

    /** Zero-phase overlap-save of an odd-length (centred) h with nEdge samples of reflect_limited padding. */
    static Eigen::MatrixXd overlapAddZeroPhase(const Eigen::MatrixXd& matData, const Eigen::RowVectorXd& h, Eigen::Index nEdge);
};

} // namespace mne

#endif // DSP_FIR_FILTER_H
