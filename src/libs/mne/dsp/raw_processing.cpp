//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     raw_processing.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Computations on raw data in memory, defined as their MNE-Python counterparts.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "raw_processing.h"
#include "filter/filter_design.h"
#include "filter/resample.h"

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/core/constants.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked.h>
#include <mne/core/info.h>
#include <mne/core/named_matrix.h>
#include <mne/core/projection.h>
#include <mne/stats/covariance_estimation.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** @return The type of channel @p k as mne.channel_type names it; empty for an unknown kind. */
std::string type_of(const Info& info, int k)
{
    try {
        return info.channel_type(k);
    } catch (const std::invalid_argument&) {
        return {};
    }
}

/** @return Whether a channel of @p type is a data channel (MEG without reference sensors, EEG, sEEG, ...). */
bool is_data_type(std::string_view type)
{
    static constexpr std::string_view kData[] = {"mag", "grad", "eeg", "csd", "seeg", "ecog", "dbs", "hbo", "hbr"};
    return std::ranges::find(kData, type) != std::end(kData) || type.starts_with("fnirs_");
}

/** Python's round() of a sample count: half to even. */
int round_samples(double value)
{
    return static_cast<int>(std::nearbyint(value));
}

/** The rejection of mne.Epochs: by channel type the rows that count (good channels) and the limits. */
struct Rejection
{
    std::vector<std::pair<std::vector<int>, double>> reject; /**< Rows of a type and its peak-to-peak maximum. */
    std::vector<std::pair<std::vector<int>, double>> flat;   /**< Rows of a type and its peak-to-peak minimum. */
};

/** @return The rejection over the rows @p rows of @p info (indices into the epoch rows), bad channels ignored. */
Rejection make_rejection(const Info& info,
                         const std::vector<int>& rows,
                         const std::map<std::string, double>& reject,
                         const std::map<std::string, double>& flat)
{
    Rejection rejection;
    const auto by_type = [&](const std::string& wanted) {
        std::vector<int> picked;
        for (int r = 0; r < std::ssize(rows); ++r) {
            const int k = rows[static_cast<std::size_t>(r)];
            if (type_of(info, k) == wanted && !info.isBad(info.ch_names[static_cast<std::size_t>(k)])) {
                picked.push_back(r);
            }
        }
        return picked;
    };
    for (const auto& [type, limit] : reject) {
        rejection.reject.emplace_back(by_type(type), limit);
    }
    for (const auto& [type, limit] : flat) {
        rejection.flat.emplace_back(by_type(type), limit);
    }
    return rejection;
}

/** @return Why @p epoch is rejected (the names of the offending channels); empty if it is good. */
std::string rejected(const MatrixXd& epoch, const Rejection& rejection, const Info& info, const std::vector<int>& rows)
{
    std::string reason;
    const auto check = [&](const std::vector<std::pair<std::vector<int>, double>>& limits, bool above) {
        for (const auto& [picked, limit] : limits) {
            for (const int r : picked) {
                const double ptp = epoch.row(r).maxCoeff() - epoch.row(r).minCoeff();
                if (above ? ptp > limit : ptp < limit) {
                    reason += (reason.empty() ? "" : ", ") + info.ch_names[static_cast<std::size_t>(rows[static_cast<std::size_t>(r)])];
                }
            }
        }
    };
    check(rejection.reject, true);
    check(rejection.flat, false);
    return reason;
}

/** @return The bad span the samples [start, stop) from the first sample overlap, as mne's _check_bad_segment; nullptr if none. */
const BadSpan* overlapping(const std::vector<BadSpan>& spans, int start, int stop, double sfreq)
{
    for (const BadSpan& span : spans) {
        if (span.onset < stop / sfreq && span.end > start / sfreq) {
            return &span;
        }
    }
    return nullptr;
}

/** @return The rows of @p info that are of a data type, good, and MEG without reference sensors, as Eigen indices. */
std::vector<int> rows_of_all(const Info& info)
{
    std::vector<int> rows(static_cast<std::size_t>(info.nchan));
    for (int k = 0; k < info.nchan; ++k) {
        rows[static_cast<std::size_t>(k)] = k;
    }
    return rows;
}

