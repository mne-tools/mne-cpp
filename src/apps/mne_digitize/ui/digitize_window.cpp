//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    DigitizeWindow: the chrome and views of MNE Digitize on the shared application frame.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "digitize_window.h"

#include <digitize_commands.h>
#include <digitize_templates.h>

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
#include <variant>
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

/** The layout of the views: the head on the left, the next point over the list of points on the right. */
constexpr const char* kLayout = R"({"version": 1, "focus": "head", "maximised": "", "detached": [],
 "root": {"split": "horizontal", "weights": [0.6, 0.4], "children": [
   {"tabs": ["head"], "active": 0},
   {"split": "vertical", "weights": [0.38, 0.62], "children": [{"tabs": ["next"], "active": 0}, {"tabs": ["points"], "active": 0}]}]}})";

/** The steps of a digitization, in their order. */
constexpr std::array<std::pair<const char*, const char*>, 6> kSteps = {{{"connect", "Connect"},
                                                                        {"fiducials", "Fiducials"},
                                                                        {"hpi", "HPI coils"},
                                                                        {"eeg", "EEG"},
                                                                        {"head_shape", "Head shape"},
                                                                        {"save", "Save"}}};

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

InspectorRow row_of(std::string label, std::string value, StatusSeverity severity = StatusSeverity::Neutral, bool mono = false)
{
    InspectorRow row;
    row.label = std::move(label);
    row.value = std::move(value);
    row.severity = severity;
    row.mono = mono;
    return row;
}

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

