//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     iir_filter.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March 2026
 * @brief    Butterworth IIR filter design and application via numerically stable second-order sections.
 *
 * Direct-form realisations of high-order IIR filters are numerically
 * unstable on finite-precision hardware because tiny coefficient
 * perturbations cause large pole-position errors. IIRFilter side-steps
 * the problem by factoring every Butterworth design into a cascade of
 * second-order sections (biquads, SOS), each carrying one conjugate
 * pole pair, then iterating the cascade with the standard Direct-Form II
 * topology. The result is well-behaved up to very high orders and is the
 * same arrangement that @c scipy.signal.sosfilt uses.
 *
 * The design itself follows the classical pipeline: analogue Butterworth
 * prototype → lowpass-to-(LP|HP|BP|BS) frequency transform with pre-warped
 * edge frequencies → bilinear @c s→z mapping. Zero-phase filtering is
 * provided by running the SOS cascade forward, time-reversing, running it
 * a second time and time-reversing again, which cancels the per-section
 * group delay exactly.
 *
 * Reference: A. V. Oppenheim & R. W. Schafer, "Discrete-Time Signal
 * Processing", 3rd ed., Ch. 7.
 */

#ifndef DSP_IIR_FILTER_H
#define DSP_IIR_FILTER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/realtime.h>
#include <mne/dsp/dsp_global.h>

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
 * @brief Coefficients of one second-order IIR section (biquad).
 *
 * Transfer function (Direct-Form II):
 * @code
 *   H(z) = (b0 + b1*z^-1 + b2*z^-2) / (1 + a1*z^-1 + a2*z^-2)
 * @endcode
 * Note: a0 is normalised to 1.  For first-order sections set b2 = a2 = 0.
 *
 * @snippet ex_dsp_spectral/main.cpp iir_filter_usage
 */
struct DSPSHARED_EXPORT IIRBiquad
{
    double b0 = 1.0; /**< Numerator coefficient z^0. */
    double b1 = 0.0; /**< Numerator coefficient z^-1. */
    double b2 = 0.0; /**< Numerator coefficient z^-2. */
    double a1 = 0.0; /**< Denominator coefficient z^-1 (a0 normalised to 1). */
    double a2 = 0.0; /**< Denominator coefficient z^-2. */
};

//=============================================================================================================
/**
 * @brief Butterworth IIR filter design and application using second-order sections.
 *
 * All filter types (LP, HP, BP, BS) are supported via the classical analogue-prototype →
 * bilinear-transform design route with pre-warped cutoff frequencies.  The resulting
 * biquad cascade is numerically stable for high filter orders.
 *
 * @snippet ex_dsp_spectral/main.cpp iir_filter_usage
 */
class DSPSHARED_EXPORT IIRFilter
{
public:
    //=========================================================================================================
    /**
     * @brief Filter type selector.
     */
    enum FilterType
    {
        LowPass = 0,  /**< Low-pass: attenuate above cutoffLow. */
        HighPass = 1, /**< High-pass: attenuate below cutoffLow. */
        BandPass = 2, /**< Band-pass: pass cutoffLow–cutoffHigh. */
        BandStop = 3  /**< Band-stop (notch): attenuate cutoffLow–cutoffHigh. */
    };

    //=========================================================================================================
    /**
     * Design a Butterworth filter as a cascade of second-order sections.
     *
     * @param[in] iOrder       Filter order (≥ 1).  For BP/BS the effective order is 2*iOrder.
     * @param[in] type         Filter type: LowPass, HighPass, BandPass, or BandStop.
     * @param[in] dCutoffLow   Lower cutoff frequency in Hz. Used for LP, HP, BP, BS.
     * @param[in] dCutoffHigh  Upper cutoff frequency in Hz. Used for BP and BS only.
     * @param[in] dSFreq       Sampling frequency in Hz.
     *
     * @return QVector of IIRBiquad sections (multiply their transfer functions to get H(z)).
     */
    static std::vector<IIRBiquad> designButterworth(int iOrder,
                                                    FilterType type,
                                                    double dCutoffLow,
                                                    double dCutoffHigh,
                                                    double dSFreq);

    //=========================================================================================================
    /**
     * Apply a biquad cascade to one data row (causal, single-pass).
     *
     * @param[in] vecData   Input row vector.
     * @param[in] sos       Second-order sections from designButterworth().
     *
     * @return Filtered row vector (same length as vecData).
     */
    static Eigen::RowVectorXd applySos(const Eigen::RowVectorXd& vecData,
                                       const std::vector<IIRBiquad>& sos);

