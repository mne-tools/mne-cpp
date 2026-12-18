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
        {FilterFamily::FirWindow, "FIR, window method"}, {FilterFamily::FirEquiripple, "FIR, equiripple (Parks-McClellan)"}, {FilterFamily::Butterworth, "IIR Butterworth"}, {FilterFamily::ChebyshevI, "IIR Chebyshev type I"}, {FilterFamily::ChebyshevII, "IIR Chebyshev type II"}, {FilterFamily::Elliptic, "IIR elliptic (Cauer)"}, {FilterFamily::Bessel, "IIR Bessel-Thomson"}};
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
            return "IIR with maximally flat group delay (scipy.signal.bessel, norm \"phase\"): the least waveform distortion of the causal "
                   "IIRs, the slowest roll-off; the edge matches the phase of a Butterworth.";
    }
    return {};
}

const std::vector<std::pair<FilterPhase, const char*>>& fir_phases()
{
    static const std::vector<std::pair<FilterPhase, const char*>> list{{FilterPhase::Zero, "Zero phase (non-causal)"},
                                                                       {FilterPhase::ZeroDouble, "Zero phase, forward and backward"},
                                                                       {FilterPhase::Linear, "Linear phase (causal, delayed)"},
                                                                       {FilterPhase::Minimum, "Minimum phase (causal)"},
                                                                       {FilterPhase::MinimumHalf, "Minimum phase, half (causal)"}};
    return list;
}

