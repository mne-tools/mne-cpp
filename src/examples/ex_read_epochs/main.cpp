//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Read stimulus-locked epochs from a raw FIFF recording with event selection and artifact rejection, and epochs
 *           saved by MNE-Python (-epo.fif).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <math.h>
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/io/fiff/fiff_epochs_io.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>
#include <iostream>
#include <map>
#include <memory>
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
    CommandLineParser parser("Read Epochs Example");
    parser.add_help_option();
    parser.add_option({{"fileIn"}, "The input file <in>.", "in", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"});
    parser.add_option({{"eve"}, "Path to the event <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-eve.fif"});
    parser.add_option({{"aveIdx"}, "The average <index> to choose from the average file.", "index", "3"});
    parser.add_option({{"pickAll"}, "Pick all channels.", "pickAll", "false"});
    parser.add_option({{"keepComp"}, "Keep compensators.", "keepComp", "false"});
    parser.add_option({{"destComps"}, "<Destination> of the compensator which is to be calculated.", "destination", "0"});
    parser.add_option({{"epo"}, "Epochs saved by MNE-Python (an -epo.fif <file>).", "file", MNE_EPOCHS_FILE});

    parser.process(argc, argv, "ex_read_epochs", MNE_CPP_VERSION);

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

    Epochs data = Epochs::readEpochs(raw,
                                     events,
                                     fTMin,
                                     fTMax,
                                     event,
                                     mapReject,
                                     {},
                                     picks);

    // Epochs image of the gradiometer with the largest average response, as mne.Epochs.plot_image draws it
    std::vector<std::shared_ptr<EpochData>> kept;
    for (const std::shared_ptr<EpochData>& epoch : data) {
        if (!epoch->isRejected()) {
            kept.push_back(epoch);
        }
    }
    Log::info("Read {} epochs of event {}, {} rejected.", data.size(), event, data.size() - kept.size());

    // Epochs MNE-Python saved with mne.Epochs.save, read as mne.read_epochs reads them: data, events, event ids, metadata
    if (const Expected<EpochsFile> saved = read_epochs(path_from_utf8(parser.value("epo")))) {
        std::string names;
        for (const auto& [name, id] : saved->eventId) {
            names += std::format("{}{} = {}", names.empty() ? "" : ", ", name, id);
        }
        Log::info("{} holds {} epochs of {} channels from {:.3f} to {:.3f} s ({}).", parser.value("epo"), saved->events.rows(), saved->info.nchan, saved->tmin, saved->tmax, names);
    } else {
        Log::warning("{}", saved.error().what());
    }
    if (kept.empty()) {
        return 0;
    }
    const Index nSamples = kept.front()->data.cols();
    const double sfreq = raw.info.sfreq;
    int channel = -1;
    double strongest = -1.0;
    for (int c = 0; c < picks.size(); ++c) {
        if (raw.info.chs[picks(c)].unit != FIFF_UNIT_T_M) {
            continue;
        }
        RowVectorXd mean = RowVectorXd::Zero(nSamples);
        for (const std::shared_ptr<EpochData>& epoch : kept) {
            mean += epoch->data.row(c) / kept.size();
        }
        if (mean.cwiseAbs().maxCoeff() > strongest) {
            strongest = mean.cwiseAbs().maxCoeff();
            channel = c;
        }
    }
    const int baselineEnd = static_cast<int>(-fTMin * sfreq);
    MatrixXd image(kept.size(), nSamples);
    for (int e = 0; e < std::ssize(kept); ++e) {
        const RowVectorXd row = 1e13 * kept[e]->data.row(channel);
        image.row(e) = row.array() - row.head(baselineEnd).mean();
    }
    const double limit = image.cwiseAbs().maxCoeff() * 0.6;
    ImagePlot epochsImage;
    epochsImage.set_data(image);
    epochsImage.set_colormap("red_blue");
    epochsImage.set_color_range(-limit, limit);
    epochsImage.set_title(std::format("{}, {} epochs [fT/cm]", raw.info.ch_names[picks(channel)], kept.size()));
    epochsImage.set_x_label("Time [ms]");
    epochsImage.set_y_label("Epoch");
    epochsImage.set_extent(1000.0 * fTMin, 1000.0 * fTMax, kept.size(), 1.0);
    FigureWriter::save(epochsImage.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "epochs_image", std::format("Every epoch of event {} in {}, baseline-corrected: the evoked response after the stimulus recurs from trial to trial under the noise.", event, raw.info.ch_names[picks(channel)]));

    return 0;
}

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================
