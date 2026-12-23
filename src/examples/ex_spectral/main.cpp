//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Daniel Strohmeier <daniel.strohmeier@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     March, 2018
 * @brief    Multitaper spectra, power spectral density and cross-spectral density of random test signals.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/base/base.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <complex>
#include <numbers>
#include <numeric>
#include <random>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne;

//=============================================================================================================
// MAIN
//=============================================================================================================

//=============================================================================================================
/**
 * The function main marks the entry point of the program.
 * By default, main has the storage class extern.
 *
 * @param[in] argc (argument count) is an integer that indicates how many arguments were entered on the command line when the program was started.
 * @param[in] argv (argument vector) is an array of pointers to arrays of character objects. The array objects are null-terminated strings, representing the arguments that were entered on the command line when the program was started.
 * @return the value that was set to exit() (which is 0 if exit() is called via quit()).
 */
int main(int argc, char* argv[])
{
    // Generate input data
    constexpr int iNSamples = 500;
    constexpr double dSampFreq = 23.0;
    Matrix<double> inputData(2, iNSamples);
    std::mt19937 engine(42);
    for (int n = 0; n < iNSamples; ++n) {
        const double phase = 2.0 * std::numbers::pi * n / iNSamples;
        inputData[0, n] = random_uniform(engine, -1.0, 1.0) + 10.0 * (std::sin(10 * phase) + std::sin(100 * phase) + std::sin(200 * phase));
        inputData[1, n] = random_uniform(engine, -1.0, 1.0) + 10.0 * (std::sin(50 * phase) + std::sin(100 * phase) + std::sin(150 * phase));
    }

    const auto [tapers, weights] = Multitaper::generateTapers(iNSamples);
    constexpr int iNfft = iNSamples;
    const auto frequencies = Multitaper::calculateFFTFreqs(iNfft, dSampFreq);
    const std::vector<double> freqs(frequencies.view().begin(), frequencies.view().end());

    LineChart plotWindow;
    plotWindow.set_title("Hanning window");
    plotWindow.set_data(std::vector<double>(tapers.data_handle(), tapers.data_handle() + iNSamples));
    plotWindow.set_x_label("Sample");
    plotWindow.set_y_label("Weight");

    const auto spectra = Multitaper::computeTaperedSpectraMatrix(inputData, tapers, iNfft);
    const auto& seed = spectra[0];
    const auto psd = Multitaper::psdFromTaperedSpectra(seed, weights, iNfft, dSampFreq);
    const auto autoCsd = Multitaper::csdFromTaperedSpectra(seed, seed, weights, weights, iNfft, dSampFreq);
    const auto crossCsd = Multitaper::csdFromTaperedSpectra(seed, spectra[1], weights, weights, iNfft, dSampFreq);

    // With one taper the PSD is the squared spectrum, doubled except at DC and Nyquist.
    std::vector<double> psdTest(psd.size()), psdTest2(psd.size()), csd(psd.size());
    for (std::size_t k = 0; k < psd.size(); ++k) {
        const double scale = k == 0 || 2 * k == iNfft ? 1.0 : 2.0;
        psdTest[k] = scale * std::norm(seed[0, k]) / dSampFreq;
        psdTest2[k] = autoCsd[k].real();
        csd[k] = crossCsd[k].real();
    }

    // Compare all three sums to the energy of the tapered signal (Parseval).
    double energy = 0.0;
    for (int n = 0; n < iNSamples; ++n) {
        const double sample = inputData[0, n] * tapers[0, n];
        energy += sample * sample;
    }
    Log::debug("{}", std::accumulate(psd.view().begin(), psd.view().end(), 0.0));
    Log::debug("{}", std::accumulate(psdTest.begin(), psdTest.end(), 0.0));
    Log::debug("{}", std::accumulate(psdTest2.begin(), psdTest2.end(), 0.0));
    Log::debug("{}", energy * iNfft / dSampFreq);

    //Plot the PSD of channel 0 computed three ways: they coincide, so the later ones are dashed and dotted
    LineChart plotPsd;
    plotPsd.set_title("PSD of channel 0, computed three ways");
    plotPsd.set_x_label("Frequency [Hz]");
    plotPsd.set_y_label("Power spectral density [a.u.\u00b2/Hz]");
    plotPsd.add_series(freqs, std::vector<double>(psd.view().begin(), psd.view().end()), "psdFromTaperedSpectra");
    plotPsd.add_series(freqs, psdTest, "|spectrum|\u00b2, one-sided", std::nullopt, LineStyle::Dash);
    plotPsd.add_series(freqs, psdTest2, "Re csdFromTaperedSpectra(x, x)", std::nullopt, LineStyle::Dot);

    //Plot real part of the CSD between channels 0 and 1
    LineChart plotCsd;
    plotCsd.set_title("Real part of the CSD of channels 0 and 1");
    plotCsd.set_data(freqs, csd);
    plotCsd.set_x_label("Frequency [Hz]");
    plotCsd.set_y_label("Cross-spectral density [a.u.\u00b2/Hz]");

    FigureWriter::save(plotWindow.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "hanning", "The single Hanning taper applied before the FFT.");
    FigureWriter::save(plotPsd.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "psd", "PSD of channel 0 (sines at 0.46, 4.6 and 9.2 Hz) from the tapered spectrum, by hand and as the CSD of the signal with itself: the three curves coincide.");
    FigureWriter::save(plotCsd.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "csd", "Real part of the cross-spectral density of channels 0 and 1: only their shared 4.6 Hz sine remains.");
    if (!FigureWriter::directory().empty()) {
        return 0;
    }

    // The three plots as the tiles of one window; --backend qt (default) or sdl
    ChartFigure windowFigure(ChartFigure::painter_of(plotWindow));
    ChartFigure psdFigure(ChartFigure::painter_of(plotPsd));
    ChartFigure csdFigure(ChartFigure::painter_of(plotCsd));
    FigureView windowView(windowFigure);
    FigureView psdView(psdFigure);
    FigureView csdView(csdFigure);
    return show_tiles(backend_option(argc, argv), {{"Hanning window", &windowView}, {"PSD", &psdView}, {"CSD", &csdView}}, "MNE-CPP spectral example");
}
