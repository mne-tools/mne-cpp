//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_core_annotations.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April, 2026
 * @brief    Tests for Annotations class.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/core/annotations.h>
#include <mne/base/byte_stream.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/info.h>
#include <mne/io/fiff/fiff_annotations_io.h>
#include <mne/io/fiff/fiff_stream.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{

/** The measurement date of the MNE sample data, 2002-12-03 19:01:10.720100 UTC. */
const TimedAnnotations::Time kOrigin{std::chrono::seconds(1038942070) + std::chrono::microseconds(720100)};

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestCoreAnnotations
 *
 * @brief The TestCoreAnnotations class provides tests for Annotations.
 */
class TestCoreAnnotations
{
public:
    void initTestCase();

    // Construction and basic operations
    void testDefaultConstruction();
    void testAppendAndSize();
    void testAppendConvenience();
    void testOperatorIndex();
    void testRemove();
    void testClear();
    void testIsEmpty();

    // Time-sample conversion
    void testOnsetToSample();
    void testEndToSample();

    // Filtering and selection
    void testSelectByDescription();
    void testSelectByChannel();
    void testCrop();

    // JSON I/O
    void testWriteReadJson();
    void testWriteReadJsonMultiple();

    // MNE CSV, MNE text and -annot.fif
    void testWriteReadCsv();
    void testWriteReadText();
    void testWriteReadFif();

    // Annotations of a recording
    void testPlaceInRecording();

    // Edge cases
    void testEmptyAnnotations();
    void testSelectNoMatch();
    void testCropEmpty();
    void testReadersReportWhyTheyFail();

    void cleanupTestCase();

private:
    std::filesystem::path file(const char* name) const
    {
        return m_tempDir.file_path(name);
    }

    mne::TemporaryDirectory m_tempDir;
};

//=============================================================================================================

void TestCoreAnnotations::initTestCase()
{
    MNE_VERIFY(m_tempDir.is_valid());
}

//=============================================================================================================

void TestCoreAnnotations::testDefaultConstruction()
{
    Annotations annot;
    MNE_COMPARE(annot.size(), std::size_t{0});
    MNE_VERIFY(annot.empty());
}

//=============================================================================================================

void TestCoreAnnotations::testAppendAndSize()
{
    Annotations annot;
    Annotation entry;
    entry.onset = 1.0;
    entry.duration = 0.5;
    entry.description = "stimulus/1";

    annot.push_back(entry);
    MNE_COMPARE(annot.size(), std::size_t{1});
    MNE_COMPARE(annot[0].onset, 1.0);
    MNE_COMPARE(annot[0].duration, 0.5);
    MNE_COMPARE(annot[0].description, std::string("stimulus/1"));
}

//=============================================================================================================

void TestCoreAnnotations::testAppendConvenience()
{
    Annotations annot;
    annot.append(2.5, 1.0, "response/1", {"MEG 0111"});
    annot[0].comment = "good response";

    MNE_COMPARE(annot.size(), std::size_t{1});
    MNE_COMPARE(annot[0].onset, 2.5);
    MNE_COMPARE(annot[0].duration, 1.0);
    MNE_COMPARE(annot[0].description, std::string("response/1"));
    MNE_COMPARE(annot[0].ch_names, std::vector<std::string>{"MEG 0111"});
    MNE_COMPARE(annot[0].comment, std::string("good response"));
}

//=============================================================================================================

void TestCoreAnnotations::testOperatorIndex()
{
    Annotations annot;
    annot.append(0.0, 0.1, "event/1");
    annot.append(1.0, 0.2, "event/2");

    const Annotation& first = annot[0];
    MNE_COMPARE(first.description, std::string("event/1"));

    // Mutable access
    annot[1].description = "event/2_modified";
    MNE_COMPARE(annot[1].description, std::string("event/2_modified"));
}

//=============================================================================================================

void TestCoreAnnotations::testRemove()
{
    Annotations annot;
    annot.append(0.0, 0.1, "a");
    annot.append(1.0, 0.2, "b");
    annot.append(2.0, 0.3, "c");

    annot.erase(annot.begin() + 1); // Remove "b"
    MNE_COMPARE(annot.size(), std::size_t{2});
    MNE_COMPARE(annot[0].description, std::string("a"));
    MNE_COMPARE(annot[1].description, std::string("c"));
}

