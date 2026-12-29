//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     inspect_profile.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MNE Inspect as a profile of MNE Analyze: description, read-only registry, window and hand-over.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "inspect_profile.h"
#include "inspect_library_commands.h"

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <format>
#include <system_error>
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

#if defined(_WIN32)
constexpr std::string_view kExecutableSuffix = ".exe";
#else
constexpr std::string_view kExecutableSuffix = "";
#endif

/** The effects MNE Inspect's commands may have: reading, changing what is shown, and the person's grant of agents. */
constexpr std::uint32_t kViewerEffects = EffectObserve | EffectConfigure | EffectConsent;

/** The commands of the analysis, which MNE Analyze has and MNE Inspect leaves to it: a prefix ends with '.'. */
constexpr std::array<std::string_view, 16> kAnalysis = {"analyze.step",
                                                        "analyze.decode.",
                                                        "analyze.sample.open",
                                                        "analyze.anatomy.",
                                                        "analyze.coreg.",
                                                        "analyze.forward.",
                                                        "analyze.covariance.",
                                                        "analyze.inverse.",
                                                        "analyze.morph.",
                                                        "analyze.movie.",
                                                        "analyze.dipoles.fit",
                                                        "analyze.dipoles.music",
                                                        "analyze.dipoles.refit",
                                                        "analyze.results.apply_inverse",
                                                        "analyze.labels.time_courses",
                                                        "analyze.connectivity."};

/** @return What effects beyond the viewer's do, for the error of a withheld command. */
std::string effects_text(std::uint32_t effects)
{
    std::vector<std::string> parts;
    if ((effects & EffectWriteFile) != 0U) {
        parts.emplace_back("writes files");
    }
    if ((effects & EffectNetwork) != 0U) {
        parts.emplace_back("talks to the network");
    }
    if ((effects & (EffectAcquire | EffectRecord | EffectStimulate)) != 0U) {
        parts.emplace_back("drives a device");
    }
    std::string text;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        text += (i == 0 ? "" : (i + 1 == parts.size() ? " and " : ", ")) + parts[i];
    }
    return text;
}

/** @return The executable of @p application in @p bin_dir: plain, or in its macOS application bundle; empty if none. */
std::filesystem::path locate(const std::filesystem::path& bin_dir, const std::string& application)
{
    std::error_code error;
    const std::filesystem::path plain = bin_dir / (application + std::string(kExecutableSuffix));
    if (std::filesystem::is_regular_file(plain, error)) {
        return plain;
    }
    const std::filesystem::path bundled = bin_dir / (application + ".app") / "Contents" / "MacOS" / application;
    if (std::filesystem::is_regular_file(bundled, error)) {
        return bundled;
    }
    return {};
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

viz::ApplicationDescription mne::inspect_application_description()
{
    viz::ApplicationDescription description;
    description.program = "mne_inspect";
    description.title = "MNE Inspect";
    description.component = "mne_inspect";
    description.version = "3.0.0";
    description.summary = kInspectBrowser ? "  Read-only viewer for local files and folders, including BIDS datasets.\n"
                                          : "  The quick viewer of every file MNE reads, beside MNE Analyze: opens raw data, evoked responses, estimates, MRI, surfaces,\n"
                                            "  BEM, transforms, forward and inverse solutions at once, and hands them over to MNE Analyze or MNE Browse. It writes nothing\n"
                                            "  into the data: a library's flags, stars and notes are kept in the user's settings.\n";
    description.icon_png = inspect_icon_png();
    description.project_argument = "file";
    description.project_help = kInspectBrowser ? "open local files side by side" : "open these files (any kind MNE reads) and FreeSurfer subject folders, side by side";
    description.accent = viz::ThemeAccent::Gold;
    return description;
}

//=============================================================================================================

AnalyzeWindowProfile mne::inspect_window_profile()
{
    AnalyzeWindowProfile profile;
    profile.title = "MNE Inspect";
    profile.cookbook = false;
    if (kInspectBrowser) {
        profile.summary = "View a local file or preview a small folder or BIDS dataset. Files stay in this page's memory, read-only.";
    } else {
        profile.summary = "A quick look at every file MNE reads in the view that suits it, read-only, handed over to MNE Analyze or MNE Browse.";
        profile.find_subject = true;
        profile.file_actions = {"inspect.handover.analyze", "inspect.handover.browse"};
        // Desktop opens groups of files beside their subject. The browser uses the viewer's content-based layout.
        profile.layout = R"({"version": 1, "focus": "library", "maximised": "", "detached": [],
 "root": {"split": "horizontal", "weights": [0.12, 0.66, 0.22], "children": [
   {"tabs": ["files"], "active": 0},
   {"tabs": ["library", "compare", "brain", "inspect", "raw"], "active": 0},
   {"split": "vertical", "weights": [0.52, 0.48], "children": [{"tabs": ["mri"], "active": 0}, {"tabs": ["evoked", "labels", "dipoles"], "active": 0}]}]}})";
    }
    return profile;
}

