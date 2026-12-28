//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     iir_design.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    IIR design as scipy.signal computes it: the analogue prototypes (Butterworth, Chebyshev I and II,
 *           elliptic, Bessel), their transformation to the band and the bilinear transform, second-order sections,
 *           the minimum order for pass- and stop-band specifications, and the notch of iirnotch.
 *
 * | Function | scipy.signal |
 * |---|---|
 * | iir_prototype() | buttap, cheb1ap(N, rp), cheb2ap(N, rs), ellipap(N, rp, rs), besselap(N, norm="phase") |
 * | iirfilter_zpk() | iirfilter(N, Wn, rp, rs, btype, ftype=..., output="zpk") |
 * | zpk_to_sos() | zpk2sos(z, p, k, pairing="nearest") |
 * | iir_order() | buttord, cheb1ord, cheb2ord, ellipord (as iirdesign uses them) |
 * | iirnotch() | iirnotch(w0, Q, fs) |
 * | sos_response() | freqz_sos (sosfreqz) at one frequency |
 * | sos_group_delay() | group_delay of the sections' transfer function at one frequency |
 *
 * mne.filter.construct_iir_filter calls iirfilter (an order) or iirdesign (gpass, gstop) with output="sos".
 * References: A. V. Oppenheim and R. W. Schafer, Discrete-Time Signal Processing, 3rd ed., Pearson 2010, ch. 7.1
 * (bilinear transform) and appendix B (continuous-time filters); S. J. Orfanidis, Introduction to Signal
 * Processing, Prentice Hall 1996, ch. 11.3 (notch filters).
 */

#ifndef DSP_IIR_DESIGN_H
#define DSP_IIR_DESIGN_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "iir_filter.h"

#include <mne/base/error.h>
#include <mne/dsp/dsp_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <string_view>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The pass band of a filter.
 *
 * @since 3.0.0
 */
enum class FilterBand
{
    LowPass,  /**< Passes below the edge. */
    HighPass, /**< Passes above the edge. */
    BandPass, /**< Passes between the two edges. */
    BandStop  /**< Stops between the two edges. */
};

/**
 * @param[in] band     The band type.
 * @return "lowpass", "highpass", "bandpass" or "bandstop" (scipy's btype).
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::string_view filter_band_name(FilterBand band);

//=============================================================================================================
/**
 * @brief The analogue prototype of an IIR design (ftype of scipy.signal.iirfilter).
 *
 * @since 3.0.0
 */
enum class IirFamily
{
    Butterworth, /**< "butter": maximally flat; the edge is the -3 dB point. */
    ChebyshevI,  /**< "cheby1": equiripple pass band of rp dB; the edge ends the ripple band. */
    ChebyshevII, /**< "cheby2": equiripple stop band of rs dB; the edge is where rs is first reached. */
    Elliptic,    /**< "ellip": equiripple in both bands (rp, rs); the edge ends the pass band. */
    Bessel       /**< "bessel" (norm "phase"): maximally flat group delay; the edge matches Butterworth's phase. */
};

/**
 * @param[in] family   The IIR family.
 * @return scipy's ftype: "butter", "cheby1", "cheby2", "ellip" or "bessel".
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::string_view iir_family_name(IirFamily family);

//=============================================================================================================
/**
 * @brief A transfer function by its zeros, poles and gain, H(s) or H(z) = gain prod(x - zeros) / prod(x - poles).
 *
 * @snippet ex_dsp_filter/main.cpp iir_design_usage
 *
 * @since 3.0.0
 */
struct ZeroPoleGain
{
    std::vector<std::complex<double>> zeros{}; /**< The zeros. */
    std::vector<std::complex<double>> poles{}; /**< The poles. */
    double gain = 1.0;                         /**< The gain. */
};

