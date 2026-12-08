//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_browse_app.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.4.0
 * @date     August, 2026
 * @brief    Offscreen application smoke tests for mne_browse.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <Windows/averagewindow.h>
#include <mne/base/string_utils.h>
#include <Windows/datawindow.h>
#include <Windows/eventwindow.h>
#include <Models/eventmodel.h>
#include <Windows/mainwindow.h>
#include <Windows/annotationwindow.h>
#include <Models/annotationmodel.h>
#include <Utils/sessionfilter.h>
#include <Models/virtualchannelmodel.h>
#include <Windows/virtualchannelwindow.h>
#include <Views/rawview.h>
#include <mne/viz/backends/qt/host/render_surface_view.h>
#include <mne/core/covariance.h>
#include <mne/io/fiff/fiff_cov_io.h>
#include <mne/core/evoked_set.h>
#include <mne/io/fiff/fiff_evoked_io.h>
#include <mne/core/raw.h>
#include <mne/core/events.h>
#include <mne/io/fiff/fiff_events_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/io/fiff/fiff_tag.h>
#include <mne/mna/mna_file.h>
#include <mne/fwd/forward.h>
#include <mne/inv/inverse_operator.h>
#include <mne/inv/source_estimate.h>
#include <mne/mna/project.h>
#include <mne/io/fiff/fiff_raw_io.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAction>
#include <QBuffer>
#include <QColorDialog>
#include <QComboBox>
#include <QCryptographicHash>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QDialog>
#include <QListWidget>
#include <QTableWidget>
#include <QDockWidget>
#include <QFileDialog>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QTimer>
#include <QImage>
#include <QMenu>
#include <QMenuBar>
#include <QPointer>
#include <QPainter>
#include <QRhiWidget>
#include <QStandardPaths>
#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <memory>
#include <filesystem>
#include <functional>

//=============================================================================================================

using namespace MNEBROWSE;

class TestMneBrowseApp : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void constructsAndRendersMainWindow();
    void recomputesEvokedLikePython();
    void exportsTheButterflyAndFilterPlots();
    void computesAndSavesCovarianceLikePython();
    void eventMarkersUseEventTypeColors();
    void rawViewRulerMenuShortcutsAndSettings();
    void savesAndOpensProjects();
    void writesRawCopyButNotOverItsSource();
    void annotatesDraggedRangeLikePython();
    void exportsSourceEstimatesLikePython();
    void managesVirtualChannelsThroughTheirDialogs();

private:
    static MainWindow* makeWindow();
};

//=============================================================================================================

namespace
{

/** Runs fn on the next modal widget as soon as it is shown. */
void answerNextModal(const std::function<void(QWidget*)>& fn)
{
    QTimer::singleShot(10, qApp, [fn]() {
        if (QWidget* pModal = QApplication::activeModalWidget()) {
            fn(pModal);
        } else {
            answerNextModal(fn);
        }
    });
}

QAction* findAction(QWidget* window, const QString& text)
{
    for (QAction* action : window->findChildren<QAction*>()) {
        if (action->text() == text)
            return action;
    }
    return nullptr;
}

} // namespace

//=============================================================================================================

void TestMneBrowseApp::initTestCase()
{
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName("mne-cpp-tests");
    QCoreApplication::setApplicationName("test_mne_browse_app");
}

//=============================================================================================================

MainWindow* TestMneBrowseApp::makeWindow()
{
    // The offscreen QRhi backend cannot safely destroy this widget tree, so keep it process-owned.
    auto* window = new MainWindow;
    for (QRhiWidget* rhiWidget : window->findChildren<QRhiWidget*>())
        rhiWidget->setApi(QRhiWidget::Api::Null);
    return window;
}

//=============================================================================================================

