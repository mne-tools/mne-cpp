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
#include <mne/dsp/raw_filter.h>
#include <mne/io/io.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <unsupported/Eigen/FFT>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <complex>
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
    static const std::map<std::string, std::string, std::less<>> names{{"coh", "COH"}, {"imcoh", "IMAGCOH"}, {"plv", "PLV"}, {"pli", "PLI"}, {"wpli", "WPLI"}, {"wpli2_debiased", "DSWPLI"}, {"pli2_unbiased", "USPLI"}, {"envelope_correlation", "AEC"}, {"pearson", "COR"}, {"xcorr_peak", "XCOR"}};
    return names;
}

/** The network of a connectivity matrix: a node per signal at its position, an edge per pair (and signal) a <= b. */
ConnectivityNetwork network_of(const Eigen::MatrixXd& weights, const std::string& method, double sfreq, const Eigen::MatrixX3f& positions)
{
    ConnectivityNetwork network(method);
    network.set_sampling_frequency(static_cast<float>(sfreq));
    const auto count = static_cast<int>(weights.rows());
    network.reserve(static_cast<std::size_t>(count), static_cast<std::size_t>(count) * static_cast<std::size_t>(count));
    network.set_frame(FIFFV_COORD_MRI);
    for (int i = 0; i < count; ++i) {
        network.add_node(positions.rows() == count ? Eigen::Vector3f(positions.row(i).transpose()) : Eigen::Vector3f::Zero());
    }
    for (int a = 0; a < count; ++a) {
        for (int b = a; b < count; ++b) {
            network.add_edge(NetworkEdge(a, b, Eigen::MatrixXd::Constant(1, 1, weights(a, b))));
        }
    }
    return network;
}

/** Whether the epochs are at least two, all of the same signals and samples. */
std::optional<Error> check_epochs(const std::vector<Eigen::MatrixXd>& epochs, std::string_view what)
{
    // Of one, the phase locking value and the coherence are 1 by construction and a correlation has no spread
    if (epochs.size() < 2) {
        return Error(ErrorCode::InvalidArgument, std::format("{} is computed over epochs, and there is {}", what, epochs.size()));
    }
    const Eigen::Index samples = epochs.front().cols();
    if (std::ranges::any_of(epochs, [&](const Eigen::MatrixXd& e) { return e.cols() != samples || e.rows() != epochs.front().rows(); })) {
        return Error(ErrorCode::InvalidArgument, "the epochs differ in length or signals");
    }
    return std::nullopt;
}

/**
 * The wavelet coefficients of each signal of an epoch, as mne.time_frequency.tfr.cwt(epoch, wavelets, use_fft=True,
 * mode="same"): one matrix per signal, frequencies x samples.
 */
std::vector<Eigen::MatrixXcd> morlet_coefficients(const Eigen::MatrixXd& epoch, const std::vector<Eigen::VectorXcd>& wavelets, Eigen::Index nfft)
{
    const Eigen::Index samples = epoch.cols();
    Eigen::FFT<double> fft;
    std::vector<Eigen::VectorXcd> spectra;
    spectra.reserve(wavelets.size());
    for (const Eigen::VectorXcd& wavelet : wavelets) {
        Eigen::VectorXcd padded = Eigen::VectorXcd::Zero(nfft);
        padded.head(wavelet.size()) = wavelet;
        Eigen::VectorXcd spectrum;
        fft.fwd(spectrum, padded);
        spectra.push_back(std::move(spectrum));
    }
    std::vector<Eigen::MatrixXcd> coefficients;
    coefficients.reserve(static_cast<std::size_t>(epoch.rows()));
    for (Eigen::Index s = 0; s < epoch.rows(); ++s) {
        Eigen::VectorXcd padded = Eigen::VectorXcd::Zero(nfft);
        padded.head(samples) = epoch.row(s).transpose().cast<std::complex<double>>();
        Eigen::VectorXcd signal;
        fft.fwd(signal, padded);
        Eigen::MatrixXcd rows(std::ssize(wavelets), samples);
        for (std::size_t f = 0; f < wavelets.size(); ++f) {
            Eigen::VectorXcd product = signal.cwiseProduct(spectra[f]);
            Eigen::VectorXcd convolved;
            fft.inv(convolved, product);
            // "same": the samples of the epoch, the wavelet centred on each
            rows.row(static_cast<Eigen::Index>(f)) = convolved.segment((wavelets[f].size() - 1) / 2, samples).transpose();
        }
        coefficients.push_back(std::move(rows));
    }
    return coefficients;
}

