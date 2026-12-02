//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_watershed_bem.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Integration tests for the mne_watershed_bem application.
 *
 *           Tests cover:
 *             - Running with --help exits cleanly and produces expected output
 *             - Running without required environment/args produces an error
 *             - The orchestration against a stubbed mri_watershed (common/freesurfer_stub): the command line
 *               matches the one of MNE-C's mne_watershed_bem script and mne.bem.make_watershed_bem, and the head
 *               BEM equals the one MNE-Python's mne_surf2bem port makes of the same surface (data/)
 *             - Full execution with sample data (requires FreeSurfer)
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/freesurfer_stub.h"
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/fwd/bem/bem_surface_set.h>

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
 * DECLARE CLASS TestMneWatershedBem
 *
 * @brief Integration tests for the mne_watershed_bem application.
 */
class TestMneWatershedBem : public QObject
{
    Q_OBJECT

public:
    TestMneWatershedBem();

private slots:
    void initTestCase();

    void testHelp();
    void testVersion();
    void testMissingSubject();
    void testMissingSubjectsDir();
    void testMissingFreeSurferHome();
    void testNonExistentSubjectDir();
    void testStubMgzRun();
    void testStubCorDirGcaAtlas();
    void testStubExistingOutput();
    void testStubFailures();
    void testFullRun();

    void cleanupTestCase();

private:
    QString findApplication();
    QString findSubjectsDir();
    bool hasFreeSurfer();
    QString makeSubject(const QString& subjectsDir, bool mgz);
    int runStubbed(const FreeSurferStub& stub, const QStringList& args, const QString& fail = QString(), const QString& omit = QString());

    QString m_sAppPath;          /**< Path to the mne_watershed_bem executable. */
    bool m_bAppAvailable;        /**< Whether the app is found. */
    bool m_bDataAvailable;       /**< Whether sample data is found. */
    bool m_bFreeSurferAvailable; /**< Whether FreeSurfer is installed. */
    QString m_sSubjectsDir;      /**< Path to subjects dir. */
    QString m_sFreeSurferHome;   /**< Path to FreeSurfer home. */
    QTemporaryDir m_tempDir;     /**< Temporary directory for test output. */
    QString m_sLastOutput;       /**< Standard output and error of the last runStubbed(). */
};

//=============================================================================================================

TestMneWatershedBem::TestMneWatershedBem()
: m_bAppAvailable(false)
, m_bDataAvailable(false)
, m_bFreeSurferAvailable(false)
{
}

//=============================================================================================================