void TestMneBrowseApp::constructsAndRendersMainWindow()
{
    auto* window = makeWindow();
    window->resize(1200, 800);
    window->show();
    const bool exposed = QTest::qWaitForWindowExposed(window);
    const bool hasRawModel = window->rawModel() != nullptr;
    const qsizetype dockCount = window->findChildren<QDockWidget*>().size();
    const qsizetype menuCount = window->menuBar()->actions().size();

    QImage image(window->size(), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    window->render(&painter);
    painter.end();

    QImage blank(image.size(), image.format());
    blank.fill(Qt::transparent);
    const bool rendered = !image.isNull() && image.constBits() != nullptr && image != blank;

    window->hide();
    QCoreApplication::processEvents();

    QVERIFY(exposed);
    QVERIFY(hasRawModel);
    QVERIFY(dockCount >= 5);
    QVERIFY(menuCount >= 4);
    QVERIFY(rendered);
}

//=============================================================================================================

void TestMneBrowseApp::recomputesEvokedLikePython()
{
    const QString rawPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample test data not found");

    // The setup "Recompute Last Evoked" reuses: codes 1 and 3, -100..300 ms, baseline -100..0 ms, no rejection
    QSettings settings;
    settings.setValue("MainWindow/Averaging/eventCodes", QStringList{"1", "3"});
    settings.setValue("MainWindow/Averaging/preStimMs", 100);
    settings.setValue("MainWindow/Averaging/postStimMs", 300);
    settings.setValue("MainWindow/Averaging/applyBaseline", true);
    settings.setValue("MainWindow/Averaging/baselineFromMs", -100);
    settings.setValue("MainWindow/Averaging/baselineToMs", 0);
    settings.setValue("MainWindow/Averaging/dropRejected", false);
    settings.sync();

    auto* window = makeWindow();
    window->resize(1200, 800);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->applyCommandLineOptions(rawPath, QString(), -1.0, -1.0);

    // No events are loaded, so the run detects them on STI 014 like mne.find_events
    QAction* recompute = nullptr;
    for (QAction* action : window->findChildren<QAction*>()) {
        if (action->text() == QStringLiteral("Recompute Last Evoked"))
            recompute = action;
    }
    QVERIFY(recompute);
    recompute->trigger();
    QCoreApplication::processEvents();

    // Reference values produced by mne.Epochs(raw, find_events(raw, "STI 014"), code, -0.1, 0.3,
    // baseline=(-0.1, 0), proj=False, reject=None).average(picks="all") (mne 1.11.0)
    AverageModel* model = window->findChild<AverageWindow*>()->getAverageModel();
    QVERIFY(model->isFileLoaded());
    struct Expected
    {
        double megSum, eegSum, eeg60;
    };
    const Expected expected[2] = {{5.0567231986985656e-14, -6.734846534962558e-08, -4.282182180774749e-09},
                                  {-6.863652119640187e-14, 3.3627187038465186e-08, -2.481697357232196e-11}};
    for (int row = 0; row < 2; ++row) {
        const mne::Evoked* evoked = model->getEvoked(row);
        QVERIFY(evoked);
        QCOMPARE(evoked->nave, 6);
        QCOMPARE(evoked->data.cols(), Eigen::Index(121));
        QVERIFY(std::abs(evoked->times(0) + 0.09989760657919393) < 1e-6);
        const int meg = static_cast<int>(mne::index_of(evoked->info.ch_names, "MEG 1332"));
        const int eeg = static_cast<int>(mne::index_of(evoked->info.ch_names, "EEG 021"));
        QVERIFY(meg >= 0 && eeg >= 0);
        QVERIFY2(std::abs(evoked->data.row(meg).sum() - expected[row].megSum) < 1e-5 * std::abs(expected[row].megSum),
                 qPrintable(QString::number(evoked->data.row(meg).sum(), 'g', 17)));
        QVERIFY2(std::abs(evoked->data.row(eeg).sum() - expected[row].eegSum) < 1e-5 * std::abs(expected[row].eegSum),
                 qPrintable(QString::number(evoked->data.row(eeg).sum(), 'g', 17)));
        QVERIFY(std::abs(evoked->data(eeg, 60) - expected[row].eeg60) < 1e-5 * std::abs(expected[row].eeg60));
    }

    // Save Evoked (fif)... writes the same averages
    QTemporaryDir dir;
    const QString avePath = dir.filePath("recomputed-ave.fif");
    answerNextModal([avePath](QWidget* pModal) {
        auto* dialog = qobject_cast<QFileDialog*>(pModal);
        dialog->setDirectory(QFileInfo(avePath).absolutePath());
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(avePath).fileName());
        static_cast<QDialog*>(dialog)->accept();
    });
    findAction(window, QStringLiteral("Save Evoked (fif)..."))->trigger();
    const mne::EvokedSet saved = mne::read_evokeds(avePath.toStdU16String()).value();
    QCOMPARE(saved.evoked.size(), 2);
    for (int row = 0; row < 2; ++row) {
        QCOMPARE(saved.evoked[row].nave, 6);
        QVERIFY(saved.evoked[row].data.isApprox(model->getEvoked(row)->data, 1e-6));
    }

    // H shows the peak-to-peak histogram of the 12 epochs; the fullest bin spans the plot height
    QImage histogram;
    QString histogramTitle;
    answerNextModal([&histogram, &histogramTitle](QWidget* pModal) {
        histogramTitle = pModal->windowTitle();
        histogram = pModal->findChild<QLabel*>()->pixmap().toImage();
        qobject_cast<QDialog*>(pModal)->accept();
    });
    QTest::keyClick(window->dataWindow(), Qt::Key_H);
    QCOMPARE(histogramTitle, QStringLiteral("Epoch PTP Histogram (12 epochs)"));
    QCOMPARE(histogram.size(), QSize(500, 300));
    bool fullBin = false;
    for (int x = 50; x < histogram.width() - 20; ++x)
        fullBin = fullBin || QColor(histogram.pixel(x, 21)) == QColor(70, 130, 180);
    QVERIFY(fullBin);
    window->hide();
    QCoreApplication::processEvents();
}

//=============================================================================================================

void TestMneBrowseApp::exportsTheButterflyAndFilterPlots()
{
    const QString rawPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample test data not found");

    QSettings settings;
    settings.setValue("MainWindow/Averaging/eventCodes", QStringList{"1"});
    settings.setValue("MainWindow/Averaging/preStimMs", 100);
    settings.setValue("MainWindow/Averaging/postStimMs", 300);
    settings.setValue("MainWindow/Averaging/applyBaseline", true);
    settings.setValue("MainWindow/Averaging/baselineFromMs", -100);
    settings.setValue("MainWindow/Averaging/baselineToMs", 0);
    settings.setValue("MainWindow/Averaging/dropRejected", false);
    settings.sync();

    auto* window = makeWindow();
    window->resize(1200, 800);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->applyCommandLineOptions(rawPath, QString(), 1.0, 40.0);
    findAction(window, QStringLiteral("Recompute Last Evoked"))->trigger();
    QCoreApplication::processEvents();
    QVERIFY(window->findChild<AverageWindow*>()->getAverageModel()->isFileLoaded());

    // Both plots are mne_viz figures in a RenderSurfaceView; the export picks the format by the chosen file
    for (const char* name : {"m_butterflyPlot", "m_filterPlot"}) {
        auto* view = window->findChild<mne::viz::qt::RenderSurfaceView*>(QString::fromLatin1(name));
        QVERIFY2(view && view->client(), name);
    }
    QTemporaryDir dir;
    const auto exportTo = [&window](const QString& button, const QString& path) {
        answerNextModal([path](QWidget* pModal) {
            auto* dialog = qobject_cast<QFileDialog*>(pModal);
            dialog->setDirectory(QFileInfo(path).absolutePath());
            dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(path).fileName());
            static_cast<QDialog*>(dialog)->accept();
        });
        window->findChild<QPushButton*>(button)->click();
        QCoreApplication::processEvents();
    };
    exportTo(QStringLiteral("m_pushButton_exportButterflyPlot"), dir.filePath("butterfly.svg"));
    QFile svg(dir.filePath("butterfly.svg"));
    QVERIFY(svg.open(QIODevice::ReadOnly));
    const QByteArray document = svg.readAll();
    QVERIFY(document.contains("<svg") && document.contains("Time (ms)") && document.contains("fT/cm"));

    exportTo(QStringLiteral("m_pushButton_exportPlot"), dir.filePath("filter.png"));
    const QImage filter(dir.filePath("filter.png"));
    QVERIFY(!filter.isNull() && filter.width() > 100);

    window->hide();
    QCoreApplication::processEvents();
}

