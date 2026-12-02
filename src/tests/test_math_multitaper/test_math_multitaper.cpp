// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include <QtTest/QtTest>
#include <Eigen/Dense>
#include <mne/math/multitaper.h>
#include <cmath>
#include <numbers>

using namespace mne;
using namespace Eigen;

class TestMathMultitaper : public QObject
{
    Q_OBJECT

private slots:
    void testGenerateTapersHanningProperties()
    {
        QPair<MatrixXd, VectorXd> tapResult = Multitaper::generateTapers(64, "hanning");
        MatrixXd hann = tapResult.first;
        QCOMPARE(hann.rows(), 1);
        QCOMPARE(hann.cols(), 64);
        // Hanning is symmetric
        for (int i = 0; i < 32; ++i) {
            QVERIFY(std::abs(hann(0, i) - hann(0, 63 - i)) < 1e-10);
        }
        // Maximum at center (window is L2-normalized so peak is ~0.2, not 1.0)
        double maxVal = hann.row(0).maxCoeff();
        QVERIFY(hann(0, 31) > maxVal * 0.9);
        QVERIFY(hann(0, 32) > maxVal * 0.9);
        // Ends near zero
        QVERIFY(hann(0, 0) < 0.01);
    }

    void testGenerateTapersHanningSmall()
    {
        QPair<MatrixXd, VectorXd> tapResult = Multitaper::generateTapers(8, "hanning");
        QCOMPARE(tapResult.first.cols(), 8);
    }

    void testGenerateTapersQString()
    {
        QPair<MatrixXd, VectorXd> result = Multitaper::generateTapers(64, "hanning");
        QCOMPARE(result.first.cols(), 64);
        QVERIFY(result.first.rows() >= 1);
        QCOMPARE(result.second.size(), result.first.rows());
    }

    void testGenerateTapersStdString()
    {
        std::pair<MatrixXd, VectorXd> result = Multitaper::generateTapers(64, std::string("hanning"));
        QCOMPARE(result.first.cols(), 64);
        QVERIFY(result.first.rows() >= 1);
    }

    void testGenerateTapersOnes()
    {
        QPair<MatrixXd, VectorXd> result = Multitaper::generateTapers(32, "ones");
        QCOMPARE(result.first.cols(), 32);
        // "ones" taper should have all ones (or near constant)
    }

    void testCalculateFFTFreqs()
    {
        VectorXd freqs = Multitaper::calculateFFTFreqs(128, 1000.0);
        QCOMPARE(freqs.size(), 65); // N/2+1 (half spectrum)
        // First element is DC = 0 Hz
        QVERIFY(std::abs(freqs(0)) < 1e-10);
        // Frequency resolution is sFreq/Nfft = 1000/128 ≈ 7.8125
        QVERIFY(std::abs(freqs(1) - (1000.0 / 128.0)) < 0.01);
    }

    void testCalculateFFTFreqs256()
    {
        VectorXd freqs = Multitaper::calculateFFTFreqs(256, 500.0);
        QCOMPARE(freqs.size(), 129); // N/2+1 (half spectrum)
        QVERIFY(std::abs(freqs(0)) < 1e-10);
    }

    void testCalculateFFTFreqsMatchesMnePython()
    {
        // Reference values produced by mne.time_frequency.stftfreq(10, 250.0) and stftfreq(9, 250.0) (mne 1.11)
        const VectorXd even = Multitaper::calculateFFTFreqs(10, 250.0);
        QVERIFY((even - (VectorXd(6) << 0.0, 25.0, 50.0, 75.0, 100.0, 125.0).finished()).cwiseAbs().maxCoeff() < 1e-12);
        const VectorXd odd = Multitaper::calculateFFTFreqs(9, 250.0);
        QVERIFY((odd - (VectorXd(5) << 0.0, 27.777777777777775, 55.55555555555555, 83.33333333333333, 111.1111111111111).finished())
                    .cwiseAbs()
                    .maxCoeff() < 1e-12);
    }

