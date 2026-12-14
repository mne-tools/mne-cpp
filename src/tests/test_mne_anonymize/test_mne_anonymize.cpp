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
 *           Reference values are generated with MNE-Python 1.13 (Raw.anonymize) by data/make_anonymize_oracle.py.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/child_process.h"
#include "../common/mne_test.h"
#include <mne/base/json.h>
#include "../common/test_files.h"
#include "../../apps/mne_anonymize/core/fiffanonymizer.h"
#include "../../tools/preprocessing/mne_anonymize/settingscontrollercl.h"
#include <mne/base/byte_stream.h>
#include <mne/base/log.h>
#include <mne/base/string_utils.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/base/temporary_directory.h>
#include <mne/base/process.h>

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
#include <memory>
#include <cstdint>
#include <algorithm>
#include <fstream>
#include <system_error>
#include <regex>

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

    std::string randomFileName()
    {
        return generateRandomFileName();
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

std::vector<std::string> toArgs(const mne::StringList& arguments)
{
    std::vector<std::string> args;
    for (const std::string& argument : arguments) {
        args.push_back(argument);
    }
    return args;
}

std::chrono::year_month_day ymd(int year, unsigned month, unsigned day)
{
    return std::chrono::year_month_day{std::chrono::year{year}, std::chrono::month{month}, std::chrono::day{day}};
}

/** What the tests ask of a path, as QFileInfo answers it. */
struct PathInfo
{
    std::filesystem::path path;

    std::string absoluteFilePath() const
    {
        return mne::utf8_from_path(std::filesystem::absolute(path));
    }

    std::string fileName() const
    {
        return mne::utf8_from_path(path.filename());
    }

    bool isFile() const
    {
        return std::filesystem::is_regular_file(path);
    }

    bool isDir() const
    {
        return std::filesystem::is_directory(path);
    }
};

PathInfo fileInfo(const std::filesystem::path& path)
{
    return PathInfo{path};
}

/** Seconds since the epoch of a local date and time, as QDateTime(QDate, QTime, QTimeZone::LocalTime). */
std::int64_t localSecs(int year, int month, int day, int hour, int minute, int second)
{
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
    tm.tm_isdst = -1;
    return static_cast<std::int64_t>(std::mktime(&tm));
}

/** The local date and time of @p secs. */
std::tm localTime(std::int64_t secs)
{
    const auto time = static_cast<std::time_t>(secs);
    std::tm tm{};
#ifdef _WIN32
    // localtime_s() ends the process for a time before 1970 (the invalid parameter handler); such a time stays 1970
    const std::time_t valid = time < 0 ? 0 : time;
    localtime_s(&tm, &valid);
#else
    localtime_r(&time, &tm);
#endif
    return tm;
}

/** @p secs moved by @p days local days at the same local time of day, as QDateTime::addDays() in local time. */
std::int64_t addLocalDays(std::int64_t secs, int days)
{
    std::tm tm = localTime(secs);
    tm.tm_mday += days;
    tm.tm_isdst = -1;
    return static_cast<std::int64_t>(std::mktime(&tm));
}

/** The local date of @p secs as days since 1970-01-01. */
std::int64_t localDay(std::int64_t secs)
{
    const std::tm tm = localTime(secs);
    const std::chrono::sys_days day{std::chrono::year{tm.tm_year + 1900} / std::chrono::month{static_cast<unsigned>(tm.tm_mon + 1)} /
                                    std::chrono::day{static_cast<unsigned>(tm.tm_mday)}};
    return day.time_since_epoch().count();
}

/** The days from the local date of @p from to that of @p to, as QDateTime::daysTo(). */
std::int64_t localDaysTo(std::int64_t from, std::int64_t to)
{
    return localDay(to) - localDay(from);
}

/** The Julian day of a date, as QDate::toJulianDay(). */
std::int64_t julianDay(int year, unsigned month, unsigned day)
{
    constexpr std::int64_t kJulianDayOfEpoch = 2440588; // 1970-01-01
    return std::chrono::sys_days{ymd(year, month, day)}.time_since_epoch().count() + kJulianDayOfEpoch;
}

/** The names of the files in @p dir, sorted, as QDir::entryList(QDir::Files). */
mne::StringList fileNames(const std::filesystem::path& dir)
{
    mne::StringList names;
    for (const std::filesystem::directory_entry& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.is_regular_file()) {
            names.push_back(mne::utf8_from_path(entry.path().filename()));
        }
    }
    std::ranges::sort(names);
    return names;
}


// The value of the first tag of @p kind in @p file
std::optional<FIFFTag> firstTag(const std::string& file, fiff_int_t kind)
{
    FIFFStream stream(file);
    if (!stream.open()) {
        return std::nullopt;
    }
    std::optional<FIFFTag> tag;
    while ((tag = stream.read_tag()) && tag->kind != kind) {
    }
    return tag;
}

std::string sampleRawFile()
{
    return mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
}

// Outputs land next to the input by default, so work on a copy to keep the test data read-only.
std::string copyInputTo(const mne::TemporaryDirectory& dir)
{
    const std::string copy = mne::utf8_from_path(dir.file_path("sample_audvis_trunc_raw.fif"));
    if (!dir.is_valid() || !mne::test::copy_file(sampleRawFile(), copy)) {
        return std::string();
    }
    return copy;
}

// The fixtures of make_anonymize_oracle.py
std::string dataPath(const std::string& name)
{
    return std::string(ANONYMIZE_DATA_DIR "/") + name;
}

mne::JSONObject oracle()
{
    const std::optional<std::string> file = mne::test::read_file(dataPath("anonymize_oracle.json"));
    if (!file) {
        return {};
    }
    return mne::JSONDocument::from_json(*file).object();
}

// Runs the mne_anonymize binary in UTC, so that the local dates it works with are UTC dates as in MNE-Python
int runTool(const mne::StringList& args, std::string* output = nullptr, const std::string& input = std::string())
{
    std::string path = mne::utf8_from_path(mne::executable_dir()) + "/../bin/mne_anonymize";
#ifdef _WIN32
    path += ".exe";
#endif
    mne::ProcessOptions options;
    options.environment = {{"TZ", "UTC0"}};
    options.timeout = std::chrono::milliseconds(30000);
    // The answers to the tool's questions, then the end of its input
    options.input = [&input, given = false](std::string& next) mutable {
        if (!given) {
            next = input;
            given = true;
        }
        return false;
    };
    const mne::ProcessResult process = mne::test::run_process_merged(mne::path_from_utf8(path), args, options);
    if (!process.started || process.timed_out || process.crashed) {
        return -1;
    }
    if (output) {
        *output = process.std_out;
    }
    return process.exit_code;
}

// The tags of a FIFF file: the first of each kind per innermost block, and all digitization points and data buffers
struct FiffContent
{
    std::map<std::pair<fiff_int_t, fiff_int_t>, FIFFTag> tags;
    std::vector<FIFFTag> digPoints;
    std::vector<FIFFTag> buffers;

    const FIFFTag* tag(fiff_int_t block, fiff_int_t kind) const
    {
        const auto found = tags.find({block, kind});
        return found == tags.end() ? nullptr : &found->second;
    }

    std::string text(fiff_int_t block, fiff_int_t kind) const
    {
        const FIFFTag* found = tag(block, kind);
        return found ? found->to_string() : std::string();
    }

    // The first @p count values of type T (the stored values, whatever the type of the tag)
    template<typename T>
    std::vector<T> values(fiff_int_t block, fiff_int_t kind, std::size_t count = 1) const
    {
        const FIFFTag* found = tag(block, kind);
        if (!found || found->size() < count * sizeof(T)) {
            return {};
        }
        std::vector<T> result(count);
        std::memcpy(result.data(), found->data(), count * sizeof(T));
        return result;
    }
};

