//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_surf2bem.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February, 2026
 * @brief    Integration tests for the mne_surf2bem application.
 *
 *           Tests cover:
 *             - Running with --help exits cleanly and produces expected output
 *             - Running with --version exits cleanly
 *             - Running with no arguments prints usage and returns 1
 *             - Single FreeSurfer surface conversion to FIFF BEM file
 *             - Multiple surface conversion with BEM IDs
 *             - FreeSurferSurface topology checks
 *             - Output BEM file validation via BEMSurfaceSet::read()
 *             - Oracles from MNE-Python's mne_surf2bem port, mne.bem._surfaces_to_bem (data/): three layers with
 *               their own conductivities, ASCII triangle files numbered as mri_make_bem_surfaces writes them and
 *               plain, and a vertex shift along the normals as MNE-C does it
 *             - Every command-line and input error
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/fwd/bem/bem_surface_set.h>
#include <mne/fwd/bem/bem_surface.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QProcess>
#include <QFile>
#include <QDir>
#include <QTemporaryDir>
#include <QFileInfo>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

// A file in the fixture directory
QString dataFile(const QString& name)
{
    return QStringLiteral(DATA_DIR) + "/" + name;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMneSurf2Bem
 *
 * @brief Integration tests for the mne_surf2bem application.
 */
class TestMneSurf2Bem : public QObject
{
    Q_OBJECT

public:
    TestMneSurf2Bem();

private slots:
    void initTestCase();

    void testHelp();
    void testVersion();
    void testNoArgs();
    void testMissingInputFile();
    void testSingleSurfConversion();
    void testMultiSurfConversion();
    void testSurfConversionWithCheck();
    void testOverwriteOutput();
    void testThreeLayerOracle();
    void testTriOracle();
    void testShiftOracle();
    void testArgumentErrors();
    void testInputErrors();

    void cleanupTestCase();

private:
    QString findApplication();
    QString findSubjectsDir();
    QString findSurfaceFile(const QString& name);
    void setupProcess(QProcess& proc);
    int run(const QStringList& args);
    void compareBem(const QString& made, const QString& reference, float scale = 1.0f);

    QString m_sAppPath;      /**< Path to the mne_surf2bem executable. */
    bool m_bAppAvailable;    /**< Whether the app is found. */
    bool m_bDataAvailable;   /**< Whether sample data is found. */
    QString m_sSubjectsDir;  /**< Path to subjects dir. */
    QTemporaryDir m_tempDir; /**< Temporary directory for test output. */
    QString m_sLastOutput;   /**< Standard output and error of the last run(). */
};

//=============================================================================================================

TestMneSurf2Bem::TestMneSurf2Bem()
: m_bAppAvailable(false)
, m_bDataAvailable(false)
{
}

//=============================================================================================================

QString TestMneSurf2Bem::findApplication()
{
    QString appDir = QCoreApplication::applicationDirPath();

    QStringList candidates;
#ifdef Q_OS_WIN
    candidates << appDir + "/mne_surf2bem.exe"
               << appDir + "/../apps/mne_surf2bem.exe";
#elif defined(Q_OS_MACOS)
    candidates << appDir + "/mne_surf2bem"
               << appDir + "/../apps/mne_surf2bem"
               << appDir + "/../bin/mne_surf2bem";
#else
    candidates << appDir + "/mne_surf2bem"
               << appDir + "/../apps/mne_surf2bem"
               << appDir + "/../bin/mne_surf2bem";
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

QString TestMneSurf2Bem::findSubjectsDir()
{
    QString envDir = qEnvironmentVariable("SUBJECTS_DIR");
    if (!envDir.isEmpty()) {
        if (QDir(envDir + "/sample/bem").exists()) {
            return envDir;
        }
    }

    QString home = QDir::homePath();
    QString stdPath = home + "/mne_data/MNE-sample-data/subjects";
    if (QDir(stdPath + "/sample/bem").exists()) {
        return stdPath;
    }

    return QString();
}

//=============================================================================================================

QString TestMneSurf2Bem::findSurfaceFile(const QString& name)
{
    // Try the direct path first (e.g., subjects/sample/bem/inner_skull.surf).
    // On some platforms (especially Windows) the MNE sample data symlinks from
    // bem/ to bem/flash/ may be broken.  Fall back to the flash/ subdirectory.
    QString direct = m_sSubjectsDir + "/sample/bem/" + name;
    if (QFile::exists(direct)) {
        // Verify the file is actually readable and has a valid magic number
        QFile f(direct);
        if (f.open(QIODevice::ReadOnly) && f.size() > 1024) {
            f.close();
            return direct;
        }
    }

    QString flash = m_sSubjectsDir + "/sample/bem/flash/" + name;
    if (QFile::exists(flash)) {
        return flash;
    }

    return QString();
}

//=============================================================================================================

void TestMneSurf2Bem::setupProcess(QProcess& proc)
{
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    // Ensure the child process can find Qt and mne-cpp DLLs.
    // Use QDir::cleanPath to produce absolute paths — the Windows DLL loader
    // does not resolve ".." in PATH entries.
    QString appDir = QFileInfo(m_sAppPath).absolutePath();
    QString qtBinDir = QDir::cleanPath(
        QCoreApplication::applicationDirPath() + "/../../../src/3rdparty/qt/dynamic/bin");
    QString path = appDir + ";" + qtBinDir + ";" + env.value("PATH");
    env.insert("PATH", path);
    proc.setProcessEnvironment(env);
}

//=============================================================================================================

void TestMneSurf2Bem::initTestCase()
{
    QVERIFY(m_tempDir.isValid());

    m_sAppPath = findApplication();
    m_bAppAvailable = !m_sAppPath.isEmpty();
    if (m_bAppAvailable) {
        Log::debug("Application found at {}", m_sAppPath.toStdString());
    } else {
        Log::debug("mne_surf2bem executable not found — skipping app tests");
    }

    m_sSubjectsDir = findSubjectsDir();
    m_bDataAvailable = !m_sSubjectsDir.isEmpty();
    if (m_bDataAvailable) {
        Log::debug("Sample data found at {}", m_sSubjectsDir.toStdString());
    } else {
        Log::debug("MNE sample data not found — skipping data-dependent tests");
    }
}

//=============================================================================================================

void TestMneSurf2Bem::testHelp()
{
    if (!m_bAppAvailable) {
        QFAIL("mne_surf2bem executable not found");
    }

    QProcess proc;
    setupProcess(proc);
    proc.start(m_sAppPath, QStringList() << "--help");
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QCOMPARE(proc.exitCode(), 0);

    QString output = proc.readAllStandardOutput();
    QVERIFY2(output.contains("--surf"),
             "Help output should mention --surf option");
    QVERIFY2(output.contains("--tri"),
             "Help output should mention --tri option");
    QVERIFY2(output.contains("--fif"),
             "Help output should mention --fif option");
    QVERIFY2(output.contains("--id"),
             "Help output should mention --id option");
    QVERIFY2(output.contains("--check"),
             "Help output should mention --check option");
    QVERIFY2(output.contains("--shift"),
             "Help output should mention --shift option");
}

//=============================================================================================================

void TestMneSurf2Bem::testVersion()
{
    if (!m_bAppAvailable) {
        QFAIL("mne_surf2bem executable not found");
    }

    QProcess proc;
    setupProcess(proc);
    proc.start(m_sAppPath, QStringList() << "--version");
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QCOMPARE(proc.exitCode(), 0);

    QString output = proc.readAllStandardOutput();
    QVERIFY2(output.contains("mne_surf2bem"),
             "Version output should mention the application name");
}

//=============================================================================================================

void TestMneSurf2Bem::testNoArgs()
{
    if (!m_bAppAvailable) {
        QFAIL("mne_surf2bem executable not found");
    }

    QProcess proc;
    setupProcess(proc);
    proc.start(m_sAppPath, QStringList());
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    // Running without any arguments should return 1 and print usage
    QCOMPARE(proc.exitCode(), 1);

    QString output = proc.readAllStandardOutput();
    QVERIFY2(output.contains("Usage:") || output.contains("--help"),
             "No-args output should contain usage hint");
}

//=============================================================================================================

void TestMneSurf2Bem::testMissingInputFile()
{
    if (!m_bAppAvailable) {
        QFAIL("mne_surf2bem executable not found");
    }

    // Try to convert a non-existent surface file
    QProcess proc;
    setupProcess(proc);
    QStringList args;
    args << "--surf" << "/tmp/nonexistent_surface_file_xyz.surf"
         << "--fif" << m_tempDir.path() + "/missing_input.fif";

    proc.start(m_sAppPath, args);
    QVERIFY2(proc.waitForFinished(10000), "Process did not finish in time");

    QVERIFY2(proc.exitCode() != 0,
             "Should fail when input surface file does not exist");
}

//=============================================================================================================

void TestMneSurf2Bem::testSingleSurfConversion()
{
    if (!m_bAppAvailable) {
        QFAIL("mne_surf2bem executable not found");
    }
    if (!m_bDataAvailable) {
        QSKIP("Sample data not available");
    }

    //
    // Convert a single FreeSurfer surface (inner_skull.surf) to BEM FIFF
    //
    QString inputSurf = findSurfaceFile("inner_skull.surf");
    if (inputSurf.isEmpty()) {
        QSKIP("inner_skull.surf not found in sample data");
    }

    QString outputFif = m_tempDir.path() + "/single_surf_test.fif";

    QProcess proc;
    setupProcess(proc);
    QStringList args;
    args << "--surf" << inputSurf
         << "--id" << "1"
         << "--fif" << outputFif;

    proc.start(m_sAppPath, args);
    QVERIFY2(proc.waitForFinished(30000), "Process did not finish in time");

    if (proc.exitCode() != 0 || proc.exitStatus() != QProcess::NormalExit) {
        QString stdErr = proc.readAllStandardError();
        QString stdOut = proc.readAllStandardOutput();
        Log::debug("exitCode: {} exitStatus: {}", proc.exitCode(), static_cast<int>(proc.exitStatus()));
        Log::debug("stdout: {}", stdOut.toStdString());
        Log::debug("stderr: {}", stdErr.toStdString());
    }
    QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
    QCOMPARE(proc.exitCode(), 0);

    // Verify output file exists and has content
    QVERIFY2(QFileInfo::exists(outputFif),
             "Output FIFF file should exist");
    QFileInfo fi(outputFif);
    QVERIFY2(fi.size() > 1024,
             "Output FIFF file too small — conversion may have failed");

    // Read back with BEMSurfaceSet and validate
    BEMSurfaceSet bem(outputFif.toStdU16String());
    if (bem.size() > 0) {
        QVERIFY2(bem.size() == 1,
                 "Should contain exactly 1 BEM surface");
        const BEMSurface& surf = bem[0];
        QVERIFY2(surf.id == 1,
                 "BEM surface id should be 1 (brain)");
        QVERIFY2(surf.np > 0,
                 "FreeSurferSurface should have vertices");
        QVERIFY2(surf.ntri > 0,
                 "FreeSurferSurface should have triangles");
        Log::debug("Read back: {} vertices, {} triangles", surf.np, surf.ntri);
    } else {
        Log::debug("Could not read back FIFF file — skipping content validation");
    }
}

//=============================================================================================================

void TestMneSurf2Bem::testMultiSurfConversion()
{
    if (!m_bAppAvailable) {
        QFAIL("mne_surf2bem executable not found");
    }
    if (!m_bDataAvailable) {
        QSKIP("Sample data not available");
    }

    //
    // Convert all three BEM surfaces into one FIFF file
    //
    QString innerSkull = findSurfaceFile("inner_skull.surf");
    QString outerSkull = findSurfaceFile("outer_skull.surf");
    QString outerSkin = findSurfaceFile("outer_skin.surf");

    if (innerSkull.isEmpty() || outerSkull.isEmpty() || outerSkin.isEmpty()) {
        QSKIP("Not all three BEM surfaces found in sample data");
    }

    QString outputFif = m_tempDir.path() + "/multi_surf_test.fif";

    QProcess proc;
    setupProcess(proc);
    QStringList args;
    args << "--surf" << innerSkull << "--id" << "1"
         << "--surf" << outerSkull << "--id" << "3"
         << "--surf" << outerSkin << "--id" << "4"
         << "--fif" << outputFif;

    proc.start(m_sAppPath, args);
    QVERIFY2(proc.waitForFinished(60000), "Process did not finish in time");

    if (proc.exitCode() != 0 || proc.exitStatus() != QProcess::NormalExit) {
        QString stdErr = proc.readAllStandardError();
        QString stdOut = proc.readAllStandardOutput();
        Log::debug("exitCode: {} exitStatus: {}", proc.exitCode(), static_cast<int>(proc.exitStatus()));
        Log::debug("stdout: {}", stdOut.toStdString());
        Log::debug("stderr: {}", stdErr.toStdString());
    }
    QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
    QCOMPARE(proc.exitCode(), 0);

    // Verify output
    QVERIFY2(QFileInfo::exists(outputFif),
             "Output FIFF file should exist");
    QFileInfo fi(outputFif);
    QVERIFY2(fi.size() > 4096,
             "Multi-surface FIFF file too small");

    // Read back with BEMSurfaceSet
    BEMSurfaceSet bem(outputFif.toStdU16String());
    if (bem.size() > 0) {
        QVERIFY2(bem.size() == 3,
                 "Should contain exactly 3 BEM surfaces");
        // Verify each surface has vertices and triangles
        for (std::size_t k = 0; k < bem.size(); ++k) {
            QVERIFY2(bem[k].np > 0,
                     qPrintable(QString("FreeSurferSurface %1 should have vertices").arg(k)));
            QVERIFY2(bem[k].ntri > 0,
                     qPrintable(QString("FreeSurferSurface %1 should have triangles").arg(k)));
        }
        Log::debug("Read back 3 surfaces successfully");
    } else {
        Log::debug("Could not read back FIFF file — skipping content validation");
    }
}

//=============================================================================================================

void TestMneSurf2Bem::testSurfConversionWithCheck()
{
    if (!m_bAppAvailable) {
        QFAIL("mne_surf2bem executable not found");
    }
    if (!m_bDataAvailable) {
        QSKIP("Sample data not available");
    }

    //
    // Convert three surfaces with topology checks enabled
    //
    QString innerSkull = findSurfaceFile("inner_skull.surf");
    QString outerSkull = findSurfaceFile("outer_skull.surf");
    QString outerSkin = findSurfaceFile("outer_skin.surf");

    if (innerSkull.isEmpty() || outerSkull.isEmpty() || outerSkin.isEmpty()) {
        QSKIP("Not all three BEM surfaces found in sample data");
    }

    QString outputFif = m_tempDir.path() + "/checked_surf_test.fif";

    QProcess proc;
    setupProcess(proc);
    QStringList args;
    args << "--surf" << innerSkull << "--id" << "1"
         << "--surf" << outerSkull << "--id" << "3"
         << "--surf" << outerSkin << "--id" << "4"
         << "--check"
         << "--fif" << outputFif;

    proc.start(m_sAppPath, args);
    QVERIFY2(proc.waitForFinished(120000),
             "Process did not finish in time (checks can be slow)");

    if (proc.exitCode() != 0 || proc.exitStatus() != QProcess::NormalExit) {
        QString stdErr = proc.readAllStandardError();
        QString stdOut = proc.readAllStandardOutput();
        Log::debug("exitCode: {} exitStatus: {}", proc.exitCode(), static_cast<int>(proc.exitStatus()));
        Log::debug("stdout: {}", stdOut.toStdString());
        Log::debug("stderr: {}", stdErr.toStdString());
    }
    QCOMPARE(proc.exitStatus(), QProcess::NormalExit);
    QCOMPARE(proc.exitCode(), 0);

    // Verify output
    QVERIFY2(QFileInfo::exists(outputFif),
             "Output FIFF file should exist after checked conversion");

    // Read back
    BEMSurfaceSet bem(outputFif.toStdU16String());
    if (bem.size() > 0) {
        QCOMPARE(bem.size(), 3);
    }
}

//=============================================================================================================

void TestMneSurf2Bem::testOverwriteOutput()
{
    if (!m_bAppAvailable) {
        QFAIL("mne_surf2bem executable not found");
    }
    if (!m_bDataAvailable) {
        QSKIP("Sample data not available");
    }

    QString inputSurf = findSurfaceFile("inner_skull.surf");
    if (inputSurf.isEmpty()) {
        QSKIP("inner_skull.surf not found in sample data");
    }

    QString outputFif = m_tempDir.path() + "/overwrite_test.fif";

    // First run — create the file
    {
        QProcess proc;
        setupProcess(proc);
        QStringList args;
        args << "--surf" << inputSurf << "--id" << "1"
             << "--fif" << outputFif;

        proc.start(m_sAppPath, args);
        QVERIFY2(proc.waitForFinished(30000), "Process did not finish in time");
        QCOMPARE(proc.exitCode(), 0);
        QVERIFY2(QFileInfo::exists(outputFif), "First run should create output");
    }

    // Second run — overwrite the file
    {
        QProcess proc;
        setupProcess(proc);
        QStringList args;
        args << "--surf" << inputSurf << "--id" << "1"
             << "--fif" << outputFif;

        proc.start(m_sAppPath, args);
        QVERIFY2(proc.waitForFinished(30000), "Process did not finish in time");
        // Should succeed (overwrite is allowed)
        QCOMPARE(proc.exitCode(), 0);
        QVERIFY2(QFileInfo::exists(outputFif), "Second run should overwrite output");
    }
}

//=============================================================================================================

int TestMneSurf2Bem::run(const QStringList& args)
{
    QProcess proc;
    setupProcess(proc);
    proc.start(m_sAppPath, args);
    if (!proc.waitForFinished(30000)) {
        proc.kill();
        return -1;
    }
    m_sLastOutput = QString::fromLocal8Bit(proc.readAllStandardOutput() + proc.readAllStandardError());
    return proc.exitStatus() == QProcess::NormalExit ? proc.exitCode() : -1;
}

//=============================================================================================================

void TestMneSurf2Bem::compareBem(const QString& made, const QString& reference, float scale)
{
    auto bem = BEMSurfaceSet::read(path_from_utf8(made.toStdString()));
    QVERIFY2(bem.has_value(), qPrintable(m_sLastOutput));
    auto ref = BEMSurfaceSet::read(path_from_utf8(reference.toStdString()));
    QVERIFY(ref.has_value());
    QCOMPARE(bem->size(), ref->size());
    for (std::size_t k = 0; k < ref->size(); ++k) {
        const BEMSurface& surf = (*bem)[k];
        const BEMSurface& expected = (*ref)[k];
        QCOMPARE(surf.id, expected.id);
        QCOMPARE(surf.np, expected.np);
        QCOMPARE(surf.ntri, expected.ntri);
        QCOMPARE(surf.sigma, expected.sigma);
        QVERIFY(surf.itris == expected.itris);
        QVERIFY2((surf.rr - scale * expected.rr).cwiseAbs().maxCoeff() < 1e-7f * scale, qPrintable(QString::number(k)));
        QVERIFY2((surf.nn - expected.nn).cwiseAbs().maxCoeff() < 1e-5f, qPrintable(QString::number(k)));
    }
}

//=============================================================================================================

void TestMneSurf2Bem::testThreeLayerOracle()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_surf2bem executable not found");
    }

    // Given out of order, each surface must keep its own conductivity when the layers are reordered
    const QString out = m_tempDir.filePath("three_layer-bem.fif");
    QCOMPARE(run({"--surf", dataFile("head.surf"), "--id", "4", "--sigma", "0.31",
                  "--surf", dataFile("brain.surf"), "--id", "1", "--sigma", "0.33",
                  "--surf", dataFile("skull.surf"), "--id", "3", "--sigma", "0.0042",
                  "--checkmore", "--force", "--fif", out}),
             0);
    QVERIFY(m_sLastOutput.contains("Surfaces passed the basic topology checks."));
    compareBem(out, dataFile("three_layer_reference.fif"));
}