//=============================================================================================================

void TestMneBrowseApp::computesAndSavesCovarianceLikePython()
{
    const QString rawPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample test data not found");

    // Compute Covariance with the dialog's defaults: every event code, -200..0 ms, no baseline, sample mean removed
    QSettings settings;
    settings.remove("MainWindow/Covariance");
    settings.sync();

    auto* window = makeWindow();
    window->resize(1200, 800);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->applyCommandLineOptions(rawPath, QString(), -1.0, -1.0);

    QAction* compute = findAction(window, QStringLiteral("Compute Covariance..."));
    QAction* save = findAction(window, QStringLiteral("Save Covariance (fif)..."));
    QVERIFY(compute && save);
    answerNextModal([](QWidget* pModal) {
        qobject_cast<QDialog*>(pModal)->accept();
        answerNextModal([](QWidget* pInfo) { qobject_cast<QDialog*>(pInfo)->accept(); });
    });
    compute->trigger();

    QTemporaryDir dir;
    const QString covPath = dir.filePath("sample-cov.fif");
    answerNextModal([covPath](QWidget* pModal) {
        auto* dialog = qobject_cast<QFileDialog*>(pModal);
        dialog->setDirectory(QFileInfo(covPath).absolutePath());
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(covPath).fileName());
        static_cast<QDialog*>(dialog)->accept();
    });
    save->trigger();

    // The saved covariance loads back; a file without one is refused with a message
    QAction* load = findAction(window, QStringLiteral("Load Covariance..."));
    QVERIFY(load);
    for (const QString& path : {covPath, rawPath}) {
        QString warning;
        answerNextModal([path](QWidget* pModal) {
            auto* dialog = qobject_cast<QFileDialog*>(pModal);
            dialog->setDirectory(QFileInfo(path).absolutePath());
            dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(path).fileName());
            static_cast<QDialog*>(dialog)->accept();
        });
        QTimer warningWatch;
        connect(&warningWatch, &QTimer::timeout, [&warning]() {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                warning = box->text();
                box->accept();
            }
        });
        warningWatch.start(10);
        load->trigger();
        warningWatch.stop();
        QCOMPARE(warning.contains("Could not load covariance data"), path == rawPath);
    }
    window->hide();
    QCoreApplication::processEvents();

    // Reference values produced by mne.compute_covariance(mne.Epochs(raw, find_events(raw, "STI 014"), all codes,
    // -0.2, 0.0, baseline=None, proj=False), keep_sample_mean=False, method="empirical", rank="full") (mne 1.11.0)
    const mne::Covariance cov = mne::read_cov(covPath.toStdString()).value();
    QVERIFY(!cov.empty());
    QCOMPARE(cov.nfree, 1524);
    const int meg = static_cast<int>(mne::index_of(cov.names, "MEG 1332"));
    const int eeg = static_cast<int>(mne::index_of(cov.names, "EEG 021"));
    QVERIFY(meg >= 0 && eeg >= 0);
    const double expected[3] = {4.770659745331084e-30, 3.182089184120055e-17, 1.7621560460231146e-24};
    const double got[3] = {cov.data(meg, meg), cov.data(eeg, eeg), cov.data(meg, eeg)};
    for (int k = 0; k < 3; ++k)
        QVERIFY2(std::abs(got[k] - expected[k]) < 1e-5 * std::abs(expected[k]), qPrintable(QString::number(got[k], 'g', 17)));
}

void TestMneBrowseApp::eventMarkersUseEventTypeColors()
{
    const QString rawPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample test data not found");
    QSettings().remove("EventDesignParameters");

    auto* window = makeWindow();
    window->resize(1200, 800);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->applyCommandLineOptions(rawPath, QString(), -1.0, -1.0);
    DataWindow* dataWindow = window->dataWindow();
    QTRY_VERIFY_WITH_TIMEOUT(!dataWindow->stimEvents().empty(), 10000);

    // Markers of the trigger channel are drawn in the colours the event list shows
    EventModel* eventModel = window->eventWindow()->getEventModel();
    for (const auto& marker : dataWindow->stimEvents())
        QCOMPARE(marker.color, eventModel->getEventTypeColors().value(marker.type));

    // A colour picked in the event window recolours the markers of that type
    const int type = dataWindow->stimEvents().front().type;
    const QColor picked(12, 34, 56);
    eventModel->addNewEventType(QString::number(type), picked);
    dataWindow->updateDataTableViews();
    for (const auto& marker : dataWindow->stimEvents()) {
        if (marker.type == type)
            QCOMPARE(marker.color, picked);
    }

    // Adding a type in the event window: cancelling the colour dialog adds nothing
    EventWindow* eventWindow = window->eventWindow();
    eventWindow->findChild<QSpinBox*>("m_spinBox_addEventType")->setValue(77);
    auto* addButton = eventWindow->findChild<QPushButton*>("m_pushButton_addEventType");
    answerNextModal([](QWidget* dialog) { qobject_cast<QDialog*>(dialog)->reject(); });
    addButton->click();
    QVERIFY(!eventModel->getEventTypeColors().contains(77));
    answerNextModal([](QWidget* dialog) {
        qobject_cast<QColorDialog*>(dialog)->setCurrentColor(QColor(7, 8, 9));
        qobject_cast<QDialog*>(dialog)->accept();
    });
    addButton->click();
    QCOMPARE(eventModel->getEventTypeColors().value(77), QColor(7, 8, 9));
    QSettings().remove("EventDesignParameters");
}

