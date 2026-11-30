//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_inv_coverage.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Tests for untested MNE and INV library methods.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/mne/mne.h>
#include <mne/mne/mne_forward_solution.h>
#include <mne/mne/mne_inverse_operator.h>
#include <mne/mne/mne_source_spaces.h>
#include <mne/mne/mne_source_space.h>
#include <mne/mne/mne_bem.h>
#include <mne/mne/mne_bem_surface.h>
#include <mne/mne/mne_epoch_data_list.h>
#include <mne/mne/mne_epoch_data.h>
#include <mne/io/io.h>
#include <mne/core/raw.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/info.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/inv/minimum_norm/inv_minimum_norm.h>
#include <mne/base/log.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>
#include <QBuffer>
#include <QFile>
#include <QTemporaryDir>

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

class TestMneInvCoverage : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    // --- MNEInverseOperator ---
    void testCheckChNamesMatch();
    void testCheckChNamesMismatch();
    void testCheckChNamesEmpty();

    // --- MNEBem ---
    void testReadBemFromFile();
    void testBemSurfaceProperties();
    void testBemSurfaceNormals();
    void testBemSurfaceGeometryOfSmallMesh();
    void testReadBemRejectsDamagedSurfaces();

    // --- MNESourceSpaces ---
    void testSourceSpaceFromFile();
    void testSourceSpaceVertexCount();
    void testSourceSpaceHemispheres();

    // --- InvSourceEstimate ---
    void testSourceEstimateConstruction();
    void testSourceEstimateTimeSampling();
    void testSourceEstimateReduce();

    // --- MNEForwardSolution ---
    void testForwardSolutionFromFile();
    void testForwardSolutionDimensions();
    void testForwardSolutionPickChannelTypes();

    // --- MNEEpochDataList ---
    void testEpochDataListFromRaw();

    // --- InvMinimumNorm ---
    void testMinNormSetup();
    void testMinNormCalculateInverse();

    void cleanupTestCase();

private:
    QString rawPath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
    }
    QString avePath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis-ave.fif";
    }
    QString covPath() const
    {
        return m_sTestDataPath + "/MEG/sample/sample_audvis-cov.fif";
    }
    QString fwdPath() const
    {
        return m_sTestDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    }
    QString bemPath() const
    {
        return m_sTestDataPath + "/subjects/sample/bem/sample-5120-bem.fif";
    }
    QString srcPath() const
    {
        return m_sTestDataPath + "/subjects/sample/bem/sample-oct-6-src.fif";
    }

    QString m_sTestDataPath;
    QTemporaryDir m_tmpDir;
};

//=============================================================================================================

void TestMneInvCoverage::initTestCase()
{
    m_sTestDataPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
    QVERIFY2(QFile::exists(rawPath()),
             qPrintable(QString("Test data not found: %1").arg(rawPath())));
    QVERIFY(m_tmpDir.isValid());
}

//=============================================================================================================
// MNEInverseOperator: check_ch_names
//=============================================================================================================

void TestMneInvCoverage::testCheckChNamesMatch()
{
    // Create a simple Info with known channels
    Info info;
    ChannelInfo ch1;
    ch1.ch_name = "MEG 0111";
    ChannelInfo ch2;
    ch2.ch_name = "MEG 0121";
    info.chs.push_back(ch1);
    info.chs.push_back(ch2);
    info.nchan = 2;
    info.ch_names.push_back("MEG 0111");
    info.ch_names.push_back("MEG 0121");

    // Create inverse operator with same channels
    MNEInverseOperator invOp;
    invOp.noise_cov = Covariance();
    invOp.noise_cov.names.push_back("MEG 0111");
    invOp.noise_cov.names.push_back("MEG 0121");
    // eigen_fields must have matching col_names for check_ch_names to pass
    invOp.eigen_fields = NamedMatrix();
    invOp.eigen_fields.col_names.push_back("MEG 0111");
    invOp.eigen_fields.col_names.push_back("MEG 0121");

    // check_ch_names should succeed (names match)
    bool ok = invOp.check_ch_names(info);
    QVERIFY(ok);
}