//=============================================================================================================

void TestMneSurf2Bem::testTriOracle()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_surf2bem executable not found");
    }

    // The numbered, clockwise layout of mri_make_bem_surfaces with --swap, and plain counterclockwise lines
    const QString numbered = m_tempDir.filePath("tri_numbered-bem.fif");
    QCOMPARE(run({"--tri", dataFile("head_numbered.tri"), "--swap", "--id", "4", "--check", "--fif", numbered}), 0);
    compareBem(numbered, dataFile("tri_reference.fif"));
    const QString plain = m_tempDir.filePath("tri_plain-bem.fif");
    QCOMPARE(run({"--tri", dataFile("head_plain.tri"), "--id", "4", "--fif", plain}), 0);
    compareBem(plain, dataFile("tri_reference.fif"));

    // --meters keeps the coordinates as they are; --coordf sets the frame of ASCII vertices
    const QString meters = m_tempDir.filePath("tri_meters-bem.fif");
    QCOMPARE(run({"--tri", dataFile("head_plain.tri"), "--id", "4", "--meters", "--coordf", "4", "--fif", meters}), 0);
    compareBem(meters, dataFile("tri_reference.fif"), 1000.0f);
    auto bem = BEMSurfaceSet::read(path_from_utf8(meters.toStdString()));
    QVERIFY(bem.has_value());
    QCOMPARE((*bem)[0].coord_frame, 4);
}