//=============================================================================================================

void TestMneBrowseApp::writesRawCopyButNotOverItsSource()
{
    const QString rawPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample test data not found");

    QTemporaryDir dir;
    QVERIFY(QDir(dir.path()).mkdir("sub"));
    const QString sourcePath = dir.filePath("raw.fif");
    QVERIFY(QFile::copy(rawPath, sourcePath));
    const auto fileHash = [](const QString& path) {
        QFile file(path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result() : QByteArray();
    };
    const QByteArray sourceHash = fileHash(sourcePath);

    auto* window = makeWindow();
    window->resize(1200, 800);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->applyCommandLineOptions(dir.filePath("sub/../raw.fif"), QString(), -1.0, -1.0);
    QAction* write = window->findChild<QAction*>(QStringLiteral("m_writeAction"));
    QVERIFY(write);
    const auto chooseFile = [](const QString& path) {
        answerNextModal([path](QWidget* pModal) {
            auto* dialog = qobject_cast<QFileDialog*>(pModal);
            dialog->setDirectory(QFileInfo(path).absolutePath());
            dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(path).fileName());
            static_cast<QDialog*>(dialog)->accept();
        });
    };

    // Writing over the file the data is read from is refused, however the path was spelled
    QString refusal;
    answerNextModal([&refusal, sourcePath](QWidget* pModal) {
        auto* dialog = qobject_cast<QFileDialog*>(pModal);
        dialog->setDirectory(QFileInfo(sourcePath).absolutePath());
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(sourcePath).fileName());
        // The dialog first asks to replace the existing file, then the app refuses
        answerNextModal([&refusal](QWidget* pReplace) {
            qobject_cast<QMessageBox*>(pReplace)->button(QMessageBox::Yes)->click();
            answerNextModal([&refusal](QWidget* pBox) {
                refusal = qobject_cast<QMessageBox*>(pBox)->text();
                qobject_cast<QDialog*>(pBox)->accept();
            });
        });
        static_cast<QDialog*>(dialog)->accept();
    });
    write->trigger();
    QVERIFY2(refusal.contains("currently loading the data from"), qPrintable(refusal));
    QCOMPARE(fileHash(sourcePath), sourceHash);

    // A copy holds the same data
    const QString copyPath = dir.filePath("copy_raw.fif");
    chooseFile(copyPath);
    write->trigger();

    // With an EEG-only session filter the copy goes through the filtered writer; MEG and EOG stay untouched
    const QString filteredPath = dir.filePath("filtered_raw.fif");
    window->dataWindow()->setUserDefinedFilter(QSharedPointer<MNEBROWSE::SessionFilter>::create(
        "lp", MNEBROWSE::SessionFilter::DesignMethod::Butterworth, MNEBROWSE::SessionFilter::FilterType::LowPass,
        4, 40.0, 0.0, 5.0, window->dataWindow()->fiffInfo()->sfreq, "EEG"));
    chooseFile(filteredPath);
    write->trigger();
    window->hide();
    QCoreApplication::processEvents();

    mne::Raw source = read_raw_fif(sourcePath.toStdString()).value();
    Eigen::MatrixXd sourceData, times;
    QVERIFY(source.read_raw_segment(sourceData, times));
    const int meg = static_cast<int>(mne::index_of(source.info.ch_names, "MEG 1332"));
    const int eeg = static_cast<int>(mne::index_of(source.info.ch_names, "EEG 021"));
    const int eog = static_cast<int>(mne::index_of(source.info.ch_names, "EOG 061"));
    QVERIFY(meg >= 0 && eeg >= 0 && eog >= 0);
    for (const QString& path : {copyPath, filteredPath}) {
        mne::Raw written = read_raw_fif(path.toStdString()).value();
        QCOMPARE(written.info.nchan, source.info.nchan);
        QCOMPARE(written.first_samp, source.first_samp);
        QCOMPARE(written.last_samp, source.last_samp);
        Eigen::MatrixXd writtenData;
        QVERIFY(written.read_raw_segment(writtenData, times));
        QVERIFY2(writtenData.row(meg).isApprox(sourceData.row(meg), 1e-6), qPrintable(path));
        QVERIFY2(writtenData.row(eog).isApprox(sourceData.row(eog), 1e-6), qPrintable(path));
        QVERIFY2(writtenData.row(eeg).isApprox(sourceData.row(eeg), 1e-6) == (path == copyPath), qPrintable(path));
    }
}

//=============================================================================================================

