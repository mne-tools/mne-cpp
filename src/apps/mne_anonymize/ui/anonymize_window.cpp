//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     anonymize_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnonymizeWindow: the chrome and views of MNE Anonymize on the shared application frame.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "anonymize_window.h"

#include <anonymize_commands.h>

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <charconv>
#include <filesystem>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** The layout of the views: the files on the left, the fields over the log. */
constexpr const char* kLayout = R"({"version": 1, "focus": "fields", "maximised": "", "detached": [],
 "root": {"split": "horizontal", "weights": [0.27, 0.73], "children": [
   {"tabs": ["files"], "active": 0},
   {"split": "vertical", "weights": [0.74, 0.26], "children": [{"tabs": ["fields"], "active": 0}, {"tabs": ["log"], "active": 0}]}]}})";

/** The options in the order and groups the inspector shows them; verbose is for the command line and agents. */
constexpr std::array<std::pair<const char*, const char*>, 9> kOptions = {{{"shift_measurement_date", "Dates"},
                                                                          {"measurement_date", "Dates"},
                                                                          {"measurement_date_offset", "Dates"},
                                                                          {"his_id", "Subject"},
                                                                          {"keep_his_id", "Subject"},
                                                                          {"keep_sex", "Subject"},
                                                                          {"keep_hand", "Subject"},
                                                                          {"keep_mne_environment", "MNE environment"},
                                                                          {"source_space_subject", "Source space"}}};

/** Days shown on the sliders of the offsets: a century either way. */
constexpr double kOffsetRange = 36500.0;

/** @return A tile of the window that cannot be closed; built by assignment, so every other member keeps its default. */
WorkbenchTile tile_of(std::string id, std::string title, Icon icon, RenderSurfaceClient* client)
{
    WorkbenchTile tile;
    tile.id = std::move(id);
    tile.title = std::move(title);
    tile.icon = icon;
    tile.client = client;
    tile.closable = false;
    return tile;
}

/** @return A field of the status bar. */
StatusItem status_of(std::string id, std::string text, std::optional<Icon> icon, StatusSeverity severity = StatusSeverity::Neutral, bool right = false,
                     std::string tooltip = {})
{
    StatusItem item;
    item.id = std::move(id);
    item.text = std::move(text);
    item.icon = icon;
    item.severity = severity;
    item.right = right;
    item.tooltip = std::move(tooltip);
    return item;
}

/** @return A row of the inspector. */
InspectorRow row_of(std::string label, std::string value, StatusSeverity severity = StatusSeverity::Neutral, bool mono = false)
{
    InspectorRow row;
    row.label = std::move(label);
    row.value = std::move(value);
    row.severity = severity;
    row.mono = mono;
    return row;
}

/** @return A card of the welcome screen. */
PresetCard card_of(std::string id, std::string title, std::string description, Icon icon, bool primary, std::string action)
{
    PresetCard card;
    card.id = std::move(id);
    card.title = std::move(title);
    card.description = std::move(description);
    card.icon = icon;
    card.primary = primary;
    card.action_label = std::move(action);
    return card;
}

Theme inspector_theme(const Theme& theme)
{
    Theme panel = theme;
    panel.background = theme.surface;
    panel.padding = 10.0;
    return panel;
}

/** @return How the output is written, in words. */
std::string output_text(const AnonymizeOutput& output)
{
    switch (output.mode) {
        case AnonymizeOutput::Mode::Overwrite:
            return "Over the input";
        case AnonymizeOutput::Mode::Folder:
            return std::format("Into {}", utf8_from_path(path_from_utf8(output.folder).filename()));
        case AnonymizeOutput::Mode::Suffix:
            break;
    }
    return std::format("Next to the input, {}", output.suffix);
}

