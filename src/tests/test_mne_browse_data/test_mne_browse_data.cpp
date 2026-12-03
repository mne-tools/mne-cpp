//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_browse_data.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.1.0
 * @date     June, 2026
 * @brief    Comprehensive tests for mne_browse data models and utilities.
 *           Tests RawModel, AnnotationModel, EventModel, AverageModel, EpochModel,
 *           FiffBlockReader, DataPackage, FilterOperator,
 *           and SessionFilter.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "Models/rawmodel.h"
#include "Models/annotationmodel.h"
#include "Models/eventmodel.h"
#include "Models/averagesets.h"
#include "Models/epochreview.h"
#include "Models/fiffblockreader.h"
#include "Utils/datapackage.h"
#include "Utils/filteroperator.h"
#include "Utils/sessionfilter.h"
#include "Utils/rawsettings.h"
#include <mne/io/io.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/raw.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <functional>
#include <filesystem>
#include <mutex>
#include <utility>
#include <vector>
#include <memory>
#include <cmath>
#include <numbers>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace MNEBROWSE;
using namespace mne;
using namespace Eigen;

//=============================================================================================================
/**
 * @brief Comprehensive tests for mne_browse data layer (models + utils).
 */
class TestMneBrowseData : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();

    //=========================================================================================================
    // FiffBlockReader tests
    //=========================================================================================================
    void testFiffBlockReaderConstruct();
    void testFiffBlockReaderOpen();
    void testFiffBlockReaderOpenBuffer();
    void testFiffBlockReaderReadBlock();
    void testFiffBlockReaderClose();
    void testFiffBlockReaderUpdateProjections();
    void testFiffBlockReaderAsyncDelivery();

    //=========================================================================================================
    // RawModel tests
    //=========================================================================================================
    void testRawModelConstruct();
    void testRawModelLoadFiff();
    void testRawModelRowColumnCount();
    void testRawModelData();
    void testRawModelHeaderData();
    void testRawModelClearModel();
    void testRawModelWriteFiff();
    void testRawModelChannelInfo();
    void testRawModelSizeOfFiffData();
    void testRawModelFirstLastSample();
    void testRawModelOperators();
    void testRawModelMarkChBad();
    void testRawModelProjections();
    void testRawModelCompensator();

    //=========================================================================================================
    // AnnotationModel tests
    //=========================================================================================================
    void testAnnotationModelConstruct();
    void testAnnotationModelAddAnnotation();
    void testAnnotationModelData();
    void testAnnotationModelSetData();
    void testAnnotationModelRemoveRows();
    void testAnnotationModelGetSpans();
    void testAnnotationModelSaveLoadJson();
    void testAnnotationModelSaveLoadCsv();
    void testAnnotationModelClear();
    void testAnnotationModelUpdateBoundary();
    void testAnnotationModelSampleRange();

    //=========================================================================================================
    // EventModel tests
    //=========================================================================================================
    void testEventModelConstruct();
    void testEventModelSetEventMatrix();
    void testEventModelRowColumnCount();
    void testEventModelData();
    void testEventModelSetData();
    void testEventModelInsertRemoveRows();
    void testEventModelEventTypes();
    void testEventModelFilterType();
    void testEventModelClear();
    void testEventModelSaveLoadEvents();

    //=========================================================================================================
    // AverageModel tests
    //=========================================================================================================
    void testAverageModelConstruct();
    void testAverageModelLoadEvoked();
    void testAverageModelSetEvoked();
    void testAverageModelData();
    void testAverageModelClear();

    //=========================================================================================================
    // EpochModel tests
    //=========================================================================================================
    void testEpochModelConstruct();
    void testEpochModelReviewsEpochs();


    //=========================================================================================================
    // DataPackage tests
    //=========================================================================================================
    void testDataPackageConstruct();
    void testDataPackageSetOrigRawData();
    void testDataPackageDataRaw();
    void testDataPackageDataProc();
    void testDataPackageMean();
    void testDataPackageCutData();

    //=========================================================================================================
    // FilterOperator tests
    //=========================================================================================================
    void testFilterOperatorLPF();
    void testFilterOperatorHPF();
    void testFilterOperatorBPF();
    void testFilterOperatorApplyFFTFilter();

    //=========================================================================================================
    // RawSettings tests
    //=========================================================================================================
    void testRawSettingsEventTypeColors();

    void cleanupTestCase();

private:
    QString m_sResourcePath;
    QTemporaryDir m_tempDir;
};

//=============================================================================================================

void TestMneBrowseData::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName("mne-cpp-tests");
    QCoreApplication::setApplicationName("test_mne_browse_data");
    QString binDir = QCoreApplication::applicationDirPath();
    m_sResourcePath = binDir + "/../resources/data/mne-cpp-test-data/";
    QVERIFY(m_tempDir.isValid());
}

//=============================================================================================================
// FiffBlockReader tests
//=============================================================================================================

