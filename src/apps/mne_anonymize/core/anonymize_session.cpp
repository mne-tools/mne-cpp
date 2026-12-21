//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     anonymize_session.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnonymizeSession and anonymize_stream() definitions.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "anonymize_session.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** What a DigestStream saw. */
struct Digest
{
    SHA256 hash;
    std::uint64_t bytes = 0;
    bool sequential = true;
};

/**
 * Forwards to another stream, or discards, and hashes what is written at the end: the SHA-256 of the file written
 * as long as every write appends, as FIFFStream::write_tag() does.
 */
class DigestStream : public ByteStream
{
public:
    DigestStream(std::unique_ptr<ByteStream> inner, std::shared_ptr<Digest> digest)
    : m_inner(std::move(inner))
    , m_digest(std::move(digest))
    {
    }

    std::size_t read(void* data, std::size_t bytes) override
    {
        return m_inner ? m_inner->read(data, bytes) : 0;
    }

    std::size_t write(const void* data, std::size_t bytes) override
    {
        const std::uint64_t at = pos();
        const std::size_t written = m_inner ? m_inner->write(data, bytes) : bytes;
        if (at == m_digest->bytes) {
            m_digest->hash.update(std::span<const std::byte>(static_cast<const std::byte*>(data), written));
            m_digest->bytes += written;
        } else {
            m_digest->sequential = false;
        }
        m_pos = at + written;
        m_size = std::max(m_size, m_pos);
        return written;
    }

    bool seek(std::uint64_t position) override
    {
        if (m_inner) {
            return m_inner->seek(position);
        }
        if (position > m_size) {
            return false;
        }
        m_pos = position;
        return true;
    }

    std::uint64_t pos() const override
    {
        return m_inner ? m_inner->pos() : m_pos;
    }

    std::uint64_t size() const override
    {
        return m_inner ? m_inner->size() : m_size;
    }

    void close() override
    {
        if (m_inner) {
            m_inner->close();
        }
    }

    bool is_open() const override
    {
        return m_inner ? m_inner->is_open() : true;
    }

private:
    std::unique_ptr<ByteStream> m_inner;
    std::shared_ptr<Digest> m_digest;
    std::uint64_t m_pos = 0;
    std::uint64_t m_size = 0;
};

/** Records the log messages of a run while it exists and passes them on as before. */
class RunLog
{
public:
    explicit RunLog(std::vector<AnonymizeLogEntry>& entries, std::string file)
    : m_entries(entries)
    , m_file(std::move(file))
    {
        m_previous = Log::set_sink([this](Log::Level level, std::string_view message) {
            const char* severity = level == Log::Level::Critical ? "error" : (level == Log::Level::Warning ? "warning" : "info");
            m_entries.push_back(AnonymizeLogEntry{severity, std::string(message), m_file});
            if (m_previous) {
                m_previous(level, message);
            } else {
                Log::print(level, message);
            }
        });
    }

    ~RunLog()
    {
        Log::set_sink(m_previous);
    }

    RunLog(const RunLog&) = delete;
    RunLog& operator=(const RunLog&) = delete;

private:
    std::vector<AnonymizeLogEntry>& m_entries;
    std::string m_file;
    Log::Sink m_previous;
};

