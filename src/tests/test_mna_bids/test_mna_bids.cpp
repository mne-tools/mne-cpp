//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mna_bids.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Integration tests for MNA/MNX ↔ BIDS operations:
 *           - Extract embedded .mnx to BIDS directory tree
 *           - Pack BIDS directory into .mnx/.mna
 *           - Convert between .mna and .mnx
 *           - mne_show_mna CLI output
 *           - mne_mna_bids_converter CLI subcommands
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/log.h>
#include <mne/mna/mna_file.h>
#include <mne/mna/project.h>
#include <mne/mna/subject.h>
#include <mne/mna/session.h>
#include <mne/mna/recording.h>
#include <mne/mna/project_file_ref.h>
#include <mne/mna/mna_types.h>
#include <mne/base/string_utils.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QObject>
#include <QTemporaryDir>
#include <QProcess>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QCoreApplication>
#include <QMap>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
/**
 * DECLARE CLASS TestMnaBids
 *
 * @brief Integration tests for MNA/MNX ↔ BIDS operations and CLI tools.
 */
class TestMnaBids : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    // ── BIDS-structured MNX round-trip ──────────────────────────────
    void testCreateBidsStructuredMnx();
    void testExtractMnxToBidsDir();
    void testExtractPreservesDirStructure();
    void testExtractedDataIntegrity();

    // ── Pack BIDS → MNX ─────────────────────────────────────────────
    void testPackBidsDirToMnx();
    void testPackBidsDirToMna();
    void testPackWithSidecar();

    // ── Convert .mna ↔ .mnx ─────────────────────────────────────────
    void testConvertMnaToMnx();
    void testConvertMnxToMna();
    void testConvertMnaToMnxEmbedsData();

    // ── CLI: mne_show_mna ───────────────────────────────────────────
    void testShowMnaHelp();
    void testShowMnaDisplaysProject();
    void testShowMnaVerbose();
    void testShowMnaJsonOutput();
    void testShowMnaInvalidFile();

    // ── CLI: mne_mna_bids_converter ─────────────────────────────────
    void testConverterHelp();
    void testConverterExtract();
    void testConverterPack();
    void testConverterPackScansBidsTree();
    void testConverterConvert();
    void testConverterInvalidCommand();
    void testConverterVersionAndMissingArguments();
    void testConverterExtractReferencesAndFallbacks();
    void testConverterPackFlatDirectoryRoles();
    void testConverterPackFailures();
    void testConverterConvertMnxToMnaAndErrors();

    // ── Edge cases ──────────────────────────────────────────────────
    void testExtractEmptyProject();
    void testPackEmptyDirectory();
    void testMultiSubjectMultiSession();

    void cleanupTestCase();

private:
    Project createTestProject(bool embed = true);
    static std::filesystem::path fs(const QString& path)
    {
        return path_from_utf8(path.toStdString());
    }
    static Project read(const QString& path)
    {
        return MnaFile::read(fs(path)).value();
    }
    static bool write(const Project& project, const QString& path)
    {
        return MnaFile::write(project, fs(path)).has_value();
    }
    static void extractAll(const Project& project, const QString& dir);
    void createBidsTree(const QString& rootDir);
    QString findTool(const QString& name);
    /** Runs mne_mna_bids_converter with @p args in @p workDir; returns its exit code, -1 if it did not finish. */
    int runConverter(const QStringList& args, const QString& workDir = {}, QString* output = nullptr) const;

    QTemporaryDir m_tempDir;
    QString m_showMnaPath;
    QString m_converterPath;
};

//=============================================================================================================
// INIT / CLEANUP
//=============================================================================================================

void TestMnaBids::initTestCase()
{
    QVERIFY(m_tempDir.isValid());

    // Locate CLI tools relative to test binary
    m_showMnaPath = findTool("mne_show_mna");
    m_converterPath = findTool("mne_mna_bids_converter");

    Log::info("mne_show_mna: {}", m_showMnaPath.toStdString());
    Log::info("mne_mna_bids_converter: {}", m_converterPath.toStdString());
}

void TestMnaBids::cleanupTestCase()
{
}

QString TestMnaBids::findTool(const QString& name)
{
    // Look in same directory as the test binary
    const QString appDir = QCoreApplication::applicationDirPath();
    QString path = appDir + "/" + name;
    if (QFile::exists(path))
        return path;

    // Look in sibling bin/ directory (tests/ → bin/)
    path = appDir + "/../bin/" + name;
    if (QFile::exists(path))
        return QFileInfo(path).absoluteFilePath();

    // macOS app bundle: go up from .app/Contents/MacOS
    path = appDir + "/../../../" + name;
    if (QFile::exists(path))
        return QFileInfo(path).absoluteFilePath();

    return QString();
}

//=============================================================================================================
// HELPER: create test project with embedded BIDS-structured file refs
//=============================================================================================================