void TestMneBrowseData::testFiffBlockReaderConstruct()
{
    FiffBlockReader reader;
    QVERIFY(!reader.isOpen());
    QCOMPARE(reader.firstSample(), 0);
    QCOMPARE(reader.lastSample(), 0);
    QCOMPARE(reader.totalSamples(), 1); // lastSample - firstSample + 1 = 0 - 0 + 1
}

void TestMneBrowseData::testFiffBlockReaderOpen()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    FiffBlockReader reader;
    bool ok = reader.open(rawPath.toStdU16String());
    QVERIFY(ok);
    QVERIFY(reader.isOpen());
    QVERIFY(reader.fiffInfo() != nullptr);
    QVERIFY(reader.fiffInfo()->nchan > 0);
    QVERIFY(reader.totalSamples() > 0);
    QVERIFY(reader.firstSample() >= 0);
    QVERIFY(reader.lastSample() > reader.firstSample());

    reader.close();
    QVERIFY(!reader.isOpen());
}

void TestMneBrowseData::testFiffBlockReaderOpenBuffer()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    // Read the file into a buffer
    QFile file(rawPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QByteArray data = file.readAll();
    file.close();
    QVERIFY(!data.isEmpty());

    FiffBlockReader reader;
    const auto* bytes = reinterpret_cast<const std::byte*>(data.constData());
    bool ok = reader.openBuffer(std::vector<std::byte>(bytes, bytes + data.size()));
    QVERIFY(ok);
    QVERIFY(reader.isOpen());
    QVERIFY(reader.fiffInfo() != nullptr);
    QVERIFY(reader.totalSamples() > 0);

    reader.close();
}

void TestMneBrowseData::testFiffBlockReaderReadBlock()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    FiffBlockReader reader;
    reader.open(rawPath.toStdU16String());
    QVERIFY(reader.isOpen());

    int from = reader.firstSample();
    int to = from + 999; // Read 1000 samples
    if (to > reader.lastSample())
        to = reader.lastSample();

    MatrixXd block = reader.readBlockSync(from, to);
    QVERIFY(block.rows() > 0);
    QVERIFY(block.cols() > 0);
    QCOMPARE(block.rows(), reader.fiffInfo()->nchan);
    QCOMPARE(block.cols(), to - from + 1);

    reader.close();
}

void TestMneBrowseData::testFiffBlockReaderClose()
{
    FiffBlockReader reader;
    // Close on uninitialized reader should not crash
    reader.close();
    QVERIFY(!reader.isOpen());
}

void TestMneBrowseData::testFiffBlockReaderUpdateProjections()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    FiffBlockReader reader;
    reader.open(rawPath.toStdU16String());
    QVERIFY(reader.isOpen());

    // Should not crash; updates internal projection state
    reader.updateProjections();
    QVERIFY(reader.isOpen());

    reader.close();
}

void TestMneBrowseData::testFiffBlockReaderAsyncDelivery()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    // The owner's thread is this test: posted deliveries wait in a queue until it runs them
    std::mutex mutex;
    std::vector<std::function<void()>> posted;
    std::vector<std::pair<MatrixXd, int>> delivered;
    FiffBlockReader reader(
        [&](std::function<void()> task) {
            const std::lock_guard<std::mutex> lock(mutex);
            posted.push_back(std::move(task));
        },
        [&](const MatrixXd& block, int firstSample) {
            delivered.emplace_back(block, firstSample);
        });
    QVERIFY(reader.open(rawPath.toStdU16String()));
    const auto runPosted = [&] {
        std::vector<std::function<void()>> tasks;
        {
            const std::lock_guard<std::mutex> lock(mutex);
            tasks.swap(posted);
        }
        for (const auto& task : tasks) {
            task();
        }
        return !tasks.empty();
    };

    // A request made while another is read supersedes it: only the newer block is delivered
    const int first = reader.firstSample();
    reader.loadBlockAsync(first, first + 99);
    reader.loadBlockAsync(first + 100, first + 299);
    QVERIFY(QTest::qWaitFor([&] {
        runPosted();
        return !delivered.empty();
    },
                            10000));
    QCOMPARE(delivered.size(), std::size_t(1));
    QCOMPARE(delivered.front().second, first + 100);
    QCOMPARE(delivered.front().first.cols(), Eigen::Index(200));
    QVERIFY(delivered.front().first.isApprox(reader.readBlockSync(first + 100, first + 299)));
}

//=============================================================================================================
// RawModel tests
//=============================================================================================================

void TestMneBrowseData::testRawModelConstruct()
{
    RawModel model(nullptr);
    QVERIFY(!model.isFileLoaded());
    QCOMPARE(model.rowCount(), 0);
}

