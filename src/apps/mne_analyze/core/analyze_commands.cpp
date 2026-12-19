//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_commands.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The analyze.* commands of MNE Analyze.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_commands.h"
#include "analyze_inverse.h"

#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstdlib>
#include <expected>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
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

JSONObject object_schema(JSONObject properties = {}, const std::vector<std::string>& required = {})
{
    JSONObject schema{{"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!required.empty()) {
        schema.insert("required", JSONArray::from_string_list(required));
    }
    return schema;
}

JSONObject result_schema(std::string_view description)
{
    return JSONObject{{"type", "object"}, {"description", std::string(description)}};
}

JSONObject enum_schema(const std::vector<std::string>& values, const std::string& description, const std::string& fallback = {})
{
    JSONObject schema{{"type", "string"}, {"enum", JSONArray::from_string_list(values)}, {"description", description}};
    if (!fallback.empty()) {
        schema.insert("default", fallback);
    }
    return schema;
}

/** @return "auto" and the colour maps of mne_viz: the maps a source estimate can be drawn with. */
std::vector<std::string> source_colormap_names()
{
    std::vector<std::string> names{"auto"};
    names.insert(names.end(), viz::colormap_names().begin(), viz::colormap_names().end());
    return names;
}

CommandError error_of(const Error& error, std::string hint = {})
{
    const std::string code = error.code == ErrorCode::NotFound ? "not_found" : (error.code == ErrorCode::InvalidArgument ? "invalid_params" : (error.code == ErrorCode::Io ? "io_error" : "failed"));
    return CommandError{code, error.what(), std::move(hint)};
}

/** The hint of a failed analyze.results.apply_inverse: what to do about the failure, from the session's state. */
std::string apply_inverse_hint(const AnalyzeSession& session, const Error& error, int condition, double snr)
{
    const AnalyzeSession::File* inverse = session.latest(AnalyzeFileKind::Inverse);
    const AnalyzeSession::File* evoked = session.latest(AnalyzeFileKind::Evoked);
    if (inverse == nullptr && evoked == nullptr) {
        return "open an -inv.fif and an -ave.fif (analyze.file.open), or make the inverse operator (analyze.inverse.make)";
    }
    if (inverse == nullptr) {
        return "open an -inv.fif (analyze.file.open) or make one for these evoked responses (analyze.inverse.make)";
    }
    if (evoked == nullptr) {
        return "open the -ave.fif of the evoked responses (analyze.file.open)";
    }
    const std::vector<Evoked>& conditions = evoked->content->evoked->evoked;
    if (condition < 0 || condition >= std::ssize(conditions)) {
        std::string names;
        for (std::size_t c = 0; c < conditions.size(); ++c) {
            names += std::format("{}{} '{}'", c == 0 ? "" : ", ", c, conditions[c].comment);
        }
        return std::format("condition is the index of a condition of {}: 0 to {} ({})", utf8_from_path(evoked->content->path.filename()), std::ssize(conditions) - 1, names);
    }
    if (snr <= 0.0) {
        return "snr is the signal to noise ratio of the evoked responses, e.g. 3 for lambda2 = 1/9";
    }
    const std::string_view message = error.what();
    if (message.starts_with(kAnalyzeEegReferenceMessage)) {
        return message.find("was made without") != std::string_view::npos
            ? "make the inverse operator again for evoked responses with the EEG average reference projector (analyze.inverse.make)"
            : "add the EEG average reference projector to the evoked responses (analyze.evoked.eeg_reference, MNE-Python's "
              "set_eeg_reference(projection=True)), then make the inverse operator for them (analyze.inverse.make)";
    }
    if (message.find(placement_issue_tag(PlacementIssue::SourceOffMesh)) != std::string_view::npos) {
        const std::string subject = session.morph_shown() ? session.morph_other_subject() : session.subject().name;
        return std::format("the inverse operator was made for another subject: open its subject (analyze.subject.open), or make one on the source space of {} "
                           "(analyze.inverse.make)",
                           subject);
    }
    if (error.code == ErrorCode::InvalidArgument) {
        return "the inverse operator and the evoked responses must share their channels: open the -ave.fif it was made for, or make one for these "
               "responses (analyze.inverse.make)";
    }
    return std::format("open {} again (analyze.file.open)", utf8_from_path(evoked->content->path.filename()));
}

std::vector<std::string> kind_names()
{
    std::vector<std::string> names{"auto"};
    for (const AnalyzeFileKind kind : analyze_file_kinds()) {
        names.emplace_back(analyze_file_kind_name(kind));
    }
    return names;
}

std::vector<std::string> step_ids()
{
    std::vector<std::string> ids;
    for (const AnalyzeStep& step : analyze_steps()) {
        ids.push_back(step.id);
    }
    return ids;
}

/** The file dialog's filters of analyze.file.open. */
JSONObject open_hints()
{
    JSONArray filters;
    for (const auto& [name, pattern] : std::vector<std::pair<std::string, std::string>>{
             {"Every file MNE Analyze opens", "fif;fiff;mna;mnx;stc;dip;bdip;mgz;mgh;nii;gz;annot;label;surf;pial;white;inflated;orig;tsv;csv;png"},
             {"FIFF files", "fif;fiff"},
             {"MNA projects", "mna;mnx"},
             {"FreeSurfer", "pial;white;inflated;orig;surf;annot;label;mgz;mgh"},
             {"Source estimates", "stc"},
             {"Dipoles", "dip;bdip"},
             {"All files", "*"}}) {
        filters.append(JSONObject{{"name", name}, {"pattern", pattern}});
    }
    return JSONObject{{"file_filters", filters}};
}

std::string surface_label(const std::string& surface)
{
    if (surface == "white") {
        return "white matter";
    }
    if (surface == "orig") {
        return "original white matter";
    }
    if (surface == "smoothwm") {
        return "smoothed white matter";
    }
    return surface;
}

/** The view command of a flag of a map in the view state, e.g. which BEM layers or digitizer kinds are shown. */
std::expected<AnalyzeViewState, CommandError> set_flag(AnalyzeViewState view, std::map<std::string, bool> AnalyzeViewState::* map, const std::string& name, bool shown)
{
    if (!(view.*map).contains(name)) {
        return std::unexpected(CommandError{"invalid_params", std::format("'{}' is none of them", name), {}});
    }
    (view.*map)[name] = shown;
    return view;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::filesystem::path mne::analyze_sample_data_dir()
{
    std::vector<std::filesystem::path> candidates;
    if (const char* sample = std::getenv("MNE_DATASETS_SAMPLE_PATH"); sample != nullptr && *sample != '\0') {
        candidates.push_back(path_from_utf8(sample) / "MNE-sample-data");
        candidates.push_back(path_from_utf8(sample));
    }
    candidates.push_back(resource_path("data/MNE-sample-data"));
    if (const char* data = std::getenv("MNE_DATA"); data != nullptr && *data != '\0') {
        candidates.push_back(path_from_utf8(data) / "MNE-sample-data");
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        candidates.push_back(path_from_utf8(home) / "mne_data" / "MNE-sample-data");
    }
    std::error_code error;
    for (const std::filesystem::path& candidate : candidates) {
        if (std::filesystem::exists(candidate / "MEG" / "sample" / "sample_audvis-ave.fif", error)) {
            return candidate;
        }
    }
    return {};
}

//=============================================================================================================

viz::ApplicationDescription mne::analyze_application_description()
{
    viz::ApplicationDescription description;
    description.program = "mne_analyze";
    description.title = "MNE Analyze";
    description.version = "3.0.0";
    description.summary = "  Source analysis of MEG and EEG along the MNE cookbook: subjects, measurements, source estimates, dipoles and the MRI,\n"
                          "  and an inspector of every file MNE reads.\n";
    description.icon_png = analyze_icon_png();
    description.project_argument = "session.json";
    description.project_help = "open this session (app.save writes one); files of any kind and FreeSurfer subject folders given are opened";
    description.accent = viz::ThemeAccent::Magenta;
    return description;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AnalyzeCommands::AnalyzeCommands(viz::Application& application, AnalyzeSession& session, std::filesystem::path sample_data)
: m_application(application)
, m_session(session)
, m_sampleData(sample_data.empty() ? analyze_sample_data_dir() : std::move(sample_data))
{
    register_file_commands();
    register_workflow_commands();
    register_anatomy_commands();
    register_coreg_commands();
    register_preprocess_commands();
    register_inverse_commands();
    register_results_commands();
    register_dipole_commands();
    register_view_commands();
    m_application.set_session_handlers([this](viz::ApplicationSession& document) { document.set_section("analyze", m_session.to_json()); },
                                       [this](viz::ApplicationSession& document) {
                                           const JSONObject section = document.section("analyze");
                                           if (!section.empty()) {
                                               static_cast<void>(m_session.from_json(section));
                                           }
                                       });
}

//=============================================================================================================

void AnalyzeCommands::add(CommandEntry entry)
{
    const std::string id = entry.id;
    if (EngineExpected<void> added = m_application.add_command(std::move(entry)); !added) {
        m_errors.push_back(std::format("{}: {}", id, added.error().message));
    }
}

//=============================================================================================================

void AnalyzeCommands::add_compute(CommandEntry entry, viz::Application::ComputeHandler plan)
{
    const std::string id = entry.id;
    if (EngineExpected<void> added = m_application.add_compute_command(std::move(entry), std::move(plan)); !added) {
        m_errors.push_back(std::format("{}: {}", id, added.error().message));
    }
}

//=============================================================================================================

viz::ComputePlan AnalyzeCommands::estimate_plan(AnalyzeSession::EstimateRequest request, EstimateShown shown)
{
    // The computation's errors get their hint from the session at the commit, on the application's thread
    auto planned = std::make_shared<const AnalyzeSession::EstimateRequest>(std::move(request));
    auto computed = std::make_shared<std::optional<Expected<AnalyzeSession::ComputedEstimate>>>();
    viz::ComputePlan plan;
    plan.compute = [planned, computed]() -> std::expected<void, CommandError> {
        computed->emplace(AnalyzeSession::compute_estimate(*planned));
        return {};
    };
    plan.commit = [this, planned, computed, then = std::move(shown)]() -> CommandOutcome {
        Expected<AnalyzeSession::ComputedEstimate>& made = **computed;
        if (!made) {
            return std::unexpected(error_of(made.error(), apply_inverse_hint(m_session, made.error(), planned->condition, planned->snr)));
        }
        Expected<AnalyzeSession::EstimateState> replaced = m_session.show_estimate(*planned, std::move(*made));
        if (!replaced) {
            return std::unexpected(error_of(replaced.error(), "compute it again"));
        }
        return then(std::move(*replaced));
    };
    return plan;
}

//=============================================================================================================

void AnalyzeCommands::add_view(CommandEntry entry, std::function<std::expected<AnalyzeViewState, CommandError>(const JSONObject& params, AnalyzeViewState view)> change)
{
    const std::string id = entry.id;
    entry.group = "View";
    entry.effects = EffectConfigure;
    const std::string label = entry.label;
    auto apply = [this, change = std::move(change), label](const JSONObject& params) -> std::expected<viz::UndoableChange, CommandError> {
        const AnalyzeViewState before = m_session.view();
        std::expected<AnalyzeViewState, CommandError> after = change(params, before);
        if (!after) {
            return std::unexpected(after.error());
        }
        m_session.set_view(*after);
        return viz::UndoableChange{.label = label,
                                   .undo = [this, before]() { m_session.set_view(before); },
                                   .redo = [this, state = *after]() { m_session.set_view(state); }};
    };
    if (EngineExpected<void> added = m_application.add_undoable_command(std::move(entry), std::move(apply)); !added) {
        m_errors.push_back(std::format("{}: {}", id, added.error().message));
    }
}

//=============================================================================================================

void AnalyzeCommands::register_file_commands()
{
    add(CommandEntry{
        .id = "analyze.file.open",
        .label = "Open file",
        .group = "File",
        .menu_path = "File/Open File\xE2\x80\xA6",
        .default_shortcut = "Ctrl+Shift+O",
        .description = "Opens a file of any kind MNE Analyze reads - FIFF (raw, evoked, covariance, forward, inverse, source spaces, BEM, transforms, digitizer), "
                       "raw data of EDF, BDF, BrainVision, EEGLAB and SNIRF, MNA projects with every file they hold or name, FreeSurfer surfaces, "
                       "parcellations, labels and volumes, source estimates (.stc, -stc.h5), MNE-Python's time-frequency power, spectra, cross-spectral "
                       "densities, source morphs and beamformers (HDF5), dipoles, electrodes and camera frames - and shows it in the file inspector and its view.",
        .kind = CommandKind::Dialog,
        .params = object_schema(JSONObject{{"file", JSONObject{{"type", "string"}, {"description", "The file."}}},
                                           {"kind", enum_schema(kind_names(), "Its kind; auto finds it from its name and content.", "auto")},
                                           {"subject", JSONObject{{"type", "string"}, {"default", ""}, {"description", "The subject a source estimate belongs to (an .stc does not name it; as MNE-Python's "
                                                                                                                       "stc.subject), or a transform or operator; empty: named by the file, else unknown for "
                                                                                                                       "an estimate (not drawn until analyze.file.subject names it) and the subject open for the "
                                                                                                                       "others."}}}},
                                {"file"}),
        .result = result_schema("{\"ids\": [...], \"kind\", \"subject\", \"estimate_shown\", \"notes\"}: the opened files, a project's members after it; "
                                "the subject of the first file and whether an estimate is shown; notes say what is not drawn and why"),
        .ui_hints = open_hints(),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"file", "MEG/sample/sample_audvis-ave.fif"}}, JSONObject{{"file", "study.mna"}, {"kind", "project"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string kindName = std::string(params["kind"].to_string("auto"));
            const AnalyzeFileKind kind = analyze_file_kind_from_name(kindName).value_or(AnalyzeFileKind::Unknown);
            Expected<std::vector<std::string>> opened = m_session.open_file(path_from_utf8(params["file"].to_std_string()), kind, params["subject"].to_std_string());
            if (!opened) {
                return std::unexpected(error_of(opened.error(), "analyze.file.open reads the kinds of analyze.file.inspect; give kind for a file named otherwise"));
            }
            const AnalyzeSession::File* first = m_session.file(opened->front());
            const AnalyzeEstimate* shown = m_session.estimate();
            const bool estimateShown = first != nullptr && shown != nullptr && shown->method == "file" &&
                (shown->files[0] == first->content->path || shown->files[1] == first->content->path);
            return JSONValue(JSONObject{{"ids", JSONArray::from_string_list(*opened)},
                                        {"kind", std::string(analyze_file_kind_name(first != nullptr ? first->content->kind : AnalyzeFileKind::Unknown))},
                                        {"subject", first != nullptr ? first->subject : std::string()},
                                        {"estimate_shown", estimateShown},
                                        {"notes", JSONArray::from_string_list(m_session.subject_notes())}});
        },
    });
    add(CommandEntry{
        .id = "analyze.file.subject",
        .label = "Name the subject of a file",
        .group = "File",
        .description = "Names the subject an opened file belongs to: a source estimate read from an .stc, which does not name it (as MNE-Python's "
                       "stc.subject; the other hemisphere's file too), a head to MRI transform or an operator. An estimate is drawn and a transform used "
                       "on its own subject's cortex alone; an estimate of the subject open shows, unless its sources are no vertices of that subject.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"id", JSONObject{{"type", "string"}, {"default", ""}, {"description", "The file's id (analyze.files); empty for the estimate file opened last that names no subject."}}},
                                           {"subject", JSONObject{{"type", "string"}, {"default", ""}, {"description", "The subject; empty for the subject open."}}}}),
        .result = result_schema("{\"id\", \"subject\", \"estimate_shown\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"subject", "sample"}}, JSONObject{{"id", "f3"}, {"subject", "fsaverage"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            std::string id = params["id"].to_std_string();
            if (id.empty()) {
                const auto& files = m_session.files();
                const auto unnamed = std::find_if(files.rbegin(), files.rend(), [](const AnalyzeSession::File& f) { return f.content->kind == AnalyzeFileKind::SourceEstimate && f.subject.empty(); });
                if (unnamed == files.rend()) {
                    return std::unexpected(CommandError{"not_found", "no estimate file without a subject is open", "give the file's id (analyze.files)"});
                }
                id = unnamed->id;
            }
            const std::string subject = params["subject"].to_std_string().empty() ? m_session.subject().name : params["subject"].to_std_string();
            if (subject.empty()) {
                return std::unexpected(CommandError{"invalid_params", "no subject is given and none is open", "give subject, or open it first (analyze.subject.open)"});
            }
            if (Expected<void> named = m_session.set_file_subject(id, subject); !named) {
                return std::unexpected(error_of(named.error(), "an estimate is drawn on the cortex of its own subject; the Morph step morphs it to another"));
            }
            const AnalyzeEstimate* shown = m_session.estimate();
            const AnalyzeSession::File* named = m_session.file(id);
            const bool estimateShown = named != nullptr && shown != nullptr && shown->method == "file" &&
                (shown->files[0] == named->content->path || shown->files[1] == named->content->path);
            return JSONValue(JSONObject{{"id", id}, {"subject", subject}, {"estimate_shown", estimateShown}});
        },
    });
    add(CommandEntry{
        .id = "analyze.file.close",
        .label = "Close file",
        .group = "File",
        .description = "Closes an opened file (a project with its files); an estimate made from it goes too.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"id", JSONObject{{"type", "string"}, {"description", "The file's id (analyze.files)."}}}}, {"id"}),
        .result = result_schema("{\"closed\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"id", "f1"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string id = params["id"].to_std_string();
            if (!m_session.close_file(id)) {
                return std::unexpected(CommandError{"not_found", std::format("no file '{}' is open", id), "analyze.files lists the opened files"});
            }
            return JSONValue(JSONObject{{"closed", id}});
        },
    });
    add(CommandEntry{
        .id = "analyze.file.select",
        .label = "Inspect file",
        .group = "File",
        .description = "Shows an opened file in the file inspector: its structure, metadata, channels and coordinate frames.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"id", JSONObject{{"type", "string"}, {"description", "The file's id (analyze.files)."}}}}, {"id"}),
        .result = result_schema("{\"selected\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"id", "f1"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string id = params["id"].to_std_string();
            if (!m_session.select_file(id)) {
                return std::unexpected(CommandError{"not_found", std::format("no file '{}' is open", id), "analyze.files lists the opened files"});
            }
            return JSONValue(JSONObject{{"selected", id}});
        },
    });
    add(CommandEntry{
        .id = "analyze.files",
        .label = "Opened files",
        .group = "File",
        .description = "The opened files with their ids, kinds and the project they came from.",
        .kind = CommandKind::Status,
        .params = object_schema(),
        .result = result_schema("{\"files\": [{\"id\", \"path\", \"name\", \"kind\", \"project\"}], \"selected\"}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            const JSONObject status = m_session.status();
            return JSONValue(JSONObject{{"files", status["files"]}, {"selected", status["selected"]}});
        },
    });
    add(CommandEntry{
        .id = "analyze.file.inspect",
        .label = "File report",
        .group = "File",
        .description = "What the file inspector shows of an opened file: its format, metadata, channels, coordinate frames and structure (the FIFF block and "
                       "tag tree, the MNA document tree or the parts of the file).",
        .kind = CommandKind::Status,
        .params = object_schema(JSONObject{{"id", JSONObject{{"type", "string"}, {"description", "The file's id; empty for the one shown."}, {"default", ""}}},
                                           {"structure", JSONObject{{"type", "boolean"}, {"description", "Whether the structure is included."}, {"default", true}}}}),
        .result = result_schema("{\"id\", \"path\", \"kind\", \"format\", \"facts\", \"frames\", \"channels\", \"structure\"}"),
        .effects = EffectObserve,
        .examples = {JSONObject{}, JSONObject{{"id", "f1"}, {"structure", false}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            std::string id = params["id"].to_std_string();
            if (id.empty()) {
                id = m_session.selected_file();
            }
            const AnalyzeSession::File* file = m_session.file(id);
            if (file == nullptr) {
                return std::unexpected(CommandError{"not_found", id.empty() ? "no file is open" : std::format("no file '{}' is open", id), "analyze.file.open opens one"});
            }
            JSONObject report = file->content->report.to_json(params["structure"].to_bool(true));
            report.insert("id", id);
            report.insert("path", utf8_from_path(file->content->path));
            return JSONValue(report);
        },
    });
    add(CommandEntry{
        .id = "analyze.subject.open",
        .label = "Open subject",
        .group = "File",
        .menu_path = "File/Open Subject\xE2\x80\xA6",
        .description = "Opens a FreeSurfer subject of SUBJECTS_DIR: its pial, white and inflated surfaces and the aparc parcellation; its T1 is read when the MRI "
                       "viewer first shows it. What belongs to another subject is not used on it: the estimate of another subject is not drawn (the Morph step "
                       "morphs it), its head to MRI transforms, operators and coregistration are not used; notes say what.",
        .kind = CommandKind::Dialog,
        .params = object_schema(JSONObject{{"subjects_dir", JSONObject{{"type", "string"}, {"description", "SUBJECTS_DIR, the folder of the subjects."}}},
                                           {"subject", JSONObject{{"type", "string"}, {"description", "The subject, a folder of SUBJECTS_DIR."}}}},
                                {"subjects_dir", "subject"}),
        .result = result_schema("{\"subject\", \"surfaces\", \"parcellation\", \"notes\"}: notes say what of another subject is no longer drawn or used"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"subjects_dir", "MNE-sample-data/subjects"}, {"subject", "sample"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            if (Expected<void> opened = m_session.open_subject(path_from_utf8(params["subjects_dir"].to_std_string()), params["subject"].to_std_string()); !opened) {
                return std::unexpected(error_of(opened.error(), "SUBJECTS_DIR holds one folder per subject with surf/ and label/"));
            }
            const AnalyzeSubject& subject = m_session.subject();
            return JSONValue(JSONObject{{"subject", subject.name},
                                        {"surfaces", static_cast<std::int64_t>(subject.surfaces.size())},
                                        {"parcellation", subject.aparc[0] != nullptr && subject.aparc[1] != nullptr},
                                        {"notes", JSONArray::from_string_list(m_session.subject_notes())}});
        },
    });
    CommandEntry sampleOpen{
        .id = "analyze.sample.open",
        .label = "Open the MNE sample data",
        .group = "File",
        .menu_path = "File/Open the MNE Sample Data",
        .description = "Opens the subject 'sample' of the MNE sample data with its auditory and visual responses, the MEG inverse operator and the head to MRI "
                       "transform, and shows the dSPM estimate (SNR 3) of the left auditory response at its peak, as the MNE-Python tutorial does.",
        .kind = CommandKind::Instant,
        .params = object_schema(JSONObject{{"folder", JSONObject{{"type", "string"}, {"description", "The folder of the MNE sample data (MNE-sample-data), e.g. one chosen in the "
                                                                                                     "browser; empty for the installed sample data."}}}}),
        .result = result_schema("{\"sample_data\", \"files\", \"peak\"}"),
        .effects = EffectConfigure,
    };
    // The files open on the application's thread, the dSPM estimate is computed off it and shown on it
    add_compute(std::move(sampleOpen), [this](const JSONObject& params) -> std::expected<viz::ComputePlan, CommandError> {
        if (const std::string folder = params["folder"].to_std_string(); !folder.empty()) {
            std::error_code error;
            if (!std::filesystem::exists(path_from_utf8(folder) / "MEG" / "sample" / "sample_audvis-ave.fif", error)) {
                return std::unexpected(CommandError{"not_found", std::format("{} holds no MEG/sample/sample_audvis-ave.fif", folder),
                                                    "Choose the folder MNE-sample-data, with MEG/sample and subjects/sample"});
            }
            m_sampleData = path_from_utf8(folder);
        } else if (m_sampleData.empty()) {
            m_sampleData = analyze_sample_data_dir();
        }
        if (m_sampleData.empty()) {
            return std::unexpected(CommandError{"not_found", "the MNE sample data is not installed",
                                                "Download it with mne.datasets.sample.data_path() or into resources/data/MNE-sample-data, or give its folder (folder)"});
        }
        m_session.clear();
        if (Expected<void> subject = m_session.open_subject(m_sampleData / "subjects", "sample"); !subject) {
            return std::unexpected(error_of(subject.error()));
        }
        const std::filesystem::path meg = m_sampleData / "MEG" / "sample";
        JSONArray files;
        for (const char* name : {"sample_audvis-ave.fif", "sample_audvis-meg-oct-6-meg-inv.fif", "sample_audvis_raw-trans.fif"}) {
            Expected<std::vector<std::string>> opened = m_session.open_file(meg / name);
            if (!opened) {
                return std::unexpected(error_of(opened.error()));
            }
            files.append(opened->front());
        }
        Expected<AnalyzeSession::EstimateRequest> planned = m_session.plan_estimate("dSPM", 3.0, 0);
        if (!planned) {
            return std::unexpected(error_of(planned.error(), apply_inverse_hint(m_session, planned.error(), 0, 3.0)));
        }
        return estimate_plan(std::move(*planned), [this, files](AnalyzeSession::EstimateState) -> CommandOutcome {
            m_session.set_step("results");
            const std::optional<AnalyzePeak> peak = m_session.peak();
            return JSONValue(JSONObject{{"sample_data", utf8_from_path(m_sampleData)}, {"files", files}, {"peak", peak ? JSONValue(peak->to_json()) : JSONValue(nullptr)}});
        });
    });
    add(CommandEntry{
        .id = "analyze.project.write",
        .label = "Write project",
        .group = "File",
        .menu_path = "File/Write MNA Project\xE2\x80\xA6",
        .description = "Writes an MNA project of the opened files: a .mna file references them, a .mnx container embeds them. An opened project keeps its "
                       "metadata and the files MNE Analyze does not show.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"file", JSONObject{{"type", "string"}, {"description", "The project file, .mna or .mnx."}}}}, {"file"}),
        .result = result_schema("{\"file\", \"files\"}"),
        .ui_hints = JSONObject{{"file_filters", JSONArray{JSONObject{{"name", "MNA projects"}, {"pattern", "mna;mnx"}}}}},
        .effects = EffectWriteFile,
        .examples = {JSONObject{{"file", "session.mna"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string file = params["file"].to_std_string();
            if (Expected<void> written = m_session.write_project(path_from_utf8(file)); !written) {
                return std::unexpected(error_of(written.error()));
            }
            return JSONValue(JSONObject{{"file", file}, {"files", static_cast<std::int64_t>(m_session.files().size())}});
        },
    });
}

//=============================================================================================================

void AnalyzeCommands::register_workflow_commands()
{
    add(CommandEntry{
        .id = "analyze.step",
        .label = "Go to step",
        .group = "Workflow",
        .description = "Goes to a step of the cookbook: Data, Anatomy, Alignment, Forward, Covariance, Inverse, Results, Labels, Morph, "
                       "Movie or Dipoles.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"step", enum_schema(step_ids(), "The step.")}}, {"step"}),
        .result = result_schema("{\"step\", \"available\", \"package\", \"summary\", \"python\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"step", "results"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string step = params["step"].to_std_string();
            if (!m_session.set_step(step)) {
                return std::unexpected(CommandError{"invalid_params", std::format("'{}' is no step", step), {}});
            }
            const auto found = std::ranges::find(analyze_steps(), step, &AnalyzeStep::id);
            return JSONValue(JSONObject{
                {"step", step}, {"available", found->available}, {"package", found->package}, {"summary", found->summary}, {"python", found->python}});
        },
    });
    CommandEntry applyInverse{
        .id = "analyze.results.apply_inverse",
        .label = "Compute source estimate",
        .group = "Results",
        .menu_path = "Results/Compute Source Estimate\xE2\x80\xA6",
        .description = "Applies the inverse operator opened last to a condition of the evoked responses opened last, as mne.minimum_norm.apply_inverse "
                       "(pick_ori None for the norm of the orientations or \"normal\" for the component normal to the cortex, lambda2 = 1/SNR^2, the "
                       "pre-stimulus mean subtracted), and shows the estimate on the cortex at its peak.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"method", enum_schema({"dSPM", "sLORETA", "MNE", "eLORETA"}, "The method.", "dSPM")},
                                           {"snr", JSONObject{{"type", "number"}, {"minimum", 0.1}, {"maximum", 100.0}, {"default", 3.0}, {"description", "The SNR; lambda2 = 1 / SNR^2."}}},
                                           {"condition", JSONObject{{"type", "integer"}, {"minimum", 0}, {"default", 0}, {"description", "The condition of the evoked responses."}}},
                                           {"baseline", JSONObject{{"type", "boolean"}, {"default", true}, {"description", "Subtract the mean before the stimulus."}}},
                                           {"pick_ori", enum_schema({"none", "normal"}, "none: the norm of the source orientations; normal: the component normal to the cortex (signed).", "none")}}),
        .result = result_schema("{\"method\", \"condition\", \"pick_ori\", \"sources\", \"samples\", \"peak\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{}, JSONObject{{"method", "sLORETA"}, {"snr", 3.0}, {"condition", 1}}, JSONObject{{"method", "dSPM"}, {"pick_ori", "normal"}}},
    };
    // eLORETA iterates for seconds, longer in slow builds: computed off the application's thread, so the window keeps
    // updating, and shown on it
    add_compute(std::move(applyInverse), [this](const JSONObject& params) -> std::expected<viz::ComputePlan, CommandError> {
        const int condition = static_cast<int>(params["condition"].to_integer(0));
        const double snr = params["snr"].to_double(3.0);
        Expected<AnalyzeSession::EstimateRequest> planned = m_session.plan_estimate(std::string(params["method"].to_string("dSPM")), snr, condition,
                                                                                    params["baseline"].to_bool(true), params["pick_ori"].to_std_string() == "normal");
        if (!planned) {
            CommandError error = error_of(planned.error(), apply_inverse_hint(m_session, planned.error(), condition, snr));
            // The window offers to add the projector
            if (std::string_view(planned.error().what()).starts_with(kAnalyzeEegReferenceMessage)) {
                error.code = "eeg_reference_missing";
            }
            return std::unexpected(error);
        }
        return estimate_plan(std::move(*planned), [this](AnalyzeSession::EstimateState replaced) -> CommandOutcome {
            const std::string stepBefore = m_session.step();
            m_session.set_step("results");
            // Undo and redo swap the estimate shown with the one kept here, with what goes with it
            auto kept = std::make_shared<AnalyzeSession::EstimateState>(std::move(replaced));
            m_application.history().push(viz::UndoableChange{.command = "analyze.results.apply_inverse",
                                                             .label = "Compute source estimate",
                                                             .undo =
                                                                 [this, kept, stepBefore]() {
                                                                     m_session.exchange_estimate(*kept);
                                                                     m_session.set_step(stepBefore);
                                                                     m_application.session().set_dirty();
                                                                 },
                                                             .redo =
                                                                 [this, kept]() {
                                                                     m_session.exchange_estimate(*kept);
                                                                     m_session.set_step("results");
                                                                     m_application.session().set_dirty();
                                                                 }});
            m_application.session().set_dirty();
            const AnalyzeEstimate& estimate = *m_session.estimate();
            const std::optional<AnalyzePeak> peak = m_session.peak();
            return JSONValue(JSONObject{{"method", estimate.method},
                                        {"condition", estimate.condition},
                                        {"pick_ori", estimate.normal ? "normal" : "none"},
                                        {"sources", static_cast<std::int64_t>(estimate.stc.data.rows())},
                                        {"samples", static_cast<std::int64_t>(estimate.stc.data.cols())},
                                        {"peak", peak ? JSONValue(peak->to_json()) : JSONValue(nullptr)}});
        });
    });
    add(CommandEntry{
        .id = "analyze.results.peak",
        .label = "Peak of the estimate",
        .group = "Results",
        .description = "Where the source estimate shown is largest after the stimulus: time, hemisphere, vertex, aparc label and position in MRI surface RAS.",
        .kind = CommandKind::Status,
        .params = object_schema(),
        .result = result_schema("{\"time\", \"sample\", \"hemisphere\", \"vertex\", \"value\", \"label\", \"position_mm\", \"frame\"}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            const std::optional<AnalyzePeak> peak = m_session.peak();
            if (!peak) {
                return std::unexpected(CommandError{"not_found", "no source estimate is shown", "analyze.results.apply_inverse makes one"});
            }
            return JSONValue(peak->to_json());
        },
    });
    add(CommandEntry{
        .id = "analyze.results.show_estimate",
        .label = "Show source estimate",
        .group = "Results",
        .description = "Shows the source estimate of an opened .stc file (both hemispheres when both are open), so that several estimates opened can "
                       "be switched between; undoable.",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"id", JSONObject{{"type", "string"}, {"description", "The id of an opened source estimate file (analyze.files)."}}}}, {"id"}),
        .result = result_schema("{\"id\", \"files\", \"sources\", \"samples\", \"peak\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"id", "f2"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string id = params["id"].to_std_string();
            Expected<AnalyzeSession::EstimateState> replaced = m_session.show_estimate_file(id);
            if (!replaced) {
                return std::unexpected(error_of(replaced.error(), "analyze.files lists the opened files; an .stc opens with analyze.file.open"));
            }
            auto kept = std::make_shared<AnalyzeSession::EstimateState>(std::move(*replaced));
            m_application.history().push(viz::UndoableChange{.command = "analyze.results.show_estimate",
                                                             .label = "Show source estimate",
                                                             .undo = [this, kept]() { m_session.exchange_estimate(*kept); },
                                                             .redo = [this, kept]() { m_session.exchange_estimate(*kept); }});
            m_application.session().set_dirty();
            const AnalyzeEstimate& estimate = *m_session.estimate();
            const std::optional<AnalyzePeak> peak = m_session.peak();
            JSONArray files;
            for (const std::filesystem::path& path : estimate.files) {
                if (!path.empty()) {
                    files.append(utf8_from_path(path.filename()));
                }
            }
            return JSONValue(JSONObject{{"id", id},
                                        {"files", files},
                                        {"sources", static_cast<std::int64_t>(estimate.stc.data.rows())},
                                        {"samples", static_cast<std::int64_t>(estimate.stc.data.cols())},
                                        {"peak", peak ? JSONValue(peak->to_json()) : JSONValue(nullptr)}});
        },
    });
    add(CommandEntry{
        .id = "analyze.pick",
        .label = "Pick a vertex",
        .group = "Results",
        .description = "Picks a vertex of the subject's cortex, as a click on the brain does: its aparc label, its position in MRI surface RAS and scanner RAS, "
                       "its voxel of the T1 and the value of the estimate there; the MRI crosshair moves to it.",
        .kind = CommandKind::Interactive,
        .params = object_schema(JSONObject{{"hemisphere", enum_schema({"lh", "rh"}, "The hemisphere.")},
                                           {"vertex", JSONObject{{"type", "integer"}, {"minimum", 0}, {"description", "The vertex of the subject's surfaces."}}}},
                                {"hemisphere", "vertex"}),
        .result = result_schema("{\"hemisphere\", \"vertex\", \"surface\", \"label\", \"position_mm\", \"frame\", \"scanner_ras_mm\", \"voxel\", \"value\"}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{{"hemisphere", "lh"}, {"vertex", 0}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            Expected<AnalyzePick> picked = m_session.pick(params["hemisphere"].to_std_string() == "rh" ? 1 : 0, static_cast<int>(params["vertex"].to_integer(0)));
            if (!picked) {
                return std::unexpected(error_of(picked.error(), "open a subject first (analyze.subject.open)"));
            }
            return JSONValue(picked->to_json());
        },
    });
    add(CommandEntry{
        .id = "analyze.status",
        .label = "Session status",
        .group = "Workflow",
        .description = "The session: subject, opened files, step, the estimate with its peak, the pick and the view state.",
        .kind = CommandKind::Status,
        .params = object_schema(),
        .result = result_schema("{\"subject\", \"files\", \"selected\", \"step\", \"view\", \"head_to_mri\", \"estimate\", \"peak\", \"pick\"}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome { return JSONValue(m_session.status()); },
    });
}

