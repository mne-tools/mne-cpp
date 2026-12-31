//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_design.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The filter designer of MNE-CPP: a low-pass, high-pass, band-pass or band-stop of an explicitly chosen
 *           family with its real parameters (FIR window method, FIR equiripple, IIR Butterworth, Chebyshev I and II,
 *           elliptic, Bessel), the notch filter at line frequencies, their application to data as MNE-Python applies
 *           them, and the characteristics computed from the designed filter.
 *
 * | Function | MNE-Python / scipy |
 * |---|---|
 * | create_filter() | mne.filter.create_filter(None, sfreq, l_freq, h_freq, filter_length, l_trans_bandwidth, h_trans_bandwidth, method, iir_params, phase, fir_window, fir_design); FIR equiripple by scipy.signal.remez |
 * | create_notch_filter() | the filter of mne.filter.notch_filter(method="fir", notch_widths, trans_bandwidth, phase); scipy.signal.iirnotch(f, Q) per line frequency |
 * | apply_filter() | mne.filter.filter_data / notch_filter with that filter: overlap-save with "reflect_limited" padding (FIR), sosfiltfilt with padlen (IIR zero phase) or sosfilt (IIR forward) |
 * | filter_characteristics() | measured with scipy.signal.freqz / sosfreqz and group_delay on a grid of 16385 frequencies from 0 to Nyquist |
 *
 * The edges follow mne.filter.create_filter: @c l_freq is the high-pass edge, @c h_freq the low-pass edge; both
 * with l_freq < h_freq give a band-pass, with l_freq > h_freq a band-stop that passes below h_freq and above
 * l_freq. For the FIR designs the edges are the pass-band edges and the stop band begins a transition bandwidth
 * further out; for IIR designs of a given order they are scipy's critical frequencies Wn, whose meaning depends on
 * the family (see IirFamily).
 *
 * References: A. Widmann, E. Schröger and B. Maess, Digital filter design for electrophysiological data - a
 * practical approach, J. Neurosci. Methods 250 (2015) 34-46; A. V. Oppenheim and R. W. Schafer, Discrete-Time
 * Signal Processing, 3rd ed., Pearson 2010, ch. 5 (group delay, minimum phase) and 7 (filter design).
 */

#ifndef DSP_FILTER_DESIGN_H
#define DSP_FILTER_DESIGN_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "fir_design.h"
#include "iir_design.h"
#include "iir_filter.h"

#include <mne/base/error.h>
#include <mne/dsp/dsp_global.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <complex>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief The design family of a band filter.
 *
 * @since 3.0.0
 */
enum class FilterFamily
{
    FirWindow,     /**< FIR, window method (create_filter(method="fir", fir_design="firwin" or "firwin2")). */
    FirEquiripple, /**< FIR, equiripple by Parks-McClellan (scipy.signal.remez) for ripple and attenuation targets. */
    Butterworth,   /**< IIR Butterworth (iir_params ftype "butter"). */
    ChebyshevI,    /**< IIR Chebyshev type I (ftype "cheby1", rp). */
    ChebyshevII,   /**< IIR Chebyshev type II (ftype "cheby2", rs). */
    Elliptic,      /**< IIR elliptic (Cauer, ftype "ellip", rp and rs). */
    Bessel         /**< IIR Bessel-Thomson (ftype "bessel", norm "phase"). */
};

/**
 * @param[in] family   The design family.
 * @return "fir_window", "fir_equiripple", "butter", "cheby1", "cheby2", "ellip" or "bessel".
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::string_view filter_family_name(FilterFamily family);

/**
 * @param[in] name     A name of filter_family_name().
 * @return The family of @p name, or none.
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::optional<FilterFamily> filter_family_of(std::string_view name);

/**
 * @param[in] family   The design family.
 * @return Whether @p family is an IIR design.
 * @since 3.0.0
 */
DSPSHARED_EXPORT bool is_iir(FilterFamily family);

//=============================================================================================================
/**
 * @brief How a filter is applied (MNE-Python's phase).
 *
 * @since 3.0.0
 */
