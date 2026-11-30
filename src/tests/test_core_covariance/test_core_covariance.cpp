//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     test_core_covariance.cpp
 * @author   Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     April, 2017
 * @brief    Test for I/O of a Covariance
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/raw.h>
#include <mne/core/evoked_set.h>
#include <mne/math/matrix_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <iostream>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

QString sampleDataPath()
{
    return QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample";
}

MatrixXi deriveStimEvents(const Raw& raw)
{
    int stimIdx = -1;
    for (int channelIndex = 0; channelIndex < raw.info.nchan; ++channelIndex) {
        if (raw.info.chs[channelIndex].kind == FIFFV_STIM_CH) {
            stimIdx = channelIndex;
            if (raw.info.ch_names[channelIndex] == "STI 014") {
                break;
            }
        }
    }

    if (stimIdx < 0) {
        return MatrixXi();
    }

    RowVectorXi picks(1);
    picks << stimIdx;

    MatrixXd stimData;
    MatrixXd stimTimes;
    if (!raw.read_raw_segment(stimData, stimTimes, raw.first_samp, raw.last_samp, picks) || stimData.rows() != 1) {
        return MatrixXi();
    }

    QVector<Vector3i> detectedEvents;
    int previousValue = 0;
    for (int sampleOffset = 0; sampleOffset < stimData.cols(); ++sampleOffset) {
        const int currentValue = qRound(stimData(0, sampleOffset));
        if (currentValue != previousValue && currentValue != 0) {
            detectedEvents.append(Vector3i(raw.first_samp + sampleOffset,
                                           previousValue,
                                           currentValue));
        }
        previousValue = currentValue;
    }

    MatrixXi events(detectedEvents.size(), 3);
    for (int row = 0; row < detectedEvents.size(); ++row) {
        events(row, 0) = detectedEvents.at(row)(0);
        events(row, 1) = detectedEvents.at(row)(1);
        events(row, 2) = detectedEvents.at(row)(2);
    }

    return events;
}

std::vector<int> uniqueEventCodes(const MatrixXi& events, int maxCodes = -1)
{
    std::vector<int> codes;
    for (int row = 0; row < events.rows(); ++row) {
        const int code = events(row, 2);
        if (code == 0 || std::ranges::contains(codes, code)) {
            continue;
        }

        codes.push_back(code);
        if (maxCodes > 0 && std::ssize(codes) >= maxCodes) {
            break;
        }
    }

    return codes;
}

}

//=============================================================================================================
/**
 * DECLARE CLASS TestCoreCovariance
 *
 * @brief The TestCoreCovariance class provides covariance reading verification tests
 *
 */
class TestCoreCovariance : public QObject
{
    Q_OBJECT

public:
    TestCoreCovariance();

private slots:
    void initTestCase();
    void compareData();
    void compareKind();
    void compareDiag();
    void compareDim();
    void compareNfree();
    void computeFromEpochs_sampleRaw();
    void computeFromEpochs_matchesPython_data();
    void computeFromEpochs_matchesPython();
    void saveRoundTrip_computedCovariance();
    void cleanupTestCase();

private:
    double dEpsilon;

    Covariance covLoaded;
    Covariance covResult;
};

//=============================================================================================================

TestCoreCovariance::TestCoreCovariance()
: dEpsilon(0.000001)
{
}

//=============================================================================================================

