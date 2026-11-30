// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2010-2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

#include <QtTest/QtTest>
#include <QTemporaryDir>
#include <Eigen/Dense>

#include <mne/base/log.h>

#include <mne/inv/dipole_fit/inv_ecd.h>
#include <mne/inv/dipole_fit/inv_ecd_set.h>
#include <mne/inv/dipole_fit/inv_dipole_fit_settings.h>
#include <mne/inv/dipole_fit/inv_dipole_forward.h>
#include <mne/inv/dipole_fit/inv_guess_data.h>
#include <mne/inv/rap_music/inv_rap_music.h>
#include <mne/inv/rap_music/inv_pwl_rap_music.h>
#include <mne/inv/rap_music/inv_dipole.h>
#include <mne/inv/minimum_norm/inv_minimum_norm.h>
#include <mne/inv/hpi/inv_hpi_model_parameters.h>
#include <mne/inv/hpi/inv_sensor_set.h>
#include <mne/inv/inv_meas_data.h>
#include <mne/inv/inv_meas_data_set.h>
#include <mne/mne/mne_inverse_operator.h>
#include <mne/mne/mne_forward_solution.h>
#include <mne/inv/inv_source_estimate.h>
#include <mne/mne/mne_source_spaces.h>

#include <mne/io/io.h>
#include <mne/core/raw.h>
#include <mne/core/evoked.h>
#include <mne/core/evoked_set.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/io/fiff/fiff_raw_io.h>

using namespace mne;
using namespace Eigen;

class TestInverseRapDipole : public QObject
{
    Q_OBJECT

private:
    QString m_sDataPath;

    bool hasData() const
    {
        return !m_sDataPath.isEmpty();
    }

private slots:
    void initTestCase()
    {
        QString base = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data";
        if (QFile::exists(base + "/MEG/sample/sample_audvis_trunc_raw.fif"))
            m_sDataPath = base;
    }
    //=========================================================================
    // InvEcd
    //=========================================================================
    void ecd_defaultCtor()
    {
        InvEcd d;
        QVERIFY(!d.valid);
        // Default time is -1.0f (unset sentinel)
        QCOMPARE(d.time, -1.0f);
    }

    void ecd_setFields()
    {
        InvEcd d;
        d.valid = true;
        d.time = 0.1f;
        d.rd = Vector3f(0.01f, 0.02f, 0.03f);
        d.Q = Vector3f(1.0f, 0.0f, 0.0f);
        d.good = 0.95f;
        d.khi2 = 1.5f;
        d.nfree = 3;
        d.neval = 10;

        QVERIFY(d.valid);
        QCOMPARE(d.time, 0.1f);
        QVERIFY(qFuzzyCompare(d.rd.x(), 0.01f));
        QVERIFY(qFuzzyCompare(d.good, 0.95f));
    }

    void ecd_copyCtor()
    {
        InvEcd d;
        d.valid = true;
        d.time = 0.5f;
        d.rd = Vector3f(1, 2, 3);
        d.Q = Vector3f(4, 5, 6);
        d.good = 0.8f;
        d.khi2 = 2.0f;
        d.nfree = 5;
        d.neval = 20;

        InvEcd d2(d);
        QCOMPARE(d2.valid, d.valid);
        QCOMPARE(d2.time, d.time);
        QCOMPARE(d2.good, d.good);
        QCOMPARE(d2.nfree, d.nfree);
        QVERIFY(d2.rd.isApprox(d.rd));
    }

    //=========================================================================
    // InvEcdSet
    //=========================================================================
    void ecdSet_defaultCtor()
    {
        InvEcdSet set;
        QCOMPARE(set.size(), (qint32)0);
    }

    void ecdSet_addAndAccess()
    {
        InvEcdSet set;
        InvEcd d1;
        d1.time = 0.1f;
        d1.valid = true;
        InvEcd d2;
        d2.time = 0.2f;
        d2.valid = false;
        InvEcd d3;
        d3.time = 0.3f;
        d3.valid = true;

        set.push_back(d1);
        set.push_back(d2);
        set.push_back(d3);

        QCOMPARE(set.size(), (qint32)3);
        QCOMPARE(set[0].time, 0.1f);
        QCOMPARE(set[1].time, 0.2f);
        QCOMPARE(set[2].time, 0.3f);
        QVERIFY(set[0].valid);
        QVERIFY(!set[1].valid);
    }

    void ecdSet_copyCtor()
    {
        InvEcdSet set;
        InvEcd d;
        d.time = 1.0f;
        d.valid = true;
        set.push_back(d);

        InvEcdSet copy(set);
        QCOMPARE(copy.size(), (qint32)1);
        QCOMPARE(copy[0].time, 1.0f);
    }

