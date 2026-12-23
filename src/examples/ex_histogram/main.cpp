//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     March, 2016
 * @brief    Histogram of the source amplitudes of a clustered MNE, dSPM or sLORETA estimate of the sample evoked response.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "brain_scene_window.h"
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/fs/fs.h>
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

//includes for source localization data
//includes for source localization data
#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <format>
#include <iostream>
#include <numbers>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace std;
using namespace mne::viz;
using namespace Eigen;

//=============================================================================================================
// MAIN
//=============================================================================================================

//sineWaveGenerator function - used to create synthetic data to test histogram functionality
Eigen::VectorXd sineWaveGenerator(double amplitude, double xStep, int xNow, int xEnd)
{
    unsigned int iterateAmount = ceil((xEnd - xNow) / xStep);
    Eigen::VectorXd sineWaveResultOriginal;
    sineWaveResultOriginal.resize(iterateAmount + 1);
    Eigen::VectorXd sineWaveResult = sineWaveResultOriginal.transpose();
    double sineResult;
    double omega = 2.0 * std::numbers::pi;
    int iterateCount = 0;
    for (double step = xNow; step < xEnd; step += xStep) {
        sineResult = amplitude * (sin(omega * step));
        sineWaveResult(iterateCount) = sineResult;
        iterateCount++;
    }
    return sineWaveResult;
}