//=============================================================================================================

void AnalyzeCommands::register_view_commands()
{
    add_view(CommandEntry{.id = "analyze.view.surface",
                          .label = "Cortical surface",
                          .menu_path = "View/Surface",
                          .description = "Shows the cortex as one of the subject's FreeSurfer surfaces: pial, white matter, inflated, sphere, orig "
                                         "(the white matter before smoothing) or smoothwm. The inflated and sphere surfaces lie outside the head: what is "
                                         "placed in the MRI is shown with the others.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"surface", enum_schema(analyze_surface_types(), "The surface.")}}, {"surface"}),
                          .examples = {JSONObject{{"surface", "pial"}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 view.surface = params["surface"].to_std_string();
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.hemisphere",
                          .label = "Hemispheres",
                          .menu_path = "View/Hemispheres",
                          .description = "Shows both hemispheres, or the left or right one alone.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"hemisphere", enum_schema({"both", "lh", "rh"}, "What is shown.")}}, {"hemisphere"}),
                          .examples = {JSONObject{{"hemisphere", "lh"}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 view.hemisphere = params["hemisphere"].to_std_string();
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.preset",
                          .label = "View direction",
                          .menu_path = "View/Direction",
                          .description = "Looks at the brain from a direction, as MNE-Python's views: lateral and medial of the hemisphere shown (the left one for "
                                         "both), dorsal, ventral, rostral or caudal.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"preset", enum_schema(analyze_view_directions(), "The direction.")}}, {"preset"}),
                          .examples = {JSONObject{{"preset", "lateral"}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 view.preset = params["preset"].to_std_string();
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.time",
                          .label = "Time point",
                          .description = "Shows the estimate, the evoked responses and the field at a time, in seconds after the stimulus.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"time", JSONObject{{"type", "number"}, {"minimum", -10.0}, {"maximum", 1000.0}, {"x-unit", "s"}, {"description", "The time."}}}},
                                                  {"time"}),
                          .ui_hints = JSONObject{{"time", JSONObject{{"widget", "slider"}, {"minimum", -0.2}, {"maximum", 0.5}, {"step", 0.001}}}},
                          .examples = {JSONObject{{"time", 0.1}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 view.time = params["time"].to_double(view.time);
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.playback",
                          .label = "Playback",
                          .menu_path = "View/Playback",
                          .description = "Plays the source estimate (else the evoked responses and their field) through time: plays or pauses, at a speed of "
                                         "0.25 to 4, in real time (the time runs at the speed in seconds a second, in fractions of a sample) or 30 samples a "
                                         "second times the speed, and starts over at the end (loop) or stops there. Each parameter given changes.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"playing", JSONObject{{"type", "boolean"}, {"description", "Whether the time runs."}}},
                                                             {"speed", JSONObject{{"type", "number"}, {"minimum", 0.25}, {"maximum", 4.0}, {"description", "The speed, 0.25 to 4."}}},
                                                             {"realtime", JSONObject{{"type", "boolean"}, {"description", "Real time; else 30 samples a second times the speed."}}},
                                                             {"loop", JSONObject{{"type", "boolean"}, {"description", "Start over at the end; else stop there."}}}}),
                          .ui_hints = JSONObject{{"speed", JSONObject{{"widget", "slider"}, {"minimum", 0.25}, {"maximum", 4.0}, {"step", 0.25}}}},
                          .examples = {JSONObject{{"playing", true}}, JSONObject{{"speed", 0.5}, {"realtime", true}}, JSONObject{{"playing", false}}}},
             [this](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 if (params.empty()) {
                     return std::unexpected(CommandError{"invalid_params", "give playing, speed, realtime or loop", {}});
                 }
                 const double speed = params["speed"].to_double(view.speed);
                 if (speed < 0.25 || speed > 4.0) {
                     return std::unexpected(CommandError{"invalid_params", std::format("the speed is 0.25 to 4, not {:g}", speed), {}});
                 }
                 view.speed = speed;
                 view.realtime = params["realtime"].to_bool(view.realtime);
                 view.loop = params["loop"].to_bool(view.loop);
                 view.playing = params["playing"].to_bool(view.playing);
                 if (view.playing) {
                     const std::optional<AnalyzeTimeline> times = m_session.timeline();
                     if (!times) {
                         return std::unexpected(CommandError{"not_found", "there is nothing to play: no source estimate and no evoked responses",
                                                             "analyze.results.apply_inverse computes an estimate; analyze.file.open opens an .stc or -ave.fif"});
                     }
                     // Played to its end without loop, it starts again at the beginning
                     if (view.time >= times->tmax - 0.5 * times->tstep && !view.loop) {
                         view.time = times->tmin;
                     }
                 }
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.thresholds",
                          .label = "Colour thresholds",
                          .description = "Sets the thresholds of the estimate's colours (lower, middle, upper), or makes them automatic: the 96th, 97.5th and "
                                         "99.95th percentile of the estimate, as MNE-Python's clim='auto'. With a two-sided colour map they are those of "
                                         "|estimate| (pos_lims): -upper to upper spans the map, between -lower and lower is transparent.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"auto", JSONObject{{"type", "boolean"}, {"default", false}, {"description", "Automatic thresholds."}}},
                                                             {"min", JSONObject{{"type", "number"}, {"minimum", 0.0}, {"default", 0.0}, {"description", "Lower threshold."}}},
                                                             {"mid", JSONObject{{"type", "number"}, {"minimum", 0.0}, {"default", 0.0}, {"description", "Middle threshold."}}},
                                                             {"max", JSONObject{{"type", "number"}, {"minimum", 0.0}, {"default", 0.0}, {"description", "Upper threshold."}}}}),
                          .examples = {JSONObject{{"auto", true}}, JSONObject{{"min", 3.0}, {"mid", 6.0}, {"max", 12.0}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 if (params["auto"].to_bool(false)) {
                     view.auto_thresholds = true;
                     return view;
                 }
                 const double low = params["min"].to_double(0.0);
                 const double mid = params["mid"].to_double(0.0);
                 const double high = params["max"].to_double(0.0);
                 if (!(low <= mid && mid <= high && high > 0.0)) {
                     return std::unexpected(CommandError{"invalid_params", "the thresholds must rise: min <= mid <= max, max > 0", {}});
                 }
                 view.auto_thresholds = false;
                 view.thresholds = {low, mid, high};
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.colormap",
                          .label = "Colour map",
                          .menu_path = "View/Colour Map",
                          .description = "The colour map of the source estimate: auto (MNE-Python's colormap='auto': the two-sided mne for an estimate "
                                         "with negative values such as pick_ori normal, else hot), or every map of mne_viz by matplotlib's name, "
                                         "MNE-Python's first (hot, mne, RdBu_r, coolwarm, viridis, magma, inferno, plasma, cividis, Reds and Blues), then "
                                         "jet, bone, cool, viridis_r and MNE-C's red_blue, hot_negative_1 and hot_negative_2. The two-sided maps (mne, "
                                         "RdBu_r, coolwarm, red_blue) colour the sign; the others colour the values from the lower threshold up.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"colormap", enum_schema(source_colormap_names(), "The colour map.")}}, {"colormap"}),
                          .ui_hints = JSONObject{{"colormap", JSONObject{{"widget", "colormap"}}}},
                          .examples = {JSONObject{{"colormap", "mne"}}, JSONObject{{"colormap", "RdBu_r"}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 view.colormap = params["colormap"].to_std_string();
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.layer",
                          .label = "Show or hide a layer",
                          .description = "Shows or hides a layer of the brain scene: cortex, annotation, estimate, dipoles, sensors, digitizer, helmet, bem, "
                                         "source_space, field, mri, electrodes or video. Objects in head coordinates appear only with a head to MRI transform.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"layer", enum_schema(analyze_layer_names(), "The layer.")},
                                                             {"visible", JSONObject{{"type", "boolean"}, {"description", "Whether it is shown."}}}},
                                                  {"layer", "visible"}),
                          .examples = {JSONObject{{"layer", "annotation"}, {"visible", true}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 view.layers[params["layer"].to_std_string()] = params["visible"].to_bool(true);
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.views",
                          .label = "Several views",
                          .menu_path = "View/Views",
                          .description = "Splits the brain tile into 1 to 4 views of the same scene, each with its own camera (a drag turns the view under "
                                         "the pointer) and its own direction (analyze.view.viewport).",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"count", JSONObject{{"type", "integer"}, {"minimum", 1}, {"maximum", 4}, {"description", "The number of views."}}}}, {"count"}),
                          .examples = {JSONObject{{"count", 4}}, JSONObject{{"count", 1}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 const auto count = static_cast<int>(params["count"].to_integer(1));
                 if (count < 1 || count > 4) {
                     return std::unexpected(CommandError{"invalid_params", std::format("1 to 4 views, not {}", count), {}});
                 }
                 view.views = count;
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.viewport",
                          .label = "Direction of a view",
                          .description = "The direction one of several views looks from (analyze.view.views), as analyze.view.preset for the single view.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"index", JSONObject{{"type", "integer"}, {"minimum", 0}, {"maximum", 3}, {"description", "The view, 0 to 3."}}},
                                                             {"preset", enum_schema(analyze_view_directions(), "The direction.")}},
                                                  {"index", "preset"}),
                          .examples = {JSONObject{{"index", 1}, {"preset", "dorsal"}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 const auto index = static_cast<int>(params["index"].to_integer(0));
                 if (index < 0 || index > 3) {
                     return std::unexpected(CommandError{"invalid_params", std::format("the views are 0 to 3, not {}", index), {}});
                 }
                 view.viewport_presets.at(static_cast<std::size_t>(index)) = params["preset"].to_std_string();
                 return view;
             });
    add(CommandEntry{
        .id = "analyze.connectivity.compute",
        .label = "Compute connectivity",
        .group = "Labels",
        .menu_path = "Labels/Compute Connectivity",
        .description = "The functional connectivity of the label time courses of the Labels step (the first mode of each label), computed with "
                       "mne_connectivity: COR (Pearson correlation), XCOR, PLV, PLI, WPLI, COH or IMAGCOH; shown as a network whose nodes lie at "
                       "the centroids of the labels on the white matter surface (layer network, analyze.view.network).",
        .kind = CommandKind::Command,
        .params = object_schema(JSONObject{{"method", enum_schema({"COR", "XCOR", "PLV", "PLI", "WPLI", "COH", "IMAGCOH"}, "The method.", "COR")}}),
        .result = result_schema("{\"method\", \"nodes\", \"edges\", \"labels\", \"pairs\": [{\"a\", \"b\", \"weight\"}]}"),
        .effects = EffectConfigure,
        .examples = {JSONObject{}, JSONObject{{"method", "PLV"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const std::string method(params["method"].to_string("COR"));
            if (Expected<void> made = m_session.compute_network(method); !made) {
                return std::unexpected(error_of(made.error(), "analyze.labels.time_courses gives the time courses of two labels or more first"));
            }
            const ConnectivityNetwork& network = *m_session.network();
            const Eigen::MatrixXd weights = network.connectivity_matrix();
            // Each pair of labels once, with the weight of its edge
            const std::vector<std::string>& labels = m_session.label_courses()->labels;
            JSONArray pairs;
            for (Eigen::Index a = 0; a < weights.rows(); ++a) {
                for (Eigen::Index b = a + 1; b < weights.cols(); ++b) {
                    pairs.append(JSONObject{{"a", labels.at(static_cast<std::size_t>(a))}, {"b", labels.at(static_cast<std::size_t>(b))}, {"weight", weights(a, b)}});
                }
            }
            return JSONValue(JSONObject{{"method", method},
                                        {"nodes", static_cast<std::int64_t>(network.nodes().size())},
                                        {"edges", static_cast<std::int64_t>(network.edges().size())},
                                        {"labels", JSONArray::from_string_list(labels)},
                                        {"pairs", pairs}});
        },
    });
    add_view(CommandEntry{.id = "analyze.view.network",
                          .label = "Connectivity network",
                          .description = "How the connectivity network is shown: the edges of at least a fraction (0 to 1) of the strongest, in a colour "
                                         "map of mne_viz. Each parameter given changes; the network layer (analyze.view.layer) shows or hides it.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"threshold", JSONObject{{"type", "number"}, {"minimum", 0.0}, {"maximum", 1.0}, {"description", "The edges shown."}}},
                                                             {"colormap", enum_schema(viz::colormap_names(), "The colour map of the edges.")}}),
                          .ui_hints = JSONObject{{"colormap", JSONObject{{"widget", "colormap"}}}},
                          .examples = {JSONObject{{"threshold", 0.8}}, JSONObject{{"colormap", "plasma"}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 if (params.empty()) {
                     return std::unexpected(CommandError{"invalid_params", "give threshold or colormap", {}});
                 }
                 const double threshold = params["threshold"].to_double(view.network_threshold);
                 if (threshold < 0.0 || threshold > 1.0) {
                     return std::unexpected(CommandError{"invalid_params", std::format("the threshold is 0 to 1, not {:g}", threshold), {}});
                 }
                 view.network_threshold = threshold;
                 view.network_colormap = std::string(params["colormap"].to_string(view.network_colormap));
                 return view;
             });
    const std::vector<std::string> shadings{"standard", "holographic", "anatomical", "xray"};
    add_view(CommandEntry{.id = "analyze.view.shading",
                          .label = "Surface shading",
                          .menu_path = "View/Shading",
                          .description = "Shades the cortex or the BEM surfaces: standard (lit), holographic (glass with bright edges), anatomical "
                                         "(curvature) or xray (see-through).",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"target", enum_schema({"cortex", "bem"}, "What is shaded.")}, {"shading", enum_schema(shadings, "The shading.")}},
                                                  {"target", "shading"}),
                          .examples = {JSONObject{{"target", "cortex"}, {"shading", "anatomical"}}, JSONObject{{"target", "bem"}, {"shading", "standard"}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 (params["target"].to_std_string() == "bem" ? view.bem_shading : view.cortex_shading) = params["shading"].to_std_string();
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.bem_layer",
                          .label = "BEM layer",
                          .description = "Shows or hides one layer of the BEM: the head (scalp), the outer skull or the inner skull. The bem layer "
                                         "(analyze.view.layer) shows or hides them all.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"layer", enum_schema({"head", "outer_skull", "inner_skull"}, "The layer.")},
                                                             {"visible", JSONObject{{"type", "boolean"}, {"description", "Whether it is shown."}}}},
                                                  {"layer", "visible"}),
                          .examples = {JSONObject{{"layer", "head"}, {"visible", false}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 return set_flag(std::move(view), &AnalyzeViewState::bem_layers, params["layer"].to_std_string(), params["visible"].to_bool(true));
             });
    add_view(CommandEntry{.id = "analyze.view.bem_color",
                          .label = "BEM colour",
                          .description = "Colours the BEM layers each in its own colour (head red-brown, outer skull green, inner skull blue) or all in "
                                         "one fixed bone colour.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"color", enum_schema({"layers", "fixed"}, "Each layer its colour, or one fixed colour.")}}, {"color"}),
                          .examples = {JSONObject{{"color", "fixed"}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 view.bem_color = params["color"].to_std_string();
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.sensors",
                          .label = "Sensors by type",
                          .description = "Shows or hides the MEG or the EEG sensors of the measurement; the sensors layer (analyze.view.layer) shows "
                                         "or hides them all.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"type", enum_schema({"meg", "eeg"}, "The sensor type.")},
                                                             {"visible", JSONObject{{"type", "boolean"}, {"description", "Whether it is shown."}}}},
                                                  {"type", "visible"}),
                          .examples = {JSONObject{{"type", "eeg"}, {"visible", false}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 return set_flag(std::move(view), &AnalyzeViewState::sensor_types, params["type"].to_std_string(), params["visible"].to_bool(true));
             });
    add_view(CommandEntry{.id = "analyze.view.digitizer",
                          .label = "Digitizer points by kind",
                          .description = "Shows or hides the digitized points of one kind: the cardinal points (nasion, LPA, RPA), the HPI coils, the "
                                         "EEG electrodes or the extra head shape points; the digitizer layer (analyze.view.layer) shows or hides them all.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"kind", enum_schema({"cardinal", "hpi", "eeg", "extra"}, "The kind.")},
                                                             {"visible", JSONObject{{"type", "boolean"}, {"description", "Whether it is shown."}}}},
                                                  {"kind", "visible"}),
                          .examples = {JSONObject{{"kind", "extra"}, {"visible", false}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 return set_flag(std::move(view), &AnalyzeViewState::digitizer_kinds, params["kind"].to_std_string(), params["visible"].to_bool(true));
             });
    add_view(CommandEntry{.id = "analyze.view.field",
                          .label = "Sensor field",
                          .description = "What the field layer shows of the evoked responses at the time shown, interpolated as "
                                         "mne.make_field_map(origin=\"auto\", mode=\"accurate\") onto the surfaces it takes: the MEG field on the helmet "
                                         "or on the subject's scalp, the EEG field on the scalp (one field at a time on the scalp), with the 21 contour "
                                         "lines of MNE-Python or without. Each parameter given changes; the field layer (analyze.view.layer) shows or hides it.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"meg", JSONObject{{"type", "boolean"}, {"description", "Whether the MEG field is shown."}}},
                                                             {"eeg", JSONObject{{"type", "boolean"}, {"description", "Whether the EEG field is shown (on the scalp)."}}},
                                                             {"meg_surface", enum_schema({"helmet", "scalp"}, "Where the MEG field is shown.")},
                                                             {"contours", JSONObject{{"type", "boolean"}, {"description", "Whether contour lines are drawn."}}}}),
                          .examples = {JSONObject{{"eeg", true}}, JSONObject{{"meg_surface", "scalp"}, {"contours", false}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 if (params.empty()) {
                     return std::unexpected(CommandError{"invalid_params", "give meg, eeg, meg_surface or contours", {}});
                 }
                 view.field_meg = params["meg"].to_bool(view.field_meg);
                 view.field_eeg = params["eeg"].to_bool(view.field_eeg);
                 view.field_meg_surface = std::string(params["meg_surface"].to_string(view.field_meg_surface));
                 view.field_contours = params["contours"].to_bool(view.field_contours);
                 // The scalp shows one field: what was asked for now takes it from the other
                 if (view.field_meg && view.field_eeg && view.field_meg_surface == "scalp") {
                     if (params.contains("eeg") && params.contains("meg_surface")) {
                         return std::unexpected(CommandError{"invalid_params", "the MEG and the EEG field cannot both lie on the scalp", "show the MEG field on the helmet"});
                     }
                     if (params.contains("meg_surface")) {
                         view.field_eeg = false;
                     } else {
                         view.field_meg_surface = "helmet";
                     }
                 }
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.condition",
                          .label = "Evoked condition",
                          .description = "The condition of the evoked responses shown.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"condition", JSONObject{{"type", "integer"}, {"minimum", 0}, {"description", "Its index."}}}}, {"condition"}),
                          .examples = {JSONObject{{"condition", 1}}}},
             [this](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 const int condition = static_cast<int>(params["condition"].to_integer(0));
                 const AnalyzeSession::File* evoked = m_session.latest(AnalyzeFileKind::Evoked);
                 if (evoked == nullptr || condition >= std::ssize(evoked->content->evoked->evoked)) {
                     return std::unexpected(CommandError{"invalid_params", std::format("there is no condition {}", condition), "analyze.file.inspect lists them"});
                 }
                 view.condition = condition;
                 return view;
             });
    add_view(CommandEntry{.id = "analyze.view.crosshair",
                          .label = "MRI crosshair",
                          .description = "Moves the crosshair of the MRI viewer to a point in MRI surface RAS, in millimetres.",
                          .kind = CommandKind::Command,
                          .params = object_schema(JSONObject{{"x", JSONObject{{"type", "number"}, {"x-unit", "mm"}, {"description", "Right."}}},
                                                             {"y", JSONObject{{"type", "number"}, {"x-unit", "mm"}, {"description", "Anterior."}}},
                                                             {"z", JSONObject{{"type", "number"}, {"x-unit", "mm"}, {"description", "Superior."}}}},
                                                  {"x", "y", "z"}),
                          .examples = {JSONObject{{"x", -50.0}, {"y", -20.0}, {"z", 5.0}}}},
             [](const JSONObject& params, AnalyzeViewState view) -> std::expected<AnalyzeViewState, CommandError> {
                 view.crosshair = {params["x"].to_double(0.0) / 1000.0, params["y"].to_double(0.0) / 1000.0, params["z"].to_double(0.0) / 1000.0};
                 return view;
             });
    add(CommandEntry{
        .id = "analyze.view.state",
        .label = "View state",
        .group = "View",
        .description = "What the views show: surface, hemispheres, direction, time, thresholds in effect, colour map, layers, condition and crosshair.",
        .kind = CommandKind::Status,
        .params = object_schema(),
        .result = result_schema("{\"surface\", \"hemisphere\", \"preset\", \"time\", \"thresholds\", \"thresholds_in_effect\", \"colormap\", \"colormap_shown\" (auto resolved), "
                                "\"two_sided\", \"layers\", \"crosshair\", \"condition\"}"),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            JSONObject state = m_session.view().to_json();
            const std::array<double, 3> limits = m_session.effective_thresholds();
            state.insert("thresholds_in_effect", JSONArray{limits[0], limits[1], limits[2]});
            const std::string shown = m_session.shown_colormap();
            state.insert("colormap_shown", shown);
            state.insert("two_sided", viz::is_two_sided_colormap(shown));
            state.insert("surface_label", surface_label(m_session.view().surface));
            return JSONValue(state);
        },
    });
}