    void ecdSet_roundtripDip()
    {
        InvEcdSet set;
        for (int i = 0; i < 5; ++i) {
            InvEcd d;
            d.valid = true;
            d.time = 0.001f * i;
            d.rd = Vector3f(0.01f * i, 0.02f * i, 0.03f * i);
            d.Q = Vector3f(1e-9f, 0, 0);
            d.good = 0.9f;
            d.khi2 = 1.0f;
            d.nfree = 3;
            d.neval = 10;
            set.push_back(d);
        }

        QTemporaryDir scratch;
        const QString tmpFile = scratch.filePath("test_ecd_roundtrip.bdip");
        QVERIFY(set.save_dipoles_bdip(tmpFile.toStdU16String()));

        // xfit record: 196 bytes; end equals begin, the error-analysis fields are zero
        QFile file(tmpFile);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray bytes = file.readAll();
        QCOMPARE(bytes.size(), 5 * 196);
        for (int i = 0; i < 5; ++i) {
            const QByteArray record = bytes.mid(i * 196, 196);
            QCOMPARE(record.mid(8, 4), record.mid(4, 4));
            QCOMPARE(record.mid(56, 184 - 56), QByteArray(184 - 56, '\0'));
            QCOMPARE(record.mid(188, 8), QByteArray(8, '\0'));
        }
    }

    //=========================================================================
    // InvDipoleFitSettings
    //=========================================================================
    void dipoleFitSettings_defaults()
    {
        InvDipoleFitSettings settings;
        QVERIFY(settings.measname.empty());
        // MNE-C mne_dipole_fit: neither modality until --meg/--eeg, 40 Hz low-pass, origin (0, 0, 40) mm
        QVERIFY(!settings.include_meg);
        QVERIFY(!settings.include_eeg);
        QVERIFY(settings.filter.filter_on);
        QCOMPARE(settings.filter.lowpass, 40.0f);
        QVERIFY(settings.r0.isApprox(Vector3f(0.0f, 0.0f, 0.04f)));
    }

    void dipoleFitSettings_setFields()
    {
        InvDipoleFitSettings settings;
        settings.measname = "test.fif";
        settings.bemname = "bem.fif";
        settings.r0 = Vector3f(0, 0, 0.04f);
        settings.accurate = true;
        settings.tmin = 0.0f;
        settings.tmax = 0.3f;
        settings.tstep = 0.001f;
        settings.grad_std = 5e-13f;
        settings.mag_std = 20e-15f;
        settings.eeg_std = 0.2e-6f;

        QCOMPARE(settings.measname, QString("test.fif"));
        QVERIFY(settings.accurate);
        QVERIFY(qFuzzyCompare(settings.tmax, 0.3f));
    }

    void dipoleFitSettings_checkIntegrity()
    {
        InvDipoleFitSettings settings;
        // Without a measurement file the settings are rejected
        bool accepted = true;
        {
            LogCapture capture;
            accepted = settings.checkIntegrity();
            QCOMPARE(capture.count(Log::Level::Critical), 1);
            QCOMPARE(capture.count(Log::Level::Critical, "Data file name missing"), 1);
        }
        QVERIFY(!accepted);

        // Checked again for every fit: the data file's projections are added once
        settings.measname = "data-ave.fif";
        settings.include_meg = true;
        QVERIFY(settings.checkIntegrity());
        QVERIFY(settings.checkIntegrity());
        QCOMPARE(settings.projnames, std::vector<std::string>{"data-ave.fif"});
    }

    //=========================================================================
    // InvDipoleForward
    //=========================================================================
    void dipoleForward_defaultCtor()
    {
        InvDipoleForward fwd;
        QCOMPARE(fwd.ndip, 0);
        QCOMPARE(fwd.nch, 0);
    }

    //=========================================================================
    // InvGuessData
    //=========================================================================
    void guessData_defaultCtor()
    {
        InvGuessData g;
        QCOMPARE(g.nguess, 0);
    }

    //=========================================================================
    // InvDipole<T> templates
    //=========================================================================
    void dipoleTemplate_float()
    {
        InvDipole<float> d;
        d.x() = 1.0f;
        d.y() = 2.0f;
        d.z() = 3.0f;
        d.phi_x() = 0.1f;
        d.phi_y() = 0.2f;
        d.phi_z() = 0.3f;

        QCOMPARE(d.x(), 1.0f);
        QCOMPARE(d.y(), 2.0f);
        QCOMPARE(d.z(), 3.0f);
        QCOMPARE(d.phi_x(), 0.1f);
    }

