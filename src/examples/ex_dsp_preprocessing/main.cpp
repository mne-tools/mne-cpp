//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Preprocessing tools of the dsp library on synthetic data with a known ground truth.
 *
 * Three ICA implementations must unmix a square wave, a sine and a sawtooth;
 * epochs are cut around known events; bipolar and average references follow
 * their definitions; xDAWN must find the channel pattern of a target response;
 * and the surface Laplacian must match MNE-Python 1.11
 * (compute_current_source_density). The example exits non-zero otherwise.
 * With MNE_CPP_FIGURE_DIR set, every estimate is drawn over its ground truth
 * (or MNE-Python's result) and written there as a figure.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/channels/channels.h>
#include <mne/core/core.h>
#include <mne/base/base.h>
#include <mne/dsp/decoder_io.h>
#include <mne/dsp/dsp.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <print>
#include <random>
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

constexpr double kPi = 3.14159265358979323846;
constexpr double kSFreq = 250.0;

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

//=============================================================================================================

double correlation(const RowVectorXd& x, const RowVectorXd& y)
{
    const RowVectorXd xc = x.array() - x.mean();
    const RowVectorXd yc = y.array() - y.mean();
    return xc.dot(yc) / (xc.norm() * yc.norm());
}

//=============================================================================================================
/**
 * Smallest over true sources of the best |correlation| with any estimated source: 1 means perfect unmixing.
 */
double worstRecovery(const MatrixXd& estimated, const MatrixXd& truth)
{
    double worst = 1.0;
    for (int i = 0; i < truth.rows(); ++i) {
        double best = 0.0;
        for (int j = 0; j < estimated.rows(); ++j) {
            best = std::max(best, std::fabs(correlation(estimated.row(j), truth.row(i))));
        }
        worst = std::min(worst, best);
    }
    return worst;
}

//=============================================================================================================

std::vector<double> values(const RowVectorXd& row)
{
    return {row.data(), row.data() + row.size()};
}

//=============================================================================================================
/**
 * The estimated source that matches @p truth best, scaled and shifted onto it by least squares, since ICA
 * recovers sources only up to order, sign and scale.
 */
RowVectorXd matched(const MatrixXd& estimated, const RowVectorXd& truth)
{
    Index best = 0;
    for (Index j = 1; j < estimated.rows(); ++j) {
        if (std::fabs(correlation(estimated.row(j), truth)) > std::fabs(correlation(estimated.row(best), truth))) {
            best = j;
        }
    }
    const RowVectorXd centred = estimated.row(best).array() - estimated.row(best).mean();
    const RowVectorXd truthCentred = truth.array() - truth.mean();
    return (centred * (centred.dot(truthCentred) / centred.squaredNorm())).array() + truth.mean();
}

//=============================================================================================================
/** Draws @p panel into @p figure with its top-left corner at (@p x, @p y). */
void place(viz::DisplayList& figure, const viz::DisplayList& panel, double x, double y)
{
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

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    bool ok = true;

    // Three non-Gaussian sources mixed into three channels
    const int n = 2000;
    MatrixXd sources(3, n);
    for (int t = 0; t < n; ++t) {
        sources(0, t) = std::sin(2.0 * kPi * 7.0 * t / kSFreq) > 0.0 ? 1.0 : -1.0; // square
        sources(1, t) = std::sin(2.0 * kPi * 3.0 * t / kSFreq);                    // sine
        sources(2, t) = std::fmod(5.0 * t / kSFreq, 1.0) * 2.0 - 1.0;              // sawtooth
    }
    Matrix3d mixing;
    mixing << 1.0, 0.5, 0.3, 0.4, 1.0, 0.6, 0.2, 0.3, 1.0;
    const MatrixXd mixed = mixing * sources;

    //! [ica_run]
    const ICA ica = ICA::run(mixed, 3);                         // FastICA, logcosh, fixed seed
    const MatrixXd cleaned = ica.excludeComponents(mixed, {0}); // drop component 0, back-project the rest
    //! [ica_run]
    ok &= expect(worstRecovery(ica.matSources, sources) > 0.99, std::format("FastICA recovers all sources (worst |r| {:g})", worstRecovery(ica.matSources, sources)));
    ok &= expect((mixed - cleaned - ica.matMixing.col(0) * ica.matSources.row(0)).cwiseAbs().maxCoeff() < 1e-9,
                 "excluding a component removes exactly its back-projection");

    //! [picard_ica_run]
    const ICA picard = PicardICA::run(mixed, 3);
    //! [picard_ica_run]
    ok &= expect(worstRecovery(picard.matSources, sources) > 0.99, std::format("Picard recovers all sources (worst |r| {:g})", worstRecovery(picard.matSources, sources)));

    //! [extended_infomax_compute]
    const MatrixXd centered = mixed.colwise() - mixed.rowwise().mean();                  // infomax expects zero-mean data
    const ICA infomax = ExtendedInfomax::compute(centered, 3, 500, 0.1, 1e-7, true, 42); // the 0.001 default is too slow here
    //! [extended_infomax_compute]
    ok &= expect(infomax.bConverged && worstRecovery(infomax.matSources, sources) > 0.99,
                 std::format("extended Infomax recovers the sub-Gaussian sources (worst |r| {:g})", worstRecovery(infomax.matSources, sources)));

    // Continuous data with an evoked response on channels 0-1 after each event of code 1
    std::seed_seq seed{3}; // fixed on purpose: the checks below need reproducible data
    std::mt19937 gen(seed);
    std::normal_distribution<double> noise(0.0, 0.2);
    MatrixXd raw(4, 5000);
    for (int c = 0; c < raw.rows(); ++c) {
        for (int t = 0; t < raw.cols(); ++t) {
            raw(c, t) = noise(gen) + 0.5; // DC offset that baseline correction must remove
        }
    }
    std::vector<int> events;
    std::vector<int> codes;
    for (int k = 0; k < 40; ++k) {
        const int onset = 200 + k * 115;
        events.push_back(onset);
        codes.push_back(k % 2 == 0 ? 1 : 2);
        for (int t = 0; t < 50 && k % 2 == 0; ++t) {
            const double bump = std::sin(kPi * t / 50.0);
            raw(0, onset + 25 + t) += 2.0 * bump;
            raw(1, onset + 25 + t) += 1.0 * bump;
        }
    }

    //! [extract_epochs_usage]
    constexpr double kTmin = -0.1;
    const std::vector<EpochData> epochs = Epochs::extractEpochs(raw, events, kSFreq, kTmin, 0.4, std::pair(kTmin, 0.0), 0.0, codes);
    std::vector<EpochData> targets;
    for (const EpochData& epoch : epochs) {
        if (epoch.event == 1) {
            targets.push_back(epoch);
        }
    }
    const MatrixXd evoked = Epochs::averageData(Epochs::rejectMarked(targets));
    //! [extract_epochs_usage]
    // Samples 25 + 25 after the event, i.e. 50 samples after the epoch start at -0.1 s (25 samples)
    ok &= expect(epochs.size() == 40 && evoked.cols() == 126 && std::fabs(evoked(0, 25 + 50) - 2.0) < 0.15 && std::fabs(evoked(3, 25 + 50)) < 0.15,
                 std::format("40 epochs of 126 samples; evoked peak {:g} on channel 0 (2.0), {:g} on channel 3 (0)", evoked(0, 75), evoked(3, 75)));

    //! [xdawn_fit]
    const Xdawn xdawn = Xdawn::fit(epochs, 1, 1); // enhance the response to event code 1
    const MatrixXd component = xdawn.apply(epochs[0].data);
    //! [xdawn_fit]
    const VectorXd pattern = xdawn.matPatterns.col(0) / xdawn.matPatterns.col(0).cwiseAbs().maxCoeff();
    ok &= expect(xdawn.bValid && component.rows() == 1 && std::fabs(std::fabs(pattern(1) / pattern(0)) - 0.5) < 0.1 && std::fabs(pattern(2)) < 0.15,
                 std::format("xDAWN pattern ratio ch1/ch0 {:g} (0.5), ch2 {:g} (0)", pattern(1) / pattern(0), pattern(2)));

    // The xDAWN filters as MNE-Python's XdawnTransformer holds them (one Xdawn per class), saved in its HDF5 format
    //! [xdawn_transformer_files]
    XdawnTransformer transformer;
    transformer.classXdawns = {xdawn};
    transformer.nComponents = 1;
    const TemporaryDirectory dir("ex_dsp_preprocessing");
    const Expected<void> saved = write_xdawn_transformer(dir.file_path("xdawn.h5"), transformer); // read_xdawn_transformer() of MNE-Python loads it
    const Expected<XdawnTransformer> loaded = read_xdawn_transformer(dir.file_path("xdawn.h5"));
    //! [xdawn_transformer_files]
    ok &= expect(saved && loaded && loaded->transform(epochs[0].data).isApprox(component, 1e-12), "the xDAWN filters read back from their HDF5 file give the same component");

    //! [channel_derivation_usage]
    const StringList names = {"LH1", "LH2", "LH3", "RA1"};
    const std::vector<DerivationRule> bipolar = ChannelDerivation::buildBipolar(names); // LH1-LH2, LH2-LH3
    const std::vector<DerivationRule> average = ChannelDerivation::buildCommonAverage(names);
    const auto [bipolarData, bipolarNames] = ChannelDerivation::apply(raw, names, bipolar);
    const auto [averageData, averageNames] = ChannelDerivation::apply(raw, names, average);
    //! [channel_derivation_usage]
    ok &= expect(bipolarNames == StringList({"LH1-LH2", "LH2-LH3"}) && (bipolarData.row(0) - (raw.row(0) - raw.row(1))).cwiseAbs().maxCoeff() < 1e-12 && averageData.colwise().sum().cwiseAbs().maxCoeff() < 1e-12,
                 "bipolar = LH1 - LH2, LH2 - LH3; average reference sums to zero");

    //! [surface_laplacian_compute]
    MatrixX3d electrodes(8, 3); // head coordinates in metres, on a 9 cm sphere
    electrodes << 0.0, 0.0, 0.09,
        0.05785088487178853, 0.0, 0.06894399988070801,
        0.0, 0.05785088487178853, 0.06894399988070801,
        -0.05785088487178853, 0.0, 0.06894399988070801,
        0.0, -0.05785088487178853, 0.06894399988070801,
        0.0626727816288017, 0.0626727816288017, 0.015628335990023737,
        -0.0626727816288017, 0.0626727816288017, 0.015628335990023737,
        -0.06267278162880172, -0.0626727816288017, 0.015628335990023737;
    MatrixXd eeg(8, 10);
    for (int k = 0; k < 8; ++k) {
        for (int t = 0; t < 10; ++t) {
            eeg(k, t) = std::sin(t * (k + 1) * 0.3);
        }
    }
    const SurfaceLaplacian csd = SurfaceLaplacian::compute(eeg, electrodes, 1e-5, 4, 50, 0.09);
    //! [surface_laplacian_compute]
    // mne.preprocessing.compute_current_source_density(sphere=(0, 0, 0, 0.09), lambda2=1e-5, stiffness=4), sample 3
    VectorXd mneCsd(8);
    mneCsd << 984.4089021671608, 1280.7679646395302, 457.7070056428769, -775.4476983026417,
        -977.028371298518, -378.06791643722704, -311.9232346310464, 211.576727857144;
    const double csdErr = (csd.matData.col(3) - mneCsd).cwiseAbs().maxCoeff() / mneCsd.cwiseAbs().maxCoeff();
    ok &= expect(csdErr < 1e-6, std::format("surface Laplacian = mne compute_current_source_density (relative error {:g})", csdErr));

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};
    const viz::Color truthColor{40, 40, 40};

    // ICA: each true source (dashed) under the matching component of each method, over the first second
    const std::vector<double> first = values(RowVectorXd::LinSpaced(250, 0.0, 249.0 / kSFreq));
    viz::DisplayList icaFigure{960, 600, viz::Color::white(), {}};
    const std::array<std::string, 3> sourceNames = {"square", "sine", "sawtooth"};
    const std::array<std::pair<std::string, const MatrixXd*>, 3> methods = {std::pair{std::string("FastICA"), &ica.matSources},
                                                                            std::pair{std::string("Picard"), &picard.matSources},
                                                                            std::pair{std::string("Infomax"), &infomax.matSources}};
    const std::array<viz::Color, 3> methodColors = {viz::Color{20, 90, 180}, viz::Color{230, 120, 0}, viz::Color{0, 140, 70}};
    for (int source = 0; source < 3; ++source) {
        for (int method = 0; method < 3; ++method) {
            viz::LineChart chart;
            chart.set_title(methods[method].first + ": " + sourceNames[source]);
            if (source == 2) {
                chart.set_x_label("time (s)");
            }
            chart.add_series(first, values(matched(*methods[method].second, sources.row(source)).head(250)), {}, methodColors[method]);
            chart.add_series(first, values(sources.row(source).head(250)), {}, truthColor, viz::LineStyle::Dash);
            place(icaFigure, chart.render(320, 200, metrics, font), 320.0 * method, 200.0 * source);
        }
    }
    viz::FigureWriter::save(icaFigure, "ica_sources",
                            std::format("The square, sine and sawtooth sources (dashed) and the components FastICA, Picard and extended Infomax unmix from "
                                        "three mixtures (worst |r| {:.4f}, {:.4f}, {:.4f}).",
                                        worstRecovery(ica.matSources, sources), worstRecovery(picard.matSources, sources),
                                        worstRecovery(infomax.matSources, sources)));

    // Epochs: the average of the 20 target epochs against the planted response (dashed)
    const std::vector<double> epochTimes = values(RowVectorXd::LinSpaced(evoked.cols(), kTmin, kTmin + static_cast<double>(evoked.cols() - 1) / kSFreq));
    const std::array<double, 4> plantedAmplitude = {2.0, 1.0, 0.0, 0.0};
    const std::array<viz::Color, 4> channelColors = {viz::Color{20, 90, 180}, viz::Color{230, 120, 0}, viz::Color{0, 140, 70}, viz::Color{150, 60, 160}};
    viz::LineChart evokedChart;
    evokedChart.set_title("Epochs::extractEpochs: average of the target epochs");
    evokedChart.set_x_label("time (s)");
    evokedChart.set_y_label("amplitude");
    for (int c = 0; c < 4; ++c) {
        evokedChart.add_series(epochTimes, values(evoked.row(c)), "channel " + std::to_string(c), channelColors[c]);
    }
    for (int c = 0; c < 4; ++c) {
        std::vector<double> planted(epochTimes.size(), 0.0);
        for (int t = 0; t < 50; ++t) {
            planted[50 + t] = plantedAmplitude[c] * std::sin(kPi * t / 50.0); // 25 samples after the event, i.e. column 25 + 25
        }
        evokedChart.add_series(epochTimes, planted, c == 0 ? "planted" : "", channelColors[c], viz::LineStyle::Dash);
    }
    viz::FigureWriter::save(evokedChart.render(900, 460, metrics, font), "evoked_vs_planted",
                            std::format("Baseline-corrected average of the {} epochs of event 1 (solid) and the planted response (dashed): 2 on channel 0, "
                                        "1 on channel 1, none on channels 2 and 3.",
                                        targets.size()));

    // xDAWN pattern and surface Laplacian, side by side
    const std::vector<double> channelAxis = {0.0, 1.0, 2.0, 3.0};
    const VectorXd signedPattern = pattern * (pattern(0) < 0.0 ? -1.0 : 1.0); // a pattern's sign is arbitrary
    viz::LineChart xdawnChart;
    xdawnChart.set_title("xDAWN spatial pattern");
    xdawnChart.set_x_label("channel");
    xdawnChart.add_series(channelAxis, {signedPattern.data(), signedPattern.data() + signedPattern.size()}, "xDAWN", viz::Color{20, 90, 180});
    std::vector<double> plantedPattern(plantedAmplitude.begin(), plantedAmplitude.end());
    for (double& weight : plantedPattern) {
        weight /= plantedAmplitude[0];
    }
    xdawnChart.add_series(channelAxis, plantedPattern, "planted", truthColor, viz::LineStyle::Dash);
    viz::LineChart csdChart;
    csdChart.set_title("Surface Laplacian at sample 3");
    csdChart.set_x_label("electrode");
    csdChart.add_series(values(RowVectorXd::LinSpaced(8, 0.0, 7.0)), {csd.matData.col(3).data(), csd.matData.col(3).data() + 8}, "MNE-CPP", viz::Color{20, 90, 180});
    csdChart.add_series(values(RowVectorXd::LinSpaced(8, 0.0, 7.0)), {mneCsd.data(), mneCsd.data() + mneCsd.size()}, "MNE-Python", truthColor, viz::LineStyle::Dash);
    viz::DisplayList patterns{960, 460, viz::Color::white(), {}};
    place(patterns, xdawnChart.render(480, 460, metrics, font), 0.0, 0.0);
    place(patterns, csdChart.render(480, 460, metrics, font), 480.0, 0.0);
    viz::FigureWriter::save(patterns, "xdawn_csd",
                            std::format("Left: the xDAWN pattern of the target response matches the planted channel weights 1 : 0.5 : 0 : 0 (ratio {:.2f}); "
                                        "right: the current source density of eight electrodes equals mne.preprocessing.compute_current_source_density.",
                                        pattern(1) / pattern(0)));

    std::println("{}", ok ? "All dsp preprocessing checks passed." : "dsp preprocessing checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