int main(int argc, char* argv[])
{
    const std::string appDir = utf8_from_path(executable_dir()); // the examples find the data relative to themselves
    //code to generate source localization data

    // Command Line Parser
    CommandLineParser parser("Histogram Example");
    parser.add_help_option();
    parser.add_option({{"fwd"}, "Path to forward solution <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif"});
    parser.add_option({{"cov"}, "Path to covariance <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif"});
    parser.add_option({{"ave"}, "Path to evoked <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif"});
    parser.add_option({{"method"}, "Inverse estimation <method>, i.e., 'MNE', 'dSPM' or 'sLORETA'.", "method", "dSPM"});
    parser.add_option({{"snr"}, "The SNR value used for computation <snr>.", "snr", "1.0"});
    parser.add_option({{"stcOut"}, "Path to stc <file>, which is to be written.", "file", ""});
    parser.add_option({{"invOut"}, "Path to inverse <file>, which is to be written.", "file", ""});
    parser.add_option({{"backend"}, "Window of the histogram: qt or sdl.", "name", "qt"});

    parser.process(argc, argv, "ex_histogram", MNE_CPP_VERSION);

    // Source Estimate

    double snr = to_double(parser.value("snr")).value_or(0.0);
    std::string method = parser.value("method");

    std::string t_sFileNameClusteredInv = parser.value("invOut");
    std::string t_sFileNameStc = parser.value("stcOut");

    double lambda2 = 1.0 / pow(snr, 2);
    Log::debug("Start calculation with: SNR {} ; Lambda {} ; Method {} ; stc: {}", snr, lambda2, method, t_sFileNameStc);

    // Load data
    // Without a baseline the DC offset of the average dominates the estimate
    Evoked evoked = read_evoked(path_from_utf8(parser.value("ave")), 0, {{-0.2f, 0.0f}}).value();

    std::cout << "evoked first " << evoked.first << "; last " << evoked.last << std::endl;

    Forward t_Fwd(path_from_utf8(parser.value("fwd")));
    if (t_Fwd.empty())
        return 1;

    FreeSurferAnnotationSet t_annotationSet("sample", 2, "aparc.a2009s", path_from_utf8(appDir + "/../resources/data/MNE-sample-data/subjects"));

    Covariance noise_cov = read_cov(parser.value("cov")).value();

    // regularize noise covariance
    noise_cov = noise_cov.regularize(evoked.info, 0.05, 0.05, 0.1, true);

    //
    // Cluster forward solution;
    //
    Forward t_clusteredFwd = t_Fwd.cluster_forward_solution(t_annotationSet, 20); //40);

    //    std::cout << "Size " << t_clusteredFwd.sol->data.rows() << " x " << t_clusteredFwd.sol->data.cols() << std::endl;
    //    std::cout << "Clustered Fwd:\n" << t_clusteredFwd.sol->data.row(0) << std::endl;

    //
    // make an inverse operators
    //
    Info info = evoked.info;

    InverseOperator inverse_operator(info, t_clusteredFwd, noise_cov, 0.2f, 0.8f);

    //
    // save clustered inverse
    //
    if (!t_sFileNameClusteredInv.empty()) {
        if (auto written = inverse_operator.write(path_from_utf8(t_sFileNameClusteredInv)); !written) {
            Log::warning("{}", written.error().what());
        }
    }

    //
    // Compute inverse solution
    //
    MinimumNorm minimumNorm(inverse_operator, lambda2, method);
    SourceEstimate sourceEstimate = minimumNorm.calculateInverse(evoked);
    // The source amplitudes at 100 ms, near the peak of the auditory response
    const int peakSample = static_cast<int>(std::lround((0.1f - sourceEstimate.tmin) / sourceEstimate.tstep));
    VectorXd sourceEstimateData = sourceEstimate.data.col(peakSample);

    bool bMakeSymmetrical;
    bMakeSymmetrical = false; //bMakeSymmetrical option: false means data is unchanged, true means histogram x axis is symmetrical to the right and left
    int classAmount = 10;     //initialize the amount of classes and class frequencies
    double inputGlobalMin = 0.0,
           inputGlobalMax = 0.0;
    mne::Vector<double> resultClassLimit;
    mne::Vector<int> resultFrequency;

    //start of the histogram calculation, similar to matlab function of the same name
    using Clock = std::chrono::steady_clock;
    const auto msSince = [](Clock::time_point start) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
    };
    const Clock::time_point myTimerHistCounts = Clock::now();
    Eigen::VectorXd dataSine;
    dataSine = sineWaveGenerator(1.0e-6, (1.0 / 1.0e6), 0.0, 1.0); //creates synthetic data using sineWaveGenerator function
    Log::debug("sourceEstimateData.rows = {}", sourceEstimateData.rows());
    Log::debug("sourceEstaimateData.cols = {}", sourceEstimateData.cols());
    Numerics::histcounts<double>(VectorView<const double>(sourceEstimateData.data(), static_cast<std::size_t>(sourceEstimateData.size())), bMakeSymmetrical, classAmount, resultClassLimit, resultFrequency, inputGlobalMin, inputGlobalMax); //user input to normalize and sort the data matrix
    std::cout << "resultClassLimits = " << Eigen::Map<const VectorXd>(resultClassLimit.data_handle(), static_cast<Eigen::Index>(resultClassLimit.size())) << std::endl;
    std::cout << "resultFrequency = " << Eigen::Map<const VectorXi>(resultFrequency.data_handle(), static_cast<Eigen::Index>(resultFrequency.size())) << std::endl;
    Log::debug("HistCounts timer: {}", msSince(myTimerHistCounts));

    // The histogram as a curve through its class marks (centre, count)
    const Clock::time_point myTimerHistogram = Clock::now();
    SplinePlot histogram;
    histogram.set_title(std::format("{} of {} clustered sources at 100 ms", method, sourceEstimateData.size()));
    const std::size_t classes = resultFrequency.size();
    std::vector<viz::Point> classMarks;
    classMarks.reserve(classes);
    for (std::size_t c = 0; c < classes; ++c) {
        classMarks.push_back({(resultClassLimit[c] + resultClassLimit[c + 1]) / 2.0, static_cast<double>(resultFrequency[c])});
    }
    histogram.set_classes(std::move(classMarks), resultClassLimit[0], resultClassLimit[classes]);
    histogram.set_x_label(method);
    histogram.set_y_label("Sources");
    // Markers at the 50th, 90th and 99th percentile, e.g. as the limits of a colour map
    VectorXd sorted = sourceEstimateData;
    std::sort(sorted.data(), sorted.data() + sorted.size());
    const auto percentile = [&](double q) {
        return sorted(static_cast<Index>(q * static_cast<double>(sorted.size() - 1)));
    };
    histogram.place_thresholds(percentile(0.5), percentile(0.9), percentile(0.99));

    // Drawn at 800 x 600 with the bundled fonts
    const viz::DisplayList figure = histogram.render(800, 600, viz::FontTextMetrics(viz::FontLibrary::shared()), viz::Font{});
    Log::debug("Histogram timer: {}", msSince(myTimerHistogram));

    viz::FigureWriter::save(figure, "histogram", std::format("Distribution of the {} values of the {} clustered sources at 100 ms in {} classes, with markers at the 50th, 90th and 99th percentile.", method, sourceEstimateData.size(), classAmount));
    if (!viz::FigureWriter::directory().empty()) {
        return 0;
    }
    // The histogram in a window; --backend qt (default) or sdl
    viz::ChartFigure chart(viz::ChartFigure::painter_of(histogram));
    viz::FigureView view(chart);
    return show_surface(parser.value("backend"), view, "MNE-CPP histogram");
}

//=============================================================================================================