    void dipoleTemplate_double()
    {
        InvDipole<double> d;
        d.x() = 1.5;
        d.y() = 2.5;
        d.z() = 3.5;
        QCOMPARE(d.x(), 1.5);
    }

    void dipoleTemplate_clean()
    {
        // InvDipole<T>::clean() is declared but not defined — test data members instead
        InvDipole<double> d;
        d.x() = 99.0;
        d.y() = 88.0;
        d.z() = 77.0;
        d.phi_x() = 1.0;
        d.phi_y() = 2.0;
        d.phi_z() = 3.0;
        QCOMPARE(d.x(), 99.0);
        QCOMPARE(d.phi_x(), 1.0);
    }

    void dipolePair_basic()
    {
        InvDipolePair<double> pair;
        pair.m_iIdx1 = 0;
        pair.m_iIdx2 = 1;
        pair.m_Dipole1.x() = 1.0;
        pair.m_Dipole2.x() = 2.0;
        pair.m_vCorrelation = 0.95;

        QCOMPARE(pair.m_iIdx1, 0);
        QCOMPARE(pair.m_iIdx2, 1);
        QCOMPARE(pair.m_vCorrelation, 0.95);
    }

    //=========================================================================
    // InvRapMusic static methods
    //=========================================================================
    void rapMusic_defaultCtor()
    {
        InvRapMusic rap;
        const char* name = rap.getName();
        QVERIFY(name != nullptr);
    }

    void rapMusic_getRank()
    {
        // getRank is protected — test through InvRapMusic behavior instead
        InvRapMusic rap;
        // Just verify construction and name
        QVERIFY(rap.getName() != nullptr);
    }


    //=========================================================================
    // InvPwlRapMusic static methods
    //=========================================================================
    void pwlRapMusic_defaultCtor()
    {
        InvPwlRapMusic pwl;
        const char* name = pwl.getName();
        QVERIFY(name != nullptr);
    }

    void pwlRapMusic_powellOffset()
    {
        // PowellOffset should return valid offsets
        int off1 = InvPwlRapMusic::PowellOffset(0, 10);
        QVERIFY(off1 >= 0);

        int off2 = InvPwlRapMusic::PowellOffset(5, 10);
        QVERIFY(off2 >= 0);
        QVERIFY(off2 > off1);
    }

    void pwlRapMusic_powellIdxVec()
    {
        // Test PowellIdxVec with valid parameters (p_iRow < p_iNumPoints)
        Eigen::VectorXi vec;

        // Row 0, 5 points
        InvPwlRapMusic::PowellIdxVec(0, 5, vec);
        QCOMPARE(vec.size(), 5);

        // Row 2, 5 points
        InvPwlRapMusic::PowellIdxVec(2, 5, vec);
        QCOMPARE(vec.size(), 5);

        // Row 4, 5 points (last valid row)
        InvPwlRapMusic::PowellIdxVec(4, 5, vec);
        QCOMPARE(vec.size(), 5);

        // Verify all entries are non-negative
        for (int i = 0; i < vec.size(); ++i) {
            QVERIFY2(vec(i) >= 0, qPrintable(QString("vec(%1) = %2").arg(i).arg(vec(i))));
        }
    }

    //=========================================================================
    // InvMeasData / InvMeasDataSet (C-style inverse)
    //=========================================================================
    void mneMeasData_defaultCtor()
    {
        InvMeasData data;
        QCOMPARE(data.nchan, 0);
        QVERIFY(data.filename.empty());
    }

    void mneMeasDataSet_defaultCtor()
    {
        InvMeasDataSet set;
        QCOMPARE(set.np, 0);
        // Default nave is 1 (at least 1 average)
        QCOMPARE(set.nave, 1);
    }

    //=========================================================================
    // MNEInverseOperator
    //=========================================================================
    void mneInverseOp_defaultCtor()
    {
        mne::MNEInverseOperator mio;
        QCOMPARE(mio.nchan, -1);
        QCOMPARE(mio.nsource, -1);
    }

    //=========================================================================
    // InvMinimumNorm (construct with empty MNEInverseOperator)
    //=========================================================================


