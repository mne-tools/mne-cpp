//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_filter.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The filter of raw data in memory, as raw.filter() followed by raw.notch_filter().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "raw_filter.h"
#include "filter/filter_design.h"

#include <mne/base/json.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <span>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<RawFilterDesign> mne::design_raw_filter(double sfreq, const RawFilter& filter, std::ptrdiff_t samples)
{
    if (!std::isfinite(sfreq) || sfreq <= 0.0 || !std::isfinite(filter.highpass) || !std::isfinite(filter.lowpass)) {
        return fail(ErrorCode::InvalidArgument, "the sampling frequency must be finite and positive and the filter edges must be finite");
    }
    if (filter.highpass < 0.0 || filter.lowpass < 0.0) {
        return fail(ErrorCode::InvalidArgument, "the filter edges must not be negative");
    }
    RawFilterDesign out;
    if (filter.highpass > 0.0 || filter.lowpass > 0.0) {
        Expected<DesignedFilter> band = create_filter(sfreq, filter.highpass, filter.lowpass, filter.design, samples);
        if (!band) {
            return std::unexpected(band.error());
        }
        out.band = std::move(*band);
    }
    if (!filter.notch.empty()) {
        Expected<DesignedFilter> notch = create_notch_filter(sfreq, filter.notch, filter.notch_design, samples);
        if (!notch) {
            return std::unexpected(notch.error());
        }
        out.notch = std::move(*notch);
    }
    return out;
}

//=============================================================================================================

Matrix<double> mne::filter_raw(MatrixView<const double> data, double sfreq, const RawFilter& filter)
{
    const auto designed = design_raw_filter(sfreq, filter, static_cast<std::ptrdiff_t>(data.extent(1)));
    if (designed && designed->band) {
        auto out = apply_filter(*designed->band, data);
        if (designed->notch) {
            return apply_filter(*designed->notch, out);
        }
        return out;
    }
    if (designed && designed->notch) {
        return apply_filter(*designed->notch, data);
    }
    Matrix<double> out(data.extent(0), data.extent(1));
    if (out.size() != 0) {
        std::copy_n(data.data_handle(), data.size(), out.data_handle());
    }
    return out;
}

//=============================================================================================================

Expected<RawFilterDesign> mne::filter_raw_in_place(MatrixView<double> data, double sfreq, const RawFilter& filter, std::span<const int> picks)
{
    auto design = design_raw_filter(sfreq, filter, static_cast<std::ptrdiff_t>(data.extent(1)));
    if (!design || picks.empty()) {
        return design;
    }
    std::vector<bool> selected(data.extent(0));
    for (const int pick : picks) {
        if (pick < 0 || static_cast<std::size_t>(pick) >= selected.size() || selected[pick]) {
            return fail(ErrorCode::InvalidArgument, "channel index {} is out of range or repeated", pick);
        }
        selected[pick] = true;
    }
    if (!design->band && !design->notch) {
        return design;
    }
    Matrix<double> block(picks.size(), data.extent(1));
    for (std::size_t t = 0; t < data.extent(1); ++t) {
        for (std::size_t k = 0; k < picks.size(); ++k) {
            block[k, t] = data[static_cast<std::size_t>(picks[k]), t];
        }
    }
    if (design->band) {
        block = apply_filter(*design->band, block);
    }
    if (design->notch) {
        block = apply_filter(*design->notch, block);
    }
    for (std::size_t t = 0; t < data.extent(1); ++t) {
        for (std::size_t k = 0; k < picks.size(); ++k) {
            data[static_cast<std::size_t>(picks[k]), t] = block[k, t];
        }
    }
    return design;
}

//=============================================================================================================

int mne::raw_filter_margin(double sfreq, const RawFilter& filter)
{
    Expected<RawFilterDesign> designed = design_raw_filter(sfreq, filter);
    if (!designed) {
        return 0;
    }
    int margin = 0;
    for (const std::optional<DesignedFilter>& f : {designed->band, designed->notch}) {
        if (!f) {
            continue;
        }
        if (f->is_fir()) {
            margin += static_cast<int>(f->phase == FilterPhase::ZeroDouble ? 2 * f->fir.size() : f->fir.size());
        } else {
            margin += 3 * f->padlen;
        }
    }
    return margin;
}

//=============================================================================================================

std::string mne::raw_filter_problem(double sfreq, const RawFilter& filter)
{
    Expected<RawFilterDesign> designed = design_raw_filter(sfreq, filter);
    return designed ? std::string() : std::string(designed.error().what());
}

//=============================================================================================================