const std::vector<std::pair<FilterPhase, const char*>>& iir_phases()
{
    static const std::vector<std::pair<FilterPhase, const char*>> list{{FilterPhase::Zero, "Forward-backward (zero phase)"},
                                                                       {FilterPhase::Forward, "Forward only (causal)"}};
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
            return {};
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

std::string attenuation_text(double db)
{
    return db > 300.0 ? std::string("> 300 dB (zeros of the response)") : std::format("{:.2f} dB at least", db);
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

void add_status(SettingsForm& form, const std::string& key, const std::string& label, const std::string& text, SettingField::Tone tone = SettingField::Tone::Normal)
{
    SettingField field;
    field.key = key;
    field.kind = SettingField::Kind::Info;
    field.label = label;
    field.default_value = text;
    field.group = kCharacteristics;
    field.tone = tone;
    field.persistent = false;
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

/** The characteristics of one designed filter as rows of the form. */
void add_characteristics(SettingsForm& form, const std::string& prefix, const std::string& title, const DesignedFilter& f)
{
    const FilterCharacteristics c = filter_characteristics(f);
    add_status(form, prefix + ".design", title, describe_filter(f));
    add_status(form, prefix + ".passband", "Pass band", bands_text(f.passbands));
    add_status(form, prefix + ".stopband", "Stop band", bands_text(f.stopbands));
    add_status(form, prefix + ".cutoff3", "-3 dB at", list_text(c.cutoff_3db));
    add_status(form, prefix + ".cutoff6", "-6 dB at", list_text(c.cutoff_6db));
    add_status(form, prefix + ".ripple", "Pass-band ripple", std::format("{:.4g} dB peak to peak, {:.4g} dB from 0 dB at most", c.passband_ripple, c.passband_deviation));
    if (f.notch) {
        std::string atLines;
        for (std::size_t i = 0; i < f.notch_freqs.size() && i < c.notch_attenuation.size(); ++i) {
            atLines += (atLines.empty() ? "" : "; ") + std::format("{:g} Hz: {}", f.notch_freqs[i], c.notch_attenuation[i] > 300.0 ? std::string("> 300 dB") : std::format("{:.1f} dB", c.notch_attenuation[i]));
        }
        add_status(form, prefix + ".attenuation", "Attenuation at the lines", atLines);
    } else {
        add_status(form, prefix + ".attenuation", "Stop-band attenuation", attenuation_text(c.stopband_attenuation));
    }
    if (f.is_fir()) {
        add_status(form, prefix + ".length", "Length",
                   f.phase == FilterPhase::ZeroDouble ? std::format("{} taps = {:.3f} s, applied twice ({} taps as applied)", f.fir.size(), static_cast<double>(f.fir.size()) / f.sfreq, c.taps)
                                                      : std::format("{} taps = {:.3f} s", c.taps, c.length));
    } else {
        add_status(form, prefix + ".order", "Order",
                   f.notch ? std::format("{} poles in {} second-order sections; effective order {} as applied", c.poles, c.sections, c.effective_order)
                           : std::format("N = {}: {} poles in {} second-order sections; effective order {} as applied", c.order, c.poles, c.sections, c.effective_order));
    }
    const double ms = 1000.0 / f.sfreq;
    std::string delay;
    if (c.zero_phase) {
        delay = "none: zero phase, non-causal (the output depends on later samples)";
    } else if (c.linear_phase) {
        delay = std::format("{:g} samples = {:.4g} ms at every frequency (causal)", c.delay_min, c.delay_min * ms);
    } else {
        delay = std::format("{:.4g}\xE2\x80\x93{:.4g} samples = {:.4g}\xE2\x80\x93{:.4g} ms over the pass band (causal, depends on frequency)", c.delay_min, c.delay_max,
                            c.delay_min * ms, c.delay_max * ms);
    }
    add_status(form, prefix + ".delay", "Group delay", delay);
    if (!f.is_fir()) {
        add_status(form, prefix + ".stability", "Stability", std::format("largest pole radius {:.6f}: {}", c.max_pole_radius, c.stable ? "stable" : "unstable"),
                   c.stable ? SettingField::Tone::Positive : SettingField::Tone::Negative);
        add_status(form, prefix + ".ringing", "Ringing", std::format("{} samples = {:.3f} s until 0.1 % of the peak (the padding of forward-backward)", c.ringing, c.length));
    }
    int index = 0;
    for (const std::string& warning : f.warnings) {
        add_status(form, std::format("{}.warning.{}", prefix, index++), "Warning", warning, SettingField::Tone::Warning);
    }
}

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
    if (type == "lowpass" || type == "bandpass") {
        add_number(form, "filter.lowpass", type == "bandpass" ? "Upper edge" : "Edge", filter.lowpass, 0.01, edgeMax, 0.5, 2, "Hz", kBand,
                   "Low-pass edge (MNE-Python's h_freq)." + edgeMeaning);
    }
    if (type == "highpass" || type == "bandpass") {
        add_number(form, "filter.highpass", type == "bandpass" ? "Lower edge" : "Edge", filter.highpass, 0.01, edgeMax, 0.1, 2, "Hz", kBand,
                   "High-pass edge (MNE-Python's l_freq)." + edgeMeaning);
    }
    if (type == "bandstop") {
        add_number(form, "filter.stop_lower", "Lower edge", filter.lowpass, 0.01, edgeMax, 0.5, 2, "Hz", kBand,
                   "Passes below this edge (MNE-Python's h_freq of a band-stop)." + edgeMeaning);
        add_number(form, "filter.stop_upper", "Upper edge", filter.highpass, 0.01, edgeMax, 0.5, 2, "Hz", kBand,
                   "Passes above this edge (MNE-Python's l_freq of a band-stop)." + edgeMeaning);
    }
    const bool transitionsDesign = !iir || d.order == 0;
    const std::string role = transitionsDesign ? std::string("Width of the transition band") : std::string("For an IIR filter of given order only where the stop band is measured: width");
    const auto transition = [&](const std::string& key, const std::string& label, double value, double resolved, const std::string& rule) {
        add_number(form, key, label + (value > 0.0 ? std::string() : std::format(" (auto {:.3g} Hz)", resolved)), value, 0.0, edgeMax, 0.1, 2, "Hz", kBand,
                   std::format("{}; 0 for automatic, {} = {:.4g} Hz now.", role, rule, resolved));
    };
    if (type == "lowpass" || type == "bandpass") {
        transition("filter.h_trans_bandwidth", type == "bandpass" ? "Transition above upper edge" : "Transition", d.h_trans_bandwidth,
                   band ? band->h_trans_bandwidth : 0.0, "MNE-Python's min(max(0.25 f, 2 Hz), Nyquist - f)");
    }
    if (type == "highpass" || type == "bandpass") {
        transition("filter.l_trans_bandwidth", type == "bandpass" ? "Transition below lower edge" : "Transition", d.l_trans_bandwidth,
                   band ? band->l_trans_bandwidth : 0.0, "MNE-Python's min(max(0.25 f, 2 Hz), f)");
    }
    if (type == "bandstop") {
        transition("filter.h_trans_bandwidth", "Transition above lower edge", d.h_trans_bandwidth, band ? band->h_trans_bandwidth : 0.0,
                   "MNE-Python's min(max(0.25 f, 2 Hz), f)");
        transition("filter.l_trans_bandwidth", "Transition below upper edge", d.l_trans_bandwidth, band ? band->l_trans_bandwidth : 0.0,
                   "MNE-Python's min(max(0.25 f, 2 Hz), Nyquist - f)");
    }

    // Design: the family and only its parameters
    std::vector<SettingChoice> familyChoices;
    for (const auto& [family, label] : families()) {
        familyChoices.push_back({std::string(filter_family_name(family)), label});
    }
    add_select(form, "filter.family", "Family", familyChoices, std::string(filter_family_name(d.family)), kDesign, family_meaning(d.family));
    form.add_info("filter.family_info", "Meaning", family_meaning(d.family), kDesign);
    if (d.family == FilterFamily::FirWindow) {
        add_select(form, "filter.fir_design", "Method", {{"firwin", "firwin (windowed sinc)"}, {"firwin2", "firwin2 (frequency sampling)"}},
                   d.fir_design == FirDesign::Firwin ? "firwin" : "firwin2", kDesign,
                   "MNE-Python's fir_design: firwin sums one windowed-sinc low-pass per transition, each as long as its transition needs; firwin2 samples the "
                   "piecewise-linear gain and windows the result (twice the automatic length).");
        add_select(form, "filter.window", "Window",
                   {{"hamming", "Hamming (0.0194 dB ripple, 53 dB)"}, {"hann", "Hann (0.0546 dB ripple, 44 dB)"}, {"blackman", "Blackman (0.0017 dB ripple, 74 dB)"}, {"kaiser", "Kaiser (beta)"}},
                   std::string(filter_window_name(d.window)), kDesign,
                   "The window sets ripple and attenuation; the transition width follows from the length: N = L fs / transition, L = 3.1 (Hann), "
                   "3.3 (Hamming), 5.0 (Blackman), (A - 7.95) / 14.36 (Kaiser).");
        if (d.window == FilterWindow::Kaiser) {
            add_number(form, "filter.kaiser_beta", "Kaiser beta", d.kaiser_beta, 0.0, 20.0, 0.1, 2, "", kDesign,
                       std::format("Shape of the Kaiser window: stop-band attenuation A = {:.1f} dB (beta = 0.1102 (A - 8.7) above 50 dB, Kaiser 1974).",
                                   kaiser_attenuation(d.kaiser_beta)));
        }
    }
    if (d.family == FilterFamily::FirEquiripple) {
        add_number(form, "filter.passband_ripple", "Pass-band ripple", d.passband_ripple, 0.001, 6.0, 0.01, 3, "dB", kDesign,
                   "Target ripple in the pass band, peak to peak: delta_p = (10^(rp/20) - 1) / (10^(rp/20) + 1).");
        add_number(form, "filter.stopband_attenuation", "Stop-band attenuation", d.stopband_attenuation, 10.0, 150.0, 1.0, 1, "dB", kDesign,
                   "Target attenuation of the stop band: delta_s = 10^(-As/20); the stop band is weighted delta_p / delta_s.");
    }
    if (d.family == FilterFamily::FirWindow || d.family == FilterFamily::FirEquiripple) {
        const std::string rule = d.family == FilterFamily::FirWindow ? "MNE-Python's L fs / narrowest transition, made odd"
                                                                     : "Kaiser's estimate (-10 log10(delta_p delta_s) - 13) / (2.324 delta_omega) + 1, made odd";
        const std::string now = band && band->is_fir() ? std::format(" (auto: {} taps = {:.3f} s)", band->fir.size(), static_cast<double>(band->fir.size()) / sfreq) : std::string();
        add_integer(form, "filter.length", "Length" + (d.length > 0 ? std::string() : now), d.length, 0, 1000000, "taps", kDesign,
                    std::format("Number of taps; 0 for automatic: {}.", rule));
    }
    if (iir) {
        add_integer(form, "filter.order", d.order > 0 ? std::string("Order") : std::format("Order (least: {})", band ? band->order : 0), d.order, 0, 30, "", kDesign,
                    "The order N of the prototype (2 N poles for a band-pass or band-stop); 0 for the least order meeting the pass-band loss and stop-band "
                    "attenuation below at the edges and transitions (scipy.signal.buttord, cheb1ord, cheb2ord, ellipord).");
        const bool automatic = d.order == 0;
        if (automatic || d.family == FilterFamily::ChebyshevI || d.family == FilterFamily::Elliptic) {
            add_number(form, "filter.passband_ripple", automatic ? "Pass-band loss (gpass)" : "Pass-band ripple (rp)", d.passband_ripple, 0.001, 6.0, 0.01, 3, "dB", kDesign,
                       automatic ? "The most loss in the pass band of one pass (gpass); forward-backward doubles it in dB."
                                 : "Ripple of the pass band of one pass (rp); forward-backward doubles it in dB.");
        }
        if (automatic || d.family == FilterFamily::ChebyshevII || d.family == FilterFamily::Elliptic) {
            add_number(form, "filter.stopband_attenuation", automatic ? "Stop-band attenuation (gstop)" : "Stop-band attenuation (rs)", d.stopband_attenuation, 1.0, 150.0, 1.0,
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
    form.add_info("filter.phase_info", "Meaning", phase_meaning(shownPhase, iir), kApplication);
    form.add_bool("filter.active", "Filter on", filter.active, kApplication);

    // Notch
    std::string lines;
    for (const double f : filter.notch) {
        lines += (lines.empty() ? "" : ", ") + std::format("{:g}", f);
    }
    SettingField lineField;
    lineField.key = "filter.notch";
    lineField.kind = SettingField::Kind::Text;
    lineField.label = "Line frequencies (Hz)";
    lineField.tooltip = "The frequencies to remove, e.g. 60, 120, 180 (the line frequency and its harmonics); empty for no notch.";
    lineField.default_value = lines;
    lineField.commit = SettingField::Commit::WhenFinished;
    lineField.group = kNotch;
    form.add(std::move(lineField));
    const NotchDesign& n = filter.notch_design;
    const bool iirNotch = n.method == NotchMethod::IirNotch;
    add_select(form, "filter.notch_method", "Method", {{"fir", "FIR band-stop (notch_filter)"}, {"iir", "IIR notch (iirnotch)"}}, iirNotch ? "iir" : "fir", kNotch,
               "fir: the band-stop of mne.filter.notch_filter around every line (firwin, Hamming window); iir: one second-order notch per line, "
               "scipy.signal.iirnotch(f, Q) (zeros on the unit circle at f).");
    if (iirNotch) {
        add_number(form, "filter.notch_quality", "Quality factor Q", n.quality, 1.0, 200.0, 1.0, 1, "", kNotch,
                   "Q = f / bandwidth: the -3 dB band of one pass is f / Q wide (narrower for forward-backward).");
    } else {
        add_number(form, "filter.notch_width", "Stop-band width" + std::string(n.notch_width > 0.0 ? "" : " (auto f/200)"), n.notch_width, 0.0, 20.0, 0.05, 2, "Hz", kNotch,
                   "Width of each stop band (MNE-Python's notch_widths); 0 for f / 200.");
        add_number(form, "filter.notch_trans_bandwidth", "Transition bandwidth", n.trans_bandwidth, 0.05, 20.0, 0.05, 2, "Hz", kNotch,
                   "Both transition bands together (MNE-Python's trans_bandwidth): half on each side of every stop band; sets the automatic length 3.3 / "
                   "(trans_bandwidth / 2) s.");
    }
    std::vector<SettingChoice> notchPhases;
    for (const auto& [phase, label] : iirNotch ? iir_phases() : fir_phases()) {
        notchPhases.push_back({std::string(filter_phase_name(phase)), label});
    }
    const FilterPhase notchPhase = iirNotch && n.phase == FilterPhase::ZeroDouble ? FilterPhase::Zero : n.phase;
    add_select(form, "filter.notch_phase", "Phase", notchPhases, std::string(filter_phase_name(notchPhase)), kNotch, phase_meaning(notchPhase, iirNotch));

    // Characteristics, computed from the designed filters
    if (!error.empty()) {
        add_status(form, "filter.error", "Not applied", error, SettingField::Tone::Negative);
    }
    if (!open) {
        add_status(form, "filter.closed", "Characteristics", "Open a recording: the design depends on its sampling rate.");
        return;
    }
    if (!designed) {
        add_status(form, "filter.problem", "Cannot be realised", designed.error().what(), SettingField::Tone::Negative);
        return;
    }
    add_status(form, "filter.sfreq", "Sampling rate", std::format("{:.3f} Hz (Nyquist {:.3f} Hz)", sfreq, nyquist));
    if (band) {
        add_characteristics(form, "filter.band_filter", "Band filter", *band);
    }
    if (designed->notch) {
        add_characteristics(form, "filter.notch_filter", "Notch filter", *designed->notch);
    }
    if (!band && !designed->notch) {
        add_status(form, "filter.none", "Characteristics", "No band and no notch: nothing is filtered.");
    }
}

//=============================================================================================================

std::optional<JSONObject> mne::filter_form_params(const std::string& key, const std::optional<SettingValue>& value)
{
    if (!key.starts_with("filter.") || !value) {
        return std::nullopt;
    }
    const std::string name = key.substr(7);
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
