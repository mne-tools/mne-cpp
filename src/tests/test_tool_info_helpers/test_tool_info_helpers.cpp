//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_tool_info_helpers.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Tests for info tool helper functions (coordinate frames, tag names, transforms) and runs of mne_list_bem.
 *
 *           mne_list_bem lists the BEM of data/two_layer-bem.fif (make_list_bem_oracle.py); its output is compared
 *           with the surfaces mne.read_bem_surfaces reads from that file, in the formats of MNE-C mne_list_bem.
 *           Reference values are generated with MNE-Python 1.11 by data/make_list_bem_oracle.py.
 */

//=============================================================================================================
// Include tool sources
//=============================================================================================================

// --- mne_list_source_space ---
#define main _list_src_main_unused
#include "../../tools/info/mne_list_source_space/main.cpp"
#undef main

// --- mne_compare_fif_files ---
#define main _compare_fif_main_unused
#include "../../tools/info/mne_compare_fif_files/main.cpp"
#undef main

// --- mne_collect_transforms ---
#define main _collect_trans_main_unused
#include "../../tools/info/mne_collect_transforms/main.cpp"
#undef main

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>

//=============================================================================================================

class TestToolInfoHelpers : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    // --- coordFrameName tests ---
    void testCoordFrameMRI();
    void testCoordFrameHead();
    void testCoordFrameDevice();
    void testCoordFrameUnknown();
    void testCoordFrameOther();

    // --- spaceTypeName tests ---
    void testSpaceTypeSurface();
    void testSpaceTypeVolume();
    void testSpaceTypeDiscrete();
    void testSpaceTypeUnknown();

    // --- tagName tests ---
    void testTagNameFileId();
    void testTagNameDirPointer();
    void testTagNameDir();
    void testTagNameBlockId();
    void testTagNameBlockStart();
    void testTagNameBlockEnd();
    void testTagNameFreeList();
    void testTagNameNChan();
    void testTagNameSFreq();
    void testTagNameChInfo();
    void testTagNameMeasDate();
    void testTagNameCoordTrans();
    void testTagNameNave();
    void testTagNameFirstSample();
    void testTagNameLastSample();
    void testTagNameComment();
    void testTagNameUnknown();

    // --- printTransform tests ---
    void testPrintTransformIdentity();
    void testPrintTransformDoesNotCrash();

    // --- mne_list_bem against mne.read_bem_surfaces ---
    void testListBemVertexList();
    void testListBemGdipoliAndXfit();
    void testListBemOldFormat();
    void testListBemErrors();

    void cleanupTestCase();

private:
    /** Runs mne_list_bem of the build with @p args; returns its exit code, -1 if it did not finish. */
    int runListBem(const QStringList& args) const;
    /** @return The whitespace-separated fields of the lines of the file @p path. */
    static QList<QStringList> readFields(const QString& path);
    /** Compares a vertex block of mne_list_bem, numbered or not, with the vertices @p rr (m) times @p scale. */
    static void compareVertices(const QList<QStringList>& lines, int first, const QJsonArray& rr, double scale, bool numbered, double tolerance);

    QString m_sResourcePath;
    QString m_binDir;
    QJsonObject m_bemOracle;
    QTemporaryDir m_tmpDir;
};

//=============================================================================================================

void TestToolInfoHelpers::initTestCase()
{
    QString binDir = QCoreApplication::applicationDirPath();
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
    m_binDir = binDir + "/../bin";
    QVERIFY(m_tmpDir.isValid());

    QFile oracle(QStringLiteral(TOOL_DATA_DIR "/list_bem_oracle.json"));
    QVERIFY(oracle.open(QIODevice::ReadOnly));
    m_bemOracle = QJsonDocument::fromJson(oracle.readAll()).object();
    QVERIFY(!m_bemOracle.isEmpty());
}

//=============================================================================================================
// coordFrameName tests
//=============================================================================================================

void TestToolInfoHelpers::testCoordFrameMRI()
{
    QCOMPARE(QString(coordFrameName(FIFFV_COORD_MRI)), QString("MRI (surface RAS)"));
}

