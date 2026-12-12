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
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <string>
#include <vector>

//=============================================================================================================
// Eigen
//=============================================================================================================

#include <Eigen/Core>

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
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves

    // Command Line Parser
    CommandLineParser parser("Qt Plot Widgets Example");
    parser.add_help_option();
    parser.add_option({{"fileIn"}, "The input file <in>.", "in", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"});
    parser.add_option({{"from"}, "Read data from <from> (in seconds).", "from", "42.956"});
    parser.add_option({{"to"}, "Read data from <to> (in seconds).", "to", "44.670"});
    parser.add_option({{"inSamples"}, "Timing is set in samples.", "inSamples", "false"});
    parser.add_option({{"keepComp"}, "Keep compensators.", "keepComp", "false"});
    parser.add_option({{"backend"}, "Window of the plots: qt or sdl.", "name", "qt"});

    parser.process(argc, argv, "ex_plot_raw", MNE_CPP_VERSION);


    float from = static_cast<float>(to_double(parser.value("from")).value_or(0.0));
    float to = static_cast<float>(to_double(parser.value("to")).value_or(0.0));

    bool in_samples = false;
    if (parser.value("inSamples") == "false" || parser.value("inSamples") == "0") {
        in_samples = false;
    } else if (parser.value("inSamples") == "true" || parser.value("inSamples") == "1") {
        in_samples = true;
    }

    bool keep_comp = false;
    if (parser.value("keepComp") == "false" || parser.value("keepComp") == "0") {
        keep_comp = false;
    } else if (parser.value("keepComp") == "true" || parser.value("keepComp") == "1") {
        keep_comp = true;
    }

    //
    //   Setup for reading the raw data
    //
    Raw raw = read_raw_fif(parser.value("fileIn")).value();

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
        readSuccessful = raw.read_raw_segment(data, times, (int)from, (int)to, picks);
    else
        readSuccessful = raw.read_raw_segment_times(data, times, from, to, picks);

    if (!readSuccessful) {
        printf("Could not read raw segment.\n");
        return -1;
    }

    printf("Read %d samples.\n", (int)data.cols());

    //ImagePlot example: one row per gradiometer, one column per sample, in fT/cm
    std::vector<int> grads;
    for (int c = 0; c < data.rows(); ++c) {
        if (raw.info.chs[picks(c)].unit == FIFF_UNIT_T_M) {
            grads.push_back(c);
        }
    }
    MatrixXd gradData(std::ssize(grads), data.cols());
    for (int i = 0; i < std::ssize(grads); ++i) {
        gradData.row(i) = 1e13 * data.row(grads[i]);
    }
    const double limit = gradData.cwiseAbs().maxCoeff();
    ImagePlot imagesc;
    imagesc.set_data(gradData);
    imagesc.set_title(std::format("{} gradiometers", grads.size()));
    imagesc.set_x_label("Time [s]");
    imagesc.set_y_label("Gradiometer");
    imagesc.set_colorbar_label("fT/cm");
    imagesc.set_colormap("red_blue"); // also "jet", "hot", "bone", "viridis"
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
    tfplot.set_colormap("jet");
    tfplot.set_time_frequency(dataSpectrum, raw.info.sfreq, 0.0, 100.0, times(0, 0));

    FigureWriter::save(imagesc.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "image_sc", std::format("ImagePlot of {} MEG channels from {} s to {} s.", data.rows(), from, to));
    FigureWriter::save(plot.render(800, 450, FontTextMetrics(FontLibrary::shared())), "plot", std::format("Plot of {} over the same segment.", raw.info.ch_names[picks(0)]));
    FigureWriter::save(tfplot.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "tf_plot", std::format("ImagePlot::set_time_frequency: spectrogram (0-100 Hz) of {}.", raw.info.ch_names[picks(0)]));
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
    return show_tiles(parser.value("backend"), {{"Gradiometers", &imageView}, {"Channel", &plotView}, {"Spectrogram", &tfView}},
                      "MNE-CPP raw data plots");
}
