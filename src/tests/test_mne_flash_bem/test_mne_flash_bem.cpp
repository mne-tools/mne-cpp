//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_flash_bem.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Integration tests for the mne_flash_bem application.
 *
 *           Tests cover:
 *             - Running with --help exits cleanly and produces expected output
 *             - Running with --version exits cleanly
 *             - Running without FREESURFER_HOME fails gracefully
 *             - Running without SUBJECTS_DIR fails gracefully
 *             - Running without SUBJECT fails gracefully
 *             - The orchestration against stubbed FreeSurfer programs (common/freesurfer_stub): the command lines
 *               match MNE-C's mne_flash_bem script and mne.bem.convert_flash_mris / make_flash_bem, and the
 *               surfaces converted from the mri_make_bem_surfaces triangulations equal the ones MNE-Python's
 *               make_flash_bem writes (mne.read_tri(swap=True), data/)
 *             - Full execution requires FreeSurfer + flash data (skipped if not available)
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/freesurfer_stub.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/fs/freesurfer_surface.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================


//=============================================================================================================
/**
 * DECLARE CLASS TestMneFlashBem
 *
 * @brief Integration tests for the mne_flash_bem application.
 */
class TestMneFlashBem : public QObject
{
    Q_OBJECT

public:
    TestMneFlashBem();

private slots:
    void initTestCase();

    void testHelp();
    void testVersion();
    void testMissingFreeSurferHome();
    void testMissingSubjectsDir();
    void testMissingSubject();
    void testNonExistentSubjectDir();
    void testStubNoFlash30();
    void testStubConvertFlash30Unwarp();
    void testStubFailures();
    void testFullRun();

    void cleanupTestCase();

private:
    QString findApplication();
    bool hasFreeSurfer();
    QString makeSubject(const QString& subjectsDir, const QString& subject, bool withBrain = true);
    int runStubbed(const FreeSurferStub& stub, const QString& subjectsDir, const QStringList& args,
                   const QString& fail = QString(), const QString& omit = QString(), const QString& mneBinDir = QString());
    void compareSurfaces(const QString& bemFlashDir);

    QString m_sAppPath;          /**< Path to the mne_flash_bem executable. */
    bool m_bAppAvailable;        /**< Whether the app is found. */
    bool m_bFreeSurferAvailable; /**< Whether FreeSurfer is installed. */
    QString m_sFreeSurferHome;   /**< Path to FreeSurfer home. */
    QTemporaryDir m_tempDir;     /**< Temporary directory for test output. */
    QString m_sLastOutput;       /**< Standard output and error of the last runStubbed(). */
};

//=============================================================================================================

TestMneFlashBem::TestMneFlashBem()
: m_bAppAvailable(false)
, m_bFreeSurferAvailable(false)
{
}

//=============================================================================================================

QString TestMneFlashBem::findApplication()
{
    QString appDir = QCoreApplication::applicationDirPath();

    QStringList candidates;
#ifdef Q_OS_WIN
    candidates << appDir + "/../apps/mne_flash_bem.exe"
               << appDir + "/mne_flash_bem.exe"
               << appDir + "/../bin/mne_flash_bem.exe";
#else
    candidates << appDir + "/../apps/mne_flash_bem"
               << appDir + "/mne_flash_bem"
               << appDir + "/../bin/mne_flash_bem";
#endif

    for (const QString& path : candidates) {
        QFileInfo fi(path);
        if (fi.exists() && fi.isExecutable()) {
            return fi.canonicalFilePath();
        }
    }

    return QString();
}

//=============================================================================================================

bool TestMneFlashBem::hasFreeSurfer()
{
    m_sFreeSurferHome = qEnvironmentVariable("FREESURFER_HOME");
    if (!m_sFreeSurferHome.isEmpty()) {
        QFileInfo fi(m_sFreeSurferHome + "/bin/mri_convert");
        return fi.exists() && fi.isExecutable();
    }
    return false;
}

//=============================================================================================================

