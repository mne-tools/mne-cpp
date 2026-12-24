//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Statistics library on small literal data sets with known answers.
 *
 * The expected numbers come from scipy 1.16 (t- and F-tests), scikit-learn
 * (Ledoit-Wolf, OAS) and MNE-Python 1.13.2 (FDR, Bonferroni) on the same arrays,
 * or from closed forms (the ERP peak, area and fractional latencies). The example exits non-zero if any value disagrees.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/core/core.h>
#include <mne/stats/stats.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <initializer_list>
#include <print>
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

//=============================================================================================================

bool expectRow(const MatrixXd& actual, std::initializer_list<double> expected, double tol, std::string_view what)
{
    double err = 0.0;
    int k = 0;
    for (double value : expected) {
        err = std::max(err, std::fabs(actual.data()[k++] - value));
    }
    return expect(k == actual.size() && err < tol, std::format("{} (max error {:g})", what, err));
}

//=============================================================================================================
/** Draws @p panel into @p figure with its top-left corner at (@p x, @p y); the figure grows to hold it. */
void place(viz::DisplayList& figure, const viz::DisplayList& panel, double x, double y)
{
    figure.width = std::max(figure.width, x + panel.width);
    figure.height = std::max(figure.height, y + panel.height);
    figure.background = figure.background ? figure.background : panel.background;
    const viz::Affine2D shift = viz::Affine2D::translation(x, y);
    figure.commands.reserve(figure.commands.size() + panel.commands.size());
    for (viz::Command command : panel.commands) {
        command.transform = command.transform * shift;
        for (viz::Clip& clip : command.clips) {
            clip.transform = clip.transform * shift;
        }
        figure.commands.push_back(std::move(command));
    }
}