//=============================================================================================================

std::optional<CommandError> mne::inspect_admission(const CommandEntry& entry)
{
    const std::string_view id = entry.id;
    // Sessions and SUBJECTS_DIR refer to desktop paths. The page has no process launcher or control channel.
    if (kInspectBrowser) {
        const bool desktopPath = id == "app.open" || id == "analyze.subject.open" || id == "app.reveal_installation";
        const bool external = id.starts_with("inspect.handover.") || id.starts_with("app.update.") || id == "app.help" || id.starts_with("app.link.");
        if (desktopPath || external || (entry.effects & EffectConsent) != 0U) {
            return CommandError{"desktop_only", std::format("'{}' is not available in the browser", id), "Use the desktop application instead."};
        }
    }
    // The one permission to write on desktop: the library's flags, stars and notes in the user's settings
    const bool annotating = !kInspectBrowser && std::ranges::find(InspectLibraryCommands::kAnnotationWriters, entry.id) != InspectLibraryCommands::kAnnotationWriters.end();
    const std::uint32_t allowed = annotating ? (kViewerEffects | EffectWriteFile) : kViewerEffects;
    if ((entry.effects & ~allowed) != 0U) {
        return CommandError{"read_only",
                            std::format("MNE Inspect only views files: '{}' {}", entry.id, effects_text(entry.effects & ~kViewerEffects)),
                            kInspectBrowser ? "Use the desktop application instead." : "Continue in MNE Analyze (inspect.handover.analyze) to do it there."};
    }
    const bool analysis = std::ranges::any_of(kAnalysis, [id](std::string_view part) { return part.ends_with('.') ? id.starts_with(part) : id == part; });
    if (analysis) {
        return CommandError{"analysis_only",
                            std::format("'{}' is a step of the analysis; MNE Inspect only views files", entry.id),
                            kInspectBrowser ? "Open the files separately in MNE Analyze." : "Continue in MNE Analyze (inspect.handover.analyze), which has the cookbook."};
    }
    return std::nullopt;
}

//=============================================================================================================

std::filesystem::path mne::inspect_bin_dir()
{
    const std::filesystem::path dir = executable_dir();
    // bin/mne_inspect.app/Contents/MacOS: the programs lie beside the bundle
    if (dir.filename() == "MacOS" && dir.parent_path().filename() == "Contents" && dir.parent_path().parent_path().extension() == ".app") {
        return dir.parent_path().parent_path().parent_path();
    }
    return dir;
}

//=============================================================================================================

std::vector<std::string> InspectHandover::arguments() const
{
    std::vector<std::string> list;
    list.reserve(files.size());
    for (const std::filesystem::path& file : files) {
        list.push_back(utf8_from_path(file));
    }
    return list;
}

//=============================================================================================================