std::string file_name(const std::string& file)
{
    return utf8_from_path(path_from_utf8(file).filename());
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

AnonymizeReport mne::anonymize_stream(std::unique_ptr<ByteStream> in, std::unique_ptr<ByteStream> out, const AnonymizeOptions& options, const std::string& name,
                                      const std::string& output, const std::map<std::string, std::string>& references)
{
    AnonymizeReport report;
    AnonymizeFieldRecorder recorder;
    const auto digest = std::make_shared<Digest>();
    {
        const RunLog log(report.log, name);
        MNEANONYMIZE::FiffAnonymizer anonymizer;
        options.configure(anonymizer);
        anonymizer.setReferencedFileNames(references);
        anonymizer.setCallbacks(recorder.callbacks());
        anonymizer.setInStream(std::move(in), name);
        anonymizer.setOutStream(std::make_unique<DigestStream>(std::move(out), digest), output.empty() ? name + " (anonymized)" : output);
        report.ok = anonymizer.anonymizeFile() == 0;
    }
    report.fields = recorder.fields();
    report.mri = recorder.mri();
    report.fiff_version = recorder.fiff_version();
    report.bytes = digest->bytes;
    report.sha256 = digest->sequential ? to_hex(digest->hash.digest()) : std::string();
    return report;
}

//=============================================================================================================

std::string mne::anonymize_output_name(const std::string& file, const std::string& suffix)
{
    const std::filesystem::path path = path_from_utf8(file);
    const std::string name = utf8_from_path(path.filename());
    const std::size_t dot = name.find('.');
    const std::string base = name.substr(0, dot);
    const std::string rest = dot == std::string::npos ? std::string() : name.substr(dot);
    return utf8_from_path(path.parent_path() / path_from_utf8(base + suffix + rest));
}

//=============================================================================================================

std::vector<std::string> mne::anonymize_split_parts(AnonymizeFileAccess& access, const std::string& file)
{
    const auto referencesOf = [&access](const std::string& part) {
        const std::unique_ptr<ByteStream> in = access.open_read(part);
        return in ? MNEANONYMIZE::read_fiff_outline(*in).references : std::vector<MNEANONYMIZE::FiffReference>{};
    };
    // The part a reference names, in the folder of the part that names it; as MNE-Python, by its number if it has no name
    const auto partOf = [&access](const std::string& part, const MNEANONYMIZE::FiffReference& reference) -> std::optional<std::string> {
        std::string name = reference.file.substr(reference.file.find_last_of("/\\") == std::string::npos ? 0 : reference.file.find_last_of("/\\") + 1);
        if (name.empty() && reference.number >= 0) {
            const std::string base = file_name(part);
            const std::size_t dot = std::min(base.find('.'), base.size());
            const std::size_t dash = base.rfind('-', dot);
            const bool numbered = dash != std::string::npos && dash + 1 < dot && std::all_of(base.begin() + static_cast<std::ptrdiff_t>(dash) + 1, base.begin() + static_cast<std::ptrdiff_t>(dot), [](char c) {
                                      return c >= '0' && c <= '9';
                                  });
            const std::string stem = base.substr(0, numbered ? dash : dot);
            name = stem + (reference.number > 0 ? "-" + std::to_string(reference.number) : std::string()) + base.substr(dot);
        }
        if (name.empty()) {
            return std::nullopt;
        }
        const std::string path = access.canonical(utf8_from_path(path_from_utf8(part).parent_path() / path_from_utf8(name)));
        return access.size(path) ? std::optional<std::string>(path) : std::nullopt;
    };
    const auto neighbour = [&](const std::string& part, std::int32_t role) -> std::optional<std::string> {
        for (const MNEANONYMIZE::FiffReference& reference : referencesOf(part)) {
            if (reference.role == role) {
                return partOf(part, reference);
            }
        }
        return std::nullopt;
    };
    std::vector<std::string> parts{file};
    for (std::optional<std::string> previous = neighbour(file, FIFFV_ROLE_PREV_FILE); previous && std::ranges::find(parts, *previous) == parts.end();
         previous = neighbour(*previous, FIFFV_ROLE_PREV_FILE)) {
        parts.insert(parts.begin(), *previous);
    }
    for (std::optional<std::string> next = neighbour(file, FIFFV_ROLE_NEXT_FILE); next && std::ranges::find(parts, *next) == parts.end();
         next = neighbour(*next, FIFFV_ROLE_NEXT_FILE)) {
        parts.push_back(*next);
    }
    return parts;
}

//=============================================================================================================

std::string mne::anonymize_split_part_name(const std::string& first, int part)
{
    const std::filesystem::path path = path_from_utf8(first);
    const std::string stem = utf8_from_path(path.stem());
    const std::string extension = utf8_from_path(path.extension());
    return utf8_from_path(path.parent_path() / path_from_utf8(std::format("{}-{}{}", stem, part, extension)));
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

JSONObject AnonymizeLogEntry::to_json() const
{
    return JSONObject{{"severity", severity}, {"text", text}, {"file", file}};
}

//=============================================================================================================

int AnonymizeReport::changed() const
{
    return static_cast<int>(std::ranges::count_if(fields, [](const AnonymizeField& field) { return field.changed > 0; }));
}

//=============================================================================================================

JSONObject AnonymizeReport::to_json() const
{
    JSONArray fieldArray;
    for (const AnonymizeField& field : fields) {
        fieldArray.append(field.to_json());
    }
    JSONArray logArray;
    for (const AnonymizeLogEntry& entry : log) {
        logArray.append(entry.to_json());
    }
    return JSONObject{{"ok", ok}, {"fields", fieldArray}, {"changed", changed()}, {"mri", mri}, {"fiff_version", fiff_version}, {"bytes", static_cast<std::int64_t>(bytes)}, {"sha256", sha256}, {"log", logArray}};
}

//=============================================================================================================

JSONObject AnonymizeOutput::to_json() const
{
    return JSONObject{{"mode", mode_name(mode)}, {"suffix", suffix}, {"folder", folder}};
}

//=============================================================================================================

std::expected<void, std::string> AnonymizeOutput::apply(const JSONObject& params)
{
    AnonymizeOutput next = *this;
    if (params.contains("mode")) {
        const std::string name = params["mode"].to_std_string();
        if (name == "suffix") {
            next.mode = Mode::Suffix;
        } else if (name == "folder") {
            next.mode = Mode::Folder;
        } else if (name == "overwrite") {
            next.mode = Mode::Overwrite;
        } else {
            return std::unexpected(std::format("unknown mode '{}'", name));
        }
    }
    if (params.contains("suffix")) {
        next.suffix = params["suffix"].to_std_string();
    }
    if (params.contains("folder")) {
        next.folder = params["folder"].to_std_string();
    }
    if (next.mode == Mode::Suffix && next.suffix.empty()) {
        return std::unexpected("next to the input the suffix must not be empty, or the input would be overwritten");
    }
    if (next.suffix.find_first_of("/\\") != std::string::npos) {
        return std::unexpected("the suffix must not contain a folder separator");
    }
    if (next.mode == Mode::Folder && next.folder.empty()) {
        return std::unexpected("the folder is missing");
    }
    *this = std::move(next);
    return {};
}

//=============================================================================================================

JSONObject AnonymizeOutput::schema()
{
    return JSONObject{{"mode", JSONObject{{"type", "string"}, {"enum", JSONArray{"suffix", "folder", "overwrite"}}, {"title", "Write"}, {"description", "suffix: next to each input with the suffix; folder: into the folder with the suffix; overwrite: over each input."}}},
                      {"suffix", JSONObject{{"type", "string"}, {"title", "Suffix"}, {"description", "Added to each name before its first dot; _anonymized by default."}}},
                      {"folder", JSONObject{{"type", "string"}, {"title", "Folder"}, {"description", "The folder of the mode folder."}}}};
}

//=============================================================================================================

std::string AnonymizeOutput::mode_name(Mode mode)
{
    switch (mode) {
        case Mode::Folder:
            return "folder";
        case Mode::Overwrite:
            return "overwrite";
        case Mode::Suffix:
            break;
    }
    return "suffix";
}

//=============================================================================================================

JSONObject AnonymizeWritten::to_json() const
{
    JSONArray logArray;
    for (const AnonymizeLogEntry& entry : report.log) {
        logArray.append(entry.to_json());
    }
    return JSONObject{{"file", file},
                      {"output", output},
                      {"bytes", static_cast<std::int64_t>(report.bytes)},
                      {"sha256", report.sha256},
                      {"changed", report.changed()},
                      {"mri", report.mri},
                      {"log", logArray}};
}

//=============================================================================================================

std::string AnonymizeSession::File::state() const
{
    if (!output.empty()) {
        return written.ok ? "written" : "failed";
    }
    return preview.ok ? "ready" : "failed";
}

//=============================================================================================================

JSONObject AnonymizeSession::File::to_json() const
{
    return JSONObject{{"id", id},
                      {"file", path},
                      {"name", name},
                      {"bytes", static_cast<std::int64_t>(bytes)},
                      {"state", state()},
                      {"changed", preview.changed()},
                      {"mri", preview.mri},
                      {"output", output},
                      {"sha256", output.empty() ? preview.sha256 : written.sha256}};
}

//=============================================================================================================

AnonymizeSession::AnonymizeSession(std::shared_ptr<AnonymizeFileAccess> access)
: m_access(std::move(access))
{
}

//=============================================================================================================

std::expected<std::vector<std::string>, CommandError> AnonymizeSession::open(const std::vector<std::string>& files)
{
    std::vector<File> opened;
    std::vector<std::string> ids;
    for (const std::string& given : files) {
        const std::string path = m_access->canonical(given);
        if (const File* known = file(path)) {
            ids.push_back(known->id);
            continue;
        }
        const std::optional<std::uint64_t> bytes = m_access->size(path);
        if (!bytes) {
            return std::unexpected(CommandError{"invalid_params", std::format("'{}' is no file", given), "Give the path of a FIFF file (.fif)."});
        }
        File added;
        added.path = path;
        added.name = file_name(path);
        added.bytes = *bytes;
        preview(added);
        if (!added.preview.ok) {
            return std::unexpected(CommandError{"failed", std::format("'{}' is no FIFF file MNE Anonymize can read", added.name),
                                                added.preview.log.empty() ? std::string() : added.preview.log.back().text});
        }
        opened.push_back(std::move(added));
    }
    for (File& added : opened) {
        added.id = std::to_string(m_nextFile++);
        ids.push_back(added.id);
        add_log(AnonymizeLogEntry{"info", std::format("Opened {}: {} field{} to change", added.name, added.preview.changed(), added.preview.changed() == 1 ? "" : "s"), added.path});
        for (const AnonymizeLogEntry& entry : added.preview.log) {
            if (entry.severity != "info") {
                add_log(entry);
            }
        }
        m_files.push_back(std::move(added));
    }
    if (!opened.empty()) {
        m_selected = m_files.back().id;
        notify(Change::Files);
    }
    return ids;
}

//=============================================================================================================

bool AnonymizeSession::close(std::string_view id)
{
    const std::size_t before = m_files.size();
    if (id.empty()) {
        m_files.clear();
    } else {
        std::erase_if(m_files, [id](const File& item) { return item.id == id || item.path == id; });
    }
    if (m_files.size() == before) {
        return false;
    }
    if (!file(m_selected)) {
        m_selected = m_files.empty() ? std::string() : m_files.front().id;
    }
    notify(Change::Files);
    return true;
}

//=============================================================================================================

bool AnonymizeSession::select(std::string_view id)
{
    const File* found = file(id);
    if (found == nullptr) {
        return false;
    }
    if (found->id != m_selected) {
        m_selected = found->id;
        notify(Change::Selection);
    }
    return true;
}

//=============================================================================================================

const AnonymizeSession::File* AnonymizeSession::file(std::string_view id) const
{
    const auto found = std::ranges::find_if(m_files, [id](const File& item) { return item.id == id || item.path == id; });
    return found == m_files.end() ? nullptr : &*found;
}

//=============================================================================================================

void AnonymizeSession::set_options(const AnonymizeOptions& options)
{
    if (options == m_options) {
        return;
    }
    m_options = options;
    for (File& item : m_files) {
        preview(item);
    }
    for (const std::string& error : m_options.errors()) {
        add_log(AnonymizeLogEntry{"error", error, {}});
    }
    notify(Change::Options);
}

//=============================================================================================================

void AnonymizeSession::set_output(const AnonymizeOutput& output)
{
    if (output == m_output) {
        return;
    }
    m_output = output;
    for (File& item : m_files) {
        // The parts of a split recording refer to each other by the names they are written with
        if (std::ranges::any_of(item.preview.fields, [](const AnonymizeField& field) { return field.id == "file.references"; })) {
            preview(item);
        } else {
            item.target = own_output(item.path);
        }
    }
    notify(Change::Output);
}

//=============================================================================================================

std::string AnonymizeSession::output_of(const std::string& file) const
{
    if (const File* known = this->file(file); known && !known->target.empty()) {
        return known->target;
    }
    const std::string input = m_access->canonical(file);
    if (const std::expected<Plan, CommandError> planned = plan(input, {})) {
        if (const auto at = std::ranges::find(planned->inputs, input); at != planned->inputs.end()) {
            return planned->outputs[static_cast<std::size_t>(at - planned->inputs.begin())];
        }
    }
    return own_output(file);
}

//=============================================================================================================

std::string AnonymizeSession::own_output(const std::string& file) const
{
    switch (m_output.mode) {
        case AnonymizeOutput::Mode::Overwrite:
            return file;
        case AnonymizeOutput::Mode::Folder:
            return utf8_from_path(path_from_utf8(m_output.folder) / path_from_utf8(file_name(anonymize_output_name(file, m_output.suffix))));
        case AnonymizeOutput::Mode::Suffix:
            break;
    }
    return anonymize_output_name(file, m_output.suffix);
}

//=============================================================================================================

std::expected<std::vector<AnonymizeWritten>, CommandError> AnonymizeSession::write(const std::string& file, const std::string& output, const AnonymizeOptions& options,
                                                                                   bool overwrite)
{
    // Nothing is written with options that are wrong, e.g. a measurement date that names no day
    if (const std::vector<std::string> errors = options.errors(); !errors.empty()) {
        return std::unexpected(CommandError{"invalid_params", errors.front(), "Correct the options (anonymize.options)."});
    }
    const std::string input = m_access->canonical(file);
    if (!m_access->size(input)) {
        return std::unexpected(CommandError{"invalid_params", std::format("'{}' is no file", file), "Give the path of a FIFF file (.fif)."});
    }
    const std::expected<Plan, CommandError> planned = plan(input, output);
    if (!planned) {
        return std::unexpected(planned.error());
    }
    for (std::size_t k = 0; k < planned->inputs.size(); ++k) {
        if (planned->outputs[k] == planned->inputs[k] && !overwrite) {
            return std::unexpected(CommandError{"invalid_params", std::format("the output is the input {}", file_name(planned->inputs[k])), "Pass overwrite=true to replace the input, or choose another output."});
        }
    }
    // The folder of the output is made; a file given is written where it is given
    if (output.empty() && m_output.mode == AnonymizeOutput::Mode::Folder) {
        m_access->make_folder(m_output.folder);
    }
    std::vector<AnonymizeWritten> written;
    for (std::size_t k = 0; k < planned->inputs.size(); ++k) {
        std::expected<AnonymizeWritten, CommandError> part = write_part(planned->inputs[k], planned->outputs[k], options, planned->names);
        if (!part) {
            return std::unexpected(part.error());
        }
        written.push_back(std::move(*part));
    }
    return written;
}

//=============================================================================================================

std::expected<AnonymizeSession::Plan, CommandError> AnonymizeSession::plan(const std::string& input, const std::string& output) const
{
    Plan made;
    made.inputs = anonymize_split_parts(*m_access, input);
    const auto at = std::ranges::find(made.inputs, input);
    if (at != made.inputs.begin() && !output.empty()) {
        return std::unexpected(CommandError{"invalid_params",
                                            std::format("{} is part {} of a split recording", file_name(input), at - made.inputs.begin() + 1),
                                            std::format("Anonymize its first part {}, which writes every part, or leave out output.", file_name(made.inputs.front()))});
    }
    const std::string first = m_access->canonical(output.empty() ? own_output(made.inputs.front()) : output);
    for (std::size_t k = 0; k < made.inputs.size(); ++k) {
        // Over the inputs each part replaces itself
        const std::string target = k == 0 ? first : (first == made.inputs.front() ? made.inputs[k] : m_access->canonical(anonymize_split_part_name(first, static_cast<int>(k))));
        made.outputs.push_back(target);
        made.names[file_name(made.inputs[k])] = file_name(target);
    }
    // An output over another part would replace it before it is read
    for (std::size_t k = 0; k < made.outputs.size(); ++k) {
        for (std::size_t j = 0; j < made.inputs.size(); ++j) {
            if (j != k && made.outputs[k] == made.inputs[j]) {
                return std::unexpected(CommandError{"invalid_params", std::format("the output {} is another part of the split recording", file_name(made.outputs[k])),
                                                    "Choose another output or suffix."});
            }
        }
    }
    return made;
}

//=============================================================================================================

std::expected<AnonymizeWritten, CommandError> AnonymizeSession::write_part(const std::string& input, const std::string& target, const AnonymizeOptions& options,
                                                                           const std::map<std::string, std::string>& names)
{
    const bool inPlace = target == input;
    // Over the input the file is written next to it first and moved over it once it is complete
    const std::string written = inPlace ? target + ".mne_anonymize.part" : target;
    std::unique_ptr<ByteStream> in = m_access->open_read(input);
    if (!in) {
        Log::critical("Problem opening the input file: {}", input);
        return std::unexpected(CommandError{"failed", std::format("cannot read {}", input), {}});
    }
    std::unique_ptr<ByteStream> out = m_access->open_write(written);
    if (!out) {
        Log::critical("Problem opening the output file: {}", written);
        return std::unexpected(CommandError{"failed", std::format("cannot write {}", written), "Choose a folder you may write to."});
    }
    AnonymizeWritten result;
    result.file = input;
    result.output = target;
    result.report = anonymize_stream(std::move(in), std::move(out), options, input, written, names);
    if (result.report.ok && inPlace && !m_access->replace(written, target)) {
        result.report.ok = false;
        result.report.log.push_back(AnonymizeLogEntry{"error", std::format("cannot move {} over {}", written, target), input});
    }
    if (!result.report.ok && inPlace) {
        m_access->remove(written);
    }
    for (const AnonymizeLogEntry& entry : result.report.log) {
        if (entry.severity != "info") {
            add_log(entry);
        }
    }
    add_log(AnonymizeLogEntry{result.report.ok ? "info" : "error",
                              result.report.ok ? std::format("Wrote {} ({} bytes, {} field{} changed, SHA-256 {})", file_name(target), result.report.bytes, result.report.changed(),
                                                             result.report.changed() == 1 ? "" : "s", result.report.sha256.substr(0, 12))
                                               : std::format("Anonymizing {} failed", file_name(input)),
                              input});
    for (File& item : m_files) {
        if (item.path == input) {
            item.output = target;
            item.written = result.report;
            notify(Change::Written);
        }
    }
    if (!result.report.ok) {
        return std::unexpected(CommandError{"failed", std::format("anonymizing {} failed", file_name(input)), result.report.log.empty() ? std::string() : result.report.log.back().text});
    }
    return result;
}

//=============================================================================================================

void AnonymizeSession::add_log(AnonymizeLogEntry entry)
{
    m_log.push_back(std::move(entry));
    notify(Change::Log);
}

//=============================================================================================================

void AnonymizeSession::clear_log()
{
    if (!m_log.empty()) {
        m_log.clear();
        notify(Change::Log);
    }
}

//=============================================================================================================

int AnonymizeSession::add_listener(Listener listener)
{
    m_listeners.emplace_back(m_nextListener, std::move(listener));
    return m_nextListener++;
}

//=============================================================================================================

void AnonymizeSession::remove_listener(int handle)
{
    std::erase_if(m_listeners, [handle](const auto& entry) { return entry.first == handle; });
}

//=============================================================================================================

JSONObject AnonymizeSession::to_json() const
{
    JSONArray paths;
    for (const File& item : m_files) {
        paths.append(item.path);
    }
    return JSONObject{{"files", paths}, {"options", m_options.to_json()}, {"output", m_output.to_json()}};
}

//=============================================================================================================

std::vector<std::string> AnonymizeSession::from_json(const JSONObject& section)
{
    AnonymizeOptions options;
    options.apply(section["options"].to_object(JSONObject()));
    AnonymizeOutput output;
    if (!output.apply(section["output"].to_object(JSONObject()))) {
        output = AnonymizeOutput{};
    }
    m_files.clear();
    m_selected.clear();
    m_options = options;
    m_output = output;
    std::vector<std::string> missing;
    for (const std::string& path : section["files"].to_array(JSONArray()).to_string_list()) {
        if (!open({path})) {
            missing.push_back(path);
        }
    }
    notify(Change::Files);
    notify(Change::Options);
    notify(Change::Output);
    return missing;
}

//=============================================================================================================

void AnonymizeSession::notify(Change change)
{
    // A listener may add or remove listeners
    const std::vector<std::pair<int, Listener>> listeners = m_listeners;
    for (const auto& [handle, listener] : listeners) {
        if (listener) {
            listener(change);
        }
    }
}

//=============================================================================================================

void AnonymizeSession::preview(File& file)
{
    // The other parts of a split recording by the names they are written with
    const std::expected<Plan, CommandError> planned = plan(file.path, {});
    file.target = own_output(file.path);
    if (planned) {
        if (const auto at = std::ranges::find(planned->inputs, file.path); at != planned->inputs.end()) {
            file.target = planned->outputs[static_cast<std::size_t>(at - planned->inputs.begin())];
        }
    }
    file.preview = anonymize_stream(m_access->open_read(file.path), nullptr, m_options, file.name, {}, planned ? planned->names : std::map<std::string, std::string>{});
}
