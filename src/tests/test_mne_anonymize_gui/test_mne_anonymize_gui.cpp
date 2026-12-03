//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_mne_anonymize_gui.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Drives the main window of mne_anonymize_gui: read a file, set options, anonymize.
 *
 *           Reference values are generated with MNE-Python 1.11 by test_mne_anonymize/data/make_anonymize_oracle.py.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "mainwindow.h"
#include "settingscontrollergui.h"
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_id.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDateTimeEdit>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QtTest>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace MNEANONYMIZE;

namespace
{

MainWindow* mainWindow()
{
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (auto* window = qobject_cast<MainWindow*>(widget)) {
            return window;
        }
    }
    return nullptr;
}

template<typename T>
T* child(const char* name)
{
    MainWindow* window = mainWindow();
    return window ? window->findChild<T*>(QString::fromLatin1(name)) : nullptr;
}

// Writes a small FIFF file with a subject block.
bool writeSubjectFile(const QString& path)
{
    const std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(path.toStdU16String());
    if (!stream) {
        return false;
    }
    stream->start_block(FIFFB_MEAS);
    stream->start_block(FIFFB_SUBJECT);
    stream->write_string(FIFF_SUBJ_FIRST_NAME, "Jane");
    stream->write_string(FIFF_SUBJ_LAST_NAME, "Doe");
    stream->write_string(FIFF_SUBJ_HIS_ID, "patient-1");
    stream->end_block(FIFFB_SUBJECT);
    stream->end_block(FIFFB_MEAS);
    stream->end_file();
    return true;
}

std::optional<std::string> stringTag(const QString& file, fiff_int_t kind)
{
    FIFFStream stream(file.toStdU16String());
    if (!stream.open()) {
        return std::nullopt;
    }
    std::optional<FIFFTag> tag;
    while ((tag = stream.read_tag()) && tag->kind != kind) {
    }
    if (!tag) {
        return std::nullopt;
    }
    return tag->to_string();
}

// Answers the next modal dialog: picks @p file in a file dialog, or closes a message box and records its text.
void answerNextDialog(const QString& file, QString* messageText)
{
    QTimer::singleShot(0, [file, messageText]() {
        QWidget* modal = QApplication::activeModalWidget();
        if (auto* dialog = qobject_cast<QFileDialog*>(modal)) {
            if (file.isEmpty()) {
                dialog->reject();
            } else {
                dialog->selectFile(file);
                QMetaObject::invokeMethod(dialog, "accept");
            }
        } else if (auto* box = qobject_cast<QMessageBox*>(modal)) {
            if (messageText) {
                *messageText = box->text();
            }
            box->accept();
        } else {
            answerNextDialog(file, messageText);
        }
    });
}

// The value of the first integer or Julian tag of @p kind in @p file
std::optional<fiff_int_t> intTag(const QString& file, fiff_int_t kind)
{
    FIFFStream stream(file.toStdU16String());
    if (!stream.open()) {
        return std::nullopt;
    }
    std::optional<FIFFTag> tag;
    while ((tag = stream.read_tag()) && tag->kind != kind) {
    }
    if (!tag || tag->size() < sizeof(fiff_int_t)) {
        return std::nullopt;
    }
    fiff_int_t value = 0;
    std::memcpy(&value, tag->data(), sizeof(fiff_int_t));
    return value;
}

// The input file and the MNE-Python oracle of test_mne_anonymize (data/make_anonymize_oracle.py)
QString dataPath(const QString& name)
{
    return QStringLiteral(ANONYMIZE_DATA_DIR "/") + name;
}

