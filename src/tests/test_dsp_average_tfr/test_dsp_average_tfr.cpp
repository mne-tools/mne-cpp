//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_dsp_average_tfr.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     March, 2026
 * @brief    Unit tests for AverageTFR.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/tfr/average_tfr.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>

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
// TEST CLASS
//=============================================================================================================

class TestAverageTFR : public QObject
{
    Q_OBJECT

private slots:
    // Output shape
    void testOutputRows();
    void testOutputCols();
    void testFreqsStored();

    // Power properties
    void testPowerNonNegative();
    void testPowerFinite();
    void testSinePowerPeakFrequency();
    void testSinePowerTemporalMean();

    // Number of cycles
    void testMoreCyclesBetterFrequencyResolution();
    void testFewerCyclesBetterTimeResolution();

    // Multi-channel
    void testMultiChannelCount();
    void testMultiChannelPicks();
    void testMultiChannelMatchesSingle();

    // MNE-Python
    void testPowerMatchesMnePython_data();
    void testPowerMatchesMnePython();
    void testWaveletMatchesMnePython_data();
    void testWaveletMatchesMnePython();
};

//=============================================================================================================

static RowVectorXd makeSine(double dFreq, double dSFreq, int nSamples, double dAmpl = 1.0)
{
    RowVectorXd v(nSamples);
    for (int n = 0; n < nSamples; ++n)
        v[n] = dAmpl * std::sin(2.0 * std::numbers::pi * dFreq * n / dSFreq);
    return v;
}

//=============================================================================================================

void TestAverageTFR::testOutputRows()
{
    RowVectorXd freqs = RowVectorXd::LinSpaced(8, 4.0, 40.0);
    auto r = AverageTFR::morlet(makeSine(10.0, 250.0, 1000), 250.0, freqs);
    QCOMPARE(r.tfrData[0].rows(), 8);
}

//=============================================================================================================

void TestAverageTFR::testOutputCols()
{
    const int nSamp = 1234;
    RowVectorXd freqs = RowVectorXd::LinSpaced(4, 5.0, 20.0);
    auto r = AverageTFR::morlet(makeSine(10.0, 200.0, nSamp), 200.0, freqs);
    QCOMPARE(r.tfrData[0].cols(), nSamp);
}

//=============================================================================================================

void TestAverageTFR::testFreqsStored()
{
    RowVectorXd freqs = RowVectorXd::LinSpaced(10, 1.0, 50.0);
    auto r = AverageTFR::morlet(makeSine(25.0, 500.0, 2000), 500.0, freqs);
    QCOMPARE(r.vecFreqs.cols(), freqs.cols());
    QVERIFY((r.vecFreqs - freqs).norm() < 1e-10);
}

//=============================================================================================================

void TestAverageTFR::testPowerNonNegative()
{
    RowVectorXd freqs = RowVectorXd::LinSpaced(6, 5.0, 30.0);
    auto r = AverageTFR::morlet(makeSine(15.0, 300.0, 3000), 300.0, freqs);
    QVERIFY((r.tfrData[0].array() >= 0.0).all());
}

//=============================================================================================================

void TestAverageTFR::testPowerFinite()
{
    RowVectorXd freqs = RowVectorXd::LinSpaced(6, 5.0, 30.0);
    auto r = AverageTFR::morlet(RowVectorXd::Random(2000), 500.0, freqs);
    QVERIFY(r.tfrData[0].allFinite());
}

//=============================================================================================================

void TestAverageTFR::testSinePowerPeakFrequency()
{
    // A sine at 20 Hz should produce maximum mean power at the 20 Hz row
    const double dSFreq = 500.0;
    const double dFreq = 20.0;
    const int nSamp = 5000;
    RowVectorXd sig = makeSine(dFreq, dSFreq, nSamp);

    // Frequencies 5, 10, 15, 20, 25, 30, 35, 40 Hz
    RowVectorXd freqs = RowVectorXd::LinSpaced(8, 5.0, 40.0);
    auto r = AverageTFR::morlet(sig, dSFreq, freqs);

    // Mean power per frequency
    RowVectorXd meanPow = r.tfrData[0].rowwise().mean().transpose();
    int peakRow = 0;
    meanPow.maxCoeff(&peakRow);

    // Allow ±1 frequency bin tolerance
    QVERIFY(std::abs(r.vecFreqs[peakRow] - dFreq) <= (freqs[1] - freqs[0]) + 1e-6);
}

//=============================================================================================================

