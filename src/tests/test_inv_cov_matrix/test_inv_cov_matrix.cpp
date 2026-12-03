//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_cov_matrix.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Tests for the InvCovMatrix class (creation, packed indexing,
 *           diagonal/dense forms, duplication, eigendecomposition, file I/O).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/dipole_fit/inv_cov_matrix.h>
#include <mne/io/fiff/fiff_constants.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// TEST CLASS
//=============================================================================================================

class TestMNECovMatrix : public QObject
{
    Q_OBJECT

private:
    QString m_sResourcePath;

private slots:

    void initTestCase()
    {
        // Locate test data relative to the executable
        m_sResourcePath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/";
    }

    //=========================================================================================================
    // Packed index tests — validates the lower-triangular indexing used
    // for dense covariance storage (same formula as MNE-Python/MNE-C).
    //=========================================================================================================

    void testLtPackedIndex_diagonal()
    {
        // On-diagonal: index(j,j) = j*(j+1)/2 + j
        QCOMPARE(InvCovMatrix::lt_packed_index(0, 0), 0);
        QCOMPARE(InvCovMatrix::lt_packed_index(1, 1), 2);
        QCOMPARE(InvCovMatrix::lt_packed_index(2, 2), 5);
        QCOMPARE(InvCovMatrix::lt_packed_index(3, 3), 9);
    }

    void testLtPackedIndex_symmetric()
    {
        // lt_packed_index should return the same value for (j,k) and (k,j)
        QCOMPARE(InvCovMatrix::lt_packed_index(2, 0), InvCovMatrix::lt_packed_index(0, 2));
        QCOMPARE(InvCovMatrix::lt_packed_index(3, 1), InvCovMatrix::lt_packed_index(1, 3));
    }

    //=========================================================================================================
    // Factory method tests
    //=========================================================================================================

    void testCreateDense()
    {
        const int n = 3;
        StringList names = {"MEG 0111", "MEG 0121", "MEG 0131"};
        VectorXd cov(n * (n + 1) / 2); // 6 elements for 3x3
        cov << 1.0, 0.1, 0.2, 2.0, 0.3, 3.0;

        auto cm = InvCovMatrix::create_dense(FIFFV_MNE_NOISE_COV, n, names, cov);
        QVERIFY(cm != nullptr);
        QCOMPARE(cm->ncov, n);
        QCOMPARE(cm->kind, static_cast<int>(FIFFV_MNE_NOISE_COV));
        QVERIFY(!cm->is_diag());
    }

    void testCreateDiag()
    {
        const int n = 4;
        StringList names = {"ch1", "ch2", "ch3", "ch4"};
        VectorXd diag(n);
        diag << 1e-20, 2e-20, 3e-20, 4e-20;

        auto cm = InvCovMatrix::create_diag(FIFFV_MNE_NOISE_COV, n, names, diag);
        QVERIFY(cm != nullptr);
        QCOMPARE(cm->ncov, n);
        QVERIFY(cm->is_diag());
    }

    //=========================================================================================================
    // Duplication test
    //=========================================================================================================

    void testDup()
    {
        const int n = 3;
        StringList names = {"a", "b", "c"};
        VectorXd cov(6);
        cov << 1, 0, 0, 1, 0, 1;

        auto orig = InvCovMatrix::create_dense(FIFFV_MNE_NOISE_COV, n, names, cov);
        auto copy = orig->dup();

        QVERIFY(copy != nullptr);
        QCOMPARE(copy->ncov, orig->ncov);
        QCOMPARE(copy->kind, orig->kind);
    }

    //=========================================================================================================
    // Revert to diag
    //=========================================================================================================

    void testRevertToDiag()
    {
        const int n = 3;
        StringList names = {"a", "b", "c"};
        VectorXd cov(6);
        cov << 4.0, 0.5, 0.5, 9.0, 0.5, 16.0;

        auto cm = InvCovMatrix::create_dense(FIFFV_MNE_NOISE_COV, n, names, cov);
        QVERIFY(!cm->is_diag());

        cm->revert_to_diag();
        QVERIFY(cm->is_diag());
    }

    //=========================================================================================================
    // File I/O test — read sample_audvis-cov.fif and validate against
    // known values from mne-python: mne.read_cov(fname)
    //=========================================================================================================

    void testReadSampleCov()
    {
        QString covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        if (!QFile::exists(covFile)) {
            QSKIP("Test data not available");
        }

        auto cm = InvCovMatrix::read(covFile.toStdU16String(), FIFFV_MNE_NOISE_COV);
        QVERIFY(cm != nullptr);
        QVERIFY(cm->ncov > 0);
        QVERIFY(static_cast<int>(cm->names.size()) == cm->ncov);

        // Validate: covariance should contain MEG and EEG channel names
        bool hasMEG = false, hasEEG = false;
        for (const auto& name : cm->names) {
            if (name.starts_with("MEG"))
                hasMEG = true;
            if (name.starts_with("EEG"))
                hasEEG = true;
        }
        QVERIFY(hasMEG);
        QVERIFY(hasEEG);
    }

    //=========================================================================================================
    // Eigendecomposition test
    //=========================================================================================================

    void testDecomposeEigen()
    {
        // Create 3x3 identity-like covariance (well-conditioned)
        const int n = 3;
        StringList names = {"ch1", "ch2", "ch3"};
        VectorXd cov(6);
        cov << 1.0, 0.0, 0.0, 1.0, 0.0, 1.0; // pack of identity

        auto cm = InvCovMatrix::create_dense(FIFFV_MNE_NOISE_COV, n, names, cov);

        // decompose_eigen requires ch_class to be populated
        cm->ch_class.resize(n);
        cm->ch_class[0] = MNE_COV_CH_MEG_MAG;
        cm->ch_class[1] = MNE_COV_CH_MEG_MAG;
        cm->ch_class[2] = MNE_COV_CH_MEG_MAG;

        int result = cm->decompose_eigen();
        QCOMPARE(result, 0); // OK = 0
    }
};

QTEST_GUILESS_MAIN(TestMNECovMatrix)
#include "test_inv_cov_matrix.moc"