void TestMneBrowseApp::annotatesDraggedRangeLikePython()
{
    const QString rawPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample test data not found");

    QTemporaryDir dir;
    const QString annotPath = dir.filePath("drag-annot.fif");
    const auto chooseFile = [](const QString& path) {
        answerNextModal([path](QWidget* pModal) {
            auto* dialog = qobject_cast<QFileDialog*>(pModal);
            dialog->setDirectory(QFileInfo(path).absolutePath());
            dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(path).fileName());
            static_cast<QDialog*>(dialog)->accept();
        });
    };
    const auto openWindow = [rawPath]() {
        auto* window = makeWindow();
        window->resize(1200, 800);
        window->show();
        window->applyCommandLineOptions(rawPath, QString(), -1.0, -1.0);
        return window;
    };

    // A right-to-left drag over samples 13500..13800, labelled in the dialog
    auto* first = openWindow();
    answerNextModal([](QWidget* pModal) {
        pModal->findChild<QComboBox*>()->setCurrentText(QStringLiteral(" BAD_drag "));
        qobject_cast<QDialog*>(pModal)->accept();
    });
    emit first->dataWindow()->annotationRangeSelected(13800, 13500);
    chooseFile(annotPath);
    findAction(first, QStringLiteral("Save Annotations..."))->trigger();
    first->hide();

    // Reference values produced by t = raw.times[[600, 900]]; raw.set_annotations(mne.Annotations([t[0]],
    // [t[1] - t[0]], ["BAD_drag"])) (mne 1.11.0): onsets count from orig_time = meas_date
    QFile annotFile(annotPath);
    mne::FIFFStream stream(annotPath.toStdU16String());
    QVERIFY(stream.open());
    const std::vector<std::shared_ptr<mne::FIFFDirNode>> blocks = stream.dirtree()->dir_tree_find(3810);
    QCOMPARE(blocks.size(), 1);
    QMap<int, QVector<float>> times;
    for (const auto& entry : blocks.front()->dir) {
        if (entry.kind != 3568 && entry.kind != 3569)
            continue;
        if (const auto tag = stream.read_tag(entry.pos))
            times[entry.kind] = QVector<float>(tag->to_float(), tag->to_float() + tag->size() / 4);
    }
    annotFile.close();
    QCOMPARE(times[3568].size(), 1);
    QVERIFY2(std::abs(times[3568][0] - 44.95392282905339) < 1e-5, qPrintable(QString::number(times[3568][0], 'g', 10)));
    QVERIFY(std::abs(times[3569][0] - times[3568][0] - 0.9989760657919393) < 1e-5);

    // Loading the file again restores the same span and label
    auto* second = openWindow();
    chooseFile(annotPath);
    findAction(second, QStringLiteral("Load Annotations..."))->trigger();
    const QVector<MNEBROWSE::AnnotationSpanData> spans = second->findChild<MNEBROWSE::AnnotationWindow*>()->getAnnotationModel()->getAnnotationSpans();
    second->hide();
    QCoreApplication::processEvents();
    QCOMPARE(spans.size(), 1);
    QCOMPARE(spans[0].startSample, 13500);
    QCOMPARE(spans[0].endSample, 13800);
    QCOMPARE(spans[0].label, QStringLiteral("BAD_drag"));
}

//=============================================================================================================

void TestMneBrowseApp::exportsSourceEstimatesLikePython()
{
    const QString dataPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/";
    const QString rawPath = dataPath + "MEG/sample/sample_audvis_trunc_raw.fif";
    const QString evokedPath = dataPath + "MEG/sample/sample_audvis-ave.fif";
    const QString fwdPath = dataPath + "Result/ref-sample_audvis-meg-eeg-oct-6-fwd.fif";
    const QString covPath = dataPath + "MEG/sample/sample_audvis-cov.fif";
    if (!QFile::exists(rawPath) || !QFile::exists(fwdPath))
        QSKIP("Sample test data not found");

    // The inverse MNE-Python builds with make_inverse_operator(info, fwd, cov, loose=0.2, depth=0.8)
    QTemporaryDir dir;
    const QString invPath = dir.filePath("sample-inv.fif");
    {
        const mne::Forward fwd(fwdPath.toStdU16String());
        mne::InverseOperator inv = mne::InverseOperator::make_inverse_operator(
            mne::read_raw_fif(rawPath.toStdString()).value().info, fwd, mne::read_cov(covPath.toStdString()).value(), 0.2f, 0.8f);
        QVERIFY(inv.write(invPath.toStdU16String()));
    }

    QSettings settings;
    settings.remove("MainWindow/SourceEstimate");
    settings.sync();
    auto* window = makeWindow();
    window->resize(1200, 800);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->applyCommandLineOptions(rawPath, QString(), -1.0, -1.0);
    answerNextModal([evokedPath](QWidget* pModal) {
        auto* dialog = qobject_cast<QFileDialog*>(pModal);
        dialog->setDirectory(QFileInfo(evokedPath).absolutePath());
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(evokedPath).fileName());
        static_cast<QDialog*>(dialog)->accept();
    });
    findAction(window, QStringLiteral("Load evoked (fif)..."))->trigger();

    // No inverse is loaded yet: agree to load one, pick it, keep dSPM / SNR 3 and export into the temp dir
    const QString outDir = dir.filePath("stc");
    QString result;
    answerNextModal([&result, invPath, outDir](QWidget* pQuestion) {
        qobject_cast<QMessageBox*>(pQuestion)->button(QMessageBox::Yes)->click();
        answerNextModal([&result, invPath, outDir](QWidget* pModal) {
            auto* dialog = qobject_cast<QFileDialog*>(pModal);
            dialog->setDirectory(QFileInfo(invPath).absolutePath());
            dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(invPath).fileName());
            static_cast<QDialog*>(dialog)->accept();
            answerNextModal([&result, outDir](QWidget* pSettings) {
                for (QLineEdit* edit : pSettings->findChildren<QLineEdit*>()) {
                    if (!qobject_cast<QAbstractSpinBox*>(edit->parentWidget()))
                        edit->setText(outDir);
                }
                qobject_cast<QDialog*>(pSettings)->accept();
                answerNextModal([&result](QWidget* pInfo) {
                    result = qobject_cast<QMessageBox*>(pInfo)->text();
                    qobject_cast<QDialog*>(pInfo)->accept();
                });
            });
        });
    });
    findAction(window, QStringLiteral("Compute Source Estimate..."))->trigger();
    window->hide();
    QCoreApplication::processEvents();
    QVERIFY2(result.startsWith("Exported 8 source-estimate file(s)"), qPrintable(result));

    const mne::SourceEstimate lh(QDir(outDir).filePath("sample_audvis_left_auditory_dspm-lh.stc").toStdU16String());
    const mne::SourceEstimate rh(QDir(outDir).filePath("sample_audvis_left_auditory_dspm-rh.stc").toStdU16String());
    // Reference values produced by mne.minimum_norm.apply_inverse(evoked["Left Auditory"], inv, 1 / 9, "dSPM")
    // with the inverse above (mne 1.11.0, channel names without spaces like the forward's)
    QCOMPARE(lh.data.rows(), Eigen::Index(3956));
    QCOMPARE(rh.data.rows(), Eigen::Index(3972));
    QCOMPARE(lh.data.cols(), Eigen::Index(421));
    QCOMPARE(lh.vertices.head(3), Eigen::Vector3i(54, 364, 582));
    QVERIFY(std::abs(lh.tmin + 0.19979521315838786) < 1e-6);
    QVERIFY(std::abs(lh.tstep - 0.0016649601096532323) < 1e-9);
    const double col60 = lh.data.col(60).sum() + rh.data.col(60).sum();
    QVERIFY2(std::abs(col60 - 142706.10979962072) < 1e-4 * 142706.10979962072, qPrintable(QString::number(col60, 'g', 12)));
    Eigen::Index peak = 0;
    QVERIFY(std::abs(rh.data.rowwise().maxCoeff().maxCoeff(&peak) - 86.27972642080445) < 1e-4 * 86.27972642080445);
    QCOMPARE(peak + lh.data.rows(), Eigen::Index(4891));
}

