//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_io_annotations_python.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Annotation files against MNE-Python 1.13: what mne.Annotations.save writes, MNE-CPP reads as
 *           mne.read_annotations and Raw.set_annotations do, and what MNE-CPP writes are the bytes MNE-Python writes;
 *           raw files written by write_raw_fif() and save_raw() keep their annotations as raw.save does.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"
#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/temporary_directory.h>
#include <mne/core/annotations.h>
#include <mne/core/info.h>
#include <mne/io/fiff/fiff_annotations_io.h>
#include <mne/io/fiff/fiff_constants.h>
#include <mne/io/fiff/fiff_dir_node.h>
#include <mne/io/fiff/fiff_raw_io.h>
#include <mne/io/fiff/fiff_stream.h>
#include <mne/io/fiff/fiff_tag.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE LOCAL METHODS
//=============================================================================================================

namespace
{

/** The fixtures of make_annotation_fixtures.py, written and read back by MNE-Python 1.13. */
std::filesystem::path data_file(const std::string& name)
{
    return path_from_utf8(MNE_ANNOTATIONS_DATA_DIR) / path_from_utf8(name);
}

/** @return What make_annotation_fixtures.py recorded: the recording and what MNE-Python reads from every file. */
JSONObject expected()
{
    const Expected<std::string> text = read_text_file(data_file("expected.json"));
    return text ? JSONDocument::from_json(*text).object() : JSONObject();
}

/** @return The recording of the fixtures: channels, sampling rate and measurement date of the MNE sample data. */
Info recording(const JSONObject& oracle)
{
    Info info;
    info.sfreq = static_cast<float>(oracle.value("sfreq").to_double());
    for (const JSONValue& name : oracle.value("ch_names").to_array()) {
        info.ch_names.push_back(name.to_std_string());
    }
    info.nchan = static_cast<int>(info.ch_names.size());
    // 2002-12-03 19:01:10.720100 UTC
    info.meas_date[0] = 1038942070;
    info.meas_date[1] = 720100;
    return info;
}

/** @return The extra as the JSON value json.dumps gives it. */
JSONValue json_of(const Annotation::Extra& extra)
{
    return std::visit(
        [](const auto& v) -> JSONValue {
            if constexpr (std::is_same_v<std::decay_t<decltype(v)>, std::monostate>) {
                return nullptr;
            } else {
                return v;
            }
        },
        extra);
}

/** @return Whether two JSON values are the same: the same type (integer and float told apart) and value. */
bool same(const JSONValue& a, const JSONValue& b)
{
    if (a.is_bool() || b.is_bool()) {
        return a.is_bool() && b.is_bool() && a.to_bool() == b.to_bool();
    }
    if (a.is_number() || b.is_number()) {
        return a.is_number() && b.is_number() && a.is_integer() == b.is_integer() && a.to_double() == b.to_double();
    }
    return a.to_std_string() == b.to_std_string() && a.is_null() == b.is_null();
}

/** Compares annotations with those MNE-Python reported: onsets to 1e-9 s, the rest exactly. */
void compare(const Annotations& annotations, const JSONObject& reported, bool extras)
{
    const JSONArray onsets = reported.value("onset").to_array();
    MNE_COMPARE(annotations.size(), static_cast<std::size_t>(onsets.size()));
    for (std::size_t i = 0; i < annotations.size() && i < static_cast<std::size_t>(onsets.size()); ++i) {
        const Annotation& a = annotations[i];
        MNE_VERIFY2(std::abs(a.onset - onsets.at(static_cast<int>(i)).to_double()) < 1e-9, std::format("onset {}: {} vs {}", i, a.onset, onsets.at(static_cast<int>(i)).to_double()));
        MNE_VERIFY2(std::abs(a.duration - reported.value("duration").to_array().at(static_cast<int>(i)).to_double()) < 1e-9, std::format("duration {}", i));
        MNE_COMPARE(a.description, reported.value("description").to_array().at(static_cast<int>(i)).to_std_string());
        std::vector<std::string> channels;
        for (const JSONValue& name : reported.value("ch_names").to_array().at(static_cast<int>(i)).to_array()) {
            channels.push_back(name.to_std_string());
        }
        MNE_COMPARE(a.ch_names, channels);
        if (extras) {
            const JSONObject wanted = reported.value("extras").to_array().at(static_cast<int>(i)).to_object();
            MNE_COMPARE(a.extras.size(), static_cast<std::size_t>(wanted.size()));
            for (const auto& [key, value] : wanted) {
                const auto it = a.extras.find(key);
                MNE_VERIFY2(it != a.extras.end() && same(json_of(it->second), value), std::format("extra {} of annotation {}", key, i));
            }
        }
    }
}

/** Compares the annotations of raw data, from its first sample, with those MNE-Python read (onsets within 1 us). */
void compare_placed(const Raw& raw, const JSONObject& reported)
{
    const auto [onsets, ends] = raw.get_annotation_spans();
    const JSONArray wanted = reported.value("onset").to_array();
    MNE_COMPARE(raw.annotations.size(), static_cast<std::size_t>(wanted.size()));
    for (std::size_t i = 0; i < raw.annotations.size() && i < static_cast<std::size_t>(wanted.size()); ++i) {
        MNE_VERIFY2(std::abs(onsets(static_cast<Eigen::Index>(i)) - wanted.at(i).to_double()) < 1e-6, std::format("onset {}: {} vs {}", i, onsets(static_cast<Eigen::Index>(i)), wanted.at(i).to_double()));
        MNE_VERIFY2(std::abs(raw.annotations[i].duration - reported.value("duration").to_array().at(i).to_double()) < 1e-6, std::format("duration {}", i));
        MNE_COMPARE(raw.annotations[i].description, reported.value("description").to_array().at(i).to_std_string());
    }
}

//=============================================================================================================
/** @return The tags of the first annotation block of a FIFF file, in order. */
std::vector<FIFFTag> annotation_tags(const std::filesystem::path& path)
{
    std::vector<FIFFTag> tags;
    FIFFStream stream(path);
    if (!stream.open()) {
        return tags;
    }
    const std::vector<std::shared_ptr<FIFFDirNode>> blocks = stream.dirtree()->dir_tree_find(FIFFB_MNE_ANNOTATIONS);
    if (blocks.empty()) {
        return tags;
    }
    for (const FIFFDirEntry& entry : blocks.front()->dir) {
        if (std::optional<FIFFTag> tag = stream.read_tag(entry.pos)) {
            tags.push_back(std::move(*tag));
        }
    }
    return tags;
}

//=============================================================================================================
/** @return Annotations at @p onsets (seconds) from 2002-12-03 19:01:10 UTC with the given extras. */
TimedAnnotations timed_at(const std::vector<double>& onsets, const std::vector<Annotation::Extras>& extras = {})
{
    TimedAnnotations timed;
    timed.orig_time = std::chrono::sys_time<std::chrono::microseconds>(std::chrono::seconds(1038942070));
    for (std::size_t i = 0; i < onsets.size(); ++i) {
        Annotation a;
        a.onset = onsets[i];
        a.duration = i == 0 ? 0.5 : 0.0;
        a.description = std::string(1, static_cast<char>('a' + i));
        if (i < extras.size()) {
            a.extras = extras[i];
        }
        timed.push_back(a);
    }
    return timed;
}

} // namespace

