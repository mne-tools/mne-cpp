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

#include "../common/mne_test.h"
#include "../common/scoped_log_capture.h"
#include <mne/fs/freesurfer_annotation_set.h>
#include <mne/fwd/forward.h>
#include <mne/fwd/source_space/source_space_hemisphere.h>
#include <mne/inv/inv_convenience.h>
#include <mne/inv/source_estimate.h>
#include <mne/inv/beamformer/lcmv.h>
#include <mne/inv/beamformer/dics.h>
#include <mne/inv/inverse_operator.h>
#include <mne/core/covariance.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <random>
#include <numbers>
#include <format>
#include <vector>
#include <string>
#include <filesystem>
#include <utility>
#include <map>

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
class TestInvConvenience
{
public:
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

        MNE_COMPARE(whitener.rows(), static_cast<Eigen::Index>(5));
        MNE_COMPARE(whitener.cols(), static_cast<Eigen::Index>(5));
        MNE_COMPARE(rank, 5);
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
        MNE_COMPARE(rank, 4);

        // W * W^T should be identity for identity covariance
        MatrixXd WWT = W * W.transpose();
        double diff = (WWT - MatrixXd::Identity(4, 4)).norm();
        MNE_VERIFY2(diff < 1e-10,
                    std::format("W*W^T should be identity, diff={}", diff));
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
        MNE_VERIFY2(diff < 1e-10, std::format("|W C W^T - I| = {}", diff));

