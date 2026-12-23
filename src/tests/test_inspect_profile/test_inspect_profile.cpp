//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     test_inspect_profile.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    MNE Inspect as a profile of MNE Analyze (D62, T27.1): its registry holds only commands that read or change
 *           what is shown and refuses the others with a structured error, the hand-over builds the command lines of
 *           MNE Analyze and MNE Browse, every file kind opens in the view that suits it, the command line and dropped
 *           files open files and subjects, the subject a file lies beside is found, the gold scheme is readable, and
 *           the window of the profile has no cookbook.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../common/mne_test.h"

#include <analyze_command_line.h>
#include <analyze_commands.h>
#include <analyze_file_kind.h>
#include <analyze_session.h>
#include <analyze_window.h>
#include <inspect_library_commands.h>
#include <inspect_profile.h>

#include <mne/base/json.h>
#include <mne/base/string_utils.h>
#include <mne/base/temporary_directory.h>
#include <mne/engine/command_registry.h>
#include <mne/viz/app/application.h>
#include <mne/viz/app/application_frame.h>
#include <mne/viz/figures/theme.h>
#include <mne/viz/workbench/tile_layout.h>
#include <mne/viz/workbench/tile_workspace.h>
#include <mne/viz/workbench/workbench_shell.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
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

std::filesystem::path data(std::string_view relative)
{
    return resource_path("data") / path_from_utf8(relative);
}

/** @return An empty file, e.g. a stand-in for a program. */
bool touch(const std::filesystem::path& file)
{
    std::filesystem::create_directories(file.parent_path());
    std::ofstream out(file);
    return static_cast<bool>(out);
}

/** @return The relative luminance of WCAG 2 of a colour. */
double luminance(const viz::Color& color)
{
    const auto linear = [](int channel) {
        const double c = channel / 255.0;
        return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.r) + 0.7152 * linear(color.g) + 0.0722 * linear(color.b);
}

/** @return The contrast ratio of WCAG 2 of two colours. */
double contrast(const viz::Color& a, const viz::Color& b)
{
    const double la = luminance(a);
    const double lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

/** @return An entry of an id with effects, for the admission. */
CommandEntry entry_of(std::string id, std::uint32_t effects)
{
    CommandEntry entry;
    entry.id = std::move(id);
    entry.effects = effects;
    return entry;
}

} // namespace

//=============================================================================================================
/**
 * @brief Tests the profile of MNE Inspect on MNE Analyze's core and views.
 */
class TestInspectProfile
{
public:
    void initTestCase();
    void admission();
    void registryIsReadOnly();
    void fileKindViews();
    void commandLine();
    void subjectBeside();
    void handover();
    void goldScheme();
    void viewerWindow();

private:
    TemporaryDirectory m_dir;
    std::filesystem::path m_bin;
};

//=============================================================================================================

void TestInspectProfile::initTestCase()
{
    MNE_VERIFY(m_dir.is_valid());
    MNE_VERIFY(mne::test::set_environment("MNE_CPP_SETTINGS_DIR", utf8_from_path(m_dir.path() / "settings")));
    // The programs handed over to, beside MNE Inspect
    m_bin = m_dir.path() / "bin";
    for (const char* program : {"mne_analyze", "mne_browse", "mne_analyze.exe", "mne_browse.exe"}) {
        MNE_VERIFY(touch(m_bin / program));
    }
}

//=============================================================================================================

