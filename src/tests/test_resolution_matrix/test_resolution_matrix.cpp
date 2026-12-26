//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_resolution_matrix.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.3.0
 * @date     May, 2026
 * @brief    Tests for ResolutionMatrix (PSF/CTF analysis).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/inv/resolution_matrix.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>
#include <Eigen/SVD>
#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <format>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================

class TestResolutionMatrix
{
public:
    void initTestCase();
    void testComputeDimensions();
    void testIdentityInverse();
    void testPsfDimensions();
    void testCtfDimensions();
    void testPsfPeakAtSource();
    void testCtfPeakAtSource();
    void testPsfsBatch();
    void testCtfsBatch();
    void testSpatialSpread();
    void testPeakLocalisationError();
    void testMetricsMatchMnePython();
    void testDimensionMismatch();
    void testOutOfRange();
    void cleanupTestCase();

private:
    MatrixXd m_kernel;    // n_sources × n_channels
    MatrixXd m_leadField; // n_channels × n_sources
    MatrixXd m_resolution;
    int m_nSrc;
    int m_nCh;
};

//=============================================================================================================

void TestResolutionMatrix::initTestCase()
{
    m_nSrc = 20;
    m_nCh = 10;

    // Create a simple lead field and pseudo-inverse as kernel
    m_leadField = MatrixXd::Random(m_nCh, m_nSrc);

    // Kernel = pseudoinverse of lead field: (nSrc × nCh)
    m_kernel = m_leadField.bdcSvd<ComputeThinU | ComputeThinV>().solve(
        MatrixXd::Identity(m_nCh, m_nCh));

    m_resolution = ResolutionMatrix::compute(m_kernel, m_leadField);
}

//=============================================================================================================

void TestResolutionMatrix::testComputeDimensions()
{
    MNE_COMPARE(static_cast<int>(m_resolution.rows()), m_nSrc);
    MNE_COMPARE(static_cast<int>(m_resolution.cols()), m_nSrc);
}

//=============================================================================================================

void TestResolutionMatrix::testIdentityInverse()
{
    // When the kernel is the exact inverse and nCh == nSrc,
    // the resolution matrix should be identity
    int n = 5;
    MatrixXd L = MatrixXd::Random(n, n);
    MatrixXd K = L.inverse();
    MatrixXd R = ResolutionMatrix::compute(K, L);

    double diff = (R - MatrixXd::Identity(n, n)).norm();
    MNE_VERIFY2(diff < 1e-8, std::format("Exact inverse R != I, diff = {}", diff));
}

//=============================================================================================================

void TestResolutionMatrix::testPsfDimensions()
{
    VectorXd psf = ResolutionMatrix::getPsf(m_resolution, 0);
    MNE_COMPARE(static_cast<int>(psf.size()), m_nSrc);
}

//=============================================================================================================

void TestResolutionMatrix::testCtfDimensions()
{
    VectorXd ctf = ResolutionMatrix::getCtf(m_resolution, 0);
    MNE_COMPARE(static_cast<int>(ctf.size()), m_nSrc);
}

//=============================================================================================================

void TestResolutionMatrix::testPsfPeakAtSource()
{
    // For a reasonable inverse, the PSF should have its peak at or near the source
    // Use the identity case for a definitive test
    int n = 5;
    MatrixXd L = MatrixXd::Random(n, n);
    MatrixXd K = L.inverse();
    MatrixXd R = ResolutionMatrix::compute(K, L);

    for (int s = 0; s < n; ++s) {
        VectorXd psf = ResolutionMatrix::getPsf(R, s);
        Index peakIdx = 0;
        psf.cwiseAbs().maxCoeff(&peakIdx);
        MNE_COMPARE(static_cast<int>(peakIdx), s);
    }
}

//=============================================================================================================

void TestResolutionMatrix::testCtfPeakAtSource()
{
    int n = 5;
    MatrixXd L = MatrixXd::Random(n, n);
    MatrixXd K = L.inverse();
    MatrixXd R = ResolutionMatrix::compute(K, L);

    for (int s = 0; s < n; ++s) {
        VectorXd ctf = ResolutionMatrix::getCtf(R, s);
        Index peakIdx = 0;
        ctf.cwiseAbs().maxCoeff(&peakIdx);
        MNE_COMPARE(static_cast<int>(peakIdx), s);
    }
}

//=============================================================================================================

