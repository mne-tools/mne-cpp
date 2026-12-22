//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_filter_step.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The parameters, form and report of the Filter step of MNE Browse.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "browse_filter_step.h"

#include <browse_session.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <span>
#include <sstream>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr const char* kBand = "Band";
constexpr const char* kDesign = "Design";
constexpr const char* kApplication = "Application";
constexpr const char* kNotch = "Notch";
constexpr const char* kCharacteristics = "Characteristics";

/** The family choices with their precise names. */
const std::vector<std::pair<FilterFamily, const char*>>& families()
{
    static const std::vector<std::pair<FilterFamily, const char*>> list{
        {FilterFamily::FirWindow, "FIR window"}, {FilterFamily::FirEquiripple, "FIR equiripple"}, {FilterFamily::Butterworth, "IIR Butterworth"}, {FilterFamily::ChebyshevI, "IIR Chebyshev I"}, {FilterFamily::ChebyshevII, "IIR Chebyshev II"}, {FilterFamily::Elliptic, "IIR elliptic"}, {FilterFamily::Bessel, "IIR Bessel"}};
    return list;
}

/** What a family is and what its edge means. */
std::string family_meaning(FilterFamily family)
{
    switch (family) {
        case FilterFamily::FirWindow:
            return "Linear-phase FIR of mne.filter.create_filter(method=\"fir\"): the ideal response windowed (firwin: one windowed sinc per "
                   "transition; firwin2: frequency sampling). The edges are pass-band edges; the response is -6 dB half a transition outside "
                   "(Widmann et al. 2015).";
        case FilterFamily::FirEquiripple:
            return "Linear-phase FIR of least maximum weighted error (scipy.signal.remez, Parks-McClellan): the ripple is spread evenly over each "
                   "band, the weights set ripple against attenuation. The edges are pass-band edges.";
        case FilterFamily::Butterworth:
            return "IIR, maximally flat pass band (scipy.signal.butter): the edge is the -3 dB point of one pass, -6 dB forward-backward.";
        case FilterFamily::ChebyshevI:
            return "IIR with an equiripple pass band of rp dB and a monotonic stop band (scipy.signal.cheby1): the edge ends the ripple band.";
        case FilterFamily::ChebyshevII:
            return "IIR with a flat pass band and an equiripple stop band of rs dB (scipy.signal.cheby2): the edge is where the stop band "
                   "begins.";
        case FilterFamily::Elliptic:
            return "IIR equiripple in both bands (scipy.signal.ellip): the narrowest transition for an order; the edge ends the pass band.";
        case FilterFamily::Bessel:
            break;
    }
    return "IIR with maximally flat group delay (scipy.signal.bessel, norm \"phase\"): the least waveform distortion of the causal IIRs, "
           "the slowest roll-off; the edge matches the phase of a Butterworth.";
}

const std::vector<std::pair<FilterPhase, const char*>>& fir_phases()
{
    static const std::vector<std::pair<FilterPhase, const char*>> list{{FilterPhase::Zero, "Zero phase"},
                                                                       {FilterPhase::ZeroDouble, "Zero, double"},
                                                                       {FilterPhase::Linear, "Linear, causal"},
                                                                       {FilterPhase::Minimum, "Minimum, causal"},
                                                                       {FilterPhase::MinimumHalf, "Min. half, causal"}};
    return list;
}

const std::vector<std::pair<FilterPhase, const char*>>& iir_phases()
{
    static const std::vector<std::pair<FilterPhase, const char*>> list{{FilterPhase::Zero, "Forward-backward"},
                                                                       {FilterPhase::Forward, "Forward, causal"}};
    return list;
}

std::string phase_meaning(FilterPhase phase, bool iir)
{
    if (iir) {
        return phase == FilterPhase::Forward ? "phase=\"forward\": one causal pass (scipy.signal.sosfilt); the delay depends on frequency."
                                             : "phase=\"zero\": forward and backward (scipy.signal.sosfiltfilt with MNE-Python's padding); "
                                               "no delay, non-causal, |H| squared: twice the dB and the order.";
    }
    switch (phase) {
        case FilterPhase::Zero:
            return "phase=\"zero\": applied once with its delay of (N - 1) / 2 samples removed; no delay, non-causal (MNE-Python's default).";
        case FilterPhase::ZeroDouble:
            return "phase=\"zero-double\": applied forward and backward; no delay, non-causal, |H| squared.";
        case FilterPhase::Linear:
            return "phase=\"linear\": applied once, causal; every frequency is delayed by (N - 1) / 2 samples.";
        case FilterPhase::Minimum:
            return "phase=\"minimum\": the minimum-phase filter of the same magnitude (scipy.signal.minimum_phase), causal, the least delay.";
        case FilterPhase::MinimumHalf:
            return "phase=\"minimum-half\": minimum phase from 2 N - 1 taps with half the attenuation in dB, causal.";
        case FilterPhase::Forward:
            break;
    }
    return {};
}

std::string hz(double f)
{
    return std::format("{:.4g} Hz", f);
}

std::string bands_text(const std::vector<std::pair<double, double>>& bands)
{
    std::string text;
    for (const auto& [a, b] : bands) {
        text += (text.empty() ? "" : "; ") + (a == b ? hz(a) : std::format("{:.4g}\xE2\x80\x93{:.4g} Hz", a, b));
    }
    return text.empty() ? std::string("none") : text;
}

std::string list_text(const std::vector<double>& values)
{
    std::string text;
    for (const double v : values) {
        text += (text.empty() ? "" : ", ") + std::format("{:.4g}", v);
    }
    return text.empty() ? std::string("none") : text + " Hz";
}

void add_number(SettingsForm& form, const std::string& key, const std::string& label, double value, double minimum, double maximum, double step,
                int decimals, const std::string& unit, const std::string& group, const std::string& description)
{
    ControlDescription c;
    c.id = key;
    c.kind = ControlDescription::Kind::Double;
    c.label = label;
    c.group = group;
    c.description = description;
    c.value = value;
    c.minimum = minimum;
    c.maximum = maximum;
    c.step = step;
    c.decimals = decimals;
    c.unit = unit;
    add_controls(form, std::span<const ControlDescription>(&c, 1));
}

void add_integer(SettingsForm& form, const std::string& key, const std::string& label, int value, int minimum, int maximum, const std::string& unit,
                 const std::string& group, const std::string& description)
{
    ControlDescription c;
    c.id = key;
    c.kind = ControlDescription::Kind::Int;
    c.label = label;
    c.group = group;
    c.description = description;
    c.value = value;
    c.minimum = minimum;
    c.maximum = maximum;
    c.step = 1.0;
    c.unit = unit;
    add_controls(form, std::span<const ControlDescription>(&c, 1));
}