void TestInspectProfile::admission()
{
    // Reading and changing what is shown stays; writing, the network and devices are refused as read-only
    MNE_VERIFY(!inspect_admission(entry_of("analyze.file.open", EffectConfigure)));
    MNE_VERIFY(!inspect_admission(entry_of("analyze.files", EffectObserve)));
    MNE_VERIFY(!inspect_admission(entry_of("analyze.view.surface", EffectConfigure)));
    const std::optional<CommandError> writes = inspect_admission(entry_of("analyze.project.write", EffectWriteFile));
    MNE_VERIFY(writes);
    MNE_COMPARE(writes->code, std::string("read_only"));
    MNE_VERIFY(writes->message.contains("'analyze.project.write' writes files"));
    MNE_VERIFY(writes->hint.contains("inspect.handover.analyze"));
    // The library's flag, rate and note may write - its sidecar - and nothing else may; nor may they do more
    for (const std::string_view id : InspectLibraryCommands::kAnnotationWriters) {
        MNE_VERIFY(!inspect_admission(entry_of(std::string(id), EffectWriteFile | EffectConfigure)));
        MNE_COMPARE(inspect_admission(entry_of(std::string(id), EffectWriteFile | EffectNetwork))->code, std::string("read_only"));
    }
    MNE_COMPARE(inspect_admission(entry_of("inspect.library.export", EffectWriteFile))->code, std::string("read_only"));
    MNE_VERIFY(inspect_admission(entry_of("analyze.forward.compute", EffectConfigure | EffectWriteFile))->message.contains("writes files"));
    MNE_VERIFY(inspect_admission(entry_of("app.update.check", EffectNetwork))->message.contains("talks to the network"));
    MNE_COMPARE(inspect_admission(entry_of("scan.start", EffectAcquire | EffectRecord))->code, std::string("read_only"));
    // What agents may do is decided in a viewer as in every application (D67)
    for (const char* id : {"app.grant_agents", "app.revoke_agents", "app.agents"}) {
        MNE_VERIFY(!inspect_admission(entry_of(id, EffectConfigure | EffectConsent)));
    }
    // The steps of the analysis belong to MNE Analyze, though they write nothing; a prefix only matches below it
    for (const char* id : {"analyze.step", "analyze.sample.open", "analyze.coreg.fit_icp", "analyze.results.apply_inverse", "analyze.dipoles.fit", "analyze.dipoles.music", "analyze.dipoles.refit",
                           "analyze.labels.time_courses", "analyze.morph.show", "analyze.connectivity.compute"}) {
        const std::optional<CommandError> refused = inspect_admission(entry_of(id, EffectConfigure));
        MNE_VERIFY2(refused && refused->code == "analysis_only", id);
    }
    for (const char* id : {"analyze.dipoles.load", "analyze.dipoles.select", "analyze.dipoles.keep", "analyze.dipoles.kept", "analyze.results.peak", "analyze.results.show_estimate", "analyze.labels.list",
                           "analyze.stepper", "analyze.view.network"}) {
        MNE_VERIFY2(!inspect_admission(entry_of(id, EffectConfigure)), id);
    }
}

//=============================================================================================================