void TestResolutionMatrix::testPsfsBatch()
{
    // A rectangular matrix distinguishes the number of true sources from the number of estimates.
    const auto& resolution = m_kernel;
    const int last = static_cast<int>(resolution.cols()) - 1;
    VectorXi idx(5);
    idx << last, -1, 0, last + 1, last;

    MatrixXd psfs = ResolutionMatrix::getPsfs(resolution, idx);
    MNE_COMPARE(psfs.rows(), resolution.rows());
    MNE_COMPARE(psfs.cols(), idx.size());
    MNE_VERIFY(psfs.col(0) == resolution.col(last));
    MNE_VERIFY(psfs.col(1).isZero());
    MNE_VERIFY(psfs.col(2) == ResolutionMatrix::getPsf(resolution, 0));
    MNE_VERIFY(psfs.col(3).isZero());
    MNE_VERIFY(psfs.col(4) == psfs.col(0));
}

//=============================================================================================================

void TestResolutionMatrix::testCtfsBatch()
{
    const auto& resolution = m_kernel;
    const int last = static_cast<int>(resolution.rows()) - 1;
    VectorXi idx(5);
    idx << last, last + 1, 3, -1, last;

    MatrixXd ctfs = ResolutionMatrix::getCtfs(resolution, idx);
    MNE_COMPARE(ctfs.rows(), idx.size());
    MNE_COMPARE(ctfs.cols(), resolution.cols());
    MNE_VERIFY(ctfs.row(0) == resolution.row(last));
    MNE_VERIFY(ctfs.row(1).isZero());
    MNE_VERIFY(ctfs.row(2) == resolution.row(3));
    MNE_VERIFY(ctfs.row(3).isZero());
    MNE_VERIFY(ctfs.row(4) == ctfs.row(0));
}

//=============================================================================================================

void TestResolutionMatrix::testSpatialSpread()
{
    MatrixXd R = MatrixXd::Identity(3, 3);
    MatrixX3d pos(3, 3);
    pos << 0, 0, 0, 3, 4, 0, 3, 0, 0;
    MNE_VERIFY(ResolutionMatrix::spatialSpread(R, pos).isZero());
    MNE_VERIFY(ResolutionMatrix::peakLocalisationError(R, pos).isZero());

    // A signed PSF with its peak 5 cm from source 0. A change of amplitude units cannot
    // change either RMS distance from the source or mean distance from the peak.
    for (const double scale : {1.0, 1e-18, 2e307}) {
        R.setZero();
        R(0, 0) = 3 * scale;
        R(1, 0) = -4 * scale;
        const auto spread = ResolutionMatrix::spatialSpread(R, pos);
        MNE_COMPARE(spread.size(), 3);
        MNE_COMPARE(spread[0], 4.0); // sqrt(16 * 25 / (9 + 16))
        MNE_COMPARE(spread[1], 0.0);
        MNE_COMPARE(spread[2], 0.0);
        const auto psf = ResolutionMatrix::getPsf(R, 0);
        const int peak = ResolutionMatrix::findPeakIndex(psf);
        MNE_COMPARE(peak, 1);
        MNE_COMPARE(ResolutionMatrix::spatialDispersion(psf, pos, peak), 15.0 / 7.0);
    }
    MNE_COMPARE(ResolutionMatrix::spatialDispersion(ResolutionMatrix::getPsf(R, 1), pos, 1), 0.0);
    MNE_COMPARE(ResolutionMatrix::spatialDispersion({}, {}, 0), 0.0);
}

//=============================================================================================================

void TestResolutionMatrix::testPeakLocalisationError()
{
    // MNE-Python 1.13.2 resolution_metrics: peak_err on R and sd_ext on the per-location
    // norms of its XYZ triplets. Source order: LH vertices 1, 3 then RH vertex 2, in cm.
    MatrixX3d pos(3, 3);
    pos << 0, 0, 0, 3, 4, 0, 3, 0, 0;
    MatrixXd R = MatrixXd::Zero(9, 3);
    R(1, 0) = 4.5;
    R(3, 0) = -3;
    R(5, 0) = 4; // The vector peak is at source 1, not the largest individual component at 0.
    R(5, 1) = 2;
    R(7, 1) = -3;
    R(6, 2) = 4;
    R(0, 2) = -5;

    const auto ple = ResolutionMatrix::peakLocalisationError(R, pos);
    MNE_COMPARE(ple.size(), 3);
    MNE_COMPARE(ple[0], 5.0);
    MNE_COMPARE(ple[1], 4.0);
    MNE_COMPARE(ple[2], 3.0);
    const auto spread = ResolutionMatrix::spatialSpread(R, pos);
    MNE_COMPARE(spread.size(), 3);
    MNE_COMPARE(spread[0], 3.7164707312358316);
    MNE_COMPARE(spread[1], 3.328201177351375);
    MNE_COMPARE(spread[2], 2.3426064283290913);

    R.resize(4, 3);
    MNE_VERIFY(ResolutionMatrix::peakLocalisationError(R, pos).size() == 0);
    MNE_VERIFY(ResolutionMatrix::spatialSpread(R, pos).size() == 0);
    R.resize(4, 4);
    MNE_VERIFY(ResolutionMatrix::peakLocalisationError(R, pos).size() == 0);
    MNE_VERIFY(ResolutionMatrix::spatialSpread(R, pos).size() == 0);
}