std::string plural(std::size_t count, const char* one, const char* many)
{
    return std::format("{} {}", count, count == 1 ? one : many);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

viz::ApplicationDescription mne::anonymize_application_description()
{
    viz::ApplicationDescription description;
    description.program = "mne_anonymize_gui";
    description.title = "MNE Anonymize";
    description.manual = "https://mne-cpp.github.io/docs/manual/anonymize";
    description.summary = "  Removes personal information from FIFF files - subject, dates, experimenter, site and device - with the\n"
                          "  anonymize.* commands of the command-line tool mne_anonymize. FIFF files given are opened.\n";
    description.icon = resource_path("mne_anonymize/images/mne_anonymize_logo_128.png");
    description.project_argument = "session.json";
    description.project_help = "open this session (app.save writes one); FIFF files given are opened";
    description.accent = ThemeAccent::Violet;
    return description;
}

//=============================================================================================================

EngineExpected<void> mne::register_anonymize_commands(viz::Application& application, AnonymizeSession& session)
{
    for (CommandEntry& entry : anonymize_commands(session)) {
        if (entry.id == "anonymize.options" || entry.id == "anonymize.output") {
            // A change of the options or the output is undone and redone; reading them is no change
            const std::string id = entry.id;
            const std::string label = entry.id == "anonymize.options" ? "Change the options" : "Change the output";
            entry.handler = [&application, &session, id, label, handler = std::move(entry.handler)](const JSONObject& params) -> CommandOutcome {
                const AnonymizeOptions options = session.options();
                const AnonymizeOutput output = session.output();
                CommandOutcome done = handler(params);
                if (!done || (session.options() == options && session.output() == output)) {
                    return done;
                }
                const AnonymizeOptions newOptions = session.options();
                const AnonymizeOutput newOutput = session.output();
                UndoableChange change;
                change.command = id;
                change.label = label;
                change.undo = [&application, &session, options, output]() {
                    session.set_options(options);
                    session.set_output(output);
                    application.session().set_dirty();
                };
                change.redo = [&application, &session, newOptions, newOutput]() {
                    session.set_options(newOptions);
                    session.set_output(newOutput);
                    application.session().set_dirty();
                };
                application.history().push(std::move(change));
                application.session().set_dirty();
                return done;
            };
        }
        if (EngineExpected<void> added = application.add_command(std::move(entry)); !added) {
            return added;
        }
    }
    application.set_session_handlers([&session](viz::ApplicationSession& document) { document.set_section("anonymize", session.to_json()); },
                                     [&session](viz::ApplicationSession& document) {
                                         const JSONObject section = document.section("anonymize");
                                         if (!section.empty()) {
                                             for (const std::string& missing : session.from_json(section)) {
                                                 session.add_log(AnonymizeLogEntry{"warning", "The session's file is missing", missing});
                                             }
                                         }
                                     });
    return {};
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

AnonymizeWindow::AnonymizeWindow(ApplicationFrame& frame, Application& application, AnonymizeSession& session)
: m_frame(frame)
, m_application(application)
, m_session(session)
, m_theme(frame.theme())
{
    m_fields = std::make_unique<AnonymizeFieldsFigure>(session);
    m_fieldsView = std::make_unique<FigureView>(*m_fields, m_theme);
    m_files = std::make_unique<AnonymizeFilesFigure>(session);
    m_filesView = std::make_unique<FigureView>(*m_files, m_theme);
    m_log = std::make_unique<AnonymizeLogFigure>(session);
    m_logView = std::make_unique<FigureView>(*m_log, m_theme);
    for (FigureView* view : {m_fieldsView.get(), m_filesView.get(), m_logView.get()}) {
        view->set_text_metrics(&frame.text_metrics());
    }
    // A file clicked is shown, as an agent would show it
    m_files->set_click_handler([this](const std::string& id) { run("anonymize.select", JSONObject{{"id", id}}); });

    frame.set_chrome_handler([this](const std::string& command) { return chrome_command(command); });
    frame.set_inspect_handler([this]() { return inspect(); });
    // FIFF files dropped on the window open as with File > Open FIFF Files
    frame.set_drop_handler(
        [this](const std::vector<std::filesystem::path>& files) {
            JSONArray more;
            for (std::size_t i = 1; i < files.size(); ++i) {
                more.append(utf8_from_path(files[i]));
            }
            run("anonymize.open", JSONObject{{"file", utf8_from_path(files.front())}, {"files", more}});
        },
        "sample_audvis_raw.fif");
    frame.set_theme_listener([this](const Theme& theme) { apply_theme(theme); });
    m_listener = session.add_listener([this](AnonymizeSession::Change change) { on_change(change); });

    frame.set_menu_layout("File", {"anonymize.open", "anonymize.close"});
    frame.shell().set_rail(rail_entries(), {});
    // Review shows the personal information first, Write the log of what was written (D57)
    StepLayout review;
    review.step = "review";
    review.active = "fields";
    StepLayout written;
    written.step = "write";
    written.active = "log";
    frame.window_layout().set_steps({review, written});
    if (std::optional<TileLayout> layout = TileLayout::from_json(kLayout)) {
        frame.window_layout().set_base(std::move(*layout));
    }
    frame.workspace().set_empty_text("No file open", "Open FIFF files with File \xE2\x80\xBA Open FIFF Files (Ctrl+O) or the palette (Ctrl+K).");
    build_forms();
    apply_theme(m_theme);
    show_tiles(!session.files().empty());
    update_identity();
    update_steps();
    update_welcome();
    update_status();
    update_inspector();
}

//=============================================================================================================

AnonymizeWindow::~AnonymizeWindow()
{
    m_session.remove_listener(m_listener);
}

//=============================================================================================================

void AnonymizeWindow::run(const std::string& id, const JSONObject& params)
{
    const CommandOutcome done = m_application.run(id, params);
    if (!done) {
        const CommandError& error = done.error();
        m_frame.notify(std::format("{} failed", id), error.hint.empty() ? error.message : error.message + ". " + error.hint, StatusSeverity::Negative);
    }
}

//=============================================================================================================

void AnonymizeWindow::write()
{
    if (!m_optionErrors.empty()) {
        m_frame.notify("Nothing written", "Correct the options first: " + m_optionErrors.front(), StatusSeverity::Negative);
        return;
    }
    if (m_session.files().empty()) {
        m_frame.trigger("anonymize.open");
        return;
    }
    if (m_session.output().mode == AnonymizeOutput::Mode::Overwrite) {
        // Replacing the inputs cannot be undone: the operator confirms it
        ConfirmationDialog dialog;
        dialog.id = "overwrite";
        const std::size_t count = m_session.files().size();
        dialog.title = count == 1 ? std::format("Replace {} with its anonymized copy?", m_session.files().front().name)
                                  : std::format("Replace {} files with their anonymized copies?", count);
        dialog.message = count == 1 ? "The personal information in the original is lost. Keep a copy where it may be kept."
                                    : "The personal information in the originals is lost. Keep copies where they may be kept.";
        dialog.severity = StatusSeverity::Warning;
        dialog.confirm_label = "Replace";
        dialog.destructive = true;
        for (const AnonymizeSession::File& file : m_session.files()) {
            dialog.details.push_back(row_of(file.name, std::format("{} fields replaced", file.preview.changed())));
        }
        m_frame.shell().show_dialog(dialog);
        return;
    }
    run("anonymize.run");
}

//=============================================================================================================

bool AnonymizeWindow::chrome_command(const std::string& command)
{
    if (command == "step.open" || command == "welcome.preset.open") {
        m_frame.trigger("anonymize.open");
        return true;
    }
    if (command == "step.review") {
        if (m_tilesShown) {
            m_frame.workspace().focus_tile("fields");
        }
        return true;
    }
    if (command == "step.write") {
        write();
        return true;
    }
    if (command == "welcome.preset.session") {
        m_frame.trigger("app.open");
        return true;
    }
    if (command == "welcome.preset.fields") {
        show_side_panel("fields");
        return true;
    }
    if (command.starts_with("welcome.recent.")) {
        const std::string digits = command.substr(15);
        std::size_t index = 0;
        const auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(), index);
        if (parsed.ec == std::errc() && index < m_recent.size()) {
            run("app.open", JSONObject{{"file", m_recent[index]}});
        }
        return true;
    }
    if (command.starts_with("rail.")) {
        show_side_panel(command.substr(5));
        return true;
    }
    if (command == "dialog.confirm.overwrite") {
        run("anonymize.run", JSONObject{{"overwrite", true}});
        return true;
    }
    if (command == "status.theme") {
        run("view.theme");
        return true;
    }
    return false;
}

//=============================================================================================================

void AnonymizeWindow::on_change(AnonymizeSession::Change change)
{
    switch (change) {
        case AnonymizeSession::Change::Files:
            show_tiles(!m_session.files().empty());
            break;
        case AnonymizeSession::Change::Options:
            // Options that are right replace what was typed wrong
            m_optionErrors.clear();
            read_forms();
            break;
        case AnonymizeSession::Change::Output:
            read_forms();
            break;
        case AnonymizeSession::Change::Selection:
        case AnonymizeSession::Change::Written:
        case AnonymizeSession::Change::Log:
            break;
    }
    m_fields->refresh();
    m_files->refresh();
    m_log->refresh();
    if (change != AnonymizeSession::Change::Log) {
        update_identity();
        update_steps();
        update_welcome();
        update_inspector();
    }
    update_status();
}

//=============================================================================================================

void AnonymizeWindow::apply_theme(const Theme& theme)
{
    m_theme = theme;
    for (FigureView* view : {m_fieldsView.get(), m_filesView.get(), m_logView.get()}) {
        view->set_theme(theme);
        view->set_background(theme.surface);
    }
    m_fields->set_theme(theme);
    m_files->set_theme(theme);
    m_log->set_theme(theme);
    for (FormView* view : {m_optionsView.get(), m_outputView.get(), m_writeView.get()}) {
        if (view != nullptr) {
            view->set_theme(inspector_theme(theme));
        }
    }
    for (auto& [id, panel] : m_panels) {
        if (panel.view) {
            panel.view->set_theme(inspector_theme(theme));
        }
    }
    update_status();
}

//=============================================================================================================

void AnonymizeWindow::show_tiles(bool shown)
{
    if (shown == m_tilesShown) {
        return;
    }
    m_tilesShown = shown;
    TileWorkspace& workspace = m_frame.workspace();
    if (!shown) {
        for (const char* id : {"files", "fields", "log"}) {
            workspace.remove_tile(id);
        }
        return;
    }
    m_frame.add_view(tile_of("files", "Files", Icon::Folder, m_filesView.get()));
    m_frame.add_view(tile_of("fields", "Personal information", Icon::Lock, m_fieldsView.get()), "files", DockSide::Right);
    m_frame.add_view(tile_of("log", "Log", Icon::Notes, m_logView.get()), "fields", DockSide::Bottom);
    m_frame.window_layout().enter(layout_step());
}

//=============================================================================================================

std::string AnonymizeWindow::layout_step() const
{
    const bool written = !m_session.files().empty() && std::ranges::all_of(m_session.files(), [](const AnonymizeSession::File& file) { return file.state() == "written"; });
    return written ? "write" : "review";
}

//=============================================================================================================

void AnonymizeWindow::build_forms()
{
    // The options and the output, generated from the schemas of anonymize.options and anonymize.output
    m_optionsForm = std::make_unique<SettingsForm>();
    if (const RegistryCommand* options = m_frame.commands().find("anonymize.options")) {
        const std::vector<ControlDescription> all = CommandModel::argument_controls(*options);
        std::vector<ControlDescription> ordered;
        for (const auto& [id, group] : kOptions) {
            const auto found = std::ranges::find(all, std::string(id), &ControlDescription::id);
            if (found == all.end()) {
                continue;
            }
            ControlDescription control = *found;
            control.group = group;
            if (control.kind == ControlDescription::Kind::Int || control.kind == ControlDescription::Kind::Double) {
                control.kind = ControlDescription::Kind::Int;
                control.minimum = -kOffsetRange;
                control.maximum = kOffsetRange;
                control.step = 1.0;
                control.unit = "days";
                control.label = "Days back";
            }
            ordered.push_back(std::move(control));
        }
        add_controls(*m_optionsForm, ordered);
        m_optionsForm->add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
            if (m_applying || !value) {
                return;
            }
            if (const RegistryCommand* command = m_frame.commands().find("anonymize.options")) {
                const JSONObject params = CommandModel::arguments_of(*command, {{key, *value}});
                if (params.empty()) {
                    return;
                }
                // An option that is wrong is shown where it is typed and stops writing; the session keeps the last
                // options that are right
                AnonymizeOptions next = m_session.options();
                next.apply(params);
                m_optionErrors = next.errors();
                if (!m_optionErrors.empty()) {
                    m_application.post([this]() {
                        read_forms();
                        update_inspector();
                    });
                    return;
                }
                // Options equal to the session's change nothing there: what was typed wrong is cleared here
                m_application.post([this, params]() {
                    run("anonymize.options", params);
                    read_forms();
                    update_inspector();
                });
            }
        });
    }
    m_outputForm = std::make_unique<SettingsForm>();
    if (const RegistryCommand* output = m_frame.commands().find("anonymize.output")) {
        std::vector<ControlDescription> controls = CommandModel::argument_controls(*output);
        for (ControlDescription& control : controls) {
            if (control.id == "mode") {
                control.choices = {SettingChoice{"suffix", "Next to input"}, SettingChoice{"folder", "Into folder"}, SettingChoice{"overwrite", "Overwrite"}};
            }
        }
        add_controls(*m_outputForm, controls);
        m_outputForm->add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
            if (m_applying || !value) {
                return;
            }
            if (const RegistryCommand* command = m_frame.commands().find("anonymize.output")) {
                const JSONObject params = CommandModel::arguments_of(*command, {{key, *value}});
                if (!params.empty()) {
                    m_application.post([this, params]() { run("anonymize.output", params); });
                }
            }
        });
    }
    m_writeForm = std::make_unique<SettingsForm>();
    m_writeForm->add_action("write", "Write anonymized files");
    m_writeForm->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        if (key == "write") {
            // The form may go while the files are written
            m_application.post([this]() { write(); });
        }
    });
    m_optionsView = std::make_unique<FormView>(*m_optionsForm, inspector_theme(m_theme));
    m_outputView = std::make_unique<FormView>(*m_outputForm, inspector_theme(m_theme));
    m_writeView = std::make_unique<FormView>(*m_writeForm, inspector_theme(m_theme));
    for (FormView* view : {m_optionsView.get(), m_outputView.get(), m_writeView.get()}) {
        view->set_text_metrics(&m_frame.text_metrics());
    }
    read_forms();
}