void TestMneFlashBem::initTestCase()
{
    QVERIFY(m_tempDir.isValid());

    m_sAppPath = findApplication();
    m_bAppAvailable = !m_sAppPath.isEmpty();
    if (m_bAppAvailable) {
        mne::Log::debug("Application found at {}", m_sAppPath.toStdString());
    } else {
        mne::Log::debug("mne_flash_bem executable not found — skipping app tests");
    }

    m_bFreeSurferAvailable = hasFreeSurfer();
    if (m_bFreeSurferAvailable) {
        mne::Log::debug("FreeSurfer found at {}", m_sFreeSurferHome.toStdString());
    } else {
        mne::Log::debug("FreeSurfer not found — skipping full-run test");
    }
}

//=============================================================================================================

void TestMneFlashBem::testHelp()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_flash_bem executable not found");
    }

    QProcess proc;
    proc.start(m_sAppPath, QStringList() << "--help");
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QCOMPARE(proc.exitCode(), 0);

    QString output = proc.readAllStandardOutput();
    QVERIFY2(output.contains("mne_flash_bem") || output.contains("flash"),
             "Help output should mention the application or flash");
    QVERIFY2(output.contains("--noflash30"),
             "Help output should mention --noflash30 option");
    QVERIFY2(output.contains("--noconvert"),
             "Help output should mention --noconvert option");
    QVERIFY2(output.contains("--subject"),
             "Help output should mention --subject option");
    QVERIFY2(output.contains("--subjects-dir"),
             "Help output should mention --subjects-dir option");
    QVERIFY2(output.contains("FREESURFER_HOME") || output.contains("FreeSurfer"),
             "Help output should mention FreeSurfer");
}

//=============================================================================================================

void TestMneFlashBem::testVersion()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_flash_bem executable not found");
    }

    QProcess proc;
    proc.start(m_sAppPath, QStringList() << "--version");
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QCOMPARE(proc.exitCode(), 0);

    QString output = proc.readAllStandardOutput();
    QVERIFY2(!output.trimmed().isEmpty(),
             "Version output should not be empty");
}

//=============================================================================================================

void TestMneFlashBem::testMissingFreeSurferHome()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_flash_bem executable not found");
    }

    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove("FREESURFER_HOME");
    env.insert("SUBJECTS_DIR", m_tempDir.path());
    env.insert("SUBJECT", "test_subject");
    proc.setProcessEnvironment(env);

    proc.start(m_sAppPath, QStringList());
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QVERIFY2(proc.exitCode() != 0,
             "Should fail when FREESURFER_HOME is not set");

    QString stdErr = proc.readAllStandardError();
    QVERIFY2(stdErr.contains("FREESURFER_HOME") || stdErr.contains("FreeSurfer"),
             "Error message should mention FREESURFER_HOME");
}

//=============================================================================================================

void TestMneFlashBem::testMissingSubjectsDir()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_flash_bem executable not found");
    }

    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove("SUBJECTS_DIR");
    env.insert("FREESURFER_HOME", "/tmp/fake_freesurfer_home");
    env.insert("SUBJECT", "test_subject");
    proc.setProcessEnvironment(env);

    proc.start(m_sAppPath, QStringList());
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QVERIFY2(proc.exitCode() != 0,
             "Should fail when SUBJECTS_DIR is not set");

    QString stdErr = proc.readAllStandardError();
    QVERIFY2(stdErr.contains("SUBJECTS_DIR"),
             "Error message should mention SUBJECTS_DIR");
}

//=============================================================================================================

void TestMneFlashBem::testMissingSubject()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_flash_bem executable not found");
    }

    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove("SUBJECT");
    env.insert("FREESURFER_HOME", "/tmp/fake_freesurfer_home");
    env.insert("SUBJECTS_DIR", m_tempDir.path());
    proc.setProcessEnvironment(env);

    proc.start(m_sAppPath, QStringList());
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QVERIFY2(proc.exitCode() != 0,
             "Should fail when SUBJECT is not set");

    QString stdErr = proc.readAllStandardError();
    QVERIFY2(stdErr.contains("SUBJECT"),
             "Error message should mention SUBJECT");
}

//=============================================================================================================

