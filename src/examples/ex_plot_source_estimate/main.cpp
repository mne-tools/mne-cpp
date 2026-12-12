//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Felix Griesau <Felix.Griesau@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Simon Heinke <Simon.Heinke@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2016
 * Copyright (C) 2016, Lars Debor, Christoph Dinh, Felix Griesau, Juan Garcia-Prieto, Lorenz Esch,
 *                     Simon Heinke. All rights reserved.
 * @brief    Compute a clustered MNE, dSPM or sLORETA estimate of the sample evoked response and show it on the cortex in the 3D brain view of viz_qt.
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
#include <mne/fwd/fwd.h>
#include <mne/inv/inv.h>
#include <mne/io/io.h>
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
    const auto peakLocation = src.locate(SourceIndex(static_cast<int>(peakSource)));
    if (!peakLocation) {
        Log::warning("Cannot locate the peak source: {}", peakLocation.error().what());
        return false;
    }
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
        const auto mapped = map_source_values(surface, src, peakValues);
        if (!mapped) {
            Log::warning("Cannot place the estimate on the {} hemisphere: {}", left ? "left" : "right", mapped.error().what());
            return false;
        }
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
    CommandLineParser parser("3D Brain View Example");
    parser.add_help_option();
    // The auditory cortex lies in the Sylvian fissure, hidden on the pial surface
    parser.add_option({{"surfType"}, "Surface type <type>.", "type", "inflated"});
    parser.add_option({{"annotType"}, "Annotation type <type>.", "type", "aparc.a2009s"});
    parser.add_option({{"hemi"}, "Selected hemisphere <hemi>.", "hemi", "2"});
    parser.add_option({{"subject"}, "Selected subject <subject>.", "subject", "sample"});
    parser.add_option({{"subjectPath"}, "Selected subject path <subjectPath>.", "subjectPath", appDir + "/../resources/data/MNE-sample-data/subjects"});
    parser.add_option({{"doSourceLoc"}, "Do real time source localization.", "doSourceLoc", "true"});
    parser.add_option({{"fwd"}, "Path to forwad solution <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif"});
    parser.add_option({{"inv"}, "Path to inverse operator <file>.", "file", ""});
    parser.add_option({{"doClust"}, "Path to clustered inverse operator <doClust>.", "doClust", "true"});
    parser.add_option({{"cov"}, "Path to the covariance <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif"});
    parser.add_option({{"ave"}, "Path to the evoked/average <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif"});
    parser.add_option({{"method"}, "Inverse estimation <method>, i.e., 'MNE', 'dSPM' or 'sLORETA'.", "method", "dSPM"});
    parser.add_option({{"snr"}, "The SNR value used for computation <snr>.", "snr", "3.0"});
    parser.add_option({{"aveIdx"}, "The average <index> to choose from the average file.", "index", "1"});
    parser.add_option({{"backend"}, "Window of the brain scene: qt or sdl.", "name", "qt"});
    parser.process(argc, argv, "ex_plot_source_estimate", MNE_CPP_VERSION);

    bool bAddRtSourceLoc = false;
    if (parser.value("doSourceLoc") == "false" || parser.value("doSourceLoc") == "0") {
        bAddRtSourceLoc = false;
    } else if (parser.value("doSourceLoc") == "true" || parser.value("doSourceLoc") == "1") {
        bAddRtSourceLoc = true;
    }

    bool bDoClustering = false;
    if (parser.value("doClust") == "false" || parser.value("doClust") == "0") {
        bDoClustering = false;
    } else if (parser.value("doClust") == "true" || parser.value("doClust") == "1") {
        bDoClustering = true;
    }

    //Inits
    FreeSurferSurfaceSet tSurfSet(parser.value("subject"), to_int(parser.value("hemi")).value_or(0), parser.value("surfType"), path_from_utf8(parser.value("subjectPath")));
    FreeSurferAnnotationSet tAnnotSet(parser.value("subject"), to_int(parser.value("hemi")).value_or(0), parser.value("annotType"), path_from_utf8(parser.value("subjectPath")));

    Forward t_Fwd(path_from_utf8(parser.value("fwd")));
    Forward t_clusteredFwd;

    std::string t_sFileClusteredInverse = parser.value("inv");


    //########################################################################################
    //
    // Source Estimate START
    //
    //########################################################################################

    // Load data
    SourceEstimate sourceEstimate;
    // Baseline -200 to 0 ms, as mne.read_evokeds(baseline=(None, 0)); without it the DC offsets dominate the estimate
    Evoked evoked = read_evoked(path_from_utf8(parser.value("ave")), to_int(parser.value("aveIdx")).value_or(0), {{-0.2f, 0.0f}}).value();

    if (bAddRtSourceLoc) {
        double snr = to_double(parser.value("snr")).value_or(0.0);
        double lambda2 = 1.0 / pow(snr, 2);
        std::string method = parser.value("method");

        std::cout << std::endl;
        std::cout << "Evoked description: " << evoked.comment.c_str() << std::endl;

        if (t_Fwd.empty())
            return 1;

        Covariance noise_cov = read_cov(parser.value("cov")).value();

        // regularize noise covariance
        noise_cov = noise_cov.regularize(evoked.info, 0.05, 0.05, 0.1, true);

        //
        // Cluster forward solution;
        //
        if (bDoClustering) {
            t_clusteredFwd = t_Fwd.cluster_forward_solution(tAnnotSet, 40);
        } else {
            t_clusteredFwd = t_Fwd;
        }

        //
        // make an inverse operators
        //
        Info info = evoked.info;

        InverseOperator inverse_operator(info, t_clusteredFwd, noise_cov, 0.2f, 0.8f);

        if (!t_sFileClusteredInverse.empty()) {
            if (auto written = inverse_operator.write(path_from_utf8(t_sFileClusteredInverse)); !written) {
                Log::warning("{}", written.error().what());
            }
        }

        //
        // Compute inverse solution
        //
        MinimumNorm minimumNorm(inverse_operator, lambda2, method);
        sourceEstimate = minimumNorm.calculateInverse(evoked);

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
    }

    //########################################################################################
    //
    //Source Estimate END
    //
    //########################################################################################

    // Figures for the documentation: the source estimate, rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        if (!bAddRtSourceLoc) {
            Log::warning("No source estimate was computed (doSourceLoc is false), so there is no figure to write.");
            return 0;
        }
        const bool written = writeSourceEstimateFigures(sourceEstimate, t_clusteredFwd.src, tSurfSet, parser.value("method"),
                                                        std::format("estimate of '{}' on the {} forward solution", evoked.comment, bDoClustering ? "clustered" : "full"));
        return written ? 0 : 1;
    }

    //Create 3D data model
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

    //Add fressurfer surface set including both hemispheres
    for (auto it = tSurfSet.data().cbegin(); it != tSurfSet.data().cend(); ++it) {
        int hIdx = it->first;
        std::string hemi = (it->second.hemi() == 0) ? "lh" : "rh";
        std::string surfType = it->second.surf().empty() ? "inflated" : it->second.surf();
        pModel->addSurface(parser.value("subject"), hemi, surfType, it->second);
        if (tAnnotSet.size() > hIdx)
            pModel->addAnnotation(parser.value("subject"), hemi, tAnnotSet[hIdx]);
    }

    //Read and show BEM
    BEMSurfaceSet t_Bem(path_from_utf8(appDir + "/../resources/data/MNE-sample-data/subjects/sample/bem/sample-5120-5120-5120-bem.fif"));
    for (std::size_t i = 0; i < t_Bem.size(); ++i) {
        pModel->addBemSurface(parser.value("subject"), "BEM", t_Bem[i]);
    }
    // Head and skull as translucent shells, so that the estimate on the cortex stays visible
    pBrainView->setBemShaderMode("Holographic");

    //Read and show sensor helmets
    pBrainView->loadSensors(path_from_utf8(appDir + "/../resources/general/sensorSurfaces/306m_rt.fif"));

    // Read and show digitizer points
    DigPointSet t_Dig = read_dig_fif(appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif").value();

    if (const auto added = pModel->addDigitizerData(t_Dig.points()); !added) {
        Log::warning("{}", added.error().what());
    }

    // Load sensor field data from evoked file for MEG/EEG field mapping
    pBrainView->loadSensorField(path_from_utf8(parser.value("ave")), to_int(parser.value("aveIdx")).value_or(0));

    if (bAddRtSourceLoc) {
        // Load source estimate and configure visualization
        pBrainView->callbacks().source_estimate_loaded = [&](int /*nTimePoints*/) {
            pBrainView->setSourceColormap("jet");
            pBrainView->setSourceThresholds(0.0f, 0.5f, 10.0f);
        };
        // The view places each row on its vertex, those of a clustered estimate on the centroids of their clusters
        if (auto loaded = pBrainView->loadSourceEstimate(sourceEstimate, t_clusteredFwd.src); !loaded) {
            Log::critical("{}", loaded.error().what());
            return 1;
        }
    }

    return run_window(*host, *pBrainView);
}
