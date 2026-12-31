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
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <span>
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
     * Design a Butterworth filter as a cascade of second-order sections, as scipy.signal.butter(iOrder, ...,
     * output="sos") and mne.filter.construct_iir_filter(dict(order=iOrder, ftype="butter", output="sos")): the
     * analogue prototype transformed to the pre-warped band and mapped by the bilinear transform, unit gain in the
     * pass band. Since 3.0.0 a band-pass or band-stop of order n has 2 n poles in n sections, as scipy's (it had 4 n).
     *
     * @param[in] iOrder       Filter order (≥ 1).  For BP/BS the effective order is 2*iOrder.
     * @param[in] type         Filter type: LowPass, HighPass, BandPass, or BandStop.
     * @param[in] dCutoffLow   Lower cutoff frequency in Hz. Used for LP, HP, BP, BS.
     * @param[in] dCutoffHigh  Upper cutoff frequency in Hz. Used for BP and BS only.
     * @param[in] dSFreq       Sampling frequency in Hz.
     *
     * @return The sections (multiply their transfer functions to get H(z)).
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
     * @param[in] samples   Contiguous samples of one channel in time order.
     * @param[in] sos       Second-order sections from designButterworth().
     *
     * @return Filtered samples in the input units, one per input sample.
     * @since 3.0.0
     */
    static std::vector<double> applySos(std::span<const double> samples,
                                        const std::vector<IIRBiquad>& sos);

    //=========================================================================================================
    /**
     * Apply a biquad cascade with zero-phase (forward + backward pass) to one row.
     * The effective order is doubled and there is no phase distortion.
     *
     * @param[in] samples   Contiguous samples of one channel in time order.
     * @param[in] sos       Second-order sections from designButterworth().
     *
     * @return Zero-phase filtered samples in the input units, one per input sample.
     * @since 3.0.0
     */
    static std::vector<double> applyZeroPhase(std::span<const double> samples,
                                              const std::vector<IIRBiquad>& sos);

    //=========================================================================================================
    /**
     * Apply the zero-state forward and backward passes of applyZeroPhase() in place.
     * Each pass starts at rest, with no reflection padding or steady-state initialization.
     *
     * @param[in,out] samples Contiguous samples of one channel in time order.
     * @param[in] sos Second-order sections in cascade order.
     * @since 3.0.0
     */
    static void applyZeroPhaseInPlace(std::span<double> samples, const std::vector<IIRBiquad>& sos);

    //=========================================================================================================
    /**
     * Apply zero-phase filtering to every row of a matrix (each row = one channel).
     *
     * @param[in] matData   Input matrix (n_channels x n_samples).
     * @param[in] sos       Second-order sections from designButterworth().
     *
     * @return Filtered matrix (n_channels x n_samples). The input is unchanged.
     * @since 3.0.0
     */
    static Matrix<double> applyZeroPhaseMatrix(MatrixView<const double> matData,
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
     * @since 3.0.0
     */
    static void runSection(const IIRBiquad& bq, double* data, std::ptrdiff_t samples, std::ptrdiff_t stride, double& s1,
                           double& s2) noexcept MNE_NONBLOCKING;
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
     * @return false, with block and state unchanged, if block.extent(0) != channels().
     * @since 3.0.0
     */
    bool process(MatrixView<double> block) noexcept MNE_NONBLOCKING;

    /** Returns every channel to rest (zero state), as before the first block; allocates nothing. */
    void reset() noexcept MNE_NONBLOCKING;

    /** @return Rows expected by process(). */
    int channels() const noexcept;

private:
    std::vector<IIRBiquad> m_sos;
    struct Delay
    {
        double s1 = 0.0;
        double s2 = 0.0;
    };
    std::size_t m_channels;
    std::vector<Delay> m_state; /**< One delay pair per section, contiguous within each channel. */
};

//=============================================================================================================
/**
 * Estimates how long a filter rings as mne.filter.estimate_ringing_samples(sos, max_try): the impulse response in
 * chunks of 1000 samples until a chunk holds no value above 0.001 of the largest one so far; the padding (padlen)
 * of construct_iir_filter.
 *
 * @param[in] sos       The second-order sections.
 * @param[in] max_try   Samples to try at most (rounded up to a multiple of 1000).
 *
 * @return The samples the response rings, max_try (rounded up) if it still rings there.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT int estimate_ringing_samples(const std::vector<IIRBiquad>& sos, int max_try = 100000);

//=============================================================================================================
/**
 * Filters every row forward and backward (zero phase) as mne.filter.filter_data(..., method="iir") does with
 * second-order sections: the row is padded by @p padlen samples of odd reflection ("reflect_limited"), filtered by
 * scipy.signal.sosfiltfilt (each pass starting from the steady state of its first sample) and the padding removed.
 *
 * @param[in,out] data     Channels by samples, replaced in place. Empty sections leave the samples unchanged.
 * @param[in]     sos      The second-order sections, e.g. of IIRFilter::designButterworth().
 * @param[in]     padlen   The padding; negative for estimate_ringing_samples(sos), construct_iir_filter's padlen.
 *                         It is limited to the samples of a row minus one.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT void iir_filter_data(MatrixView<double> data, const std::vector<IIRBiquad>& sos, int padlen = -1);

} // namespace mne

#endif // DSP_IIR_FILTER_H