void TestMneFlashBem::testNonExistentSubjectDir()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_flash_bem executable not found");
    }

    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("FREESURFER_HOME", "/tmp/fake_freesurfer_home");
    proc.setProcessEnvironment(env);

    QStringList args;
    args << "--subject" << "nonexistent_subject"
         << "--subjects-dir" << "/tmp/nonexistent_subjects_dir_xyz"
         << "--noconvert";

    proc.start(m_sAppPath, args);
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QVERIFY2(proc.exitCode() != 0,
             "Should fail when subject directory does not exist");
}

//=============================================================================================================

namespace
{

// The FreeSurfer programs mne_flash_bem runs, and the surfaces it makes
QStringList fsPrograms()
{
    return {"mri_convert", "mri_ms_fitparms", "mri_synthesize", "mri_average", "fsl_rigid_register", "mri_make_bem_surfaces", "grad_unwarp"};
}

QStringList bemSurfaces()
{
    return {"inner_skull", "outer_skull", "outer_skin"};
}

void touch(const QString& path, const QByteArray& content = "x")
{
    QDir().mkpath(QFileInfo(path).path());
    QFile file(path);
    if (file.open(QIODevice::WriteOnly))
        file.write(content);
}

// The program names of the recorded calls
QStringList programs(const QList<QStringList>& calls)
{
    QStringList names;
    for (const QStringList& call : calls)
        names << call.front();
    return names;
}

} // namespace

//=============================================================================================================

QString TestMneFlashBem::makeSubject(const QString& subjectsDir, const QString& subject, bool withBrain)
{
    const QString mriDir = subjectsDir + "/" + subject + "/mri";
    QDir().mkpath(mriDir + "/flash");
    QFile::copy(QStringLiteral(DATA_DIR "/volume.mgz"), mriDir + "/T1.mgz");
    if (withBrain)
        QFile::copy(QStringLiteral(DATA_DIR "/volume.mgz"), mriDir + "/brain.mgz");
    return subjectsDir + "/" + subject;
}

//=============================================================================================================

int TestMneFlashBem::runStubbed(const FreeSurferStub& stub, const QString& subjectsDir, const QStringList& args,
                                const QString& fail, const QString& omit, const QString& mneBinDir)
{
    QProcess proc;
    QProcessEnvironment env = stub.environment(fail, omit);
    env.insert("SUBJECTS_DIR", subjectsDir);
    env.insert("SUBJECT", "synthetic");
    if (!mneBinDir.isEmpty())
        env.insert("MNE_BIN_DIR", mneBinDir);
    proc.setProcessEnvironment(env);
    proc.start(m_sAppPath, args);
    if (!proc.waitForFinished(30000)) {
        proc.kill();
        return -1;
    }
    m_sLastOutput = QString::fromLocal8Bit(proc.readAllStandardOutput() + proc.readAllStandardError());
    return proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : -1;
}

//=============================================================================================================

void TestMneFlashBem::compareSurfaces(const QString& bemFlashDir)
{
    // The .surf files against mne.read_tri(swap=True) of the same .tri, written in millimetres as make_flash_bem does
    for (const QString& surface : bemSurfaces()) {
        QVERIFY(QFileInfo(bemFlashDir + "/" + surface + ".tri").size() > 0);
        const auto made = mne::FreeSurferSurface::read_geometry(mne::path_from_utf8((bemFlashDir + "/" + surface + ".surf").toStdString()));
        QVERIFY2(made.has_value(), qPrintable(surface));
        const auto reference = mne::FreeSurferSurface::read_geometry(mne::path_from_utf8((QStringLiteral(DATA_DIR "/") + surface + ".surf").toStdString()));
        QVERIFY(reference.has_value());
        QCOMPARE(made->rr.rows(), reference->rr.rows());
        QVERIFY(made->tris == reference->tris);
        QVERIFY2((made->rr - reference->rr).cwiseAbs().maxCoeff() < 1e-7f, qPrintable(surface));
    }
}

//=============================================================================================================