QJsonObject oracleInput()
{
    QFile file(dataPath("anonymize_oracle.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object()["input"].toObject();
}

// The Julian day number of 2000-01-01, the birthday mne_anonymize writes by default
constexpr fiff_int_t kJulianDay2000 = 2451545;

// Writes a FIFF file with the project, MNE environment and MRI tags that MNE-Python does not write, and IDs above 99
bool writeProjectFile(const QString& path)
{
    const std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(path.toStdU16String());
    if (!stream) {
        return false;
    }
    stream->start_block(FIFFB_MEAS);
    stream->start_block(FIFFB_MEAS_INFO);
    stream->start_block(FIFFB_PROJECT);
    const fiff_int_t projectId = 4242;
    stream->write_int(FIFF_PROJ_ID, &projectId);
    stream->write_string(FIFF_PROJ_AIM, "Find Jane");
    stream->write_string(FIFF_PROJ_PERSONS, "Alice, Bob");
    stream->write_string(FIFF_PROJ_COMMENT, "Pilot");
    stream->end_block(FIFFB_PROJECT);
    stream->start_block(FIFFB_SUBJECT);
    const fiff_int_t subjectId = 123456;
    stream->write_int(FIFF_SUBJ_ID, &subjectId);
    const float height = 185.5f;
    stream->write_float(FIFF_SUBJ_HEIGHT, &height);
    stream->write_string(FIFF_SUBJ_COMMENT, "allergic to latex");
    stream->end_block(FIFFB_SUBJECT);
    stream->end_block(FIFFB_MEAS_INFO);
    stream->start_block(FIFFB_MNE_ENV);
    stream->write_string(FIFF_MNE_ENV_WORKING_DIR, "/home/jane");
    stream->write_string(FIFF_MNE_ENV_COMMAND_LINE, "mne_process_raw --raw jane.fif");
    stream->end_block(FIFFB_MNE_ENV);
    stream->start_block(FIFFB_MRI_SLICE);
    const std::array<fiff_int_t, 4> pixels{1, 2, 3, 4};
    stream->write_int(FIFF_MRI_PIXEL_DATA, pixels.data(), 4);
    stream->end_block(FIFFB_MRI_SLICE);
    stream->end_block(FIFFB_MEAS);
    stream->end_file();
    return true;
}

// Clicks @p button; a message box that opens meanwhile is closed, so that it fails the test instead of blocking it
QString clickWithoutDialog(QAbstractButton* button)
{
    QString text;
    QTimer timer;
    timer.setInterval(20);
    QObject::connect(&timer, &QTimer::timeout, [&text]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            text = box->text();
            box->reject();
        }
    });
    timer.start();
    QTest::mouseClick(button, Qt::LeftButton);
    return text;
}

std::vector<std::string> arguments(const QStringList& list)
{
    std::vector<std::string> args{"mne_anonymize_gui"};
    for (const QString& argument : list) {
        args.push_back(argument.toStdString());
    }
    return args;
}

/** The main window with its controller, as main() of mne_anonymize_gui sets them up. */
struct Gui
{
    explicit Gui(const std::vector<std::string>& args)
    : controller(args, window)
    {
        window.setController(controller);
        window.show();
    }
    Gui(const Gui&) = delete;
    Gui& operator=(const Gui&) = delete;

    MainWindow window;                /**< The window. */
    SettingsControllerGui controller; /**< Its controller. */
};

/** A view without a window: records what the controller shows. */
class RecordingView : public SettingsControllerGui::View
{
public:
    void showInFile(const std::string& path) override
    {
        inFile = path;
    }
    void showOutFile(const std::string& path) override
    {
        outFile = path;
    }
    void showOptions(const SettingsControllerGui::Options& shown) override
    {
        options = shown;
    }
    void showStatus(const std::string& message, int /*timeoutMs*/) override
    {
        status = message;
    }
    void showPopup(const std::string& message) override
    {
        popup = message;
    }
    void clearInputInfo() override
    {
        firstName.clear();
    }
    void showInputInfo() override
    {
        ++inputInfoShown;
    }
    void showOutputFileReady() override
    {
        ++outputReady;
    }
    FiffAnonymizerCallbacks inputInfoCallbacks() override
    {
        FiffAnonymizerCallbacks callbacks;
        callbacks.readingSubjectFirstName = [this](const std::string& name) {
            firstName = name;
        };
        return callbacks;
    }

    std::string inFile;                                    /**< Input file shown. */
    std::string outFile;                                   /**< Output file shown. */
    std::optional<SettingsControllerGui::Options> options; /**< Options shown. */
    std::string status;                                    /**< Last status message. */
    std::string popup;                                     /**< Last popup message. */
    std::string firstName;                                 /**< First name read from the input file. */
    int inputInfoShown = 0;                                /**< Times the input information was shown. */
    int outputReady = 0;                                   /**< Times the output file was reported ready. */
};

} // namespace

//=============================================================================================================
/**
 * Tests the graphical user interface of mne_anonymize.
 */
class TestMneAnonymizeGui : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testPresetsFromCommandLine();
    void testReadDataShowsTheInput();
    void testReadDataShowsProjectAndEnvironment();
    void testMneEnvironmentCheckBox();
    void testOutputDirectory();
    void testDefaultOutputFromCommandLine();
    void testFailedAnonymizationIsReported();
    void testRunAndClose();
    void testNoGuiOption();
    void testReadAndAnonymize();
    void testInvalidPathsAreRejected();
    void testFileDialogs();
    void testAnonymizeWithoutFilesAsksForThem();
    void testOptionsPanelAndNarrowWindow();
    void testControllerWithoutWindow();
    void testControllerWithoutFiles();
    void cleanup();
};

