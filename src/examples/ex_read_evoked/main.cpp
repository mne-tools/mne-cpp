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
 * @brief    Read an evoked data set from FIFF and print its measurement info and coordinate transforms.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>
#include <math.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace mne;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

/** Writes a butterfly plot of the channels of @p evoked of @p kind measured in @p unit, scaled by @p scale. */
void saveButterfly(const Evoked& evoked, int kind, int unit, double scale, const std::string& name, const std::string& yLabel, Color color)
{
    std::vector<double> times(evoked.times.size());
    for (int s = 0; s < std::ssize(times); ++s) {
        times[s] = 1000.0 * evoked.times(s);
    }
    LineChart plot;
    plot.set_title(std::format("{} ({} epochs)", evoked.comment, evoked.nave));
    plot.set_x_label("Time [ms]");
    plot.set_y_label(yLabel);
    for (int c = 0; c < evoked.data.rows(); ++c) {
        if (evoked.info.chs[c].kind != kind || evoked.info.chs[c].unit != unit || std::ranges::contains(evoked.info.bads, evoked.info.ch_names[c])) {
            continue;
        }
        std::vector<double> values(times.size());
        for (int s = 0; s < std::ssize(times); ++s) {
            values[s] = scale * evoked.data(c, s);
        }
        plot.add_series(times, values, {}, color);
    }
    FigureWriter::save(plot.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), name, std::format("{} of the '{}' response: one line per channel, baseline-corrected, bad channels excluded.", yLabel.substr(0, yLabel.find(' ')), evoked.comment));
}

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
    CommandLineParser parser("Read Evoked Example");
    parser.add_help_option();
    parser.add_option({{"ave"}, "Path to the evoked/average <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif"});
    parser.add_option({{"aveIdx"}, "The average <index> to choose from the average file.", "index", "2"});
    parser.add_option({{"useCTFComp"}, "Use the CTF compensator, if available.", {}, {}});

    parser.process(argc, argv, "ex_read_evoked", MNE_CPP_VERSION);

    //generate Evoked object
    Evoked p_Evoked = read_evoked(path_from_utf8(parser.value("ave")), to_int(parser.value("aveIdx")).value_or(0)).value();

    //Select the head coordinate system
    bool use_ctf_head = parser.is_set("useCTFComp");
    mne::Transform meg_trans;

    if (use_ctf_head) {
        if (p_Evoked.info.ctf_head_t.empty())
            std::cout << "\nNo CTF head transformation available" << std::endl;
        else {
            meg_trans = p_Evoked.info.dev_ctf_t;
            mne::Transform eeg_trans(meg_trans);
            eeg_trans.invert_transform();
            std::cout << "Employing the CTF/4D head coordinate system\n"
                      << std::endl;
        }
    } else {
        meg_trans = p_Evoked.info.dev_head_t;
        mne::Transform eeg_trans;
        std::cout << "Employing the Neuromag head coordinate system\n"
                  << std::endl;
    }

    //Transform coil and electrode locations to the desired coordinate frame
    //ToDo: MATLAB root fct fiff_transform_meg_chs and fiff_transform_eeg_chs needs to be implemented

    //Create the coil definitions
    //ToDo: MATLAB root fct mne_add_coil_defs needs to be implemented

    //N.B. If a nonstandard (in MNE sense) coil def file is used, do
    //ToDo: MATLAB root fct mne_load_coil_def, mne_add_coil_defs needs to be implemented

    std::cout << "Condition '" << p_Evoked.comment << "': " << p_Evoked.nave << " epochs, "
              << p_Evoked.info.nchan << " channels, " << p_Evoked.times.size() << " samples from "
              << p_Evoked.times(0) << " s to " << p_Evoked.times(p_Evoked.times.size() - 1) << " s" << std::endl;

    // Plot a copy corrected over the prestimulus interval, as mne.Evoked.plot shows it
    Evoked corrected(p_Evoked);
    std::pair<float, float> baseline(p_Evoked.times(0), 0.0f);
    corrected.applyBaselineCorrection(baseline);
    saveButterfly(corrected, FIFFV_EEG_CH, FIFF_UNIT_V, 1e6, "eeg", "EEG [µV]", Color{150, 40, 40, 90});
    saveButterfly(corrected, FIFFV_MEG_CH, FIFF_UNIT_T_M, 1e13, "gradiometers", "Gradiometers [fT/cm]", Color{30, 60, 110, 70});
    saveButterfly(corrected, FIFFV_MEG_CH, FIFF_UNIT_T, 1e15, "magnetometers", "Magnetometers [fT]", Color{30, 110, 70, 90});

    return 0;
}

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================
