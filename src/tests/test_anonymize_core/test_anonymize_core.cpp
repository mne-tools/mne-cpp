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
    CHECK(options.warnings().empty());
    CHECK(!options.apply(JSONObject{{"unknown", 1}}));
    CHECK(options.apply(JSONObject{{"brute", true}, {"measurement_date", "31022001"}, {"subject_birthday_offset", 12}, {"his_id", "X-1"}}));
    CHECK(options.brute && options.subject_birthday_offset == 12 && options.his_id == "X-1");
    CHECK(options.warnings().size() == 1);
    options.shift_measurement_date = true;
    CHECK(options.warnings().empty());
    AnonymizeOptions again;
    again.apply(options.to_json());
    CHECK(again == options);
    CHECK(AnonymizeOptions::schema().size() == options.to_json().size());

    MNEANONYMIZE::FiffAnonymizer anonymizer;
    options.configure(anonymizer);
    CHECK(anonymizer.getBruteMode() && anonymizer.getUseMeasurementDayOffset() && !anonymizer.getUseSubjectBirthdayOffset());
    CHECK(anonymizer.getSubjectBirthdayOffset() == 12 && anonymizer.getSubjectHisID() == "X-1");
    CHECK(anonymizer.getSubjectBirthday() == (year{2000} / month{1} / day{1}));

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
    // The personal information MNE-Python wrote into phi_raw.fif (anonymize_oracle.json "input"), as read and as written
    AnonymizeOptions options;
    AnonymizeReport report = anonymize_stream(FileByteStream::open(phi_file(), FileByteStream::Mode::Read), nullptr, options, "phi_raw.fif");
    CHECK(report.ok);
    // MNE-Python writes FIFF 1.4, which is read without a warning
    CHECK(report.fiff_version == 1.4 && !report.mri);
    CHECK(std::ranges::none_of(report.log, [](const AnonymizeLogEntry& entry) { return entry.severity != "info"; }));
    const std::vector<AnonymizeField>& fields = report.fields;
    CHECK(field_is(fields, "measurement.date", "2021-03-04 05:06:07 UTC", "2000-01-01 01:01:00 UTC"));
    CHECK(field_is(fields, "measurement.experimenter", "Dr. Alice Example", "mne_anonymize"));
    CHECK(field_is(fields, "measurement.description", "Session of Jane Q. Doe", "mne_anonymize"));
    CHECK(field_is(fields, "subject.first_name", "Jane", "mne_anonymize"));
    CHECK(field_is(fields, "subject.middle_name", "Quinn", "mne"));
    CHECK(field_is(fields, "subject.last_name", "Doe", "mne_anonymize"));
    CHECK(field_is(fields, "subject.his_id", "HIS-12345", "mne_anonymize"));
    CHECK(field_is(fields, "subject.id", "7", "0"));
    // Julian day 2446224 is 7 June 1985
    CHECK(field_is(fields, "subject.birthday", "1985-06-07", "2000-01-01"));
    // Without brute mode the subject's sex, handedness, weight and height and the project's name stay
    CHECK(field_is(fields, "subject.sex", "female", "female"));
    CHECK(field_is(fields, "subject.hand", "left", "left"));
    CHECK(field_is(fields, "subject.weight", "61.5", "61.5"));
    CHECK(field_is(fields, "subject.height", "172", "172"));
    CHECK(field_is(fields, "project.id", "42", "42"));
    CHECK(field_is(fields, "project.name", "Secret project", "Secret project"));
    CHECK(field_is(fields, "device.serial", "SN-0815", "mne_anonymize"));
    CHECK(field_is(fields, "device.site", "Example Hospital", "mne_anonymize"));
    CHECK(field_is(fields, "device.helium_guid", "0123-abcd", "mne_anonymize"));
    const AnonymizeField* mac = field_of(fields, "file.mac");
    CHECK(mac != nullptr && mac->count >= 2 && mac->changed >= 1);
    std::printf("phi_raw.fif: %d of %zu fields change\n", report.changed(), fields.size());
    for (const AnonymizeField& field : fields) {
        std::printf("  %-28s %-34s -> %s%s\n", field.id.c_str(), field.before.c_str(), field.after.c_str(), field.changed > 0 ? "" : "  (kept)");
    }
    // The order of the catalogue
    CHECK(fields.front().id == "file.mac");
    CHECK(fields.size() == report.to_json()["fields"].to_array().size());

    // Brute mode, shifted dates and a hospital ID
    options.brute = true;
    options.shift_measurement_date = true;
    options.measurement_date_offset = 35;
    options.shift_subject_birthday = true;
    options.subject_birthday_offset = 10;
    options.his_id = "SUBJ-01";
    report = anonymize_stream(FileByteStream::open(phi_file(), FileByteStream::Mode::Read), nullptr, options, "phi_raw.fif");
    CHECK(report.ok);
    CHECK(field_is(report.fields, "measurement.date", "2021-03-04 05:06:07 UTC", "2021-01-28 05:06:07 UTC"));
    CHECK(field_is(report.fields, "subject.birthday", "1985-06-07", "1985-05-28"));
    CHECK(field_is(report.fields, "subject.his_id", "HIS-12345", "SUBJ-01"));
    CHECK(field_is(report.fields, "subject.sex", "female", "unknown"));
    CHECK(field_is(report.fields, "subject.hand", "left", "unknown"));
    CHECK(field_is(report.fields, "subject.weight", "61.5", "0"));
    CHECK(field_is(report.fields, "project.id", "42", "0"));
    CHECK(field_is(report.fields, "project.name", "Secret project", "mne_anonymize"));
    // The helium info's date moves with the measurement
    CHECK(field_is(report.fields, "measurement.other_dates", "2021-03-04 04:00:00 UTC", "2021-01-28 04:00:00 UTC"));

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