// Reads the tags in their order in the file, so that files without a directory pointer can be read as well
std::optional<FiffContent> readContent(const std::string& file)
{
    std::unique_ptr<ByteStream> bytes = FileByteStream::open(mne::path_from_utf8(file), FileByteStream::Mode::Read);
    if (!bytes) {
        return std::nullopt;
    }
    FIFFStream stream(std::move(bytes));
    FiffContent content;
    std::vector<fiff_int_t> blocks{0};
    while (std::optional<FIFFTag> tag = stream.read_tag()) {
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

bool sameData(const FIFFTag& a, const FIFFTag& b)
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
bool writeAllTagsFile(const std::string& path)
{
    const std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(path);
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
    stream->write_id(FIFF_BLOCK_ID, FIFFId::new_file_id());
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
    FIFFTag birthday;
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
bool writeOddHeaderFile(const std::string& path, bool secondTagIsDirPointer)
{
    std::unique_ptr<ByteStream> bytes = FileByteStream::open(mne::path_from_utf8(path), FileByteStream::Mode::Write);
    if (!bytes) {
        return false;
    }
    FIFFStream stream(std::move(bytes));
    FIFFId id = FIFFId::new_file_id();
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
class TestMneAnonymize
{
public:
    TestMneAnonymize();

public:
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
    void testDeleteInputFileFails();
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
    void verifyTags(mne::FIFFStream& outStream,
                    std::string testArg = "blank");
    int mDaysToOffsetDates;
    std::int64_t mDefaultMeasDate; /**< 2000-01-01 01:01:00 local time, in seconds since the epoch. */
};

//=============================================================================================================

TestMneAnonymize::TestMneAnonymize()
: mDaysToOffsetDates(35)
, mDefaultMeasDate(localSecs(2000, 1, 1, 1, 1, 0))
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

    MNE_VERIFY(!anonymizer.isFileInSet());
    MNE_VERIFY(!anonymizer.isFileOutSet());
    MNE_VERIFY(anonymizer.getFileNameIn().empty());
    MNE_VERIFY(anonymizer.getFileNameOut().empty());
    MNE_VERIFY(!anonymizer.getVerboseMode());
    MNE_VERIFY(!anonymizer.getBruteMode());
    MNE_VERIFY(!anonymizer.getMNEEnvironmentMode());
    MNE_VERIFY(anonymizer.getMeasurementDate() == ymd(2000, 1, 1));
    MNE_COMPARE(anonymizer.getMeasurementDayOffset(), 0);
    MNE_VERIFY(!anonymizer.getUseMeasurementDayOffset());
    MNE_VERIFY(anonymizer.getSubjectBirthday() == ymd(2000, 1, 1));
    MNE_COMPARE(anonymizer.getSubjectBirthdayOffset(), 0);
    MNE_VERIFY(!anonymizer.getUseSubjectBirthdayOffset());
    MNE_COMPARE(anonymizer.getSubjectHisID(), std::string("mne_anonymize"));

    MNE_COMPARE(anonymizer.anonymizeFile(), 1);
    MNE_COMPARE(anonymizer.setInFile("input.fif"), 0);
    MNE_COMPARE(anonymizer.anonymizeFile(), 1);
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

    MNE_VERIFY(anonymizer.getVerboseMode());
    MNE_VERIFY(anonymizer.getBruteMode());
    MNE_VERIFY(anonymizer.getMNEEnvironmentMode());
    MNE_VERIFY(anonymizer.getMeasurementDate() == measurementDate);
    MNE_COMPARE(anonymizer.getMeasurementDayOffset(), 42);
    MNE_VERIFY(anonymizer.getUseMeasurementDayOffset());
    MNE_VERIFY(anonymizer.getSubjectBirthday() == birthday);
    MNE_COMPARE(anonymizer.getSubjectBirthdayOffset(), 17);
    MNE_VERIFY(anonymizer.getUseSubjectBirthdayOffset());
    MNE_COMPARE(anonymizer.getSubjectHisID(), std::string("subject-001"));

    anonymizer.setMeasurementDate("05042001");
    anonymizer.setSubjectBirthday("03021980");
    MNE_VERIFY(anonymizer.getMeasurementDate() == ymd(2001, 4, 5));
    MNE_VERIFY(anonymizer.getSubjectBirthday() == ymd(1980, 2, 3));

    // Like QDate::fromString(text, "ddMMyyyy"), anything but a valid DDMMYYYY date is invalid
    anonymizer.setMeasurementDate("31022001");
    MNE_VERIFY(!anonymizer.getMeasurementDate().ok());
    anonymizer.setSubjectBirthday("3121980");
    MNE_VERIFY(!anonymizer.getSubjectBirthday().ok());

    MNE_COMPARE(anonymizer.setInFile("input.fif"), 0);
    MNE_VERIFY(anonymizer.isFileInSet());
    MNE_COMPARE(anonymizer.setOutFile("input.fif"), 1);
    MNE_VERIFY(!anonymizer.isFileOutSet());
    MNE_COMPARE(anonymizer.setOutFile("output.fif"), 0);
    MNE_VERIFY(anonymizer.isFileOutSet());
    MNE_VERIFY(std::filesystem::path(anonymizer.getFileNameIn()).is_absolute());
    MNE_VERIFY(std::filesystem::path(anonymizer.getFileNameOut()).is_absolute());
}

//=============================================================================================================

void TestMneAnonymize::testNonAsciiHisId()
{
    // A HIS ID with characters outside ASCII is written whole, as UTF-8
    mne::TemporaryDirectory tempDir;
    const std::string fileIn = mne::utf8_from_path(tempDir.file_path("his_id.fif"));
    const std::string fileOut = mne::utf8_from_path(tempDir.file_path("his_id_anonymized.fif"));
    {
        const std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(fileIn);
        MNE_VERIFY(stream);
        stream->start_block(FIFFB_MEAS);
        stream->start_block(FIFFB_SUBJECT);
        stream->write_string(FIFF_SUBJ_HIS_ID, "patient-1");
        stream->end_block(FIFFB_SUBJECT);
        stream->end_block(FIFFB_MEAS);
        stream->end_file();
    }
    const std::string hisId = std::string("Jörg-Müller-ß");
    FiffAnonymizer anonymizer;
    anonymizer.setSubjectHisId(hisId);
    MNE_COMPARE(anonymizer.setInFile(fileIn), 0);
    MNE_COMPARE(anonymizer.setOutFile(fileOut), 0);
    MNE_COMPARE(anonymizer.anonymizeFile(), 0);

    FIFFStream stream(fileOut);
    MNE_VERIFY(stream.open());
    std::optional<FIFFTag> tag;
    while ((tag = stream.read_tag()) && tag->kind != FIFF_SUBJ_HIS_ID) {
    }
    MNE_VERIFY(tag);
    MNE_COMPARE(tag->to_string(), hisId);
}

//=============================================================================================================

void TestMneAnonymize::testAnonymizerCopyAndMove()
{
    FiffAnonymizer original;
    original.setBruteMode(true);
    original.setMeasurementDateOffset(23);
    original.setSubjectHisId("subject-002");

    FiffAnonymizer copy(original);
    MNE_COMPARE(copy.getBruteMode(), original.getBruteMode());
    MNE_COMPARE(copy.getMeasurementDayOffset(), original.getMeasurementDayOffset());
    MNE_COMPARE(copy.getSubjectHisID(), original.getSubjectHisID());

    FiffAnonymizer moved(std::move(copy));
    MNE_COMPARE(moved.getBruteMode(), original.getBruteMode());
    MNE_COMPARE(moved.getMeasurementDayOffset(), original.getMeasurementDayOffset());
    MNE_COMPARE(moved.getSubjectHisID(), original.getSubjectHisID());
}

//=============================================================================================================

void TestMneAnonymize::testCommandLineConfiguration()
{
    mne::TemporaryDirectory temporaryDir;
    MNE_VERIFY(temporaryDir.is_valid());
    const std::string inputFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    const std::string outputFile = mne::utf8_from_path(temporaryDir.file_path("explicit-output.fif"));
    const mne::StringList arguments{
        "mne_anonymize", "--no-gui", "--in", inputFile, "--out", outputFile,
        "--verbose", "--silent", "--brute", "--delete_input_file_after",
        "--avoid_delete_confirmation", "--measurement_date", "05042001",
        "--subject_birthday", "03021980", "--his", "subject-007", "--mne_environment"};

    TestSettingsControllerCl controller(toArgs(arguments));
    MNE_COMPARE(fileInfo(controller.getFiInFile()).absoluteFilePath(), mne::utf8_from_path(std::filesystem::absolute(mne::path_from_utf8(inputFile))));
    MNE_COMPARE(fileInfo(controller.getFiOutFile()).absoluteFilePath(), mne::utf8_from_path(std::filesystem::absolute(mne::path_from_utf8(outputFile))));
    MNE_VERIFY(controller.deleteInputFileAfter());
    MNE_VERIFY(!controller.deleteInputFileConfirmation());
    MNE_VERIFY(!controller.anonymizer()->getVerboseMode());
    MNE_VERIFY(controller.anonymizer()->getBruteMode());
    MNE_VERIFY(controller.anonymizer()->getMNEEnvironmentMode());
    MNE_VERIFY(controller.anonymizer()->getMeasurementDate() == ymd(2001, 4, 5));
    MNE_VERIFY(controller.anonymizer()->getSubjectBirthday() == ymd(1980, 2, 3));
    MNE_COMPARE(controller.anonymizer()->getSubjectHisID(), std::string("subject-007"));

    const std::regex randomNamePattern("^mne_anonymize_[a-l1-9]{12}\\.fif$");
    MNE_VERIFY(std::regex_search(controller.randomFileName(), randomNamePattern));

    TestSettingsControllerCl sameFileController(
        toArgs({"mne_anonymize", "--no-gui", "--in", inputFile, "--out", inputFile}));
    MNE_VERIFY(fileInfo(sameFileController.getFiOutFile()).absoluteFilePath() != fileInfo(sameFileController.getFiInFile()).absoluteFilePath());
    MNE_VERIFY(std::regex_search(fileInfo(sameFileController.getFiOutFile()).fileName(), randomNamePattern));
}

//=============================================================================================================

void TestMneAnonymize::testCommandLineOffsetsAndInvalidPaths()
{
    const std::string inputFile = mne::utf8_from_path(mne::executable_dir()) + "/../resources/data/mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif";
    TestSettingsControllerCl offsetController(
        toArgs({"mne_anonymize", "--no-gui", "--in", inputFile,
                "--measurement_date_offset", "41", "--subject_birthday_offset", "17"}));
    MNE_VERIFY(offsetController.anonymizer()->getUseMeasurementDayOffset());
    MNE_COMPARE(offsetController.anonymizer()->getMeasurementDayOffset(), 41);
    MNE_VERIFY(offsetController.anonymizer()->getUseSubjectBirthdayOffset());
    MNE_COMPARE(offsetController.anonymizer()->getSubjectBirthdayOffset(), 17);
    MNE_VERIFY(fileInfo(offsetController.getFiOutFile()).fileName().ends_with("_anonymized.fif"));

    TestSettingsControllerCl missingInputController(
        toArgs({"mne_anonymize", "--no-gui", "--in", "/path/that/does/not/exist.fif"}));
    MNE_VERIFY(!fileInfo(missingInputController.getFiInFile()).isFile());
    MNE_COMPARE(missingInputController.run(), 1);

    mne::TemporaryDirectory temporaryDir;
    MNE_VERIFY(temporaryDir.is_valid());
    TestSettingsControllerCl directoryOutputController(
        toArgs({"mne_anonymize", "--no-gui", "--in", inputFile, "--out", mne::utf8_from_path(temporaryDir.path())}));
    MNE_VERIFY(fileInfo(directoryOutputController.getFiOutFile()).isDir());

    TestSettingsControllerCl defaultController;
    MNE_VERIFY(defaultController.getFiInFile().empty());
    MNE_VERIFY(defaultController.getFiOutFile().empty());
    MNE_COMPARE(defaultController.run(), 1);
}

//=============================================================================================================

void TestMneAnonymize::testCompactedAndSingleDashOptions()
{
    // One-letter flags may be compacted as with QCommandLineParser, and the longer short names take a single dash
    const std::string inputFile = sampleRawFile();
    TestSettingsControllerCl controller(
        toArgs({"mne_anonymize", "-bvi" + inputFile, "-md", "05042001", "-sbo", "12", "-his", "subject-008"}));
    MNE_COMPARE(fileInfo(controller.getFiInFile()).absoluteFilePath(), mne::utf8_from_path(std::filesystem::absolute(mne::path_from_utf8(inputFile))));
    MNE_VERIFY(controller.anonymizer()->getBruteMode());
    MNE_VERIFY(controller.anonymizer()->getVerboseMode());
    MNE_VERIFY(controller.anonymizer()->getMeasurementDate() == ymd(2001, 4, 5));
    MNE_VERIFY(controller.anonymizer()->getUseSubjectBirthdayOffset());
    MNE_COMPARE(controller.anonymizer()->getSubjectBirthdayOffset(), 12);
    MNE_COMPARE(controller.anonymizer()->getSubjectHisID(), std::string("subject-008"));

    TestSettingsControllerCl doubleDashController(toArgs({"mne_anonymize", "--in", inputFile, "--mdo", "3"}));
    MNE_VERIFY(doubleDashController.anonymizer()->getUseMeasurementDayOffset());
    MNE_COMPARE(doubleDashController.anonymizer()->getMeasurementDayOffset(), 3);
}

//=============================================================================================================

void TestMneAnonymize::testMeasurementDateOffsetAcrossDst()
{
    // Days are subtracted from the local date and keep the local time of day, as QDateTime::addDays does
    mne::TemporaryDirectory tempDir;
    const std::string sFileIn(copyInputTo(tempDir));
    MNE_VERIFY(!sFileIn.empty());
    const std::string sFileOut(mne::utf8_from_path(tempDir.file_path("offset_dst.fif")));
    const int days = 200;

    TestSettingsControllerCl controller(
        toArgs({"mne_anonymize", "--in", sFileIn, "--out", sFileOut, "--measurement_date_offset", std::to_string(days), "--silent"}));
    MNE_COMPARE(controller.run(), 0);

    const std::optional<FIFFTag> inTag = firstTag(sFileIn, FIFF_MEAS_DATE);
    const std::optional<FIFFTag> outTag = firstTag(sFileOut, FIFF_MEAS_DATE);
    MNE_VERIFY(inTag && outTag);
    const std::int64_t expected = addLocalDays(*inTag->to_int(), -days);
    MNE_COMPARE(static_cast<std::int64_t>(*outTag->to_int()), expected);
}

//=============================================================================================================

void TestMneAnonymize::testDefaultOutput()
{
    // Init testing arguments
    mne::TemporaryDirectory tempDir;
    const std::string sFileIn(copyInputTo(tempDir));
    MNE_VERIFY(!sFileIn.empty());
    std::string sFileOut(mne::utf8_from_path(tempDir.file_path("sample_audvis_trunc_raw_anonymized.fif")));

    Log::info("\n\n-------------------------testDefaultOutput-------------------------------------");
    Log::info("sFileIn {}", sFileIn);

    mne::StringList arguments;
    arguments.push_back(mne::utf8_from_path(mne::executable_dir()) + "/mne_anonymize");
    arguments.push_back("--in");
    arguments.push_back(sFileIn);
    arguments.push_back("--no-gui");

    Log::info("arguments {}", mne::join(arguments, ", "));

    if (std::filesystem::exists(mne::path_from_utf8(sFileOut))) {
        std::filesystem::remove(mne::path_from_utf8(sFileOut));
    }

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sFileOut)));

    std::filesystem::remove(mne::path_from_utf8(sFileOut));
}

