// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include "../common/mne_test.h"
#include <Eigen/Dense>
#include <mne/connectivity/compute_connectivity.h>
#include <mne/connectivity/connectivity_data.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/base/error.h>
#include <mne/core/info.h>
#include <mne/core/position_set.h>
#include <mne/core/transform.h>
#include <mne/connectivity/network/connectivity_network.h>
#include <mne/connectivity/metrics/correlation.h>
#include <mne/connectivity/metrics/coherence.h>
#include <mne/connectivity/metrics/debiased_squared_weighted_phase_lag_index.h>
#include <mne/connectivity/metrics/mvar_model.h>
#include <mne/connectivity/metrics/weighted_phase_lag_index.h>

#include <algorithm>
#include <cmath>
#include <format>
#include <string_view>
#include <random>
#include <numbers>
#include <vector>
#include <string>
#include <utility>

using namespace mne;
using namespace Eigen;

class TestConnectivityMetrics
{
public:
    void testConnectivitySettingsCtor()
    {
        ConnectivityData settings;
        MNE_VERIFY(settings.empty());
        MNE_COMPARE(settings.size(), 0);
    }

    void testConnectivitySettingsAppendMatrix()
    {
        ConnectivityData settings;
        // 4 channels, 100 samples
        MatrixXd trial = MatrixXd::Random(4, 100);
        settings.append(trial);
        MNE_COMPARE(settings.size(), 1);
        MNE_VERIFY(!settings.empty());
    }

    void testConnectivitySettingsAppendList()
    {
        ConnectivityData settings;
        std::vector<MatrixXd> trials;
        trials.push_back(MatrixXd::Random(4, 100));
        trials.push_back(MatrixXd::Random(4, 100));
        settings.append(trials);
        MNE_COMPARE(settings.size(), 2);
    }

    void testConnectivitySettingsSFreq()
    {
        ConnectivityData settings;
        settings.setSamplingFrequency(1000);
        MNE_COMPARE(settings.getSamplingFrequency(), 1000);
    }

    void testConnectivitySettingsFFTSize()
    {
        ConnectivityData settings;
        settings.setFFTSize(256);
        MNE_COMPARE(settings.getFFTSize(), 256);
        settings.setFFTSize(0);
        MNE_COMPARE(settings.getFFTSize(), 256);
        // The frequency resolution (1000 Hz / 256) is kept when the sampling frequency changes
        settings.setSamplingFrequency(1000);
        settings.setSamplingFrequency(500);
        MNE_COMPARE(settings.getFFTSize(), 128);
    }

    void testConnectivitySettingsWindowType()
    {
        ConnectivityData settings;
        settings.setWindowType("hanning");
        MNE_COMPARE(settings.getWindowType(), std::string("hanning"));
    }

    void testConnectivitySettingsMethods()
    {
        ConnectivityData settings;
        settings.setConnectivityMethods({"COR", "XCOR"});
        MNE_COMPARE(settings.getConnectivityMethods().size(), std::size_t(2));
        MNE_COMPARE(settings.getConnectivityMethods().at(0), std::string("COR"));
    }

    void testConnectivitySettingsNodePositions()
    {
        ConnectivityData settings;
        MatrixX3f pos(4, 3);
        pos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(pos, FIFFV_COORD_HEAD));
        MNE_COMPARE(settings.getNodePositions().size(), 4);

