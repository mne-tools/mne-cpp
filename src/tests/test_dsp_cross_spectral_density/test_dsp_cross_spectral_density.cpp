//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_cross_spectral_density.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for Cross-Spectral Density (CSD) computation.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/tfr/cross_spectral_density.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QObject>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestDspCrossSpectralDensity
 *
 * @brief The TestDspCrossSpectralDensity class provides tests for CSD computation.
 */
class TestDspCrossSpectralDensity : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    // computeMultitaper
    void testMultitaperBasic();
    void testMultitaperDimensions();
    void testMultitaperHermitian();
    void testMultitaperDiagonalPositive();
    void testMultitaperMatchesMnePython_data();
    void testMultitaperMatchesMnePython();

    // computeFourier
    void testFourierBasic();
    void testFourierDimensions();
    void testFourierHermitian();
    void testFourierMatchesMnePython_data();
    void testFourierMatchesMnePython();

    // computeMorlet
    void testMorletBasic();
    void testMorletDimensions();
    void testMorletMatchesMnePython_data();
    void testMorletMatchesMnePython();

    // Frequency range filtering
    void testFreqRangeFiltering();

    void cleanupTestCase();
};

//=============================================================================================================

void TestDspCrossSpectralDensity::initTestCase()
{
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testMultitaperBasic()
{
    int nChannels = 3;
    // DPSS solve is slow under coverage instrumentation; keep N modest
    int nSamples = 256;
    double sfreq = 500.0;
    MatrixXd data = MatrixXd::Random(nChannels, nSamples);

    CrossSpectralDensity result = CrossSpectralDensity::multitaper(data, sfreq);

    QVERIFY(result.matCsd.rows() == nChannels);
    QVERIFY(result.matCsd.cols() == nChannels);
    QVERIFY(result.vecFreqs.size() > 0);
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testMultitaperDimensions()
{
    int nChannels = 4;
    // DPSS computation is O(N^3); keep nSamples modest to keep tests fast
    int nSamples = 512;
    double sfreq = 1000.0;
    MatrixXd data = MatrixXd::Random(nChannels, nSamples);

    CrossSpectralDensity result = CrossSpectralDensity::multitaper(data, sfreq);

    // Averaged CSD should be nChannels x nChannels
    QCOMPARE(static_cast<int>(result.matCsd.rows()), nChannels);
    QCOMPARE(static_cast<int>(result.matCsd.cols()), nChannels);

    // CSD-by-freq should have one matrix per frequency bin
    if (result.csdByFreq.size() > 0) {
        QCOMPARE(result.csdByFreq.size(), static_cast<int>(result.vecFreqs.size()));
        QCOMPARE(static_cast<int>(result.csdByFreq[0].rows()), nChannels);
        QCOMPARE(static_cast<int>(result.csdByFreq[0].cols()), nChannels);
    }
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testMultitaperHermitian()
{
    // CSD matrix should be Hermitian: CSD(i,j) = conj(CSD(j,i))
    int nChannels = 3;
    int nSamples = 256;
    double sfreq = 500.0;
    MatrixXd data = MatrixXd::Random(nChannels, nSamples);

    CrossSpectralDensity result = CrossSpectralDensity::multitaper(data, sfreq);

    for (int i = 0; i < nChannels; ++i) {
        for (int j = i + 1; j < nChannels; ++j) {
            std::complex<double> cij = result.matCsd(i, j);
            std::complex<double> cji = result.matCsd(j, i);
            QVERIFY(std::abs(cij - std::conj(cji)) < 1e-10);
        }
    }
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testMultitaperDiagonalPositive()
{
    // Auto-spectral density (diagonal) should be real and non-negative
    int nChannels = 3;
    int nSamples = 256;
    double sfreq = 500.0;
    MatrixXd data = MatrixXd::Random(nChannels, nSamples);

    CrossSpectralDensity result = CrossSpectralDensity::multitaper(data, sfreq);

    for (int i = 0; i < nChannels; ++i) {
        QVERIFY(result.matCsd(i, i).real() >= 0.0);
        QVERIFY(qAbs(result.matCsd(i, i).imag()) < 1e-10);
    }
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testFourierBasic()
{
    int nChannels = 2;
    int nSamples = 2048;
    double sfreq = 500.0;
    MatrixXd data = MatrixXd::Random(nChannels, nSamples);

    CrossSpectralDensity result = CrossSpectralDensity::fourier(data, sfreq);

    QVERIFY(result.matCsd.rows() == nChannels);
    QVERIFY(result.matCsd.cols() == nChannels);
    QVERIFY(result.vecFreqs.size() > 0);
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testFourierDimensions()
{
    int nChannels = 3;
    int nSamples = 1024;
    double sfreq = 500.0;
    int nFft = 256;

    MatrixXd data = MatrixXd::Random(nChannels, nSamples);
    CrossSpectralDensity result = CrossSpectralDensity::fourier(data, sfreq, 0.0, -1.0, nFft, 0.5);

    QCOMPARE(static_cast<int>(result.matCsd.rows()), nChannels);
    QCOMPARE(static_cast<int>(result.matCsd.cols()), nChannels);
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testFourierHermitian()
{
    int nChannels = 3;
    int nSamples = 1024;
    double sfreq = 500.0;
    MatrixXd data = MatrixXd::Random(nChannels, nSamples);

    CrossSpectralDensity result = CrossSpectralDensity::fourier(data, sfreq);

    for (int i = 0; i < nChannels; ++i) {
        for (int j = i + 1; j < nChannels; ++j) {
            std::complex<double> cij = result.matCsd(i, j);
            std::complex<double> cji = result.matCsd(j, i);
            QVERIFY(std::abs(cij - std::conj(cji)) < 1e-10);
        }
    }
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testMultitaperMatchesMnePython_data()
{
    // csd_multitaper runs the same per-epoch computation on an Epochs object.
    // Reference values produced by mne.time_frequency.csd_array_multitaper(X[None], 250.0) (mne 1.11):
    //   t = np.arange(256) / 250.0
    //   x0 = np.sin(2 * np.pi * 10 * t) + 0.3 * np.cos(2 * np.pi * 23 * t) + 0.5
    //   x1 = 0.5 * np.sin(2 * np.pi * 10 * t + 0.7) + 0.1 * t
    //   -> 128 frequencies from 0.9765625 Hz
    // Columns: C[0,0].real, C[1,1].real, C[0,1].real, C[0,1].imag
    QTest::addColumn<int>("freqIdx");
    QTest::addColumn<QList<double>>("expected");
    QTest::newRow("0.98 Hz") << 0 << QList<double>{8.109891216e-05, 0.0002244708389, -1.497689432e-06, -1.636377999e-05};
    QTest::newRow("9.77 Hz") << 9 << QList<double>{0.07014372543, 0.01770142371, 0.02696192086, -0.02268217081};
    QTest::newRow("23.4 Hz") << 23 << QList<double>{0.006175187056, 6.249414777e-06, 8.582335693e-06, 3.45020985e-05};
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testMultitaperMatchesMnePython()
{
    QFETCH(int, freqIdx);
    QFETCH(QList<double>, expected);

    const double sfreq = 250.0;
    MatrixXd data(2, 256);
    for (int n = 0; n < data.cols(); ++n) {
        const double t = n / sfreq;
        data(0, n) = std::sin(2.0 * std::numbers::pi * 10.0 * t) + 0.3 * std::cos(2.0 * std::numbers::pi * 23.0 * t) + 0.5;
        data(1, n) = 0.5 * std::sin(2.0 * std::numbers::pi * 10.0 * t + 0.7) + 0.1 * t;
    }

    const CrossSpectralDensity r = CrossSpectralDensity::multitaper(data, sfreq);
    QCOMPARE(r.vecFreqs.size(), 128);
    QCOMPARE(r.vecFreqs[0], 0.9765625);
    const MatrixXcd& c = r.csdByFreq[freqIdx];
    const double got[] = {c(0, 0).real(), c(1, 1).real(), c(0, 1).real(), c(0, 1).imag()};
    for (int i = 0; i < 4; ++i)
        QVERIFY2(std::abs(got[i] - expected[i]) <= 1e-6 * std::abs(expected[i]),
                 qPrintable(QString("value %1: %2 vs mne %3").arg(i).arg(got[i], 0, 'g', 10).arg(expected[i], 0, 'g', 10)));
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testFourierMatchesMnePython_data()
{
    // csd_fourier runs the same per-epoch computation on an Epochs object.
    // Reference values produced by mne.time_frequency.csd_array_fourier (mne 1.11) on the Welch segments as epochs:
    //   sf = 250.0; t = np.arange(512) / sf
    //   x0 = np.sin(2 * np.pi * 10 * t) + 0.3 * np.cos(2 * np.pi * 23 * t) + 0.5
    //   x1 = 0.5 * np.sin(2 * np.pi * 10 * t + 0.7) + 0.1 * t
    //   segs = np.stack([X[:, s:s + 128] for s in range(0, 385, 64)])
    //   csd_array_fourier(segs, sf, fmax=50.0)   -> 25 frequencies, 1.953125 ... 48.828125 Hz
    // Columns: C[0,0].real, C[1,1].real, C[0,1].real, C[0,1].imag
    QTest::addColumn<int>("freqIdx");
    QTest::addColumn<QList<double>>("expected");
    QTest::newRow("1.95 Hz") << 0 << QList<double>{4.629427274e-05, 3.543397771e-05, 1.807127146e-05, -3.177853984e-06};
    QTest::newRow("9.77 Hz") << 4 << QList<double>{0.1649685119, 0.0412394438, 0.0630856513, -0.05313576463};
    QTest::newRow("23.4 Hz") << 11 << QList<double>{0.01419135922, 1.17881121e-08, 1.556699547e-06, -9.239563099e-07};
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testFourierMatchesMnePython()
{
    QFETCH(int, freqIdx);
    QFETCH(QList<double>, expected);

    const double sfreq = 250.0;
    MatrixXd data(2, 512);
    for (int n = 0; n < data.cols(); ++n) {
        const double t = n / sfreq;
        data(0, n) = std::sin(2.0 * std::numbers::pi * 10.0 * t) + 0.3 * std::cos(2.0 * std::numbers::pi * 23.0 * t) + 0.5;
        data(1, n) = 0.5 * std::sin(2.0 * std::numbers::pi * 10.0 * t + 0.7) + 0.1 * t;
    }

    const CrossSpectralDensity r = CrossSpectralDensity::fourier(data, sfreq, 0.0, 50.0, 128, 0.5);
    QCOMPARE(r.vecFreqs.size(), 25);
    QCOMPARE(r.vecFreqs[0], 1.953125);
    const MatrixXcd& c = r.csdByFreq[freqIdx];
    const double got[] = {c(0, 0).real(), c(1, 1).real(), c(0, 1).real(), c(0, 1).imag()};
    for (int i = 0; i < 4; ++i)
        QVERIFY2(std::abs(got[i] - expected[i]) <= 1e-6 * std::abs(expected[i]),
                 qPrintable(QString("value %1: %2 vs mne %3").arg(i).arg(got[i], 0, 'g', 10).arg(expected[i], 0, 'g', 10)));
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testMorletBasic()
{
    int nChannels = 2;
    int nSamples = 1000;
    double sfreq = 500.0;
    RowVectorXd frequencies(3);
    frequencies << 10.0, 20.0, 30.0;

    MatrixXd data = MatrixXd::Random(nChannels, nSamples);
    CrossSpectralDensity result = CrossSpectralDensity::morlet(data, sfreq, frequencies);

    QVERIFY(result.matCsd.rows() == nChannels);
    QVERIFY(result.matCsd.cols() == nChannels);
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testMorletDimensions()
{
    int nChannels = 2;
    int nSamples = 1000;
    double sfreq = 500.0;
    RowVectorXd frequencies(5);
    frequencies << 5.0, 10.0, 15.0, 20.0, 25.0;

    MatrixXd data = MatrixXd::Random(nChannels, nSamples);
    CrossSpectralDensity result = CrossSpectralDensity::morlet(data, sfreq, frequencies);

    QCOMPARE(static_cast<int>(result.matCsd.rows()), nChannels);
    QCOMPARE(static_cast<int>(result.matCsd.cols()), nChannels);
    QCOMPARE(static_cast<int>(result.vecFreqs.size()), 5);
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testMorletMatchesMnePython_data()
{
    // csd_morlet runs the same per-epoch computation on an Epochs object.
    // Reference values produced by mne.time_frequency.csd_array_morlet (mne 1.11), csd.get_data(f):
    //   sf = 250.0; t = np.arange(400) / sf
    //   x0 = np.sin(2 * np.pi * 10 * t) + 0.3 * np.cos(2 * np.pi * 23 * t)
    //   x1 = 0.5 * np.sin(2 * np.pi * 10 * t + 0.7) + 0.1 * t
    //   csd_array_morlet(np.vstack([x0, x1])[None], sf, [10.0, 23.0], n_cycles=7)
    // Columns: C[0,0].real, C[1,1].real, C[0,1].real, C[0,1].imag
    QTest::addColumn<int>("freqIdx");
    QTest::addColumn<QList<double>>("expected");
    QTest::newRow("10 Hz") << 0 << QList<double>{0.1786966822, 0.04449223796, 0.0680768535, -0.05754203599};
    QTest::newRow("23 Hz") << 1 << QList<double>{0.007336678287, 1.566930062e-05, -5.955983278e-05, 1.401813802e-07};
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testMorletMatchesMnePython()
{
    QFETCH(int, freqIdx);
    QFETCH(QList<double>, expected);

    const double sfreq = 250.0;
    MatrixXd data(2, 400);
    for (int n = 0; n < data.cols(); ++n) {
        const double t = n / sfreq;
        data(0, n) = std::sin(2.0 * std::numbers::pi * 10.0 * t) + 0.3 * std::cos(2.0 * std::numbers::pi * 23.0 * t);
        data(1, n) = 0.5 * std::sin(2.0 * std::numbers::pi * 10.0 * t + 0.7) + 0.1 * t;
    }
    RowVectorXd frequencies(2);
    frequencies << 10.0, 23.0;

    const MatrixXcd c = CrossSpectralDensity::morlet(data, sfreq, frequencies).csdByFreq[freqIdx];
    const double got[] = {c(0, 0).real(), c(1, 1).real(), c(0, 1).real(), c(0, 1).imag()};
    for (int i = 0; i < 4; ++i)
        QVERIFY2(std::abs(got[i] - expected[i]) <= 1e-6 * std::abs(expected[i]),
                 qPrintable(QString("value %1: %2 vs mne %3").arg(i).arg(got[i], 0, 'g', 10).arg(expected[i], 0, 'g', 10)));
}

//=============================================================================================================

void TestDspCrossSpectralDensity::testFreqRangeFiltering()
{
    int nChannels = 2;
    // Keep nSamples small to avoid slow DPSS solve
    int nSamples = 512;
    double sfreq = 1000.0;
    MatrixXd data = MatrixXd::Random(nChannels, nSamples);

    CrossSpectralDensity resultFull = CrossSpectralDensity::multitaper(data, sfreq, 0.0, -1.0);
    CrossSpectralDensity resultBand = CrossSpectralDensity::multitaper(data, sfreq, 8.0, 30.0);

    // Band-limited result should have fewer frequency bins
    QVERIFY(resultBand.vecFreqs.size() <= resultFull.vecFreqs.size());

    // All frequencies should be within the requested range
    for (int i = 0; i < resultBand.vecFreqs.size(); ++i) {
        QVERIFY(resultBand.vecFreqs(i) >= 8.0 - 1.0);
        QVERIFY(resultBand.vecFreqs(i) <= 30.0 + 1.0);
    }
}

//=============================================================================================================

void TestDspCrossSpectralDensity::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestDspCrossSpectralDensity)
#include "test_dsp_cross_spectral_density.moc"