//=============================================================================================================

void TestMneAnonymize::testDeleteInputFile()
{
    // Init testing arguments
    mne::TemporaryDirectory tempDir;
    MNE_VERIFY(tempDir.is_valid());
    const std::string sFileIn(sampleRawFile());
    std::string sFileInTest(mne::utf8_from_path(tempDir.file_path("testing0.fif")));
    std::string sFileOutTest(mne::utf8_from_path(tempDir.file_path("testing0_anonymized.fif")));

    Log::info("\n\n-------------------------testDeleteInputFile-------------------------------------");
    Log::info("sFileIn {}", sFileIn);

    mne::test::copy_file(sFileIn, sFileInTest);
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sFileInTest)));

    mne::StringList arguments;
    arguments.push_back(mne::utf8_from_path(mne::executable_dir()) + "/mne_anonymize");
    arguments.push_back("--in");
    arguments.push_back(sFileInTest);
    arguments.push_back("--out");
    arguments.push_back(sFileOutTest);
    arguments.push_back("--no-gui");
    arguments.push_back("--delete_input_file_after");
    arguments.push_back("--avoid_delete_confirmation");

    Log::info("arguments {}", mne::join(arguments, ", "));

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();

    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(sFileInTest)));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sFileOutTest)));

    std::filesystem::remove(mne::path_from_utf8(sFileOutTest));
}

//=============================================================================================================