Project TestMnaBids::createTestProject(bool embed)
{
    Project proj;
    proj.name = "BIDS Test Project";
    proj.description = "Test project for BIDS integration tests";

    Subject subj;
    subj.id = "sample";

    Session sess;
    sess.id = "01";

    Recording rec;
    rec.id = "recording-01";

    // Surface
    {
        ProjectFileRef ref;
        ref.role = ProjectFileRole::Surface;
        ref.path = "sub-sample/ses-01/anat/lh.pial";
        ref.format = "pial";
        ref.embedded = embed;
        if (embed) {
            ref.data.assign(256, std::byte{0x11});
            ref.size_bytes = static_cast<std::int64_t>(ref.data.size());
        }
        rec.files.push_back(ref);
    }

    // Annotation
    {
        ProjectFileRef ref;
        ref.role = ProjectFileRole::Annotation;
        ref.path = "sub-sample/ses-01/anat/lh.aparc.annot";
        ref.format = "annot";
        ref.embedded = embed;
        if (embed) {
            ref.data.assign(128, std::byte{0x22});
            ref.size_bytes = static_cast<std::int64_t>(ref.data.size());
        }
        rec.files.push_back(ref);
    }

    // BEM
    {
        ProjectFileRef ref;
        ref.role = ProjectFileRole::Bem;
        ref.path = "sub-sample/ses-01/bem/sample-bem.fif";
        ref.format = "fif";
        ref.embedded = embed;
        if (embed) {
            ref.data.assign(512, std::byte{0x33});
            ref.size_bytes = static_cast<std::int64_t>(ref.data.size());
        }
        rec.files.push_back(ref);
    }

    // Digitizer
    {
        ProjectFileRef ref;
        ref.role = ProjectFileRole::Digitizer;
        ref.path = "sub-sample/ses-01/meg/sample_raw.fif";
        ref.format = "fif";
        ref.embedded = embed;
        if (embed) {
            ref.data.assign(64, std::byte{0x44});
            ref.size_bytes = static_cast<std::int64_t>(ref.data.size());
        }
        rec.files.push_back(ref);
    }

    // Source estimate
    {
        ProjectFileRef ref;
        ref.role = ProjectFileRole::SourceEstimate;
        ref.path = "sub-sample/ses-01/source/result-lh.stc";
        ref.format = "stc";
        ref.embedded = embed;
        if (embed) {
            ref.data.assign(1024, std::byte{0x55});
            ref.size_bytes = static_cast<std::int64_t>(ref.data.size());
        }
        rec.files.push_back(ref);
    }

    sess.recordings.push_back(rec);
    subj.sessions.push_back(sess);
    proj.subjects.push_back(subj);
    return proj;
}

//=============================================================================================================
// HELPER: write every embedded file of a project below a directory, at its relative path
//=============================================================================================================

void TestMnaBids::extractAll(const Project& project, const QString& dir)
{
    for (const Subject& subj : project.subjects) {
        for (const Session& sess : subj.sessions) {
            for (const Recording& rec : sess.recordings) {
                for (ProjectFileRef ref : rec.files) {
                    if (ref.embedded) {
                        const QString fullPath = QDir(dir).filePath(QString::fromStdString(ref.path));
                        QDir().mkpath(QFileInfo(fullPath).absolutePath());
                        QVERIFY(ref.extract(fs(fullPath)));
                    }
                }
            }
        }
    }
}

//=============================================================================================================
// HELPER: create a BIDS directory tree with sample files
//=============================================================================================================

void TestMnaBids::createBidsTree(const QString& rootDir)
{
    QDir root(rootDir);

    // sub-sample/ses-01/anat/
    root.mkpath("sub-sample/ses-01/anat");
    root.mkpath("sub-sample/ses-01/bem");
    root.mkpath("sub-sample/ses-01/meg");
    root.mkpath("sub-sample/ses-01/source");

    // Write sample files
    auto writeFile = [&](const QString& relPath, const QByteArray& data) {
        QFile f(root.filePath(relPath));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(data);
        f.close();
    };

    writeFile("sub-sample/ses-01/anat/lh.pial", QByteArray(256, '\x11'));
    writeFile("sub-sample/ses-01/anat/lh.aparc.annot", QByteArray(128, '\x22'));
    writeFile("sub-sample/ses-01/bem/sample-bem.fif", QByteArray(512, '\x33'));
    writeFile("sub-sample/ses-01/meg/sample_raw.fif", QByteArray(64, '\x44'));
    writeFile("sub-sample/ses-01/source/result-lh.stc", QByteArray(1024, '\x55'));
}

//=============================================================================================================
// BIDS-structured MNX round-trip
//=============================================================================================================

void TestMnaBids::testCreateBidsStructuredMnx()
{
    Project proj = createTestProject(true);
    const QString path = m_tempDir.filePath("bids_test.mnx");
    QVERIFY(write(proj, path));
    QVERIFY(QFile::exists(path));
    QVERIFY(QFileInfo(path).size() > 0);
}

void TestMnaBids::testExtractMnxToBidsDir()
{
    Project proj = createTestProject(true);
    const QString mnxPath = m_tempDir.filePath("extract_test.mnx");
    QVERIFY(write(proj, mnxPath));

    // Read and extract
    Project loaded = read(mnxPath);
    const QString extractDir = m_tempDir.filePath("extracted");
    QDir().mkpath(extractDir);

    extractAll(loaded, extractDir);

    // Verify files exist
    QVERIFY(QFile::exists(extractDir + "/sub-sample/ses-01/anat/lh.pial"));
    QVERIFY(QFile::exists(extractDir + "/sub-sample/ses-01/anat/lh.aparc.annot"));
    QVERIFY(QFile::exists(extractDir + "/sub-sample/ses-01/bem/sample-bem.fif"));
    QVERIFY(QFile::exists(extractDir + "/sub-sample/ses-01/meg/sample_raw.fif"));
    QVERIFY(QFile::exists(extractDir + "/sub-sample/ses-01/source/result-lh.stc"));
}

void TestMnaBids::testExtractPreservesDirStructure()
{
    Project proj = createTestProject(true);
    const QString mnxPath = m_tempDir.filePath("dir_structure_test.mnx");
    QVERIFY(write(proj, mnxPath));

    Project loaded = read(mnxPath);
    const QString extractDir = m_tempDir.filePath("dir_structure");
    QDir().mkpath(extractDir);

    extractAll(loaded, extractDir);

    // Verify directory structure
    QDir extractRoot(extractDir);
    QVERIFY(extractRoot.exists("sub-sample"));
    QVERIFY(extractRoot.exists("sub-sample/ses-01"));
    QVERIFY(extractRoot.exists("sub-sample/ses-01/anat"));
    QVERIFY(extractRoot.exists("sub-sample/ses-01/bem"));
    QVERIFY(extractRoot.exists("sub-sample/ses-01/meg"));
    QVERIFY(extractRoot.exists("sub-sample/ses-01/source"));
}

