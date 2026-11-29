//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2019-2026 MNE-CPP Authors
 *
 * @file     test_mne_anonymize.cpp
 * @author   Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     September, 2019
 * @brief    Test for anonymizing a fiff raw file
 *
 *           Reference values are generated with MNE-Python 1.11 (Raw.anonymize) by data/make_anonymize_oracle.py.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../../tools/preprocessing/mne_anonymize/fiffanonymizer.h"
#include "../../tools/preprocessing/mne_anonymize/settingscontrollercl.h"
#include <mne/base/byte_stream.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/fiff/fiff_stream.h>

//=============================================================================================================
// QT INCLUDES
//=============================================================================================================

#include <QtTest>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QScopedPointer>
#include <QTemporaryDir>
#include <QTimeZone>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace MNEANONYMIZE;

class TestSettingsControllerCl : public SettingsControllerCl
{
public:
    using SettingsControllerCl::SettingsControllerCl;

    FiffAnonymizer* anonymizer() const
    {
        return m_pAnonymizer.get();
    }

    QString randomFileName()
    {
        return QString::fromStdString(generateRandomFileName());
    }

    std::string helpText() const
    {
        return m_parser.help_text("mne_anonymize");
    }

    bool deleteInputFileAfter() const
    {
        return m_bDeleteInputFileAfter;
    }

    bool deleteInputFileConfirmation() const
    {
        return m_bDeleteInputFileConfirmation;
    }
};

//=============================================================================================================

