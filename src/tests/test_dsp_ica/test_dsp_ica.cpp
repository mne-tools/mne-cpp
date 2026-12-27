//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_ica.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.10
 * @date     March, 2026
 * @brief    Unit tests for batch FastICA and online recursive ICA.
 */

#include "../common/mne_test.h"
#include "../common/allocation_counter.h"
#include <mne/core/channel_info.h>
#include <mne/core/constants.h>
#include <mne/core/info.h>
#include <mne/core/named_matrix.h>
#include <mne/core/projection.h>
#include <mne/dsp/ica/ica.h>
#include <mne/dsp/ica/infomax.h>
#include <mne/dsp/ica/orica_p.h>

#include <Eigen/Dense>

#include <array>
#include <cmath>
#include <format>
#include <iterator>
#include <limits>
#include <numbers>
#include <random>
#include <string>
#include <vector>

using namespace mne;
using namespace Eigen;

class TestDspIca
{
    static void addChannel(Info& info, const std::string& name, int kind)
    {
        ChannelInfo channel;
        channel.ch_name = name;
        channel.kind = kind;
        channel.unit = FIFF_UNIT_V;
        info.chs.push_back(channel);
        info.ch_names.push_back(name);
        info.nchan = static_cast<int>(info.chs.size());
    }

    // Known sensor-to-component mapping, independent of the arbitrary signs and order of a fitted decomposition.
    static ICA identityIca()
    {
        ICA ica;
        ica.info.sfreq = 100.0;
        addChannel(ica.info, "A", FIFFV_EEG_CH);
        addChannel(ica.info, "B", FIFFV_EEG_CH);
        ica.n_components = 2;
        ica.pre_whitener = VectorXd::Ones(2);
        ica.pca_mean = VectorXd::Zero(2);
        ica.pca_components = MatrixXd::Identity(2, 2);
        ica.unmixing_matrix = MatrixXd::Identity(2, 2);
        ica.mixing_matrix = MatrixXd::Identity(2, 2);
        return ica;
    }

public:
    //=========================================================================
    // Dimensions
    //=========================================================================
    void resultDimensions_allComponents()
    {
        // 5 channels, 500 samples, extract all 5 components
        MatrixXd data = MatrixXd::Random(5, 500);
        ICA res = ICA::run(data, -1, 200, 1e-4, 42);

        MNE_COMPARE(res.matMixing.rows(), 5);
        MNE_COMPARE(res.matMixing.cols(), 5);
        MNE_COMPARE(res.matUnmixing.rows(), 5);
        MNE_COMPARE(res.matUnmixing.cols(), 5);
        MNE_COMPARE(res.matSources.rows(), 5);
        MNE_COMPARE(res.matSources.cols(), 500);
        MNE_COMPARE(res.vecMean.size(), 5);
    }

    void resultDimensions_reducedComponents()
    {
        // 10 channels, 1000 samples, extract 3 components
        MatrixXd data = MatrixXd::Random(10, 1000);
        ICA res = ICA::run(data, 3, 200, 1e-4, 42);

        MNE_COMPARE(res.matMixing.rows(), 10);
        MNE_COMPARE(res.matMixing.cols(), 3);
        MNE_COMPARE(res.matUnmixing.rows(), 3);
        MNE_COMPARE(res.matUnmixing.cols(), 10);
        MNE_COMPARE(res.matSources.rows(), 3);
        MNE_COMPARE(res.matSources.cols(), 1000);
    }