//=============================================================================================================

void TestCoreAnnotations::testClear()
{
    Annotations annot;
    annot.append(0.0, 0.1, "a");
    annot.append(1.0, 0.2, "b");
    annot.clear();

    MNE_COMPARE(annot.size(), std::size_t{0});
    MNE_VERIFY(annot.empty());
}

//=============================================================================================================

void TestCoreAnnotations::testIsEmpty()
{
    Annotations annot;
    MNE_VERIFY(annot.empty());
    annot.append(0.0, 0.1, "x");
    MNE_VERIFY(!annot.empty());
}

//=============================================================================================================

void TestCoreAnnotations::testOnsetToSample()
{
    Annotations annot;
    annot.append(1.5, 0.5, "test");

    double sfreq = 1000.0;
    int firstSample = 0;
    int sample = annot.onset_to_sample(0, sfreq, firstSample);
    MNE_COMPARE(sample, 1500);
}

//=============================================================================================================

void TestCoreAnnotations::testEndToSample()
{
    Annotations annot;
    annot.append(1.5, 0.5, "test");

    double sfreq = 1000.0;
    int firstSample = 0;
    int sample = annot.end_to_sample(0, sfreq, firstSample);
    MNE_COMPARE(sample, 2000);
}

//=============================================================================================================

void TestCoreAnnotations::testSelectByDescription()
{
    Annotations annot;
    annot.append(0.0, 0.1, "stimulus/1");
    annot.append(1.0, 0.1, "response/1");
    annot.append(2.0, 0.1, "stimulus/2");
    annot.append(3.0, 0.1, "response/2");

    Annotations stimuli = annot.select("stimulus");
    MNE_COMPARE(stimuli.size(), std::size_t{2});
    MNE_COMPARE(stimuli[0].description, std::string("stimulus/1"));
    MNE_COMPARE(stimuli[1].description, std::string("stimulus/2"));
}

//=============================================================================================================

void TestCoreAnnotations::testSelectByChannel()
{
    Annotations annot;
    annot.append(0.0, 0.1, "bad", {"MEG 0111", "MEG 0112"});
    annot.append(1.0, 0.1, "bad", {"MEG 0211"});
    annot.append(2.0, 0.1, "bad", {"MEG 0111"});

    Annotations ch0111 = annot.select_by_channel("MEG 0111");
    MNE_COMPARE(ch0111.size(), std::size_t{2});
}

//=============================================================================================================

void TestCoreAnnotations::testCrop()
{
    Annotations annot;
    annot.append(0.5, 0.1, "a");
    annot.append(1.5, 0.1, "b");
    annot.append(2.5, 0.1, "c");
    annot.append(3.5, 0.1, "d");

    Annotations cropped = annot.crop(1.0, 3.0);
    MNE_COMPARE(cropped.size(), std::size_t{2});
    MNE_COMPARE(cropped[0].description, std::string("b"));
    MNE_COMPARE(cropped[1].description, std::string("c"));
}

//=============================================================================================================

void TestCoreAnnotations::testWriteReadJson()
{
    Annotations original;
    original.append(0.0, 0.5, "event/1", {"MEG 0111"});
    original[0].comment = "comment1";
    original[0].extras = {{"hed", std::string("Sensory-event")}, {"trial", std::int64_t{3}}, {"sample", std::int64_t{9007199254740993}}, {"score", 0.25}, {"valid", true}, {"note", std::monostate{}}};
    original.append(1.0, 0.3, "event/2");

    const std::filesystem::path path = file("annot_test.json");
    MNE_VERIFY(write_annotations(path, TimedAnnotations{original, kOrigin}).has_value());

    const TimedAnnotations restored = read_annotations(path).value();
    MNE_VERIFY(restored.orig_time == kOrigin);
    MNE_COMPARE(restored.annotations.size(), std::size_t{2});
    MNE_COMPARE(restored.annotations[0], original[0]); // channels, comment and every extras type survive
    MNE_COMPARE(restored.annotations[1], original[1]);
}