void TestToolInfoHelpers::testCoordFrameHead()
{
    QCOMPARE(QString(coordFrameName(FIFFV_COORD_HEAD)), QString("Head"));
}

void TestToolInfoHelpers::testCoordFrameDevice()
{
    QCOMPARE(QString(coordFrameName(FIFFV_COORD_DEVICE)), QString("Device"));
}

void TestToolInfoHelpers::testCoordFrameUnknown()
{
    QCOMPARE(QString(coordFrameName(FIFFV_COORD_UNKNOWN)), QString("Unknown"));
}

void TestToolInfoHelpers::testCoordFrameOther()
{
    QCOMPARE(QString(coordFrameName(12345)), QString("Other"));
}

//=============================================================================================================
// spaceTypeName tests
//=============================================================================================================

void TestToolInfoHelpers::testSpaceTypeSurface()
{
    QCOMPARE(QString(spaceTypeName(FIFFV_MNE_SPACE_SURFACE)), QString("Surface"));
}

void TestToolInfoHelpers::testSpaceTypeVolume()
{
    QCOMPARE(QString(spaceTypeName(FIFFV_MNE_SPACE_VOLUME)), QString("Volume"));
}

void TestToolInfoHelpers::testSpaceTypeDiscrete()
{
    QCOMPARE(QString(spaceTypeName(FIFFV_MNE_SPACE_DISCRETE)), QString("Discrete"));
}

void TestToolInfoHelpers::testSpaceTypeUnknown()
{
    QCOMPARE(QString(spaceTypeName(99999)), QString("Unknown"));
}

//=============================================================================================================
// tagName tests
//=============================================================================================================

void TestToolInfoHelpers::testTagNameFileId()
{
    QCOMPARE(tagName(FIFF_FILE_ID), QString("FILE_ID"));
}

void TestToolInfoHelpers::testTagNameDirPointer()
{
    QCOMPARE(tagName(FIFF_DIR_POINTER), QString("DIR_POINTER"));
}

void TestToolInfoHelpers::testTagNameDir()
{
    QCOMPARE(tagName(FIFF_DIR), QString("DIR"));
}

void TestToolInfoHelpers::testTagNameBlockId()
{
    QCOMPARE(tagName(FIFF_BLOCK_ID), QString("BLOCK_ID"));
}

void TestToolInfoHelpers::testTagNameBlockStart()
{
    QCOMPARE(tagName(FIFF_BLOCK_START), QString("BLOCK_START"));
}

void TestToolInfoHelpers::testTagNameBlockEnd()
{
    QCOMPARE(tagName(FIFF_BLOCK_END), QString("BLOCK_END"));
}

void TestToolInfoHelpers::testTagNameFreeList()
{
    QCOMPARE(tagName(FIFF_FREE_LIST), QString("FREE_LIST"));
}

void TestToolInfoHelpers::testTagNameNChan()
{
    QCOMPARE(tagName(FIFF_NCHAN), QString("NCHAN"));
}

void TestToolInfoHelpers::testTagNameSFreq()
{
    QCOMPARE(tagName(FIFF_SFREQ), QString("SFREQ"));
}

void TestToolInfoHelpers::testTagNameChInfo()
{
    QCOMPARE(tagName(FIFF_CH_INFO), QString("CH_INFO"));
}

void TestToolInfoHelpers::testTagNameMeasDate()
{
    QCOMPARE(tagName(FIFF_MEAS_DATE), QString("MEAS_DATE"));
}

void TestToolInfoHelpers::testTagNameCoordTrans()
{
    QCOMPARE(tagName(FIFF_COORD_TRANS), QString("COORD_TRANS"));
}

void TestToolInfoHelpers::testTagNameNave()
{
    QCOMPARE(tagName(FIFF_NAVE), QString("NAVE"));
}

void TestToolInfoHelpers::testTagNameFirstSample()
{
    QCOMPARE(tagName(FIFF_FIRST_SAMPLE), QString("FIRST_SAMPLE"));
}

