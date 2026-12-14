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
 * @brief    Read a segment of a raw FIFF recording with channel picking, SSP projectors and CTF compensation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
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
    CommandLineParser parser("Read Raw Example");
    parser.add_help_option();
    parser.add_option({{"fileIn"}, "The input file <in>.", "in", appDir + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif"});
    parser.add_option({{"from"}, "Read data from <from> (in seconds).", "from", "42.956"});
    parser.add_option({{"to"}, "Read data from <to> (in seconds).", "to", "52.956"});
    parser.add_option({{"inSamples"}, "Timing is set in samples.", "inSamples", "false"});
    parser.add_option({{"keepComp"}, "Keep compensators.", "keepComp", "false"});

    parser.process(argc, argv, "ex_read_raw", MNE_CPP_VERSION);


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

    //! [fiff_raw_data_open]
    //
    //   Setup for reading the raw data
    //
    Raw raw = read_raw_fif(parser.value("fileIn")).value();

    //
    //   Set up pick list: MEG + STI 014 - bad channels
    //
    StringList include{"STI 014"};
    bool want_meg = true;
    bool want_eeg = false;
    bool want_stim = false;

    RowVectorXi picks = raw.info.pick_types(want_meg, want_eeg, want_stim, include, raw.info.bads);
    //! [fiff_raw_data_open]

    // SSP operator and CTF compensation, both applied by read_raw_segment
    raw.activate_projections();
    if (!keep_comp) {
        if (auto compensated = raw.apply_gradient_compensation(0); !compensated) {
            printf("%s\n", compensated.error().what());
            return 1;
        }
    }
    //! [fiff_raw_data_read_segment]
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
        Log::warning("Could not read raw segment.\n");
        return -1;
    }
    //! [fiff_raw_data_read_segment]

    Log::info("Read {} samples.\n", (int)data.cols());

    std::cout << data.block(0, 0, 10, 10) << std::endl;

    // Six gradiometers in fT/cm, stacked six standard deviations apart
    std::vector<int> grads;
    for (int c = 0; c < data.rows() && grads.size() < 6; ++c) {
        if (raw.info.chs[picks(c)].unit == FIFF_UNIT_T_M) {
            grads.push_back(c);
        }
    }
    double spread = 0.0;
    for (int c : grads) {
        const RowVectorXd row = 1e13 * data.row(c);
        spread = std::max(spread, std::sqrt((row.array() - row.mean()).square().mean()));
    }
    LineChart traces;
    traces.set_title(std::format("Raw MEG from {} s to {} s", format_number(from, 'g', 6), format_number(to, 'g', 6)));
    traces.set_x_label("Time [s]");
    traces.set_y_label("Gradiometers [fT/cm], offset");
    const std::vector<double> seconds(times.data(), times.data() + times.size());
    for (int i = 0; i < std::ssize(grads); ++i) {
        const int c = grads[i];
        const double mean = 1e13 * data.row(c).mean();
        std::vector<double> values(data.cols());
        for (int s = 0; s < data.cols(); ++s) {
            values[s] = 1e13 * data(c, s) - mean - 6.0 * spread * i;
        }
        traces.add_series(seconds, values, raw.info.ch_names[picks(c)]);
    }
    FigureWriter::save(traces.render(800, 520, FontTextMetrics(FontLibrary::shared()), Font{}), "raw", "The first six gradiometers of the segment with the SSP projectors applied.");

    // Other formats come through the same Raw: a BCI2000 recording of two int16 channels (gain 0.5 muV, offset 10)
    // and two frames, written here
    const TemporaryDirectory scratch("ex_read_raw");
    const std::filesystem::path bci2000File = scratch.path() / "two_frames.dat";
    {
        const std::string body = "[ State Vector Definition ]\nStimulusCode 8 0 0 0\n[ Parameter Definition ]\n"
                                 "Source int SamplingRate= 250Hz // rate\nSource list SourceChGain= 2 0.5muV 0.5muV // gains\n"
                                 "Source list SourceChOffset= 2 10 10 // offsets\n";
        std::string firstLine;
        for (int pass = 0; pass < 3; ++pass) { // the length counts its own digits
            firstLine = std::format("HeaderLen= {} SourceCh= 2 StatevectorLen= 1\n", firstLine.size() + body.size());
        }
        const std::string header = firstLine + body;
        const unsigned char frames[] = {110, 0, 10, 0, 0, 10, 1, 210, 0, 7}; // (110, 10, stimulus 0), (266, 210, stimulus 7)
        std::ofstream out(bci2000File, std::ios::binary);
        out << header;
        out.write(reinterpret_cast<const char*>(frames), sizeof(frames));
    }
    //! [bci2000_reader_usage]
    const Expected<Raw> bci = read_raw(bci2000File); // read_raw_bci2k() for .dat: EEG in volts and STI 014
    MatrixXd bciData;
    MatrixXd bciTimes;
    const bool bciRead = bci && bci->read_raw_segment(bciData, bciTimes, bci->first_samp, bci->last_samp);
    //! [bci2000_reader_usage]
    // (110 - 10) x 0.5 muV = 50 muV; (10 - 10) = 0; frame 2: (266 - 10) x 0.5 = 128 muV, StimulusCode 7
    if (!bciRead || bciData.rows() != 3 || std::abs(bciData(0, 0) - 50e-6) > 1e-10 || std::abs(bciData(0, 1) - 128e-6) > 1e-10 || bciData(2, 1) != 7.0) {
        printf("The BCI2000 recording was not read as written.\n");
        return 1;
    }
    Log::info("BCI2000: {} channels, first EEG sample {} V\n", (int)bciData.rows(), bciData(0, 0));

    return 0;
}

//=============================================================================================================
// STATIC DEFINITIONS
//=============================================================================================================