//=============================================================================================================
/**
 * DECLARE CLASS TestIoAnnotationsPython
 *
 * @brief Annotation files of MNE-Python 1.13 read and written by MNE-CPP.
 *
 * The expected values were generated with MNE-Python 1.13 (make_annotation_fixtures.py: mne.Annotations.save,
 * mne.read_annotations, Raw.set_annotations).
 */
class TestIoAnnotationsPython
{
public:
    void initTestCase();
    void readsWhatMnePythonWrites_data();
    void readsWhatMnePythonWrites();
    void writesWhatMnePythonWrites_data();
    void writesWhatMnePythonWrites();
    void writesTheAnnotationBlockOfMnePython_data();
    void writesTheAnnotationBlockOfMnePython();
    void rawFilesKeepTheirAnnotations_data();
    void rawFilesKeepTheirAnnotations();
    void writesExtrasAsJsonDumps();
    void writesCsvAsPandas();
    void readsZonedCsvDates();
    void refusesMalformedFiles();
    void refusesTextThatTextFilesCannotHold();
    void cleanupTestCase();

private:
    JSONObject m_expected;
    TemporaryDirectory m_tempDir;
};

//=============================================================================================================

void TestIoAnnotationsPython::initTestCase()
{
    m_expected = expected();
    MNE_VERIFY(m_expected.contains("files"));
    MNE_VERIFY(m_tempDir.is_valid());
}