namespace
{

std::vector<std::string> toArgs(const QStringList& arguments)
{
    std::vector<std::string> args;
    for (const QString& argument : arguments) {
        args.push_back(argument.toStdString());
    }
    return args;
}

QFileInfo fileInfo(const std::filesystem::path& path)
{
    return QFileInfo(QString::fromStdString(mne::utf8_from_path(path)));
}

std::chrono::year_month_day ymd(int year, unsigned month, unsigned day)
{
    return std::chrono::year_month_day{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
}

// The value of the first tag of @p kind in @p file
std::optional<FiffTag> firstTag(const QString& file, fiff_int_t kind)
{
    FiffStream stream(file.toStdU16String());
    if (!stream.open()) {
        return std::nullopt;
    }
    std::optional<FiffTag> tag;
    while ((tag = stream.read_tag()) && tag->kind != kind) {
    }
    return tag;
}

QString sampleRawFile()
{
    return QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
}

// Outputs land next to the input by default, so work on a copy to keep the test data read-only.
QString copyInputTo(const QTemporaryDir& dir)
{
    const QString copy = dir.filePath("sample_audvis_trunc_raw.fif");
    if (!dir.isValid() || !QFile::copy(sampleRawFile(), copy)) {
        return QString();
    }
    return copy;
}

// The fixtures of make_anonymize_oracle.py
QString dataPath(const QString& name)
{
    return QStringLiteral(ANONYMIZE_DATA_DIR "/") + name;
}

QJsonObject oracle()
{
    QFile file(dataPath("anonymize_oracle.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object();
}

// Runs the mne_anonymize binary in UTC, so that the local dates it works with are UTC dates as in MNE-Python
int runTool(const QStringList& args, QString* output = nullptr, const QByteArray& input = QByteArray())
{
    QString path = QCoreApplication::applicationDirPath() + "/../bin/mne_anonymize";
#ifdef Q_OS_WIN
    path += ".exe";
#endif
    QProcess process;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert("TZ", "UTC0");
    process.setProcessEnvironment(environment);
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(path, args);
    if (!process.waitForStarted(10000)) {
        return -1;
    }
    if (!input.isEmpty()) {
        process.write(input);
    }
    process.closeWriteChannel();
    if (!process.waitForFinished(30000) || process.exitStatus() != QProcess::NormalExit) {
        return -1;
    }
    if (output) {
        *output = QString::fromUtf8(process.readAll());
    }
    return process.exitCode();
}

// The tags of a FIFF file: the first of each kind per innermost block, and all digitization points and data buffers
struct FiffContent
{
    std::map<std::pair<fiff_int_t, fiff_int_t>, FiffTag> tags;
    std::vector<FiffTag> digPoints;
    std::vector<FiffTag> buffers;

    const FiffTag* tag(fiff_int_t block, fiff_int_t kind) const
    {
        const auto found = tags.find({block, kind});
        return found == tags.end() ? nullptr : &found->second;
    }

    QString text(fiff_int_t block, fiff_int_t kind) const
    {
        const FiffTag* found = tag(block, kind);
        return found ? QString::fromStdString(found->to_string()) : QString();
    }

    // The first @p count values of type T (the stored values, whatever the type of the tag)
    template<typename T>
    std::vector<T> values(fiff_int_t block, fiff_int_t kind, std::size_t count = 1) const
    {
        const FiffTag* found = tag(block, kind);
        if (!found || found->size() < count * sizeof(T)) {
            return {};
        }
        std::vector<T> result(count);
        std::memcpy(result.data(), found->data(), count * sizeof(T));
        return result;
    }
};

// Reads the tags in their order in the file, so that files without a directory pointer can be read as well
std::optional<FiffContent> readContent(const QString& file)
{
    std::unique_ptr<ByteStream> bytes = FileByteStream::open(mne::path_from_utf8(file.toStdString()), FileByteStream::Mode::Read);
    if (!bytes) {
        return std::nullopt;
    }
    FiffStream stream(std::move(bytes));
    FiffContent content;
    std::vector<fiff_int_t> blocks{0};
    while (std::optional<FiffTag> tag = stream.read_tag()) {
        if (tag->kind == FIFF_BLOCK_START) {
            blocks.push_back(*tag->to_int());
        } else if (tag->kind == FIFF_BLOCK_END) {
            blocks.pop_back();
        } else if (tag->kind == FIFF_DIG_POINT) {
            content.digPoints.push_back(*tag);
        } else if (tag->kind == FIFF_DATA_BUFFER) {
            content.buffers.push_back(*tag);
        } else {
            content.tags.try_emplace({blocks.back(), tag->kind}, *tag);
        }
        if (tag->next == FIFFV_NEXT_NONE || blocks.empty()) {
            break;
        }
    }
    return content;
}

bool sameData(const FiffTag& a, const FiffTag& b)
{
    return a.kind == b.kind && a.type == b.type && a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size()) == 0;
}

// The FIFF block of MNE-Python's helium info, its raw helium level and its original file GUID, which mne/fiff does not name
constexpr fiff_int_t kFiffbHelium = 125;
constexpr fiff_int_t kFiffHeLevelRaw = 156;
constexpr fiff_int_t kFiffOrigFileGuid = 158;

// The Julian day number of 2000-01-01, the birthday mne_anonymize writes by default
constexpr fiff_int_t kJulianDay2000 = 2451545;

// 2000-01-01 01:01:00 UTC, the measurement date mne_anonymize writes by default (as a local time, here UTC)
constexpr fiff_int_t kDefaultMeasSecs = 946688460;

// Writes a FIFF file with every tag mne_anonymize knows, a FIFF_SUBJ_ID of the wrong data type and invalid codes
bool writeAllTagsFile(const QString& path)
{
    const std::unique_ptr<FiffStream> stream = FiffStream::start_file(path.toStdU16String());
    if (!stream) {
        return false;
    }
    const auto writeInt = [&stream](fiff_int_t kind, fiff_int_t value) {
        stream->write_int(kind, &value);
    };
    const auto writeFloat = [&stream](fiff_int_t kind, float value) {
        stream->write_float(kind, &value);
    };
    stream->start_block(FIFFB_MEAS);
    stream->write_id(FIFF_BLOCK_ID, FiffId::new_file_id());
    stream->write_string(FIFF_COMMENT, "comment outside the measurement info");
    stream->start_block(FIFFB_MEAS_INFO);
    stream->write_string(FIFF_EXPERIMENTER, "Dr. Alice Example");
    stream->write_string(FIFF_COMMENT, "Session of Jane Q. Doe");
    const std::array<fiff_int_t, 2> measDate{1614834367, 123456};
    stream->write_int(FIFF_MEAS_DATE, measDate.data(), 2);
    stream->start_block(FIFFB_SUBJECT);
    writeFloat(FIFF_SUBJ_ID, 7.0f);
    stream->write_string(FIFF_SUBJ_FIRST_NAME, "Jane");
    stream->write_string(FIFF_SUBJ_MIDDLE_NAME, "Quinn");
    // Invalid UTF-8 is read as QString::fromUtf8 decodes it
    stream->write_string(FIFF_SUBJ_LAST_NAME, "D\xC3\xB6\xFF"
                                              "e");
    FiffTag birthday;
    birthday.kind = FIFF_SUBJ_BIRTH_DAY;
    birthday.type = FIFFT_JULIAN;
    birthday.resize(sizeof(fiff_int_t));
    const fiff_int_t farFuture = 2147480000;
    std::memcpy(birthday.data(), &farFuture, sizeof(fiff_int_t));
    stream->write_tag(birthday);
    writeInt(FIFF_SUBJ_SEX, 7);
    writeInt(FIFF_SUBJ_HAND, 9);
    writeFloat(FIFF_SUBJ_WEIGHT, 61.5f);
    writeFloat(FIFF_SUBJ_HEIGHT, 172.0f);
    stream->write_string(FIFF_SUBJ_COMMENT, "allergic to latex");
    stream->write_string(FIFF_SUBJ_HIS_ID, "HIS-12345");
    stream->end_block(FIFFB_SUBJECT);
    stream->start_block(FIFFB_PROJECT);
    writeInt(FIFF_PROJ_ID, 42);
    stream->write_string(FIFF_PROJ_NAME, "Secret project");
    stream->write_string(FIFF_PROJ_AIM, "Find Jane");
    stream->write_string(FIFF_PROJ_PERSONS, "Alice, Bob");
    stream->write_string(FIFF_PROJ_COMMENT, "Pilot");
    stream->end_block(FIFFB_PROJECT);
    stream->start_block(FIFFB_DEVICE);
    stream->write_string(FIFF_DEVICE_SERIAL, "SN-0815");
    stream->write_string(FIFF_DEVICE_SITE, "Example Hospital");
    stream->end_block(FIFFB_DEVICE);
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

// Writes a file whose header mne_anonymize warns about: an ID of FIFF version 2.0 and a free list
bool writeOddHeaderFile(const QString& path, bool secondTagIsDirPointer)
{
    std::unique_ptr<ByteStream> bytes = FileByteStream::open(mne::path_from_utf8(path.toStdString()), FileByteStream::Mode::Write);
    if (!bytes) {
        return false;
    }
    FiffStream stream(std::move(bytes));
    FiffId id = FiffId::new_file_id();
    id.version = 2 << 16;
    stream.write_id(FIFF_FILE_ID, id);
    const fiff_int_t minusOne = -1;
    if (secondTagIsDirPointer) {
        stream.write_int(FIFF_DIR_POINTER, &minusOne);
    }
    const fiff_int_t freeList = 5;
    stream.write_int(FIFF_FREE_LIST, &freeList);
    stream.start_block(FIFFB_MEAS);
    stream.write_string(FIFF_EXPERIMENTER, "Dr. Alice Example");
    stream.end_block(FIFFB_MEAS);
    stream.end_file();
    return stream.close();
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestMneAnonymize
 *
 * @brief The TestMneAnonymize class provides fiff anonymizing verification tests
 *
 */
class TestMneAnonymize : public QObject
{
    Q_OBJECT

public:
    TestMneAnonymize();

private slots:
    //test app behaviour
    void initTestCase();
    void testAnonymizerDefaultsAndRequiredFiles();
    void testAnonymizerConfiguration();
    void testAnonymizerCopyAndMove();
    void testCommandLineConfiguration();
    void testCommandLineOffsetsAndInvalidPaths();
    void testCompactedAndSingleDashOptions();
    void testMeasurementDateOffsetAcrossDst();
    void testDefaultOutput();
    void testDeleteInputFile();
    void testInPlace();
    void testNonAsciiHisId();
    void testHelpNamesValueKinds();

    //test anonymization
    void testDefaultAnonymizationOfTags();
    void testMnePythonOracleDefault();
    void testMnePythonOracleDaysback();
    void testAllTagsBruteVerbose();
    void testAllTagsDefaultsAndInvalidDates();
    void testUnusualHeaders();
    void testCommandLineExitCodes();
    void testDeleteConfirmation();
    void testInPlaceConfirmation();
    void compareBirthdayOffsetOption();
    void compareMeasureDateOffsetOption();
    void cleanupTestCase();

private:
    QSharedPointer<QStack<int32_t>> m_pBlockTypeList;

    void verifyTags(mne::FiffStream& outStream,
                    QString testArg = "blank");
    int mDaysToOffsetDates;
    QDateTime mDefaultMeasDate;
};

//=============================================================================================================

TestMneAnonymize::TestMneAnonymize()
: mDaysToOffsetDates(35)
, mDefaultMeasDate(QDate(2000, 1, 1), QTime(1, 1, 0), QTimeZone::LocalTime)
{
}

//=============================================================================================================

void TestMneAnonymize::initTestCase()
{
}

//=============================================================================================================

void TestMneAnonymize::testAnonymizerDefaultsAndRequiredFiles()
{
    FiffAnonymizer anonymizer;

    QVERIFY(!anonymizer.isFileInSet());
    QVERIFY(!anonymizer.isFileOutSet());
    QVERIFY(anonymizer.getFileNameIn().empty());
    QVERIFY(anonymizer.getFileNameOut().empty());
    QVERIFY(!anonymizer.getVerboseMode());
    QVERIFY(!anonymizer.getBruteMode());
    QVERIFY(!anonymizer.getMNEEnvironmentMode());
    QVERIFY(anonymizer.getMeasurementDate() == ymd(2000, 1, 1));
    QCOMPARE(anonymizer.getMeasurementDayOffset(), 0);
    QVERIFY(!anonymizer.getUseMeasurementDayOffset());
    QVERIFY(anonymizer.getSubjectBirthday() == ymd(2000, 1, 1));
    QCOMPARE(anonymizer.getSubjectBirthdayOffset(), 0);
    QVERIFY(!anonymizer.getUseSubjectBirthdayOffset());
    QCOMPARE(anonymizer.getSubjectHisID(), std::string("mne_anonymize"));

    QCOMPARE(anonymizer.anonymizeFile(), 1);
    QCOMPARE(anonymizer.setInFile("input.fif"), 0);
    QCOMPARE(anonymizer.anonymizeFile(), 1);
}

//=============================================================================================================

void TestMneAnonymize::testAnonymizerConfiguration()
{
    FiffAnonymizer anonymizer;
    const std::chrono::year_month_day measurementDate = ymd(1998, 7, 6);
    const std::chrono::year_month_day birthday = ymd(1975, 3, 2);

    anonymizer.setVerboseMode(true);
    anonymizer.setBruteMode(true);
    anonymizer.setMNEEnvironmentMode(true);
    anonymizer.setMeasurementDate(measurementDate);
    anonymizer.setMeasurementDateOffset(42);
    anonymizer.setUseMeasurementDateOffset(true);
    anonymizer.setSubjectBirthday(birthday);
    anonymizer.setSubjectBirthdayOffset(17);
    anonymizer.setUseSubjectBirthdayOffset(true);
    anonymizer.setSubjectHisId("subject-001");

    QVERIFY(anonymizer.getVerboseMode());
    QVERIFY(anonymizer.getBruteMode());
    QVERIFY(anonymizer.getMNEEnvironmentMode());
    QVERIFY(anonymizer.getMeasurementDate() == measurementDate);
    QCOMPARE(anonymizer.getMeasurementDayOffset(), 42);
    QVERIFY(anonymizer.getUseMeasurementDayOffset());
    QVERIFY(anonymizer.getSubjectBirthday() == birthday);
    QCOMPARE(anonymizer.getSubjectBirthdayOffset(), 17);
    QVERIFY(anonymizer.getUseSubjectBirthdayOffset());
    QCOMPARE(anonymizer.getSubjectHisID(), std::string("subject-001"));

    anonymizer.setMeasurementDate("05042001");
    anonymizer.setSubjectBirthday("03021980");
    QVERIFY(anonymizer.getMeasurementDate() == ymd(2001, 4, 5));
    QVERIFY(anonymizer.getSubjectBirthday() == ymd(1980, 2, 3));

    // Like QDate::fromString(text, "ddMMyyyy"), anything but a valid DDMMYYYY date is invalid
    anonymizer.setMeasurementDate("31022001");
    QVERIFY(!anonymizer.getMeasurementDate().ok());
    anonymizer.setSubjectBirthday("3121980");
    QVERIFY(!anonymizer.getSubjectBirthday().ok());

    QCOMPARE(anonymizer.setInFile("input.fif"), 0);
    QVERIFY(anonymizer.isFileInSet());
    QCOMPARE(anonymizer.setOutFile("input.fif"), 1);
    QVERIFY(!anonymizer.isFileOutSet());
    QCOMPARE(anonymizer.setOutFile("output.fif"), 0);
    QVERIFY(anonymizer.isFileOutSet());
    QVERIFY(std::filesystem::path(anonymizer.getFileNameIn()).is_absolute());
    QVERIFY(std::filesystem::path(anonymizer.getFileNameOut()).is_absolute());
}

//=============================================================================================================

void TestMneAnonymize::testNonAsciiHisId()
{
    // A HIS ID with characters outside ASCII is written whole, as UTF-8
    QTemporaryDir tempDir;
    const QString fileIn = tempDir.filePath("his_id.fif");
    const QString fileOut = tempDir.filePath("his_id_anonymized.fif");
    {
        const std::unique_ptr<FiffStream> stream = FiffStream::start_file(fileIn.toStdU16String());
        QVERIFY(stream);
        stream->start_block(FIFFB_MEAS);
        stream->start_block(FIFFB_SUBJECT);
        stream->write_string(FIFF_SUBJ_HIS_ID, "patient-1");
        stream->end_block(FIFFB_SUBJECT);
        stream->end_block(FIFFB_MEAS);
        stream->end_file();
    }
    const QString hisId = QStringLiteral("Jörg-Müller-ß");
    FiffAnonymizer anonymizer;
    anonymizer.setSubjectHisId(hisId.toStdString());
    QCOMPARE(anonymizer.setInFile(fileIn.toStdString()), 0);
    QCOMPARE(anonymizer.setOutFile(fileOut.toStdString()), 0);
    QCOMPARE(anonymizer.anonymizeFile(), 0);

    FiffStream stream(fileOut.toStdU16String());
    QVERIFY(stream.open());
    std::optional<FiffTag> tag;
    while ((tag = stream.read_tag()) && tag->kind != FIFF_SUBJ_HIS_ID) {
    }
    QVERIFY(tag);
    QCOMPARE(QString::fromStdString(tag->to_string()), hisId);
}

//=============================================================================================================

void TestMneAnonymize::testAnonymizerCopyAndMove()
{
    FiffAnonymizer original;
    original.setBruteMode(true);
    original.setMeasurementDateOffset(23);
    original.setSubjectHisId("subject-002");

    FiffAnonymizer copy(original);
    QCOMPARE(copy.getBruteMode(), original.getBruteMode());
    QCOMPARE(copy.getMeasurementDayOffset(), original.getMeasurementDayOffset());
    QCOMPARE(copy.getSubjectHisID(), original.getSubjectHisID());

    FiffAnonymizer moved(std::move(copy));
    QCOMPARE(moved.getBruteMode(), original.getBruteMode());
    QCOMPARE(moved.getMeasurementDayOffset(), original.getMeasurementDayOffset());
    QCOMPARE(moved.getSubjectHisID(), original.getSubjectHisID());
}

//=============================================================================================================

void TestMneAnonymize::testCommandLineConfiguration()
{
    QTemporaryDir temporaryDir;
    QVERIFY(temporaryDir.isValid());
    const QString inputFile = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    const QString outputFile = temporaryDir.filePath("explicit-output.fif");
    const QStringList arguments{
        "mne_anonymize", "--no-gui", "--in", inputFile, "--out", outputFile,
        "--verbose", "--silent", "--brute", "--delete_input_file_after",
        "--avoid_delete_confirmation", "--measurement_date", "05042001",
        "--subject_birthday", "03021980", "--his", "subject-007", "--mne_environment"};

    TestSettingsControllerCl controller(toArgs(arguments));
    QCOMPARE(fileInfo(controller.getFiInFile()).absoluteFilePath(), QFileInfo(inputFile).absoluteFilePath());
    QCOMPARE(fileInfo(controller.getFiOutFile()).absoluteFilePath(), QFileInfo(outputFile).absoluteFilePath());
    QVERIFY(controller.deleteInputFileAfter());
    QVERIFY(!controller.deleteInputFileConfirmation());
    QVERIFY(!controller.anonymizer()->getVerboseMode());
    QVERIFY(controller.anonymizer()->getBruteMode());
    QVERIFY(controller.anonymizer()->getMNEEnvironmentMode());
    QVERIFY(controller.anonymizer()->getMeasurementDate() == ymd(2001, 4, 5));
    QVERIFY(controller.anonymizer()->getSubjectBirthday() == ymd(1980, 2, 3));
    QCOMPARE(controller.anonymizer()->getSubjectHisID(), std::string("subject-007"));

    const QRegularExpression randomNamePattern("^mne_anonymize_[a-l1-9]{12}\\.fif$");
    QVERIFY(randomNamePattern.match(controller.randomFileName()).hasMatch());

    TestSettingsControllerCl sameFileController(
        toArgs({"mne_anonymize", "--no-gui", "--in", inputFile, "--out", inputFile}));
    QVERIFY(fileInfo(sameFileController.getFiOutFile()).absoluteFilePath() != fileInfo(sameFileController.getFiInFile()).absoluteFilePath());
    QVERIFY(randomNamePattern.match(fileInfo(sameFileController.getFiOutFile()).fileName()).hasMatch());
}

//=============================================================================================================

void TestMneAnonymize::testCommandLineOffsetsAndInvalidPaths()
{
    const QString inputFile = QCoreApplication::applicationDirPath() + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    TestSettingsControllerCl offsetController(
        toArgs({"mne_anonymize", "--no-gui", "--in", inputFile,
                "--measurement_date_offset", "41", "--subject_birthday_offset", "17"}));
    QVERIFY(offsetController.anonymizer()->getUseMeasurementDayOffset());
    QCOMPARE(offsetController.anonymizer()->getMeasurementDayOffset(), 41);
    QVERIFY(offsetController.anonymizer()->getUseSubjectBirthdayOffset());
    QCOMPARE(offsetController.anonymizer()->getSubjectBirthdayOffset(), 17);
    QVERIFY(fileInfo(offsetController.getFiOutFile()).fileName().endsWith("_anonymized.fif"));

    TestSettingsControllerCl missingInputController(
        toArgs({"mne_anonymize", "--no-gui", "--in", "/path/that/does/not/exist.fif"}));
    QVERIFY(!fileInfo(missingInputController.getFiInFile()).isFile());
    QCOMPARE(missingInputController.run(), 1);

    QTemporaryDir temporaryDir;
    QVERIFY(temporaryDir.isValid());
    TestSettingsControllerCl directoryOutputController(
        toArgs({"mne_anonymize", "--no-gui", "--in", inputFile, "--out", temporaryDir.path()}));
    QVERIFY(fileInfo(directoryOutputController.getFiOutFile()).isDir());

    TestSettingsControllerCl defaultController;
    QVERIFY(defaultController.getFiInFile().empty());
    QVERIFY(defaultController.getFiOutFile().empty());
    QCOMPARE(defaultController.run(), 1);
}

//=============================================================================================================

void TestMneAnonymize::testCompactedAndSingleDashOptions()
{
    // One-letter flags may be compacted as with QCommandLineParser, and the longer short names take a single dash
    const QString inputFile = sampleRawFile();
    TestSettingsControllerCl controller(
        toArgs({"mne_anonymize", "-bvi" + inputFile, "-md", "05042001", "-sbo", "12", "-his", "subject-008"}));
    QCOMPARE(fileInfo(controller.getFiInFile()).absoluteFilePath(), QFileInfo(inputFile).absoluteFilePath());
    QVERIFY(controller.anonymizer()->getBruteMode());
    QVERIFY(controller.anonymizer()->getVerboseMode());
    QVERIFY(controller.anonymizer()->getMeasurementDate() == ymd(2001, 4, 5));
    QVERIFY(controller.anonymizer()->getUseSubjectBirthdayOffset());
    QCOMPARE(controller.anonymizer()->getSubjectBirthdayOffset(), 12);
    QCOMPARE(controller.anonymizer()->getSubjectHisID(), std::string("subject-008"));

    TestSettingsControllerCl doubleDashController(toArgs({"mne_anonymize", "--in", inputFile, "--mdo", "3"}));
    QVERIFY(doubleDashController.anonymizer()->getUseMeasurementDayOffset());
    QCOMPARE(doubleDashController.anonymizer()->getMeasurementDayOffset(), 3);
}

//=============================================================================================================

void TestMneAnonymize::testMeasurementDateOffsetAcrossDst()
{
    // Days are subtracted from the local date and keep the local time of day, as QDateTime::addDays does
    QTemporaryDir tempDir;
    const QString sFileIn(copyInputTo(tempDir));
    QVERIFY(!sFileIn.isEmpty());
    const QString sFileOut(tempDir.filePath("offset_dst.fif"));
    const int days = 200;

    TestSettingsControllerCl controller(
        toArgs({"mne_anonymize", "--in", sFileIn, "--out", sFileOut, "--measurement_date_offset", QString::number(days), "--silent"}));
    QCOMPARE(controller.run(), 0);

    const std::optional<FiffTag> inTag = firstTag(sFileIn, FIFF_MEAS_DATE);
    const std::optional<FiffTag> outTag = firstTag(sFileOut, FIFF_MEAS_DATE);
    QVERIFY(inTag && outTag);
    const QDateTime expected = QDateTime::fromSecsSinceEpoch(*inTag->to_int(), QTimeZone::LocalTime).addDays(-days);
    QCOMPARE(static_cast<qint64>(*outTag->to_int()), expected.toSecsSinceEpoch());
}

//=============================================================================================================

void TestMneAnonymize::testDefaultOutput()
{
    // Init testing arguments
    QTemporaryDir tempDir;
    const QString sFileIn(copyInputTo(tempDir));
    QVERIFY(!sFileIn.isEmpty());
    QString sFileOut(tempDir.filePath("sample_audvis_trunc_raw_anonymized.fif"));

    Log::info("\n\n-------------------------testDefaultOutput-------------------------------------");
    Log::info("sFileIn {}", sFileIn.toStdString());

    QStringList arguments;
    arguments << QCoreApplication::applicationDirPath() + "/mne_anonymize";
    arguments << "--in" << sFileIn;
    arguments << "--no-gui";

    Log::info("arguments {}", arguments.join(", ").toStdString());

    if (QFile::exists(sFileOut)) {
        QFile::remove(sFileOut);
    }

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();
    QVERIFY(QFile::exists(sFileOut));

    QFile::remove(sFileOut);
}

//=============================================================================================================

void TestMneAnonymize::testDeleteInputFile()
{
    // Init testing arguments
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString sFileIn(sampleRawFile());
    QString sFileInTest(tempDir.filePath("testing0.fif"));
    QString sFileOutTest(tempDir.filePath("testing0_anonymized.fif"));

    Log::info("\n\n-------------------------testDeleteInputFile-------------------------------------");
    Log::info("sFileIn {}", sFileIn.toStdString());

    QFile::copy(sFileIn, sFileInTest);
    QVERIFY(QFile::exists(sFileInTest));

    QStringList arguments;
    arguments << QCoreApplication::applicationDirPath() + "/mne_anonymize";
    arguments << "--in" << sFileInTest;
    arguments << "--out" << sFileOutTest;
    arguments << "--no-gui";
    arguments << "--delete_input_file_after";
    arguments << "--avoid_delete_confirmation";

    Log::info("arguments {}", arguments.join(", ").toStdString());

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();

    QVERIFY(!QFile::exists(sFileInTest));
    QVERIFY(QFile::exists(sFileOutTest));

    QFile::remove(sFileOutTest);
}

//=============================================================================================================

void TestMneAnonymize::testInPlace()
{
    // Init testing arguments
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString sFileIn(sampleRawFile());
    QString sFileInTest(tempDir.filePath("testing1.fif"));
    QString sFileOutTest(tempDir.filePath("testing1.fif"));

    Log::info("\n\n-------------------------testInPlace-------------------------------------");
    Log::info("sFileIn {}", sFileIn.toStdString());

    QFile::copy(sFileIn, sFileInTest);
    QVERIFY(QFile::exists(sFileInTest));

    QStringList arguments;
    arguments << QCoreApplication::applicationDirPath() + "/mne_anonymize";
    arguments << "--in" << sFileInTest;
    arguments << "--out" << sFileOutTest;
    arguments << "--no-gui";
    arguments << "--avoid_delete_confirmation";

    Log::info("arguments {}", arguments.join(", ").toStdString());

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();
    QVERIFY(QFile::exists(sFileOutTest));

    QFile::remove(sFileOutTest);
}

//=============================================================================================================

void TestMneAnonymize::testDefaultAnonymizationOfTags()
{
    QTemporaryDir tempDir;
    const QString sFileIn(copyInputTo(tempDir));
    QVERIFY(!sFileIn.isEmpty());
    QString sFileOut(tempDir.filePath("sample_audvis_trunc_raw_anonymized.fif"));

    Log::info("\n\n-------------------------testDefaultAnonymizationOfTags-------------------------------------");
    Log::info("sFileIn {}", sFileIn.toStdString());

    QStringList arguments;
    arguments << QCoreApplication::applicationDirPath() + "/mne_anonymize";
    arguments << "--in" << sFileIn;
    arguments << "--no-gui";

    Log::info("arguments {}", arguments.join(", ").toStdString());

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();

    auto outStream = std::make_unique<FiffStream>(sFileOut.toStdU16String());
    if (outStream->open()) {
        Log::info("output file opened correctly {}", sFileIn.toStdString());
    } else {
        QFAIL("Output file could not be loaded.");
    }

    verifyTags(*outStream);

    QFile::remove(sFileOut);
}

//=============================================================================================================

void TestMneAnonymize::compareBirthdayOffsetOption()
{
    // Init testing arguments
    QTemporaryDir tempDir;
    const QString sFileIn(copyInputTo(tempDir));
    QVERIFY(!sFileIn.isEmpty());
    QString sFileOut(tempDir.filePath("sample_audvis_trunc_raw_anonymized.fif"));

    Log::info("\n\n-------------------------compareBirthdayOffsetOption-------------------------------------");
    Log::info("sFileIn {}", sFileIn.toStdString());
    Log::info("sFileOut {}", sFileOut.toStdString());

    QStringList arguments;
    arguments << QCoreApplication::applicationDirPath() + "/mne_anonymize";
    arguments << "--in" << sFileIn;
    arguments << "--subject_birthday_offset" << QString::number(mDaysToOffsetDates);
    arguments << "--verbose";
    arguments << "--no-gui";

    Log::info("arguments {}", arguments.join(", ").toStdString());

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();

    FiffStream outStream(sFileOut.toStdU16String());
    if (outStream.open()) {
        Log::info("output file opened correctly {}", sFileIn.toStdString());
    } else {
        QFAIL("Output file could not be loaded.");
    }

    verifyTags(outStream, "SubjBirthdayOffset");

    QFile::remove(sFileOut);
}

//=============================================================================================================

void TestMneAnonymize::compareMeasureDateOffsetOption()
{
    // Init testing arguments
    QTemporaryDir tempDir;
    const QString sFileIn(copyInputTo(tempDir));
    QVERIFY(!sFileIn.isEmpty());
    QString sFileOut(tempDir.filePath("sample_audvis_trunc_raw_anonymized.fif"));

    Log::info("\n\n-------------------------compareMeasureDateOffsetOption-------------------------------------");
    Log::info("sFileIn {}", sFileIn.toStdString());
    Log::info("sFileOut {}", sFileOut.toStdString());

    QStringList arguments;
    arguments << QCoreApplication::applicationDirPath() + "/mne_anonymize";
    arguments << "--in" << sFileIn;
    arguments << "--measurement_date_offset" << QString::number(mDaysToOffsetDates);
    arguments << "--verbose";
    arguments << "--no-gui";

    Log::info("arguments {}", arguments.join(", ").toStdString());

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();


    FiffStream outStream(sFileOut.toStdU16String());
    if (outStream.open()) {
        Log::info("output file opened correctly {}", sFileIn.toStdString());
    } else {
        QFAIL("Output file could not be loaded.");
    }

    verifyTags(outStream, "MeasDateOffset");

    QFile::remove(sFileOut);
}

//=============================================================================================================

void TestMneAnonymize::verifyTags(mne::FiffStream& stream,
                                  QString testArg)
{
    FiffTag pTag;

    stream.byte_stream().seek(0);

    while (pTag.next != -1) {
        auto read = stream.read_tag();
        if (!read)
            break;
        pTag = std::move(*read);

        switch (pTag.kind) {
            //all these 'kinds' of tags contain a fileID struct, which contains info related to
            //measurement date
            case FIFF_FILE_ID:
            case FIFF_BLOCK_ID:
            case FIFF_PARENT_FILE_ID:
            case FIFF_PARENT_BLOCK_ID:
            case FIFF_REF_FILE_ID:
            case FIFF_REF_BLOCK_ID: {
                FiffId inId = pTag.to_fiff_id();

                if (testArg != "MeasDateOffset") {
                    QDateTime inMeasDate(QDateTime::fromSecsSinceEpoch(inId.time.secs, QTimeZone::LocalTime));

                    QVERIFY(inMeasDate == mDefaultMeasDate);
                    QVERIFY(inId.time.secs == static_cast<int32_t>(mDefaultMeasDate.toSecsSinceEpoch()));
                    QVERIFY(inId.time.usecs == 0);
                }

                QVERIFY(inId.machid[0] == 0);
                QVERIFY(inId.machid[1] == 0);

                break;
            }
            case FIFF_MEAS_DATE: {
                QDateTime inMeasDate(QDateTime::fromSecsSinceEpoch(*pTag.to_int(), QTimeZone::LocalTime));
                QDateTime originalDateInFile(QDate(2002, 12, 3), QTime(14, 1, 10));

                Log::info("InMeasDate: {}", inMeasDate.toString().toStdString());
                Log::info("originalDateInFile: {}", originalDateInFile.toString().toStdString());
                Log::info("days in between: {}", inMeasDate.daysTo(originalDateInFile));
                Log::info("days used as offset: {}", mDaysToOffsetDates);

                if (testArg == "MeasDateOffset") {
                    QVERIFY(inMeasDate.daysTo(originalDateInFile) == mDaysToOffsetDates);
                } else {
                    QVERIFY(inMeasDate == mDefaultMeasDate);
                }

                break;
            }
            case FIFF_COMMENT: {
                if (m_pBlockTypeList->first() == FIFFB_MEAS_INFO) {
                    QString defaultComment("mne_anonymize");
                    QString anonFiffInfoComment = QString::fromStdString(pTag.to_string());
                    QVERIFY(anonFiffInfoComment == defaultComment);
                }

                break;
            }
            case FIFF_EXPERIMENTER: {
                QString defaultComment("mne_anonymize");
                QString anonFiffExperimenter = QString::fromStdString(pTag.to_string());
                QVERIFY(anonFiffExperimenter == defaultComment);

                break;
            }
            case FIFF_SUBJ_ID: {
                fiff_int_t intAnnonSubjId(*pTag.to_int());
                QVERIFY(intAnnonSubjId == 0);

                break;
            }
            case FIFF_SUBJ_FIRST_NAME: {
                QString defaultComment("mne_anonymize");
                QString anonSubjFirstName = QString::fromStdString(pTag.to_string());
                QVERIFY(anonSubjFirstName == defaultComment);

                break;
            }
            case FIFF_SUBJ_MIDDLE_NAME: {
                QString defaultComment("mne_anonymize");
                QString anonSubjMiddleName = QString::fromStdString(pTag.to_string());
                QVERIFY(anonSubjMiddleName == defaultComment);

                break;
            }
            case FIFF_SUBJ_LAST_NAME: {
                QString defaultComment("mne_anonymize");
                QString anonSubjLastName = QString::fromStdString(pTag.to_string());
                QVERIFY(anonSubjLastName == defaultComment);

                break;
            }
            case FIFF_SUBJ_BIRTH_DAY: {
                QDate defaultDate(QDate(2000, 1, 1));
                QDate inBirthday(QDate::fromJulianDay(*pTag.to_julian()));
                QDate offSetBirtday(defaultDate.addDays(-35));

                if (testArg == "SubjBirthdayOffset") {
                    QVERIFY(defaultDate == offSetBirtday);
                } else {
                    QVERIFY(defaultDate == inBirthday);
                }

                break;
            }
            case FIFF_SUBJ_SEX: {
                fiff_int_t intAnonSubjSex(*pTag.to_int());
                QVERIFY(intAnonSubjSex == 0);

                break;
            }
            case FIFF_SUBJ_HAND: {
                fiff_int_t intAnonSubjHand(*pTag.to_int());
                QVERIFY(intAnonSubjHand == 0);

                break;
            }
            case FIFF_SUBJ_WEIGHT: {
                if (testArg == "BruteMode") {
                    fiff_int_t intAnonSubjWeight(*pTag.to_int());
                    QVERIFY(intAnonSubjWeight == 0);
                }
                break;
            }
            case FIFF_SUBJ_HEIGHT: {
                if (testArg == "BruteMode") {
                    fiff_int_t intAnonSubjHeight(*pTag.to_int());
                    QVERIFY(intAnonSubjHeight == 0);
                }
                break;
            }
            case FIFF_SUBJ_COMMENT: {
                QString defaultComment("mne_anonymize");
                QString anonSubjComment = QString::fromStdString(pTag.to_string());
                QVERIFY(anonSubjComment == defaultComment);

                break;
            }
            case FIFF_SUBJ_HIS_ID: {
                QString defaultComment("mne_anonymize");
                QString anonSubjHis = QString::fromStdString(pTag.to_string());
                QVERIFY(anonSubjHis == defaultComment);
                break;
            }
            case FIFF_PROJ_ID: {
                if (testArg == "BruteMode") {
                    fiff_int_t intAnonProjId(*pTag.to_int());
                    QVERIFY(intAnonProjId == 0);
                }
                break;
            }
            case FIFF_PROJ_NAME: {
                if (testArg == "BruteMode") {
                    QString defaultComment("mne_anonymize");
                    QString intAnonProjName = QString::fromStdString(pTag.to_string());
                    QVERIFY(intAnonProjName == defaultComment);
                }
                break;
            }
            case FIFF_PROJ_AIM: {
                if (testArg == "BruteMode") {
                    QString defaultComment("mne_anonymize");
                    QString intAnonProjAim = QString::fromStdString(pTag.to_string());
                    QVERIFY(intAnonProjAim == defaultComment);
                }
                break;
            }
            case FIFF_PROJ_PERSONS: {
                QString defaultComment("mne_anonymize");
                QString intAnonProjPersons = QString::fromStdString(pTag.to_string());
                QVERIFY(intAnonProjPersons == defaultComment);

                break;
            }
            case FIFF_PROJ_COMMENT: {
                if (testArg == "BruteMode") {
                    QString defaultComment("mne_anonymize");
                    QString intAnonProjComment(QString::fromStdString(pTag.to_string()));
                    QVERIFY(intAnonProjComment == defaultComment);
                }
                break;
            }
                //        case FIFF_MRI_PIXEL_DATA:
                //        {
                //            if(!m_bQuietMode) {
                //                qDebug() << " ";
                //                qDebug() << "WARNING. The input fif file contains MRI data.";
                //                qDebug() << "Beware that a subject''s face can be reconstructed from it";
                //                qDebug() << "This software can not anonymize MRI data, at the moment.";
                //                qDebug() << "Contanct the authors for more information.";
                //                qDebug() << " ";
                //            }
                //            break;
                //        }
            default: {
            }
        }
    }
}

//=============================================================================================================

void TestMneAnonymize::cleanupTestCase()
{
}

//=============================================================================================================

void TestMneAnonymize::testMnePythonOracleDefault()
{
    // The fields MNE-Python's Raw.anonymize() clears or replaces, read back from the files both tools write
    const QJsonObject json = oracle();
    QVERIFY(!json.isEmpty());
    const QJsonObject input = json["input"].toObject();
    const QJsonObject expected = json["default"].toObject();
    const QJsonObject expectedSubject = expected["subject_info"].toObject();
    const QJsonObject inputSubject = input["subject_info"].toObject();

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString fileIn = dir.filePath("phi_raw.fif");
    const QString fileOut = dir.filePath("anonymized_raw.fif");
    QVERIFY(QFile::copy(dataPath("phi_raw.fif"), fileIn));
    QString log;
    QVERIFY2(runTool({"--in", fileIn, "--out", fileOut}, &log) == 0, qPrintable(log));
    const std::optional<FiffContent> in = readContent(fileIn);
    const std::optional<FiffContent> out = readContent(fileOut);
    QVERIFY(in && out);

    // As MNE-Python
    QCOMPARE(out->text(FIFFB_MEAS_INFO, FIFF_EXPERIMENTER), expected["experimenter"].toString());
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_ID), std::vector<fiff_int_t>{expectedSubject["id"].toInt()});
    QCOMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_FIRST_NAME), expectedSubject["first_name"].toString());
    QCOMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_LAST_NAME), expectedSubject["last_name"].toString());
    const QJsonObject expectedDevice = expected["device_info"].toObject();
    QCOMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_TYPE), expectedDevice["type"].toString());
    QCOMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_MODEL), expectedDevice["model"].toString());
    QCOMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_SERIAL), expectedDevice["serial"].toString());
    QCOMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_SITE), expectedDevice["site"].toString());
    const QJsonObject expectedHelium = expected["helium_info"].toObject();
    QCOMPARE(out->text(kFiffbHelium, kFiffOrigFileGuid), expectedHelium["orig_file_guid"].toString());
    QCOMPARE(out->values<float>(kFiffbHelium, kFiffHeLevelRaw), std::vector<float>{static_cast<float>(expectedHelium["he_level_raw"].toDouble())});
    const QJsonObject expectedMeasId = expected["meas_id"].toObject();
    const std::vector<fiff_int_t> measId = out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_PARENT_BLOCK_ID, 5);
    QCOMPARE(measId.size(), std::size_t{5});
    QCOMPARE(measId[0], expectedMeasId["version"].toInt());
    QCOMPARE(measId[1], expectedMeasId["machid"].toArray()[0].toInt());
    QCOMPARE(measId[2], expectedMeasId["machid"].toArray()[1].toInt());
    const std::vector<fiff_int_t> measDate = out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_MEAS_DATE, 2);
    QCOMPARE(measDate.size(), std::size_t{2});
    QCOMPARE(measDate[1], expected["meas_date"].toArray()[1].toInt());
    QCOMPARE(static_cast<qsizetype>(out->digPoints.size()), expected["dig"].toArray().size());
    QCOMPARE(out->digPoints.size(), in->digPoints.size());
    for (std::size_t i = 0; i < in->digPoints.size(); ++i) {
        QVERIFY(sameData(out->digPoints[i], in->digPoints[i]));
    }
    QVERIFY(!in->buffers.empty());
    QCOMPARE(out->buffers.size(), in->buffers.size());
    for (std::size_t i = 0; i < in->buffers.size(); ++i) {
        QVERIFY(sameData(out->buffers[i], in->buffers[i]));
    }
    // The annotations move with the measurement date, as Raw.anonymize() keeps them synchronized
    QCOMPARE(out->values<double>(FIFFB_MNE_ANNOTATIONS, FIFF_MEAS_DATE, 2),
             (std::vector<double>{static_cast<double>(measDate[0]), 0.0}));

    // mne_anonymize's conventions where they differ from MNE-Python's: a fixed date of 2000-01-01 01:01:00 (local
    // time) for every date and ID instead of a shift that moves the measurement to 2000-01-01 00:00:00 UTC
    QCOMPARE(measDate[0], expected["meas_date"].toArray()[0].toInt() + 3660);
    QCOMPARE(measDate[0], kDefaultMeasSecs);
    QCOMPARE(measId[3], kDefaultMeasSecs);
    QVERIFY(expectedMeasId["secs"].toInt() != kDefaultMeasSecs);
    QCOMPARE(measId[4], 0);
    QCOMPARE(out->values<fiff_int_t>(kFiffbHelium, FIFF_MEAS_DATE, 2), (std::vector<fiff_int_t>{kDefaultMeasSecs, 0}));
    QVERIFY(expectedHelium["meas_date"].toArray()[0].toInt() != kDefaultMeasSecs);
    // MNE-Python writes a new file ID when it saves a file
    QCOMPARE(out->values<fiff_int_t>(0, FIFF_FILE_ID, 5),
             (std::vector<fiff_int_t>{input["file_id"].toObject()["version"].toInt(), 0, 0, kDefaultMeasSecs, 0}));
    // ... a birthday of 2000-01-01 instead of one shifted with the measurement date, which keeps the age
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_BIRTH_DAY), std::vector<fiff_int_t>{kJulianDay2000});
    QVERIFY(expectedSubject["birthday"].toInt() != kJulianDay2000);
    // ... other replacement texts
    QCOMPARE(out->text(FIFFB_MEAS_INFO, FIFF_COMMENT), QString("mne_anonymize"));
    QCOMPARE(expected["description"].toString(), QString("Anonymized using a time shift to preserve age at acquisition"));
    QCOMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_HIS_ID), QString("mne_anonymize"));
    QCOMPARE(expectedSubject["his_id"].toString(), QString("0"));
    QCOMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_MIDDLE_NAME), QString("mne"));
    QCOMPARE(expectedSubject["middle_name"].toString(), QString("mne_anonymize"));
    // ... sex, handedness, weight, height and the project only with --brute, and the UTC offset is kept
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_SEX), std::vector<fiff_int_t>{inputSubject["sex"].toInt()});
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_HAND), std::vector<fiff_int_t>{inputSubject["hand"].toInt()});
    QCOMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_WEIGHT), std::vector<float>{static_cast<float>(inputSubject["weight"].toDouble())});
    QCOMPARE(out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_PROJ_ID), std::vector<fiff_int_t>{input["proj_id"].toInt()});
    QCOMPARE(out->text(FIFFB_MEAS_INFO, FIFF_PROJ_NAME), input["proj_name"].toString());
    QCOMPARE(out->text(FIFFB_MEAS_INFO, FIFF_UTC_OFFSET), input["utc_offset"].toString());
    QVERIFY(expected["utc_offset"].isNull());
}

