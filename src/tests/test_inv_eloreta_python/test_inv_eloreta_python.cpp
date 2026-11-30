//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_eloreta_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     October 2026
 * @brief    Cross validates inverse operator construction and the eLORETA kernel against mne-python.
 *
 * makeInverse_matchesPython builds 70-source (lh.V1) inverse operators with
 * MNE-CPP and compares them with mne-python's own on the same inputs:
 *
 *   inv = make_inverse_operator(info, restrict_forward_to_label(fwd, v1), cov,
 *                               loose=..., depth=..., fixed=...)
 *   (info = evoked.copy().pick(['mag', 'eeg'] | 'eeg').info for the rows without gradiometers)
 *   p = prepare_inverse_operator(inv, nave, 1/9, 'MNE')
 *   np.abs(p['sing']).sum(), per-source Frobenius norm sum of _assemble_kernel(p, None, 'MNE', None)[0]
 *   np.sum(1 / prepare_inverse_operator(inv, nave, 1/9, 'dSPM')['noisenorm'])
 *
 * The remaining slots build the operators once (loose and fixed) and
 * assemble the eLORETA kernel. Their reference values are mne-python run on
 * the very inverse operators MNE-CPP writes, so both sides start from the
 * same input:
 *
 *   inv = mne.minimum_norm.read_inverse_operator(<written by this test>)
 *   p = prepare_inverse_operator(inv, nave, 1/9, 'eLORETA',
 *                                method_params=dict(eps=1e-6, max_iter=100,
 *                                                   force_equal=fe))
 *   K = _assemble_kernel(p, None, 'eLORETA', None)[0]
 *   np.abs(K).sum(), np.abs(p['sing']).sum(), p['reginv'].sum()
 *
 * The same free operator feeds mne.minimum_norm.estimate_snr (sample evoked,
 * and a ramp of source 10's z column) and apply_inverse_raw on samples
 * 1000-1099 of sample_audvis_trunc_raw.fif, and the MNEMneData slots (SNR and
 * lambda2 per time against the MNE-C regularization run in numpy, predicted
 * data against apply_inverse's residual). mne-python reads the data with
 * the spaces dropped from the channel names, as MNE-CPP reads all names.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/inv_convenience.h>
#include <mne/base/string_utils.h>
#include <mne/base/log.h>
#include "../common/scoped_log_capture.h"
#include <mne/inv/minimum_norm/inv_minimum_norm.h>
#include <mne/mne/mne_forward_solution.h>
#include <mne/mne/mne_inverse_operator.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/evoked.h>
#include <mne/core/channel_name.h>
#include <mne/core/raw.h>
#include <mne/fs/fs_label.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestInvEloretaPython
 *
 * @brief Checks the eLORETA kernel against mne-python.
 */
class TestInvEloretaPython : public QObject
{
    Q_OBJECT

private:
    static QString data(const QString& file);

    MNEInverseOperator m_loose;
    MNEInverseOperator m_fixed;
    MNEForwardSolution m_freeFwd;
    Evoked m_evoked;
    Info m_info;
    Covariance m_cov;
    FsLabel m_v1;
    int m_nave = 0;

private slots:
    void initTestCase();
    void makeInverse_matchesPython_data();
    void makeInverse_matchesPython();
    void estimateSnr_matchesPython_data();
    void estimateSnr_matchesPython();
    void mneData_matchesPython_data();
    void mneData_matchesPython();
    void mneData_predictedMatchesPython();
    void applyInverseRaw_matchesPython_data();
    void applyInverseRaw_matchesPython();
    void kernel_matchesPython_data();
    void kernel_matchesPython();
    void noiseNorm_matchesPython_data();
    void noiseNorm_matchesPython();
    void writtenOperator_readsBack_data();
    void writtenOperator_readsBack();
};

//=============================================================================================================
// DEFINE METHODS
//=============================================================================================================

QString TestInvEloretaPython::data(const QString& file)
{
    return QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/" + file;
}

//=============================================================================================================

void TestInvEloretaPython::initTestCase()
{
    const QString fwdPath = data("Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif");
    if (!QFile::exists(fwdPath)) {
        QSKIP("Reference forward solution not found");
    }

    FsLabel v1;
    QVERIFY(FsLabel::read(data("subjects/sample/label/lh.V1.label").toStdU16String(), v1));
    m_v1 = v1;

    const Covariance cov = read_cov(data("MEG/sample/sample_audvis-cov.fif").toStdString()).value();
    m_cov = cov;
    const Evoked evoked = read_evoked(data("MEG/sample/sample_audvis-ave.fif").toStdU16String(), 0).value();
    m_nave = evoked.nave;
    m_info = evoked.info;
    m_evoked = evoked;

    const MNEForwardSolution freeFwd = MNEForwardSolution(fwdPath.toStdU16String()).pick_regions({v1});
    m_freeFwd = freeFwd;
    m_loose = MNEInverseOperator::make_inverse_operator(evoked.info, freeFwd, cov, 0.2f, 0.8f, false, true);

    const MNEForwardSolution fixedFwd = MNEForwardSolution(fwdPath.toStdU16String(), {.force_fixed = true}).pick_regions({v1});
    QVERIFY(fixedFwd.isFixedOrient());
    m_fixed = MNEInverseOperator::make_inverse_operator(evoked.info, fixedFwd, cov, 0.0f, 0.8f, true, true);

    QCOMPARE(m_loose.nsource, 70);
    QCOMPARE(m_fixed.nsource, 70);
    // One depth weight per fixed-orientation source, three per free one.
    QCOMPARE(static_cast<int>(m_fixed.source_cov.data.rows()), 70);
    QCOMPARE(static_cast<int>(m_loose.source_cov.data.rows()), 210);
}

//=============================================================================================================

void TestInvEloretaPython::makeInverse_matchesPython_data()
{
    QTest::addColumn<QString>("channels");
    QTest::addColumn<bool>("surfOri");
    QTest::addColumn<float>("loose");
    QTest::addColumn<float>("depth");
    QTest::addColumn<bool>("fixed");
    QTest::addColumn<int>("rows");
    QTest::addColumn<double>("singSum");
    QTest::addColumn<double>("kernelNormSum");
    QTest::addColumn<double>("dspmNormSum");
    QTest::addColumn<double>("nnZSum");
    QTest::addColumn<bool>("fixedFwd");
    QTest::addColumn<bool>("limitDepthChs");

    // The last column is the z sum of the source normals, inv['source_nn'][2::3, 2]
    // for free orientations (the tangential vectors are not unique) and all rows
    // for fixed ones; surface-oriented operators use the patch normals.
    QTest::newRow("loose 0.2") << "all" << true << 0.2f << 0.8f << false << 210
                               << 70.71887643595808 << 12172144.218271181 << 8.033782202042283e-08 << -2.3680535720497407 << false << true;
    // make_inverse_operator rotates a Cartesian forward to the surface itself, as mne-python does.
    QTest::newRow("loose 0.2, Cartesian forward") << "all" << false << 0.2f << 0.8f << false << 210
                                                  << 70.71887643595808 << 12172144.218271181 << 8.033782202042283e-08 << -2.3680535720497407 << false << true;
    QTest::newRow("free") << "all" << false << 1.0f << 0.8f << false << 210
                          << 71.9772089624631 << 10247045.448053062 << 6.85092011400161e-08 << 70.0 << false << true;
    QTest::newRow("free, no depth") << "all" << false << 1.0f << 0.0f << false << 210
                                    << 68.06095753009956 << 7684027.38083116 << 4.63638351561198e-08 << 70.0 << false << true;
    QTest::newRow("fixed from free") << "all" << true << 0.0f << 0.8f << true << 70
                                     << 67.61900529555693 << 17118113.357613612 << 1.1110428823216728e-07 << -2.3680535720497407 << false << true;
    // Without gradiometers the depth prior uses the magnetometers only, without MEG the EEG.
    QTest::newRow("free, mag + EEG") << "mag+eeg" << false << 1.0f << 0.8f << false << 210
                                     << 45.03222412248094 << 8128373.9402625915 << 4.502307626683172e-08 << 70.0 << false << true;
    QTest::newRow("free, EEG") << "eeg" << false << 1.0f << 0.8f << false << 210
                               << 19.947459515348005 << 0.31427885424231744 << 2.9093402426567023e-08 << 70.0 << false << true;
    // Out-of-range loose and depth are clamped to 1 (mne-python loose=1, depth=1, surface-oriented).
    QTest::newRow("loose and depth clamped") << "all" << true << 1.5f << 1.5f << false << 210
                                             << 72.50986836150066 << 10989858.85323278 << 7.537441585025587e-08 << -2.3680535720497407 << false << true;
    // A fixed forward forces fixed = true; mne-python make_inverse_operator(fixed=True, depth=None).
    QTest::newRow("fixed forward") << "all" << true << 0.0f << 0.0f << false << 70
                                   << 63.40034546591413 << 12939542.625511399 << 7.626999899259236e-08 << -2.3680535720497407 << true << true;
    // depth=dict(exp=0.8, limit_depth_chs=False): the depth prior uses gradiometers, magnetometers and EEG.
    QTest::newRow("free, all depth channels") << "all" << false << 1.0f << 0.8f << false << 210
                                              << 68.40798828918075 << 7903442.255312738 << 4.806491030935612e-08 << 70.0 << false << false;
}

//=============================================================================================================

void TestInvEloretaPython::makeInverse_matchesPython()
{
    QFETCH(QString, channels);
    QFETCH(bool, surfOri);
    QFETCH(float, loose);
    QFETCH(float, depth);
    QFETCH(bool, fixed);
    QFETCH(int, rows);
    QFETCH(double, singSum);
    QFETCH(double, kernelNormSum);
    QFETCH(double, dspmNormSum);
    QFETCH(double, nnZSum);
    QFETCH(bool, fixedFwd);
    QFETCH(bool, limitDepthChs);

    const MNEForwardSolution fwd = MNEForwardSolution(data("Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif").toStdU16String(), {.force_fixed = fixedFwd, .surf_ori = surfOri}).pick_regions({m_v1});
    Info info = m_info;
    if (channels == "mag+eeg")
        info = m_info.pick_info(m_info.pick_types("mag", true));
    else if (channels == "eeg")
        info = m_info.pick_info(m_info.pick_types(false, true));
    const MNEInverseOperator inv = MNEInverseOperator::make_inverse_operator(info, fwd, m_cov, loose, depth, fixed, limitDepthChs);
    QCOMPARE(inv.nsource, 70);
    QCOMPARE(static_cast<int>(inv.source_nn.rows()), rows);
    double nnZ = 0.0;
    for (int i = rows / 70 - 1; i < rows; i += rows / 70)
        nnZ += inv.source_nn(i, 2);
    QVERIFY2(std::fabs(nnZ - nnZSum) <= 1e-5 * 70, qPrintable(QString("normal z sum %1").arg(nnZ, 0, 'g', 17)));

    InvMinimumNorm mn(inv, 1.0f / 9.0f, "MNE");
    mn.doInverseSetup(m_nave, false);
    const MatrixXd& K = mn.getKernel();
    QCOMPARE(static_cast<int>(K.rows()), rows);
    // The forward and covariance are float32 on disk; 1e-5 is that precision
    // carried through the SVD, a wrong prior or orientation moves these by percent.
    const double gotSing = mn.getPreparedInverseOperator().sing.cwiseAbs().sum();
    QVERIFY2(std::fabs(gotSing - singSum) <= 1e-5 * singSum, qPrintable(QString("sing sum %1").arg(gotSing, 0, 'g', 17)));
    // Sum over sources of the Frobenius norm of their kernel rows, which does not
    // depend on the (non-unique) tangential basis of loose operators.
    const int nOri = rows / 70;
    double gotK = 0.0;
    for (int s = 0; s < 70; ++s)
        gotK += K.middleRows(s * nOri, nOri).norm();
    QVERIFY2(std::fabs(gotK - kernelNormSum) <= 1e-5 * kernelNormSum, qPrintable(QString("kernel norm sum %1").arg(gotK, 0, 'g', 17)));

    const MNEInverseOperator dspm = inv.prepare_inverse_operator(m_nave, 1.0f / 9.0f, true);
    double normSum = 0.0;
    for (int i = 0; i < 70; ++i)
        normSum += 1.0 / dspm.noisenorm.coeff(i, i);
    QVERIFY2(std::fabs(normSum - dspmNormSum) <= 1e-5 * dspmNormSum, qPrintable(QString("sum 1/noisenorm %1").arg(normSum, 0, 'g', 17)));
}

//=============================================================================================================

void TestInvEloretaPython::estimateSnr_matchesPython_data()
{
    QTest::addColumn<double>("amplitude");
    QTest::addColumn<double>("snrSum");
    QTest::addColumn<double>("snr100");
    QTest::addColumn<double>("snr400");
    QTest::addColumn<double>("estSum");
    QTest::addColumn<double>("est100");
    QTest::addColumn<double>("est400");
    QTest::addColumn<int>("zeros");

    // V1 alone cannot explain the auditory response: snr_est never passes the
    // chi^2 test and stops at 1/sqrt(10 * 0.99^1000).
    QTest::newRow("sample evoked") << 0.0 << 7857.236725834051 << 18.832819845852956 << 18.52793729689679
                                   << 20262.11598655369 << 48.12854153575698 << 48.12854153575698 << 0;
    // data = G[:, 32] * 3e-9 * (1..421): the first three samples have snr <= 1. The
    // closest chi^2 decision is 1e-5 relative away from the threshold.
    QTest::newRow("source ramp") << 3e-9 << 22241.730511764537 << 25.288635517873463 << 100.40339448185408
                                 << 2850.5600179457488 << 2.772030260790861 << 13.980787564056596 << 3;
}

//=============================================================================================================

void TestInvEloretaPython::estimateSnr_matchesPython()
{
    QFETCH(double, amplitude);
    QFETCH(double, snrSum);
    QFETCH(double, snr100);
    QFETCH(double, snr400);
    QFETCH(double, estSum);
    QFETCH(double, est100);
    QFETCH(double, est400);
    QFETCH(int, zeros);

    Evoked evoked = m_evoked;
    if (amplitude > 0.0) {
        const VectorXd g = m_freeFwd.sol.data.col(32);
        const RowVectorXd ramp = RowVectorXd::LinSpaced(evoked.data.cols(), 1.0, static_cast<double>(evoked.data.cols())) * amplitude;
        evoked.data.setZero();
        for (int i = 0; i < g.size(); ++i)
            evoked.data.row(mne::channel_index(evoked.info.ch_names, m_freeFwd.sol.row_names[i])) = g(i) * ramp;
    }

    ScopedLogCapture capture;
    const auto [snr, est] = estimate_snr(evoked, m_loose);
    // Without a signal the estimation does not converge
    if (amplitude <= 0.0) {
        QVERIFY2(capture.contains(mne::Log::Level::Warning, "[estimate_snr] SNR estimation did not converge."), capture.dump().c_str());
    }
    QCOMPARE(static_cast<int>(snr.size()), 421);
    QCOMPARE(static_cast<int>(est.size()), 421);
    QVERIFY2(std::fabs(snr.sum() - snrSum) <= 1e-6 * snrSum, qPrintable(QString("snr sum %1").arg(snr.sum(), 0, 'g', 17)));
    QVERIFY(std::fabs(snr(100) - snr100) <= 1e-6 * snr100);
    QVERIFY(std::fabs(snr(400) - snr400) <= 1e-6 * snr400);
    // snr_est is 1/sqrt(10 * 0.99^k), so an off-by-one iteration moves a value by 0.5%.
    QVERIFY2(std::fabs(est.sum() - estSum) <= 1e-9 * estSum, qPrintable(QString("est sum %1").arg(est.sum(), 0, 'g', 17)));
    QVERIFY(std::fabs(est(100) - est100) <= 1e-9 * est100);
    QVERIFY(std::fabs(est(400) - est400) <= 1e-9 * est400);
    QCOMPARE(static_cast<int>((est.array() == 0.0).count()), zeros);
}

//=============================================================================================================

void TestInvEloretaPython::mneData_matchesPython_data()
{
    QTest::addColumn<double>("amplitude");
    QTest::addColumn<double>("datapAbsSum");
    QTest::addColumn<double>("snrSum");
    QTest::addColumn<double>("snr100");
    QTest::addColumn<double>("lambda2Sum");
    QTest::addColumn<double>("lambda2_100");
    QTest::addColumn<double>("lambda2_400");
    QTest::addColumn<int>("hundreds");

    // p = prepare_inverse_operator(inv, nave, 1/9, 'MNE'); white = p['whitener'] @ p['proj'] @ data,
    // datap = p['eigen_fields']['data'] @ white, SNR = (white**2).sum(0) / 360 (= estimate_snr's snr**2)
    // and MNE-C noise_regularization in numpy: lambda2 = 10 * 0.9**k until
    // sum((datap[:, t] * lambda2 / (sing**2 + lambda2))**2) < chi2.isf(1e-3, 209), 100 where SNR < 1.
    QTest::newRow("sample evoked") << 0.0 << 1380634.501489471 << 146652.3428555677 << 354.67510619465145
                                   << 3.26430206181887e-11 << 7.259979873896993e-14 << 8.066644304329992e-14 << 0;
    QTest::newRow("source ramp") << 3e-9 << 1337443.740125139 << 1564872.3486447309 << 639.5150849852365
                                 << 460.038001613079 << 0.0706965049015105 << 0.0026972160559060807 << 3;
}

//=============================================================================================================

void TestInvEloretaPython::mneData_matchesPython()
{
    QFETCH(double, amplitude);
    QFETCH(double, datapAbsSum);
    QFETCH(double, snrSum);
    QFETCH(double, snr100);
    QFETCH(double, lambda2Sum);
    QFETCH(double, lambda2_100);
    QFETCH(double, lambda2_400);
    QFETCH(int, hundreds);

    Evoked evoked = m_evoked;
    if (amplitude > 0.0) {
        const VectorXd g = m_freeFwd.sol.data.col(32);
        const RowVectorXd ramp = RowVectorXd::LinSpaced(evoked.data.cols(), 1.0, static_cast<double>(evoked.data.cols())) * amplitude;
        evoked.data.setZero();
        for (int i = 0; i < g.size(); ++i)
            evoked.data.row(mne::channel_index(evoked.info.ch_names, m_freeFwd.sol.row_names[i])) = g(i) * ramp;
    }

    InvMinimumNorm mn(m_loose, 1.0f / 9.0f, "MNE");
    const MNEMneData mne = mn.mneData(evoked);
    QCOMPARE(static_cast<int>(mne.datap.rows()), 210);
    QCOMPARE(static_cast<int>(mne.datap.cols()), 421);
    const double gotDatap = mne.datap.cwiseAbs().sum();
    QVERIFY2(std::fabs(gotDatap - datapAbsSum) <= 1e-6 * datapAbsSum, qPrintable(QString("datap sum %1").arg(gotDatap, 0, 'g', 17)));
    QVERIFY2(std::fabs(mne.SNR.sum() - snrSum) <= 1e-6 * snrSum, qPrintable(QString("SNR sum %1").arg(mne.SNR.sum(), 0, 'g', 17)));
    QVERIFY(std::fabs(mne.SNR(100) - snr100) <= 1e-6 * snr100);
    // lambda2 is 10 * 0.9^k: one iteration off moves a value by 10%.
    const double gotLambda2 = mne.lambda2_est.sum();
    QVERIFY2(std::fabs(gotLambda2 - lambda2Sum) <= 1e-6 * lambda2Sum, qPrintable(QString("lambda2 sum %1").arg(gotLambda2, 0, 'g', 17)));
    QVERIFY(std::fabs(mne.lambda2_est(100) - lambda2_100) <= 1e-6 * lambda2_100);
    QVERIFY(std::fabs(mne.lambda2_est(400) - lambda2_400) <= 1e-6 * lambda2_400);
    QCOMPARE(static_cast<int>((mne.lambda2_est.array() == 100.0).count()), hundreds);
    QCOMPARE(mne.lambda2, mne.lambda2_est);
}

//=============================================================================================================

void TestInvEloretaPython::mneData_predictedMatchesPython()
{
    // lambda2 = trace_ratio / 9 = mean(sing**2) / 9 (power SNR 9, MNE-C op->nchan = number of
    // singular values); apply_inverse(evoked, inv, lambda2, 'MNE', return_residual=True):
    // predicted = data - residual.
    InvMinimumNorm mn(m_loose, 1.0f / 9.0f, "MNE");
    const MNEMneData mne = mn.mneData(m_evoked, 9.0);
    QVERIFY(std::fabs(mne.lambda2(0) - 0.19047619047619055) <= 1e-12);
    QCOMPARE(mne.lambda2.size(), mne.lambda2_est.size());
    QCOMPARE(static_cast<int>(mne.predicted.rows()), 364);
    const StringList& names = mn.getPreparedInverseOperator().noise_cov.names;
    QCOMPARE(names[5], std::string("MEG 0121"));
    QCOMPARE(names[300], std::string("MEG 2632"));
    const double absSum = mne.predicted.cwiseAbs().sum();
    QVERIFY2(std::fabs(absSum - 0.047335931752795365) <= 1e-6 * 0.047335931752795365, qPrintable(QString("predicted sum %1").arg(absSum, 0, 'g', 17)));
    QVERIFY(std::fabs(mne.predicted(5, 100) - 1.2397408293656668e-13) <= 1e-6 * 1.2397408293656668e-13);
    QVERIFY(std::fabs(mne.predicted(300, 250) - 3.511460530211612e-13) <= 1e-6 * 3.511460530211612e-13);
}

//=============================================================================================================

void TestInvEloretaPython::applyInverseRaw_matchesPython_data()
{
    QTest::addColumn<QString>("method");
    QTest::addColumn<double>("absSum");
    QTest::addColumn<double>("value10_5");
    QTest::addColumn<double>("value60_50");

    // apply_inverse_raw(raw, inv, 1/9, method, start=1000, stop=1100)
    QTest::newRow("dSPM") << "dSPM" << 5.211519370192427 << 0.0009743752200853925 << 0.00027809531943498786;
    QTest::newRow("MNE") << "MNE" << 4.634099676551055e-08 << 7.413099034522484e-12 << 2.106972417282718e-12;
}

//=============================================================================================================

void TestInvEloretaPython::applyInverseRaw_matchesPython()
{
    QFETCH(QString, method);
    QFETCH(double, absSum);
    QFETCH(double, value10_5);
    QFETCH(double, value60_50);

    const Raw raw = read_raw_fif(data("MEG/sample/sample_audvis_trunc_raw.fif").toStdString()).value();
    const int from = raw.first_samp + 1000;

    const InvSourceEstimate stc = apply_inverse_raw(raw, m_loose, 1.0f / 9.0f, method.toStdString(), from, from + 99);
    QCOMPARE(static_cast<int>(stc.data.rows()), 70);
    QCOMPARE(static_cast<int>(stc.data.cols()), 100);
    QCOMPARE(stc.tmin, static_cast<float>(from) / raw.info.sfreq);
    QVERIFY2(std::fabs(stc.data.cwiseAbs().sum() - absSum) <= 1e-5 * absSum,
             qPrintable(QString("abs sum %1").arg(stc.data.cwiseAbs().sum(), 0, 'g', 17)));
    QVERIFY(std::fabs(stc.data(10, 5) - value10_5) <= 1e-5 * value10_5);
    QVERIFY(std::fabs(stc.data(60, 50) - value60_50) <= 1e-5 * value60_50);

    // mne.minimum_norm.apply_inverse_epochs uses nave=1 like apply_inverse_raw, so an epoch holding these samples
    // gets the same values; the second epoch is the same data with the opposite sign
    MatrixXd segment, times;
    raw.read_raw_segment(segment, times, from, from + 99, Info::pick_channels(raw.info.ch_names, m_loose.noise_cov.names));
    const std::vector<InvSourceEstimate> epochs = apply_inverse_epochs({segment, -segment}, m_loose, 1.0f / 9.0f, method.toStdString(), -0.1f, 0.002f);
    QCOMPARE(epochs.size(), std::size_t{2});
    for (const InvSourceEstimate& epoch : epochs) {
        QCOMPARE(epoch.tmin, -0.1f);
        QCOMPARE(epoch.tstep, 0.002f);
        QVERIFY(std::fabs(epoch.data.cwiseAbs().sum() - absSum) <= 1e-5 * absSum);
    }
    QVERIFY(std::fabs(epochs[0].data(10, 5) - value10_5) <= 1e-5 * value10_5);
    // dSPM/MNE on a free inverse report the norm over the three orientations, so the sign does not change it
    QVERIFY(std::fabs(epochs[1].data(60, 50) - value60_50) <= 1e-5 * value60_50);
}

//=============================================================================================================

void TestInvEloretaPython::kernel_matchesPython_data()
{
    QTest::addColumn<QString>("method");
    QTest::addColumn<bool>("fixed");
    QTest::addColumn<bool>("forceEqual");
    QTest::addColumn<int>("rows");
    QTest::addColumn<double>("kernelAbsSum");
    QTest::addColumn<double>("singSum");
    QTest::addColumn<double>("reginvSum");

    // MNE rows check the shared preparation; their sing/reginv are not compared (zero marks "skip").
    QTest::newRow("MNE loose") << "MNE" << false << false << 210 << 110682612.61671561 << 0.0 << 0.0;
    QTest::newRow("MNE fixed") << "MNE" << true << false << 70 << 106006220.75199796 << 0.0 << 0.0;
    QTest::newRow("eLORETA loose independent") << "eLORETA" << false << false << 210 << 96478643.23133183 << 67.98721846773766 << 42.853400214515;
    QTest::newRow("eLORETA loose force equal") << "eLORETA" << false << true << 210 << 96866113.76862757 << 67.8697853708028 << 42.10190537427339;
    QTest::newRow("eLORETA fixed") << "eLORETA" << true << false << 70 << 96220687.40176067 << 65.19578191146573 << 35.54620323396668;
}

//=============================================================================================================

void TestInvEloretaPython::kernel_matchesPython()
{
    QFETCH(QString, method);
    QFETCH(bool, fixed);
    QFETCH(bool, forceEqual);
    QFETCH(int, rows);
    QFETCH(double, kernelAbsSum);
    QFETCH(double, singSum);
    QFETCH(double, reginvSum);

    InvMinimumNorm mn(fixed ? m_fixed : m_loose, 1.0f / 9.0f, method.toStdString());
    mn.setELoretaOptions(100, 1e-6, forceEqual);
    mn.doInverseSetup(m_nave, false);

    const MatrixXd& K = mn.getKernel();
    QCOMPARE(static_cast<int>(K.rows()), rows);
    QCOMPARE(static_cast<int>(K.cols()), 364);

    // Both sides iterate to eps = 1e-6 on the weights from the same float32
    // operator, so the kernels agree to roughly 1e-6 relative; 1e-4 leaves a
    // margin for the different eigensolvers while a wrong update rule moves
    // the sums by percent.
    const double gotK = K.cwiseAbs().sum();
    QVERIFY2(std::fabs(gotK - kernelAbsSum) <= 1e-4 * kernelAbsSum, qPrintable(QString("|K| sum %1, mne-python %2").arg(gotK, 0, 'g', 17).arg(kernelAbsSum, 0, 'g', 17)));

    if (method == QLatin1String("eLORETA")) {
        // Two iterations are not enough: mne-python warns as well and keeps the unconverged weights.
        InvMinimumNorm early(fixed ? m_fixed : m_loose, 1.0f / 9.0f, method.toStdString());
        early.setELoretaOptions(2, 1e-6, forceEqual);
        ScopedLogCapture capture;
        early.doInverseSetup(m_nave, false);
        QVERIFY2(capture.contains(mne::Log::Level::Warning, "eLORETA weight fitting did not converge after 2 iterations"), capture.dump().c_str());
        QCOMPARE(static_cast<int>(early.getKernel().rows()), rows);
        QVERIFY(std::fabs(early.getKernel().cwiseAbs().sum() - kernelAbsSum) > 1e-4 * kernelAbsSum);
    }

    if (singSum == 0.0) {
        return;
    }
    MNEInverseOperator& inv = mn.getPreparedInverseOperator();
    const double gotSing = inv.sing.cwiseAbs().sum();
    QVERIFY2(std::fabs(gotSing - singSum) <= 1e-4 * singSum, qPrintable(QString("sing sum %1, mne-python %2").arg(gotSing, 0, 'g', 17).arg(singSum, 0, 'g', 17)));
    const double gotReginv = inv.reginv.sum();
    QVERIFY2(std::fabs(gotReginv - reginvSum) <= 1e-4 * reginvSum, qPrintable(QString("reginv sum %1, mne-python %2").arg(gotReginv, 0, 'g', 17).arg(reginvSum, 0, 'g', 17)));
}

//=============================================================================================================

void TestInvEloretaPython::noiseNorm_matchesPython_data()
{
    QTest::addColumn<bool>("fixed");
    QTest::addColumn<bool>("sLORETA");
    QTest::addColumn<double>("normSum");

    // np.sum(1 / prepare_inverse_operator(inv, nave, 1/9, method)['noisenorm'])
    QTest::newRow("dSPM loose") << false << false << 8.033782240825505e-08;
    QTest::newRow("sLORETA loose") << false << true << 1.9790974939286774e-07;
    QTest::newRow("dSPM fixed") << true << false << 1.0650605045089541e-07;
    QTest::newRow("sLORETA fixed") << true << true << 2.5912461249407486e-07;
}

//=============================================================================================================

void TestInvEloretaPython::noiseNorm_matchesPython()
{
    QFETCH(bool, fixed);
    QFETCH(bool, sLORETA);
    QFETCH(double, normSum);

    const MNEInverseOperator prepared = (fixed ? m_fixed : m_loose).prepare_inverse_operator(m_nave, 1.0f / 9.0f, !sLORETA, sLORETA);

    // One factor per source location, also for fixed orientation.
    QCOMPARE(static_cast<int>(prepared.noisenorm.rows()), 70);
    double sum = 0.0;
    for (int i = 0; i < 70; ++i) {
        const double v = prepared.noisenorm.coeff(i, i);
        QVERIFY(v > 0.0);
        sum += 1.0 / v;
    }
    QVERIFY2(std::fabs(sum - normSum) <= 1e-4 * normSum, qPrintable(QString("sum 1/noisenorm %1, mne-python %2").arg(sum, 0, 'g', 17).arg(normSum, 0, 'g', 17)));
}

//=============================================================================================================

void TestInvEloretaPython::writtenOperator_readsBack_data()
{
    QTest::addColumn<bool>("fixed");
    QTest::newRow("loose") << false;
    QTest::newRow("fixed") << true;
}

void TestInvEloretaPython::writtenOperator_readsBack()
{
    QFETCH(bool, fixed);
    const MNEInverseOperator& inv = fixed ? m_fixed : m_loose;

    QTemporaryDir dir;
    const std::filesystem::path path = dir.filePath("label-inv.fif").toStdU16String();
    QVERIFY(inv.write(path));
    const MNEInverseOperator read(path);

    QCOMPARE(read.isFixedOrient(), fixed);
    QCOMPARE(read.nsource, inv.nsource);
    QVERIFY(read.sing.isApprox(inv.sing, 1e-6));
    QVERIFY(read.eigen_fields.data.isApprox(inv.eigen_fields.data, 1e-6));
    QVERIFY(read.eigen_leads.data.isApprox(inv.eigen_leads.data, 1e-6));
    QVERIFY(read.source_cov.data.isApprox(inv.source_cov.data, 1e-6));
    QVERIFY(read.noise_cov.data.isApprox(inv.noise_cov.data, 1e-6));
    QCOMPARE(read.source_nn.rows(), inv.source_nn.rows());
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestInvEloretaPython)
#include "test_inv_eloreta_python.moc"