        // From the picked channels of a recording, in head coordinates: an EEG electrode at its position, an MEG
        // sensor moved from the device with the device to head transform, other channels at the origin
        mne::Info info;
        const std::vector<int> kinds{FIFFV_STIM_CH, FIFFV_EEG_CH, FIFFV_MEG_CH};
        const std::vector<int> frames{FIFFV_COORD_UNKNOWN, FIFFV_COORD_HEAD, FIFFV_COORD_DEVICE};
        for (int k = 0; k < static_cast<int>(kinds.size()); ++k) {
            mne::ChannelInfo ch;
            ch.kind = kinds[k];
            ch.coord_frame = frames[k];
            ch.ch_name = std::format("CH {}", k);
            ch.chpos.r0 = Vector3f(k + 1.0f, 2.0f * k, -1.0f);
            info.chs.push_back(ch);
        }
        // Without a device to head transform the MEG sensor cannot be placed, and the positions stay as they were
        const auto noTransform = settings.setNodePositions(info, RowVector3i(1, 0, 2));
        MNE_VERIFY(!noTransform && std::string_view(noTransform.error().what()).starts_with("[placement/missing-transform]"));
        MNE_COMPARE(settings.getNodePositions().size(), 4);
        info.dev_head_t = mne::Transform(FIFFV_COORD_DEVICE, FIFFV_COORD_HEAD, Matrix3f::Identity(), Vector3f(0.0f, 0.0f, 0.5f));
        MNE_VERIFY(settings.setNodePositions(info, RowVector3i(1, 0, 2)).has_value());
        MatrixX3f expected(3, 3);
        expected << 2, 2, -1, 0, 0, 0, 3, 4, -0.5f;
        MNE_COMPARE(settings.getNodePositions().rr(), expected);
        MNE_COMPARE(settings.getNodePositions().frame(), FIFFV_COORD_HEAD);

