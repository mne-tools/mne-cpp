//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_artifact_detector.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.10
 * @date     March, 2026
 * @brief    Unit tests for ArtifactDetector (ECG/EOG event detection).
 */

#include "../common/mne_test.h"
#include <mne/base/string_utils.h>
#include <Eigen/Dense>
#include <cmath>

#include <mne/dsp/artifacts/artifact_detector.h>
#include <mne/core/epochs.h>
#include <mne/dsp/peak_finder.h>
#include <mne/core/raw.h>
#include <mne/core/info.h>
#include <mne/core/channel_info.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <format>
#include <numbers>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// Helpers

static Info makeInfoWithEcgEog(int nMeg, bool hasEcg, bool hasEog)
{
    Info info;
    int idx = 0;

    // MEG channels
    for (int i = 0; i < nMeg; ++i, ++idx) {
        ChannelInfo ch;
        ch.kind = FIFFV_MEG_CH;
        ch.unit = 112; // Tesla
        info.chs.push_back(ch);
    }

    if (hasEcg) {
        ChannelInfo ch;
        ch.kind = FIFFV_ECG_CH;
        ch.ch_name = "ECG 001";
        info.chs.push_back(ch);
        ++idx;
    }

    if (hasEog) {
        ChannelInfo ch;
        ch.kind = FIFFV_EOG_CH;
        ch.ch_name = "EOG 001";
        info.chs.push_back(ch);
        ++idx;
    }

    info.nchan = static_cast<int>(info.chs.size());
    return info;
}

// Build synthetic ECG-like signal: Gaussian R-peaks at regular RR intervals
static RowVectorXd makeSyntheticEcg(int nSamp, double fs, double bpm,
                                    double peakAmplitude = 1.0,
                                    double noiseLevel = 0.05)
{
    RowVectorXd sig = RowVectorXd::Zero(nSamp);
    double rrSamples = fs * 60.0 / bpm;
    double sigma = fs * 0.02; // 20 ms wide Gaussian
    int firstPeak = static_cast<int>(rrSamples * 0.3);

    for (int peak = firstPeak; peak < nSamp; peak += static_cast<int>(rrSamples)) {
        for (int j = -static_cast<int>(3 * sigma); j <= static_cast<int>(3 * sigma); ++j) {
            int s = peak + j;
            if (s >= 0 && s < nSamp) {
                sig(s) += peakAmplitude * std::exp(-0.5 * (j * j) / (sigma * sigma));
            }
        }
    }

    // Add noise
    for (int i = 0; i < nSamp; ++i) {
        sig(i) += noiseLevel * (2.0 * rand() / RAND_MAX - 1.0) * peakAmplitude;
    }

    return sig;
}

// Build synthetic EOG-like signal: periodic blinks
static RowVectorXd makeSyntheticEog(int nSamp, double fs, double blinkRateHz,
                                    double amplitude = 200e-6,
                                    double noiseLevel = 1e-6)
{
    RowVectorXd sig = RowVectorXd::Zero(nSamp);
    double blinkPeriod = fs / blinkRateHz;
    double sigma = fs * 0.05; // 50 ms blink
    int firstBlink = static_cast<int>(blinkPeriod * 0.5);

    for (int blink = firstBlink; blink < nSamp; blink += static_cast<int>(blinkPeriod)) {
        for (int j = -static_cast<int>(3 * sigma); j <= static_cast<int>(3 * sigma); ++j) {
            int s = blink + j;
            if (s >= 0 && s < nSamp) {
                sig(s) += amplitude * std::exp(-0.5 * (j * j) / (sigma * sigma));
            }
        }
    }

    for (int i = 0; i < nSamp; ++i) {
        sig(i) += noiseLevel * (2.0 * rand() / RAND_MAX - 1.0);
    }

    return sig;
}

//=============================================================================================================