//=============================================================================================================

void TestMneAnonymizeGui::initTestCase()
{
    // mne_anonymize_gui keeps no settings; should it ever, they must not come from or go to the user's
    QCoreApplication::setOrganizationName("MNE-CPP-Tests");
    QCoreApplication::setApplicationName("test_mne_anonymize_gui");
    QSettings().clear();
}

//=============================================================================================================

void TestMneAnonymizeGui::cleanup()
{
    QApplication::closeAllWindows();
    QCoreApplication::processEvents();
}

//=============================================================================================================

void TestMneAnonymizeGui::testPresetsFromCommandLine()
{
    QTemporaryDir dir;
    const QString fileIn = dir.filePath("subject.fif");
    QVERIFY(writeSubjectFile(fileIn));

    Gui gui(arguments({"--in", fileIn, "--brute", "--his", "his-from-cli",
                       "--measurement_date_offset", "3", "--subject_birthday_offset", "5"}));
    QVERIFY(mainWindow());
    mainWindow()->resize(1200, 800);
    QCoreApplication::processEvents();

    QCOMPARE(child<QLineEdit>("lineEditInFile")->text(), QFileInfo(fileIn).absoluteFilePath());
    QVERIFY(child<QCheckBox>("checkBoxBruteMode")->isChecked());
    QCOMPARE(child<QLineEdit>("lineEditSubjectHisId")->text(), QString("his-from-cli"));
    QVERIFY(child<QCheckBox>("checkBoxMeasurementDateOffset")->isChecked());
    QCOMPARE(child<QSpinBox>("spinBoxMeasurementDateOffset")->value(), 3);
    QVERIFY(child<QCheckBox>("checkBoxBirthdayDateOffset")->isChecked());
    QCOMPARE(child<QSpinBox>("spinBoxBirthdayDateOffset")->value(), 5);
}

//=============================================================================================================

void TestMneAnonymizeGui::testReadAndAnonymize()
{
    QTemporaryDir dir;
    const QString fileIn = dir.filePath("subject.fif");
    QVERIFY(writeSubjectFile(fileIn));

    Gui gui(arguments({"--in", fileIn}));
    MainWindow* window = mainWindow();
    QVERIFY(window);
    window->resize(1200, 800);

    child<QCheckBox>("checkBoxShowOptions")->setChecked(true);
    QTest::mouseClick(child<QPushButton>("pushButtonReadData"), Qt::LeftButton);
    QCOMPARE(child<QLineEdit>("lineEditSubjectFirstNameExtra")->text(), QString("Jane"));
    QCOMPARE(child<QLineEdit>("lineEditSubjectLastNameExtra")->text(), QString("Doe"));
    QCOMPARE(child<QLineEdit>("lineEditSubjectHisIdExtra")->text(), QString("patient-1"));

    child<QCheckBox>("checkBoxBruteMode")->setChecked(true);
    child<QCheckBox>("checkBoxBruteMode")->setChecked(false);
    child<QDateTimeEdit>("dateTimeMeasurementDate")->setDateTime(QDateTime(QDate(2001, 2, 3), QTime(4, 5, 6)));
    child<QCheckBox>("checkBoxMeasurementDateOffset")->setChecked(true);
    child<QSpinBox>("spinBoxMeasurementDateOffset")->setValue(7);
    child<QCheckBox>("checkBoxMeasurementDateOffset")->setChecked(false);
    child<QDateEdit>("dateEditBirthdayDate")->setDate(QDate(1990, 6, 7));
    child<QCheckBox>("checkBoxBirthdayDateOffset")->setChecked(true);
    child<QSpinBox>("spinBoxBirthdayDateOffset")->setValue(9);
    child<QCheckBox>("checkBoxBirthdayDateOffset")->setChecked(false);

    QLineEdit* hisId = child<QLineEdit>("lineEditSubjectHisId");
    hisId->setText("his-from-gui");
    emit hisId->editingFinished();

    QLineEdit* outFile = child<QLineEdit>("lineEditOutFile");
    const QString fileOut = QFileInfo(dir.filePath("chosen.fif")).absoluteFilePath();
    outFile->setText(fileOut);
    emit outFile->editingFinished();

    QTest::mouseClick(child<QPushButton>("pushButtonAnonymizeFile"), Qt::LeftButton);

    QVERIFY(QFileInfo::exists(fileOut));
    QCOMPARE(window->statusBar()->currentMessage(), QString("Your file is ready!"));
    QCOMPARE(stringTag(fileOut, FIFF_SUBJ_HIS_ID), std::optional<std::string>("his-from-gui"));
    QCOMPARE(stringTag(fileOut, FIFF_SUBJ_FIRST_NAME), std::optional<std::string>("mne_anonymize"));
    // The temporary file written while reading the input data is removed again
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 2);
}