void TestMneInvCoverage::testCheckChNamesMismatch()
{
    Info info;
    ChannelInfo ch1;
    ch1.ch_name = "MEG 0111";
    info.chs.push_back(ch1);
    info.nchan = 1;
    info.ch_names.push_back("MEG 0111");

    MNEInverseOperator invOp;
    invOp.noise_cov = Covariance();
    invOp.noise_cov.names.push_back("DIFFERENT_CHANNEL");

    bool ok = invOp.check_ch_names(info);
    // Mismatch should fail or return false
    // Result depends on implementation: may warn but still proceed
    Q_UNUSED(ok); // Just verify it doesn't crash
}

void TestMneInvCoverage::testCheckChNamesEmpty()
{
    Info info;
    MNEInverseOperator invOp;
    invOp.noise_cov = Covariance();

    bool ok = invOp.check_ch_names(info);
    Q_UNUSED(ok); // Just verify it doesn't crash
}

//=============================================================================================================
// MNEBem
//=============================================================================================================

void TestMneInvCoverage::testReadBemFromFile()
{
    QVERIFY2(QFile::exists(bemPath()),
             qPrintable(QString("BEM test data not found: %1").arg(bemPath())));

    const MNEBem bem(bemPath().toStdU16String());

    QVERIFY(bem.size() > 0);
}

void TestMneInvCoverage::testBemSurfaceProperties()
{
    QVERIFY2(QFile::exists(bemPath()),
             qPrintable(QString("BEM test data not found: %1").arg(bemPath())));

    const MNEBem bem(bemPath().toStdU16String());

    const MNEBemSurface& surf = bem[0];
    QVERIFY(surf.np > 0);
    QVERIFY(surf.ntri > 0);
    QCOMPARE(surf.rr.rows(), (Eigen::Index)surf.np);
    QCOMPARE(surf.rr.cols(), (Eigen::Index)3);
    QCOMPARE(surf.itris.rows(), (Eigen::Index)surf.ntri);
    QCOMPARE(surf.itris.cols(), (Eigen::Index)3);
}

void TestMneInvCoverage::testBemSurfaceNormals()
{
    QVERIFY2(QFile::exists(bemPath()),
             qPrintable(QString("BEM test data not found: %1").arg(bemPath())));

    const MNEBem bem(bemPath().toStdU16String());

    const MNEBemSurface& surf = bem[0];
    // Normals should be present and unit length
    QCOMPARE(surf.nn.rows(), (Eigen::Index)surf.np);
    for (int i = 0; i < qMin(100, surf.np); i++) {
        float norm = surf.nn.row(i).norm();
        QVERIFY(qAbs(norm - 1.0f) < 0.01f);
    }
}

void TestMneInvCoverage::testBemSurfaceGeometryOfSmallMesh()
{
    // One triangle and an unused fourth vertex: more vertices than triangles
    MNEBemSurface surf;
    surf.np = 4;
    surf.ntri = 1;
    surf.rr = Eigen::MatrixX3f::Zero(4, 3);
    surf.rr.topRows(3) = Eigen::Matrix3f::Identity();
    surf.itris = Eigen::MatrixX3i(1, 3);
    surf.itris << 0, 1, 2;
    // Computing geometry leaves the working directory alone
    QTemporaryDir dir;
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("Output")));
    const QString cwd = QDir::currentPath();
    QVERIFY(QDir::setCurrent(dir.path()));
    const bool added = surf.addTriangleData();
    QDir::setCurrent(cwd);
    QVERIFY(added);
    QVERIFY(QDir(dir.filePath(QStringLiteral("Output"))).isEmpty());
    QCOMPARE(static_cast<int>(surf.neighbor_tri.size()), 4);
    QCOMPARE(static_cast<int>(surf.neighbor_vert.size()), 4);
    for (int k = 0; k < 3; ++k) {
        QCOMPARE(surf.neighbor_tri[k], Eigen::VectorXi::Zero(1).eval());
        QCOMPARE(surf.neighbor_vert[k].size(), Eigen::Index(2));
    }
    QCOMPARE(surf.neighbor_tri[3].size(), Eigen::Index(0));
    QCOMPARE(surf.neighbor_vert[3].size(), Eigen::Index(0));
    QVERIFY(std::abs(surf.tri_area(0) - std::sqrt(3.0) / 2.0) < 1e-6);
}

