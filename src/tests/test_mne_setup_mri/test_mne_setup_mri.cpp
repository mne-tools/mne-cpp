//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_setup_mri.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Integration tests for the mne_setup_mri application.
 *
 *           Tests cover:
 *             - Running with --help exits cleanly
 *             - Running without required args produces an error
 *             - Full execution with sample data producing COR.fif output
 *             - Small .mgz, .mgh and COR inputs (data/, and COR slices written by the test): every COR.fif pixel
 *               against the voxel values, which MNE-C's mne_make_cor_set keeps unchanged; every input error
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_file.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>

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
 * DECLARE CLASS TestMneSetupMri
 *
 * @brief Integration tests for the mne_setup_mri application.
 */
class TestMneSetupMri : public QObject
{
    Q_OBJECT

public:
    TestMneSetupMri();

private slots:
    void initTestCase();

    void testHelp();
    void testMissingArgs();
    void testFullRun();
    void testOverwrite();
    void testVolumeFixtures();
    void testCorSlices();
    void testInputErrors();

    void cleanupTestCase();

private:
    QString findApplication();
    QString findSubjectsDir();
    int run(const QStringList& args, const QProcessEnvironment& env = QProcessEnvironment::systemEnvironment());
    static QList<QByteArray> corFifSlices(const QString& corFif);

    /**
     * Link or copy a file. On Unix uses symlink; on Windows copies the file
     * since QFile::link creates .lnk shortcuts that are not real symlinks.
     */
    static bool linkOrCopy(const QString& src, const QString& dst);

    /**
     * Link or copy a directory. On Unix uses symlink; on Windows copies recursively.
     */
    static bool linkOrCopyDir(const QString& src, const QString& dst);

    QString m_sAppPath;      /**< Path to the mne_setup_mri executable. */
    bool m_bAppAvailable;    /**< Whether the app is found. */
    bool m_bDataAvailable;   /**< Whether sample data is found. */
    QString m_sSubjectsDir;  /**< Path to subjects dir. */
    QTemporaryDir m_tempDir; /**< Temporary subjects dir for test output. */
    QString m_sLastOutput;   /**< Standard output and error of the last run(). */
};

//=============================================================================================================

TestMneSetupMri::TestMneSetupMri()
: m_bAppAvailable(false)
, m_bDataAvailable(false)
{
}

//=============================================================================================================

bool TestMneSetupMri::linkOrCopy(const QString& src, const QString& dst)
{
#ifdef Q_OS_WIN
    return QFile::copy(src, dst);
#else
    return QFile::link(src, dst);
#endif
}

//=============================================================================================================

bool TestMneSetupMri::linkOrCopyDir(const QString& src, const QString& dst)
{
#ifdef Q_OS_WIN
    // Recursively copy directory on Windows
    QDir srcDir(src);
    if (!srcDir.exists())
        return false;
    QDir().mkpath(dst);
    for (const QFileInfo& fi : srcDir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot)) {
        QString srcPath = fi.absoluteFilePath();
        QString dstPath = dst + "/" + fi.fileName();
        if (fi.isDir()) {
            if (!linkOrCopyDir(srcPath, dstPath))
                return false;
        } else {
            if (!QFile::copy(srcPath, dstPath))
                return false;
        }
    }
    return true;
#else
    return QFile::link(src, dst);
#endif
}

//=============================================================================================================

QString TestMneSetupMri::findApplication()
{
    // Try multiple locations relative to test binary
    QString appDir = QCoreApplication::applicationDirPath();

    // Standard location: same directory as test binary (both in out/Release/tests or out/Release/apps)
    QStringList candidates;
#ifdef Q_OS_WIN
    candidates << appDir + "/../apps/mne_setup_mri.exe"
               << appDir + "/mne_setup_mri.exe";
#else
    candidates << appDir + "/../apps/mne_setup_mri"
               << appDir + "/mne_setup_mri"
               << appDir + "/../bin/mne_setup_mri";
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

QString TestMneSetupMri::findSubjectsDir()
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

void TestMneSetupMri::initTestCase()
{
    QVERIFY(m_tempDir.isValid());

    m_sAppPath = findApplication();
    m_bAppAvailable = !m_sAppPath.isEmpty();
    if (m_bAppAvailable) {
        mne::Log::debug("Application found at {}", m_sAppPath.toStdString());
    } else {
        mne::Log::debug("mne_setup_mri executable not found — skipping app tests");
    }

    m_sSubjectsDir = findSubjectsDir();
    m_bDataAvailable = !m_sSubjectsDir.isEmpty();
    if (m_bDataAvailable) {
        mne::Log::debug("Sample data found at {}", m_sSubjectsDir.toStdString());
    } else {
        mne::Log::debug("MNE sample data not found — skipping data-dependent tests");
    }
}

//=============================================================================================================

void TestMneSetupMri::testHelp()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_setup_mri executable not found");
    }

    QProcess proc;
    proc.start(m_sAppPath, QStringList() << "--help");
    QVERIFY(proc.waitForFinished(10000));

    // --help should exit with code 0 and produce output
    QCOMPARE(proc.exitCode(), 0);
    QString output = proc.readAllStandardOutput();
    QVERIFY2(output.contains("mne_setup_mri"), "Help output should mention mne_setup_mri");
    QVERIFY2(output.contains("--subject"), "Help output should mention --subject option");
    QVERIFY2(output.contains("--subjects-dir"), "Help output should mention --subjects-dir option");
}

