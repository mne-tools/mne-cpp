//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     filter_design.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    create_filter, create_notch_filter, apply_filter and the characteristics of a designed filter.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "filter_design.h"
#include "fir_convolution_p.h"
#include <mne/math/math_global.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <bit>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <numbers>
#include <numeric>
#include <ranges>
#include <span>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::RowVectorXd;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

using Complex = std::complex<double>;
constexpr double kPi = std::numbers::pi;
constexpr std::ptrdiff_t kGrid = 16385;

/** MNE-Python's automatic transition bandwidth below an edge, min(max(0.25 f, 2), f). */
double auto_lower_transition(double f)
{
    return std::min(std::max(0.25 * f, 2.0), f);
}

/** MNE-Python's automatic transition bandwidth above an edge, min(max(0.25 f, 2), Nyquist - f). */
double auto_upper_transition(double f, double nyquist)
{
    return std::min(std::max(0.25 * f, 2.0), nyquist - f);
}

/** H(e^{i w}) of an FIR filter at w = 2 pi f / sfreq. */
Complex fir_dtft(VectorView<const double> h, double frequency, double sfreq)
{
    const double w = 2.0 * kPi * frequency / sfreq;
    Complex sum(0.0, 0.0);
    for (std::size_t n = 0; n < h.size(); ++n) {
        const double phase = -w * static_cast<double>(n);
        sum += h[n] * Complex(std::cos(phase), std::sin(phase));
    }
    return sum;
}

/** The group delay of an FIR filter at a frequency, Re(sum n h[n] z^-n / sum h[n] z^-n). */
double fir_group_delay(VectorView<const double> h, double frequency, double sfreq)
{
    const double w = 2.0 * kPi * frequency / sfreq;
    Complex num(0.0, 0.0);
    Complex den(0.0, 0.0);
    for (std::size_t n = 0; n < h.size(); ++n) {
        const double phase = -w * static_cast<double>(n);
        const Complex z(std::cos(phase), std::sin(phase));
        num += static_cast<double>(n) * h[n] * z;
        den += h[n] * z;
    }
    return std::abs(den) > 0.0 ? (num / den).real() : 0.0;
}

/** Convolution with reversed taps: the autocorrelation is symmetric about lag zero. */
Vector<double> zero_double_kernel(std::span<const double> taps)
{
    if (taps.empty()) {
        return {};
    }
    const std::size_t center = taps.size() - 1;
    Vector<double> kernel(2 * center + 1);
    for (std::size_t lag = 0; lag <= center; ++lag) {
        const auto tail = taps.subspan(lag);
        const double value = std::inner_product(tail.begin(), tail.end(), taps.begin(), 0.0);
        kernel[center - lag] = value;
        kernel[center + lag] = value;
    }
    return kernel;
}

bool is_zero_phase(FilterPhase phase)
{
    return phase == FilterPhase::Zero || phase == FilterPhase::ZeroDouble;
}

std::string phase_text(const DesignedFilter& f)
{
    if (!f.is_fir()) {
        return is_zero_phase(f.phase) ? "forward-backward (zero phase, non-causal)" : "forward only (causal)";
    }
    switch (f.phase) {
        case FilterPhase::Zero:
            return "zero phase (non-causal, delay removed)";
        case FilterPhase::ZeroDouble:
            return "zero phase, forward and backward (non-causal, magnitude squared)";
        case FilterPhase::Linear:
            return std::format("linear phase (causal, delay {:g} samples = {:.4g} ms)", (static_cast<double>(f.fir.size()) - 1.0) / 2.0,
                               (static_cast<double>(f.fir.size()) - 1.0) / 2.0 / f.sfreq * 1000.0);
        case FilterPhase::Minimum:
            return "minimum phase (causal)";
        case FilterPhase::MinimumHalf:
            return "minimum phase from 2N-1 taps, half the attenuation in dB (causal)";
        case FilterPhase::Forward:
            break;
    }
    return "forward only (causal)";
}

std::string_view family_label(FilterFamily family)
{
    switch (family) {
        case FilterFamily::FirWindow:
            return "FIR, window method";
        case FilterFamily::FirEquiripple:
            return "FIR, equiripple (Parks-McClellan)";
        case FilterFamily::Butterworth:
            return "IIR Butterworth";
        case FilterFamily::ChebyshevI:
            return "IIR Chebyshev I";
        case FilterFamily::ChebyshevII:
            return "IIR Chebyshev II";
        case FilterFamily::Elliptic:
            return "IIR elliptic";
        case FilterFamily::Bessel:
            break;
    }
    return "IIR Bessel";
}

IirFamily iir_family_of(FilterFamily family)
{
    switch (family) {
        case FilterFamily::ChebyshevI:
            return IirFamily::ChebyshevI;
        case FilterFamily::ChebyshevII:
            return IirFamily::ChebyshevII;
        case FilterFamily::Elliptic:
            return IirFamily::Elliptic;
        case FilterFamily::Bessel:
            return IirFamily::Bessel;
        default:
            return IirFamily::Butterworth;
    }
}

/** The FIR length of MNE-Python's _triage_filter_params and _construct_fir_filter for a design. */
Index fir_length(double sfreq, double minTransition, int requested, FirDesign firDesign, FilterWindow window, double beta, FilterPhase phase,
                 double gainAtNyquist)
{
    Index n = requested;
    if (requested <= 0) {
        const double mult = firDesign == FirDesign::Firwin2 ? 2.0 : 1.0;
        const double seconds = window_length_factor(window, beta) * mult / minTransition;
        const double count = std::ceil(seconds * sfreq);
        if (!std::isfinite(count) || count > std::numeric_limits<int>::max()) {
            return 0;
        }
        n = std::max(static_cast<Index>(count), Index{1});
        if (firDesign == FirDesign::Firwin) {
            n += (n - 1) % 2;
        }
    }
    if (firDesign == FirDesign::Firwin || phase == FilterPhase::Zero) {
        n += (n - 1) % 2;
    }
    if (n % 2 == 0 && phase == FilterPhase::ZeroDouble && gainAtNyquist == 1.0) {
        ++n;
    }
    return n;
}

