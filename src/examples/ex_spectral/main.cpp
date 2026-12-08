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

#include <math.h>
#include <mne/base/base.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// Eigen
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtMath>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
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
    int iNSamples = 500;
    double dSampFreq = 23.0;
    MatrixXd inputData = MatrixXd::Random(2, iNSamples);
    for (int n = 0; n < iNSamples; n++) {
        inputData(0, n) += 10.0 * sin(2.0 * std::numbers::pi * 10. * n / iNSamples);
        inputData(0, n) += 10.0 * sin(2.0 * std::numbers::pi * 100. * n / iNSamples);
        inputData(0, n) += 10.0 * sin(2.0 * std::numbers::pi * 200. * n / iNSamples);

        inputData(1, n) += 10.0 * sin(2.0 * std::numbers::pi * 50. * n / iNSamples);
        inputData(1, n) += 10.0 * sin(2.0 * std::numbers::pi * 100. * n / iNSamples);
        inputData(1, n) += 10.0 * sin(2.0 * std::numbers::pi * 150. * n / iNSamples);
    }

    //Generate hanning window
    QPair<MatrixXd, VectorXd> tapers = Multitaper::generateTapers(iNSamples, "hanning");
    MatrixXd matTaps = tapers.first;
    VectorXd vecTapWeights = tapers.second;
    int iNfft = iNSamples;

    // Frequency of every FFT bin in Hz
    std::vector<double> freqs(iNfft / 2 + 1);
    for (int k = 0; k < std::ssize(freqs); ++k) {
        freqs[k] = k * dSampFreq / iNfft;
    }
    const auto toVector = [](const VectorXd& v) {
        return std::vector<double>(v.data(), v.data() + v.size());
    };

    //Plot hanning window
    VectorXd hann = matTaps.row(0).transpose();
    LineChart plotWindow;
    plotWindow.set_title("Hanning window");
    plotWindow.set_data(toVector(hann));
    plotWindow.set_x_label("Sample");
    plotWindow.set_y_label("Weight");

    //Compute Spectrum of first row of input data
    MatrixXcd matTapSpectrumSeed = Multitaper::computeTaperedSpectraRow(inputData.row(0), matTaps, iNfft);

    //Compute PSD
    RowVectorXd vecPsd = Multitaper::psdFromTaperedSpectra(matTapSpectrumSeed, vecTapWeights, iNfft, dSampFreq);
    VectorXd psd = vecPsd.transpose();

    //Check PSD
    VectorXd psdTest = matTapSpectrumSeed.row(0).cwiseAbs2().transpose();
    psdTest *= 2.0;
    psdTest(0) /= 2.0;
    if (iNfft % 2 == 0) {
        psdTest.tail(1) /= 2.0;
    }
    //Normalization
    psdTest /= dSampFreq;

    //Compute CSD of matTapSpectrumSeed and matTapSpectrumSeed
    //The real part should be equivalent to the PSD of matTapSpectrumSeed)
    RowVectorXcd vecCsdSeed = Multitaper::csdFromTaperedSpectra(matTapSpectrumSeed, matTapSpectrumSeed, vecTapWeights, vecTapWeights, iNfft, dSampFreq);
    VectorXd psdTest2 = vecCsdSeed.real();

    //Check that sums of different psds of the same signal are equal
    Log::debug("{}", psd.sum());
    Log::debug("{}", psdTest.sum());
    Log::debug("{}", psdTest2.sum());
    RowVectorXd data_hann = inputData.row(0).cwiseProduct(matTaps.row(0));
    Log::debug("{}", data_hann.row(0).cwiseAbs2().sum() * double(iNSamples) / dSampFreq);

    //Compute Spectrum of second row of input data
    MatrixXcd matTapSpectrumTarget = Multitaper::computeTaperedSpectraRow(inputData.row(1), matTaps, iNfft);

    //Compute CSD between seed and target
    RowVectorXcd vecCsd = Multitaper::csdFromTaperedSpectra(matTapSpectrumSeed, matTapSpectrumTarget, vecTapWeights, vecTapWeights, iNfft, dSampFreq);
    VectorXd csd = vecCsd.transpose().real();

    //Plot the PSD of channel 0 computed three ways: they coincide, so the later ones are dashed and dotted
    LineChart plotPsd;
    plotPsd.set_title("PSD of channel 0, computed three ways");
    plotPsd.set_x_label("Frequency [Hz]");
    plotPsd.set_y_label("Power spectral density [a.u.\u00b2/Hz]");
    plotPsd.add_series(freqs, toVector(psd), "psdFromTaperedSpectra");
    plotPsd.add_series(freqs, toVector(psdTest), "|spectrum|\u00b2, one-sided", std::nullopt, LineStyle::Dash);
    plotPsd.add_series(freqs, toVector(psdTest2), "Re csdFromTaperedSpectra(x, x)", std::nullopt, LineStyle::Dot);

    //Plot real part of the CSD between channels 0 and 1
    LineChart plotCsd;
    plotCsd.set_title("Real part of the CSD of channels 0 and 1");
    plotCsd.set_data(freqs, toVector(csd));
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