//=============================================================================================================

void TestIoAnnotationsPython::readsWhatMnePythonWrites_data()
{
    mne::test::add_column<std::string>("file");
    for (const char* file : {"orig-annot.fif", "orig.txt", "orig.csv", "noorig-annot.fif", "noorig.txt", "noorig.csv", "extras-annot.fif", "extras.txt", "extras.csv"}) {
        mne::test::new_row(file) << std::string(file);
    }
}

//=============================================================================================================

void TestIoAnnotationsPython::readsWhatMnePythonWrites()
{
    MNE_FETCH(std::string, file);
    const JSONObject wanted = m_expected.value("files").to_object().value(file).to_object();
    const Expected<TimedAnnotations> read = read_annotations(data_file(file));
    MNE_VERIFY2(read.has_value(), read ? std::string() : read.error().what());

    // mne.read_annotations: orig_time and the onsets from it, sorted
    const JSONObject annotations = wanted.value("read").to_object();
    const std::string origTime = annotations.value("orig_time").to_std_string();
    MNE_COMPARE(read->orig_time.has_value(), !origTime.empty());
    if (read->orig_time) {
        const auto seconds = std::chrono::floor<std::chrono::seconds>(*read->orig_time);
        const auto day = std::chrono::floor<std::chrono::days>(seconds);
        const std::chrono::year_month_day date{day};
        const std::chrono::hh_mm_ss clock{*read->orig_time - day};
        MNE_COMPARE(std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:06}", static_cast<int>(date.year()), static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()),
                                clock.hours().count(), clock.minutes().count(), clock.seconds().count(), clock.subseconds().count()),
                    origTime);
    }
    compare(*read, annotations, true);

    // raw.set_annotations: seconds from the first sample, cropped to the recording
    const Info info = recording(m_expected);
    std::size_t omitted = 0;
    const Expected<Annotations> placed =
        annotations_in_recording(*read, info, m_expected.value("first_samp").to_int(), m_expected.value("n_times").to_int(), &omitted);
    MNE_COMPARE(placed.has_value(), !wanted.contains("placed_error"));
    if (placed) {
        compare(*placed, wanted.value("placed").to_object(), false);
        MNE_COMPARE(static_cast<int>(omitted), wanted.value("omitted").to_int());
    }
}

//=============================================================================================================

void TestIoAnnotationsPython::writesWhatMnePythonWrites_data()
{
    mne::test::add_column<std::string>("source");
    mne::test::add_column<std::string>("file");
    mne::test::new_row("orig txt") << std::string("orig.txt") << std::string("orig.txt");
    mne::test::new_row("orig csv") << std::string("orig.txt") << std::string("orig.csv");
    mne::test::new_row("noorig txt") << std::string("noorig.txt") << std::string("noorig.txt");
    mne::test::new_row("extras csv") << std::string("extras.txt") << std::string("extras.csv");
}

//=============================================================================================================

void TestIoAnnotationsPython::writesWhatMnePythonWrites()
{
    MNE_FETCH(std::string, source);
    MNE_FETCH(std::string, file);
    // The text files hold the annotations as MNE-Python had them before saving
    const Expected<TimedAnnotations> annotations = read_annotations(data_file(source));
    MNE_VERIFY(annotations.has_value());
    const std::filesystem::path written = m_tempDir.file_path(file);
    MNE_VERIFY(write_annotations(written, *annotations).has_value());
    MNE_COMPARE(read_text_file(written).value(), read_text_file(data_file(file)).value());
}

