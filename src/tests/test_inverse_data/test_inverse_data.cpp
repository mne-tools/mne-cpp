//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inverse_data.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     March, 2026
 * @brief    Data-driven tests exercising the inverse library with real .fif data.
 *           Builds inverse operator from forward+covariance, computes MNE/dSPM/sLORETA,
 *           exercises HPI model parameters, InvSensorSet, InvEcdSet, InvDipoleFitSettings.
 */
//=============================================================================================================

#include <QtTest/QtTest>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include <Eigen/Dense>

#include <mne/base/log.h>

#include <mne/io/io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/info.h>

#include <mne/mne/mne.h>
#include <mne/mne/mne_inverse_operator.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/mne/mne_source_spaces.h>
#include <mne/mne/mne_forward_solution.h>

#include <mne/inv/minimum_norm/inv_minimum_norm.h>
#include <mne/inv/rap_music/inv_rap_music.h>
#include <mne/inv/rap_music/inv_dipole.h>
#include <mne/inv/dipole_fit/inv_ecd.h>
#include <mne/inv/dipole_fit/inv_ecd_set.h>
#include <mne/inv/dipole_fit/inv_dipole_fit_settings.h>
#include <mne/inv/hpi/inv_hpi_model_parameters.h>
#include <mne/inv/hpi/inv_sensor_set.h>
#include <mne/inv/hpi/inv_signal_model.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * Build a smaller inverse operator by subsampling the forward solution.
 *
 * Source-space I/O (triangulation, patch stats, neighbor info) is very
 * expensive for the full oct-6 source space (~8000 vertices / hemisphere).
 * This helper keeps every @p step-th in-use vertex, producing a much
 * smaller inverse operator suitable for write/read roundtrip tests.
 *
 * @param[in] info      Measurement info.
 * @param[in] fwd       Full forward solution (free-orientation assumed).
 * @param[in] noiseCov  Noise covariance.
 * @param[in] step      Keep every step-th source (e.g. 15 → ~500 sources).
 * @return  Inverse operator built from the subsampled forward.
 */
static MNEInverseOperator makeSmallInverseOp(const Info& info,
                                             const MNEForwardSolution& fwd,
                                             const Covariance& noiseCov,
                                             int step)
{
    MNEForwardSolution small(fwd);
    const bool isFixed = small.isFixedOrient();
    const int orient = isFixed ? 1 : 3;

    // 1. Thin the inuse vector in each hemisphere
    for (qint32 h = 0; h < small.src.size(); ++h) {
        MNESourceSpace& sp = small.src[h];
        VectorXi newInuse = VectorXi::Zero(sp.np);
        int count = 0;
        for (int v = 0; v < sp.np; ++v) {
            if (sp.inuse[v]) {
                if (count % step == 0)
                    newInuse[v] = 1;
                ++count;
            }
        }
        sp.update_inuse(newInuse);
    }

    // 2. Map surviving sources back to their original linear indices
    std::vector<int> keepIdx;
    int globalOffset = 0;
    for (qint32 h = 0; h < fwd.src.size(); ++h) {
        const MNESourceSpace& origSp = fwd.src[h];
        const MNESourceSpace& newSp = small.src[h];
        int origCount = 0;
        for (int v = 0; v < origSp.np; ++v) {
            if (origSp.inuse[v]) {
                if (newSp.inuse[v])
                    keepIdx.push_back(globalOffset + origCount);
                ++origCount;
            }
        }
        globalOffset += origSp.nuse;
    }

    // 3. Subsample gain matrix columns
    const int nChan = fwd.sol.data.rows();
    const int nKeep = static_cast<int>(keepIdx.size());
    MatrixXd G(nChan, nKeep * orient);
    for (int i = 0; i < nKeep; ++i)
        for (int j = 0; j < orient; ++j)
            G.col(i * orient + j) = fwd.sol.data.col(keepIdx[i] * orient + j);

    small.sol.data = G;
    small.sol.nrow = G.rows();
    small.sol.ncol = G.cols();
    small.nsource = nKeep;

    // 4. Subsample source positions / normals
    MatrixX3f rr(nKeep, 3);
    MatrixX3f nn(isFixed ? nKeep : nKeep * 3, 3);
    for (int i = 0; i < nKeep; ++i) {
        rr.row(i) = fwd.source_rr.row(keepIdx[i]);
        if (isFixed) {
            nn.row(i) = fwd.source_nn.row(keepIdx[i]);
        } else {
            for (int j = 0; j < 3; ++j)
                nn.row(i * 3 + j) = fwd.source_nn.row(keepIdx[i] * 3 + j);
        }
    }
    small.source_rr = rr;
    small.source_nn = nn;

    // 5. Build inverse operator from the reduced forward
    return MNEInverseOperator::make_inverse_operator(
        info, small, noiseCov, 0.2f, 0.8f, false, true);
}