//=============================================================================================================

void TestCoreAnnotations::testWriteReadJsonMultiple()
{
    Annotations original;
    for (int i = 0; i < 100; ++i) {
        original.append(i * 0.5, 0.1, "event/" + std::to_string(i));
    }

    const std::filesystem::path path = file("annot_many.json");
    MNE_VERIFY(write_annotations(path, TimedAnnotations{original, std::nullopt}).has_value());

    const TimedAnnotations restored = read_annotations(path).value();
    MNE_VERIFY(!restored.orig_time);
    MNE_COMPARE(restored.annotations.size(), std::size_t{100});
    MNE_COMPARE(restored.annotations[99].description, std::string("event/99"));
}

//=============================================================================================================

void TestCoreAnnotations::testWriteReadCsv()
{
    Annotations original;
    original.append(3600.123456, 0.3, "resp, with \"quotes\"", {"MEG 0111", "EEG:1"});
    original.append(0.0, 0.5, "stim");

    // MNE CSV: onsets as dates; the first date is the time origin of what is read back
    const std::filesystem::path path = file("annot_test.csv");
    MNE_VERIFY(write_annotations(path, TimedAnnotations{original, kOrigin}).has_value());
    // As MNE-Python 1.13 writes them (mne.Annotations.save of the same annotations)
    MNE_COMPARE(read_text_file(path).value(), std::string("onset,duration,description,ch_names\n2002-12-03 19:01:10.720100,0.5,stim,\n"
                                                          "2002-12-03 20:01:10.843556,0.3,\"resp, with \"\"quotes\"\"\",MEG 0111:EEG{COLON}1\n"));
    const TimedAnnotations restored = read_annotations(path).value();
    MNE_VERIFY(restored.orig_time == kOrigin);
    MNE_COMPARE(restored.annotations.size(), std::size_t{2});
    MNE_COMPARE(restored.annotations[0].onset, 0.0); // sorted by onset, as mne.Annotations
    MNE_VERIFY(std::abs(restored.annotations[1].onset - 3600.123456) < 1e-9);
    MNE_COMPARE(restored.annotations[1].description, std::string("resp, with \"quotes\""));
    MNE_COMPARE(restored.annotations[1].ch_names, (std::vector<std::string>{"MEG 0111", "EEG:1"}));
}

//=============================================================================================================

void TestCoreAnnotations::testWriteReadText()
{
    Annotations original;
    original.append(10.0, 2.0, "BAD_test");
    original.append(1e-5, 1.0 / 3.0, "x:y", {"MEG 0111"});
    original[1].extras = {{"n", std::int64_t{3}}};
    original[0].extras = {{"n", std::int64_t{4}}};

    const std::filesystem::path path = file("annot.txt");
    MNE_VERIFY(write_annotations(path, TimedAnnotations{original, kOrigin}).has_value());
    // The floats as Python's repr writes them, the orig_time always with microseconds
    MNE_COMPARE(read_text_file(path).value(), std::string("# MNE-Annotations\n# orig_time : 2002-12-03 19:01:10.720100\n# onset, duration, description, ch_names, n\n"
                                                          "1e-05,0.3333333333333333,x:y,MEG 0111,3\n10.0,2.0,BAD_test,,4\n"));
    const TimedAnnotations restored = read_annotations(path).value();
    MNE_VERIFY(restored.orig_time == kOrigin);
    MNE_COMPARE(restored.annotations[0], original[1]);
    MNE_COMPARE(restored.annotations[1], original[0]);

    // MNE-Python ignores an orig_time without microseconds or with 'T' and counts the onsets from the first sample,
    // MNE-CPP takes it as written.
    const std::filesystem::path whole = file("whole.txt");
    std::ofstream(whole) << "# MNE-Annotations\n# orig_time : 2002-12-03T19:01:10\n# onset, duration, description\n1.5,0.0,a\n";
    const TimedAnnotations wholeSeconds = read_annotations(whole).value();
    MNE_VERIFY(wholeSeconds.orig_time == TimedAnnotations::Time(std::chrono::seconds(1038942070)));

    // A text file without header: onset, duration, description
    const std::filesystem::path bare = file("bare.txt");
    std::ofstream(bare) << "1.5, 0.5, BAD_x\n# comment\n\n2.5,0,eyes\n";
    const TimedAnnotations bareRead = read_annotations(bare).value();
    MNE_VERIFY(!bareRead.orig_time);
    MNE_COMPARE(bareRead.annotations.size(), std::size_t{2});
    MNE_COMPARE(bareRead.annotations[0].description, std::string("BAD_x"));
}

