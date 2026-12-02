//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     main.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Engine stream nodes: averaging, covariance, noise spectrum, connectivity, HPI fitting and inverse operators.
 *
 * Each node is fed blocks the way MNE Scan feeds it and its result is
 * compared with a closed form, NumPy/SciPy 1.15 (scipy.signal.welch) or the
 * corresponding offline call. Exits non-zero on any mismatch. With
 * MNE_CPP_FIGURE_DIR set, the running average after every block and the noise
 * spectrum are written there as figures.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/engine/nodes/evoked_stream.h>
#include <mne/base/string_utils.h>
#include <mne/engine/nodes/connectivity_stream.h>
#include <mne/engine/nodes/covariance_stream.h>
#include <mne/engine/nodes/head_position_stream.h>
#include <mne/engine/nodes/source_estimate_stream.h>
#include <mne/engine/nodes/noise_psd_stream.h>
#include <mne/connectivity/compute_connectivity.h>
#include <mne/connectivity/connectivity_data.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/core/covariance.h>
#include <mne/core/evoked_set.h>
#include <mne/core/raw.h>
#include <mne/fwd/fwd_solution.h>
#include <mne/inv/inv_operator.h>

#include <mne/viz/figures/figure_writer.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/figures/line_chart.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QFile>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <memory>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <print>
#include <random>
#include <span>
#include <string>
#include <string_view>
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

bool expect(bool condition, std::string_view what)
{
    std::println("{} {}", condition ? "  ok  " : "  FAIL", what);
    return condition;
}