//=============================================================================================================

void TestMneAnonymize::testMnePythonOracleDaysback()
{
    // Raw.anonymize(daysback=35) shifts the measurement and the birthday by 35 days, as --mdo 35 --sbo 35 do
    const QJsonObject json = oracle();
    QVERIFY(!json.isEmpty());
    const QJsonObject expected = json["daysback"].toObject();
    const QJsonObject expectedSubject = expected["subject_info"].toObject();
    const QString days = QString::number(expected["days"].toInt());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString fileIn = dir.filePath("phi_raw.fif");
    const QString fileOut = dir.filePath("anonymized_raw.fif");
    QVERIFY(QFile::copy(dataPath("phi_raw.fif"), fileIn));
    QString log;
    QVERIFY2(runTool({"--in", fileIn, "--out", fileOut, "--mdo", days, "--sbo", days, "--brute"}, &log) == 0, qPrintable(log));
    const std::optional<FiffContent> out = readContent(fileOut);
    QVERIFY(out);

    const QJsonArray expectedMeasDate = expected["meas_date"].toArray();
    QCOMPARE(out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_MEAS_DATE, 2),
             (std::vector<fiff_int_t>{expectedMeasDate[0].toInt(), expectedMeasDate[1].toInt()}));
    QCOMPARE(out->values<double>(FIFFB_MNE_ANNOTATIONS, FIFF_MEAS_DATE, 2),
             (std::vector<double>{expectedMeasDate[0].toDouble(), expectedMeasDate[1].toDouble()}));
    const QJsonArray expectedHeliumDate = expected["helium_info"].toObject()["meas_date"].toArray();
    QCOMPARE(out->values<fiff_int_t>(kFiffbHelium, FIFF_MEAS_DATE, 2),
             (std::vector<fiff_int_t>{expectedHeliumDate[0].toInt(), expectedHeliumDate[1].toInt()}));
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_BIRTH_DAY), std::vector<fiff_int_t>{expectedSubject["birthday"].toInt()});
    const QJsonObject expectedMeasId = expected["meas_id"].toObject();
    const std::vector<fiff_int_t> measId = out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_PARENT_BLOCK_ID, 5);
    QCOMPARE(measId.size(), std::size_t{5});
    QCOMPARE(measId[1], expectedMeasId["machid"].toArray()[0].toInt());
    QCOMPARE(measId[3], expectedMeasId["secs"].toInt());
    // mne_anonymize clears the microseconds of the IDs, MNE-Python keeps them
    QCOMPARE(measId[4], 0);
    QVERIFY(expectedMeasId["usecs"].toInt() != 0);

    // With --brute, as MNE-Python; MNE-Python removes the handedness, which has no "unknown", mne_anonymize writes 0
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_SEX), std::vector<fiff_int_t>{expectedSubject["sex"].toInt()});
    QCOMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_WEIGHT), std::vector<float>{static_cast<float>(expectedSubject["weight"].toDouble())});
    QCOMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_HEIGHT), std::vector<float>{static_cast<float>(expectedSubject["height"].toDouble())});
    QCOMPARE(out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_PROJ_ID), std::vector<fiff_int_t>{expected["proj_id"].toInt()});
    QCOMPARE(out->text(FIFFB_MEAS_INFO, FIFF_PROJ_NAME), expected["proj_name"].toString());
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_HAND), std::vector<fiff_int_t>{0});
    QVERIFY(!expectedSubject.contains("hand"));
}

