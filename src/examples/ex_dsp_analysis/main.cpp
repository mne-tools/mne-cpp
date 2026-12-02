//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    DSP library: Welch PSD, FIR filtering, peak finding, envelope correlation, SPHARA and simulation.
 *
 * Every check runs on a synthetic signal and compares with SciPy 1.15
 * (signal.welch, signal.find_peaks, signal.peak_prominences, signal.hilbert)
 * or a closed form. Exits non-zero on any mismatch. With MNE_CPP_FIGURE_DIR set, the Welch spectra with their
 * detected peaks and the envelope correlation matrices are written there as figures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/connectivity/metrics/amplitude_envelope_correlation.h>
#include <mne/dsp/filter/filter_kernel.h>
#include <mne/dsp/filter/fir_filter.h>
#include <mne/dsp/peak_finder.h>
#include <mne/dsp/simulate.h>
#include <mne/dsp/sphara.h>
#include <mne/dsp/tfr/spectrum.h>

#include <mne/inv/inv_source_estimate.h>

#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/image_plot.h>
#include <mne/viz/figures/line_chart.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <cstdlib>
#include <format>
#include <print>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

constexpr double kPi = 3.14159265358979323846;

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

std::vector<int> indices(const std::vector<std::pair<int, double>>& peaks)
{
    std::vector<int> out;
    out.reserve(peaks.size());
    for (const auto& peak : peaks) {
        out.push_back(peak.first);
    }
    return out;
}

/** Spectral amplitude of @p signal at @p freqHz, by projection onto sin/cos. */
double toneAmplitude(const RowVectorXd& signal, double freqHz, double sFreq)
{
    double re = 0.0;
    double im = 0.0;
    for (Index n = 0; n < signal.size(); ++n) {
        re += signal(n) * std::cos(2.0 * kPi * freqHz * static_cast<double>(n) / sFreq);
        im += signal(n) * std::sin(2.0 * kPi * freqHz * static_cast<double>(n) / sFreq);
    }
    return 2.0 * std::hypot(re, im) / static_cast<double>(signal.size());
}

std::vector<double> values(const RowVectorXd& row)
{
    return {row.data(), row.data() + row.size()};
}

