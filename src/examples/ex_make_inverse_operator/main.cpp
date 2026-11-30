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
 * @brief    Assemble MEG+EEG, MEG-only and EEG-only inverse operators from a forward solution and a regularized noise covariance, then apply them.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/evoked.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/inv/minimum_norm/inv_minimum_norm.h>
#include <mne/base/log.h>
#include <mne/fs/fs_surface.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/colormap.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCommandLineParser>
#include <QFile>
#include <QtCore/QCoreApplication>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <queue>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

/** The vertices of a surface and their neighbours along the edges of the mesh. */
struct SurfaceGraph
{
    MatrixX3f rr;                    /**< Vertex positions. */
    std::vector<VectorXi> neighbors; /**< Neighbours of each vertex. */
};

//=============================================================================================================
/**
 * @param[in] surface   A surface.
 *
 * @return The vertices of @p surface and their neighbours.
 */
SurfaceGraph graph_of(const viz::BrainSurface& surface)
{
    return {surface.vertexPositions(), surface.computeNeighbors()};
}

//=============================================================================================================
/**
 * Spreads values given at some vertices over the surface: every vertex within @p reach of a source, measured along
 * the edges of the mesh, takes the value of the nearest source; @p smoothing rounds of averaging over the
 * neighbours then soften the borders between sources.
 *
 * @param[in] graph       The surface.
 * @param[in] vertices    Vertex numbers of the sources.
 * @param[in] values      One value per source.
 * @param[in] reach       Largest distance from a source in metres.
 * @param[in] smoothing   Rounds of neighbour averaging.
 *
 * @return One value per vertex of the surface, 0 out of reach.
 */
VectorXf spread_over_surface(const SurfaceGraph& graph, const VectorXi& vertices, const VectorXd& values, float reach, int smoothing)
{
    const MatrixX3f& rr = graph.rr;
    VectorXf distance = VectorXf::Constant(rr.rows(), std::numeric_limits<float>::max());
    VectorXf spread = VectorXf::Zero(rr.rows());
    using Item = std::pair<float, Index>;
    std::priority_queue<Item, std::vector<Item>, std::greater<>> queue;
    for (Index s = 0; s < std::min(vertices.size(), values.size()); ++s) {
        const Index v = vertices(s);
        if (v >= 0 && v < rr.rows()) {
            distance(v) = 0.0f;
            spread(v) = static_cast<float>(values(s));
            queue.emplace(0.0f, v);
        }
    }
    while (!queue.empty()) {
        const auto [d, v] = queue.top();
        queue.pop();
        if (d > distance(v)) {
            continue;
        }
        for (const int n : graph.neighbors[static_cast<std::size_t>(v)]) {
            const float next = d + (rr.row(v) - rr.row(n)).norm();
            if (next < distance(n) && next <= reach) {
                distance(n) = next;
                spread(n) = spread(v);
                queue.emplace(next, n);
            }
        }
    }
    for (int step = 0; step < smoothing; ++step) {
        VectorXf smoothed = spread;
        for (Index v = 0; v < rr.rows(); ++v) {
            if (distance(v) <= reach) {
                const VectorXi& around = graph.neighbors[static_cast<std::size_t>(v)];
                float sum = spread(v);
                for (const int n : around) {
                    sum += spread(n);
                }
                smoothed(v) = sum / static_cast<float>(around.size() + 1);
            }
        }
        spread = smoothed;
    }
    return spread;
}

//=============================================================================================================
/**
 * @param[in] t   Position on the colour scale, 0 to 1.
 *
 * @return The colour of @p t: the upper part of the hot colour map, dark red to white.
 */
viz::Color hot_color(double t)
{
    return viz::map_color(viz::Colormap::Hot, 0.3 + 0.7 * std::clamp(t, 0.0, 1.0));
}

//=============================================================================================================
/**
 * @param[in] values   One value per vertex.
 * @param[in] low      Value at the bottom of the colour scale; lower values leave the cortex uncovered.
 * @param[in] high     Value at the top of the colour scale.
 *
 * @return Packed colours (red in the low byte) for BrainSurface::applySourceEstimateColors(): hot colours that
 *         fade in above @p low.
 */
