//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2013-2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     July, 2013
 * @brief    Average a raw recording and compute an MNE, dSPM or sLORETA estimate with a parcellation-clustered forward solution.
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
#include <mne/math/math.h>
#include <mne/viz/viz.h>

#include <brain_scene_window.h>
#include <time.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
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
    CommandLineParser parser("Clustered Inverse Raw Example");
    parser.add_help_option();
    parser.add_option({{"fileIn"}, "The input file <in>.", "in", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif"});
    parser.add_option({{"surfType"}, "Surface type <type>.", "type", "inflated"});
    parser.add_option({{"annotType"}, "Annotation type <type>.", "type", "aparc.a2009s"});
    parser.add_option({{"subject"}, "Selected subject <subject>.", "subject", "sample"});
    parser.add_option({{"subjectPath"}, "Selected subject path <subjectPath>.", "subjectPath", appDir + "/../resources/data/MNE-sample-data/subjects"});
    parser.add_option({{"fwd"}, "Path to forwad solution <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif"});
    parser.add_option({{"cov"}, "Path to the covariance <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif"});
    parser.add_option({{"aveIdx"}, "The average <index> to choose from the average file.", "index", "1"});
    parser.add_option({{"eve"}, "Path to the event <file>.", "file", appDir + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw-eve.fif"});
    parser.add_option({{"hemi"}, "Selected hemisphere <hemi>.", "hemi", "2"});
    parser.add_option({{"method"}, "Inverse estimation <method>, i.e., 'MNE', 'dSPM' or 'sLORETA'.", "method", "dSPM"});
    parser.add_option({{"snr"}, "The SNR value used for computation <snr>.", "snr", "1.0"});
    parser.add_option({{"invOut"}, "Path to inverse <file>, which is to be written.", "file", ""});
    parser.add_option({{"stcOut"}, "Path to stc <file>, which is to be written.", "file", ""});
    parser.add_option({{"keepComp"}, "Keep compensators.", "keepComp", "false"});
    parser.add_option({{"pickAll"}, "Pick all channels.", "pickAll", "true"});
    parser.add_option({{"destComps"}, "<Destination> of the compensator which is to be calculated.", "destination", "0"});

    parser.add_option({{"backend"}, "Window of the brain scene: qt or sdl.", "name", "qt"});

    parser.process(argc, argv, "ex_clustered_inverse_mne_raw", MNE_CPP_VERSION);

    // Load files
    const std::filesystem::path t_fileFwd = path_from_utf8(parser.value("fwd"));
    const std::string t_fileRaw = parser.value("fileIn");
    std::string t_sEventName = parser.value("eve");

    FreeSurferSurfaceSet t_surfSet(parser.value("subject"), to_int(parser.value("hemi")).value_or(0), parser.value("surfType"), path_from_utf8(parser.value("subjectPath")));
    FreeSurferAnnotationSet t_annotationSet(parser.value("subject"), to_int(parser.value("hemi")).value_or(0), parser.value("annotType"), path_from_utf8(parser.value("subjectPath")));

    int event = to_int(parser.value("aveIdx")).value_or(0);

    float tmin = -0.2f;
    float tmax = 0.4f;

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

    int k, p;

    //
    //   Setup for reading the raw data
    //
    Raw raw = read_raw_fif(parser.value("fileIn")).value();

    RowVectorXi picks;
    if (pick_all) {
        //
        // Pick all
        //
        picks.resize(raw.info.nchan);

        for (k = 0; k < raw.info.nchan; ++k)
            picks(k) = k;
        //
    } else {
        StringList include{"STI 014"};
        bool want_meg = true;
        bool want_eeg = false;
        bool want_stim = false;

        picks = raw.info.pick_types(want_meg, want_eeg, want_stim, include, raw.info.bads); //prefer member function
    }

    StringList ch_names;
    for (k = 0; k < picks.cols(); ++k)
        ch_names.push_back(raw.info.ch_names[picks(0, k)]);

    // SSP operator and CTF compensation, both applied by read_raw_segment
    raw.activate_projections();
    if (!keep_comp) {
        if (auto compensated = raw.apply_gradient_compensation(dest_comp); !compensated) {
            printf("%s\n", compensated.error().what());
            return 1;
        }
    }
    //
    //  Read the events
    //
    MatrixXi events;
    if (t_sEventName.size() == 0) {
        p = static_cast<int>(t_fileRaw.find(".fif")); // -1 if it is missing
        if (p > 0) {
            t_sEventName = std::string(t_fileRaw).replace(static_cast<std::size_t>(p), 4, "-eve.fif");
        } else {
            printf("Raw file name does not end properly\n");
            return 0;
        }
        //        events = mne_read_events(t_sEventName);

        events = read_events_fif(path_from_utf8(t_sEventName)).value().events;
        printf("Events read from %s\n", t_sEventName.c_str());
    } else {
        //
        //   Binary file
        //
        p = static_cast<int>(t_fileRaw.find(".fif")); // -1 if it is missing
        if (p > 0) {
            if (auto read = read_events_fif(path_from_utf8(t_sEventName))) {
                events = std::move(read->events);
            } else {
                printf("Error while read events.\n");
                return 0;
            }
            printf("Binary event file %s read\n", t_sEventName.c_str());
        } else {
            //
            //   Text file
            //
            printf("Text file %s is not supported jet.\n", t_sEventName.c_str());
            //            try
            //                events = load(eventname);
            //            catch
            //                error(me,mne_omit_first_line(lasterr));
            //            end
            //            if size(events,1) < 1
            //                error(me,'No data in the event file');
            //            end
            //            //
            //            //   Convert time to samples if sample number is negative
            //            //
            //            for p = 1:size(events,1)
            //                if events(p,1) < 0
            //                    events(p,1) = events(p,2)*raw.info.sfreq;
            //                end
            //            end
            //            //
            //            //    Select the columns of interest (convert to integers)
            //            //
            //            events = int32(events(:,[1 3 4]));
            //            //
            //            //    New format?
            //            //
            //            if events(1,2) == 0 && events(1,3) == 0
            //                fprintf(1,'The text event file %s is in the new format\n',eventname);
            //                if events(1,1) ~= raw.first_samp
            //                    error(me,'This new format event file is not compatible with the raw data');
            //                end
            //            else
            //                fprintf(1,'The text event file %s is in the old format\n',eventname);
            //                //
            //                //   Offset with first sample
            //                //
            //                events(:,1) = events(:,1) + raw.first_samp;
            //            end
        }
    }

    //
    //    Select the desired events
    //
    int count = 0;
    MatrixXi selected = MatrixXi::Zero(1, events.rows());
    for (p = 0; p < events.rows(); ++p) {
        if (events(p, 1) == 0 && events(p, 2) == event) {
            selected(0, count) = p;
            ++count;
        }
    }
    selected.conservativeResize(1, count);
    if (count > 0)
        printf("%d matching events found\n", count);
    else {
        printf("No desired events found.\n");
        return 0;
    }

    fiff_int_t event_samp, from, to;
    MatrixXd timesDummy;

    Epochs data;

    EpochData* epoch = NULL;

    MatrixXd times;

    for (p = 0; p < count; ++p) {
        //
        //       Read a data segment
        //
        event_samp = events(selected(p), 0);
        // The first sample rounded as mne.Epochs rounds it; a truncated product would start one sample early
        from = event_samp + static_cast<fiff_int_t>(std::lround(tmin * raw.info.sfreq));
        to = event_samp + floor(tmax * raw.info.sfreq + 0.5);

        epoch = new EpochData();

        if (raw.read_raw_segment(epoch->data, timesDummy, from, to, picks)) {
            if (p == 0) {
                times.resize(1, to - from + 1);
                for (int i = 0; i < times.cols(); ++i)
                    times(0, i) = ((float)(from - event_samp + i)) / raw.info.sfreq;
            }

            epoch->event = event;
            // Relative to the event, as Epochs::readEpochs sets them; average() takes its times from them
            epoch->tmin = static_cast<float>(from - event_samp) / raw.info.sfreq;
            epoch->tmax = static_cast<float>(to - event_samp) / raw.info.sfreq;

            data.push_back(std::shared_ptr<EpochData>(epoch)); //List takes ownwership of the pointer - no delete need
        } else {
            printf("Can't read the event data segments");
            return 0;
        }
    }

    if (data.size() > 0) {
        printf("Read %lld epochs, %d samples each.\n",
               static_cast<long long>(data.size()),
               static_cast<int>(data[0]->data.cols()));

        //DEBUG
        std::cout << data[0]->data.block(0, 0, 10, 10) << std::endl;
        Log::debug("{} x {}", data[0]->data.rows(), data[0]->data.cols());

        std::cout << times.block(0, 0, 1, 10) << std::endl;
        Log::debug("{} x {}", times.rows(), times.cols());
    }

    // The average of every epoch of the event, so that the estimate and its figures are the same in every run
    const VectorXi vecSel = VectorXi::LinSpaced(static_cast<Eigen::Index>(data.size()), 0, static_cast<int>(data.size()) - 1);

    Evoked evoked = data.average(raw.info, tmin * raw.info.sfreq, floor(tmax * raw.info.sfreq + 0.5), vecSel);

    // Baseline: the mean before the stimulus
    std::pair<float, float> baseline(tmin, 0.0f);
    evoked.applyBaselineCorrection(baseline);

    //########################################################################################
    // Source Estimate

    //
    // Settings
    //
    double snr = to_double(parser.value("snr")).value_or(0.0);
    std::string method = parser.value("method");

    std::string t_sFileNameClusteredInv = parser.value("invOut");
    std::string t_sFileNameStc = parser.value("stcOut");

    double lambda2 = 1.0 / pow(snr, 2);
    Log::debug("Start calculation with: SNR {} ; Lambda {} ; Method {} ; stc: {}", snr, lambda2, method, t_sFileNameStc);

    //
    // Load data
    //
    Forward t_Fwd(t_fileFwd);
    if (t_Fwd.empty())
        return 1;

    Covariance noise_cov = read_cov(parser.value("cov")).value();

    //
    // regularize noise covariance
    //
    noise_cov = noise_cov.regularize(evoked.info, 0.05, 0.05, 0.1, true);

    //
    // Cluster forward solution;
    //
    MatrixXd D;
    Forward t_clusteredFwd = t_Fwd.cluster_forward_solution(t_annotationSet, 20, D, noise_cov, evoked.info);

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

#ifdef BENCHMARK
    //
    //   Set up the inverse according to the parameters
    //
    minimumNorm.doInverseSetup(vecSel.size(), false);

    SourceEstimate sourceEstimate;
    std::vector<std::int64_t> vecElapsedTime;
    for (int i = 0; i < 100; ++i) {
        //Benchmark time
        const auto timer = std::chrono::steady_clock::now();
        sourceEstimate = minimumNorm.calculateInverse(evoked.data, evoked.times(0), evoked.times(1) - evoked.times(0));
        vecElapsedTime.push_back(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - timer).count());
    }

    double meanTime = 0.0;
    int offset = 19;
    int c = 0;
    for (int i = offset; i < std::ssize(vecElapsedTime); ++i) {
        meanTime += vecElapsedTime[i];
        ++c;
    }

    meanTime /= (double)c;

    double varTime = 0;
    for (int i = offset; i < std::ssize(vecElapsedTime); ++i)
        varTime += pow(vecElapsedTime[i] - meanTime, 2);

    varTime /= (double)c - 1.0f;
    varTime = sqrt(varTime);

    Log::debug("MNE calculation took {} +- {} ms in average", meanTime, varTime);

#else
    SourceEstimate sourceEstimate = minimumNorm.calculateInverse(evoked);
#endif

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
                                                        std::format("estimate of the average of {} epochs of event {} on the clustered forward solution", vecSel.size(), event));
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

    for (auto it = t_surfSet.data().cbegin(); it != t_surfSet.data().cend(); ++it) {
        int hIdx = it->first;
        std::string hemi = (it->second.hemi() == 0) ? "lh" : "rh";
        std::string surfType = it->second.surf().empty() ? "inflated" : it->second.surf();
        pModel->addSurface(parser.value("subject"), hemi, surfType, it->second);
        if (t_annotationSet.size() > hIdx)
            pModel->addAnnotation(parser.value("subject"), hemi, t_annotationSet[hIdx]);
    }

    pBrainView->callbacks().source_estimate_loaded = [&](int /*nTimePoints*/) {
        pBrainView->setSourceColormap("hot");
        pBrainView->setSourceThresholds(0.0f, 0.5f, 20.0f);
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