class TestDspArtifactDetector
{
public:
    //=========================================================================
    // ECG with dedicated channel
    //=========================================================================
    void ecg_detectsCorrectCount_dedicatedChannel()
    {
        const double fs = 1000.0;
        const double bpm = 70.0;
        const int nSamp = 10000; // 10 s
        const int expectedPeaks = static_cast<int>(bpm / 60.0 * (nSamp / fs));

        Info info = makeInfoWithEcgEog(0, /*hasEcg=*/true, /*hasEog=*/false);

        MatrixXd data(1, nSamp);
        data.row(0) = makeSyntheticEcg(nSamp, fs, bpm, 1.0, 0.02);

        std::vector<int> peaks = ArtifactDetector::detectEcg(data, info, fs);

        // Allow ±2 peaks tolerance
        MNE_VERIFY2(std::abs(std::ssize(peaks) - expectedPeaks) <= 2,
                    std::format("Expected ~{} peaks, got {}", expectedPeaks, peaks.size()));
    }

    void ecg_peakSpacingReasonable()
    {
        const double fs = 1000.0;
        const double bpm = 60.0; // 1 Hz → 1000 samples between peaks
        const int nSamp = 8000;

        Info info = makeInfoWithEcgEog(0, /*hasEcg=*/true, /*hasEog=*/false);

        MatrixXd data(1, nSamp);
        data.row(0) = makeSyntheticEcg(nSamp, fs, bpm, 1.0, 0.01);

        std::vector<int> peaks = ArtifactDetector::detectEcg(data, info, fs);
        MNE_VERIFY2(peaks.size() >= 2, "Need at least 2 peaks to check spacing");

        for (int i = 1; i < std::ssize(peaks); ++i) {
            int spacing = peaks[i] - peaks[i - 1];
            // Spacing should be roughly 1000 ± 200 samples
            MNE_VERIFY2(spacing > 700 && spacing < 1300,
                        std::format("Unreasonable peak spacing: {}", spacing));
        }
    }

    void ecg_noEcgChannel_fallsBackToMeg()
    {
        const double fs = 1000.0;
        const int nSamp = 5000;
        const double bpm = 65.0;

        // 5 MEG magnetometers, each carrying a scaled ECG artefact
        Info info = makeInfoWithEcgEog(5, /*hasEcg=*/false, /*hasEog=*/false);

        MatrixXd data(5, nSamp);
        RowVectorXd cardiac = makeSyntheticEcg(nSamp, fs, bpm, 1e-12, 1e-14);
        for (int i = 0; i < 5; ++i) {
            data.row(i) = cardiac * (1.0 + 0.01 * i);
        }

        // Should not crash and should detect some peaks
        std::vector<int> peaks = ArtifactDetector::detectEcg(data, info, fs);
        MNE_VERIFY2(peaks.size() > 0, "Expected some ECG peaks from MEG fallback");
    }

    void ecg_emptyChannels_returnsEmpty()
    {
        Info info;
        info.nchan = 0;
        MatrixXd data;
        std::vector<int> peaks = ArtifactDetector::detectEcg(data, info, 1000.0);
        MNE_VERIFY(peaks.empty());
    }

    //=========================================================================
    // EOG
    //=========================================================================
    void eog_detectsCorrectCount()
    {
        const double fs = 1000.0;
        const double blinkRate = 0.3; // 0.3 Hz → ~3 blinks in 10 s
        const int nSamp = 10000;
        const int expectedBlinks = static_cast<int>(blinkRate * (nSamp / fs));

        Info info = makeInfoWithEcgEog(0, /*hasEcg=*/false, /*hasEog=*/true);

        MatrixXd data(1, nSamp);
        data.row(0) = makeSyntheticEog(nSamp, fs, blinkRate, 200e-6, 1e-7);

        EOGEventParams params;
        params.dThreshold = 100e-6;
        std::vector<int> events = ArtifactDetector::detectEog(data, info, fs, params);

        MNE_VERIFY2(std::abs(std::ssize(events) - expectedBlinks) <= 1,
                    std::format("Expected ~{} blinks, got {}", expectedBlinks, events.size()));
    }

    void eog_noEogChannel_returnsEmpty()
    {
        Info info = makeInfoWithEcgEog(5, /*hasEcg=*/true, /*hasEog=*/false);
        MatrixXd data = MatrixXd::Random(6, 2000);
        std::vector<int> events = ArtifactDetector::detectEog(data, info, 1000.0);
        MNE_VERIFY(events.empty());
    }

