//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Filter design, application and storage with the dsp library.
 *
 * A 40 Hz low-pass is designed with both design methods, its frequency
 * response is evaluated from the coefficients, applied to a 10 Hz + 100 Hz
 * signal at once and block by block with overlap-add, and round-tripped
 * through the text filter format. The filter designer then designs a band-pass
 * of each family (FIR window method, FIR equiripple, IIR Butterworth, elliptic
 * of least order) and a notch at the sampling rate of the MNE sample data,
 * computes their characteristics from the coefficients and draws them. The
 * example exits non-zero if a filter does not pass 10 Hz, does not stop
 * 100 Hz, the variants disagree, or a characteristic misses its closed form.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/dsp/dsp.h>
#include <mne/dsp/filter/filter_design.h>
#include <mne/dsp/filter/fir_design.h>
#include <mne/dsp/filter/iir_design.h>
#include <mne/dsp/raw_filter.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <complex>
#include <cstdlib>
#include <format>
#include <algorithm>
#include <numeric>
#include <print>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

constexpr double kPi = 3.14159265358979323846;
constexpr double kSFreq = 1000.0;

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

//=============================================================================================================
/**
 * |H(f)| of an FIR filter evaluated directly from its taps.
 */
double gain(const RowVectorXd& taps, double freq, double sFreq)
{
    std::complex<double> h(0.0, 0.0);
    for (int k = 0; k < taps.size(); ++k) {
        h += taps(k) * std::polar(1.0, -2.0 * kPi * freq * k / sFreq);
    }
    return std::abs(h);
}

//=============================================================================================================