//=============================================================================================================

void AnonymizeWindow::read_forms()
{
    const AnonymizeOptions& options = m_session.options();
    const AnonymizeOutput& output = m_session.output();
    m_applying = true;
    // While an option typed is wrong, the form shows it as typed
    if (m_optionErrors.empty()) {
        m_optionsForm->set_value("shift_measurement_date", options.shift_measurement_date);
        m_optionsForm->set_value("measurement_date", options.measurement_date);
        m_optionsForm->set_value("measurement_date_offset", options.measurement_date_offset);
        m_optionsForm->set_value("his_id", options.his_id);
        m_optionsForm->set_value("keep_his_id", options.keep_his_id);
        m_optionsForm->set_value("keep_sex", options.keep_sex);
        m_optionsForm->set_value("keep_hand", options.keep_hand);
        m_optionsForm->set_value("keep_mne_environment", options.keep_mne_environment);
        m_optionsForm->set_value("source_space_subject", options.source_space_subject);
    }
    // The measurement date moves to a day or every date is shifted back by days, not both
    m_optionsForm->set_enabled("measurement_date", !options.shift_measurement_date, "Every date is shifted by days: switch Shift by days off to move the measurement date to a day");
    m_optionsForm->set_enabled("measurement_date_offset", options.shift_measurement_date, "Switch Shift by days on to shift every date back by days");
    m_optionsForm->set_enabled("his_id", !options.keep_his_id, "The hospital ID is kept");
    m_outputForm->set_value("mode", AnonymizeOutput::mode_name(output.mode));
    m_outputForm->set_value("suffix", output.suffix);
    m_outputForm->set_value("folder", output.folder);
    m_outputForm->set_enabled("suffix", output.mode != AnonymizeOutput::Mode::Overwrite);
    m_outputForm->set_enabled("folder", output.mode == AnonymizeOutput::Mode::Folder);
    m_writeForm->set_label("write", output.mode == AnonymizeOutput::Mode::Overwrite ? "Replace the files\xE2\x80\xA6" : "Write anonymized files");
    m_writeForm->set_enabled("write", m_optionErrors.empty(), m_optionErrors.empty() ? std::string() : "Correct the options first: " + m_optionErrors.front());
    m_applying = false;
}