/** The FIR filter of gain points in Hz, as mne.filter._construct_fir_filter, with MNE-Python's attenuation warning. */
Expected<Vector<double>> construct_fir(DesignedFilter& f, const std::vector<double>& freq, const std::vector<double>& gain, Index n, FirDesign firDesign,
                                       FilterWindow window, double beta)
{
    if (n <= 0) {
        return fail(ErrorCode::InvalidArgument, "the FIR length is out of range, increase the transition bandwidth");
    }
    const double nyquist = f.sfreq / 2.0;
    std::vector<double> normalised;
    normalised.reserve(freq.size());
    for (const double v : freq) {
        normalised.push_back(v / nyquist);
    }
    const Index taps = f.phase == FilterPhase::MinimumHalf ? 2 * n - 1 : n;
    Expected<Vector<double>> h = firDesign == FirDesign::Firwin ? firwin_steps(taps, normalised, gain, window, beta) : firwin2(taps, normalised, gain, window, beta);
    if (!h) {
        return h;
    }
    if (f.phase == FilterPhase::MinimumHalf) {
        h = minimum_phase(*h, true);
    } else if (f.phase == FilterPhase::Minimum) {
        h = minimum_phase(*h, false);
    }
    // _filter_attenuation: the largest gain at the stop frequencies of the gain points
    double largest = 0.0;
    double where = 0.0;
    for (std::size_t i = 0; i < freq.size(); ++i) {
        if (gain[i] != 1.0) {
            const double g = std::abs(fir_dtft(*h, freq[i], f.sfreq));
            if (g > largest) {
                largest = g;
                where = freq[i];
            }
        }
    }
    double attenuation = -20.0 * std::log10(std::max(largest, 1e-20));
    if (f.phase == FilterPhase::ZeroDouble) {
        attenuation += 6.0;
    }
    const double minimum = f.phase == FilterPhase::MinimumHalf ? 12.0 : 20.0;
    if (attenuation < minimum) {
        f.warnings.push_back(std::format("Attenuation at stop frequency {:.2f} Hz is only {:.2f} dB. Increase the filter length for higher attenuation.", where,
                                         attenuation));
    }
    return h;
}

/** Whether a frequency lies in one of the bands (ends included, to a relative tolerance). */
bool within(const std::vector<std::pair<double, double>>& bands, double f, double tolerance)
{
    return std::ranges::any_of(bands, [&](const auto& b) { return f >= b.first - tolerance && f <= b.second + tolerance; });
}

double to_db(double magnitude)
{
    return 20.0 * std::log10(std::max(magnitude, 1e-20));
}

/** The frequencies where the gain in dB crosses @p level, refined by bisection on the exact response. */
std::vector<double> crossings(const DesignedFilter& f, const FilterResponse& r, double level)
{
    std::vector<double> out;
    const auto excess = [&](double hz) {
        return to_db(std::abs(filter_response(f, hz))) - level;
    };
    for (std::size_t i = 0; i + 1 < r.frequencies.size(); ++i) {
        const double a = to_db(r.magnitude[i]) - level;
        const double b = to_db(r.magnitude[i + 1]) - level;
        if (a == 0.0) {
            out.push_back(r.frequencies[i]);
            continue;
        }
        if (a * b >= 0.0) {
            continue;
        }
        double lo = r.frequencies[i];
        double hi = r.frequencies[i + 1];
        double fLo = excess(lo);
        for (int it = 0; it < 80 && hi - lo > 1e-12; ++it) {
            const double mid = 0.5 * (lo + hi);
            const double fMid = excess(mid);
            if ((fMid < 0.0) == (fLo < 0.0)) {
                lo = mid;
                fLo = fMid;
            } else {
                hi = mid;
            }
        }
        out.push_back(0.5 * (lo + hi));
    }
    if (r.frequencies.size() > 0 && to_db(r.magnitude.view().back()) == level) {
        out.push_back(r.frequencies.view().back());
    }
    return out;
}

