//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_connectivity.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of the connectivity of label time courses from single trials.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_connectivity.h"
#include "analyze_inverse.h"

#include <mne/core/core.h>
#include <mne/io/io.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <set>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

/** mne_connectivity's names to those of mne_connectivity's C++ peer. */
const std::map<std::string, std::string, std::less<>>& method_names()
{
    static const std::map<std::string, std::string, std::less<>> names{{"coh", "COH"}, {"imcoh", "IMAGCOH"}, {"plv", "PLV"}, {"pli", "PLI"}, {"wpli", "WPLI"}, {"wpli2_debiased", "DSWPLI"}, {"pli2_unbiased", "USPLI"}};
    return names;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<AnalyzeLabelEpochs> mne::analyze_label_epochs(const AnalyzeLabelEpochsRequest& request, const std::function<bool(double, const std::string&)>& progress)
{
    const auto step = [&progress](double fraction, const std::string& what) {
        return !progress || progress(fraction, what);
    };
    if (!request.inverse) {
        return fail(ErrorCode::NotFound, "no inverse operator");
    }
    if (request.method != "MNE" && request.method != "dSPM" && request.method != "sLORETA") {
        return fail(ErrorCode::InvalidArgument, "the epochs' estimates are MNE, dSPM or sLORETA, not {}", request.method);
    }
    if (request.labels.empty()) {
        return fail(ErrorCode::InvalidArgument, "no label");
    }
    if (!step(0.02, std::format("Reading {}", utf8_from_path(request.raw.filename())))) {
        return fail(ErrorCode::Cancelled, "cancelled");
    }
    Expected<Raw> read = read_raw(request.raw);
    if (!read) {
        return std::unexpected(read.error());
    }
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    if (read->last_samp < read->first_samp || !read->read_raw_segment(data, times, read->first_samp, read->last_samp)) {
        return fail(ErrorCode::Io, "the data of {} cannot be read", utf8_from_path(request.raw.filename()));
    }
    const std::string stim = default_stim_channel(read->info);
    if (stim.empty()) {
        return fail(ErrorCode::NotFound, "{} has no stimulus channel", utf8_from_path(request.raw.filename()));
    }
    Expected<Events> found = Events::find_events(*read, stim);
    if (!found) {
        return std::unexpected(found.error());
    }
    // As mne.Epochs(proj=True): the projectors of the recording are applied
    Info info = read->info;
    for (Projection& proj : info.projs) {
        proj.active = true;
    }
    const InverseOperator& inverse = *request.inverse;
    const std::vector<std::string>& channels = inverse.noise_cov.names;
    // As MNE-Python's apply_inverse_epochs(): EEG needs the average reference projector
    if (analyze_needs_eeg_reference(info, channels)) {
        return fail(ErrorCode::InvalidArgument, "{}: {} holds EEG without the average reference projector", kAnalyzeEegReferenceMessage, utf8_from_path(request.raw.filename()));
    }
    std::vector<Eigen::Index> rows;
    for (const std::string& name : channels) {
        const auto at = std::ranges::find(info.ch_names, name);
        if (at == info.ch_names.end()) {
            return fail(ErrorCode::InvalidArgument, "{} has no channel {} of the inverse operator", utf8_from_path(request.raw.filename()), name);
        }
        rows.push_back(static_cast<Eigen::Index>(at - info.ch_names.begin()));
    }
    if (!step(0.15, "Cutting the epochs")) {
        return fail(ErrorCode::Cancelled, "cancelled");
    }
    const Eigen::MatrixXd projector = ssp_projector(info);
    std::vector<Eigen::MatrixXd> epochs;
    double tmin = 0.0;
    int dropped = 0;
    for (const int id : request.events) {
        EpochGroup group = cut_epochs(data, info, read->first_samp, found->events, id, request.epochs, projector, {}, true);
        dropped += static_cast<int>(group.dropped.size());
        tmin = group.times.size() > 0 ? group.times(0) : tmin;
        for (Eigen::MatrixXd& epoch : group.data) {
            epochs.push_back(std::move(epoch));
        }
    }
    data.resize(0, 0);
    if (epochs.empty()) {
        return fail(ErrorCode::NotFound, "no good epoch of the events {} in {}", request.events.size() == 1 ? std::to_string(request.events.front()) : std::string("asked for"),
                    utf8_from_path(request.raw.filename()));
    }
    // The estimate of each epoch, as apply_inverse_epochs: the operator prepared for nave 1
    const auto lambda2 = static_cast<float>(1.0 / (request.snr * request.snr));
    MinimumNorm minimumNorm(inverse, lambda2, request.method);
    minimumNorm.doInverseSetup(1, request.normal);
    const auto tstep = static_cast<float>(1.0 / static_cast<double>(info.sfreq));
    AnalyzeLabelEpochs result;
    result.sfreq = static_cast<double>(info.sfreq);
    result.tmin = tmin;
    result.dropped = dropped;
    for (std::size_t e = 0; e < epochs.size(); ++e) {
        if (!step(0.2 + 0.75 * static_cast<double>(e) / static_cast<double>(epochs.size()), std::format("Estimating epoch {} of {}", e + 1, epochs.size()))) {
            return fail(ErrorCode::Cancelled, "cancelled");
        }
        Eigen::MatrixXd picked(std::ssize(rows), epochs[e].cols());
        for (Eigen::Index r = 0; r < picked.rows(); ++r) {
            picked.row(r) = epochs[e].row(rows[static_cast<std::size_t>(r)]);
        }
        const SourceEstimate stc = minimumNorm.calculateInverse(picked, static_cast<float>(tmin), tstep, request.normal);
        if (stc.empty()) {
            return fail(ErrorCode::InvalidArgument, "the inverse operator does not apply to the epochs of {}", utf8_from_path(request.raw.filename()));
        }
        Expected<Eigen::MatrixXd> courses = LabelTimeCourse::extract(stc, request.labels, inverse.src, request.label_mode);
        if (!courses) {
            return std::unexpected(courses.error());
        }
        result.courses.push_back(std::move(*courses));
    }
    return result;
}

//=============================================================================================================

const std::vector<std::string>& mne::analyze_connectivity_methods()
{
    static const std::vector<std::string> methods{"coh", "imcoh", "plv", "pli", "wpli", "wpli2_debiased", "pli2_unbiased"};
    return methods;
}

//=============================================================================================================

Expected<AnalyzeConnectivity> mne::analyze_spectral_connectivity(const std::vector<Eigen::MatrixXd>& epochs,
                                                                 double sfreq,
                                                                 const std::string& method,
                                                                 const std::string& mode,
                                                                 double fmin,
                                                                 double fmax,
                                                                 const Eigen::MatrixX3f& positions)
{
    const auto name = method_names().find(method);
    if (name == method_names().end()) {
        return fail(ErrorCode::InvalidArgument, "unknown connectivity method '{}'", method);
    }
    if (mode != "multitaper" && mode != "fourier") {
        return fail(ErrorCode::InvalidArgument, "unknown mode '{}': multitaper or fourier", mode);
    }
    // Spectral connectivity is a statistic over trials: of one, PLV and coherence are 1 by construction
    if (epochs.size() < 2) {
        return fail(ErrorCode::InvalidArgument, "spectral connectivity is computed over epochs, and there is {}", epochs.size());
    }
    const Eigen::Index samples = epochs.front().cols();
    if (std::ranges::any_of(epochs, [&](const Eigen::MatrixXd& e) { return e.cols() != samples || e.rows() != epochs.front().rows(); })) {
        return fail(ErrorCode::InvalidArgument, "the epochs differ in length or signals");
    }
    if (!(sfreq > 0.0) || !(fmin < fmax)) {
        return fail(ErrorCode::InvalidArgument, "the band must rise: fmin {:g} Hz, fmax {:g} Hz", fmin, fmax);
    }
    // The frequencies of the FFT of an epoch in the band, as scipy.fft.rfftfreq and mne_connectivity's mask
    AnalyzeConnectivity result;
    int first = -1;
    int count = 0;
    for (Eigen::Index k = 0; k <= samples / 2; ++k) {
        const double f = static_cast<double>(k) / (static_cast<double>(samples) / sfreq);
        if (f >= fmin && f <= fmax) {
            first = first < 0 ? static_cast<int>(k) : first;
            ++count;
            result.freqs.push_back(f);
        }
    }
    if (count == 0) {
        return fail(ErrorCode::InvalidArgument, "there are no frequency points between {:.1f} Hz and {:.1f} Hz: the epochs of {} samples resolve {:.2f} Hz", fmin, fmax,
                    samples, sfreq / static_cast<double>(samples));
    }
    const double duration = static_cast<double>(samples) / sfreq;
    if (fmin < 5.0 / duration) {
        result.notes.push_back(std::format("fmin={:.3f} Hz corresponds to {:.3f} < 5 cycles based on the epoch length {:.3f} sec, need at least {:.3f} sec epochs or fmin={:.3f}. "
                                           "Spectrum estimate will be unreliable.",
                                           fmin, duration * fmin, duration, 5.0 / fmin, 5.0 / duration));
    }
    ConnectivityData data;
    for (const Eigen::MatrixXd& epoch : epochs) {
        data.append(epoch);
    }
    data.setConnectivityMethods({name->second});
    data.setSamplingFrequency(static_cast<int>(std::lround(sfreq)));
    data.setFFTSize(static_cast<int>(samples));
    data.setWindowType("hanning");
    if (mode == "multitaper") {
        // As mne.time_frequency's _compute_mt_params(bandwidth=None): half bandwidth 4, 8 tapers, low bias, the
        // spectra weighted by the square roots of the eigenvalues (mt_adaptive=False)
        const DPSS dpss = DPSS::compute(static_cast<int>(samples), 4.0, 8, false, true);
        result.tapers = static_cast<int>(dpss.matTapers.rows());
        data.set_tapers(dpss.matTapers, dpss.vecEigenvalues.cwiseSqrt());
    }
    data.set_frequency_bins(first, count);
    if (positions.rows() == epochs.front().rows()) {
        data.setNodePositions(PositionSet(positions, FIFFV_COORD_MRI));
    }
    std::vector<ConnectivityNetwork> networks = compute_connectivity(data);
    if (networks.empty() || networks.front().nodes().empty()) {
        return fail(ErrorCode::InvalidArgument, "mne_connectivity computed no network with the method {}", method);
    }
    result.network = std::move(networks.front());
    return result;
}