QString TestMneWatershedBem::findApplication()
{
    QString appDir = QCoreApplication::applicationDirPath();

    QStringList candidates;
#ifdef Q_OS_WIN
    candidates << appDir + "/../apps/mne_watershed_bem.exe"
               << appDir + "/mne_watershed_bem.exe";
#elif defined(Q_OS_MACOS)
    candidates << appDir + "/../apps/mne_watershed_bem"
               << appDir + "/mne_watershed_bem"
               << appDir + "/../bin/mne_watershed_bem";
#else
    candidates << appDir + "/../apps/mne_watershed_bem"
               << appDir + "/mne_watershed_bem"
               << appDir + "/../bin/mne_watershed_bem";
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

QString TestMneWatershedBem::findSubjectsDir()
{
    QString envDir = qEnvironmentVariable("SUBJECTS_DIR");
    if (!envDir.isEmpty() && QDir(envDir + "/sample/mri").exists()) {
        return envDir;
    }

    QString home = QDir::homePath();
    QString stdPath = home + "/mne_data/MNE-sample-data/subjects";
    if (QDir(stdPath + "/sample/mri").exists()) {
        return stdPath;
    }

    return QString();
}

//=============================================================================================================

bool TestMneWatershedBem::hasFreeSurfer()
{
    m_sFreeSurferHome = qEnvironmentVariable("FREESURFER_HOME");
    if (!m_sFreeSurferHome.isEmpty()) {
        QFileInfo fi(m_sFreeSurferHome + "/bin/mri_watershed");
        return fi.exists() && fi.isExecutable();
    }
    return false;
}

//=============================================================================================================

void TestMneWatershedBem::initTestCase()
{
    QVERIFY(m_tempDir.isValid());

    m_sAppPath = findApplication();
    m_bAppAvailable = !m_sAppPath.isEmpty();
    if (m_bAppAvailable) {
        mne::Log::debug("Application found at {}", m_sAppPath.toStdString());
    } else {
        mne::Log::debug("mne_watershed_bem executable not found — skipping app tests");
    }

    m_sSubjectsDir = findSubjectsDir();
    m_bDataAvailable = !m_sSubjectsDir.isEmpty();
    if (m_bDataAvailable) {
        mne::Log::debug("Sample data found at {}", m_sSubjectsDir.toStdString());
    } else {
        mne::Log::debug("MNE sample data not found — skipping data-dependent tests");
    }

    m_bFreeSurferAvailable = hasFreeSurfer();
    if (m_bFreeSurferAvailable) {
        mne::Log::debug("FreeSurfer found at {}", m_sFreeSurferHome.toStdString());
    } else {
        mne::Log::debug("FreeSurfer not found — skipping full-run test");
    }
}

//=============================================================================================================

void TestMneWatershedBem::testHelp()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
    }

    QProcess proc;
    proc.start(m_sAppPath, QStringList() << "--help");
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QCOMPARE(proc.exitCode(), 0);

    QString output = proc.readAllStandardOutput();
    QVERIFY2(output.contains("mne_watershed_bem"),
             "Help output should mention the application name");
    QVERIFY2(output.contains("--subject"),
             "Help output should mention --subject option");
    QVERIFY2(output.contains("--overwrite"),
             "Help output should mention --overwrite option");
    QVERIFY2(output.contains("--volume"),
             "Help output should mention --volume option");
    QVERIFY2(output.contains("--atlas"),
             "Help output should mention --atlas option");
    QVERIFY2(output.contains("--preflood"),
             "Help output should mention --preflood option");
}

//=============================================================================================================

void TestMneWatershedBem::testVersion()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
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

void TestMneWatershedBem::testMissingSubject()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
    }

    // Run without SUBJECT set and without --subject flag
    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove("SUBJECT");
    env.insert("SUBJECTS_DIR", m_tempDir.path());
    env.insert("FREESURFER_HOME", "/tmp/fake_freesurfer_home");
    proc.setProcessEnvironment(env);

    proc.start(m_sAppPath, QStringList());
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QVERIFY2(proc.exitCode() != 0,
             "Should fail when SUBJECT is not set");
}

//=============================================================================================================

void TestMneWatershedBem::testMissingSubjectsDir()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
    }

    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove("SUBJECTS_DIR");
    env.insert("SUBJECT", "test_subject");
    env.insert("FREESURFER_HOME", "/tmp/fake_freesurfer_home");
    proc.setProcessEnvironment(env);

    proc.start(m_sAppPath, QStringList());
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QVERIFY2(proc.exitCode() != 0,
             "Should fail when SUBJECTS_DIR is not set");
}

//=============================================================================================================

void TestMneWatershedBem::testMissingFreeSurferHome()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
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
}

//=============================================================================================================

void TestMneWatershedBem::testNonExistentSubjectDir()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
    }

    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("FREESURFER_HOME", "/tmp/fake_freesurfer_home");
    proc.setProcessEnvironment(env);

    QStringList args;
    args << "--subject" << "nonexistent_subject"
         << "--subjects-dir" << "/tmp/nonexistent_subjects_dir";

    proc.start(m_sAppPath, args);
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QVERIFY2(proc.exitCode() != 0,
             "Should fail when subject directory does not exist");
}

//=============================================================================================================