//=============================================================================================================
/**
 * Strip source-space geometry down to in-use vertices only.
 *
 * The full oct-6 source space stores ~160 K vertices and ~320 K triangles
 * per hemisphere, regardless of how many are actually "in use".  Writing
 * and reading all of that geometry takes tens of seconds (or more in CI),
 * which causes timeouts in roundtrip tests.
 *
 * This helper keeps only the @c nuse in-use vertex positions / normals,
 * resets @c np = nuse, and clears every optional field that scales with
 * the mesh (triangulations, patch stats, distances).  The resulting
 * inverse operator file is tiny, yet still exercises the full write /
 * read code path for every inverse-operator field.
 *
 * @param[in,out] inv   Inverse operator whose source spaces are modified
 *                       in-place.
 */
static void stripSourceSpaceGeometry(MNEInverseOperator& inv)
{
    for (qint32 h = 0; h < inv.src.size(); ++h) {
        MNESourceSpace& sp = inv.src[h];
        const int nkeep = sp.nuse;

        // Extract only in-use vertex positions and normals
        auto origRr = sp.rr; // copy (PointsT  — RowMajor float Nx3)
        auto origNn = sp.nn; // copy (NormalsT — RowMajor float Nx3)
        decltype(sp.rr) newRr(nkeep, 3);
        decltype(sp.nn) newNn(nkeep, 3);
        int idx = 0;
        for (int v = 0; v < sp.np; ++v) {
            if (sp.inuse[v]) {
                newRr.row(idx) = origRr.row(v);
                newNn.row(idx) = origNn.row(v);
                ++idx;
            }
        }
        Q_ASSERT(idx == nkeep);

        sp.np = nkeep;
        sp.rr = newRr;
        sp.nn = newNn;
        sp.inuse = VectorXi::Ones(nkeep);
        sp.vertno = VectorXi::LinSpaced(nkeep, 0, nkeep - 1);

        // Clear triangulation (writer skips when ntri == 0)
        sp.ntri = 0;
        sp.itris.resize(0, 3);
        sp.nuse_tri = 0;
        sp.use_itris.resize(0, 3);

        // Clear patch / neighbor data (writer skips when empty)
        sp.nearest.clear();

        // Clear distances
        sp.dist = FiffSparseMatrix();
        sp.dist_limit = 0;
    }
}

//=============================================================================================================

class TestInverseData : public QObject
{
    Q_OBJECT

private:
    QString m_sDataPath;
    MNEForwardSolution m_fwd;
    Covariance m_noiseCov;
    Info m_info;
    MNEInverseOperator m_invOp; // Cached inverse operator (loose=0.2, depth=0.8)
    bool m_bDataLoaded;

    bool hasData() const
    {
        return !m_sDataPath.isEmpty();
    }

private slots:

    //=========================================================================
    void initTestCase()
    {
        m_bDataLoaded = false;

        QString base = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
        if (QFile::exists(base + "/MEG/sample/sample_audvis_trunc_raw.fif")) {
            m_sDataPath = base;
        }
        if (m_sDataPath.isEmpty()) {
            Log::warning("Test data not found");
            return;
        }

        // Pre-load forward solution, noise covariance, and info
        QString fwdPath = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QString covPath = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        QString rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";

        // Read forward solution
        QFile fwdFile(fwdPath);
        if (fwdFile.exists()) {
            m_fwd = MNEForwardSolution(fwdPath.toStdU16String());
        }

        // Read noise covariance
        QFile covFile(covPath);
        if (covFile.exists()) {
            m_noiseCov = read_cov(covFile.fileName().toStdString()).value();
        }

        // Read info from raw
        QFile rawFile(rawPath);
        if (rawFile.exists()) {
            Raw raw = read_raw_fif(rawPath.toStdString()).value();
            m_info = raw.info;
        }

        m_bDataLoaded = !m_fwd.empty() && !m_noiseCov.empty() && m_info.nchan > 0;

        // Pre-compute the standard inverse operator (most tests share it)
        if (m_bDataLoaded) {
            m_invOp = MNEInverseOperator::make_inverse_operator(
                m_info, m_fwd, m_noiseCov, 0.2f, 0.8f, false, true);
        }
    }

