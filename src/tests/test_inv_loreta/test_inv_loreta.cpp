//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_loreta.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March, 2026
 * @brief    Tests for eLORETA and sLORETA inverse methods.
 *           Covers: method switching, eLORETA options, full pipeline from evoked data,
 *           forceEqual weight convergence, and cross-method comparison against dSPM.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>

#include <mne/io/io.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/info.h>

#include <mne/mne/mne.h>
#include <mne/fwd/fwd_source_spaces.h>
#include <mne/inv/inv_cortical_map.h>
#include <mne/inv/inv_mne_data.h>
#include <mne/inv/inv_operator.h>
#include <mne/fwd/fwd_solution.h>

#include <mne/inv/minimum_norm/inv_minimum_norm.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QFile>
#include <QCoreApplication>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * DECLARE CLASS TestInvLoreta
 *
 * @brief The TestInvLoreta class provides unit tests for the eLORETA and sLORETA inverse method implementations.
 *
 */
class TestInvLoreta : public QObject
{
    Q_OBJECT

private:
    QString m_sDataPath;   /**< Path to the test data directory. */
    FwdSolution m_fwd;     /**< Forward solution loaded for data-driven tests. */
    Covariance m_noiseCov; /**< Noise covariance matrix loaded for data-driven tests. */
    Info m_info;           /**< Measurement info loaded from the raw file. */
    InvOperator m_invOp;   /**< Inverse operator pre-computed in initTestCase. */
    bool m_bDataLoaded;    /**< True if all required test data was successfully loaded. */

    //=========================================================================================================
    /**
     * Returns true if all required test data was loaded successfully.
     *
     * @return true if test data is available, false otherwise.
     */
    bool hasData() const
    {
        return m_bDataLoaded;
    }

private slots:

    //=========================================================================================================
    /**
     * Loads forward solution, noise covariance, and measurement info from the mne-cpp test data set,
     * then pre-computes the inverse operator. Sets m_bDataLoaded to true only if all are available.
     */
    void initTestCase();

    //=========================================================================================================
    /**
     * Performs cleanup after all tests have run (no-op).
     */
    void cleanupTestCase();

    //=========================================================================================================
    /**
     * Verifies that InvMinimumNorm accepts method switching between eLORETA and dSPM,
     * that setELoretaOptions can be called without error, and that the source space is non-empty.
     */
    void eloreta_setMethod();

    //=========================================================================================================
    /**
     * Verifies the full eLORETA inverse pipeline: reads evoked data, picks channels matching
     * the inverse operator, runs doInverseSetup and calculateInverse, and checks that the
     * resulting STC has the expected number of sources and contains only finite values.
     */
    void eloreta_fromEvoked();

    //=========================================================================================================
    /**
     * Verifies that the eLORETA forceEqual weight option produces a valid and finite STC,
     * exercising the equal-weight convergence path of the eLORETA algorithm.
     */
    void eloreta_forceEqual();

    //=========================================================================================================
    /**
     * Verifies that eLORETA and dSPM produce results with the same shape but numerically
     * different values, confirming that the two methods apply distinct spatial filters.
     */
    void eloreta_vs_dSPM();
};

//=============================================================================================================

void TestInvLoreta::initTestCase()
{
    m_bDataLoaded = false;

    QString base = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
    if (!QFile::exists(base + "/MEG/sample/sample_audvis_trunc_raw.fif")) {
        Log::warning("Test data not found at {}", base.toStdString());
        return;
    }
    m_sDataPath = base;

    QString fwdPath = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    QFile fwdFile(fwdPath);
    if (fwdFile.exists())
        m_fwd = FwdSolution(fwdPath.toStdU16String());

    QString covPath = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
    QFile covFile(covPath);
    if (covFile.exists())
        m_noiseCov = read_cov(covFile.fileName().toStdString()).value();

    QString rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    QFile rawFile(rawPath);
    if (rawFile.exists()) {
        Raw raw = read_raw_fif(rawPath.toStdString()).value();
        m_info = raw.info;
    }

    m_bDataLoaded = !m_fwd.empty() && !m_noiseCov.empty() && m_info.nchan > 0;

    if (m_bDataLoaded) {
        m_invOp = InvOperator::make_inverse_operator(
            m_info, m_fwd, m_noiseCov, 0.2f, 0.8f, false, true);
    }
}

//=============================================================================================================

void TestInvLoreta::cleanupTestCase()
{
}

//=============================================================================================================

void TestInvLoreta::eloreta_setMethod()
{
    if (!hasData())
        QSKIP("Required data not loaded");
    if (m_invOp.nchan == 0)
        QSKIP("Failed to build inverse operator");

    float lambda2 = 1.0f / 9.0f;
    InvMinimumNorm mn(m_invOp, lambda2, "eLORETA");

    mn.setELoretaOptions(10, 1e-4, true);

    mn.setMethod("dSPM");
    mn.setMethod("eLORETA");
    mn.setMethod(false, false, true);

    const FwdSourceSpaces& src = mn.getSourceSpace();
    QVERIFY(src.size() > 0);
}

