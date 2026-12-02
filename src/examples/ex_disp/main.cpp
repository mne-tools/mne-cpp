//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     February, 2013
 * @brief    Disp library widgets: image map, line plot and time-frequency plot of raw data
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/viz/backends/qt/plots/helpers/figureexporter.h>
#include <mne/viz/backends/qt/plots/heatmap_plot.h>
#include <mne/viz/backends/qt/plots/plot.h>
#include <mne/viz/backends/qt/plots/time_frequency_plot.h>

#include <mne/io/io.h>


#include <math.h>

#include <mne/dsp/tfr/spectrogram.h>
#include <mne/base/log.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// Eigen
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QImage>
#include <QGraphicsView>
#include <QCommandLineParser>
#include <QFile>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace Eigen;
using namespace mne::viz;
using namespace mne::viz::qt;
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
    QApplication a(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Disp Example");
    parser.addHelpOption();

    QCommandLineOption inputOption("fileIn", "The input file <in>.", "in", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif");
    QCommandLineOption fromOption("from", "Read data from <from> (in seconds).", "from", "42.956");
    QCommandLineOption toOption("to", "Read data from <to> (in seconds).", "to", "44.670");
    QCommandLineOption inSamplesOption("inSamples", "Timing is set in samples.", "inSamples", "false");
    QCommandLineOption keepCompOption("keepComp", "Keep compensators.", "keepComp", "false");

    parser.addOption(inputOption);
    parser.addOption(fromOption);
    parser.addOption(toOption);
    parser.addOption(inSamplesOption);
    parser.addOption(keepCompOption);

    parser.process(a);


    float from = parser.value(fromOption).toFloat();
    float to = parser.value(toOption).toFloat();

    bool in_samples = false;
    if (parser.value(inSamplesOption) == "false" || parser.value(inSamplesOption) == "0") {
        in_samples = false;
    } else if (parser.value(inSamplesOption) == "true" || parser.value(inSamplesOption) == "1") {
        in_samples = true;
    }

    bool keep_comp = false;
    if (parser.value(keepCompOption) == "false" || parser.value(keepCompOption) == "0") {
        keep_comp = false;
    } else if (parser.value(keepCompOption) == "true" || parser.value(keepCompOption) == "1") {
        keep_comp = true;
    }

    //
    //   Setup for reading the raw data
    //
    Raw raw = read_raw_fif(parser.value(inputOption).toStdString()).value();

    //
    //   Set up pick list: MEG + STI 014 - bad channels
    //
    //
    StringList include{"STI 014"};
    bool want_meg = true;
    bool want_eeg = false;
    bool want_stim = false;

    RowVectorXi picks = raw.info.pick_types(want_meg, want_eeg, want_stim, include, raw.info.bads);

    // SSP operator and CTF compensation, both applied by read_raw_segment
    raw.activate_projections();
    if (!keep_comp) {
        if (auto compensated = raw.apply_gradient_compensation(0); !compensated) {
            printf("%s\n", compensated.error().what());
            return 1;
        }
    }

    //
    //   Read a data segment
    //   times output argument is optional
    //
    bool readSuccessful = false;
    MatrixXd data;
    MatrixXd times;
    if (in_samples)
        readSuccessful = raw.read_raw_segment(data, times, (qint32)from, (qint32)to, picks);
    else
        readSuccessful = raw.read_raw_segment_times(data, times, from, to, picks);

    if (!readSuccessful) {
        printf("Could not read raw segment.\n");
        return -1;
    }

    printf("Read %d samples.\n", (qint32)data.cols());

    //HeatmapPlot example: one row per gradiometer, one column per sample, in fT/cm
    QVector<int> grads;
    for (int c = 0; c < data.rows(); ++c) {
        if (raw.info.chs[picks(c)].unit == FIFF_UNIT_T_M) {
            grads.append(c);
        }
    }
    MatrixXd gradData(grads.size(), data.cols());
    for (int i = 0; i < grads.size(); ++i) {
        gradData.row(i) = 1e13 * data.row(grads[i]);
    }
    const double limit = gradData.cwiseAbs().maxCoeff();
    HeatmapPlot imagesc(gradData);
    imagesc.setTitle(QString("%1 gradiometers").arg(grads.size()));
    imagesc.setXLabel("Time [s]");
    imagesc.setYLabel("Gradiometer");
    imagesc.setColorbarLabel("fT/cm");
    imagesc.setColorMap("RedBlue"); // also "Jet", "Hot", "Bone", "Viridis"
    imagesc.setColorRange(-limit, limit);
    imagesc.setExtent(times(0, 0), times(0, times.cols() - 1), grads.size(), 1);

    //Plot example: the first channel over time
    VectorXd dataCol = data.row(0).transpose();
    VectorXd dataColFtCm = 1e13 * dataCol;
    Plot plot(dataColFtCm);
    plot.setTitle(QString::fromStdString(raw.info.ch_names[picks(0)]));
    plot.setXLabel("Sample");
    plot.setYLabel("Amplitude [fT/cm]");
    plot.setWindowTitle("Corresponding function to MATLABs plot");

    //tf plot example: spectrogram of the same channel
    MatrixXd dataSpectrum = Spectrogram::make_spectrogram(dataCol, raw.info.sfreq * 0.2);
    TimeFrequencyPlot tfplot(dataSpectrum, raw.info.sfreq, 0, 100, ColorMaps::Jet, times(0, 0));

    FigureExporter::save(imagesc, "image_sc", QString("HeatmapPlot of %1 MEG channels from %2 s to %3 s.").arg(data.rows()).arg(from).arg(to).toStdString());
    FigureExporter::save(plot, "plot", QString("Plot of %1 over the same segment.").arg(raw.info.ch_names[picks(0)]).toStdString());
    FigureExporter::save(tfplot, "tf_plot", QString("TimeFrequencyPlot: spectrogram (0-100 Hz) of %1.").arg(raw.info.ch_names[picks(0)]).toStdString());
    if (!FigureExporter::directory().empty()) {
        return 0;
    }
    imagesc.show();
    plot.show();
    tfplot.show();

    return a.exec();
}