    //=========================================================================
    // Source independence: off-diagonal correlations should be small
    //=========================================================================
    void sourceUncorrelated()
    {
        // Mix two independent sinusoids
        const int N = 2000;
        const int nCh = 2;
        MatrixXd sources(nCh, N);
        for (int i = 0; i < N; ++i) {
            sources(0, i) = std::sin(2.0 * std::numbers::pi * 5.0 * i / 1000.0);
            sources(1, i) = std::sin(2.0 * std::numbers::pi * 13.0 * i / 1000.0);
        }

        // Random mixing matrix
        MatrixXd A(nCh, nCh);
        A << 0.8, 0.4,
            0.2, 0.9;
        MatrixXd mixed = A * sources;

        ICA res = ICA::run(mixed, nCh, 300, 1e-5, 1);
        MNE_VERIFY(res.bConverged);

        // Normalise recovered sources to unit variance for correlation check
        MatrixXd S = res.matSources;
        for (int r = 0; r < nCh; ++r) {
            double s = S.row(r).norm();
            if (s > 1e-12)
                S.row(r) /= s;
        }

        // Correlation matrix (should be close to identity up to permutation/sign)
        MatrixXd corr = S * S.transpose() / N;
        for (int r = 0; r < nCh; ++r) {
            for (int c = 0; c < nCh; ++c) {
                if (r != c) {
                    MNE_VERIFY2(std::abs(corr(r, c)) < 0.15,
                                std::format("Off-diagonal correlation too large: {}", corr(r, c)));
                }
            }
        }
    }

    //=========================================================================
    // Reconstruction quality: exclude zero components => perfect reconstruction
    //=========================================================================
    void reconstructionNoExclusion()
    {
        MatrixXd data = MatrixXd::Random(4, 400);
        ICA res = ICA::run(data, 4, 200, 1e-4, 7);

        MatrixXd recon = res.excludeComponents(data, {});
        // Should be (near) identical to input
        double maxDiff = (recon - data).cwiseAbs().maxCoeff();
        MNE_VERIFY2(maxDiff < 1e-8,
                    std::format("Max diff with no exclusion: {}", maxDiff));

        // Indices that name no component are ignored
        MNE_VERIFY((res.excludeComponents(data, {-1, 4}) - data).cwiseAbs().maxCoeff() < 1e-8);
        MNE_VERIFY(res.excludeComponents(data, {1, 9}).isApprox(res.excludeComponents(data, {1})));
    }

    void reconstructionWithExclusion()
    {
        // Construct data with a known "artifact" component
        const int N = 1000;
        const int nCh = 3;
        MatrixXd sources(nCh, N);
        for (int i = 0; i < N; ++i) {
            sources(0, i) = std::sin(2 * std::numbers::pi * 50.0 * i / 1000.0); // "artifact" at 50 Hz
            sources(1, i) = std::sin(2 * std::numbers::pi * 10.0 * i / 1000.0);
            sources(2, i) = std::sin(2 * std::numbers::pi * 3.0 * i / 1000.0);
        }
        MatrixXd A(nCh, nCh);
        A << 1.0, 0.3, 0.1,
            0.2, 1.0, 0.4,
            0.1, 0.5, 1.0;
        MatrixXd mixed = A * sources;

        ICA res = ICA::run(mixed, nCh, 300, 1e-5, 42);

        // Exclude first component (regardless of which physical source it maps to)
        MatrixXd cleaned = res.excludeComponents(mixed, {0});

        // Reconstruction should differ from original but have same dimensions
        MNE_COMPARE(cleaned.rows(), mixed.rows());
        MNE_COMPARE(cleaned.cols(), mixed.cols());
    }

    //=========================================================================
    // applyUnmixing consistency
    //=========================================================================
    void applyUnmixingConsistency()
    {
        MatrixXd data = MatrixXd::Random(5, 600);
        ICA res = ICA::run(data, 5, 200, 1e-4, 99);

        // Sources from run() and from applyUnmixing() should match
        MatrixXd S2 = res.applyUnmixing(data);
        double maxDiff = (S2 - res.matSources).cwiseAbs().maxCoeff();
        MNE_VERIFY2(maxDiff < 1e-10,
                    std::format("applyUnmixing mismatch: {}", maxDiff));
    }

    //=========================================================================
    // Mean centering: vecMean should be the row-wise mean of the input
    //=========================================================================
    void meanCentering()
    {
        MatrixXd data = MatrixXd::Random(4, 300);
        // Add a large offset so the mean is non-trivial
        data.rowwise() += Eigen::RowVectorXd::LinSpaced(300, 1.0, 5.0);

        ICA res = ICA::run(data, 4, 100, 1e-4, 0);
        VectorXd expectedMean = data.rowwise().mean();

        double maxErr = (res.vecMean - expectedMean).cwiseAbs().maxCoeff();
        MNE_VERIFY2(maxErr < 1e-10,
                    std::format("Mean mismatch: {}", maxErr));
    }