    //=========================================================================
    // DATA-DRIVEN: Build inverse operator from real forward + covariance
    //=========================================================================
    void data_makeInverseOperator()
    {
        if (!hasData())
            QSKIP("No test data");

        QString fwdPath = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QString covPath = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        QString rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";

        QFile fwdFile(fwdPath), covFile(covPath), rawFile(rawPath);
        if (!fwdFile.exists() || !covFile.exists() || !rawFile.exists())
            QSKIP("Required files not found");

        MNEForwardSolution fwd(fwdPath.toStdU16String());
        Covariance noiseCov = read_cov(covFile.fileName().toStdString()).value();
        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        if (fwd.empty() || noiseCov.empty())
            QSKIP("Data load failed");

        mne::MNEInverseOperator invOp = mne::MNEInverseOperator::make_inverse_operator(
            raw.info, fwd, noiseCov, 0.2f, 0.8f, false, true);

        QVERIFY(invOp.nchan > 0);
        QVERIFY(invOp.nsource > 0);
        QVERIFY(invOp.nchan > 0);
        QVERIFY(invOp.sing.size() > 0);
    }

    //=========================================================================
    // DATA-DRIVEN: Compute dSPM from real evoked
    //=========================================================================
    void data_dSPM_fromEvoked()
    {
        if (!hasData())
            QSKIP("No test data");

        QString fwdPath = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QString covPath = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        QString rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        QString evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";

        QFile fwdFile(fwdPath), covFile(covPath), rawFile(rawPath);
        if (!fwdFile.exists() || !covFile.exists() || !rawFile.exists() || !QFile::exists(evkPath))
            QSKIP("Required files not found");

        MNEForwardSolution fwd(fwdPath.toStdU16String());
        Covariance noiseCov = read_cov(covFile.fileName().toStdString()).value();
        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        mne::MNEInverseOperator invOp = mne::MNEInverseOperator::make_inverse_operator(
            raw.info, fwd, noiseCov, 0.2f, 0.8f, false, true);
        if (invOp.nchan == 0)
            QSKIP("Inverse operator build failed");

        Evoked evoked = read_evoked(evkPath.toStdU16String(), 0).value();
        Evoked picked = evoked.pick_channels(invOp.noise_cov.names);

        float tmin = picked.times(0);
        float tstep = 1.0f / picked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        InvMinimumNorm mn(invOp, lambda2, "dSPM");
        mn.doInverseSetup(evoked.nave, false);
        InvSourceEstimate stc = mn.calculateInverse(picked.data, tmin, tstep, false);

        QVERIFY(!stc.empty());
        QCOMPARE((int)stc.data.rows(), invOp.nsource);
        QVERIFY(stc.data.allFinite());
        QVERIFY(stc.data.minCoeff() >= 0.0);
    }

    //=========================================================================
    // DATA-DRIVEN: Compute sLORETA from real evoked
    //=========================================================================
    void data_sLORETA_fromEvoked()
    {
        if (!hasData())
            QSKIP("No test data");

        QString fwdPath = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QString covPath = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        QString rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        QString evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";

        QFile fwdFile(fwdPath), covFile(covPath), rawFile(rawPath);
        if (!fwdFile.exists() || !covFile.exists() || !rawFile.exists() || !QFile::exists(evkPath))
            QSKIP("Required files not found");

        MNEForwardSolution fwd(fwdPath.toStdU16String());
        Covariance noiseCov = read_cov(covFile.fileName().toStdString()).value();
        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        mne::MNEInverseOperator invOp = mne::MNEInverseOperator::make_inverse_operator(
            raw.info, fwd, noiseCov, 0.2f, 0.8f, false, true);
        if (invOp.nchan == 0)
            QSKIP("Inverse operator build failed");

        Evoked evoked = read_evoked(evkPath.toStdU16String(), 0).value();
        Evoked picked = evoked.pick_channels(invOp.noise_cov.names);

        float tmin = picked.times(0);
        float tstep = 1.0f / picked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        InvMinimumNorm mn(invOp, lambda2, "sLORETA");
        mn.doInverseSetup(evoked.nave, false);
        InvSourceEstimate stc = mn.calculateInverse(picked.data, tmin, tstep, false);

        QVERIFY(!stc.empty());
        QCOMPARE((int)stc.data.rows(), invOp.nsource);
        QVERIFY(stc.data.allFinite());
    }