void TestMneAnonymize::testInPlace()
{
    // Init testing arguments
    mne::TemporaryDirectory tempDir;
    MNE_VERIFY(tempDir.is_valid());
    const std::string sFileIn(sampleRawFile());
    std::string sFileInTest(mne::utf8_from_path(tempDir.file_path("testing1.fif")));
    std::string sFileOutTest(mne::utf8_from_path(tempDir.file_path("testing1.fif")));

    Log::info("\n\n-------------------------testInPlace-------------------------------------");
    Log::info("sFileIn {}", sFileIn);

    mne::test::copy_file(sFileIn, sFileInTest);
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sFileInTest)));

    mne::StringList arguments;
    arguments.push_back(mne::utf8_from_path(mne::executable_dir()) + "/mne_anonymize");
    arguments.push_back("--in");
    arguments.push_back(sFileInTest);
    arguments.push_back("--out");
    arguments.push_back(sFileOutTest);
    arguments.push_back("--no-gui");
    arguments.push_back("--avoid_delete_confirmation");

    Log::info("arguments {}", mne::join(arguments, ", "));

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sFileOutTest)));

    // Asked to delete the input as well: deleted first, then the output takes its name
    std::filesystem::remove(mne::path_from_utf8(sFileInTest));
    MNE_VERIFY(mne::test::copy_file(sFileIn, sFileInTest));
    arguments.push_back("--delete_input_file_after");
    MNEANONYMIZE::SettingsControllerCl deletingController(toArgs(arguments));
    MNE_COMPARE(deletingController.run(), 0);
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sFileOutTest)));
    MNE_COMPARE(fileNames(tempDir.path()).size(), 1);
    const std::optional<std::string> original = mne::test::read_file(sFileIn);
    const std::optional<std::string> anonymized = mne::test::read_file(sFileOutTest);
    MNE_VERIFY(original.has_value() && anonymized.has_value());
    MNE_VERIFY(*original != *anonymized);

    std::filesystem::remove(mne::path_from_utf8(sFileOutTest));
}

//=============================================================================================================

void TestMneAnonymize::testDeleteInputFileFails()
{
    // An input in a folder that refuses deletions stays, and the output is written all the same
    mne::TemporaryDirectory tempDir;
    MNE_VERIFY(tempDir.is_valid());
    const std::filesystem::path locked = std::filesystem::path(tempDir.path()) / "locked";
    std::filesystem::create_directory(locked);
    const std::string sFileInTest = mne::utf8_from_path((locked / "testing2.fif"));
    const std::string sFileOutTest(mne::utf8_from_path(tempDir.file_path("testing2_anonymized.fif")));
    MNE_VERIFY(mne::test::copy_file(sampleRawFile(), sFileInTest));
    std::filesystem::permissions(locked, std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
    const auto unlock = [&locked] {
        std::filesystem::permissions(locked, std::filesystem::perms::owner_all);
    };
    {
        // Administrators (and Windows, where folder permissions do not guard deletions) delete regardless
        const std::filesystem::path probe = locked / "probe";
        if (std::ofstream(probe).is_open()) {
            std::error_code error;
            std::filesystem::remove(probe, error);
            unlock();
            MNE_SKIP("This account can delete files in a read-only folder.");
        }
    }

    MNEANONYMIZE::SettingsControllerCl controller(
        toArgs({"mne_anonymize", "--in", sFileInTest, "--out", sFileOutTest, "--no-gui", "--delete_input_file_after", "--avoid_delete_confirmation"}));
    const int code = controller.run();
    unlock();
    MNE_COMPARE(code, 0);
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sFileInTest)));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(sFileOutTest)));
}

//=============================================================================================================

void TestMneAnonymize::testDefaultAnonymizationOfTags()
{
    mne::TemporaryDirectory tempDir;
    const std::string sFileIn(copyInputTo(tempDir));
    MNE_VERIFY(!sFileIn.empty());
    std::string sFileOut(mne::utf8_from_path(tempDir.file_path("sample_audvis_trunc_raw_anonymized.fif")));

    Log::info("\n\n-------------------------testDefaultAnonymizationOfTags-------------------------------------");
    Log::info("sFileIn {}", sFileIn);

    mne::StringList arguments;
    arguments.push_back(mne::utf8_from_path(mne::executable_dir()) + "/mne_anonymize");
    arguments.push_back("--in");
    arguments.push_back(sFileIn);
    arguments.push_back("--no-gui");

    Log::info("arguments {}", mne::join(arguments, ", "));

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();

    auto outStream = std::make_unique<FIFFStream>(sFileOut);
    if (outStream->open()) {
        Log::info("output file opened correctly {}", sFileIn);
    } else {
        MNE_FAIL("Output file could not be loaded.");
    }

    verifyTags(*outStream);

    // Closed first: Windows does not remove a file that is open (and std::filesystem::remove() throws)
    outStream.reset();
    MNE_VERIFY(std::filesystem::remove(mne::path_from_utf8(sFileOut)));
}

//=============================================================================================================

void TestMneAnonymize::compareBirthdayOffsetOption()
{
    // Init testing arguments
    mne::TemporaryDirectory tempDir;
    const std::string sFileIn(copyInputTo(tempDir));
    MNE_VERIFY(!sFileIn.empty());
    std::string sFileOut(mne::utf8_from_path(tempDir.file_path("sample_audvis_trunc_raw_anonymized.fif")));

    Log::info("\n\n-------------------------compareBirthdayOffsetOption-------------------------------------");
    Log::info("sFileIn {}", sFileIn);
    Log::info("sFileOut {}", sFileOut);

    mne::StringList arguments;
    arguments.push_back(mne::utf8_from_path(mne::executable_dir()) + "/mne_anonymize");
    arguments.push_back("--in");
    arguments.push_back(sFileIn);
    arguments.push_back("--subject_birthday_offset");
    arguments.push_back(std::to_string(mDaysToOffsetDates));
    arguments.push_back("--verbose");
    arguments.push_back("--no-gui");

    Log::info("arguments {}", mne::join(arguments, ", "));

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();

    FIFFStream outStream(sFileOut);
    if (outStream.open()) {
        Log::info("output file opened correctly {}", sFileIn);
    } else {
        MNE_FAIL("Output file could not be loaded.");
    }

    verifyTags(outStream, "SubjBirthdayOffset");

    // Closed first: Windows does not remove a file that is open (and std::filesystem::remove() throws)
    MNE_VERIFY(outStream.close());
    MNE_VERIFY(std::filesystem::remove(mne::path_from_utf8(sFileOut)));
}

//=============================================================================================================

void TestMneAnonymize::compareMeasureDateOffsetOption()
{
    // Init testing arguments
    mne::TemporaryDirectory tempDir;
    const std::string sFileIn(copyInputTo(tempDir));
    MNE_VERIFY(!sFileIn.empty());
    std::string sFileOut(mne::utf8_from_path(tempDir.file_path("sample_audvis_trunc_raw_anonymized.fif")));

    Log::info("\n\n-------------------------compareMeasureDateOffsetOption-------------------------------------");
    Log::info("sFileIn {}", sFileIn);
    Log::info("sFileOut {}", sFileOut);

    mne::StringList arguments;
    arguments.push_back(mne::utf8_from_path(mne::executable_dir()) + "/mne_anonymize");
    arguments.push_back("--in");
    arguments.push_back(sFileIn);
    arguments.push_back("--measurement_date_offset");
    arguments.push_back(std::to_string(mDaysToOffsetDates));
    arguments.push_back("--verbose");
    arguments.push_back("--no-gui");

    Log::info("arguments {}", mne::join(arguments, ", "));

    MNEANONYMIZE::SettingsControllerCl controller(toArgs(arguments));
    controller.run();


    FIFFStream outStream(sFileOut);
    if (outStream.open()) {
        Log::info("output file opened correctly {}", sFileIn);
    } else {
        MNE_FAIL("Output file could not be loaded.");
    }

    verifyTags(outStream, "MeasDateOffset");

    // Closed first: Windows does not remove a file that is open (and std::filesystem::remove() throws)
    MNE_VERIFY(outStream.close());
    MNE_VERIFY(std::filesystem::remove(mne::path_from_utf8(sFileOut)));
}

//=============================================================================================================