std::string plural(std::size_t count, const char* one, const char* many)
{
    return std::format("{} {}", count, count == 1 ? one : many);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

viz::ApplicationDescription mne::digitize_application_description()
{
    viz::ApplicationDescription description;
    description.program = "mne_digitize";
    description.title = "MNE Digitize";
    description.manual = "https://mne-cpp.github.io/docs/manual/digitize";
    description.summary = "  Digitizes a head before a measurement with a Polhemus Fastrak or a simulated digitizer: fiducials, HPI\n"
                          "  coils, EEG electrodes of a montage and head shape points, saved as -dig.fif and BIDS (digitize.*).\n";
    description.icon = resource_path("mne_digitize/images/mne_digitize_logo_128.png");
    description.project_argument = "session.json";
    description.project_help = "open this session (app.save writes one)";
    description.accent = ThemeAccent::Teal;
    return description;
}

//=============================================================================================================

EngineExpected<void> mne::register_digitize_commands(viz::Application& application, DigitizeSession& session)
{
    for (CommandEntry& entry : digitize_commands(session)) {
        if (EngineExpected<void> added = application.add_command(std::move(entry)); !added) {
            return added;
        }
    }
    // Every change of the digitization - by a command or the stylus button - is undone and redone
    session.set_history([&application, &session](const std::string& command, const std::string& label, const HeadDigitization& before, const HeadDigitization& after) {
        UndoableChange change;
        change.command = command;
        change.label = label;
        change.undo = [&application, &session, before]() {
            session.set_digitization(before);
            application.session().set_dirty();
        };
        change.redo = [&application, &session, after]() {
            session.set_digitization(after);
            application.session().set_dirty();
        };
        application.history().push(std::move(change));
        application.session().set_dirty();
    });
    application.set_session_handlers([&session](viz::ApplicationSession& document) { document.set_section("digitize", session.to_json()); },
                                     [&session](viz::ApplicationSession& document) {
                                         const JSONObject section = document.section("digitize");
                                         if (!section.empty()) {
                                             static_cast<void>(session.from_json(section));
                                         }
                                     });
    return {};
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

DigitizeWindow::DigitizeWindow(ApplicationFrame& frame, Application& application, DigitizeSession& session)
: m_frame(frame)
, m_application(application)
, m_session(session)
, m_theme(frame.theme())
{
    const Dispatcher dispatcher = [&application](std::function<void()> task) {
        application.post(std::move(task));
    };
    m_scene = std::make_unique<DigitizeScene>(session, dispatcher);
    m_scene->view().set_text_metrics(&frame.text_metrics());
    m_next = std::make_unique<DigitizeNextFigure>(session);
    m_nextView = std::make_unique<FigureView>(*m_next, m_theme);
    m_points = std::make_unique<DigitizePointsFigure>(session);
    m_pointsView = std::make_unique<FigureView>(*m_points, m_theme);
    for (FigureView* view : {m_nextView.get(), m_pointsView.get()}) {
        view->set_text_metrics(&frame.text_metrics());
    }
    // A point clicked is selected; the inspector offers to take it again or remove it
    m_points->set_click_handler([this](const std::string& label) { select(label); });

    frame.set_chrome_handler([this](const std::string& command) { return chrome_command(command); });
    frame.set_inspect_handler([this]() { return inspect(); });
    // A file dropped on the window gives its digitization, as File > Use Digitization of File
    frame.set_drop_handler([this](const std::vector<std::filesystem::path>& files) { run("digitize.load", JSONObject{{"file", utf8_from_path(files.front())}}); },
                           "sub-01-dig.fif");
    frame.set_theme_listener([this](const Theme& theme) { apply_theme(theme); });
    // The Fastrak is read in every frame; its stylus button takes points
    frame.set_frame_handler([this](std::int64_t) {
        m_session.ensure_surface();
        m_session.poll();
    });
    m_listener = session.add_listener([this](DigitizeSession::Change change) { on_change(change); });

    frame.set_menu_order({"File", "Edit", "View", "Digitizer", "Digitization", "*", "Window", "Help"});
    frame.set_menu_layout("File", {"digitize.load", "-", "digitize.save", "digitize.save_bids"});
    frame.set_menu_layout("Digitizer", {"digitize.connect", "digitize.disconnect"});
    frame.set_menu_layout("Digitization", {"digitize.take", "-", "digitize.clear"});
    frame.shell().set_rail(rail_entries(), {});
    std::vector<StepLayout> steps;
    for (const auto& [id, label] : kSteps) {
        StepLayout step;
        step.step = id;
        step.active = std::string(id) == "save" ? "points" : "head";
        steps.push_back(step);
    }
    frame.window_layout().set_steps(steps);
    if (std::optional<TileLayout> layout = TileLayout::from_json(kLayout)) {
        frame.window_layout().set_base(std::move(*layout));
    }
    frame.workspace().set_empty_text("No digitizer connected", "Connect one with Digitizer \xE2\x80\xBA Connect, or the palette (Ctrl+K).");
    build_forms();
    apply_theme(m_theme);
    show_tiles(!session.device().empty() || !session.digitization().points().empty());
    update_identity();
    update_steps();
    update_welcome();
    update_status();
    update_inspector();
}

//=============================================================================================================

DigitizeWindow::~DigitizeWindow()
{
    m_session.remove_listener(m_listener);
}

//=============================================================================================================

void DigitizeWindow::run(const std::string& id, const JSONObject& params)
{
    const CommandOutcome done = m_application.run(id, params);
    if (!done) {
        const CommandError& error = done.error();
        m_frame.notify(std::format("{} failed", id), error.hint.empty() ? error.message : error.message + ". " + error.hint, StatusSeverity::Negative);
    }
}

//=============================================================================================================

void DigitizeWindow::select(const std::string& label)
{
    m_points->set_selected(m_points->selected() == label ? std::string() : label);
    read_forms();
    update_inspector();
}

//=============================================================================================================

bool DigitizeWindow::chrome_command(const std::string& command)
{
    if (command == "step.connect" || command == "welcome.preset.polhemus") {
        m_frame.trigger("digitize.connect");
        return true;
    }
    if (command == "welcome.preset.simulated") {
        run("digitize.connect", JSONObject{{"device", "simulated"}});
        return true;
    }
    if (command == "welcome.preset.session") {
        m_frame.trigger("app.open");
        return true;
    }
    if (command == "step.save") {
        // Without the LPA, nasion and RPA there is no head frame to write in: say so instead of asking for a file
        if (!m_session.digitization().reference_to_head()) {
            m_frame.notify("Nothing to save yet", "Take the LPA, nasion and RPA first: they define the head frame the points are written in.", StatusSeverity::Info);
            return true;
        }
        m_frame.trigger("digitize.save");
        return true;
    }
    if (command.starts_with("step.")) {
        // A step of the digitization: its first point not taken is the next one
        const std::string step = command.substr(5);
        const HeadDigitization& digitization = m_session.digitization();
        if (step == "fiducials" || step == "hpi" || step == "eeg") {
            const DigitizationTarget next = digitization.next_target();
            if (std::string(to_string(next.phase)) != step) {
                std::string first;
                if (step == "fiducials") {
                    first = "LPA";
                } else if (step == "hpi" && digitization.hpi_count() > 0) {
                    first = "HPI 1";
                } else if (step == "eeg" && !digitization.montage().electrodes.empty()) {
                    first = digitization.montage().electrodes.front().name;
                }
                if (!first.empty() && !digitization.find(first)) {
                    run("digitize.repeat", JSONObject{{"label", first}});
                }
            }
        }
        if (m_tilesShown) {
            m_frame.workspace().focus_tile("head");
        }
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
    if (command.starts_with("point.select.")) {
        // A point of the list clicked
        const std::string label = command.substr(13);
        if (m_session.digitization().find(label)) {
            m_points->set_selected(std::string());
            select(label);
        }
        return true;
    }
    if (command == "point.repeat" || command == "point.remove" || command == "point.skip") {
        if (!m_points->selected().empty()) {
            run("digitize." + command.substr(6), JSONObject{{"label", m_points->selected()}});
            if (command != "point.repeat") {
                select(std::string());
            }
        }
        return true;
    }
    if (command == "status.theme") {
        run("view.theme");
        return true;
    }
    return false;
}

//=============================================================================================================

void DigitizeWindow::on_change(DigitizeSession::Change change)
{
    m_scene->update(change);
    m_next->refresh();
    if (change == DigitizeSession::Change::Stylus) {
        return;
    }
    if (change == DigitizeSession::Change::Points && !m_points->selected().empty() && !m_session.digitization().find(m_points->selected())) {
        m_points->set_selected(std::string());
    }
    m_points->refresh();
    show_tiles(!m_session.device().empty() || !m_session.digitization().points().empty());
    read_forms();
    update_identity();
    update_steps();
    update_welcome();
    update_inspector();
    update_status();
}

//=============================================================================================================

void DigitizeWindow::apply_theme(const Theme& theme)
{
    m_theme = theme;
    for (FigureView* view : {m_nextView.get(), m_pointsView.get()}) {
        view->set_theme(theme);
        view->set_background(theme.surface);
    }
    m_next->set_theme(theme);
    m_points->set_theme(theme);
    m_scene->set_theme(theme);
    for (FormView* view : {m_actionsView.get(), m_setupView.get(), m_pointView.get()}) {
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

void DigitizeWindow::show_tiles(bool shown)
{
    if (shown == m_tilesShown) {
        return;
    }
    m_tilesShown = shown;
    TileWorkspace& workspace = m_frame.workspace();
    if (!shown) {
        for (const char* id : {"head", "next", "points"}) {
            workspace.remove_tile(id);
        }
        return;
    }
    m_frame.add_view(tile_of("head", "Head", Icon::Head, &m_scene->view()));
    m_frame.add_view(tile_of("next", "Next point", Icon::Target, m_nextView.get()), "head", DockSide::Right);
    m_frame.add_view(tile_of("points", "Points", Icon::Notes, m_pointsView.get()), "next", DockSide::Bottom);
    m_frame.window_layout().enter(current_step());
}

//=============================================================================================================

std::string DigitizeWindow::current_step() const
{
    if (m_session.device().empty() && m_session.digitization().points().empty()) {
        return "connect";
    }
    if (!m_session.saved().empty() && m_session.digitization().complete()) {
        return "save";
    }
    return std::string(to_string(m_session.digitization().next_target().phase));
}

//=============================================================================================================

void DigitizeWindow::build_forms()
{
    m_actionsForm = std::make_unique<SettingsForm>();
    m_actionsForm->add_action("take", "Take point");
    m_actionsForm->add_action("verify", "Check reference sensor");
    m_actionsForm->add_action("connect", "Connect digitizer");
    m_actionsForm->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        // The form may change while the command runs
        m_application.post([this, key]() {
            if (key == "take") {
                run("digitize.take");
            } else if (key == "verify") {
                run("digitize.verify", JSONObject{{"label", "Nasion"}});
            } else if (key == "connect") {
                if (m_session.device().empty()) {
                    m_frame.trigger("digitize.connect");
                } else {
                    run("digitize.disconnect");
                }
            }
        });
    });

    // The montage and the coils, generated from the schemas of digitize.montage and digitize.hpi_coils
    m_setupForm = std::make_unique<SettingsForm>();
    for (const char* id : {"digitize.montage", "digitize.hpi_coils"}) {
        if (const RegistryCommand* command = m_frame.commands().find(id)) {
            std::vector<ControlDescription> controls = CommandModel::argument_controls(*command);
            std::erase_if(controls, [](const ControlDescription& control) { return control.id == "file"; });
            for (ControlDescription& control : controls) {
                if (control.id == "montage") {
                    control.label = "Montage";
                } else if (control.id == "count") {
                    control.label = "HPI coils";
                }
            }
            add_controls(*m_setupForm, controls);
        }
    }
    m_setupForm->add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (m_applying || !value) {
            return;
        }
        const char* id = key == "count" ? "digitize.hpi_coils" : "digitize.montage";
        // The montage of a file is chosen with its file (digitize.montage file=...)
        if (key == "montage" && std::holds_alternative<std::string>(*value)) {
            const std::string& chosen = std::get<std::string>(*value);
            if (!is_standard_digitization_montage(chosen)) {
                return;
            }
        }
        if (const RegistryCommand* command = m_frame.commands().find(id)) {
            const JSONObject params = CommandModel::arguments_of(*command, {{key, *value}});
            if (!params.empty()) {
                m_application.post([this, id, params]() { run(id, params); });
            }
        }
    });

    m_pointForm = std::make_unique<SettingsForm>();
    m_pointForm->add_action("repeat", "Take again");
    m_pointForm->add_action("remove", "Remove");
    m_pointForm->add_action("skip", "Skip electrode");
    m_pointForm->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        m_application.post([this, key]() { chrome_command("point." + key); });
    });

    m_actionsView = std::make_unique<FormView>(*m_actionsForm, inspector_theme(m_theme));
    m_setupView = std::make_unique<FormView>(*m_setupForm, inspector_theme(m_theme));
    m_pointView = std::make_unique<FormView>(*m_pointForm, inspector_theme(m_theme));
    for (FormView* view : {m_actionsView.get(), m_setupView.get(), m_pointView.get()}) {
        view->set_text_metrics(&m_frame.text_metrics());
    }
    read_forms();
}

