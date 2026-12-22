//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_anonymize_core.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Qt-free core of MNE Anonymize: options and dates, the fields before and after against reference
 *           values generated with MNE-Python 1.13, which wrote phi_raw.fif and test_mne_anonymize/data/
 *           anonymize_oracle.json (make_anonymize_oracle.py), anonymize_stream()
 *           in memory equal to the file written, the session (open, select, close, options, output, write over the
 *           input, log, session document), the anonymize.* commands through a CommandRegistry, and a session whose
 *           files live in memory only, as in a browser (D51).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <anonymize_commands.h>
#include <anonymize_fields.h>
#include <anonymize_file_access.h>
#include <anonymize_options.h>
#include <anonymize_session.h>
#include <fiffanonymizer.h>

#include <mne/base/byte_stream.h>
#include <mne/base/json.h>
#include <mne/base/sha256.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/command_registry.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

int g_failures = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): counted by CHECK

#define CHECK(condition)                                                                       \
    do {                                                                                       \
        if (!(condition)) {                                                                    \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #condition); \
            ++g_failures;                                                                      \
        }                                                                                      \
    } while (false)

std::filesystem::path phi_file()
{
    return std::filesystem::path(ANONYMIZE_DATA_DIR) / "phi_raw.fif";
}

std::filesystem::path sample_file()
{
    return resource_path("data") / "mne-cpp-test-data" / "MEG" / "sample" / "sample_audvis_trunc_raw.fif";
}