void TestMneAnonymize::verifyTags(mne::FIFFStream& stream,
                                  std::string testArg)
{
    FIFFTag pTag;

    stream.byte_stream().seek(0);
    // The blocks the tag is in, the innermost last
    std::vector<fiff_int_t> blocks;

    while (pTag.next != -1) {
        auto read = stream.read_tag();
        if (!read)
            break;
        pTag = std::move(*read);
        if (pTag.kind == FIFF_BLOCK_START) {
            blocks.push_back(*pTag.to_int());
            continue;
        }
        if (pTag.kind == FIFF_BLOCK_END) {
            if (!blocks.empty()) {
                blocks.pop_back();
            }
            continue;
        }

        switch (pTag.kind) {
            //all these 'kinds' of tags contain a fileID struct, which contains info related to
            //measurement date
            case FIFF_FILE_ID:
            case FIFF_BLOCK_ID:
            case FIFF_PARENT_FILE_ID:
            case FIFF_PARENT_BLOCK_ID:
            case FIFF_REF_FILE_ID:
            case FIFF_REF_BLOCK_ID: {
                FIFFId inId = pTag.to_fiff_id();

                if (testArg != "MeasDateOffset") {
                    const std::int64_t inMeasDate = inId.time.secs;

                    MNE_VERIFY(inMeasDate == mDefaultMeasDate);
                    MNE_VERIFY(inId.time.secs == static_cast<int32_t>(mDefaultMeasDate));
                    MNE_VERIFY(inId.time.usecs == 0);
                }

                MNE_VERIFY(inId.machid[0] == 0);
                MNE_VERIFY(inId.machid[1] == 0);

                break;
            }
            case FIFF_MEAS_DATE: {
                const std::int64_t inMeasDate = *pTag.to_int();
                const std::int64_t originalDateInFile = localSecs(2002, 12, 3, 14, 1, 10);

                Log::info("InMeasDate: {}", inMeasDate);
                Log::info("originalDateInFile: {}", originalDateInFile);
                Log::info("days in between: {}", localDaysTo(inMeasDate, originalDateInFile));
                Log::info("days used as offset: {}", mDaysToOffsetDates);

                if (testArg == "MeasDateOffset") {
                    MNE_VERIFY(localDaysTo(inMeasDate, originalDateInFile) == mDaysToOffsetDates);
                } else {
                    MNE_VERIFY(inMeasDate == mDefaultMeasDate);
                }

                break;
            }
            case FIFF_COMMENT: {
                if (!blocks.empty() && blocks.back() == FIFFB_MEAS_INFO) {
                    std::string defaultComment("mne_anonymize");
                    std::string anonInfoComment = pTag.to_string();
                    MNE_VERIFY(anonInfoComment == defaultComment);
                }

                break;
            }
            case FIFF_EXPERIMENTER: {
                std::string defaultComment("mne_anonymize");
                std::string anonFiffExperimenter = pTag.to_string();
                MNE_VERIFY(anonFiffExperimenter == defaultComment);

                break;
            }
            case FIFF_SUBJ_ID: {
                fiff_int_t intAnnonSubjId(*pTag.to_int());
                MNE_VERIFY(intAnnonSubjId == 0);

                break;
            }
            case FIFF_SUBJ_FIRST_NAME: {
                std::string defaultComment("mne_anonymize");
                std::string anonSubjFirstName = pTag.to_string();
                MNE_VERIFY(anonSubjFirstName == defaultComment);

                break;
            }
            case FIFF_SUBJ_MIDDLE_NAME: {
                std::string defaultComment("mne_anonymize");
                std::string anonSubjMiddleName = pTag.to_string();
                MNE_VERIFY(anonSubjMiddleName == defaultComment);

                break;
            }
            case FIFF_SUBJ_LAST_NAME: {
                std::string defaultComment("mne_anonymize");
                std::string anonSubjLastName = pTag.to_string();
                MNE_VERIFY(anonSubjLastName == defaultComment);

                break;
            }
            case FIFF_SUBJ_BIRTH_DAY: {
                const std::int64_t defaultDate = julianDay(2000, 1, 1);
                const std::int64_t inBirthday = *pTag.to_julian();
                const std::int64_t offSetBirtday = defaultDate - 35;

                if (testArg == "SubjBirthdayOffset") {
                    MNE_VERIFY(defaultDate == offSetBirtday);
                } else {
                    MNE_VERIFY(defaultDate == inBirthday);
                }

                break;
            }
            case FIFF_SUBJ_SEX: {
                fiff_int_t intAnonSubjSex(*pTag.to_int());
                MNE_VERIFY(intAnonSubjSex == 0);

                break;
            }
            case FIFF_SUBJ_HAND: {
                fiff_int_t intAnonSubjHand(*pTag.to_int());
                MNE_VERIFY(intAnonSubjHand == 0);

                break;
            }
            case FIFF_SUBJ_WEIGHT: {
                if (testArg == "BruteMode") {
                    fiff_int_t intAnonSubjWeight(*pTag.to_int());
                    MNE_VERIFY(intAnonSubjWeight == 0);
                }
                break;
            }
            case FIFF_SUBJ_HEIGHT: {
                if (testArg == "BruteMode") {
                    fiff_int_t intAnonSubjHeight(*pTag.to_int());
                    MNE_VERIFY(intAnonSubjHeight == 0);
                }
                break;
            }
            case FIFF_SUBJ_COMMENT: {
                std::string defaultComment("mne_anonymize");
                std::string anonSubjComment = pTag.to_string();
                MNE_VERIFY(anonSubjComment == defaultComment);

                break;
            }
            case FIFF_SUBJ_HIS_ID: {
                std::string defaultComment("mne_anonymize");
                std::string anonSubjHis = pTag.to_string();
                MNE_VERIFY(anonSubjHis == defaultComment);
                break;
            }
            case FIFF_PROJ_ID: {
                if (testArg == "BruteMode") {
                    fiff_int_t intAnonProjId(*pTag.to_int());
                    MNE_VERIFY(intAnonProjId == 0);
                }
                break;
            }
            case FIFF_PROJ_NAME: {
                if (testArg == "BruteMode") {
                    std::string defaultComment("mne_anonymize");
                    std::string intAnonProjName = pTag.to_string();
                    MNE_VERIFY(intAnonProjName == defaultComment);
                }
                break;
            }
            case FIFF_PROJ_AIM: {
                if (testArg == "BruteMode") {
                    std::string defaultComment("mne_anonymize");
                    std::string intAnonProjAim = pTag.to_string();
                    MNE_VERIFY(intAnonProjAim == defaultComment);
                }
                break;
            }
            case FIFF_PROJ_PERSONS: {
                std::string defaultComment("mne_anonymize");
                std::string intAnonProjPersons = pTag.to_string();
                MNE_VERIFY(intAnonProjPersons == defaultComment);

                break;
            }
            case FIFF_PROJ_COMMENT: {
                if (testArg == "BruteMode") {
                    std::string defaultComment("mne_anonymize");
                    std::string intAnonProjComment(pTag.to_string());
                    MNE_VERIFY(intAnonProjComment == defaultComment);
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
    const mne::JSONObject json = oracle();
    MNE_VERIFY(!json.empty());
    const mne::JSONObject input = json["input"].to_object();
    const mne::JSONObject expected = json["default"].to_object();
    const mne::JSONObject expectedSubject = expected["subject_info"].to_object();
    const mne::JSONObject inputSubject = input["subject_info"].to_object();

    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string fileIn = mne::utf8_from_path(dir.file_path("phi_raw.fif"));
    const std::string fileOut = mne::utf8_from_path(dir.file_path("anonymized_raw.fif"));
    MNE_VERIFY(mne::test::copy_file(dataPath("phi_raw.fif"), fileIn));
    std::string log;
    MNE_VERIFY2(runTool({"--in", fileIn, "--out", fileOut}, &log) == 0, log);
    const std::optional<FiffContent> in = readContent(fileIn);
    const std::optional<FiffContent> out = readContent(fileOut);
    MNE_VERIFY(in && out);

    // As MNE-Python
    MNE_COMPARE(out->text(FIFFB_MEAS_INFO, FIFF_EXPERIMENTER), expected["experimenter"].to_std_string());
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_ID), std::vector<fiff_int_t>{expectedSubject["id"].to_int()});
    MNE_COMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_FIRST_NAME), expectedSubject["first_name"].to_std_string());
    MNE_COMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_LAST_NAME), expectedSubject["last_name"].to_std_string());
    const mne::JSONObject expectedDevice = expected["device_info"].to_object();
    MNE_COMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_TYPE), expectedDevice["type"].to_std_string());
    MNE_COMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_MODEL), expectedDevice["model"].to_std_string());
    MNE_COMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_SERIAL), expectedDevice["serial"].to_std_string());
    MNE_COMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_SITE), expectedDevice["site"].to_std_string());
    const mne::JSONObject expectedHelium = expected["helium_info"].to_object();
    MNE_COMPARE(out->text(kFiffbHelium, kFiffOrigFileGuid), expectedHelium["orig_file_guid"].to_std_string());
    MNE_COMPARE(out->values<float>(kFiffbHelium, kFiffHeLevelRaw), std::vector<float>{static_cast<float>(expectedHelium["he_level_raw"].to_double())});
    const mne::JSONObject expectedMeasId = expected["meas_id"].to_object();
    const std::vector<fiff_int_t> measId = out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_PARENT_BLOCK_ID, 5);
    MNE_COMPARE(measId.size(), std::size_t{5});
    MNE_COMPARE(measId[0], expectedMeasId["version"].to_int());
    MNE_COMPARE(measId[1], expectedMeasId["machid"].to_array()[0].to_int());
    MNE_COMPARE(measId[2], expectedMeasId["machid"].to_array()[1].to_int());
    const std::vector<fiff_int_t> measDate = out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_MEAS_DATE, 2);
    MNE_COMPARE(measDate.size(), std::size_t{2});
    MNE_COMPARE(measDate[1], expected["meas_date"].to_array()[1].to_int());
    MNE_COMPARE(static_cast<std::size_t>(out->digPoints.size()), expected["dig"].to_array().size());
    MNE_COMPARE(out->digPoints.size(), in->digPoints.size());
    for (std::size_t i = 0; i < in->digPoints.size(); ++i) {
        MNE_VERIFY(sameData(out->digPoints[i], in->digPoints[i]));
    }
    MNE_VERIFY(!in->buffers.empty());
    MNE_COMPARE(out->buffers.size(), in->buffers.size());
    for (std::size_t i = 0; i < in->buffers.size(); ++i) {
        MNE_VERIFY(sameData(out->buffers[i], in->buffers[i]));
    }
    // The annotations move with the measurement date, as Raw.anonymize() keeps them synchronized
    MNE_COMPARE(out->values<double>(FIFFB_MNE_ANNOTATIONS, FIFF_MEAS_DATE, 2),
                (std::vector<double>{static_cast<double>(measDate[0]), 0.0}));

    // mne_anonymize's conventions where they differ from MNE-Python's: a fixed date of 2000-01-01 01:01:00 (local
    // time) for every date and ID instead of a shift that moves the measurement to 2000-01-01 00:00:00 UTC
    MNE_COMPARE(measDate[0], expected["meas_date"].to_array()[0].to_int() + 3660);
    MNE_COMPARE(measDate[0], kDefaultMeasSecs);
    MNE_COMPARE(measId[3], kDefaultMeasSecs);
    MNE_VERIFY(expectedMeasId["secs"].to_int() != kDefaultMeasSecs);
    MNE_COMPARE(measId[4], 0);
    MNE_COMPARE(out->values<fiff_int_t>(kFiffbHelium, FIFF_MEAS_DATE, 2), (std::vector<fiff_int_t>{kDefaultMeasSecs, 0}));
    MNE_VERIFY(expectedHelium["meas_date"].to_array()[0].to_int() != kDefaultMeasSecs);
    // MNE-Python writes a new file ID when it saves a file
    MNE_COMPARE(out->values<fiff_int_t>(0, FIFF_FILE_ID, 5),
                (std::vector<fiff_int_t>{input["file_id"].to_object()["version"].to_int(), 0, 0, kDefaultMeasSecs, 0}));
    // ... a birthday of 2000-01-01 instead of one shifted with the measurement date, which keeps the age
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_BIRTH_DAY), std::vector<fiff_int_t>{kJulianDay2000});
    MNE_VERIFY(expectedSubject["birthday"].to_int() != kJulianDay2000);
    // ... other replacement texts
    MNE_COMPARE(out->text(FIFFB_MEAS_INFO, FIFF_COMMENT), std::string("mne_anonymize"));
    MNE_COMPARE(expected["description"].to_std_string(), std::string("Anonymized using a time shift to preserve age at acquisition"));
    MNE_COMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_HIS_ID), std::string("mne_anonymize"));
    MNE_COMPARE(expectedSubject["his_id"].to_std_string(), std::string("0"));
    MNE_COMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_MIDDLE_NAME), std::string("mne"));
    MNE_COMPARE(expectedSubject["middle_name"].to_std_string(), std::string("mne_anonymize"));
    // ... sex, handedness, weight, height and the project only with --brute, and the UTC offset is kept
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_SEX), std::vector<fiff_int_t>{inputSubject["sex"].to_int()});
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_HAND), std::vector<fiff_int_t>{inputSubject["hand"].to_int()});
    MNE_COMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_WEIGHT), std::vector<float>{static_cast<float>(inputSubject["weight"].to_double())});
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_PROJ_ID), std::vector<fiff_int_t>{input["proj_id"].to_int()});
    MNE_COMPARE(out->text(FIFFB_MEAS_INFO, FIFF_PROJ_NAME), input["proj_name"].to_std_string());
    MNE_COMPARE(out->text(FIFFB_MEAS_INFO, FIFF_UTC_OFFSET), input["utc_offset"].to_std_string());
    MNE_VERIFY(expected["utc_offset"].is_null());
}

