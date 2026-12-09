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
 * @brief    L2 minimum-norm or dSPM estimate of the sample evoked response from a precomputed inverse operator.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <math.h>
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <format>
#include <iostream>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne::viz;
using namespace Eigen;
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
    CommandLineParser parser("Inverse MNE Example");
    parser.add_help_option();
    parser.add_option({{"ave"}, "Path to evoked <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif"});
    parser.add_option({{"inv"}, "Path to inverse operator <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-meg-eeg-inv.fif"});
    parser.add_option({{"snr"}, "The <snr> value used for computation.", "snr", "3.0"});
    parser.add_option({{"method"}, "Inverse estimation <method>, i.e., 'MNE', 'dSPM' or 'sLORETA'.", "method", "dSPM"});
    parser.add_option({{"stcOut"}, "Path to stc <file>, which is to be written.", "file", ""});
    parser.process(argc, argv, "ex_inverse_mne", MNE_CPP_VERSION);

    const std::filesystem::path t_fileInv = path_from_utf8(parser.value("inv"));

    float snr = static_cast<float>(to_double(parser.value("snr")).value_or(0.0));
    std::string method = parser.value("method");
    std::string t_sFileNameStc = parser.value("stcOut");

    double lambda2 = 1.0 / pow(snr, 2);
    Log::debug("Start calculation with: SNR {} ; Lambda {} ; Method {} ; stc: {}", snr, lambda2, method, t_sFileNameStc);

    //
    //   Read the data first
    //
    // Without a baseline the DC offset of the average dominates the estimate
    Evoked evoked = read_evoked(path_from_utf8(parser.value("ave")), 0, {{-0.2f, 0.0f}}).value();

    //
    //   Then the inverse operator
    //
    InverseOperator inverse_operator(t_fileInv);

    //
    // Compute inverse solution
    //
    MinimumNorm minimumNorm(inverse_operator, lambda2, method);
    SourceEstimate sourceEstimate = minimumNorm.calculateInverse(evoked);

    //
    //Results
    //
    std::cout << "\npart ( block( 0, 0, 10, 10) ) of the inverse solution:\n"
              << sourceEstimate.data.block(0, 0, 10, 10) << std::endl;
    printf("tmin = %f s\n", sourceEstimate.tmin);
    printf("tstep = %f s\n", sourceEstimate.tstep);

    // Time courses of the five sources with the largest peak
    std::vector<double> times(sourceEstimate.data.cols());
    for (int s = 0; s < std::ssize(times); ++s) {
        times[s] = 1000.0 * (sourceEstimate.tmin + s * sourceEstimate.tstep);
    }
    VectorXd peaks = sourceEstimate.data.cwiseAbs().rowwise().maxCoeff();
    LineChart courses;
    courses.set_title(std::format("{} source time courses of '{}'", method, evoked.comment));
    courses.set_x_label("Time [ms]");
    courses.set_y_label(method);
    for (int i = 0; i < 5; ++i) {
        Index source;
        peaks.maxCoeff(&source);
        peaks(source) = -1.0;
        const VectorXd row = sourceEstimate.data.row(source).transpose();
        const std::string hemi = sourceEstimate.nVerticesLh < 0 ? "source" : source < sourceEstimate.nVerticesLh ? "lh vertex"
                                                                                                                 : "rh vertex";
        courses.add_series(times, std::vector<double>(row.data(), row.data() + row.size()), std::format("{} {}", hemi, sourceEstimate.vertices(source)));
    }
    FigureWriter::save(courses.render(800, 450, FontTextMetrics(FontLibrary::shared()), Font{}), "time_courses", std::format("{} time courses of the five sources with the largest peak, SNR {}, baseline -200 to 0 ms.", method, snr));

    if (!t_sFileNameStc.empty()) {
        const std::filesystem::path stcPath = path_from_utf8(t_sFileNameStc);
        if (auto written = sourceEstimate.write(stcPath); !written) {
            Log::warning("{}", written.error().what());
            return 1;
        }

        //test if everything was written correctly
        const SourceEstimate readSourceEstimate(stcPath);

        std::cout << "\npart ( block( 0, 0, 10, 10) ) of the inverse solution:\n"
                  << readSourceEstimate.data.block(0, 0, 10, 10) << std::endl;
        printf("tmin = %f s\n", readSourceEstimate.tmin);
        printf("tstep = %f s\n", readSourceEstimate.tstep);
    }

    return 0;
}