std::vector<std::byte> read_bytes(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    const std::vector<char> chars((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::byte> bytes(chars.size());
    std::ranges::transform(chars, bytes.begin(), [](char c) { return static_cast<std::byte>(c); });
    return bytes;
}

const AnonymizeField* field_of(const std::vector<AnonymizeField>& fields, const std::string& id)
{
    const auto found = std::ranges::find(fields, id, &AnonymizeField::id);
    return found == fields.end() ? nullptr : &*found;
}

bool field_is(const std::vector<AnonymizeField>& fields, const std::string& id, const std::string& before, const std::string& after)
{
    const AnonymizeField* found = field_of(fields, id);
    if (found == nullptr || found->before != before || found->after != after) {
        std::fprintf(stderr, "  %s: '%s' -> '%s', expected '%s' -> '%s'\n", id.c_str(), found ? found->before.c_str() : "(none)", found ? found->after.c_str() : "(none)",
                     before.c_str(), after.c_str());
        return false;
    }
    return true;
}

/** Writes into a buffer of a MemoryFileAccess when it is closed. */
class StoredStream : public MemoryByteStream
{
public:
    explicit StoredStream(std::vector<std::byte>& target)
    : m_target(target)
    {
    }

    void close() override
    {
        m_target = data();
    }

private:
    std::vector<std::byte>& m_target;
};

/** Writes the tags of a small FIFF file, big-endian, each followed by the next. */
class FiffBytes
{
public:
    FiffBytes& tag(std::int32_t kind, std::int32_t type, const std::vector<std::byte>& payload)
    {
        for (const std::int32_t value : {kind, type, static_cast<std::int32_t>(payload.size()), 0}) {
            put(value);
        }
        m_bytes.insert(m_bytes.end(), payload.begin(), payload.end());
        return *this;
    }

    FiffBytes& integer(std::int32_t kind, std::int32_t value, std::int32_t type = FIFFT_INT)
    {
        return tag(kind, type, ints({value}));
    }

    FiffBytes& noDate()
    {
        return tag(FIFF_MEAS_DATE, FIFFT_INT, ints({0, 2147483647}));
    }

    FiffBytes& text(std::int32_t kind, const std::string& value)
    {
        std::vector<std::byte> payload(value.size());
        std::ranges::transform(value, payload.begin(), [](char c) { return static_cast<std::byte>(c); });
        return tag(kind, FIFFT_STRING, payload);
    }

    FiffBytes& id(std::int32_t kind, std::int32_t secs, std::int32_t usecs)
    {
        return tag(kind, FIFFT_ID_STRUCT, ints({0x10003, 0x12345678, 0x0ABCDEF0, secs, usecs}));
    }

    FiffBytes& start(std::int32_t block)
    {
        return integer(FIFF_BLOCK_START, block);
    }

    FiffBytes& end(std::int32_t block)
    {
        return integer(FIFF_BLOCK_END, block);
    }

    const std::vector<std::byte>& bytes() const
    {
        return m_bytes;
    }

private:
    static std::vector<std::byte> ints(std::initializer_list<std::int32_t> values)
    {
        std::vector<std::byte> payload;
        for (const std::int32_t value : values) {
            for (int shift = 24; shift >= 0; shift -= 8) {
                payload.push_back(static_cast<std::byte>((static_cast<std::uint32_t>(value) >> shift) & 0xFF));
            }
        }
        return payload;
    }

    void put(std::int32_t value)
    {
        const std::vector<std::byte> payload = ints({value});
        m_bytes.insert(m_bytes.end(), payload.begin(), payload.end());
    }

    std::vector<std::byte> m_bytes;
};

/** @return What anonymizing @p bytes with @p options reports, and the bytes written into @p written. */
AnonymizeReport anonymize_bytes(const std::vector<std::byte>& bytes, const AnonymizeOptions& options, std::vector<std::byte>* written = nullptr)
{
    std::vector<std::byte> sink;
    AnonymizeReport report = anonymize_stream(std::make_unique<MemoryByteStream>(bytes), std::make_unique<StoredStream>(written != nullptr ? *written : sink), options, "synthetic.fif");
    return report;
}

/** Files in memory only, as a browser keeps them: what the user picked and what MNE Anonymize wrote. */
class MemoryFileAccess : public AnonymizeFileAccess
{
public:
    std::map<std::string, std::vector<std::byte>> files; /**< The files by name. */

    std::unique_ptr<ByteStream> open_read(const std::string& file) override
    {
        const auto found = files.find(file);
        return found == files.end() ? nullptr : std::make_unique<MemoryByteStream>(found->second);
    }

    std::unique_ptr<ByteStream> open_write(const std::string& file) override
    {
        return std::make_unique<StoredStream>(files[file]);
    }

    std::optional<std::uint64_t> size(const std::string& file) const override
    {
        const auto found = files.find(file);
        return found == files.end() ? std::nullopt : std::optional<std::uint64_t>(found->second.size());
    }

    bool replace(const std::string& from, const std::string& to) override
    {
        const auto found = files.find(from);
        if (found == files.end()) {
            return false;
        }
        std::vector<std::byte> bytes = found->second;
        files.erase(found);
        files[to] = std::move(bytes);
        return true;
    }

    bool remove(const std::string& file) override
    {
        return files.erase(file) > 0;
    }

    bool make_folder(const std::string& /*folder*/) override
    {
        return true;
    }

    std::string canonical(const std::string& file) const override
    {
        return file;
    }
};

void test_options()
{
    using std::chrono::day;
    using std::chrono::month;
    using std::chrono::year;
    CHECK(parse_anonymize_date("2001-04-05") == (year{2001} / month{4} / day{5}));
    CHECK(parse_anonymize_date("05042001") == (year{2001} / month{4} / day{5}));
    CHECK(!parse_anonymize_date("31022001").ok());
    CHECK(!parse_anonymize_date("tomorrow").ok());
    CHECK(anonymize_date_text(parse_anonymize_date("31022001")) == "2001-02-31");
    CHECK(anonymize_date_text(parse_anonymize_date("garbage")) == "0000-00-00");

    AnonymizeOptions options;
    CHECK(options.errors().empty());
    CHECK(!options.apply(JSONObject{{"unknown", 1}}));
    CHECK(options.apply(JSONObject{{"keep_sex", true}, {"measurement_date", "31022001"}, {"his_id", "X-1"}}));
    CHECK(options.keep_sex && !options.keep_hand && options.his_id == "X-1");
    // A day that does not exist, or one a FIFF file cannot hold, is refused (AZ-013)
    CHECK(options.errors().size() == 1 && options.errors().front().find("31022001") != std::string::npos);
    options.measurement_date = "1850-01-01";
    CHECK(options.errors().size() == 1 && options.errors().front().find("1901-12-14") != std::string::npos);
    options.measurement_date = "2038-01-19";
    CHECK(options.errors().empty());
    options.measurement_date = "garbage";
    options.shift_measurement_date = true;
    CHECK(options.errors().empty());
    options.measurement_date_offset = 60000;
    CHECK(options.errors().size() == 1);
    options.measurement_date_offset = 35;
    options.source_space_subject = "a/b";
    CHECK(options.errors().size() == 1);
    options.source_space_subject = "sub-01";
    AnonymizeOptions again;
    again.apply(options.to_json());
    CHECK(again == options);
    CHECK(AnonymizeOptions::schema().size() == options.to_json().size());

    MNEANONYMIZE::FiffAnonymizer anonymizer;
    // MNE-Python's defaults: everything replaced, the hospital ID 0, the measurement date 2000-01-01
    CHECK(!anonymizer.getKeepHisId() && !anonymizer.getKeepSex() && !anonymizer.getKeepHand() && !anonymizer.getKeepMNEEnvironment());
    CHECK(anonymizer.getSubjectHisID() == "0" && anonymizer.getMeasurementDate() == (year{2000} / month{1} / day{1}) && anonymizer.getSourceSpaceSubject().empty());
    options.configure(anonymizer);
    CHECK(anonymizer.getKeepSex() && !anonymizer.getKeepHand() && anonymizer.getUseMeasurementDayOffset() && anonymizer.getMeasurementDayOffset() == 35);
    CHECK(anonymizer.getSubjectHisID() == "X-1" && anonymizer.getSourceSpaceSubject() == "sub-01");

    AnonymizeOutput output;
    CHECK(output.apply(JSONObject{{"mode", "folder"}}).error().find("folder") != std::string::npos);
    CHECK(!output.apply(JSONObject{{"mode", "sideways"}}));
    CHECK(!output.apply(JSONObject{{"suffix", ""}}));
    CHECK(!output.apply(JSONObject{{"suffix", "a/b"}}));
    CHECK(output.apply(JSONObject{{"mode", "overwrite"}, {"suffix", ""}}).has_value());
    CHECK(AnonymizeOutput::mode_name(output.mode) == "overwrite" && output.to_json()["suffix"].to_std_string().empty());
    CHECK(anonymize_output_name("/a/b/sample_audvis_raw.fif", "_anonymized") == utf8_from_path(std::filesystem::path("/a/b") / "sample_audvis_raw_anonymized.fif"));
    CHECK(anonymize_output_name("/a/b/x.y.fif", "_a") == utf8_from_path(std::filesystem::path("/a/b") / "x_a.y.fif"));
    CHECK(anonymize_output_name("noext", "_a") == "noext_a");
}

void test_fields()
{
    // The fields of a group follow each other, so that the window shows each group under one heading
    const std::vector<AnonymizeField>& catalogue = anonymize_field_catalogue();
    for (std::size_t k = 1; k < catalogue.size(); ++k) {
        const bool continues = catalogue[k].group == catalogue[k - 1].group;
        CHECK(continues || std::ranges::none_of(catalogue.begin(), catalogue.begin() + static_cast<std::ptrdiff_t>(k), [&](const AnonymizeField& f) { return f.group == catalogue[k].group; }));
    }

    // The personal information MNE-Python wrote into phi_raw.fif (anonymize_oracle.json "input"), as read and as written
    AnonymizeOptions options;
    AnonymizeReport report = anonymize_stream(FileByteStream::open(phi_file(), FileByteStream::Mode::Read), nullptr, options, "phi_raw.fif");
    CHECK(report.ok);
    // MNE-Python writes FIFF 1.4, which is read without a warning
    CHECK(report.fiff_version == 1.4 && !report.mri);
    CHECK(std::ranges::none_of(report.log, [](const AnonymizeLogEntry& entry) { return entry.severity != "info"; }));
    const std::vector<AnonymizeField>& fields = report.fields;
    // MNE-Python's anonymize_info (anonymize_oracle.json "default"): the measurement date at 2000-01-01 00:00:00 UTC,
    // whatever the time zone (AZ-001), every other date shifted by the same span (AZ-009)
    CHECK(field_is(fields, "measurement.date", "2021-03-04 05:06:07 UTC", "2000-01-01 00:00:00 UTC"));
    CHECK(field_is(fields, "measurement.other_dates", "2021-03-04 04:00:00 UTC", "1999-12-31 22:53:52 UTC"));
    CHECK(field_is(fields, "measurement.experimenter", "Dr. Alice Example", "mne_anonymize"));
    CHECK(field_is(fields, "measurement.description", "Session of Jane Q. Doe", "Anonymized using a time shift to preserve age at acquisition"));
    CHECK(field_is(fields, "measurement.utc_offset", "+01:00", "removed"));
    CHECK(field_is(fields, "subject.first_name", "Jane", "mne_anonymize"));
    CHECK(field_is(fields, "subject.middle_name", "Quinn", "mne_anonymize"));
    CHECK(field_is(fields, "subject.last_name", "Doe", "mne_anonymize"));
    CHECK(field_is(fields, "subject.his_id", "HIS-12345", "0"));
    CHECK(field_is(fields, "subject.id", "7", "0"));
    // Julian day 2446224 is 7 June 1985; shifted by the 7733 whole days of the span, so the age stays 35.7 years
    CHECK(field_is(fields, "subject.birthday", "1985-06-07", "1964-04-05"));
    // Cleared by default, as MNE-Python (AZ-003): the handedness is removed, there is no value for unknown
    CHECK(field_is(fields, "subject.sex", "female", "unknown"));
    CHECK(field_is(fields, "subject.hand", "left", "removed"));
    CHECK(field_is(fields, "subject.weight", "61.5", "0"));
    CHECK(field_is(fields, "subject.height", "172", "0"));
    CHECK(field_is(fields, "project.id", "42", "0"));
    CHECK(field_is(fields, "project.name", "Secret project", "mne_anonymize"));
    CHECK(field_is(fields, "device.serial", "SN-0815", "mne_anonymize"));
    CHECK(field_is(fields, "device.site", "Example Hospital", "mne_anonymize"));
    CHECK(field_is(fields, "device.helium_guid", "0123-abcd", "mne_anonymize"));
    // MNE-Python's placeholder of the file ID stays a placeholder (AZ-016)
    const AnonymizeField* idTime = field_of(fields, "file.id_time");
    CHECK(idTime != nullptr && idTime->changed < idTime->count && idTime->after == "1999-12-31 23:00:00 UTC");
    const AnonymizeField* mac = field_of(fields, "file.mac");
    CHECK(mac != nullptr && mac->count >= 2 && mac->changed >= 1);
    std::printf("phi_raw.fif: %d of %zu fields change\n", report.changed(), fields.size());
    for (const AnonymizeField& field : fields) {
        std::printf("  %-28s %-34s -> %s%s\n", field.id.c_str(), field.before.c_str(), field.after.c_str(), field.changed > 0 ? "" : "  (kept)");
    }
    // The order of the catalogue
    CHECK(fields.front().id == "file.mac");
    CHECK(fields.size() == report.to_json()["fields"].to_array().size());

    // MNE-Python's daysback and keep_his
    options.shift_measurement_date = true;
    options.measurement_date_offset = 35;
    options.keep_his_id = true;
    options.keep_sex = true;
    options.keep_hand = true;
    report = anonymize_stream(FileByteStream::open(phi_file(), FileByteStream::Mode::Read), nullptr, options, "phi_raw.fif");
    CHECK(report.ok);
    CHECK(field_is(report.fields, "measurement.date", "2021-03-04 05:06:07 UTC", "2021-01-28 05:06:07 UTC"));
    // anonymize_oracle.json "daysback": Julian day 2446189
    CHECK(field_is(report.fields, "subject.birthday", "1985-06-07", "1985-05-03"));
    CHECK(field_is(report.fields, "subject.his_id", "HIS-12345", "HIS-12345"));
    CHECK(field_is(report.fields, "subject.sex", "female", "female"));
    CHECK(field_is(report.fields, "subject.hand", "left", "left"));
    CHECK(field_is(report.fields, "subject.weight", "61.5", "0"));
    // The helium info's date moves with the measurement
    CHECK(field_is(report.fields, "measurement.other_dates", "2021-03-04 04:00:00 UTC", "2021-01-28 04:00:00 UTC"));
    // Another day: every date moves with the measurement date
    options = AnonymizeOptions{};
    options.measurement_date = "2010-05-06";
    options.his_id = "SUBJ-01";
    report = anonymize_stream(FileByteStream::open(phi_file(), FileByteStream::Mode::Read), nullptr, options, "phi_raw.fif");
    CHECK(field_is(report.fields, "measurement.date", "2021-03-04 05:06:07 UTC", "2010-05-06 00:00:00 UTC"));
    CHECK(field_is(report.fields, "measurement.other_dates", "2021-03-04 04:00:00 UTC", "2010-05-05 22:53:52 UTC"));
    CHECK(field_is(report.fields, "subject.his_id", "HIS-12345", "SUBJ-01"));
    // A shift that leaves the dates of FIFF writes nothing
    options = AnonymizeOptions{};
    options.shift_measurement_date = true;
    options.measurement_date_offset = -7000;
    report = anonymize_stream(FileByteStream::open(phi_file(), FileByteStream::Mode::Read), nullptr, options, "phi_raw.fif");
    CHECK(!report.ok && report.bytes == 0);

    // A file that is no FIFF file is refused, not crashed on
    const std::string text = "this is no FIFF file";
    std::vector<std::byte> bytes(text.size());
    std::ranges::transform(text, bytes.begin(), [](char c) { return static_cast<std::byte>(c); });
    report = anonymize_stream(std::make_unique<MemoryByteStream>(bytes), nullptr, AnonymizeOptions{}, "text.fif");
    CHECK(!report.ok);
    CHECK(std::ranges::any_of(report.log, [](const AnonymizeLogEntry& entry) { return entry.severity == "error"; }));
    // Nothing to read
    report = anonymize_stream(nullptr, nullptr, AnonymizeOptions{}, "missing.fif");
    CHECK(!report.ok);
}

void test_synthetic_files()
{
    // A measurement without a date, with a birthday: as MNE-Python, every date becomes the placeholder and the
    // birthday is removed, as no age can be kept (anonymize_info with meas_date None)
    FiffBytes undated;
    undated.id(FIFF_FILE_ID, 0, 2147483647).integer(FIFF_DIR_POINTER, -1).integer(FIFF_FREE_LIST, -1);
    undated.start(FIFFB_MEAS).id(FIFF_BLOCK_ID, 0, 2147483647).start(FIFFB_MEAS_INFO).start(FIFFB_SUBJECT);
    undated.integer(FIFF_SUBJ_BIRTH_DAY, 2446224, FIFFT_JULIAN).integer(FIFF_SUBJ_HAND, 2).text(FIFF_SUBJ_HIS_ID, "HIS-1");
    undated.end(FIFFB_SUBJECT).integer(FIFF_UTC_OFFSET, 0).end(FIFFB_MEAS_INFO).end(FIFFB_MEAS);
    AnonymizeReport report = anonymize_bytes(undated.bytes(), AnonymizeOptions{});
    CHECK(report.ok);
    CHECK(field_is(report.fields, "subject.birthday", "1985-06-07", "removed"));
    CHECK(field_is(report.fields, "subject.hand", "left", "removed"));
    CHECK(field_is(report.fields, "subject.his_id", "HIS-1", "0"));
    CHECK(field_is(report.fields, "file.id_time", "none", "none"));

    // An explicit FIFF date sentinel overrides a dated parent ID. It must not turn into the Unix epoch.
    const std::map<int, std::string> handedness{{0, "unknown"}, {1, "right"}, {3, "ambidextrous"}};
    for (const auto& [code, hand] : handedness) {
        FiffBytes placeholder;
        placeholder.id(FIFF_FILE_ID, 1100000000, 5).integer(FIFF_DIR_POINTER, -1).integer(FIFF_FREE_LIST, -1);
        placeholder.start(FIFFB_MEAS).start(FIFFB_MEAS_INFO).id(FIFF_PARENT_BLOCK_ID, 1100000000, 8).noDate();
        placeholder.start(FIFFB_SUBJECT).integer(FIFF_SUBJ_SEX, 1).integer(FIFF_SUBJ_HAND, code).end(FIFFB_SUBJECT);
        placeholder.end(FIFFB_MEAS_INFO).end(FIFFB_MEAS);
        const auto preview = anonymize_bytes(placeholder.bytes(), AnonymizeOptions{});
        CHECK(preview.ok);
        CHECK(field_is(preview.fields, "measurement.date", "none", "none"));
        CHECK(field_is(preview.fields, "subject.sex", "male", "unknown"));
        CHECK(field_is(preview.fields, "subject.hand", hand, "removed"));
    }

    // A source space as in a forward solution: the FreeSurfer subject stays unless a pseudonym is given (AZ-004),
    // the MNE environment and the files the solution was computed from are replaced (AZ-011); the MRI volume of the
    // source space belongs to the subject's anatomy and stays
    FiffBytes solution;
    solution.id(FIFF_FILE_ID, 1100000000, 5).integer(FIFF_DIR_POINTER, -1).integer(FIFF_FREE_LIST, -1);
    solution.start(FIFFB_MNE).start(FIFFB_MNE_ENV).text(FIFF_MNE_ENV_WORKING_DIR, "/home/jdoe/study").text(FIFF_MNE_ENV_COMMAND_LINE, "mne_forward_solution --meas jdoe_raw.fif");
    solution.end(FIFFB_MNE_ENV).start(FIFFB_MNE_PARENT_MEAS_FILE).text(FIFF_MNE_FILE_NAME, "/home/jdoe/jdoe_raw.fif").end(FIFFB_MNE_PARENT_MEAS_FILE);
    solution.start(FIFFB_MNE_SOURCE_SPACE).text(FIFF_SUBJ_HIS_ID, "sample").start(FIFFB_MNE_PARENT_MRI_FILE).text(FIFF_MNE_FILE_NAME, "/subjects/sample/mri/T1.mgz");
    solution.end(FIFFB_MNE_PARENT_MRI_FILE).end(FIFFB_MNE_SOURCE_SPACE).end(FIFFB_MNE);
    std::vector<std::byte> written;
    report = anonymize_bytes(solution.bytes(), AnonymizeOptions{}, &written);
    CHECK(report.ok);
    CHECK(field_is(report.fields, "source_space.subject", "sample", "sample"));
    CHECK(field_of(report.fields, "subject.his_id") == nullptr);
    CHECK(field_is(report.fields, "mne.working_dir", "/home/jdoe/study", "mne_anonymize"));
    CHECK(field_is(report.fields, "mne.command_line", "mne_forward_solution --meas jdoe_raw.fif", "mne_anonymize"));
    CHECK(field_is(report.fields, "mne.parent_files", "/home/jdoe/jdoe_raw.fif", "mne_anonymize"));
    CHECK(field_of(report.fields, "mne.parent_files")->count == 1);
    // Without a measurement there is no date to keep the others apart from: they become the placeholder
    CHECK(field_is(report.fields, "file.id_time", "2004-11-09 11:33:20 UTC", "none"));
    const std::string text(reinterpret_cast<const char*>(written.data()), written.size());
    CHECK(text.find("jdoe") == std::string::npos && text.find("T1.mgz") != std::string::npos);
    AnonymizeOptions options;
    options.source_space_subject = "sub-01";
    options.keep_mne_environment = true;
    report = anonymize_bytes(solution.bytes(), options);
    CHECK(field_is(report.fields, "source_space.subject", "sample", "sub-01"));
    CHECK(field_is(report.fields, "mne.working_dir", "/home/jdoe/study", "/home/jdoe/study"));

    // The parts of a split recording refer to each other by the names they are written with (AZ-002)
    FiffBytes part;
    part.id(FIFF_FILE_ID, 0, 2147483647).integer(FIFF_DIR_POINTER, -1).integer(FIFF_FREE_LIST, -1);
    part.start(FIFFB_REF).integer(FIFF_REF_ROLE, FIFFV_ROLE_NEXT_FILE).text(FIFF_REF_FILE_NAME, "jdoe_raw-1.fif").integer(FIFF_REF_FILE_NUM, 1).end(FIFFB_REF);
    MemoryByteStream partStream(part.bytes());
    const MNEANONYMIZE::FiffOutline outline = MNEANONYMIZE::read_fiff_outline(partStream);
    CHECK(outline.ok && !outline.measurement_info && outline.references.size() == 1);
    CHECK(outline.references.front().role == FIFFV_ROLE_NEXT_FILE && outline.references.front().file == "jdoe_raw-1.fif" && outline.references.front().number == 1);
    report = anonymize_bytes(part.bytes(), AnonymizeOptions{});
    CHECK(field_is(report.fields, "file.references", "jdoe_raw-1.fif", "jdoe_raw-1.fif"));
    CHECK(std::ranges::any_of(report.log, [](const AnonymizeLogEntry& entry) { return entry.severity == "warning" && entry.text.find("jdoe_raw-1.fif") != std::string::npos; }));
    // MNE-Python's Raw.save names the previous part with its folder: alone, the part keeps only the file name
    FiffBytes laterPart;
    laterPart.id(FIFF_FILE_ID, 0, 2147483647).integer(FIFF_DIR_POINTER, -1).integer(FIFF_FREE_LIST, -1);
    laterPart.start(FIFFB_REF).integer(FIFF_REF_ROLE, FIFFV_ROLE_PREV_FILE).text(FIFF_REF_FILE_NAME, "/home/jdoe/study/s_raw.fif").integer(FIFF_REF_FILE_NUM, 0).end(FIFFB_REF);
    std::vector<std::byte> writtenPart;
    report = anonymize_bytes(laterPart.bytes(), AnonymizeOptions{}, &writtenPart);
    CHECK(report.ok);
    CHECK(field_is(report.fields, "file.references", "/home/jdoe/study/s_raw.fif", "s_raw.fif"));
    const std::string partText(reinterpret_cast<const char*>(writtenPart.data()), writtenPart.size());
    CHECK(partText.find("jdoe") == std::string::npos && partText.find("s_raw.fif") != std::string::npos);

    // A tag list that loops is no FIFF file MNE Anonymize reads, nor one that ends within a tag
    // The directory pointer (at byte 36, after the file ID) names itself as the next tag
    std::vector<std::byte> looping = part.bytes();
    looping[51] = std::byte{36};
    report = anonymize_bytes(looping, AnonymizeOptions{});
    CHECK(!report.ok);
    std::vector<std::byte> truncated = part.bytes();
    truncated.resize(truncated.size() - 3);
    report = anonymize_bytes(truncated, AnonymizeOptions{});
    CHECK(!report.ok && report.bytes == 0);
}

void test_stream_equals_file(const TemporaryDirectory& dir)
{
    // Anonymized in memory, the bytes equal the file written and their SHA-256 the one reported
    AnonymizeOptions options;
    options.keep_sex = true;
    auto memory = std::make_unique<MemoryByteStream>();
    auto inMemory = std::make_unique<MemoryByteStream>(read_bytes(sample_file()));
    const AnonymizeReport report = anonymize_stream(std::move(inMemory), std::move(memory), options, "sample");
    CHECK(report.ok);
    CHECK(report.bytes > 0 && report.sha256.size() == 64);

    AnonymizeSession session;
    const std::filesystem::path out = dir.path() / "sample_brute.fif";
    const std::expected<std::vector<AnonymizeWritten>, CommandError> done = session.write(utf8_from_path(sample_file()), utf8_from_path(out), options, false);
    CHECK(done.has_value());
    const std::vector<std::byte> bytes = read_bytes(out);
    CHECK(report.bytes == bytes.size());
    CHECK(report.sha256 == to_hex(SHA256::hash(bytes)));
    CHECK(done && done->size() == 1 && done->front().report.sha256 == report.sha256);
    // The preview writes nothing and reports the same bytes
    const AnonymizeReport preview = anonymize_stream(FileByteStream::open(sample_file(), FileByteStream::Mode::Read), nullptr, options, "sample");
    CHECK(preview.sha256 == report.sha256 && preview.bytes == report.bytes);
}

void test_session(const TemporaryDirectory& dir)
{
    const std::filesystem::path copy = dir.path() / "phi_copy_raw.fif";
    std::filesystem::copy_file(phi_file(), copy, std::filesystem::copy_options::overwrite_existing);
    const std::filesystem::path text = dir.path() / "notes.fif";
    std::ofstream(text) << "no FIFF";

    AnonymizeSession session;
    std::vector<AnonymizeSession::Change> changes;
    const int listener = session.add_listener([&changes](AnonymizeSession::Change change) { changes.push_back(change); });
    CHECK(session.open({utf8_from_path(dir.path() / "missing.fif")}).error().code == "invalid_params");
    CHECK(session.open({utf8_from_path(text)}).error().code == "failed");
    CHECK(session.files().empty());
    const auto opened = session.open({utf8_from_path(copy), utf8_from_path(sample_file())});
    CHECK(opened && opened->size() == 2);
    CHECK(session.files().size() == 2 && session.selected() == "2");
    // Opening again keeps the file
    CHECK(session.open({utf8_from_path(copy)}).value().front() == "1" && session.files().size() == 2);
    CHECK(session.select("1") && session.selected() == "1" && !session.select("9"));
    CHECK(session.file(session.files().front().path) != nullptr);
    CHECK(session.files().front().state() == "ready");
    const int byDefault = session.files().front().preview.changed();

    // The previews follow the options
    AnonymizeOptions options;
    options.keep_sex = true;
    options.keep_hand = true;
    session.set_options(options);
    CHECK(session.files().front().preview.changed() == byDefault - 2);
    // Nothing is written with a measurement date that names no day (AZ-013)
    options.measurement_date = "31022001";
    session.set_options(options);
    CHECK(std::ranges::any_of(session.log(), [](const AnonymizeLogEntry& entry) { return entry.severity == "error" && entry.text.find("31022001") != std::string::npos; }));
    CHECK(session.write(session.files().front().path, utf8_from_path(dir.path() / "never.fif"), options, false).error().code == "invalid_params");
    CHECK(!std::filesystem::exists(dir.path() / "never.fif"));
    session.set_options(AnonymizeOptions{});

    // Where it writes
    const std::string input = session.files().front().path;
    CHECK(session.output_of(input) == anonymize_output_name(input, "_anonymized"));
    AnonymizeOutput output;
    CHECK(output.apply(JSONObject{{"mode", "folder"}, {"folder", utf8_from_path(dir.path() / "out")}, {"suffix", ""}}).has_value());
    session.set_output(output);
    CHECK(session.output_of(input) == utf8_from_path(dir.path() / "out" / "phi_copy_raw.fif"));
    // The folder is made when the first file goes there
    CHECK(session.write(input, {}, AnonymizeOptions{}, false).has_value());
    CHECK(std::filesystem::exists(dir.path() / "out" / "phi_copy_raw.fif"));

    // Over the input only when asked, and then completely
    CHECK(session.write(input, input, AnonymizeOptions{}, false).error().code == "invalid_params");
    const std::vector<std::byte> original = read_bytes(copy);
    const std::expected<std::vector<AnonymizeWritten>, CommandError> over = session.write(input, input, AnonymizeOptions{}, true);
    CHECK(over.has_value());
    CHECK(read_bytes(copy) != original && !std::filesystem::exists(path_from_utf8(input + ".mne_anonymize.part")));
    CHECK(session.files().front().state() == "written" && session.files().front().output == input);
    // A second anonymization finds the names already replaced
    const AnonymizeReport again = anonymize_stream(FileByteStream::open(copy, FileByteStream::Mode::Read), nullptr, AnonymizeOptions{}, "again");
    CHECK(again.ok && field_is(again.fields, "subject.last_name", "mne_anonymize", "mne_anonymize"));
    CHECK(session.write(utf8_from_path(dir.path() / "missing.fif"), {}, AnonymizeOptions{}, false).error().code == "invalid_params");
    CHECK(session.write(input, utf8_from_path(dir.path() / "no" / "such" / "folder" / "x.fif"), AnonymizeOptions{}, false).error().code == "failed");

    // The session document
    const JSONObject section = session.to_json();
    AnonymizeSession restored;
    CHECK(restored.from_json(section).empty());
    CHECK(restored.files().size() == 2 && restored.output() == session.output());
    JSONObject broken = section;
    broken.insert("files", JSONArray{"nowhere.fif"});
    CHECK(restored.from_json(broken).size() == 1);

    CHECK(session.close("1") && session.files().size() == 1 && session.selected() == "2");
    CHECK(!session.close("1"));
    CHECK(session.close({}) && session.files().empty() && session.selected().empty());
    session.clear_log();
    CHECK(session.log().empty());
    session.remove_listener(listener);
    CHECK(!changes.empty());
}

void test_numbered_parts()
{
    auto memory = std::make_shared<MemoryFileAccess>();
    FiffBytes first;
    first.id(FIFF_FILE_ID, 0, 2147483647).integer(FIFF_DIR_POINTER, -1).integer(FIFF_FREE_LIST, -1);
    first.start(FIFFB_REF).integer(FIFF_REF_ROLE, FIFFV_ROLE_NEXT_FILE).integer(FIFF_REF_FILE_NUM, 1).end(FIFFB_REF);
    FiffBytes second;
    second.id(FIFF_FILE_ID, 0, 2147483647).integer(FIFF_DIR_POINTER, -1).integer(FIFF_FREE_LIST, -1);
    second.start(FIFFB_REF).integer(FIFF_REF_ROLE, FIFFV_ROLE_PREV_FILE).integer(FIFF_REF_FILE_NUM, 0).end(FIFFB_REF);
    second.start(FIFFB_REF).integer(FIFF_REF_ROLE, FIFFV_ROLE_NEXT_FILE).end(FIFFB_REF);
    memory->files["study-run.fif"] = first.bytes();
    memory->files["study-run-1.fif"] = second.bytes();
    const std::vector<std::string> parts{"study-run.fif", "study-run-1.fif"};
    CHECK(anonymize_split_parts(*memory, parts.front()) == parts);
    CHECK(anonymize_split_parts(*memory, parts.back()) == parts);
    AnonymizeSession session(memory);
    CHECK(session.output_of(parts.back()) == "study-run_anonymized-1.fif");
    const auto collision = session.write(parts.front(), parts.back(), AnonymizeOptions{}, true);
    CHECK(!collision && collision.error().code == "invalid_params");
    CHECK(memory->files.size() == 2 && memory->files.at(parts.front()) == first.bytes() && memory->files.at(parts.back()) == second.bytes());
}

void test_split_recording(const TemporaryDirectory& dir)
{
    // A recording split into two parts that name each other, as MNE-Python's Raw.save writes them (AZ-002)
    const std::filesystem::path folder = dir.path() / "split";
    std::filesystem::create_directories(folder);
    FiffBytes first;
    first.id(FIFF_FILE_ID, 0, 2147483647).integer(FIFF_DIR_POINTER, -1).integer(FIFF_FREE_LIST, -1);
    first.start(FIFFB_MEAS).start(FIFFB_MEAS_INFO).integer(FIFF_MEAS_DATE, 1100000000).text(FIFF_EXPERIMENTER, "Dr. Who").end(FIFFB_MEAS_INFO);
    first.start(FIFFB_REF).integer(FIFF_REF_ROLE, FIFFV_ROLE_NEXT_FILE).text(FIFF_REF_FILE_NAME, "jdoe_raw-1.fif").integer(FIFF_REF_FILE_NUM, 1).end(FIFFB_REF).end(FIFFB_MEAS);
    FiffBytes second;
    second.id(FIFF_FILE_ID, 0, 2147483647).integer(FIFF_DIR_POINTER, -1).integer(FIFF_FREE_LIST, -1);
    second.start(FIFFB_MEAS).start(FIFFB_MEAS_INFO).integer(FIFF_MEAS_DATE, 1100000000).end(FIFFB_MEAS_INFO);
    second.start(FIFFB_REF).integer(FIFF_REF_ROLE, FIFFV_ROLE_PREV_FILE).text(FIFF_REF_FILE_NAME, "jdoe_raw.fif").integer(FIFF_REF_FILE_NUM, 0).end(FIFFB_REF).end(FIFFB_MEAS);
    const auto store = [](const std::filesystem::path& path, const std::vector<std::byte>& bytes) {
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    };
    store(folder / "jdoe_raw.fif", first.bytes());
    store(folder / "jdoe_raw-1.fif", second.bytes());
    const std::string firstPart = utf8_from_path(folder / "jdoe_raw.fif");
    const std::string secondPart = utf8_from_path(folder / "jdoe_raw-1.fif");

    AnonymizeSession session;
    const std::shared_ptr<AnonymizeFileAccess> access = native_file_access();
    CHECK((anonymize_split_parts(*access, secondPart) == std::vector<std::string>{access->canonical(firstPart), access->canonical(secondPart)}));
    CHECK(anonymize_split_part_name("/a/out_raw.fif", 2) == utf8_from_path(std::filesystem::path("/a") / "out_raw-2.fif"));
    // Written from its second part: both parts, named after the output of the first
    const std::expected<std::vector<AnonymizeWritten>, CommandError> written = session.write(secondPart, {}, AnonymizeOptions{}, false);
    CHECK(written && written->size() == 2);
    const std::filesystem::path out0 = folder / "jdoe_raw_anonymized.fif";
    const std::filesystem::path out1 = folder / "jdoe_raw_anonymized-1.fif";
    CHECK(written && written->back().output == access->canonical(utf8_from_path(out1)));
    // Each refers to the other by its new name: the originals are not needed to read them
    MemoryByteStream bytes0(read_bytes(out0));
    MemoryByteStream bytes1(read_bytes(out1));
    const MNEANONYMIZE::FiffOutline outline0 = MNEANONYMIZE::read_fiff_outline(bytes0);
    const MNEANONYMIZE::FiffOutline outline1 = MNEANONYMIZE::read_fiff_outline(bytes1);
    CHECK(outline0.references.size() == 1 && outline0.references.front().file == "jdoe_raw_anonymized-1.fif");
    CHECK(outline1.references.size() == 1 && outline1.references.front().file == "jdoe_raw_anonymized.fif");
    // The same dates in both parts
    CHECK(outline0.measurement_date == outline1.measurement_date && outline0.measurement_date == std::optional<std::int64_t>{946684800LL * 1'000'000});
    // The preview names the parts as they are written
    CHECK(session.open({secondPart}).has_value());
    CHECK(field_is(session.files().front().preview.fields, "file.references", "jdoe_raw.fif", "jdoe_raw_anonymized.fif"));
    // and says where the part goes, named after the first part's output, also after the output changes
    CHECK(session.output_of(secondPart) == access->canonical(utf8_from_path(out1)));
    AnonymizeOutput suffixed = session.output();
    suffixed.suffix = "_anon";
    session.set_output(suffixed);
    CHECK(session.output_of(secondPart) == access->canonical(utf8_from_path(folder / "jdoe_raw_anon-1.fif")));
    CHECK(field_is(session.files().front().preview.fields, "file.references", "jdoe_raw.fif", "jdoe_raw_anon.fif"));
    session.set_output(AnonymizeOutput{});
    // An output given for a later part is refused; one for the first names the others
    CHECK(session.write(secondPart, utf8_from_path(folder / "x.fif"), AnonymizeOptions{}, false).error().code == "invalid_params");
    const std::expected<std::vector<AnonymizeWritten>, CommandError> named = session.write(firstPart, utf8_from_path(folder / "anon_raw.fif"), AnonymizeOptions{}, false);
    CHECK(named && named->size() == 2 && std::filesystem::exists(folder / "anon_raw-1.fif"));
    // Over the inputs each part replaces itself and keeps the names
    CHECK(session.write(firstPart, firstPart, AnonymizeOptions{}, false).error().code == "invalid_params");
    CHECK(session.write(firstPart, firstPart, AnonymizeOptions{}, true).has_value());
    MemoryByteStream replaced(read_bytes(folder / "jdoe_raw.fif"));
    CHECK(MNEANONYMIZE::read_fiff_outline(replaced).references.front().file == "jdoe_raw-1.fif");
}

void test_commands(const TemporaryDirectory& dir)
{
    AnonymizeSession session;
    CommandRegistry registry;
    CHECK(add_anonymize_commands(registry, session).has_value());
    CHECK(registry.list("anonymize.").size() == 10);
    // Every command describes its parameters and effects
    for (const CommandEntry& entry : registry.list("anonymize.")) {
        CHECK(!entry.label.empty() && !entry.description.empty() && !entry.params.empty());
    }
    CHECK(registry.find("anonymize.run")->effects == EffectWriteFile);
    CHECK(registry.find("anonymize.fields")->effects == EffectObserve);

    CHECK(registry.invoke("anonymize.open").error().code == "invalid_params");
    CHECK(registry.invoke("anonymize.close").error().code == "disabled");
    CHECK(registry.invoke("anonymize.fields").error().code == "invalid_params");
    CHECK(registry.invoke("anonymize.run").error().code == "invalid_params");
    const CommandOutcome opened = registry.invoke("anonymize.open", JSONObject{{"file", utf8_from_path(phi_file())}, {"files", JSONArray{utf8_from_path(sample_file())}}});
    CHECK(opened && (*opened)["opened"].to_array().size() == 2);
    CHECK(registry.invoke("anonymize.select", JSONObject{{"id", "1"}}).has_value());
    CHECK(registry.invoke("anonymize.select", JSONObject{{"id", "7"}}).error().code == "invalid_params");
    const CommandOutcome fields = registry.invoke("anonymize.fields");
    const std::int64_t byDefault = fields ? (*fields)["report"]["changed"].to_integer() : 0;
    CHECK(byDefault > 10);
    const CommandOutcome options = registry.invoke("anonymize.options", JSONObject{{"keep_sex", true}, {"keep_hand", true}});
    CHECK(options && (*options)["options"]["keep_sex"].to_bool());
    CHECK(registry.invoke("anonymize.fields", JSONObject{{"id", "1"}}).value()["report"]["changed"].to_integer() == byDefault - 2);
    CHECK(registry.invoke("anonymize.options").value()["options"]["keep_hand"].to_bool());
    // Options that are wrong change nothing (AZ-013)
    CHECK(registry.invoke("anonymize.options", JSONObject{{"measurement_date", "2000-13-45"}}).error().code == "invalid_params");
    CHECK(registry.invoke("anonymize.options", JSONObject{{"measurement_date", "garbage"}}).error().code == "invalid_params");
    CHECK(registry.invoke("anonymize.options").value()["options"]["measurement_date"].to_std_string() == "2000-01-01");
    CHECK(registry.invoke("anonymize.run", JSONObject{{"measurement_date", "31022000"}}).error().code == "invalid_params");
    CHECK(registry.invoke("anonymize.output", JSONObject{{"mode", "folder"}}).error().code == "invalid_params");
    CHECK(registry.invoke("anonymize.output", JSONObject{{"mode", "folder"}, {"folder", utf8_from_path(dir.path())}}).has_value());
    CHECK(registry.invoke("anonymize.run", JSONObject{{"output", "x.fif"}}).error().code == "invalid_params");
    const CommandOutcome run = registry.invoke("anonymize.run");
    CHECK(run && (*run)["written"].to_array().size() == 2);
    CHECK(std::filesystem::exists(dir.path() / "phi_raw_anonymized.fif") && std::filesystem::exists(dir.path() / "sample_audvis_trunc_raw_anonymized.fif"));
    // Options given to anonymize.run apply to that run only
    const std::filesystem::path single = dir.path() / "single.fif";
    const CommandOutcome one = registry.invoke("anonymize.run", JSONObject{{"file", utf8_from_path(phi_file())}, {"output", utf8_from_path(single)}, {"keep_sex", false}, {"keep_hand", false}});
    CHECK(one && (*one)["written"][0]["changed"].to_integer() == byDefault);
    CHECK(registry.invoke("anonymize.status").value()["options"]["keep_sex"].to_bool());
    CHECK(registry.invoke("anonymize.files").value()["files"][0]["state"].to_std_string() == "written");
    CHECK(registry.invoke("anonymize.log").value()["log"].to_array().size() >= 4);
    CHECK(registry.invoke("anonymize.close", JSONObject{{"id", "5"}}).error().code == "invalid_params");
    CHECK(registry.invoke("anonymize.close").has_value() && session.files().empty());
}

void test_memory_files()
{
    // A failed replacement must leave only the original, not a partial copy beside it.
    struct RefuseReplacement final : MemoryFileAccess
    {
        bool replace(const std::string&, const std::string&) override
        {
            return false;
        }
    };
    auto blocked = std::make_shared<RefuseReplacement>();
    blocked->files["original.fif"] = read_bytes(phi_file());
    const auto original = blocked->files;
    AnonymizeSession protectedSession(blocked);
    CHECK(!protectedSession.write("original.fif", "original.fif", AnonymizeOptions{}, true));
    CHECK(blocked->files == original);

    // The files a browser picked, anonymized without touching a disk (D51)
    auto memory = std::make_shared<MemoryFileAccess>();
    memory->files["picked/phi_raw.fif"] = read_bytes(phi_file());
    AnonymizeSession session(memory);
    CommandRegistry registry;
    CHECK(add_anonymize_commands(registry, session).has_value());
    CHECK(registry.invoke("anonymize.open", JSONObject{{"file", "picked/phi_raw.fif"}}).has_value());
    CHECK(registry.invoke("anonymize.run").has_value());
    const std::string name = anonymize_output_name("picked/phi_raw.fif", "_anonymized");
    CHECK(memory->files.contains(name));
    // The same bytes as anonymized from the disk
    const AnonymizeReport fromDisk = anonymize_stream(FileByteStream::open(phi_file(), FileByteStream::Mode::Read), nullptr, AnonymizeOptions{}, "phi");
    CHECK(memory->files.contains(name) && to_hex(SHA256::hash(memory->files[name])) == fromDisk.sha256);
    // Over the input in the store
    CHECK(registry.invoke("anonymize.run", JSONObject{{"file", "picked/phi_raw.fif"}, {"output", "picked/phi_raw.fif"}, {"overwrite", true}}).has_value());
    CHECK(to_hex(SHA256::hash(memory->files["picked/phi_raw.fif"])) == fromDisk.sha256);
    CHECK(memory->files.size() == 2);
}

} // namespace

//=============================================================================================================
// MAIN
//=============================================================================================================

int main()
{
    const TemporaryDirectory dir("test_anonymize_core");
    test_options();
    test_fields();
    test_synthetic_files();
    test_stream_equals_file(dir);
    test_session(dir);
    test_numbered_parts();
    test_split_recording(dir);
    test_commands(dir);
    test_memory_files();
    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_anonymize_core: all checks passed\n");
    return 0;
}