    void testComputeTaperedSpectraRow()
    {
        int N = 64;
        RowVectorXd data = RowVectorXd::Random(N);
        QPair<MatrixXd, VectorXd> tapResult = Multitaper::generateTapers(N, "hanning");
        MatrixXd tapers = tapResult.first;
        int iNfft = N;

        MatrixXcd result = Multitaper::computeTaperedSpectraRow(data, tapers, iNfft);
        // Result should be nTapers x (iNfft/2+1) for half spectrum
        QCOMPARE(result.rows(), tapers.rows());
        QCOMPARE(result.cols(), int(floor(iNfft / 2.0)) + 1);
    }

    void testComputeTaperedSpectraRowSameLength()
    {
        // Test with varying lengths (no zero-padding to avoid Eigen FFT row-vector bug)
        int N = 128;
        RowVectorXd data = RowVectorXd::Random(N);
        QPair<MatrixXd, VectorXd> tapResult = Multitaper::generateTapers(N, "hanning");
        MatrixXd tapers = tapResult.first;

        MatrixXcd result = Multitaper::computeTaperedSpectraRow(data, tapers, N);
        QCOMPARE(result.cols(), int(floor(N / 2.0)) + 1); // half spectrum
        QCOMPARE(result.rows(), tapers.rows());
    }

    void testComputeTaperedSpectraMatrixSequential()
    {
        int nChannels = 4;
        int N = 128;
        MatrixXd data = MatrixXd::Random(nChannels, N);
        QPair<MatrixXd, VectorXd> tapResult = Multitaper::generateTapers(N, "hanning");
        MatrixXd tapers = tapResult.first;
        int iNfft = N;

        std::vector<MatrixXcd> result = Multitaper::computeTaperedSpectraMatrix(
            data, tapers, iNfft, false /* sequential */);
        QCOMPARE(result.size(), static_cast<std::size_t>(nChannels));
        for (int ch = 0; ch < nChannels; ++ch) {
            QCOMPARE(result[ch].cols(), int(floor(iNfft / 2.0)) + 1); // half spectrum
        }
    }

    void testComputeTaperedSpectraMatrixParallel()
    {
        int nChannels = 4;
        int N = 128;
        MatrixXd data = MatrixXd::Random(nChannels, N);
        QPair<MatrixXd, VectorXd> tapResult = Multitaper::generateTapers(N, "hanning");
        MatrixXd tapers = tapResult.first;
        int iNfft = N;

        std::vector<MatrixXcd> result = Multitaper::computeTaperedSpectraMatrix(
            data, tapers, iNfft, true /* parallel */);
        QCOMPARE(result.size(), static_cast<std::size_t>(nChannels));
    }

    void testPsdFromTaperedSpectra()
    {
        int N = 64;
        RowVectorXd data = RowVectorXd::Random(N);
        QPair<MatrixXd, VectorXd> tapResult = Multitaper::generateTapers(N, "hanning");
        MatrixXcd tapSpectra = Multitaper::computeTaperedSpectraRow(data, tapResult.first, N);

        RowVectorXd psd = Multitaper::psdFromTaperedSpectra(
            tapSpectra, tapResult.second, N, 1000.0);

        QCOMPARE(psd.size(), int(floor(N / 2.0)) + 1); // half spectrum
        // PSD values should be non-negative
        for (int i = 0; i < psd.size(); ++i) {
            QVERIFY(psd(i) >= 0.0);
        }
    }

    void testCsdFromTaperedSpectra()
    {
        int N = 64;
        RowVectorXd data1 = RowVectorXd::Random(N);
        RowVectorXd data2 = RowVectorXd::Random(N);
        QPair<MatrixXd, VectorXd> tapResult = Multitaper::generateTapers(N, "hanning");

        MatrixXcd tapSpectra1 = Multitaper::computeTaperedSpectraRow(data1, tapResult.first, N);
        MatrixXcd tapSpectra2 = Multitaper::computeTaperedSpectraRow(data2, tapResult.first, N);

        RowVectorXcd csd = Multitaper::csdFromTaperedSpectra(
            tapSpectra1, tapSpectra2,
            tapResult.second, tapResult.second,
            N, 1000.0);

        QCOMPARE(csd.size(), int(floor(N / 2.0)) + 1); // half spectrum
    }