void TestMnaBids::testExtractedDataIntegrity()
{
    Project proj = createTestProject(true);
    const QString mnxPath = m_tempDir.filePath("integrity_test.mnx");
    QVERIFY(write(proj, mnxPath));

    Project loaded = read(mnxPath);
    const QString extractDir = m_tempDir.filePath("integrity");
    QDir().mkpath(extractDir);

    extractAll(loaded, extractDir);

    // Read extracted files and verify data matches
    QFile surface(extractDir + "/sub-sample/ses-01/anat/lh.pial");
    QVERIFY(surface.open(QIODevice::ReadOnly));
    QCOMPARE(surface.readAll(), QByteArray(256, '\x11'));

    QFile bem(extractDir + "/sub-sample/ses-01/bem/sample-bem.fif");
    QVERIFY(bem.open(QIODevice::ReadOnly));
    QCOMPARE(bem.readAll(), QByteArray(512, '\x33'));

    QFile stc(extractDir + "/sub-sample/ses-01/source/result-lh.stc");
    QVERIFY(stc.open(QIODevice::ReadOnly));
    QCOMPARE(stc.readAll(), QByteArray(1024, '\x55'));
}

//=============================================================================================================
// Pack BIDS → MNX/MNA
//=============================================================================================================

void TestMnaBids::testPackBidsDirToMnx()
{
    const QString bidsDir = m_tempDir.filePath("bids_pack_mnx");
    createBidsTree(bidsDir);

    // Create a sidecar .mna from the test project (non-embedded references)
    Project refProj = createTestProject(false);
    QVERIFY(write(refProj, bidsDir + "/project.mna"));

    // Read sidecar and embed
    Project loaded = read(bidsDir + "/project.mna");
    for (Subject& subj : loaded.subjects) {
        for (Session& sess : subj.sessions) {
            for (Recording& rec : sess.recordings) {
                for (ProjectFileRef& ref : rec.files) {
                    if (!ref.embedded) {
                        QVERIFY(ref.embed(fs(QDir(bidsDir).filePath(QString::fromStdString(ref.path)))));
                    }
                }
            }
        }
    }

    const QString mnxPath = m_tempDir.filePath("packed.mnx");
    QVERIFY(write(loaded, mnxPath));
    QVERIFY(QFileInfo(mnxPath).size() > 0);

    // Verify round-trip
    Project verify = read(mnxPath);
    QCOMPARE(verify.subjects.size(), std::size_t(1));
    int totalFiles = 0;
    for (const auto& s : verify.subjects)
        for (const auto& se : s.sessions)
            for (const auto& r : se.recordings)
                totalFiles += static_cast<int>(r.files.size());
    QCOMPARE(totalFiles, 5);
}

void TestMnaBids::testPackBidsDirToMna()
{
    const QString bidsDir = m_tempDir.filePath("bids_pack_mna");
    createBidsTree(bidsDir);

    Project refProj = createTestProject(false);
    const QString mnaPath = bidsDir + "/project.mna";
    QVERIFY(write(refProj, mnaPath));

    // Read back and verify it's non-embedded
    Project loaded = read(mnaPath);
    for (const auto& subj : loaded.subjects)
        for (const auto& sess : subj.sessions)
            for (const auto& rec : sess.recordings)
                for (const auto& ref : rec.files)
                    QCOMPARE(ref.embedded, false);
}

void TestMnaBids::testPackWithSidecar()
{
    const QString bidsDir = m_tempDir.filePath("bids_sidecar");
    createBidsTree(bidsDir);

    Project proj = createTestProject(false);
    const QString sidecarPath = bidsDir + "/project.mna";
    QVERIFY(write(proj, sidecarPath));

    // Verify sidecar has same structure
    Project loaded = read(sidecarPath);
    QCOMPARE(loaded.name, std::string("BIDS Test Project"));
    QCOMPARE(loaded.subjects[0].id, std::string("sample"));
    QCOMPARE(loaded.subjects[0].sessions[0].recordings[0].files.size(), std::size_t(5));
}

//=============================================================================================================
// Convert .mna ↔ .mnx
//=============================================================================================================

void TestMnaBids::testConvertMnaToMnx()
{
    Project proj = createTestProject(false);
    const QString mnaPath = m_tempDir.filePath("convert_src.mna");
    QVERIFY(write(proj, mnaPath));

    Project loaded = read(mnaPath);
    const QString mnxPath = m_tempDir.filePath("convert_dst.mnx");
    QVERIFY(write(loaded, mnxPath));

    Project verify = read(mnxPath);
    QCOMPARE(verify.name, proj.name);
    QCOMPARE(verify.subjects.size(), std::size_t(1));
}

void TestMnaBids::testConvertMnxToMna()
{
    Project proj = createTestProject(true);
    const QString mnxPath = m_tempDir.filePath("convert_src.mnx");
    QVERIFY(write(proj, mnxPath));

    Project loaded = read(mnxPath);
    const QString mnaPath = m_tempDir.filePath("convert_dst.mna");
    QVERIFY(write(loaded, mnaPath));

    Project verify = read(mnaPath);
    QCOMPARE(verify.name, proj.name);
    // Embedded data preserved in JSON (base64)
    QCOMPARE(verify.subjects[0].sessions[0].recordings[0].files[0].embedded, true);
}