//=============================================================================================================

void TestMneAnonymizeGui::testInvalidPathsAreRejected()
{
    QTemporaryDir dir;
    const QString fileIn = QFileInfo(dir.filePath("subject.fif")).absoluteFilePath();
    QVERIFY(writeSubjectFile(fileIn));

    Gui gui(arguments({"--in", fileIn}));
    QVERIFY(mainWindow());
    mainWindow()->resize(1200, 800);

    QLineEdit* inFile = child<QLineEdit>("lineEditInFile");
    QLineEdit* outFile = child<QLineEdit>("lineEditOutFile");
    const QString defaultOut = outFile->text();

    inFile->setText(dir.path());
    emit inFile->editingFinished();
    QCOMPARE(inFile->text(), fileIn);
    QVERIFY(mainWindow()->statusBar()->currentMessage().contains("directory"));

    inFile->setText(dir.filePath("subject.txt"));
    emit inFile->editingFinished();
    QCOMPARE(inFile->text(), fileIn);

    inFile->setText(dir.filePath("missing.fif"));
    emit inFile->editingFinished();
    QCOMPARE(inFile->text(), fileIn);

    outFile->setText(dir.filePath("out.txt"));
    emit outFile->editingFinished();
    QCOMPARE(outFile->text(), defaultOut);

    outFile->setText(dir.path());
    emit outFile->editingFinished();
    QVERIFY(outFile->text().endsWith("subject_anonymized.fif"));
}

//=============================================================================================================

void TestMneAnonymizeGui::testFileDialogs()
{
    QTemporaryDir dir;
    const QString fileIn = QFileInfo(dir.filePath("subject.fif")).absoluteFilePath();
    QVERIFY(writeSubjectFile(fileIn));
    const QString fileOut = QFileInfo(dir.filePath("picked_out.fif")).absoluteFilePath();

    Gui gui(arguments({}));
    QVERIFY(mainWindow());
    mainWindow()->resize(1200, 800);

    answerNextDialog(fileIn, nullptr);
    QTest::mouseClick(child<QToolButton>("openInFileWindowButton"), Qt::LeftButton);
    QCOMPARE(child<QLineEdit>("lineEditInFile")->text(), fileIn);
    QCOMPARE(child<QLineEdit>("lineEditOutFile")->text(), QFileInfo(dir.filePath("subject_anonymized.fif")).absoluteFilePath());

    answerNextDialog(fileOut, nullptr);
    QTest::mouseClick(child<QToolButton>("openOutFileWindowButton"), Qt::LeftButton);
    QCOMPARE(child<QLineEdit>("lineEditOutFile")->text(), fileOut);

    // Cancelling keeps the paths
    answerNextDialog(QString(), nullptr);
    QTest::mouseClick(child<QToolButton>("openInFileWindowButton"), Qt::LeftButton);
    QCOMPARE(child<QLineEdit>("lineEditInFile")->text(), fileIn);

    QString about;
    answerNextDialog(QString(), &about);
    QTest::mouseClick(child<QToolButton>("moreInfoButton"), Qt::LeftButton);
    QVERIFY(about.contains("mne_anonymize"));
}

//=============================================================================================================

void TestMneAnonymizeGui::testAnonymizeWithoutFilesAsksForThem()
{
    Gui gui(arguments({}));
    QVERIFY(mainWindow());

    QString message;
    answerNextDialog(QString(), &message);
    QTest::mouseClick(child<QPushButton>("pushButtonAnonymizeFile"), Qt::LeftButton);
    QCOMPARE(message, QString("Please specify a valid input file first."));

    message.clear();
    answerNextDialog(QString(), &message);
    child<QCheckBox>("checkBoxShowOptions")->setChecked(true);
    QTest::mouseClick(child<QPushButton>("pushButtonReadData"), Qt::LeftButton);
    QCOMPARE(message, QString("Cannot read data. Please select a valid input file first."));
}