void TestToolInfoHelpers::testTagNameLastSample()
{
    QCOMPARE(tagName(FIFF_LAST_SAMPLE), QString("LAST_SAMPLE"));
}

void TestToolInfoHelpers::testTagNameComment()
{
    QCOMPARE(tagName(FIFF_COMMENT), QString("COMMENT"));
}

void TestToolInfoHelpers::testTagNameUnknown()
{
    // Unknown tags should return TAG_<number>
    QCOMPARE(tagName(99999), QString("TAG_99999"));
}

//=============================================================================================================
// printTransform tests
//=============================================================================================================

void TestToolInfoHelpers::testPrintTransformIdentity()
{
    mne::Transform t;
    t.from = FIFFV_COORD_MRI;
    t.to = FIFFV_COORD_HEAD;
    t.trans = Matrix4f::Identity();

    // Should not crash, just prints to stdout
    printTransform(t);
}

void TestToolInfoHelpers::testPrintTransformDoesNotCrash()
{
    mne::Transform t;
    t.from = FIFFV_COORD_DEVICE;
    t.to = FIFFV_COORD_HEAD;
    t.trans = Matrix4f::Zero();
    t.trans(0, 0) = 0.5f;
    t.trans(1, 1) = 0.5f;
    t.trans(2, 2) = 0.5f;
    t.trans(0, 3) = 0.1f;
    t.trans(1, 3) = 0.2f;
    t.trans(2, 3) = 0.3f;
    t.trans(3, 3) = 1.0f;

    printTransform(t);
}

//=============================================================================================================
// mne_list_bem against mne.read_bem_surfaces
//=============================================================================================================

int TestToolInfoHelpers::runListBem(const QStringList& args) const
{
    QString path = m_binDir + "/mne_list_bem";
#ifdef Q_OS_WIN
    path += ".exe";
#endif
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(path, args);
    if (!process.waitForFinished(30000) || process.exitStatus() != QProcess::NormalExit) {
        return -1;
    }
    return process.exitCode();
}

QList<QStringList> TestToolInfoHelpers::readFields(const QString& path)
{
    QList<QStringList> lines;
    QFile file(path);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        for (const QString& line : QString::fromUtf8(file.readAll()).split('\n', Qt::SkipEmptyParts)) {
            lines.append(line.split(' ', Qt::SkipEmptyParts));
        }
    }
    return lines;
}

void TestToolInfoHelpers::compareVertices(const QList<QStringList>& lines, int first, const QJsonArray& rr, double scale, bool numbered, double tolerance)
{
    QVERIFY(lines.size() >= first + rr.size());
    for (int k = 0; k < rr.size(); ++k) {
        const QStringList& fields = lines[first + k];
        QCOMPARE(fields.size(), numbered ? 4 : 3);
        if (numbered) {
            QCOMPARE(fields[0].toInt(), k + 1);
        }
        for (int i = 0; i < 3; ++i) {
            const double want = scale * rr[k].toArray()[i].toDouble();
            QVERIFY2(std::abs(fields[i + (numbered ? 1 : 0)].toDouble() - want) <= tolerance, qPrintable(QStringLiteral("vertex %1").arg(k)));
        }
    }
}

void TestToolInfoHelpers::testListBemVertexList()
{
    // MNE-C: the vertices in mm (%10.3f), of the head (id 4) unless --id says otherwise
    const QString head = m_tmpDir.filePath("head.txt");
    QCOMPARE(runListBem({"--bem", QStringLiteral(TOOL_DATA_DIR "/two_layer-bem.fif"), "--out", head}), 0);
    const QList<QStringList> lines = readFields(head);
    const QJsonArray rr = m_bemOracle["4"].toObject()["rr"].toArray();
    QCOMPARE(lines.size(), rr.size());
    compareVertices(lines, 0, rr, 1000.0, false, 0.0005 + 1e-6);

    // The inner skull in meters
    const QString brain = m_tmpDir.filePath("brain.txt");
    QCOMPARE(runListBem({"--bem", QStringLiteral(TOOL_DATA_DIR "/two_layer-bem.fif"), "--id", "1", "--meters", "--out", brain}), 0);
    compareVertices(readFields(brain), 0, m_bemOracle["1"].toObject()["rr"].toArray(), 1.0, false, 0.0005 + 1e-9);
}