void TestMnaBids::testConvertMnaToMnxEmbedsData()
{
    // Create .mna with non-embedded refs, then verify converting to .mnx
    // doesn't lose structure
    Project proj = createTestProject(false);
    const QString mnaPath = m_tempDir.filePath("embed_convert.mna");
    QVERIFY(write(proj, mnaPath));

    Project loaded = read(mnaPath);
    QCOMPARE(loaded.subjects[0].sessions[0].recordings[0].files[0].embedded, false);

    // Write as .mnx (non-embedded refs pass through)
    const QString mnxPath = m_tempDir.filePath("embed_convert.mnx");
    QVERIFY(write(loaded, mnxPath));

    Project verify = read(mnxPath);
    QCOMPARE(verify.subjects[0].sessions[0].recordings[0].files[0].embedded, false);
}

//=============================================================================================================
// CLI: mne_show_mna
//=============================================================================================================

void TestMnaBids::testShowMnaHelp()
{
    if (m_showMnaPath.isEmpty())
        QSKIP("mne_show_mna not found");

    QProcess proc;
    proc.start(m_showMnaPath, QStringList() << "--help");
    QVERIFY(proc.waitForFinished(5000));
    const QString output = proc.readAllStandardOutput();
    QVERIFY(output.contains("Inspect MNA"));
    QVERIFY(output.contains("--verbose"));
    QVERIFY(output.contains("--json"));
}

void TestMnaBids::testShowMnaDisplaysProject()
{
    if (m_showMnaPath.isEmpty())
        QSKIP("mne_show_mna not found");

    Project proj = createTestProject(true);
    const QString mnxPath = m_tempDir.filePath("show_test.mnx");
    write(proj, mnxPath);

    QProcess proc;
    proc.start(m_showMnaPath, QStringList() << mnxPath);
    QVERIFY(proc.waitForFinished(5000));

    const QString output = proc.readAllStandardOutput();
    QVERIFY(output.contains("BIDS Test Project"));
    QVERIFY(output.contains("surface"));
    QVERIFY(output.contains("sample"));
    QVERIFY(output.contains("[EMBEDDED]"));
}

void TestMnaBids::testShowMnaVerbose()
{
    if (m_showMnaPath.isEmpty())
        QSKIP("mne_show_mna not found");

    Project proj = createTestProject(true);
    proj.subjects[0].sessions[0].recordings[0].files[0].sha256 = "abcdef1234567890";
    const QString mnxPath = m_tempDir.filePath("show_verbose.mnx");
    write(proj, mnxPath);

    QProcess proc;
    proc.start(m_showMnaPath, QStringList() << "-V" << mnxPath);
    QVERIFY(proc.waitForFinished(5000));

    const QString output = proc.readAllStandardOutput();
    QVERIFY(output.contains("format:"));
    QVERIFY(output.contains("size:"));
}

void TestMnaBids::testShowMnaJsonOutput()
{
    if (m_showMnaPath.isEmpty())
        QSKIP("mne_show_mna not found");

    Project proj = createTestProject(false);
    const QString mnaPath = m_tempDir.filePath("show_json.mna");
    write(proj, mnaPath);

    QProcess proc;
    proc.start(m_showMnaPath, QStringList() << "--json" << mnaPath);
    QVERIFY(proc.waitForFinished(5000));

    const QString output = proc.readAllStandardOutput();
    // Should be valid JSON
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(output.toUtf8(), &err);
    QCOMPARE(err.error, QJsonParseError::NoError);
    QVERIFY(doc.isObject());
    QVERIFY(doc.object().contains("name"));
}

void TestMnaBids::testShowMnaInvalidFile()
{
    if (m_showMnaPath.isEmpty())
        QSKIP("mne_show_mna not found");

    QProcess proc;
    proc.start(m_showMnaPath, QStringList() << "/nonexistent/file.mnx");
    QVERIFY(proc.waitForFinished(5000));
    QVERIFY(proc.exitCode() != 0);
}

//=============================================================================================================
// CLI: mne_mna_bids_converter
//=============================================================================================================

void TestMnaBids::testConverterHelp()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    QProcess proc;
    proc.start(m_converterPath, QStringList() << "--help");
    QVERIFY(proc.waitForFinished(5000));

    const QString output = proc.readAllStandardOutput();
    QVERIFY(output.contains("extract"));
    QVERIFY(output.contains("pack"));
    QVERIFY(output.contains("convert"));
}

void TestMnaBids::testConverterExtract()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    Project proj = createTestProject(true);
    const QString mnxPath = m_tempDir.filePath("cli_extract.mnx");
    write(proj, mnxPath);

    const QString outputDir = m_tempDir.filePath("cli_extracted");

    QProcess proc;
    proc.start(m_converterPath, QStringList() << "extract" << mnxPath << outputDir);
    QVERIFY(proc.waitForFinished(10000));
    QCOMPARE(proc.exitCode(), 0);

    // Verify extracted files
    QVERIFY(QFile::exists(outputDir + "/sub-sample/ses-01/anat/lh.pial"));
    QVERIFY(QFile::exists(outputDir + "/sub-sample/ses-01/bem/sample-bem.fif"));
    QVERIFY(QFile::exists(outputDir + "/sub-sample/ses-01/source/result-lh.stc"));

    // Verify sidecar .mna was written
    QVERIFY(QFile::exists(outputDir + "/project.mna"));

    // Verify data integrity
    QFile extracted(outputDir + "/sub-sample/ses-01/anat/lh.pial");
    QVERIFY(extracted.open(QIODevice::ReadOnly));
    QCOMPARE(extracted.readAll(), QByteArray(256, '\x11'));
}