RowVectorXd tone(double freq, int n)
{
    RowVectorXd x(n);
    for (int t = 0; t < n; ++t) {
        x(t) = std::sin(2.0 * kPi * freq * t / kSFreq);
    }
    return x;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    bool ok = true;

    //! [filter_kernel_design]
    // Frequencies are normalised to Nyquist (500 Hz): 40 Hz cut-off, 10 Hz transition
    const int typeLpf = FilterKernel::filter_type_index("LPF");
    const int cosine = FilterKernel::design_method_index("Cosine");
    const int tschebyscheff = FilterKernel::design_method_index("Tschebyscheff");
    FilterKernel lowPass("lp40", typeLpf, 256, 40.0 / 500.0, 0.0, 10.0 / 500.0, kSFreq, cosine);
    FilterKernel lowPassPm("lp40pm", typeLpf, 256, 40.0 / 500.0, 0.0, 10.0 / 500.0, kSFreq, tschebyscheff);
    //! [filter_kernel_design]
    for (const FilterKernel* kernel : {&lowPass, &lowPassPm}) {
        const RowVectorXd taps = kernel->coefficients();
        const double g10 = gain(taps, 10.0, kSFreq);
        const double g100 = gain(taps, 100.0, kSFreq);
        ok &= expect(std::fabs(g10 - 1.0) < 0.01 && g100 < 0.01,
                     std::format("{} ({}): |H(10 Hz)| {:g}, |H(100 Hz)| {:g}", kernel->name(), kernel->design_method().name(), g10, g100));
    }

    //! [cosine_filter_design]
    // CosineFilter works in absolute Hz: low-pass edge 40 Hz with a 10 Hz slope, FFT length 1024
    CosineFilter cosineLp(1024, 40.0f, 10.0f, 0.0f, 0.0f, kSFreq, CosineFilter::LPF);
    const RowVectorXcd& response = cosineLp.m_vecFftCoeff; // one-sided response, bin k at k * 1000 / 1024 Hz
    //! [cosine_filter_design]
    // Cosine-squared slope from 35 to 45 Hz: unity well below, zero well above
    const double c10 = std::abs(response(10));
    const double c40 = std::abs(response(41));
    const double c100 = std::abs(response(102));
    ok &= expect(response.size() == 513 && c10 == 1.0 && c40 > 0.3 && c40 < 0.7 && c100 == 0.0,
                 std::format("CosineFilter response at 10/40/100 Hz: {:g} / {:g} / {:g}", c10, c40, c100));

    //! [parks_mcclellan_design]
    // Equiripple 65-tap low-pass, corner 0.08 pi (40 Hz at 1 kHz), transition 0.04 pi
    ParksMcClellan parksMcClellan(65, 0.08, 0.0, 0.04, ParksMcClellan::LPF);
    //! [parks_mcclellan_design]
    const double pm10 = gain(parksMcClellan.coefficients, 10.0, kSFreq);
    const double pm100 = gain(parksMcClellan.coefficients, 100.0, kSFreq);
    ok &= expect(parksMcClellan.coefficients.size() == 65 && std::fabs(pm10 - 1.0) < 0.05 && pm100 < 0.05,
                 std::format("ParksMcClellan 65 taps: |H(10 Hz)| {:g}, |H(100 Hz)| {:g}", pm10, pm100));

    const int n = 4000;
    MatrixXd data(2, n);
    data.row(0) = tone(10.0, n) + tone(100.0, n);
    data.row(1) = 0.5 * tone(10.0, n) + tone(100.0, n);

    //! [filter_data_usage]
    const MatrixXd filtered = filter_data(data, lowPass); // zero-phase: the filter delay is removed
    //! [filter_data_usage]
    const double filterErr = (filtered.row(0) - tone(10.0, n)).segment(500, n - 1000).cwiseAbs().maxCoeff();
    ok &= expect(filtered.cols() == n && filterErr < 0.02,
                 std::format("filter_data removes 100 Hz and keeps 10 Hz in phase (max error {:g})", filterErr));

    //! [filter_overlap_add_usage]
    OverlapAddFilter overlapAdd; // keeps the filter tail between calls
    const int block = 1000;
    MatrixXd streamed(2, n);
    for (int start = 0; start < n; start += block) {
        streamed.middleCols(start, block) = overlapAdd.calculate(data.middleCols(start, block), lowPass);
    }
    //! [filter_overlap_add_usage]
    // Streaming output is delayed by half the filter length; compare the steady state with the causal tone
    const int delay = lowPass.filter_order() / 2;
    RowVectorXd delayedTone(n);
    for (int t = 0; t < n; ++t) {
        delayedTone(t) = std::sin(2.0 * kPi * 10.0 * (t - delay) / kSFreq);
    }
    const double streamErr = (streamed.row(0) - delayedTone).segment(1000, n - 1500).cwiseAbs().maxCoeff();
    ok &= expect(streamErr < 0.02, std::format("overlap-add over 4 blocks equals the delayed 10 Hz tone (max error {:g})", streamErr));

    //! [trigger_detection_usage]
    MatrixXd stim = MatrixXd::Zero(1, 3000); // a stim channel with code 5 at 0.5 s and code 3 at 2 s, 100 ms each
    stim.block(0, 500, 1, 100).setConstant(5.0);
    stim.block(0, 2000, 1, 100).setConstant(3.0);
    const std::vector<TriggerEdge> onsets = detect_trigger_flanks_max(stim, 0, 0, 0.5, false, 150);
    const std::vector<TriggerEdge> steps = detect_trigger_flanks_grad(stim, 0, 0, 0.5, TriggerEdgeDirection::Falling, 150);
    //! [trigger_detection_usage]
    ok &= expect(onsets == std::vector<TriggerEdge>{{500, 5.0}, {2000, 3.0}} && steps == std::vector<TriggerEdge>{{600, 5.0}, {2100, 3.0}},
                 "trigger detection finds the two onsets and their ends");

    //! [filter_io_round_trip]
    const TemporaryDirectory dir("ex_dsp_filter");
    const std::filesystem::path path = dir.file_path("lp40.txt");
    const bool written = FilterKernelFile::write_filter(path, lowPass).has_value();
    const auto reloaded = FilterKernelFile::read_filter(path); // the taps come back bit for bit
    //! [filter_io_round_trip]
    ok &= expect(written && reloaded && reloaded->coefficients() == lowPass.coefficients(),
                 std::format("FilterKernelFile round trip keeps all {} taps exactly", lowPass.coefficients().size()));

    // Magnitude responses of the three designs from 0 to 150 Hz
    std::vector<double> freqs;
    std::vector<double> gainCosine;
    std::vector<double> gainTscheb;
    std::vector<double> gainPm;
    for (int step = 0; step <= 300; ++step) {
        const double f = 0.5 * step;
        freqs.push_back(f);
        gainCosine.push_back(gain(lowPass.coefficients(), f, kSFreq));
        gainTscheb.push_back(gain(lowPassPm.coefficients(), f, kSFreq));
        gainPm.push_back(gain(parksMcClellan.coefficients, f, kSFreq));
    }
    LineChart designs;
    designs.set_title("40 Hz low-pass designs");
    designs.set_x_label("Frequency [Hz]");
    designs.set_y_label("|H(f)|");
    designs.add_series(freqs, gainCosine, "FilterKernel, cosine, 256 taps");
    designs.add_series(freqs, gainTscheb, "FilterKernel, Tschebyscheff, 256 taps");
    designs.add_series(freqs, gainPm, "ParksMcClellan, 65 taps");
    FigureWriter::save(designs.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "frequency_response", "Magnitude response of the three 40 Hz low-pass designs: 10 Hz passes, 100 Hz is stopped.");

    // The first 200 ms of the 10 + 100 Hz input, filtered at once and streamed block by block
    std::vector<double> ms;
    std::vector<double> input;
    std::vector<double> once;
    std::vector<double> stream;
    for (int t = 0; t < 200; ++t) {
        ms.push_back(t);
        input.push_back(data(0, t + 1000));
        once.push_back(filtered(0, t + 1000));
        stream.push_back(streamed(0, t + 1000 + delay));
    }
    LineChart traces;
    traces.set_title("10 Hz + 100 Hz through the 40 Hz low-pass");
    traces.set_x_label("Time [ms]");
    traces.set_y_label("Amplitude");
    traces.add_series(ms, input, "input", Color{190, 190, 190});
    traces.add_series(ms, once, "filter_data (zero phase)");
    traces.add_series(ms, stream, "OverlapAddFilter, delay removed", std::nullopt, LineStyle::Dash);
    FigureWriter::save(traces.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "filtered_signal", "filter_data and the block-wise OverlapAddFilter both keep the 10 Hz tone and remove the 100 Hz tone.");

    // The filter designer at the sampling rate of the MNE sample data
    const double sfreq = 600.614990234375;

    //! [filter_design_usage]
    FilterDesign fir; // MNE-Python's defaults: FIR window method, firwin, Hamming window, zero phase, automatic length and transitions
    Expected<DesignedFilter> bandPass = create_filter(sfreq, 1.0, 40.0, fir);
    const FilterCharacteristics firProperties = filter_characteristics(*bandPass);
    std::println("{}\n  -6 dB at {:.3f} and {:.3f} Hz, ripple {:.4f} dB, attenuation {:.1f} dB", describe_filter(*bandPass), firProperties.cutoff_6db[0],
                 firProperties.cutoff_6db[1], firProperties.passband_ripple, firProperties.stopband_attenuation);
    //! [filter_design_usage]
    // The -6 dB points of MNE-Python's zero-phase FIR lie half a transition outside the edges: 1 - 1 / 2 and 40 + 10 / 2 Hz
    ok &= expect(std::fabs(firProperties.cutoff_6db[0] - 0.5) < 0.01 && std::fabs(firProperties.cutoff_6db[1] - 45.0) < 0.05,
                 std::format("FIR -6 dB points {:.3f} and {:.3f} Hz, half a transition outside the edges", firProperties.cutoff_6db[0], firProperties.cutoff_6db[1]));

    //! [filter_design_iir_usage]
    FilterDesign butter;
    butter.family = FilterFamily::Butterworth;
    butter.order = 4;
    butter.phase = FilterPhase::Forward; // causal; FilterPhase::Zero runs it forward and backward
    Expected<DesignedFilter> causal = create_filter(sfreq, 0.0, 40.0, butter);
    FilterDesign elliptic;
    elliptic.family = FilterFamily::Elliptic;
    elliptic.order = 0; // the least order for 0.5 dB pass-band loss and 50 dB attenuation from 45 Hz on
    elliptic.passband_ripple = 0.5;
    elliptic.stopband_attenuation = 50.0;
    elliptic.h_trans_bandwidth = 5.0;
    Expected<DesignedFilter> leastOrder = create_filter(sfreq, 0.0, 40.0, elliptic);
    //! [filter_design_iir_usage]
    // One pass of a Butterworth is -3 dB at its edge (closed form 1 / sqrt(2)); the elliptic meets its specification of one
    // pass, doubled in dB by the forward-backward application
    const double atEdge = std::abs(filter_response(*causal, 40.0));
    const FilterCharacteristics ellipProperties = filter_characteristics(*leastOrder);
    ok &= expect(std::fabs(atEdge - 1.0 / std::sqrt(2.0)) < 1e-12 && filter_characteristics(*causal).stable,
                 std::format("Butterworth |H(40 Hz)| = {:.15f} = 1/sqrt(2), stable", atEdge));
    ok &= expect(leastOrder->order > 0 && ellipProperties.passband_ripple <= 2 * 0.5 + 1e-9 && ellipProperties.stopband_attenuation >= 2 * 50.0 - 1e-9,
                 std::format("elliptic of least order {}: {:.3f} dB ripple, {:.1f} dB attenuation", leastOrder->order, ellipProperties.passband_ripple,
                             ellipProperties.stopband_attenuation));

    //! [notch_design_usage]
    NotchDesign lines; // mne.filter.notch_filter's defaults: stop bands f / 200 wide, 1 Hz of transitions
    Expected<DesignedFilter> notch = create_notch_filter(sfreq, {60.0, 120.0, 180.0}, lines);
    const std::vector<double> removed = filter_characteristics(*notch).notch_attenuation; // dB at 60, 120 and 180 Hz
    //! [notch_design_usage]
    ok &= expect(removed.size() == 3 && *std::ranges::min_element(removed) > 40.0, std::format("notch: {:.1f} dB at 60 Hz", removed[0]));

    //! [apply_filter_usage]
    const int samples = 6000;
    mne::Matrix<double> mixed(1, samples);
    for (int t = 0; t < samples; ++t) {
        mixed[0, t] = std::sin(2.0 * kPi * 10.0 * t / sfreq) + std::sin(2.0 * kPi * 60.0 * t / sfreq);
    }
    const auto filteredBand = apply_filter(*bandPass, mixed);
    const auto clean = apply_filter(*notch, filteredBand);
    //! [apply_filter_usage]
    double cleanError = 0.0;
    for (int t = 2000; t < 4000; ++t) {
        cleanError = std::max(cleanError, std::fabs(clean[0, t] - std::sin(2.0 * kPi * 10.0 * t / sfreq)));
    }
    ok &= expect(cleanError < 0.01, std::format("band-pass and notch keep 10 Hz and remove 60 Hz (max error {:g})", cleanError));

    //! [fir_design_usage]
    const auto hamming = firwin(101, 0.2, FilterWindow::Hamming);                                 // scipy.signal.firwin(101, 0.2)
    const auto equiripple = remez(101, {0.0, 40.0, 60.0, 300.0}, {1.0, 0.0}, {1.0, 10.0}, sfreq); // scipy.signal.remez
    const auto minimum = minimum_phase(hamming, false);                                           // scipy.signal.minimum_phase(h, half=False)
    const double beta = kaiser_beta(60.0);                                                        // scipy.signal.kaiser_beta(60)
    //! [fir_design_usage]
    ok &= expect(std::fabs(std::accumulate(hamming.view().begin(), hamming.view().end(), 0.0) - 1.0) < 1e-12 && equiripple && std::fabs(beta - 0.1102 * (60.0 - 8.7)) < 1e-12 && minimum.size() == 101,
                 "firwin has unit gain at 0 Hz, remez converges, kaiser_beta(60) = 0.1102 (60 - 8.7)");

    //! [iir_design_usage]
    Expected<ZeroPoleGain> zpk = iirfilter_zpk(4, {40.0 / (sfreq / 2.0)}, FilterBand::LowPass, IirFamily::ChebyshevI, 0.5, 0.0); // scipy.signal.cheby1(4, 0.5, ...)
    const std::vector<IIRBiquad> sections = zpk_to_sos(*zpk);                                                                    // zpk2sos, pairing "nearest"
    Expected<IirOrder> order = iir_order(IirFamily::Butterworth, {0.1}, {0.2}, 1.0, 40.0);                                       // scipy.signal.buttord
    const IIRBiquad line = iirnotch(60.0, 30.0, sfreq);                                                                          // scipy.signal.iirnotch
    //! [iir_design_usage]
    ok &= expect(sections.size() == 2 && order && order->order == 8 && std::abs(sos_response({line}, 60.0, sfreq)) < 1e-12,
                 std::format("cheby1 of order 4 in {} sections, buttord gives order {}, iirnotch removes 60 Hz", sections.size(), order ? order->order : 0));

    //! [raw_filter_usage]
    RawFilter settings; // raw.filter(1, 40, method="iir", iir_params=dict(order=4, ftype="butter")) then raw.notch_filter([60])
    settings.highpass = 1.0;
    settings.lowpass = 40.0;
    settings.notch = {60.0};
    settings.design.family = FilterFamily::Butterworth;
    auto recording = mixed;
    const std::vector<int> picks{0}; // select only signal channels, leaving triggers intact
    const auto designed = filter_raw_in_place(recording, sfreq, settings, picks);
    const JSONObject stored = raw_filter_json(settings); // as MNE Browse stores it; raw_filter_from_json reads it back
    //! [raw_filter_usage]
    ok &= expect(designed && designed->band && designed->notch && raw_filter_from_json(JSONValue(stored)) == settings,
                 "filter_raw_in_place applies the band filter and notch to the selected channel and the JSON round trip keeps every parameter");

    //! [filter_response_figure_usage]
    FilterResponseFigure figure;
    figure.set_filters({&*bandPass, &*notch}, "FIR 1-40 Hz (firwin, Hamming, zero phase) and notch at 60, 120, 180 Hz");
    figure.resize(1000, 700);
    //! [filter_response_figure_usage]
    const FontTextMetrics metrics(FontLibrary::shared());
    FigureWriter::save(figure.picture(1000, 700, metrics, Font{}), "filter_design_fir",
                       "The band-pass and notch as applied to the sample data: magnitude in dB re 1 with the pass-band edges and line frequencies "
                       "(solid), the stop-band edges (dashed) and the -3 and -6 dB levels, the group delay (none: zero phase) and the impulse response.");
    FilterResponseFigure causalFigure;
    causalFigure.set_filters({&*causal}, "IIR Butterworth low-pass 40 Hz, order 4, forward only (causal)");
    FigureWriter::save(causalFigure.picture(1000, 700, metrics, Font{}), "filter_design_butterworth",
                       "A causal fourth-order Butterworth low-pass at 40 Hz: -3 dB at the edge, a group delay that grows towards the edge, an impulse "
                       "response that starts at 0 s.");
    FilterResponseFigure ellipticFigure;
    ellipticFigure.set_filters({&*leastOrder}, std::format("IIR elliptic low-pass 40 Hz of least order ({}), forward-backward", leastOrder->order));
    FigureWriter::save(ellipticFigure.picture(1000, 700, metrics, Font{}), "filter_design_elliptic",
                       "An elliptic low-pass of the least order for 0.5 dB loss and 50 dB attenuation from 45 Hz, forward and backward: twice the dB, "
                       "no delay, a symmetric impulse response.");

    std::println("{}", ok ? "All dsp filter checks passed." : "dsp filter checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
