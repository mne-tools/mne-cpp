//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2012
 * @brief    Cluster the forward solution by cortical parcellation and compute an MNE, dSPM or sLORETA estimate of an evoked response.
 *
 * With MNE_CPP_FIGURE_DIR set, the estimate at its peak is rendered on the cortex on the CPU (BrainSnapshot) and written
 * as a figure with the time course of the peak source, and the example exits instead of opening the interactive view.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/fs/fs.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
#include <mne/math/math.h>
#include <mne/viz/viz.h>

#include <brain_scene_window.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;
using namespace mne::viz;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * Writes the source estimate at its peak after the stimulus on the cortex of both hemispheres, from the left and from the right,
 * and the time course of the source with the largest value.
 *
 * @param[in] stc        The source estimate, the sources of the left hemisphere first.
 * @param[in] src        The source spaces of the forward solution of the estimate.
 * @param[in] surfaces   Surfaces of the hemispheres the estimate is shown on.
 * @param[in] method     Name of the estimate, e.g. "dSPM".
 * @param[in] what       What was estimated, for the captions.
 *
 * @return Whether the figures were written.
 */
bool writeSourceEstimateFigures(const SourceEstimate& stc, const SourceSpaces& src, FreeSurferSurfaceSet& surfaces, const std::string& method, const std::string& what)
{
    if (stc.data.size() == 0 || stc.times.size() != stc.data.cols() || src.size() == 0) {
        return false;
    }
    // The peak: the largest magnitude after the stimulus, or over all times if there is no sample after it
    Eigen::Index firstSample = 0;
    while (firstSample < stc.times.size() && stc.times(firstSample) < 0.f) {
        ++firstSample;
    }
    if (firstSample == stc.times.size()) {
        firstSample = 0;
    }
    Eigen::Index peakSource = 0;
    Eigen::Index peakSample = 0;
    const double peak = stc.data.rightCols(stc.data.cols() - firstSample).cwiseAbs().maxCoeff(&peakSource, &peakSample);
    peakSample += firstSample;
    const double threshold = 0.5 * peak;
    const double peakTime = stc.times(peakSample);
    //! [source_location_usage]
    // The row of the peak: its hemisphere, its cluster's centroid and vertices, the label of the cluster
    const auto peakLocation = src.locate(SourceIndex(static_cast<int>(peakSource)));
    if (!peakLocation) {
        Log::warning("Cannot locate the peak source: {}", peakLocation.error().what());
        return false;
    }
    //! [source_location_usage]
    const Eigen::VectorXd peakValues = stc.data.col(peakSample).cwiseAbs();

    // Both hemispheres, the values at the peak spread over the cortex and coloured above half the peak
    // Where the figure puts the estimate, for the check against the expected anatomy: the drawn peak of each hemisphere
    // and the source the caption names, on the vertices of the subject's surfaces
    FigurePlacement placement;
    placement.set_time(peakTime);
    placement.add("peak_source").on_vertex(peakLocation->hemi, peakLocation->vertex).with_value(peak).with_name(peakLocation->name);
    BrainSnapshot snapshot;
    std::string surfaceType;
    for (const auto& [hemi, surface] : surfaces.data()) {
        const bool left = surface.hemi() == 0;
        //! [map_source_values_usage]
        // The clusters of the hemisphere on their vertices, spread over the cortex as mne_render does
        const auto mapped = map_source_values(surface, src, peakValues, SurfaceSpread::fill_then_smooth(5));
        if (!mapped) {
            Log::warning("Cannot place the estimate on the {} hemisphere: {}", left ? "left" : "right", mapped.error().what());
            return false;
        }
        //! [map_source_values_usage]
        const Eigen::VectorXf& activity = *mapped;
        placement.add_peak("peak", surface.hemi(), activity);
        std::vector<std::uint32_t> colors(static_cast<std::size_t>(activity.size()), 0u);
        for (Eigen::Index v = 0; v < activity.size(); ++v) {
            if (activity[v] >= threshold && peak > threshold) {
                const Color c = map_color(Colormap::Hot, std::clamp((activity[v] - threshold) / (peak - threshold), 0.0, 1.0));
                colors[static_cast<std::size_t>(v)] = std::uint32_t{c.r} | (std::uint32_t{c.g} << 8) | (std::uint32_t{c.b} << 16) | (0xFFu << 24);
            }
        }
        auto brainSurface = std::make_shared<BrainSurface>();
        brainSurface->fromSurface(surface);
        brainSurface->setHemi(surface.hemi());
        brainSurface->setTissueType(BrainSurface::TissueBrain);
        brainSurface->applySourceEstimateColors(colors);
        surfaceType = surface.surf().empty() ? "inflated" : surface.surf();
        snapshot.set_surface(std::format("{}_{}", left ? "lh" : "rh", surfaceType), brainSurface);
    }
    if (surfaceType.empty()) {
        return false;
    }
    const auto lh = snapshot.surfaces().find("lh_" + surfaceType);
    const auto rh = snapshot.surfaces().find("rh_" + surfaceType);
    if (surfaceType == "inflated" && lh != snapshot.surfaces().end() && rh != snapshot.surfaces().end()) {
        // Inflated hemispheres overlap; the brain view moves them 5 mm apart
        const float lhMaxX = lh->second->maxX();
        const float rhMinX = rh->second->minX();
        lh->second->translateX(-0.0025f - lhMaxX);
        rh->second->translateX(0.0025f - rhMinX);
    }
    snapshot.view().surfaceType = surfaceType;
    snapshot.view().overlayMode = ModeSourceEstimate;
    snapshot.view().zoom = 3.f;
    snapshot.set_background(Color::white());

    // The left hemisphere from the left and the right one from the right, above a colour bar
    const FontTextMetrics metrics(FontLibrary::shared());
    const Font font{"", 0.0, 13.0};
    constexpr double kWidth = 480.0;
    constexpr double kHeight = 400.0;
    constexpr double kBar = 70.0;
    Canvas canvas(2 * kWidth, kHeight + kBar, Color::white());
    canvas.set_antialiasing(true);
    canvas.set_font(font);
    canvas.set_pen(Color::black());
    const std::array<std::pair<ViewPreset, const char*>, 2> views{{{ViewPreset::Left, "left hemisphere from the left"}, {ViewPreset::Right, "right hemisphere from the right"}}};
    for (std::size_t i = 0; i < views.size(); ++i) {
        snapshot.view().preset = static_cast<int>(views[i].first);
        const auto image = std::make_shared<const Image>(snapshot.render(static_cast<int>(kWidth), static_cast<int>(kHeight), 2.0));
        const double left = static_cast<double>(i) * kWidth;
        canvas.draw_image(Rect{left, 0.0, kWidth, kHeight}, image, true);
        canvas.draw_text(Rect{left, 8.0, kWidth, 24.0}, Align::HCenter | Align::VCenter, views[i].second);
    }
    std::vector<GradientStop> stops;
    stops.reserve(11);
    for (int i = 0; i <= 10; ++i) {
        stops.push_back({0.1 * i, map_color(Colormap::Hot, 0.1 * i)});
    }
    const Rect bar{kWidth - 200.0, kHeight + 8.0, 400.0, 16.0};
    canvas.fill_rect(bar, Brush::linear_gradient({bar.x, 0.0}, {bar.x + bar.width, 0.0}, std::move(stops)));
    canvas.draw_text(Rect{bar.x - 110.0, bar.y, 100.0, bar.height}, Align::Right | Align::VCenter, std::format("{:.3g}", threshold));
    canvas.draw_text(Rect{bar.x + bar.width + 10.0, bar.y, 100.0, bar.height}, Align::Left | Align::VCenter, std::format("{:.3g}", peak));
    canvas.draw_text(Rect{0.0, bar.y + bar.height + 6.0, 2 * kWidth, 24.0}, Align::HCenter | Align::VCenter,
                     std::format("|{}| at t = {:.0f} ms; below half the peak not coloured", method, 1000.0 * peakTime));
    const std::filesystem::path figure = FigureWriter::save(canvas.take(), "source_estimate",
                                                            std::format("{} {} at its peak after the stimulus, t = {:.0f} ms, on the {} surfaces: the values of the {} sources spread over the "
                                                                        "cortex and coloured from half the peak value {:.3g} upwards; the largest is at {}.",
                                                                        method, what, 1000.0 * peakTime, surfaceType, stc.data.rows(), peak, peakLocation->name));
    placement.save(figure);
    bool written = !figure.empty();

    // The time course of the source with the peak and the mean magnitude over all sources
    const std::vector<double> times(stc.times.data(), stc.times.data() + stc.times.size());
    std::vector<double> course(times.size());
    std::vector<double> mean(times.size());
    for (Eigen::Index t = 0; t < stc.data.cols(); ++t) {
        course[static_cast<std::size_t>(t)] = stc.data(peakSource, t);
        mean[static_cast<std::size_t>(t)] = stc.data.col(t).cwiseAbs().mean();
    }
    LineChart chart;
    chart.set_title(std::format("{} time course at the peak source", method));
    chart.set_x_label("time (s)");
    chart.set_y_label(method);
    chart.add_series(times, course, peakLocation->name, Color{200, 30, 30});
    chart.add_series(times, mean, "mean |value| over all sources", Color{90, 90, 90});
    chart.add_series({peakTime, peakTime}, {std::min(0.0, *std::ranges::min_element(course)), peak}, std::format("peak, {:.0f} ms", 1000.0 * peakTime), Color{40, 90, 200}, LineStyle::Dash);
    written &= !FigureWriter::save(chart.render(900, 460, metrics, font), "peak_time_course",
                                   std::format("{} time course of the source with the largest value ({}, red) and the mean magnitude over all {} "
                                               "sources (grey); the dashed line marks the peak shown on the cortex.",
                                               method, peakLocation->name, stc.data.rows()))
                    .empty();
    return written;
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
    CommandLineParser parser("Clustered Inverse MNE Example");
    parser.add_help_option();
    parser.add_option({{"fwd"}, "Path to the forward solution <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif"});
    parser.add_option({{"cov"}, "Path to the covariance <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif"});
    parser.add_option({{"ave"}, "Path to the evoked/average <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif"});
    parser.add_option({{"snr"}, "The <snr> value used for computation.", "snr", "1.0"});
    parser.add_option({{"method"}, "Inverse estimation <method>, i.e., 'MNE', 'dSPM' or 'sLORETA'.", "method", "dSPM"});
    parser.add_option({{"invOut"}, "Path to inverse <file>, which is to be written.", "file", ""});
    parser.add_option({{"stcOut"}, "Path to stc <file>, which is to be written.", "file", ""});
    parser.add_option({{"surfType"}, "Surface type <type>.", "type", "orig"});
    parser.add_option({{"annotType"}, "Annotation type <type>.", "type", "aparc.a2009s"});
    parser.add_option({{"hemi"}, "Selected hemisphere <hemi>.", "hemi", "2"});
    parser.add_option({{"subject"}, "Selected subject <subject>.", "subject", "sample"});
    parser.add_option({{"subjectPath"}, "Selected subject path <subjectPath>.", "subjectPath", appDir + "/../resources/data/MNE-sample-data/subjects"});

    parser.add_option({{"backend"}, "Window of the brain scene: qt or sdl.", "name", "qt"});

    parser.process(argc, argv, "ex_clustered_inverse_mne", MNE_CPP_VERSION);

    //Parse inputs

    double snr = to_double(parser.value("snr")).value_or(0.0);
    std::string method = parser.value("method");

    std::string t_sFileNameClusteredInv = parser.value("invOut");
    std::string t_sFileNameStc = parser.value("stcOut");

    double lambda2 = 1.0 / pow(snr, 2);

    FreeSurferSurfaceSet t_surfSet(parser.value("subject"), to_int(parser.value("hemi")).value_or(0), parser.value("surfType"), path_from_utf8(parser.value("subjectPath")));
    FreeSurferAnnotationSet t_annotationSet(parser.value("subject"), to_int(parser.value("hemi")).value_or(0), parser.value("annotType"), path_from_utf8(parser.value("subjectPath")));

    Log::debug("Start calculation with: SNR {} ; Lambda {} ; Method {} ; stc: {}", snr, lambda2, method, t_sFileNameStc);

    // Load data
    // The mean before the stimulus is subtracted, as mne.read_evokeds(baseline=(None, 0)): without it the DC offsets of the
    // average dominate the estimate and put its peak far from the auditory cortex
    Evoked evoked = read_evoked(path_from_utf8(parser.value("ave")), 0, {{-0.2f, 0.0f}}).value();

    std::cout << "evoked first " << evoked.first << "; last " << evoked.last << std::endl;

    Forward t_Fwd(path_from_utf8(parser.value("fwd")));
    if (t_Fwd.empty())
        return 1;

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

    if (sourceEstimate.empty())
        return 1;

    // View activation time-series
    std::cout << "\nsourceEstimate:\n"
              << sourceEstimate.data.block(0, 0, 10, 10) << std::endl;
    std::cout << "time\n"
              << sourceEstimate.times.block(0, 0, 1, 10) << std::endl;
    std::cout << "timeMin\n"
              << sourceEstimate.times[0] << std::endl;
    std::cout << "timeMax\n"
              << sourceEstimate.times[sourceEstimate.times.size() - 1] << std::endl;
    std::cout << "time step\n"
              << sourceEstimate.tstep << std::endl;

    //Condition Numbers
    //    MatrixXd mags(102, t_Fwd.sol->data.cols());
    //    int count = 0;
    //    for(int i = 2; i < 306; i += 3)
    //    {
    //        mags.row(count) = t_Fwd.sol->data.row(i);
    //        ++count;
    //    }
    //    MatrixXd magsClustered(102, t_clusteredFwd.sol->data.cols());
    //    count = 0;
    //    for(int i = 2; i < 306; i += 3)
    //    {
    //        magsClustered.row(count) = t_clusteredFwd.sol->data.row(i);
    //        ++count;
    //    }

    //    MatrixXd grads(204, t_Fwd.sol->data.cols());
    //    count = 0;
    //    for(int i = 0; i < 306; i += 3)
    //    {
    //        grads.row(count) = t_Fwd.sol->data.row(i);
    //        ++count;
    //        grads.row(count) = t_Fwd.sol->data.row(i+1);
    //        ++count;
    //    }
    //    MatrixXd gradsClustered(204, t_clusteredFwd.sol->data.cols());
    //    count = 0;
    //    for(int i = 0; i < 306; i += 3)
    //    {
    //        gradsClustered.row(count) = t_clusteredFwd.sol->data.row(i);
    //        ++count;
    //        gradsClustered.row(count) = t_clusteredFwd.sol->data.row(i+1);
    //        ++count;
    //    }

    mne::Vector<double> s;

    const auto& forwardData = t_Fwd.sol.data;
    const auto& clusteredData = t_clusteredFwd.sol.data;
    double t_dConditionNumber = Linalg::getConditionNumber(MatrixView<const double>(forwardData.data(), forwardData.rows(), forwardData.cols()), s);
    double t_dConditionNumberClustered = Linalg::getConditionNumber(MatrixView<const double>(clusteredData.data(), clusteredData.rows(), clusteredData.cols()), s);

    std::cout << "Condition Number:\n"
              << t_dConditionNumber << std::endl;
    std::cout << "Clustered Condition Number:\n"
              << t_dConditionNumberClustered << std::endl;

    std::cout << "ForwardSolution" << t_Fwd.sol.data.block(0, 0, 10, 10) << std::endl;

    std::cout << "Clustered ForwardSolution" << t_clusteredFwd.sol.data.block(0, 0, 10, 10) << std::endl;

    //    double t_dConditionNumberMags = Linalg::getConditionNumber(mags, s);
    //    double t_dConditionNumberMagsClustered = Linalg::getConditionNumber(magsClustered, s);

    //    std::cout << "Condition Number Magnetometers:\n" << t_dConditionNumberMags << std::endl;
    //    std::cout << "Clustered Condition Number Magnetometers:\n" << t_dConditionNumberMagsClustered << std::endl;

    //    double t_dConditionNumberGrads = Linalg::getConditionNumber(grads, s);
    //    double t_dConditionNumberGradsClustered = Linalg::getConditionNumber(gradsClustered, s);

    //    std::cout << "Condition Number Gradiometers:\n" << t_dConditionNumberGrads << std::endl;
    //    std::cout << "Clustered Condition Number Gradiometers:\n" << t_dConditionNumberGradsClustered << std::endl;

    //Source Estimate end
    //########################################################################################

    //    //only one time point - P100
    //    int sample = 0;
    //    for(int i = 0; i < sourceEstimate.times.size(); ++i)
    //    {
    //        if(sourceEstimate.times(i) >= 0)
    //        {
    //            sample = i;
    //            break;
    //        }
    //    }
    //    sample += (int)ceil(0.106/sourceEstimate.tstep); //100ms
    //    sourceEstimate = sourceEstimate.reduce(sample, 1);

    if (!t_sFileNameStc.empty()) {
        if (auto written = sourceEstimate.write(path_from_utf8(t_sFileNameStc)); !written) {
            Log::warning("{}", written.error().what());
        }
    }

    // Figures for the documentation: rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        const bool written = writeSourceEstimateFigures(sourceEstimate, t_clusteredFwd.src, t_surfSet, method,
                                                        std::format("estimate of '{}' on the clustered forward solution", evoked.comment));
        return written ? 0 : 1;
    }

    // The toolkit-free brain scene; --backend qt (default) or sdl chooses its window
    BrainSceneTree sceneTree;
    // The window host of the backend: its event loop runs the tasks the view hands over from its loading threads
    const std::unique_ptr<WorkbenchHost> host = make_window_host(parser.value("backend"), "MNE-CPP brain scene");
    if (!host) {
        return 1;
    }
    BrainSceneView brainView(host_dispatcher(*host));
    BrainSceneTree* pModel = &sceneTree;
    BrainSceneView* pBrainView = &brainView;
    pBrainView->setTree(pModel);

    // Add hemisphere surfaces
    for (auto it = t_surfSet.data().cbegin(); it != t_surfSet.data().cend(); ++it) {
        int hIdx = it->first;
        std::string hemi = (it->second.hemi() == 0) ? "lh" : "rh";
        std::string surfType = it->second.surf().empty() ? "inflated" : it->second.surf();
        pModel->addSurface(parser.value("subject"), hemi, surfType, it->second);
        if (t_annotationSet.size() > hIdx)
            pModel->addAnnotation(parser.value("subject"), hemi, t_annotationSet[hIdx]);
    }

    // Load source estimate and start streaming when loaded
    pBrainView->callbacks().source_estimate_loaded = [&](int /*nTimePoints*/) {
        pBrainView->setSourceColormap("hot");
        pBrainView->setSourceThresholds(0.0f, 0.5f, 10.0f);
        pBrainView->setRealtimeLooping(true);
        pBrainView->setRealtimeInterval(17);
        pBrainView->startRealtimeStreaming();
    };
    // The view places each row on its vertex, those of a clustered estimate on the centroids of their clusters
    if (auto loaded = pBrainView->loadSourceEstimate(sourceEstimate, t_clusteredFwd.src); !loaded) {
        Log::critical("{}", loaded.error().what());
        return 1;
    }

    return run_window(*host, *pBrainView);
}
