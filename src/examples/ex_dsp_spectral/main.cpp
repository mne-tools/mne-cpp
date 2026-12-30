//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Spectral and filtering tools of the dsp library on signals with known content.
 *
 * The test signal is a 20 Hz sine plus a weaker 55 Hz sine. Expected values
 * come from SciPy (DPSS concentration ratios, Butterworth sections and gain,
 * peak finding), MNE-Python 1.11 (multitaper PSD) or closed forms. The
 * example exits non-zero if any value disagrees.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <format>
#include <initializer_list>
#include <print>
#include <span>
#include <vector>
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
constexpr double kSFreq = 200.0;

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

//=============================================================================================================

double maxError(const VectorXd& actual, std::initializer_list<double> expected)
{
    double err = actual.size() == static_cast<Index>(expected.size()) ? 0.0 : 1e300;
    int k = 0;
    for (double value : expected) {
        if (k < actual.size()) {
            err = std::max(err, std::fabs(actual(k) - value));
        }
        ++k;
    }
    return err;
}

//=============================================================================================================

double frequencyOfMax(const RowVectorXd& values, const RowVectorXd& freqs)
{
    Index peak = 0;
    values.maxCoeff(&peak);
    return freqs(peak);
}

//=============================================================================================================

double gainAt(const std::vector<IIRBiquad>& sos, double freq)
{
    const std::complex<double> z = std::polar(1.0, -2.0 * kPi * freq / kSFreq); // z^-1
    std::complex<double> h(1.0, 0.0);
    for (const IIRBiquad& s : sos) {
        h *= (s.b0 + s.b1 * z + s.b2 * z * z) / (1.0 + s.a1 * z + s.a2 * z * z);
    }
    return std::abs(h);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    bool ok = true;

    const int n = 400;
    RowVectorXd signal(n);
    for (int t = 0; t < n; ++t) {
        signal(t) = std::sin(2.0 * kPi * 20.0 * t / kSFreq) + 0.5 * std::sin(2.0 * kPi * 55.0 * t / kSFreq);
    }

    //! [dpss_compute]
    const DPSS dpss = DPSS::compute(64, 2.5, 4); // N = 64 samples, NW = 2.5, 4 tapers
    //! [dpss_compute]
    // scipy.signal.windows.dpss(64, 2.5, 4, return_ratios=True)
    const double dpssErr = maxError(dpss.vecEigenvalues, {0.9999972774351693, 0.9998465484588153, 0.9962668597877571, 0.9524259615013084});
    ok &= expect(dpss.matTapers.rows() == 4 && dpssErr < 1e-8, std::format("DPSS concentration ratios = scipy (max error {:g})", dpssErr));
    ok &= expect((dpss.matTapers * dpss.matTapers.transpose() - MatrixXd::Identity(4, 4)).cwiseAbs().maxCoeff() < 1e-10,
                 "DPSS tapers are orthonormal");

    //! [multitaper_psd_compute]
    const Spectrum psd = Spectrum::multitaper(signal, kSFreq, 2.0); // NW = 2, i.e. +-1 Hz resolution
    const double binWidth = psd.vecFreqs(1) - psd.vecFreqs(0);
    const double power = psd.matPsd.row(0).sum() * binWidth; // one-sided PSD integrates to the variance
    //! [multitaper_psd_compute]
    // mne.time_frequency.psd_array_multitaper(bandwidth=4 Hz, adaptive=False): 20 Hz 0.31659, 55 Hz 0.079135
    const double psd20 = psd.matPsd(0, 40);
    const double psd55 = psd.matPsd(0, 110);
    ok &= expect(frequencyOfMax(psd.matPsd.row(0), psd.vecFreqs) == 20.0 && std::fabs(psd20 - 0.316593412495819) < 1e-3 && std::fabs(psd55 - 0.07913494397010905) < 1e-3 && std::fabs(power - 0.625) < 0.01,
                 std::format("multitaper PSD at 20/55 Hz {:g}/{:g} = mne, integral {:g}", psd20, psd55, power));

    //! [multitaper_tfr_compute]
    const AverageTFR tfr = AverageTFR::multitaperSlidingWindow(signal, kSFreq, 128, 32); // 128-sample windows, 32-sample hop
    //! [multitaper_tfr_compute]
    const RowVectorXd tfrMean = tfr.tfrData[0].rowwise().mean().transpose();
    ok &= expect(std::fabs(frequencyOfMax(tfrMean, tfr.vecFreqs) - 20.0) < 2.0 && tfr.vecTimes.size() == tfr.tfrData[0].cols(),
                 std::format("multitaper TFR: {} windows, strongest band near 20 Hz", tfr.vecTimes.size()));

    //! [morlet_tfr_compute]
    RowVectorXd morletFreqs(3);
    morletFreqs << 20.0, 35.0, 55.0;
    const AverageTFR morlet = AverageTFR::morlet(signal, kSFreq, morletFreqs, 7.0);
    //! [morlet_tfr_compute]
    const VectorXd middle = morlet.tfrData[0].col(n / 2);
    // Power of a sine of amplitude A is ~ A^2 times a common wavelet gain: 20 Hz carries 4x the 55 Hz power
    ok &= expect(middle(0) > 3.0 * middle(2) && middle(2) > 10.0 * middle(1),
                 std::format("Morlet power at 20/35/55 Hz: {:g} / {:g} / {:g}", middle(0), middle(1), middle(2)));

    //! [spectrogram_make]
    const MatrixXd spectrogram = Spectrogram::make_spectrogram(signal.transpose(), 64); // frequency bins x samples
    //! [spectrogram_make]
    ok &= expect(spectrogram.cols() == n && spectrogram.rows() > 0 && spectrogram.allFinite(),
                 std::format("spectrogram is {} x {} and finite", spectrogram.rows(), spectrogram.cols()));

    //! [csd_compute]
    MatrixXd twoChannels(2, n);
    twoChannels.row(0) = signal;
    for (int t = 0; t < n; ++t) {
        twoChannels(1, t) = std::cos(2.0 * kPi * 20.0 * t / kSFreq); // 20 Hz, 90 degrees ahead of channel 0
    }
    const CrossSpectralDensity csd = CrossSpectralDensity::multitaper(twoChannels, kSFreq, 18.0, 22.0, 2.0);
    const std::complex<double> cross = csd.matCsd(0, 1);
    //! [csd_compute]
    ok &= expect(csd.matCsd.rows() == 2 && std::fabs(std::fabs(std::arg(cross)) - kPi / 2.0) < 0.1,
                 std::format("CSD phase between sine and cosine at 20 Hz: {:g} rad (pi/2)", std::arg(cross)));

    //! [resample_usage]
    const auto downsampled = Resample::resample({signal.data(), n}, 100.0, kSFreq); // 200 Hz -> 100 Hz
    //! [resample_usage]
    // 55 Hz is above the new Nyquist (50 Hz) and must be removed; the 20 Hz sine stays
    double resampleErr = 0.0;
    for (std::size_t t = 20; t + 20 < downsampled.size(); ++t) {
        const double expected20 = std::sin(2.0 * kPi * 20.0 * static_cast<double>(t) / 100.0);
        resampleErr = std::max(resampleErr, std::abs(downsampled[t] - expected20));
    }
    ok &= expect(downsampled.size() == n / 2 && resampleErr < 0.05,
                 std::format("resampled to 100 Hz: 20 Hz kept, 55 Hz removed (max error {:g})", resampleErr));

    //! [iir_filter_usage]
    const std::vector<IIRBiquad> sos = IIRFilter::designButterworth(4, IIRFilter::LowPass, 30.0, 0.0, kSFreq);
    const std::span<const double> samples(signal.data(), n);
    const auto lowPassed = IIRFilter::applyZeroPhase(samples, sos); // forward-backward, no phase shift
    //! [iir_filter_usage]
    // scipy.signal.butter(4, 30, 'low', fs=200, output='sos') and sosfreqz: |H| = 0.99996, 0.70711, 0.01878
    ok &= expect(sos.size() == 2 && std::fabs(gainAt(sos, 10.0) - 0.9999564172449813) < 1e-9 && std::fabs(gainAt(sos, 30.0) - 0.7071067811865477) < 1e-9 && std::fabs(gainAt(sos, 60.0) - 0.018777212012474308) < 1e-9,
                 "Butterworth gain at 10/30/60 Hz = scipy");
    RowVectorXd only20(n);
    for (int t = 0; t < n; ++t) {
        only20(t) = std::sin(2.0 * kPi * 20.0 * t / kSFreq);
    }
    // scipy.signal.sosfiltfilt deviates from the 20 Hz sine by 0.02593 in the interior (|H(20 Hz)|^2 < 1)
    double lowPassErr = 0.0;
    for (int t = 50; t < n - 50; ++t) {
        lowPassErr = std::max(lowPassErr, std::abs(lowPassed[t] - only20(t)));
    }
    ok &= expect(std::fabs(lowPassErr - 0.02592545936305224) < 1e-3,
                 std::format("zero-phase low-pass: 55 Hz removed, 20 Hz in phase (deviation {:g}, scipy 0.02593)", lowPassErr));

    //! [iir_stream_usage]
    // Online: the same low-pass, causal, applied to blocks as they arrive (e.g. from an acquisition stream).
    IIRStreamFilter online(sos, 1);
    std::vector<double> stream(samples.begin(), samples.end());
    for (std::size_t at = 0; at < stream.size(); at += 37) {
        const auto count = std::min<std::size_t>(37, stream.size() - at);
        ok &= online.process(MatrixView<double>(stream.data() + at, 1, count));
    }
    //! [iir_stream_usage]
    ok &= expect(stream == IIRFilter::applySos(samples, sos), "block-wise streaming filter = one pass, bit for bit");

    constexpr double trace[] = {0, 1, 0, 3, 0, 2, 0, 5, 1, 0};
    const std::vector<std::pair<int, double>> allPeaks = peak_finder(trace);
    PeakFinderParams params;
    params.dProminence = 2.5;
    const std::vector<std::pair<int, double>> strongPeaks = peak_finder(trace, params);
    const auto prominences = peak_prominences(trace, std::array{1, 3, 5, 7});
    // scipy.signal.find_peaks / peak_prominences
    ok &= expect(allPeaks.size() == 4 && allPeaks[3].first == 7 && strongPeaks.size() == 2 && strongPeaks[0].first == 3 && std::ranges::equal(prominences, std::array{1.0, 3.0, 2.0, 5.0}),
                 "peaks [1, 3, 5, 7], prominences [1, 3, 2, 5], prominence >= 2.5 keeps [3, 7] (scipy)");

    const auto toVector = [](const auto& v) {
        return std::vector<double>(v.data(), v.data() + v.size());
    };

    LineChart psdPlot;
    psdPlot.set_title("Multitaper PSD of 20 Hz + 0.5 x 55 Hz");
    psdPlot.set_data(toVector(psd.vecFreqs), toVector(RowVectorXd(psd.matPsd.row(0))));
    psdPlot.set_x_label("Frequency [Hz]");
    psdPlot.set_y_label("Power spectral density [a.u.\u00b2/Hz]");
    FigureWriter::save(psdPlot.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "multitaper_psd", "Spectrum::multitaper: peaks at 20 and 55 Hz with a quarter of the power at 55 Hz, as the amplitudes 1 and 0.5 predict.");

    // Morlet power over 5-95 Hz: two horizontal bands
    const RowVectorXd scanFreqs = RowVectorXd::LinSpaced(46, 5.0, 95.0);
    const AverageTFR scan = AverageTFR::morlet(signal, kSFreq, scanFreqs, 7.0);
    MatrixXd morletPower = scan.tfrData[0].colwise().reverse(); // highest frequency in the first row, drawn at the top
    ImagePlot tfrImage;
    tfrImage.set_data(morletPower);
    tfrImage.set_colormap("viridis");
    tfrImage.set_title("Morlet power, 7 cycles");
    tfrImage.set_x_label("Time [s]");
    tfrImage.set_y_label("Frequency [Hz]");
    tfrImage.set_colorbar_label("Power");
    tfrImage.set_extent(0.0, (n - 1) / kSFreq, scanFreqs(0), scanFreqs(scanFreqs.size() - 1)); // bottom row 5 Hz, top 95 Hz
    FigureWriter::save(tfrImage.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "morlet_tfr", "AverageTFR::morlet from 5 to 95 Hz: constant power in the 20 Hz and 55 Hz bands, blurred at the edges by the wavelet length.");

    std::vector<double> times(n);
    for (int t = 0; t < n; ++t) {
        times[t] = t / kSFreq;
    }
    const auto mid = [](const std::vector<double>& v, int from, int count) {
        return std::vector<double>(v.begin() + from, v.begin() + from + count);
    };
    LineChart butterworth;
    butterworth.set_title("Zero-phase 4th-order Butterworth low-pass at 30 Hz");
    butterworth.set_x_label("Time [s]");
    butterworth.set_y_label("Amplitude");
    butterworth.add_series(mid(times, 100, 100), mid(toVector(signal), 100, 100), "input", Color{190, 190, 190});
    butterworth.add_series(mid(times, 100, 100), mid(lowPassed, 100, 100), "applyZeroPhase");
    butterworth.add_series(mid(times, 100, 100), mid(toVector(only20), 100, 100), "20 Hz component", std::nullopt, LineStyle::Dash);
    FigureWriter::save(butterworth.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "butterworth", "IIRFilter::applyZeroPhase removes the 55 Hz tone and leaves the 20 Hz tone in phase.");

    std::println("{}", ok ? "All dsp spectral checks passed." : "dsp spectral checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