    void eog_multipleChannels_usesLargestAmplitude()
    {
        const double fs = 1000.0;
        const int nSamp = 5000;

        Info info;
        // Two EOG channels
        for (int i = 0; i < 2; ++i) {
            ChannelInfo ch;
            ch.kind = FIFFV_EOG_CH;
            ch.ch_name = std::format("EOG{}", i + 1);
            info.chs.push_back(ch);
        }
        info.nchan = 2;

        MatrixXd data(2, nSamp);
        // Channel 0: large blinks
        data.row(0) = makeSyntheticEog(nSamp, fs, 0.5, 300e-6, 1e-7);
        // Channel 1: tiny signal
        data.row(1) = RowVectorXd::Constant(nSamp, 1e-9);

        std::vector<int> events = ArtifactDetector::detectEog(data, info, fs);

        // Must detect events from the large channel
        MNE_VERIFY2(events.size() >= 1, "Should detect blinks from the high-amplitude EOG channel");
    }

    //=========================================================================
    // MNE-Python
    //=========================================================================
    /**
     * Reference values produced by mne.preprocessing find_ecg_events / find_eog_events (mne 1.11), ev[:, 0]:
     *   sf = 250.0; t = np.arange(3000) / sf
     *   beat = sum(np.exp(-((t - c) ** 2) / (2 * 0.012 ** 2)) for c in np.arange(0.31, 12, 0.83))
     *   ecg = 1e-3 * beat + 1e-4 * np.sin(2 pi 0.3 t) + 2e-5 * np.sin(2 pi 50 t)
     *   blink = sum(np.exp(-((t - c) ** 2) / (2 * 0.06 ** 2)) for c in (1.7, 5.2, 9.9))
     *   eog1 = 2e-4 * blink + 1e-5 * np.sin(2 pi 0.2 t); eog2 = -0.3e-4 * blink + 3e-6 * np.cos(2 pi 3 t)
     *   mag k = 1e-12 * beat * (1 + 0.1 k) + 1e-13 * np.sin(2 pi (0.5 + k) t), k = 0..2
     *   channels M1 M2 M3 (mag), ECG, EOG1, EOG2
     */
    void eventsMatchMnePython_data()
    {
        mne::test::add_column<std::string>("call");
        mne::test::add_column<std::vector<int>>("expected");
        const std::vector<int> beats{78, 285, 492, 700, 907, 1115, 1323, 1530, 1738, 1945, 2152, 2360, 2568, 2775};
        mne::test::new_row("find_ecg_events") << "ecg" << beats;
        mne::test::new_row("find_ecg_events, no ECG channel") << "ecg-mag" << beats;
        mne::test::new_row("find_ecg_events(qrs_threshold=0.6, tstart=1)") << "ecg-0.6-t1" << std::vector<int>(beats.begin() + 1, beats.end());
        mne::test::new_row("find_eog_events") << "eog" << std::vector<int>{214, 425, 632, 1300, 1508, 2475, 2683};
        // mne.preprocessing.ica_find_ecg_events(raw, 3 * ecg / ecg.std()) and
        // ica_find_eog_events(raw, eog2 / eog2.std()): the same detectors run on a single
        // ICA source time course.
        mne::test::new_row("ica_find_ecg_events") << "ica-ecg" << beats;
        mne::test::new_row("ica_find_eog_events") << "ica-eog" << std::vector<int>{209, 426, 625, 1299, 2291, 2473, 2960};
    }