QString TestMneWatershedBem::makeSubject(const QString& subjectsDir, bool mgz)
{
    // A subject with either mri/T1.mgz or a COR directory mri/T1, and no bem directory yet
    const QString mriDir = subjectsDir + "/sample/mri";
    if (mgz) {
        QDir().mkpath(mriDir);
        QFile::copy(QStringLiteral(DATA_DIR "/T1.mgz"), mriDir + "/T1.mgz");
    } else {
        QDir().mkpath(mriDir + "/T1");
        QFile cor(mriDir + "/T1/COR-001");
        if (cor.open(QIODevice::WriteOnly))
            cor.write(QByteArray(256 * 256, '\0'));
    }
    return subjectsDir + "/sample";
}

//=============================================================================================================

int TestMneWatershedBem::runStubbed(const FreeSurferStub& stub, const QStringList& args, const QString& fail, const QString& omit)
{
    QProcess proc;
    QProcessEnvironment env = stub.environment(fail, omit);
    env.remove("SUBJECT");
    env.remove("SUBJECTS_DIR");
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

void TestMneWatershedBem::testStubMgzRun()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
    }

    FreeSurferStub stub(m_tempDir.filePath("fs_mgz"), DATA_DIR);
    QVERIFY(stub.install({"mri_watershed"}));
    const QString subjectsDir = m_tempDir.filePath("subjects_mgz");
    const QString subjectDir = makeSubject(subjectsDir, true);
    const QString wsDir = subjectDir + "/bem/watershed";

    QCOMPARE(runStubbed(stub, {"--subject", "sample", "--subjects-dir", subjectsDir, "--atlas", "--preflood", "15", "--verbose"}), 0);

    // The command line of the mne_watershed_bem script and of mne.bem.make_watershed_bem
    const QList<QStringList> calls = stub.calls();
    QCOMPARE(calls.size(), 1);
    const QStringList expected = {"mri_watershed", "-h", "15", "-atlas", "-useSRAS", "-surf", wsDir + "/sample",
                                  subjectDir + "/mri/T1.mgz", wsDir + "/ws"};
    QCOMPARE(calls.front(), expected);
    for (const QString& surface : QStringList{"brain", "inner_skull", "outer_skull", "outer_skin"})
        QVERIFY(QFileInfo::exists(wsDir + "/sample_" + surface + "_surface"));

    // The head BEM against mne.bem._surfaces_to_bem of the outer skin surface
    auto made = mne::BEMSurfaceSet::read(mne::path_from_utf8((subjectDir + "/bem/sample-head.fif").toStdString()));
    QVERIFY2(made.has_value(), qPrintable(m_sLastOutput));
    auto reference = mne::BEMSurfaceSet::read(mne::path_from_utf8(DATA_DIR "/head_bem_reference.fif"));
    QVERIFY(reference.has_value());
    QCOMPARE(made->size(), std::size_t(1));
    const mne::BEMSurface& surf = (*made)[0];
    const mne::BEMSurface& ref = (*reference)[0];
    QCOMPARE(surf.id, FIFFV_BEM_SURF_ID_HEAD);
    QCOMPARE(surf.coord_frame, ref.coord_frame);
    QCOMPARE(surf.np, ref.np);
    QCOMPARE(surf.ntri, ref.ntri);
    QVERIFY(surf.itris == ref.itris);
    QVERIFY((surf.rr - ref.rr).cwiseAbs().maxCoeff() < 1e-7f);
    QVERIFY((surf.nn - ref.nn).cwiseAbs().maxCoeff() < 1e-5f);
}

//=============================================================================================================