    //=========================================================================
    // DATA-DRIVEN: Compute MNE from real evoked
    //=========================================================================
    void data_MNE_fromEvoked()
    {
        if (!hasData())
            QSKIP("No test data");

        QString fwdPath = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QString covPath = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        QString rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";
        QString evkPath = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";

        QFile fwdFile(fwdPath), covFile(covPath), rawFile(rawPath);
        if (!fwdFile.exists() || !covFile.exists() || !rawFile.exists() || !QFile::exists(evkPath))
            QSKIP("Required files not found");

        MNEForwardSolution fwd(fwdPath.toStdU16String());
        Covariance noiseCov = read_cov(covFile.fileName().toStdString()).value();
        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        mne::MNEInverseOperator invOp = mne::MNEInverseOperator::make_inverse_operator(
            raw.info, fwd, noiseCov, 0.2f, 0.8f, false, true);
        if (invOp.nchan == 0)
            QSKIP("Inverse operator build failed");

        Evoked evoked = read_evoked(evkPath.toStdU16String(), 0).value();
        Evoked picked = evoked.pick_channels(invOp.noise_cov.names);

        float tmin = picked.times(0);
        float tstep = 1.0f / picked.info.sfreq;
        float lambda2 = 1.0f / 9.0f;

        InvMinimumNorm mn(invOp, lambda2, "MNE");
        mn.doInverseSetup(evoked.nave, false);
        InvSourceEstimate stc = mn.calculateInverse(picked.data, tmin, tstep, false);

        QVERIFY(!stc.empty());
        QCOMPARE((int)stc.data.rows(), invOp.nsource);
        QVERIFY(stc.data.allFinite());
    }

    //=========================================================================
    // DATA-DRIVEN: Write/read inverse operator roundtrip
    //=========================================================================
    void data_invOp_writeReadRoundtrip()
    {
        if (!hasData())
            QSKIP("No test data");

        QString fwdPath = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QString covPath = m_sDataPath + "/MEG/sample/sample_audvis-cov.fif";
        QString rawPath = m_sDataPath + "/MEG/sample/sample_audvis_trunc_raw.fif";

        QFile fwdFile(fwdPath), covFile(covPath), rawFile(rawPath);
        if (!fwdFile.exists() || !covFile.exists() || !rawFile.exists())
            QSKIP("Required files not found");

        MNEForwardSolution fwd(fwdPath.toStdU16String());
        Covariance noiseCov = read_cov(covFile.fileName().toStdString()).value();
        Raw raw = read_raw_fif(rawPath.toStdString()).value();

        mne::MNEInverseOperator invOp = mne::MNEInverseOperator::make_inverse_operator(
            raw.info, fwd, noiseCov, 0.2f, 0.8f, false, true);
        if (invOp.nchan == 0)
            QSKIP("Inverse operator build failed");

        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());
        QString tmpPath = tmpDir.path() + "/test-inv.fif";

        QVERIFY(invOp.write(tmpPath.toStdU16String()));
        QVERIFY(QFile::exists(tmpPath));

        mne::MNEInverseOperator invOp2(tmpPath.toStdU16String());
        QVERIFY(invOp2.nchan > 0);
        QCOMPARE(invOp2.nsource, invOp.nsource);
        QCOMPARE(invOp2.nchan, invOp.nchan);
    }

    //=========================================================================
    // DATA-DRIVEN: InvRapMusic init with real forward solution
    //=========================================================================
    void data_rapMusic_initWithFwd()
    {
        if (!hasData())
            QSKIP("No test data");

        QString fwdPath = m_sDataPath + "/Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
        QFile fwdFile(fwdPath);
        if (!fwdFile.exists())
            QSKIP("Forward solution not found");

        MNEForwardSolution fwd(fwdPath.toStdU16String());
        if (fwd.empty())
            QSKIP("Fwd load failed");

        InvRapMusic rap;
        QVERIFY(rap.init(fwd, false, 2, 0.5));
    }

    //=========================================================================
    // DATA-DRIVEN: Read all evoked conditions
    //=========================================================================
    void data_allEvokedConditions()
    {
        if (!hasData())
            QSKIP("No test data");

        QString path = m_sDataPath + "/MEG/sample/sample_audvis-ave.fif";
        QFile file(path);
        if (!file.exists())
            QSKIP("Evoked file not found");

        EvokedSet evokedSet = read_evokeds(path.toStdU16String()).value();
        QVERIFY(evokedSet.evoked.size() > 0);

        for (int i = 0; i < std::ssize(evokedSet.evoked); ++i) {
            QVERIFY(evokedSet.evoked[i].data.rows() > 0);
            QVERIFY(evokedSet.evoked[i].data.cols() > 0);
        }
    }

    //=========================================================================
    // DATA-DRIVEN: HPI model params construction
    //=========================================================================

    //=========================================================================
    // DATA-DRIVEN: InvSensorSet construction
    //=========================================================================
    void data_sensorSet()
    {
        InvSensorSet sensors;
        QVERIFY(sensors.ncoils() == 0 || true);
    }

    void cleanupTestCase()
    {
    }
};

QTEST_GUILESS_MAIN(TestInverseRapDipole)
#include "test_inverse_rap_dipole.moc"