//=============================================================================================================

void TestMneAnonymizeGui::testOptionsPanelAndNarrowWindow()
{
    QTemporaryDir dir;
    const QString fileIn = QFileInfo(dir.filePath("subject.fif")).absoluteFilePath();
    QVERIFY(writeSubjectFile(fileIn));

    Gui gui(arguments({"--in", fileIn}));
    MainWindow* window = mainWindow();
    QVERIFY(window);

    QCheckBox* showOptions = child<QCheckBox>("checkBoxShowOptions");
    showOptions->setChecked(true);
    QVERIFY(!child<QPushButton>("pushButtonReadData")->isHidden());
    showOptions->setChecked(false);
    QVERIFY(child<QPushButton>("pushButtonReadData")->isHidden());

    // A narrow window shortens the paths, a wide one shows them in full
    window->setMinimumWidth(0);
    window->resize(200, window->height());
    QCoreApplication::processEvents();
    QVERIFY(child<QLineEdit>("lineEditInFile")->text().startsWith("(...)/"));
    window->resize(1600, window->height());
    QCoreApplication::processEvents();
    QCOMPARE(child<QLineEdit>("lineEditInFile")->text(), fileIn);
}

//=============================================================================================================

void TestMneAnonymizeGui::testReadDataShowsTheInput()
{
    // The fields of the input file, as MNE-Python reads them, and an anonymization with the options of the window
    const QJsonObject input = oracleInput();
    QVERIFY(!input.isEmpty());
    const QJsonObject subject = input["subject_info"].toObject();
    QTemporaryDir dir;
    const QString fileIn = QFileInfo(dir.filePath("phi_raw.fif")).absoluteFilePath();
    QVERIFY(QFile::copy(dataPath("phi_raw.fif"), fileIn));

    Gui gui(arguments({"--in", fileIn}));
    MainWindow* window = mainWindow();
    QVERIFY(window);
    window->resize(1200, 800);
    child<QCheckBox>("checkBoxShowOptions")->setChecked(true);
    QCOMPARE(clickWithoutDialog(child<QPushButton>("pushButtonReadData")), QString());
    QCOMPARE(window->statusBar()->currentMessage(), QString("Input file information read correctly."));

    QCOMPARE(child<QLineEdit>("lineEditIdFileVersionExtra")->text(), QString("1.4"));
    const QJsonArray machid = input["file_id"].toObject()["machid"].toArray();
    FIFFId fileId;
    fileId.machid[0] = machid[0].toInt();
    fileId.machid[1] = machid[1].toInt();
    QCOMPARE(child<QLineEdit>("lineEditIdMACAddressExtra")->text(), QString::fromStdString(fileId.toMachidString()));
    // The last ID of the file is the measurement ID
    QCOMPARE(child<QDateTimeEdit>("dateTimeIdMeasurementDateExtra")->dateTime().toSecsSinceEpoch(),
             static_cast<qint64>(input["meas_id"].toObject()["secs"].toInt()));
    QCOMPARE(child<QDateTimeEdit>("dateTimeFileMeasurementDateExtra")->dateTime().toSecsSinceEpoch(),
             static_cast<qint64>(input["meas_date"].toArray()[0].toInt()));
    QCOMPARE(child<QLineEdit>("lineEditFileExperimenterExtra")->text(), input["experimenter"].toString());
    QCOMPARE(child<QPlainTextEdit>("plainTextFileCommentExtra")->toPlainText(), input["description"].toString());
    QCOMPARE(child<QSpinBox>("spinBoxSubjectIDExtra")->value(), subject["id"].toInt());
    QCOMPARE(child<QLineEdit>("lineEditSubjectFirstNameExtra")->text(), subject["first_name"].toString());
    QCOMPARE(child<QLineEdit>("lineEditSubjectMiddleNameExtra")->text(), subject["middle_name"].toString());
    QCOMPARE(child<QLineEdit>("lineEditSubjectLastNameExtra")->text(), subject["last_name"].toString());
    QCOMPARE(child<QDateEdit>("dateEditSubjectBirthdayExtra")->date(), QDate::fromJulianDay(subject["birthday"].toInt()));
    QCOMPARE(child<QComboBox>("comboBoxSubjectSexExtra")->currentIndex(), subject["sex"].toInt());
    QCOMPARE(child<QComboBox>("comboBoxSubjectHandExtra")->currentIndex(), subject["hand"].toInt());
    QCOMPARE(child<QDoubleSpinBox>("doubleSpinBoxSubjectWeightExtra")->value(), subject["weight"].toDouble());
    QCOMPARE(child<QDoubleSpinBox>("doubleSpinBoxSubjectHeightExtra")->value(), subject["height"].toDouble());
    QCOMPARE(child<QLineEdit>("lineEditSubjectHisIdExtra")->text(), subject["his_id"].toString());
    QCOMPARE(child<QSpinBox>("spinBoxProjectIDExtra")->value(), input["proj_id"].toInt());
    QCOMPARE(child<QLineEdit>("lineEditProjectNameExtra")->text(), input["proj_name"].toString());
    QVERIFY(child<QLabel>("labelSubjectMriDataFoundExtra")->isHidden());

    // Reading the subject's birthday leaves the birthday the output gets
    QCOMPARE(child<QDateEdit>("dateEditBirthdayDate")->date(), QDate(2000, 1, 1));
    const QString fileOut = QFileInfo(dir.filePath("phi_raw_anonymized.fif")).absoluteFilePath();
    QCOMPARE(child<QLineEdit>("lineEditOutFile")->text(), fileOut);
    QCOMPARE(clickWithoutDialog(child<QPushButton>("pushButtonAnonymizeFile")), QString());
    QCOMPARE(window->statusBar()->currentMessage(), QString("Your file is ready!"));
    QCOMPARE(intTag(fileOut, FIFF_SUBJ_BIRTH_DAY), std::optional<fiff_int_t>(kJulianDay2000));
    QCOMPARE(stringTag(fileOut, FIFF_SUBJ_FIRST_NAME), std::optional<std::string>("mne_anonymize"));
    QCOMPARE(stringTag(fileOut, FIFF_DEVICE_SERIAL), std::optional<std::string>("mne_anonymize"));
}