/**
 * The connectivity of a pair over the epochs at every frequency and time point, averaged over them, as the estimators
 * of mne_connectivity.spectral_connectivity_epochs accumulate the cross-spectra x conj(y) of each epoch.
 */
double pair_connectivity(const std::vector<std::vector<Eigen::MatrixXcd>>& coefficients, std::size_t a, std::size_t b, const std::string& method)
{
    const auto epochs = static_cast<double>(coefficients.size());
    const Eigen::Index rows = coefficients.front()[a].rows();
    const Eigen::Index cols = coefficients.front()[a].cols();
    Eigen::ArrayXXcd csd = Eigen::ArrayXXcd::Zero(rows, cols);
    Eigen::ArrayXXcd phase = Eigen::ArrayXXcd::Zero(rows, cols);
    Eigen::ArrayXXd psdA = Eigen::ArrayXXd::Zero(rows, cols);
    Eigen::ArrayXXd psdB = Eigen::ArrayXXd::Zero(rows, cols);
    Eigen::ArrayXXd sign = Eigen::ArrayXXd::Zero(rows, cols);
    Eigen::ArrayXXd imag = Eigen::ArrayXXd::Zero(rows, cols);
    Eigen::ArrayXXd imagAbs = Eigen::ArrayXXd::Zero(rows, cols);
    Eigen::ArrayXXd imagSq = Eigen::ArrayXXd::Zero(rows, cols);
    for (const std::vector<Eigen::MatrixXcd>& epoch : coefficients) {
        const Eigen::ArrayXXcd x = epoch[a].array();
        const Eigen::ArrayXXcd y = epoch[b].array();
        const Eigen::ArrayXXcd xy = x * y.conjugate();
        csd += xy;
        phase += xy / xy.abs().cast<std::complex<double>>();
        psdA += x.abs2();
        psdB += y.abs2();
        const Eigen::ArrayXXd im = xy.imag();
        sign += im.sign();
        imag += im;
        imagAbs += im.abs();
        imagSq += im.square();
    }
    Eigen::ArrayXXd con;
    if (method == "coh") {
        con = (csd / epochs).abs() / ((psdA / epochs) * (psdB / epochs)).sqrt();
    } else if (method == "imcoh") {
        con = (csd / epochs).imag() / ((psdA / epochs) * (psdB / epochs)).sqrt();
    } else if (method == "plv") {
        con = (phase / epochs).abs();
    } else if (method == "pli") {
        con = (sign / epochs).abs();
    } else if (method == "pli2_unbiased") {
        con = (epochs * (sign / epochs).square() - 1.0) / (epochs - 1.0);
    } else if (method == "wpli") {
        con = (imagAbs == 0.0).select(0.0, imag.abs() / (imagAbs == 0.0).select(1.0, imagAbs));
    } else {
        const Eigen::ArrayXXd denom = imagAbs.square() - imagSq;
        con = (denom == 0.0).select(0.0, (imag.square() - imagSq) / (denom == 0.0).select(1.0, denom));
    }
    return con.mean();
}