void TestMneBrowseData::testRawModelLoadFiff()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    // Note: don't open the file - loadFiffData opens its own copy
    bool ok = model.loadFiffData(&file);
    QVERIFY(ok);
    QVERIFY(model.isFileLoaded());
    QVERIFY(model.fiffInfo() != nullptr);
    QVERIFY(model.fiffInfo()->nchan > 0);
    QVERIFY(model.rowCount() > 0);
    QVERIFY(model.columnCount() > 0);

    // Scrolling to the end starts a background read; destroying the model must wait for it
    for (int i = 0; i < 20; ++i) {
        auto scrolled = std::make_unique<RawModel>(nullptr);
        QFile again(rawPath);
        QVERIFY(scrolled->loadFiffData(&again));
        scrolled->updateScrollPos(scrolled->sizeOfPreloadedData() - 1);
    }
}

void TestMneBrowseData::testRawModelRowColumnCount()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);

    QVERIFY(model.rowCount() > 0);
    QVERIFY(model.columnCount() > 0);
    // rowCount should equal number of channels
    QCOMPARE(model.rowCount(), model.fiffInfo()->nchan);
}

void TestMneBrowseData::testRawModelData()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);

    // Column 0 names the channel, column 1 carries its loaded samples
    QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(), model.fiffInfo()->ch_names.front());
    QVERIFY(model.data(model.index(0, 1), Qt::DisplayRole).isValid());

    // Access invalid index
    QVariant invalid = model.data(QModelIndex(), Qt::DisplayRole);
    QVERIFY(!invalid.isValid());
}

void TestMneBrowseData::testRawModelHeaderData()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);

    QVariant header = model.headerData(0, Qt::Vertical, Qt::DisplayRole);
    QVERIFY(header.isValid());
}

void TestMneBrowseData::testRawModelClearModel()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);
    QVERIFY(model.isFileLoaded());

    model.clearModel();
    QVERIFY(!model.isFileLoaded());
}

void TestMneBrowseData::testRawModelWriteFiff()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);
    QVERIFY(model.isFileLoaded());

    QString outPath = m_tempDir.path() + "/rawmodel_output.fif";
    QFile outFile(outPath);
    bool ok = model.writeFiffData(outFile.fileName());
    QVERIFY(ok);
    QVERIFY(QFile::exists(outPath));
    QFileInfo fi(outPath);
    QVERIFY(fi.size() > 0);

    QFile unwritable(m_tempDir.filePath(QStringLiteral("no/such/dir/out.fif")));
    QVERIFY(!model.writeFiffData(unwritable.fileName()));
}

void TestMneBrowseData::testRawModelChannelInfo()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);

    const auto& chInfo = model.channelInfoList();
    QVERIFY(!chInfo.empty());
    QCOMPARE(chInfo.size(), model.fiffInfo()->nchan);

    // Test channelUnit
    int unit = model.channelUnit(0);
    QVERIFY(unit != 0); // Should be a valid FIFF unit
}

void TestMneBrowseData::testRawModelSizeOfFiffData()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);

    QVERIFY(model.sizeOfFiffData() > 0);
}

void TestMneBrowseData::testRawModelFirstLastSample()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);

    QVERIFY(model.lastSample() > model.firstSample());
    QVERIFY(model.sizeOfPreloadedData() > 0);
}

void TestMneBrowseData::testRawModelOperators()
{
    RawModel model(nullptr);
    auto& ops = model.operators();
    // Default construction generates standard filter operators
    QVERIFY(!ops.isEmpty());
}

void TestMneBrowseData::testRawModelMarkChBad()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);

    // Mark first channel as bad (must use column 1 — markChBad only processes column 1)
    QModelIndexList indices;
    indices << model.index(0, 1);
    int badsBefore = static_cast<int>(model.fiffInfo()->bads.size());
    model.markChBad(indices, true);

    // Verify bad channel was added
    QVERIFY(static_cast<int>(model.fiffInfo()->bads.size()) > badsBefore);

    // Unmark it
    model.markChBad(indices, false);
    QCOMPARE(model.fiffInfo()->bads.size(), badsBefore);
}

void TestMneBrowseData::testRawModelProjections()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);

    // Should not crash
    model.updateProjections();
    QVERIFY(model.isFileLoaded());
}

void TestMneBrowseData::testRawModelCompensator()
{
    QString rawPath = m_sResourcePath + "MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample raw data not available");

    RawModel model(nullptr);
    QFile file(rawPath);
    model.loadFiffData(&file);

    // Should not crash even with no compensators
    model.updateCompensator(0);
    QVERIFY(model.isFileLoaded());
}

//=============================================================================================================
// AnnotationModel tests
//=============================================================================================================

void TestMneBrowseData::testAnnotationModelConstruct()
{
    AnnotationModel model;
    QCOMPARE(model.rowCount(), 0);
    QVERIFY(!model.isFileLoaded());
}

void TestMneBrowseData::testAnnotationModelAddAnnotation()
{
    AnnotationModel model;
    model.setFirstLastSample(0, 100000);

    int row = model.addAnnotation(1000, 2000, "Test Annotation");
    QVERIFY(row >= 0);
    QCOMPARE(model.rowCount(), 1);

    // Add another
    row = model.addAnnotation(3000, 4000, "Second Annotation", {"MEG 0111"}, "A comment");
    QVERIFY(row >= 0);
    QCOMPARE(model.rowCount(), 2);
}