//=============================================================================================================

void DigitizeWindow::read_forms()
{
    const HeadDigitization& digitization = m_session.digitization();
    m_applying = true;
    const bool connected = !m_session.device().empty();
    m_actionsForm->set_enabled("take", connected, "Connect the digitizer first");
    m_actionsForm->set_enabled("verify", connected && digitization.count(FIFFV_POINT_CARDINAL) == 3,
                               connected ? "Take the LPA, nasion and RPA first" : "Connect the digitizer first");
    m_actionsForm->set_label("take", std::format("Take {}", digitization.next_target().label));
    m_actionsForm->set_label("connect", connected ? "Disconnect" : "Connect digitizer");
    // A montage read from a file is a choice of its own while it is used
    const std::string source = m_session.montage_source();
    std::vector<SettingChoice> montages = {SettingChoice{"colin27_1020", "10-20 (94 electrodes)"},
                                           SettingChoice{"colin27_1010", "10-10 (73 electrodes)"},
                                           SettingChoice{"colin27_1005", "10-05 (343 electrodes)"},
                                           SettingChoice{"none", "No EEG"}};
    const bool fromFile = !is_standard_digitization_montage(source);
    if (fromFile) {
        montages.push_back(SettingChoice{digitization.montage().name, std::format("{} ({} electrodes)", digitization.montage().name, digitization.montage().electrodes.size())});
    }
    m_setupForm->set_choices("montage", montages);
    m_setupForm->set_value("montage", fromFile ? digitization.montage().name : source);
    m_setupForm->set_value("count", static_cast<double>(digitization.hpi_count()));
    const std::string& selected = m_points->selected();
    const bool electrode = std::ranges::find(digitization.montage().electrodes, selected, &DigitizationElectrode::name) != digitization.montage().electrodes.end();
    m_pointForm->set_enabled("skip", electrode, "Select an EEG electrode of the montage in the list");
    m_pointForm->set_label("repeat", selected.empty() ? std::string("Take again") : std::format("Take {} again", selected));
    m_applying = false;
}