//=============================================================================================================

void AnonymizeWindow::update_identity()
{
    const std::size_t count = m_session.files().size();
    const AnonymizeSession::File* shown = m_session.file(m_session.selected());
    m_frame.shell().set_identity("MNE Anonymize", count == 0 ? std::string() : plural(count, "file", "files"),
                                 shown == nullptr ? std::string() : std::format("{} \xC2\xB7 {} fields change", shown->name, shown->preview.changed()));
}

//=============================================================================================================

void AnonymizeWindow::update_steps()
{
    const bool open = !m_session.files().empty();
    const bool written = open && std::ranges::all_of(m_session.files(), [](const AnonymizeSession::File& file) { return file.state() == "written"; });
    std::vector<WorkflowStep> steps(3);
    steps[0].id = "open";
    steps[0].label = "Open";
    steps[0].state = open ? WorkflowStep::State::Done : WorkflowStep::State::Current;
    steps[1].id = "review";
    steps[1].label = "Review";
    steps[1].state = !open ? WorkflowStep::State::Upcoming : (written ? WorkflowStep::State::Done : WorkflowStep::State::Current);
    steps[2].id = "write";
    steps[2].label = "Write";
    steps[2].state = written ? WorkflowStep::State::Done : WorkflowStep::State::Upcoming;
    m_frame.shell().set_steps(std::move(steps));
    if (m_tilesShown && layout_step() != m_frame.window_layout().step()) {
        m_frame.window_layout().enter(layout_step());
    }
}

