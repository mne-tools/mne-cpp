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
#include <mne/viz/backends/qt/viz_qt.h>
#include <mne/viz/viz.h>

#include <brain_scene_window.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>
#include <QCommandLineParser>
#include <QDir>
#include <QSet>
#include <QVector3D>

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
using namespace mne::viz::qt;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

//=============================================================================================================
/**
 * The vertices of each source of a hemisphere: those of its cluster for a clustered source space, else the
 * source's own vertex.
 *
 * @param[in] src    The source spaces of the forward solution.
 * @param[in] hemi   Hemisphere, 0 for left, 1 for right.
 *
 * @return One list of vertices per source of the hemisphere.
 */
std::vector<Eigen::VectorXi> sourceVertices(const SourceSpaces& src, int hemi)
{
    std::vector<Eigen::VectorXi> vertices;
    const SourceSpaceHemisphere* hemisphere = hemi < src.size() ? src.hemisphereAt(hemi) : nullptr;
    if (!hemisphere) {
        return vertices;
    }
    if (std::ssize(hemisphere->cluster_info.clusterVertnos) == hemisphere->vertno.size()) {
        return hemisphere->cluster_info.clusterVertnos;
    }
    vertices.reserve(static_cast<std::size_t>(hemisphere->vertno.size()));
    for (const int vertex : hemisphere->vertno) {
        vertices.push_back(Eigen::VectorXi::Constant(1, vertex));
    }
    return vertices;
}

//=============================================================================================================
/**
 * Spreads the values of sources over a surface: the vertices of each source take its value, then in each step
 * every vertex without a value takes the mean of its neighbours that have one, until all connected vertices have
 * a value, as the smoothing steps of mne_render do; then a few steps of averaging over the neighbours smooth the
 * result.
 *
 * @param[in] surface    The surface.
 * @param[in] vertices   The vertices of each source.
 * @param[in] values     The value of each source.
 *
 * @return One value per vertex of the surface.
 */
Eigen::VectorXf spreadOverSurface(const FreeSurferSurface& surface, const std::vector<Eigen::VectorXi>& vertices, const Eigen::VectorXd& values)
{
    const auto count = static_cast<std::size_t>(surface.rr().rows());
    std::vector<std::vector<int>> neighbours(count);
    for (Eigen::Index t = 0; t < surface.tris().rows(); ++t) {
        for (int k = 0; k < 3; ++k) {
            const int a = surface.tris()(t, k);
            const int b = surface.tris()(t, (k + 1) % 3);
            neighbours[static_cast<std::size_t>(a)].push_back(b);
            neighbours[static_cast<std::size_t>(b)].push_back(a);
        }
    }
    Eigen::VectorXf value = Eigen::VectorXf::Zero(static_cast<Eigen::Index>(count));
    std::vector<bool> known(count, false);
    for (std::size_t source = 0; source < vertices.size() && std::cmp_less(source, values.size()); ++source) {
        for (const int vertex : vertices[source]) {
            if (vertex >= 0 && std::cmp_less(vertex, count)) {
                value[vertex] = static_cast<float>(values[static_cast<Eigen::Index>(source)]);
                known[static_cast<std::size_t>(vertex)] = true;
            }
        }
    }
    for (bool grown = true; grown;) {
        grown = false;
        Eigen::VectorXf next = value;
        std::vector<bool> nextKnown = known;
        for (std::size_t v = 0; v < count; ++v) {
            if (known[v]) {
                continue;
            }
            float sum = 0.f;
            int n = 0;
            for (const int w : neighbours[v]) {
                if (known[static_cast<std::size_t>(w)]) {
                    sum += value[w];
                    ++n;
                }
            }
            if (n > 0) {
                next[static_cast<Eigen::Index>(v)] = sum / static_cast<float>(n);
                nextKnown[v] = true;
                grown = true;
            }
        }
        value = std::move(next);
        known = std::move(nextKnown);
    }
    // A few smoothing steps soften the borders between the patches of the sources
    for (int step = 0; step < 5; ++step) {
        Eigen::VectorXf next = value;
        for (std::size_t v = 0; v < count; ++v) {
            float sum = value[static_cast<Eigen::Index>(v)];
            for (const int w : neighbours[v]) {
                sum += value[w];
            }
            next[static_cast<Eigen::Index>(v)] = sum / static_cast<float>(neighbours[v].size() + 1);
        }
        value = std::move(next);
    }
    return value;
}

