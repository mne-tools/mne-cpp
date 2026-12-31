//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_filter.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The filter of raw data in memory, raw.filter() followed by raw.notch_filter(), of a design of
 *           filter_design.h (MNE Browse, MNE Analyze).
 *
 * | Function | MNE-Python |
 * |---|---|
 * | filter_raw() | raw.filter(l_freq, h_freq, filter_length, l_trans_bandwidth, h_trans_bandwidth, method, iir_params, phase, fir_window, fir_design) then raw.notch_filter(freqs, notch_widths, trans_bandwidth, method, phase) |
 * | design_raw_filter() | mne.filter.create_filter() of raw.filter() and the filter of raw.notch_filter() |
 *
 * An opt-in header: <mne/dsp/dsp.h> does not include it.
 */

#ifndef DSP_RAW_FILTER_H
#define DSP_RAW_FILTER_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dsp_global.h"
#include "filter/filter_design.h"

#include <mne/base/error.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

class JSONObject;
class JSONValue;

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
[[nodiscard]] DSPSHARED_EXPORT Expected<RawFilterDesign> design_raw_filter(double sfreq, const RawFilter& filter, std::ptrdiff_t samples = 0);

//=============================================================================================================
/**
 * @return The rows of @p data filtered as raw.filter(highpass, lowpass, ...) followed by raw.notch_filter(notch, ...)
 *         do with the designs of @p filter (apply_filter()); the filter is applied whether it is active or not; an
 *         empty filter, or one that cannot be realised (raw_filter_problem()), returns an unchanged copy.
 *
 * @param[in] data      Data, one row per channel.
 * @param[in] sfreq     Sampling frequency in Hz.
 * @param[in] filter    The filter.
 *
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Matrix<double> filter_raw(MatrixView<const double> data, double sfreq, const RawFilter& filter);

//=============================================================================================================
/**
 * Design the raw filters once and apply them to selected channels, leaving other rows untouched.
 * This offline operation allocates temporary storage for the selected rows.
 *
 * @param[in,out] data    Channels by samples, in the original signal units.
 * @param[in] sfreq       Sampling frequency in Hz.
 * @param[in] filter      Band and notch settings, as for filter_raw().
 * @param[in] picks       Unique zero-based channel indices. An empty selection changes nothing.
 *
 * @return The applied design including warnings. Invalid rows or settings return an error before any write.
 * @since 3.0.0
 */
[[nodiscard]] DSPSHARED_EXPORT Expected<RawFilterDesign> filter_raw_in_place(MatrixView<double> data, double sfreq, const RawFilter& filter, std::span<const int> picks);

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

} // namespace mne

#endif // DSP_RAW_FILTER_H