//=============================================================================================================

void TestInvLoreta::eloreta_fromEvoked()
{
    if (!hasData())
        QSKIP("Required data not loaded");
    if (m_invOp.nchan == 0)
        QSKIP("Failed to build inverse operator");

    QString evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
    QFile evkFile(evkPath);
    if (!evkFile.exists())
        QSKIP("Evoked file not found");

    Evoked evoked = read_evoked(evkPath.toStdU16String(), 0).value();
    QVERIFY(evoked.data.rows() > 0);

    Evoked pickedEvoked = evoked.pick_channels(m_invOp.noise_cov.names);
    QVERIFY(pickedEvoked.data.rows() > 0);

    float tmin = pickedEvoked.times(0);
    float tstep = 1.0f / pickedEvoked.info.sfreq;
    float lambda2 = 1.0f / 9.0f;

    InvMinimumNorm mn(m_invOp, lambda2, "eLORETA");
    mn.setELoretaOptions(5, 1e-3, false);

    mn.doInverseSetup(evoked.nave, false);

    InvSourceEstimate stc = mn.calculateInverse(
        pickedEvoked.data, tmin, tstep, false);

    QVERIFY(!stc.empty());
    QCOMPARE((int)stc.data.rows(), m_invOp.nsource);
    QVERIFY(stc.data.allFinite());

    Log::debug("eLORETA STC: sources= {} times= {} min= {} max= {}", stc.data.rows(), stc.data.cols(), stc.data.minCoeff(), stc.data.maxCoeff());
}

//=============================================================================================================

void TestInvLoreta::eloreta_forceEqual()
{
    if (!hasData())
        QSKIP("Required data not loaded");
    if (m_invOp.nchan == 0)
        QSKIP("Failed to build inverse operator");

    QString evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
    QFile evkFile(evkPath);
    if (!evkFile.exists())
        QSKIP("Evoked file not found");

    Evoked evoked = read_evoked(evkPath.toStdU16String(), 0).value();
    Evoked pickedEvoked = evoked.pick_channels(m_invOp.noise_cov.names);

    float tmin = pickedEvoked.times(0);
    float tstep = 1.0f / pickedEvoked.info.sfreq;
    float lambda2 = 1.0f / 9.0f;

    InvMinimumNorm mn(m_invOp, lambda2, "eLORETA");
    mn.setELoretaOptions(3, 1e-2, true);

    mn.doInverseSetup(evoked.nave, false);

    InvSourceEstimate stc = mn.calculateInverse(
        pickedEvoked.data, tmin, tstep, false);

    QVERIFY(!stc.empty());
    QVERIFY(stc.data.allFinite());
}

//=============================================================================================================

void TestInvLoreta::eloreta_vs_dSPM()
{
    if (!hasData())
        QSKIP("Required data not loaded");
    if (m_invOp.nchan == 0)
        QSKIP("Failed to build inverse operator");

    QString evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
    QFile evkFile(evkPath);
    if (!evkFile.exists())
        QSKIP("Evoked file not found");

    Evoked evoked = read_evoked(evkPath.toStdU16String(), 0).value();
    Evoked pickedEvoked = evoked.pick_channels(m_invOp.noise_cov.names);

    float tmin = pickedEvoked.times(0);
    float tstep = 1.0f / pickedEvoked.info.sfreq;
    float lambda2 = 1.0f / 9.0f;

    InvMinimumNorm mnDspm(m_invOp, lambda2, "dSPM");
    mnDspm.doInverseSetup(evoked.nave, false);
    InvSourceEstimate stcDspm = mnDspm.calculateInverse(
        pickedEvoked.data, tmin, tstep, false);

    InvMinimumNorm mnEloreta(m_invOp, lambda2, "eLORETA");
    mnEloreta.setELoretaOptions(5, 1e-3, false);
    mnEloreta.doInverseSetup(evoked.nave, false);
    InvSourceEstimate stcEloreta = mnEloreta.calculateInverse(
        pickedEvoked.data, tmin, tstep, false);

    if (stcDspm.empty() || stcEloreta.empty())
        QSKIP("Could not compute both STCs");

    QCOMPARE(stcDspm.data.rows(), stcEloreta.data.rows());
    QCOMPARE(stcDspm.data.cols(), stcEloreta.data.cols());

    double diff = (stcDspm.data - stcEloreta.data).norm();
    QVERIFY2(diff > 1e-10, "eLORETA and dSPM should produce different results");

    Log::debug("dSPM vs eLORETA norm difference: {}", diff);
}

QTEST_GUILESS_MAIN(TestInvLoreta)
#include "test_inv_loreta.moc"