//=============================================================================================================

void AnonymizeWindow::update_welcome()
{
    if (m_tilesShown) {
        m_frame.shell().set_welcome(std::nullopt);
        return;
    }
    WelcomeContent welcome;
    welcome.title = "Welcome to MNE Anonymize";
    welcome.subtitle = "Removes the subject, dates, experimenter, site and device from FIFF files before you share them - field by field, on this computer.";
    welcome.presets = {card_of("open", "Open FIFF files", "Raw data, evoked responses, forward and inverse solutions: one or several files.", Icon::Folder, true, "Open files"),
                       card_of("fields", "What changes", "The personal and site information MNE Anonymize replaces, and the options that widen it.", Icon::Lock, false,
                               "Show fields"),
                       card_of("session", "Open a session", "Files, options and output of an earlier session of MNE Anonymize.", Icon::Bookmark, false, "Open session")};
    m_recent.clear();
    for (const std::filesystem::path& file : m_application.session().recent_files()) {
        if (m_recent.size() >= 4) {
            break;
        }
        RecentSetup recent;
        recent.id = std::to_string(m_recent.size());
        recent.title = utf8_from_path(file.stem());
        recent.subtitle = utf8_from_path(file.parent_path());
        recent.tags = {"Session"};
        recent.icon = Icon::Bookmark;
        m_recent.push_back(utf8_from_path(file));
        welcome.recent.push_back(std::move(recent));
    }
    welcome.footer = "Every action is also a command: Ctrl+K for the palette, mne_anonymize on the command line, mne_mcp for agents";
    m_frame.shell().set_welcome(std::move(welcome));
}