/** @return The indices of @p times within [tmin, tmax] by samples, as mne's _get_tslice; all for none. */
std::pair<Index, Index> time_slice(const RowVectorXd& times, double sfreq, std::optional<double> tmin, std::optional<double> tmax)
{
    Index first = 0;
    Index last = times.size() - 1;
    if (tmin) {
        const int bound = round_samples(*tmin * sfreq);
        while (first <= last && round_samples(times(first) * sfreq) < bound) {
            ++first;
        }
    }
    if (tmax) {
        const int bound = round_samples(*tmax * sfreq);
        while (last >= first && round_samples(times(last) * sfreq) > bound) {
            --last;
        }
    }
    return {first, last - first + 1};
}

/**
 * Cuts the epochs of the events @p samples from @p data over the rows @p rows, as mne.Epochs does, and hands each
 * good one to @p good.
 */
void for_each_epoch(const MatrixXd& data,
                    const Info& info,
                    int first_samp,
                    const std::vector<int>& samples,
                    int start_idx,
                    int n_times,
                    const std::vector<int>& rows,
                    const EpochParameters& parameters,
                    const MatrixXd* projector,
                    const std::vector<BadSpan>& bad_spans,
                    const std::function<void(int sample, const MatrixXd& epoch)>& good,
                    std::vector<std::pair<int, std::string>>& dropped)
{
    const double sfreq = info.sfreq;
    // The baseline of mne.baseline.rescale: from the first time >= bmin to the last time <= bmax
    Index baselineFirst = 0;
    Index baselineCount = 0;
    if (parameters.baseline) {
        RowVectorXd times(n_times);
        for (int i = 0; i < n_times; ++i) {
            times(i) = (start_idx + i) / sfreq;
        }
        const double bmin = parameters.baseline_min.value_or(times(0));
        const double bmax = parameters.baseline_max.value_or(times(n_times - 1));
        Index first = 0;
        while (first < n_times && times(first) < bmin) {
            ++first;
        }
        Index last = n_times - 1;
        while (last >= 0 && times(last) > bmax) {
            --last;
        }
        baselineFirst = first;
        baselineCount = std::max<Index>(0, last - first + 1);
    }
    const Rejection rejection = make_rejection(info, rows, parameters.reject, parameters.flat);
    const bool allRows = std::ssize(rows) == info.nchan;
    MatrixXd epoch(static_cast<Index>(rows.size()), n_times);
    for (const int sample : samples) {
        const int start = sample + start_idx - first_samp;
        if (start < 0 || start + n_times > data.cols()) {
            dropped.emplace_back(sample, "NO_DATA");
            continue;
        }
        if (const BadSpan* span = overlapping(bad_spans, start, start + n_times, sfreq)) {
            dropped.emplace_back(sample, span->description);
            continue;
        }
        if (allRows) {
            epoch = data.middleCols(start, n_times);
        } else {
            for (Index r = 0; r < epoch.rows(); ++r) {
                epoch.row(r) = data.row(rows[static_cast<std::size_t>(r)]).segment(start, n_times);
            }
        }
        if (baselineCount > 0) {
            const VectorXd mean = epoch.middleCols(baselineFirst, baselineCount).rowwise().mean();
            epoch.colwise() -= mean;
        }
        if (projector != nullptr) {
            epoch = (*projector * epoch).eval();
        }
        if (std::string reason = rejected(epoch, rejection, info, rows); !reason.empty()) {
            dropped.emplace_back(sample, std::move(reason));
            continue;
        }
        good(sample, epoch);
    }
}

/** @return The event samples of @p events with id @p id, in their order. */
std::vector<int> samples_of(const MatrixXi& events, int id)
{
    std::vector<int> samples;
    for (Index i = 0; i < events.rows(); ++i) {
        if (events.cols() >= 3 && events(i, 2) == id) {
            samples.push_back(events(i, 0));
        }
    }
    return samples;
}

/** @return The names of the rows @p picks. */
StringList names_of(const Info& info, const std::vector<int>& picks)
{
    StringList names;
    names.reserve(picks.size());
    for (const int k : picks) {
        names.push_back(info.ch_names[static_cast<std::size_t>(k)]);
    }
    return names;
}

/** @return A noise covariance of @p data over the channels @p names. */
Covariance make_covariance(MatrixXd data, StringList names, std::vector<Projection> projs, int nfree)
{
    Covariance cov;
    cov.kind = FIFFV_MNE_NOISE_COV;
    cov.diag = false;
    cov.dim = static_cast<std::int32_t>(data.rows());
    cov.names = std::move(names);
    cov.data = std::move(data);
    cov.projs = std::move(projs);
    cov.nfree = nfree;
    return cov;
}