//=============================================================================================================

void TestMneAnonymizeGui::testReadDataShowsProjectAndEnvironment()
{
    QTemporaryDir dir;
    const QString fileIn = QFileInfo(dir.filePath("project.fif")).absoluteFilePath();
    QVERIFY(writeProjectFile(fileIn));

    Gui gui(arguments({"--in", fileIn}));
    MainWindow* window = mainWindow();
    QVERIFY(window);
    child<QCheckBox>("checkBoxShowOptions")->setChecked(true);
    QCOMPARE(clickWithoutDialog(child<QPushButton>("pushButtonReadData")), QString());

    QCOMPARE(child<QSpinBox>("spinBoxSubjectIDExtra")->value(), 123456);
    QCOMPARE(child<QDoubleSpinBox>("doubleSpinBoxSubjectHeightExtra")->value(), 185.5);
    QCOMPARE(child<QSpinBox>("spinBoxProjectIDExtra")->value(), 4242);
    QCOMPARE(child<QLineEdit>("lineEditProjectAimExtra")->text(), QString("Find Jane"));
    QCOMPARE(child<QLineEdit>("lineEditProjectPersonsExtra")->text(), QString("Alice, Bob"));
    QCOMPARE(child<QPlainTextEdit>("plainTextEditProjectCommentExtra")->toPlainText(), QString("Pilot"));
    QCOMPARE(child<QLineEdit>("lineEditSubjectCommentExtra")->text(), QString("allergic to latex"));
    QCOMPARE(child<QLineEdit>("lineEditMNEEnvironmentWorkingDirExtra")->text(), QString("/home/jane"));
    QCOMPARE(child<QLineEdit>("lineEditMNEEnvironmentCommandExtra")->text(), QString("mne_process_raw --raw jane.fif"));
    QVERIFY(!child<QLabel>("labelSubjectMriDataFoundExtra")->isHidden());
}

//=============================================================================================================