enum class FilterPhase
{
    Zero,        /**< "zero": FIR applied once with its delay of (N - 1) / 2 removed; IIR forward and backward. Non-causal, no delay. */
    ZeroDouble,  /**< "zero-double": FIR applied forward and backward, the magnitude squared. Non-causal, no delay. */
    Linear,      /**< "linear": FIR applied once, causal, every frequency delayed by (N - 1) / 2 samples. */
    Minimum,     /**< "minimum": the minimum-phase FIR of the same magnitude, causal, the least delay. */
    MinimumHalf, /**< "minimum-half": minimum phase from a design of 2 N - 1 taps and half its dB attenuation, causal. */
    Forward      /**< "forward": IIR applied once forward, causal, frequency-dependent delay. */
};

/**
 * @param[in] phase    The phase.
 * @return MNE-Python's name: "zero", "zero-double", "linear", "minimum", "minimum-half", "forward".
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::string_view filter_phase_name(FilterPhase phase);

/**
 * @param[in] name     A name of filter_phase_name().
 * @return The phase of @p name, or none.
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::optional<FilterPhase> filter_phase_of(std::string_view name);

/**
 * @param[in] name     A name of filter_window_name().
 * @return The window of @p name, or none.
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::optional<FilterWindow> filter_window_of(std::string_view name);

//=============================================================================================================
/**
 * @brief The FIR design method of the window family (MNE-Python's fir_design).
 *
 * @since 3.0.0
 */
enum class FirDesign
{
    Firwin, /**< "firwin": windowed-sinc steps, one per transition, each as long as its transition needs. */
    Firwin2 /**< "firwin2": frequency sampling of the piecewise-linear gain, windowed; twice the automatic length. */
};

//=============================================================================================================
/**
 * @brief The design of a band filter: its family and the parameters of that family. Fields of other families are
 * ignored. The defaults are MNE-Python's FIR defaults (create_filter: firwin, Hamming, zero phase, automatic length
 * and transition bandwidths).
 *
 * @snippet ex_dsp_filter/main.cpp filter_design_usage
 * @snippet ex_dsp_filter/main.cpp filter_design_iir_usage
 * @snippet ex_dsp_filter/main.cpp fir_design_usage
 *
 * @since 3.0.0
 */
struct FilterDesign
{
    FilterFamily family = FilterFamily::FirWindow; /**< The family. */
    FilterPhase phase = FilterPhase::Zero;         /**< How it is applied; FIR: all but Forward; IIR: Zero (forward-backward) or Forward. */
    FirDesign fir_design = FirDesign::Firwin;      /**< Window family: firwin or firwin2. */
    FilterWindow window = FilterWindow::Hamming;   /**< Window family: the window. */
    double kaiser_beta = 5.0;                      /**< Window family: the shape of the Kaiser window (5.0: 54 dB). */
    int length = 0;                                /**< FIR: taps; 0 for automatic (MNE-Python's "auto"; for equiripple Kaiser's estimate, lengthened until the targets are met). */
    double l_trans_bandwidth = 0.0;                /**< Transition bandwidth in Hz at l_freq; 0 for automatic, min(max(0.25 l_freq, 2), l_freq). */
    double h_trans_bandwidth = 0.0;                /**< Transition bandwidth in Hz at h_freq; 0 for automatic, min(max(0.25 h_freq, 2), Nyquist - h_freq). */
    double passband_ripple = 0.1;                  /**< dB, peak to peak: equiripple target, rp of Chebyshev I and elliptic, gpass of the automatic IIR order. */
    double stopband_attenuation = 60.0;            /**< dB: equiripple target, rs of Chebyshev II and elliptic, gstop of the automatic IIR order. */
    int order = 4;                                 /**< IIR: the order N (2 N poles for a band-pass or band-stop); 0 for the least order meeting passband_ripple and stopband_attenuation (iirdesign). */

    friend bool operator==(const FilterDesign&, const FilterDesign&) = default;
};

//=============================================================================================================
/**
 * @brief The method of the notch filter.
 *
 * @since 3.0.0
 */
enum class NotchMethod
{
    Fir,     /**< "fir": the FIR band-stop of mne.filter.notch_filter (firwin, Hamming window) around every line frequency. */
    IirNotch /**< "iir": a second-order notch (scipy.signal.iirnotch) per line frequency, cascaded. */
};