//=============================================================================================================

void TestCoreAnnotations::testWriteReadFif()
{
    Annotations original;
    original.append(52.95597082905339, 2.0, "BAD_test");
    original.append(93.4559708290534, 0.0, "eyes:closed", {"MEG 0113", "EEG 001"});

    const std::filesystem::path path = file("test-annot.fif");
    MNE_VERIFY(write_annotations(path, TimedAnnotations{original, kOrigin}).has_value());
    const TimedAnnotations restored = read_annotations(path).value();
    MNE_VERIFY(restored.orig_time == kOrigin);
    MNE_COMPARE(restored.annotations.size(), std::size_t{2});
    // Onsets and ends are 32-bit floats in FIFF, as MNE-Python writes them
    MNE_COMPARE(restored.annotations[0].onset, static_cast<double>(static_cast<float>(52.95597082905339)));
    MNE_COMPARE(restored.annotations[1].description, std::string("eyes:closed"));
    MNE_COMPARE(restored.annotations[1].ch_names, (std::vector<std::string>{"MEG 0113", "EEG 001"}));
}

//=============================================================================================================

void TestCoreAnnotations::testPlaceInRecording()
{
    Info info;
    info.sfreq = 100.0F;
    info.ch_names = {"MEG 0113", "EEG 001"};
    info.nchan = 2;
    Annotations annotations;
    annotations.append(1.0, 2.0, "BAD_a");

    // Without measurement date: no orig_time, onsets from the first sample
    const TimedAnnotations undated = annotations_of_recording(annotations, info, 1000);
    MNE_VERIFY(!undated.orig_time);
    MNE_COMPARE(undated.annotations[0].onset, 1.0);
    MNE_COMPARE(annotations_in_recording(undated, info, 1000, 500).value()[0].onset, 1.0);
    // orig_time in a recording without measurement date is ambiguous, as Raw.set_annotations says
    MNE_COMPARE(annotations_in_recording(TimedAnnotations{annotations, kOrigin}, info, 1000, 500).error().code, mne::ErrorCode::InvalidArgument);

    // With one: orig_time = meas_date, onsets plus first_time; back in the recording where they were
    info.meas_date[0] = 1038942070;
    info.meas_date[1] = 720100;
    const TimedAnnotations dated = annotations_of_recording(annotations, info, 1000);
    MNE_VERIFY(dated.orig_time == kOrigin);
    MNE_COMPARE(dated.annotations[0].onset, 11.0);
    MNE_VERIFY(std::abs(annotations_in_recording(dated, info, 1000, 500).value()[0].onset - 1.0) < 1e-12);

    // Cropped to the recording (5 s), as mne.Annotations.crop; channels the recording lacks are refused
    annotations.append(4.0, 3.0, "BAD_b");
    annotations.append(6.0, 1.0, "after");
    std::size_t omitted = 0;
    const Annotations placed = annotations_in_recording(TimedAnnotations{annotations, std::nullopt}, info, 1000, 500, &omitted).value();
    MNE_COMPARE(placed.size(), std::size_t{2});
    MNE_COMPARE(placed[1].duration, 1.0);
    MNE_COMPARE(omitted, std::size_t{1});
    annotations[0].ch_names = {"MEG 9999"};
    MNE_COMPARE(annotations_in_recording(TimedAnnotations{annotations, std::nullopt}, info, 1000, 500).error().code, mne::ErrorCode::InvalidArgument);
}

//=============================================================================================================

void TestCoreAnnotations::testEmptyAnnotations()
{
    const std::filesystem::path path = file("annot_empty.json");
    MNE_VERIFY(write_annotations(path, TimedAnnotations{}).has_value());

    const TimedAnnotations restored = read_annotations(path).value();
    MNE_COMPARE(restored.annotations.size(), std::size_t{0});
}

