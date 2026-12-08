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
 * @brief    Qt widgets of viz_qt: image map, line plot and time-frequency plot of raw data
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/base/base.h>
#include <mne/dsp/dsp.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

#include <math.h>

//=============================================================================================================
// Eigen
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QFile>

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
    QCoreApplication a(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Qt Plot Widgets Example");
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
    QCommandLineOption backendOption("backend", "Window of the plots: qt or sdl.", "name", "qt");
    parser.addOption(backendOption);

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

    //ImagePlot example: one row per gradiometer, one column per sample, in fT/cm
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
    ImagePlot imagesc;
    imagesc.set_data(gradData);
    imagesc.set_title(QString("%1 gradiometers").arg(grads.size()).toStdString());
    imagesc.set_x_label("Time [s]");
    imagesc.set_y_label("Gradiometer");
    imagesc.set_colorbar_label("fT/cm");
    imagesc.set_colormap("RedBlue"); // also "Jet", "Hot", "Bone", "Viridis"
    imagesc.set_color_range(-limit, limit);
    imagesc.set_extent(times(0, 0), times(0, times.cols() - 1), grads.size(), 1);

    //VectorPlot example: the first channel over time
    VectorXd dataCol = data.row(0).transpose();
    VectorXd dataColFtCm = 1e13 * dataCol;
    VectorPlot plot; // the counterpart of MATLAB's plot(v)
    plot.set_data(std::vector<double>(dataColFtCm.data(), dataColFtCm.data() + dataColFtCm.size()));
    plot.set_title(raw.info.ch_names[picks(0)]);
    plot.set_x_label("Sample");
    plot.set_y_label("Amplitude [fT/cm]");

    //tf plot example: spectrogram of the same channel
    MatrixXd dataSpectrum = Spectrogram::make_spectrogram(dataCol, raw.info.sfreq * 0.2);
    ImagePlot tfplot;
    tfplot.set_colormap("Jet");
    tfplot.set_time_frequency(dataSpectrum, raw.info.sfreq, 0.0, 100.0, times(0, 0));

    FigureWriter::save(imagesc.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "image_sc", QString("ImagePlot of %1 MEG channels from %2 s to %3 s.").arg(data.rows()).arg(from).arg(to).toStdString());
    FigureWriter::save(plot.render(800, 450, FontTextMetrics(FontLibrary::shared())), "plot", QString("Plot of %1 over the same segment.").arg(raw.info.ch_names[picks(0)]).toStdString());
    FigureWriter::save(tfplot.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "tf_plot", QString("ImagePlot::set_time_frequency: spectrogram (0-100 Hz) of %1.").arg(raw.info.ch_names[picks(0)]).toStdString());
    if (!FigureWriter::directory().empty()) {
        return 0;
    }

    // The three plots as the tiles of one window; --backend qt (default) or sdl
    ChartFigure imageFigure(ChartFigure::painter_of(imagesc));
    ChartFigure plotFigure(ChartFigure::painter_of(plot));
    ChartFigure tfFigure(ChartFigure::painter_of(tfplot));
    FigureView imageView(imageFigure);
    FigureView plotView(plotFigure);
    FigureView tfView(tfFigure);
    return show_tiles(parser.value(backendOption).toStdString().c_str(), {{"Gradiometers", &imageView}, {"Channel", &plotView}, {"Spectrogram", &tfView}},
                      "MNE-CPP raw data plots");
}