void TestInspectProfile::registryIsReadOnly()
{
    viz::Application application(inspect_application_description(), m_dir.path() / "settings" / "registry");
    application.registry().set_admission(inspect_admission);
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session);
    const InspectCommands inspect(application, session, m_bin);
    MNE_VERIFY(inspect.errors().empty());
    InspectLibrarySession library;
    const InspectLibraryCommands libraryCommands(application, library);
    MNE_VERIFY(libraryCommands.errors().empty());
    MNE_COMPARE(application.description().program, std::string("mne_inspect"));
    MNE_VERIFY(application.description().accent == viz::ThemeAccent::Gold);
    MNE_VERIFY(!application.description().icon_png.empty());

    // What --registry-json prints, with the ui.* commands of a frame: every command reads or changes what is shown, or is
    // the person's decision what agents may do
    const JSONObject registry = application.registry_json();
    const JSONArray entries = registry["commands"].to_array();
    MNE_VERIFY(entries.size() > 50);
    std::vector<std::string> ids;
    for (const JSONValue& entry : entries) {
        const std::string id = entry["id"].to_std_string();
        ids.push_back(id);
        // The one permission to write: the library's sidecar of flags, stars and notes
        const bool sidecar = std::ranges::find(InspectLibraryCommands::kAnnotationWriters, id) != InspectLibraryCommands::kAnnotationWriters.end();
        for (const JSONValue& effect : entry["effects"].to_array()) {
            const std::string name = effect.to_std_string();
            MNE_VERIFY2(name == "observe" || name == "configure" || name == "consent" || (sidecar && name == "write_file"), (id + " has the effect " + name).c_str());
        }
        MNE_VERIFY2(!id.starts_with("analyze.anatomy.") && !id.starts_with("analyze.coreg.") && !id.starts_with("analyze.inverse.") && id != "analyze.step", id.c_str());
    }
    for (const char* kept : {"analyze.file.open", "analyze.file.contents", "analyze.subject.open", "analyze.view.surface", "inspect.handover.analyze", "inspect.library.open",
                             "inspect.library.flag", "inspect.library.rate", "inspect.library.note", "inspect.library.preview",
                             "inspect.handover.browse", "app.grant_agents", "app.agents", "ui.inspect", "ui.screenshot", "ui.drop", "edit.undo"}) {
        MNE_VERIFY2(std::ranges::find(ids, kept) != ids.end(), kept);
    }
    // Commands that write or analyse are not there and answer with why, as the control channel does
    for (const auto& [id, code] : std::vector<std::pair<std::string, std::string>>{{"analyze.project.write", "read_only"},
                                                                                   {"analyze.dipoles.save", "read_only"},
                                                                                   {"analyze.ubm.probe", "read_only"},
                                                                                   {"app.save", "read_only"},
                                                                                   {"analyze.movie.export", "unknown_command"},
                                                                                   {"analyze.inverse.make", "read_only"},
                                                                                   {"analyze.results.apply_inverse", "analysis_only"},
                                                                                   {"analyze.step", "analysis_only"}}) {
        MNE_VERIFY2(std::ranges::find(ids, id) == ids.end(), id.c_str());
        const CommandOutcome refused = application.run(id, JSONObject{{"file", utf8_from_path(m_dir.path() / "x.mna")}});
        MNE_VERIFY2(!refused && refused.error().code == code, id.c_str());
    }
    MNE_VERIFY(application.run("app.save").error().hint.contains("MNE Analyze"));

    // MNE Analyze keeps every command, the writing ones too
    viz::Application analyze(analyze_application_description(), m_dir.path() / "settings" / "analyze");
    AnalyzeSession analyzeSession;
    const AnalyzeCommands analyzeCommands(analyze, analyzeSession);
    MNE_VERIFY(analyze.registry().find("analyze.project.write"));
    MNE_VERIFY(analyze.registry().find("analyze.ubm.probe"));
    MNE_VERIFY(analyze.registry().find("analyze.step"));
    MNE_VERIFY(!analyze.registry().find("inspect.handover.analyze"));
}

//=============================================================================================================

void TestInspectProfile::fileKindViews()
{
    // raw and evoked in their signal views, estimates, anatomy, transforms and solutions in the 3-D scene, the MRI in
    // its slices, intracranial data in the multimodal scene, the rest in the File contents tile
    const std::vector<std::pair<AnalyzeFileKind, std::string_view>> expected = {
        {AnalyzeFileKind::Raw, "raw"}, {AnalyzeFileKind::Evoked, "evoked"}, {AnalyzeFileKind::SourceEstimate, "brain"}, {AnalyzeFileKind::MriVolume, "mri"}, {AnalyzeFileKind::Surface, "brain"}, {AnalyzeFileKind::Bem, "brain"}, {AnalyzeFileKind::BemSolution, "brain"}, {AnalyzeFileKind::Transform, "brain"}, {AnalyzeFileKind::Forward, "brain"}, {AnalyzeFileKind::Inverse, "brain"}, {AnalyzeFileKind::Covariance, "files"}, {AnalyzeFileKind::SourceSpace, "brain"}, {AnalyzeFileKind::Annotation, "brain"}, {AnalyzeFileKind::Label, "brain"}, {AnalyzeFileKind::Dipoles, "brain"}, {AnalyzeFileKind::Electrodes, "inspect"}, {AnalyzeFileKind::ContactValues, "inspect"}, {AnalyzeFileKind::Image, "inspect"}, {AnalyzeFileKind::Digitizer, "files"}, {AnalyzeFileKind::Project, "files"}, {AnalyzeFileKind::TimeFrequency, "files"}, {AnalyzeFileKind::Spectrum, "files"}, {AnalyzeFileKind::CrossSpectralDensity, "files"}, {AnalyzeFileKind::SourceMorph, "files"}, {AnalyzeFileKind::Beamformer, "files"}, {AnalyzeFileKind::Epochs, "files"}, {AnalyzeFileKind::Events, "files"}, {AnalyzeFileKind::Projectors, "files"}, {AnalyzeFileKind::Unknown, "files"}};
    MNE_COMPARE(expected.size(), analyze_file_kinds().size() + 1);
    for (const auto& [kind, view] : expected) {
        MNE_VERIFY2(analyze_view_of(kind) == view, std::string(analyze_file_kind_name(kind)).c_str());
    }
}