void TestMneWatershedBem::testStubCorDirGcaAtlas()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
    }

    FreeSurferStub stub(m_tempDir.filePath("fs_cor"), DATA_DIR);
    QVERIFY(stub.install({"mri_watershed"}));
    const QString subjectsDir = m_tempDir.filePath("subjects_cor");
    const QString subjectDir = makeSubject(subjectsDir, false);
    const QString wsDir = subjectDir + "/bem/watershed";

    // A COR directory is passed as is and needs no surface conversion; --gcaatlas adds the atlas and transform
    QCOMPARE(runStubbed(stub, {"--subject", "sample", "--subjects-dir", subjectsDir, "--gcaatlas", "--preflood", "x"}), 0);
    const QStringList expected = {"mri_watershed", "-atlas", "-T1", "-brain_atlas",
                                  stub.home() + "/average/RB_all_withskull_2007-08-08.gca",
                                  subjectDir + "/mri/transforms/talairach_with_skull.lta",
                                  "-useSRAS", "-surf", wsDir + "/sample", subjectDir + "/mri/T1", wsDir + "/ws"};
    QCOMPARE(stub.calls().value(0), expected);
    QVERIFY(m_sLastOutput.contains("Invalid preflood value"));
    QVERIFY(QFileInfo(subjectDir + "/bem/sample-head.fif").size() > 0);
}

//=============================================================================================================

void TestMneWatershedBem::testStubExistingOutput()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
    }

    FreeSurferStub stub(m_tempDir.filePath("fs_existing"), DATA_DIR);
    QVERIFY(stub.install({"mri_watershed"}));
    const QString subjectsDir = m_tempDir.filePath("subjects_existing");
    const QString subjectDir = makeSubject(subjectsDir, true);
    const QString wsDir = subjectDir + "/bem/watershed";
    QVERIFY(QDir().mkpath(wsDir));
    QFile stale(wsDir + "/stale");
    QVERIFY(stale.open(QIODevice::WriteOnly));
    stale.close();

    // An existing watershed directory is kept without --overwrite and replaced with it
    const QStringList args = {"--subject", "sample", "--subjects-dir", subjectsDir};
    QVERIFY(runStubbed(stub, args) != 0);
    QVERIFY(m_sLastOutput.contains("--overwrite"));
    QVERIFY(stub.calls().isEmpty());
    QVERIFY(QFileInfo::exists(wsDir + "/stale"));

    QCOMPARE(runStubbed(stub, QStringList(args) << "--overwrite"), 0);
    QVERIFY(!QFileInfo::exists(wsDir + "/stale"));
    QCOMPARE(stub.calls().size(), 1);
}

//=============================================================================================================

void TestMneWatershedBem::testStubFailures()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
    }

    FreeSurferStub stub(m_tempDir.filePath("fs_fail"), DATA_DIR);
    const QString subjectsDir = m_tempDir.filePath("subjects_fail");
    const QString subjectDir = makeSubject(subjectsDir, true);
    const QString headFif = subjectDir + "/bem/sample-head.fif";
    const QStringList args = {"--subject", "sample", "--subjects-dir", subjectsDir, "--overwrite"};

    // No mri_watershed in $FREESURFER_HOME/bin
    QVERIFY(QDir().mkpath(stub.binDir()));
    QVERIFY(runStubbed(stub, args) != 0);
    QVERIFY(m_sLastOutput.contains("Could not find mri_watershed"));

    // mri_watershed fails
    QVERIFY(stub.install({"mri_watershed"}));
    QVERIFY(runStubbed(stub, args, "mri_watershed") != 0);
    QVERIFY(m_sLastOutput.contains("mri_watershed failed with exit code 3"));
    QVERIFY(!QFileInfo::exists(headFif));

    // A missing inner surface is reported, but only the outer skin is needed for the head BEM
    QCOMPARE(runStubbed(stub, args, QString(), "sample_brain_surface"), 0);
    QVERIFY(m_sLastOutput.contains("Watershed surface not found"));
    QVERIFY(QFileInfo::exists(headFif));

    QVERIFY(runStubbed(stub, args, QString(), "sample_outer_skin_surface") != 0);
    QVERIFY(m_sLastOutput.contains("Failed to read surface"));
    QVERIFY(!QFileInfo::exists(headFif));

    // No MRI data in the subject
    const QString emptySubjects = m_tempDir.filePath("subjects_nomri");
    QVERIFY(QDir().mkpath(emptySubjects + "/sample"));
    QVERIFY(runStubbed(stub, {"--subject", "sample", "--subjects-dir", emptySubjects}) != 0);
    QVERIFY(m_sLastOutput.contains("Could not find the MRI data"));
}

