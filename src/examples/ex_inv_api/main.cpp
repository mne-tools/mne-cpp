//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Inverse library: minimum-norm estimates, resolution matrices, label time courses, sparse solvers
 *           and source-estimate I/O.
 *
 * Builds a loose-orientation inverse operator for the 70 lh.V1 sources of the
 * sample forward solution and compares every result with MNE-Python 1.11
 * (make_inverse_operator, apply_inverse, estimate_snr, make_inverse_resolution_matrix,
 * extract_label_time_course, mixed_norm_solver). Exits non-zero on
 * any mismatch.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/inv/inv_convenience.h>
#include <mne/inv/label_time_course.h>
#include <mne/inv/resolution_matrix.h>
#include <mne/inv/source_estimate.h>
#include <mne/inv/source_token.h>
#include <mne/inv/vector_source_estimate.h>
#include <mne/inv/vol_source_estimate.h>
#include <mne/inv/minimum_norm/minimum_norm.h>
#include <mne/inv/morph/source_morph.h>
#include <mne/inv/sparse/gamma_map.h>
#include <mne/inv/sparse/mxne.h>
#include <mne/inv/sparse/tf_mxne.h>
#include <mne/fwd/forward_cluster_info.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/fwd/forward.h>
#include <mne/inv/inverse_operator.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/evoked.h>
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/fs/label.h>
#include <mne/fs/freesurfer_surface.h>
#include <mne/viz/brain/brain_snapshot.h>
#include <mne/viz/brain/brainsurface.h>
#include <mne/viz/figures/canvas.h>
#include <mne/viz/figures/colormap.h>
#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/io/fiff/fiff_evoked_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QFile>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <print>
#include <queue>
#include <string>
#include <string_view>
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

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

bool near(double value, double expected, double relTol)
{
    return std::fabs(value - expected) <= relTol * std::fabs(expected);
}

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

//=============================================================================================================
/**
 * Writes the dSPM estimate of the V1 sources at the peak of their largest value after the stimulus on the white
 * matter surface of the left hemisphere, seen from the medial side, whole and enlarged around the sources.
 *
 * @param[in] stc           The dSPM estimate of the V1 sources.
 * @param[in] peakMax       Largest |value| of the V1 sources per sample.
 * @param[in] subjectsDir   FreeSurfer subjects directory of the subject "sample".
 */
void write_dspm_figure(const SourceEstimate& stc, const MatrixXd& peakMax, const std::filesystem::path& subjectsDir)
{
    const FreeSurferSurface white("sample", 0, "white", subjectsDir);
    if (white.rr().rows() == 0 || stc.vertices.size() == 0 || stc.vertices.maxCoeff() >= white.rr().rows() || peakMax.cols() != stc.data.cols()) {
        Log::warning("Cannot show the dSPM estimate: no white surface of 'sample' in {}", subjectsDir.string());
        return;
    }
    Index peak = 0;
    double largest = -1.0;
    for (Index t = 0; t < stc.times.size(); ++t) {
        if (stc.times(t) > 0.0f && std::abs(peakMax(0, t)) > largest) {
            largest = std::abs(peakMax(0, t));
            peak = t;
        }
    }
    const VectorXd values = stc.data.col(peak).cwiseAbs();
    const double high = values.maxCoeff();

    auto lh = std::make_shared<viz::BrainSurface>();
    lh->fromSurface(white);
    lh->setHemi(0);
    lh->applySourceEstimateColors(hot_colors(spread_over_surface(graph_of(*lh), stc.vertices, values, 0.005f, 3), static_cast<float>(0.2 * high), static_cast<float>(high)));
    viz::BrainSnapshot snapshot;
    snapshot.set_surface("lh_white", lh);
    snapshot.view().surfaceType = "white";
    snapshot.view().overlayMode = viz::ModeSourceEstimate;
    snapshot.set_background(viz::Color::white());

    const viz::Font font{"", 0.0, 13.0};
    viz::Font bold = font;
    bold.bold = true;
    constexpr double kView = 420.0;
    constexpr double kHeight = 340.0;
    constexpr double kTitle = 28.0;
    constexpr double kBar = 110.0;
    viz::Canvas canvas(2.0 * kView + kBar, kTitle + kHeight, viz::Color::white());
    canvas.set_antialiasing(true);
    // The medial side, whole and around the sources
    Vector3f center = Vector3f::Zero();
    for (const int vertex : stc.vertices) {
        center += white.rr().row(vertex).transpose();
    }
    center /= static_cast<float>(stc.vertices.size());
    snapshot.view().preset = static_cast<int>(viz::ViewPreset::Right);
    for (std::size_t i = 0; i < 2; ++i) {
        if (i == 1) {
            // A little in front of and above the sources, where the hemisphere continues
            snapshot.set_camera(center + Vector3f(0.0f, 0.014f, 0.012f), 0.06f);
        }
        const auto image = std::make_shared<const viz::Image>(snapshot.render(static_cast<int>(kView), static_cast<int>(kHeight), 2.0));
        canvas.draw_image(viz::Rect{static_cast<double>(i) * kView, kTitle, kView, kHeight}, image, true);
        canvas.set_font(bold);
        canvas.set_pen(viz::Color{51, 51, 51});
        canvas.draw_text(viz::Rect{static_cast<double>(i) * kView, 0.0, kView, kTitle}, viz::Align::Center, i == 0 ? "left hemisphere, medial" : "around V1");
    }
    draw_colorbar(canvas, viz::Rect{2.0 * kView + 20.0, kTitle + 50.0, 18.0, kHeight - 100.0}, 0.2 * high, high, "dSPM", font);
    viz::FigureWriter::save(canvas.take(), "dspm_v1",
                            std::format("dSPM estimate of the 'Left Auditory' response on the {} sources of the left V1 label {:.0f} ms after the "
                                        "stimulus, when it peaks, spread over the white matter surface around each source.",
                                        stc.vertices.size(), 1000.0f * stc.times(peak)));
}