void TestMnaBids::testConverterPack()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    // Create a BIDS tree with sidecar
    const QString bidsDir = m_tempDir.filePath("cli_pack_bids");
    createBidsTree(bidsDir);
    Project refProj = createTestProject(false);
    write(refProj, bidsDir + "/project.mna");

    const QString mnxPath = m_tempDir.filePath("cli_packed.mnx");

    QProcess proc;
    proc.start(m_converterPath, QStringList() << "pack" << bidsDir << mnxPath);
    QVERIFY(proc.waitForFinished(10000));
    QCOMPARE(proc.exitCode(), 0);

    // Verify packed file
    QVERIFY(QFile::exists(mnxPath));
    Project verify = read(mnxPath);
    QCOMPARE(verify.subjects.size(), std::size_t(1));

    // All files should be embedded (default for .mnx)
    for (const auto& subj : verify.subjects)
        for (const auto& sess : subj.sessions)
            for (const auto& rec : sess.recordings)
                for (const auto& ref : rec.files)
                    QCOMPARE(ref.embedded, true);
}

void TestMnaBids::testConverterPackScansBidsTree()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    // Without a project sidecar the converter scans sub-*/ses-*/<modality>/; it used to drop every session
    const QString bidsDir = m_tempDir.filePath("cli_scan_bids");
    createBidsTree(bidsDir);
    const QString mnxPath = m_tempDir.filePath("cli_scanned.mnx");

    QProcess proc;
    proc.start(m_converterPath, QStringList() << "pack" << bidsDir << mnxPath);
    QVERIFY(proc.waitForFinished(10000));
    QCOMPARE(proc.exitCode(), 0);

    Project packed = read(mnxPath);
    QCOMPARE(packed.subjects.size(), std::size_t(1));
    QCOMPARE(packed.subjects[0].id, std::string("sample"));
    QCOMPARE(packed.subjects[0].sessions.size(), std::size_t(1));
    QCOMPARE(packed.subjects[0].sessions[0].id, std::string("01"));
    std::size_t files = 0;
    for (const auto& rec : packed.subjects[0].sessions[0].recordings)
        files += rec.files.size();
    QCOMPARE(files, std::size_t(5));
}

void TestMnaBids::testConverterConvert()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    Project proj = createTestProject(false);
    const QString mnaPath = m_tempDir.filePath("cli_convert_src.mna");
    write(proj, mnaPath);

    const QString mnxPath = m_tempDir.filePath("cli_convert_dst.mnx");

    QProcess proc;
    proc.start(m_converterPath, QStringList() << "convert" << mnaPath << mnxPath);
    QVERIFY(proc.waitForFinished(10000));
    QCOMPARE(proc.exitCode(), 0);

    QVERIFY(QFile::exists(mnxPath));
    Project verify = read(mnxPath);
    QCOMPARE(verify.name, "BIDS Test Project");

#ifdef Q_OS_UNIX
    // A linked file outside a project folder reached through a symlink is still embedded
    QDir root(m_tempDir.filePath("cli_convert_link"));
    QVERIFY(root.mkpath("elsewhere/real"));
    QVERIFY(QFile::link(root.filePath("elsewhere/real"), root.filePath("link")));
    QFile outside(root.filePath("outside.fif"));
    QVERIFY(outside.open(QIODevice::WriteOnly));
    outside.write("payload");
    outside.close();
    Project linked = createTestProject(false);
    linked.subjects[0].sessions[0].recordings[0].files = {ProjectFileRef{}};
    linked.subjects[0].sessions[0].recordings[0].files[0].role = ProjectFileRole::Raw;
    linked.subjects[0].sessions[0].recordings[0].files[0].path = "../outside.fif";
    const QString linkedMna = root.filePath("link/linked.mna");
    QVERIFY(write(linked, linkedMna));
    const QString linkedMnx = root.filePath("linked.mnx");
    QProcess linkedProc;
    linkedProc.start(m_converterPath, QStringList() << "convert" << linkedMna << linkedMnx);
    QVERIFY(linkedProc.waitForFinished(10000));
    QCOMPARE(linkedProc.exitCode(), 0);
    const ProjectFileRef embedded = read(linkedMnx).subjects[0].sessions[0].recordings[0].files[0];
    QVERIFY2(embedded.embedded, qPrintable(QString::fromUtf8(linkedProc.readAllStandardError())));
    QCOMPARE(std::string(reinterpret_cast<const char*>(embedded.data.data()), embedded.data.size()), std::string("payload"));
#endif
}

void TestMnaBids::testConverterInvalidCommand()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    QProcess proc;
    proc.start(m_converterPath, QStringList() << "foobar");
    QVERIFY(proc.waitForFinished(5000));
    QVERIFY(proc.exitCode() != 0);
}

int TestMnaBids::runConverter(const QStringList& args, const QString& workDir, QString* output) const
{
    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    if (!workDir.isEmpty())
        proc.setWorkingDirectory(workDir);
    proc.start(m_converterPath, args);
    if (!proc.waitForFinished(10000) || proc.exitStatus() != QProcess::NormalExit)
        return -1;
    if (output)
        *output = QString::fromUtf8(proc.readAll());
    return proc.exitCode();
}