//=============================================================================================================

void TestInspectProfile::commandLine()
{
    std::array<std::string, 10> words = {"mne_inspect", "--backend", "qt", "sample-ave.fif", "--size", "800x600", "s.json", "--dark", "subjects/sample", "lh.stc"};
    std::array<char*, 10> argv{};
    for (std::size_t i = 0; i < words.size(); ++i) {
        argv[i] = words[i].data();
    }
    AnalyzeCommandLine line = analyze_command_line(argv);
    MNE_VERIFY(line.frame_arguments == (std::vector<std::string>{"mne_inspect", "--backend", "qt", "--size", "800x600", "s.json", "--dark"}));
    MNE_COMPARE(line.paths.size(), std::size_t(3));
    MNE_COMPARE(utf8_from_path(line.paths[0]), std::string("sample-ave.fif"));
    MNE_COMPARE(utf8_from_path(line.paths[2]), std::string("lh.stc"));
    const std::vector<char*> frame = line.frame_argv();
    MNE_COMPARE(frame.size(), std::size_t(7));
    MNE_COMPARE(std::string(frame[2]), std::string("qt"));
    // Only the program: nothing to open
    std::array<char*, 1> program = {words[0].data()};
    MNE_VERIFY(analyze_command_line(program).paths.empty());
}

//=============================================================================================================

void TestInspectProfile::subjectBeside()
{
    // The MNE layout: <data>/MEG/<subject>/ beside <data>/subjects/<subject>, and the folders of a subject
    const std::filesystem::path root = m_dir.path() / "layout";
    std::filesystem::create_directories(root / "subjects" / "s1" / "surf");
    std::filesystem::create_directories(root / "subjects" / "s1" / "mri" / "transforms");
    MNE_VERIFY(touch(root / "MEG" / "s1" / "s1-ave.fif"));
    const std::optional<AnalyzeSubjectFolder> measured = analyze_subject_beside(root / "MEG" / "s1" / "s1-ave.fif");
    MNE_VERIFY(measured);
    MNE_COMPARE(measured->subject, std::string("s1"));
    MNE_VERIFY(std::filesystem::equivalent(measured->subjects_dir, root / "subjects"));
    const std::optional<AnalyzeSubjectFolder> deep = analyze_subject_beside(root / "subjects" / "s1" / "mri" / "transforms" / "talairach.xfm");
    MNE_VERIFY(deep && deep->subject == "s1");
    MNE_VERIFY(analyze_subject_beside(root / "subjects" / "s1" / "bem" / "s1-oct-6-src.fif"));
    // No subject beside a file elsewhere, nor beside a measurement whose subject has no surfaces
    MNE_VERIFY(!analyze_subject_beside(root / "elsewhere" / "x.fif"));
    MNE_VERIFY(!analyze_subject_beside(root / "MEG" / "s2" / "s2-ave.fif"));
    // ... unless SUBJECTS_DIR has it
    std::filesystem::create_directories(m_dir.path() / "subjects_dir" / "s2" / "surf");
    const std::optional<AnalyzeSubjectFolder> given = analyze_subject_beside(root / "MEG" / "s2" / "s2-ave.fif", m_dir.path() / "subjects_dir");
    MNE_VERIFY(given && given->subject == "s2");
    // A subject folder, with or without its trailing separator
    MNE_COMPARE(analyze_subject_folder(root / "subjects" / "s1" / "")->subject, std::string("s1"));
    MNE_VERIFY(!analyze_subject_folder(root / "MEG"));
}

//=============================================================================================================