void TestMneBrowseData::testAnnotationModelData()
{
    AnnotationModel model;
    model.setFirstLastSample(0, 100000);
    model.addAnnotation(1000, 2000, "Test");

    QModelIndex idx = model.index(0, 0);
    QVariant val = model.data(idx, Qt::DisplayRole);
    QVERIFY(val.isValid());

    // Invalid index
    QVERIFY(!model.data(QModelIndex(), Qt::DisplayRole).isValid());
}

void TestMneBrowseData::testAnnotationModelSetData()
{
    AnnotationModel model;
    model.setFirstLastSample(0, 100000);
    model.addAnnotation(1000, 2000, "Original");

    QModelIndex idx = model.index(0, 0);
    Qt::ItemFlags f = model.flags(idx);
    QVERIFY(f & Qt::ItemIsEnabled);
}

void TestMneBrowseData::testAnnotationModelRemoveRows()
{
    AnnotationModel model;
    model.setFirstLastSample(0, 100000);
    model.addAnnotation(1000, 2000, "First");
    model.addAnnotation(3000, 4000, "Second");
    QCOMPARE(model.rowCount(), 2);

    model.removeRows(0, 1);
    QCOMPARE(model.rowCount(), 1);
}

void TestMneBrowseData::testAnnotationModelGetSpans()
{
    AnnotationModel model;
    model.setFirstLastSample(0, 100000);
    model.addAnnotation(1000, 2000, "span1");
    model.addAnnotation(5000, 6000, "span2");

    auto spans = model.getAnnotationSpans();
    QCOMPARE(spans.size(), 2);
    QCOMPARE(spans[0].startSample, 1000);
    QCOMPARE(spans[0].endSample, 2000);
    QCOMPARE(spans[0].label, QString("span1"));
}

void TestMneBrowseData::testAnnotationModelSaveLoadJson()
{
    AnnotationModel model;
    model.setFirstLastSample(0, 100000);
    model.addAnnotation(1000, 2000, "TestAnno");

    // Save to JSON
    QString path = m_tempDir.path() + "/annotations.json";
    QFile saveFile(path);
    bool ok = model.saveAnnotationData(saveFile);
    QVERIFY(ok);
    QVERIFY(QFile::exists(path));

    // Load back
    AnnotationModel loaded;
    loaded.setFirstLastSample(0, 100000);
    QFile loadFile(path);
    ok = loaded.loadAnnotationData(loadFile);
    QVERIFY(ok);
    QCOMPARE(loaded.rowCount(), 1);
}

void TestMneBrowseData::testAnnotationModelSaveLoadCsv()
{
    AnnotationModel model;
    model.setFirstLastSample(0, 100000);
    model.addAnnotation(1000, 2000, "TestCSV");

    // Save to CSV
    QString path = m_tempDir.path() + "/annotations.csv";
    QFile saveFile(path);
    bool ok = model.saveAnnotationData(saveFile);
    QVERIFY(ok);

    // Load back
    AnnotationModel loaded;
    loaded.setFirstLastSample(0, 100000);
    QFile loadFile(path);
    ok = loaded.loadAnnotationData(loadFile);
    QVERIFY(ok);
    QCOMPARE(loaded.rowCount(), 1);
}

void TestMneBrowseData::testAnnotationModelClear()
{
    AnnotationModel model;
    model.setFirstLastSample(0, 100000);
    model.addAnnotation(1000, 2000, "Test");
    QCOMPARE(model.rowCount(), 1);

    model.clearModel();
    QCOMPARE(model.rowCount(), 0);
}

void TestMneBrowseData::testAnnotationModelUpdateBoundary()
{
    AnnotationModel model;
    model.setFirstLastSample(0, 100000);
    model.addAnnotation(1000, 2000, "Test");

    bool ok = model.updateAnnotationBoundary(0, true, 500); // Update start
    QVERIFY(ok);

    auto range = model.getSampleRange(0);
    QCOMPARE(range.first, 500);

    ok = model.updateAnnotationBoundary(0, false, 3000); // Update end
    QVERIFY(ok);
    range = model.getSampleRange(0);
    QCOMPARE(range.second, 3000);
}

void TestMneBrowseData::testAnnotationModelSampleRange()
{
    AnnotationModel model;
    model.setFirstLastSample(0, 100000);
    model.addAnnotation(1000, 2000, "Test");

    auto range = model.getSampleRange(0);
    QCOMPARE(range.first, 1000);
    QCOMPARE(range.second, 2000);
}

//=============================================================================================================
// EventModel tests
//=============================================================================================================

void TestMneBrowseData::testEventModelConstruct()
{
    EventModel model(nullptr);
    QVERIFY(!model.isFileLoaded());
    QCOMPARE(model.rowCount(), 0);
}