void add_select(SettingsForm& form, const std::string& key, const std::string& label, std::vector<SettingChoice> choices, const std::string& value,
                const std::string& group, const std::string& description)
{
    SettingField field;
    field.key = key;
    field.kind = SettingField::Kind::Choice;
    field.label = label;
    field.tooltip = description;
    field.choices = std::move(choices);
    field.default_value = value;
    field.style = SettingField::Style::Select;
    field.group = group;
    form.add(std::move(field));
}

/** The band of a filter's edges (MNE-Python's l_freq and h_freq). */
std::string band_of(const RawFilter& filter)
{
    if (filter.highpass > 0.0 && filter.lowpass > 0.0) {
        return filter.highpass < filter.lowpass ? "bandpass" : "bandstop";
    }
    return filter.highpass > 0.0 ? "highpass" : (filter.lowpass > 0.0 ? "lowpass" : "none");
}

/** A warning in a few words for the panel; the whole text is its tooltip. */
std::string short_warning(const std::string& warning)
{
    if (warning.starts_with("Attenuation at stop frequency")) {
        return "Stop band below 20 dB";
    }
    if (warning.starts_with("filter_length")) {
        return "Longer than the data";
    }
    if (warning.starts_with("The equiripple design reaches")) {
        return "Targets not met";
    }
    if (warning.find("rings") != std::string::npos) {
        return "Rings longer than the data";
    }
    return warning;
}

/** A row of the characteristics with its explanation as tooltip. */
void add_row(SettingsForm& form, const std::string& key, const std::string& label, const std::string& text, const std::string& tooltip,
             SettingField::Tone tone = SettingField::Tone::Normal, const std::string& group = kCharacteristics)
{
    SettingField field;
    field.key = key;
    field.kind = SettingField::Kind::Info;
    field.label = label;
    field.tooltip = tooltip;
    field.default_value = text;
    field.group = group;
    field.tone = tone;
    field.persistent = false;
    form.add(std::move(field));
}

/** The characteristics of one designed filter as rows of the form: short values, the explanation in the tooltips. */
void add_characteristics(SettingsForm& form, const std::string& prefix, const std::string& title, const DesignedFilter& f)
{
    const FilterCharacteristics c = filter_characteristics(f);
    const std::string design = describe_filter(f);
    std::string kind;
    if (f.notch) {
        kind = f.is_fir() ? "FIR band-stops" : std::format("iirnotch, Q {:g}", f.notch_design.quality);
    } else if (f.is_fir()) {
        kind = f.design.family == FilterFamily::FirEquiripple
            ? std::string("FIR equiripple")
            : std::format("{}, {}", f.design.fir_design == FirDesign::Firwin ? "firwin" : "firwin2",
                          f.design.window == FilterWindow::Kaiser        ? std::format("Kaiser \xCE\xB2 {:g}", f.design.kaiser_beta)
                              : f.design.window == FilterWindow::Hamming ? std::string("Hamming")
                              : f.design.window == FilterWindow::Hann    ? std::string("Hann")
                                                                         : std::string("Blackman"));
    } else {
        kind = std::format("{}, order {}", filter_family_name(f.design.family), c.order);
    }
    add_row(form, prefix + ".design", title, kind, design);
    if (f.is_fir()) {
        add_row(form, prefix + ".length", "Length", std::format("{} taps, {:.3f} s", c.taps, c.length),
                f.phase == FilterPhase::ZeroDouble ? std::format("{} taps applied forward and backward: {} taps as applied.", f.fir.size(), c.taps)
                                                   : std::string("Taps of the impulse response and its duration."));
    } else {
        add_row(form, prefix + ".order", "Poles", std::format("{} in {} SOS, {} applied", c.poles, c.sections, c.effective_order),
                std::format("The design has {} poles in {} second-order sections; as applied ({}) the effective order is {} (MNE-Python's \"effective\" "
                            "order of forward-backward filtering).",
                            c.poles, c.sections, phase_meaning(f.phase, true), c.effective_order));
    }
    add_row(form, prefix + ".passband", "Pass band", bands_text(f.passbands), "Where the pass-band ripple is measured.");
    add_row(form, prefix + ".stopband", "Stop band", bands_text(f.stopbands), "Where the stop-band attenuation is measured.");
    if (!f.notch) {
        std::string transitions;
        for (const double t : {f.l_trans_bandwidth, f.h_trans_bandwidth}) {
            if (t > 0.0) {
                transitions += (transitions.empty() ? "" : ", ") + std::format("{:.4g}", t);
            }
        }
        add_row(form, prefix + ".transitions", "Transitions", transitions.empty() ? std::string("none") : transitions + " Hz",
                "Transition bandwidths at the high-pass and low-pass edges (MNE-Python's l_trans_bandwidth, h_trans_bandwidth), as given or by "
                "MNE-Python's automatic rule.");
    }
    add_row(form, prefix + ".cutoff3", "-3 dB", list_text(c.cutoff_3db), "Where the gain as applied crosses -3 dB, computed from the coefficients.");
    add_row(form, prefix + ".cutoff6", "-6 dB", list_text(c.cutoff_6db), "Where the gain as applied crosses -6 dB, computed from the coefficients.");
    add_row(form, prefix + ".ripple", "Ripple", std::format("{:.4g} dB", c.passband_ripple),
            std::format("Largest minus smallest gain over the pass band, peak to peak; the gain deviates from 0 dB by {:.4g} dB at most.", c.passband_deviation));
    if (f.notch) {
        std::string atLines;
        for (std::size_t i = 0; i < f.notch_freqs.size() && i < c.notch_attenuation.size(); ++i) {
            atLines += (atLines.empty() ? "" : ", ") + (c.notch_attenuation[i] > 300.0 ? std::string("> 300") : std::format("{:.1f}", c.notch_attenuation[i]));
        }
        add_row(form, prefix + ".attenuation", "At the lines", atLines + " dB", "Attenuation at each line frequency.");
    } else {
        add_row(form, prefix + ".attenuation", "Attenuation", c.stopband_attenuation > 300.0 ? std::string("> 300 dB") : std::format("\xE2\x89\xA5 {:.1f} dB", c.stopband_attenuation),
                "The least attenuation over the stop band.");
    }
    const double ms = 1000.0 / f.sfreq;
    std::string delay;
    if (c.zero_phase) {
        delay = "none, non-causal";
    } else if (c.linear_phase) {
        delay = std::format("{:.4g} ms, causal", c.delay_min * ms);
    } else {
        delay = std::format("{:.3g}\xE2\x80\x93{:.3g} ms, causal", c.delay_min * ms, c.delay_max * ms);
    }
    add_row(form, prefix + ".delay", "Delay", delay,
            c.zero_phase ? std::string("Zero phase: no delay, but the output depends on later samples.")
                         : std::format("Group delay over the pass band: {:.4g} to {:.4g} samples; a causal filter's output depends only on earlier samples.",
                                       c.delay_min, c.delay_max));
    if (!f.is_fir()) {
        add_row(form, prefix + ".stability", "Pole radius", std::format("{:.6f}", c.max_pole_radius), "The largest |pole|: below 1 the filter is stable.",
                c.stable ? SettingField::Tone::Positive : SettingField::Tone::Negative);
        add_row(form, prefix + ".ringing", "Ringing", std::format("{:.3f} s", c.length),
                std::format("{} samples until the impulse response stays below 0.1 % of its peak (mne.filter.estimate_ringing_samples), the padding of "
                            "forward-backward filtering.",
                            c.ringing));
    }
    int index = 0;
    for (const std::string& warning : f.warnings) {
        add_row(form, std::format("{}.warning.{}", prefix, index++), "Warning", short_warning(warning), warning, SettingField::Tone::Warning);
    }
}