//=============================================================================================================

void TestIoAnnotationsPython::writesTheAnnotationBlockOfMnePython_data()
{
    mne::test::add_column<std::string>("source");
    mne::test::add_column<std::string>("file");
    mne::test::new_row("orig") << std::string("orig.txt") << std::string("orig-annot.fif");
    mne::test::new_row("noorig") << std::string("noorig.txt") << std::string("noorig-annot.fif");
    mne::test::new_row("extras") << std::string("extras.txt") << std::string("extras-annot.fif");
}

//=============================================================================================================

void TestIoAnnotationsPython::writesTheAnnotationBlockOfMnePython()
{
    MNE_FETCH(std::string, source);
    MNE_FETCH(std::string, file);
    const Expected<TimedAnnotations> annotations = read_annotations(data_file(source));
    MNE_VERIFY(annotations.has_value());
    const std::filesystem::path written = m_tempDir.file_path(file);
    MNE_VERIFY(write_annotations(written, *annotations).has_value());

    // Every tag of the block byte for byte as mne.annotations._write_annotations writes it, the JSON of channel names
    // and extras as json.dumps writes it
    const std::vector<FIFFTag> ours = annotation_tags(written);
    const std::vector<FIFFTag> theirs = annotation_tags(data_file(file));
    MNE_COMPARE(ours.size(), theirs.size());
    for (std::size_t i = 0; i < ours.size() && i < theirs.size(); ++i) {
        MNE_COMPARE(ours[i].kind, theirs[i].kind);
        MNE_COMPARE(ours[i].type, theirs[i].type);
        MNE_COMPARE(ours[i].size(), theirs[i].size());
        MNE_VERIFY2(std::equal(ours[i].data(), ours[i].data() + std::min(ours[i].size(), theirs[i].size()), theirs[i].data()), std::format("tag {} (kind {}) differs", i, ours[i].kind));
    }
}

//=============================================================================================================

void TestIoAnnotationsPython::rawFilesKeepTheirAnnotations_data()
{
    mne::test::add_column<std::string>("file");
    mne::test::new_row("dated") << std::string("dated_raw.fif");
    mne::test::new_row("undated") << std::string("undated_raw.fif");
}

//=============================================================================================================

void TestIoAnnotationsPython::rawFilesKeepTheirAnnotations()
{
    MNE_FETCH(std::string, file);
    const JSONObject oracle = JSONDocument::from_json(read_text_file(data_file("expected_raw.json")).value()).object();
    const JSONObject wanted = oracle.value("files").to_object().value(file).to_object();

    // read_raw_fif as mne.io.read_raw_fif
    const Raw raw = read_raw_fif(data_file(file)).value();
    compare_placed(raw, wanted.value("read").to_object());
    Eigen::MatrixXd data;
    Eigen::MatrixXd times;
    MNE_VERIFY(raw.read_raw_segment(data, times, raw.first_samp, raw.last_samp));

    // write_raw_fif and save_raw write the annotation block of raw.save byte for byte, so MNE-Python reads it as its
    // own, and read_raw_fif places the annotations where they were
    const std::filesystem::path written = m_tempDir.file_path("written_" + file);
    const std::filesystem::path saved = m_tempDir.file_path("saved_" + file);
    MNE_VERIFY(write_raw_fif(written, raw));
    MNE_VERIFY(save_raw(saved, raw.info, raw.first_samp, data, raw.annotations).has_value());
    const std::vector<FIFFTag> theirs = annotation_tags(data_file(file));
    MNE_VERIFY(!theirs.empty());
    for (const std::filesystem::path& path : {written, saved}) {
        const std::vector<FIFFTag> ours = annotation_tags(path);
        MNE_COMPARE(ours.size(), theirs.size());
        for (std::size_t i = 0; i < ours.size() && i < theirs.size(); ++i) {
            MNE_COMPARE(ours[i].kind, theirs[i].kind);
            MNE_COMPARE(ours[i].size(), theirs[i].size());
            MNE_VERIFY2(std::equal(ours[i].data(), ours[i].data() + std::min(ours[i].size(), theirs[i].size()), theirs[i].data()), std::format("tag {} (kind {})", i, ours[i].kind));
        }
        compare_placed(read_raw_fif(path).value(), wanted.value("read").to_object());
    }

    // A part of the data, as raw.save(tmin=2.0, tmax=6.0): every annotation is written, the reader crops them
    const std::filesystem::path cropped = m_tempDir.file_path("cropped_" + file);
    const int from = wanted.value("cropped_first_samp").to_int();
    MNE_VERIFY(write_raw_fif(cropped, raw, Eigen::RowVectorXi(), 1, from, from + wanted.value("cropped_n_times").to_int() - 1));
    const Raw part = read_raw_fif(cropped).value();
    MNE_COMPARE(part.first_samp, from);
    compare_placed(part, wanted.value("cropped").to_object());
}