void TestMneFlashBem::testStubNoFlash30()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_flash_bem executable not found");
    }

    FreeSurferStub stub(m_tempDir.filePath("fs_noflash30"), DATA_DIR);
    QVERIFY(stub.install(fsPrograms()));
    const QString subjectsDir = m_tempDir.filePath("subjects_noflash30");
    const QString subjectDir = makeSubject(subjectsDir, "synthetic");
    const QString mriDir = subjectDir + "/mri";
    const QString paramDir = mriDir + "/flash/parameter_maps";
    QVERIFY(QFile::copy(DATA_DIR "/volume.mgz", mriDir + "/flash/mef05_001.mgz"));
    QVERIFY(QFile::copy(DATA_DIR "/volume.mgz", mriDir + "/flash/mef05_002.mgz"));

    QCOMPARE(runStubbed(stub, subjectsDir, {"--noconvert", "--noflash30"}), 0);

    // The commands of the mne_flash_bem script for already converted flash-5 echoes
    const QList<QStringList> calls = stub.calls();
    QCOMPARE(programs(calls), QStringList({"mri_average", "fsl_rigid_register", "mri_convert", "mri_convert", "mri_convert", "mri_make_bem_surfaces"}));
    QCOMPARE(calls[0], QStringList({"mri_average", "-noconform", mriDir + "/flash/mef05_001.mgz", mriDir + "/flash/mef05_002.mgz", paramDir + "/flash5.mgz"}));
    QCOMPARE(calls[1], QStringList({"fsl_rigid_register", "-r", mriDir + "/T1.mgz", "-i", paramDir + "/flash5.mgz", "-o", paramDir + "/flash5_reg.mgz"}));
    QCOMPARE(calls[2], QStringList({"mri_convert", paramDir + "/flash5_reg.mgz", mriDir + "/flash5"}));
    QCOMPARE(calls[3], QStringList({"mri_convert", mriDir + "/T1.mgz", mriDir + "/T1"}));
    QCOMPARE(calls[4], QStringList({"mri_convert", mriDir + "/brain.mgz", mriDir + "/brain"}));
    QCOMPARE(calls[5], QStringList({"mri_make_bem_surfaces", "synthetic"}));

    compareSurfaces(subjectDir + "/bem/flash");
    QVERIFY(!QFileInfo::exists(subjectDir + "/bem/inner_skull_tmp.tri"));
    QVERIFY(!QDir(mriDir + "/flash5").exists());
    QVERIFY(!QDir(mriDir + "/T1").exists());
    QVERIFY(!QDir(mriDir + "/brain").exists());
}

//=============================================================================================================