std::vector<std::uint32_t> hot_colors(const VectorXf& values, float low, float high)
{
    std::vector<std::uint32_t> colors(static_cast<std::size_t>(values.size()), 0u);
    for (Index v = 0; v < values.size(); ++v) {
        const float t = std::clamp((values(v) - low) / (high - low), 0.0f, 1.0f);
        if (t > 0.0f) {
            const viz::Color c = hot_color(t);
            const auto alpha = static_cast<std::uint32_t>(std::lround(255.0f * std::min(1.0f, 4.0f * t)));
            colors[static_cast<std::size_t>(v)] = std::uint32_t{c.r} | (std::uint32_t{c.g} << 8) | (std::uint32_t{c.b} << 16) | (alpha << 24);
        }
    }
    return colors;
}

//=============================================================================================================
/**
 * Draws a vertical colour bar of hot_color() with its range.
 *
 * @param[in, out] canvas    Canvas.
 * @param[in]      bar       Rectangle of the bar.
 * @param[in]      low       Value at the bottom.
 * @param[in]      high      Value at the top.
 * @param[in]      label     Unit or name, above the bar.
 * @param[in]      font      Font of the text.
 */
void draw_colorbar(viz::Canvas& canvas, const viz::Rect& bar, double low, double high, const std::string& label, const viz::Font& font)
{
    constexpr int kSteps = 64;
    const double step = bar.height / kSteps;
    for (int k = 0; k < kSteps; ++k) {
        canvas.fill_rect(viz::Rect{bar.x, bar.bottom() - (k + 1) * step, bar.width, step + 0.5}, viz::Brush::solid(hot_color((k + 0.5) / kSteps)));
    }
    canvas.set_font(font);
    canvas.set_pen(viz::Color{51, 51, 51});
    canvas.draw_text(viz::Rect{bar.x - 40.0, bar.top() - 24.0, bar.width + 80.0, 20.0}, viz::Align::HCenter | viz::Align::Bottom, label);
    canvas.draw_text(viz::Rect{bar.right() + 6.0, bar.top() - 10.0, 80.0, 20.0}, viz::Align::Left | viz::Align::VCenter, std::format("{:.3g}", high));
    canvas.draw_text(viz::Rect{bar.right() + 6.0, bar.bottom() - 10.0, 80.0, 20.0}, viz::Align::Left | viz::Align::VCenter, std::format("{:.3g}", low));
}

/** One inverse operator and its estimate. */
struct OperatorEstimate
{
    const MNEInverseOperator* inverse = nullptr; /**< The operator, for its source space. */
    const InvSourceEstimate* stc = nullptr;      /**< Its estimate. */
    std::string name;                            /**< Name in the figure. */
};

//=============================================================================================================
/**
 * Writes the estimates of the operators at the peak of the first one on the inflated hemispheres, seen from the
 * side, one row per operator with its own colour scale.
 *
 * @param[in] estimates     The operators and their estimates.
 * @param[in] method        Name of the inverse method.
 * @param[in] condition     Name of the evoked response.
 * @param[in] subjectsDir   FreeSurfer subjects directory of the subject "sample".
 */