//=============================================================================================================

void DigitizeWindow::update_identity()
{
    const HeadDigitization& digitization = m_session.digitization();
    m_frame.shell().set_identity("MNE Digitize", m_session.device_description(),
                                 digitization.points().empty() ? std::string() : std::format("{} \xC2\xB7 next {}", plural(digitization.points().size(), "point", "points"), digitization.next_target().label));
}

//=============================================================================================================

void DigitizeWindow::update_steps()
{
    const std::string current = current_step();
    const HeadDigitization& digitization = m_session.digitization();
    const auto done = [&](const std::string& id) {
        if (id == "connect") {
            return !m_session.device().empty();
        }
        if (id == "fiducials") {
            return digitization.count(FIFFV_POINT_CARDINAL) == 3;
        }
        if (id == "hpi") {
            return digitization.count(FIFFV_POINT_HPI) == digitization.hpi_count();
        }
        if (id == "eeg") {
            return digitization.complete();
        }
        if (id == "head_shape") {
            return digitization.complete() && digitization.count(FIFFV_POINT_EXTRA) > 0;
        }
        return !m_session.saved().empty();
    };
    std::vector<WorkflowStep> steps;
    for (const auto& [id, label] : kSteps) {
        WorkflowStep step;
        step.id = id;
        step.label = label;
        step.state = id == current ? WorkflowStep::State::Current : (done(id) ? WorkflowStep::State::Done : WorkflowStep::State::Upcoming);
        steps.push_back(step);
    }
    m_frame.shell().set_steps(std::move(steps));
    if (m_tilesShown && current != m_frame.window_layout().step()) {
        m_frame.window_layout().enter(current);
    }
}