//=============================================================================================================

void TestMneAnonymize::testAllTagsBruteVerbose()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString fileIn = dir.filePath("all_tags.fif");
    const QString fileOut = dir.filePath("all_tags_out.fif");
    QVERIFY(writeAllTagsFile(fileIn));
    QString log;
    QVERIFY2(runTool({"--in", fileIn, "--out", fileOut, "--brute", "--verbose", "--mne_environment", "--his", "HIS-NEW"}, &log) == 0,
             qPrintable(log));
    const std::optional<FiffContent> out = readContent(fileOut);
    QVERIFY(out);

    const QString anon("mne_anonymize");
    QCOMPARE(out->text(FIFFB_MEAS, FIFF_COMMENT), QString("comment outside the measurement info"));
    QCOMPARE(out->text(FIFFB_MEAS_INFO, FIFF_COMMENT), anon);
    QCOMPARE(out->text(FIFFB_MEAS_INFO, FIFF_EXPERIMENTER), anon);
    QCOMPARE(out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_MEAS_DATE, 2), (std::vector<fiff_int_t>{kDefaultMeasSecs, 0}));
    // A subject ID stored as a float cannot be read and is copied as it is
    QCOMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_ID), std::vector<float>{7.0f});
    QVERIFY(log.contains("Tag 400 has the unexpected data type 4"));
    QCOMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_FIRST_NAME), anon);
    QCOMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_MIDDLE_NAME), QString("mne"));
    QCOMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_LAST_NAME), anon);
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_BIRTH_DAY), std::vector<fiff_int_t>{kJulianDay2000});
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_SEX), std::vector<fiff_int_t>{0});
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_HAND), std::vector<fiff_int_t>{0});
    QCOMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_WEIGHT), std::vector<float>{0.0f});
    QCOMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_HEIGHT), std::vector<float>{0.0f});
    QCOMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_COMMENT), anon);
    QCOMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_HIS_ID), QString("HIS-NEW"));
    QCOMPARE(out->values<fiff_int_t>(FIFFB_PROJECT, FIFF_PROJ_ID), std::vector<fiff_int_t>{0});
    QCOMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_NAME), anon);
    QCOMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_AIM), anon);
    QCOMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_PERSONS), anon);
    QCOMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_COMMENT), anon);
    QCOMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_SERIAL), anon);
    QCOMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_SITE), anon);
    QCOMPARE(out->text(FIFFB_MNE_ENV, FIFF_MNE_ENV_WORKING_DIR), anon);
    QCOMPARE(out->text(FIFFB_MNE_ENV, FIFF_MNE_ENV_COMMAND_LINE), anon);
    // MRI data is copied unchanged, with a warning
    QCOMPARE(out->values<fiff_int_t>(FIFFB_MRI_SLICE, FIFF_MRI_PIXEL_DATA, 4), (std::vector<fiff_int_t>{1, 2, 3, 4}));
    QVERIFY(log.contains("Warning: The input fif file contains MRI data."));

    // The verbose log names every change; bytes that are not UTF-8 are shown as U+FFFD, as QString::fromUtf8 does
    QVERIFY(log.contains(QString::fromUtf8("Subject last name changed: D\xC3\xB6\xEF\xBF\xBD"
                                           "e -> mne_anonymize")));
    QVERIFY(log.contains("Measurement date changed: 04.03.2021 05:06:07.000"));
    QVERIFY(log.contains("01.01.2000 01:01:00.000"));
    QVERIFY(log.contains("Subject birthday date changed:  -> 01.01.2000"));
    QVERIFY(log.contains("Subject sex changed: invalid-code -> unknown"));
    QVERIFY(log.contains("Subject handedness changed: invalid-code -> unknown"));
    QVERIFY(log.contains("Subject weight changed: 61.5 -> 0"));
    QVERIFY(log.contains("Device site changed: Example Hospital -> mne_anonymize"));
    QVERIFY(log.contains("MNE command line info changed: mne_process_raw --raw jane.fif -> mne_anonymize"));
    QVERIFY(log.contains("MNE Anonymize finished correctly: all_tags.fif -> all_tags_out.fif"));
}