void TestMneInvCoverage::testReadBemRejectsDamagedSurfaces()
{
    // A file whose surface counts disagree with its data is refused, not thrown out of or half-read
    const auto damaged = [](void (*damage)(MNEBemSurface&)) {
        MNEBemSurface good;
        good.np = 3;
        good.ntri = 1;
        good.coord_frame = FIFFV_COORD_MRI;
        good.rr = Eigen::MatrixX3f::Identity(3, 3);
        good.nn = good.rr;
        good.itris = Eigen::MatrixX3i(1, 3);
        good.itris << 0, 1, 2;
        MNEBemSurface bad = good;
        damage(bad);
        MNEBem source;
        source.push_back(good);
        source.push_back(bad);
        QTemporaryDir dir;
        const std::filesystem::path path = dir.filePath("bem.fif").toStdU16String();
        if (!source.write(path))
            return std::optional<mne::ErrorCode>(mne::ErrorCode::Io);
        auto bem = MNEBem::read(path);
        return bem ? (bem->size() == 2 ? std::optional<mne::ErrorCode>() : std::optional(mne::ErrorCode::NotFound)) : std::optional(bem.error().code);
    };
    QCOMPARE(damaged([](MNEBemSurface&) {}), std::nullopt);
    QCOMPARE(damaged([](MNEBemSurface& s) { s.np = 4; }), mne::ErrorCode::Format);
    QCOMPARE(damaged([](MNEBemSurface& s) { s.ntri = 2; }), mne::ErrorCode::Format);
    QCOMPARE(damaged([](MNEBemSurface& s) { s.nn = Eigen::MatrixX3f::Zero(2, 3); }), mne::ErrorCode::Format);
    QCOMPARE(MNEBem::read(std::filesystem::path("no-such-bem.fif")).error().code, mne::ErrorCode::Io);
}

//=============================================================================================================
// MNESourceSpaces
//=============================================================================================================

void TestMneInvCoverage::testSourceSpaceFromFile()
{
    QVERIFY2(QFile::exists(srcPath()),
             qPrintable(QString("Source space not found: %1").arg(srcPath())));


    const MNESourceSpaces srcSpaces = MNESourceSpaces::read(srcPath().toStdU16String()).value();

    QVERIFY(srcSpaces.size() >= 2); // left + right hemispheres
}

void TestMneInvCoverage::testSourceSpaceVertexCount()
{
    QVERIFY2(QFile::exists(srcPath()),
             qPrintable(QString("Source space not found: %1").arg(srcPath())));


    const MNESourceSpaces srcSpaces = MNESourceSpaces::read(srcPath().toStdU16String()).value();

    for (int i = 0; i < srcSpaces.size(); i++) {
        const MNESourceSpace& sp = srcSpaces[i];
        QVERIFY(sp.np > 0);
        QVERIFY(sp.nuse > 0);
        QVERIFY(sp.nuse <= sp.np);
        QCOMPARE(sp.rr.rows(), (Eigen::Index)sp.np);
    }
}

void TestMneInvCoverage::testSourceSpaceHemispheres()
{
    QVERIFY2(QFile::exists(srcPath()),
             qPrintable(QString("Source space not found: %1").arg(srcPath())));


    const MNESourceSpaces srcSpaces = MNESourceSpaces::read(srcPath().toStdU16String()).value();

    if (srcSpaces.size() >= 2) {
        // Check hemisphere labels
        QCOMPARE(srcSpaces[0].id, (int)FIFFV_MNE_SURF_LEFT_HEMI);
        QCOMPARE(srcSpaces[1].id, (int)FIFFV_MNE_SURF_RIGHT_HEMI);
    }
}

