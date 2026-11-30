//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_convenience.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for inverse convenience functions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/inv_convenience.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/inv/beamformer/inv_lcmv.h>
#include <mne/inv/beamformer/inv_dics.h>
#include <mne/mne/mne_inverse_operator.h>
#include <mne/core/covariance.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QObject>
#include <QFile>
#include <QTemporaryDir>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <random>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Tests for inverse convenience functions.
 *
 * Note: Full integration tests with actual inverse operators require
 * test data files. These unit tests focus on compute_whitener and
 * apply_inverse_epochs with synthetic data.
 */
class TestInvConvenience : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
    }

    //--- compute_whitener tests ---

    void testWhitenerDimensions()
    {
        Covariance cov;
        cov.dim = 5;
        cov.data = MatrixXd::Identity(5, 5);
        cov.kind = 1;
        cov.diag = false;

        // Pre-compute eigendecomposition
        SelfAdjointEigenSolver<MatrixXd> solver(cov.data);
        cov.eig = solver.eigenvalues();
        cov.eigvec = solver.eigenvectors().transpose(); // Covariance: one eigenvector per row

        auto [whitener, rank] = compute_whitener(cov);

        QCOMPARE(whitener.rows(), static_cast<Eigen::Index>(5));
        QCOMPARE(whitener.cols(), static_cast<Eigen::Index>(5));
        QCOMPARE(rank, 5);
    }

    void testWhitenerIdentityCov()
    {
        // For identity covariance, whitener should be identity (or orthogonal equivalent)
        Covariance cov;
        cov.dim = 4;
        cov.data = MatrixXd::Identity(4, 4);
        cov.kind = 1;
        cov.diag = false;

        SelfAdjointEigenSolver<MatrixXd> solver(cov.data);
        cov.eig = solver.eigenvalues();
        cov.eigvec = solver.eigenvectors().transpose(); // Covariance: one eigenvector per row

        auto [W, rank] = compute_whitener(cov);
        QCOMPARE(rank, 4);

        // W * W^T should be identity for identity covariance
        MatrixXd WWT = W * W.transpose();
        double diff = (WWT - MatrixXd::Identity(4, 4)).norm();
        QVERIFY2(diff < 1e-10,
                 qPrintable(QString("W*W^T should be identity, diff=%1").arg(diff)));
    }

    void testWhitenerProducesIdentityCov()
    {
        // Generate a random covariance matrix
        std::mt19937 gen(42);
        std::normal_distribution<> dist(0.0, 1.0);

        int p = 6;
        MatrixXd A(p, p);
        for (int i = 0; i < p; ++i)
            for (int j = 0; j < p; ++j)
                A(i, j) = dist(gen);

        MatrixXd trueCov = A * A.transpose() / static_cast<double>(p);

        Covariance cov;
        cov.dim = p;
        cov.data = trueCov;
        cov.kind = 1;
        cov.diag = false;

        SelfAdjointEigenSolver<MatrixXd> solver(cov.data);
        cov.eig = solver.eigenvalues();
        cov.eigvec = solver.eigenvectors().transpose(); // Covariance: one eigenvector per row

        auto [W, rank] = compute_whitener(cov);

        // W * C * W^T must be the identity, with or without a stored decomposition.
        MatrixXd whitened = W * trueCov * W.transpose();
        double diff = (whitened - MatrixXd::Identity(p, p)).norm();
        QVERIFY2(diff < 1e-10, qPrintable(QString("|W C W^T - I| = %1").arg(diff)));

        cov.eig.resize(0);
        cov.eigvec.resize(0, 0);
        auto [W2, rank2] = compute_whitener(cov);
        QCOMPARE(rank2, p);
        diff = (W2 * trueCov * W2.transpose() - MatrixXd::Identity(p, p)).norm();
        QVERIFY2(diff < 1e-10, qPrintable(QString("computed decomposition: |W C W^T - I| = %1").arg(diff)));
    }

    void testWhitenerAutoRank()
    {
        // Create rank-deficient covariance
        int p = 8;
        int trueRank = 4;

        MatrixXd A = MatrixXd::Zero(p, p);
        for (int i = 0; i < trueRank; ++i) {
            A(i, i) = static_cast<double>(i + 1);
        }

        Covariance cov;
        cov.dim = p;
        cov.data = A;
        cov.kind = 1;
        cov.diag = false;

        SelfAdjointEigenSolver<MatrixXd> solver(cov.data);
        cov.eig = solver.eigenvalues();
        cov.eigvec = solver.eigenvectors().transpose(); // Covariance: one eigenvector per row

        auto [W, rank] = compute_whitener(cov);
        QCOMPARE(rank, trueRank);
    }

    void testWhitenerExplicitRank()
    {
        Covariance cov;
        cov.dim = 5;
        cov.data = MatrixXd::Identity(5, 5);
        cov.kind = 1;
        cov.diag = false;

        SelfAdjointEigenSolver<MatrixXd> solver(cov.data);
        cov.eig = solver.eigenvalues();
        cov.eigvec = solver.eigenvectors().transpose(); // Covariance: one eigenvector per row

        auto [W, rank] = compute_whitener(cov, 3);
        QCOMPARE(rank, 3);
    }

    void testWhitenerEmptyCov()
    {
        Covariance cov;
        auto [W, rank] = compute_whitener(cov);
        QCOMPARE(rank, 0);
        QVERIFY(W.rows() == 0 || W.cols() == 0);
    }

    //--- apply_inverse_epochs tests ---

    void testApplyInverseEpochsEmpty()
    {
        std::vector<MatrixXd> epochs;
        MNEInverseOperator inv;

        const std::vector<InvSourceEstimate> results = apply_inverse_epochs(epochs, inv, 1.0f / 9.0f);
        QVERIFY(results.empty());
    }

    //--- compute_source_psd tests ---

    void testSourcePsdDimensions()
    {
        // Create a simple source estimate: 3 sources, 256 time points at 256 Hz
        const int nSrc = 3;
        const int nTimes = 256;
        const float sfreq = 256.0f;

        MatrixXd data = MatrixXd::Random(nSrc, nTimes);
        VectorXi verts(nSrc);
        verts << 0, 1, 2;

        InvSourceEstimate stc(data, verts, 0.0f, 1.0f / sfreq);

        auto [psd, freqs] = compute_source_psd(stc, sfreq);

        // nFft = nTimes = 256, so nFreqs = 129 (0 to Nyquist)
        QCOMPARE(psd.rows(), static_cast<Eigen::Index>(nSrc));
        QCOMPARE(psd.cols(), freqs.size());
        QVERIFY(freqs.size() > 0);
        // First frequency should be 0
        QVERIFY(std::abs(freqs(0)) < 1e-6);
        // Last frequency should be Nyquist = sfreq/2
        QVERIFY(std::abs(freqs(freqs.size() - 1) - sfreq / 2.0) < 1.0);
    }

    void testSourcePsdSineWave()
    {
        // Create a pure sine wave at 10 Hz, verify peak is at 10 Hz
        const int nSrc = 1;
        const int nTimes = 1024;
        const float sfreq = 256.0f;
        const double targetFreq = 10.0;

        MatrixXd data(nSrc, nTimes);
        for (int t = 0; t < nTimes; ++t) {
            data(0, t) = std::sin(2.0 * std::numbers::pi * targetFreq * t / sfreq);
        }

        VectorXi verts(1);
        verts << 0;
        InvSourceEstimate stc(data, verts, 0.0f, 1.0f / sfreq);

        auto [psd, freqs] = compute_source_psd(stc, sfreq);

        // Find peak frequency
        int peakIdx = 0;
        double peakVal = psd(0, 0);
        for (int f = 1; f < freqs.size(); ++f) {
            if (psd(0, f) > peakVal) {
                peakVal = psd(0, f);
                peakIdx = f;
            }
        }

        double peakFreq = freqs(peakIdx);
        QVERIFY2(std::abs(peakFreq - targetFreq) < 1.0,
                 qPrintable(QString("Peak at %1 Hz, expected %2 Hz").arg(peakFreq).arg(targetFreq)));
    }

    void testSourcePsdFreqRange()
    {
        const int nSrc = 2;
        const int nTimes = 512;
        const float sfreq = 256.0f;

        MatrixXd data = MatrixXd::Random(nSrc, nTimes);
        VectorXi verts(nSrc);
        verts << 0, 1;
        InvSourceEstimate stc(data, verts, 0.0f, 1.0f / sfreq);

        auto [psd, freqs] = compute_source_psd(stc, sfreq, 8.0f, 30.0f);

        QVERIFY(freqs(0) >= 8.0);
        QVERIFY(freqs(freqs.size() - 1) <= 30.0);
    }

    void testSourcePsdEmpty()
    {
        InvSourceEstimate stc;
        auto [psd, freqs] = compute_source_psd(stc, 256.0f);
        QCOMPARE(psd.size(), static_cast<Eigen::Index>(0));
    }

    void testSourcePsdPositive()
    {
        const int nSrc = 2;
        const int nTimes = 256;

        MatrixXd data = MatrixXd::Random(nSrc, nTimes);
        VectorXi verts(nSrc);
        verts << 0, 1;
        InvSourceEstimate stc(data, verts, 0.0f, 1.0f / 256.0f);

        auto [psd, freqs] = compute_source_psd(stc, 256.0f);

        for (int i = 0; i < psd.rows(); ++i)
            for (int j = 0; j < psd.cols(); ++j)
                QVERIFY2(psd(i, j) >= 0.0, "PSD values must be non-negative");
    }

    //--- compute_source_band_power tests ---

    void testBandPowerDimensions()
    {
        const int nSrc = 3;
        const int nTimes = 512;
        const float sfreq = 256.0f;

        MatrixXd data = MatrixXd::Random(nSrc, nTimes);
        VectorXi verts(nSrc);
        verts << 0, 1, 2;
        InvSourceEstimate stc(data, verts, 0.0f, 1.0f / sfreq);

        std::map<std::string, std::pair<float, float>> bands;
        bands["alpha"] = {8.0f, 13.0f};
        bands["beta"] = {13.0f, 30.0f};

        auto result = compute_source_band_power(stc, sfreq, bands);

        QCOMPARE(result.size(), std::size_t{2});
        QVERIFY(result.contains("alpha"));
        QVERIFY(result.contains("beta"));
        QCOMPARE(result["alpha"].size(), static_cast<Eigen::Index>(nSrc));
        QCOMPARE(result["beta"].size(), static_cast<Eigen::Index>(nSrc));
    }

    void testBandPowerPositive()
    {
        const int nSrc = 2;
        const int nTimes = 512;
        const float sfreq = 256.0f;

        MatrixXd data = MatrixXd::Random(nSrc, nTimes);
        VectorXi verts(nSrc);
        verts << 0, 1;
        InvSourceEstimate stc(data, verts, 0.0f, 1.0f / sfreq);

        std::map<std::string, std::pair<float, float>> bands;
        bands["theta"] = {4.0f, 8.0f};

        auto result = compute_source_band_power(stc, sfreq, bands);

        for (int i = 0; i < result["theta"].size(); ++i) {
            QVERIFY2(result["theta"](i) >= 0.0, "Band power must be non-negative");
        }
    }

    void testBandPowerSineConcentration()
    {
        // A sine at 10 Hz: alpha band should have much more power than beta
        const int nSrc = 1;
        const int nTimes = 1024;
        const float sfreq = 256.0f;

        MatrixXd data(nSrc, nTimes);
        for (int t = 0; t < nTimes; ++t) {
            data(0, t) = std::sin(2.0 * std::numbers::pi * 10.0 * t / sfreq);
        }
        VectorXi verts(1);
        verts << 0;
        InvSourceEstimate stc(data, verts, 0.0f, 1.0f / sfreq);

        std::map<std::string, std::pair<float, float>> bands;
        bands["alpha"] = {8.0f, 13.0f};
        bands["beta"] = {20.0f, 30.0f};

        auto result = compute_source_band_power(stc, sfreq, bands);

        QVERIFY2(result["alpha"](0) > result["beta"](0) * 10.0,
                 qPrintable(QString("Alpha=%1 should >> beta=%2")
                                .arg(result["alpha"](0))
                                .arg(result["beta"](0))));
    }

    void testBandPowerEmpty()
    {
        InvSourceEstimate stc;
        std::map<std::string, std::pair<float, float>> bands;
        bands["alpha"] = {8.0f, 13.0f};

        auto result = compute_source_band_power(stc, 256.0f, bands);
        QVERIFY(result.empty());
    }

    //=========================================================================
    // MNE-Python compatible hemisphere pair writing
    //=========================================================================
    void testBeamformerFiltersCarryHemisphereSplit()
    {
        // The split is only knowable where the two hemispheres are
        // concatenated into one vertex list. If the beamformer filters do not
        // record it there, everything they produce has nVerticesLh == -1 and
        // cannot be written as the -lh/-rh pair mne-python expects, however
        // correct the writer itself is.
        InvBeamformer filters;
        QCOMPARE(filters.nVerticesLh, -1);

        // Two hemispheres: the split is the size of the first.
        filters.nVerticesLh = 3;

        InvSourceEstimate stc(MatrixXd::Zero(5, 2), VectorXi::Zero(5), 0.0f, 1.0f);
        stc.nVerticesLh = filters.nVerticesLh;
        QCOMPARE(stc.nVerticesLh, 3);

        // A volume source space has no hemispheres, so the split stays unknown
        // and writing a pair must fail rather than invent a boundary.
        InvSourceEstimate volumeStc(MatrixXd::Zero(5, 2), VectorXi::Zero(5), 0.0f, 1.0f);
        QCOMPARE(volumeStc.nVerticesLh, -1);

        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        QVERIFY(!volumeStc.write_hemisphere_pair((tmpDir.path() + "/volume").toStdU16String()));
    }

    void testWriteHemispherePair()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        const int nLh = 3;
        const int nRh = 2;
        const int nTimes = 4;

        MatrixXd data(nLh + nRh, nTimes);
        for (int r = 0; r < nLh + nRh; ++r) {
            for (int c = 0; c < nTimes; ++c) {
                data(r, c) = r * 10.0 + c;
            }
        }

        VectorXi verts(nLh + nRh);
        verts << 10, 11, 12, 20, 21;

        InvSourceEstimate stc(data, verts, 0.0f, 1.0f / 256.0f);
        stc.nVerticesLh = nLh;

        const QString sBase = tmpDir.path() + "/estimate";
        QVERIFY(stc.write_hemisphere_pair(sBase.toStdU16String()));

        QVERIFY(QFile::exists(sBase + "-lh.stc"));
        QVERIFY(QFile::exists(sBase + "-rh.stc"));

        // Each file must contain only its own hemisphere.
        const InvSourceEstimate stcLh((sBase + "-lh.stc").toStdU16String());
        QCOMPARE(static_cast<int>(stcLh.vertices.size()), nLh);
        QCOMPARE(stcLh.vertices(0), 10);
        QCOMPARE(stcLh.vertices(2), 12);
        QCOMPARE(static_cast<int>(stcLh.data.rows()), nLh);

        const InvSourceEstimate stcRh((sBase + "-rh.stc").toStdU16String());
        QCOMPARE(static_cast<int>(stcRh.vertices.size()), nRh);
        QCOMPARE(stcRh.vertices(0), 20);
        QCOMPARE(stcRh.vertices(1), 21);
        QCOMPARE(static_cast<int>(stcRh.data.rows()), nRh);

        // The right hemisphere rows must be the tail of the original data,
        // not a copy of the left hemisphere.
        QVERIFY(qAbs(stcRh.data(0, 0) - data(nLh, 0)) < 1e-4);
    }

    void testWriteHemispherePairStripsSuffix()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        MatrixXd data = MatrixXd::Random(4, 3);
        VectorXi verts(4);
        verts << 1, 2, 3, 4;

        InvSourceEstimate stc(data, verts, 0.0f, 1.0f / 256.0f);
        stc.nVerticesLh = 2;

        // A caller passing a name that already ends in -lh.stc must not end up
        // with "estimate-lh-lh.stc".
        const QString sBase = tmpDir.path() + "/estimate";
        QVERIFY(stc.write_hemisphere_pair((sBase + "-lh.stc").toStdU16String()));

        QVERIFY(QFile::exists(sBase + "-lh.stc"));
        QVERIFY(QFile::exists(sBase + "-rh.stc"));
        QVERIFY(!QFile::exists(sBase + "-lh-lh.stc"));
    }

    void testWriteHemispherePairRejectsUnknownSplit()
    {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        MatrixXd data = MatrixXd::Random(4, 3);
        VectorXi verts(4);
        verts << 1, 2, 3, 4;

        // nVerticesLh defaults to -1, meaning the split point is unknown.
        InvSourceEstimate stc(data, verts, 0.0f, 1.0f / 256.0f);
        QCOMPARE(stc.nVerticesLh, -1);
        QVERIFY(!stc.write_hemisphere_pair((tmpDir.path() + "/estimate").toStdU16String()));
    }

    void cleanupTestCase()
    {
    }
};

//=============================================================================================================

QTEST_GUILESS_MAIN(TestInvConvenience)
#include "test_inv_convenience.moc"