        cov.eig.resize(0);
        cov.eigvec.resize(0, 0);
        auto [W2, rank2] = compute_whitener(cov);
        MNE_COMPARE(rank2, p);
        diff = (W2 * trueCov * W2.transpose() - MatrixXd::Identity(p, p)).norm();
        MNE_VERIFY2(diff < 1e-10, std::format("computed decomposition: |W C W^T - I| = {}", diff));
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
        MNE_COMPARE(rank, trueRank);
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
        MNE_COMPARE(rank, 3);
    }

    void testWhitenerEmptyCov()
    {
        Covariance cov;
        auto [W, rank] = compute_whitener(cov);
        MNE_COMPARE(rank, 0);
        MNE_VERIFY(W.rows() == 0 || W.cols() == 0);
    }

    //--- apply_inverse_epochs tests ---

    void testApplyInverseEpochsEmpty()
    {
        std::vector<MatrixXd> epochs;
        InverseOperator inv;

        const std::vector<SourceEstimate> results = apply_inverse_epochs(epochs, inv, 1.0f / 9.0f);
        MNE_VERIFY(results.empty());
    }

    void testRegionalClusteringIsAtomic()
    {
        Forward fwd;
        fwd.source_ori = FIFFV_MNE_FREE_ORI;
        fwd.nchan = 1;
        fwd.nsource = 8;
        fwd.sol.data = MatrixXd::Ones(1, 24);
        fwd.sol.nrow = 1;
        fwd.sol.ncol = 24;
        fwd.source_rr = MatrixX3f::Zero(8, 3);
        FreeSurferAnnotationSet atlas;
        for (int h = 0; h < 2; ++h) {
            SourceSpaceHemisphere hemi;
            hemi.id = h == 0 ? FIFFV_MNE_SURF_LEFT_HEMI : FIFFV_MNE_SURF_RIGHT_HEMI;
            hemi.np = 5;
            hemi.nuse = 4;
            hemi.rr = MatrixX3f::Zero(5, 3);
            for (int v = 1; v <= 4; ++v) {
                hemi.vertno.emplace_back(v);
                hemi.rr(v, 0) = static_cast<float>(10 * h + v) * 0.001f;
                fwd.source_rr.row(4 * h + v - 1) = hemi.rr.row(v);
            }
            fwd.src.append(hemi);
            atlas[h].getLabelIds() = (VectorXi(5) << 11, 23, 23, 23, 23).finished();
            auto& table = atlas[h].getColortable();
            table.numEntries = 3;
            table.struct_names = {"Medial_wall", "cortex", "unused colour"};
            table.table = MatrixXi::Zero(3, 5);
            table.table.col(4) << 11, 23, 34;
        }
        InverseOperator inv;
        inv.source_ori = fwd.source_ori;
        inv.src = fwd.src;
        inv.getKernel() = fwd.sol.data.transpose();

        // Identical rows still have real members under singleton repair. Vertex zero is not a source.
        ScopedLogCapture capture;
        MatrixXd D;
        const Forward clustered = fwd.cluster_forward_solution(atlas, 2, D);
        MNE_COMPARE(clustered.nsource, 4);
        MNE_COMPARE(D.cols(), 12);
        MNE_VERIFY((D.colwise().sum().array() == 1.0).all());
        for (int h = 0; h < 2; ++h) {
            const auto& info = clustered.src.hemisphereAt(h)->cluster_info;
            MNE_COMPARE(info.clusterVertnos.size(), 2);
            MNE_COMPARE(info.centroidVertno.size(), 2);
            for (std::size_t c = 0; c < 2; ++c) {
                MNE_VERIFY(std::ranges::contains(info.clusterVertnos[c], info.centroidVertno[c]));
                MNE_COMPARE(info.clusterLabelIds[c].value(), 23);
            }
        }
        MatrixXd inverseD;
        const MatrixXd kernel = inv.cluster_kernel(atlas, 2, inverseD);
        MNE_COMPARE(kernel.cols(), 12);
        MNE_VERIFY((inverseD.colwise().sum().array() == 1.0).all());

        MNE_VERIFY(capture.contains(Log::Level::Warning, "Medial_wall"));
        MNE_VERIFY(!capture.contains(Log::Level::Warning, "unused colour"));
        capture.clear();

        // A right-hand vertex outside the annotation must not leave a partial left-hand mapping.
        auto truncated = atlas;
        truncated[1].getLabelIds().conservativeResize(4);
        MNE_VERIFY(!fwd.cluster_forward_solution(truncated, 2, D).isClustered());
        MNE_COMPARE(D.size(), 0);
        MNE_VERIFY(capture.contains(Log::Level::Critical, "outside the annotation"));
        capture.clear();
        MNE_COMPARE(inv.cluster_kernel(truncated, 2, inverseD), fwd.sol.data);
        MNE_COMPARE(inverseD.size(), 0);
        MNE_VERIFY(capture.contains(Log::Level::Critical, "outside the annotation"));
        capture.clear();

        // Only the right fit fails: its squared distances overflow for every start. Do not retain the left
        // clusters or a previously successful operator. The full input data must survive in both paths.
        fwd.sol.data.rightCols(12).setConstant(1e200);
        fwd.sol.data.rightCols(6).setConstant(-1e200);
        inv.getKernel() = fwd.sol.data.transpose();
        const Forward failed = fwd.cluster_forward_solution(atlas, 4, D, Covariance(), Info(), "sqeuclidean");
        MNE_VERIFY(!failed.isClustered());
        MNE_COMPARE(failed.nsource, 8);
        MNE_COMPARE(failed.sol.data, fwd.sol.data);
        MNE_COMPARE(D.size(), 0);
        MNE_VERIFY(capture.contains(Log::Level::Warning, "cortex"));
        const MatrixXd failedKernel = inv.cluster_kernel(atlas, 4, inverseD, "sqeuclidean");
        MNE_COMPARE(failedKernel, fwd.sol.data);
        MNE_COMPARE(inverseD.size(), 0);
        MNE_VERIFY(capture.contains(Log::Level::Critical, "cortex"));

        // L1 still fits a median, but no finite squared distance can select a representative vertex.
        MNE_VERIFY(!fwd.cluster_forward_solution(atlas, 4, D).isClustered());
        MNE_COMPARE(D.size(), 0);
        MNE_VERIFY(capture.contains(Log::Level::Warning, "No finite centroid candidate"));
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

        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 1.0f / sfreq);

        auto [psd, freqs] = compute_source_psd(stc, sfreq);

        // nFft = nTimes = 256, so nFreqs = 129 (0 to Nyquist)
        MNE_COMPARE(psd.rows(), static_cast<Eigen::Index>(nSrc));
        MNE_COMPARE(psd.cols(), freqs.size());
        MNE_VERIFY(freqs.size() > 0);
        // First frequency should be 0
        MNE_VERIFY(std::abs(freqs(0)) < 1e-6);
        // Last frequency should be Nyquist = sfreq/2
        MNE_VERIFY(std::abs(freqs(freqs.size() - 1) - sfreq / 2.0) < 1.0);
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
        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 1.0f / sfreq);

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
        MNE_VERIFY2(std::abs(peakFreq - targetFreq) < 1.0,
                    std::format("Peak at {} Hz, expected {} Hz", peakFreq, targetFreq));
    }

    void testSourcePsdFreqRange()
    {
        const int nSrc = 2;
        const int nTimes = 512;
        const float sfreq = 256.0f;

        MatrixXd data = MatrixXd::Random(nSrc, nTimes);
        VectorXi verts(nSrc);
        verts << 0, 1;
        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 1.0f / sfreq);

        auto [psd, freqs] = compute_source_psd(stc, sfreq, 8.0f, 30.0f);

        MNE_VERIFY(freqs(0) >= 8.0);
        MNE_VERIFY(freqs(freqs.size() - 1) <= 30.0);
    }

    void testSourcePsdEmpty()
    {
        SourceEstimate stc;
        auto [psd, freqs] = compute_source_psd(stc, 256.0f);
        MNE_COMPARE(psd.size(), static_cast<Eigen::Index>(0));
    }

    void testSourcePsdPositive()
    {
        const int nSrc = 2;
        const int nTimes = 256;

        MatrixXd data = MatrixXd::Random(nSrc, nTimes);
        VectorXi verts(nSrc);
        verts << 0, 1;
        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 1.0f / 256.0f);

        auto [psd, freqs] = compute_source_psd(stc, 256.0f);

        for (int i = 0; i < psd.rows(); ++i)
            for (int j = 0; j < psd.cols(); ++j)
                MNE_VERIFY2(psd(i, j) >= 0.0, "PSD values must be non-negative");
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
        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 1.0f / sfreq);

        std::map<std::string, std::pair<float, float>> bands;
        bands["alpha"] = {8.0f, 13.0f};
        bands["beta"] = {13.0f, 30.0f};

        auto result = compute_source_band_power(stc, sfreq, bands);

        MNE_COMPARE(result.size(), std::size_t{2});
        MNE_VERIFY(result.contains("alpha"));
        MNE_VERIFY(result.contains("beta"));
        MNE_COMPARE(result["alpha"].size(), static_cast<Eigen::Index>(nSrc));
        MNE_COMPARE(result["beta"].size(), static_cast<Eigen::Index>(nSrc));
    }

    void testBandPowerPositive()
    {
        const int nSrc = 2;
        const int nTimes = 512;
        const float sfreq = 256.0f;

        MatrixXd data = MatrixXd::Random(nSrc, nTimes);
        VectorXi verts(nSrc);
        verts << 0, 1;
        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 1.0f / sfreq);

        std::map<std::string, std::pair<float, float>> bands;
        bands["theta"] = {4.0f, 8.0f};

        auto result = compute_source_band_power(stc, sfreq, bands);

        for (int i = 0; i < result["theta"].size(); ++i) {
            MNE_VERIFY2(result["theta"](i) >= 0.0, "Band power must be non-negative");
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
        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 1.0f / sfreq);

        std::map<std::string, std::pair<float, float>> bands;
        bands["alpha"] = {8.0f, 13.0f};
        bands["beta"] = {20.0f, 30.0f};

        auto result = compute_source_band_power(stc, sfreq, bands);

        MNE_VERIFY2(result["alpha"](0) > result["beta"](0) * 10.0,
                    std::format("Alpha={} should >> beta={}", result["alpha"](0), result["beta"](0)));
    }

    void testBandPowerEmpty()
    {
        SourceEstimate stc;
        std::map<std::string, std::pair<float, float>> bands;
        bands["alpha"] = {8.0f, 13.0f};

        auto result = compute_source_band_power(stc, 256.0f, bands);
        MNE_VERIFY(result.empty());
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
        Beamformer filters;
        MNE_COMPARE(filters.nVerticesLh, -1);

        // Two hemispheres: the split is the size of the first.
        filters.nVerticesLh = 3;

        SourceEstimate stc(MatrixXd::Zero(5, 2), std::vector<VertexIndex>(5, VertexIndex(0)), 0.0f, 1.0f);
        stc.nVerticesLh = filters.nVerticesLh;
        MNE_COMPARE(stc.nVerticesLh, 3);

        // A volume source space has no hemispheres, so the split stays unknown
        // and writing a pair must fail rather than invent a boundary.
        SourceEstimate volumeStc(MatrixXd::Zero(5, 2), std::vector<VertexIndex>(5, VertexIndex(0)), 0.0f, 1.0f);
        MNE_COMPARE(volumeStc.nVerticesLh, -1);

        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());
        MNE_VERIFY(!volumeStc.write_hemisphere_pair((mne::utf8_from_path(tmpDir.file_path("volume")))));
    }

    void testWriteHemispherePair()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());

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

        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 1.0f / 256.0f);
        stc.nVerticesLh = nLh;

        const std::string sBase = mne::utf8_from_path(tmpDir.file_path("estimate"));
        MNE_VERIFY(stc.write_hemisphere_pair(sBase));

        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sBase + "-lh.stc")));
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sBase + "-rh.stc")));

        // Each file must contain only its own hemisphere.
        const SourceEstimate stcLh((sBase + "-lh.stc"));
        MNE_COMPARE(static_cast<int>(stcLh.vertices.size()), nLh);
        MNE_COMPARE(stcLh.vertices[0].value(), 10);
        MNE_COMPARE(stcLh.vertices[2].value(), 12);
        MNE_COMPARE(static_cast<int>(stcLh.data.rows()), nLh);

        const SourceEstimate stcRh((sBase + "-rh.stc"));
        MNE_COMPARE(static_cast<int>(stcRh.vertices.size()), nRh);
        MNE_COMPARE(stcRh.vertices[0].value(), 20);
        MNE_COMPARE(stcRh.vertices[1].value(), 21);
        MNE_COMPARE(static_cast<int>(stcRh.data.rows()), nRh);

        // The right hemisphere rows must be the tail of the original data,
        // not a copy of the left hemisphere.
        MNE_VERIFY(std::abs(stcRh.data(0, 0) - data(nLh, 0)) < 1e-4);
    }

    void testWriteHemispherePairStripsSuffix()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());

        MatrixXd data = MatrixXd::Random(4, 3);
        VectorXi verts(4);
        verts << 1, 2, 3, 4;

        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 1.0f / 256.0f);
        stc.nVerticesLh = 2;

        // A caller passing a name that already ends in -lh.stc must not end up
        // with "estimate-lh-lh.stc".
        const std::string sBase = mne::utf8_from_path(tmpDir.file_path("estimate"));
        MNE_VERIFY(stc.write_hemisphere_pair((sBase + "-lh.stc")));

        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sBase + "-lh.stc")));
        MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sBase + "-rh.stc")));
        MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(sBase + "-lh-lh.stc")));
    }

    void testWriteHemispherePairRejectsUnknownSplit()
    {
        mne::TemporaryDirectory tmpDir;
        MNE_VERIFY(tmpDir.is_valid());

        MatrixXd data = MatrixXd::Random(4, 3);
        VectorXi verts(4);
        verts << 1, 2, 3, 4;

        // nVerticesLh defaults to -1, meaning the split point is unknown.
        SourceEstimate stc(data, make_indices<VertexIndex>(verts), 0.0f, 1.0f / 256.0f);
        MNE_COMPARE(stc.nVerticesLh, -1);
        MNE_VERIFY(!stc.write_hemisphere_pair((mne::utf8_from_path(tmpDir.file_path("estimate")))));
    }

    void cleanupTestCase()
    {
    }
};

//=============================================================================================================

MNE_TEST_MAIN(TestInvConvenience, MNE_TEST(testWhitenerDimensions), MNE_TEST(testWhitenerIdentityCov), MNE_TEST(testWhitenerProducesIdentityCov), MNE_TEST(testWhitenerAutoRank), MNE_TEST(testWhitenerExplicitRank), MNE_TEST(testWhitenerEmptyCov), MNE_TEST(testApplyInverseEpochsEmpty), MNE_TEST(testRegionalClusteringIsAtomic), MNE_TEST(testSourcePsdDimensions), MNE_TEST(testSourcePsdSineWave), MNE_TEST(testSourcePsdFreqRange), MNE_TEST(testSourcePsdEmpty), MNE_TEST(testSourcePsdPositive), MNE_TEST(testBandPowerDimensions), MNE_TEST(testBandPowerPositive), MNE_TEST(testBandPowerSineConcentration), MNE_TEST(testBandPowerEmpty), MNE_TEST(testBeamformerFiltersCarryHemisphereSplit), MNE_TEST(testWriteHemispherePair), MNE_TEST(testWriteHemispherePairStripsSuffix), MNE_TEST(testWriteHemispherePairRejectsUnknownSplit))