//=============================================================================================================

void DigitizeWindow::update_welcome()
{
    if (m_tilesShown) {
        m_frame.shell().set_welcome(std::nullopt);
        return;
    }
    WelcomeContent welcome;
    welcome.title = "Welcome to MNE Digitize";
    welcome.subtitle = "Digitizes a head before a measurement: fiducials, HPI coils, EEG electrodes and head shape, relative to a head reference sensor.";
    welcome.presets = {card_of("polhemus", "Connect a Polhemus Fastrak", "The stylus on station 1, the head reference sensor on station 2, on a serial port.", Icon::Plug, true,
                               "Connect"),
                       card_of("simulated", "Try the simulated digitizer", "A stylus that touches the points of a head made of the montage, without hardware.", Icon::Target,
                               false, "Simulate"),
                       card_of("session", "Open a session", "The points, montage and coils of an earlier session of MNE Digitize.", Icon::Bookmark, false, "Open session")};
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
    welcome.recent_title = "Recent sessions";
    welcome.recent_empty = "No recent sessions yet";
    welcome.footer = "Every action is also a command: Ctrl+K for the palette, mne_mcp for agents, MNE Scan's Digitize step";
    m_frame.shell().set_welcome(std::move(welcome));
}

//=============================================================================================================

void DigitizeWindow::update_status()
{
    const HeadDigitization& digitization = m_session.digitization();
    const std::vector<DigitizationWarning> warnings = digitization.warnings();
    std::vector<StatusItem> items;
    items.push_back(status_of("device", m_session.device().empty() ? std::string("No digitizer") : m_session.device_description(), Icon::Plug,
                              m_session.device().empty() ? StatusSeverity::Neutral : StatusSeverity::Positive));
    items.push_back(status_of("points", plural(digitization.points().size(), "point", "points"), Icon::Target));
    items.push_back(status_of("frame", digitization.reference_to_head() ? std::string("Head coordinates") : std::string("Before the fiducials"), Icon::Head,
                              digitization.reference_to_head() ? StatusSeverity::Positive : StatusSeverity::Neutral));
    if (!warnings.empty()) {
        items.push_back(status_of("checks", plural(warnings.size(), "check finds something", "checks find something"), Icon::AlertTriangle, StatusSeverity::Warning));
    }
    items.push_back(status_of("theme", m_theme.name, m_theme.is_dark ? Icon::Moon : Icon::Sun, StatusSeverity::Neutral, true, "Switch theme"));
    items.push_back(status_of("version", "MNE Digitize " + m_application.description().version, std::nullopt, StatusSeverity::Neutral, true));
    m_frame.shell().set_status(std::move(items));

    std::vector<HealthIndicator> health;
    if (!m_session.device().empty()) {
        health.push_back(HealthIndicator{"points", "Points", std::to_string(digitization.points().size()), StatusSeverity::Info, "Points taken"});
        health.push_back(HealthIndicator{"checks", "Checks", warnings.empty() ? std::string("clear") : std::to_string(warnings.size()),
                                         warnings.empty() ? StatusSeverity::Positive : StatusSeverity::Warning, "Fiducials, head shape, montage and reference sensor"});
    }
    m_frame.shell().set_health(std::move(health));
}