    //=========================================================================
    // Edge: single component
    //=========================================================================
    void singleComponent()
    {
        MatrixXd data = MatrixXd::Random(5, 500);
        ICA res = ICA::run(data, 1, 200, 1e-4, 5);

        MNE_COMPARE(res.matSources.rows(), 1);
        MNE_COMPARE(res.matSources.cols(), 500);
        MNE_COMPARE(res.matMixing.rows(), 5);
        MNE_COMPARE(res.matMixing.cols(), 1);
    }

    void projectedFitAndReconstruction()
    {
        Info info = identityIca().info;
        addChannel(info, "C", FIFFV_EEG_CH);
        NamedMatrix average(1, 3, StringList(), info.ch_names, MatrixXd::Constant(1, 3, 1.0 / std::sqrt(3.0)));
        info.projs.emplace_back(FIFFV_PROJ_ITEM_EEG_AVREF, true, "Average EEG reference", average);
        MatrixXd referenced(3, 400);
        for (Index t = 0; t < referenced.cols(); ++t) {
            const double a = 2e-6 * std::sin(2.0 * std::numbers::pi * 7.0 * t / info.sfreq);
            const double b = 1e-6 * std::cos(2.0 * std::numbers::pi * 13.0 * t / info.sfreq);
            referenced.col(t) << a + b, -a + b, -2.0 * b;
        }
        const MatrixXd training = referenced.array() + 5e-6;
        ICAParameters parameters;
        parameters.random_state = 7;
        const auto fit = ICA::fit(info, training, parameters);
        MNE_VERIFY(fit.has_value());
        MNE_COMPARE(fit->n_components, 2);
        // Squared amplitudes summed over the three electrodes: (4 + 4 + 0 + 1 + 1 + 4) / (2 * 3) µV².
        MNE_VERIFY(fit->pre_whitener.isApprox(VectorXd::Constant(3, 1e-6 * std::sqrt(7.0 / 3.0)), 1e-12));
        const RowVector3i order(2, 0, 1);
        Info recording = info.pick_info(order);
        addChannel(recording, "blink", FIFFV_EOG_CH);
        MatrixXd data(4, referenced.cols());
        for (int i = 0; i < 3; ++i) {
            data.row(i) = referenced.row(order(i)).array() - 9e-6;
        }
        data.row(3).setConstant(40e-6);
        const auto sources = fit->get_sources(recording, data);
        MNE_VERIFY(sources.has_value() && sources->isApprox(fit->matSources, 1e-11));
        const auto cleaned = fit->apply(recording, data);
        MNE_VERIFY(cleaned.has_value());
        for (int i = 0; i < 3; ++i) {
            MNE_VERIFY(cleaned->row(i).isApprox(referenced.row(order(i)), 1e-11));
        }
        MNE_VERIFY(cleaned->row(3) == data.row(3));
        parameters.n_components = 3;
        MNE_VERIFY(!ICA::fit(info, training, parameters));
    }

    void unwhitenableData()
    {
        const Info info = identityIca().info;
        MatrixXd data = MatrixXd::Zero(2, 8);
        MNE_VERIFY(!ICA::fit(info, data));
        data.row(1).setOnes();
        MNE_VERIFY(!ICA::fit(info, data)); // Distinct DC levels but no temporal variance.
        data.row(0) << 1, -1, 1, -1, 1, -1, 1, -1;
        data.row(1) = data.row(0);
        ICAParameters parameters;
        parameters.n_components = 2;
        MNE_VERIFY(!ICA::fit(info, data, parameters));
        parameters.n_components = 0;
        parameters.method = "infomax";
        MNE_VERIFY(!ICA::fit(info, data, parameters)); // Automatic rank one has no default Infomax learning rate.
        parameters.n_components = 2;
        MNE_VERIFY(!ICA::fit(info, data.leftCols(2), parameters));
        MNE_VERIFY(!ICA::fit(info, data, {}, {0}));
        MNE_VERIFY(!ICA::fit(info, data, {}, {1, 1}));
        MNE_VERIFY(!ICA::fit(info, data, {}, {-1, 0}));
        MNE_VERIFY(!ICA::fit(info, data, {}, {0, 2}));
    }