/** The complement of the stop regions [a, b] within [0, Nyquist]. */
std::vector<std::pair<double, double>> complement(std::vector<std::pair<double, double>> regions, double nyquist)
{
    std::ranges::sort(regions);
    std::vector<std::pair<double, double>> out;
    double start = 0.0;
    for (const auto& [a, b] : regions) {
        if (a > start) {
            out.emplace_back(start, a);
        }
        start = std::max(start, b);
    }
    if (start < nyquist) {
        out.emplace_back(start, nyquist);
    }
    return out;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::filter_family_name(FilterFamily family)
{
    switch (family) {
        case FilterFamily::FirWindow:
            return "fir_window";
        case FilterFamily::FirEquiripple:
            return "fir_equiripple";
        case FilterFamily::Butterworth:
            return "butter";
        case FilterFamily::ChebyshevI:
            return "cheby1";
        case FilterFamily::ChebyshevII:
            return "cheby2";
        case FilterFamily::Elliptic:
            return "ellip";
        case FilterFamily::Bessel:
            break;
    }
    return "bessel";
}

//=============================================================================================================

std::optional<FilterFamily> mne::filter_family_of(std::string_view name)
{
    for (const FilterFamily family : {FilterFamily::FirWindow, FilterFamily::FirEquiripple, FilterFamily::Butterworth, FilterFamily::ChebyshevI,
                                      FilterFamily::ChebyshevII, FilterFamily::Elliptic, FilterFamily::Bessel}) {
        if (filter_family_name(family) == name) {
            return family;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

bool mne::is_iir(FilterFamily family)
{
    return family != FilterFamily::FirWindow && family != FilterFamily::FirEquiripple;
}

//=============================================================================================================

std::string_view mne::filter_phase_name(FilterPhase phase)
{
    switch (phase) {
        case FilterPhase::Zero:
            return "zero";
        case FilterPhase::ZeroDouble:
            return "zero-double";
        case FilterPhase::Linear:
            return "linear";
        case FilterPhase::Minimum:
            return "minimum";
        case FilterPhase::MinimumHalf:
            return "minimum-half";
        case FilterPhase::Forward:
            break;
    }
    return "forward";
}

//=============================================================================================================

std::optional<FilterPhase> mne::filter_phase_of(std::string_view name)
{
    for (const FilterPhase phase :
         {FilterPhase::Zero, FilterPhase::ZeroDouble, FilterPhase::Linear, FilterPhase::Minimum, FilterPhase::MinimumHalf, FilterPhase::Forward}) {
        if (filter_phase_name(phase) == name) {
            return phase;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

std::optional<FilterWindow> mne::filter_window_of(std::string_view name)
{
    for (const FilterWindow window : {FilterWindow::Hamming, FilterWindow::Hann, FilterWindow::Blackman, FilterWindow::Kaiser}) {
        if (filter_window_name(window) == name) {
            return window;
        }
    }
    return std::nullopt;
}

//=============================================================================================================

std::string_view mne::notch_method_name(NotchMethod method)
{
    return method == NotchMethod::Fir ? "fir" : "iir";
}

//=============================================================================================================

Expected<DesignedFilter> mne::create_filter(double sfreq, double l_freq, double h_freq, const FilterDesign& design, std::ptrdiff_t samples)
{
    // Adapted from mne.filter.create_filter, _triage_filter_params and _construct_fir_filter (MNE-Python,
    // BSD-3-Clause)
    if (!std::isfinite(sfreq) || sfreq <= 0.0) {
        return fail(ErrorCode::InvalidArgument, "the sampling frequency must be finite and positive");
    }
    const double nyquist = sfreq / 2.0;
    if (!std::isfinite(l_freq) || !std::isfinite(h_freq) || !std::isfinite(design.l_trans_bandwidth) || !std::isfinite(design.h_trans_bandwidth) || !std::isfinite(design.passband_ripple) || !std::isfinite(design.stopband_attenuation) || !std::isfinite(design.kaiser_beta)) {
        return fail(ErrorCode::InvalidArgument, "filter edges, transition bandwidths, ripple, attenuation and Kaiser beta must be finite");
    }
    const bool high = l_freq > 0.0;
    const bool low = h_freq > 0.0;
    if (!high && !low) {
        return fail(ErrorCode::InvalidArgument, "no band: give a high-pass edge, a low-pass edge or both");
    }
    for (const double edge : {l_freq, h_freq}) {
        if (edge >= nyquist) {
            return fail(ErrorCode::InvalidArgument, "the edge {:g} Hz must be below Nyquist ({:g} Hz)", edge, nyquist);
        }
    }
    if (high && low && l_freq == h_freq) {
        return fail(ErrorCode::InvalidArgument, "the high-pass and low-pass edges are equal ({:g} Hz)", l_freq);
    }
    DesignedFilter f;
    f.sfreq = sfreq;
    f.design = design;
    f.family = design.family;
    f.phase = design.phase;
    f.band = high && low ? (l_freq < h_freq ? FilterBand::BandPass : FilterBand::BandStop) : (high ? FilterBand::HighPass : FilterBand::LowPass);
    const bool iir = is_iir(design.family);
    if (iir && !(design.phase == FilterPhase::Zero || design.phase == FilterPhase::ZeroDouble || design.phase == FilterPhase::Forward)) {
        return fail(ErrorCode::InvalidArgument, "an IIR filter is applied with phase \"zero\" (forward-backward) or \"forward\", not \"{}\"",
                    filter_phase_name(design.phase));
    }
    if (!iir && design.phase == FilterPhase::Forward) {
        return fail(ErrorCode::InvalidArgument, "phase \"forward\" is for IIR filters; a causal FIR filter has phase \"linear\" or \"minimum\"");
    }
    if (design.l_trans_bandwidth < 0.0 || design.h_trans_bandwidth < 0.0) {
        return fail(ErrorCode::InvalidArgument, "the transition bandwidths must be positive (0 for automatic)");
    }

    // The band: the pass-band edges, the transitions and the stop-band edges
    const bool stopEdges = design.family == FilterFamily::ChebyshevII && design.order > 0;
    double lower = 0.0;
    double upper = 0.0;
    double tLower = 0.0;
    double tUpper = 0.0;
    switch (f.band) {
        case FilterBand::LowPass:
            upper = h_freq;
            tUpper = design.h_trans_bandwidth > 0.0 ? design.h_trans_bandwidth : auto_upper_transition(h_freq, nyquist);
            if (upper + tUpper > nyquist) {
                return fail(ErrorCode::InvalidArgument, "the stop band would begin at {:g} Hz, above Nyquist ({:g} Hz); reduce the transition bandwidth",
                            upper + tUpper, nyquist);
            }
            f.h_trans_bandwidth = tUpper;
            f.passbands = {{0.0, upper}};
            f.stopbands = {{upper + tUpper, nyquist}};
            f.pass_edges = {upper};
            f.stop_edges = {upper + tUpper};
            break;
        case FilterBand::HighPass:
            lower = l_freq;
            tLower = design.l_trans_bandwidth > 0.0 ? design.l_trans_bandwidth : auto_lower_transition(l_freq);
            if (lower - tLower < 0.0) {
                return fail(ErrorCode::InvalidArgument, "the stop band would end at {:.2f} Hz, below 0 Hz; reduce the transition bandwidth", lower - tLower);
            }
            f.l_trans_bandwidth = tLower;
            f.passbands = {{lower, nyquist}};
            f.stopbands = {{0.0, lower - tLower}};
            f.pass_edges = {lower};
            f.stop_edges = {lower - tLower};
            break;
        case FilterBand::BandPass:
            lower = l_freq;
            upper = h_freq;
            tLower = design.l_trans_bandwidth > 0.0 ? design.l_trans_bandwidth : auto_lower_transition(l_freq);
            tUpper = design.h_trans_bandwidth > 0.0 ? design.h_trans_bandwidth : auto_upper_transition(h_freq, nyquist);
            if (lower - tLower < 0.0) {
                return fail(ErrorCode::InvalidArgument, "the lower stop band would end at {:.2f} Hz, below 0 Hz; reduce the transition bandwidth",
                            lower - tLower);
            }
            if (upper + tUpper > nyquist) {
                return fail(ErrorCode::InvalidArgument, "the upper stop band would begin at {:g} Hz, above Nyquist ({:g} Hz)", upper + tUpper, nyquist);
            }
            f.l_trans_bandwidth = tLower;
            f.h_trans_bandwidth = tUpper;
            f.passbands = {{lower, upper}};
            f.stopbands = {{0.0, lower - tLower}, {upper + tUpper, nyquist}};
            f.pass_edges = {lower, upper};
            f.stop_edges = {lower - tLower, upper + tUpper};
            break;
        case FilterBand::BandStop:
            // Passes below h_freq and above l_freq; the transition at h_freq belongs to h_freq, as in MNE-Python
            lower = h_freq;
            upper = l_freq;
            tLower = design.h_trans_bandwidth > 0.0 ? design.h_trans_bandwidth : auto_lower_transition(h_freq);
            tUpper = design.l_trans_bandwidth > 0.0 ? design.l_trans_bandwidth : auto_upper_transition(l_freq, nyquist);
            if (!stopEdges && lower + tLower > upper - tUpper) {
                if (!iir || design.order <= 0) {
                    return fail(ErrorCode::InvalidArgument,
                                "the stop band vanishes: the transitions ({:g} Hz and {:g} Hz) are wider than the band {:g}-{:g} Hz; give narrower transitions",
                                tLower, tUpper, lower, upper);
                }
                // An IIR filter of given order uses the transitions only to measure: its stop band shrinks to the middle
                tLower = tUpper = (upper - lower) / 2.0;
            }
            f.h_trans_bandwidth = tLower;
            f.l_trans_bandwidth = tUpper;
            f.passbands = {{0.0, lower}, {upper, nyquist}};
            f.stopbands = {{lower + tLower, upper - tUpper}};
            f.pass_edges = {lower, upper};
            f.stop_edges = {lower + tLower, upper - tUpper};
            break;
    }
    const double minTransition = std::min(tLower > 0.0 ? tLower : std::numeric_limits<double>::infinity(), tUpper > 0.0 ? tUpper : std::numeric_limits<double>::infinity());
    const std::vector<double> edges = f.pass_edges;
    if (stopEdges) {
        // scipy's Wn of a Chebyshev II filter is where the stop band begins: its pass band is measured from a
        // transition bandwidth further in
        switch (f.band) {
            case FilterBand::LowPass:
                f.stopbands = {{upper, nyquist}};
                f.passbands = {{0.0, std::max(upper - tUpper, 0.0)}};
                break;
            case FilterBand::HighPass:
                f.stopbands = {{0.0, lower}};
                f.passbands = {{std::min(lower + tLower, nyquist), nyquist}};
                break;
            case FilterBand::BandPass: {
                double a = lower + tLower;
                double b = upper - tUpper;
                if (a > b) {
                    a = b = (lower + upper) / 2.0;
                }
                f.stopbands = {{0.0, lower}, {upper, nyquist}};
                f.passbands = {{a, b}};
                break;
            }
            case FilterBand::BandStop:
                f.stopbands = {{lower, upper}};
                f.passbands = {{0.0, std::max(lower - tLower, 0.0)}, {std::min(upper + tUpper, nyquist), nyquist}};
                break;
        }
        f.stop_edges = edges;
        f.pass_edges.clear();
        for (const auto& [a, b] : f.passbands) {
            for (const double e : {a, b}) {
                if (e > 0.0 && e < nyquist) {
                    f.pass_edges.push_back(e);
                }
            }
        }
    }

    if (design.family == FilterFamily::FirWindow) {
        if (design.window == FilterWindow::Kaiser && design.kaiser_beta < 0.0) {
            return fail(ErrorCode::InvalidArgument, "the Kaiser beta must not be negative");
        }
        // The gain points of create_filter
        std::vector<double> freq;
        std::vector<double> gain;
        switch (f.band) {
            case FilterBand::LowPass:
                freq = {0.0, upper, upper + tUpper};
                gain = {1.0, 1.0, 0.0};
                if (upper + tUpper != nyquist) {
                    freq.push_back(nyquist);
                    gain.push_back(0.0);
                }
                break;
            case FilterBand::HighPass:
                freq = {lower - tLower, lower, nyquist};
                gain = {0.0, 1.0, 1.0};
                if (lower - tLower != 0.0) {
                    freq.insert(freq.begin(), 0.0);
                    gain.insert(gain.begin(), 0.0);
                }
                break;
            case FilterBand::BandPass:
                freq = {lower - tLower, lower, upper, upper + tUpper};
                gain = {0.0, 1.0, 1.0, 0.0};
                if (upper + tUpper != nyquist) {
                    freq.push_back(nyquist);
                    gain.push_back(0.0);
                }
                if (lower - tLower != 0.0) {
                    freq.insert(freq.begin(), 0.0);
                    gain.insert(gain.begin(), 0.0);
                }
                break;
            case FilterBand::BandStop:
                freq = {lower, lower + tLower, upper - tUpper, upper};
                gain = {1.0, 0.0, 0.0, 1.0};
                if (freq.front() != 0.0) {
                    freq.insert(freq.begin(), 0.0);
                    gain.insert(gain.begin(), 1.0);
                }
                if (freq.back() != nyquist) {
                    freq.push_back(nyquist);
                    gain.push_back(1.0);
                }
                break;
        }
        const Index n = fir_length(sfreq, minTransition, design.length, design.fir_design, design.window, design.kaiser_beta, design.phase, gain.back());
        Expected<Vector<double>> h = construct_fir(f, freq, gain, n, design.fir_design, design.window, design.kaiser_beta);
        if (!h) {
            return std::unexpected(h.error());
        }
        f.fir = std::move(*h);
    } else if (design.family == FilterFamily::FirEquiripple) {
        if (!(design.passband_ripple > 0.0) || !(design.stopband_attenuation > 0.0)) {
            return fail(ErrorCode::InvalidArgument, "the equiripple targets need a pass-band ripple and a stop-band attenuation above 0 dB");
        }
        const double ratio = std::pow(10.0, design.passband_ripple / 20.0);
        const double deltaPass = (ratio - 1.0) / (ratio + 1.0);
        const double deltaStop = std::pow(10.0, -design.stopband_attenuation / 20.0);
        Index n = design.length;
        if (n <= 0) {
            // Kaiser's estimate (Oppenheim and Schafer, eq. 7.117) for the narrowest transition
            const double dw = 2.0 * kPi * minTransition / sfreq;
            const double estimate = std::ceil((-10.0 * std::log10(deltaPass * deltaStop) - 13.0) / (2.324 * dw));
            if (!std::isfinite(estimate) || estimate >= std::numeric_limits<int>::max()) {
                return fail(ErrorCode::InvalidArgument, "the equiripple FIR length is out of range, increase the transition bandwidth or relax the ripple specification");
            }
            n = static_cast<Index>(std::max(estimate, 2.0)) + 1;
        }
        n = std::max<Index>(n, 3);
        n += (n - 1) % 2;
        const double w = deltaPass / deltaStop;
        std::vector<double> bands;
        std::vector<double> desired;
        std::vector<double> weight;
        switch (f.band) {
            case FilterBand::LowPass:
                bands = {0.0, upper, upper + tUpper, nyquist};
                desired = {1.0, 0.0};
                weight = {1.0, w};
                break;
            case FilterBand::HighPass:
                bands = {0.0, lower - tLower, lower, nyquist};
                desired = {0.0, 1.0};
                weight = {w, 1.0};
                break;
            case FilterBand::BandPass:
                bands = {0.0, lower - tLower, lower, upper, upper + tUpper, nyquist};
                desired = {0.0, 1.0, 0.0};
                weight = {w, 1.0, w};
                break;
            case FilterBand::BandStop:
                bands = {0.0, lower, lower + tLower, upper - tUpper, upper, nyquist};
                desired = {1.0, 0.0, 1.0};
                weight = {1.0, w, 1.0};
                break;
        }
        const auto designAt = [&](Index taps) {
            return remez(static_cast<int>(design.phase == FilterPhase::MinimumHalf ? 2 * taps - 1 : taps), bands, desired, weight, sfreq);
        };
        Expected<Vector<double>> h = designAt(n);
        if (!h) {
            return std::unexpected(h.error());
        }
        if (design.length <= 0) {
            // Kaiser's estimate is approximate: two taps more until the linear-phase design meets both targets on the
            // frequencies of filter_characteristics(), at most twice the estimate
            const Index limit = 2 * n;
            while (n < limit) {
                DesignedFilter probe = f;
                probe.phase = FilterPhase::Zero;
                probe.fir = std::move(*h);
                const FilterCharacteristics c = filter_characteristics(probe);
                *h = std::move(probe.fir);
                if (c.stopband_attenuation >= design.stopband_attenuation - 1e-9 && c.passband_ripple <= design.passband_ripple + 1e-9) {
                    break;
                }
                Expected<Vector<double>> longer = designAt(n + 2);
                if (!longer) {
                    break;
                }
                n += 2;
                h = std::move(longer);
            }
        }
        f.fir = design.phase == FilterPhase::MinimumHalf ? minimum_phase(*h, true) : (design.phase == FilterPhase::Minimum ? minimum_phase(*h, false) : std::move(*h));
    } else {
        const IirFamily family = iir_family_of(design.family);
        std::vector<double> wp;
        wp.reserve(edges.size());
        for (const double e : edges) {
            wp.push_back(e / nyquist);
        }
        int order = design.order;
        std::vector<double> wn = wp;
        if (order <= 0) {
            std::vector<double> ws;
            for (const double e : f.stop_edges) {
                if (!(e > 0.0 && e < nyquist)) {
                    return fail(ErrorCode::InvalidArgument,
                                "the least IIR order needs a stop band within (0, Nyquist), but a stop-band edge is at {:g} Hz: give a narrower transition "
                                "bandwidth",
                                e);
                }
                ws.push_back(e / nyquist);
            }
            Expected<IirOrder> selected = iir_order(family, wp, ws, design.passband_ripple, design.stopband_attenuation);
            if (!selected) {
                return std::unexpected(selected.error());
            }
            order = selected->order;
            wn = selected->wn;
        }
        Expected<ZeroPoleGain> zpk = iirfilter_zpk(order, wn, f.band, family, design.passband_ripple, design.stopband_attenuation);
        if (!zpk) {
            return std::unexpected(zpk.error());
        }
        double radius = 0.0;
        for (const Complex& p : zpk->poles) {
            radius = std::max(radius, std::abs(p));
        }
        if (radius >= 1.0) {
            return fail(ErrorCode::InvalidArgument, "filter poles outside the unit circle (largest radius {:.6f}): the filter would be unstable", radius);
        }
        f.zpk = *zpk;
        f.sos = zpk_to_sos(*zpk);
        f.order = order;
        for (const double w : wn) {
            f.wn.push_back(w * nyquist);
        }
        f.padlen = estimate_ringing_samples(f.sos);
        if (f.padlen >= 100000) {
            f.warnings.push_back("Could not properly estimate ringing for the filter: it rings for more than 100000 samples.");
        }
        if (samples > 0 && f.padlen > samples) {
            f.warnings.push_back(std::format("The filter rings for {} samples ({:.3f} s), longer than the data ({} samples); the edges will be distorted.",
                                             f.padlen, f.padlen / sfreq, samples));
        }
    }
    if (f.is_fir()) {
        if (samples > 0 && std::ssize(f.fir) > samples) {
            f.warnings.push_back(std::format("filter_length ({}) is longer than the signal ({}), distortion is likely. Reduce filter length or filter a longer signal.",
                                             f.fir.size(), samples));
        }
        if (design.family == FilterFamily::FirEquiripple) {
            const FilterCharacteristics c = filter_characteristics(f);
            const double halfFactor = design.phase == FilterPhase::MinimumHalf ? 0.5 : (design.phase == FilterPhase::ZeroDouble ? 2.0 : 1.0);
            if (c.stopband_attenuation < design.stopband_attenuation * halfFactor - 0.01) {
                f.warnings.push_back(std::format("The equiripple design reaches {:.2f} dB stop-band attenuation, {:g} dB requested: increase the length or widen "
                                                 "the transition bands.",
                                                 c.stopband_attenuation, design.stopband_attenuation * halfFactor));
            }
        }
    }
    return f;
}

//=============================================================================================================

Expected<DesignedFilter> mne::create_notch_filter(double sfreq, const std::vector<double>& freqs, const NotchDesign& design, std::ptrdiff_t samples)
{
    // Adapted from mne.filter.notch_filter (MNE-Python, BSD-3-Clause) and scipy.signal.iirnotch
    if (!std::isfinite(sfreq) || sfreq <= 0.0) {
        return fail(ErrorCode::InvalidArgument, "the sampling frequency must be finite and positive");
    }
    if (freqs.empty()) {
        return fail(ErrorCode::InvalidArgument, "no line frequency to remove");
    }
    const double nyquist = sfreq / 2.0;
    DesignedFilter f;
    f.sfreq = sfreq;
    f.band = FilterBand::BandStop;
    if (!std::isfinite(design.trans_bandwidth) || !std::isfinite(design.notch_width) || !std::isfinite(design.quality) || !std::ranges::all_of(freqs, [](double hz) { return std::isfinite(hz); })) {
        return fail(ErrorCode::InvalidArgument, "notch frequencies, widths and quality factor must be finite");
    }
    f.notch = true;
    f.notch_design = design;
    f.notch_freqs = freqs;
    f.phase = design.phase;
    if (design.method == NotchMethod::Fir) {
        f.family = FilterFamily::FirWindow;
        if (design.phase == FilterPhase::Forward) {
            return fail(ErrorCode::InvalidArgument, "phase \"forward\" is for IIR filters; a causal FIR notch has phase \"linear\" or \"minimum\"");
        }
        if (!(design.trans_bandwidth > 0.0) || design.notch_width < 0.0) {
            return fail(ErrorCode::InvalidArgument, "the notch needs a positive transition bandwidth and a notch width of at least 0 Hz");
        }
        const double tb2 = design.trans_bandwidth / 2.0;
        std::vector<std::pair<double, double>> points;
        std::vector<std::pair<double, double>> passGaps;
        for (const double freq : freqs) {
            const double width = design.notch_width > 0.0 ? design.notch_width : freq / 200.0;
            const double passLow = freq - width / 2.0 - tb2;
            const double passHigh = freq + width / 2.0 + tb2;
            if (passLow <= 0.0) {
                return fail(ErrorCode::InvalidArgument, "the notch at {:g} Hz reaches 0 Hz", freq);
            }
            if (passHigh >= nyquist) {
                return fail(ErrorCode::InvalidArgument, "the notch at {:g} Hz reaches Nyquist ({:g} Hz)", freq, nyquist);
            }
            points.insert(points.end(), {{passLow, 1.0}, {passLow + tb2, 0.0}, {passHigh - tb2, 0.0}, {passHigh, 1.0}});
            f.stopbands.emplace_back(passLow + tb2, passHigh - tb2);
            passGaps.emplace_back(passLow, passHigh);
            f.pass_edges.insert(f.pass_edges.end(), {passLow, passHigh});
            f.stop_edges.insert(f.stop_edges.end(), {passLow + tb2, passHigh - tb2});
        }
        std::ranges::stable_sort(points, {}, &std::pair<double, double>::first);
        std::vector<double> freq;
        std::vector<double> gain;
        if (points.front().first != 0.0) {
            freq.push_back(0.0);
            gain.push_back(1.0);
        }
        for (const auto& [hz, g] : points) {
            freq.push_back(hz);
            gain.push_back(g);
        }
        if (freq.back() != nyquist) {
            freq.push_back(nyquist);
            gain.push_back(1.0);
        }
        for (std::size_t i = 0; i + 2 < gain.size(); ++i) {
            if (std::abs(gain[i + 2] - 2.0 * gain[i + 1] + gain[i]) > 1.0) {
                return fail(ErrorCode::InvalidArgument, "the stop bands are not sufficiently separated");
            }
        }
        f.passbands = complement(passGaps, nyquist);
        f.l_trans_bandwidth = tb2;
        f.h_trans_bandwidth = tb2;
        const Index n = fir_length(sfreq, tb2, design.length, FirDesign::Firwin, FilterWindow::Hamming, 0.0, design.phase, gain.back());
        Expected<Vector<double>> h = construct_fir(f, freq, gain, n, FirDesign::Firwin, FilterWindow::Hamming, 0.0);
        if (!h) {
            return std::unexpected(h.error());
        }
        f.fir = std::move(*h);
        if (samples > 0 && std::ssize(f.fir) > samples) {
            f.warnings.push_back(std::format("filter_length ({}) is longer than the signal ({}), distortion is likely. Reduce filter length or filter a longer signal.",
                                             f.fir.size(), samples));
        }
        return f;
    }
    // IIR notches
    f.family = FilterFamily::Butterworth;
    if (!(design.phase == FilterPhase::Zero || design.phase == FilterPhase::ZeroDouble || design.phase == FilterPhase::Forward)) {
        return fail(ErrorCode::InvalidArgument, "an IIR notch is applied with phase \"zero\" (forward-backward) or \"forward\"");
    }
    if (!(design.quality > 0.0)) {
        return fail(ErrorCode::InvalidArgument, "the quality factor must be positive");
    }
    std::vector<std::pair<double, double>> gaps;
    for (const double freq : freqs) {
        if (!(freq > 0.0 && freq < nyquist)) {
            return fail(ErrorCode::InvalidArgument, "the notch at {:g} Hz is not within (0, Nyquist = {:g} Hz)", freq, nyquist);
        }
        f.sos.push_back(iirnotch(freq, design.quality, sfreq));
        f.stopbands.emplace_back(freq, freq);
        gaps.emplace_back(std::max(freq - freq / design.quality, 0.0), std::min(freq + freq / design.quality, nyquist));
        f.pass_edges.insert(f.pass_edges.end(), {freq - freq / (2.0 * design.quality), freq + freq / (2.0 * design.quality)});
        f.wn.push_back(freq);
    }
    f.passbands = complement(gaps, nyquist);
    f.order = 2 * static_cast<int>(freqs.size());
    f.padlen = estimate_ringing_samples(f.sos);
    if (samples > 0 && f.padlen > samples) {
        f.warnings.push_back(std::format("The notch rings for {} samples ({:.3f} s), longer than the data ({} samples); the edges will be distorted.", f.padlen,
                                         f.padlen / sfreq, samples));
    }
    return f;
}

//=============================================================================================================

void mne::detail::convolve_fir(MatrixView<const double> data, MatrixView<double> out, std::span<const double> taps,
                               std::ptrdiff_t edge, std::ptrdiff_t delay)
{
    if (taps.empty()) {
        std::fill_n(out.data_handle(), out.size(), 0.0);
        return;
    }
    const Index n = static_cast<Index>(data.extent(1));
    const Index history = std::ssize(taps) - 1;
    // Overlap-save: output [first, first + count) needs just count + history inputs starting
    // at first + delay - history. Circular wrap affects only the discarded history samples.
    // Bound the working set on long recordings and keep at least 3/4 of each full block.
    const Index limit = std::max<Index>(16384, 4 * history);
    const Index size = static_cast<Index>(std::bit_ceil(static_cast<std::size_t>(std::max<Index>(4, std::min(n + history, limit)))));
    Eigen::FFT<double> fft;
    fft.SetFlag(Eigen::FFT<double>::HalfSpectrum);
    RowVectorXd input = RowVectorXd::Zero(size);
    std::ranges::copy(taps, input.data());
    Eigen::RowVectorXcd kernel;
    fft.fwd(kernel, input);
    Eigen::RowVectorXcd spectrum;
    RowVectorXd filtered;
    for (Index first = 0; first < n; first += size - history) {
        const Index count = std::min(size - history, n - first);
        const Index from = first + delay - history;
        const Index to = first + delay + count;
        const Index begin = std::max<Index>(0, from);
        const Index end = std::min(n, to);
        for (std::size_t r = 0; r < data.extent(0); ++r) {
            // MNE-Python reflect_limited: reflect only available samples, then pad with zeros.
            input.head(begin - from).setZero();
            for (Index i = begin; i < end; ++i) {
                input(i - from) = data[r, static_cast<std::size_t>(i)];
            }
            input.tail(size - (end - from)).setZero();
            for (Index i = std::max(-edge, from); i < 0; ++i) {
                input(i - from) = 2.0 * data[r, 0] - data[r, static_cast<std::size_t>(-i)];
            }
            for (Index i = n; i < std::min(n + edge, to); ++i) {
                input(i - from) = 2.0 * data[r, data.extent(1) - 1] - data[r, static_cast<std::size_t>(2 * n - 2 - i)];
            }
            fft.fwd(spectrum, input);
            spectrum.array() *= kernel.array();
            fft.inv(filtered, spectrum, size);
            for (Index i = 0; i < count; ++i) {
                out[r, static_cast<std::size_t>(first + i)] = filtered(history + i);
            }
        }
    }
}

//=============================================================================================================

Matrix<double> mne::apply_filter(const DesignedFilter& filter, MatrixView<const double> data)
{
    Matrix<double> out(data.extent(0), data.extent(1));
    if (out.size() == 0) {
        return out;
    }
    if (!filter.is_fir()) {
        std::copy_n(data.data_handle(), data.size(), out.data_handle());
        if (is_zero_phase(filter.phase)) {
            iir_filter_data(out, filter.sos, filter.padlen);
        } else {
            for (std::size_t channel = 0; channel < out.extent(0); ++channel) {
                for (const auto& section : filter.sos) {
                    double s1 = 0.0;
                    double s2 = 0.0;
                    IIRFilter::runSection(section, &out[channel, 0], static_cast<std::ptrdiff_t>(out.extent(1)),
                                          static_cast<std::ptrdiff_t>(out.extent(0)), s1, s2);
                }
            }
        }
        return out;
    }
    // Adapted from mne.filter._overlap_add_filter (MNE-Python, BSD-3-Clause)
    const auto taps = filter.fir.view();
    if (taps.size() == 1) {
        const double gain = filter.phase == FilterPhase::ZeroDouble ? taps[0] * taps[0] : taps[0];
        std::transform(data.data_handle(), data.data_handle() + data.size(), out.data_handle(), [gain](double value) { return gain * value; });
        return out;
    }
    const auto last = std::ssize(taps) - 1;
    const auto nEdge = std::max<Index>(std::min(last, static_cast<Index>(data.extent(1)) - 1), 0);
    if (filter.phase == FilterPhase::ZeroDouble) {
        const auto kernel = zero_double_kernel(taps);
        detail::convolve_fir(data, out, kernel, nEdge, last);
    } else {
        detail::convolve_fir(data, out, taps, nEdge, filter.phase == FilterPhase::Zero ? last / 2 : 0);
    }
    return out;
}

//=============================================================================================================

std::complex<double> mne::filter_response(const DesignedFilter& filter, double frequency)
{
    if (!filter.is_fir()) {
        const Complex h = sos_response(filter.sos, frequency, filter.sfreq);
        return is_zero_phase(filter.phase) ? Complex(std::norm(h), 0.0) : h;
    }
    const Complex h = fir_dtft(filter.fir, frequency, filter.sfreq);
    switch (filter.phase) {
        case FilterPhase::Zero: {
            const double delay = 2.0 * kPi * frequency / filter.sfreq * (static_cast<double>(filter.fir.size()) - 1.0) / 2.0;
            return h * Complex(std::cos(delay), std::sin(delay));
        }
        case FilterPhase::ZeroDouble:
            return {std::norm(h), 0.0};
        default:
            return h;
    }
}

//=============================================================================================================

double mne::filter_group_delay(const DesignedFilter& filter, double frequency)
{
    if (is_zero_phase(filter.phase)) {
        return 0.0;
    }
    if (!filter.is_fir()) {
        return sos_group_delay(filter.sos, frequency, filter.sfreq);
    }
    if (filter.phase == FilterPhase::Linear) {
        return (static_cast<double>(filter.fir.size()) - 1.0) / 2.0;
    }
    return fir_group_delay(filter.fir, frequency, filter.sfreq);
}

//=============================================================================================================

FilterResponse mne::filter_frequency_response(const DesignedFilter& filter, std::ptrdiff_t points)
{
    const auto bins = static_cast<std::size_t>(std::max<std::ptrdiff_t>(points, 2));
    const double nyquist = filter.sfreq / 2.0;
    FilterResponse r{Vector<double>(bins), Vector<double>(bins), Vector<double>(bins)};
    const std::size_t intervals = bins - 1;
    for (std::size_t i = 0; i < bins; ++i) {
        r.frequencies[i] = i == intervals ? nyquist : static_cast<double>(i) * (nyquist / static_cast<double>(intervals));
    }
    if (filter.is_fir() && std::has_single_bit(intervals)) {
        // Pad to a multiple of the grid length so every requested bin is an exact FFT bin.
        const auto taps = filter.fir.view();
        const std::size_t nFft = std::bit_ceil(std::max(2 * intervals, taps.size()));
        const std::size_t stride = nFft / (2 * intervals);
        Eigen::FFT<double> fft;
        fft.SetFlag(Eigen::FFT<double>::HalfSpectrum);
        std::vector<double> padded(nFft);
        std::ranges::copy(taps, padded.begin());
        std::vector<Complex> spectrum;
        fft.fwd(spectrum, padded);
        std::vector<Complex> ramp;
        const bool numeric = filter.phase == FilterPhase::Minimum || filter.phase == FilterPhase::MinimumHalf;
        if (numeric) {
            for (std::size_t n = 0; n < taps.size(); ++n) {
                padded[n] *= static_cast<double>(n);
            }
            fft.fwd(ramp, padded);
        }
        for (std::size_t i = 0; i < bins; ++i) {
            const Complex h = spectrum[i * stride];
            r.magnitude[i] = filter.phase == FilterPhase::ZeroDouble ? std::norm(h) : std::abs(h);
            if (numeric) {
                r.delay[i] = std::abs(h) > 0.0 ? (ramp[i * stride] / h).real() : 0.0;
            } else {
                r.delay[i] = filter_group_delay(filter, r.frequencies[i]);
            }
        }
        return r;
    }
    for (std::size_t i = 0; i < bins; ++i) {
        r.magnitude[i] = std::abs(filter_response(filter, r.frequencies[i]));
        r.delay[i] = filter_group_delay(filter, r.frequencies[i]);
    }
    return r;
}

//=============================================================================================================

ImpulseResponse mne::filter_impulse_response(const DesignedFilter& filter, std::ptrdiff_t samples)
{
    Vector<double> values;
    if (filter.is_fir()) {
        const auto taps = filter.fir.view();
        if (filter.phase == FilterPhase::ZeroDouble) {
            values = zero_double_kernel(taps);
        } else {
            values = Vector<double>(taps.size());
            std::ranges::copy(taps, values.data_handle());
        }
    } else {
        const auto length = static_cast<std::size_t>(samples > 0 ? samples : std::max(filter.padlen, 64));
        values = Vector<double>(length);
        values[0] = 1.0;
        for (const auto& section : filter.sos) {
            double s1 = 0.0;
            double s2 = 0.0;
            IIRFilter::runSection(section, values.data_handle(), std::ssize(values), 1, s1, s2);
        }
        if (is_zero_phase(filter.phase)) {
            // IFFT of |H|Â²: negative lags wrap to the end of the padded autocorrelation.
            const std::size_t nFft = std::bit_ceil(2 * length);
            std::vector<double> padded(nFft);
            std::ranges::copy(values.view(), padded.begin());
            Eigen::FFT<double> fft;
            fft.SetFlag(Eigen::FFT<double>::HalfSpectrum);
            std::vector<Complex> spectrum;
            fft.fwd(spectrum, padded);
            for (auto& bin : spectrum) {
                bin = std::norm(bin);
            }
            fft.inv(padded, spectrum);
            values = Vector<double>(2 * length - 1);
            const std::span<const double> lags(padded);
            auto center = std::ranges::copy(lags.last(length - 1), values.data_handle()).out;
            std::ranges::copy(lags.first(length), center);
        }
    }
    const double center = is_zero_phase(filter.phase) ? (static_cast<double>(values.size()) - 1.0) / 2.0 : 0.0;
    Vector<double> times(values.size());
    for (std::size_t i = 0; i < times.size(); ++i) {
        times[i] = (static_cast<double>(i) - center) / filter.sfreq;
    }
    return {std::move(times), std::move(values)};
}

//=============================================================================================================

FilterCharacteristics mne::filter_characteristics(const DesignedFilter& filter)
{
    FilterCharacteristics c;
    const FilterResponse r = filter_frequency_response(filter, kGrid);
    const double nyquist = filter.sfreq / 2.0;
    const double tolerance = 1e-9 * nyquist;
    // Pass bands: grid points within them and their exact ends
    double largest = -std::numeric_limits<double>::infinity();
    double smallest = std::numeric_limits<double>::infinity();
    double delayMin = std::numeric_limits<double>::infinity();
    double delayMax = -std::numeric_limits<double>::infinity();
    const auto pass = [&](double db, double delay) {
        largest = std::max(largest, db);
        smallest = std::min(smallest, db);
        delayMin = std::min(delayMin, delay);
        delayMax = std::max(delayMax, delay);
    };
    double stopLargest = -std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < r.frequencies.size(); ++i) {
        const double hz = r.frequencies[i];
        if (within(filter.passbands, hz, tolerance)) {
            pass(to_db(r.magnitude[i]), r.delay[i]);
        }
        if (within(filter.stopbands, hz, tolerance)) {
            stopLargest = std::max(stopLargest, to_db(r.magnitude[i]));
        }
    }
    for (const auto& [a, b] : filter.passbands) {
        for (const double hz : {a, b}) {
            pass(to_db(std::abs(filter_response(filter, hz))), filter_group_delay(filter, hz));
        }
    }
    for (const auto& [a, b] : filter.stopbands) {
        for (const double hz : {a, b}) {
            stopLargest = std::max(stopLargest, to_db(std::abs(filter_response(filter, hz))));
        }
    }
    if (std::isfinite(largest)) {
        c.passband_ripple = largest - smallest;
        c.passband_deviation = std::max(std::abs(largest), std::abs(smallest));
        c.delay_min = delayMin;
        c.delay_max = delayMax;
    }
    c.stopband_attenuation = std::isfinite(stopLargest) ? -stopLargest : 0.0;
    for (const double hz : filter.notch_freqs) {
        c.notch_attenuation.push_back(-to_db(std::abs(filter_response(filter, hz))));
    }
    c.cutoff_3db = crossings(filter, r, -3.0);
    c.cutoff_6db = crossings(filter, r, -6.0);

    c.zero_phase = is_zero_phase(filter.phase);
    c.linear_phase = c.zero_phase || filter.phase == FilterPhase::Linear;
    c.causal = !c.zero_phase;
    if (filter.is_fir()) {
        c.taps = static_cast<int>(filter.phase == FilterPhase::ZeroDouble ? 2 * filter.fir.size() - 1 : filter.fir.size());
        c.length = c.taps / filter.sfreq;
    } else {
        const std::vector<Complex> poles = sos_poles(filter.sos);
        c.order = filter.order;
        c.poles = static_cast<int>(filter.zpk.poles.empty() ? poles.size() : filter.zpk.poles.size());
        c.sections = static_cast<int>(filter.sos.size());
        c.effective_order = c.zero_phase ? 2 * c.poles : c.poles;
        for (const Complex& p : poles) {
            c.max_pole_radius = std::max(c.max_pole_radius, std::abs(p));
        }
        c.stable = c.max_pole_radius < 1.0;
        c.ringing = filter.padlen;
        c.length = filter.padlen / filter.sfreq;
    }
    return c;
}

//=============================================================================================================

std::string mne::describe_filter(const DesignedFilter& f)
{
    const auto taps = [&]() {
        return std::format("{} taps ({:.3f} s)", f.fir.size(), static_cast<double>(f.fir.size()) / f.sfreq);
    };
    if (f.notch) {
        if (f.is_fir()) {
            const std::string width = f.notch_design.notch_width > 0.0 ? std::format("{:g} Hz", f.notch_design.notch_width) : std::string("f/200");
            return std::format("FIR notch (firwin, Hamming window), stop bands {} wide, transitions {:g} Hz, {}, {}", width, f.notch_design.trans_bandwidth / 2.0,
                               taps(), phase_text(f));
        }
        return std::format("IIR notch (iirnotch), Q {:g}, {} sections, {}", f.notch_design.quality, f.sos.size(), phase_text(f));
    }
    const FilterDesign& d = f.design;
    switch (d.family) {
        case FilterFamily::FirWindow: {
            const std::string window = d.window == FilterWindow::Kaiser ? std::format("Kaiser window (beta {:g}, {:.1f} dB)", d.kaiser_beta, kaiser_attenuation(d.kaiser_beta))
                                                                        : std::format("{} window", d.window == FilterWindow::Hamming ? "Hamming" : d.window == FilterWindow::Hann ? "Hann"
                                                                                                                                                                                  : "Blackman");
            return std::format("{} ({}), {}, {}, {}", family_label(d.family), d.fir_design == FirDesign::Firwin ? "firwin" : "firwin2", window, taps(), phase_text(f));
        }
        case FilterFamily::FirEquiripple:
            return std::format("{}, targets {:g} dB ripple and {:g} dB attenuation, {}, {}", family_label(d.family), d.passband_ripple, d.stopband_attenuation, taps(),
                               phase_text(f));
        default: {
            std::string parameters;
            if (d.family == FilterFamily::ChebyshevI || d.family == FilterFamily::Elliptic) {
                parameters += std::format(", rp {:g} dB", d.passband_ripple);
            }
            if (d.family == FilterFamily::ChebyshevII || d.family == FilterFamily::Elliptic) {
                parameters += std::format(", rs {:g} dB", d.stopband_attenuation);
            }
            const std::string order = d.order > 0 ? std::format("order {}", f.order)
                                                  : std::format("order {} (least for {:g} dB pass-band loss and {:g} dB attenuation)", f.order, d.passband_ripple,
                                                                d.stopband_attenuation);
            const std::size_t poles = f.zpk.poles.size();
            return std::format("{}{}, {} ({} poles, {} sections), {}", family_label(d.family), parameters, order, poles, f.sos.size(), phase_text(f));
        }
    }
}