void TestAverageTFR::testSinePowerTemporalMean()
{
    // For a stationary sine the mean power should not vary much over time
    const double dSFreq = 500.0;
    const double dFreq = 30.0;
    const int nSamp = 5000;
    RowVectorXd sig = makeSine(dFreq, dSFreq, nSamp);

    RowVectorXd freqs(1);
    freqs << dFreq;
    auto r = AverageTFR::morlet(sig, dSFreq, freqs);

    // Ignore first/last 100 samples (edge artefacts)
    RowVectorXd mid = r.tfrData[0].row(0).segment(100, nSamp - 200);
    auto amp = mid.array().sqrt();
    double ampMean = amp.mean();
    double ampStd = std::sqrt((amp - ampMean).square().mean());
    double cv = ampMean == 0.0 ? 0.0 : ampStd / ampMean;
    QVERIFY(cv < 0.10); // coefficient of variation < 10 %
}

//=============================================================================================================

void TestAverageTFR::testMoreCyclesBetterFrequencyResolution()
{
    // Higher nCycles → sharper frequency peak
    const double dSFreq = 500.0;
    const int nSamp = 8000;
    // Two close frequencies
    RowVectorXd sig(nSamp);
    for (int n = 0; n < nSamp; ++n)
        sig[n] = std::sin(2.0 * std::numbers::pi * 20.0 * n / dSFreq) + std::sin(2.0 * std::numbers::pi * 25.0 * n / dSFreq);

    RowVectorXd freqs = RowVectorXd::LinSpaced(20, 10.0, 40.0);

    auto rFew = AverageTFR::morlet(sig, dSFreq, freqs, 3.0);
    auto rMany = AverageTFR::morlet(sig, dSFreq, freqs, 14.0);

    // Sharper peak → lower variance across mean-power bins (relative to total)
    RowVectorXd powFew = rFew.tfrData[0].rowwise().mean().transpose();
    RowVectorXd powMany = rMany.tfrData[0].rowwise().mean().transpose();

    double varFew = (powFew.array() - powFew.mean()).square().mean();
    double varMany = (powMany.array() - powMany.mean()).square().mean();

    QVERIFY(varMany > varFew); // more cycles → more pronounced frequency peaks
}

//=============================================================================================================

void TestAverageTFR::testFewerCyclesBetterTimeResolution()
{
    // Fewer nCycles → shorter Gaussian envelope → power rises faster at burst onset.
    // Test: at a fixed time shortly after burst onset, the 3-cycle power (relative to
    // its own max) should be closer to maximum than the 14-cycle power.
    const double dSFreq = 500.0;
    const int nSamp = 4000;
    const int onsetSmp = 1500;

    // 20 Hz burst from onsetSmp to end (long enough that both wavelets reach full power)
    RowVectorXd sig = RowVectorXd::Zero(nSamp);
    for (int n = onsetSmp; n < nSamp - 200; ++n)
        sig[n] = std::sin(2.0 * std::numbers::pi * 20.0 * n / dSFreq);

    RowVectorXd freqs(1);
    freqs << 20.0;

    // 3-cycle wavelet: sigma_t ≈ 24 ms → halfLen ≈ 48 samples at 500 Hz
    // 14-cycle wavelet: sigma_t ≈ 111 ms → halfLen ≈ 223 samples at 500 Hz
    auto rFew = AverageTFR::morlet(sig, dSFreq, freqs, 3.0);
    auto rMany = AverageTFR::morlet(sig, dSFreq, freqs, 14.0);

    const RowVectorXd& powFew = rFew.tfrData[0].row(0);
    const RowVectorXd& powMany = rMany.tfrData[0].row(0);

    // Probe 80 samples after onset (well within the 3-cycle rise but mid-rise for 14-cycle)
    const int probeIdx = onsetSmp + 80;
    double ratioFew = powFew[probeIdx] / powFew.maxCoeff();
    double ratioMany = powMany[probeIdx] / powMany.maxCoeff();

    // With fewer cycles the power reaches its peak faster → higher ratio at the probe point
    QVERIFY(ratioFew > ratioMany);
}

//=============================================================================================================

void TestAverageTFR::testMultiChannelCount()
{
    const int nCh = 6;
    const int nSamp = 2000;
    MatrixXd mat = MatrixXd::Random(nCh, nSamp);
    RowVectorXd freqs = RowVectorXd::LinSpaced(5, 5.0, 25.0);

    auto results = AverageTFR::morlet(mat, 300.0, freqs);
    QCOMPARE(results.tfrData.size(), std::size_t(nCh));
}

//=============================================================================================================

void TestAverageTFR::testMultiChannelPicks()
{
    const int nCh = 8;
    MatrixXd mat = MatrixXd::Random(nCh, 2000);
    RowVectorXd freqs = RowVectorXd::LinSpaced(4, 4.0, 20.0);

    RowVectorXi picks(3);
    picks << 1, 3, 7;
    auto results = AverageTFR::morlet(mat, 300.0, freqs, 7.0, picks);
    QCOMPARE(results.tfrData.size(), std::size_t(3));
}

//=============================================================================================================