//=============================================================================================================

void TestMneAnonymize::testMnePythonOracleDaysback()
{
    // Raw.anonymize(daysback=35) shifts the measurement and the birthday by 35 days, as --mdo 35 --sbo 35 do
    const mne::JSONObject json = oracle();
    MNE_VERIFY(!json.empty());
    const mne::JSONObject expected = json["daysback"].to_object();
    const mne::JSONObject expectedSubject = expected["subject_info"].to_object();
    const std::string days = std::to_string(expected["days"].to_int());

    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string fileIn = mne::utf8_from_path(dir.file_path("phi_raw.fif"));
    const std::string fileOut = mne::utf8_from_path(dir.file_path("anonymized_raw.fif"));
    MNE_VERIFY(mne::test::copy_file(dataPath("phi_raw.fif"), fileIn));
    std::string log;
    MNE_VERIFY2(runTool({"--in", fileIn, "--out", fileOut, "--mdo", days, "--sbo", days, "--brute"}, &log) == 0, log);
    const std::optional<FiffContent> out = readContent(fileOut);
    MNE_VERIFY(out);

    const mne::JSONArray expectedMeasDate = expected["meas_date"].to_array();
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_MEAS_DATE, 2),
                (std::vector<fiff_int_t>{expectedMeasDate[0].to_int(), expectedMeasDate[1].to_int()}));
    MNE_COMPARE(out->values<double>(FIFFB_MNE_ANNOTATIONS, FIFF_MEAS_DATE, 2),
                (std::vector<double>{expectedMeasDate[0].to_double(), expectedMeasDate[1].to_double()}));
    const mne::JSONArray expectedHeliumDate = expected["helium_info"].to_object()["meas_date"].to_array();
    MNE_COMPARE(out->values<fiff_int_t>(kFiffbHelium, FIFF_MEAS_DATE, 2),
                (std::vector<fiff_int_t>{expectedHeliumDate[0].to_int(), expectedHeliumDate[1].to_int()}));
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_BIRTH_DAY), std::vector<fiff_int_t>{expectedSubject["birthday"].to_int()});
    const mne::JSONObject expectedMeasId = expected["meas_id"].to_object();
    const std::vector<fiff_int_t> measId = out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_PARENT_BLOCK_ID, 5);
    MNE_COMPARE(measId.size(), std::size_t{5});
    MNE_COMPARE(measId[1], expectedMeasId["machid"].to_array()[0].to_int());
    MNE_COMPARE(measId[3], expectedMeasId["secs"].to_int());
    // mne_anonymize clears the microseconds of the IDs, MNE-Python keeps them
    MNE_COMPARE(measId[4], 0);
    MNE_VERIFY(expectedMeasId["usecs"].to_int() != 0);

    // With --brute, as MNE-Python; MNE-Python removes the handedness, which has no "unknown", mne_anonymize writes 0
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_SEX), std::vector<fiff_int_t>{expectedSubject["sex"].to_int()});
    MNE_COMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_WEIGHT), std::vector<float>{static_cast<float>(expectedSubject["weight"].to_double())});
    MNE_COMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_HEIGHT), std::vector<float>{static_cast<float>(expectedSubject["height"].to_double())});
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_PROJ_ID), std::vector<fiff_int_t>{expected["proj_id"].to_int()});
    MNE_COMPARE(out->text(FIFFB_MEAS_INFO, FIFF_PROJ_NAME), expected["proj_name"].to_std_string());
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_HAND), std::vector<fiff_int_t>{0});
    MNE_VERIFY(!expectedSubject.contains("hand"));
}