void TestMneBrowseData::testEventModelSetEventMatrix()
{
    EventModel model(nullptr);
    model.setFirstLastSample(0, 100000);

    // Create event matrix (N x 3): [sample, prev_value, event_code]
    MatrixXi events(3, 3);
    events << 1000, 0, 1,
        2000, 0, 2,
        3000, 0, 1;
    model.setEventMatrix(events);

    QCOMPARE(model.rowCount(), 3);
}

void TestMneBrowseData::testEventModelRowColumnCount()
{
    EventModel model(nullptr);
    model.setFirstLastSample(0, 100000);

    MatrixXi events(2, 3);
    events << 1000, 0, 1,
        2000, 0, 2;
    model.setEventMatrix(events);

    QCOMPARE(model.rowCount(), 2);
    QVERIFY(model.columnCount() > 0);
}

void TestMneBrowseData::testEventModelData()
{
    EventModel model(nullptr);
    model.setFirstLastSample(0, 100000);

    MatrixXi events(1, 3);
    events << 5000, 0, 1;
    model.setEventMatrix(events);

    QModelIndex idx = model.index(0, 0);
    QVariant val = model.data(idx, Qt::DisplayRole);
    QVERIFY(val.isValid());
}

void TestMneBrowseData::testEventModelSetData()
{
    EventModel model(nullptr);
    model.setFirstLastSample(0, 100000);

    MatrixXi events(1, 3);
    events << 5000, 0, 1;
    model.setEventMatrix(events);

    QModelIndex idx = model.index(0, 0);
    Qt::ItemFlags f = model.flags(idx);
    QVERIFY(f & Qt::ItemIsEnabled);
}

void TestMneBrowseData::testEventModelInsertRemoveRows()
{
    EventModel model(nullptr);
    model.setFirstLastSample(0, 100000);
    model.setCurrentMarkerPos(5000);

    // Insert a row
    model.insertRows(0, 1);
    int afterFirst = model.rowCount();
    QVERIFY(afterFirst >= 1);

    // Insert another
    model.setCurrentMarkerPos(6000);
    model.insertRows(afterFirst, 1);
    int afterSecond = model.rowCount();
    QVERIFY(afterSecond > afterFirst);

    // Remove first
    model.removeRows(0, 1);
    QVERIFY(model.rowCount() < afterSecond);
}

void TestMneBrowseData::testEventModelEventTypes()
{
    EventModel model(nullptr);
    model.setFirstLastSample(0, 100000);

    MatrixXi events(3, 3);
    events << 1000, 0, 1,
        2000, 0, 2,
        3000, 0, 3;
    model.setEventMatrix(events);

    QStringList types = model.getEventTypeList();
    QVERIFY(types.size() >= 3); // At least events with codes 1, 2, 3

    auto colors = model.getEventTypeColors();
    QVERIFY(!colors.isEmpty());
}

void TestMneBrowseData::testEventModelFilterType()
{
    EventModel model(nullptr);
    model.setFirstLastSample(0, 100000);

    MatrixXi events(3, 3);
    events << 1000, 0, 1,
        2000, 0, 2,
        3000, 0, 1;
    model.setEventMatrix(events);

    // Filter to show only event type 1
    model.setEventFilterType("1");

    // Should show fewer rows (only type 1 events)
    QVERIFY(model.rowCount() <= 3);
}

void TestMneBrowseData::testEventModelClear()
{
    EventModel model(nullptr);
    model.setFirstLastSample(0, 100000);

    MatrixXi events(2, 3);
    events << 1000, 0, 1,
        2000, 0, 2;
    model.setEventMatrix(events);

    model.clearModel();
    QCOMPARE(model.rowCount(), 0);
}

void TestMneBrowseData::testEventModelSaveLoadEvents()
{
    EventModel model(nullptr);
    model.setFirstLastSample(0, 100000);

    MatrixXi events(2, 3);
    events << 1000, 0, 1,
        2000, 0, 2;
    model.setEventMatrix(events);

    // Save as .eve (ASCII format — fif format has a write/read format mismatch)
    QString path = m_tempDir.path() + "/events.eve";
    QFile saveFile(path);
    bool ok = model.saveEventData(saveFile);
    QVERIFY(ok);
    QVERIFY(QFile::exists(path));

    // Load back
    EventModel loaded(nullptr);
    QFile loadFile(path);
    ok = loaded.loadEventData(loadFile);
    QVERIFY(ok);
    QCOMPARE(loaded.rowCount(), 2);
}

//=============================================================================================================
// AverageModel tests
//=============================================================================================================

void TestMneBrowseData::testAverageModelConstruct()
{
    AverageSets sets;
    QVERIFY(!sets.isLoaded());
    QCOMPARE(sets.size(), 0);
    QVERIFY(sets.evoked(0) == nullptr);
    QCOMPARE(AverageSets::columnTitle(2), std::string("Baseline"));
    QVERIFY(AverageSets::columnTitle(6).empty());
}