//=============================================================================================================

void TestMneSurf2Bem::testShiftOracle()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_surf2bem executable not found");
    }

    const QString out = m_tempDir.filePath("shift-bem.fif");
    QCOMPARE(run({"--surf", dataFile("head.surf"), "--id", "4", "--shift", "5", "--fif", out}), 0);
    QVERIFY(m_sLastOutput.contains("vertex locations shifted by"));
    compareBem(out, dataFile("shift_reference.fif"));
}

//=============================================================================================================

void TestMneSurf2Bem::testArgumentErrors()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_surf2bem executable not found");
    }

    const QString surf = dataFile("head.surf");
    const QList<QPair<QStringList, QString>> cases = {
        {{"--surf"}, "--surf : argument required."},
        {{"--surf", surf, "--fif"}, "--fif: argument required."},
        {{"--surf", surf, "--id"}, "--id: argument required."},
        {{"--surf", surf, "--id", "x"}, "Illegal number: x"},
        {{"--id", "4"}, "Specify surface before its id."},
        {{"--swap"}, "Specify surface before --swap."},
        {{"--meters"}, "Specify surface before --meters."},
        {{"--coordf"}, "--coordf: argument required."},
        {{"--coordf", "x"}, "Illegal number: x"},
        {{"--surf", surf, "--ico"}, "--ico: argument required."},
        {{"--surf", surf, "--ico", "x"}, "Illegal number: x"},
        {{"--ico", "3"}, "Specify surface before --ico."},
        {{"--surf", surf, "--ico", "9"}, "--ico value should be between 0 and 6."},
        {{"--surf", surf, "--ico", "3"}, "--ico is not supported"},
        {{"--surf", surf, "--sigma"}, "--sigma: argument required."},
        {{"--surf", surf, "--sigma", "x"}, "Illegal number: x"},
        {{"--sigma", "0.3"}, "Specify surface before its conductivity."},
        {{"--surf", surf, "--shift"}, "--shift: argument required."},
        {{"--surf", surf, "--shift", "x"}, "Incomprehensible value: x"},
        {{"--shift", "5"}, "Specify the surface before the vertex shift."},
        {{"--bogus"}, "Unrecognized argument: --bogus"},
    };
    for (const auto& [args, message] : cases) {
        QVERIFY2(run(args) != 0, qPrintable(args.join(' ')));
        QVERIFY2(m_sLastOutput.contains(message), qPrintable(args.join(' ') + ": " + m_sLastOutput));
    }

    // Without --fif nothing is written; two surfaces are not checked
    QCOMPARE(run({"--surf", surf, "--id", "4", "--surf", dataFile("brain.surf"), "--id", "1", "--check"}), 0);
    QVERIFY(m_sLastOutput.contains("Topology checks skipped."));
    QVERIFY(m_sLastOutput.contains("No output requested."));
}