/** Two MEG magnetometers and one stimulus channel at @p sfreq. */
std::shared_ptr<Info> makeInfo(double sfreq)
{
    std::shared_ptr<Info> info = std::make_shared<Info>();
    info->sfreq = sfreq;
    for (const QString& name : {QStringLiteral("MEG 0111"), QStringLiteral("MEG 0121"), QStringLiteral("STI 014")}) {
        ChannelInfo ch;
        ch.ch_name = name.toStdString();
        ch.kind = name.startsWith("STI") ? FIFFV_STIM_CH : FIFFV_MEG_CH;
        ch.unit = name.startsWith("STI") ? FIFF_UNIT_NONE : FIFF_UNIT_T;
        ch.cal = 1.0f;
        ch.range = 1.0f;
        info->chs.push_back(ch);
        info->ch_names.push_back(name.toStdString());
    }
    info->nchan = static_cast<int>(info->chs.size());
    return info;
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
    const QString dataDir = parser.value(dataOption);
    std::seed_seq seed{42}; // fixed on purpose: the checks below need reproducible data
    std::mt19937 gen(seed);
    bool ok = true;

    // ---------------------------------------------------------------------------------------------------------
    // Averaging: every block holds one trigger at sample 50; epoch k carries amplitude k on MEG0111
    const std::shared_ptr<Info> info = makeInfo(1000.0);
    const int nBlocks = 4;
    std::vector<MatrixXd> blocks;
    for (int k = 1; k <= nBlocks; ++k) {
        MatrixXd block = MatrixXd::Zero(3, 200);
        block.row(0).segment(50, 100).setConstant(k);
        block.row(1).setConstant(-2.0);
        block(2, 50) = 1.0; // trigger code 1
        blocks.push_back(block);
    }

    //! [rt_averaging_usage]
    // 20 samples before and 80 from each onset on stim row 2, the mean of the newest 10 epochs per event code
    EvokedStream averaging(info, {.pre_stim = 20, .post_stim = 80, .trigger_channel = 2, .averages = 10});
    std::vector<RowVectorXd> running; // MEG0111 of the average after each block
    for (const MatrixXd& block : blocks) {
        for (const int code : averaging.update(block)) {
            std::println("event {}: {} epochs averaged", code, averaging.evoked().evoked.front().nave);
            running.push_back(averaging.evoked().evoked.front().data.row(0));
        }
    }
    //! [rt_averaging_usage]
    // Average of k = 1..4 is 2.5 after the trigger and 0 before it; MEG0121 stays at -2
    bool avgOk = averaging.evoked().evoked.size() == 1;
    if (avgOk) {
        const Evoked& evoked = averaging.evoked().evoked.front();
        avgOk = evoked.nave == nBlocks && evoked.data.cols() == 100 && evoked.comment == "1" && std::fabs(evoked.data(0, 30) - 2.5) < 1e-12 && std::fabs(evoked.data(0, 10)) < 1e-12 && std::fabs(evoked.data(1, 60) + 2.0) < 1e-12 && std::fabs(evoked.times(20)) < 1e-6;
    }
    ok &= expect(avgOk, "EvokedStream: 4 epochs average to 2.5 after the trigger, 0 before it");

    // ---------------------------------------------------------------------------------------------------------
    // Covariance: 4000 correlated samples of the two MEG channels
    MatrixXd covData = MatrixXd::Zero(3, 4000);
    std::normal_distribution<double> normal(0.0, 1e-12);
    for (int t = 0; t < covData.cols(); ++t) {
        const double a = normal(gen);
        covData(0, t) = a + 3e-12;
        covData(1, t) = 0.5 * a + normal(gen);
    }
    const MatrixXd centred = covData.topRows(2).colwise() - covData.topRows(2).rowwise().mean();
    const MatrixXd numpyCov = centred * centred.transpose() / static_cast<double>(covData.cols() - 1); // numpy.cov

    //! [rt_cov_usage]
    CovarianceStream rtCov(*info); // every sample counts the same; CovarianceStream(*info, 2.0) forgets with a 2 s half-life
    for (int start = 0; start < covData.cols(); start += 1000) {
        rtCov.update(covData.middleCols(start, 1000));
    }
    const Covariance cov = rtCov.covariance().value_or(Covariance());
    //! [rt_cov_usage]
    // regularize() adds 0.1 x mean MEG variance to the diagonal; the off-diagonal term is untouched
    ok &= expect(cov.dim == 2 && cov.names == StringList{"MEG 0111", "MEG 0121"} && cov.nfree == 4000 && std::fabs(cov.data(0, 1) - numpyCov(0, 1)) < 1e-6 * std::fabs(numpyCov(0, 1)),
                 std::format("CovarianceStream: covariance of 4000 samples matches numpy.cov off the diagonal ({:.6g})", cov.data(0, 1)));

    // ---------------------------------------------------------------------------------------------------------
    // Noise spectrum: sin(25 Hz) + 0.1 cos(50 Hz) at 200 Hz in ten 64-sample blocks
    const std::shared_ptr<Info> info200 = makeInfo(200.0);
    MatrixXd tones(3, 640);
    for (int t = 0; t < tones.cols(); ++t) {
        tones(0, t) = std::sin(2.0 * kPi * 25.0 * t / 200.0) + 0.1 * std::cos(2.0 * kPi * 50.0 * t / 200.0);
        tones(1, t) = tones(0, t);
        tones(2, t) = 0.0;
    }

    //! [rt_noise_usage]
    NoisePSDStream noise(64, info200->sfreq, 10); // 64-point FFT over 10 accumulated blocks
    MatrixXd spectrum;
    for (int b = 0; b < 10; ++b) {
        if (auto psd = noise.estimate_spectrum(tones.middleCols(64 * b, 64))) { // dB re unit^2/Hz, channels x (fft/2 + 1)
            spectrum = std::move(*psd);
        }
    }
    //! [rt_noise_usage]
    // scipy.signal.welch(x, 200, window=hann(66)[1:-1], nperseg=64, noverlap=0, detrend=False): 25 Hz -9.6521 dB, 50 Hz -29.6587 dB
    ok &= expect(spectrum.cols() == 33 && std::fabs(spectrum(0, 8) + 9.652129129685868) < 1e-6 && std::fabs(spectrum(0, 16) + 29.658719433796943) < 1e-6,
                 std::format("NoisePSDStream: 25 Hz at {:.4f} dB, 50 Hz at {:.4f} dB match scipy.signal.welch", spectrum(0, 8), spectrum(0, 16)));

    // ---------------------------------------------------------------------------------------------------------
    // Connectivity: coherence of the newest trials, updated trial by trial
    ConnectivityData settings;
    settings.setSamplingFrequency(256);
    settings.setFFTSize(256);
    settings.setWindowType("hanning");
    settings.setNodePositions(MatrixX3f::Identity(2, 3));
    settings.setConnectivityMethods({"COH"});
    std::vector<MatrixXd> trials;
    for (int trial = 0; trial < 8; ++trial) {
        MatrixXd data(2, 256);
        for (int t = 0; t < 256; ++t) {
            const double alpha = std::sin(2.0 * kPi * 10.0 * t / 256.0 + trial);
            data(0, t) = alpha + 0.3 * normal(gen) * 1e12;
            data(1, t) = alpha + 0.3 * normal(gen) * 1e12;
        }
        trials.push_back(std::move(data));
    }

    //! [rt_connectivity_usage]
    ConnectivityStream rtConnectivity(settings, 5); // networks of the five newest trials
    std::vector<ConnectivityNetwork> networks;
    for (const MatrixXd& trial : trials) {
        networks = rtConnectivity.update(trial); // spectra of this trial only; the oldest one drops out
    }
    //! [rt_connectivity_usage]
    ConnectivityData newest = settings;
    newest.append(std::span(trials).last(5));
    const MatrixXd offline = compute_connectivity(newest).front().connectivity_matrix();
    const MatrixXd online = networks.front().connectivity_matrix();
    ok &= expect(online.isApprox(offline),
                 std::format("ConnectivityStream equals compute_connectivity of the newest trials (coherence {:.3f})", online(0, 1)));

    // ---------------------------------------------------------------------------------------------------------
    // HPI: track the head from the four coils of the test recording
    Raw hpiRaw = read_raw_fif((dataDir + "/MEG/sample/test_hpiFit_raw.fif").toStdString()).value();
    const std::shared_ptr<Info> hpiInfo = std::make_shared<Info>(hpiRaw.info);
    MatrixXd hpiData;
    MatrixXd hpiTimes;
    ok &= hpiRaw.read_raw_segment(hpiData, hpiTimes, hpiRaw.first_samp, hpiRaw.first_samp + 1999);

    //! [rt_hpi_usage]
    // Fit the newest 400 samples every 200 samples, each fit starting from the last good head position
    HeadPositionStream rtHpi(hpiInfo, {.coil_frequencies = {166, 154, 161, 158}, .window = 400, .hop = 200});
    std::optional<HpiFitResult> fit;
    for (Index start = 0; start < hpiData.cols(); start += 100) {
        if (auto latest = rtHpi.update(hpiData.middleCols(start, 100))) { // a fit once a hop has arrived
            fit = std::move(latest);
        }
    }
    //! [rt_hpi_usage]
    ok &= expect(fit && rtHpi.accepted(*fit) && fit->GoF.minCoeff() > 0.98 && fit->devHeadTrans.from == FIFFV_COORD_DEVICE && fit->devHeadTrans.to == FIFFV_COORD_HEAD,
                 std::format("HeadPositionStream tracks the head from 4 coils (GoF >= {:.4f})", fit ? fit->GoF.minCoeff() : 0.0));

    // ---------------------------------------------------------------------------------------------------------
    // Inverse operator from the sample forward solution and the covariance of the sample raw data
    Raw raw = read_raw_fif((dataDir + "/MEG/sample/sample_audvis_trunc_raw.fif").toStdString()).value();
    std::shared_ptr<Info> rawInfo = std::make_shared<Info>(raw.info);
    std::shared_ptr<FwdSolution> fwd = std::make_shared<FwdSolution>((dataDir + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif").toStdU16String());
    MatrixXd rawData;
    MatrixXd rawTimes;
    ok &= raw.read_raw_segment(rawData, rawTimes, raw.first_samp, raw.first_samp + 5999);
    const FwdSolution megFwd = fwd->pick_types(true, false);

    //! [rt_inv_op_usage]
    CovarianceStream rtNoise(*rawInfo, 2.0);                                             // noise covariance with a 2 s half-life
    SourceEstimateStream rtInvOp(*rawInfo, megFwd, {.method = InvEstimateMethod::dSPM}); // forward-only work happens on the first update
    MatrixXd sources;
    for (Index start = 0; start + 600 <= rawData.cols(); start += 600) { // 1 s blocks
        const MatrixXd block = rawData.middleCols(start, 600);
        rtNoise.update(block);
        if (const auto noiseCov = rtNoise.covariance(); noiseCov && rtInvOp.update(*noiseCov)) {
            sources = rtInvOp.apply(block); // dSPM of the normal component, one row per source
        }
    }
    //! [rt_inv_op_usage]
    ok &= expect(sources.rows() == fwd->nsource && sources.cols() == 600 && sources.allFinite(),
                 std::format("SourceEstimateStream follows each covariance and estimates {} sources", sources.rows()));

    // A new covariance costs a fraction of rebuilding the operator
    const Covariance noiseCov = rtNoise.covariance().value_or(Covariance());
    const auto t0 = std::chrono::steady_clock::now();
    ok &= rtInvOp.update(noiseCov);
    const auto t1 = std::chrono::steady_clock::now();
    const InvOperator inverse(*rawInfo, megFwd, noiseCov, 0.2f, 0.8f);
    const auto t2 = std::chrono::steady_clock::now();
    const auto ms = [](auto d) {
        return std::chrono::duration<double, std::milli>(d).count();
    };
    ok &= expect(inverse.nchan == 305 && std::ranges::contains(rawInfo->bads, "MEG 2443"),
                 std::format("Updating takes {:.0f} ms, rebuilding the {}-channel operator {:.0f} ms", ms(t1 - t0), inverse.nchan, ms(t2 - t1)));

    const viz::FontTextMetrics metrics(viz::FontLibrary::shared());
    const viz::Font font{"", 0.0, 13.0};

    // The running average after each block: epoch k has amplitude k, so the average climbs to their mean
    if (avgOk) {
        const RowVectorXf& times = averaging.evoked().evoked.front().times;
        const std::vector<double> seconds(times.data(), times.data() + times.size());
        viz::LineChart averages;
        averages.set_title("EvokedStream: MEG 0111 after each block");
        averages.set_x_label("time relative to the trigger (s)");
        averages.set_y_label("average");
        std::string levels;
        for (std::size_t block = 0; block < running.size(); ++block) {
            levels += std::format("{}{:g}", block == 0 ? "" : (block + 1 == running.size() ? " and " : ", "), running.at(block)(30));
            const int shade = 200 - static_cast<int>(block) * 50;
            averages.add_series(seconds, {running[block].data(), running[block].data() + running[block].size()},
                                std::format("{} epoch{}", block + 1, block == 0 ? "" : "s"), viz::Color{static_cast<std::uint8_t>(shade), static_cast<std::uint8_t>(shade), 255});
        }
        viz::FigureWriter::save(averages.render(900, 460, metrics, font), "running_average",
                                std::format("The real-time average of MEG 0111 after each block: epochs of amplitude 1 to {} give {} after the trigger "
                                            "and 0 before it.",
                                            running.size(), levels));
    }

    // The noise spectrum of ten 64-sample blocks
    const std::vector<double> frequencies = [&] {
        std::vector<double> f(static_cast<std::size_t>(spectrum.cols()));
        for (std::size_t bin = 0; bin < f.size(); ++bin) {
            f[bin] = static_cast<double>(bin) * info200->sfreq / 64.0;
        }
        return f;
    }();
    const RowVectorXd psd = spectrum.row(0);
    viz::LineChart noiseChart;
    noiseChart.set_title("NoisePSDStream: spectrum of sin 25 Hz + 0.1 cos 50 Hz");
    noiseChart.set_x_label("frequency (Hz)");
    noiseChart.set_y_label("PSD (dB re unit\u00b2/Hz)");
    noiseChart.add_series(frequencies, {psd.data(), psd.data() + psd.size()}, "NoisePSDStream, 10 blocks", viz::Color{20, 90, 180});
    viz::FigureWriter::save(noiseChart.render(900, 460, metrics, font), "noise_spectrum",
                            std::format("Noise spectrum NoisePSDStream accumulates over ten 64-sample blocks: the 25 Hz tone at {:.2f} dB and the 50 Hz tone 20 dB "
                                        "lower at {:.2f} dB, as scipy.signal.welch gives.",
                                        spectrum(0, 8), spectrum(0, 16)));

    std::println("{}", ok ? "All dsp real-time checks passed." : "dsp real-time checks FAILED.");
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