void TestCoreCovariance::initTestCase()
{
    Log::debug("Epsilon {}", dEpsilon);
    //Read the results produced with MNE-CPP
    covLoaded = read_cov((QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis-cov.fif").toStdU16String()).value();

    //Read the result data produced with mne_matlab
    MatrixXd data;
    mne::read_matrix(data, (QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/Result/ref_data_sample_audvis-cov.dat").toStdString());
    covResult.data = data;

    covResult.kind = 1;
    covResult.diag = 0;
    covResult.dim = 366;
    covResult.nfree = 15972;
}

//=============================================================================================================

void TestCoreCovariance::compareData()
{
    //Make the values a little bit bigger
    MatrixXd mDataDiff = covResult.data * 1000000 - covLoaded.data * 1000000;

    //    qDebug()<<"abs(covResult.data.sum()) "<<covResult.data.normalized().sum();
    //    qDebug()<<"abs(covLoaded.data.sum()) "<<covLoaded.data.normalized().sum();
    //    qDebug()<<"abs(mDataDiff.sum()) "<<abs(mDataDiff.sum());
    //    qDebug()<<"epsilon "<<epsilon;

    QVERIFY(std::abs(mDataDiff.sum()) < dEpsilon);
}

//=============================================================================================================

void TestCoreCovariance::compareKind()
{
    QVERIFY(covResult.kind == covLoaded.kind);
}

//=============================================================================================================

void TestCoreCovariance::compareDiag()
{
    QVERIFY(covResult.diag == covLoaded.diag);
}

//=============================================================================================================

void TestCoreCovariance::compareDim()
{
    QVERIFY(covResult.dim == covLoaded.dim);
}

//=============================================================================================================

void TestCoreCovariance::compareNfree()
{
    QVERIFY(covResult.nfree == covLoaded.nfree);
}

//=============================================================================================================

void TestCoreCovariance::computeFromEpochs_sampleRaw()
{
    QFile rawFile(sampleDataPath() + "/sample_audvis_trunc_raw.fif");
    if (!rawFile.exists()) {
        QSKIP("Sample raw file not found");
    }

    Raw raw = read_raw_fif((sampleDataPath() + "/sample_audvis_trunc_raw.fif").toStdString()).value();
    const MatrixXi events = deriveStimEvents(raw);
    QVERIFY(events.rows() > 0);

    const std::vector<int> codes = uniqueEventCodes(events, 4);
    QVERIFY(!codes.empty());

    const Covariance cov = Covariance::compute_from_epochs(raw,
                                                           events,
                                                           codes,
                                                           -0.2f,
                                                           0.0f,
                                                           -0.2f,
                                                           0.0f,
                                                           true,
                                                           true);

    QVERIFY(!cov.empty());
    QCOMPARE(cov.dim, raw.info.nchan);
    QCOMPARE(cov.data.rows(), static_cast<Index>(raw.info.nchan));
    QCOMPARE(cov.data.cols(), static_cast<Index>(raw.info.nchan));
    QVERIFY(cov.nfree > 0);
}

//=============================================================================================================

void TestCoreCovariance::computeFromEpochs_matchesPython_data()
{
    // mne.compute_covariance(mne.Epochs(raw, find_events(raw), event_id=codes, tmin, tmax, baseline, proj=False,
    // reject) with events shifted by round(delay * sfreq), keep_sample_mean=not removeMean, method="empirical",
    // rank="full") (mne 1.11.0). C[MEG0113], C[EEG001], C[MEG0113,EEG001].
    QTest::addColumn<std::vector<int>>("codes");
    QTest::addColumn<float>("tmin");
    QTest::addColumn<float>("tmax");
    QTest::addColumn<bool>("baseline");
    QTest::addColumn<float>("bmax");
    QTest::addColumn<bool>("removeMean");
    QTest::addColumn<float>("delay");
    QTest::addColumn<int>("nfree");
    QTest::addColumn<Vector3d>("ref");
    QTest::addColumn<double>("eegReject");
    QTest::newRow("baseline whole window") << std::vector<int>{1, 2} << -0.2f << 0.0f << true << 0.0f << true << 0.0f << 731
                                           << Vector3d(2.6601752968048106e-30, 6.996080895615044e-17, 5.42158928127522e-24) << 0.0;
    QTest::newRow("pre-stimulus baseline, mean kept") << std::vector<int>{3} << -0.1f << 0.1f << true << 0.0f << false << 0.0f << 365
                                                      << Vector3d(1.4593490861834027e-30, 6.011250385749755e-18, 2.5599899614022574e-25) << 0.0;
    QTest::newRow("no baseline, 50 ms delay") << std::vector<int>{1, 2, 3, 4} << -0.2f << 0.0f << false << 0.0f << true << 0.05f << 1402
                                              << Vector3d(2.9895179185798132e-30, 1.660296559341988e-16, 9.214041994032018e-24) << 0.0;
    // reject=dict(eeg=1.4230782369752743e-08), the median EEG peak-to-peak: 6 of 12 epochs kept
    QTest::newRow("EEG rejection") << std::vector<int>{1, 2} << -0.2f << 0.0f << false << 0.0f << true << 0.0f << 365
                                   << Vector3d(1.9540370059529494e-30, 8.784207369943824e-18, -2.2173673269083468e-25) << 1.4230782369752743e-08;
}

void TestCoreCovariance::computeFromEpochs_matchesPython()
{
    QFETCH(std::vector<int>, codes);
    QFETCH(float, tmin);
    QFETCH(float, tmax);
    QFETCH(bool, baseline);
    QFETCH(float, bmax);
    QFETCH(bool, removeMean);
    QFETCH(float, delay);
    QFETCH(int, nfree);
    QFETCH(Vector3d, ref);
    QFETCH(double, eegReject);

    QFile rawFile(sampleDataPath() + "/sample_audvis_trunc_raw.fif");
    if (!rawFile.exists()) {
        QSKIP("Sample raw file not found");
    }
    Raw raw = read_raw_fif((sampleDataPath() + "/sample_audvis_trunc_raw.fif").toStdString()).value();
    const MatrixXi events = deriveStimEvents(raw);

    RejectionParams rej; // 0 turns a limit off; only the EEG one is under test
    rej.megGradReject = rej.megMagReject = rej.eegReject = rej.eogReject = 0.0f;
    rej.eegReject = static_cast<float>(eegReject);
    const Covariance cov = Covariance::compute_from_epochs(raw, events, codes, tmin, tmax, tmin, bmax, baseline, removeMean, 0, delay, eegReject > 0.0 ? &rej : nullptr);
    QCOMPARE(cov.nfree, nfree);
    const int i = mne::index_of(cov.names, "MEG 0113");
    const int e = mne::index_of(cov.names, "EEG 001");
    const Vector3d got(cov.data(i, i), cov.data(e, e), cov.data(i, e));
    for (int k = 0; k < 3; ++k)
        QVERIFY2(std::abs(got[k] - ref[k]) <= 1e-6 * std::abs(ref[k]), qPrintable(QString("entry %1: %2 vs %3").arg(k).arg(got[k], 0, 'g', 17).arg(ref[k], 0, 'g', 17)));
}

//=============================================================================================================

void TestCoreCovariance::saveRoundTrip_computedCovariance()
{
    QFile rawFile(sampleDataPath() + "/sample_audvis_trunc_raw.fif");
    if (!rawFile.exists()) {
        QSKIP("Sample raw file not found");
    }

    Raw raw = read_raw_fif((sampleDataPath() + "/sample_audvis_trunc_raw.fif").toStdString()).value();
    const MatrixXi events = deriveStimEvents(raw);
    QVERIFY(events.rows() > 0);

    const std::vector<int> codes = uniqueEventCodes(events, 4);
    QVERIFY(!codes.empty());

    const Covariance cov = Covariance::compute_from_epochs(raw,
                                                           events,
                                                           codes,
                                                           -0.2f,
                                                           0.0f,
                                                           -0.2f,
                                                           0.0f,
                                                           true,
                                                           true);
    QVERIFY(!cov.empty());

    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());

    const std::string outPath = (tempDir.path() + "/computed-cov.fif").toStdString();
    QVERIFY(write_cov(outPath, cov));

    const auto roundTrip = read_cov(outPath);
    QVERIFY(roundTrip);
    QVERIFY(!roundTrip->empty());
    QCOMPARE(roundTrip->dim, cov.dim);
    QCOMPARE(roundTrip->names, cov.names);
    QVERIFY(roundTrip->data.isApprox(cov.data, 1e-9));

    // A raw file is FIFF but holds no covariance.
    const auto noCov = read_cov(rawFile.fileName().toStdString());
    QVERIFY(!noCov);
    QCOMPARE(noCov.error().code, mne::ErrorCode::NotFound);
    QVERIFY(std::string_view(noCov.error().what()).contains(rawFile.fileName().toStdString()));
    QVERIFY_THROWS_EXCEPTION(mne::Error, read_cov(rawFile.fileName().toStdU16String()).value());
    const auto missing = read_cov(tempDir.filePath("missing-cov.fif").toStdString());
    QVERIFY(!missing);
    QCOMPARE(missing.error().code, mne::ErrorCode::Io);
    const auto unwritable = write_cov(tempDir.filePath("no/dir/cov.fif").toStdString(), cov);
    QVERIFY(!unwritable);
    QCOMPARE(unwritable.error().code, mne::ErrorCode::Io);
}

//=============================================================================================================

void TestCoreCovariance::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestCoreCovariance)
#include "test_core_covariance.moc"
