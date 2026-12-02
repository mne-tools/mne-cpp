//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     September, 2018
 * @brief    Spectrogram of one evoked channel shown as a time-frequency plot.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/io/io.h>

#include <mne/dsp/tfr/spectrogram.h>
#include <mne/base/log.h>

#include <mne/viz/backends/qt/plots/time_frequency_plot.h>
#include <mne/viz/backends/qt/plots/helpers/figureexporter.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QCommandLineParser>
#include <QFile>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;
using namespace Eigen;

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
    QApplication a(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("TF Plot Example");
    parser.addHelpOption();

    QCommandLineOption evokedFileOption("ave", "Path to the evoked/average <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif");
    QCommandLineOption evokedIdxOption("aveIdx", "The average <index> to choose from the average file.", "index", "1");

    parser.addOption(evokedFileOption);
    parser.addOption(evokedIdxOption);

    parser.process(a);

    //generate Evoked object
    Evoked p_Evoked = read_evoked(parser.value(evokedFileOption).toStdU16String(), parser.value(evokedIdxOption).toInt()).value();

    //tf plot
    VectorXd dataCol = p_Evoked.data.row(83).transpose();
    MatrixXd dataSpectrum = Spectrogram::make_spectrogram(dataCol, p_Evoked.info.sfreq * 0.1);

    TimeFrequencyPlot tfplot(dataSpectrum, p_Evoked.info.sfreq, 1, 50, ColorMaps::Jet, p_Evoked.times(0));
    tfplot.setTitle(QString("%1, %2").arg(p_Evoked.info.ch_names[83], p_Evoked.comment));
    FigureExporter::save(tfplot, "spectrogram", QString("Gaussian-window spectrogram (1-50 Hz) of %1 in the '%2' evoked response; time 0 is the stimulus.").arg(p_Evoked.info.ch_names[83], p_Evoked.comment).toStdString());
    if (!FigureExporter::directory().empty()) {
        return 0;
    }
    tfplot.show();

    return a.exec();
}

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================