    void eventsMatchMnePython()
    {
        MNE_FETCH(std::string, call);
        MNE_FETCH(std::vector<int>, expected);

        const double sf = 250.0;
        const int n = 3000;
        MatrixXd data(6, n);
        for (int i = 0; i < n; ++i) {
            const double t = i / sf;
            double beat = 0.0;
            for (int j = 0; 0.31 + 0.83 * j < 12.0; ++j) {
                const double c = 0.31 + 0.83 * j;
                beat += std::exp(-(t - c) * (t - c) / (2 * 0.012 * 0.012));
            }
            double blink = 0.0;
            for (double c : {1.7, 5.2, 9.9})
                blink += std::exp(-(t - c) * (t - c) / (2 * 0.06 * 0.06));
            for (int k = 0; k < 3; ++k)
                data(k, i) = 1e-12 * beat * (1 + 0.1 * k) + 1e-13 * std::sin(2 * std::numbers::pi * (0.5 + k) * t);
            data(3, i) = 1e-3 * beat + 1e-4 * std::sin(2 * std::numbers::pi * 0.3 * t) + 2e-5 * std::sin(2 * std::numbers::pi * 50 * t);
            data(4, i) = 2e-4 * blink + 1e-5 * std::sin(2 * std::numbers::pi * 0.2 * t);
            data(5, i) = -0.3e-4 * blink + 3e-6 * std::cos(2 * std::numbers::pi * 3 * t);
        }
        Info info;
        const mne::StringList names{"M1", "M2", "M3", "ECG", "EOG1", "EOG2"};
        const int kinds[] = {FIFFV_MEG_CH, FIFFV_MEG_CH, FIFFV_MEG_CH, FIFFV_ECG_CH, FIFFV_EOG_CH, FIFFV_EOG_CH};
        for (int k = 0; k < 6; ++k) {
            ChannelInfo ch;
            ch.kind = kinds[k];
            ch.unit = k < 3 ? FIFF_UNIT_T : FIFF_UNIT_V;
            ch.ch_name = names[k];
            info.chs.push_back(ch);
            info.ch_names.push_back(names[k]);
        }
        info.nchan = 6;

        std::vector<int> got;
        if (call.starts_with("ica-")) {
            // One ICA source, unit-free, carried as the only ECG / EOG channel.
            const bool ecg = call == "ica-ecg";
            const RowVectorXd row = data.row(ecg ? 3 : 5);
            const double mean = row.mean();
            const double std = std::sqrt((row.array() - mean).square().mean());
            const MatrixXd source = (ecg ? 3.0 : 1.0) * row / std;
            Info srcInfo;
            ChannelInfo ch;
            ch.kind = ecg ? FIFFV_ECG_CH : FIFFV_EOG_CH;
            ch.ch_name = "ICA000";
            srcInfo.chs.push_back(ch);
            srcInfo.ch_names.push_back(ch.ch_name);
            srcInfo.nchan = 1;
            got = ecg ? ArtifactDetector::detectEcg(source, srcInfo, sf) : ArtifactDetector::detectEog(source, srcInfo, sf);
        } else if (call == "eog") {
            got = ArtifactDetector::detectEog(data, info, sf);
        } else {
            ECGEventParams params;
            if (call == "ecg-mag")
                info.bads.push_back("ECG");
            if (call == "ecg-0.6-t1") {
                params.dQrsThreshold = 0.6;
                params.dTStart = 1.0;
            }
            got = ArtifactDetector::detectEcg(data, info, sf, params);
        }
        MNE_COMPARE(got, expected);
    }

    /**
     * Reference values produced by mne.preprocessing.create_ecg_epochs(raw) and
     * create_eog_epochs(raw) (mne 1.11) on sample_audvis_trunc_raw.fif: events found with
     * the 8-16 Hz (ECG) / 1-10 Hz (EOG) band, unfiltered epochs -0.5 ... 0.5 s, no baseline,
     * proj=False, all channels. Values: events - first_samp, d[0,0,0], d[-1,315,10] and the
     * norm of the 306 MEG channels over all epochs.
     */
    void createEpochsMatchesMnePython_data()
    {
        mne::test::add_column<bool>("ecg");
        mne::test::add_column<std::vector<int>>("events");
        mne::test::add_column<double>("first");
        mne::test::add_column<double>("last");
        mne::test::add_column<double>("norm");
        mne::test::new_row("create_ecg_epochs")
            << true
            << std::vector<int>{241, 565, 876, 1173, 1464, 1754, 2060, 2379, 2697, 2976,
                                3237, 3531, 3845, 4162, 4465, 4745, 5033, 5333, 5644}
            << -1.3815251612128687e-11 << -1.2947442008022763e-05 << 1.6958172764998978e-08;
        mne::test::new_row("create_eog_epochs")
            << false << std::vector<int>{150, 693, 1101, 4341}
            << -2.5871327003921903e-12 << -1.3443886904357166e-05 << 7.818268513858307e-09;
    }