void TestInspectProfile::handover()
{
    viz::Application application(inspect_application_description(), m_dir.path() / "settings" / "handover");
    application.registry().set_admission(inspect_admission);
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session);
    const InspectCommands inspect(application, session, m_bin);

    // Nothing open: nothing to hand over, and the commands do not apply
    MNE_COMPARE(inspect_handover("mne_analyze", session, m_bin).error().code, std::string("nothing_open"));
    MNE_COMPARE(inspect_handover("mne_browse", session, m_bin).error().code, std::string("no_raw"));
    MNE_COMPARE(inspect_handover("mne_scan", session, m_bin).error().code, std::string("unknown_application"));
    MNE_COMPARE(application.run("inspect.handover.analyze", JSONObject{{"launch", false}}).error().code, std::string("disabled"));

    const std::filesystem::path raw = data("mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif");
    const std::filesystem::path evoked = data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif");
    const std::filesystem::path subjects = data("MNE-sample-data/subjects");
    MNE_VERIFY(application.run("analyze.subject.open", JSONObject{{"subjects_dir", utf8_from_path(subjects)}, {"subject", "sample"}}));
    MNE_VERIFY(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(raw)}}));
    MNE_VERIFY(application.run("analyze.file.open", JSONObject{{"file", utf8_from_path(evoked)}}));

    // MNE Analyze: the subject's folder first, then every file in the order opened
    const std::expected<InspectHandover, CommandError> analyze = inspect_handover("mne_analyze", session, m_bin);
    MNE_VERIFY(analyze);
    MNE_COMPARE(analyze->files.size(), std::size_t(3));
    MNE_VERIFY(std::filesystem::equivalent(analyze->files[0], subjects / "sample"));
    MNE_VERIFY(analyze->files[1] == raw);
    MNE_VERIFY(analyze->files[2] == evoked);
    MNE_VERIFY(analyze->program.parent_path() == m_bin);
    MNE_VERIFY(utf8_from_path(analyze->program.filename()).starts_with("mne_analyze"));
    // The arguments are the files (compared as paths: Windows may join them with either separator)
    const std::vector<std::string> analyzeArguments = analyze->arguments();
    MNE_COMPARE(analyzeArguments.size(), std::size_t(3));
    MNE_VERIFY(analyzeArguments.size() == 3 && path_from_utf8(analyzeArguments[0]) == analyze->files[0] && path_from_utf8(analyzeArguments[1]) == raw &&
               path_from_utf8(analyzeArguments[2]) == evoked);

    // MNE Browse: the raw data, also while the evoked responses are shown
    const std::expected<InspectHandover, CommandError> browse = inspect_handover("mne_browse", session, m_bin);
    MNE_VERIFY(browse);
    MNE_VERIFY(browse->files == std::vector<std::filesystem::path>{raw});

    // The commands say how they would start the program
    const CommandOutcome described = application.run("inspect.handover.browse", JSONObject{{"launch", false}});
    MNE_VERIFY(described);
    MNE_COMPARE((*described)["application"].to_std_string(), std::string("mne_browse"));
    MNE_COMPARE((*described)["launched"].to_bool(true), false);
    MNE_VERIFY((*described)["pid"].is_null());
    MNE_COMPARE((*described)["arguments"].to_array().size(), std::size_t(1));
    MNE_VERIFY(path_from_utf8((*described)["arguments"][0].to_std_string()) == raw); // Windows may join with either separator
    // A test starts no other application's window, also when it asks to (MNE_CPP_OPEN_URLS=0, as mne_add_test sets)
    MNE_VERIFY(mne::test::set_environment("MNE_CPP_OPEN_URLS", "0"));
    const CommandOutcome kept = application.run("inspect.handover.browse", JSONObject{{"launch", true}});
    MNE_VERIFY(kept && !(*kept)["launched"].to_bool(true) && (*kept)["pid"].is_null());

    // A program that is not installed beside MNE Inspect is said so
    MNE_COMPARE(inspect_handover("mne_analyze", session, m_dir.path() / "nowhere").error().code, std::string("not_installed"));
    // The folder of the programs is the executable's, or the one of its macOS bundle
    MNE_VERIFY(!inspect_bin_dir().empty());
}

//=============================================================================================================