//=============================================================================================================

void TestMneSetupMri::testMissingArgs()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_setup_mri executable not found");
    }

    // Running with no args should produce an error (non-zero exit code or error output)
    QProcess proc;
    proc.start(m_sAppPath, QStringList());
    QVERIFY(proc.waitForFinished(10000));

    // Should fail because --subject is required
    QVERIFY2(proc.exitCode() != 0, "Should fail without required --subject");
}

//=============================================================================================================

void TestMneSetupMri::testFullRun()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_setup_mri executable not found");
    }
    if (!m_bDataAvailable) {
        QSKIP("Sample data not available");
    }

    // Create a temporary subject directory structure replicating the expected layout
    // Copy (or symlink) the mri directory from sample data
    QString tempSubjectsDir = m_tempDir.path() + "/subjects_run1";
    QString tempSubjectDir = tempSubjectsDir + "/sample";
    QString tempMriDir = tempSubjectDir + "/mri";
    QDir().mkpath(tempMriDir);

    // Symlink (or copy on Windows) the T1.mgz from sample data
    QString srcT1 = m_sSubjectsDir + "/sample/mri/T1.mgz";
    QString dstT1 = tempMriDir + "/T1.mgz";
    if (QFile::exists(srcT1)) {
        QVERIFY2(linkOrCopy(srcT1, dstT1), "Failed to link/copy T1.mgz");
    } else {
        QSKIP("T1.mgz not found in sample data");
    }

    // Also need the transforms directory for talairach xfm
    QString srcTransforms = m_sSubjectsDir + "/sample/mri/transforms";
    QString dstTransforms = tempMriDir + "/transforms";
    if (QDir(srcTransforms).exists()) {
        QVERIFY2(linkOrCopyDir(srcTransforms, dstTransforms),
                 "Failed to link/copy transforms dir");
    }

    // Run mne_setup_mri
    QProcess proc;
    QStringList args;
    args << "--subjects-dir" << tempSubjectsDir
         << "--subject" << "sample"
         << "--mri" << "T1"
         << "--overwrite"
         << "--verbose";

    proc.start(m_sAppPath, args);
    QVERIFY2(proc.waitForFinished(60000), "mne_setup_mri timed out");

    if (proc.exitCode() != 0) {
        QString stdErr = proc.readAllStandardError();
        QString stdOut = proc.readAllStandardOutput();
        mne::Log::debug("stdout: {}", stdOut.toStdString());
        mne::Log::debug("stderr: {}", stdErr.toStdString());
    }
    QCOMPARE(proc.exitCode(), 0);

    // Verify COR.fif was created in the neuromag sets directory
    QString corFif = tempMriDir + "/T1-neuromag/sets/COR.fif";
    QVERIFY2(QFile::exists(corFif), qPrintable("COR.fif not found at: " + corFif));

    // Check file size (256×256×256 bytes of pixel data + FIFF overhead ≈ 16MB)
    QFileInfo fi(corFif);
    QVERIFY2(fi.size() > 10 * 1024 * 1024, "COR.fif too small");
    QVERIFY2(fi.size() < 30 * 1024 * 1024, "COR.fif too large");
}

//=============================================================================================================