/**
 * @param[in] method   The notch method.
 * @return "fir" or "iir".
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::string_view notch_method_name(NotchMethod method);

/**
 * @brief The design of the notch filter. The defaults are those of mne.filter.notch_filter.
 *
 * @snippet ex_dsp_filter/main.cpp notch_design_usage
 *
 * @since 3.0.0
 */
struct NotchDesign
{
    NotchMethod method = NotchMethod::Fir; /**< The method. */
    double notch_width = 0.0;              /**< FIR: width of each stop band in Hz; 0 for f / 200 (MNE-Python's default). */
    double trans_bandwidth = 1.0;          /**< FIR: the two transition bands together in Hz (half on each side). */
    int length = 0;                        /**< FIR: taps; 0 for automatic, 3.3 / (trans_bandwidth / 2) s. */
    double quality = 30.0;                 /**< IIR: the quality factor Q; the -3 dB band of one pass is f / Q wide. */
    FilterPhase phase = FilterPhase::Zero; /**< How it is applied, as FilterDesign::phase. */

    friend bool operator==(const NotchDesign&, const NotchDesign&) = default;
};

//=============================================================================================================
/**
 * @brief A designed filter: its coefficients, how it is applied and its band specification.
 *
 * @snippet ex_dsp_filter/main.cpp filter_design_usage
 * @snippet ex_dsp_filter/main.cpp apply_filter_usage
 *
 * @since 3.0.0
 */
struct DesignedFilter
{
    double sfreq = 0.0;                                 /**< Sampling frequency in Hz. */
    FilterBand band = FilterBand::LowPass;              /**< The band (BandStop for a notch). */
    FilterFamily family = FilterFamily::FirWindow;      /**< The family (FirWindow for an FIR notch, Butterworth is never used for a notch). */
    bool notch = false;                                 /**< Whether it is a notch filter. */
    FilterPhase phase = FilterPhase::Zero;              /**< How it is applied. */
    Eigen::RowVectorXd fir;                             /**< FIR: the impulse response as designed (applied twice for ZeroDouble). */
    std::vector<IIRBiquad> sos;                         /**< IIR: the second-order sections. */
    ZeroPoleGain zpk;                                   /**< IIR: zeros, poles and gain (empty for a notch). */
    int order = 0;                                      /**< IIR: the order N (resolved for the automatic order); 2 per notch frequency. */
    std::vector<double> wn{};                           /**< IIR: the critical frequencies in Hz. */
    int padlen = 0;                                     /**< IIR: the ringing estimate (estimate_ringing_samples), the padding of zero phase. */
    std::vector<std::pair<double, double>> passbands{}; /**< The pass bands in Hz, where ripple is measured. */
    std::vector<std::pair<double, double>> stopbands{}; /**< The stop bands in Hz, where attenuation is measured. */
    std::vector<double> pass_edges{};                   /**< Pass-band edges in Hz (the edges given). */
    std::vector<double> stop_edges{};                   /**< Stop-band edges in Hz (pass-band edges moved by the transitions). */
    double l_trans_bandwidth = 0.0;                     /**< The transition bandwidth at l_freq in Hz (0 without). */
    double h_trans_bandwidth = 0.0;                     /**< The transition bandwidth at h_freq in Hz (0 without). */
    FilterDesign design{};                              /**< The design it was made from (band filters). */
    NotchDesign notch_design{};                         /**< The design it was made from (notch filters). */
    std::vector<double> notch_freqs{};                  /**< The line frequencies of a notch in Hz. */
    std::vector<std::string> warnings{};                /**< What MNE-Python would warn about, e.g. too little attenuation, longer than the data. */

    /** @return Whether it is an FIR filter. @since 3.0.0 */
    [[nodiscard]] bool is_fir() const noexcept
    {
        return sos.empty();
    }
};