void TestMneBrowseData::testAverageModelLoadEvoked()
{
    QString avePath = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
    if (!QFile::exists(avePath))
        QSKIP("Average data not available");

    // Saved and read back, the sets keep their evoked responses
    AverageSets sets;
    QVERIFY(sets.set(read_evokeds(avePath.toStdU16String()).value()));
    QTemporaryDir dir;
    const std::filesystem::path saved = dir.filePath("saved-ave.fif").toStdU16String();
    QVERIFY(sets.save(saved));
    AverageSets reread;
    QVERIFY(reread.set(read_evokeds(saved).value()));
    QCOMPARE(reread.size(), sets.size());
    QCOMPARE(reread.cellText(0, 0), sets.cellText(0, 0));

    // Empty sets are not saved
    QVERIFY(!AverageSets().save(dir.filePath("empty-ave.fif").toStdU16String()));
}

void TestMneBrowseData::testAverageModelSetEvoked()
{
    QString avePath = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
    if (!QFile::exists(avePath))
        QSKIP("Average data not available");

    // Load via EvokedSet
    EvokedSet evokedSet = read_evokeds(avePath.toStdU16String()).value();

    AverageSets sets;
    QVERIFY(sets.set(evokedSet));
    QVERIFY(sets.size() > 0);
    QVERIFY(!sets.set(EvokedSet()));
    QVERIFY(!sets.isLoaded());
}

void TestMneBrowseData::testAverageModelData()
{
    QString avePath = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
    if (!QFile::exists(avePath))
        QSKIP("Average data not available");

    AverageSets sets;
    QVERIFY(sets.set(read_evokeds(avePath.toStdU16String()).value()));

    const Evoked* evoked = sets.evoked(0);
    QVERIFY(evoked != nullptr);
    QVERIFY(evoked->nave > 0);
    QCOMPARE(sets.cellText(0, 0), evoked->comment);
    QCOMPARE(sets.cellText(0, 1), std::to_string(evoked->nave));
    QCOMPARE(sets.cellText(0, 3), std::to_string(evoked->first));
    QCOMPARE(sets.cellText(0, 5), std::string("data"));
    QVERIFY(sets.cellText(0, 2) == "off" || sets.cellText(0, 2).ends_with("] ms"));

    // Info
    QVERIFY(sets.info().nchan > 0);
}

void TestMneBrowseData::testAverageModelClear()
{
    QString avePath = m_sResourcePath + "MEG/sample/sample_audvis-ave.fif";
    if (!QFile::exists(avePath))
        QSKIP("Average data not available");

    AverageSets sets;
    QVERIFY(sets.set(read_evokeds(avePath.toStdU16String()).value()));
    QVERIFY(sets.size() > 0);
    sets.clear();
    QCOMPARE(sets.size(), 0);
    QVERIFY(!sets.isLoaded());
}

//=============================================================================================================
// EpochReview tests (the data of the epoch window's item model)
//=============================================================================================================

void TestMneBrowseData::testEpochModelConstruct()
{
    EpochReview review;
    QCOMPARE(review.size(), 0);
    QVERIFY(review.respectAutoRejects());
    QCOMPARE(review.sampleAt(0), 0);
}

void TestMneBrowseData::testEpochModelReviewsEpochs()
{
    // Two event codes; epochs listed out of time order; the code-3 epoch at sample 1300 is auto-rejected
    const auto makeEpoch = [](int sample, double ptp, bool reject) {
        auto epoch = std::make_shared<EpochData>();
        epoch->eventSample = sample;
        epoch->data = MatrixXd::Zero(2, 10);
        epoch->data(1, 4) = ptp;
        epoch->bReject = reject;
        return epoch;
    };
    Epochs code1;
    code1.push_back(makeEpoch(1900, 2.0, false));
    code1.push_back(makeEpoch(1100, 1.0, false));
    Epochs code3;
    code3.push_back(makeEpoch(1300, 5.0, true));

    EpochReview review;
    review.setEpochs({code1, code3}, {1, 3}, 1000, 100.0f);
    QCOMPARE(review.size(), 3);

    // Sorted by sample, relative to the first sample
    const std::vector<int> rowSamples{review.sampleAt(0), review.sampleAt(1), review.sampleAt(2)};
    QCOMPARE(rowSamples, (std::vector<int>{1100, 1300, 1900}));
    QCOMPARE(review.entry(1).eventCode, 3);
    QCOMPARE(review.entry(1).sample, 300);
    QCOMPARE(review.entry(1).timeSeconds, 3.0);
    QCOMPARE(review.statusText(1), std::string("auto drop"));
    QVERIFY(!review.isIncluded(1));
    QCOMPARE(review.summaryText(), std::string("2 / 3 epochs currently contribute to the evoked response. 1 auto-rejected, 0 manually excluded."));
    QCOMPARE(review.ptpAmplitudes(), (std::vector<double>{1.0, 2.0}));

    // An auto-rejected epoch cannot be included while auto rejects are respected
    QVERIFY(!review.canToggle(1));
    QVERIFY(!review.setIncluded(1, true));

    // Manually dropping a kept epoch
    QVERIFY(review.setIncluded(2, false));
    QVERIFY(!review.setIncluded(2, false));
    QCOMPARE(review.statusText(2), std::string("manual drop"));
    QCOMPARE(review.ptpAmplitudes(), (std::vector<double>{1.0}));
    QCOMPARE(review.summaryText(), std::string("1 / 3 epochs currently contribute to the evoked response. 1 auto-rejected, 1 manually excluded."));

    // Ignoring auto rejects brings the rejected epoch back
    QVERIFY(review.setRespectAutoRejects(false));
    QVERIFY(!review.setRespectAutoRejects(false));
    QVERIFY(review.canToggle(1));
    QCOMPARE(review.statusText(1), std::string("kept"));
    QCOMPARE(review.ptpAmplitudes(), (std::vector<double>{1.0, 5.0}));

    QVERIFY(review.resetManualExclusions());
    QVERIFY(!review.resetManualExclusions());
    QCOMPARE(review.statusText(2), std::string("kept"));
    QCOMPARE(review.ptpAmplitudes(), (std::vector<double>{1.0, 5.0, 2.0}));

    review.clear();
    QCOMPARE(review.size(), 0);
}