//=============================================================================================================

void DigitizeWindow::update_inspector()
{
    if (!m_tilesShown) {
        m_frame.shell().set_inspector({}, {}, false);
        return;
    }
    std::map<std::string, bool> expanded;
    for (const InspectorSection& section : m_frame.shell().inspector_sections()) {
        expanded[section.id] = section.expanded;
    }
    const HeadDigitization& digitization = m_session.digitization();
    std::vector<InspectorSection> sections;

    InspectorSection device;
    device.id = "digitizer";
    device.title = "Digitizer";
    device.chip = m_session.device().empty() ? std::string("Not connected") : (m_session.device() == "simulated" ? std::string("Simulated") : std::string("Fastrak"));
    device.chip_severity = m_session.device().empty() ? StatusSeverity::Neutral : StatusSeverity::Positive;
    device.rows = {row_of("Device", m_session.device().empty() ? std::string("none") : m_session.device_description()),
                   row_of("Head frame", digitization.reference_to_head() ? std::string("from the fiducials") : std::string("after LPA, nasion and RPA"),
                          digitization.reference_to_head() ? StatusSeverity::Positive : StatusSeverity::Neutral)};
    device.client = m_actionsView.get();
    device.client_height = 3.0 * 44.0 + 12.0;
    sections.push_back(std::move(device));

    InspectorSection setup;
    setup.id = "setup";
    setup.title = "Digitization";
    setup.chip = digitization.montage().name;
    setup.rows = {row_of("Fiducials", std::format("{} of 3", digitization.count(FIFFV_POINT_CARDINAL)), StatusSeverity::Neutral, true),
                  row_of("HPI coils", std::format("{} of {}", digitization.count(FIFFV_POINT_HPI), digitization.hpi_count()), StatusSeverity::Neutral, true),
                  row_of("EEG", std::format("{} of {}{}", digitization.count(FIFFV_POINT_EEG), digitization.montage().electrodes.size(), digitization.skipped().empty() ? std::string() : std::format(", {} skipped", digitization.skipped().size())),
                         StatusSeverity::Neutral, true),
                  row_of("Head shape", std::to_string(digitization.count(FIFFV_POINT_EXTRA)), StatusSeverity::Neutral, true)};
    setup.client = m_setupView.get();
    setup.client_height = 24.0 + 44.0 * static_cast<double>(m_setupForm->fields().size());
    sections.push_back(std::move(setup));

    const std::vector<DigitizationWarning> warnings = digitization.warnings();
    InspectorSection checks;
    checks.id = "checks";
    checks.title = "Checks";
    checks.chip = warnings.empty() ? std::string("Clear") : std::to_string(warnings.size());
    checks.chip_severity = warnings.empty() ? StatusSeverity::Positive : StatusSeverity::Warning;
    for (const DigitizationWarning& warning : warnings) {
        checks.rows.push_back(row_of(warning.label, std::format("{:.1f} mm > {:.0f} mm", warning.distance_mm, warning.threshold_mm), StatusSeverity::Warning, true));
    }
    if (const std::optional<DigitizationVerification>& verification = digitization.verification()) {
        checks.rows.push_back(row_of("Reference sensor", std::format("{} again {:.1f} mm", verification->label, verification->distance_mm),
                                     verification->distance_mm > digitization.thresholds().reference_moved_mm ? StatusSeverity::Warning : StatusSeverity::Positive, true));
    }
    if (checks.rows.empty()) {
        checks.rows.push_back(row_of("Found", digitization.reference_to_head() ? std::string("nothing") : std::string("after the fiducials")));
    }
    sections.push_back(std::move(checks));

    const std::string& selected = m_points->selected();
    if (const std::optional<std::size_t> index = digitization.find(selected)) {
        const DigitizationPoint& point = digitization.points()[*index];
        InspectorSection chosen;
        chosen.id = "point";
        chosen.title = point.label;
        chosen.chip = std::format("ident {}", point.ident);
        if (const std::optional<Eigen::Vector3d> position = digitization.head_position(point)) {
            chosen.rows.push_back(row_of("Head x, y, z", std::format("{:.1f}, {:.1f}, {:.1f} mm", position->x() * 1000.0, position->y() * 1000.0, position->z() * 1000.0),
                                         StatusSeverity::Neutral, true));
        }
        chosen.client = m_pointView.get();
        chosen.client_height = 3.0 * 44.0 + 12.0;
        sections.push_back(std::move(chosen));
    }

    if (!m_session.saved().empty()) {
        InspectorSection saved;
        saved.id = "saved";
        saved.title = "Saved";
        saved.chip = plural(m_session.saved().size(), "file", "files");
        saved.chip_severity = StatusSeverity::Positive;
        for (const std::filesystem::path& file : m_session.saved()) {
            saved.rows.push_back(row_of("File", utf8_from_path(file.filename())));
        }
        sections.push_back(std::move(saved));
    }
    for (InspectorSection& section : sections) {
        section.expanded = expanded.contains(section.id) ? expanded[section.id] : true;
    }
    // Titled after what it shows, as the inspectors of the other applications
    m_frame.shell().set_inspector("Head digitization", std::move(sections), true);
}