void TestMneAnonymizeGui::testMneEnvironmentCheckBox()
{
    QTemporaryDir dir;
    const QString fileIn = QFileInfo(dir.filePath("project.fif")).absoluteFilePath();
    const QString fileOut = QFileInfo(dir.filePath("project_anonymized.fif")).absoluteFilePath();
    QVERIFY(writeProjectFile(fileIn));

    {
        // Unchecked, the MNE environment is kept
        Gui gui(arguments({"--in", fileIn}));
        QVERIFY(!child<QCheckBox>("checkBoxMNEEnvironment")->isChecked());
        QCOMPARE(clickWithoutDialog(child<QPushButton>("pushButtonAnonymizeFile")), QString());
        QCOMPARE(stringTag(fileOut, FIFF_MNE_ENV_WORKING_DIR), std::optional<std::string>("/home/jane"));

        // Checked, it is anonymized
        child<QCheckBox>("checkBoxMNEEnvironment")->setChecked(true);
        QCOMPARE(clickWithoutDialog(child<QPushButton>("pushButtonAnonymizeFile")), QString());
        QCOMPARE(stringTag(fileOut, FIFF_MNE_ENV_WORKING_DIR), std::optional<std::string>("mne_anonymize"));
        QCOMPARE(stringTag(fileOut, FIFF_MNE_ENV_COMMAND_LINE), std::optional<std::string>("mne_anonymize"));
    }

    // --mne_environment checks it
    Gui gui(arguments({"--in", fileIn, "--mne_environment"}));
    QVERIFY(child<QCheckBox>("checkBoxMNEEnvironment")->isChecked());
}

//=============================================================================================================

void TestMneAnonymizeGui::testOutputDirectory()
{
    // An output directory takes the default name of the output file in that directory
    QTemporaryDir dir;
    QVERIFY(QDir(dir.path()).mkdir("out"));
    const QString fileIn = QFileInfo(dir.filePath("subject.fif")).absoluteFilePath();
    QVERIFY(writeSubjectFile(fileIn));
    const QString outDir = QFileInfo(dir.filePath("out")).absoluteFilePath();
    const QString fileOut = QDir(outDir).filePath("subject_anonymized.fif");

    Gui gui(arguments({"--in", fileIn}));
    QVERIFY(mainWindow());
    mainWindow()->resize(1200, 800);
    QLineEdit* outFile = child<QLineEdit>("lineEditOutFile");
    outFile->setText(outDir);
    emit outFile->editingFinished();
    QCOMPARE(outFile->text(), fileOut);

    QCOMPARE(clickWithoutDialog(child<QPushButton>("pushButtonAnonymizeFile")), QString());
    QCOMPARE(stringTag(fileOut, FIFF_SUBJ_FIRST_NAME), std::optional<std::string>("mne_anonymize"));
}

//=============================================================================================================

void TestMneAnonymizeGui::testDefaultOutputFromCommandLine()
{
    // With --in the output file is the default one, as on the command line; reading the data keeps it
    QTemporaryDir dir;
    const QString fileIn = QFileInfo(dir.filePath("subject.fif")).absoluteFilePath();
    QVERIFY(writeSubjectFile(fileIn));
    const QString fileOut = QFileInfo(dir.filePath("subject_anonymized.fif")).absoluteFilePath();

    Gui gui(arguments({"--in", fileIn}));
    MainWindow* window = mainWindow();
    QVERIFY(window);
    window->resize(1200, 800);
    QCOMPARE(child<QLineEdit>("lineEditOutFile")->text(), fileOut);
    child<QCheckBox>("checkBoxShowOptions")->setChecked(true);
    QCOMPARE(clickWithoutDialog(child<QPushButton>("pushButtonReadData")), QString());
    QCOMPARE(clickWithoutDialog(child<QPushButton>("pushButtonAnonymizeFile")), QString());
    QCOMPARE(window->statusBar()->currentMessage(), QString("Your file is ready!"));
    QCOMPARE(stringTag(fileOut, FIFF_SUBJ_HIS_ID), std::optional<std::string>("mne_anonymize"));
}

//=============================================================================================================

void TestMneAnonymizeGui::testFailedAnonymizationIsReported()
{
    QTemporaryDir dir;
    const QString fileIn = QFileInfo(dir.filePath("subject.fif")).absoluteFilePath();
    QVERIFY(writeSubjectFile(fileIn));

    Gui gui(arguments({"--in", fileIn, "--out", dir.filePath("no/such/dir/out.fif")}));
    MainWindow* window = mainWindow();
    QVERIFY(window);
    QCOMPARE(clickWithoutDialog(child<QPushButton>("pushButtonAnonymizeFile")),
             QString("The input file could not be anonymized into the output file."));
    QVERIFY(window->statusBar()->currentMessage() != QString("Your file is ready!"));
}

//=============================================================================================================

void TestMneAnonymizeGui::testRunAndClose()
{
    Gui gui(arguments({}));
    MainWindow* window = mainWindow();
    QVERIFY(window);
    QCOMPARE(gui.controller.run(), 0);
    QVERIFY(window->close());
    QVERIFY(!window->isVisible());
}

//=============================================================================================================