//=============================================================================================================

void TestMneBrowseApp::managesVirtualChannelsThroughTheirDialogs()
{
    const QString samplePath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(samplePath))
        QSKIP("Sample test data not found");

    QTemporaryDir dir;
    const QString rawPath = dir.filePath("sample_raw.fif");
    QVERIFY(QFile::copy(samplePath, rawPath));
    auto* window = makeWindow();
    window->resize(1200, 800);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto* manager = window->findChild<VirtualChannelWindow*>();
    QVERIFY(manager);
    VirtualChannelModel* model = manager->getVirtualChannelModel();

    // Without a recording there is nothing to derive channels from
    QString warning;
    answerNextModal([&warning](QWidget* pModal) {
        warning = qobject_cast<QMessageBox*>(pModal)->text();
        qobject_cast<QDialog*>(pModal)->accept();
    });
    findAction(manager, "Add virtual channel")->trigger();
    QVERIFY(warning.contains("at least two channels"));

    window->applyCommandLineOptions(rawPath, QString(), -1.0, -1.0);
    QTRY_VERIFY_WITH_TIMEOUT(!window->dataWindow()->stimEvents().empty(), 10000);

    // A reference set made of EEG001..EEG003 through the reference-set manager
    answerNextModal([](QWidget* pManage) {
        QPushButton* add = nullptr;
        for (QPushButton* button : pManage->findChildren<QPushButton*>()) {
            if (button->text() == "Add")
                add = button;
        }
        answerNextModal([](QWidget* pSet) {
            auto* channels = pSet->findChild<QListWidget*>();
            pSet->findChild<QLineEdit*>()->setText("frontal");
            for (const char* name : {"EEG 001", "EEG 002", "EEG 003"})
                channels->findItems(name, Qt::MatchExactly).first()->setSelected(true);
            qobject_cast<QDialog*>(pSet)->accept();
            answerNextModal([](QWidget* pManageAgain) { qobject_cast<QDialog*>(pManageAgain)->reject(); });
        });
        add->click();
    });
    findAction(manager, "Manage reference sets")->trigger();
    QCOMPARE(model->referenceSetNames(), QStringList{"frontal"});

    // A bipolar pair: the dialog picks the first other channel as reference and names it after both
    answerNextModal([](QWidget* pAdd) {
        const auto combos = pAdd->findChildren<QComboBox*>();
        combos.at(1)->setCurrentText("EEG 004");
        qobject_cast<QDialog*>(pAdd)->accept();
    });
    findAction(manager, "Add virtual channel")->trigger();
    QCOMPARE(model->rowCount(), 1);
    const VirtualChannelDefinition bipolar = model->virtualChannels().first();
    QCOMPARE(bipolar.kind, VirtualChannelKind::Bipolar);
    QCOMPARE(bipolar.primaryChannel, QStringLiteral("EEG 004"));
    QCOMPARE(bipolar.referenceChannels.size(), 1);
    QCOMPARE(bipolar.name, QStringLiteral("EEG 004-%1").arg(bipolar.referenceChannels.first()));

    // A weighted reference against the saved set, with one weight edited
    answerNextModal([](QWidget* pAdd) {
        const auto combos = pAdd->findChildren<QComboBox*>();
        combos.at(0)->setCurrentIndex(2);
        combos.at(1)->setCurrentText("EEG 010");
        combos.at(2)->setCurrentIndex(1);
        auto* weights = pAdd->findChild<QTableWidget*>();
        QCOMPARE(weights->rowCount(), 3);
        weights->item(1, 1)->setText("0.5");
        weights->item(2, 1)->setText("not a number");
        QCOMPARE(weights->item(2, 1)->text(), QStringLiteral("1"));
        qobject_cast<QDialog*>(pAdd)->accept();
    });
    findAction(manager, "Add virtual channel")->trigger();
    QCOMPARE(model->rowCount(), 2);
    const VirtualChannelDefinition weighted = model->virtualChannels().at(1);
    QCOMPARE(weighted.name, QStringLiteral("EEG 010-wref-frontal"));
    QCOMPARE(weighted.referenceSetName, QStringLiteral("frontal"));
    QCOMPARE(weighted.referenceChannels, (QStringList{"EEG 001", "EEG 002", "EEG 003"}));
    QCOMPARE(weighted.referenceWeights, (QVector<double>{1.0, 0.5, 1.0}));

    // Cancelling adds nothing
    answerNextModal([](QWidget* pAdd) { qobject_cast<QDialog*>(pAdd)->reject(); });
    findAction(manager, "Add virtual channel")->trigger();
    QCOMPARE(model->rowCount(), 2);

    // Saved and loaded back through the File menu
    const QString jsonPath = dir.filePath("sample_raw-virtchan.json");
    answerNextModal([jsonPath](QWidget* pModal) {
        auto* dialog = qobject_cast<QFileDialog*>(pModal);
        dialog->setDirectory(QFileInfo(jsonPath).absolutePath());
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(jsonPath).fileName());
        static_cast<QDialog*>(dialog)->accept();
    });
    findAction(window, "Save Virtual Channels...")->trigger();
    QVERIFY(QFile::exists(jsonPath));

    // Removing the selected channel, then restoring both from the file
    manager->getVirtualChannelTableView()->selectRow(0);
    findAction(manager, "Remove virtual channel")->trigger();
    QCOMPARE(model->rowCount(), 1);
    QCOMPARE(model->virtualChannels().first().name, weighted.name);
    answerNextModal([jsonPath](QWidget* pModal) {
        auto* dialog = qobject_cast<QFileDialog*>(pModal);
        dialog->setDirectory(QFileInfo(jsonPath).absolutePath());
        dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(jsonPath).fileName());
        static_cast<QDialog*>(dialog)->accept();
    });
    findAction(window, "Load Virtual Channels...")->trigger();
    QCOMPARE(model->rowCount(), 2);
    QCOMPARE(model->virtualChannels().at(1).referenceWeights, weighted.referenceWeights);
    window->hide();
}