void write_operator_figure(const std::vector<OperatorEstimate>& estimates, const std::string& method, const std::string& condition, const std::filesystem::path& subjectsDir)
{
    if (estimates.empty()) {
        return;
    }
    // The peak of the first estimate between 50 and 200 ms
    const InvSourceEstimate& first = *estimates.front().stc;
    Index peak = 0;
    double largest = -1.0;
    for (Index t = 0; t < first.times.size(); ++t) {
        const double value = first.data.col(t).cwiseAbs().maxCoeff();
        if (first.times(t) >= 0.05f && first.times(t) <= 0.2f && value > largest) {
            largest = value;
            peak = t;
        }
    }

    viz::BrainSnapshot snapshot;
    std::array<std::shared_ptr<viz::BrainSurface>, 2> hemispheres;
    std::array<SurfaceGraph, 2> graphs;
    for (int h = 0; h < 2; ++h) {
        const FsSurface surface("sample", h, "inflated", subjectsDir);
        if (surface.rr().rows() == 0) {
            Log::warning("Cannot show the estimates: no inflated surface of 'sample' in {}", subjectsDir.string());
            return;
        }
        auto brain = std::make_shared<viz::BrainSurface>();
        brain->fromSurface(surface);
        brain->setHemi(h);
        graphs[static_cast<std::size_t>(h)] = graph_of(*brain);
        snapshot.set_surface(h == 0 ? "lh_inflated" : "rh_inflated", brain);
        hemispheres[static_cast<std::size_t>(h)] = std::move(brain);
    }
    snapshot.view().surfaceType = "inflated";
    snapshot.view().overlayMode = viz::ModeSourceEstimate;
    snapshot.view().zoom = 3.0f;
    snapshot.set_background(viz::Color::white());

    const viz::Font font{"", 0.0, 13.0};
    viz::Font bold = font;
    bold.bold = true;
    constexpr double kView = 380.0;
    constexpr double kViewHeight = 260.0;
    constexpr double kRowTitle = 28.0;
    constexpr double kBar = 110.0;
    viz::Canvas canvas(2.0 * kView + kBar, static_cast<double>(estimates.size()) * (kRowTitle + kViewHeight), viz::Color::white());
    canvas.set_antialiasing(true);
    for (std::size_t e = 0; e < estimates.size(); ++e) {
        const InvSourceEstimate& stc = *estimates[e].stc;
        const VectorXd values = stc.data.col(std::min<Index>(peak, stc.data.cols() - 1)).cwiseAbs();
        const double high = values.maxCoeff();
        const double low = 0.4 * high;
        Index offset = 0;
        for (int h = 0; h < 2; ++h) {
            const auto hemi = static_cast<std::size_t>(h);
            const MNEHemisphere* space = estimates[e].inverse->src.hemisphereAt(h);
            if (!space || offset + space->nuse > values.size() || space->vertno.size() != space->nuse) {
                hemispheres[hemi]->clearSourceEstimateColors();
                continue;
            }
            const VectorXf spread = spread_over_surface(graphs[hemi], space->vertno, values.segment(offset, space->nuse), 0.012f, 4);
            hemispheres[hemi]->applySourceEstimateColors(hot_colors(spread, static_cast<float>(low), static_cast<float>(high)));
            offset += space->nuse;
        }
        const double top = static_cast<double>(e) * (kRowTitle + kViewHeight);
        canvas.set_font(bold);
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{0.0, top, 2.0 * kView, kRowTitle}, viz::Align::Center, estimates[e].name);
        for (int h = 0; h < 2; ++h) {
            snapshot.view().visibility.lh = h == 0;
            snapshot.view().visibility.rh = h == 1;
            snapshot.view().preset = static_cast<int>(h == 0 ? viz::ViewPreset::Left : viz::ViewPreset::Right);
            const auto image = std::make_shared<const viz::Image>(snapshot.render(static_cast<int>(kView), static_cast<int>(kViewHeight), 2.0));
            canvas.draw_image(viz::Rect{h * kView, top + kRowTitle, kView, kViewHeight}, image, true);
        }
        draw_colorbar(canvas, viz::Rect{2.0 * kView + 20.0, top + kRowTitle + 40.0, 18.0, kViewHeight - 70.0}, low, high, method, font);
    }
    viz::FigureWriter::save(canvas.take(), "operators",
                            std::format("{} estimate of the '{}' response {:.0f} ms after the stimulus with the MEG+EEG, the MEG and the EEG "
                                        "inverse operator on the inflated hemispheres seen from the side, each coloured from 40 % of its largest "
                                        "value: the EEG estimate spreads widest, the MEG estimate is the most focal.",
                                        method, condition, 1000.0f * first.times(peak)));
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
    QCoreApplication a(argc, argv);

    // Command Line Parser
    QCommandLineParser parser;
    parser.setApplicationDescription("Make Inverse Operator Example");
    parser.addHelpOption();
    QCommandLineOption fwdMEGOption("fwdMEG", "Path to forwad solution <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-meg-eeg-oct-6-fwd.fif");
    QCommandLineOption fwdEEGOption("fwdEEG", "Path to forwad solution <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-eeg-oct-6-fwd.fif");
    QCommandLineOption covFileOption("cov", "Path to the covariance <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-cov.fif");
    QCommandLineOption evokedFileOption("ave", "Path to the evoked/average <file>.", "file", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/MEG/sample/sample_audvis-ave.fif");
    QCommandLineOption methodOption("method", "Inverse estimation <method>, i.e., 'MNE', 'dSPM' or 'sLORETA'.", "method", "dSPM");
    QCommandLineOption snrOption("snr", "The SNR value used for computation <snr>.", "snr", "3.0"); //3.0;//0.1;//3.0;
    QCommandLineOption subjectsOption("subjects", "FreeSurfer subjects <dir> with the inflated surfaces of 'sample', for the figure.", "dir", QCoreApplication::applicationDirPath() + "/../resources/data/MNE-sample-data/subjects");

    parser.addOption(fwdMEGOption);
    parser.addOption(fwdEEGOption);
    parser.addOption(covFileOption);
    parser.addOption(evokedFileOption);
    parser.addOption(methodOption);
    parser.addOption(snrOption);
    parser.addOption(subjectsOption);

    parser.process(a);


    double snr = parser.value(snrOption).toDouble();
    double lambda2 = 1.0 / pow(snr, 2);
    QString method(parser.value(methodOption));

    // Load data
    Evoked evoked = read_evoked(parser.value(evokedFileOption).toStdU16String(), 0).value();

    MNEForwardSolution t_forwardMeeg(parser.value(fwdMEGOption).toStdU16String(), {.surf_ori = true});

    Covariance noise_cov = read_cov(parser.value(covFileOption).toStdString()).value();

    // regularize noise covariance
    noise_cov = noise_cov.regularize(evoked.info, 0.05, 0.05, 0.1, true);

    // Restrict forward solution as necessary for MEG
    MNEForwardSolution t_forwardMeg = t_forwardMeeg.pick_types(true, false);
    // Alternatively, you can just load a forward solution that is restricted
    MNEForwardSolution t_forwardEeg(parser.value(fwdEEGOption).toStdU16String(), {.surf_ori = true});

    // make an M/EEG, MEG-only, and EEG-only inverse operators
    Info info = evoked.info;

    MNEInverseOperator inverse_operator_meeg(info, t_forwardMeeg, noise_cov, 0.2f, 0.8f);
    MNEInverseOperator inverse_operator_meg(info, t_forwardMeg, noise_cov, 0.2f, 0.8f);
    MNEInverseOperator inverse_operator_eeg(info, t_forwardEeg, noise_cov, 0.2f, 0.8f);

    // Compute inverse solution
    InvMinimumNorm minimumNorm_meeg(inverse_operator_meeg, lambda2, method.toStdString());
    InvSourceEstimate sourceEstimate_meeg = minimumNorm_meeg.calculateInverse(evoked);

    InvMinimumNorm minimumNorm_meg(inverse_operator_meg, lambda2, method.toStdString());
    InvSourceEstimate sourceEstimate_meg = minimumNorm_meg.calculateInverse(evoked);

    InvMinimumNorm minimumNorm_eeg(inverse_operator_eeg, lambda2, method.toStdString());
    InvSourceEstimate sourceEstimate_eeg = minimumNorm_eeg.calculateInverse(evoked);

    if (sourceEstimate_meeg.empty() || sourceEstimate_meg.empty() || sourceEstimate_eeg.empty())
        return 1;

    // View activation time-series
    std::cout << "\nsourceEstimate_meeg:\n"
              << sourceEstimate_meeg.data.block(0, 0, 10, 10) << std::endl;
    std::cout << "time\n"
              << sourceEstimate_meeg.times.block(0, 0, 1, 10) << std::endl;

    std::cout << "\nsourceEstimate_meg:\n"
              << sourceEstimate_meg.data.block(0, 0, 10, 10) << std::endl;
    std::cout << "time\n"
              << sourceEstimate_meg.times.block(0, 0, 1, 10) << std::endl;

    std::cout << "\nsourceEstimate_eeg:\n"
              << sourceEstimate_eeg.data.block(0, 0, 10, 10) << std::endl;
    std::cout << "time\n"
              << sourceEstimate_eeg.times.block(0, 0, 1, 10) << std::endl;

    if (viz::FigureWriter::enabled()) {
        write_operator_figure({{&inverse_operator_meeg, &sourceEstimate_meeg, "MEG+EEG"}, {&inverse_operator_meg, &sourceEstimate_meg, "MEG"}, {&inverse_operator_eeg, &sourceEstimate_eeg, "EEG"}},
                              method.toStdString(), evoked.comment, parser.value(subjectsOption).toStdU16String());
    }

    return 0;
}