//=============================================================================================================

void TestMneAnonymize::testAllTagsBruteVerbose()
{
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string fileIn = mne::utf8_from_path(dir.file_path("all_tags.fif"));
    const std::string fileOut = mne::utf8_from_path(dir.file_path("all_tags_out.fif"));
    MNE_VERIFY(writeAllTagsFile(fileIn));
    std::string log;
    MNE_VERIFY2(runTool({"--in", fileIn, "--out", fileOut, "--brute", "--verbose", "--mne_environment", "--his", "HIS-NEW"}, &log) == 0,
                log);
    const std::optional<FiffContent> out = readContent(fileOut);
    MNE_VERIFY(out);

    const std::string anon("mne_anonymize");
    MNE_COMPARE(out->text(FIFFB_MEAS, FIFF_COMMENT), std::string("comment outside the measurement info"));
    MNE_COMPARE(out->text(FIFFB_MEAS_INFO, FIFF_COMMENT), anon);
    MNE_COMPARE(out->text(FIFFB_MEAS_INFO, FIFF_EXPERIMENTER), anon);
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_MEAS_DATE, 2), (std::vector<fiff_int_t>{kDefaultMeasSecs, 0}));
    // A subject ID stored as a float cannot be read and is copied as it is
    MNE_COMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_ID), std::vector<float>{7.0f});
    MNE_VERIFY(log.contains("Tag 400 has the unexpected data type 4"));
    MNE_COMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_FIRST_NAME), anon);
    MNE_COMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_MIDDLE_NAME), std::string("mne"));
    MNE_COMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_LAST_NAME), anon);
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_BIRTH_DAY), std::vector<fiff_int_t>{kJulianDay2000});
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_SEX), std::vector<fiff_int_t>{0});
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_HAND), std::vector<fiff_int_t>{0});
    MNE_COMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_WEIGHT), std::vector<float>{0.0f});
    MNE_COMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_HEIGHT), std::vector<float>{0.0f});
    MNE_COMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_COMMENT), anon);
    MNE_COMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_HIS_ID), std::string("HIS-NEW"));
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_PROJECT, FIFF_PROJ_ID), std::vector<fiff_int_t>{0});
    MNE_COMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_NAME), anon);
    MNE_COMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_AIM), anon);
    MNE_COMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_PERSONS), anon);
    MNE_COMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_COMMENT), anon);
    MNE_COMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_SERIAL), anon);
    MNE_COMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_SITE), anon);
    MNE_COMPARE(out->text(FIFFB_MNE_ENV, FIFF_MNE_ENV_WORKING_DIR), anon);
    MNE_COMPARE(out->text(FIFFB_MNE_ENV, FIFF_MNE_ENV_COMMAND_LINE), anon);
    // MRI data is copied unchanged, with a warning
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_MRI_SLICE, FIFF_MRI_PIXEL_DATA, 4), (std::vector<fiff_int_t>{1, 2, 3, 4}));
    MNE_VERIFY(log.contains("Warning: The input fif file contains MRI data."));

    // The verbose log names every change; bytes that are not UTF-8 are shown as U+FFFD, as QString::fromUtf8 does
    MNE_VERIFY(log.contains(std::string("Subject last name changed: D\xC3\xB6\xEF\xBF\xBD"
                                        "e -> mne_anonymize")));
    MNE_VERIFY(log.contains("Measurement date changed: 04.03.2021 05:06:07.000"));
    MNE_VERIFY(log.contains("01.01.2000 01:01:00.000"));
    MNE_VERIFY(log.contains("Subject birthday date changed:  -> 01.01.2000"));
    MNE_VERIFY(log.contains("Subject sex changed: invalid-code -> unknown"));
    MNE_VERIFY(log.contains("Subject handedness changed: invalid-code -> unknown"));
    MNE_VERIFY(log.contains("Subject weight changed: 61.5 -> 0"));
    MNE_VERIFY(log.contains("Device site changed: Example Hospital -> mne_anonymize"));
    MNE_VERIFY(log.contains("MNE command line info changed: mne_process_raw --raw jane.fif -> mne_anonymize"));
    MNE_VERIFY(log.contains("MNE Anonymize finished correctly: all_tags.fif -> all_tags_out.fif"));
}

//=============================================================================================================

void TestMneAnonymize::testAllTagsDefaultsAndInvalidDates()
{
    // Without --brute and --mne_environment the subject's sex, handedness, weight and height, the project's ID, name,
    // aim and comment and the MNE environment are kept; an invalid date writes 0
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string fileIn = mne::utf8_from_path(dir.file_path("all_tags.fif"));
    const std::string fileOut = mne::utf8_from_path(dir.file_path("all_tags_out.fif"));
    MNE_VERIFY(writeAllTagsFile(fileIn));
    std::string log;
    MNE_VERIFY2(runTool({"--in", fileIn, "--out", fileOut, "--md", "31022001", "--sb", "99999999", "--silent"}, &log) == 0, log);
    const std::optional<FiffContent> out = readContent(fileOut);
    MNE_VERIFY(out);
    MNE_VERIFY(!log.contains("MNE Anonymize finished correctly"));

    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_MEAS_INFO, FIFF_MEAS_DATE, 2), (std::vector<fiff_int_t>{0, 0}));
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_BIRTH_DAY), std::vector<fiff_int_t>{0});
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_SEX), std::vector<fiff_int_t>{7});
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_SUBJECT, FIFF_SUBJ_HAND), std::vector<fiff_int_t>{9});
    MNE_COMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_WEIGHT), std::vector<float>{61.5f});
    MNE_COMPARE(out->values<float>(FIFFB_SUBJECT, FIFF_SUBJ_HEIGHT), std::vector<float>{172.0f});
    MNE_COMPARE(out->text(FIFFB_SUBJECT, FIFF_SUBJ_HIS_ID), std::string("mne_anonymize"));
    MNE_COMPARE(out->values<fiff_int_t>(FIFFB_PROJECT, FIFF_PROJ_ID), std::vector<fiff_int_t>{42});
    MNE_COMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_NAME), std::string("Secret project"));
    MNE_COMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_AIM), std::string("Find Jane"));
    MNE_COMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_PERSONS), std::string("mne_anonymize"));
    MNE_COMPARE(out->text(FIFFB_PROJECT, FIFF_PROJ_COMMENT), std::string("Pilot"));
    MNE_COMPARE(out->text(FIFFB_DEVICE, FIFF_DEVICE_SERIAL), std::string("mne_anonymize"));
    MNE_COMPARE(out->text(FIFFB_MNE_ENV, FIFF_MNE_ENV_WORKING_DIR), std::string("/home/jane"));
    MNE_COMPARE(out->text(FIFFB_MNE_ENV, FIFF_MNE_ENV_COMMAND_LINE), std::string("mne_process_raw --raw jane.fif"));
}

//=============================================================================================================

void TestMneAnonymize::testUnusualHeaders()
{
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());

    // A newer FIFF version is warned about; a free list is not copied
    const std::string newer = mne::utf8_from_path(dir.file_path("newer.fif"));
    MNE_VERIFY(writeOddHeaderFile(newer, true));
    std::string log;
    MNE_COMPARE(runTool({"--in", newer, "--out", mne::utf8_from_path(dir.file_path("newer_out.fif"))}, &log), 0);
    MNE_VERIFY(log.contains("First tag is not a valid ID tag"));
    MNE_VERIFY(log.contains("This file contains a Free List of tags"));
    std::optional<FiffContent> out = readContent(mne::utf8_from_path(dir.file_path("newer_out.fif")));
    MNE_VERIFY(out);
    MNE_VERIFY(!out->tag(0, FIFF_FREE_LIST));
    MNE_COMPARE(out->text(FIFFB_MEAS, FIFF_EXPERIMENTER), std::string("mne_anonymize"));

    // Without a directory pointer the second tag is reported
    const std::string noPointer = mne::utf8_from_path(dir.file_path("no_pointer.fif"));
    MNE_VERIFY(writeOddHeaderFile(noPointer, false));
    MNE_COMPARE(runTool({"--in", noPointer, "--out", mne::utf8_from_path(dir.file_path("no_pointer_out.fif"))}, &log), 0);
    MNE_VERIFY(log.contains("Second tag is not a valid Tag directory pointer tag"));
    out = readContent(mne::utf8_from_path(dir.file_path("no_pointer_out.fif")));
    MNE_VERIFY(out);
    MNE_COMPARE(out->text(FIFFB_MEAS, FIFF_EXPERIMENTER), std::string("mne_anonymize"));

    // Files that cannot be opened
    FiffAnonymizer anonymizer;
    MNE_COMPARE(anonymizer.setInFile(mne::utf8_from_path(dir.file_path("missing.fif"))), 0);
    MNE_COMPARE(anonymizer.setOutFile(mne::utf8_from_path(dir.file_path("missing_out.fif"))), 0);
    MNE_COMPARE(anonymizer.anonymizeFile(), 1);
    MNE_COMPARE(anonymizer.setInFile(newer), 0);
    MNE_COMPARE(anonymizer.setOutFile(mne::utf8_from_path(dir.file_path("no/such/dir/out.fif"))), 0);
    MNE_COMPARE(anonymizer.anonymizeFile(), 1);
}

