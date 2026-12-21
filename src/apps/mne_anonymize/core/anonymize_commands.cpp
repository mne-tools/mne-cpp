//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     anonymize_commands.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The anonymize.* commands.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "anonymize_commands.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <format>
#include <string>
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

JSONObject object_schema(JSONObject properties, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

JSONObject string_property(const char* description)
{
    return JSONObject{{"type", "string"}, {"description", description}};
}

CommandEntry entry(std::string id, std::string label, std::string group, CommandKind kind, std::uint32_t effects, std::string description)
{
    CommandEntry made;
    made.id = std::move(id);
    made.label = std::move(label);
    made.group = std::move(group);
    made.kind = kind;
    made.effects = effects;
    made.description = std::move(description);
    made.source = "application";
    return made;
}

JSONArray file_array(const AnonymizeSession& session)
{
    JSONArray files;
    for (const AnonymizeSession::File& file : session.files()) {
        files.append(file.to_json());
    }
    return files;
}

JSONArray log_array(const std::vector<AnonymizeLogEntry>& log)
{
    JSONArray entries;
    for (const AnonymizeLogEntry& item : log) {
        entries.append(item.to_json());
    }
    return entries;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::vector<CommandEntry> mne::anonymize_commands(AnonymizeSession& session)
{
    std::vector<CommandEntry> entries;
    AnonymizeSession* const s = &session;

    CommandEntry open = entry("anonymize.open", "Open FIFF Files", "File", CommandKind::Command, EffectConfigure,
                              "Opens FIFF files and shows what anonymizing them changes: the personal information before and after.");
    open.menu_path = "File/Open FIFF Files";
    open.default_shortcut = "Ctrl+O";
    open.params = object_schema(JSONObject{{"file", string_property("A FIFF file.")},
                                           {"files", JSONObject{{"type", "array"}, {"items", JSONObject{{"type", "string"}}}, {"default", JSONArray()}, {"description", "More FIFF files."}}}});
    open.result = JSONObject{{"type", "object"}, {"description", "{\"opened\": [ids], \"files\": [{id, file, name, bytes, state, changed, mri, output, sha256}]}"}};
    open.ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "FIFF files"}, {"pattern", "fif;fiff"}}, JSONObject{{"name", "All files"}, {"pattern", "*"}}}}, {"file_many", true}};
    open.examples = {JSONObject{{"file", "sample_audvis_raw.fif"}}};
    open.handler = [s](const JSONObject& params) -> CommandOutcome {
        std::vector<std::string> files = params["files"].to_array(JSONArray()).to_string_list();
        if (params.contains("file")) {
            files.insert(files.begin(), params["file"].to_std_string());
        }
        if (files.empty()) {
            return std::unexpected(CommandError{"invalid_params", "no file given", "Pass file (and files) with the paths of FIFF files."});
        }
        const std::expected<std::vector<std::string>, CommandError> opened = s->open(files);
        if (!opened) {
            return std::unexpected(opened.error());
        }
        return JSONValue(JSONObject{{"opened", JSONArray::from_string_list(*opened)}, {"files", file_array(*s)}});
    };
    entries.push_back(std::move(open));

    CommandEntry close = entry("anonymize.close", "Close All Files", "File", CommandKind::Instant, EffectConfigure, "Closes the file id, or every file without id.");
    close.menu_path = "File/Close All Files";
    close.params = object_schema(JSONObject{{"id", string_property("A file's id or path; every file without it.")}});
    close.examples = {JSONObject{{"id", "1"}}};
    close.result = JSONObject{{"type", "object"}, {"description", "{\"files\": [...]}"}};
    close.enabled = [s]() {
        return !s->files().empty();
    };
    close.handler = [s](const JSONObject& params) -> CommandOutcome {
        const std::string id = params["id"].to_std_string();
        if (!s->close(id) && !id.empty()) {
            return std::unexpected(CommandError{"invalid_params", std::format("no file '{}' is open", id), "anonymize.files lists the opened files."});
        }
        return JSONValue(JSONObject{{"files", file_array(*s)}});
    };
    entries.push_back(std::move(close));

    CommandEntry select = entry("anonymize.select", "Show File", "File", CommandKind::Command, EffectConfigure, "Shows the fields of an opened file.");
    select.params = object_schema(JSONObject{{"id", string_property("A file's id or path.")}}, {"id"});
    select.result = JSONObject{{"type", "object"}, {"description", "{\"selected\": id}"}};
    select.examples = {JSONObject{{"id", "1"}}};
    select.ui_hints = JSONObject{{"reveals", "fields"}};
    select.handler = [s](const JSONObject& params) -> CommandOutcome {
        if (!s->select(params["id"].to_std_string())) {
            return std::unexpected(CommandError{"invalid_params", std::format("no file '{}' is open", params["id"].to_std_string()), "anonymize.files lists the opened files."});
        }
        return JSONValue(JSONObject{{"selected", s->selected()}});
    };
    entries.push_back(std::move(select));

    CommandEntry files = entry("anonymize.files", "Files", "File", CommandKind::Status, EffectObserve, "The opened files: state, fields that change, output and SHA-256 of what is written.");
    files.params = object_schema(JSONObject());
    files.result = JSONObject{{"type", "object"}, {"description", "{\"files\": [...], \"selected\": id}"}};
    files.handler = [s](const JSONObject&) -> CommandOutcome {
        return JSONValue(JSONObject{{"files", file_array(*s)}, {"selected", s->selected()}});
    };
    entries.push_back(std::move(files));

    CommandEntry fields = entry("anonymize.fields", "Fields", "File", CommandKind::Status, EffectObserve,
                                "The personal information of an opened file, before and after anonymizing it with the current options.");
    fields.params = object_schema(JSONObject{{"id", string_property("A file's id or path; the file shown without it.")}});
    fields.examples = {JSONObject{{"id", "1"}}, JSONObject{}};
    fields.result = JSONObject{{"type", "object"}, {"description", "{\"file\", \"output\", \"report\": {ok, fields: [{id, group, label, before, after, count, changed}], changed, mri, bytes, sha256, log}}"}};
    fields.handler = [s](const JSONObject& params) -> CommandOutcome {
        const std::string id = params.contains("id") ? params["id"].to_std_string() : s->selected();
        const AnonymizeSession::File* file = s->file(id);
        if (file == nullptr) {
            return std::unexpected(CommandError{"invalid_params", id.empty() ? std::string("no file is open") : std::format("no file '{}' is open", id), "Open a file with anonymize.open."});
        }
        return JSONValue(JSONObject{{"file", file->path}, {"output", s->output_of(file->path)}, {"report", file->preview.to_json()}});
    };
    entries.push_back(std::move(fields));

    CommandEntry options = entry("anonymize.options", "Options", "Options", CommandKind::Command, EffectConfigure,
                                 "Sets the options given and returns all: the day the measurement date moves to or the days every date is shifted back, "
                                 "the hospital ID written, the fields kept (MNE-Python's keep_his), the MNE environment and the FreeSurfer subject of source "
                                 "spaces. Options that are wrong change nothing. The previews of the opened files follow.");
    options.params = object_schema(AnonymizeOptions::schema());
    options.result = JSONObject{{"type", "object"}, {"description", "{\"options\": {...}}"}};
    options.examples = {JSONObject{{"shift_measurement_date", true}, {"measurement_date_offset", 35}}, JSONObject{{"keep_sex", true}, {"keep_hand", true}}};
    options.handler = [s](const JSONObject& params) -> CommandOutcome {
        AnonymizeOptions next = s->options();
        next.apply(params);
        if (const std::vector<std::string> errors = next.errors(); !errors.empty()) {
            return std::unexpected(CommandError{"invalid_params", errors.front(), "Give measurement_date as YYYY-MM-DD from 1901-12-14 to 2038-01-19, or shift_measurement_date with measurement_date_offset days."});
        }
        s->set_options(next);
        return JSONValue(JSONObject{{"options", s->options().to_json()}});
    };
    entries.push_back(std::move(options));

    CommandEntry output = entry("anonymize.output", "Output", "Options", CommandKind::Command, EffectConfigure,
                                "Sets where anonymized files are written - next to each input with a suffix, into a folder, or over the input - and returns it.");
    output.params = object_schema(AnonymizeOutput::schema());
    output.result = JSONObject{{"type", "object"}, {"description", "{\"output\": {mode, suffix, folder}}"}};
    output.examples = {JSONObject{{"mode", "suffix"}, {"suffix", "_anon"}}};
    output.handler = [s](const JSONObject& params) -> CommandOutcome {
        AnonymizeOutput next = s->output();
        if (const std::expected<void, std::string> applied = next.apply(params); !applied) {
            return std::unexpected(CommandError{"invalid_params", applied.error(), "Give mode suffix with a suffix, folder with a folder, or overwrite."});
        }
        s->set_output(next);
        return JSONValue(JSONObject{{"output", s->output().to_json()}});
    };
    entries.push_back(std::move(output));

    CommandEntry run = entry("anonymize.run", "Write Anonymized Files", "Anonymize", CommandKind::Command, EffectWriteFile,
                             "Anonymizes a FIFF file into output (by default next to it with the suffix of anonymize.output), or every opened file; "
                             "a part of a split recording with all its parts, named after the first (out.fif, out-1.fif, ...). "
                             "Options given here apply to this run only. The output replaces an existing file; it replaces the input only with "
                             "overwrite=true, once the whole file is written.");
    run.menu_path = "Anonymize/Write Anonymized Files";
    run.default_shortcut = "Ctrl+Return";
    JSONObject runProperties = AnonymizeOptions::schema();
    runProperties.insert("file", string_property("A FIFF file, opened or not; every opened file without it."));
    runProperties.insert("output", string_property("The file written; with file only. By default by anonymize.output."));
    runProperties.insert("overwrite", JSONObject{{"type", "boolean"}, {"default", false}, {"description", "Whether the input may be replaced by its anonymized file."}});
    run.params = object_schema(runProperties);
    run.result = JSONObject{{"type", "object"}, {"description", "{\"written\": [{file, output, bytes, sha256, changed, mri, log}]}"}};
    run.examples = {JSONObject{{"file", "sample_audvis_raw.fif"}, {"output", "sample_audvis_anonymized_raw.fif"}}};
    run.handler = [s](const JSONObject& params) -> CommandOutcome {
        AnonymizeOptions runOptions = s->options();
        runOptions.apply(params);
        if (const std::vector<std::string> errors = runOptions.errors(); !errors.empty()) {
            return std::unexpected(CommandError{"invalid_params", errors.front(), "Give measurement_date as YYYY-MM-DD from 1901-12-14 to 2038-01-19, or shift_measurement_date with measurement_date_offset days."});
        }
        const bool overwrite = params["overwrite"].to_bool(false);
        std::vector<std::pair<std::string, std::string>> jobs;
        if (params.contains("file")) {
            jobs.emplace_back(params["file"].to_std_string(), params["output"].to_std_string());
        } else if (params.contains("output")) {
            return std::unexpected(CommandError{"invalid_params", "output without file", "Pass file with output, or neither to write every opened file."});
        } else {
            for (const AnonymizeSession::File& file : s->files()) {
                jobs.emplace_back(file.path, std::string());
            }
        }
        if (jobs.empty()) {
            return std::unexpected(CommandError{"invalid_params", "no file to anonymize", "Open files with anonymize.open, or pass file."});
        }
        JSONArray written;
        // A part of a split recording is written with its other parts, once
        std::vector<std::string> done;
        for (const auto& [file, out] : jobs) {
            if (std::ranges::find(done, file) != done.end()) {
                continue;
            }
            const std::expected<std::vector<AnonymizeWritten>, CommandError> parts = s->write(file, out, runOptions, overwrite);
            if (!parts) {
                return std::unexpected(parts.error());
            }
            for (const AnonymizeWritten& part : *parts) {
                done.push_back(part.file);
                written.append(part.to_json());
            }
        }
        return JSONValue(JSONObject{{"written", written}});
    };
    entries.push_back(std::move(run));

    CommandEntry log = entry("anonymize.log", "Log", "Anonymize", CommandKind::Status, EffectObserve, "The log: files opened and written, warnings and errors.");
    log.params = object_schema(JSONObject());
    log.result = JSONObject{{"type", "object"}, {"description", "{\"log\": [{severity, text, file}]}"}};
    log.handler = [s](const JSONObject&) -> CommandOutcome {
        return JSONValue(JSONObject{{"log", log_array(s->log())}});
    };
    entries.push_back(std::move(log));

    CommandEntry status = entry("anonymize.status", "Status", "Anonymize", CommandKind::Status, EffectObserve, "The session in short: files, the one shown, options and output.");
    status.params = object_schema(JSONObject());
    status.result = JSONObject{{"type", "object"}, {"description", "{\"files\", \"selected\", \"changed\", \"options\", \"output\"}"}};
    status.handler = [s](const JSONObject&) -> CommandOutcome {
        int changed = 0;
        for (const AnonymizeSession::File& file : s->files()) {
            changed += file.preview.changed();
        }
        return JSONValue(JSONObject{{"files", static_cast<std::int64_t>(s->files().size())},
                                    {"selected", s->selected()},
                                    {"changed", changed},
                                    {"options", s->options().to_json()},
                                    {"output", s->output().to_json()}});
    };
    entries.push_back(std::move(status));
    return entries;
}

//=============================================================================================================

EngineExpected<void> mne::add_anonymize_commands(CommandRegistry& registry, AnonymizeSession& session)
{
    return registry.add_all(anonymize_commands(session));
}