void TestAverageTFR::testMultiChannelMatchesSingle()
{
    const int nCh = 4;
    const int nSamp = 1500;
    MatrixXd mat = MatrixXd::Random(nCh, nSamp);
    RowVectorXd freqs = RowVectorXd::LinSpaced(5, 5.0, 25.0);
    const double sfreq = 300.0;

    auto multi = AverageTFR::morlet(mat, sfreq, freqs);

    for (int ch = 0; ch < nCh; ++ch) {
        auto single = AverageTFR::morlet(mat.row(ch), sfreq, freqs);
        QVERIFY((multi.tfrData[std::size_t(ch)] - single.tfrData[0]).norm() < 1e-8);
    }
}

//=============================================================================================================

void TestAverageTFR::testPowerMatchesMnePython_data()
{
    // tfr_morlet computes the same per-epoch power on an Epochs object.
    // Reference values produced by mne.time_frequency.tfr_array_morlet (mne 1.11), samples 0, 60, 250, 499:
    //   sf = 250.0; t = np.arange(500) / sf
    //   x = np.sin(2 * np.pi * 10 * t) + 0.5 * np.sin(2 * np.pi * 23 * t + 0.3) + 0.2 * t
    //   p = tfr_array_morlet(x[None, None], sf, [10.0, 15.0, 23.0], output="power")[0, 0]
    QTest::addColumn<int>("row");
    QTest::addColumn<QList<double>>("expected");
    QTest::newRow("10 Hz") << 0 << QList<double>{12.3097798, 47.80353016, 49.36653766, 11.20795857};
    QTest::newRow("15 Hz") << 1 << QList<double>{0.4503071859, 0.1422200775, 0.1441309193, 0.4004831822};
    QTest::newRow("23 Hz") << 2 << QList<double>{1.273866911, 5.370161733, 5.374111133, 1.190624655};
}

//=============================================================================================================

void TestAverageTFR::testPowerMatchesMnePython()
{
    QFETCH(int, row);
    QFETCH(QList<double>, expected);

    const double sfreq = 250.0;
    RowVectorXd x(500);
    for (int n = 0; n < x.size(); ++n) {
        const double t = n / sfreq;
        x[n] = std::sin(2.0 * std::numbers::pi * 10.0 * t) + 0.5 * std::sin(2.0 * std::numbers::pi * 23.0 * t + 0.3) + 0.2 * t;
    }
    RowVectorXd freqs(3);
    freqs << 10.0, 15.0, 23.0;

    const AverageTFR r = AverageTFR::morlet(x, sfreq, freqs);
    const int samples[] = {0, 60, 250, 499};
    for (int i = 0; i < 4; ++i) {
        const double got = r.tfrData[0](row, samples[i]);
        QVERIFY2(std::abs(got - expected[i]) <= 1e-6 * expected[i],
                 qPrintable(QString("sample %1: %2 vs mne %3").arg(samples[i]).arg(got, 0, 'g', 10).arg(expected[i], 0, 'g', 10)));
    }
}

//=============================================================================================================

void TestAverageTFR::testWaveletMatchesMnePython_data()
{
    // Reference values produced by mne.time_frequency.morlet(250.0, [freq], n_cycles) (mne 1.11), h = len(w) // 2:
    //   len(w), w[h].real, w[h + 5].real, w[h + 5].imag, w[0].real
    QTest::addColumn<double>("freq");
    QTest::addColumn<double>("nCycles");
    QTest::addColumn<int>("length");
    QTest::addColumn<QList<double>>("expected");
    QTest::newRow("10 Hz, 7 cycles") << 10.0 << 7.0 << 279
                                     << QList<double>{0.2012789877, 0.06120441323, 0.188367815, -7.307899189e-07};
    QTest::newRow("40 Hz, 3 cycles") << 40.0 << 3.0 << 29
                                     << QList<double>{0.6149174645, 0.04668635691, -0.1436858321, 6.417630799e-07};
}

//=============================================================================================================

void TestAverageTFR::testWaveletMatchesMnePython()
{
    QFETCH(double, freq);
    QFETCH(double, nCycles);
    QFETCH(int, length);
    QFETCH(QList<double>, expected);

    int halfLen = 0;
    const VectorXcd w = AverageTFR::morletWavelet(freq, 250.0, nCycles, halfLen);
    QCOMPARE(w.size(), length);
    QCOMPARE(halfLen, length / 2);
    const double got[] = {w[halfLen].real(), w[halfLen + 5].real(), w[halfLen + 5].imag(), w[0].real()};
    for (int i = 0; i < 4; ++i)
        QVERIFY2(std::abs(got[i] - expected[i]) <= 1e-9 * std::abs(expected[i]) + 1e-15,
                 qPrintable(QString("value %1: %2 vs mne %3").arg(i).arg(got[i], 0, 'g', 10).arg(expected[i], 0, 'g', 10)));
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestAverageTFR)
#include "test_dsp_average_tfr.moc"