//=============================================================================================================

void TestMneAnonymize::testAllTagsDefaultsAndInvalidDates()
{
    // Without --brute and --mne_environment the subject's sex, handedness, weight and height, the project's ID, name,
    // aim and comment and the MNE environment are kept; an invalid date writes 0
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString fileIn = dir.filePath("all_tags.fif");
    const QString fileOut = dir.filePath("all_tags_out.fif");
    QVERIFY(writeAllTagsFile(fileIn));
    QString log;
    QVERIFY2(runTool({"--in", fileIn, "--out", fileOut, "--md", "31022001", "--sb", "99999999", "--silent"}, &log) == 0, qPrintable(log));
    const std::optional<FiffContent> out = readContent(fileOut);
    QVERIFY(out);
    QVERIFY(!log.contains("MNE Anonymize finished correctly"));

    QCOMPARE(out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_MEAS_DATE, 2), (std::vector<fiff_int_t>{0, 0}));
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_BIRTH_DAY), std::vector<fiff_int_t>{0});
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_SEX), std::vector<fiff_int_t>{7});
    QCOMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_HAND), std::vector<fiff_int_t>{9});
    QCOMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_WEIGHT), std::vector<float>{61.5f});
    QCOMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_HEIGHT), std::vector<float>{172.0f});
    QCOMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_HIS_ID), QString("mne_anonymize"));
    QCOMPARE(out->values<fiff_int_t>(FIFFB_PROJECT, FIFF_PROJ_ID), std::vector<fiff_int_t>{42});
    QCOMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_NAME), QString("Secret project"));
    QCOMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_AIM), QString("Find Jane"));
    QCOMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_PERSONS), QString("mne_anonymize"));
    QCOMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_COMMENT), QString("Pilot"));
    QCOMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_SERIAL), QString("mne_anonymize"));
    QCOMPARE(out->text(FIFFB_MNE_ENV, FIFF_MNE_ENV_WORKING_DIR), QString("/home/jane"));
    QCOMPARE(out->text(FIFFB_MNE_ENV, FIFF_MNE_ENV_COMMAND_LINE), QString("mne_process_raw --raw jane.fif"));
}