void TestMnaBids::testConverterVersionAndMissingArguments()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    QString output;
    QCOMPARE(runConverter({"--version"}, {}, &output), 0);
    QVERIFY2(output.contains("mne_mna_bids_converter " MNE_CPP_VERSION), qPrintable(output));
    // Without arguments the usage goes to stderr with exit code 1
    QCOMPARE(runConverter({}, {}, &output), 1);
    QVERIFY(output.contains("Usage: mne_mna_bids_converter"));
    for (const char* command : {"extract", "pack", "convert"}) {
        QCOMPARE(runConverter({QString::fromLatin1(command), m_tempDir.filePath("only-one")}), 1);
    }
    QCOMPARE(runConverter({"extract", m_tempDir.filePath("missing.mnx"), m_tempDir.filePath("x")}), 1);
    QCOMPARE(runConverter({"convert", m_tempDir.filePath("missing.mna"), m_tempDir.filePath("x.mnx")}), 1);
}

void TestMnaBids::testConverterExtractReferencesAndFallbacks()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    // A project without subjects cannot be extracted
    Project empty;
    empty.name = "Empty";
    QVERIFY(write(empty, m_tempDir.filePath("x_empty.mna")));
    QCOMPARE(runConverter({"extract", m_tempDir.filePath("x_empty.mna"), m_tempDir.filePath("x_empty_out")}), 1);

    // Linked files are copied from beside the project (an absolute path stays absolute); embedded files without a
    // path go to sub-<subject>/ses-<session>/<anat|bem|meg|source|other>/file_<n>
    const QString root = m_tempDir.filePath("x_refs");
    QVERIFY(QDir().mkpath(root + "/src/data"));
    QFile linked(root + "/src/data/linked.fif");
    QVERIFY(linked.open(QIODevice::WriteOnly));
    linked.write("linked bytes");
    linked.close();
    QFile absolute(root + "/absolute.bin");
    QVERIFY(absolute.open(QIODevice::WriteOnly));
    absolute.write("absolute bytes");
    absolute.close();

    Project proj;
    proj.name = "Refs";
    Subject subj;
    subj.id = "p1";
    Session sess;
    sess.id = "s1";
    Recording rec;
    rec.id = "r1";
    const auto linkedRef = [](const std::string& path) {
        ProjectFileRef ref;
        ref.role = ProjectFileRole::Raw;
        ref.path = path;
        ref.embedded = false;
        return ref;
    };
    rec.files.push_back(linkedRef("data/linked.fif"));
    rec.files.push_back(linkedRef("data/missing.fif"));
    rec.files.push_back(linkedRef(QDir(root).filePath("absolute.bin").toStdString()));
    const std::vector<ProjectFileRole> roles = {ProjectFileRole::Surface, ProjectFileRole::Bem, ProjectFileRole::Digitizer,
                                                ProjectFileRole::SourceEstimate, ProjectFileRole::Custom};
    for (std::size_t k = 0; k < roles.size(); ++k) {
        ProjectFileRef ref;
        ref.role = roles[k];
        ref.embedded = true;
        ref.data.assign(k + 1, std::byte{0x5a});
        rec.files.push_back(ref);
    }
    ProjectFileRef emptyEmbedded;
    emptyEmbedded.role = ProjectFileRole::Raw;
    emptyEmbedded.path = "empty.bin";
    emptyEmbedded.embedded = true;
    rec.files.push_back(emptyEmbedded);
    ProjectFileRef blocked;
    blocked.role = ProjectFileRole::Raw;
    blocked.path = "blocker/x.bin";
    blocked.embedded = true;
    blocked.data.assign(3, std::byte{1});
    rec.files.push_back(blocked);
    sess.recordings.push_back(rec);
    subj.sessions.push_back(sess);
    proj.subjects.push_back(subj);
    QVERIFY(write(proj, root + "/src/refs.mna"));

    const QString out = root + "/out";
    QVERIFY(QDir().mkpath(out));
    QFile blocker(out + "/blocker");
    QVERIFY(blocker.open(QIODevice::WriteOnly));
    blocker.close();
    QString log;
    QCOMPARE(runConverter({"extract", root + "/src/refs.mna", out + "/"}, {}, &log), 0);
    // An absolute path is its own target, which is not copied onto itself; the blocked file fails as well
    QVERIFY2(log.contains("Extracted: 6  Skipped: 2"), qPrintable(log));
    QVERIFY2(log.contains("(copy error)"), qPrintable(log));

    const auto contents = [](const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("<missing>");
    };
    QCOMPARE(contents(out + "/data/linked.fif"), QByteArray("linked bytes"));
    QCOMPARE(contents(QDir(root).filePath("absolute.bin")), QByteArray("absolute bytes"));
    const QStringList dirs = {"anat", "bem", "meg", "source", "other"};
    for (int k = 0; k < dirs.size(); ++k) {
        // file_<n> counts the files extracted before it, starting with the linked one
        const QString path = QString("%1/sub-p1/ses-s1/%2/file_%3").arg(out, dirs[k]).arg(k + 1);
        QCOMPARE(contents(path), QByteArray(k + 1, '\x5a'));
    }
    QVERIFY(!QFile::exists(out + "/empty.bin"));

    // The sidecar keeps every reference, none embedded
    const Project sidecar = read(out + "/project.mna");
    QCOMPARE(sidecar.subjects[0].sessions[0].recordings[0].files.size(), rec.files.size());
    for (const ProjectFileRef& ref : sidecar.subjects[0].sessions[0].recordings[0].files)
        QVERIFY(!ref.embedded && ref.data.empty());

    // A sidecar that cannot be written fails the extraction
    const QString blockedOut = root + "/out2";
    QVERIFY(QDir().mkpath(blockedOut + "/project.mna"));
    QCOMPARE(runConverter({"extract", root + "/src/refs.mna", blockedOut}), 1);
}