//=============================================================================================================
/**
 * Writes the time courses of the V1 label extracted in three modes.
 *
 * @param[in] stc       The dSPM estimate, for the times.
 * @param[in] courses   The time courses and their mode names.
 */
void write_label_figure(const SourceEstimate& stc, const std::vector<std::pair<const MatrixXd*, std::string>>& courses)
{
    const std::vector<double> times = [&] {
        std::vector<double> ms(static_cast<std::size_t>(stc.times.size()));
        for (std::size_t i = 0; i < ms.size(); ++i) {
            ms[i] = 1000.0 * stc.times(static_cast<Index>(i));
        }
        return ms;
    }();
    viz::LineChart chart;
    for (const auto& [course, mode] : courses) {
        if (course->rows() > 0 && course->cols() == static_cast<Index>(times.size())) {
            chart.add_series(times, std::vector<double>(course->row(0).data(), course->row(0).data() + course->cols()), mode);
        }
    }
    chart.set_title("time course of the V1 label");
    chart.set_x_label("time (ms)");
    chart.set_y_label("dSPM");
    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    viz::FigureWriter::save(chart.render(900, 460, metrics, viz::Font{"", 0.0, 13.0}), "label_time_courses",
                            "Time course of the left V1 label from the dSPM estimate with LabelTimeCourse: the mean over its sources, the "
                            "largest value per sample and the mean with signs flipped to align the source orientations.");
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QCoreApplication app(argc, argv);
    QCommandLineParser parser;
    QCommandLineOption dataOption("data", "MNE-CPP test data <dir>.", "dir",
                                  QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data");
    parser.addOption(dataOption);
    parser.process(app);
    const QString data = parser.value(dataOption);
    QTemporaryDir tmp;
    bool ok = tmp.isValid();

    //! [inv_minimum_norm_usage]
    Label v1;
    Label::read((data + "/subjects/sample/label/lh.V1.label").toStdU16String(), v1);
    const std::filesystem::path fwdPath = (data + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif").toStdU16String();
    const Forward fwd = Forward(fwdPath).pick_regions({v1}); // 70 sources x 3 orientations
    const Covariance noiseCov = read_cov((data + "/MEG/sample/sample_audvis-cov.fif").toStdString()).value();
    const Evoked evoked = read_evoked((data + "/MEG/sample/sample_audvis-ave.fif").toStdU16String(), 0).value(); // "Left Auditory"

    const InverseOperator inverse = InverseOperator::make_inverse_operator(evoked.info, fwd, noiseCov, 0.2f, 0.8f);
    const float lambda2 = 1.0f / 9.0f; // SNR 3
    MinimumNorm dspm(inverse, lambda2, "dSPM");
    const SourceEstimate stc = dspm.calculateInverse(evoked); // one row per source, combined over orientations
    //! [inv_minimum_norm_usage]
    // mne.minimum_norm.apply_inverse(evoked, inv, 1/9, "dSPM"): 70 x 421, sum |stc| = 372483.6, stc[0, 0] = 5.00927
    ok &= expect(stc.data.rows() == 70 && stc.data.cols() == 421 && near(stc.data.cwiseAbs().sum(), 372483.6177246599, 1e-4) && near(stc.data(0, 0), 5.0092691144321755, 1e-4) && near(stc.tmin, -0.19979521, 1e-6),
                 "MinimumNorm/SourceEstimate: dSPM on 70 V1 sources matches mne.minimum_norm.apply_inverse");

    //! [snr_estimate_usage]
    const SNREstimate perTime = dspm.estimateSNR(evoked);     // lambda2 estimated per time point (MNE-C mne_analyze)
    const SNREstimate atSnr3 = dspm.estimateSNR(evoked, 9.0); // power SNR 9: lambda2 = mean(sing^2) / 9
    const VectorXd amplitudeSnr = perTime.SNR.cwiseSqrt();    // == mne.minimum_norm.estimate_snr's snr
    const MatrixXd residual = evoked.pick_channels(inverse.noise_cov.names).data - atSnr3.predicted;
    //! [snr_estimate_usage]
    // SNR = sum(whitened^2) / rank, the lambda2 search = MNE-C noise_regularization (both in numpy);
    // predicted = data - apply_inverse(evoked, inv, mean(sing**2) / 9, "MNE", return_residual=True)[1]
    ok &= expect(near(perTime.SNR.sum(), 146652.3428555677, 1e-6) && near(amplitudeSnr(100), std::sqrt(354.67510619465145), 1e-6) && near(perTime.lambda2.sum(), 3.26430206181887e-11, 1e-6) && near(atSnr3.lambda2(0), 0.19047619047619055, 1e-9) && near(atSnr3.predicted.cwiseAbs().sum(), 0.047335931752795365, 1e-6) && residual.rows() == 364,
                 "SNREstimate: SNR, lambda2 and predicted data match mne.minimum_norm.estimate_snr / apply_inverse");

    //! [inv_resolution_matrix_usage]
    MinimumNorm mne(inverse, lambda2, "MNE");
    mne.doInverseSetup(evoked.nave);
    const MatrixXd& kernel = mne.getKernel(); // 210 source components x 364 good channels
    const Forward goodFwd = fwd.pick_channels(inverse.noise_cov.names);
    const MatrixXd resolution = ResolutionMatrix::compute(kernel, goodFwd.sol.data);
    //! [inv_resolution_matrix_usage]
    // mne.minimum_norm.make_inverse_resolution_matrix(fwd, inv, "MNE", 1/9): 210 x 210, Frobenius norm 6.13353
    ok &= expect(resolution.rows() == 210 && resolution.cols() == 210 && near(resolution.norm(), 6.13352636100184, 1e-4),
                 "ResolutionMatrix: MNE resolution matrix matches mne.minimum_norm.make_inverse_resolution_matrix");

    //! [mne_cortical_map_usage]
    // The same resolution matrix from a prepared inverse; the forward is rotated to the inverse's surface basis
    InverseOperator prepared = inverse.prepare_inverse_operator(evoked.nave, lambda2, false, false);
    MatrixXd surfaceKernel;
    SparseMatrix<double> noNormals;
    std::vector<VectorXi> kernelVertices;
    prepared.assemble_kernel(Label(), "MNE", false, surfaceKernel, noNormals, kernelVertices);
    prepared.getKernel() = surfaceKernel;
    const MatrixXd corticalMap = ResolutionMatrix::compute(fwd, prepared, evoked.info);
    //! [mne_cortical_map_usage]
    // mne K (Cartesian) times the Cartesian gain, the same product in one basis: trace 26.1330, Frobenius norm 6.13353
    ok &= expect(corticalMap.rows() == 210 && corticalMap.cols() == 210 && near(corticalMap.trace(), 26.133038866971994, 1e-4) && near(corticalMap.norm(), 6.13352636100184, 1e-4),
                 "ResolutionMatrix: K G in the inverse's surface basis matches mne");

    //! [resolution_metrics_usage]
    VectorXd amplitudes(4);
    amplitudes << 0.1, 2.0, 0.5, -0.4;
    MatrixXd positions(4, 3); // metres
    positions << 0.00, 0.00, 0.00, 0.01, 0.00, 0.00, 0.02, 0.00, 0.00, 0.01, 0.01, 0.00;
    const int peak = ResolutionMatrix::findPeakIndex(amplitudes);
    const double localizationError = ResolutionMatrix::peakLocalisationError(Vector3d(0.01, 0.0, 0.003),
                                                                             positions.row(peak).transpose());
    const double dispersion = ResolutionMatrix::spatialDispersion(amplitudes, positions, peak);
    //! [resolution_metrics_usage]
    // SD = (0.1 * 0.01 + 0.5 * 0.01 + 0.4 * 0.01) / (0.1 + 2.0 + 0.5 + 0.4)
    ok &= expect(peak == 1 && std::fabs(localizationError - 0.003) < 1e-15 && std::fabs(dispersion - 0.01 / 3.0) < 1e-15,
                 std::format("ResolutionMatrix: peak 1, PLE 3 mm, SD {:g} m = 1/300", dispersion));

    //! [mne_cluster_info_usage]
    // Cluster the V1 sources within their aparc regions into groups of about 20 (k-means on the gain columns;
    // squared Euclidean distance makes each centroid the mean of its sources)
    const FreeSurferAnnotationSet aparc((data + "/subjects/sample/label/lh.aparc.annot").toStdU16String(), (data + "/subjects/sample/label/rh.aparc.annot").toStdU16String());
    MatrixXd clusterMean; // 3 x 70 sources -> 3 x nClusters, averaging per orientation
    const Forward clustered = fwd.cluster_forward_solution(aparc, 20, clusterMean, Covariance(), Info(), "sqeuclidean");
    const ForwardClusterInfo& clusters = clustered.src.hemisphereAt(0)->cluster_info;
    int assigned = 0;
    for (const VectorXi& members : clusters.clusterVertnos) {
        assigned += static_cast<int>(members.size());
    }
    const bool written = clusters.write(tmp.filePath("v1-clusters.txt").toStdU16String()); // plus centroids_v1-clusters.txt
    //! [mne_cluster_info_usage]
    ok &= expect(written && clustered.isClustered() && clusters.numClust() == clustered.nsource && assigned == 70 && clusters.numClust() >= 4 && (clustered.sol.data - fwd.sol.data * clusterMean).norm() <= 1e-9 * fwd.sol.data.norm() && QFile::exists(tmp.filePath("centroids_v1-clusters.txt")),
                 "ForwardClusterInfo: every V1 source in one cluster, clustered gain is the cluster mean");

    //! [mne_inverse_cluster_kernel]
    // The same clustering on the inverse kernel: one x/y/z column triple per cluster of the transposed kernel
    MinimumNorm clusteredMne(inverse, lambda2, "MNE");
    clusteredMne.doInverseSetup(evoked.nave);
    MatrixXd kernelMean; // 3 x 70 source components -> 3 x nClusters, averaging per orientation
    const MatrixXd clusteredKernelT = clusteredMne.getPreparedInverseOperator().cluster_kernel(aparc, 20, kernelMean, "sqeuclidean");
    //! [mne_inverse_cluster_kernel]
    const MatrixXd kernelT = clusteredMne.getKernel().transpose();
    ok &= expect(clusteredKernelT.rows() == kernelT.rows() && clusteredKernelT.cols() == kernelMean.cols() && kernelMean.cols() >= 12 && (clusteredKernelT - kernelT * kernelMean).norm() <= 1e-9 * kernelT.norm(),
                 "InverseOperator::cluster_kernel: every clustered kernel column is the mean of its sources");

    //! [inv_vector_source_estimate_usage]
    // The MNE kernel keeps x, y and z per source: an apply_inverse(..., pick_ori="vector") estimate.
    const MatrixXd goodData = evoked.pick_channels(inverse.noise_cov.names).data;
    const VectorSourceEstimate vectorStc(kernel * goodData, stc.vertices, stc.tmin, stc.tstep);
    const SourceEstimate magnitude = vectorStc.magnitude(); // 70 x 421 vector lengths
    //! [inv_vector_source_estimate_usage]
    // mne.minimum_norm.apply_inverse(evoked, inv, 1/9, "MNE", pick_ori="vector"): sum of lengths 4.31370e-4
    ok &= expect(vectorStc.nVertices() == 70 && near(magnitude.data.sum(), 0.0004313698431300483, 1e-4) && near(magnitude.data(0, 200), 3.865084798591962e-09, 1e-4),
                 "VectorSourceEstimate: vector MNE lengths match apply_inverse(pick_ori=\"vector\")");

    //! [inv_volume_source_estimate_usage]
    // A volume estimate keeps the grid shape, so a time slice can be written back into the full grid.
    VolSourceEstimate volumeStc(stc.data.topRows(4), VectorXi::LinSpaced(4, 0, 6), stc.tmin, stc.tstep);
    volumeStc.set_shape({2, 2, 2}); // 8 voxels, 4 of them sources
    const VectorXd grid = volumeStc.to_volume(200);
    //! [inv_volume_source_estimate_usage]
    ok &= expect(grid.size() == 8 && grid(0) == stc.data(0, 200) && grid(6) == stc.data(3, 200) && grid(1) == 0.0,
                 "VolSourceEstimate: source values land on their voxels, the rest of the grid is zero");

    //! [source_morph_usage]
    // Morph the 70 V1 sources onto 35 targets by averaging neighbouring pairs (a sphere-based morph map in practice).
    SparseMatrix<double> pairAverage(35, 70);
    for (int i = 0; i < 35; ++i) {
        pairAverage.insert(i, 2 * i) = 0.5;
        pairAverage.insert(i, 2 * i + 1) = 0.5;
    }
    SourceMorph morph;
    morph.compute(stc.vertices, VectorXi::LinSpaced(35, 0, 34), pairAverage);
    const SourceEstimate morphed = morph.apply(stc);
    //! [source_morph_usage]
    ok &= expect(morph.isComputed() && morphed.data.rows() == 35 && near(morphed.data(3, 200), 0.5 * (stc.data(6, 200) + stc.data(7, 200)), 1e-12),
                 "SourceMorph: the morph matrix maps every time sample");

    //! [inv_label_time_course_usage]
    const MatrixXd labelMean = LabelTimeCourse::extract(stc, {v1}, "mean");      // 1 x 421
    const MatrixXd labelMax = LabelTimeCourse::extract(stc, {v1}, "max");        // the largest |value| per sample
    const MatrixXd labelFlip = LabelTimeCourse::extract(stc, {v1}, "mean_flip"); // signs flipped by the patch normals
    //! [inv_label_time_course_usage]
    // mne.extract_label_time_course(stc, v1, src, mode=...): sum |tc| for "mean" 5321.19 and "max" 18182.6
    ok &= expect(labelMean.rows() == 1 && near(labelMean.cwiseAbs().sum(), 5321.1945389237135, 1e-4) && near(labelMax.cwiseAbs().sum(), 18182.625800623755, 1e-4) && labelFlip.cols() == 421,
                 "LabelTimeCourse: V1 mean and max time courses match mne.extract_label_time_course");

    //! [inv_sparse_usage]
    // Whitened data and a gain per nAm make the noise level 1, as mne.inverse_sparse.mixed_norm does.
    const auto [whitener, rank] = compute_whitener(inverse.noise_cov); // rank 360: 364 channels minus 4 projectors
    const Forward fixedFwd = Forward(fwdPath, {.force_fixed = true, .surf_ori = true}).pick_regions({v1}).pick_channels(inverse.noise_cov.names);
    const MatrixXd gain = whitener * fixedFwd.sol.data * 1e-9;
    const MatrixXd measured = whitener * evoked.pick_channels(inverse.noise_cov.names).data.middleCols(170, 40); // 83-148 ms
    const double alphaMax = (gain.transpose() * measured).rowwise().norm().maxCoeff();
    const MxNE mxne = MxNE::compute(gain, measured, 0.5 * alphaMax, 1000, 1e-10);
    //! [inv_sparse_usage]
    // mne mixed_norm_solver(M, G, 0.5 * alpha_max, n_orient=1, debias=False): sources 8, 30, 37 with 21.37, 1.019, 4.455 nAm
    ok &= expect(rank == 360 && near(alphaMax, 14.508623946749108, 1e-4) && mxne.activeVertices == std::vector<int>({8, 30, 37}) && near(mxne.stc.data.row(0).norm(), 21.373078745157443, 1e-3) && near(mxne.stc.data.row(2).norm(), 4.455019654645694, 1e-3),
                 "compute_whitener/MxNE: whitened rank 360, MxNE picks the 3 V1 sources mne.inverse_sparse finds");

    //! [inv_gamma_map_usage]
    // Gamma-MAP: sparse Bayesian learning with unit (whitened) noise, MacKay updates as in mne.inverse_sparse.gamma_map.
    const GammaMAP gammaMap = GammaMAP::compute(gain, measured, MatrixXd::Identity(gain.rows(), gain.rows()), 1000, 1e-8);
    //! [inv_gamma_map_usage]
    ok &= expect(!gammaMap.activeVertices.empty() && gammaMap.activeVertices.size() < 70 && gammaMap.vecGamma.size() == 70,
                 std::format("GammaMAP: {} of 70 V1 sources keep a nonzero variance", gammaMap.activeVertices.size()));

    //! [inv_tf_mxne_usage]
    // TF-MxNE: sparse in space and in a Gabor time-frequency dictionary; 40 samples at 150 Hz.
    TFMxNEParams tfParams;
    tfParams.dAlphaSpace = 0.5 * alphaMax;
    tfParams.dAlphaTime = 0.05 * alphaMax;
    tfParams.dSFreq = evoked.info.sfreq;
    tfParams.iNFreqs = 4;
    tfParams.dFMin = 5.0;
    tfParams.dFMax = 40.0;
    const TFMxNE tfMxne = TFMxNE::compute(gain, measured, tfParams);
    //! [inv_tf_mxne_usage]
    ok &= expect(!tfMxne.activeVertices.empty() && tfMxne.activeVertices.size() <= 5 && std::ranges::contains(tfMxne.activeVertices, 8),
                 std::format("TFMxNE: {} V1 sources, including the strongest MxNE source 8", tfMxne.activeVertices.size()));

    //! [inv_source_estimate_token_usage]
    SourceEstimate layered = stc;
    FocalDipole dipole; // an off-grid ECD result alongside the grid
    dipole.position = Vector3f(0.01f, -0.08f, 0.03f);
    dipole.moment = Vector3f(0.0f, 0.0f, 20e-9f);
    dipole.goodness = 0.9f;
    layered.focalDipoles.push_back(dipole);
    SourceCoupling pair; // two grid sources that move together
    pair.gridIndices = {0, 1};
    pair.moments = {Vector3d::UnitZ(), Vector3d::UnitZ()};
    pair.correlations = Matrix2d{{1.0, 0.8}, {0.8, 1.0}};
    layered.couplings.push_back(pair);
    SourceConnectivity coherence; // a source-space connectivity layer
    coherence.measure = "coh";
    coherence.matrix = Matrix2d{{1.0, 0.4}, {0.4, 1.0}};
    coherence.fmin = 8.0f;
    coherence.fmax = 12.0f;
    layered.connectivity.push_back(coherence);
    SourceTokenizeOptions options; // at most 5 sources and 10 samples; values travel as float
    options.maxSources = 5;
    options.maxTimePoints = 10;
    const std::vector<SourceToken> tokens = tokenize(layered, options);
    const SourceEstimate fromTokenStream = fromTokens(tokens);
    //! [inv_source_estimate_token_usage]
    ok &= expect(tokens.front().id == SourceTokenId::Bos && tokens.back().id == SourceTokenId::Eos && fromTokenStream.data.rows() == 5 && fromTokenStream.data.cols() == 10 && fromTokenStream.focalDipoles.size() == 1 && std::fabs(fromTokenStream.focalDipoles[0].moment.z() - 20e-9f) < 1e-15f && fromTokenStream.couplings.size() == 1 && std::fabs(fromTokenStream.couplings[0].correlations(0, 1) - 0.8) < 1e-7 && fromTokenStream.connectivity.size() == 1 && fromTokenStream.connectivity[0].fmax == 12.0f,
                 std::format("tokenize/fromTokens: {} tokens carry 5 x 10 samples and the dipole, coupling and connectivity layers", tokens.size()));

    //! [inv_source_estimate_io_usage]
    const std::filesystem::path csvPath = tmp.filePath("v1-dspm.csv").toStdU16String();
    const bool csvWritten = stc.write_csv(csvPath);
    const SourceEstimate fromCsv = SourceEstimate::read_csv(csvPath);
    const std::filesystem::path stcPath = tmp.filePath("v1-dspm-lh.stc").toStdU16String();
    const bool stcWritten = stc.write(stcPath).has_value(); // MNE .stc format, readable by mne.read_source_estimate
    const SourceEstimate fromStc(stcPath);
    //! [inv_source_estimate_io_usage]
    ok &= expect(csvWritten && stcWritten && fromCsv.data == stc.data && fromStc.vertices == stc.vertices && (fromStc.data - stc.data).norm() <= 1e-6 * stc.data.norm(),
                 "SourceEstimate: CSV and .stc round trips");

    if (viz::FigureWriter::enabled()) {
        write_dspm_figure(stc, labelMax, (data + "/subjects").toStdU16String());
        write_label_figure(stc, {{&labelMean, "mean"}, {&labelMax, "max"}, {&labelFlip, "mean_flip"}});
    }

    std::println("{}", ok ? "All inv checks passed." : "inv checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