//=============================================================================================================

void TestIoAnnotationsPython::writesExtrasAsJsonDumps()
{
    // FIFF_FREE_LIST holds the extras as json.dumps writes them: floats as repr() (exponent form below 1e-4 and from
    // 1e16 on), NaN and infinities as JavaScript names, None as null, strings ASCII only with the escapes of JSON and
    // \uXXXX (surrogate pairs above U+FFFF). The expected text was generated with Python's json.dumps.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    const TimedAnnotations timed = timed_at({1.0, 2.0},
                                            {{{"a", 1.5e-07}, {"b", 1e16}, {"c", 12345.678}, {"d", -0.0}, {"e", nan}, {"f", inf}, {"g", -inf}, {"h", std::monostate{}}, {"i", true}, {"j", std::int64_t{-7}}, {"k", 0.1 + 0.2}, {"l", 123.0}},
                                             {{"q", std::string("a\"b\\c\nd\re\tf\bg\fh\x01i\x7f")}, {"u", std::string("\xC3\xA4\xE2\x82\xAC\xF0\x9F\x98\x80")}}});
    const std::filesystem::path path = m_tempDir.file_path("extras_json-annot.fif");
    MNE_VERIFY(write_annotations(path, timed));
    std::string extras;
    for (const FIFFTag& tag : annotation_tags(path)) {
        if (tag.kind == FIFF_FREE_LIST) {
            extras = tag.to_string();
        }
    }
    MNE_COMPARE(extras,
                std::string(R"([{"a": 1.5e-07, "b": 1e+16, "c": 12345.678, "d": -0.0, "e": NaN, "f": Infinity, "g": -Infinity, "h": null, "i": true, "j": -7, "k": 0.30000000000000004, "l": 123.0}, )"
                            R"({"q": "a\"b\\c\nd\re\tf\bg\fh\u0001i\u007f", "u": "\u00e4\u20ac\ud83d\ude00"}])"));
}

//=============================================================================================================

void TestIoAnnotationsPython::writesCsvAsPandas()
{
    // mne.Annotations.save of the same annotations (MNE-Python 1.11, pandas): dates with the fewest decimals that keep
    // every onset (none, milliseconds), a missing float (NaN) as an empty field, infinities and repr() otherwise
    const std::filesystem::path path = m_tempDir.file_path("pandas.csv");
    MNE_VERIFY(write_annotations(path, timed_at({1.5, 2.25})));
    MNE_COMPARE(read_text_file(path).value(), std::string("onset,duration,description\n2002-12-03 19:01:11.500,0.5,a\n2002-12-03 19:01:12.250,0.0,b\n"));
    MNE_VERIFY(write_annotations(path, timed_at({1.0, 2.0})));
    MNE_COMPARE(read_text_file(path).value(), std::string("onset,duration,description\n2002-12-03 19:01:11,0.5,a\n2002-12-03 19:01:12,0.0,b\n"));
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    MNE_VERIFY(write_annotations(path, timed_at({1.0, 2.0}, {{{"x", nan}, {"y", 1.5e-7}}, {{"x", -inf}, {"y", 1e16}}})));
    MNE_COMPARE(read_text_file(path).value(), std::string("onset,duration,description,x,y\n2002-12-03 19:01:11,0.5,a,,1.5e-07\n2002-12-03 19:01:12,0.0,b,-inf,1e+16\n"));
    // MNE text files write NaN as numpy does
    const std::filesystem::path text = m_tempDir.file_path("numpy.txt");
    MNE_VERIFY(write_annotations(text, timed_at({1.0, 2.0}, {{{"x", nan}}, {{"x", -inf}}})));
    MNE_VERIFY(read_text_file(text).value().ends_with("# onset, duration, description, x\n1.0,0.5,a,nan\n2.0,0.0,b,-inf\n"));
}