    void createEpochsMatchesMnePython()
    {
        MNE_FETCH(bool, ecg);
        MNE_FETCH(std::vector<int>, events);
        MNE_FETCH(double, first);
        MNE_FETCH(double, last);
        MNE_FETCH(double, norm);

        const Raw raw = read_raw_fif(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif").value();
        MatrixXd data;
        MatrixXd times;
        MNE_VERIFY(raw.read_raw_segment(data, times));
        const double sf = raw.info.sfreq;

        std::vector<int> found;
        if (ecg) {
            ECGEventParams params;
            params.dFilterLow = 8.0;
            params.dFilterHigh = 16.0;
            found = ArtifactDetector::detectEcg(data, raw.info, sf, params);
        } else {
            found = ArtifactDetector::detectEog(data, raw.info, sf);
        }
        MNE_COMPARE(found, events);

        const std::vector<mne::EpochData> epochs = ecg ? create_ecg_epochs(data, raw.info, sf) : create_eog_epochs(data, raw.info, sf);
        std::vector<int> locked;
        for (const mne::EpochData& epoch : epochs) {
            locked.push_back(epoch.eventSample);
        }
        MNE_COMPARE(locked, events);
        MNE_COMPARE(epochs.size(), events.size());
        MNE_COMPARE(epochs.front().data.cols(), 301);
        double sumSq = 0.0;
        for (const mne::EpochData& e : epochs) {
            sumSq += e.data.topRows(306).squaredNorm();
        }
        MNE_VERIFY(std::abs(epochs.front().data(0, 0) / first - 1.0) < 1e-5);
        MNE_VERIFY(std::abs(epochs.back().data(315, 10) / last - 1.0) < 1e-5);
        MNE_VERIFY(std::abs(std::sqrt(sumSq) / norm - 1.0) < 1e-5);
    }

    /**
     * Reference values produced by mne.preprocessing.compute_proj_ecg(raw) and compute_proj_eog(raw)
     * (mne 1.11, defaults) on sample_audvis_trunc_raw.fif: the 4 raw projectors, then 6 new ones;
     * per new vector its peak channel, |peak| and |value on the first good channel of its type|.
     * The default reject=dict(grad=2000e-13, mag=3000e-15, eeg=50e-6, eog=250e-6) drops 3 of the 19 ECG epochs
     * (EEG peak-to-peak above 50 uV after the 1-35 Hz filter) and none of the 4 EOG epochs.
     */
    void computeProjMatchesMnePython_data()
    {
        mne::test::add_column<bool>("ecg");
        mne::test::add_column<mne::StringList>("descs");
        mne::test::add_column<mne::StringList>("peakNames");
        mne::test::add_column<std::vector<double>>("peaks");
        mne::test::add_column<std::vector<double>>("firsts");
        mne::test::new_row("compute_proj_ecg")
            << true
            << mne::StringList{"ECG-planar--0.200-0.400-PCA-01", "ECG-planar--0.200-0.400-PCA-02", "ECG-axial--0.200-0.400-PCA-01",
                               "ECG-axial--0.200-0.400-PCA-02", "ECG-eeg--0.200-0.400-PCA-01", "ECG-eeg--0.200-0.400-PCA-02"}
            << mne::StringList{"MEG 1543", "MEG 2633", "MEG 1421", "MEG 0141", "EEG 060", "EEG 025"}
            << std::vector<double>{0.281545912757, 0.266788746628, 0.231979671787, 0.301705966595, 0.340774996661, 0.276117937836}
            << std::vector<double>{0.203103363544, 0.034542598547, 0.206813937719, 0.232590910787, 0.133138449380, 0.063506597434};
        mne::test::new_row("compute_proj_eog")
            << false
            << mne::StringList{"EOG-planar--0.200-0.200-PCA-01", "EOG-planar--0.200-0.200-PCA-02", "EOG-axial--0.200-0.200-PCA-01",
                               "EOG-axial--0.200-0.200-PCA-02", "EOG-eeg--0.200-0.200-PCA-01", "EOG-eeg--0.200-0.200-PCA-02"}
            << mne::StringList{"MEG 1213", "MEG 1343", "MEG 1411", "MEG 0131", "EEG 003", "EEG 008"}
            << std::vector<double>{0.251003998071, 0.253609714403, 0.445297024774, 0.221558125316, 0.407336078089, 0.316956161377}
            << std::vector<double>{0.057684354300, 0.064471629014, 0.134466543273, 0.147941636199, 0.365897453455, 0.034841135380};
    }

    void computeProjMatchesMnePython()
    {
        MNE_FETCH(bool, ecg);
        MNE_FETCH(mne::StringList, descs);
        MNE_FETCH(mne::StringList, peakNames);
        MNE_FETCH(std::vector<double>, peaks);
        MNE_FETCH(std::vector<double>, firsts);

        const Raw raw = read_raw_fif(mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif").value();
        MatrixXd data;
        MatrixXd times;
        MNE_VERIFY(raw.read_raw_segment(data, times));

        const std::vector<Projection> projs = ecg ? ArtifactDetector::computeProjEcg(data, raw.info, raw.info.sfreq)
                                                  : ArtifactDetector::computeProjEog(data, raw.info, raw.info.sfreq);
        MNE_COMPARE(projs.size(), 10);
        for (int i = 0; i < 4; ++i) {
            MNE_COMPARE(projs[i].desc, raw.info.projs[i].desc);
        }
        const mne::StringList firstNames{"MEG 0113", "MEG 0113", "MEG 0111", "MEG 0111", "EEG 001", "EEG 001"};
        for (int i = 0; i < 6; ++i) {
            const Projection& p = projs[4 + i];
            MNE_COMPARE(p.desc, descs[i]);
            const RowVectorXd v = p.data.data.row(0);
            Index peakIdx = 0;
            const double peak = v.cwiseAbs().maxCoeff(&peakIdx);
            MNE_COMPARE(p.data.col_names.at(static_cast<int>(peakIdx)), peakNames[i]);
            MNE_VERIFY2(std::abs(peak / peaks[i] - 1.0) < 1e-5, std::format("{} peak {:.12g}", p.desc, peak));
            const double first = std::fabs(v(mne::index_of(p.data.col_names, firstNames[i])));
            MNE_VERIFY2(std::abs(first / firsts[i] - 1.0) < 1e-4, std::format("{} first {:.12g}", p.desc, first));
        }
    }

    /** Reference values produced by mne.preprocessing.peak_finder (mne 1.11) on x below, default and (1.5, -1). */
    void peakFinderMatchesMnePython()
    {
        const VectorXd x = (VectorXd(14) << 0, 1, 3, 2, 2, 5, 1, 0, 4, 4, 1, 0, 2.5, 0.0).finished();
        const std::vector<std::pair<int, double>> maxima = peak_finder_mne(x);
        MNE_COMPARE(maxima, (std::vector<std::pair<int, double>>{{5, 5.0}, {8, 4.0}, {12, 2.5}}));
        const std::vector<std::pair<int, double>> minima = peak_finder_mne(x, 1.5, -1);
        MNE_COMPARE(minima, (std::vector<std::pair<int, double>>{{0, 0.0}, {7, 0.0}, {11, 0.0}, {13, 0.0}}));
    }
};

MNE_TEST_MAIN(TestDspArtifactDetector, MNE_TEST(ecg_detectsCorrectCount_dedicatedChannel), MNE_TEST(ecg_peakSpacingReasonable), MNE_TEST(ecg_noEcgChannel_fallsBackToMeg), MNE_TEST(ecg_emptyChannels_returnsEmpty), MNE_TEST(eog_detectsCorrectCount), MNE_TEST(eog_noEogChannel_returnsEmpty), MNE_TEST(eog_multipleChannels_usesLargestAmplitude), MNE_TEST_DATA(eventsMatchMnePython), MNE_TEST_DATA(createEpochsMatchesMnePython), MNE_TEST_DATA(computeProjMatchesMnePython), MNE_TEST(peakFinderMatchesMnePython))