void TestMneSetupMri::testOverwrite()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_setup_mri executable not found");
    }
    if (!m_bDataAvailable) {
        QSKIP("Sample data not available");
    }

    // Setup temp directory
    QString tempSubjectsDir = m_tempDir.path() + "/subjects_run2";
    QString tempSubjectDir = tempSubjectsDir + "/sample";
    QString tempMriDir = tempSubjectDir + "/mri";
    QDir().mkpath(tempMriDir);

    QString srcT1 = m_sSubjectsDir + "/sample/mri/T1.mgz";
    QString dstT1 = tempMriDir + "/T1.mgz";
    QVERIFY2(linkOrCopy(srcT1, dstT1), "Failed to link/copy T1.mgz");

    QString srcTransforms = m_sSubjectsDir + "/sample/mri/transforms";
    QString dstTransforms = tempMriDir + "/transforms";
    if (QDir(srcTransforms).exists()) {
        QVERIFY2(linkOrCopyDir(srcTransforms, dstTransforms),
                 "Failed to link/copy transforms dir");
    }

    QStringList baseArgs;
    baseArgs << "--subjects-dir" << tempSubjectsDir
             << "--subject" << "sample"
             << "--mri" << "T1";

    // First run — should succeed
    {
        QProcess proc;
        proc.start(m_sAppPath, baseArgs + QStringList{"--overwrite"});
        QVERIFY(proc.waitForFinished(60000));
        QCOMPARE(proc.exitCode(), 0);
    }

    // Second run WITHOUT --overwrite — should fail because COR.fif already exists
    {
        QProcess proc;
        proc.start(m_sAppPath, baseArgs);
        QVERIFY(proc.waitForFinished(60000));
        QVERIFY2(proc.exitCode() != 0, "Should fail without --overwrite when COR.fif exists");
    }

    // Third run WITH --overwrite — should succeed again
    {
        QProcess proc;
        proc.start(m_sAppPath, baseArgs + QStringList{"--overwrite"});
        QVERIFY(proc.waitForFinished(60000));
        QCOMPARE(proc.exitCode(), 0);
    }
}

//=============================================================================================================

int TestMneSetupMri::run(const QStringList& args, const QProcessEnvironment& env)
{
    QProcess proc;
    proc.setProcessEnvironment(env);
    proc.start(m_sAppPath, args);
    if (!proc.waitForFinished(60000)) {
        proc.kill();
        return -1;
    }
    m_sLastOutput = QString::fromLocal8Bit(proc.readAllStandardOutput() + proc.readAllStandardError());
    return proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : -1;
}

//=============================================================================================================

QList<QByteArray> TestMneSetupMri::corFifSlices(const QString& corFif)
{
    // The pixel data of every FIFFB_MRI_SLICE, in file order
    QList<QByteArray> slices;
    mne::FiffStream stream(corFif.toStdU16String());
    if (!stream.open())
        return slices;
    stream.byte_stream().seek(0);
    while (!stream.byte_stream().at_end()) {
        const std::optional<mne::FiffTag> tag = stream.read_tag();
        if (!tag)
            break;
        if (tag->kind == FIFF_MRI_PIXEL_DATA)
            slices << QByteArray(reinterpret_cast<const char*>(tag->data()), static_cast<qsizetype>(tag->size())); // NOLINT(cppcoreguidelines-pro-type-reinterpret-cast): raw bytes
    }
    stream.close();
    return slices;
}

//=============================================================================================================

void TestMneSetupMri::testVolumeFixtures()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_setup_mri executable not found");
    }

    const QString subjectsDir = m_tempDir.filePath("subjects_fixtures");
    const QString mriDir = subjectsDir + "/small/mri";
    QVERIFY(QDir().mkpath(mriDir));
    QVERIFY(QFile::copy(DATA_DIR "/T1.mgz", mriDir + "/T1.mgz"));
    QVERIFY(QFile::copy(DATA_DIR "/brain.mgh", mriDir + "/brain.mgh"));

    // Subject and subjects directory from the environment, both default sets (.mgz, and .mgh in place of .mgz)
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert("SUBJECTS_DIR", subjectsDir);
    env.insert("SUBJECT", "small");
    QCOMPARE(run({"--verbose"}, env), 0);

    const int nx = 8, ny = 6, nz = 5;
    const QList<QByteArray> t1 = corFifSlices(mriDir + "/T1-neuromag/sets/COR.fif");
    const QList<QByteArray> brain = corFifSlices(mriDir + "/brain-neuromag/sets/COR.fif");
    QCOMPARE(t1.size(), nz);
    QCOMPARE(brain.size(), nz);
    for (int k = 0; k < nz; ++k) {
        QCOMPARE(t1[k].size(), nx * ny);
        QCOMPARE(brain[k].size(), nx * ny);
        for (int j = 0; j < ny; ++j) {
            for (int i = 0; i < nx; ++i) {
                QCOMPARE(static_cast<unsigned char>(t1[k][j * nx + i]), static_cast<unsigned char>((i + 8 * j + 3 * k) % 256));
                QCOMPARE(static_cast<unsigned char>(brain[k][j * nx + i]), static_cast<unsigned char>((200 - i - j - k) % 256));
            }
        }
    }

    // A set given as a path: the -neuromag directory goes next to it
    const QString elsewhere = m_tempDir.filePath("elsewhere");
    QVERIFY(QDir().mkpath(elsewhere));
    QVERIFY(QFile::copy(DATA_DIR "/T1.mgz", elsewhere + "/vol.mgz"));
    QCOMPARE(run({"--subjects-dir", subjectsDir, "--subject", "small", "--mri", elsewhere + "/vol"}), 0);
    QCOMPARE(corFifSlices(elsewhere + "/vol-neuromag/sets/COR.fif"), t1);

    // An existing destination is kept without --overwrite
    QVERIFY(run({"--subjects-dir", subjectsDir, "--subject", "small", "--mri", "T1"}) != 0);
    QVERIFY(m_sLastOutput.contains("already exists"));
}

