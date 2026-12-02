//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Connectivity metrics on synthetic data with a known coupling.
 *
 * Channel 1 is channel 0 delayed by 12 ms plus independent noise; channel 2 is
 * independent noise. Every metric of the connectivity library is computed and
 * the example exits non-zero unless it recovers that structure, so it doubles
 * as a deterministic check.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/connectivity/compute_connectivity.h>
#include <mne/connectivity/connectivity_data.h>
#include <mne/connectivity/metrics/connectivity_metric.h>
#include <mne/connectivity/metrics/coherence.h>
#include <mne/connectivity/metrics/coherency.h>
#include <mne/connectivity/metrics/correlation.h>
#include <mne/connectivity/metrics/cross_correlation.h>
#include <mne/connectivity/metrics/debiased_squared_weighted_phase_lag_index.h>
#include <mne/connectivity/metrics/directed_transfer_function.h>
#include <mne/connectivity/metrics/granger_causality.h>
#include <mne/connectivity/metrics/imag_coherence.h>
#include <mne/connectivity/metrics/mvar_model.h>
#include <mne/connectivity/metrics/partial_directed_coherence.h>
#include <mne/connectivity/metrics/phase_lag_index.h>
#include <mne/connectivity/metrics/phase_locking_value.h>
#include <mne/connectivity/metrics/unbiased_squared_phase_lag_index.h>
#include <mne/connectivity/metrics/weighted_phase_lag_index.h>
#include <mne/connectivity/network/connectivity_network.h>

#include <mne/viz/backends/qt/plots/helpers/figureexporter.h>
#include <mne/viz/backends/qt/plots/heatmap_plot.h>
#include <mne/viz/backends/qt/plots/lineplot.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QApplication>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>
#include <print>
#include <random>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;
using namespace mne::viz::qt;
using namespace Eigen;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