        // An electrode in MRI coordinates is not taken for one in head coordinates
        info.chs[1].coord_frame = FIFFV_COORD_MRI;
        const auto inMri = settings.setNodePositions(info, RowVector3i(1, 0, 2));
        MNE_VERIFY(!inMri && std::string_view(inMri.error().what()).starts_with("[placement/frame-mismatch]"));
    }

    void testConnectivitySettingsClearAll()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 100));
        settings.clearAllData();
        MNE_COMPARE(settings.size(), 0);
    }

    void testConnectivitySettingsClearIntermediate()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 100));
        settings.clearIntermediateData();
        // Data should still exist but intermediate cleared
        MNE_COMPARE(settings.size(), 1);
    }

    void testConnectivitySettingsRemoveFirst()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 100));
        settings.append(MatrixXd::Random(4, 100));
        settings.append(MatrixXd::Random(4, 100));
        settings.removeFirst(1);
        MNE_COMPARE(settings.size(), 2);
    }

    void testConnectivitySettingsRemoveLast()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 100));
        settings.append(MatrixXd::Random(4, 100));
        settings.removeLast(1);
        MNE_COMPARE(settings.size(), 1);

        // Removing trials takes their spectra out of the running sums; sums of another length are left alone
        const auto trial = [](double v) {
            ConnectivityData::IntermediateTrialData t;
            t.matData = MatrixXd::Zero(2, 4);
            t.matPsd = MatrixXd::Constant(2, 3, v);
            for (int i = 0; i < 2; ++i) {
                t.vecPairCsd.push_back({i, MatrixXcd::Constant(2, 3, v)});
                t.vecPairCsdNormalized.push_back({i, MatrixXcd::Constant(2, 3, v)});
                t.vecPairCsdImagSign.push_back({i, MatrixXd::Constant(2, 3, v)});
                t.vecPairCsdImagAbs.push_back({i, MatrixXd::Constant(2, 3, v)});
                t.vecPairCsdImagSqrd.push_back({i, MatrixXd::Constant(2, 3, v)});
            }
            return t;
        };
        ConnectivityData sums;
        for (const double v : {1.0, 2.0, 4.0})
            sums.append(trial(v));
        ConnectivityData::IntermediateSumData& sum = sums.getIntermediateSumData();
        const ConnectivityData::IntermediateTrialData total = trial(7.0);
        sum.matPsdSum = total.matPsd;
        sum.vecPairCsdSum = total.vecPairCsd;
        sum.vecPairCsdNormalizedSum = total.vecPairCsdNormalized;
        sum.vecPairCsdImagSignSum = total.vecPairCsdImagSign;
        sum.vecPairCsdImagAbsSum = total.vecPairCsdImagAbs;
        sum.vecPairCsdImagSqrdSum = {total.vecPairCsdImagSqrd.front()};
        sums.removeFirst(1);
        sums.removeLast(1);
        MNE_COMPARE(sums.size(), 1);
        MNE_COMPARE(sum.matPsdSum(1, 2), 2.0);
        MNE_COMPARE(sum.vecPairCsdSum[1].second(0, 0), std::complex<double>(2.0, 0.0));
        MNE_COMPARE(sum.vecPairCsdNormalizedSum[0].second(1, 1), std::complex<double>(2.0, 0.0));
        MNE_COMPARE(sum.vecPairCsdImagSignSum[1].second(0, 2), 2.0);
        MNE_COMPARE(sum.vecPairCsdImagAbsSum[0].second(1, 0), 2.0);
        MNE_COMPARE(sum.vecPairCsdImagSqrdSum[0].second(0, 0), 7.0);

        // More trials than stored, or none at all, removes nothing
        sums.removeFirst(2);
        sums.removeLast(2);
        MNE_COMPARE(sums.size(), 1);
        sums.clearAllData();
        sums.removeFirst(1);
        sums.removeLast(1);
        MNE_VERIFY(sums.empty());
    }

    void testMVARModel()
    {
        // A two-channel AR(1) process where channel 0 drives channel 1
        Matrix2d coeff;
        coeff << 0.5, 0.0, 0.4, 0.3;
        std::seed_seq seed{7};
        std::mt19937 rng(seed);
        std::normal_distribution<double> noise;
        MatrixXd data = MatrixXd::Zero(2, 4000);
        for (int t = 1; t < data.cols(); ++t)
            data.col(t) = coeff * data.col(t - 1) + Vector2d(noise(rng), noise(rng));
        MVARModel model;
        model.fit(data);
        MNE_COMPARE(model.order(), 1);
        MNE_VERIFY((model.coefficients()[0] - coeff).cwiseAbs().maxCoeff() < 0.05);
        MNE_VERIFY((model.noiseCov() - Matrix2d::Identity()).cwiseAbs().maxCoeff() < 0.1);

        // Too few samples for the order leaves no model, whose transfer function is the identity
        model.fit(data.leftCols(3), 5);
        MNE_COMPARE(model.order(), 0);
        MNE_VERIFY(model.coefficients().empty());
        const std::vector<MatrixXcd> h = model.transferFunction(Vector2d(0.1, 0.2));
        MNE_COMPARE(h.size(), 2);
        MNE_VERIFY(h[1].isIdentity());

        // Too short or flat data to compare orders falls back to order one
        model.fit(data.leftCols(3));
        MNE_COMPARE(model.order(), 1);
        model.fit(MatrixXd::Ones(2, 50));
        MNE_COMPARE(model.order(), 1);
    }

    void testCalculateCorrelation()
    {
        ConnectivityData settings;
        // Create synthetic data: 4 channels, 200 samples, 2 trials
        settings.append(MatrixXd::Random(4, 200));
        settings.append(MatrixXd::Random(4, 200));
        settings.setSamplingFrequency(1000);
        settings.setFFTSize(256);
        settings.setWindowType("hanning");

        settings.setConnectivityMethods({"COR"});

        MatrixX3f nodePos(4, 3);
        nodePos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(nodePos, FIFFV_COORD_HEAD));

        std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
        MNE_COMPARE(networks.size(), 1);

        // Trial-averaged Pearson r, as numpy.corrcoef per trial then mean
        MatrixXd expected = MatrixXd::Zero(4, 4);
        for (int t = 0; t < settings.size(); ++t) {
            const MatrixXd c = settings.at(t).matData.colwise() - settings.at(t).matData.rowwise().mean();
            const VectorXd n = c.rowwise().norm();
            expected += (c * c.transpose()).cwiseQuotient(n * n.transpose()) / settings.size();
        }
        const MatrixXd actual = networks.front().connectivity_matrix(EdgeSet::full, false);
        for (int i = 0; i < 4; ++i) {
            for (int j = i + 1; j < 4; ++j) {
                MNE_VERIFY2(std::abs(actual(i, j) - expected(i, j)) < 1e-12,
                            std::format("COR({},{}) {} vs {}", i, j, actual(i, j), expected(i, j)));
            }
        }
    }

    void testCalculateCrossCorrelation()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 200));
        settings.append(MatrixXd::Random(4, 200));
        settings.setSamplingFrequency(1000);
        settings.setFFTSize(256);
        settings.setWindowType("hanning");

        settings.setConnectivityMethods({"XCOR"});

        MatrixX3f nodePos(4, 3);
        nodePos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(nodePos, FIFFV_COORD_HEAD));

        std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
        MNE_COMPARE(networks.size(), 1);

        // The peak over every lag of |sum_t x[t + tau] y[t]| / (|x| |y|) of the demeaned rows (scipy.signal.correlate
        // "full"), the mean over the trials
        MatrixXd expected = MatrixXd::Zero(4, 4);
        for (int t = 0; t < settings.size(); ++t) {
            const MatrixXd c = settings.at(t).matData.colwise() - settings.at(t).matData.rowwise().mean();
            const Eigen::Index n = c.cols();
            for (int i = 0; i < 4; ++i) {
                for (int j = 0; j < 4; ++j) {
                    double peak = 0.0;
                    for (Eigen::Index lag = -(n - 1); lag < n; ++lag) {
                        double sum = 0.0;
                        for (Eigen::Index k = std::max<Eigen::Index>(0, -lag); k < std::min<Eigen::Index>(n, n - lag); ++k) {
                            sum += c(i, k + lag) * c(j, k);
                        }
                        peak = std::max(peak, std::abs(sum));
                    }
                    expected(i, j) += peak / (c.row(i).norm() * c.row(j).norm()) / settings.size();
                }
            }
        }
        const MatrixXd actual = networks.front().connectivity_matrix(EdgeSet::full, false);
        for (int i = 0; i < 4; ++i) {
            for (int j = i + 1; j < 4; ++j) {
                MNE_VERIFY2(std::abs(actual(i, j) - expected(i, j)) < 1e-12, std::format("XCOR({},{}) {} vs {}", i, j, actual(i, j), expected(i, j)));
            }
        }
        // A delayed and inverted copy is found at its lag
        ConnectivityData delayed;
        MatrixXd pair = MatrixXd::Zero(2, 200);
        pair.row(0) = RowVectorXd::Random(200);
        pair.row(1).tail(190) = -pair.row(0).head(190);
        delayed.append(pair);
        delayed.append(pair);
        delayed.setConnectivityMethods({"XCOR"});
        const double copy = compute_connectivity(delayed).front().connectivity_matrix()(0, 1);
        MNE_VERIFY2(copy > 0.9 && copy <= 1.0, std::format("XCOR of a delayed inverted copy {}", copy));
    }

    void testCalculateCoherence()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 200));
        settings.setSamplingFrequency(1000);
        settings.setFFTSize(128);
        settings.setWindowType("hanning");

        settings.setConnectivityMethods({"COH"});

        MatrixX3f nodePos(4, 3);
        nodePos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(nodePos, FIFFV_COORD_HEAD));

        std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
        MNE_COMPARE(networks.size(), 1);
    }

    void testCalculateImagCoherence()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 200));
        settings.setSamplingFrequency(1000);
        settings.setFFTSize(128);
        settings.setWindowType("hanning");

        settings.setConnectivityMethods({"IMAGCOH"});

        MatrixX3f nodePos(4, 3);
        nodePos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(nodePos, FIFFV_COORD_HEAD));

        std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
        MNE_COMPARE(networks.size(), 1);
    }

    void testCalculatePLI()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 200));
        settings.setSamplingFrequency(1000);
        settings.setFFTSize(128);
        settings.setWindowType("hanning");

        settings.setConnectivityMethods({"PLI"});

        MatrixX3f nodePos(4, 3);
        nodePos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(nodePos, FIFFV_COORD_HEAD));

        std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
        MNE_COMPARE(networks.size(), 1);
    }

    void testCalculatePLV()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 200));
        settings.setSamplingFrequency(1000);
        settings.setFFTSize(128);
        settings.setWindowType("hanning");

        settings.setConnectivityMethods({"PLV"});

        MatrixX3f nodePos(4, 3);
        nodePos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(nodePos, FIFFV_COORD_HEAD));

        std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
        MNE_COMPARE(networks.size(), 1);
    }

    void testCalculateWPLI()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 200));
        settings.setSamplingFrequency(1000);
        settings.setFFTSize(128);
        settings.setWindowType("hanning");

        settings.setConnectivityMethods({"WPLI"});

        MatrixX3f nodePos(4, 3);
        nodePos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(nodePos, FIFFV_COORD_HEAD));

        std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
        MNE_COMPARE(networks.size(), 1);
    }

    void testCalculateUSPLI()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 200));
        settings.setSamplingFrequency(1000);
        settings.setFFTSize(128);
        settings.setWindowType("hanning");

        settings.setConnectivityMethods({"USPLI"});

        MatrixX3f nodePos(4, 3);
        nodePos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(nodePos, FIFFV_COORD_HEAD));

        std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
        MNE_COMPARE(networks.size(), 1);
    }

    void testCalculateDSWPLI()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 200));
        settings.setSamplingFrequency(1000);
        settings.setFFTSize(128);
        settings.setWindowType("hanning");

        settings.setConnectivityMethods({"DSWPLI"});

        MatrixX3f nodePos(4, 3);
        nodePos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(nodePos, FIFFV_COORD_HEAD));

        std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
        MNE_COMPARE(networks.size(), 1);
    }

    void testCalculateMultipleMethods()
    {
        ConnectivityData settings;
        settings.append(MatrixXd::Random(4, 200));
        settings.setSamplingFrequency(1000);
        settings.setFFTSize(128);
        settings.setWindowType("hanning");

        settings.setConnectivityMethods({"COR", "COH", "PLI"});

        MatrixX3f nodePos(4, 3);
        nodePos << 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1;
        settings.setNodePositions(PositionSet(nodePos, FIFFV_COORD_HEAD));

        std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
        MNE_COMPARE(networks.size(), 3);
    }

    void testDebiasedWpliFindsALaggedPairAndAccumulatesTrials()
    {
        // Two channels share a 10 Hz rhythm a quarter cycle apart (random phase per trial), a third is noise.
        // nfft > signal length takes the zero-padded path; the band covers the 10 Hz bins of a 256-point FFT.
        const double sfreq = 100.0;
        std::seed_seq seed{3};
        std::mt19937 rng(seed);
        std::normal_distribution<double> noise(0.0, 0.1);
        std::uniform_real_distribution<double> phase(0.0, 2.0 * std::numbers::pi);
        std::vector<MatrixXd> trials;
        for (int t = 0; t < 20; ++t) {
            const double phi = phase(rng);
            MatrixXd trial(3, 200);
            for (int k = 0; k < 200; ++k) {
                const double w = 2.0 * std::numbers::pi * 10.0 * k / sfreq;
                trial(0, k) = std::sin(w + phi) + noise(rng);
                trial(1, k) = std::sin(w + phi - std::numbers::pi / 2.0) + noise(rng);
                trial(2, k) = noise(rng);
            }
            trials.push_back(trial);
        }
        const auto settingsFor = [sfreq](std::span<const MatrixXd> data, bool keep) {
            ConnectivityData settings;
            settings.setSamplingFrequency(static_cast<int>(sfreq));
            settings.setFFTSize(256);
            settings.setWindowType("hanning");
            settings.set_frequency_bins(24, 4);
            settings.set_keep_trial_data(keep);
            settings.append(data);
            return settings;
        };
        ConnectivityData all = settingsFor(trials, false);
        const MatrixXd fresh = DebiasedSquaredWeightedPhaseLagIndex::calculate(all).connectivity_matrix();

        // Kept per-trial spectra let an appended trial give what computing all at once gives
        ConnectivityData growing = settingsFor(std::span(trials).first(19), true);
        DebiasedSquaredWeightedPhaseLagIndex::calculate(growing);
        growing.append(trials.back());
        const MatrixXd accumulated = DebiasedSquaredWeightedPhaseLagIndex::calculate(growing).connectivity_matrix();

        // Coherence finds the cross-spectra a phase-lag metric kept and still computes the spectra
        ConnectivityData shared = settingsFor(trials, true);
        WeightedPhaseLagIndex::calculate(shared);
        const MatrixXd coherence = Coherence::calculate(shared).connectivity_matrix();
        ConnectivityData alone = settingsFor(trials, false);
        MNE_VERIFY((coherence - Coherence::calculate(alone).connectivity_matrix()).cwiseAbs().maxCoeff() < 1e-12);

        // Another analysis of the whole spectrum leaves the band of the first untouched
        ConnectivityData wide = settingsFor(trials, false);
        wide.set_frequency_bins(-1, -1);
        MNE_COMPARE(DebiasedSquaredWeightedPhaseLagIndex::calculate(wide).used_freq_bins(), 129);
        MNE_COMPARE(all.frequency_bins(), std::make_pair(24, 4));
        const MatrixXd again = DebiasedSquaredWeightedPhaseLagIndex::calculate(all).connectivity_matrix();
        MNE_VERIFY((again - fresh).cwiseAbs().maxCoeff() < 1e-12);

        MNE_VERIFY2(fresh(0, 1) > 0.9, std::format("{}", fresh(0, 1)));
        MNE_VERIFY2(std::abs(fresh(0, 2)) < 0.3 && std::abs(fresh(1, 2)) < 0.3, std::format("{} {}", fresh(0, 2), fresh(1, 2)));
        MNE_VERIFY2((accumulated - fresh).cwiseAbs().maxCoeff() < 1e-9, std::format("{}", (accumulated - fresh).cwiseAbs().maxCoeff()));
    }

    void testCoherenceListsEdgesInNodeOrder()
    {
        // The rows of the cross-spectra are reduced in parallel; the edges must still come out row by row
        const int channels = 24;
        MatrixXd data(channels, 256);
        for (int i = 0; i < channels; ++i)
            for (int k = 0; k < data.cols(); ++k)
                data(i, k) = std::sin(0.05 * (i + 1) * k) + std::cos(0.013 * (k + 3 * i));
        for (const std::string method : {"COH", "IMAGCOH"}) {
            ConnectivityData settings;
            settings.setSamplingFrequency(1000);
            settings.setFFTSize(256);
            settings.setWindowType("hanning");
            settings.setConnectivityMethods({method});
            for (int trial = 0; trial < 4; ++trial)
                settings.append(data);
            const std::vector<ConnectivityNetwork> networks = compute_connectivity(settings);
            MNE_COMPARE(networks.size(), std::size_t(1));
            const std::vector<NetworkEdge>& edges = networks.front().edges();
            MNE_COMPARE(edges.size(), std::size_t(channels * (channels - 1) / 2));
            for (std::size_t k = 1; k < edges.size(); ++k) {
                const auto previous = std::make_pair(edges[k - 1].source(), edges[k - 1].target());
                const auto current = std::make_pair(edges[k].source(), edges[k].target());
                MNE_VERIFY2(previous < current, std::format("{} edge {}", method, k));
            }
        }
    }
};