//=============================================================================================================

std::vector<RailEntry> DigitizeWindow::rail_entries() const
{
    return {RailEntry{"order", Icon::Target, "Order", 0, false}, RailEntry{"help", Icon::Help, "Help", 0, true}};
}

//=============================================================================================================

void DigitizeWindow::show_side_panel(const std::string& id)
{
    auto form = std::make_unique<SettingsForm>();
    std::string title;
    if (id == "order") {
        title = "How a head is digitized";
        form->add_info("reference", "Reference sensor", "Fix it on the forehead first; every point is taken relative to it, so the head may move.", "Before");
        form->add_info("fiducials", "1. Fiducials", "LPA, nasion, RPA - they define the head frame (x through LPA and RPA, y to the nasion).", "Order");
        form->add_info("hpi", "2. HPI coils", std::format("{} coils, at their centres.", m_session.digitization().hpi_count()), "Order");
        form->add_info("eeg", "3. EEG electrodes", std::format("{} electrodes of {}, in its order; skip those not on the head.", m_session.digitization().montage().electrodes.size(), m_session.digitization().montage().name),
                       "Order");
        form->add_info("shape", "4. Head shape", "Points on the scalp, the forehead and the nose, as many as wanted.", "Order");
        form->add_info("verify", "Check", "Take the nasion again at the end: more than 5 mm off means the reference sensor moved.", "After");
    } else if (id == "help") {
        title = "About MNE Digitize";
        form->add_info("version", "Version", m_application.description().version);
        form->add_info("what", "MNE Digitize", "Digitizes a head on the shared application frame of MNE-CPP: every action is a command (Ctrl+K), reachable over the "
                                               "control channel and by agents through mne_mcp; MNE Scan's Digitize step runs the same commands.");
        form->add_info("files", "Files", "-dig.fif as mne.io.write_dig, BIDS electrodes and coordinate system as MNE-BIDS writes them.");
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

JSONObject DigitizeWindow::inspect() const
{
    JSONArray sections;
    for (const InspectorSection& section : m_frame.shell().inspector_sections()) {
        sections.append(section.id);
    }
    return JSONObject{{"step", current_step()},
                      {"tiles_shown", m_tilesShown},
                      {"selected", m_points->selected()},
                      {"side_panel", m_sidePanel},
                      {"inspector", sections},
                      {"scene", m_scene->inspect()}};
}