void TestInspectProfile::goldScheme()
{
    // Text on the accent and the accent as text are readable (WCAG AA, 4.5:1) in both themes; the brand gold is the icon's
    const viz::Theme light = viz::Theme::light(viz::ThemeAccent::Gold);
    const viz::Theme dark = viz::Theme::dark(viz::ThemeAccent::Gold);
    MNE_VERIFY(contrast(light.accent_text, light.accent) >= 4.5);
    MNE_VERIFY(contrast(light.accent_foreground, light.surface) >= 4.5);
    MNE_VERIFY(contrast(light.text, light.background) >= 7.0);
    MNE_VERIFY(contrast(dark.accent_text, dark.accent) >= 4.5);
    MNE_VERIFY(contrast(dark.accent_foreground, dark.surface) >= 4.5);
    MNE_VERIFY(contrast(dark.text, dark.background) >= 7.0);
    MNE_VERIFY(light.ice == (viz::Color{219, 170, 0}));
    MNE_VERIFY(dark.is_dark && !light.is_dark);
}

//=============================================================================================================

void TestInspectProfile::viewerWindow()
{
    viz::Application application(inspect_application_description(), m_dir.path() / "settings" / "window");
    application.registry().set_admission(inspect_admission);
    AnalyzeSession session;
    const AnalyzeCommands commands(application, session);
    const InspectCommands inspect(application, session, m_bin);
    // The window outlives its frame, as in mne_inspect
    std::unique_ptr<AnalyzeWindow> window;
    viz::ApplicationFrame frame(application, viz::ApplicationFrame::Options{});
    window = std::make_unique<AnalyzeWindow>(frame, application, session, inspect_window_profile());
    MNE_VERIFY(!window->profile().cookbook);
    MNE_COMPARE(window->profile().title, std::string("MNE Inspect"));
    // The movie export of the cookbook is not registered by the viewer's window
    MNE_VERIFY(!application.registry().find("analyze.movie.export"));

    // Files dropped on the window open, each in the view that suits it; the frame takes drops
    MNE_VERIFY(frame.accepts_drops());
    const std::filesystem::path evoked = data("mne-cpp-test-data/MEG/sample/sample_audvis-ave.fif");
    const std::filesystem::path raw = data("mne-cpp-test-data/MEG/sample/sample_audvis_trunc_raw.fif");
    MNE_VERIFY(frame.drop_files({evoked}));
    MNE_COMPARE(session.files().size(), std::size_t(1));
    MNE_COMPARE(frame.workspace().layout().focused_tile(), std::string("evoked"));
    const CommandOutcome dropped = application.run("ui.drop", JSONObject{{"files", JSONArray{utf8_from_path(raw)}}});
    MNE_VERIFY(dropped);
    MNE_COMPARE(session.files().size(), std::size_t(2));
    MNE_COMPARE(frame.workspace().layout().focused_tile(), std::string("raw"));
    // A file that does not open is said so and opens nothing
    MNE_COMPARE(window->open_paths({m_dir.path() / "none.fif"}), std::size_t(0));
    MNE_COMPARE(session.files().size(), std::size_t(2));

    // The dock has the opened files with the hand-over, and no cookbook
    MNE_VERIFY(window->chrome_command("rail.files"));
    MNE_VERIFY(frame.shell().panel_shown("files") && frame.shell().panel_client("files") != nullptr);
    MNE_COMPARE(frame.shell().panel_title("files"), std::string("Files"));
    MNE_VERIFY(window->chrome_command("rail.cookbook"));
    MNE_VERIFY(frame.shell().panel_client("cookbook") == nullptr && frame.shell().panel_shown("files"));
    MNE_COMPARE(frame.inspect()["state"]["step"].to_std_string(), std::string("data"));
}

//=============================================================================================================
// MAIN
//=============================================================================================================

MNE_TEST_MAIN(TestInspectProfile, MNE_TEST(admission), MNE_TEST(registryIsReadOnly), MNE_TEST(fileKindViews), MNE_TEST(commandLine), MNE_TEST(subjectBeside),
              MNE_TEST(handover), MNE_TEST(goldScheme), MNE_TEST(viewerWindow))