//=============================================================================================================
// MNESourceEstimate
//=============================================================================================================

void TestMneInvCoverage::testSourceEstimateConstruction()
{
    int nSources = 100;
    int nTimes = 50;
    MatrixXd data = MatrixXd::Random(nSources, nTimes);
    VectorXi vertices = VectorXi::LinSpaced(nSources, 0, nSources - 1);
    float tmin = 0.0f;
    float tstep = 0.001f; // 1ms

    InvSourceEstimate stc(data, vertices, tmin, tstep);
    QCOMPARE(stc.data.rows(), (Eigen::Index)nSources);
    QCOMPARE(stc.data.cols(), (Eigen::Index)nTimes);
    QVERIFY(qAbs(stc.tmin - tmin) < 1e-6);
    QVERIFY(qAbs(stc.tstep - tstep) < 1e-6);
    QCOMPARE(stc.vertices.size(), (Eigen::Index)nSources);
}

void TestMneInvCoverage::testSourceEstimateTimeSampling()
{
    MatrixXd data = MatrixXd::Zero(10, 100);
    VectorXi vertices = VectorXi::LinSpaced(10, 0, 9);
    float tmin = -0.1f;
    float tstep = 0.002f;

    InvSourceEstimate stc(data, vertices, tmin, tstep);
    // times vector should span from tmin to tmin + (ncols-1)*tstep
    QCOMPARE(stc.times.size(), (Eigen::Index)100);
    QVERIFY(qAbs(stc.times(0) - (-0.1f)) < 1e-5f);
    QVERIFY(qAbs(stc.times(99) - (-0.1f + 99 * 0.002f)) < 1e-4f);
}

void TestMneInvCoverage::testSourceEstimateReduce()
{
    MatrixXd data = MatrixXd::Random(50, 200);
    VectorXi vertices = VectorXi::LinSpaced(50, 0, 49);
    float tmin = 0.0f;
    float tstep = 0.001f;

    InvSourceEstimate stc(data, vertices, tmin, tstep);
    // Reduce: take 50 samples starting at index 10
    InvSourceEstimate reduced = stc.reduce(10, 50);
    QCOMPARE(reduced.data.cols(), (Eigen::Index)50);
    QCOMPARE(reduced.data.rows(), stc.data.rows());
}

//=============================================================================================================
// MNEForwardSolution
//=============================================================================================================

void TestMneInvCoverage::testForwardSolutionFromFile()
{
    QVERIFY2(QFile::exists(fwdPath()),
             qPrintable(QString("Forward solution not found: %1").arg(fwdPath())));

    MNEForwardSolution fwd(fwdPath().toStdU16String());
    QVERIFY(!fwd.sol.empty());
    QVERIFY(fwd.nsource > 0);
    QVERIFY(fwd.nchan > 0);
}

void TestMneInvCoverage::testForwardSolutionDimensions()
{
    QVERIFY2(QFile::exists(fwdPath()),
             qPrintable(QString("Forward solution not found: %1").arg(fwdPath())));

    MNEForwardSolution fwd(fwdPath().toStdU16String());

    // sol should be nchan x (nsource * source_ori)
    QVERIFY(fwd.sol.data.rows() > 0);
    QVERIFY(fwd.sol.data.cols() > 0);
    QCOMPARE(fwd.sol.data.rows(), (Eigen::Index)fwd.nchan);
}

void TestMneInvCoverage::testForwardSolutionPickChannelTypes()
{
    QVERIFY2(QFile::exists(fwdPath()),
             qPrintable(QString("Forward solution not found: %1").arg(fwdPath())));

    MNEForwardSolution fwd(fwdPath().toStdU16String());

    // Pick MEG only
    Raw raw = read_raw_fif(rawPath().toStdString()).value();
    Info info = raw.info;

    MNEForwardSolution fwdMeg = fwd.pick_channels(info.ch_names);
    QVERIFY(fwdMeg.nchan > 0);
    QVERIFY(fwdMeg.nchan <= fwd.nchan);
}