//=============================================================================================================

void AnonymizeWindow::update_status()
{
    int changed = 0;
    bool mri = false;
    for (const AnonymizeSession::File& file : m_session.files()) {
        changed += file.preview.changed();
        mri = mri || file.preview.mri;
    }
    std::vector<StatusItem> items;
    items.push_back(status_of("files", plural(m_session.files().size(), "file", "files"), Icon::Folder));
    items.push_back(status_of("fields", std::format("{} field{} replaced", changed, changed == 1 ? "" : "s"), Icon::Lock,
                              changed > 0 ? StatusSeverity::Info : StatusSeverity::Neutral));
    if (mri) {
        items.push_back(status_of("mri", "MRI data not anonymized", Icon::AlertTriangle, StatusSeverity::Warning));
    }
    items.push_back(status_of("output", output_text(m_session.output()), Icon::Download,
                              m_session.output().mode == AnonymizeOutput::Mode::Overwrite ? StatusSeverity::Warning : StatusSeverity::Neutral));
    items.push_back(status_of("local", "Files stay on this computer", Icon::Monitor, StatusSeverity::Positive, true));
    items.push_back(status_of("theme", m_theme.name, m_theme.is_dark ? Icon::Moon : Icon::Sun, StatusSeverity::Neutral, true, "Switch theme"));
    items.push_back(status_of("version", "MNE Anonymize " + m_application.description().version, std::nullopt, StatusSeverity::Neutral, true));
    m_frame.shell().set_status(std::move(items));

    std::vector<HealthIndicator> health;
    if (!m_session.files().empty()) {
        health.push_back(HealthIndicator{"fields", "Fields", std::format("{} replaced", changed), StatusSeverity::Info, "Fields replaced in the opened files"});
    }
    if (mri) {
        health.push_back(HealthIndicator{"mri", "MRI", "not anonymized", StatusSeverity::Warning, "A face can be reconstructed from MRI data in a file"});
    }
    m_frame.shell().set_health(std::move(health));
}