//=============================================================================================================

void TestMneAnonymize::testCommandLineExitCodes()
{
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string fileIn = mne::utf8_from_path(dir.file_path("all_tags.fif"));
    MNE_VERIFY(writeAllTagsFile(fileIn));
    std::string log;

    MNE_COMPARE(runTool({"--help"}, &log), 0);
    MNE_VERIFY(log.contains("--measurement_date_offset <days>"));
    MNE_VERIFY(log.contains("Serial number and site of the acquisition device"));
    MNE_COMPARE(runTool({"--version"}, &log), 0);
    MNE_VERIFY(log.contains("MNE-ANONYMIZE"));
    MNE_COMPARE(runTool({"--no-such-option"}, &log), 1);
    MNE_VERIFY(log.contains("no-such-option"));

    // Without an input file the help is shown; without --no-gui the GUI is named
    MNE_COMPARE(runTool({}, &log), 1);
    MNE_VERIFY(log.contains("mne_anonymize_gui"));
    MNE_COMPARE(runTool({"--no-gui"}, &log), 1);
    MNE_VERIFY(log.contains("No valid input file specified."));

    // A date and an offset for the same date exclude each other
    MNE_COMPARE(runTool({"--in", fileIn, "--md", "01012000", "--mdo", "3"}, &log), 1);
    MNE_VERIFY(log.contains("You cannot specify the measurement date and the measurement date offset at the same time."));
    MNE_COMPARE(runTool({"--in", fileIn, "--sb", "01012000", "--sbo", "3"}, &log), 1);
    MNE_VERIFY(log.contains("You cannot specify the subject's birthday and the subject's birthday offset at the same time."));

    // Paths that are no files
    MNE_COMPARE(runTool({"--in", mne::utf8_from_path(dir.path())}, &log), 1);
    MNE_VERIFY(log.contains("Input file is not a file."));
    MNE_COMPARE(runTool({"--in", fileIn, "--out", mne::utf8_from_path(dir.path())}, &log), 1);
    MNE_VERIFY(log.contains("Output file is infact a folder."));
    MNE_COMPARE(runTool({"--in", fileIn, "--out", mne::utf8_from_path(dir.file_path("no/such/dir/out.fif"))}, &log), 1);
    MNE_VERIFY(log.contains("Problem opening the output file"));
}

//=============================================================================================================

void TestMneAnonymize::testDeleteConfirmation()
{
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string fileIn = mne::utf8_from_path(dir.file_path("all_tags.fif"));
    const std::string fileOut = mne::utf8_from_path(dir.file_path("all_tags_out.fif"));
    std::string log;

    // Anything but "Y" keeps the input file
    MNE_VERIFY(writeAllTagsFile(fileIn));
    MNE_COMPARE(runTool({"--in", fileIn, "--out", fileOut, "--delete_input_file_after"}, &log, "n\n"), 0);
    MNE_VERIFY(log.contains("Are you sure you want to delete the input file? [Y/n]"));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(fileIn)));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(fileOut)));

    MNE_COMPARE(runTool({"--in", fileIn, "--out", fileOut, "--delete_input_file_after", "--verbose"}, &log, "Y\n"), 0);
    MNE_VERIFY(log.contains("Input file deleted."));
    MNE_VERIFY(!std::filesystem::exists(mne::path_from_utf8(fileIn)));
    MNE_VERIFY(std::filesystem::exists(mne::path_from_utf8(fileOut)));
}

//=============================================================================================================

void TestMneAnonymize::testInPlaceConfirmation()
{
    // Writing over the input file needs the input file deleted: the output is written to a random name first
    mne::TemporaryDirectory dir;
    MNE_VERIFY(dir.is_valid());
    const std::string fileIn = mne::utf8_from_path(dir.file_path("all_tags.fif"));
    MNE_VERIFY(writeAllTagsFile(fileIn));
    std::string log;

    MNE_COMPARE(runTool({"--in", fileIn, "--out", fileIn}, &log, "n\n"), 0);
    MNE_VERIFY(log.contains("You have requested to save the output file with the same name as the input file."));
    mne::StringList files = fileNames(dir.path());
    MNE_COMPARE(files.size(), 2);
    MNE_VERIFY(std::ranges::find(files, "all_tags.fif") != files.end());
    std::optional<FiffContent> content = readContent(fileIn);
    MNE_VERIFY(content);
    MNE_COMPARE(content->text(FIFFB_SUBJECT, FIFF_SUBJ_FIRST_NAME), std::string("Jane"));
    std::erase(files, "all_tags.fif");
    MNE_VERIFY(std::regex_search(files.front(), std::regex("^mne_anonymize_[a-l]{12}\\.fif$")));
    MNE_VERIFY(std::filesystem::remove(dir.file_path(files.front())));

    MNE_COMPARE(runTool({"--in", fileIn, "--out", fileIn, "--verbose"}, &log, "Y\n"), 0);
    MNE_VERIFY(log.contains("renamed as: all_tags.fif"));
    MNE_COMPARE(fileNames(dir.path()), mne::StringList{"all_tags.fif"});
    content = readContent(fileIn);
    MNE_VERIFY(content);
    MNE_COMPARE(content->text(FIFFB_SUBJECT, FIFF_SUBJ_FIRST_NAME), std::string("mne_anonymize"));
}

//=============================================================================================================

void TestMneAnonymize::testHelpNamesValueKinds()
{
    // Dates take a date, offsets a number of days
    const TestSettingsControllerCl controller(toArgs({"mne_anonymize", "--in", "unused.fif"}));
    const std::string help = controller.helpText();
    MNE_VERIFY(std::regex_search(help, std::regex(R"(--measurement_date <date>\s)")));
    MNE_VERIFY(std::regex_search(help, std::regex(R"(--measurement_date_offset <days>\s)")));
    MNE_VERIFY(std::regex_search(help, std::regex(R"(--subject_birthday <date>\s)")));
    MNE_VERIFY(std::regex_search(help, std::regex(R"(--subject_birthday_offset <days>\s)")));
    MNE_VERIFY(help.contains("number of days to subtract from the subject's birthday"));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestMneAnonymize, MNE_TEST(testAnonymizerDefaultsAndRequiredFiles), MNE_TEST(testAnonymizerConfiguration), MNE_TEST(testAnonymizerCopyAndMove), MNE_TEST(testCommandLineConfiguration), MNE_TEST(testCommandLineOffsetsAndInvalidPaths), MNE_TEST(testCompactedAndSingleDashOptions), MNE_TEST(testMeasurementDateOffsetAcrossDst), MNE_TEST(testDefaultOutput), MNE_TEST(testDeleteInputFile), MNE_TEST(testDeleteInputFileFails), MNE_TEST(testInPlace), MNE_TEST(testNonAsciiHisId), MNE_TEST(testHelpNamesValueKinds), MNE_TEST(testDefaultAnonymizationOfTags), MNE_TEST(testMnePythonOracleDefault), MNE_TEST(testMnePythonOracleDaysback), MNE_TEST(testAllTagsBruteVerbose), MNE_TEST(testAllTagsDefaultsAndInvalidDates), MNE_TEST(testUnusualHeaders), MNE_TEST(testCommandLineExitCodes), MNE_TEST(testDeleteConfirmation), MNE_TEST(testInPlaceConfirmation), MNE_TEST(compareBirthdayOffsetOption), MNE_TEST(compareMeasureDateOffsetOption))