//=============================================================================================================

void TestIoAnnotationsPython::readsZonedCsvDates()
{
    // Dates with a UTC offset or Z: the onsets from the first, as MNE-Python reads them (0 and 1.75 s), and the time
    // origin in UTC, 2002-12-03 19:01:11.5 for all three files
    const auto origin = std::chrono::sys_time<std::chrono::microseconds>(std::chrono::seconds(1038942071) + std::chrono::microseconds(500000));
    for (const std::string zone : {"+01:00", "-00:30", "Z"}) {
        const std::string hour = zone == "+01:00" ? "20:01" : zone == "-00:30" ? "18:31"
                                                                               : "19:01";
        const std::filesystem::path path = m_tempDir.file_path("zoned.csv");
        MNE_VERIFY(write_text_file(path, std::format("onset,duration,description\n2002-12-03T{0}:11.5{1},1.0,a\n2002-12-03T{0}:13.25{1},0.0,b\n", hour, zone)));
        const Expected<TimedAnnotations> read = read_annotations(path);
        MNE_VERIFY2(read.has_value(), zone.c_str());
        MNE_COMPARE(read->size(), std::size_t(2));
        MNE_COMPARE((*read)[0].onset, 0.0);
        MNE_COMPARE((*read)[1].onset, 1.75);
        MNE_VERIFY2(read->orig_time == origin, zone.c_str());
    }
}

//=============================================================================================================