//=============================================================================================================

void TestMneSetupMri::testCorSlices()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_setup_mri executable not found");
    }

    // 256 COR slices of 256 x 256 bytes; slice k holds (k + 3 * row + column) % 256
    const QString subjectsDir = m_tempDir.filePath("subjects_cor");
    const QString corDir = subjectsDir + "/small/mri/cor";
    QVERIFY(QDir().mkpath(corDir));
    for (int k = 0; k < 256; ++k) {
        QByteArray pixels(256 * 256, '\0');
        for (int row = 0; row < 256; ++row) {
            for (int column = 0; column < 256; ++column)
                pixels[row * 256 + column] = static_cast<char>((k + 3 * row + column) % 256);
        }
        QFile slice(QString("%1/COR-%2").arg(corDir).arg(k + 1, 3, 10, QChar('0')));
        QVERIFY(slice.open(QIODevice::WriteOnly));
        QCOMPARE(slice.write(pixels), pixels.size());
    }

    QCOMPARE(run({"--subjects-dir", subjectsDir, "--subject", "small", "--mri", "cor"}), 0);
    const QList<QByteArray> slices = corFifSlices(subjectsDir + "/small/mri/cor-neuromag/sets/COR.fif");
    QCOMPARE(slices.size(), 256);
    for (int k : {0, 1, 128, 255}) {
        QFile slice(QString("%1/COR-%2").arg(corDir).arg(k + 1, 3, 10, QChar('0')));
        QVERIFY(slice.open(QIODevice::ReadOnly));
        QVERIFY2(slices[k] == slice.readAll(), qPrintable(QString::number(k)));
    }
    // The slices directory links the COR files, as the mne_setup_mri script does
    QVERIFY(QFileInfo::exists(subjectsDir + "/small/mri/cor-neuromag/slices/COR-001"));

    // A truncated COR slice cannot be read
    QFile truncated(corDir + "/COR-100");
    QVERIFY(truncated.open(QIODevice::WriteOnly | QIODevice::Truncate));
    truncated.write("short");
    truncated.close();
    QVERIFY(run({"--subjects-dir", subjectsDir, "--subject", "small", "--mri", "cor", "--overwrite"}) != 0);
    QVERIFY(m_sLastOutput.contains("Failed to read COR slices"));
}

//=============================================================================================================

void TestMneSetupMri::testInputErrors()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_setup_mri executable not found");
    }

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.remove("SUBJECTS_DIR");
    env.remove("SUBJECT");
    const QString subjectsDir = m_tempDir.filePath("subjects_errors");
    QVERIFY(QDir().mkpath(subjectsDir + "/nomri"));
    QVERIFY(QDir().mkpath(subjectsDir + "/small/mri"));
    QFile garbage(subjectsDir + "/small/mri/bad.mgz");
    QVERIFY(garbage.open(QIODevice::WriteOnly));
    garbage.write("not a gzip-compressed MGH volume");
    garbage.close();

    const QList<QPair<QStringList, QString>> cases = {
        {{"--subject", "small"}, "SUBJECTS_DIR"},
        {{"--subjects-dir", subjectsDir}, "The subject name is not set"},
        {{"--subjects-dir", subjectsDir, "--subject", "nobody"}, "Could not find the MRI data directory"},
        {{"--subjects-dir", subjectsDir, "--subject", "nomri"}, "Could not find the MRI directory"},
        {{"--subjects-dir", subjectsDir, "--subject", "small", "--mri", "T2"}, "Could not find the MRI data for T2"},
        {{"--subjects-dir", subjectsDir, "--subject", "small", "--mri", "bad"}, "Failed to read MGZ/MGH file"},
    };
    for (const auto& [args, message] : cases) {
        QVERIFY2(run(args, env) != 0, qPrintable(args.join(' ')));
        QVERIFY2(m_sLastOutput.contains(message), qPrintable(args.join(' ') + ": " + m_sLastOutput));
    }
}

//=============================================================================================================

void TestMneSetupMri::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneSetupMri)
#include "test_mne_setup_mri.moc"