//=============================================================================================================
/**
 * The name of a source: the parcellation label of its cluster, or its vertex.
 *
 * @param[in] src      The source spaces of the forward solution.
 * @param[in] source   Index of the source, the sources of the left hemisphere first.
 *
 * @return The name, e.g. "lh G_temp_sup-Lateral" or "rh vertex 1234".
 */
std::string sourceName(const SourceSpaces& src, Eigen::Index source)
{
    const Eigen::Index nLh = src.size() > 0 ? src[0].vertno.size() : 0;
    const int hemi = source < nLh ? 0 : 1;
    const Eigen::Index k = source - (hemi == 0 ? 0 : nLh);
    const SourceSpaceHemisphere* hemisphere = hemi < src.size() ? src.hemisphereAt(hemi) : nullptr;
    if (!hemisphere || k >= hemisphere->vertno.size()) {
        return std::format("source {}", source);
    }
    const std::vector<std::string>& labels = hemisphere->cluster_info.clusterLabelNames;
    if (std::ssize(labels) == hemisphere->vertno.size()) {
        return std::format("{} {}", hemi == 0 ? "lh" : "rh", labels[static_cast<std::size_t>(k)]);
    }
    return std::format("{} vertex {}", hemi == 0 ? "lh" : "rh", hemisphere->vertno(k));
}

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
    const Eigen::Index nSourcesLh = src[0].vertno.size();

    // Both hemispheres, the values at the peak spread over the cortex and coloured above half the peak
    BrainSnapshot snapshot;
    std::string surfaceType;
    for (const auto& [hemi, surface] : surfaces.data()) {
        const bool left = surface.hemi() == 0;
        const Eigen::Index first = left ? 0 : nSourcesLh;
        const Eigen::Index count = left ? nSourcesLh : stc.data.rows() - nSourcesLh;
        if (count <= 0 || first + count > stc.data.rows()) {
            continue;
        }
        const Eigen::VectorXf activity = spreadOverSurface(surface, sourceVertices(src, surface.hemi()), stc.data.col(peakSample).segment(first, count).cwiseAbs());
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
    bool written = !FigureWriter::save(canvas.take(), "source_estimate",
                                       std::format("{} {} at its peak after the stimulus, t = {:.0f} ms, on the {} surfaces: the values of the {} sources spread over the "
                                                   "cortex and coloured from half the peak value {:.3g} upwards; the largest is at {}.",
                                                   method, what, 1000.0 * peakTime, surfaceType, stc.data.rows(), peak, sourceName(src, peakSource)))
                        .empty();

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
    chart.add_series(times, course, sourceName(src, peakSource), Color{200, 30, 30});
    chart.add_series(times, mean, "mean |value| over all sources", Color{90, 90, 90});
    chart.add_series({peakTime, peakTime}, {std::min(0.0, *std::ranges::min_element(course)), peak}, std::format("peak, {:.0f} ms", 1000.0 * peakTime), Color{40, 90, 200}, LineStyle::Dash);
    written &= !FigureWriter::save(chart.render(900, 460, metrics, font), "peak_time_course",
                                   std::format("{} time course of the source with the largest value ({}, red) and the mean magnitude over all {} "
                                               "sources (grey); the dashed line marks the peak shown on the cortex.",
                                               method, sourceName(src, peakSource), stc.data.rows()))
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
    QApplication app(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Clustered Inverse MNE Example");
    parser.addHelpOption();

    QCommandLineOption sampleFwdFileOption("fwd", "Path to the forward solution <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif");
    QCommandLineOption sampleCovFileOption("cov", "Path to the covariance <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif");
    QCommandLineOption sampleEvokedFileOption("ave", "Path to the evoked/average <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif");
    QCommandLineOption snrOption("snr", "The <snr> value used for computation.", "snr", "1.0");                                    //3.0;//0.1;//3.0;
    QCommandLineOption methodOption("method", "Inverse estimation <method>, i.e., 'MNE', 'dSPM' or 'sLORETA'.", "method", "dSPM"); //"MNE" | "dSPM" | "sLORETA"
    QCommandLineOption invFileOption("invOut", "Path to inverse <file>, which is to be written.", "file", "");
    QCommandLineOption stcFileOption("stcOut", "Path to stc <file>, which is to be written.", "file", "");
    QCommandLineOption surfOption("surfType", "Surface type <type>.", "type", "orig");
    QCommandLineOption annotOption("annotType", "Annotation type <type>.", "type", "aparc.a2009s");
    QCommandLineOption hemiOption("hemi", "Selected hemisphere <hemi>.", "hemi", "2");
    QCommandLineOption subjectOption("subject", "Selected subject <subject>.", "subject", "sample");
    QCommandLineOption subjectPathOption("subjectPath", "Selected subject path <subjectPath>.", "subjectPath", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects");

    parser.addOption(sampleFwdFileOption);
    parser.addOption(sampleCovFileOption);
    parser.addOption(sampleEvokedFileOption);
    parser.addOption(snrOption);
    parser.addOption(methodOption);
    parser.addOption(invFileOption);
    parser.addOption(stcFileOption);
    parser.addOption(surfOption);
    parser.addOption(annotOption);
    parser.addOption(hemiOption);
    parser.addOption(subjectOption);
    parser.addOption(subjectPathOption);

    QCommandLineOption backendOption("backend", "Window of the brain scene: qt or sdl.", "name", "qt");
    parser.addOption(backendOption);

    parser.process(app);

    //Parse inputs

    double snr = parser.value(snrOption).toDouble();
    QString method = parser.value(methodOption);

    QString t_sFileNameClusteredInv = parser.value(invFileOption);
    QString t_sFileNameStc = parser.value(stcFileOption);

    double lambda2 = 1.0 / pow(snr, 2);

    FreeSurferSurfaceSet t_surfSet(parser.value(subjectOption).toStdString(), parser.value(hemiOption).toInt(), parser.value(surfOption).toStdString(), parser.value(subjectPathOption).toStdU16String());
    FreeSurferAnnotationSet t_annotationSet(parser.value(subjectOption).toStdString(), parser.value(hemiOption).toInt(), parser.value(annotOption).toStdString(), parser.value(subjectPathOption).toStdU16String());

    Log::debug("Start calculation with: SNR {} ; Lambda {} ; Method {} ; stc: {}", snr, lambda2, method.toStdString(), t_sFileNameStc.toStdString());

    // Load data
    // The mean before the stimulus is subtracted, as mne.read_evokeds(baseline=(None, 0)): without it the DC offsets of the
    // average dominate the estimate and put its peak far from the auditory cortex
    Evoked evoked = read_evoked(parser.value(sampleEvokedFileOption).toStdU16String(), 0, {{-0.2f, 0.0f}}).value();

    std::cout << "evoked first " << evoked.first << "; last " << evoked.last << std::endl;

    Forward t_Fwd(parser.value(sampleFwdFileOption).toStdU16String());
    if (t_Fwd.empty())
        return 1;

    Covariance noise_cov = read_cov(parser.value(sampleCovFileOption).toStdString()).value();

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
    if (!t_sFileNameClusteredInv.isEmpty()) {
        if (auto written = inverse_operator.write(t_sFileNameClusteredInv.toStdU16String()); !written) {
            Log::warning("{}", written.error().what());
        }
    }

    //
    // Compute inverse solution
    //
    MinimumNorm minimumNorm(inverse_operator, lambda2, method.toStdString());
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
    //    qint32 count = 0;
    //    for(qint32 i = 2; i < 306; i += 3)
    //    {
    //        mags.row(count) = t_Fwd.sol->data.row(i);
    //        ++count;
    //    }
    //    MatrixXd magsClustered(102, t_clusteredFwd.sol->data.cols());
    //    count = 0;
    //    for(qint32 i = 2; i < 306; i += 3)
    //    {
    //        magsClustered.row(count) = t_clusteredFwd.sol->data.row(i);
    //        ++count;
    //    }

    //    MatrixXd grads(204, t_Fwd.sol->data.cols());
    //    count = 0;
    //    for(qint32 i = 0; i < 306; i += 3)
    //    {
    //        grads.row(count) = t_Fwd.sol->data.row(i);
    //        ++count;
    //        grads.row(count) = t_Fwd.sol->data.row(i+1);
    //        ++count;
    //    }
    //    MatrixXd gradsClustered(204, t_clusteredFwd.sol->data.cols());
    //    count = 0;
    //    for(qint32 i = 0; i < 306; i += 3)
    //    {
    //        gradsClustered.row(count) = t_clusteredFwd.sol->data.row(i);
    //        ++count;
    //        gradsClustered.row(count) = t_clusteredFwd.sol->data.row(i+1);
    //        ++count;
    //    }

    VectorXd s;

    double t_dConditionNumber = Linalg::getConditionNumber(t_Fwd.sol.data, s);
    double t_dConditionNumberClustered = Linalg::getConditionNumber(t_clusteredFwd.sol.data, s);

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
    //    qint32 sample = 0;
    //    for(qint32 i = 0; i < sourceEstimate.times.size(); ++i)
    //    {
    //        if(sourceEstimate.times(i) >= 0)
    //        {
    //            sample = i;
    //            break;
    //        }
    //    }
    //    sample += (qint32)ceil(0.106/sourceEstimate.tstep); //100ms
    //    sourceEstimate = sourceEstimate.reduce(sample, 1);

    if (!t_sFileNameStc.isEmpty()) {
        if (auto written = sourceEstimate.write(t_sFileNameStc.toStdU16String()); !written) {
            Log::warning("{}", written.error().what());
        }
    }

    // Figures for the documentation: rendered without a window, then the example ends
    if (FigureWriter::enabled()) {
        const bool written = writeSourceEstimateFigures(sourceEstimate, t_clusteredFwd.src, t_surfSet, method.toStdString(),
                                                        std::format("estimate of '{}' on the clustered forward solution", evoked.comment));
        return written ? 0 : 1;
    }

    // Write source estimate to temp files for visualization
    int nVertLh = t_clusteredFwd.src[0].nuse;
    SourceEstimate stcLh, stcRh;
    stcLh.data = sourceEstimate.data.topRows(nVertLh);
    stcLh.vertices = sourceEstimate.vertices.head(nVertLh);
    stcLh.tmin = sourceEstimate.tmin;
    stcLh.tstep = sourceEstimate.tstep;
    stcLh.times = sourceEstimate.times;
    stcRh.data = sourceEstimate.data.bottomRows(sourceEstimate.data.rows() - nVertLh);
    stcRh.vertices = sourceEstimate.vertices.tail(sourceEstimate.vertices.size() - nVertLh);
    stcRh.tmin = sourceEstimate.tmin;
    stcRh.tstep = sourceEstimate.tstep;
    stcRh.times = sourceEstimate.times;
    // The vertno of a clustered source space holds label ids; the brain scene needs the centroid vertices
    if (t_clusteredFwd.isClustered()) {
        const std::vector<std::int32_t>& centroidsLh = t_clusteredFwd.src.hemisphereAt(0)->cluster_info.centroidVertno;
        const std::vector<std::int32_t>& centroidsRh = t_clusteredFwd.src.hemisphereAt(1)->cluster_info.centroidVertno;
        if (std::ssize(centroidsLh) == stcLh.data.rows() && std::ssize(centroidsRh) == stcRh.data.rows()) {
            stcLh.vertices = Map<const VectorXi>(centroidsLh.data(), std::ssize(centroidsLh));
            stcRh.vertices = Map<const VectorXi>(centroidsRh.data(), std::ssize(centroidsRh));
        }
    }

    QString tmpDir = QDir::tempPath();
    QString lhStcPath = tmpDir + "/mnecpp_clustered_inv_mne-lh.stc";
    QString rhStcPath = tmpDir + "/mnecpp_clustered_inv_mne-rh.stc";
    if (auto written = stcLh.write(lhStcPath.toStdU16String()); !written) {
        Log::warning("{}", written.error().what());
    }
    if (auto written = stcRh.write(rhStcPath.toStdU16String()); !written) {
        Log::warning("{}", written.error().what());
    }

    // The toolkit-free brain scene; --backend qt (default) or sdl chooses its window
    BrainSceneTree sceneTree;
    BrainSceneView brainView(queued_dispatcher(&app));
    BrainSceneTree* pModel = &sceneTree;
    BrainSceneView* pBrainView = &brainView;
    pBrainView->setTree(pModel);

    // Add hemisphere surfaces
    for (auto it = t_surfSet.data().cbegin(); it != t_surfSet.data().cend(); ++it) {
        int hIdx = it->first;
        QString hemi = (it->second.hemi() == 0) ? "lh" : "rh";
        QString surfType = QString::fromStdString(it->second.surf().empty() ? "inflated" : it->second.surf());
        pModel->addSurface(parser.value(subjectOption).toStdString(), hemi.toStdString(), surfType.toStdString(), it->second);
        if (t_annotationSet.size() > hIdx)
            pModel->addAnnotation(parser.value(subjectOption).toStdString(), hemi.toStdString(), t_annotationSet[hIdx]);
    }

    // Load source estimate and start streaming when loaded
    pBrainView->callbacks().source_estimate_loaded = [&](int /*nTimePoints*/) {
        pBrainView->setSourceColormap("Hot");
        pBrainView->setSourceThresholds(0.0f, 0.5f, 10.0f);
        pBrainView->setRealtimeLooping(true);
        pBrainView->setRealtimeInterval(17);
        pBrainView->startRealtimeStreaming();
    };
    pBrainView->loadSourceEstimate(lhStcPath.toStdU16String(), rhStcPath.toStdU16String());

    return show_brain_scene(parser.value(backendOption).toStdString().c_str(), *pBrainView); //1;
}