//=============================================================================================================

void TestMneBrowseApp::rawViewRulerMenuShortcutsAndSettings()
{
    const QString rawPath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(rawPath))
        QSKIP("Sample test data not found");

    auto* window = makeWindow();
    window->resize(1200, 800);
    window->show();
    QVERIFY(QTest::qWaitForWindowExposed(window));
    window->applyCommandLineOptions(rawPath, QString(), -1.0, -1.0);
    DataWindow* dataWindow = window->dataWindow();
    QTRY_VERIFY_WITH_TIMEOUT(!dataWindow->stimEvents().empty(), 10000);
    RawView* view = dataWindow->getRawView();
    QVERIFY(view != nullptr);
    mne::viz::TraceBrowserClient& browser = view->browser();
    QCoreApplication::processEvents();

    // A right click on the time ruler opens the marker menu of the host
    const auto rulerMenu = [view, &browser]() -> QMenu* {
        const mne::viz::Rect ruler = browser.layout().ruler;
        const QPoint at(static_cast<int>(ruler.x + ruler.width / 2.0), static_cast<int>(ruler.y + ruler.height / 2.0));
        QTest::mouseClick(view->surfaceView(), Qt::RightButton, Qt::NoModifier, at);
        return view->findChild<QMenu*>();
    };
    const auto actionTexts = [](QMenu* menu) {
        QStringList texts;
        for (QAction* action : menu->actions()) {
            if (!action->isSeparator())
                texts << action->text();
        }
        return texts;
    };
    QPointer<QMenu> menu = rulerMenu();
    QVERIFY(menu);
    QCOMPARE(actionTexts(menu), QStringList{"Add Marker Here"});
    menu->actions().front()->trigger();
    menu->close();
    QTRY_VERIFY(!menu);
    QCOMPARE(browser.reference_markers().size(), std::size_t{1});

    // At the marker the menu offers to remove it and to clear all
    menu = rulerMenu();
    QVERIFY(menu);
    QCOMPARE(actionTexts(menu), (QStringList{"Add Marker Here", "Remove Nearest Marker", "Clear All Markers"}));
    menu->actions().back()->trigger();
    menu->close();
    QTRY_VERIFY(!menu);
    QVERIFY(browser.reference_markers().empty());

    // A shortcut of the browser updates the toolbar action
    QAction* crosshair = findAction(window, "Toggle crosshair (X)");
    QVERIFY(crosshair != nullptr);
    const bool crosshairOn = browser.crosshair_enabled();
    view->surfaceView()->setFocus();
    QTest::keyClick(view->surfaceView(), 'x');
    QCOMPARE(browser.crosshair_enabled(), !crosshairOn);
    QCOMPARE(crosshair->isChecked(), !crosshairOn);
    crosshair->trigger();
    QCOMPARE(browser.crosshair_enabled(), crosshairOn);

    // The window size is kept under the old settings keys
    const float windowSize = view->windowSize();
    view->setWindowSize(4.f);
    QCOMPARE(browser.window_seconds(), 4.0);
    QCOMPARE(QSettings().value("DataWindow/windowSizeSeconds").toFloat(), 4.f);
    view->setWindowSize(windowSize);

    // The image path draws the traces as shown
    const QImage image = view->renderToImage(QSize(300, 200));
    QCOMPARE(image.size(), QSize(300, 200));
    window->hide();
}

//=============================================================================================================