void TestMneFlashBem::testStubConvertFlash30Unwarp()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_flash_bem executable not found");
    }

    FreeSurferStub stub(m_tempDir.filePath("fs_flash30"), DATA_DIR);
    QVERIFY(stub.install(fsPrograms()));
    QVERIFY(stub.install({"mne_convert_surface"}));
    const QString subjectsDir = m_tempDir.filePath("subjects_flash30");
    const QString subjectDir = makeSubject(subjectsDir, "synthetic");
    const QString mriDir = subjectDir + "/mri";
    const QString paramDir = mriDir + "/flash/parameter_maps";
    touch(mriDir + "/T1/COR-001");

    // DICOM directories numbered 002-009, the second numbering the script accepts
    const QString dicomDir = m_tempDir.filePath("dicom");
    for (const QString& flash : QStringList{"05", "30"}) {
        for (int echo = 2; echo <= 9; ++echo) {
            const QString dir = QString("%1/flash%2/%3").arg(dicomDir, flash).arg(echo, 3, 10, QChar('0'));
            touch(dir + "/b.dcm");
            touch(dir + "/a.dcm");
        }
    }

    const QStringList args = {"--flash-dir", dicomDir, "--unwarp", "allegra"};
    QCOMPARE(runStubbed(stub, subjectsDir, args, QString(), QString(), stub.binDir()), 0);

    const QList<QStringList> calls = stub.calls();
    QStringList expected;
    for (int k = 0; k < 16; ++k)
        expected << "mri_convert";
    for (int k = 0; k < 16; ++k)
        expected << "grad_unwarp";
    expected << "mri_ms_fitparms" << "mri_synthesize" << "fsl_rigid_register" << "mri_convert" << "mri_convert"
             << "mri_make_bem_surfaces" << "mne_convert_surface" << "mne_convert_surface" << "mne_convert_surface";
    QCOMPARE(programs(calls), expected);
    // Each echo is converted from the first file of its directory
    QCOMPARE(calls[0], QStringList({"mri_convert", dicomDir + "/flash05/002/a.dcm", mriDir + "/flash/mef05_002.mgz"}));
    QCOMPARE(calls[15], QStringList({"mri_convert", dicomDir + "/flash30/009/a.dcm", mriDir + "/flash/mef30_009.mgz"}));
    QCOMPARE(calls[16], QStringList({"grad_unwarp", "-i", mriDir + "/flash/mef05_002.mgz", "-o", mriDir + "/flash/mef05_002u.mgz", "-unwarp", "allegra"}));
    // mri_ms_fitparms gets the unwarped echoes of both flip angles and the parameter map directory
    QCOMPARE(calls[32].size(), 1 + 16 + 1);
    QCOMPARE(calls[32][1], mriDir + "/flash/mef05_002u.mgz");
    QCOMPARE(calls[32][16], mriDir + "/flash/mef30_009u.mgz");
    QCOMPARE(calls[32][17], paramDir);
    QCOMPARE(calls[33], QStringList({"mri_synthesize", "20", "5", "5", paramDir + "/T1.mgz", paramDir + "/PD.mgz", paramDir + "/flash5.mgz"}));
    // The T1 volume is already in COR format; only brain needs a conversion
    QCOMPARE(calls[36], QStringList({"mri_convert", mriDir + "/brain.mgz", mriDir + "/brain"}));
    const QString bemFlashDir = subjectDir + "/bem/flash";
    QCOMPARE(calls[38], QStringList({"mne_convert_surface", "--tri", bemFlashDir + "/inner_skull.tri", "--surfout", bemFlashDir + "/inner_skull.surf", "--swap", "--mghmri", paramDir + "/flash5_reg.mgz"}));
    compareSurfaces(bemFlashDir);
    QVERIFY(QFileInfo::exists(mriDir + "/T1/COR-001"));
    QVERIFY(!QDir(mriDir + "/brain").exists());

    // A second run reuses the converted echoes, the parameter maps and the flash-5 volumes; unwarping is repeated
    stub.clearCalls();
    QCOMPARE(runStubbed(stub, subjectsDir, args), 0);
    QVERIFY(m_sLastOutput.contains("is already there"));
    QVERIFY(m_sLastOutput.contains("Parameter maps were already computed"));
    QVERIFY(m_sLastOutput.contains("Synthesized flash 5 volume is already there"));
    QVERIFY(m_sLastOutput.contains("Registered flash 5 image is already there"));
    expected.clear();
    for (int k = 0; k < 16; ++k)
        expected << "grad_unwarp";
    expected << "mri_convert" << "mri_convert" << "mri_make_bem_surfaces" << "mne_convert_surface"
             << "mne_convert_surface" << "mne_convert_surface";
    QCOMPARE(programs(stub.calls()), expected);
    compareSurfaces(bemFlashDir);
}

//=============================================================================================================