void TestToolInfoHelpers::testListBemGdipoliAndXfit()
{
    // Oostendorp: vertex count, numbered vertices (%9.4f), triangle count, numbered 1-based triangles
    const QJsonObject surf = m_bemOracle["4"].toObject();
    const QJsonArray rr = surf["rr"].toArray();
    const QJsonArray tris = surf["tris"].toArray();
    for (const char* option : {"--gdipoli", "--xfit"}) {
        const QString out = m_tmpDir.filePath(QStringLiteral("%1.txt").arg(QString(option).mid(2)));
        QCOMPARE(runListBem({"--bem", QStringLiteral(TOOL_DATA_DIR "/two_layer-bem.fif"), option, "--out", out}), 0);
        const QList<QStringList> lines = readFields(out);
        QCOMPARE(lines.size(), rr.size() + tris.size() + 2);
        QCOMPARE(lines[0], QStringList{QString::number(rr.size())});
        // --xfit is --gdipoli in meters
        const double scale = QString(option) == "--xfit" ? 1.0 : 1000.0;
        compareVertices(lines, 1, rr, scale, true, 0.00005 + 1e-9);
        QCOMPARE(lines[rr.size() + 1], QStringList{QString::number(tris.size())});
        for (int k = 0; k < tris.size(); ++k) {
            const QJsonArray tri = tris[k].toArray();
            QCOMPARE(lines[rr.size() + 2 + k],
                     (QStringList{QString::number(k + 1), QString::number(tri[0].toInt() + 1), QString::number(tri[1].toInt() + 1), QString::number(tri[2].toInt() + 1)}));
        }
    }
}

void TestToolInfoHelpers::testListBemOldFormat()
{
    // MNE-C --old: as --gdipoli in mm, with the triangles in the opposite orientation (vertices 1, 3, 2)
    const QJsonObject surf = m_bemOracle["1"].toObject();
    const QJsonArray rr = surf["rr"].toArray();
    const QJsonArray tris = surf["tris"].toArray();
    const QString out = m_tmpDir.filePath("old.txt");
    QCOMPARE(runListBem({"--bem", QStringLiteral(TOOL_DATA_DIR "/two_layer-bem.fif"), "--id", "1", "--old", "--out", out}), 0);
    const QList<QStringList> lines = readFields(out);
    QCOMPARE(lines.size(), rr.size() + tris.size() + 2);
    compareVertices(lines, 1, rr, 1000.0, true, 0.00005 + 1e-6);
    for (int k = 0; k < tris.size(); ++k) {
        const QJsonArray tri = tris[k].toArray();
        QCOMPARE(lines[rr.size() + 2 + k],
                 (QStringList{QString::number(k + 1), QString::number(tri[0].toInt() + 1), QString::number(tri[2].toInt() + 1), QString::number(tri[1].toInt() + 1)}));
    }
}

void TestToolInfoHelpers::testListBemErrors()
{
    const QString bem = QStringLiteral(TOOL_DATA_DIR "/two_layer-bem.fif");
    QCOMPARE(runListBem({"--bem", bem}), 1);
    QCOMPARE(runListBem({"--out", m_tmpDir.filePath("x.txt")}), 1);
    // There is no outer skull (id 3)
    QCOMPARE(runListBem({"--bem", bem, "--id", "3", "--out", m_tmpDir.filePath("x.txt")}), 1);
    QCOMPARE(runListBem({"--bem", QStringLiteral(TOOL_DATA_DIR "/list_bem_oracle.json"), "--out", m_tmpDir.filePath("x.txt")}), 1);
    QCOMPARE(runListBem({"--bem", bem, "--out", m_tmpDir.filePath("no/such/dir.txt")}), 1);
}

//=============================================================================================================

void TestToolInfoHelpers::cleanupTestCase()
{
}

//=============================================================================================================

QTEST_GUILESS_MAIN(TestToolInfoHelpers)
#include "test_tool_info_helpers.moc"