//=============================================================================================================

void TestMneAnonymize::testUnusualHeaders()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    // A newer FIFF version is warned about; a free list is not copied
    const QString newer = dir.filePath("newer.fif");
    QVERIFY(writeOddHeaderFile(newer, true));
    QString log;
    QCOMPARE(runTool({"--in", newer, "--out", dir.filePath("newer_out.fif")}, &log), 0);
    QVERIFY(log.contains("First tag is not a valid ID tag"));
    QVERIFY(log.contains("This file contains a Free List of tags"));
    std::optional<FiffContent> out = readContent(dir.filePath("newer_out.fif"));
    QVERIFY(out);
    QVERIFY(!out->tag(0, FIFF_FREE_LIST));
    QCOMPARE(out->text(FIFFB_MEAS, FIFF_EXPERIMENTER), QString("mne_anonymize"));

    // Without a directory pointer the second tag is reported
    const QString noPointer = dir.filePath("no_pointer.fif");
    QVERIFY(writeOddHeaderFile(noPointer, false));
    QCOMPARE(runTool({"--in", noPointer, "--out", dir.filePath("no_pointer_out.fif")}, &log), 0);
    QVERIFY(log.contains("Second tag is not a valid Tag directory pointer tag"));
    out = readContent(dir.filePath("no_pointer_out.fif"));
    QVERIFY(out);
    QCOMPARE(out->text(FIFFB_MEAS, FIFF_EXPERIMENTER), QString("mne_anonymize"));

    // Files that cannot be opened
    FiffAnonymizer anonymizer;
    QCOMPARE(anonymizer.setInFile(dir.filePath("missing.fif").toStdString()), 0);
    QCOMPARE(anonymizer.setOutFile(dir.filePath("missing_out.fif").toStdString()), 0);
    QCOMPARE(anonymizer.anonymizeFile(), 1);
    QCOMPARE(anonymizer.setInFile(newer.toStdString()), 0);
    QCOMPARE(anonymizer.setOutFile(dir.filePath("no/such/dir/out.fif").toStdString()), 0);
    QCOMPARE(anonymizer.anonymizeFile(), 1);
}