void TestIoAnnotationsPython::refusesMalformedFiles()
{
    const auto read = [&](const std::string& name, const std::string& text) {
        const std::filesystem::path path = m_tempDir.file_path(name);
        static_cast<void>(write_text_file(path, text));
        return read_annotations(path);
    };
    const auto refused = [&](const std::string& name, const std::string& text, const std::string& why) {
        const Expected<TimedAnnotations> annotations = read(name, text);
        if (annotations) {
            return std::format("{} was read", name);
        }
        const std::string_view message = annotations.error().what();
        return annotations.error().code == ErrorCode::Format && message.find(why) != std::string_view::npos ? std::string() : std::string(message);
    };

    // MNE text files: lines ending in CR LF, as numpy.loadtxt reads them; four columns without a header are channels
    const Expected<TimedAnnotations> crlf = read("crlf.txt", "# MNE-Annotations\r\n# orig_time : 2002-12-03 19:01:10.720100\r\n# onset, duration, description\r\n1.0,0.5,a\r\n");
    MNE_VERIFY(crlf.has_value());
    MNE_COMPARE(crlf->size(), std::size_t(1));
    MNE_COMPARE((*crlf)[0].description, std::string("a"));
    MNE_VERIFY(crlf->orig_time == std::chrono::sys_time<std::chrono::microseconds>(std::chrono::seconds(1038942070) + std::chrono::microseconds(720100)));
    const Expected<TimedAnnotations> channels = read("channels.txt", "1.0,0.5,a,EEG 001:EEG{COLON}2\n");
    MNE_VERIFY(channels.has_value());
    MNE_COMPARE((*channels)[0].ch_names, (std::vector<std::string>{"EEG 001", "EEG:2"}));
    MNE_COMPARE(refused("ragged.txt", "1.0,0.5,a\n2.0,0.5\n", "the number of columns changes"), std::string());
    MNE_COMPARE(refused("two.txt", "1.0,0.5\n", "has 2 columns without a header"), std::string());
    MNE_COMPARE(refused("header.txt", "# onset, duration, description, x\n1.0,0.5,a\n", "the header names 4 columns, the rows have 3"), std::string());
    MNE_COMPARE(refused("twice.txt", "# onset, duration, description, onset\n1.0,0.5,a,1\n", "(or names one twice)"), std::string());
    MNE_COMPARE(refused("words.txt", "soon,0.5,a\n", "'soon' or '0.5' is no number of seconds"), std::string());

    // CSV files as pandas.read_csv reads them
    MNE_COMPARE(refused("empty.csv", "", "is empty"), std::string());
    MNE_COMPARE(refused("columns.csv", "a,b,c\n1,2,3\n", "has no onset, duration and description columns"), std::string());
    MNE_COMPARE(refused("fields.csv", "onset,duration,description\n2002-12-03 19:01:11,1.0\n", "a row has another number of fields"), std::string());
    const Expected<TimedAnnotations> header = read("header.csv", "onset,duration,description\n");
    MNE_VERIFY(header.has_value() && header->empty() && !header->orig_time);
    MNE_COMPARE(refused("duration.csv", "onset,duration,description\n2002-12-03 19:01:11,long,a\n", "the duration 'long' is no number"), std::string());
    MNE_COMPARE(refused("numbers.csv", "onset,duration,description\n1.0,1.0,a\nlater,1.0,b\n", "the onset 'later' is no number like the first"), std::string());
    // Dates: too short, not digits, other separators, no such day or hour, a point without digits, offsets without
    // colon, text after them
    for (const std::string date : {"2002-12-03 19:01", "2002-12-0x 19:01:11", "2002/12/03 19:01:11", "2002-02-30 19:01:11", "2002-12-03 24:01:11", "2002-12-03 19:01:11.",
                                   "2002-12-03 19:01:11+0100", "2002-12-03 19:01:11+01:0", "2002-12-03 19:01:11 UTC"}) {
        MNE_COMPARE(refused("dates.csv", std::format("onset,duration,description\n2002-12-03 19:01:11,1.0,a\n{},1.0,b\n", date), std::format("the onset '{}' is no date", date)), std::string());
    }

    // JSON files of MNE-CPP
    MNE_COMPARE(refused("orig.json", R"({"orig_time": "yesterday", "annotations": []})", "orig_time 'yesterday' is no date"), std::string());
}

//=============================================================================================================

void TestIoAnnotationsPython::refusesTextThatTextFilesCannotHold()
{
    // An MNE text file has no quoting: a comma, '#' or line break in a field would change the columns or end the line
    const std::filesystem::path path = m_tempDir.file_path("unwritable.txt");
    const auto refused = [&](const TimedAnnotations& timed, const std::string& what) {
        const Expected<void> written = write_annotations(path, timed);
        return !written && written.error().code == ErrorCode::InvalidArgument && std::string_view(written.error().what()).find(what) != std::string_view::npos;
    };
    MNE_VERIFY(refused(timed_at({1.0}, {{{"a,b", std::int64_t{1}}}}), "the extras column 'a,b'"));
    TimedAnnotations named = timed_at({1.0});
    named[0].ch_names = {"EEG #1"};
    MNE_VERIFY(refused(named, "the channel name 'EEG #1'"));
    MNE_VERIFY(refused(timed_at({1.0}, {{{"note", std::string("two\nlines")}}}), "the extra 'two\nlines'"));
}

//=============================================================================================================

void TestIoAnnotationsPython::cleanupTestCase()
{
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestIoAnnotationsPython,
              MNE_TEST_DATA(readsWhatMnePythonWrites),
              MNE_TEST_DATA(writesWhatMnePythonWrites),
              MNE_TEST_DATA(writesTheAnnotationBlockOfMnePython),
              MNE_TEST_DATA(rawFilesKeepTheirAnnotations),
              MNE_TEST(writesExtrasAsJsonDumps),
              MNE_TEST(writesCsvAsPandas),
              MNE_TEST(readsZonedCsvDates),
              MNE_TEST(refusesMalformedFiles),
              MNE_TEST(refusesTextThatTextFilesCannotHold))