    void artifactCorrelationsAndLabels()
    {
        ICA ica = identityIca();
        Info info = ica.info;
        addChannel(info, "vertical", FIFFV_EOG_CH);
        addChannel(info, "horizontal", FIFFV_EOG_CH);
        addChannel(info, "pulse", FIFFV_ECG_CH);
        addChannel(info, "bad", FIFFV_EOG_CH);
        info.bads = {"bad"};
        MatrixXd data(6, 4);
        data.row(0) << 1, -1, 1, -1;
        data.row(1) << 1, 1, -1, -1;
        data.row(2) = 3.0 * data.row(0) + 4.0 * data.row(1);
        data.row(3) = 7.0 - data.row(0).array();
        data.row(4) = -data.row(1);
        data.row(5).setZero();
        const auto eog = ica.find_bads_eog(info, data, {}, 0.5, -1, -1, "correlation");
        MNE_VERIFY(eog.has_value());
        MNE_COMPARE(eog->scores.size(), std::size_t{2});
        MNE_VERIFY(eog->scores[0].isApprox(Vector2d(0.6, 0.8), 1e-14));
        MNE_VERIFY(eog->scores[1].isApprox(Vector2d(-1, 0), 1e-14));
        const std::vector<int> both{0, 1};
        MNE_COMPARE(eog->indices, both); // Component 0 wins on the second target; list it only once.
        MNE_COMPARE(ica.labels.at("eog/0/vertical"), both);
        MNE_COMPARE(ica.labels.at("eog/1/horizontal"), std::vector<int>{0});
        MNE_COMPARE(ica.labels.at("eog"), both);
        const auto ecg = ica.find_bads_ecg(info, data, {}, -1, "correlation", -1, -1, "correlation");
        MNE_VERIFY(ecg.has_value());
        MNE_COMPARE(ecg->indices, std::vector<int>{1});
        MNE_COMPARE(ica.labels.at("ecg/0/pulse"), ecg->indices);
        const auto named = ica.find_bads_ecg(info, data, "horizontal", -1, "correlation", -1, -1, "correlation");
        MNE_VERIFY(named.has_value());
        MNE_COMPARE(named->indices, std::vector<int>{0});
        MNE_COMPARE(ica.labels.at("ecg"), named->indices);
        const auto flat = ica.score_sources(info, data, data.row(5));
        MNE_VERIFY(flat.has_value() && flat->array().isNaN().all());
        const auto variance = ica.get_explained_variance_ratio(info, data, {0});
        MNE_VERIFY(variance.has_value());
        MNE_COMPARE(variance->at("eeg"), 0.5);
        const auto cleaned = ica.apply(info, data, ecg->indices);
        MNE_VERIFY(cleaned.has_value());
        MNE_VERIFY(cleaned->row(0) == data.row(0) && cleaned->row(1).isZero() && cleaned->bottomRows(4) == data.bottomRows(4));
    }

    void cardiacPhaseLocking()
    {
        ICA ica = identityIca();
        Info info = ica.info;
        addChannel(info, "pulse", FIFFV_ECG_CH);
        MatrixXd data = MatrixXd::Zero(3, 2100);
        // MNE-Python 1.13.2 qrs_detector(100, ecg, thresh_value="auto", l_freq=8, h_freq=16) finds all
        // 17 impulses. The first lacks a complete epoch. The other 16 have fixed vs uniformly spaced phases.
        std::vector<int> beats;
        for (int i = 0; i <= 16; ++i) {
            const int beat = 25 + 125 * i;
            beats.push_back(beat);
            data(2, beat) = 1.0 + 0.1 * (i % 3);
            if (i > 0) {
                for (int t = 0; t < 101; ++t) {
                    data(0, beat - 50 + t) = std::cos(2 * std::numbers::pi * 7 * t / 101);
                    data(1, beat - 50 + t) = std::cos(2 * std::numbers::pi * (9.0 * t / 101 + (i - 1) / 16.0));
                }
            }
        }
        MNE_COMPARE(ica_find_ecg_events(info.sfreq, 0, data.row(2), 8, 16), beats);
        const auto ecg = ica.find_bads_ecg(info, data, "pulse");
        MNE_VERIFY(ecg.has_value());
        MNE_COMPARE(ecg->indices, std::vector<int>{0});
        MNE_COMPARE(ica.labels.at("ecg/pulse"), ecg->indices);
        MNE_COMPARE(ecg->scores.size(), std::size_t{1});
        // mne.preprocessing.ctps_.ctps(epochs)[1].max(axis=1), epochs.shape == (16, 2, 101).
        MNE_VERIFY(ecg->scores.front().isApprox(Vector2d(0.9559337770020317, 0.0), 1e-12));
        data.row(2).setZero();
        const auto absent = ica.find_bads_ecg(info, data);
        MNE_VERIFY(!absent && absent.error().code == ErrorCode::NotFound);
    }