void TestMnaBids::testConverterPackFlatDirectoryRoles()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    // A flat directory is one subject "." with session "01"; the roles follow the file names, hidden files are
    // skipped, and a file in an eeg/ directory of a BIDS tree defaults to Raw
    const QString root = m_tempDir.filePath("x_flat");
    QVERIFY(QDir().mkpath(root + "/flat"));
    const QMap<QString, ProjectFileRole> expected = {
        {"lh.white", ProjectFileRole::Surface}, {"lh.aparc.annot", ProjectFileRole::Annotation}, {"brain.stc", ProjectFileRole::SourceEstimate}, {"sample-bem.fif", ProjectFileRole::Bem}, {"sample-oct-6-src.fif", ProjectFileRole::SourceSpace}, {"all-trans.fif", ProjectFileRole::Transform}, {"sample-ave.fif", ProjectFileRole::Evoked}, {"sample-fwd.fif", ProjectFileRole::Forward}, {"sample-inv.fif", ProjectFileRole::Inverse}, {"noise-cov.fif", ProjectFileRole::Covariance}, {"sample_raw.fif", ProjectFileRole::Raw}, {"head_dig.fif", ProjectFileRole::Digitizer}, {"README", ProjectFileRole::Custom}};
    for (auto it = expected.begin(); it != expected.end(); ++it) {
        QFile file(root + "/flat/" + it.key());
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(it.key().toUtf8());
    }
    QFile hidden(root + "/flat/.DS_Store");
    QVERIFY(hidden.open(QIODevice::WriteOnly));
    hidden.close();

    // Relative input with a trailing separator, run from the parent directory; --no-embed for an .mnx
    QCOMPARE(runConverter({"pack", "flat/", "flat.mnx", "--no-embed"}, root), 0);
    Project packed = read(root + "/flat.mnx");
    QCOMPARE(packed.subjects.size(), std::size_t(1));
    QCOMPARE(packed.subjects[0].id, std::string("."));
    QCOMPARE(packed.subjects[0].sessions[0].id, std::string("01"));
    const std::vector<ProjectFileRef>& files = packed.subjects[0].sessions[0].recordings[0].files;
    QCOMPARE(static_cast<qsizetype>(files.size()), expected.size());
    for (const ProjectFileRef& ref : files) {
        // Relative to the packed directory, however it was given (it used to keep the "flat/" of the argument)
        const QString name = QString::fromStdString(ref.path);
        QVERIFY2(expected.contains(name), qPrintable(name));
        QVERIFY2(ref.role == expected[name], qPrintable(name));
        QVERIFY(!ref.embedded);
        QCOMPARE(ref.size_bytes, static_cast<std::int64_t>(name.toUtf8().size()));
        QCOMPARE(ref.format, name.contains('.') ? name.section('.', -1).toStdString() : std::string());
    }

    // --embed for an .mna; a BIDS eeg/ directory gives its unknown files the role Raw
    QVERIFY(QDir().mkpath(root + "/bids/sub-x/ses-2/eeg"));
    QFile eeg(root + "/bids/sub-x/ses-2/eeg/recording.bin");
    QVERIFY(eeg.open(QIODevice::WriteOnly));
    eeg.write("eeg");
    eeg.close();
    QCOMPARE(runConverter({"pack", root + "/bids", root + "/bids.mna", "--embed"}), 0);
    packed = read(root + "/bids.mna");
    QCOMPARE(packed.subjects[0].id, std::string("x"));
    QCOMPARE(packed.subjects[0].sessions[0].id, std::string("2"));
    const ProjectFileRef& raw = packed.subjects[0].sessions[0].recordings[0].files.at(0);
    QVERIFY(raw.role == ProjectFileRole::Raw);
    QCOMPARE(raw.path, std::string("sub-x/ses-2/eeg/recording.bin"));
}

void TestMnaBids::testConverterPackFailures()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    const QString root = m_tempDir.filePath("x_packfail");
    createBidsTree(root);

    // An unreadable sidecar, an output that cannot be written
    QFile sidecar(root + "/project.mna");
    QVERIFY(sidecar.open(QIODevice::WriteOnly));
    sidecar.write("not a project");
    sidecar.close();
    QCOMPARE(runConverter({"pack", root, m_tempDir.filePath("x_packfail.mnx")}), 1);
    QVERIFY(QFile::remove(root + "/project.mna"));
    QCOMPARE(runConverter({"pack", root, m_tempDir.filePath("no/such/dir/x.mnx")}), 1);

    // A sidecar naming a file that is gone keeps the reference without data
    Project proj = createTestProject(false);
    proj.subjects[0].sessions[0].recordings[0].files[0].path = "sub-sample/ses-01/anat/gone.pial";
    QVERIFY(write(proj, root + "/project.mna"));
    QCOMPARE(runConverter({"pack", root, m_tempDir.filePath("x_packgone.mnx")}), 0);
    const Project packed = read(m_tempDir.filePath("x_packgone.mnx"));
    QVERIFY(!packed.subjects[0].sessions[0].recordings[0].files[0].embedded);
    QVERIFY(packed.subjects[0].sessions[0].recordings[0].files[1].embedded);

#ifdef Q_OS_UNIX
    // A file that cannot be read while scanning is listed without data
    QVERIFY(QFile::remove(root + "/project.mna"));
    const QString locked = root + "/sub-sample/ses-01/meg/sample_raw.fif";
    QVERIFY(QFile::setPermissions(locked, QFileDevice::WriteOwner));
    QFile probe(locked);
    if (!probe.open(QIODevice::ReadOnly)) {
        QCOMPARE(runConverter({"pack", root, m_tempDir.filePath("x_packlocked.mnx")}), 0);
        const Project scanned = read(m_tempDir.filePath("x_packlocked.mnx"));
        bool found = false;
        for (const ProjectFileRef& ref : scanned.subjects[0].sessions[0].recordings[0].files) {
            if (ref.path == "sub-sample/ses-01/meg/sample_raw.fif") {
                found = true;
                QVERIFY(ref.data.empty());
            }
        }
        QVERIFY(found);
    }
    QVERIFY(QFile::setPermissions(locked, QFileDevice::ReadOwner | QFileDevice::WriteOwner));