//=============================================================================================================

void AnonymizeWindow::update_inspector()
{
    if (!m_tilesShown) {
        m_frame.shell().set_inspector({}, {}, false);
        return;
    }
    std::map<std::string, bool> expanded;
    for (const InspectorSection& section : m_frame.shell().inspector_sections()) {
        expanded[section.id] = section.expanded;
    }
    int changed = 0;
    int kept = 0;
    std::size_t written = 0;
    for (const AnonymizeSession::File& file : m_session.files()) {
        changed += file.preview.changed();
        kept += static_cast<int>(file.preview.fields.size()) - file.preview.changed();
        written += file.state() == "written" ? 1 : 0;
    }
    std::vector<InspectorSection> sections;

    InspectorSection write;
    write.id = "write";
    write.title = "Anonymize";
    write.chip = written == m_session.files().size() ? std::string("Written") : std::format("{} to write", m_session.files().size() - written);
    write.chip_severity = written == m_session.files().size() ? StatusSeverity::Positive : StatusSeverity::Info;
    write.rows = {row_of("Fields replaced", std::format("{} \xC2\xB7 {} kept", changed, kept), changed > 0 ? StatusSeverity::Info : StatusSeverity::Neutral, true),
                  row_of("Output", output_text(m_session.output()), m_session.output().mode == AnonymizeOutput::Mode::Overwrite ? StatusSeverity::Warning : StatusSeverity::Neutral)};
    write.client = m_writeView.get();
    write.client_height = 58.0;
    sections.push_back(std::move(write));

    InspectorSection options;
    options.id = "options";
    options.title = "Options";
    const AnonymizeOptions& current = m_session.options();
    // Defaults: what MNE-Python's anonymize_info removes, and the MNE environment
    options.chip = !m_optionErrors.empty() ? "Check" : (current == AnonymizeOptions{} ? "Defaults" : "Custom");
    options.chip_severity = !m_optionErrors.empty()                                                      ? StatusSeverity::Negative
        : (current.keep_his_id || current.keep_sex || current.keep_hand || current.keep_mne_environment) ? StatusSeverity::Warning
                                                                                                         : StatusSeverity::Neutral;
    for (const std::string& error : m_optionErrors) {
        options.rows.push_back(row_of("Check", error, StatusSeverity::Negative));
    }
    // Rows of 40 and a heading of 44 per group
    options.client = m_optionsView.get();
    options.client_height = 20.0 + 44.0 * static_cast<double>(m_optionsForm->groups().size()) + 40.0 * static_cast<double>(m_optionsForm->fields().size());
    sections.push_back(std::move(options));

    InspectorSection output;
    output.id = "output";
    output.title = "Output";
    output.chip = AnonymizeOutput::mode_name(m_session.output().mode);
    output.chip_severity = m_session.output().mode == AnonymizeOutput::Mode::Overwrite ? StatusSeverity::Warning : StatusSeverity::Neutral;
    output.client = m_outputView.get();
    output.client_height = 24.0 + 44.0 * static_cast<double>(m_outputForm->fields().size());
    sections.push_back(std::move(output));

    // What was written: its SHA-256, so a copy can be checked
    if (const AnonymizeSession::File* file = m_session.file(m_session.selected()); file != nullptr && !file->output.empty()) {
        InspectorSection verify;
        verify.id = "written";
        verify.title = "Written";
        verify.chip = file->written.ok ? "OK" : "Failed";
        verify.chip_severity = file->written.ok ? StatusSeverity::Positive : StatusSeverity::Negative;
        verify.rows = {row_of("File", utf8_from_path(path_from_utf8(file->output).filename())),
                       row_of("Size", std::format("{} bytes", file->written.bytes), StatusSeverity::Neutral, true),
                       row_of("SHA-256", file->written.sha256.substr(0, 20) + "\xE2\x80\xA6", StatusSeverity::Neutral, true)};
        sections.push_back(std::move(verify));
    }
    for (InspectorSection& section : sections) {
        section.expanded = expanded.contains(section.id) ? expanded[section.id] : true;
    }
    // Titled after what it shows: the file anonymized, or how many
    m_frame.shell().set_inspector(m_session.files().size() == 1 ? m_session.files().front().name : plural(m_session.files().size(), "file", "files"), std::move(sections), true);
}