    //=========================================================================================================
    /**
     * Apply a biquad cascade with zero-phase (forward + backward pass) to one row.
     * The effective order is doubled and there is no phase distortion.
     *
     * @param[in] vecData   Input row vector.
     * @param[in] sos       Second-order sections from designButterworth().
     *
     * @return Zero-phase filtered row vector (same length as vecData).
     */
    static Eigen::RowVectorXd applyZeroPhase(const Eigen::RowVectorXd& vecData,
                                             const std::vector<IIRBiquad>& sos);

    //=========================================================================================================
    /**
     * Apply zero-phase filtering to every row of a matrix (each row = one channel).
     *
     * @param[in] matData   Input matrix (n_channels x n_samples).
     * @param[in] sos       Second-order sections from designButterworth().
     *
     * @return Filtered matrix (n_channels x n_samples).
     */
    static Eigen::MatrixXd applyZeroPhaseMatrix(const Eigen::MatrixXd& matData,
                                                const std::vector<IIRBiquad>& sos);

    //=========================================================================================================
    /**
     * Runs one section in place, continuing from its transposed direct-form II state. The kernel of
     * applySos() and IIRStreamFilter, so both give identical results; allocates nothing (MNE_NONBLOCKING since 3.0.0).
     *
     * @param[in] bq            The section.
     * @param[in, out] data     First value; filtered in place.
     * @param[in] samples       Number of values.
     * @param[in] stride        Distance between consecutive values, in doubles.
     * @param[in, out] s1       First state variable.
     * @param[in, out] s2       Second state variable.
     */
    static void runSection(const IIRBiquad& bq, double* data, Eigen::Index samples, Eigen::Index stride, double& s1,
                           double& s2) noexcept MNE_NONBLOCKING;

private:
    //=========================================================================================================
    /**
     * Compute Butterworth analogue prototype poles for a normalised LP prototype (cutoff = 1 rad/s).
     * Returns the n poles in the left half-plane (negative real part).
     *
     * @param[in] n  Filter order.
     * @return       Vector of n complex poles.
     */
    static std::vector<std::complex<double>> butterworthPrototypePoles(int n);

    //=========================================================================================================
    /**
     * Convert one complex-conjugate analogue pole pair to a digital biquad via the bilinear transform.
     *
     * @param[in] pole   One of the complex conjugate pair.
     * @param[in] dC     Pre-warp constant 2*fs.
     * @param[in] dGain  Gain to apply to the section numerator (for passband normalisation).
     *
     * @return  IIRBiquad with normalised coefficients.
     */
    static IIRBiquad poleToDigitalBiquad(std::complex<double> pole,
                                         double dC,
                                         double dGain);

    //=========================================================================================================
    /**
     * Convert one real analogue pole to a digital first-order section via the bilinear transform
     * (b2 = a2 = 0 in the returned IIRBiquad).
     *
     * @param[in] dPoleReal  Real pole value (must be negative for stability).
     * @param[in] dC         Pre-warp constant 2*fs.
     * @param[in] dGain      Gain to apply to the section numerator.
     *
     * @return  IIRBiquad representing a first-order section (b2 = a2 = 0).
     */
    static IIRBiquad realPoleToDigitalSection(double dPoleReal,
                                              double dC,
                                              double dGain);
};

//=============================================================================================================
/**
 * @brief Causal second-order-section filter that keeps its state between blocks.
 *
 * For filtering acquired data block by block (e.g. decoded from an mne_acq view): the output over any split
 * into blocks is bit-identical to IIRFilter::applySos() over the whole recording, so online and offline
 * results agree exactly. One state per channel and section, allocated once.
 *
 * @snippet ex_dsp_spectral/main.cpp iir_stream_usage
 */
class DSPSHARED_EXPORT IIRStreamFilter
{
public:
    /**
     * Allocates the state of every channel and section; the real-time standard's prepare step.
     *
     * @param[in] sos        Second-order sections, e.g. from IIRFilter::designButterworth(); empty passes data through.
     * @param[in] channels   Rows of every block.
     */
    IIRStreamFilter(const std::vector<IIRBiquad>& sos, int channels);

    /**
     * Filters @p block (channels x samples) in place, continuing from the previous block; allocates nothing
     * (noexcept and MNE_NONBLOCKING since 3.0.0).
     *
     * @param[in, out] block   The next samples of every channel.
     *
     * @return false, with block and state unchanged, if block.rows() != channels().
     */
    bool process(Eigen::Ref<Eigen::MatrixXd> block) noexcept MNE_NONBLOCKING;

    /** Returns every channel to rest (zero state), as before the first block; allocates nothing. */
    void reset() noexcept MNE_NONBLOCKING;

    /** @return Rows expected by process(). */
    int channels() const noexcept;

private:
    std::vector<IIRBiquad> m_sos;
    Eigen::MatrixXd m_state; /**< channels x (2 * sections): s1, s2 of each section. */
};

} // namespace mne

#endif // DSP_IIR_FILTER_H