//=============================================================================================================

void TestMneAnonymize::testCommandLineExitCodes()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString fileIn = dir.filePath("all_tags.fif");
    QVERIFY(writeAllTagsFile(fileIn));
    QString log;

    QCOMPARE(runTool({"--help"}, &log), 0);
    QVERIFY(log.contains("--measurement_date_offset <days>"));
    QVERIFY(log.contains("Serial number and site of the acquisition device"));
    QCOMPARE(runTool({"--version"}, &log), 0);
    QVERIFY(log.contains("MNE-ANONYMIZE"));
    QCOMPARE(runTool({"--no-such-option"}, &log), 1);
    QVERIFY(log.contains("no-such-option"));

    // Without an input file the help is shown; without --no-gui the GUI is named
    QCOMPARE(runTool({}, &log), 1);
    QVERIFY(log.contains("mne_anonymize_gui"));
    QCOMPARE(runTool({"--no-gui"}, &log), 1);
    QVERIFY(log.contains("No valid input file specified."));

    // A date and an offset for the same date exclude each other
    QCOMPARE(runTool({"--in", fileIn, "--md", "01012000", "--mdo", "3"}, &log), 1);
    QVERIFY(log.contains("You cannot specify the measurement date and the measurement date offset at the same time."));
    QCOMPARE(runTool({"--in", fileIn, "--sb", "01012000", "--sbo", "3"}, &log), 1);
    QVERIFY(log.contains("You cannot specify the subject's birthday and the subject's birthday offset at the same time."));

    // Paths that are no files
    QCOMPARE(runTool({"--in", dir.path()}, &log), 1);
    QVERIFY(log.contains("Input file is not a file."));
    QCOMPARE(runTool({"--in", fileIn, "--out", dir.path()}, &log), 1);
    QVERIFY(log.contains("Output file is infact a folder."));
    QCOMPARE(runTool({"--in", fileIn, "--out", dir.filePath("no/such/dir/out.fif")}, &log), 1);
    QVERIFY(log.contains("Problem opening the output file"));
}