    void invalidArtifactInputs()
    {
        ICA ica = identityIca();
        Info info = ica.info;
        const MatrixXd data = MatrixXd::Ones(2, 8);
        MNE_VERIFY(!ica.find_bads_ecg(info, data));
        MNE_VERIFY(!ica.find_bads_eog(info, data));
        MNE_VERIFY(!ica.find_bads_eog(info, data, {"missing"}));
        MNE_VERIFY(!ica.find_bads_ecg(info, data, "missing"));
        MNE_VERIFY(!ica.find_bads_ecg(info, data, "A", -1, "invalid"));
        MNE_VERIFY(!ica.find_bads_ecg(info, data, "A", -1, "ctps", 8, 16, "invalid"));
        MNE_VERIFY(!ica.find_bads_eog(info, data, {"A"}, -1, -1, -1, "invalid"));
        MNE_VERIFY(!ica.score_sources(info, data, RowVectorXd::Zero(7)));
        MNE_VERIFY(!ica.get_explained_variance_ratio(info, data, {-1}));
        MNE_VERIFY(!ica.get_explained_variance_ratio(info, data, {2}));
        MNE_VERIFY(!ica.get_explained_variance_ratio(info, data, {}, {"eog"}));
        MNE_VERIFY(!ica.get_explained_variance_ratio(info, data, {}, {"mag"}));
        addChannel(info, "eye", FIFFV_EOG_CH);
        addChannel(info, "heart", FIFFV_ECG_CH);
        MNE_VERIFY(!ica.find_bads_eog(info, data));
        MNE_VERIFY(!ica.find_bads_ecg(info, data));
        MNE_VERIFY(!ica.apply(info, data));
        info.ch_names[1] = "other";
        const MatrixXd missing = MatrixXd::Zero(4, 400);
        const auto result = ica.find_bads_eog(info, missing);
        MNE_VERIFY(!result && result.error().code == ErrorCode::NotFound);
        MNE_VERIFY(!ica.find_bads_ecg(info, missing));
        MNE_VERIFY(!ica.get_explained_variance_ratio(info, missing));
    }

    void infomaxLearningRate()
    {
        // MNE-Python 1.13.2 preprocessing.infomax, one full block per pass, random_state=0.
        // The signed axes have unit sample variance and cancel the bias for every permutation.
        MatrixXd samples(4, 2);
        samples << 1, 0, 0, 1, -1, 0, 0, -1;
        samples *= std::sqrt(1.5);
        for (const bool extended : {false, true}) {
            InfomaxParameters parameters;
            parameters.extended = extended;
            parameters.block = 4;
            parameters.max_iter = 2;
            parameters.l_rate = 0.02;
            parameters.blowup = 1e-9; // Reduce the rate to 0.01 for the second pass.
            int iterations = 0;
            const auto reduced = infomax(samples, parameters, &iterations);
            MNE_VERIFY(reduced.has_value());
            MNE_COMPARE(iterations, 2);
            const Vector2d diagonal = extended ? Vector2d(1.0915671330010432, 1.009371949745444) : Vector2d::Constant(1.0799496568966966);
            MNE_VERIFY(reduced->isApprox(diagonal.asDiagonal().toDenseMatrix(), 1e-12));
            parameters.max_iter = 1;
            parameters.l_rate = 4e7; // The first update exceeds 1e8; Infomax must restart from identity.
            const auto restarted = infomax(samples, parameters, &iterations);
            MNE_VERIFY(restarted.has_value());
            MNE_COMPARE(iterations, 1);
            const Vector2d expected = extended ? Vector2d(99148507.17935508, -34348505.17935508) : Vector2d::Constant(95870911.27789626);
            MNE_VERIFY(restarted->isApprox(expected.asDiagonal().toDenseMatrix(), 1e-12));
            parameters.l_rate = 1e-10;
            MNE_VERIFY(!infomax(samples * 1e25, parameters));
        }
        InfomaxParameters parameters;
        MNE_VERIFY(!infomax(samples.leftCols(1), parameters));
        parameters.l_rate = 0.01;
        parameters.max_iter = 1;
        const auto single = infomax(samples.leftCols(1), parameters);
        MNE_VERIFY(single.has_value() && single->allFinite());
        parameters.block = 5;
        MNE_VERIFY(!infomax(samples, parameters));
        samples(0, 0) = std::numeric_limits<double>::quiet_NaN();
        MNE_VERIFY(!infomax(samples));
    }