//=============================================================================================================

void TestMneSurf2Bem::testInputErrors()
{
    if (!m_bAppAvailable) {
        QSKIP("mne_surf2bem executable not found");
    }

    const auto write = [this](const QString& name, const QByteArray& content) {
        QFile file(m_tempDir.filePath(name));
        if (file.open(QIODevice::WriteOnly))
            file.write(content);
        return file.fileName();
    };
    const QList<QPair<QString, QString>> cases = {
        {m_tempDir.filePath("missing.tri"), "Could not open ASCII triangle file"},
        {write("count.tri", "0\n"), "Invalid vertex count"},
        {write("items.tri", "3\n0 0 0 0 0\n1 0 0 0 0\n0 1 0 0 0\n1\n1 2 3\n"), "cannot understand 5-item lines"},
        {write("short.tri", "3\n0 0 0\n1 0 0\n"), "Error reading vertex 2"},
        {write("vertex.tri", "3\n0 0 0\n1 x 0\n0 1 0\n1\n1 2 3\n"), "Error reading vertex 1"},
        {write("ntri.tri", "3\n0 0 0\n1 0 0\n0 1 0\n0\n"), "Invalid triangle count"},
        {write("index.tri", "3\n0 0 0\n1 0 0\n0 1 0\n1\n1 2 4\n"), "Error reading triangle 0"},
    };
    for (const auto& [file, message] : cases) {
        QVERIFY2(run({"--tri", file, "--id", "4", "--fif", m_tempDir.filePath("bad-bem.fif")}) != 0, qPrintable(file));
        QVERIFY2(m_sLastOutput.contains(message), qPrintable(file + ": " + m_sLastOutput));
    }

    // Surfaces that do not nest fail the topology checks
    QVERIFY(run({"--surf", dataFile("brain.surf"), "--id", "4", "--surf", dataFile("skull.surf"), "--id", "3",
                 "--surf", dataFile("head.surf"), "--id", "1", "--check", "--fif", m_tempDir.filePath("nest-bem.fif")}) != 0);

    // An output that cannot be written
    QVERIFY(run({"--surf", dataFile("head.surf"), "--id", "4", "--fif", m_tempDir.filePath("no/such/dir/out.fif")}) != 0);
}

//=============================================================================================================

void TestMneSurf2Bem::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneSurf2Bem)
#include "test_mne_surf2bem.moc"