//=============================================================================================================
/**
 * Designs a band filter as mne.filter.create_filter (and, for the equiripple FIR and the automatic IIR order, as
 * scipy.signal.remez and construct_iir_filter with gpass and gstop) and checks it as MNE-Python does.
 *
 * @param[in] sfreq     Sampling frequency in Hz.
 * @param[in] l_freq    High-pass edge in Hz; 0 or less for none.
 * @param[in] h_freq    Low-pass edge in Hz; 0 or less for none. Above l_freq: band-pass; below: band-stop.
 * @param[in] design    The family and its parameters.
 * @param[in] samples   The length of the data to be filtered, for the warning that the filter is longer; 0 for
 *                      no check.
 *
 * @return The filter, or InvalidArgument for what cannot be realised (an edge at or beyond Nyquist, a negative stop
 *         frequency, an FIR length too short for its transitions, an equiripple design that does not converge, an
 *         unstable IIR, a phase the family does not have, no band at all).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<DesignedFilter> create_filter(double sfreq, double l_freq, double h_freq, const FilterDesign& design, std::ptrdiff_t samples = 0);

//=============================================================================================================
/**
 * Designs the notch filter at @p freqs: as mne.filter.notch_filter(method="fir") - a band-stop around each line
 * frequency f with a stop band of the notch width (f / 200 by default) and transitions of trans_bandwidth / 2 on
 * each side, firwin with a Hamming window - or as a cascade of scipy.signal.iirnotch(f, Q).
 *
 * @param[in] sfreq     Sampling frequency in Hz.
 * @param[in] freqs     The line frequencies in Hz.
 * @param[in] design    The method and its parameters.
 * @param[in] samples   The length of the data, as for create_filter().
 *
 * @return The filter, or InvalidArgument for no frequency, a frequency whose band reaches 0 Hz or Nyquist, or
 *         overlapping stop bands.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<DesignedFilter> create_notch_filter(double sfreq, const std::vector<double>& freqs, const NotchDesign& design, std::ptrdiff_t samples = 0);

//=============================================================================================================
/**
 * Filters every row of @p data with @p filter as MNE-Python applies it: FIR by overlap-save of the rows padded by
 * odd reflection about their end samples ("reflect_limited", min(taps, samples) - 1 on each side), with the delay
 * removed for the zero phases and h convolved with its reverse for "zero-double"; IIR forward and backward
 * (sosfiltfilt, padded by padlen samples of odd reflection) or forward (sosfilt from rest).
 *
 * @param[in] filter   The filter.
 * @param[in] data     The data, one row per channel.
 *
 * @return An independent channels-by-samples matrix in the input units. The input is unchanged.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Matrix<double> apply_filter(const DesignedFilter& filter, MatrixView<const double> data);

//=============================================================================================================
/**
 * @return The frequency response of the filter as applied at @p frequency: for FIR "zero" the real amplitude
 *         response (H with its delay removed), "zero-double" and IIR "zero" |H|^2, otherwise H.
 *
 * @param[in] filter      The filter.
 * @param[in] frequency   The frequency in Hz.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::complex<double> filter_response(const DesignedFilter& filter, double frequency);

//=============================================================================================================
/**
 * @return The group delay of the filter as applied at @p frequency in samples: 0 for the zero phases, (N - 1) / 2 for
 *         "linear", -d arg H / d omega otherwise (scipy.signal.group_delay).
 *
 * @param[in] filter      The filter.
 * @param[in] frequency   The frequency in Hz.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT double filter_group_delay(const DesignedFilter& filter, double frequency);

//=============================================================================================================
/**
 * @brief The response of a filter as applied, on frequencies from 0 to Nyquist; FilterResponseFigure draws it.
 *
 * @snippet ex_dsp_filter/main.cpp filter_response_figure_usage
 *
 * @since 3.0.0
 */
struct FilterResponse
{
    Vector<double> frequencies; /**< Frequencies in Hz, evenly spaced from 0 to Nyquist, both included. */
    Vector<double> magnitude;   /**< Linear gain at each frequency, squared for two passes. */
    Vector<double> delay;       /**< Group delay in samples at each frequency. */
};