std::expected<InspectHandover, CommandError> mne::inspect_handover(std::string_view application, const AnalyzeSession& session, const std::filesystem::path& bin_dir)
{
    InspectHandover handover;
    handover.application = std::string(application);
    if (application == "mne_analyze") {
        if (session.files().empty() && session.subject().empty()) {
            return std::unexpected(CommandError{"nothing_open", "no file is open to continue with", "open a file first (analyze.file.open)"});
        }
        // The subject first, so the files land on its cortex; a project brings its members itself
        if (!session.subject().empty()) {
            handover.files.push_back(session.subject().subjects_dir / path_from_utf8(session.subject().name));
        }
        for (const AnalyzeSession::File& file : session.files()) {
            if (file.project.empty()) {
                handover.files.push_back(file.content->path);
            }
        }
    } else if (application == "mne_browse") {
        const AnalyzeSession::File* selected = session.file(session.selected_file());
        const AnalyzeSession::File* raw = selected != nullptr && selected->content->kind == AnalyzeFileKind::Raw ? selected : session.latest(AnalyzeFileKind::Raw);
        if (raw == nullptr) {
            return std::unexpected(CommandError{"no_raw", "no raw data is open to browse", "open a raw recording (.fif, .edf, .bdf, .vhdr) first"});
        }
        handover.files.push_back(raw->content->path);
    } else {
        return std::unexpected(CommandError{"unknown_application", std::format("MNE Inspect hands over to mne_analyze or mne_browse, not '{}'", application), {}});
    }
    handover.program = locate(bin_dir, handover.application);
    if (handover.program.empty()) {
        return std::unexpected(CommandError{"not_installed", std::format("{} is not installed beside MNE Inspect in {}", handover.application, utf8_from_path(bin_dir)),
                                            "install MNE-CPP with its applications"});
    }
    return handover;
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

InspectCommands::InspectCommands(viz::Application& application, const AnalyzeSession& session, std::filesystem::path bin_dir)
: m_application(application)
, m_session(session)
, m_binDir(bin_dir.empty() ? inspect_bin_dir() : std::move(bin_dir))
{
    add_handover("inspect.handover.analyze", "mne_analyze", "Continue in MNE Analyze",
                 "Starts MNE Analyze with the subject and every file opened here, to analyze them along the cookbook; MNE Inspect stays open.");
    add_handover("inspect.handover.browse", "mne_browse", "Open in MNE Browse",
                 "Starts MNE Browse with the raw data shown in the File contents tile (else the last raw data opened), to mark bad channels, filter, find events, "
                 "average and save; MNE Inspect stays open.");
}

//=============================================================================================================

void InspectCommands::add_handover(std::string id, std::string application, std::string label, std::string description)
{
    CommandEntry entry;
    entry.id = std::move(id);
    entry.label = label;
    entry.group = "Continue";
    entry.menu_path = "File/" + label;
    entry.description = std::move(description);
    entry.kind = CommandKind::Instant;
    entry.params = JSONObject{
        {"type", "object"},
        {"properties", JSONObject{{"launch", JSONObject{{"type", "boolean"}, {"default", true}, {"description", "Whether to start the program; false only says how it would be started. Nothing starts while MNE_CPP_OPEN_URLS is 0 (tests, workflow runs)."}}}}},
        {"additionalProperties", false}};
    entry.result = JSONObject{{"type", "object"}, {"description", "{\"application\", \"program\", \"arguments\", \"launched\", \"pid\"}"}};
    // Starting another program changes nothing here and writes nothing, but acts beyond observing (D40)
    entry.effects = EffectConfigure;
    // An example starts no program: what scripts, agents and the tests run from the registry opens no window
    entry.examples = {JSONObject{{"launch", false}}};
    const bool browse = application == "mne_browse";
    entry.enabled = [this, browse]() {
        return browse ? m_session.latest(AnalyzeFileKind::Raw) != nullptr : !m_session.files().empty() || !m_session.subject().empty();
    };
    entry.handler = [this, application](const JSONObject& params) -> CommandOutcome {
        const std::expected<InspectHandover, CommandError> handover = inspect_handover(application, m_session, m_binDir);
        if (!handover) {
            return std::unexpected(handover.error());
        }
        const std::vector<std::string> arguments = handover->arguments();
        JSONValue pid(nullptr);
        // Never another application's window for a test or a workflow run (MNE_CPP_OPEN_URLS=0)
        if (params["launch"].to_bool(true) && may_open_externally()) {
            const Expected<std::int64_t> started = start_detached_process(handover->program, arguments);
            if (!started) {
                return std::unexpected(CommandError{"not_started", std::format("{} did not start: {}", handover->application, started.error().what()), {}});
            }
            pid = JSONValue(*started);
        }
        const bool launched = !pid.is_null();
        return JSONValue(JSONObject{{"application", handover->application},
                                    {"program", utf8_from_path(handover->program)},
                                    {"arguments", JSONArray::from_string_list(arguments)},
                                    {"launched", launched},
                                    {"pid", std::move(pid)}});
    };
    if (const EngineExpected<void> added = m_application.add_command(std::move(entry)); !added) {
        m_errors.push_back(added.error().message);
    }
}