/** Mode "cwt_morlet" of analyze_spectral_connectivity(). */
Expected<AnalyzeConnectivity> cwt_connectivity(const std::vector<Eigen::MatrixXd>& epochs,
                                               double sfreq,
                                               const std::string& method,
                                               const std::string& name,
                                               double fmin,
                                               double fmax,
                                               const Eigen::MatrixX3f& positions,
                                               const AnalyzeCwtParameters& cwt)
{
    if (cwt.freqs.empty()) {
        return fail(ErrorCode::InvalidArgument, "define frequencies of interest using cwt_freqs");
    }
    if (std::ranges::any_of(cwt.freqs, [&](double f) { return f > sfreq / 2.0; })) {
        return fail(ErrorCode::InvalidArgument, "entries in cwt_freqs cannot be larger than Nyquist (sfreq / 2)");
    }
    if (cwt.n_cycles.size() != 1 && cwt.n_cycles.size() != cwt.freqs.size()) {
        return fail(ErrorCode::InvalidArgument, "cwt_n_cycles must be float or an array with the same size as cwt_freqs");
    }
    // The frequencies of the band, with their cycles, as mne_connectivity's mask
    AnalyzeConnectivity result;
    std::vector<double> cycles;
    for (std::size_t k = 0; k < cwt.freqs.size(); ++k) {
        if (cwt.freqs[k] >= fmin && cwt.freqs[k] <= fmax) {
            result.freqs.push_back(cwt.freqs[k]);
            cycles.push_back(cwt.n_cycles.size() == 1 ? cwt.n_cycles.front() : cwt.n_cycles[k]);
        }
    }
    if (result.freqs.empty()) {
        return fail(ErrorCode::InvalidArgument, "There are no frequency points between {:.1f}Hz and {:.1f}Hz. Change the band specification (fmin, fmax) or the frequency resolution.", fmin,
                    fmax);
    }
    const Eigen::Index samples = epochs.front().cols();
    const double duration = static_cast<double>(samples) / sfreq;
    if (fmin < 5.0 / duration) {
        result.notes.push_back(std::format("fmin={:.3f} Hz corresponds to {:.3f} < 5 cycles based on the epoch length {:.3f} sec, need at least {:.3f} sec epochs or fmin={:.3f}. "
                                           "Spectrum estimate will be unreliable.",
                                           fmin, duration * fmin, duration, 5.0 / fmin, 5.0 / duration));
    }
    std::vector<Eigen::VectorXcd> wavelets;
    Eigen::Index longest = 0;
    for (std::size_t k = 0; k < result.freqs.size(); ++k) {
        int half = 0;
        wavelets.push_back(AverageTFR::morletWavelet(result.freqs[k], sfreq, cycles[k], half, true));
        longest = std::max(longest, wavelets.back().size());
    }
    if (longest > samples) {
        return fail(ErrorCode::InvalidArgument, "At least one of the wavelets ({} samples) is longer than the signal ({} samples). Use a longer signal or shorter wavelets.", longest,
                    samples);
    }
    Eigen::Index nfft = 1;
    while (nfft < samples + longest - 1) {
        nfft *= 2;
    }
    std::vector<std::vector<Eigen::MatrixXcd>> coefficients;
    coefficients.reserve(epochs.size());
    for (const Eigen::MatrixXd& epoch : epochs) {
        coefficients.push_back(morlet_coefficients(epoch, wavelets, nfft));
    }
    const Eigen::Index signals = epochs.front().rows();
    Eigen::MatrixXd weights = Eigen::MatrixXd::Zero(signals, signals);
    for (Eigen::Index a = 0; a < signals; ++a) {
        for (Eigen::Index b = a; b < signals; ++b) {
            weights(a, b) = pair_connectivity(coefficients, static_cast<std::size_t>(a), static_cast<std::size_t>(b), method);
        }
    }
    result.tapers = 0;
    result.times = static_cast<int>(samples);
    result.network = network_of(weights, name, sfreq, positions);
    return result;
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
    // As raw.filter(l_freq, h_freq) before mne.Epochs: the data channels, bad ones too, with MNE-Python's default FIR
    if (request.l_freq > 0.0 || request.h_freq > 0.0) {
        if (!step(0.08, std::format("Filtering {:g} to {:g} Hz", request.l_freq, request.h_freq))) {
            return fail(ErrorCode::Cancelled, "cancelled");
        }
        RawFilter band;
        band.highpass = request.l_freq;
        band.lowpass = request.h_freq;
        if (Expected<RawFilterDesign> designed = design_raw_filter(static_cast<double>(read->info.sfreq), band, data.cols()); !designed) {
            return std::unexpected(designed.error());
        }
        const std::vector<int> picks = data_channel_picks(read->info, true);
        Eigen::MatrixXd block(std::ssize(picks), data.cols());
        for (std::size_t k = 0; k < picks.size(); ++k) {
            block.row(static_cast<Eigen::Index>(k)) = data.row(picks[k]);
        }
        block = filter_raw(block, static_cast<double>(read->info.sfreq), band);
        for (std::size_t k = 0; k < picks.size(); ++k) {
            data.row(picks[k]) = block.row(static_cast<Eigen::Index>(k));
        }
    }
    // As mne.Epochs(proj=True): the projectors of the recording are applied
    Info info = read->info;
    for (Projection& proj : info.projs) {
        proj.active = true;
    }
    const InverseOperator& inverse = *request.inverse;
    const std::vector<std::string>& channels = inverse.noise_cov.names;
    // As MNE-Python's apply_inverse_epochs(): EEG needs the average reference projector
    if (const std::string issue = analyze_eeg_reference_error(info, channels, utf8_from_path(request.raw.filename())); !issue.empty()) {
        return fail(ErrorCode::InvalidArgument, "{}", issue);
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

const std::vector<std::string>& mne::analyze_spectral_methods()
{
    static const std::vector<std::string> methods{"coh", "imcoh", "plv", "pli", "wpli", "wpli2_debiased", "pli2_unbiased"};
    return methods;
}

//=============================================================================================================

const std::vector<std::string>& mne::analyze_time_methods()
{
    static const std::vector<std::string> methods{"envelope_correlation", "pearson", "xcorr_peak"};
    return methods;
}

//=============================================================================================================

const std::vector<std::string>& mne::analyze_connectivity_methods()
{
    static const std::vector<std::string> methods = [] {
        std::vector<std::string> all = analyze_spectral_methods();
        all.insert(all.end(), analyze_time_methods().begin(), analyze_time_methods().end());
        return all;
    }();
    return methods;
}

//=============================================================================================================

Expected<AnalyzeConnectivity> mne::analyze_spectral_connectivity(const std::vector<Eigen::MatrixXd>& epochs,
                                                                 double sfreq,
                                                                 const std::string& method,
                                                                 const std::string& mode,
                                                                 double fmin,
                                                                 double fmax,
                                                                 const Eigen::MatrixX3f& positions,
                                                                 const AnalyzeCwtParameters& cwt)
{
    const auto name = method_names().find(method);
    if (name == method_names().end() || std::ranges::find(analyze_spectral_methods(), method) == analyze_spectral_methods().end()) {
        return fail(ErrorCode::InvalidArgument, "unknown spectral connectivity method '{}'", method);
    }
    if (mode != "multitaper" && mode != "fourier" && mode != "cwt_morlet") {
        return fail(ErrorCode::InvalidArgument, "unknown mode '{}': multitaper, fourier or cwt_morlet", mode);
    }
    // Spectral connectivity is a statistic over trials: of one, PLV and coherence are 1 by construction
    if (std::optional<Error> bad = check_epochs(epochs, "spectral connectivity")) {
        return std::unexpected(*bad);
    }
    const Eigen::Index samples = epochs.front().cols();
    if (!(sfreq > 0.0) || !(fmin < fmax)) {
        return fail(ErrorCode::InvalidArgument, "the band must rise: fmin {:g} Hz, fmax {:g} Hz", fmin, fmax);
    }
    if (mode == "cwt_morlet") {
        return cwt_connectivity(epochs, sfreq, method, name->second, fmin, fmax, positions, cwt);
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

//=============================================================================================================

Expected<AnalyzeConnectivity> mne::analyze_time_connectivity(const std::vector<Eigen::MatrixXd>& epochs,
                                                             double sfreq,
                                                             const std::string& method,
                                                             const AnalyzeEnvelopeParameters& envelope,
                                                             const Eigen::MatrixX3f& positions)
{
    const auto name = method_names().find(method);
    if (name == method_names().end() || std::ranges::find(analyze_time_methods(), method) == analyze_time_methods().end()) {
        return fail(ErrorCode::InvalidArgument, "unknown time-course connectivity method '{}'", method);
    }
    if (std::optional<Error> bad = check_epochs(epochs, "the connectivity")) {
        return std::unexpected(*bad);
    }
    AnalyzeConnectivity result;
    result.tapers = 0;
    if (method == "envelope_correlation") {
        const Eigen::MatrixXd weights = AmplitudeEnvelopeCorrelation::envelopeCorrelation(epochs, envelope.orthogonalize, envelope.log, envelope.absolute);
        result.network = network_of(weights, name->second, sfreq, positions);
        return result;
    }
    ConnectivityData data;
    for (const Eigen::MatrixXd& epoch : epochs) {
        data.append(epoch);
    }
    data.setConnectivityMethods({name->second});
    data.setSamplingFrequency(static_cast<int>(std::lround(sfreq)));
    if (positions.rows() == epochs.front().rows()) {
        data.setNodePositions(PositionSet(positions, FIFFV_COORD_MRI));
    }
    std::vector<ConnectivityNetwork> networks = compute_connectivity(data);
    if (networks.empty() || networks.front().nodes().empty()) {
        return fail(ErrorCode::InvalidArgument, "no network was computed with the method {}", method);
    }
    result.network = std::move(networks.front());
    return result;
}