/**
 * @return The response of @p filter as applied on @p points frequencies from 0 to Nyquist.
 *
 * @param[in] filter   The filter.
 * @param[in] points   Number of frequency bins, clamped to at least two (DC and Nyquist).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT FilterResponse filter_frequency_response(const DesignedFilter& filter, std::ptrdiff_t points);

//=============================================================================================================
/**
 * @brief The impulse response of a filter as applied, with the time of every sample; FilterResponseFigure draws it.
 *
 * @snippet ex_dsp_filter/main.cpp filter_response_figure_usage
 *
 * @since 3.0.0
 */
struct ImpulseResponse
{
    Vector<double> times;  /**< Time of each sample in s; negative before the impulse for the zero phases. */
    Vector<double> values; /**< Response to a unit impulse at time zero. */
};

/**
 * @return The impulse response of @p filter as applied: the FIR taps centred on 0 for "zero", h convolved with its
 *         reverse for "zero-double", from 0 for the causal phases; for IIR the response of the sections over
 *         @p samples samples (padlen, at least 64, when 0), its autocorrelation for forward-backward.
 *
 * @param[in] filter    The filter.
 * @param[in] samples   Single-pass IIR length N; nonpositive for its ringing estimate. Forward-backward
 *                      filtering returns 2N - 1 samples with time zero at index N - 1.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT ImpulseResponse filter_impulse_response(const DesignedFilter& filter, std::ptrdiff_t samples = 0);

//=============================================================================================================
/**
 * @brief The characteristics of a filter as applied, computed from its coefficients.
 *
 * Magnitudes are of the effective response (|H|^2 for the forward-backward and zero-double applications), measured
 * on 16385 frequencies from 0 to Nyquist; the -3 dB and -6 dB frequencies are refined to 1e-9 Hz on the exact
 * response.
 *
 * @snippet ex_dsp_filter/main.cpp filter_design_usage
 *
 * @since 3.0.0
 */
struct FilterCharacteristics
{
    std::vector<double> cutoff_3db{};        /**< Frequencies in Hz where the gain crosses -3 dB. */
    std::vector<double> cutoff_6db{};        /**< Frequencies in Hz where the gain crosses -6 dB. */
    double passband_ripple = 0.0;            /**< Largest minus smallest gain over the pass bands in dB. */
    double passband_deviation = 0.0;         /**< Largest |gain| over the pass bands in dB (deviation from 0 dB). */
    double stopband_attenuation = 0.0;       /**< Least attenuation over the stop bands in dB. */
    std::vector<double> notch_attenuation{}; /**< A notch: the attenuation at each line frequency in dB. */
    int taps = 0;                            /**< FIR: the taps of the impulse response as applied. */
    double length = 0.0;                     /**< FIR: taps / sfreq in s; IIR: padlen / sfreq. */
    int order = 0;                           /**< IIR: the design order N. */
    int poles = 0;                           /**< IIR: the poles of one pass. */
    int sections = 0;                        /**< IIR: second-order sections. */
    int effective_order = 0;                 /**< IIR: the poles as applied, twice the poles for forward-backward (MNE-Python's "effective" order). */
    bool zero_phase = false;                 /**< Whether it is applied without phase shift. */
    bool linear_phase = false;               /**< Whether every frequency is delayed equally. */
    bool causal = false;                     /**< Whether the output depends only on the present and past. */
    double delay_min = 0.0;                  /**< Least group delay over the pass bands in samples. */
    double delay_max = 0.0;                  /**< Largest group delay over the pass bands in samples. */
    double max_pole_radius = 0.0;            /**< IIR: the largest |pole|; below 1 is stable. */
    bool stable = true;                      /**< IIR: all poles inside the unit circle. */
    int ringing = 0;                         /**< IIR: estimate_ringing_samples (samples until 0.1 % of the peak). */
};

/**
 * @return The characteristics of @p filter computed from its coefficients.
 *
 * @param[in] filter   The filter.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT FilterCharacteristics filter_characteristics(const DesignedFilter& filter);

//=============================================================================================================
/**
 * @return A precise one-line description of the design, e.g. "FIR window method (firwin), Hamming window, 1983 taps
 *         (3.301 s), zero phase" or "IIR Butterworth, order 4 (8 poles), forward-backward".
 *
 * @param[in] filter   The filter.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT std::string describe_filter(const DesignedFilter& filter);

} // namespace mne

#endif // DSP_FILTER_DESIGN_H