//=============================================================================================================
/** A (channel x time) map as an image with a symmetric colour range of +-@p limit. */
viz::DisplayList map_panel(const std::string& title, const MatrixXd& map, double limit, const viz::TextMetrics& metrics, const viz::Font& font)
{
    std::vector<double> values;
    values.reserve(static_cast<std::size_t>(map.size()));
    for (Index ch = 0; ch < map.rows(); ++ch) {
        for (Index t = 0; t < map.cols(); ++t) {
            values.push_back(map(ch, t));
        }
    }
    viz::ImagePlot plot;
    plot.set_data(static_cast<int>(map.rows()), static_cast<int>(map.cols()), std::move(values));
    plot.set_colormap("red_blue");
    plot.set_color_range(-limit, limit);
    plot.set_extent(0.0, static_cast<double>(map.cols() - 1), static_cast<double>(map.rows() - 1), 0.0);
    plot.set_title(title);
    plot.set_x_label("time (samples)");
    plot.set_y_label("channel");
    plot.set_colorbar_label("t");
    return plot.render(420, 460, metrics, font);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    bool ok = true;

    // 6 subjects (rows) x 3 variables (columns) per condition
    MatrixXd a(6, 3), b(6, 3), c(6, 3);
    a << 1.2, 0.1, -0.3, 0.9, -0.4, 0.2, 1.5, 0.3, 0.1, 1.1, -0.2, -0.5, 0.8, 0.5, 0.4, 1.4, -0.1, 0.0;
    b << 0.2, 0.0, -0.1, 0.1, -0.2, 0.3, 0.6, 0.4, 0.0, 0.3, -0.3, -0.2, 0.0, 0.2, 0.6, 0.5, 0.1, -0.3;
    c << 0.1, 0.3, 0.2, -0.2, 0.1, 0.5, 0.4, -0.1, 0.1, 0.0, 0.2, -0.3, -0.1, 0.6, 0.2, 0.3, 0.0, 0.4;

    //! [t_test_usage]
    const TTest oneSample = TTest::oneSample(a);        // H0: column mean = 0
    const TTest paired = TTest::paired(a, b);           // H0: mean(a - b) = 0
    const TTest independent = TTest::independent(a, b); // pooled variance, df = 10
    const TTest rightTail = TTest::oneSample(a, 0.0, TestTail::Right);
    //! [t_test_usage]
    // scipy.stats.ttest_1samp / ttest_rel / ttest_ind
    ok &= expectRow(oneSample.matTstat, {10.285912696499036, 0.24544034683690788, -0.12327841818038444}, 1e-10, "one-sample t = scipy");
    ok &= expectRow(oneSample.matPval, {0.00014930867649425364, 0.8158714843641037, 0.9066888237538449}, 1e-10, "one-sample p = scipy");
    ok &= expectRow(paired.matTstat, {26.0, 0.0, -0.7254762501100115}, 1e-10, "paired t = scipy");
    ok &= expectRow(paired.matPval, {1.5724552146685355e-06, 1.0, 0.5006803901900951}, 1e-10, "paired p = scipy");
    ok &= expectRow(independent.matTstat, {5.918268896877812, 0.0, -0.34452048127477725}, 1e-10, "independent t = scipy");
    ok &= expectRow(independent.matPval, {0.0001473880425533016, 1.0, 0.7375904333691938}, 1e-10, "independent p = scipy");
    ok &= expect(oneSample.degreesOfFreedom == 5 && independent.degreesOfFreedom == 10, "df 5 and 10");
    ok &= expect(std::fabs(rightTail.matPval(0, 0) - oneSample.matPval(0, 0) / 2.0) < 1e-12, "right-tailed p is half the two-tailed p");

    //! [f_test_usage]
    const FTest anova = FTest::oneWay({a, b, c}); // one-way ANOVA per column
    //! [f_test_usage]
    // scipy.stats.f_oneway
    ok &= expectRow(anova.matFstat, {31.736745886654532, 0.5648535564853556, 0.6174200661521498}, 1e-10, "F = scipy");
    ok &= expectRow(anova.matPval, {4.076262200363868e-06, 0.5800772485078302, 0.5524898704594713}, 1e-10, "ANOVA p = scipy");
    ok &= expect(anova.dfBetween == 2 && anova.dfWithin == 15, "df 2 and 15");

    //! [multiple_comparison_correction_usage]
    constexpr double pValues[] = {0.001, 0.008, 0.039, 0.041, 0.042, 0.06, 0.074, 0.205};
    const auto pBonferroni = MultipleComparisonCorrection::bonferroni(pValues);
    const auto pHolm = MultipleComparisonCorrection::holmBonferroni(pValues);
    const auto pFdr = MultipleComparisonCorrection::fdr(pValues); // Benjamini-Hochberg adjusted p-values
    //! [multiple_comparison_correction_usage]
    // mne.stats.bonferroni_correction / fdr_correction; Holm step-down closed form
    const auto matches = [](const std::vector<double>& actual, std::initializer_list<double> expected) {
        return std::ranges::equal(actual, expected, [](double x, double y) { return std::abs(x - y) < 1e-12; });
    };
    ok &= expect(matches(pBonferroni, {0.008, 0.064, 0.312, 0.328, 0.336, 0.48, 0.592, 1.0}), "Bonferroni = mne");
    ok &= expect(matches(pHolm, {0.008, 0.056, 0.234, 0.234, 0.234, 0.234, 0.234, 0.234}), "Holm = closed form");
    ok &= expect(matches(pFdr, {0.008, 0.032, 0.0672, 0.0672, 0.0672, 0.08, 0.08457142857142856, 0.205}), "FDR = mne");

    //! [covariance_estimator_usage]
    MatrixXd data(3, 8); // channels x samples
    data << 0.5, -1.2, 0.3, 0.8, -0.4, 1.1, -0.9, 0.2,
        0.4, -1.0, 0.1, 0.9, -0.2, 0.8, -1.1, 0.3,
        -0.3, 0.2, 0.7, -0.5, 0.4, -0.1, 0.1, 0.6;
    data = data.colwise() - data.rowwise().mean(); // the estimators expect zero-mean data
    const auto [covLw, shrinkLw] = CovarianceEstimator::ledoitWolf(data);
    const auto [covOas, shrinkOas] = CovarianceEstimator::oas(data);
    const auto [covBest, method] = CovarianceEstimator::autoSelect(data); // cross-validated choice
    //! [covariance_estimator_usage]
    // sklearn.covariance.ledoit_wolf / oas with assume_centered=True
    ok &= expect(std::fabs(shrinkLw - 0.201822477072047) < 1e-12 && std::fabs(shrinkOas - 0.4393235385375307) < 1e-12,
                 std::format("shrinkage LW {:g}, OAS {:g} = sklearn", shrinkLw, shrinkOas));
    ok &= expectRow(covLw.row(0), {0.5436421771536946, 0.4140545900188756, -0.08730066657024485}, 1e-12, "LW covariance row 0 = sklearn");
    ok &= expectRow(covOas.row(0), {0.5037989001234694, 0.29085091438365596, -0.06132398797245758}, 1e-12, "OAS covariance row 0 = sklearn");
    ok &= expect(method >= 0 && method <= 5 && covBest.rows() == 3, "autoSelect returns a 3 x 3 covariance and a method index 0-5");

    //! [stats_cov_templates_usage]
    // The estimators are templates on the scalar type: float data, as on an embedded target, stays float
    const MatrixXf dataF = data.cast<float>();
    const ShrunkCovariance<float> lwF = ledoit_wolf_covariance(dataF);
    const FactorAnalysisCovariance<double> fa = factor_analysis_covariance(data, 1); // W W^T + diag(psi), one factor
    //! [stats_cov_templates_usage]
    ok &= expect(std::fabs(lwF.shrinkage - shrinkLw) < 1e-5 && (lwF.covariance.cast<double>() - covLw).cwiseAbs().maxCoeff() < 1e-5,
                 std::format("ledoit_wolf_covariance in float: shrinkage {:g}", lwF.shrinkage));
    ok &= expect(fa.loadings.rows() == 3 && fa.loadings.cols() == 1 && (fa.covariance - fa.covariance.transpose()).norm() < 1e-12,
                 std::format("factor_analysis_covariance: 3 x 1 loadings after {} iterations", fa.iterations));

    //! [adjacency_usage]
    // Two triangles sharing the edge 1-2 form a 4-vertex mesh
    MatrixX3i tris(2, 3);
    tris << 0, 1, 2, 1, 2, 3;
    const SparseMatrix<int> spatial = Adjacency::fromSourceSpace(tris, 4);
    const SparseMatrix<int> spatioTemporal = Adjacency::fromSourceSpaceTemporal(tris, 4, 5); // index = vertex * 5 + time
    //! [adjacency_usage]
    const MatrixXi dense = MatrixXi(spatial);
    ok &= expect(dense(0, 1) == 1 && dense(1, 3) == 1 && dense(0, 3) == 0 && dense == dense.transpose(),
                 "mesh adjacency: 0-1 and 1-3 connected, 0-3 not, symmetric");
    ok &= expect(spatioTemporal.rows() == 20 && spatioTemporal.coeff(0 * 5 + 2, 0 * 5 + 3) == 1 && spatioTemporal.coeff(0 * 5 + 2, 1 * 5 + 2) == 1,
                 "spatio-temporal adjacency links (v0,t2) to (v0,t3) and (v1,t2)");

    //! [cluster_permutation_test_usage]
    // 12 subjects, 8 channels on a line, 1 time point; channels 2-4 carry an effect in condition B
    SparseMatrix<int> chain(8, 8);
    for (int i = 0; i + 1 < 8; ++i) {
        chain.insert(i, i + 1) = 1;
        chain.insert(i + 1, i) = 1;
    }
    std::vector<MatrixXd> condA, condB;
    for (int s = 0; s < 12; ++s) {
        MatrixXd noiseA(8, 1), noiseB(8, 1);
        for (int ch = 0; ch < 8; ++ch) {
            noiseA(ch, 0) = std::sin(1.3 * s + 0.7 * ch);
            noiseB(ch, 0) = std::cos(0.9 * s + 1.1 * ch) + ((ch >= 2 && ch <= 4) ? 3.0 : 0.0);
        }
        condA.push_back(noiseA);
        condB.push_back(noiseB);
    }
    const ClusterPermutationTest clusters = ClusterPermutationTest::permutationTest(condA, condB, chain, 500);
    // Cluster ids are negative where A < B; |id| - 1 indexes vecClusterStats and vecClusterPvals
    const int effectCluster = clusters.matClusterIds(3, 0);
    //! [cluster_permutation_test_usage]
    const bool clusterOk = effectCluster < 0 && clusters.matClusterIds(2, 0) == effectCluster && clusters.matClusterIds(4, 0) == effectCluster && clusters.matClusterIds(7, 0) != effectCluster;
    const double clusterP = clusterOk ? clusters.vecClusterPvals[-effectCluster - 1] : -1.0;
    // The observed statistic counts as one permutation, so p >= 1 / (500 + 1) as in MNE-Python
    ok &= expect(clusterOk && clusterP >= 1.0 / 501.0 && clusterP < 0.05,
                 std::format("channels 2-4 form one negative cluster, 1/501 <= p {:g} < 0.05", clusterP));

    //! [erp_measures_usage]
    // One channel at 100 Hz from 0 to 0.1 s: a positive deflection peaking at 30 ms and a negative one at 80 ms
    Evoked erp;
    erp.info.sfreq = 100.0;
    erp.info.ch_names = {"Cz"};
    erp.first = 0;
    erp.last = 10;
    erp.data.resize(1, 11);
    erp.data << 0, 1, 2, 3, 2, 1, 0, -1, -2, -1, 0;
    ErpWindow early;
    early.stop = 0.06; // 0 to 60 ms
    const ErpPeak n1 = compute_erp_peak(erp, {}, ErpPeakMode::Negative).value().front();
    const ErpArea p1Area = compute_erp_area(erp, early, ErpAreaMode::Positive).value().front();
    const ErpFractionalPeak p1Half = compute_erp_fractional_peak_latency(erp, 0.5, early).value().front();
    const ErpFractionalArea p1Median = compute_erp_fractional_area_latency(erp, 0.5, {}, ErpAreaMode::Integral).value().front();
    //! [erp_measures_usage]
    // Closed forms of the trapezoids: the positive lobe has the area 0.09, the signed area is 0.05 and its half,
    // 0.025, is passed at 30 ms (running area 0.005, 0.02, 0.045)
    ok &= expect(std::fabs(n1.latency - 0.08) < 1e-12 && n1.amplitude == -2.0, std::format("negative peak {} at {} s = -2 at 0.08 s", n1.amplitude, n1.latency));
    ok &= expect(std::fabs(p1Area.area - 0.09) < 1e-12, std::format("area of the positive lobe {:g} = 0.09", p1Area.area));
    ok &= expect(std::fabs(p1Half.onset - 0.02) < 1e-12 && std::fabs(p1Half.offset - 0.05) < 1e-12,
                 std::format("half of the peak reached at {} s and left at {} s = 0.02 and 0.05", p1Half.onset, p1Half.offset));
    ok &= expect(std::fabs(p1Median.latency - 0.03) < 1e-12, std::format("half of the signed area reached at {} s = 0.03", p1Median.latency));

    //! [stats_cluster_map_figure]
    // A (channel x time) map: 16 channels on a line, 40 samples, 12 subjects; condition B carries a planted effect
    constexpr int kChannels = 16;
    constexpr int kTimes = 40;
    MatrixXd effect(kChannels, kTimes);
    for (int ch = 0; ch < kChannels; ++ch) {
        for (int t = 0; t < kTimes; ++t) {
            effect(ch, t) = 2.5 * std::exp(-0.5 * std::pow((ch - 6) / 1.5, 2) - 0.5 * std::pow((t - 20) / 4.0, 2));
        }
    }
    SparseMatrix<int> line(kChannels, kChannels);
    for (int i = 0; i + 1 < kChannels; ++i) {
        line.insert(i, i + 1) = 1;
        line.insert(i + 1, i) = 1;
    }
    std::vector<MatrixXd> mapA;
    std::vector<MatrixXd> mapB;
    for (int s = 0; s < 12; ++s) {
        MatrixXd subjectA(kChannels, kTimes);
        MatrixXd subjectB(kChannels, kTimes);
        for (int ch = 0; ch < kChannels; ++ch) {
            for (int t = 0; t < kTimes; ++t) {
                subjectA(ch, t) = std::sin(1.3 * s + 0.7 * ch + 0.37 * t);
                subjectB(ch, t) = std::cos(0.9 * s + 1.1 * ch + 0.53 * t) + effect(ch, t);
            }
        }
        mapA.push_back(subjectA);
        mapB.push_back(subjectB);
    }
    const ClusterPermutationTest mapClusters = ClusterPermutationTest::permutationTest(mapA, mapB, line, 500);
    MatrixXd significant = MatrixXd::Zero(kChannels, kTimes);
    for (int ch = 0; ch < kChannels; ++ch) {
        for (int t = 0; t < kTimes; ++t) {
            const int id = std::abs(mapClusters.matClusterIds(ch, t));
            if (id > 0 && static_cast<std::size_t>(id) <= mapClusters.vecClusterPvals.size() && mapClusters.vecClusterPvals[static_cast<std::size_t>(id - 1)] < 0.05) {
                significant(ch, t) = mapClusters.matTObs(ch, t);
            }
        }
    }
    const int peakCluster = std::abs(mapClusters.matClusterIds(6, 20));
    const double peakP = peakCluster > 0 && static_cast<std::size_t>(peakCluster) <= mapClusters.vecClusterPvals.size() ? mapClusters.vecClusterPvals[static_cast<std::size_t>(peakCluster - 1)] : 1.0;
    ok &= expect(peakP < 0.05 && significant(0, 0) == 0.0 && significant(15, 39) == 0.0,
                 std::format("the planted effect at channel 6, sample 20 is a significant cluster (p {:g}); the corners are not", peakP));

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    const double limit = mapClusters.matTObs.cwiseAbs().maxCoeff();
    MatrixXd truth = -effect; // A - B, the sign of the t-map
    truth *= limit / effect.maxCoeff();
    viz::DisplayList figure;
    place(figure, map_panel("planted effect A - B (scaled)", truth, limit, metrics, font), 0.0, 0.0);
    place(figure, map_panel("observed t (A vs B)", mapClusters.matTObs, limit, metrics, font), 420.0, 0.0);
    place(figure, map_panel("t in clusters with p < 0.05", significant, limit, metrics, font), 840.0, 0.0);
    viz::FigureWriter::save(figure, "cluster_map",
                            std::format("Cluster permutation test on a 16-channel x 40-sample map of 12 subjects: the effect planted in "
                                        "condition B (left), the observed t-map (middle) and the t-values of the significant cluster "
                                        "(right, p = {:.3f}, 500 permutations), which covers the planted effect.",
                                        peakP));
    //! [stats_cluster_map_figure]

    std::println("{}", ok ? "All statistics checks passed." : "Statistics checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