MNE_TEST_MAIN(TestConnectivityMetrics, MNE_TEST(testConnectivitySettingsCtor), MNE_TEST(testConnectivitySettingsAppendMatrix), MNE_TEST(testConnectivitySettingsAppendList), MNE_TEST(testConnectivitySettingsSFreq), MNE_TEST(testConnectivitySettingsFFTSize), MNE_TEST(testConnectivitySettingsWindowType), MNE_TEST(testConnectivitySettingsMethods), MNE_TEST(testConnectivitySettingsNodePositions), MNE_TEST(testConnectivitySettingsClearAll), MNE_TEST(testConnectivitySettingsClearIntermediate), MNE_TEST(testConnectivitySettingsRemoveFirst), MNE_TEST(testConnectivitySettingsRemoveLast), MNE_TEST(testMVARModel), MNE_TEST(testCalculateCorrelation), MNE_TEST(testCalculateCrossCorrelation), MNE_TEST(testCalculateCoherence), MNE_TEST(testCalculateImagCoherence), MNE_TEST(testCalculatePLI), MNE_TEST(testCalculatePLV), MNE_TEST(testCalculateWPLI), MNE_TEST(testCalculateUSPLI), MNE_TEST(testCalculateDSWPLI), MNE_TEST(testCalculateMultipleMethods), MNE_TEST(testDebiasedWpliFindsALaggedPairAndAccumulatesTrials), MNE_TEST(testCoherenceListsEdgesInNodeOrder))