JSONObject mne::raw_filter_json(const RawFilter& filter)
{
    JSONArray notch;
    for (const double f : filter.notch) {
        notch.append(f);
    }
    const FilterDesign& d = filter.design;
    const NotchDesign& n = filter.notch_design;
    return JSONObject{{"highpass", filter.highpass},
                      {"lowpass", filter.lowpass},
                      {"notch", notch},
                      {"active", filter.active},
                      {"design", JSONObject{{"family", std::string(filter_family_name(d.family))}, {"phase", std::string(filter_phase_name(d.phase))}, {"fir_design", d.fir_design == FirDesign::Firwin ? "firwin" : "firwin2"}, {"window", std::string(filter_window_name(d.window))}, {"kaiser_beta", d.kaiser_beta}, {"length", d.length}, {"l_trans_bandwidth", d.l_trans_bandwidth}, {"h_trans_bandwidth", d.h_trans_bandwidth}, {"passband_ripple", d.passband_ripple}, {"stopband_attenuation", d.stopband_attenuation}, {"order", d.order}}},
                      {"notch_design", JSONObject{{"method", std::string(notch_method_name(n.method))}, {"notch_width", n.notch_width}, {"trans_bandwidth", n.trans_bandwidth}, {"length", n.length}, {"quality", n.quality}, {"phase", std::string(filter_phase_name(n.phase))}}}};
}

//=============================================================================================================

Expected<RawFilter> mne::raw_filter_from_json(const JSONValue& json, const RawFilter& base)
{
    RawFilter out = base;
    out.highpass = json["highpass"].to_double(out.highpass);
    out.lowpass = json["lowpass"].to_double(out.lowpass);
    if (json["notch"].is_array()) {
        out.notch.clear();
        for (const JSONValue& f : json["notch"].to_array()) {
            if (f.to_double() > 0.0) {
                out.notch.push_back(f.to_double());
            }
        }
    }
    if (json["active"].is_bool()) {
        out.active = json["active"].to_bool();
    }
    const JSONValue& d = json["design"];
    FilterDesign& design = out.design;
    if (d["family"].is_string()) {
        const std::optional<FilterFamily> family = filter_family_of(d["family"].to_std_string());
        if (!family) {
            return fail(ErrorCode::InvalidArgument, "unknown filter family \"{}\": fir_window, fir_equiripple, butter, cheby1, cheby2, ellip or bessel",
                        d["family"].to_std_string());
        }
        design.family = *family;
    }
    if (d["phase"].is_string()) {
        const std::optional<FilterPhase> phase = filter_phase_of(d["phase"].to_std_string());
        if (!phase) {
            return fail(ErrorCode::InvalidArgument, "unknown phase \"{}\": zero, zero-double, linear, minimum, minimum-half or forward",
                        d["phase"].to_std_string());
        }
        design.phase = *phase;
    }
    if (d["fir_design"].is_string()) {
        const std::string name = d["fir_design"].to_std_string();
        if (name != "firwin" && name != "firwin2") {
            return fail(ErrorCode::InvalidArgument, "unknown FIR design \"{}\": firwin or firwin2", name);
        }
        design.fir_design = name == "firwin" ? FirDesign::Firwin : FirDesign::Firwin2;
    }
    if (d["window"].is_string()) {
        const std::optional<FilterWindow> window = filter_window_of(d["window"].to_std_string());
        if (!window) {
            return fail(ErrorCode::InvalidArgument, "unknown window \"{}\": hamming, hann, blackman or kaiser", d["window"].to_std_string());
        }
        design.window = *window;
    }
    design.kaiser_beta = d["kaiser_beta"].to_double(design.kaiser_beta);
    design.length = static_cast<int>(d["length"].to_double(design.length));
    design.l_trans_bandwidth = d["l_trans_bandwidth"].to_double(design.l_trans_bandwidth);
    design.h_trans_bandwidth = d["h_trans_bandwidth"].to_double(design.h_trans_bandwidth);
    design.passband_ripple = d["passband_ripple"].to_double(design.passband_ripple);
    design.stopband_attenuation = d["stopband_attenuation"].to_double(design.stopband_attenuation);
    design.order = static_cast<int>(d["order"].to_double(design.order));
    const JSONValue& n = json["notch_design"];
    NotchDesign& notch = out.notch_design;
    if (n["method"].is_string()) {
        const std::string name = n["method"].to_std_string();
        if (name != "fir" && name != "iir") {
            return fail(ErrorCode::InvalidArgument, "unknown notch method \"{}\": fir or iir", name);
        }
        notch.method = name == "fir" ? NotchMethod::Fir : NotchMethod::IirNotch;
    }
    notch.notch_width = n["notch_width"].to_double(notch.notch_width);
    notch.trans_bandwidth = n["trans_bandwidth"].to_double(notch.trans_bandwidth);
    notch.length = static_cast<int>(n["length"].to_double(notch.length));
    notch.quality = n["quality"].to_double(notch.quality);
    if (n["phase"].is_string()) {
        const std::optional<FilterPhase> phase = filter_phase_of(n["phase"].to_std_string());
        if (!phase) {
            return fail(ErrorCode::InvalidArgument, "unknown notch phase \"{}\"", n["phase"].to_std_string());
        }
        notch.phase = *phase;
    }
    return out;
}