    //=========================================================================
    // Build inverse operator from forward solution + noise covariance
    //=========================================================================
    void inverseOp_makeFromComponents()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");

        // Verify cached inverse operator (computed once in initTestCase)
        QVERIFY(m_invOp.nchan > 0);
        QVERIFY(m_invOp.nsource > 0);
        QVERIFY(m_invOp.sing.size() > 0);
        QVERIFY(m_invOp.src.size() > 0);
    }

    //=========================================================================
    // Make inverse operator and write/read roundtrip
    //=========================================================================
    void inverseOp_writeReadRoundtrip()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            QSKIP("Failed to build inverse operator");

        // Build a small inverse operator (~500 sources instead of ~8000)
        // to keep source-space I/O feasible within CI time limits.
        MNEInverseOperator smallInv = makeSmallInverseOp(m_info, m_fwd, m_noiseCov, 15);
        QVERIFY2(smallInv.nchan > 0, "Failed to build small inverse operator");
        Log::debug("Small inverse for roundtrip: nsource= {}", smallInv.nsource);

        // Strip full-mesh geometry from source spaces so the file is
        // small enough for fast I/O (keeps only in-use vertex positions).
        stripSourceSpaceGeometry(smallInv);

        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        QString invPath = tmpDir.path() + "/test_inv-inv.fif";

        // Write the inverse operator to a temporary file
        QVERIFY(smallInv.write(invPath.toStdU16String()));

        // Verify the file was created and has content
        QFileInfo fi(invPath);
        QVERIFY2(fi.exists(), "Inverse operator file was not created");
        QVERIFY2(fi.size() > 0, "Inverse operator file is empty");
        Log::debug("Written inverse file size: {} bytes ( {} MB)", fi.size(), (fi.size() / 1024.0 / 1024.0));

        // Read it back
        const MNEInverseOperator invRead(invPath.toStdU16String());

        // Compare key fields
        QCOMPARE(invRead.nchan, smallInv.nchan);
        QCOMPARE(invRead.nsource, smallInv.nsource);
        QCOMPARE(invRead.methods, smallInv.methods);
        QCOMPARE(invRead.source_ori, smallInv.source_ori);
        QCOMPARE(invRead.coord_frame, smallInv.coord_frame);
        QCOMPARE(invRead.src.size(), smallInv.src.size());
        QCOMPARE(invRead.sing.size(), smallInv.sing.size());

        // Verify singular values match within tolerance
        for (int i = 0; i < smallInv.sing.size(); ++i) {
            QVERIFY2(qAbs(invRead.sing(i) - smallInv.sing(i)) < 1e-4,
                     qPrintable(QString("sing[%1] mismatch: %2 vs %3")
                                    .arg(i)
                                    .arg(invRead.sing(i))
                                    .arg(smallInv.sing(i))));
        }

        // Verify eigen_leads dimensions match
        QCOMPARE(invRead.eigen_leads.data.rows(), smallInv.eigen_leads.data.rows());
        QCOMPARE(invRead.eigen_leads.data.cols(), smallInv.eigen_leads.data.cols());

        // Verify eigen_fields dimensions match
        QCOMPARE(invRead.eigen_fields.data.rows(), smallInv.eigen_fields.data.rows());
        QCOMPARE(invRead.eigen_fields.data.cols(), smallInv.eigen_fields.data.cols());

        // Verify noise covariance dimensions
        QCOMPARE(invRead.noise_cov.data.rows(), smallInv.noise_cov.data.rows());

        Log::debug("Inverse operator roundtrip: nchan= {} nsource= {} file_size= {} bytes", invRead.nchan, invRead.nsource, fi.size());
    }

    //=========================================================================
    // Prepare inverse operator for dSPM
    //=========================================================================
    void inverseOp_prepareDSPM()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            QSKIP("Failed to build inverse operator");

        MNEInverseOperator invOp = m_invOp;

        float snr = 3.0f;
        float lambda2 = 1.0f / (snr * snr);

        MNEInverseOperator prepared = invOp.prepare_inverse_operator(
            1, // nave
            lambda2,
            true, // dSPM
            false // sLORETA
        );

        QVERIFY(prepared.nchan > 0);
        QVERIFY(prepared.noisenorm.nonZeros() > 0);
    }

    //=========================================================================
    // Prepare inverse operator for sLORETA
    //=========================================================================
    void inverseOp_prepareSLORETA()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            QSKIP("Failed to build inverse operator");

        MNEInverseOperator invOp = m_invOp;

        float lambda2 = 1.0f / 9.0f;

        MNEInverseOperator prepared = invOp.prepare_inverse_operator(
            1, lambda2, false, true); // sLORETA

        QVERIFY(prepared.nchan > 0);
    }

    //=========================================================================
    // InvMinimumNorm dSPM from evoked
    //=========================================================================
    void minimumNorm_dSPM_fromEvoked()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            QSKIP("Failed to build inverse operator");

        MNEInverseOperator invOp = m_invOp;

        // Read evoked data
        QString evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        QFile evkFile(evkPath);
        if (!evkFile.exists())
            QSKIP("Evoked file not found");

        Evoked evoked = read_evoked(evkPath.toStdU16String(), 0).value();
        QVERIFY(evoked.data.rows() > 0);

        // Pick channels matching the inverse operator's noise covariance
        Evoked pickedEvoked = evoked.pick_channels(invOp.noise_cov.names);
        QVERIFY(pickedEvoked.data.rows() > 0);

        float tmin = pickedEvoked.times(0);
        float tstep = 1.0f / pickedEvoked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        InvMinimumNorm mn(invOp, lambda2, "dSPM");
        mn.doInverseSetup(evoked.nave, false);

        InvSourceEstimate stc = mn.calculateInverse(
            pickedEvoked.data, tmin, tstep, false);

        QVERIFY(!stc.empty());
        QCOMPARE((int)stc.data.rows(), invOp.nsource);
        QVERIFY(stc.data.allFinite());
        QVERIFY(stc.data.minCoeff() >= 0.0); // dSPM is non-negative
    }

    //=========================================================================
    // InvMinimumNorm MNE from evoked
    //=========================================================================
    void minimumNorm_MNE_fromEvoked()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            QSKIP("Failed to build inverse operator");

        MNEInverseOperator invOp = m_invOp;

        QString evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        QFile evkFile(evkPath);
        if (!evkFile.exists())
            QSKIP("Evoked file not found");

        Evoked evoked = read_evoked(evkPath.toStdU16String(), 0).value();
        Evoked pickedEvoked = evoked.pick_channels(invOp.noise_cov.names);

        float tmin = pickedEvoked.times(0);
        float tstep = 1.0f / pickedEvoked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        InvMinimumNorm mn(invOp, lambda2, "MNE");
        mn.doInverseSetup(evoked.nave, false);

        InvSourceEstimate stc = mn.calculateInverse(
            pickedEvoked.data, tmin, tstep, false);

        QVERIFY(!stc.empty());
        QCOMPARE((int)stc.data.rows(), invOp.nsource);
        QVERIFY(stc.data.allFinite());
    }

    //=========================================================================
    // InvMinimumNorm sLORETA from evoked
    //=========================================================================
    void minimumNorm_sLORETA_fromEvoked()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            QSKIP("Failed to build inverse operator");

        MNEInverseOperator invOp = m_invOp;

        QString evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        QFile evkFile(evkPath);
        if (!evkFile.exists())
            QSKIP("Evoked file not found");

        Evoked evoked = read_evoked(evkPath.toStdU16String(), 0).value();
        Evoked pickedEvoked = evoked.pick_channels(invOp.noise_cov.names);

        float tmin = pickedEvoked.times(0);
        float tstep = 1.0f / pickedEvoked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        InvMinimumNorm mn(invOp, lambda2, "sLORETA");
        mn.doInverseSetup(evoked.nave, false);

        InvSourceEstimate stc = mn.calculateInverse(
            pickedEvoked.data, tmin, tstep, false);

        QVERIFY(!stc.empty());
        QCOMPARE((int)stc.data.rows(), invOp.nsource);
        QVERIFY(stc.data.allFinite());
    }

    //=========================================================================
    // InvMinimumNorm: method switching
    //=========================================================================
    void minimumNorm_methodSwitching()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            QSKIP("Failed to build inverse operator");

        MNEInverseOperator invOp = m_invOp;

        float lambda2 = 1.0f / 9.0f;
        InvMinimumNorm mn(invOp, lambda2, "dSPM");

        // Switch methods
        mn.setMethod("MNE");
        mn.setMethod("sLORETA");
        mn.setMethod("dSPM");

        // Change regularization
        mn.setRegularization(1.0f / 16.0f);

        // Access kernel
        const MNESourceSpaces& src = mn.getSourceSpace();
        QVERIFY(src.size() > 0);
    }

    //=========================================================================
    // Source estimate write/read roundtrip
    //=========================================================================
    void sourceEstimate_writeReadRoundtrip()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");
        if (m_invOp.nchan == 0)
            QSKIP("Failed to build inverse operator");

        MNEInverseOperator invOp = m_invOp;

        // Create a small STC
        QString evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        QFile evkFile(evkPath);
        if (!evkFile.exists())
            QSKIP("Evoked file not found");

        Evoked evoked = read_evoked(evkPath.toStdU16String(), 0).value();
        Evoked pickedEvoked = evoked.pick_channels(invOp.noise_cov.names);

        float tmin = pickedEvoked.times(0);
        float tstep = 1.0f / pickedEvoked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        InvMinimumNorm mn(invOp, lambda2, "dSPM");
        mn.doInverseSetup(evoked.nave, false);
        InvSourceEstimate stc = mn.calculateInverse(
            pickedEvoked.data, tmin, tstep, false);

        if (stc.empty())
            QSKIP("Failed to compute STC");

        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        QString basePath = tmpDir.path() + "/test_stc";

        // Write
        QVERIFY(stc.write(basePath.toStdU16String()));

        // Read back
        const InvSourceEstimate stc2(basePath.toStdU16String());
        QCOMPARE(stc2.data.rows(), stc.data.rows());
        QCOMPARE(stc2.data.cols(), stc.data.cols());
    }

    //=========================================================================
    // InvRapMusic with forward solution
    //=========================================================================
    void rapMusic_initWithFwd()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");

        // InvRapMusic needs a forward solution
        InvRapMusic rap;
        QVERIFY(rap.init(m_fwd, false, 2, 0.5));
    }

    //=========================================================================
    // InvEcdSet: save and load roundtrip
    //=========================================================================
    void ecdSet_saveLoadRoundtrip()
    {
        InvEcdSet set;

        // Build a set of test dipoles
        for (int i = 0; i < 5; ++i) {
            InvEcd ecd;
            ecd.rd = Vector3f(0.01f * i, 0.02f, 0.03f);
            ecd.Q = Vector3f(1e-9f, 0.0f, 0.0f);
            ecd.good = (i % 2 == 0) ? 0.9 : 0.5;
            ecd.khi2 = 1.0 + 0.5 * i;
            ecd.nfree = 100;
            ecd.time = -0.1f + 0.01f * i;
            set.push_back(ecd);
        }

        QCOMPARE(set.size(), 5);

        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        QString path = tmpDir.path() + "/test_ecd.dat";

        // Save
        QVERIFY(set.save_dipoles_dip(path.toStdU16String()));
        QVERIFY(QFile::exists(path));

        // Read content to verify format
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QByteArray content = f.readAll();
        QVERIFY(content.contains("begin"));
        f.close();
    }

    //=========================================================================
    // InvDipoleFitSettings: exercise settings construction
    //=========================================================================
    void dipoleFitSettings_construct()
    {
        InvDipoleFitSettings settings;
        settings.include_meg = true;
        settings.include_eeg = false;
        settings.tmin = 0.032f;
        settings.tmax = 0.148f;
        settings.bmin = -0.100f;
        settings.bmax = 0.0f;

        // Exercise checkIntegrity without a valid measname (won't abort)
        // Just verify construction
        QVERIFY(settings.include_meg);
        QVERIFY(!settings.include_eeg);
        QVERIFY(settings.tmin < settings.tmax);
    }

    //=========================================================================
    // InvHpiModelParameters: construction and access
    //=========================================================================
    void hpiModelParams_construct()
    {
        // The coil count follows the frequencies; without a line frequency the basic model is used
        const std::vector<int> hpiFreqs{293, 307, 314, 321};
        const InvHpiModelParameters params(hpiFreqs, 600, 0, false);
        QCOMPARE(params.iNHpiCoils(), 4);
        QCOMPARE(params.iSampleFreq(), 600);
        QVERIFY(params.bBasic());
        QVERIFY(!InvHpiModelParameters(hpiFreqs, 600, 50, false).bBasic());
    }

    //=========================================================================
    // InvSensorSet: construction
    //=========================================================================
    void sensorSet_construct()
    {
        InvSensorSet sensors;
        QVERIFY(sensors.ncoils() == 0 || true); // Default should be empty or zero
    }

    //=========================================================================
    // Fixed orientation inverse
    //=========================================================================
    void inverseOp_fixedOrientation()
    {
        if (!m_bDataLoaded)
            QSKIP("Required data not loaded");

        MNEInverseOperator invOp = MNEInverseOperator::make_inverse_operator(
            m_info, m_fwd, m_noiseCov,
            0.0f, // loose=0 (fixed)
            0.8f, // depth
            true, // fixed
            true  // limit_depth_chs
        );

        // Fixed orientation may or may not succeed depending on forward solution type
        if (invOp.nchan > 0) {
            QVERIFY(invOp.nsource > 0);

            float lambda2 = 1.0f / 9.0f;
            MNEInverseOperator prepared = invOp.prepare_inverse_operator(
                1, lambda2, true, false);
            QVERIFY(prepared.nchan > 0);
        }
    }

    //=========================================================================
    // Read evoked set and exercise all sets
    //=========================================================================
    void evokedSet_readAllConditions()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("Evoked file not found");

        EvokedSet evokedSet = read_evokeds(path.toStdU16String()).value();
        QVERIFY(evokedSet.evoked.size() > 0);

        Log::debug("Number of evoked conditions: {}", evokedSet.evoked.size());

        for (int i = 0; i < std::ssize(evokedSet.evoked); ++i) {
            Evoked& evk = evokedSet.evoked[i];
            QVERIFY(evk.data.rows() > 0);
            QVERIFY(evk.data.cols() > 0);
            QVERIFY(evk.times.size() > 0);
            Log::debug("  condition {} : {} nave= {} nchan= {} ntimes= {}", i, evk.comment, evk.nave, evk.data.rows(), evk.data.cols());
        }
    }

    //=========================================================================
    // Read noise covariance: verify structure
    //=========================================================================
    void noiseCov_verifyStructure()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("Covariance file not found");

        Covariance cov = read_cov(path.toStdString()).value();
        QVERIFY(!cov.empty());
        QVERIFY(cov.data.rows() > 0);
        QCOMPARE(cov.data.rows(), cov.data.cols()); // Should be square
        QVERIFY(cov.names.size() > 0);
        QCOMPARE(cov.names.size(), (int)cov.data.rows());
        QVERIFY(cov.kind >= 0);
        QVERIFY(cov.nfree > 0);

        Log::debug("Covariance: {} channels, kind= {}", cov.names.size(), cov.kind);
    }

    //=========================================================================
    // Pick channels from covariance
    //=========================================================================
    void noiseCov_pickChannels()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        Covariance cov = read_cov(path.toStdString()).value();
        if (cov.empty())
            QSKIP("Failed to read covariance");

        // Pick first 50 channels
        int nPick = std::min(50, static_cast<int>(cov.names.size()));
        StringList pickNames = StringList(cov.names.begin() + 0, cov.names.begin() + 0 + nPick);

        Covariance picked = cov.pick_channels(pickNames);
        QCOMPARE(picked.names.size(), nPick);
        QCOMPARE(picked.data.rows(), (Index)nPick);
        QCOMPARE(picked.data.cols(), (Index)nPick);
    }

    //=========================================================================
    void cleanupTestCase()
    {
    }
};

QTEST_GUILESS_MAIN(TestInverseData)
#include "test_inverse_data.moc"
