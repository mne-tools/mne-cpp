//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inv_cov_matrix.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     April, 2026
 * @brief    Tests for the noise covariance of the dipole fit (picking without MEG-EEG cross terms,
 *           classification, regularisation, diagonal form, projection, eigendecomposition, whitening).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/inv/dipole_fit/detail/noise_covariance.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_cov_io.h>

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
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

namespace
{

/** A full covariance over named channels. */
Covariance fullCov(const StringList& names, const MatrixXd& data)
{
    Covariance cov;
    cov.kind = FIFFV_MNE_NOISE_COV;
    cov.dim = static_cast<int>(names.size());
    cov.names = names;
    cov.data = data;
    return cov;
}

/** A channel of a kind and unit. */
ChannelInfo channel(const std::string& name, int kind, int unit)
{
    ChannelInfo ch;
    ch.ch_name = name;
    ch.kind = kind;
    ch.unit = unit;
    return ch;
}

} // namespace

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
    // Picking keeps the order of the names and can drop the MEG-EEG cross terms
    //=========================================================================================================

    void testPickOmitsMegEeg()
    {
        MatrixXd data(3, 3);
        data << 1.0, 0.1, 0.2,
            0.1, 2.0, 0.3,
            0.2, 0.3, 3.0;
        Covariance cov = fullCov({"MEG 0111", "EEG 001", "MEG 0121"}, data);
        cov.bads = {"EEG 001"};

        const StringList names = {"MEG 0121", "EEG 001", "MEG 0111"};
        const auto picked = detail::pick_noise_cov(cov, names, true);
        QVERIFY(picked);
        QCOMPARE(picked->names, names);
        QCOMPARE(picked->bads, cov.bads);
        QCOMPARE(picked->data(0, 0), 3.0);
        QCOMPARE(picked->data(0, 2), 0.2);
        QCOMPARE(picked->data(2, 0), 0.2);
        QCOMPARE(picked->data(0, 1), 0.0); // MEG-EEG
        QCOMPARE(picked->data(1, 2), 0.0);

        const auto kept = detail::pick_noise_cov(cov, names, false);
        QVERIFY(kept);
        QCOMPARE(kept->data(0, 1), 0.3);
        QVERIFY(!detail::pick_noise_cov(cov, StringList{"MEG 9999"}, false));
        QVERIFY(!detail::pick_noise_cov(cov, StringList{}, false));
    }

    //=========================================================================================================
    // Regularisation adds a fraction of the average variance of each channel type
    //=========================================================================================================

    void testClassifyAndRegularize()
    {
        Covariance cov = fullCov({"MEG 0111", "MEG 0112", "MEG 0113", "EEG 001"}, Vector4d(1.0, 3.0, 4.0, 8.0).asDiagonal());
        const std::vector<ChannelInfo> chs = {channel("MEG 0111", FIFFV_MEG_CH, FIFF_UNIT_T),
                                              channel("MEG 0112", FIFFV_MEG_CH, FIFF_UNIT_T_M),
                                              channel("MEG 0113", FIFFV_MEG_CH, FIFF_UNIT_T_M),
                                              channel("EEG 001", FIFFV_EEG_CH, FIFF_UNIT_V)};
        QVERIFY(!detail::classify_noise_channels(cov, {}));
        QVERIFY(detail::classify_noise_channels(cov, chs));
        QCOMPARE(cov.chClass, Vector4i(FIFFV_MNE_COV_CH_MEG_MAG, FIFFV_MNE_COV_CH_MEG_GRAD, FIFFV_MNE_COV_CH_MEG_GRAD, FIFFV_MNE_COV_CH_EEG));

        detail::regularize_noise_cov(cov, Vector3f(0.5f, 0.1f, 0.25f));
        QVERIFY(std::abs(cov.data(0, 0) - 1.5) < 1e-6);
        QVERIFY(std::abs(cov.data(1, 1) - 3.35) < 1e-6);
        QVERIFY(std::abs(cov.data(2, 2) - 4.35) < 1e-6);
        QVERIFY(std::abs(cov.data(3, 3) - 10.0) < 1e-6);
        QCOMPARE(cov.data(0, 1), 0.0);
    }

    //=========================================================================================================
    // Revert to diag
    //=========================================================================================================

    void testRevertToDiag()
    {
        MatrixXd data(3, 3);
        data << 4.0, 0.5, 0.5,
            0.5, 9.0, 0.5,
            0.5, 0.5, 16.0;
        Covariance cov = fullCov({"a", "b", "c"}, data);
        cov.eig = Vector3d::Ones();
        cov.eigvec = Matrix3d::Identity();

        detail::revert_noise_cov_to_diag(cov);
        QVERIFY(cov.diag);
        QCOMPARE(cov.data.cols(), Index{1});
        QCOMPARE(VectorXd(cov.data.col(0)), Vector3d(4.0, 9.0, 16.0));
        QCOMPARE(cov.eig.size(), Index{0});
        QCOMPARE(detail::noise_whitener(cov).diagonal(), Vector3d(0.5, 1.0 / 3.0, 0.25));
    }

    //=========================================================================================================
    // Projection from both sides
    //=========================================================================================================

    void testProject()
    {
        Covariance cov = fullCov({"a", "b"}, Matrix2d::Identity());
        Matrix2d proj;
        proj << 0.5, -0.5,
            -0.5, 0.5; // removes (1, 1) / sqrt(2)
        QVERIFY(detail::project_noise_cov(cov, proj));
        QVERIFY((cov.data - proj).cwiseAbs().maxCoeff() < 1e-15);
        QVERIFY(!detail::project_noise_cov(cov, Matrix3d::Identity()));
    }

    //=========================================================================================================
    // File I/O and decomposition: sample_audvis-cov.fif as mne.read_cov reads it
    //=========================================================================================================

    void testReadSampleCov()
    {
        QString covFile = m_sResourcePath + "MEG/sample/sample_audvis-cov.fif";
        if (!QFile::exists(covFile)) {
            QSKIP("Test data not available");
        }

        const auto cov = read_cov(covFile.toStdU16String());
        QVERIFY(cov);
        QCOMPARE(cov->dim, 366);
        QCOMPARE(static_cast<int>(cov->names.size()), cov->dim);

        bool hasMEG = false, hasEEG = false;
        for (const auto& name : cov->names) {
            if (name.starts_with("MEG"))
                hasMEG = true;
            if (name.starts_with("EEG"))
                hasEEG = true;
        }
        QVERIFY(hasMEG);
        QVERIFY(hasEEG);
    }

    //=========================================================================================================
    // Eigendecomposition and whitening
    //=========================================================================================================

    void testDecomposeEigen()
    {
        // A well-conditioned covariance whitens to unit variance
        Matrix3d data;
        data << 4.0, 1.0, 0.0,
            1.0, 3.0, 0.5,
            0.0, 0.5, 2.0;
        Covariance cov = fullCov({"ch1", "ch2", "ch3"}, data);
        QVERIFY(detail::noise_whitener(cov).size() == 0); // not decomposed
        QVERIFY(!detail::decompose_noise_cov(cov));       // not classified

        cov.chClass = Vector3i::Constant(FIFFV_MNE_COV_CH_MEG_MAG);
        QVERIFY(detail::decompose_noise_cov(cov));
        QCOMPARE(cov.eig.size(), Index{3});
        QVERIFY(cov.eig[0] <= cov.eig[1] && cov.eig[1] <= cov.eig[2]);
        const MatrixXd whitener = detail::noise_whitener(cov);
        QVERIFY((whitener * data * whitener.transpose() - Matrix3d::Identity()).cwiseAbs().maxCoeff() < 1e-6);

        // A rank-deficient one keeps a zero component, and a requested rank drops more
        Covariance deficient = fullCov({"ch1", "ch2", "ch3"}, Vector3d(1.0, 1.0, 1.0) * Vector3d(1.0, 1.0, 1.0).transpose() + Vector3d(1.0, -1.0, 0.0) * Vector3d(1.0, -1.0, 0.0).transpose());
        deficient.chClass = Vector3i::Constant(FIFFV_MNE_COV_CH_MEG_GRAD);
        QVERIFY(detail::decompose_noise_cov(deficient));
        QCOMPARE(deficient.eig[0], 0.0);
        QVERIFY(deficient.eig[1] > 0.0);
        QCOMPARE(detail::noise_whitener(deficient).row(0).norm(), 0.0);

        Covariance ranked = fullCov({"ch1", "ch2", "ch3"}, data);
        ranked.chClass = Vector3i::Constant(FIFFV_MNE_COV_CH_MEG_MAG);
        QVERIFY(detail::decompose_noise_cov(ranked, 2));
        QCOMPARE(ranked.eig[0], 0.0);
        QVERIFY(ranked.eig[1] > 0.0);
    }
};

QTEST_GUILESS_MAIN(TestMNECovMatrix)
#include "test_inv_cov_matrix.moc"