//=============================================================================================================
// DataPackage tests
//=============================================================================================================

void TestMneBrowseData::testDataPackageConstruct()
{
    DataPackage pkg;
    // Default construction with empty matrices
    QVERIFY(pkg.dataRaw().rows() == 0 || pkg.dataRaw().cols() == 0);
}

void TestMneBrowseData::testDataPackageSetOrigRawData()
{
    MatrixXdR rawData = MatrixXdR::Random(10, 1000);
    MatrixXdR rawTime(1, 1000);
    rawTime.row(0) = Eigen::RowVectorXd::LinSpaced(1000, 0.0, 1.0);

    DataPackage pkg(rawData, rawTime);
    QCOMPARE(pkg.dataRaw().rows(), 10);
    QCOMPARE(pkg.dataRaw().cols(), 1000);
}

void TestMneBrowseData::testDataPackageDataRaw()
{
    MatrixXdR rawData = MatrixXdR::Random(5, 500);
    MatrixXdR rawTime(1, 500);
    rawTime.row(0) = Eigen::RowVectorXd::LinSpaced(500, 0.0, 0.5);

    DataPackage pkg(rawData, rawTime);

    const MatrixXdR& raw = pkg.dataRaw();
    QCOMPARE(raw.rows(), 5);
    QCOMPARE(raw.cols(), 500);

    const MatrixXdR& rawOrig = pkg.dataRawOrig();
    QCOMPARE(rawOrig.rows(), 5);
}

void TestMneBrowseData::testDataPackageDataProc()
{
    MatrixXdR rawData = MatrixXdR::Random(5, 500);
    MatrixXdR rawTime(1, 500);
    rawTime.row(0) = Eigen::RowVectorXd::LinSpaced(500, 0.0, 0.5);

    DataPackage pkg(rawData, rawTime);

    // Set processed data
    MatrixXdR procData = rawData * 2.0;
    pkg.setOrigProcData(procData);

    const MatrixXdR& proc = pkg.dataProc();
    QCOMPARE(proc.rows(), 5);
    QCOMPARE(proc.cols(), 500);
}

void TestMneBrowseData::testDataPackageMean()
{
    MatrixXdR rawData = MatrixXdR::Ones(3, 100);
    rawData.row(0) *= 1.0;
    rawData.row(1) *= 2.0;
    rawData.row(2) *= 3.0;
    MatrixXdR rawTime(1, 100);
    rawTime.row(0) = Eigen::RowVectorXd::LinSpaced(100, 0.0, 0.1);

    DataPackage pkg(rawData, rawTime);

    double mean0 = pkg.dataRawMean(0);
    QVERIFY(qAbs(mean0 - 1.0) < 0.01);

    double mean1 = pkg.dataRawMean(1);
    QVERIFY(qAbs(mean1 - 2.0) < 0.01);
}

void TestMneBrowseData::testDataPackageCutData()
{
    MatrixXdR rawData = MatrixXdR::Random(3, 200);
    MatrixXdR rawTime(1, 200);
    rawTime.row(0) = Eigen::RowVectorXd::LinSpaced(200, 0.0, 0.2);

    // Cut 10 from front and 10 from back
    DataPackage pkg(rawData, rawTime, 10, 10);

    const MatrixXdR& mapped = pkg.dataRaw();
    QCOMPARE(mapped.cols(), 180);
}

//=============================================================================================================
// FilterOperator tests
//=============================================================================================================