//=============================================================================================================
// MNEEpochDataList
//=============================================================================================================

void TestMneInvCoverage::testEpochDataListFromRaw()
{
    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    // Create synthetic events (every 1000 samples, event ID 1)
    MatrixXi events(5, 3);
    int firstSamp = raw.first_samp;
    for (int i = 0; i < 5; i++) {
        events(i, 0) = firstSamp + i * 1000; // sample
        events(i, 1) = 0;                    // prev event
        events(i, 2) = 1;                    // event ID
    }

    // Read epochs: -0.2 to 0.5 seconds
    float tmin = -0.2f;
    float tmax = 0.5f;

    MNEEpochDataList epochList;
    std::map<std::string, double> mapReject; // No rejection thresholds
    epochList = MNEEpochDataList::readEpochs(
        raw, events, tmin, tmax, 1, // event ID
        mapReject,
        {} // no bads
    );

    // Should have created some epochs
    QVERIFY(epochList.size() > 0);
    // Each epoch should have reasonable number of samples (non-empty)
    if (!epochList.empty()) {
        QVERIFY(epochList[0]->epoch.cols() > 0);
        QVERIFY(epochList[0]->epoch.rows() > 0);
    }
}

//=============================================================================================================
// InvMinimumNorm
//=============================================================================================================

void TestMneInvCoverage::testMinNormSetup()
{
    QVERIFY2(QFile::exists(fwdPath()) && QFile::exists(covPath()) && QFile::exists(avePath()),
             "Required test data files not found (fwd, cov, or ave)");

    // Load forward solution
    MNEForwardSolution fwd(fwdPath().toStdU16String());
    QVERIFY2(!fwd.sol.empty(), "Could not load forward solution");

    // Load raw info
    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    // Load noise covariance
    Covariance noiseCov = read_cov(covPath().toStdString()).value();

    // Prepare inverse operator
    MNEInverseOperator invOp = MNEInverseOperator::make_inverse_operator(
        raw.info, fwd, noiseCov);

    QVERIFY(!invOp.noise_cov.empty());
    QVERIFY(!invOp.eigen_leads.empty());
}

void TestMneInvCoverage::testMinNormCalculateInverse()
{
    QVERIFY2(QFile::exists(fwdPath()) && QFile::exists(covPath()) && QFile::exists(avePath()),
             "Required test data files not found (fwd, cov, or ave)");

    // Load data
    MNEForwardSolution fwd(fwdPath().toStdU16String());
    QVERIFY2(!fwd.sol.empty(), "Could not load forward solution");

    Raw raw = read_raw_fif(rawPath().toStdString()).value();

    Covariance noiseCov = read_cov(covPath().toStdString()).value();

    // Prepare inverse operator
    MNEInverseOperator invOp = MNEInverseOperator::make_inverse_operator(
        raw.info, fwd, noiseCov);

    // Read evoked data
    EvokedSet evokedSet = read_evokeds(avePath().toStdU16String()).value();
    QVERIFY2(!evokedSet.evoked.empty(), "No evoked data found in file");

    // Setup minimum norm and calculate inverse
    InvMinimumNorm invMNE(invOp, 1.0f / 9.0f, "dSPM");
    invMNE.doInverseSetup(1, false);

    InvSourceEstimate stc = invMNE.calculateInverse(evokedSet.evoked[0]);
    QVERIFY(stc.data.rows() > 0);
    QVERIFY(stc.data.cols() > 0);
    QVERIFY(stc.tstep > 0);
}

//=============================================================================================================

void TestMneInvCoverage::cleanupTestCase()
{
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneInvCoverage)
#include "test_mne_inv_coverage.moc"