void test_stream_equals_file(const TemporaryDirectory& dir)
{
    // Anonymized in memory, the bytes equal the file written and their SHA-256 the one reported
    AnonymizeOptions options;
    options.brute = true;
    auto memory = std::make_unique<MemoryByteStream>();
    auto inMemory = std::make_unique<MemoryByteStream>(read_bytes(sample_file()));
    const AnonymizeReport report = anonymize_stream(std::move(inMemory), std::move(memory), options, "sample");
    CHECK(report.ok);
    CHECK(report.bytes > 0 && report.sha256.size() == 64);

    AnonymizeSession session;
    const std::filesystem::path out = dir.path() / "sample_brute.fif";
    const std::expected<AnonymizeWritten, CommandError> done = session.write(utf8_from_path(sample_file()), utf8_from_path(out), options, false);
    CHECK(done.has_value());
    const std::vector<std::byte> bytes = read_bytes(out);
    CHECK(report.bytes == bytes.size());
    CHECK(report.sha256 == to_hex(SHA256::hash(bytes)));
    CHECK(done && done->report.sha256 == report.sha256);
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
    options.brute = true;
    session.set_options(options);
    CHECK(session.files().front().preview.changed() == byDefault + 6);
    options.measurement_date = "31022001";
    session.set_options(options);
    CHECK(std::ranges::any_of(session.log(), [](const AnonymizeLogEntry& entry) { return entry.severity == "warning" && entry.text.find("31022001") != std::string::npos; }));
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
    const std::expected<AnonymizeWritten, CommandError> over = session.write(input, input, AnonymizeOptions{}, true);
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
    const CommandOutcome options = registry.invoke("anonymize.options", JSONObject{{"brute", true}});
    CHECK(options && (*options)["options"]["brute"].to_bool());
    CHECK(registry.invoke("anonymize.fields", JSONObject{{"id", "1"}}).value()["report"]["changed"].to_integer() == byDefault + 6);
    CHECK(registry.invoke("anonymize.options").value()["options"]["brute"].to_bool());
    CHECK(registry.invoke("anonymize.output", JSONObject{{"mode", "folder"}}).error().code == "invalid_params");
    CHECK(registry.invoke("anonymize.output", JSONObject{{"mode", "folder"}, {"folder", utf8_from_path(dir.path())}}).has_value());
    CHECK(registry.invoke("anonymize.run", JSONObject{{"output", "x.fif"}}).error().code == "invalid_params");
    const CommandOutcome run = registry.invoke("anonymize.run");
    CHECK(run && (*run)["written"].to_array().size() == 2);
    CHECK(std::filesystem::exists(dir.path() / "phi_raw_anonymized.fif") && std::filesystem::exists(dir.path() / "sample_audvis_trunc_raw_anonymized.fif"));
    // Options given to anonymize.run apply to that run only
    const std::filesystem::path single = dir.path() / "single.fif";
    const CommandOutcome one = registry.invoke("anonymize.run", JSONObject{{"file", utf8_from_path(phi_file())}, {"output", utf8_from_path(single)}, {"brute", false}});
    CHECK(one && (*one)["written"][0]["changed"].to_integer() == byDefault);
    CHECK(registry.invoke("anonymize.status").value()["options"]["brute"].to_bool());
    CHECK(registry.invoke("anonymize.files").value()["files"][0]["state"].to_std_string() == "written");
    CHECK(registry.invoke("anonymize.log").value()["log"].to_array().size() >= 4);
    CHECK(registry.invoke("anonymize.close", JSONObject{{"id", "5"}}).error().code == "invalid_params");
    CHECK(registry.invoke("anonymize.close").has_value() && session.files().empty());
}

void test_memory_files()
{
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
    test_stream_equals_file(dir);
    test_session(dir);
    test_commands(dir);
    test_memory_files();
    if (g_failures > 0) {
        std::fprintf(stderr, "%d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("test_anonymize_core: all checks passed\n");
    return 0;
}
