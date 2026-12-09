//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2020-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.3
 * @date     July, 2020
 * @brief    Average stimulus-locked epochs of a raw FIFF recording into an evoked response, with event selection and EOG rejection.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>
#include <math.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <iostream>
#include <map>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne;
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
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves

    // Command Line Parser
    CommandLineParser parser("Average Data Example");
    parser.add_help_option();
    parser.add_option({{"fileIn"}, "The input file <in>.", "in", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"});
    parser.add_option({{"eve"}, "Path to the event <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-eve.fif"});
    parser.add_option({{"aveIdx"}, "The average <index> to choose from the average file.", "index", "3"});
    parser.add_option({{"pickAll"}, "Pick all channels.", "pickAll", "true"});
    parser.add_option({{"keepComp"}, "Keep compensators.", "keepComp", "false"});
    parser.add_option({{"destComps"}, "<Destination> of the compensator which is to be calculated.", "destination", "0"});

    parser.process(argc, argv, "ex_averaging", MNE_CPP_VERSION);

    //Load data
    std::string t_fileRawName = parser.value("fileIn");

    int event = to_int(parser.value("aveIdx")).value_or(0);
    std::string t_sEventName = parser.value("eve");
    float fTMin = -0.2f;
    float fTMax = 0.5f;

    bool keep_comp = false;
    if (parser.value("keepComp") == "false" || parser.value("keepComp") == "0") {
        keep_comp = false;
    } else if (parser.value("keepComp") == "true" || parser.value("keepComp") == "1") {
        keep_comp = true;
    }

    fiff_int_t dest_comp = to_int(parser.value("destComps")).value_or(0);

    bool pick_all = false;
    if (parser.value("pickAll") == "false" || parser.value("pickAll") == "0") {
        pick_all = false;
    } else if (parser.value("pickAll") == "true" || parser.value("pickAll") == "1") {
        pick_all = true;
    }

    // Setup for reading the raw data
    Raw raw = read_raw_fif(t_fileRawName).value();
    raw.activate_projections();
    if (!keep_comp)
        raw.apply_gradient_compensation(dest_comp).value();

    RowVectorXi picks;
    if (pick_all) {
        // Pick all
        picks.resize(raw.info.nchan);

        for (int k = 0; k < raw.info.nchan; ++k) {
            picks(k) = k;
        }
    } else {
        StringList include{"STI 014"};
        bool want_meg = true;
        bool want_eeg = false;
        bool want_stim = false;

        picks = raw.info.pick_types(want_meg,
                                    want_eeg,
                                    want_stim,
                                    include,
                                    raw.info.bads);
    }

    // Read the events
    MatrixXi events;
    events = read_events(path_from_utf8(t_sEventName)).value().events;

    // Read the epochs and reject epochs with EOG higher than 300e-06
    std::map<std::string, double> mapReject;
    mapReject.emplace("eog", 300e-06);

    Evoked evoked = Epochs::computeAverage(raw,
                                           events,
                                           fTMin,
                                           fTMax,
                                           event,
                                           true,
                                           fTMin,
                                           0.0f,
                                           mapReject,
                                           {},
                                           picks);

    Log::info("Averaged {} epochs of event {} over {} channels and {} samples.", evoked.nave, event, evoked.data.rows(), evoked.data.cols());

    // Butterfly plot of the gradiometers in fT/cm against time in ms
    std::vector<double> times(evoked.times.size());
    for (int s = 0; s < std::ssize(times); ++s) {
        times[s] = 1000.0 * evoked.times(s);
    }
    LineChart butterfly;
    butterfly.set_title(std::format("Evoked response to event {} ({} epochs)", event, evoked.nave));
    butterfly.set_x_label("Time [ms]");
    butterfly.set_y_label("Gradiometers [fT/cm]");
    for (int c = 0; c < evoked.data.rows(); ++c) {
        if (evoked.info.chs[c].unit == FIFF_UNIT_T_M && !std::ranges::contains(evoked.info.bads, evoked.info.ch_names[c])) {
            std::vector<double> values(times.size());
            for (int s = 0; s < std::ssize(times); ++s) {
                values[s] = 1e13 * evoked.data(c, s);
            }
            butterfly.add_series(times, values, {}, Color{30, 60, 110, 70});
        }
    }
    FigureWriter::save(butterfly.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "evoked", std::format("Butterfly plot of the {} good gradiometers averaged over {} epochs of event {}, baseline-corrected over the prestimulus interval.", butterfly.series().size(), evoked.nave, event));

    return 0;
}

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================