    void testMismatchedInputsGiveEmptyResults()
    {
        const int N = 32;
        const auto [tapers, weights] = Multitaper::generateTapers(N, "hanning");
        const RowVectorXd data = RowVectorXd::Random(N);

        QCOMPARE(Multitaper::computeTaperedSpectraRow(RowVectorXd::Random(N + 1), tapers, 2 * N).size(), Index(0));
        QCOMPARE(Multitaper::computeTaperedSpectraRow(data, tapers, N - 1).size(), Index(0));

        const MatrixXcd spectra = Multitaper::computeTaperedSpectraRow(data, tapers, N);
        const MatrixXcd twoTapers = MatrixXcd::Zero(2, spectra.cols());
        const MatrixXcd narrower = MatrixXcd::Zero(spectra.rows(), spectra.cols() - 1);
        const VectorXd twoWeights = VectorXd::Ones(2);

        QCOMPARE(Multitaper::psdFromTaperedSpectra(spectra, twoWeights, N, 1000.0).size(), Index(0));
        QCOMPARE(Multitaper::csdFromTaperedSpectra(spectra, twoTapers, weights, weights, N, 1000.0).size(), Index(0));
        QCOMPARE(Multitaper::csdFromTaperedSpectra(spectra, narrower, weights, weights, N, 1000.0).size(), Index(0));
        QCOMPARE(Multitaper::csdFromTaperedSpectra(spectra, spectra, twoWeights, weights, N, 1000.0).size(), Index(0));
        QCOMPARE(Multitaper::csdFromTaperedSpectra(spectra, spectra, weights, twoWeights, N, 1000.0).size(), Index(0));
    }

    void testUnknownWindowFallsBackToHanning()
    {
        const auto [tapers, weights] = Multitaper::generateTapers(16, "kaiser");
        QVERIFY(tapers.isApprox(Multitaper::generateTapers(16, "hanning").first));
        QCOMPARE(weights.size(), Index(1));
    }

    void testPsdParseval()
    {
        // For a pure sine, PSD should have a peak at the sine frequency
        int N = 256;
        double sFreq = 1000.0;
        double fSine = 100.0;
        RowVectorXd data(N);
        for (int i = 0; i < N; ++i) {
            data(i) = std::sin(2.0 * std::numbers::pi * fSine * i / sFreq);
        }

        QPair<MatrixXd, VectorXd> tapResult = Multitaper::generateTapers(N, "hanning");
        MatrixXcd tapSpectra = Multitaper::computeTaperedSpectraRow(data, tapResult.first, N);
        RowVectorXd psd = Multitaper::psdFromTaperedSpectra(tapSpectra, tapResult.second, N, sFreq);

        // Find peak
        int peakIdx = 0;
        double peakVal = psd(0);
        VectorXd freqs = Multitaper::calculateFFTFreqs(N, sFreq);
        for (int i = 1; i < N / 2; ++i) {
            if (psd(i) > peakVal) {
                peakVal = psd(i);
                peakIdx = i;
            }
        }
        // Peak should be near 100 Hz
        double peakFreq = freqs(peakIdx);
        QVERIFY(std::abs(peakFreq - fSine) < 2.0 * sFreq / N);
    }

    void testAutoCorrelation()
    {
        // Verify CSD function can be called with same spectrum as seed and target
        int N = 64;
        RowVectorXd data = RowVectorXd::Random(N);
        QPair<MatrixXd, VectorXd> tapResult = Multitaper::generateTapers(N, "hanning");
        MatrixXcd tapSpectra = Multitaper::computeTaperedSpectraRow(data, tapResult.first, N);

        RowVectorXcd csd = Multitaper::csdFromTaperedSpectra(
            tapSpectra, tapSpectra,
            tapResult.second, tapResult.second,
            N, 1000.0);

        QCOMPARE(csd.size(), int(floor(N / 2.0)) + 1); // half spectrum
        // Auto-CSD should have non-negative real parts
        for (int i = 0; i < csd.size(); ++i) {
            QVERIFY(csd(i).real() >= -1e-6);
        }
    }
};

QTEST_GUILESS_MAIN(TestMathMultitaper)
#include "test_math_multitaper.moc"