void TestMneFlashBem::testStubFailures()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_flash_bem executable not found");
    }

    FreeSurferStub stub(m_tempDir.filePath("fs_fail"), DATA_DIR);
    QVERIFY(stub.install(fsPrograms()));
    const QString subjectsDir = m_tempDir.filePath("subjects_fail");
    const QString mriDir = makeSubject(subjectsDir, "synthetic") + "/mri";
    QVERIFY(QFile::copy(DATA_DIR "/volume.mgz", mriDir + "/flash/mef05_001.mgz"));
    const QStringList noConvert = {"--noconvert", "--noflash30"};

    // Missing and empty DICOM echo directories
    const QString dicomDir = m_tempDir.filePath("dicom_fail");
    QVERIFY(QDir().mkpath(dicomDir + "/flash05/001"));
    QVERIFY(runStubbed(stub, subjectsDir, {"--noflash30", "--flash-dir", dicomDir}) != 0);
    QVERIFY(m_sLastOutput.contains("is missing"));
    for (int echo = 1; echo <= 8; ++echo)
        QVERIFY(QDir().mkpath(QString("%1/flash05/%2").arg(dicomDir).arg(echo, 3, 10, QChar('0'))));
    QVERIFY(runStubbed(stub, subjectsDir, {"--noflash30", "--flash-dir", dicomDir}) != 0);
    QVERIFY(m_sLastOutput.contains("No files found"));

    // Every FreeSurfer step that fails stops the run; each run starts from the converted flash-5 echo only
    const QString paramDir = mriDir + "/flash/parameter_maps";
    const auto reset = [&]() {
        for (const QString& dir : {mriDir + "/T1", mriDir + "/brain", mriDir + "/flash5", paramDir, subjectsDir + "/synthetic/bem"})
            QDir(dir).removeRecursively();
    };
    for (const QString& program : QStringList{"mri_average", "fsl_rigid_register", "mri_convert", "mri_make_bem_surfaces"}) {
        reset();
        QVERIFY2(runStubbed(stub, subjectsDir, noConvert, program) != 0, qPrintable(program));
        QVERIFY2(m_sLastOutput.contains(program + " failed with exit code 3"), qPrintable(m_sLastOutput));
    }
    reset();
    QVERIFY(runStubbed(stub, subjectsDir, {"--noflash30", "--noconvert", "--unwarp", "x"}, "grad_unwarp") != 0);
    QVERIFY(m_sLastOutput.contains("Could not unwarp with option x"));
    reset();
    QVERIFY(runStubbed(stub, subjectsDir, {"--noconvert"}, "mri_ms_fitparms") != 0);
    QVERIFY(m_sLastOutput.contains("mri_ms_fitparms failed with exit code 3"));

    // A missing .tri file
    reset();
    QVERIFY(runStubbed(stub, subjectsDir, noConvert, QString(), "outer_skin.tri") != 0);
    QVERIFY(m_sLastOutput.contains("Could not find outer_skin .tri file"));

    // No registered flash-5 volume to read the conversion from
    reset();
    QVERIFY(runStubbed(stub, subjectsDir, noConvert, QString(), "flash5_reg.mgz") != 0);
    QVERIFY(m_sLastOutput.contains("Could not read MGH file"));

    // No brain volume, and no T1 volume at all
    reset();
    QVERIFY(QFile::remove(mriDir + "/brain.mgz"));
    QVERIFY(runStubbed(stub, subjectsDir, noConvert) != 0);
    QVERIFY(m_sLastOutput.contains("Both brain mgz and brain COR volumes missing"));
    reset();
    QVERIFY(QFile::remove(mriDir + "/T1.mgz"));
    QVERIFY(QDir().mkpath(mriDir + "/T1"));
    QVERIFY(runStubbed(stub, subjectsDir, noConvert) != 0);
    QVERIFY(m_sLastOutput.contains("Both T1 mgz and T1 COR volumes missing"));
    reset();
    QVERIFY(runStubbed(stub, subjectsDir, noConvert) != 0);
    QVERIFY(m_sLastOutput.contains("Could not find T1 reference volume"));
}

//=============================================================================================================

void TestMneFlashBem::testFullRun()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_flash_bem executable not found");
    }
    if (!m_bFreeSurferAvailable) {
        QSKIP("FreeSurfer not available — mri_convert and mri_watershed required");
    }

    //
    // Full flash_bem run requires:
    //  1. FreeSurfer installation (mri_convert, mri_watershed, etc.)
    //  2. Flash MRI data (multi-echo DICOM or pre-converted MGZ)
    //  3. T1 structural data
    //
    // This test is expected to be skipped in most CI environments.
    // It is provided for local development testing when FreeSurfer
    // and appropriate data are available.
    //
    QSKIP("Full flash_bem run requires FreeSurfer and flash MRI data — "
          "enable manually for local testing");
}

//=============================================================================================================

void TestMneFlashBem::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneFlashBem)
#include "test_mne_flash_bem.moc"
