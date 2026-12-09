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
 * @brief    Spectrogram of one trial of one channel, chosen in a time-frequency tool panel.
 *
 * Cuts the trials of one event from the raw sample recording and shows the Gaussian-window spectrogram of one
 * trial of one MEG or EEG channel. A TimeFrequencyPanel next to the plot chooses the trial and the channel (row);
 * the plot follows every change. Single trials keep the induced activity that averaging into an evoked response
 * cancels.
 *
 * With MNE_CPP_FIGURE_DIR set, the spectrogram of the first trial is written as a figure and the example exits.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <format>
#include <map>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace Eigen;

namespace
{

constexpr float kTmin = -0.2f; // trial start relative to the stimulus in s
constexpr float kTmax = 0.8f;  // trial end in s

} // namespace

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
    CommandLineParser parser("TF Plot Example");
    parser.add_help_option();
    parser.add_option({{"fileIn"}, "Path to the raw <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"});
    parser.add_option({{"eve"}, "Path to the event <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-eve.fif"});
    parser.add_option({{"event"}, "The <event> code the trials are cut around.", "event", "2"});
    parser.add_option({{"channel"}, "The <channel> shown first.", "channel", "MEG 0741"});
    parser.add_option({{"backend"}, "Window of the panel and the plot: qt or sdl.", "name", "qt"});

    parser.process(argc, argv, "ex_tf_plot", MNE_CPP_VERSION);

    // The trials of one event, MEG and EEG channels without the bad ones
    auto raw = read_raw_fif(parser.value("fileIn"));
    auto events = read_events(path_from_utf8(parser.value("eve")));
    if (!raw || !events) {
        Log::critical("Cannot read {} or {}", parser.value("fileIn"), parser.value("eve"));
        return 1;
    }
    const RowVectorXi picks = raw->info.pick_types(true, true, false, {}, raw->info.bads);
    const Epochs epochs = Epochs::readEpochs(*raw, events->events, kTmin, kTmax, to_int(parser.value("event")).value_or(0), std::map<std::string, double>(), {}, picks);
    std::vector<std::shared_ptr<EpochData>> trials;
    trials.reserve(static_cast<std::size_t>(epochs.size()));
    for (const std::shared_ptr<EpochData>& epoch : epochs) {
        trials.push_back(epoch);
    }
    if (trials.empty() || picks.size() == 0) {
        Log::critical("No trials of event {}", parser.value("event"));
        return 1;
    }
    int firstRow = 0;
    for (int c = 0; c < picks.size(); ++c) {
        if (raw->info.ch_names[picks(c)] == parser.value("channel")) {
            firstRow = c;
        }
    }
    const double sfreq = raw->info.sfreq;
    const auto windowSize = static_cast<int>(std::lround(0.1 * sfreq));

    // Spectrogram of one trial of one channel; time 0 is the stimulus
    const auto spectrogram = [&](int trial, int row) {
        const VectorXd signal = trials[static_cast<std::size_t>(trial)]->data.row(row).transpose();
        const MatrixXd power = Spectrogram::make_spectrogram(signal, windowSize);
        ImagePlot plot;
        plot.set_colormap("Jet");
        plot.set_time_frequency(power, sfreq, 1.0, 50.0, kTmin);
        plot.set_title(std::format("{}, trial {} of {}", raw->info.ch_names[picks(row)], trial + 1, trials.size()));
        return plot;
    };

    if (!FigureWriter::directory().empty()) {
        const ImagePlot plot = spectrogram(0, firstRow);
        FigureWriter::save(plot.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "spectrogram",
                           std::format("Gaussian-window spectrogram (1-50 Hz) of {} in the first of {} trials of event {}; time 0 is the stimulus.",
                                       raw->info.ch_names[picks(firstRow)], trials.size(), parser.value("event")));
        return 0;
    }

    //! [time_frequency_panel_usage]
    // The tool panel chooses the trial and the channel; the plot follows. Both draw in any backend.
    auto panel = std::make_shared<TimeFrequencyPanel>();
    panel->set_counts(static_cast<int>(trials.size()), static_cast<int>(picks.size()));
    panel->select(0, firstRow);
    PanelView panelView(panel);
    ImagePlot shown = spectrogram(panel->trial(), panel->row());
    ChartFigure figure(ChartFigure::painter_of(shown));
    FigureView figureView(figure);
    panel->set_callback([&](int trial, int row) {
        shown = spectrogram(trial, row);
        figure.refresh();
    });
    //! [time_frequency_panel_usage]
    return show_tiles(parser.value("backend"), {{"Trial and channel", &panelView}, {"Spectrogram", &figureView}}, "MNE-CPP time-frequency plot");
}