    void oricaRecursiveOracle()
    {
        // Independent NumPy oracle: invert the mixing updates directly (Hsu et al., Eq. 3), not by Eq. 4.
        // M = W = eye(3); for n, x in enumerate(samples, 1):
        //     l = 1/(60*n**.25); v = M@x; y = W@v; f = -2*tanh(y)
        //     M = inv((1-l)*inv(M) + l*outer(x,v))
        //     U, _, Vt = svd(inv((1-l)*inv(W) + l*outer(v,f))); W = U@Vt
        // Compare each causal y and the columns of W@M after learning.
        using Sample = std::array<double, 3>;
        constexpr Sample samples[]{{1.2, -0.4, 1.3}, {-0.3, 2.1, -1.5}, {0.9, 0.3, 0.2}, {-0.5, 0.8, 1.7}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        constexpr Sample expected[]{{1.2, -0.4, 1.3},
                                    {-0.2466540235429776, 2.1106484770917766, -1.464341826932913},
                                    {0.9046782881931325, 0.3097742483493875, 0.1875676243058901},
                                    {-0.5533529437276014, 0.8549927795598067, 1.738078123165836},
                                    {1.017522683567962, 0.012840079726121, -0.0221140590791287},
                                    {0.0203184238352189, 0.9826615749776052, 0.0407169376796612},
                                    {-0.0198899155663529, 0.0220809092623211, 0.9649128221391717}};
        mne::detail::ORICA orica(3);
        for (int pass = 0; pass < 2; ++pass) {
            for (std::size_t i = 0; i < std::size(samples); ++i) {
                if (i == 4) {
                    orica.setFrozen(true);
                }
                const auto y = i < 4 ? orica.process(samples[i]) : orica.processFrozen(samples[i]);
                MNE_COMPARE(y.size(), samples[i].size());
                for (std::size_t j = 0; j < y.size(); ++j) {
                    MNE_VERIFY(std::abs(y[j] - expected[i][j]) < 1e-12);
                }
            }
            orica.reset();
        }
    }

    void oricaPauseAndInvalidSamples()
    {
        using Sample = std::array<double, 2>;
        const Sample x{1.2, -0.4};
        mne::detail::ORICA disabled(1);
        MNE_VERIFY(disabled.process(std::array{1.0}).empty());
        mne::detail::ORICA orica(2);
        mne::detail::ORICA control(2);
        MNE_VERIFY(!orica.process(x).empty());
        MNE_VERIFY(!control.process(x).empty());
        MNE_VERIFY(orica.process(std::array{1.0}).empty());
        MNE_VERIFY(orica.process(Sample{0.0, std::numeric_limits<double>::quiet_NaN()}).empty());
        MNE_VERIFY(orica.process(Sample{std::numeric_limits<double>::infinity(), 0.0}).empty());
        MNE_VERIFY(orica.process(Sample{100.0, -100.0}).empty()); // Eq. 4 would cross a pole
        orica.setFrozen(true);
        MNE_VERIFY(!orica.process(Sample{2.0, 1.0}).empty());
        orica.setFrozen(false);
        // The first sample probes both matrices, the next also detects a drift in the annealing clock.
        for (const auto& probe : {Sample{-0.3, 2.1}, x}) {
            const auto actual = orica.process(probe);
            const auto expected = control.process(probe);
            MNE_COMPARE(actual.size(), probe.size());
            MNE_COMPARE(expected.size(), probe.size());
            MNE_VERIFY(std::abs(actual[0] - expected[0]) < 1e-12);
            MNE_VERIFY(std::abs(actual[1] - expected[1]) < 1e-12);
        }
    }

    void oricaFrozenCallback()
    {
        mne_test::install_malloc_hook();
        std::array<double, 64> sample{};
        sample[0] = 1.25;
        sample[63] = -0.75;
        mne::detail::ORICA orica(sample.size());
        MNE_VERIFY(orica.processFrozen(sample).empty());
        MNE_VERIFY(!orica.process(sample).empty());
        orica.setFrozen(true);

        mne_test::AllocationScope scope;
        bool valid = true;
        for (int i = 0; i < 100; ++i) {
            const auto y = orica.processFrozen(sample);
            valid = valid && y.size() == sample.size() && y.front() > 0.0 && y.back() < 0.0;
        }
        const bool wrongExtent = orica.processFrozen({}).empty();
        sample[63] = std::numeric_limits<double>::quiet_NaN();
        const bool nonfinite = orica.processFrozen(sample).empty();
        const auto allocations = scope.stop();
        MNE_VERIFY(valid && wrongExtent && nonfinite);
        MNE_COMPARE(allocations, 0u);
    }

    void oricaHeldOutRecovery()
    {
        // Two unit-variance Laplace sources from inverse CDF draws. Non-orthogonal mixing needs both
        // whitening and ICA; test the fixed model only on new samples, allowing either signed permutation.
        std::mt19937 generator(1729);
        const auto laplace = [&generator]() {
            const double u = (static_cast<double>(generator()) + 0.5) / 4294967296.0 - 0.5;
            return std::copysign(-std::log1p(-2.0 * std::abs(u)) / std::numbers::sqrt2, u);
        };
        constexpr int train = 4000;
        constexpr int test = 2000;
        MatrixXd sources(2, test);
        MatrixXd recovered(2, test);
        mne::detail::ORICA orica(2);
        for (int i = 0; i < train + test; ++i) {
            if (i == train) {
                orica.setFrozen(true);
            }
            const double a = laplace();
            const double b = laplace();
            const std::array sample{0.8 * a - 0.6 * b, 0.9 * a + 1.1 * b};
            const auto y = i < train ? orica.process(sample) : orica.processFrozen(sample);
            MNE_COMPARE(y.size(), std::size_t{2});
            if (i >= train) {
                sources.col(i - train) << a, b;
                recovered.col(i - train) << y[0], y[1];
            }
        }
        for (auto* data : {&sources, &recovered}) {
            data->colwise() -= data->rowwise().mean().eval();
            data->rowwise().normalize();
        }
        const Matrix2d correlation = (recovered * sources.transpose()).cwiseAbs();
        MNE_VERIFY((correlation(0, 0) > 0.99 && correlation(1, 1) > 0.99) || (correlation(0, 1) > 0.99 && correlation(1, 0) > 0.99));
    }
};

MNE_TEST_MAIN(TestDspIca, MNE_TEST(resultDimensions_allComponents), MNE_TEST(resultDimensions_reducedComponents), MNE_TEST(sourceUncorrelated), MNE_TEST(reconstructionNoExclusion), MNE_TEST(reconstructionWithExclusion), MNE_TEST(applyUnmixingConsistency), MNE_TEST(meanCentering), MNE_TEST(singleComponent), MNE_TEST(projectedFitAndReconstruction), MNE_TEST(unwhitenableData), MNE_TEST(artifactCorrelationsAndLabels), MNE_TEST(cardiacPhaseLocking), MNE_TEST(invalidArtifactInputs), MNE_TEST(infomaxLearningRate), MNE_TEST(oricaRecursiveOracle), MNE_TEST(oricaPauseAndInvalidSamples), MNE_TEST(oricaFrozenCallback), MNE_TEST(oricaHeldOutRecovery))