namespace
{

constexpr double kPi = 3.14159265358979323846;
constexpr int kSFreq = 250;
constexpr int kSamples = 500;
constexpr int kTrials = 20;
constexpr int kDelay = 3; // samples, 12 ms

//=============================================================================================================
/**
 * Standard normal deviate from the raw mt19937 stream via Box-Muller, so the data are identical on every
 * standard library (std::normal_distribution is implementation-defined).
 */
double gaussian(std::mt19937& gen)
{
    const double u1 = (static_cast<double>(gen()) + 0.5) / 4294967296.0;
    const double u2 = (static_cast<double>(gen()) + 0.5) / 4294967296.0;
    return std::sqrt(-2.0 * std::log(u1)) * std::cos(2.0 * kPi * u2);
}

//=============================================================================================================

MatrixXd makeTrial(std::mt19937& gen)
{
    const double phase = 2.0 * kPi * (static_cast<double>(gen()) / 4294967296.0);
    VectorXd source(kSamples + kDelay);
    for (int t = 0; t < source.size(); ++t) {
        source(t) = std::sin(2.0 * kPi * 10.0 * t / kSFreq + phase) + 0.5 * gaussian(gen);
    }

    MatrixXd trial(3, kSamples);
    for (int t = 0; t < kSamples; ++t) {
        trial(0, t) = source(t + kDelay);
        trial(1, t) = source(t) + 0.5 * gaussian(gen);
        trial(2, t) = gaussian(gen);
    }
    return trial;
}

//=============================================================================================================
/**
 * Band-averaged weight of the edge start -> end, or -1 if the network has no such edge.
 */
double edgeWeight(const ConnectivityNetwork& network, int start, int end)
{
    for (const NetworkEdge& edge : network.edges()) {
        if (edge.source() == start && edge.target() == end) {
            return edge.weight();
        }
    }
    return -1.0;
}

//=============================================================================================================

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main(int argc, char* argv[])
{
    QApplication app(argc, argv);
    std::seed_seq seed{42}; // fixed on purpose: the checks below need reproducible data
    std::mt19937 gen(seed);
    bool ok = true;

    //! [connectivity_data_setup]
    ConnectivityData settings;
    for (int i = 0; i < kTrials; ++i) {
        settings.append(makeTrial(gen)); // channels x samples, one call per trial
    }
    settings.setSamplingFrequency(kSFreq);
    settings.setFFTSize(kSamples);
    settings.setWindowType("hanning");

    MatrixX3f positions(3, 3);
    positions << 0.0f, 0.0f, 0.0f, 0.05f, 0.0f, 0.0f, 0.0f, 0.05f, 0.0f;
    settings.setNodePositions(positions);
    //! [connectivity_data_setup]

    //! [connectivity_frequency_bins]
    // Spectral metrics evaluate the bins [start, start + count); -1 means the full half spectrum.
    settings.set_frequency_bins(-1, -1);
    settings.set_keep_trial_data(false); // keep them to compute only appended trials next time
    //! [connectivity_frequency_bins]

    //! [connectivity_calculate]
    settings.setConnectivityMethods({"COH", "PLV", "WPLI"});
    std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
    for (ConnectivityNetwork network : networks) {
        network.set_frequency_range(8.0f, 12.0f); // average the per-bin weights over the alpha band
        std::println("{} 0-1: {:g}", network.method(), edgeWeight(network, 0, 1));
    }
    //! [connectivity_calculate]
    ok &= expect(networks.size() == 3, "compute_connectivity returns one network per method");

    //! [coherence_calculate]
    ConnectivityNetwork coherence = Coherence::calculate(settings);
    coherence.set_frequency_range(8.0f, 12.0f);
    const double coh01 = edgeWeight(coherence, 0, 1);
    const double coh02 = edgeWeight(coherence, 0, 2);
    //! [coherence_calculate]
    ok &= expect(coh01 > coh02 + 0.3, std::format("COH 0-1 {:g} > 0-2 {:g} + 0.3", coh01, coh02));

    //! [imag_coherence_calculate]
    ConnectivityNetwork imagCoherence = ImagCoherence::calculate(settings);
    imagCoherence.set_frequency_range(8.0f, 12.0f);
    const double icoh01 = std::fabs(edgeWeight(imagCoherence, 0, 1));
    //! [imag_coherence_calculate]
    ok &= expect(icoh01 > 0.2, std::format("|ImCOH| 0-1 {:g} > 0.2 (12 ms lag)", icoh01));

    //! [coherency_calculate_abs]
    // Coherency fills a network whose nodes already exist; the metric classes above wrap this.
    settings.clearIntermediateData();
    ConnectivityNetwork coherency("COHY");
    coherency.set_sampling_frequency(kSFreq);
    coherency.set_fft_size(kSamples / 2 + 1);
    coherency.set_used_freq_bins(kSamples / 2 + 1);
    for (int i = 0; i < 3; ++i) {
        coherency.add_node(positions.row(i).transpose());
    }
    Coherency::calculateAbs(coherency, settings);
    coherency.set_frequency_range(8.0f, 12.0f);
    //! [coherency_calculate_abs]
    ok &= expect(std::fabs(edgeWeight(coherency, 0, 1) - coh01) < 1e-9, "Coherency::calculateAbs equals Coherence");

    //! [phase_lag_index_calculate]
    ConnectivityNetwork pli = PhaseLagIndex::calculate(settings);
    pli.set_frequency_range(8.0f, 12.0f);
    //! [phase_lag_index_calculate]
    //! [weighted_phase_lag_index_calculate]
    ConnectivityNetwork wpli = WeightedPhaseLagIndex::calculate(settings);
    wpli.set_frequency_range(8.0f, 12.0f);
    //! [weighted_phase_lag_index_calculate]
    //! [unbiased_squared_phase_lag_index_calculate]
    ConnectivityNetwork uspli = UnbiasedSquaredPhaseLagIndex::calculate(settings);
    uspli.set_frequency_range(8.0f, 12.0f);
    //! [unbiased_squared_phase_lag_index_calculate]
    //! [debiased_squared_weighted_phase_lag_index_calculate]
    ConnectivityNetwork dswpli = DebiasedSquaredWeightedPhaseLagIndex::calculate(settings);
    dswpli.set_frequency_range(8.0f, 12.0f);
    //! [debiased_squared_weighted_phase_lag_index_calculate]
    //! [phase_locking_value_calculate]
    ConnectivityNetwork plv = PhaseLockingValue::calculate(settings);
    plv.set_frequency_range(8.0f, 12.0f);
    //! [phase_locking_value_calculate]
    for (const ConnectivityNetwork* network : {&pli, &wpli, &uspli, &dswpli, &plv}) {
        const double w01 = edgeWeight(*network, 0, 1);
        const double w02 = edgeWeight(*network, 0, 2);
        ok &= expect(w01 > w02 + 0.3,
                     std::format("{} 0-1 {:g} > 0-2 {:g} + 0.3", network->method(), w01, w02));
    }

    //! [correlation_calculate]
    ConnectivityNetwork correlation = Correlation::calculate(settings);
    const double cor01 = edgeWeight(correlation, 0, 1);
    //! [correlation_calculate]
    //! [cross_correlation_calculate]
    ConnectivityNetwork crossCorrelation = CrossCorrelation::calculate(settings);
    const double xcor01 = edgeWeight(crossCorrelation, 0, 1);
    //! [cross_correlation_calculate]
    // Zero-lag Pearson r of the model: 0.5 cos(2 pi 10 Hz 12 ms) / sqrt(0.75 * 1.0) = 0.42
    ok &= expect(std::fabs(cor01 - 0.42) < 0.05 && std::fabs(edgeWeight(correlation, 0, 2)) < 0.1,
                 std::format("COR 0-1 {:g} within 0.05 of 0.42, |0-2| < 0.1", cor01));
    ok &= expect(xcor01 > 2.0 * std::fabs(edgeWeight(crossCorrelation, 0, 2)),
                 std::format("XCOR 0-1 {:g} > 2 x |0-2|", xcor01));

    //! [mvar_model_fit]
    MatrixXd average = MatrixXd::Zero(3, kSamples);
    for (int i = 0; i < settings.size(); ++i) {
        average += settings.at(i).matData / settings.size();
    }
    MVARModel mvar;
    mvar.fit(average, 4);                                           // pass 0 to select the order by BIC
    const std::vector<MatrixXd> coefficients = mvar.coefficients(); // A_1 .. A_p
    const std::vector<MatrixXcd> transfer = mvar.transferFunction(VectorXd::LinSpaced(5, 0.0, 0.5));
    //! [mvar_model_fit]
    ok &= expect(mvar.order() == 4 && coefficients.size() == 4 && transfer.size() == 5,
                 "MVARModel stores order 4 and evaluates H(f) at 5 frequencies");
    ok &= expect(std::fabs(coefficients[kDelay - 1](1, 0)) > 0.5,
                 std::format("|A_3(1,0)| {:g} > 0.5: channel 1 depends on channel 0 three samples back", std::fabs(coefficients[kDelay - 1](1, 0))));

    //! [granger_causality_calculate]
    ConnectivityNetwork granger = GrangerCausality::calculate(settings); // edge j -> i: j Granger-causes i
    //! [granger_causality_calculate]
    //! [directed_transfer_function_calculate]
    ConnectivityNetwork dtf = DirectedTransferFunction::calculate(settings);
    //! [directed_transfer_function_calculate]
    //! [partial_directed_coherence_calculate]
    ConnectivityNetwork pdc = PartialDirectedCoherence::calculate(settings);
    //! [partial_directed_coherence_calculate]
    for (const ConnectivityNetwork* network : {&granger, &dtf, &pdc}) {
        const double forward = edgeWeight(*network, 0, 1);
        const double backward = edgeWeight(*network, 1, 0);
        ok &= expect(forward > 2.0 * backward,
                     std::format("{} 0->1 {:g} > 2 x 1->0 {:g}", network->method(), forward, backward));
    }

    //! [network_build]
    ConnectivityNetwork network("manual");
    for (int i = 0; i < 3; ++i) {
        network.add_node(positions.row(i).transpose());
    }
    network.add_edge(NetworkEdge(0, 1, MatrixXd::Constant(1, 1, 0.9))); // one weight per frequency bin
    network.add_edge(NetworkEdge(1, 2, MatrixXd::Constant(1, 1, 0.2)));
    //! [network_build]

    //! [network_threshold]
    network.set_threshold(0.5);
    const MatrixXd adjacency = network.connectivity_matrix(); // symmetric by default
    const std::size_t strongEdges = network.edge_count(EdgeSet::thresholded);
    const int hubDegree = network.degree(1);
    const int hubStrongDegree = network.degree(1, EdgeSet::thresholded);
    const double hubStrength = network.strength(1);
    network.set_visualization_info({.coloring = NetworkStyle::Coloring::fixed, // how mne_viz_qt colours the network
                                    .edge_color = Eigen::Vector4i(0, 0, 255, 255)});
    //! [network_threshold]
    ok &= expect(adjacency(1, 0) == 0.9 && adjacency(2, 1) == 0.2 && strongEdges == 1 && network.visualization_info().edge_color(2) == 255,
                 "manual network: mirrored adjacency, one edge above 0.5");
    ok &= expect(hubDegree == 2 && hubStrongDegree == 1 && std::fabs(hubStrength - 1.1) < 1e-12,
                 "node 1: degree 2, thresholded degree 1, strength 1.1");

    // The first trial: channel 1 follows channel 0, channel 2 is unrelated noise
    std::vector<double> ms(kSamples / 2);
    for (int t = 0; t < std::ssize(ms); ++t) {
        ms[t] = 1000.0 * t / kSFreq;
    }
    LinePlot traces;
    traces.setTitle("First of 20 trials, channels offset by 4");
    traces.setXLabel("Time [ms]");
    traces.setYLabel("Amplitude");
    for (int ch = 0; ch < 3; ++ch) {
        std::vector<double> values(ms.size());
        for (int t = 0; t < std::ssize(ms); ++t) {
            values[t] = settings.at(0).matData(ch, t) - 4.0 * ch;
        }
        traces.addSeries(ms, values, QStringList{"0: 10 Hz sine + noise", "1: channel 0, 12 ms later, + noise", "2: noise"}[ch]);
    }
    FigureExporter::save(traces, "trials", "Simulated data: channel 1 repeats channel 0 12 ms later with independent noise; channel 2 is independent noise.");

    // Per-bin coherence of the coupled and the uncoupled pair
    const auto spectrum = [](const ConnectivityNetwork& net, int start, int end) {
        for (const NetworkEdge& edge : net.edges()) {
            if (edge.source() == start && edge.target() == end) {
                const VectorXd w = edge.weights().col(0);
                return std::vector<double>(w.data(), w.data() + w.size());
            }
        }
        return std::vector<double>();
    };
    const std::vector<double> coherent = spectrum(coherence, 0, 1);
    const std::vector<double> independent = spectrum(coherence, 0, 2);
    std::vector<double> hz(coherent.size());
    for (int k = 0; k < std::ssize(hz); ++k) {
        hz[k] = static_cast<double>(k) * kSFreq / kSamples;
    }
    const int shown = static_cast<int>(std::count_if(hz.cbegin(), hz.cend(), [](double f) { return f <= 40.0; }));
    const auto mid = [](const std::vector<double>& v, int from, int count) {
        return std::vector<double>(v.begin() + from, v.begin() + from + count);
    };
    LinePlot coherenceSpectrum;
    coherenceSpectrum.setTitle("Coherence over 20 trials");
    coherenceSpectrum.setXLabel("Frequency [Hz]");
    coherenceSpectrum.setYLabel("Coherence");
    coherenceSpectrum.addSeries(mid(hz, 0, shown), mid(coherent, 0, shown), "channels 0-1");
    coherenceSpectrum.addSeries(mid(hz, 0, shown), mid(independent, 0, shown), "channels 0-2");
    FigureExporter::save(coherenceSpectrum, "coherence", "Coherence::calculate: the coupled pair is coherent at every frequency, since channel 1 also carries the noise of channel 0, and most of all at the 10 Hz sine; the independent pair is not.");

    // Granger causality as a source x target matrix: only 0 -> 1 stands out
    MatrixXd directed = MatrixXd::Zero(3, 3);
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            directed(i, j) = i == j ? 0.0 : std::max(0.0, edgeWeight(granger, i, j));
        }
    }
    HeatmapPlot grangerImage(directed);
    grangerImage.setColorMap("Viridis");
    grangerImage.setTitle("Granger causality, source (row) to target (column)");
    grangerImage.setXLabel("Target channel");
    grangerImage.setYLabel("Source channel");
    grangerImage.setColorbarLabel("Granger causality");
    FigureExporter::save(grangerImage, "granger", "GrangerCausality::calculate recovers the direction of the coupling: channel 0 drives channel 1.", QSize(560, 450));

    std::println("{}", ok ? "All connectivity checks passed." : "Connectivity checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