//=============================================================================================================
/**
 * @return The analogue low-pass prototype of order @p order with its edge at 1 rad/s, as scipy's buttap, cheb1ap,
 *         cheb2ap, ellipap and besselap (norm "phase"), or InvalidArgument for an order below 1, a missing ripple
 *         or attenuation, or an elliptic specification that cannot be met.
 *
 * @param[in] family   The prototype.
 * @param[in] order    The order N, at least 1 (at most 25 for Bessel).
 * @param[in] rp       The pass-band ripple in dB (Chebyshev I, elliptic).
 * @param[in] rs       The stop-band attenuation in dB (Chebyshev II, elliptic); must exceed @p rp for an
 *                     elliptic prototype of order greater than one.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<ZeroPoleGain> iir_prototype(IirFamily family, int order, double rp, double rs);

//=============================================================================================================
/**
 * The digital IIR filter of scipy.signal.iirfilter(order, wn, rp, rs, btype, ftype, output="zpk"): the prototype
 * transformed to the band at the pre-warped edges 4 tan(pi wn / 2) and mapped by the bilinear transform (fs = 2).
 * A band-pass or band-stop of order N has 2 N poles.
 *
 * @param[in] order    The order N.
 * @param[in] wn       The edges relative to Nyquist, in (0, 1): one for a low- or high-pass, two increasing ones
 *                     for a band-pass or band-stop.
 * @param[in] band     The band.
 * @param[in] family   The prototype.
 * @param[in] rp       The pass-band ripple in dB (Chebyshev I, elliptic).
 * @param[in] rs       The stop-band attenuation in dB (Chebyshev II, elliptic).
 *
 * @return The zeros, poles and gain in z, or InvalidArgument.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<ZeroPoleGain> iirfilter_zpk(int order, const std::vector<double>& wn, FilterBand band, IirFamily family, double rp, double rs);

//=============================================================================================================
/**
 * @return Second-order sections of the digital transfer function, as scipy.signal.zpk2sos(z, p, k,
 *         pairing="nearest"): the poles closest to the unit circle last, each paired with its nearest zeros, the
 *         gain in the first section.
 *
 * @param[in] zpk   The zeros, poles and gain in z.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::vector<IIRBiquad> zpk_to_sos(const ZeroPoleGain& zpk);

//=============================================================================================================
/**
 * @brief The order and the natural frequencies (the wn of iirfilter_zpk()) of a minimum-order design.
 *
 * @snippet ex_dsp_filter/main.cpp iir_design_usage
 *
 * @since 3.0.0
 */
struct IirOrder
{
    int order = 0;                         /**< The order N. */
    std::vector<double> wn{};              /**< The edges relative to Nyquist. */
    FilterBand band = FilterBand::LowPass; /**< The band, from the order of the pass- and stop-band edges. */
};

/**
 * The lowest order of a digital design that loses no more than @p gpass dB in the pass band and attenuates at least
 * @p gstop dB in the stop band, with its natural frequencies, as scipy.signal.buttord, cheb1ord, cheb2ord and
 * ellipord (the order selection of iirdesign; a band-stop moves its pass-band edges by scipy.optimize.fminbound).
 *
 * @param[in] family   The prototype; Bessel has no order selection.
 * @param[in] wp       The pass-band edges relative to Nyquist (one or two increasing values in (0, 1)).
 * @param[in] ws       As many increasing stop-band edges in (0, 1): above wp for a low-pass, below for a high-pass,
 *                     strictly outside for a band-pass or strictly inside for a band-stop.
 * @param[in] gpass    The most loss in the pass band in dB, above 0.
 * @param[in] gstop    The least attenuation in the stop band in dB, above gpass.
 *
 * @return The order, natural frequencies and band, or InvalidArgument for invalid specifications or an order
 *         that cannot be represented as a positive int.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<IirOrder> iir_order(IirFamily family, const std::vector<double>& wp, const std::vector<double>& ws, double gpass, double gstop);

//=============================================================================================================
/**
 * @return The second-order notch of scipy.signal.iirnotch(frequency, quality, sfreq): zeros on the unit circle at the
 *         frequency, poles inside it at the same angle; its -3 dB band is frequency / quality wide.
 *
 * @param[in] frequency   The frequency to remove in Hz, in (0, sfreq / 2).
 * @param[in] quality     The quality factor Q, above 0.
 * @param[in] sfreq       The sampling frequency in Hz.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT IIRBiquad iirnotch(double frequency, double quality, double sfreq);

//=============================================================================================================
/**
 * @return The frequency response of the sections at @p frequency, the product of each section's
 *         (b0 + b1 z^-1 + b2 z^-2) / (1 + a1 z^-1 + a2 z^-2) at z = exp(2 pi i frequency / sfreq).
 *
 * @param[in] sos         The sections.
 * @param[in] frequency   The frequency in Hz.
 * @param[in] sfreq       The sampling frequency in Hz.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::complex<double> sos_response(const std::vector<IIRBiquad>& sos, double frequency, double sfreq);

//=============================================================================================================
/**
 * @return The group delay of the sections at @p frequency in samples, -d arg H / d omega, the sum of the delays of
 *         the sections' numerators less those of their denominators (scipy.signal.group_delay of each section).
 *
 * @param[in] sos         The sections.
 * @param[in] frequency   The frequency in Hz.
 * @param[in] sfreq       The sampling frequency in Hz.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT double sos_group_delay(const std::vector<IIRBiquad>& sos, double frequency, double sfreq);

//=============================================================================================================
/**
 * @return The poles of the sections, the roots of each 1 + a1 z^-1 + a2 z^-2 (one for a first-order section).
 *
 * @param[in] sos   The sections.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::vector<std::complex<double>> sos_poles(const std::vector<IIRBiquad>& sos);

} // namespace mne

#endif // DSP_IIR_DESIGN_H