/** @return The covariance of an estimate over the channels of @p info, its method and log-likelihood as MNE-Python's cov["method"] and cov["loglik"]. */
Covariance covariance_of(const CovarianceEstimate& estimate, const Info& info, std::vector<Projection> projs)
{
    Covariance cov = make_covariance(estimate.data, info.ch_names, std::move(projs), estimate.nfree);
    cov.method = std::string(covariance_method_name(estimate.method));
    cov.loglik = estimate.loglik;
    return cov;
}

/** @return The estimates of @p estimation (the empirical covariance for none) of the samples of the channels of @p info, best first. */
Expected<std::vector<CovarianceEstimate>> estimates_of(const MatrixXd& samples, const Info& info, const CovarianceEstimation* estimation)
{
    return estimate_covariance(samples, info, estimation != nullptr ? *estimation : CovarianceEstimation{});
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<int> mne::data_channel_picks(const Info& info, bool with_bads)
{
    std::vector<int> picks;
    for (int k = 0; k < info.nchan; ++k) {
        if (is_data_type(type_of(info, k)) && (with_bads || !info.isBad(info.ch_names[static_cast<std::size_t>(k)]))) {
            picks.push_back(k);
        }
    }
    return picks;
}

//=============================================================================================================

Expected<RawFilterDesign> mne::design_raw_filter(double sfreq, const RawFilter& filter, Index samples)
{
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

MatrixXd mne::filter_raw(const MatrixXd& data, double sfreq, const RawFilter& filter)
{
    Expected<RawFilterDesign> designed = design_raw_filter(sfreq, filter, data.cols());
    if (!designed) {
        return data;
    }
    MatrixXd out = data;
    if (designed->band) {
        out = apply_filter(*designed->band, out);
    }
    if (designed->notch) {
        out = apply_filter(*designed->notch, out);
    }
    return out;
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

//=============================================================================================================

MatrixXd mne::ssp_projector(const Info& info)
{
    MatrixXd projector;
    if (std::ranges::none_of(info.projs, [](const Projection& p) { return p.active; }) ||
        Projection::make_projector(info.projs, info.ch_names, projector, info.bads) == 0 || projector.rows() != info.nchan) {
        return MatrixXd::Identity(info.nchan, info.nchan);
    }
    return projector;
}

//=============================================================================================================

EpochGroup mne::cut_epochs(const MatrixXd& data,
                           const Info& info,
                           int first_samp,
                           const MatrixXi& events,
                           int event_id,
                           const EpochParameters& parameters,
                           const MatrixXd& projector,
                           const std::vector<BadSpan>& bad_spans,
                           bool keep)
{
    const double sfreq = info.sfreq;
    EpochGroup epochs;
    epochs.event_id = event_id;
    epochs.first = round_samples(parameters.tmin * sfreq);
    const int n_times = round_samples(parameters.tmax * sfreq) - epochs.first + 1;
    if (n_times <= 0) {
        return epochs;
    }
    epochs.times.resize(n_times);
    for (int i = 0; i < n_times; ++i) {
        epochs.times(i) = (epochs.first + i) / sfreq;
    }
    epochs.sum = MatrixXd::Zero(info.nchan, n_times);
    epochs.projected = parameters.proj;
    for_each_epoch(
        data, info, first_samp, samples_of(events, event_id), epochs.first, n_times, rows_of_all(info), parameters,
        parameters.proj ? &projector : nullptr, bad_spans,
        [&](int sample, const MatrixXd& epoch) {
            epochs.sum += epoch;
            epochs.events.push_back(sample);
            if (keep) {
                epochs.data.push_back(epoch);
            }
        },
        epochs.dropped);
    return epochs;
}

//=============================================================================================================

Evoked mne::average_epochs(const EpochGroup& epochs, const Info& info, const EpochParameters& parameters, const std::string& comment)
{
    const std::vector<int> picks = data_channel_picks(info, true);
    RowVectorXi sel(static_cast<Index>(picks.size()));
    for (Index i = 0; i < sel.size(); ++i) {
        sel(i) = picks[static_cast<std::size_t>(i)];
    }
    Evoked evoked;
    evoked.info = info.pick_info(sel);
    for (Projection& proj : evoked.info.projs) {
        proj.active = proj.active && epochs.projected;
    }
    evoked.nave = static_cast<std::int32_t>(epochs.events.size());
    evoked.aspect_kind = FIFFV_ASPECT_AVERAGE;
    evoked.first = epochs.first;
    evoked.last = epochs.first + static_cast<int>(epochs.times.size()) - 1;
    evoked.comment = comment;
    evoked.times = epochs.times.cast<float>();
    evoked.data = MatrixXd::Zero(sel.size(), epochs.times.size());
    if (evoked.nave > 0) {
        for (Index i = 0; i < sel.size(); ++i) {
            evoked.data.row(i) = epochs.sum.row(sel(i)) / static_cast<double>(evoked.nave);
        }
    }
    if (parameters.baseline && epochs.times.size() > 0) {
        evoked.baseline = {static_cast<float>(parameters.baseline_min.value_or(epochs.times(0))),
                           static_cast<float>(parameters.baseline_max.value_or(epochs.times(epochs.times.size() - 1)))};
    }
    return evoked;
}

//=============================================================================================================

Expected<Covariance> mne::epochs_covariance(const MatrixXd& data,
                                            const Info& info,
                                            int first_samp,
                                            const MatrixXi& events,
                                            const std::vector<int>& event_ids,
                                            const EpochParameters& parameters,
                                            const MatrixXd& projector,
                                            const std::vector<BadSpan>& bad_spans,
                                            std::optional<double> tmin,
                                            std::optional<double> tmax,
                                            const CovarianceEstimation* estimation,
                                            int* epochs,
                                            std::vector<CovarianceEstimate>* estimates)
{
    const double sfreq = info.sfreq;
    const int start_idx = round_samples(parameters.tmin * sfreq);
    const int n_times = round_samples(parameters.tmax * sfreq) - start_idx + 1;
    if (epochs != nullptr) {
        *epochs = 0;
    }
    if (n_times <= 0) {
        return fail(ErrorCode::InvalidArgument, "the epochs end before they start");
    }
    RowVectorXd times(n_times);
    for (int i = 0; i < n_times; ++i) {
        times(i) = (start_idx + i) / sfreq;
    }
    const auto [sliceFirst, sliceCount] = time_slice(times, sfreq, tmin, tmax);
    const std::vector<int> picks = data_channel_picks(info, false);
    const Index n = static_cast<Index>(picks.size());
    if (sliceCount <= 0 || n == 0) {
        return fail(ErrorCode::NotFound, "no sample of a good data channel in the covariance window");
    }
    // The windows of the good epochs one after the other, each event id after the other, as mne.compute_covariance
    std::vector<MatrixXd> windows;
    std::vector<std::pair<int, std::string>> dropped;
    for (const int id : event_ids) {
        for_each_epoch(
            data, info, first_samp, samples_of(events, id), start_idx, n_times, rows_of_all(info), parameters,
            parameters.proj ? &projector : nullptr, bad_spans,
            [&](int, const MatrixXd& epoch) {
                MatrixXd& x = windows.emplace_back(n, sliceCount);
                for (Index i = 0; i < n; ++i) {
                    x.row(i) = epoch.row(picks[static_cast<std::size_t>(i)]).segment(sliceFirst, sliceCount);
                }
            },
            dropped);
    }
    if (epochs != nullptr) {
        *epochs = static_cast<int>(windows.size());
    }
    const Index samples = static_cast<Index>(windows.size()) * sliceCount;
    if (samples < 2) {
        return fail(ErrorCode::NotFound, "{} sample(s) of good epochs; a covariance needs two", samples);
    }
    MatrixXd x(n, samples);
    for (std::size_t w = 0; w < windows.size(); ++w) {
        x.middleCols(static_cast<Index>(w) * sliceCount, sliceCount) = windows[w];
    }
    windows.clear();
    std::vector<Projection> projs = info.projs;
    for (Projection& proj : projs) {
        proj.active = proj.active && parameters.proj;
    }
    RowVectorXi sel(n);
    for (Index i = 0; i < n; ++i) {
        sel(i) = picks[static_cast<std::size_t>(i)];
    }
    Info picked = info.pick_info(sel);
    picked.projs = projs;
    Expected<std::vector<CovarianceEstimate>> estimated = estimates_of(x, picked, estimation);
    if (!estimated) {
        return std::unexpected(estimated.error());
    }
    Covariance best = covariance_of(estimated->front(), picked, std::move(projs));
    if (estimates != nullptr) {
        *estimates = std::move(*estimated);
    }
    return best;
}

//=============================================================================================================

Expected<Covariance> mne::raw_covariance(const MatrixXd& data,
                                         const Info& info,
                                         int first_samp,
                                         double tmin,
                                         std::optional<double> tmax,
                                         double tstep,
                                         const std::map<std::string, double>& reject,
                                         const std::map<std::string, double>& flat,
                                         const std::vector<BadSpan>& bad_spans,
                                         const CovarianceEstimation* estimation,
                                         int* segments,
                                         std::vector<CovarianceEstimate>* estimates)
{
    const double sfreq = info.sfreq;
    const int last_samp = first_samp + static_cast<int>(data.cols()) - 1;
    // mne.compute_raw_covariance: tmax defaults to the end of the data, segments of tstep - 1/sfreq inclusive
    const double end = tmax.value_or(static_cast<double>(data.cols()) / sfreq);
    const MatrixXi events = fixed_length_events(first_samp, last_samp, sfreq, 1, tmin, end, tstep);
    const int n_times = round_samples((tstep - 1.0 / sfreq) * sfreq) + 1;
    EpochParameters parameters;
    parameters.tmin = 0.0;
    parameters.baseline = false;
    parameters.reject = reject;
    parameters.flat = flat;
    parameters.proj = false;
    const std::vector<int> picks = data_channel_picks(info, false);
    const Index n = static_cast<Index>(picks.size());
    if (segments != nullptr) {
        *segments = 0;
    }
    if (n == 0 || n_times <= 0) {
        return fail(ErrorCode::NotFound, "no good data channel or an empty segment length");
    }
    // mne.compute_raw_covariance sums the outer products for the empirical covariance alone, else hands the segments
    // with the mean of all of them removed to mne.compute_covariance
    const bool empiricalOnly = estimation == nullptr || (estimation->methods.size() == 1 && estimation->methods.front() == CovarianceMethod::Empirical);
    MatrixXd sum = MatrixXd::Zero(n, n);
    VectorXd mu = VectorXd::Zero(n);
    std::vector<MatrixXd> kept;
    MatrixXd x(n, n_times);
    long long samples = 0;
    int used = 0;
    std::vector<std::pair<int, std::string>> dropped;
    for_each_epoch(
        data, info, first_samp, samples_of(events, 1), 0, n_times, rows_of_all(info), parameters, nullptr, bad_spans,
        [&](int, const MatrixXd& epoch) {
            for (Index i = 0; i < n; ++i) {
                x.row(i) = epoch.row(picks[static_cast<std::size_t>(i)]);
            }
            mu += x.rowwise().sum();
            if (empiricalOnly) {
                sum.selfadjointView<Lower>().rankUpdate(x);
            } else {
                kept.push_back(x);
            }
            samples += n_times;
            ++used;
        },
        dropped);
    if (segments != nullptr) {
        *segments = used;
    }
    if (samples < 2) {
        return fail(ErrorCode::NotFound, "no good segment to compute a covariance from");
    }
    if (empiricalOnly) {
        MatrixXd cov = sum.selfadjointView<Lower>();
        cov -= mu * (mu.transpose() / static_cast<double>(samples));
        cov /= static_cast<double>(samples) - 1.0;
        Covariance result = make_covariance(std::move(cov), names_of(info, picks), info.projs, static_cast<int>(samples - 1));
        result.method = "empirical";
        if (estimates != nullptr) {
            estimates->clear();
        }
        return result;
    }
    const VectorXd mean = mu / static_cast<double>(samples);
    MatrixXd all(n, static_cast<Index>(samples));
    for (std::size_t s = 0; s < kept.size(); ++s) {
        all.middleCols(static_cast<Index>(s) * n_times, n_times) = kept[s].colwise() - mean;
    }
    kept.clear();
    RowVectorXi sel(n);
    for (Index i = 0; i < n; ++i) {
        sel(i) = picks[static_cast<std::size_t>(i)];
    }
    Info picked = info.pick_info(sel);
    for (Projection& proj : picked.projs) {
        proj.active = false;
    }
    Expected<std::vector<CovarianceEstimate>> estimated = estimates_of(all, picked, estimation);
    if (!estimated) {
        return std::unexpected(estimated.error());
    }
    Covariance best = covariance_of(estimated->front(), picked, info.projs);
    if (estimates != nullptr) {
        *estimates = std::move(*estimated);
    }
    return best;
}

//=============================================================================================================

std::optional<std::vector<Projection>> mne::raw_projectors(const MatrixXd& data,
                                                           const Info& info,
                                                           int first_samp,
                                                           double start,
                                                           std::optional<double> stop,
                                                           double duration,
                                                           int n_grad,
                                                           int n_mag,
                                                           int n_eeg,
                                                           const std::map<std::string, double>& reject,
                                                           const std::map<std::string, double>& flat,
                                                           const std::vector<BadSpan>& bad_spans)
{
    const double sfreq = info.sfreq;
    const int last_samp = first_samp + static_cast<int>(data.cols()) - 1;
    // mne.compute_proj_raw: the duration rounded to samples, segments of duration - 1/sfreq inclusive
    duration = std::nearbyint(duration * sfreq) / sfreq;
    const MatrixXi events = fixed_length_events(first_samp, last_samp, sfreq, 999, start, stop, duration);
    const int n_times = round_samples((duration - 1.0 / sfreq) * sfreq) + 1;
    // pick_types(meg=True, eeg=True, eog=True, ecg=True, emg=True, exclude="bads")
    std::vector<int> rows;
    for (int k = 0; k < info.nchan; ++k) {
        const std::string type = type_of(info, k);
        const bool wanted = type == "mag" || type == "grad" || type == "eeg" || type == "eog" || type == "ecg" || type == "emg";
        if (wanted && !info.isBad(info.ch_names[static_cast<std::size_t>(k)])) {
            rows.push_back(k);
        }
    }
    if (rows.empty() || n_times <= 0) {
        return std::nullopt;
    }
    EpochParameters parameters;
    parameters.tmin = 0.0;
    parameters.baseline = false;
    parameters.reject = reject;
    parameters.flat = flat;
    parameters.proj = false;
    const Index n = static_cast<Index>(rows.size());
    MatrixXd sum = MatrixXd::Zero(n, n);
    int used = 0;
    std::vector<std::pair<int, std::string>> dropped;
    for_each_epoch(
        data, info, first_samp, samples_of(events, 999), 0, n_times, rows, parameters, nullptr, bad_spans,
        [&](int, const MatrixXd& epoch) {
            sum.selfadjointView<Lower>().rankUpdate(epoch);
            ++used;
        },
        dropped);
    if (used == 0) {
        return std::nullopt;
    }
    const MatrixXd cov = sum.selfadjointView<Lower>();
    const double end = stop.value_or(static_cast<double>(data.cols()) / sfreq);
    const std::string prefix = std::format("Raw-{:.3f}-{:.3f}", start, end);
    std::vector<Projection> projs;
    for (const auto& [type, kind, count] : {std::tuple{"grad", "planar", n_grad}, std::tuple{"mag", "axial", n_mag}, std::tuple{"eeg", "eeg", n_eeg}}) {
        std::vector<Index> idx;
        for (Index r = 0; r < n; ++r) {
            if (type_of(info, rows[static_cast<std::size_t>(r)]) == type) {
                idx.push_back(r);
            }
        }
        if (idx.empty() || count <= 0) {
            continue;
        }
        const Index m = static_cast<Index>(idx.size());
        MatrixXd block(m, m);
        for (Index i = 0; i < m; ++i) {
            for (Index j = 0; j < m; ++j) {
                block(i, j) = cov(idx[static_cast<std::size_t>(i)], idx[static_cast<std::size_t>(j)]);
            }
        }
        const JacobiSVD<MatrixXd> svd(block, ComputeThinU);
        StringList names;
        for (const Index i : idx) {
            names.push_back(info.ch_names[static_cast<std::size_t>(rows[static_cast<std::size_t>(i)])]);
        }
        for (int k = 0; k < std::min<int>(count, static_cast<int>(m)); ++k) {
            NamedMatrix vector(1, static_cast<std::int32_t>(m), StringList(), names, svd.matrixU().col(k).transpose());
            projs.emplace_back(FIFFV_PROJ_ITEM_FIELD, false, std::format("{}-{}-PCA-{:02d}", kind, prefix, k + 1), vector);
        }
    }
    return projs;
}

//=============================================================================================================

std::string mne::default_stim_channel(const Info& info)
{
    for (const char* name : {"STI101", "STI 101", "STI 014", "STI014"}) {
        if (const int index = info.channelIndex(name); index >= 0 && info.ch_names[static_cast<std::size_t>(index)] == name) {
            return name;
        }
    }
    for (int k = 0; k < info.nchan; ++k) {
        if (info.chs[static_cast<std::size_t>(k)].kind == FIFFV_STIM_CH) {
            return info.ch_names[static_cast<std::size_t>(k)];
        }
    }
    return {};
}

//=============================================================================================================

MatrixXi mne::fixed_length_events(int first_samp, int last_samp, double sfreq, int id, double start, std::optional<double> stop, double duration)
{
    // mne.make_fixed_length_events(raw, id, start, stop, duration, first_samp=True)
    const long long startSample = round_samples(start * sfreq) + static_cast<long long>(first_samp);
    long long stopSample = static_cast<long long>(last_samp) + 1;
    if (stop) {
        stopSample = std::min<long long>(round_samples(*stop * sfreq) + static_cast<long long>(first_samp), stopSample);
    }
    stopSample -= round_samples(sfreq * duration);
    const double step = sfreq * duration;
    if (step <= 0.0 || stopSample + 1 <= startSample) {
        return MatrixXi(0, 3);
    }
    // numpy.arange(start, stop + 1, step).astype(int)
    const auto count = static_cast<Index>(std::ceil(static_cast<double>(stopSample + 1 - startSample) / step));
    MatrixXi events = MatrixXi::Zero(count, 3);
    for (Index k = 0; k < count; ++k) {
        events(k, 0) = static_cast<int>(static_cast<double>(startSample) + static_cast<double>(k) * step);
        events(k, 2) = id;
    }
    return events;
}

//=============================================================================================================

Expected<void> mne::resample_raw(Info& info, MatrixXd& data, int& first_samp, double sfreq, MatrixXi* events, const std::string& method)
{
    if (!(sfreq > 0.0) || !(info.sfreq > 0.0)) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("resample_raw: from {} Hz to {} Hz", info.sfreq, sfreq)));
    }
    if (method != "fft" && method != "polyphase") {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("resample_raw: method '{}' (fft or polyphase)", method)));
    }
    if (data.rows() != info.nchan) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, std::format("resample_raw: {} rows of data for {} channels", data.rows(), info.nchan)));
    }
    // _check_resamp_noop: equal within a relative 1e-6
    if (std::abs(sfreq - info.sfreq) <= 1e-6 * info.sfreq) {
        return {};
    }
    const double ratio = sfreq / info.sfreq;
    const Index nOld = data.cols();
    MatrixXd resampled = method == "fft" ? Resample::resampleFft(data, sfreq, info.sfreq) : Resample::resamplePolyphase(data, sfreq, info.sfreq);
    const Index nNew = resampled.cols();
    // _resample_stim_channels(stim, n_new, n_old): the first non-zero value of each new sample's span of old samples
    const double stimRatio = static_cast<double>(nNew) / static_cast<double>(nOld);
    for (int k = 0; k < info.nchan; ++k) {
        if (info.chs[static_cast<std::size_t>(k)].kind != FIFFV_STIM_CH) {
            continue;
        }
        std::vector<Index> picks(static_cast<std::size_t>(nNew));
        for (Index i = 0; i < nNew; ++i) {
            picks[static_cast<std::size_t>(i)] = std::min<Index>(static_cast<Index>(static_cast<double>(i) / stimRatio), nOld - 1);
        }
        for (Index i = 0; i < nNew; ++i) {
            const Index start = picks[static_cast<std::size_t>(i)];
            const Index stop = i + 1 < nNew ? picks[static_cast<std::size_t>(i + 1)] : nOld;
            double value = data(k, start);
            for (Index j = start; j < stop; ++j) {
                if (data(k, j) != 0.0) {
                    value = data(k, j);
                    break;
                }
            }
            resampled(k, i) = value;
        }
    }
    data = std::move(resampled);
    first_samp = static_cast<int>(std::nearbyint(first_samp * ratio));
    info.lowpass = static_cast<float>(std::min<double>(info.lowpass > 0.0f ? info.lowpass : std::numeric_limits<double>::infinity(), sfreq / 2.0));
    info.sfreq = static_cast<float>(sfreq);
    if (events) {
        const int last = static_cast<int>(nNew) + first_samp - 1;
        for (Index e = 0; e < events->rows(); ++e) {
            (*events)(e, 0) = std::min(static_cast<int>(std::nearbyint((*events)(e, 0) * ratio)), last);
        }
    }
    return {};
}