//=============================================================================================================

void TestMneAnonymize::testDeleteConfirmation()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString fileIn = dir.filePath("all_tags.fif");
    const QString fileOut = dir.filePath("all_tags_out.fif");
    QString log;

    // Anything but "Y" keeps the input file
    QVERIFY(writeAllTagsFile(fileIn));
    QCOMPARE(runTool({"--in", fileIn, "--out", fileOut, "--delete_input_file_after"}, &log, "n\n"), 0);
    QVERIFY(log.contains("Are you sure you want to delete the input file? [Y/n]"));
    QVERIFY(QFile::exists(fileIn));
    QVERIFY(QFile::exists(fileOut));

    QCOMPARE(runTool({"--in", fileIn, "--out", fileOut, "--delete_input_file_after", "--verbose"}, &log, "Y\n"), 0);
    QVERIFY(log.contains("Input file deleted."));
    QVERIFY(!QFile::exists(fileIn));
    QVERIFY(QFile::exists(fileOut));
}

//=============================================================================================================

void TestMneAnonymize::testInPlaceConfirmation()
{
    // Writing over the input file needs the input file deleted: the output is written to a random name first
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString fileIn = dir.filePath("all_tags.fif");
    QVERIFY(writeAllTagsFile(fileIn));
    QString log;

    QCOMPARE(runTool({"--in", fileIn, "--out", fileIn}, &log, "n\n"), 0);
    QVERIFY(log.contains("You have requested to save the output file with the same name as the input file."));
    QStringList files = QDir(dir.path()).entryList(QDir::Files);
    QCOMPARE(files.size(), 2);
    QVERIFY(files.contains("all_tags.fif"));
    std::optional<FiffContent> content = readContent(fileIn);
    QVERIFY(content);
    QCOMPARE(content->text(FIFFB_SUBJECT, FIFF_SUBJ_FIRST_NAME), QString("Jane"));
    files.removeAll("all_tags.fif");
    QVERIFY(QRegularExpression("^mne_anonymize_[a-l]{12}\\.fif$").match(files.first()).hasMatch());
    QVERIFY(QFile::remove(dir.filePath(files.first())));

    QCOMPARE(runTool({"--in", fileIn, "--out", fileIn, "--verbose"}, &log, "Y\n"), 0);
    QVERIFY(log.contains("renamed as: all_tags.fif"));
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files), QStringList{"all_tags.fif"});
    content = readContent(fileIn);
    QVERIFY(content);
    QCOMPARE(content->text(FIFFB_SUBJECT, FIFF_SUBJ_FIRST_NAME), QString("mne_anonymize"));
}

//=============================================================================================================

void TestMneAnonymize::testHelpNamesValueKinds()
{
    // Dates take a date, offsets a number of days
    const TestSettingsControllerCl controller(toArgs({"mne_anonymize", "--in", "unused.fif"}));
    const QString help = QString::fromStdString(controller.helpText());
    QVERIFY(QRegularExpression(R"(--measurement_date <date>\s)").match(help).hasMatch());
    QVERIFY(QRegularExpression(R"(--measurement_date_offset <days>\s)").match(help).hasMatch());
    QVERIFY(QRegularExpression(R"(--subject_birthday <date>\s)").match(help).hasMatch());
    QVERIFY(QRegularExpression(R"(--subject_birthday_offset <days>\s)").match(help).hasMatch());
    QVERIFY(help.contains("number of days to subtract from the subject's birthday"));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

QTEST_GUILESS_MAIN(TestMneAnonymize)
#include "test_mne_anonymize.moc"