//=============================================================================================================

void TestMneWatershedBem::testFullRun()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_watershed_bem executable not found");
    }
    if (!m_bDataAvailable) {
        QSKIP("Sample data not available");
    }
    if (!m_bFreeSurferAvailable) {
        QSKIP("FreeSurfer not available — mri_watershed required for full run");
    }

    //
    // Set up a temporary subject directory with symlinked MRI data
    //
    QString tempSubjectsDir = m_tempDir.path() + "/subjects_ws";
    QString tempSubjectDir = tempSubjectsDir + "/sample";
    QString tempMriDir = tempSubjectDir + "/mri";
    QDir().mkpath(tempMriDir);

    // Symlink T1.mgz
    QString srcT1 = m_sSubjectsDir + "/sample/mri/T1.mgz";
    if (!QFile::exists(srcT1)) {
        QSKIP("T1.mgz not found in sample data");
    }
    QFile::link(srcT1, tempMriDir + "/T1.mgz");

    // Symlink transforms directory if present
    QString srcTransforms = m_sSubjectsDir + "/sample/mri/transforms";
    if (QDir(srcTransforms).exists()) {
        QFile::link(srcTransforms, tempMriDir + "/transforms");
    }

    // Run mne_watershed_bem
    QProcess proc;
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("FREESURFER_HOME", m_sFreeSurferHome);
    proc.setProcessEnvironment(env);

    QStringList args;
    args << "--subject" << "sample"
         << "--subjects-dir" << tempSubjectsDir
         << "--overwrite";

    proc.start(m_sAppPath, args);
    QVERIFY2(proc.waitForFinished(300000),
             "mne_watershed_bem timed out (5 min limit)");

    if (proc.exitCode() != 0) {
        QString stdErr = proc.readAllStandardError();
        QString stdOut = proc.readAllStandardOutput();
        mne::Log::debug("stdout: {}", stdOut.toStdString());
        mne::Log::debug("stderr: {}", stdErr.toStdString());
    }
    QCOMPARE(proc.exitCode(), 0);

    // Verify watershed surfaces were created
    QString wsDir = tempSubjectDir + "/bem/watershed";
    QVERIFY2(QDir(wsDir).exists(),
             "Watershed directory should be created");

    QStringList expectedSurfaces;
    expectedSurfaces << "sample_brain_surface"
                     << "sample_inner_skull_surface"
                     << "sample_outer_skull_surface"
                     << "sample_outer_skin_surface";

    for (const QString& surfName : expectedSurfaces) {
        QString surfPath = wsDir + "/" + surfName;
        QVERIFY2(QFileInfo::exists(surfPath),
                 qPrintable("FreeSurferSurface not found: " + surfPath));
        QFileInfo fi(surfPath);
        QVERIFY2(fi.size() > 0,
                 qPrintable("Surface file is empty: " + surfPath));
    }

    // Verify head BEM FIFF file was created
    QString headFif = tempSubjectDir + "/bem/sample-head.fif";
    QVERIFY2(QFileInfo::exists(headFif),
             qPrintable("Head BEM FIFF not found: " + headFif));
    QFileInfo fiHead(headFif);
    QVERIFY2(fiHead.size() > 1024,
             "Head BEM FIFF file too small");
}

//=============================================================================================================

void TestMneWatershedBem::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneWatershedBem)
#include "test_mne_watershed_bem.moc"