//=============================================================================================================

void TestResolutionMatrix::testMetricsMatchMnePython()
{
    // Reference values produced by mne.minimum_norm.resolution_metrics (mne 1.11), via its _localisation_error and
    // _spatial_extent with the source locations below in metres (mne reports cm):
    //   R[i, j] = sin(1.3 i + 0.7 j) + 2 (i == j); R[4, 1] = 3.5
    //   pos[k] = 0.05 * (cos(0.9 k), sin(0.9 k), 0.1 k)
    // CTF metrics are the PSF metrics of R^T.
    const int n = 6;
    MatrixXd R(n, n);
    MatrixX3d posCm(n, 3);
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j)
            R(i, j) = std::sin(1.3 * i + 0.7 * j) + (i == j ? 2.0 : 0.0);
        posCm.row(i) << 5.0 * std::cos(0.9 * i), 5.0 * std::sin(0.9 * i), 0.5 * i;
    }
    R(4, 1) = 3.5;

    const VectorXd psfPeak = (VectorXd(n) << 0, 9.87185935378, 0, 0, 0, 0).finished();
    const VectorXd psfSd = (VectorXd(n) << 4.97453964319, 7.63115913768, 6.34498537097, 4.8744455778, 3.33926452767, 6.10541101403).finished();
    const VectorXd ctfPeak = (VectorXd(n) << 0, 0, 0, 0, 9.87185935378, 0).finished();
    const VectorXd ctfSd = (VectorXd(n) << 5.02001029439, 4.08609119997, 4.70357224416, 5.35444309551, 7.47929357294, 6.7224570419).finished();

    MNE_VERIFY((ResolutionMatrix::peakLocalisationError(R, posCm) - psfPeak).cwiseAbs().maxCoeff() < 1e-9);
    MNE_VERIFY((ResolutionMatrix::peakLocalisationError(R.transpose(), posCm) - ctfPeak).cwiseAbs().maxCoeff() < 1e-9);
    const VectorXd sd = ResolutionMatrix::spatialSpread(R, posCm);
    MNE_VERIFY2((sd - psfSd).cwiseAbs().maxCoeff() < 1e-9, std::format("{:.12g}", sd[0]));
    MNE_VERIFY((ResolutionMatrix::spatialSpread(R.transpose(), posCm) - ctfSd).cwiseAbs().maxCoeff() < 1e-9);
}

//=============================================================================================================

void TestResolutionMatrix::testDimensionMismatch()
{
    MatrixXd K(3, 5);
    MatrixXd L(4, 3); // Mismatch: K.cols()=5 != L.rows()=4

    MatrixXd R = ResolutionMatrix::compute(K, L);
    MNE_VERIFY(R.size() == 0);
}

//=============================================================================================================

void TestResolutionMatrix::testOutOfRange()
{
    VectorXd psf = ResolutionMatrix::getPsf(m_resolution, -1);
    MNE_VERIFY(psf.size() == 0);

    VectorXd ctf = ResolutionMatrix::getCtf(m_resolution, 9999);
    MNE_VERIFY(ctf.size() == 0);
    MNE_VERIFY(ResolutionMatrix::getPsf(m_resolution, m_nSrc).size() == 0);
    MNE_VERIFY(ResolutionMatrix::getCtf(m_resolution, -1).size() == 0);
}

//=============================================================================================================

void TestResolutionMatrix::cleanupTestCase()
{
}

MNE_TEST_MAIN(TestResolutionMatrix, MNE_TEST(testComputeDimensions), MNE_TEST(testIdentityInverse), MNE_TEST(testPsfDimensions), MNE_TEST(testCtfDimensions), MNE_TEST(testPsfPeakAtSource), MNE_TEST(testCtfPeakAtSource), MNE_TEST(testPsfsBatch), MNE_TEST(testCtfsBatch), MNE_TEST(testSpatialSpread), MNE_TEST(testPeakLocalisationError), MNE_TEST(testMetricsMatchMnePython), MNE_TEST(testDimensionMismatch), MNE_TEST(testOutOfRange))