void TestMneAnonymizeGui::testNoGuiOption()
{
    // The command-line version is mne_anonymize; mne_anonymize_gui refuses --no-gui
    const QString binDir = QCoreApplication::applicationDirPath() + "/../bin/";
    QString path;
    for (const QString& candidate : {binDir + "mne_anonymize_gui.app/Contents/MacOS/mne_anonymize_gui",
                                     binDir + "mne_anonymize_gui.exe", binDir + "mne_anonymize_gui"}) {
        if (QFileInfo(candidate).isFile()) {
            path = candidate;
            break;
        }
    }
    if (path.isEmpty()) {
        QSKIP("mne_anonymize_gui is not built");
    }
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(path, {"--no-gui"});
    QVERIFY(process.waitForFinished(30000));
    QCOMPARE(process.exitStatus(), QProcess::NormalExit);
    QCOMPARE(process.exitCode(), 1);
    QVERIFY(QString::fromUtf8(process.readAll()).contains("for the command-line version run mne_anonymize"));
}

//=============================================================================================================

void TestMneAnonymizeGui::testControllerWithoutWindow()
{
    // The controller checks the files, reads and anonymizes without a window
    QTemporaryDir dir;
    const QString fileIn = QFileInfo(dir.filePath("subject.fif")).absoluteFilePath();
    QVERIFY(writeSubjectFile(fileIn));
    QVERIFY(QDir(dir.path()).mkdir("out"));
    RecordingView view;
    SettingsControllerGui controller(arguments({"--in", fileIn, "--his", "his-from-cli", "--measurement_date_offset", "3"}), view);
    controller.showInitialState();
    QCOMPARE(QString::fromStdString(view.inFile), fileIn);
    QCOMPARE(QString::fromStdString(view.outFile), QFileInfo(dir.filePath("subject_anonymized.fif")).absoluteFilePath());
    QVERIFY(view.options);
    QVERIFY(view.options->useMeasurementDateOffset);
    QCOMPARE(view.options->measurementDateOffset, 3);
    QCOMPARE(view.options->subjectHisId, std::optional<std::string>("his-from-cli"));
    QCOMPARE(view.status, std::string("Ready."));

    view.inFile.clear();
    controller.fileInChanged(dir.path().toStdString());
    QCOMPARE(view.status, std::string("Invalid input file. That's a directory"));
    QCOMPARE(QString::fromStdString(view.inFile), fileIn);
    controller.fileInChanged(dir.filePath("subject.txt").toStdString());
    QCOMPARE(view.status, std::string("The input file extension must be \".fif\"."));
    controller.fileInChanged(dir.filePath("missing.fif").toStdString());
    QCOMPARE(view.status, std::string("You might not have reading permissions to this folder"));

    controller.fileOutChanged(dir.filePath("out.txt").toStdString());
    QCOMPARE(view.status, std::string("The output file extension must be \".fif\"."));
    controller.fileOutChanged(dir.filePath("out").toStdString());
    const QString fileOut = QFileInfo(dir.filePath("out/subject_anonymized.fif")).absoluteFilePath();
    QCOMPARE(QString::fromStdString(view.outFile), fileOut);

    controller.readData();
    QCOMPARE(view.firstName, std::string("Jane"));
    QCOMPARE(view.inputInfoShown, 1);
    QCOMPARE(view.status, std::string("Input file information read correctly."));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 1);

    controller.executeAnonymizer();
    QCOMPARE(view.outputReady, 1);
    QVERIFY(view.popup.empty());
    QCOMPARE(stringTag(fileOut, FIFF_SUBJ_HIS_ID), std::optional<std::string>("his-from-cli"));
    QCOMPARE(stringTag(fileOut, FIFF_SUBJ_FIRST_NAME), std::optional<std::string>("mne_anonymize"));
}

//=============================================================================================================

void TestMneAnonymizeGui::testControllerWithoutFiles()
{
    RecordingView view;
    SettingsControllerGui controller(arguments({}), view);
    controller.showInitialState();
    QVERIFY(view.inFile.empty());
    QVERIFY(!view.options->subjectHisId);
    controller.executeAnonymizer();
    QCOMPARE(view.popup, std::string("Please specify a valid input file first."));
    controller.readData();
    QCOMPARE(view.popup, std::string("Cannot read data. Please select a valid input file first."));
    QCOMPARE(view.outputReady, 0);
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_MAIN(TestMneAnonymizeGui)
#include "test_mne_anonymize_gui.moc"