//=============================================================================================================

void TestCoreAnnotations::testSelectNoMatch()
{
    Annotations annot;
    annot.append(0.0, 0.1, "stimulus/1");
    Annotations result = annot.select("nonexistent");
    MNE_COMPARE(result.size(), std::size_t{0});
}

//=============================================================================================================

void TestCoreAnnotations::testCropEmpty()
{
    Annotations annot;
    Annotations cropped = annot.crop(0.0, 10.0);
    MNE_COMPARE(cropped.size(), std::size_t{0});
}

//=============================================================================================================

void TestCoreAnnotations::testReadersReportWhyTheyFail()
{
    MNE_COMPARE(read_annotations(file("missing.json")).error().code, mne::ErrorCode::Io);
    MNE_COMPARE(read_annotations(file("missing.csv")).error().code, mne::ErrorCode::Io);
    MNE_COMPARE(read_annotations(file("annot.xyz")).error().code, mne::ErrorCode::Format);

    const std::filesystem::path broken = file("broken.json");
    std::ofstream(broken) << "{\"annotations\": [";
    MNE_COMPARE(read_annotations(broken).error().code, mne::ErrorCode::Format);

    // A FIFF file without annotation block
    const std::filesystem::path empty = file("empty-annot.fif");
    FIFFStream::start_file(empty)->end_file();
    MNE_COMPARE(read_annotations(empty).error().code, mne::ErrorCode::NotFound);

    Annotations annot;
    annot.append(0.0, 1.0, "x");
    MNE_COMPARE(write_annotations(file("no/such/dir/annot.json"), TimedAnnotations{annot, std::nullopt}).error().code, mne::ErrorCode::Io);
    // Formats that cannot hold the annotations are refused, not written in a form MNE-Python reads differently
    MNE_COMPARE(write_annotations(file("annot.xyz"), TimedAnnotations{annot, std::nullopt}).error().code, mne::ErrorCode::InvalidArgument);
    MNE_COMPARE(write_annotations(file("undated.csv"), TimedAnnotations{annot, std::nullopt}).error().code, mne::ErrorCode::InvalidArgument);
    annot.append(1.0, 1.0, "BAD_x, with comma");
    MNE_COMPARE(write_annotations(file("comma.txt"), TimedAnnotations{annot, std::nullopt}).error().code, mne::ErrorCode::InvalidArgument);

    // CSV onsets in seconds (MNE-Python reads numbers as nanoseconds since 1970) are seconds from the first sample
    const std::filesystem::path seconds = file("seconds.csv");
    std::ofstream(seconds) << "onset,duration,description\n1.5,0.5,\"BAD_x, with comma\"\n";
    const TimedAnnotations csv = read_annotations(seconds).value();
    MNE_VERIFY(!csv.orig_time);
    MNE_COMPARE(csv.annotations.size(), std::size_t{1});
    MNE_COMPARE(csv.annotations[0].onset, 1.5);
    MNE_COMPARE(csv.annotations[0].description, std::string("BAD_x, with comma"));
}

//=============================================================================================================

void TestCoreAnnotations::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestCoreAnnotations, MNE_TEST(testDefaultConstruction), MNE_TEST(testAppendAndSize), MNE_TEST(testAppendConvenience), MNE_TEST(testOperatorIndex), MNE_TEST(testRemove), MNE_TEST(testClear), MNE_TEST(testIsEmpty), MNE_TEST(testOnsetToSample), MNE_TEST(testEndToSample), MNE_TEST(testSelectByDescription), MNE_TEST(testSelectByChannel), MNE_TEST(testCrop), MNE_TEST(testWriteReadJson), MNE_TEST(testWriteReadJsonMultiple), MNE_TEST(testWriteReadCsv), MNE_TEST(testWriteReadText), MNE_TEST(testWriteReadFif), MNE_TEST(testPlaceInRecording), MNE_TEST(testEmptyAnnotations), MNE_TEST(testSelectNoMatch), MNE_TEST(testCropEmpty), MNE_TEST(testReadersReportWhyTheyFail))