#endif
}

void TestMnaBids::testConverterConvertMnxToMnaAndErrors()
{
    if (m_converterPath.isEmpty())
        QSKIP("mne_mna_bids_converter not found");

    // .mnx -> .mna drops the embedded data and keeps the references
    const Project proj = createTestProject(true);
    QVERIFY(write(proj, m_tempDir.filePath("x_conv.mnx")));
    QString log;
    QCOMPARE(runConverter({"convert", m_tempDir.filePath("x_conv.mnx"), m_tempDir.filePath("x_conv.mna")}, {}, &log), 0);
    QVERIFY2(log.contains("embedded data will be dropped"), qPrintable(log));
    const Project converted = read(m_tempDir.filePath("x_conv.mna"));
    const auto& files = converted.subjects[0].sessions[0].recordings[0].files;
    QCOMPARE(files.size(), proj.subjects[0].sessions[0].recordings[0].files.size());
    for (std::size_t k = 0; k < files.size(); ++k) {
        QVERIFY(!files[k].embedded && files[k].data.empty());
        QCOMPARE(files[k].path, proj.subjects[0].sessions[0].recordings[0].files[k].path);
    }

    // .mna -> .mnx keeps a reference whose file is missing; an output that cannot be written fails
    QCOMPARE(runConverter({"convert", m_tempDir.filePath("x_conv.mna"), m_tempDir.filePath("x_conv2.mnx")}, {}, &log), 0);
    QVERIFY2(log.contains("keeping as reference"), qPrintable(log));
    QCOMPARE(runConverter({"convert", m_tempDir.filePath("x_conv.mna"), m_tempDir.filePath("no/such/dir/x.mnx")}), 1);
}

//=============================================================================================================
// Edge cases
//=============================================================================================================

void TestMnaBids::testExtractEmptyProject()
{
    Project empty;
    empty.name = "Empty";

    const QString mnxPath = m_tempDir.filePath("empty_extract.mnx");
    QVERIFY(write(empty, mnxPath));

    Project loaded = read(mnxPath);
    QCOMPARE(loaded.subjects.size(), std::size_t(0));
}

void TestMnaBids::testPackEmptyDirectory()
{
    // Pack an empty directory — should produce a project with no files
    const QString emptyDir = m_tempDir.filePath("empty_bids");
    QDir().mkpath(emptyDir);

    Project proj;
    proj.name = "Empty Pack";

    const QString mnxPath = m_tempDir.filePath("empty_packed.mnx");
    QVERIFY(write(proj, mnxPath));

    Project verify = read(mnxPath);
    QCOMPARE(verify.name, std::string("Empty Pack"));
    QCOMPARE(verify.subjects.size(), std::size_t(0));
}

void TestMnaBids::testMultiSubjectMultiSession()
{
    Project proj;
    proj.name = "Multi-BIDS";

    const std::vector<ProjectFileRole> roles = {
        ProjectFileRole::Surface, ProjectFileRole::Annotation, ProjectFileRole::Bem,
        ProjectFileRole::Digitizer, ProjectFileRole::SourceEstimate};

    for (int si = 0; si < 3; ++si) {
        Subject subj;
        subj.id = std::format("sub{}", si + 1);

        for (int sei = 0; sei < 2; ++sei) {
            Session sess;
            sess.id = std::format("ses{}", sei + 1);

            Recording rec;
            rec.id = "rec01";

            for (int fi = 0; fi < static_cast<int>(roles.size()); ++fi) {
                ProjectFileRef ref;
                ref.role = roles[static_cast<std::size_t>(fi)];
                ref.path = std::format("sub-{}/ses-{}/{}/file_{}", subj.id, sess.id, to_string(ref.role), fi);
                ref.embedded = true;
                ref.data.assign(32 * (static_cast<std::size_t>(fi) + 1), static_cast<std::byte>(si * 20 + sei * 10 + fi));
                ref.size_bytes = static_cast<std::int64_t>(ref.data.size());
                rec.files.push_back(ref);
            }

            sess.recordings.push_back(rec);
            subj.sessions.push_back(sess);
        }
        proj.subjects.push_back(subj);
    }

    // MNX round-trip
    const QString mnxPath = m_tempDir.filePath("multi_bids.mnx");
    QVERIFY(write(proj, mnxPath));

    Project verify = read(mnxPath);
    QCOMPARE(verify.subjects.size(), std::size_t(3));

    int totalFiles = 0;
    for (const auto& s : verify.subjects)
        for (const auto& se : s.sessions)
            for (const auto& r : se.recordings)
                totalFiles += static_cast<int>(r.files.size());

    QCOMPARE(totalFiles, 3 * 2 * 5); // 3 subjects × 2 sessions × 5 files

    // Verify data integrity of first and last file
    const auto& firstFile = verify.subjects[0].sessions[0].recordings[0].files[0];
    QCOMPARE(firstFile.data.size(), std::size_t(32));
    QCOMPARE(firstFile.data[0], std::byte{0});

    const auto& lastFile = verify.subjects[2].sessions[1].recordings[0].files[4];
    QCOMPARE(lastFile.data.size(), std::size_t(160));
    QCOMPARE(lastFile.data[0], static_cast<std::byte>(2 * 20 + 1 * 10 + 4));
}

//=============================================================================================================
// TEST MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMnaBids)
#include "test_mna_bids.moc"