void TestMneBrowseApp::savesAndOpensProjects()
{
    const QString samplePath = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    if (!QFile::exists(samplePath))
        QSKIP("Sample test data not found");

    // Saving a project writes sidecars beside the raw, so work on a copy
    QTemporaryDir dir;
    const QString rawPath = dir.filePath("sample_raw.fif");
    QVERIFY(QFile::copy(samplePath, rawPath));
    const auto chooseFile = [](const QString& path) {
        answerNextModal([path](QWidget* pModal) {
            auto* dialog = qobject_cast<QFileDialog*>(pModal);
            dialog->setDirectory(QFileInfo(path).absolutePath());
            dialog->findChild<QLineEdit*>(QStringLiteral("fileNameEdit"))->setText(QFileInfo(path).fileName());
            static_cast<QDialog*>(dialog)->accept();
        });
    };
    const auto openWindow = []() {
        auto* window = makeWindow();
        window->resize(1200, 800);
        window->show();
        return window;
    };
    const int nchan = mne::read_raw_fif(rawPath.toStdString()).value().info.nchan;

    // A binary project embeds the recording
    auto* first = openWindow();
    QVERIFY(QTest::qWaitForWindowExposed(first));
    first->applyCommandLineOptions(rawPath, QString(), -1.0, -1.0);
    const QString mnxPath = dir.filePath("study.mnx");
    chooseFile(mnxPath);
    findAction(first, QStringLiteral("Save Project (.mna/.mnx)..."))->trigger();
    const mne::Project mnx = mne::MnaFile::read(mne::path_from_utf8(mnxPath.toStdString())).value();
    QCOMPARE(mnx.subjects.size(), std::size_t(1));
    const mne::ProjectFileRef& rawRef = mnx.subjects[0].sessions[0].recordings[0].files.front();
    QCOMPARE(rawRef.role, mne::ProjectFileRole::Raw);
    QVERIFY(rawRef.embedded);
    QCOMPARE(static_cast<qint64>(rawRef.data.size()), QFileInfo(rawPath).size());
    // The events detected on load travel with it, like mne.find_events(raw, "STI 014") (mne 1.11.0)
    mne::ProjectFileRef eventRef;
    for (const mne::ProjectFileRef& ref : mnx.subjects[0].sessions[0].recordings[0].files) {
        if (ref.role == mne::ProjectFileRole::Event)
            eventRef = ref;
    }
    const std::filesystem::path eventFile = mne::path_from_utf8(dir.filePath("embedded-eve.fif").toStdString());
    QVERIFY(eventRef.extract(eventFile));
    const mne::Events events = mne::read_events_fif(eventFile).value();
    QCOMPARE(events.num_events(), 25);
    QCOMPARE(events.events.row(0), Eigen::RowVector3i(13988, 0, 2));
    first->hide();

    // Opened again it shows the same recording, extracted from the project
    auto* second = openWindow();
    QVERIFY(QTest::qWaitForWindowExposed(second));
    chooseFile(mnxPath);
    findAction(second, QStringLiteral("Open Project (.mna/.mnx)..."))->trigger();
    QVERIFY(second->dataWindow()->fiffInfo());
    QCOMPARE(second->dataWindow()->fiffInfo()->nchan, nchan);

    // Saved as a JSON project, the recording must live next to the project, not in the session's temp dir
    const QString mnaPath = dir.filePath("study.mna");
    chooseFile(mnaPath);
    findAction(second, QStringLiteral("Save Project (.mna/.mnx)..."))->trigger();
    second->hide();
    const mne::Project mna = mne::MnaFile::read(mne::path_from_utf8(mnaPath.toStdString())).value();
    const mne::ProjectFileRef& mnaRaw = mna.subjects[0].sessions[0].recordings[0].files.front();
    QVERIFY(!mnaRaw.embedded);
    const QString referenced = QDir(dir.path()).absoluteFilePath(QString::fromStdString(mnaRaw.path));
    QVERIFY2(QFileInfo(referenced).absolutePath() == QFileInfo(mnaPath).absolutePath(), mnaRaw.path.c_str());
    QCOMPARE(QFileInfo(referenced).size(), QFileInfo(rawPath).size());

    auto* third = openWindow();
    QVERIFY(QTest::qWaitForWindowExposed(third));
    chooseFile(mnaPath);
    findAction(third, QStringLiteral("Open Project (.mna/.mnx)..."))->trigger();
    QVERIFY(third->dataWindow()->fiffInfo());
    QCOMPARE(third->dataWindow()->fiffInfo()->nchan, nchan);
    third->hide();
    QCoreApplication::processEvents();

#ifdef Q_OS_UNIX
    // A project saved through a symlinked folder still finds a recording that sits outside of it
    QVERIFY(QDir(dir.path()).mkpath("elsewhere/real"));
    QVERIFY(QFile::link(dir.filePath("elsewhere/real"), dir.filePath("link")));
    const QString linkedPath = dir.filePath("link/linked.mna");
    auto* fourth = openWindow();
    QVERIFY(QTest::qWaitForWindowExposed(fourth));
    fourth->applyCommandLineOptions(rawPath, QString(), -1.0, -1.0);
    chooseFile(linkedPath);
    findAction(fourth, QStringLiteral("Save Project (.mna/.mnx)..."))->trigger();
    fourth->hide();

    auto* fifth = openWindow();
    QVERIFY(QTest::qWaitForWindowExposed(fifth));
    // Record and dismiss a warning, should one come, so a failure does not block the test
    QString warning;
    QTimer warningWatch;
    connect(&warningWatch, &QTimer::timeout, [&warning]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            warning = box->text();
            box->accept();
        }
    });
    warningWatch.start(10);
    chooseFile(linkedPath);
    findAction(fifth, QStringLiteral("Open Project (.mna/.mnx)..."))->trigger();
    warningWatch.stop();
    QVERIFY2(warning.isEmpty(), qPrintable(warning));
    QVERIFY(fifth->dataWindow()->fiffInfo());
    QCOMPARE(fifth->dataWindow()->fiffInfo()->nchan, nchan);
    fifth->hide();
    QCoreApplication::processEvents();
#endif
}

QTEST_MAIN(TestMneBrowseApp)
#include "test_mne_browse_app.moc"