/** Draws @p panel into @p figure with its top-left corner at (@p x, @p y). */
void place(viz::DisplayList& figure, const viz::DisplayList& panel, double x, double y)
{
    const viz::Affine2D shift = viz::Affine2D::translation(x, y);
    figure.commands.reserve(figure.commands.size() + panel.commands.size());
    for (viz::Command command : panel.commands) {
        command.transform = command.transform * shift;
        for (viz::Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        figure.commands.push_back(std::move(command));
    }
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    bool ok = true;

    // sin(10 Hz) + 0.5 cos(40 Hz) at 250 Hz for 4 s
    const double sFreq = 250.0;
    RowVectorXd tones(1000);
    for (int n = 0; n < tones.size(); ++n) {
        tones(n) = std::sin(2.0 * kPi * 10.0 * n / sFreq) + 0.5 * std::cos(2.0 * kPi * 40.0 * n / sFreq);
    }

    //! [welch_psd_compute]
    const Spectrum welch = Spectrum::welch(tones, sFreq, 250, 0.5, Spectrum::Hann); // 1 Hz bins, 50 % overlap
    // welch.matPsd: n_channels x 126 one-sided PSD (unit^2/Hz); welch.vecFreqs: 0 ... 125 Hz
    //! [welch_psd_compute]
    // mne.time_frequency.psd_array_welch(x, 250, n_fft=250, n_overlap=125, window="hann")
    ok &= expect(welch.vecFreqs.size() == 126 && std::fabs(welch.matPsd(0, 10) - 0.3333333333333334) < 1e-9 && std::fabs(welch.matPsd(0, 40) - 0.08333333333333323) < 1e-9 && std::fabs(welch.matPsd.sum() - 0.6250000000000001) < 1e-9,
                 std::format("Spectrum::welch: P(10 Hz) = {:g}, P(40 Hz) = {:g} match mne psd_array_welch", welch.matPsd(0, 10), welch.matPsd(0, 40)));

    //! [fir_filter_usage]
    FilterKernel lowPass = FIRFilter::design(256, FIRFilter::LowPass, 20.0, 0.0, sFreq, 5.0); // order, type, cutoff(s), Hz, transition
    const RowVectorXd smooth = FIRFilter::applyZeroPhase(tones, lowPass);
    //! [fir_filter_usage]
    const double kept = toneAmplitude(smooth.segment(250, 500), 10.0, sFreq);
    const double removed = toneAmplitude(smooth.segment(250, 500), 40.0, sFreq);
    ok &= expect(smooth.size() == tones.size() && std::fabs(kept - 1.0) < 0.02 && removed < 0.01,
                 std::format("FIRFilter 20 Hz low-pass keeps 10 Hz ({:.4f}) and removes 40 Hz ({:.4f})", kept, removed));

    //! [fir_filter_mne_usage]
    const RowVectorXd mneKernel = FIRFilter::designMne(sFreq, -1.0, 20.0);   // mne.filter.create_filter defaults: 165 taps
    const MatrixXd mneLow = FIRFilter::filterData(tones, sFreq, -1.0, 20.0); // mne.filter.filter_data(x, 250, None, 20)
    //! [fir_filter_mne_usage]
    // mne.filter.filter_data(tones, 250, None, 20, fir_design="firwin"): y[500] = 1.252432598430886e-4, sum |y| = 635.2187231296152
    ok &= expect(mneKernel.size() == 165 && std::fabs(mneLow(0, 500) - 1.252432598430886e-4) < 1e-12 && std::fabs(mneLow.cwiseAbs().sum() - 635.2187231296152) < 1e-9,
                 std::format("FIRFilter::filterData = mne.filter.filter_data (y[500] = {:.12g})", mneLow(0, 500)));

    // sin(t/40) + 0.3 sin(t/7) + slow drift
    VectorXd wave(200);
    for (int t = 0; t < wave.size(); ++t) {
        wave(t) = std::sin(2.0 * kPi * t / 40.0) + 0.3 * std::sin(2.0 * kPi * t / 7.0) + 0.002 * t;
    }

    //! [peak_finder_usage]
    PeakFinderParams params;
    params.dMinHeight = 0.5; // like scipy.signal.find_peaks(height=0.5, distance=30)
    params.iMinDistance = 30;
    const std::vector<std::pair<int, double>> peaks = peakFinder(wave, params); // (sample, value), sorted by sample
    const VectorXd prominence = peakProminences(wave, {2, 9, 15});
    //! [peak_finder_usage]
    PeakFinderParams byProminence;
    byProminence.dProminence = 0.5;
    PeakFinderParams byDistance;
    byDistance.iMinDistance = 10;
    ok &= expect(indices(peaks) == std::vector<int>({9, 51, 92, 128, 170}) && indices(peakFinder(wave, byProminence)) == std::vector<int>({9, 51, 92, 128, 170}) && indices(peakFinder(wave, byDistance)) == std::vector<int>({9, 22, 37, 51, 64, 79, 92, 114, 128, 141, 156, 170, 183, 198}) && (prominence - Vector3d(0.18086696, 1.298166714, 0.289199146)).cwiseAbs().maxCoeff() < 1e-8,
                 "peakFinder (height, distance, prominence) and peakProminences match scipy");

    // a and b share a 1/128 envelope; c has its own 1/50 envelope
    MatrixXd envelopeSignals(3, 256);
    for (int m = 0; m < 256; ++m) {
        envelopeSignals(0, m) = std::sin(2.0 * kPi * m / 16.0) * (1.0 + 0.8 * std::sin(2.0 * kPi * m / 128.0));
        envelopeSignals(1, m) = std::cos(2.0 * kPi * m / 16.0 + 0.3) * (1.0 + 0.8 * std::sin(2.0 * kPi * m / 128.0 + 0.2));
        envelopeSignals(2, m) = std::sin(2.0 * kPi * m / 12.0) * (1.0 + 0.8 * std::cos(2.0 * kPi * m / 50.0));
    }

    //! [amplitude_envelope_correlation_compute]
    const MatrixXd aec = AmplitudeEnvelopeCorrelation::compute(envelopeSignals);                   // Pearson r of Hilbert envelopes
    const MatrixXd aecOrth = AmplitudeEnvelopeCorrelation::computeOrthogonalized(envelopeSignals); // leakage-corrected
    //! [amplitude_envelope_correlation_compute]
    // numpy corrcoef(|scipy.signal.hilbert(x)|): r(a,b) = 0.98006658, r(a,c) = -0.00701172; orthogonalized r(a,c) = 0.09799620
    ok &= expect(std::fabs(aec(0, 1) - 0.9800665778412415) < 1e-9 && std::fabs(aec(0, 2) + 0.007011719607347298) < 1e-9 && std::fabs(aecOrth(0, 2) - 0.09799619541278072) < 1e-9 && aecOrth(0, 1) > 0.98,
                 std::format("AmplitudeEnvelopeCorrelation: r(a,b) = {:.6f}, r(a,c) = {:.6f} match scipy", aec(0, 1), aec(0, 2)));

    // Orthonormal basis of a 6-channel layout: constant pattern plus a gradient
    MatrixXd basis = MatrixXd::Zero(3, 3);
    basis.col(0).setConstant(1.0 / std::sqrt(3.0));
    basis.col(1) << -1.0 / std::sqrt(2.0), 0.0, 1.0 / std::sqrt(2.0);
    basis.col(2) << 1.0 / std::sqrt(6.0), -2.0 / std::sqrt(6.0), 1.0 / std::sqrt(6.0);

    //! [sphara_projector_usage]
    const VectorXi channels = (VectorXi(3) << 1, 3, 5).finished();         // rows the basis belongs to
    const MatrixXd projector = makeSpharaProjector(basis, channels, 6, 1); // keep the first basis function
    //! [sphara_projector_usage]
    VectorXd sample(6);
    sample << 7.0, 1.0, 7.0, 2.0, 7.0, 6.0;
    const VectorXd filtered = projector * sample;
    ok &= expect((filtered - (VectorXd(6) << 7.0, 3.0, 7.0, 3.0, 7.0, 3.0).finished()).cwiseAbs().maxCoeff() < 1e-12,
                 "SPHARA projector replaces channels 1, 3, 5 by their mean and leaves the others");

    //! [simulate_stc_usage]
    const VectorXi vertices = VectorXi::LinSpaced(5, 100, 104);
    MatrixXd waveforms(2, 4);
    waveforms << 1.0, 2.0, 3.0, 4.0,
        -1.0, 0.0, 1.0, 0.0;
    const mne::InvSourceEstimate stc = simulateStcFromWaveforms(waveforms, (VectorXi(2) << 101, 104).finished(), vertices, 0.0f, 0.01f);

    SimulateSTCParams gaussians; // one Gaussian bump per active vertex, seeded
    gaussians.sfreq = 200.0f;
    gaussians.duration = 0.5f;
    const mne::InvSourceEstimate random = simulateStc((VectorXi(1) << 102).finished(), vertices, gaussians);
    //! [simulate_stc_usage]
    ok &= expect(stc.data.rows() == 5 && stc.data.row(1) == waveforms.row(0) && stc.data.row(4) == waveforms.row(1) && stc.data.row(0).isZero() && std::fabs(stc.tstep - 0.01f) < 1e-7f && random.data.cols() == 100 && std::fabs(random.data.row(2).maxCoeff() - 1.0) < 0.01 && random.data.row(0).isZero(),
                 "simulateStcFromWaveforms places rows on their vertices; simulateStc draws a unit Gaussian bump");

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};

    // Welch spectra up to 60 Hz of the two tones before and after the 20 Hz low-pass, peaks found on the spectra
    const int shown = 61;
    const Spectrum lowPassed = Spectrum::welch(smooth, sFreq, 250, 0.5, Spectrum::Hann);
    const RowVectorXd freqs = welch.vecFreqs.head(shown);
    const RowVectorXd psd = welch.matPsd.row(0).head(shown);
    PeakFinderParams onSpectrum;
    onSpectrum.dMinHeight = 0.1 * psd.maxCoeff();
    viz::LineChart spectra;
    spectra.set_title("Welch PSD of sin 10 Hz + 0.5 cos 40 Hz");
    spectra.set_x_label("frequency (Hz)");
    spectra.set_y_label("PSD (unit\u00b2/Hz)");
    spectra.add_series(values(freqs), values(psd), "original");
    spectra.add_series(values(freqs), values(lowPassed.matPsd.row(0).head(shown)), "20 Hz FIR low-pass", viz::Color{230, 120, 0});
    std::string peakLabel = "peakFinder";
    for (const auto& [bin, power] : peakFinder(psd.transpose(), onSpectrum)) {
        spectra.add_series({freqs(bin), freqs(bin)}, {0.0, power}, std::exchange(peakLabel, std::string()), viz::Color{200, 0, 0}, viz::LineStyle::Dash);
    }
    viz::FigureWriter::save(spectra.render(900, 480, metrics, font), "welch_peaks",
                            "Welch PSD of the two tones with the peaks peakFinder detects at 10 and 40 Hz (red); the 20 Hz FIR low-pass keeps 10 Hz and removes 40 Hz.");

    // Envelope correlation of the three signals, plain and orthogonalized, side by side
    viz::DisplayList matrices{900, 450, viz::Color::white(), {}};
    for (const auto& [matrix, title, x] : {std::tuple{&aec, "Envelope correlation", 0.0}, std::tuple{&aecOrth, "Orthogonalized envelope correlation", 450.0}}) {
        const MatrixXd rowMajor = matrix->transpose(); // Eigen stores columns; ImagePlot reads rows
        viz::ImagePlot plot;
        plot.set_data(3, 3, std::vector<double>(rowMajor.data(), rowMajor.data() + rowMajor.size()));
        plot.set_colormap("RedBlue");
        plot.set_color_range(-1.0, 1.0);
        plot.set_title(title);
        plot.set_x_label("signal (0 = a, 1 = b, 2 = c)");
        plot.set_y_label("signal");
        plot.set_colorbar_label("r");
        place(matrices, plot.render(450, 450, metrics, font), x, 0.0);
    }
    viz::FigureWriter::save(matrices, "envelope_correlation",
                            std::format("Amplitude envelope correlation of three signals: a and b share an envelope (r = {:.2f}), c has its own (r = {:.2f}); "
                                        "after orthogonalization (right) the a-b coupling stays at r = {:.2f}.",
                                        aec(0, 1), aec(0, 2), aecOrth(0, 1)));

    std::println("{}", ok ? "All dsp analysis checks passed." : "dsp analysis checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