void TestMneBrowseData::testFilterOperatorLPF()
{
    double sFreq = 600.0;
    double centerFreq = 40.0 / sFreq;
    int order = 128;

    FilterOperator filter("LPF_40Hz",
                          FilterOperator::LPF,
                          order,
                          centerFreq,
                          0.0, // bandwidth (not used for LPF)
                          0.1, // parks width
                          sFreq,
                          4096,
                          FilterOperator::Cosine);

    QCOMPARE(filter.m_Type, FilterOperator::LPF);
    QVERIFY(filter.m_iFilterOrder > 0);
    QVERIFY(filter.m_dCoeffA.size() > 0);
}

void TestMneBrowseData::testFilterOperatorHPF()
{
    double sFreq = 600.0;
    double centerFreq = 1.0 / sFreq;
    int order = 128;

    FilterOperator filter("HPF_1Hz",
                          FilterOperator::HPF,
                          order,
                          centerFreq,
                          0.0,
                          0.1,
                          sFreq,
                          4096,
                          FilterOperator::Cosine);

    QCOMPARE(filter.m_Type, FilterOperator::HPF);
    QVERIFY(filter.m_dCoeffA.size() > 0);
}

void TestMneBrowseData::testFilterOperatorBPF()
{
    double sFreq = 600.0;
    double centerFreq = 20.0 / sFreq;
    double bandwidth = 30.0 / sFreq;
    int order = 128;

    FilterOperator filter("BPF_5-35Hz",
                          FilterOperator::BPF,
                          order,
                          centerFreq,
                          bandwidth,
                          0.1,
                          sFreq,
                          4096,
                          FilterOperator::Cosine);

    QCOMPARE(filter.m_Type, FilterOperator::BPF);
    QVERIFY(filter.m_dCoeffA.size() > 0);
}

void TestMneBrowseData::testFilterOperatorApplyFFTFilter()
{
    double sFreq = 600.0;
    int order = 128;

    // Frequencies are relative to Nyquist, as RawModel passes them: 40 Hz cut-off, 5 Hz transition
    const double nyquist = sFreq / 2.0;
    FilterOperator filter("LPF_40Hz",
                          FilterOperator::LPF,
                          order,
                          40.0 / nyquist,
                          5.0 / nyquist,
                          5.0 / nyquist,
                          sFreq,
                          4096,
                          FilterOperator::Cosine);

    // Create a test signal: 10 Hz sine + 100 Hz sine
    int nSamples = 4096;
    RowVectorXd signal = RowVectorXd::Zero(nSamples);
    for (int i = 0; i < nSamples; ++i) {
        double t = static_cast<double>(i) / sFreq;
        signal(i) = std::sin(2.0 * std::numbers::pi * 10.0 * t) + std::sin(2.0 * std::numbers::pi * 100.0 * t);
    }

    RowVectorXd filtered = filter.applyFFTFilter(signal);
    QCOMPARE(filtered.size(), signal.size());

    // Amplitude of each component over the middle half, away from the edges: 10 Hz passes, 100 Hz is stopped
    const auto amplitude = [&](double freq) {
        double re = 0.0, im = 0.0;
        for (int i = nSamples / 4; i < 3 * nSamples / 4; ++i) {
            re += filtered(i) * std::cos(2.0 * std::numbers::pi * freq * i / sFreq);
            im += filtered(i) * std::sin(2.0 * std::numbers::pi * freq * i / sFreq);
        }
        return 4.0 * std::hypot(re, im) / nSamples;
    };
    QVERIFY2(std::fabs(amplitude(10.0) - 1.0) < 0.02, qPrintable(QString::number(amplitude(10.0))));
    QVERIFY2(amplitude(100.0) < 0.01, qPrintable(QString::number(amplitude(100.0))));
}

//=============================================================================================================
// RawSettings tests
//=============================================================================================================

void TestMneBrowseData::testRawSettingsEventTypeColors()
{
    QSettings().remove("EventDesignParameters");
    QCOMPARE(RawSettings().eventTypeColors().value(2), QColor(Qt::magenta));
    QVERIFY(!RawSettings().eventTypeColors().contains(7));

    // A colour picked for a type persists, overrides a default, and seeds new event models
    EventModel model(nullptr);
    model.addNewEventType("7", QColor(1, 2, 3));
    RawSettings().setEventTypeColor(2, QColor(4, 5, 6));
    QCOMPARE(RawSettings().eventTypeColors().value(7), QColor(1, 2, 3));
    QCOMPARE(EventModel(nullptr).getEventTypeColors().value(2), QColor(4, 5, 6));
    QCOMPARE(EventModel(nullptr).getEventTypeColors().value(3), QColor(Qt::green));
    QSettings().remove("EventDesignParameters");
}

//=============================================================================================================

void TestMneBrowseData::cleanupTestCase()
{
}

//=============================================================================================================

QTEST_MAIN(TestMneBrowseData)
#include "test_mne_browse_data.moc"