// GCC 14 at -O3 takes the moved JSON temporaries (std::variant) built here for uninitialized (-Wmaybe-uninitialized),
// as in browse_commands.cpp; no other compiler does
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
/** The report of one designed filter. */
JSONObject report_of(const DesignedFilter& f, bool coefficients)
{
    const FilterCharacteristics c = filter_characteristics(f);
    const auto array = [](const std::vector<double>& values) {
        JSONArray out;
        for (const double v : values) {
            out.append(v);
        }
        return out;
    };
    const auto regions = [](const std::vector<std::pair<double, double>>& bands) {
        JSONArray out;
        for (const auto& [a, b] : bands) {
            out.append(JSONArray{a, b});
        }
        return out;
    };
    JSONArray warnings;
    for (const std::string& w : f.warnings) {
        warnings.append(w);
    }
    const double ms = 1000.0 / f.sfreq;
    JSONObject out{{"description", describe_filter(f)},
                   {"band", std::string(filter_band_name(f.band))},
                   {"fir", f.is_fir()},
                   {"phase", std::string(filter_phase_name(f.phase))},
                   {"pass_edges", array(f.pass_edges)},
                   {"stop_edges", array(f.stop_edges)},
                   {"passbands", regions(f.passbands)},
                   {"stopbands", regions(f.stopbands)},
                   {"l_trans_bandwidth", f.l_trans_bandwidth},
                   {"h_trans_bandwidth", f.h_trans_bandwidth},
                   {"cutoff_3db", array(c.cutoff_3db)},
                   {"cutoff_6db", array(c.cutoff_6db)},
                   {"passband_ripple_db", c.passband_ripple},
                   {"passband_deviation_db", c.passband_deviation},
                   {"stopband_attenuation_db", c.stopband_attenuation},
                   {"delay_samples", JSONArray{c.delay_min, c.delay_max}},
                   {"delay_ms", JSONArray{c.delay_min * ms, c.delay_max * ms}},
                   {"zero_phase", c.zero_phase},
                   {"linear_phase", c.linear_phase},
                   {"causal", c.causal},
                   {"warnings", warnings}};
    if (f.notch) {
        out.insert("notch_freqs", array(f.notch_freqs));
        out.insert("notch_attenuation_db", array(c.notch_attenuation));
    }
    if (f.is_fir()) {
        out.insert("taps", c.taps);
        out.insert("length_s", c.length);
    } else {
        out.insert("order", c.order);
        out.insert("wn", array(f.wn));
        out.insert("poles", c.poles);
        out.insert("sections", c.sections);
        out.insert("effective_order", c.effective_order);
        out.insert("padlen", f.padlen);
        out.insert("max_pole_radius", c.max_pole_radius);
        out.insert("stable", c.stable);
    }
    if (coefficients) {
        if (f.is_fir()) {
            out.insert("coefficients", array(std::vector<double>(f.fir.data(), f.fir.data() + f.fir.size())));
        } else {
            JSONArray sos;
            for (const IIRBiquad& s : f.sos) {
                sos.append(JSONArray{s.b0, s.b1, s.b2, 1.0, s.a1, s.a2});
            }
            out.insert("sos", sos);
        }
    }
    return out;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

JSONObject number(const std::string& title, const std::string& description, const std::string& unit = {})
{
    JSONObject schema{{"type", "number"}, {"title", title}, {"description", description}};
    if (!unit.empty()) {
        schema.insert("x-unit", unit);
    }
    return schema;
}

JSONObject one_of(const std::string& title, const std::string& description, const std::vector<std::string>& values)
{
    JSONArray options;
    for (const std::string& v : values) {
        options.append(v);
    }
    return JSONObject{{"type", "string"}, {"title", title}, {"description", description}, {"enum", options}};
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

JSONObject mne::browse_filter_parameters()
{
    JSONObject props;
    props.insert("band", one_of("Band", "Moves the edges to this band type: none, lowpass, highpass, bandpass, bandstop (keeping edges that fit).", {"none", "lowpass", "highpass", "bandpass", "bandstop"}));
    props.insert("highpass", number("High-pass edge", "MNE-Python's l_freq; 0 for none. Above lowpass: a band-stop passing below lowpass and above highpass.", "Hz"));
    props.insert("lowpass", number("Low-pass edge", "MNE-Python's h_freq; 0 for none.", "Hz"));
    props.insert("family", one_of("Family", "fir_window (create_filter method fir), fir_equiripple (scipy.signal.remez), butter, cheby1, cheby2, ellip, bessel (iir_params ftype).", {"fir_window", "fir_equiripple", "butter", "cheby1", "cheby2", "ellip", "bessel"}));
    props.insert("phase", one_of("Phase", "FIR: zero, zero-double, linear, minimum, minimum-half; IIR: zero (forward-backward) or forward (causal).", {"zero", "zero-double", "linear", "minimum", "minimum-half", "forward"}));
    props.insert("fir_design", one_of("FIR design", "Window method: firwin (windowed sinc per transition) or firwin2 (frequency sampling).", {"firwin", "firwin2"}));
    props.insert("window", one_of("Window", "Window method: hamming (53 dB), hann (44 dB), blackman (74 dB) or kaiser (kaiser_beta).", {"hamming", "hann", "blackman", "kaiser"}));
    props.insert("kaiser_beta", number("Kaiser beta", "Shape of the Kaiser window; attenuation A = beta / 0.1102 + 8.7 dB above 4.55."));
    props.insert("length", number("Length", "FIR taps; 0 for automatic (MNE-Python's rule; Kaiser's estimate for equiripple).", "taps"));
    props.insert("l_trans_bandwidth", number("Transition at l_freq", "Transition bandwidth at the high-pass edge; 0 for min(max(0.25 l_freq, 2), l_freq).", "Hz"));
    props.insert("h_trans_bandwidth", number("Transition at h_freq", "Transition bandwidth at the low-pass edge; 0 for min(max(0.25 h_freq, 2), Nyquist - h_freq).", "Hz"));
    props.insert("passband_ripple", number("Pass-band ripple", "Equiripple target, rp of Chebyshev I and elliptic, gpass of the automatic IIR order.", "dB"));
    props.insert("stopband_attenuation", number("Stop-band attenuation", "Equiripple target, rs of Chebyshev II and elliptic, gstop of the automatic IIR order.", "dB"));
    props.insert("order", number("Order", "IIR order N (2 N poles for band-pass and band-stop); 0 for the least order meeting the ripple and attenuation."));
    props.insert("notch", JSONObject{{"type", "array"}, {"title", "Notch"}, {"description", "Line frequencies to remove, e.g. [60, 120, 180]."}, {"items", JSONObject{{"type", "number"}, {"minimum", 0.0}}}});
    props.insert("notch_method", one_of("Notch method", "fir (mne.filter.notch_filter) or iir (scipy.signal.iirnotch per line).", {"fir", "iir"}));
    props.insert("notch_width", number("Notch width", "FIR: width of each stop band; 0 for f / 200.", "Hz"));
    props.insert("notch_trans_bandwidth", number("Notch transition", "FIR: both transition bands together (MNE-Python's trans_bandwidth).", "Hz"));
    props.insert("notch_length", number("Notch length", "FIR taps; 0 for 3.3 / (trans_bandwidth / 2) s.", "taps"));
    props.insert("notch_quality", number("Notch Q", "IIR: quality factor; the -3 dB band of one pass is f / Q wide."));
    props.insert("notch_phase", one_of("Notch phase", "As phase, for the notch.", {"zero", "zero-double", "linear", "minimum", "minimum-half", "forward"}));
    props.insert("active", JSONObject{{"type", "boolean"}, {"title", "Active"}, {"description", "Whether the filter applies."}});
    return JSONObject{{"type", "object"}, {"properties", props}, {"additionalProperties", false}};
}

//=============================================================================================================

Expected<RawFilter> mne::apply_browse_filter_params(const RawFilter& before, const JSONObject& params, double sfreq)
{
    RawFilter filter = before;
    const double nyquist = sfreq / 2.0;
    const auto fitting = [&](double f, double fallback) {
        return f > 0.0 && f < nyquist ? f : std::min(fallback, 0.45 * sfreq);
    };
    if (params.contains("band")) {
        const std::string band = params["band"].to_std_string();
        const bool wasStop = band_of(filter) == "bandstop";
        const double lower = wasStop ? filter.lowpass : filter.highpass;
        const double upper = wasStop ? filter.highpass : filter.lowpass;
        if (band == "none") {
            filter.highpass = filter.lowpass = 0.0;
        } else if (band == "lowpass") {
            filter.lowpass = fitting(upper, 40.0);
            filter.highpass = 0.0;
        } else if (band == "highpass") {
            filter.highpass = fitting(lower, 1.0);
            filter.lowpass = 0.0;
        } else if (band == "bandpass") {
            filter.highpass = fitting(lower, 1.0);
            filter.lowpass = fitting(upper, 40.0);
            if (filter.highpass >= filter.lowpass) {
                filter.highpass = 1.0;
                filter.lowpass = fitting(40.0, 40.0);
            }
        } else if (band == "bandstop") {
            // Passes below lowpass and above highpass; a band-pass turns inside out
            const bool both = lower > 0.0 && upper > 0.0 && lower < upper;
            filter.lowpass = both ? lower : fitting(20.0, 20.0);
            filter.highpass = both ? upper : fitting(80.0, 80.0);
        } else {
            return fail(ErrorCode::InvalidArgument, "unknown band \"{}\": none, lowpass, highpass, bandpass or bandstop", band);
        }
    }
    filter.highpass = params["highpass"].to_double(filter.highpass);
    filter.lowpass = params["lowpass"].to_double(filter.lowpass);
    if (params.contains("notch")) {
        filter.notch.clear();
        for (const JSONValue& f : params["notch"].to_array()) {
            if (f.to_double() > 0.0) {
                filter.notch.push_back(f.to_double());
            }
        }
    }
    // The design parameters by the names of raw_filter_json()
    JSONObject design;
    for (const char* key : {"family", "phase", "fir_design", "window", "kaiser_beta", "length", "l_trans_bandwidth", "h_trans_bandwidth", "passband_ripple",
                            "stopband_attenuation", "order"}) {
        if (params.contains(key)) {
            design.insert(key, params[key]);
        }
    }
    JSONObject notch;
    for (const auto& [param, key] : {std::pair{"notch_method", "method"}, {"notch_width", "notch_width"}, {"notch_trans_bandwidth", "trans_bandwidth"}, {"notch_length", "length"}, {"notch_quality", "quality"}, {"notch_phase", "phase"}}) {
        if (params.contains(param)) {
            notch.insert(key, params[param]);
        }
    }
    Expected<RawFilter> read = raw_filter_from_json(JSONValue(JSONObject{{"design", design}, {"notch_design", notch}}), filter);
    if (!read) {
        return read;
    }
    filter = *read;
    // A new family or notch method keeps the causality unless the phase is given
    const auto keepCausality = [](FilterPhase phase, bool iir) {
        if (iir) {
            return phase == FilterPhase::Zero || phase == FilterPhase::ZeroDouble ? FilterPhase::Zero : FilterPhase::Forward;
        }
        return phase == FilterPhase::Forward ? FilterPhase::Minimum : phase;
    };
    if (params.contains("family") && !params.contains("phase")) {
        filter.design.phase = keepCausality(filter.design.phase, is_iir(filter.design.family));
    }
    if (params.contains("notch_method") && !params.contains("notch_phase")) {
        filter.notch_design.phase = keepCausality(filter.notch_design.phase, filter.notch_design.method == NotchMethod::IirNotch);
    }
    filter.active = params.contains("active") ? params["active"].to_bool() : (filter.active || !params.empty());
    return filter;
}

//=============================================================================================================

std::string mne::browse_filter_warning(const RawFilter& filter, double sfreq, int samples)
{
    if (samples <= 0 || sfreq <= 0.0) {
        return {};
    }
    // Estimate before constructing even the first coefficient. The DSP designer remains authoritative:
    // in particular, an automatic equiripple filter can grow beyond its initial Kaiser estimate.
    std::string warning;
    const auto check = [&](const char* stage, double taps, bool odd) {
        if (odd && std::fmod(taps, 2.0) == 0.0) {
            ++taps;
        }
        if (taps > samples || taps > BrowseSession::processing_columns) {
            warning += std::format("{} FIR: about {:.0f} taps ({:.3g} s). ", stage, taps, taps / sfreq);
            if (taps > samples) {
                warning += std::format("Longer than the recording ({} samples, {:.3g} s); distortion is likely. ", samples, samples / sfreq);
            }
        }
    };
    const FilterDesign& d = filter.design;
    if (!is_iir(d.family) && (filter.highpass > 0.0 || filter.lowpass > 0.0)) {
        const bool stop = filter.lowpass > 0.0 && filter.highpass > filter.lowpass;
        const auto transition = [sfreq](double edge, double given, bool below) {
            if (edge <= 0.0 || edge >= sfreq / 2.0) {
                return std::numeric_limits<double>::infinity();
            }
            return given > 0.0 ? given : std::min(std::max(0.25 * edge, 2.0), below ? edge : sfreq / 2.0 - edge);
        };
        const double width = std::min(transition(filter.highpass, d.l_trans_bandwidth, !stop), transition(filter.lowpass, d.h_trans_bandwidth, stop));
        double taps = d.length;
        const bool equiripple = d.family == FilterFamily::FirEquiripple;
        if (taps <= 0 && equiripple) {
            const double ratio = std::pow(10.0, d.passband_ripple / 20.0);
            const double delta = (ratio - 1.0) / (ratio + 1.0) * std::pow(10.0, -d.stopband_attenuation / 20.0);
            taps = std::ceil((-10.0 * std::log10(delta) - 13.0) / (2.324 * (2.0 * std::numbers::pi * width / sfreq))) + 1.0;
        } else if (taps <= 0) {
            const double factor = window_length_factor(d.window, d.kaiser_beta) * (d.fir_design == FirDesign::Firwin2 ? 2.0 : 1.0);
            taps = std::ceil(factor / width * sfreq);
        }
        check("Band", taps, equiripple || d.fir_design == FirDesign::Firwin || d.phase == FilterPhase::Zero || (d.phase == FilterPhase::ZeroDouble && (filter.lowpass == 0.0 || stop)));
    }
    const NotchDesign& n = filter.notch_design;
    if (!filter.notch.empty() && n.method == NotchMethod::Fir && n.trans_bandwidth > 0.0) {
        check("Notch", n.length > 0 ? n.length : std::ceil(window_length_factor(FilterWindow::Hamming) / (n.trans_bandwidth / 2.0) * sfreq), true);
    }
    return warning.empty() ? warning : warning + "Design and filtering may take a long time and use substantial memory.";
}

//=============================================================================================================

JSONObject mne::browse_filter_report(const BrowseSession& session)
{
    const RawFilter& filter = session.filter();
    JSONObject out{{"filter", raw_filter_json(filter)}, {"sfreq", session.sfreq()}};
    const Expected<RawFilterDesign> designed = design_raw_filter(session.sfreq(), filter, session.samples());
    if (!designed) {
        out.insert("problem", std::string(designed.error().what()));
        return out;
    }
    out.insert("band", designed->band ? JSONValue(report_of(*designed->band, false)) : JSONValue());
    out.insert("notch", designed->notch ? JSONValue(report_of(*designed->notch, false)) : JSONValue());
    // The gain of the cascade at the edges and lines
    const auto gain_db = [&](double f) {
        double gain = 1.0;
        if (designed->band) {
            gain *= std::abs(filter_response(*designed->band, f));
        }
        if (designed->notch) {
            gain *= std::abs(filter_response(*designed->notch, f));
        }
        return 20.0 * std::log10(std::max(gain, 1e-20));
    };
    JSONObject gains;
    for (const double f : {filter.highpass, filter.lowpass}) {
        if (f > 0.0) {
            gains.insert(std::format("{:g}", f), gain_db(f));
        }
    }
    for (const double f : filter.notch) {
        gains.insert(std::format("{:g}", f), gain_db(f));
    }
    out.insert("gain_db", gains);
    return out;
}

//=============================================================================================================

std::string mne::browse_filter_summary(double sfreq, const RawFilter& filter)
{
    const Expected<RawFilterDesign> designed = design_raw_filter(sfreq, filter);
    if (!designed || !designed->band) {
        return {};
    }
    const DesignedFilter& b = *designed->band;
    const bool zero = b.phase == FilterPhase::Zero || b.phase == FilterPhase::ZeroDouble;
    std::string kind;
    if (b.design.family == FilterFamily::FirWindow) {
        const FilterWindow w = b.design.window;
        kind = std::format("FIR {}, {} taps", w == FilterWindow::Hamming ? "Hamming" : w == FilterWindow::Hann ? "Hann"
                               : w == FilterWindow::Blackman                                                   ? "Blackman"
                                                                                                               : "Kaiser",
                           b.fir.size());
    } else if (b.design.family == FilterFamily::FirEquiripple) {
        kind = std::format("FIR equiripple, {} taps", b.fir.size());
    } else {
        kind = std::format("IIR {} {}", filter_family_name(b.design.family), b.order);
    }
    return std::format("{}, {}", kind, zero ? "zero phase" : "causal");
}

//=============================================================================================================

void mne::add_filter_form(SettingsForm& form, const BrowseSession& session, const std::string& error)
{
    const RawFilter& filter = session.filter();
    const bool open = session.is_open();
    const double sfreq = open ? session.sfreq() : 1000.0;
    const double nyquist = sfreq / 2.0;
    const Expected<RawFilterDesign> designed = open ? design_raw_filter(sfreq, filter, session.samples()) : Expected<RawFilterDesign>(RawFilterDesign{});
    const DesignedFilter* band = designed && designed->band ? &*designed->band : nullptr;
    const FilterDesign& d = filter.design;
    const bool iir = is_iir(d.family);
    const double edgeMax = std::floor((nyquist - 0.01) * 100.0) / 100.0;

    // Band: type, edges, transition bandwidths
    const std::string type = band_of(filter);
    add_select(form, "filter.band", "Band",
               {{"none", "None"}, {"lowpass", "Low-pass"}, {"highpass", "High-pass"}, {"bandpass", "Band-pass"}, {"bandstop", "Band-stop"}}, type, kBand,
               "What passes: below the low-pass edge, above the high-pass edge, between both, or all but the band between them.");
    const std::string edgeMeaning = iir ? std::string(" For an IIR filter of given order it is scipy's critical frequency Wn (see the family).")
                                        : std::string(" The pass band ends here; the stop band begins one transition bandwidth further out.");
    const bool transitionsDesign = !iir || d.order == 0;
    const std::string role = transitionsDesign ? std::string("Transition bandwidth") : std::string("For an IIR filter of given order only where the stop band is measured: transition bandwidth");
    const auto edge = [&](const std::string& key, const std::string& label, double value, const std::string& meaning) {
        add_number(form, key, label, value, 0.01, edgeMax, 0.1, 2, "Hz", kBand, meaning + edgeMeaning);
    };
    // A transition is automatic (MNE-Python's rule, shown with its value) or given; one given makes the mode given
    const bool anyTransitionGiven = (filter.highpass > 0.0 && d.l_trans_bandwidth > 0.0) || (filter.lowpass > 0.0 && d.h_trans_bandwidth > 0.0);
    const auto transition = [&](const std::string& key, const std::string& label, double value, double resolved, const std::string& rule) {
        if (value > 0.0) {
            add_number(form, key, label, value, 0.01, edgeMax, 0.1, 2, "Hz", kBand, std::format("{} (MNE-Python's {}), given.", role, key.substr(7)));
        } else {
            add_row(form, key + "_auto", label, band ? std::format("{:.2f} Hz{}", resolved, anyTransitionGiven ? ", automatic" : "") : std::string("automatic"),
                    std::format("{} (MNE-Python's {}) by MNE-Python's automatic rule {}.", role, key.substr(7), rule), SettingField::Tone::Normal, kBand);
        }
    };
    const auto transitions_mode = [&](std::initializer_list<double> values) {
        const bool given = std::ranges::any_of(values, [](double v) { return v > 0.0; });
        add_select(form, "filter.transitions", "Transitions", {{"auto", "Automatic"}, {"given", "Given"}}, given ? "given" : "auto", kBand,
                   "Automatic: MNE-Python's rule min(max(0.25 f, 2 Hz), f) at a high-pass edge f and min(max(0.25 f, 2 Hz), Nyquist - f) at a "
                   "low-pass edge (l_trans_bandwidth and h_trans_bandwidth \"auto\"); Given: the bandwidths you enter, starting from the automatic ones.");
    };
    const std::string lowRule = "min(max(0.25 f, 2 Hz), f)";
    const std::string highRule = "min(max(0.25 f, 2 Hz), Nyquist - f)";
    const double lTrans = band ? band->l_trans_bandwidth : 0.0;
    const double hTrans = band ? band->h_trans_bandwidth : 0.0;
    if (type == "lowpass") {
        edge("filter.lowpass", "Edge", filter.lowpass, "Low-pass edge (MNE-Python's h_freq).");
        transitions_mode({d.h_trans_bandwidth});
        transition("filter.h_trans_bandwidth", "\xCE\x94"
                                               "f",
                   d.h_trans_bandwidth, hTrans, highRule);
    } else if (type == "highpass") {
        edge("filter.highpass", "Edge", filter.highpass, "High-pass edge (MNE-Python's l_freq).");
        transitions_mode({d.l_trans_bandwidth});
        transition("filter.l_trans_bandwidth", "\xCE\x94"
                                               "f",
                   d.l_trans_bandwidth, lTrans, lowRule);
    } else if (type == "bandpass") {
        edge("filter.highpass", "Lower edge", filter.highpass, "High-pass edge (MNE-Python's l_freq).");
        edge("filter.lowpass", "Upper edge", filter.lowpass, "Low-pass edge (MNE-Python's h_freq).");
        transitions_mode({d.l_trans_bandwidth, d.h_trans_bandwidth});
        transition("filter.l_trans_bandwidth", "\xCE\x94"
                                               "f lower",
                   d.l_trans_bandwidth, lTrans, lowRule);
        transition("filter.h_trans_bandwidth", "\xCE\x94"
                                               "f upper",
                   d.h_trans_bandwidth, hTrans, highRule);
    } else if (type == "bandstop") {
        edge("filter.stop_lower", "Lower edge", filter.lowpass, "Passes below this edge (MNE-Python's h_freq of a band-stop).");
        edge("filter.stop_upper", "Upper edge", filter.highpass, "Passes above this edge (MNE-Python's l_freq of a band-stop).");
        transitions_mode({d.l_trans_bandwidth, d.h_trans_bandwidth});
        transition("filter.h_trans_bandwidth", "\xCE\x94"
                                               "f lower",
                   d.h_trans_bandwidth, hTrans, lowRule);
        transition("filter.l_trans_bandwidth", "\xCE\x94"
                                               "f upper",
                   d.l_trans_bandwidth, lTrans, highRule);
    }

    // Design: the family and only its parameters
    std::vector<SettingChoice> familyChoices;
    for (const auto& [family, label] : families()) {
        familyChoices.push_back({std::string(filter_family_name(family)), label});
    }
    add_select(form, "filter.family", "Family", familyChoices, std::string(filter_family_name(d.family)), kDesign, family_meaning(d.family));
    if (d.family == FilterFamily::FirWindow) {
        add_select(form, "filter.fir_design", "Method", {{"firwin", "firwin"}, {"firwin2", "firwin2"}},
                   d.fir_design == FirDesign::Firwin ? "firwin" : "firwin2", kDesign,
                   "MNE-Python's fir_design: firwin sums one windowed-sinc low-pass per transition, each as long as its transition needs; firwin2 samples the "
                   "piecewise-linear gain and windows the result (twice the automatic length).");
        add_select(form, "filter.window", "Window",
                   {{"hamming", "Hamming"}, {"hann", "Hann"}, {"blackman", "Blackman"}, {"kaiser", "Kaiser"}},
                   std::string(filter_window_name(d.window)), kDesign,
                   "The window sets ripple and attenuation; the transition width follows from the length: N = L fs / transition, L = 3.1 (Hann), "
                   "3.3 (Hamming), 5.0 (Blackman), (A - 7.95) / 14.36 (Kaiser).");
        if (d.window == FilterWindow::Kaiser) {
            add_number(form, "filter.kaiser_beta", "Kaiser \xCE\xB2", d.kaiser_beta, 0.0, 20.0, 0.1, 2, "", kDesign,
                       std::format("Shape of the Kaiser window: stop-band attenuation A = {:.1f} dB (beta = 0.1102 (A - 8.7) above 50 dB, Kaiser 1974).",
                                   kaiser_attenuation(d.kaiser_beta)));
        }
    }
    if (d.family == FilterFamily::FirEquiripple) {
        add_number(form, "filter.passband_ripple", "Ripple", d.passband_ripple, 0.001, 6.0, 0.01, 3, "dB", kDesign,
                   "Target ripple in the pass band, peak to peak: delta_p = (10^(rp/20) - 1) / (10^(rp/20) + 1).");
        add_number(form, "filter.stopband_attenuation", "Attenuation", d.stopband_attenuation, 10.0, 150.0, 1.0, 1, "dB", kDesign,
                   "Target attenuation of the stop band: delta_s = 10^(-As/20); the stop band is weighted delta_p / delta_s.");
    }
    if (d.family == FilterFamily::FirWindow || d.family == FilterFamily::FirEquiripple) {
        const std::string rule = d.family == FilterFamily::FirWindow ? "MNE-Python's L fs / narrowest transition, made odd"
                                                                     : "Kaiser's estimate (-10 log10(delta_p delta_s) - 13) / (2.324 delta_omega) + 1, made odd";
        add_select(form, "filter.length_mode", "Length", {{"auto", "Automatic"}, {"given", "Given"}}, d.length > 0 ? "given" : "auto", kDesign,
                   std::format("Automatic: {} (MNE-Python's filter_length \"auto\"); Given: the number of taps you enter, starting from the automatic one.", rule));
        if (d.length > 0) {
            add_integer(form, "filter.length", "Taps", d.length, 3, 1000000, "taps", kDesign,
                        std::format("Number of taps of the design, {:.3f} s.", static_cast<double>(d.length) / sfreq));
        } else {
            add_row(form, "filter.length_auto", "Taps",
                    band && band->is_fir() ? std::format("{} taps, {:.3f} s", band->fir.size(), static_cast<double>(band->fir.size()) / sfreq) : std::string("automatic"),
                    std::format("Number of taps by {}.", rule), SettingField::Tone::Normal, kDesign);
        }
    }
    if (iir) {
        add_select(form, "filter.order_mode", "Order", {{"auto", "Least"}, {"given", "Given"}}, d.order > 0 ? "given" : "auto", kDesign,
                   "Least: the least order N meeting the pass-band loss gpass at the edges and the stop-band attenuation gstop one transition further "
                   "out, with scipy's natural frequencies (scipy.signal.buttord, cheb1ord, cheb2ord, ellipord; MNE-Python's iir_params with gpass and gstop); "
                   "Given: the order N you enter, the edges are scipy's critical frequencies Wn (MNE-Python's iir_params with order).");
        if (d.order > 0) {
            add_integer(form, "filter.order", "N", d.order, 1, 30, "", kDesign, "The order N of the prototype: N poles for a low-pass or high-pass, 2 N for a band-pass or band-stop.");
        } else {
            add_row(form, "filter.order_auto", "N", band && !band->is_fir() ? std::format("{}", band->order) : std::string("least"),
                    "The least order meeting gpass and gstop below.", SettingField::Tone::Normal, kDesign);
        }
        const bool automatic = d.order == 0;
        if (automatic || d.family == FilterFamily::ChebyshevI || d.family == FilterFamily::Elliptic) {
            add_number(form, "filter.passband_ripple", automatic ? "Loss gpass" : "Ripple rp", d.passband_ripple, 0.001, 6.0, 0.01, 3, "dB", kDesign,
                       automatic ? "The most loss in the pass band of one pass (gpass); forward-backward doubles it in dB."
                                 : "Ripple of the pass band of one pass (rp); forward-backward doubles it in dB.");
        }
        if (automatic || d.family == FilterFamily::ChebyshevII || d.family == FilterFamily::Elliptic) {
            add_number(form, "filter.stopband_attenuation", automatic ? "Atten. gstop" : "Atten. rs", d.stopband_attenuation, 1.0, 150.0, 1.0,
                       1, "dB", kDesign,
                       automatic ? "The least attenuation of the stop band of one pass (gstop); forward-backward doubles it in dB."
                                 : "Attenuation of the stop band of one pass (rs); forward-backward doubles it in dB.");
        }
    }

    // Application
    std::vector<SettingChoice> phaseChoices;
    for (const auto& [phase, label] : iir ? iir_phases() : fir_phases()) {
        phaseChoices.push_back({std::string(filter_phase_name(phase)), label});
    }
    const FilterPhase shownPhase = iir && d.phase == FilterPhase::ZeroDouble ? FilterPhase::Zero : d.phase;
    add_select(form, "filter.phase", "Phase", phaseChoices, std::string(filter_phase_name(shownPhase)), kApplication, phase_meaning(shownPhase, iir));
    form.add_bool("filter.active", "Filter on", filter.active, kApplication);
    // A filter without a band and without a notch filters nothing: the switch says what it needs
    form.set_enabled("filter.active", !filter.empty(), "Set a high-pass, a low-pass or a notch first");

    // Notch
    std::string lines;
    for (const double f : filter.notch) {
        lines += (lines.empty() ? "" : ", ") + std::format("{:g}", f);
    }
    SettingField lineField;
    lineField.key = "filter.notch";
    lineField.kind = SettingField::Kind::Text;
    lineField.label = "Lines";
    lineField.tooltip = "The frequencies to remove, e.g. 60, 120, 180 (the line frequency and its harmonics); empty for no notch.";
    lineField.default_value = lines;
    lineField.commit = SettingField::Commit::WhenFinished;
    lineField.group = kNotch;
    form.add(std::move(lineField));
    const NotchDesign& n = filter.notch_design;
    const bool iirNotch = n.method == NotchMethod::IirNotch;
    add_select(form, "filter.notch_method", "Method", {{"fir", "FIR band-stop"}, {"iir", "IIR notch"}}, iirNotch ? "iir" : "fir", kNotch,
               "fir: the band-stop of mne.filter.notch_filter around every line (firwin, Hamming window); iir: one second-order notch per line, "
               "scipy.signal.iirnotch(f, Q) (zeros on the unit circle at f).");
    if (iirNotch) {
        add_number(form, "filter.notch_quality", "Q", n.quality, 1.0, 200.0, 1.0, 1, "", kNotch,
                   "Q = f / bandwidth: the -3 dB band of one pass is f / Q wide (narrower for forward-backward).");
    } else {
        add_select(form, "filter.notch_width_mode", "Width", {{"auto", "f / 200"}, {"given", "Given"}}, n.notch_width > 0.0 ? "given" : "auto", kNotch,
                   "Width of each stop band (MNE-Python's notch_widths): f / 200 at each line f (notch_widths None), or the width you enter for all lines.");
        if (n.notch_width > 0.0) {
            add_number(form, "filter.notch_width", "Width", n.notch_width, 0.01, 20.0, 0.05, 2, "Hz", kNotch, "Width of each stop band, given.");
        } else {
            std::string widths;
            for (const double f : filter.notch) {
                widths += (widths.empty() ? "" : ", ") + std::format("{:.2f}", f / 200.0);
            }
            add_row(form, "filter.notch_width_auto", "Widths", widths.empty() ? std::string("f / 200") : widths + " Hz",
                    "f / 200 at each line frequency (MNE-Python's notch_widths None).", SettingField::Tone::Normal, kNotch);
        }
        add_number(form, "filter.notch_trans_bandwidth", "Transition", n.trans_bandwidth, 0.05, 20.0, 0.05, 2, "Hz", kNotch,
                   "Both transition bands together (MNE-Python's trans_bandwidth): half on each side of every stop band; sets the automatic length 3.3 / "
                   "(trans_bandwidth / 2) s.");
    }
    std::vector<SettingChoice> notchPhases;
    for (const auto& [phase, label] : iirNotch ? iir_phases() : fir_phases()) {
        notchPhases.push_back({std::string(filter_phase_name(phase)), label});
    }
    const FilterPhase notchPhase = iirNotch && n.phase == FilterPhase::ZeroDouble ? FilterPhase::Zero : n.phase;
    add_select(form, "filter.notch_phase", "Phase", notchPhases, std::string(filter_phase_name(notchPhase)), kNotch, phase_meaning(notchPhase, iirNotch));

    // Without a band the design and its phase shape nothing, without lines the notch's settings neither: they say so
    std::vector<std::pair<std::string, std::string>> unavailable;
    for (const SettingField& field : form.fields()) {
        if (field.kind == SettingField::Kind::Info) {
            continue;
        }
        if (type == "none" && (field.group == kDesign || field.key == "filter.phase")) {
            unavailable.emplace_back(field.key, "Choose a band first: the design shapes the band filter");
        } else if (filter.notch.empty() && field.key.starts_with("filter.notch_")) {
            unavailable.emplace_back(field.key, "Enter the lines to remove first");
        }
    }
    for (const auto& [key, reason] : unavailable) {
        form.set_enabled(key, false, reason);
    }

    // Characteristics, computed from the designed filters
    if (!error.empty()) {
        add_row(form, "filter.error", "Not applied", error, error, SettingField::Tone::Negative);
    }
    if (!open) {
        add_row(form, "filter.closed", "Characteristics", "Open a recording", "The design depends on the sampling rate of the recording.");
        return;
    }
    if (!designed) {
        add_row(form, "filter.problem", "Not realisable", designed.error().what(), designed.error().what(), SettingField::Tone::Negative);
        return;
    }
    add_row(form, "filter.sfreq", "Nyquist", std::format("{:.3f} Hz", nyquist), std::format("Half the sampling rate of {:.3f} Hz: the highest frequency of the data.", sfreq));
    if (band) {
        add_characteristics(form, "filter.band_filter", "Band filter", *band);
    }
    if (designed->notch) {
        add_characteristics(form, "filter.notch_filter", "Notch filter", *designed->notch);
    }
    if (!band && !designed->notch) {
        add_row(form, "filter.none", "Characteristics", "Nothing is filtered", "No band and no notch.");
    }
}

//=============================================================================================================

// GCC 14 at -O3 takes the moved JSON temporaries (std::variant) built here for uninitialized (-Wmaybe-uninitialized),
// as in browse_commands.cpp; no other compiler does
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
std::optional<JSONObject> mne::filter_form_params(const std::string& key, const std::optional<SettingValue>& value, const BrowseSession& session)
{
    if (!key.starts_with("filter.") || !value) {
        return std::nullopt;
    }
    const std::string name = key.substr(7);
    // Automatic or given: a given value starts from the automatic one, so the design does not change
    if (const std::string* mode = std::get_if<std::string>(&*value); mode && (name.ends_with("_mode") || name == "transitions")) {
        const bool given = *mode == "given";
        const RawFilter& filter = session.filter();
        const Expected<RawFilterDesign> designed = session.is_open() ? design_raw_filter(session.sfreq(), filter, session.samples()) : Expected<RawFilterDesign>(RawFilterDesign{});
        const DesignedFilter* band = designed && designed->band ? &*designed->band : nullptr;
        if (name == "transitions") {
            if (!given) {
                return JSONObject{{"l_trans_bandwidth", 0.0}, {"h_trans_bandwidth", 0.0}};
            }
            JSONObject params;
            if (band && filter.highpass > 0.0 && filter.design.l_trans_bandwidth <= 0.0) {
                params.insert("l_trans_bandwidth", band->l_trans_bandwidth);
            }
            if (band && filter.lowpass > 0.0 && filter.design.h_trans_bandwidth <= 0.0) {
                params.insert("h_trans_bandwidth", band->h_trans_bandwidth);
            }
            return params;
        }
        if (name == "length_mode") {
            return JSONObject{{"length", given && band && band->is_fir() ? static_cast<double>(band->fir.size()) : 0.0}};
        }
        if (name == "order_mode") {
            return JSONObject{{"order", given ? static_cast<double>(band && !band->is_fir() ? band->order : 4) : 0.0}};
        }
        if (name == "notch_width_mode") {
            const double width = filter.notch.empty() ? 0.3 : filter.notch.front() / 200.0;
            return JSONObject{{"notch_width", given ? width : 0.0}};
        }
        return std::nullopt;
    }
    const double* number = std::get_if<double>(&*value);
    const int* integer = std::get_if<int>(&*value);
    const std::string* text = std::get_if<std::string>(&*value);
    const bool* flag = std::get_if<bool>(&*value);
    const std::optional<double> numeric = number ? std::optional<double>(*number) : (integer ? std::optional<double>(*integer) : std::nullopt);
    if (name == "active" && flag) {
        return JSONObject{{"active", *flag}};
    }
    if (name == "notch" && text) {
        std::string cleaned = *text;
        std::ranges::replace(cleaned, ',', ' ');
        std::istringstream in(cleaned);
        JSONArray lines;
        double f = 0.0;
        while (in >> f) {
            lines.append(f);
        }
        return JSONObject{{"notch", lines}};
    }
    if (name == "stop_lower" && numeric) {
        return JSONObject{{"lowpass", *numeric}};
    }
    if (name == "stop_upper" && numeric) {
        return JSONObject{{"highpass", *numeric}};
    }
    for (const char* choice : {"band", "family", "fir_design", "window", "phase", "notch_method", "notch_phase"}) {
        if (name == choice && text) {
            return JSONObject{{name, *text}};
        }
    }
    for (const char* parameter : {"highpass", "lowpass", "l_trans_bandwidth", "h_trans_bandwidth", "kaiser_beta", "length", "passband_ripple", "stopband_attenuation",
                                  "order", "notch_width", "notch_trans_bandwidth", "notch_quality"}) {
        if (name == parameter && numeric) {
            return JSONObject{{name, *numeric}};
        }
    }
    return std::nullopt;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