//=============================================================================================================

std::vector<RailEntry> AnonymizeWindow::rail_entries() const
{
    return {RailEntry{"fields", Icon::Lock, "Fields", 0, false}, RailEntry{"help", Icon::Help, "Help", 0, true}};
}

//=============================================================================================================

void AnonymizeWindow::show_side_panel(const std::string& id)
{
    // A click on the active rail entry collapses its panel in the shell; this one opens a panel
    auto form = std::make_unique<SettingsForm>();
    std::string title;
    if (id == "fields") {
        title = "What MNE Anonymize changes";
        for (const AnonymizeField& field : anonymize_field_catalogue()) {
            std::string how = "replaced";
            if (field.id == "subject.his_id" || field.id == "subject.sex") {
                how = "replaced unless kept";
            } else if (field.id == "subject.hand") {
                how = "removed unless kept";
            } else if (field.id == "measurement.utc_offset") {
                how = "removed";
            } else if (field.id.starts_with("mne.")) {
                how = "replaced unless kept";
            } else if (field.id == "measurement.date" || field.id == "measurement.other_dates" || field.id == "subject.birthday" || field.id == "file.id_time") {
                how = "shifted, age kept";
            } else if (field.id == "source_space.subject") {
                how = "kept unless renamed";
            } else if (field.id == "file.references") {
                how = "renamed";
            }
            form->add_info(field.id, field.label, how, field.group);
        }
        form->add_info("mri", "MRI data", "warned about, not changed", "Not changed");
        form->add_info("data", "Measurement data", "copied unchanged", "Not changed");
    } else if (id == "help") {
        title = "About MNE Anonymize";
        form->add_info("version", "Version", m_application.description().version);
        form->add_info("what", "MNE Anonymize", "Removes personal information from FIFF files on the shared application frame of MNE-CPP: every action is a command (Ctrl+K), "
                                                "the same the command-line tool mne_anonymize runs, reachable over the control channel and by agents through mne_mcp.");
        form->add_info("local", "Your files", "are read and written on this computer only.");
        form->add_info("license", "License", "BSD-3-Clause \xC2\xB7 MNE-CPP Authors");
    } else {
        return;
    }
    m_sidePanel = id;
    // The old view unregisters from its form when it goes, so it must go before the form: locals end in reverse order
    PanelContent& panel = m_panels[id];
    const auto previousForm = std::move(panel.form);
    const auto previousView = std::move(panel.view);
    panel.form = std::move(form);
    panel.view = std::make_unique<FormView>(*panel.form, inspector_theme(m_theme));
    panel.view->set_text_metrics(&m_frame.text_metrics());
    // A tab of the dock, named as its entry of the rail
    const std::vector<RailEntry> entries = rail_entries();
    const auto entry = std::ranges::find(entries, id, &RailEntry::id);
    m_frame.shell().set_panel(id, entry != entries.end() ? entry->label : title, panel.view.get());
}

//=============================================================================================================

JSONObject AnonymizeWindow::inspect() const
{
    JSONArray sections;
    for (const InspectorSection& section : m_frame.shell().inspector_sections()) {
        sections.append(section.id);
    }
    const AnonymizeSession::File* shown = m_session.file(m_session.selected());
    return JSONObject{{"tiles_shown", m_tilesShown},
                      {"selected", m_session.selected()},
                      {"fields_shown", shown == nullptr ? std::int64_t{0} : static_cast<std::int64_t>(shown->preview.fields.size())},
                      {"side_panel", m_sidePanel},
                      {"inspector", sections}};
}
