//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrowseWindow: the chrome and views of MNE Browse on the shared application frame.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "browse_window.h"
#include "browse_filter_step.h"

#include <mne/core/core.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <map>
#include <set>
#include <tuple>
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

/** The tiles: the traces on the left, the averages and covariance over the events and the filter on the right. */
constexpr const char* kLayout = R"({"version": 1, "focus": "raw", "maximised": "", "detached": [],
 "root": {"split": "horizontal", "weights": [0.62, 0.38], "children": [
   {"tabs": ["raw"], "active": 0},
   {"split": "vertical", "weights": [0.58, 0.42], "children": [{"tabs": ["averages", "covariance"], "active": 0}, {"tabs": ["filter", "events"], "active": 0}]}]}})";

/** @return What each step shows (D57); the Data step shows every tile. */
std::vector<StepLayout> step_layouts()
{
    // The traces beside what the step makes of them, each with the room it needs
    const auto step = [](std::string id, std::vector<std::string> tiles, std::string active, double share = 0.0) {
        StepLayout layout;
        layout.step = std::move(id);
        if (share > 0.0 && tiles.size() == 2) {
            layout.arrangement = std::format(R"({{"version": 1, "focus": "{}", "root": {{"split": "horizontal", "weights": [{}, {}], "children": [{{"tabs": ["{}"]}}, {{"tabs": ["{}"]}}]}}}})",
                                             tiles[1], 1.0 - share, share, tiles[0], tiles[1]);
        }
        layout.tiles = std::move(tiles);
        layout.active = std::move(active);
        return layout;
    };
    return {step("data", {}, "raw"),
            step("channels", {"raw"}, "raw"),
            step("filter", {"raw", "filter"}, "filter", 0.45),
            step("events", {"raw", "events"}, "events", 0.38),
            step("ssp", {"raw"}, "raw"),
            step("average", {"raw", "averages"}, "averages", 0.55),
            step("covariance", {"raw", "covariance"}, "covariance", 0.5),
            step("save", {}, "raw")};
}

/** @return The tool panel of the rail that is a step's panel; empty for a step with settings of its own. */
std::string tool_panel_of(const std::string& step)
{
    static const std::map<std::string, std::string> tools{{"data", "recording"}, {"channels", "selections"}, {"events", "events"}, {"ssp", "projectors"}};
    const auto found = tools.find(step);
    return found != tools.end() ? found->second : std::string();
}

/** The tile ids. */
constexpr std::array<const char*, 5> kTiles = {"raw", "averages", "covariance", "filter", "events"};

/** The channel types of the averages tile, in the order of its view kinds. */
constexpr std::array<const char*, 3> kEvokedTypes = {"grad", "mag", "eeg"};

/** @return The name of an event id the session knows (BrowseSession::event_name()); empty for one it only numbers. */
std::string known_event_name(const BrowseSession& session, int id)
{
    std::string name = session.event_name(id);
    return name == std::format("Event {}", id) ? std::string() : name;
}

Theme panel_theme(const Theme& theme)
{
    Theme panel = theme;
    panel.background = theme.surface;
    panel.padding = 10.0;
    return panel;
}

/** @return "1.5 s", "2 min 30 s" or "1 h 2 min". */
std::string duration_text(double seconds)
{
    if (seconds < 120.0) {
        return std::format("{:.1f} s", seconds);
    }
    if (seconds < 3600.0) {
        return std::format("{:.0f} min {:.0f} s", std::floor(seconds / 60.0), std::fmod(seconds, 60.0));
    }
    return std::format("{:.0f} h {:.0f} min", std::floor(seconds / 3600.0), std::floor(std::fmod(seconds, 3600.0) / 60.0));
}

/** @return The filter in a few words: "1–40 Hz", "> 0.1 Hz", "stop 45–55 Hz", "off". */
std::string filter_text(const RawFilter& filter)
{
    if (filter.empty()) {
        return "none";
    }
    std::string text = filter.highpass > 0.0 && filter.lowpass > filter.highpass ? std::format("{:g}\xE2\x80\x93{:g} Hz", filter.highpass, filter.lowpass)
        : filter.highpass > 0.0 && filter.lowpass > 0.0                          ? std::format("stop {:g}\xE2\x80\x93{:g} Hz", filter.lowpass, filter.highpass)
        : filter.highpass > 0.0                                                  ? std::format("> {:g} Hz", filter.highpass)
        : filter.lowpass > 0.0                                                   ? std::format("< {:g} Hz", filter.lowpass)
                                                                                 : std::string();
    if (!filter.notch.empty()) {
        text += std::format("{}notch {:g}", text.empty() ? "" : " \xC2\xB7 ", filter.notch.front());
    }
    return filter.active ? text : text + " (off)";
}

/** @return A tile that cannot be closed; built by assignment, as GCC asks of designated initializers. */
WorkbenchTile tile_of(const std::string& id, const std::string& title, Icon icon, RenderSurfaceClient* client, const std::string& short_title = {})
{
    WorkbenchTile tile;
    tile.id = id;
    tile.title = title;
    tile.icon = icon;
    tile.client = client;
    tile.closable = false;
    tile.short_title = short_title;
    return tile;
}

/** @return A quick control of a tile. */
QuickControl control_of(const std::string& id, QuickControl::Kind kind, const std::string& label, const std::string& tooltip)
{
    QuickControl control;
    control.id = id;
    control.kind = kind;
    control.label = label;
    control.tooltip = tooltip;
    return control;
}

/** @return A toggle among the quick controls of a tile. */
QuickControl toggle_of(const std::string& id, const std::string& label, Icon icon, bool on, bool enabled, const std::string& tooltip)
{
    QuickControl control = control_of(id, QuickControl::Kind::Toggle, label, tooltip);
    control.icon = icon;
    control.on = on;
    control.enabled = enabled;
    return control;
}

/** @return An item of the status bar. */
StatusItem status_of(const std::string& id, const std::string& text, std::optional<Icon> icon, const std::string& tooltip = {})
{
    StatusItem item;
    item.id = id;
    item.text = text;
    item.icon = icon;
    item.tooltip = tooltip;
    return item;
}

/** Adds an outlined action as wide as the panel: everything but the main action of a panel, and list entries. */
void add_secondary(SettingsForm& form, const std::string& key, const std::string& label, const std::string& group)
{
    SettingField field;
    field.key = key;
    field.kind = SettingField::Kind::Action;
    field.label = label;
    field.group = group;
    field.secondary = true;
    form.add(std::move(field));
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

BrowseWindow::BrowseWindow(ApplicationFrame& frame, Application& application, BrowseSession& session, BrowseCommands& commands)
: m_frame(frame)
, m_application(application)
, m_session(session)
, m_commands(commands)
, m_theme(frame.theme())
{
    const BrowseRunner runner = [this](const std::string& id, const JSONObject& params) {
        run(id, params);
    };
    m_traces = std::make_unique<BrowseTraces>(session, runner, [&application](std::function<void()> task) { application.post(std::move(task)); });
    m_evoked = std::make_unique<BrowseEvokedFigure>(session);
    m_evokedView = std::make_unique<FigureView>(*m_evoked, m_theme);
    m_topography = std::make_unique<BrowseTopographyFigure>(session);
    m_topographyView = std::make_unique<FigureView>(*m_topography, m_theme);
    m_filter = std::make_unique<BrowseFilterFigure>(session);
    m_filterView = std::make_unique<FigureView>(*m_filter, m_theme);
    m_covariance = std::make_unique<BrowseCovarianceFigure>(session);
    m_covarianceView = std::make_unique<FigureView>(*m_covariance, m_theme);
    m_traces->client().set_text_metrics(&frame.text_metrics());
    m_analysis = std::make_unique<BrowseAnalysis>(session);
    m_analysis->set_text_metrics(&frame.text_metrics());
    for (FigureView* view : {m_evokedView.get(), m_topographyView.get(), m_filterView.get(), m_covarianceView.get()}) {
        view->set_text_metrics(&frame.text_metrics());
    }

    TileWorkspace::Callbacks callbacks = frame.workspace().callbacks();
    callbacks.view_kind_changed = [this](const std::string& tile, int kind) {
        if (tile == "averages" && kind >= 0 && kind < static_cast<int>(kEvokedTypes.size())) {
            run("browse.average.show", JSONObject{{"type", kEvokedTypes.at(static_cast<std::size_t>(kind))}, {"layout", m_session.view().evoked_layout}});
        }
    };
    callbacks.quick_control = [this](const std::string& tile, const std::string& control, QuickControlAction action, int value) {
        if (tile == "raw" && control == "filter") {
            run("browse.filter.toggle");
        } else if (tile == "raw" && control == "ssp") {
            const bool on = std::ranges::any_of(m_session.projectors(), [](const Projection& p) { return p.active; });
            run("browse.proj.all", JSONObject{{"on", !on}});
        } else if (tile == "raw" && control == "butterfly") {
            run("browse.display", JSONObject{{"butterfly", !m_session.view().butterfly}});
        } else if (tile == "raw" && control == "window") {
            const double duration = m_session.view().duration;
            run("browse.view", JSONObject{{"start", m_session.view().start}, {"duration", action == QuickControlAction::Increment ? duration * 2.0 : duration / 2.0}});
        } else if (tile == "averages" && control == "layout") {
            run("browse.average.show", JSONObject{{"type", m_session.view().evoked_type}, {"layout", value == 1 ? "topography" : "butterfly"}});
        }
    };
    callbacks.menu_item = [this](const std::string& tile, const std::string& item) {
        if (tile == "averages" && item.starts_with("condition.")) {
            run("browse.average.show",
                JSONObject{{"type", m_session.view().evoked_type}, {"layout", "butterfly"}, {"condition", item.substr(std::string_view("condition.").size())}});
        }
    };
    frame.workspace().set_callbacks(callbacks);

    frame.set_chrome_handler([this](const std::string& command) { return chrome_command(command); });
    frame.set_inspect_handler([this]() { return inspect(); });
    // Closing, opening another recording and changing the open file ask first
    frame.set_command_guard([this](const std::string& id, const JSONObject& params) { return !ask_first(id, params); });
    frame.set_unsaved_handler([this]() { return unsaved_rows(); });
    // A recording dropped on the window opens as with File > Open Raw Data
    frame.set_drop_handler([this](const std::vector<std::filesystem::path>& files) { run("browse.open", JSONObject{{"file", utf8_from_path(files.front())}}); },
                           "sample_audvis_raw.fif");
    frame.set_save_handler([this]() { run("browse.step", JSONObject{{"step", "save"}}); });
    frame.set_theme_listener([this](const Theme& theme) { apply_theme(theme); });
    m_jobListener = application.add_job_listener([this](const JobStatus& job) { on_job(job); });
    m_listener = session.add_listener([this](BrowseSession::Change change) { on_change(change); });
    // The Save step lists what is not saved
    session.set_saved_listener([this]() { m_application.post([this]() { refresh_side_panel(); }); });
    commands.set_step_listener([this](const std::string& step) { on_step(step); });

    // The menus in the order of the work: open, save, the files of each kind; the steps' menus after View
    frame.set_menu_order({"File", "Edit", "View", "Process", "Adjust", "*", "Window", "Help"});
    frame.set_menu_layout("File", {"browse.open", "browse.sample.open", "browse.close", "-", "browse.raw.save", "browse.bads.apply", "browse.bads.copy", "-", "browse.annotations.load", "browse.annotations.save", "browse.events.load", "browse.events.save", "browse.bads.load", "browse.bads.save", "browse.proj.load", "browse.proj.save", "-", "browse.average.load", "browse.average.save", "browse.covariance.save", "-", "browse.info"});
    frame.set_menu_layout("Edit", {"browse.annotations.add", "browse.events.add", "browse.bads.replace"});
    frame.set_menu_layout("View", {"browse.page.previous", "browse.page.next", "browse.events.jump", "browse.view", "-", "browse.display", "browse.average.show"});
    frame.set_menu_layout("Process", {"browse.events.find", "-", "browse.proj.compute", "browse.proj.eeg_reference", "-", "browse.average", "browse.covariance.raw", "browse.covariance.epochs"});
    frame.set_menu_layout("Adjust", {"browse.filter", "browse.filter.toggle", "-", "browse.proj.all", "-", "browse.selection", "browse.scales", "browse.average.parameters"});
    frame.shell().set_rail(rail_entries(), {});
    set_up_tools();
    frame.workspace().set_empty_text("No recording open", "Open a raw data file or the MNE sample data (File menu or Ctrl+K).");
    frame.window_layout().set_steps(step_layouts());
    if (std::optional<TileLayout> layout = TileLayout::from_json(kLayout)) {
        frame.window_layout().set_base(std::move(*layout));
    }
    apply_theme(m_theme);
    show_tiles(session.is_open());
    if (session.is_open()) {
        m_traces->update(BrowseSession::Change::Recording);
    }
    m_evoked->refresh();
    m_topography->refresh(m_evoked->condition_colors());
    m_filter->refresh();
    m_covariance->refresh();
    update_tiles();
    update_identity();
    update_steps();
    update_welcome();
    update_status();
    update_health();
    update_inspector();
    update_event_strip();
}

//=============================================================================================================

BrowseWindow::~BrowseWindow()
{
    m_application.remove_job_listener(m_jobListener);
    if (m_cancelAnalysis) {
        m_cancelAnalysis->store(true);
    }
    m_session.remove_listener(m_listener);
    m_session.set_saved_listener({});
    m_commands.set_step_listener({});
}

//=============================================================================================================

void BrowseWindow::find_events()
{
    // Finding the events again finds the same ones: the note says what was found
    const std::string channel = m_session.default_stim_channel();
    const CommandOutcome done = m_application.run("browse.events.find", {});
    if (!done) {
        const CommandError& error = done.error();
        m_frame.notify("Find Events failed", error.hint.empty() ? error.message : error.message + ". " + error.hint, StatusSeverity::Negative);
        return;
    }
    m_frame.notify("Find Events", std::format("{} events on {}", m_session.events().rows(), channel.empty() ? std::string("the stimulus channel") : channel),
                   StatusSeverity::Positive);
}

void BrowseWindow::run(const std::string& id, const JSONObject& params)
{
    if (ask_first(id, params)) {
        return;
    }
    const RegistryCommand* command = m_frame.commands().find(id);
    const std::string label = command != nullptr && !command->label.empty() ? command->label : id;
    m_application.start(id, params, [this, alive = std::weak_ptr<bool>(m_alive), label](const CommandOutcome& done) {
        if (alive.expired()) {
            return;
        }
        if (!done) {
            const CommandError& error = done.error();
            if (error.code != "cancelled") {
                m_frame.notify(std::format("{} failed", label), error.hint.empty() ? error.message : error.message + ". " + error.hint, StatusSeverity::Negative);
            }
        } else if (done->is_object() && done->to_object().contains("summary")) {
            m_frame.notify(label, (*done)["summary"].to_std_string(), StatusSeverity::Positive);
        }
    });
}

//=============================================================================================================

std::vector<InspectorRow> BrowseWindow::unsaved_rows() const
{
    std::vector<InspectorRow> rows;
    for (const auto& [kind, value] : m_session.unsaved()) {
        rows.push_back(InspectorRow{.label = kind, .value = value, .severity = StatusSeverity::Warning, .mono = false, .level = -1.0});
    }
    return rows;
}

//=============================================================================================================

bool BrowseWindow::ask_first(const std::string& id, const JSONObject& params)
{
    const std::string name = utf8_from_path(m_session.file().filename());
    if ((id == "browse.filter" || id == "browse.filter.toggle") && m_session.is_open()) {
        const RawFilter& before = m_session.filter();
        const JSONObject edit = id == "browse.filter.toggle" ? JSONObject{{"active", !before.active}} : params;
        const auto filter = apply_browse_filter_params(before, edit, m_session.sfreq());
        if (filter && *filter != before) {
            RawFilter off = before;
            off.active = false;
            const std::string warning = *filter == off ? std::string() : browse_filter_warning(*filter, m_session.sfreq(), m_session.samples());
            if (!warning.empty()) {
                m_pendingFilter = edit;
                ConfirmationDialog dialog;
                dialog.id = "browse.long_filter";
                dialog.title = filter->active ? "Apply a long filter?" : "Design a long filter?";
                dialog.message = warning;
                dialog.severity = StatusSeverity::Warning;
                dialog.confirm_label = filter->active ? "Apply anyway" : "Design anyway";
                dialog.destructive = true;
                m_frame.shell().show_dialog(dialog);
                return true;
            }
        }
    }
    if (id == "browse.average.parameters" && params.empty() && m_session.is_open()) {
        // The menu's Averaging Preferences: the Average step's form with the values now, nothing changed
        run("browse.step", JSONObject{{"step", "average"}});
        return true;
    }
    if ((id == "browse.close" || id == "browse.open" || id == "browse.sample.open") && !params["discard"].to_bool(false) && !m_session.unsaved().empty()) {
        m_pending = {id, params};
        ConfirmationDialog dialog;
        dialog.id = "browse.unsaved";
        dialog.title = id == "browse.close" ? std::format("Close {} without saving?", name) : std::format("Open another recording without saving?");
        dialog.message = std::format("This work on {} is in no file yet and is lost. Save\xE2\x80\xA6 shows where to save it.", name);
        dialog.details = unsaved_rows();
        dialog.severity = StatusSeverity::Warning;
        dialog.confirm_label = "Discard changes";
        dialog.alternative_label = "Save\xE2\x80\xA6";
        dialog.destructive = true;
        m_frame.shell().show_dialog(dialog);
        return true;
    }
    if (id == "browse.bads.apply" && !params["confirm"].to_bool(false) && m_session.is_open()) {
        ConfirmationDialog dialog;
        dialog.id = "browse.bads.apply";
        dialog.title = std::format("Write the bad channels into {}?", name);
        dialog.message = "Only the list of bad channels in this file changes; its data, annotations, projectors and events stay as they are. Save As\xE2\x80\xA6 "
                         "writes a copy instead.";
        dialog.details = {InspectorRow{.label = "Folder", .value = utf8_from_path(m_session.file().parent_path()), .severity = StatusSeverity::Neutral, .mono = false, .level = -1.0},
                          InspectorRow{.label = "Bad channels",
                                       .value = m_session.bads().empty() ? std::string("none") : join(m_session.bads(), ", "),
                                       .severity = StatusSeverity::Neutral,
                                       .mono = false,
                                       .level = -1.0}};
        dialog.severity = StatusSeverity::Warning;
        dialog.confirm_label = "Write into the file";
        dialog.alternative_label = "Save As\xE2\x80\xA6";
        dialog.destructive = true;
        m_frame.shell().show_dialog(dialog);
        return true;
    }
    return false;
}

//=============================================================================================================

bool BrowseWindow::chrome_command(const std::string& command)
{
    if (command == "dialog.confirm.browse.long_filter" || command == "dialog.cancel.browse.long_filter") {
        const auto pending = std::exchange(m_pendingFilter, std::nullopt);
        if (pending && command == "dialog.confirm.browse.long_filter") {
            apply_filter_edit(*pending);
        }
        return true;
    }
    if (command == "dialog.confirm.browse.unsaved") {
        JSONObject params = m_pending.second;
        params.insert("discard", true);
        run(m_pending.first, params);
        return true;
    }
    if (command == "dialog.alternative.browse.unsaved") {
        run("browse.step", JSONObject{{"step", "save"}});
        return true;
    }
    if (command == "dialog.confirm.browse.bads.apply") {
        run("browse.bads.apply", JSONObject{{"confirm", true}});
        return true;
    }
    if (command == "dialog.alternative.browse.bads.apply") {
        m_frame.trigger("browse.bads.copy");
        return true;
    }
    if (command == "dialog.cancel.browse.unsaved" || command == "dialog.cancel.browse.bads.apply") {
        return true;
    }
    if (command.starts_with("step.")) {
        run("browse.step", JSONObject{{"step", command.substr(5)}});
        return true;
    }
    if (command == "welcome.preset.sample") {
        run("browse.sample.open");
        return true;
    }
    if (command == "welcome.preset.file") {
        m_frame.trigger("browse.open");
        return true;
    }
    if (command == "welcome.preset.session") {
        m_frame.trigger("app.open");
        return true;
    }
    if (command.starts_with("welcome.recent.")) {
        const auto index = static_cast<std::size_t>(std::atoi(command.substr(15).c_str()));
        if (index < m_recent.size()) {
            run("app.open", JSONObject{{"file", m_recent[index]}});
        }
        return true;
    }
    if (command.starts_with("rail.")) {
        show_side_panel(command.substr(5), true);
        return true;
    }
    if (command == "status.analysis" && m_cancelAnalysis) {
        m_cancelAnalysis->store(true);
        m_application.cancel_job(m_jobId);
        show_status();
        return true;
    }
    if (command == "status.theme") {
        run("view.theme");
        return true;
    }
    if (command == "status.filter" || command == "health.filter") {
        run("browse.step", JSONObject{{"step", "filter"}});
        return true;
    }
    if (command == "status.events" || command == "health.events") {
        run("browse.step", JSONObject{{"step", "events"}});
        return true;
    }
    if (command == "status.ssp" || command == "health.ssp") {
        run("browse.step", JSONObject{{"step", "ssp"}});
        return true;
    }
    if (command == "status.bads" || command == "health.bads") {
        run("browse.step", JSONObject{{"step", "channels"}});
        return true;
    }
    return false;
}

//=============================================================================================================

void BrowseWindow::on_change(BrowseSession::Change change)
{
    // A control client may have changed the recording or design while the question was open.
    if (change == BrowseSession::Change::Recording || change == BrowseSession::Change::Filter) {
        m_pendingFilter.reset();
        m_filterError.clear();
    }
    m_traces->update(change);
    switch (change) {
        case BrowseSession::Change::Recording:
            m_averageError.clear();
            m_conditionsError.clear();
            show_tiles(m_session.is_open());
            m_evoked->refresh();
            m_topography->refresh(m_evoked->condition_colors());
            m_filter->refresh();
            m_covariance->refresh();
            break;
        case BrowseSession::Change::Filter:
            m_filter->refresh();
            break;
        case BrowseSession::Change::Averages:
        case BrowseSession::Change::Bads:
            m_evoked->refresh();
            m_topography->refresh(m_evoked->condition_colors());
            break;
        case BrowseSession::Change::Covariance:
            m_covariance->refresh();
            if (m_tilesShown) {
                m_frame.workspace().focus_tile("covariance");
            }
            break;
        case BrowseSession::Change::View:
            m_evoked->refresh();
            m_topography->refresh(m_evoked->condition_colors());
            break;
        case BrowseSession::Change::Events:
        case BrowseSession::Change::Annotations:
        case BrowseSession::Change::Projectors:
            break;
    }
    if (change == BrowseSession::Change::Averages && m_tilesShown && !m_session.averages().empty()) {
        m_frame.workspace().focus_tile("averages");
    }
    update_tiles();
    if (change != BrowseSession::Change::View) {
        update_identity();
        update_steps();
        update_welcome();
        update_health();
        update_inspector();
        refresh_side_panel();
    }
    update_status();
    update_event_strip();
}

//=============================================================================================================

void BrowseWindow::on_step(const std::string& step)
{
    // The tiles the step needs, as the person left them in it
    m_frame.window_layout().enter(step);
    update_steps();
    // A step whose panel is a tool of the rail shows that tool; the others their own settings
    const std::string tool = tool_panel_of(step);
    show_side_panel(tool.empty() ? std::string("step") : tool, false);
}

//=============================================================================================================

void BrowseWindow::apply_theme(const Theme& theme)
{
    m_theme = theme;
    m_traces->set_theme(theme);
    for (FigureView* view : {m_evokedView.get(), m_topographyView.get(), m_filterView.get(), m_covarianceView.get()}) {
        view->set_theme(theme);
        view->set_background(theme.surface);
    }
    m_evoked->set_theme(theme);
    m_topography->set_theme(theme);
    m_topography->refresh(m_evoked->condition_colors());
    m_filter->set_theme(theme);
    m_covariance->set_theme(theme);
    for (FormView* view : {m_eventsView.get(), m_projectorView.get(), m_sideView.get()}) {
        if (view != nullptr) {
            view->set_theme(panel_theme(theme));
        }
    }
    update_status();
}

//=============================================================================================================

void BrowseWindow::show_tiles(bool shown)
{
    if (shown == m_tilesShown) {
        return;
    }
    m_tilesShown = shown;
    TileWorkspace& workspace = m_frame.workspace();
    if (!shown) {
        for (const char* id : kTiles) {
            workspace.remove_tile(id);
        }
        for (const char* id : {"spectrum", "topomap"}) {
            workspace.remove_tile(id);
        }
        return;
    }
    build_events_form();
    WorkbenchTile raw = tile_of("raw", "Raw data", Icon::Wave, &m_traces->client());
    // The tools of the palette work on the traces
    raw.tools = &m_traces->client();
    m_frame.add_view(std::move(raw));
    WorkbenchTile averages = tile_of("averages", "Averages", Icon::Activity, m_evokedView.get(), "Avg");
    averages.view_kinds = {"Gradiometers", "Magnetometers", "EEG"};
    m_frame.add_view(std::move(averages), "raw", DockSide::Right);
    m_frame.add_view(tile_of("covariance", "Covariance matrix", Icon::Grid, m_covarianceView.get(), "Cov"), "averages", DockSide::Center);
    m_frame.add_view(tile_of("filter", "Filter response", Icon::Filter, m_filterView.get()), "averages", DockSide::Bottom);
    m_frame.add_view(tile_of("events", "Event list", Icon::Flag, m_eventsView.get()), "filter", DockSide::Center);
    m_frame.window_layout().enter(m_commands.step());
}

//=============================================================================================================

void BrowseWindow::update_tiles()
{
    if (!m_tilesShown) {
        return;
    }
    TileWorkspace& workspace = m_frame.workspace();
    if (const WorkbenchTile* raw = workspace.tile("raw")) {
        WorkbenchTile tile = *raw;
        const BrowseView& view = m_session.view();
        tile.badge = std::format("{} \xC2\xB7 {}", utf8_from_path(m_session.file().filename()), view.selection);
        tile.short_badge = view.selection;
        const bool ssp = std::ranges::any_of(m_session.projectors(), [](const Projection& p) { return p.active; });
        QuickControl window = control_of("window", QuickControl::Kind::Stepper, "Window", "Length of the time window");
        window.value = std::format("{:.3g} s", view.duration);
        tile.quick_controls = {toggle_of("filter", "Filter", Icon::Filter, m_session.filter().applies(), !m_session.filter().empty(), "Filter on or off (Ctrl+F)"),
                               toggle_of("ssp", "SSP", Icon::Layers, ssp, !m_session.projectors().empty(), "All projectors on or off"),
                               toggle_of("butterfly", "Butterfly", Icon::Activity, view.butterfly, true, "The channels of a type in one lane"), window};
        tile.quick_controls[0].reason = "No filter set: set a high-pass, a low-pass or a notch in the Filter step";
        tile.quick_controls[1].reason = "The recording has no projectors";
        tile.status = m_session.filter().applies() ? StatusSeverity::Info : StatusSeverity::Neutral;
        tile.status_text = m_session.filter().applies() ? filter_text(m_session.filter()) : std::string();
        workspace.update_tile(tile);
    }
    if (const WorkbenchTile* averages = workspace.tile("averages")) {
        WorkbenchTile tile = *averages;
        const BrowseView& view = m_session.view();
        const auto type = std::ranges::find(kEvokedTypes, view.evoked_type);
        tile.view_kind = type != kEvokedTypes.end() ? static_cast<int>(type - kEvokedTypes.begin()) : 0;
        tile.client = view.evoked_layout == "topography" ? static_cast<RenderSurfaceClient*>(m_topographyView.get()) : m_evokedView.get();
        QuickControl layout = control_of("layout", QuickControl::Kind::Choice, "Layout", "Butterfly plot or the sensor layout");
        layout.options = {"Butterfly", "Topography"};
        layout.selected = view.evoked_layout == "topography" ? 1 : 0;
        // Without averages the channel types and the layout have nothing to show
        layout.enabled = !m_session.averages().empty();
        layout.reason = "No averages yet: average the epochs in the Average step";
        tile.view_kinds = m_session.averages().empty() ? std::vector<std::string>() : std::vector<std::string>{"Gradiometers", "Magnetometers", "EEG"};
        tile.quick_controls = {layout};
        tile.menu.clear();
        for (const BrowseAverage& average : m_session.averages()) {
            const bool current = average.name == view.evoked_condition || (view.evoked_condition.empty() && &average == &m_session.averages().front());
            MenuItemDescription item;
            item.id = "condition." + average.name;
            item.label = average.name;
            item.checkable = true;
            item.checked = current;
            tile.menu.push_back(std::move(item));
        }
        tile.badge.clear();
        tile.short_badge.clear();
        if (!m_session.averages().empty()) {
            const auto chosen = std::ranges::find(m_session.averages(), view.evoked_condition, &BrowseAverage::name);
            const BrowseAverage& average = chosen != m_session.averages().end() ? *chosen : m_session.averages().front();
            tile.badge = view.evoked_layout == "topography" ? std::format("{} conditions", m_session.averages().size())
                                                            : std::format("{} \xC2\xB7 N {}", average.name, average.evoked.nave);
            tile.short_badge = view.evoked_layout == "topography" ? std::format("{} cond.", m_session.averages().size()) : std::format("N {}", average.evoked.nave);
        }
        workspace.update_tile(tile);
    }
    if (const WorkbenchTile* covariance = workspace.tile("covariance")) {
        WorkbenchTile tile = *covariance;
        const std::optional<BrowseCovariance>& cov = m_session.covariance();
        tile.badge = cov ? std::format("{} \xC2\xB7 {} channels", cov->source == "raw" ? "raw data" : "epochs", cov->covariance.names.size()) : std::string();
        workspace.update_tile(tile);
    }
    if (const WorkbenchTile* events = workspace.tile("events")) {
        WorkbenchTile tile = *events;
        tile.badge = std::format("{} events \xC2\xB7 {} annotations", m_session.events().rows(), m_session.annotations().size());
        tile.short_badge = std::format("{}", m_session.events().rows());
        workspace.update_tile(tile);
    }
    if (const WorkbenchTile* filter = workspace.tile("filter")) {
        WorkbenchTile tile = *filter;
        tile.badge = filter_text(m_session.filter());
        tile.status = m_session.filter().applies() ? StatusSeverity::Positive : StatusSeverity::Neutral;
        tile.status_text = m_session.filter().applies() ? std::string("On") : std::string();
        workspace.update_tile(tile);
    }
}

//=============================================================================================================

void BrowseWindow::update_identity()
{
    if (!m_session.is_open()) {
        m_frame.shell().set_identity("MNE Browse", "", "");
        return;
    }
    const Info& info = m_session.info();
    m_frame.shell().set_identity("MNE Browse", utf8_from_path(m_session.file().filename()),
                                 std::format("{} channels \xC2\xB7 {:.1f} Hz \xC2\xB7 {}", info.nchan, m_session.sfreq(), duration_text(m_session.samples() / m_session.sfreq())));
}

//=============================================================================================================

void BrowseWindow::update_steps()
{
    std::vector<WorkflowStep> steps;
    const bool open = m_session.is_open();
    for (const BrowseStep& step : browse_steps()) {
        WorkflowStep shown;
        shown.id = step.id;
        shown.label = step.label;
        bool done = false;
        if (step.id == "data") {
            done = open;
        } else if (step.id == "channels") {
            done = open && !m_session.bads().empty();
        } else if (step.id == "filter") {
            done = open && m_session.filter().applies();
        } else if (step.id == "events") {
            done = open && m_session.events().rows() > 0;
        } else if (step.id == "ssp") {
            done = open && std::ranges::any_of(m_session.projectors(), [](const Projection& p) { return p.active; });
        } else if (step.id == "average") {
            done = open && !m_session.averages().empty();
        } else if (step.id == "covariance") {
            done = open && m_session.covariance().has_value();
        }
        if (step.id == m_commands.step()) {
            shown.state = WorkflowStep::State::Current;
        } else if (done) {
            shown.state = WorkflowStep::State::Done;
        } else {
            shown.state = WorkflowStep::State::Upcoming;
        }
        steps.push_back(std::move(shown));
    }
    m_frame.shell().set_steps(std::move(steps));
}

//=============================================================================================================

void BrowseWindow::update_welcome()
{
    if (m_session.is_open()) {
        m_frame.shell().set_welcome(std::nullopt);
        return;
    }
    WelcomeContent welcome;
    welcome.title = "Welcome to MNE Browse";
    welcome.subtitle = "Raw MEG and EEG as in MNE-C's mne_browse_raw: bad channels, filtering, events, SSP, averaging and the noise covariance - "
                       "each computed as MNE-Python computes it.";
    const auto card = [](std::string id, std::string title, std::string description, Icon icon, bool primary, std::string action) {
        PresetCard c;
        c.id = std::move(id);
        c.title = std::move(title);
        c.description = std::move(description);
        c.icon = icon;
        c.primary = primary;
        c.action_label = std::move(action);
        return c;
    };
    welcome.presets = {card("sample", "Open the MNE sample data", "sample_audvis_raw.fif: 306 MEG and 60 EEG channels, auditory and visual stimuli, events 1 to 4.",
                            Icon::Sparkle, true, "Open sample data"),
                       card("file", "Open raw data", "FIFF, EDF, BDF or BrainVision - read into memory, its events found on the stimulus channel.", Icon::Folder, false,
                            "Open file"),
                       card("session", "Open a session", "A session of MNE Browse: its file, bad channels, filter, events, annotations and projectors.", Icon::Bookmark,
                            false, "Open session")};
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
    welcome.footer = "Every action is also a command: press Ctrl+K for the palette";
    m_frame.shell().set_welcome(std::move(welcome));
}

//=============================================================================================================

void BrowseWindow::update_status()
{
    std::vector<StatusItem> items;
    if (m_session.is_open()) {
        const BrowseView& view = m_session.view();
        items.push_back(status_of("file", utf8_from_path(m_session.file().filename()), Icon::Folder, utf8_from_path(m_session.file())));
        StatusItem window = status_of("window", std::format("{:.2f}\xE2\x80\x93{:.2f} s of {:.1f} s", view.start, view.start + view.duration, m_session.samples() / m_session.sfreq()), Icon::Clock);
        window.mono = true;
        items.push_back(std::move(window));
        const Expected<RawFilterDesign> designed = design_raw_filter(m_session.sfreq(), m_session.filter());
        std::string design;
        if (designed && designed->band) {
            design = describe_filter(*designed->band);
        }
        if (designed && designed->notch) {
            design += (design.empty() ? "" : "\n") + describe_filter(*designed->notch);
        }
        StatusItem filter = status_of("filter", std::format("Filter {}", filter_text(m_session.filter())), Icon::Filter, design);
        filter.severity = m_session.filter().applies() ? StatusSeverity::Positive : StatusSeverity::Neutral;
        items.push_back(std::move(filter));
        const auto on = std::ranges::count_if(m_session.projectors(), [](const Projection& p) { return p.active; });
        items.push_back(status_of("ssp", std::format("SSP {}/{}", on, m_session.projectors().size()), Icon::Layers));
        StatusItem bads = status_of("bads", std::format("{} bad", m_session.bads().size()), Icon::AlertTriangle);
        bads.severity = m_session.bads().empty() ? StatusSeverity::Neutral : StatusSeverity::Warning;
        items.push_back(std::move(bads));
    } else {
        items.push_back(status_of("file", "No recording", Icon::Folder));
    }
    StatusItem theme = status_of("theme", m_theme.name, m_theme.is_dark ? Icon::Moon : Icon::Sun, "Switch theme");
    theme.right = true;
    items.push_back(std::move(theme));
    StatusItem version = status_of("version", "MNE Browse " + m_application.description().version, std::nullopt);
    version.right = true;
    items.push_back(std::move(version));
    m_statusItems = std::move(items);
    show_status();
}

//=============================================================================================================

void BrowseWindow::on_job(const JobStatus& job)
{
    if (job.command != "browse.average" && job.command != "browse.covariance.raw" && job.command != "browse.covariance.epochs" && job.command != "browse.proj.compute" && job.command != "browse.ubm.extract") {
        return;
    }
    if (job.state == JobState::Running && m_jobId != job.id) {
        m_jobId = job.id;
        m_jobLabel = job.label;
        m_epochsRead = 0;
        m_cancelAnalysis = std::make_shared<std::atomic<bool>>(false);
        // The frame announces a computing job before starting its worker. Report actual reads, not a guessed
        // completion percentage: rejection and the final covariance decomposition can take very different times.
        m_commands.watch_analysis([this, app = &m_application, alive = std::weak_ptr<bool>(m_alive), cancel = m_cancelAnalysis,
                                   count = 0, next = std::chrono::steady_clock::time_point{}]() mutable {
            if (cancel->load()) {
                return false;
            }
            ++count;
            const auto now = std::chrono::steady_clock::now();
            if (now >= next) {
                next = now + std::chrono::milliseconds(100);
                app->post([this, alive, cancel, count]() {
                    if (!alive.expired() && cancel == m_cancelAnalysis) {
                        m_epochsRead = count;
                        show_status();
                    }
                });
            }
            return true;
        });
    } else if (job.state != JobState::Running && m_jobId == job.id) {
        m_jobId.clear();
        m_cancelAnalysis.reset();
    }
    show_status();
}

//=============================================================================================================

void BrowseWindow::show_status()
{
    auto items = m_statusItems;
    if (m_cancelAnalysis) {
        const auto text = m_cancelAnalysis->load() ? "Cancelling " + m_jobLabel : std::format("Cancel {} ({} read)", m_jobLabel, m_epochsRead);
        items.insert(items.begin(), status_of("analysis", text, Icon::Clock, "Epochs or segments read before rejection. Click to cancel; no partial result is applied."));
    }
    m_frame.shell().set_status(std::move(items));
}

//=============================================================================================================

void BrowseWindow::update_health()
{
    std::vector<HealthIndicator> health;
    if (m_session.is_open()) {
        health.push_back(HealthIndicator{"bads", "Bad", std::to_string(m_session.bads().size()), m_session.bads().empty() ? StatusSeverity::Positive : StatusSeverity::Warning,
                                         "Bad channels; a click on a channel name marks one"});
        health.push_back(HealthIndicator{"filter", "Filter", filter_text(m_session.filter()), m_session.filter().applies() ? StatusSeverity::Info : StatusSeverity::Neutral,
                                         "High-pass, low-pass and notch"});
        const auto on = std::ranges::count_if(m_session.projectors(), [](const Projection& p) { return p.active; });
        health.push_back(HealthIndicator{"ssp", "SSP", std::format("{}/{}", on, m_session.projectors().size()), on > 0 ? StatusSeverity::Info : StatusSeverity::Neutral,
                                         "Projectors on"});
        health.push_back(HealthIndicator{"events", "Events", std::to_string(m_session.events().rows()), StatusSeverity::Neutral, "Events of the stimulus channel and by hand"});
    }
    m_frame.shell().set_health(std::move(health));
}

//=============================================================================================================

void BrowseWindow::update_event_strip()
{
    if (!m_session.is_open()) {
        m_frame.shell().set_event_strip(EventStripContent{.start = 0.0, .end = 1.0, .now = 0.0, .keys = {}, .markers = {}, .summary = {}});
        return;
    }
    EventStripContent strip;
    const double length = m_session.samples() / m_session.sfreq();
    strip.start = 0.0;
    strip.end = length;
    strip.now = std::min(length, m_session.view().start + m_session.view().duration);
    std::set<int> ids;
    const Eigen::MatrixXi& events = m_session.events();
    for (Eigen::Index i = 0; i < events.rows(); ++i) {
        ids.insert(events(i, 2));
        strip.markers.push_back(TimelineMarker{(events(i, 0) - m_session.first_sample()) / m_session.sfreq(), std::to_string(events(i, 2)), browse_event_color(events(i, 2), m_theme), false});
    }
    for (const Annotation& annotation : m_session.annotations()) {
        strip.markers.push_back(TimelineMarker{annotation.onset, annotation.description, m_theme.negative, true, annotation.duration});
    }
    for (const int id : ids) {
        strip.keys.push_back(MarkerKey{std::to_string(id), m_session.event_name(id), browse_event_color(id, m_theme)});
    }
    strip.summary = std::format("{} events \xC2\xB7 {} annotations", events.rows(), m_session.annotations().size());
    m_frame.shell().set_event_strip(std::move(strip));
}

//=============================================================================================================

void BrowseWindow::update_inspector()
{
    if (!m_session.is_open()) {
        m_frame.shell().set_inspector({}, {}, false);
        return;
    }
    std::map<std::string, bool> expanded;
    for (const InspectorSection& section : m_frame.shell().inspector_sections()) {
        expanded[section.id] = section.expanded;
    }
    const auto keep = [&](InspectorSection& section, bool fallback) {
        const auto found = expanded.find(section.id);
        section.expanded = found != expanded.end() ? found->second : fallback;
    };
    std::vector<InspectorSection> sections;
    const Info& info = m_session.info();

    InspectorSection recording;
    recording.id = "recording";
    recording.title = "Measurement";
    recording.chip = utf8_from_path(m_session.file().extension());
    recording.chip_severity = StatusSeverity::Info;
    std::map<std::string, int> types;
    for (int k = 0; k < info.nchan; ++k) {
        try {
            ++types[info.channel_type(k)];
        } catch (const std::invalid_argument&) {
            ++types["misc"];
        }
    }
    std::string channels;
    for (const auto& [type, count] : types) {
        channels += (channels.empty() ? "" : " \xC2\xB7 ") + std::format("{} {}", count, type);
    }
    recording.rows.push_back(InspectorRow{"Channels", channels, StatusSeverity::Neutral, false, -1.0});
    recording.rows.push_back(InspectorRow{"Sampling rate", std::format("{:.3f} Hz", m_session.sfreq()), StatusSeverity::Neutral, true, -1.0});
    recording.rows.push_back(InspectorRow{"Duration", duration_text(m_session.samples() / m_session.sfreq()), StatusSeverity::Neutral, true, -1.0});
    recording.rows.push_back(InspectorRow{"Samples", std::format("{} \xE2\x80\x93 {}", m_session.first_sample(), m_session.last_sample()), StatusSeverity::Neutral, true, -1.0});
    recording.rows.push_back(InspectorRow{"Recorded band", std::format("{:g} \xE2\x80\x93 {:g} Hz", info.highpass, info.lowpass), StatusSeverity::Neutral, true, -1.0});
    recording.rows.push_back(InspectorRow{"Stimulus channel", m_session.default_stim_channel().empty() ? std::string("none") : m_session.default_stim_channel(),
                                          StatusSeverity::Neutral, false, -1.0});
    recording.rows.push_back(InspectorRow{"Layout", m_session.layout_name().empty() ? std::string("none") : m_session.layout_name(), StatusSeverity::Neutral, false, -1.0});
    keep(recording, true);
    sections.push_back(std::move(recording));

    InspectorSection bads;
    bads.id = "bads";
    bads.title = "Bad channels";
    bads.chip = std::to_string(m_session.bads().size());
    bads.chip_severity = m_session.bads().empty() ? StatusSeverity::Positive : StatusSeverity::Warning;
    for (const std::string& bad : m_session.bads()) {
        const int k = info.channelIndex(bad);
        std::string type = "misc";
        try {
            type = k >= 0 ? info.channel_type(k) : type;
        } catch (const std::invalid_argument&) {
        }
        bads.rows.push_back(InspectorRow{bad, type, StatusSeverity::Warning, false, -1.0});
    }
    if (m_session.bads().empty()) {
        bads.rows.push_back(InspectorRow{"None", "a click on a channel name marks one", StatusSeverity::Neutral, false, -1.0});
    }
    keep(bads, true);
    sections.push_back(std::move(bads));

    InspectorSection filter;
    filter.id = "filter";
    filter.title = "Filter";
    filter.chip = m_session.filter().applies() ? "On" : "Off";
    filter.chip_severity = m_session.filter().applies() ? StatusSeverity::Positive : StatusSeverity::Neutral;
    const RawFilter& current = m_session.filter();
    filter.rows.push_back(InspectorRow{"High-pass", current.highpass > 0.0 ? std::format("{:g} Hz", current.highpass) : std::string("none"), StatusSeverity::Neutral, true, -1.0});
    filter.rows.push_back(InspectorRow{"Low-pass", current.lowpass > 0.0 ? std::format("{:g} Hz", current.lowpass) : std::string("none"), StatusSeverity::Neutral, true, -1.0});
    std::string notch;
    for (const double f : current.notch) {
        notch += (notch.empty() ? "" : ", ") + std::format("{:g}", f);
    }
    filter.rows.push_back(InspectorRow{"Notch", notch.empty() ? std::string("none") : notch + " Hz", StatusSeverity::Neutral, true, -1.0});
    if (const std::string summary = browse_filter_summary(m_session.sfreq(), current); !summary.empty()) {
        filter.rows.push_back(InspectorRow{"Design", summary, StatusSeverity::Neutral, true, -1.0});
    }
    keep(filter, true);
    sections.push_back(std::move(filter));

    build_projector_form();
    InspectorSection projectors;
    projectors.id = "projectors";
    projectors.title = "Projectors";
    const auto on = std::ranges::count_if(m_session.projectors(), [](const Projection& p) { return p.active; });
    projectors.chip = std::format("{}/{}", on, m_session.projectors().size());
    projectors.chip_severity = on > 0 ? StatusSeverity::Info : StatusSeverity::Neutral;
    projectors.client = m_projectorView.get();
    projectors.client_height = std::max<double>(1, static_cast<double>(m_session.projectors().size())) * 36.0 + 12.0;
    keep(projectors, true);
    sections.push_back(std::move(projectors));

    InspectorSection events;
    events.id = "events";
    events.title = "Events";
    events.chip = std::to_string(m_session.events().rows());
    std::map<int, int> byId;
    for (Eigen::Index i = 0; i < m_session.events().rows(); ++i) {
        ++byId[m_session.events()(i, 2)];
    }
    for (const auto& [id, count] : byId) {
        const std::string name = known_event_name(m_session, id);
        events.rows.push_back(InspectorRow{std::format("Id {}{}", id, name.empty() ? std::string() : " \xC2\xB7 " + name), std::to_string(count), StatusSeverity::Neutral, true, -1.0});
    }
    if (!m_session.annotations().empty()) {
        events.rows.push_back(InspectorRow{"Annotations", std::to_string(m_session.annotations().size()), StatusSeverity::Info, true, -1.0});
    }
    keep(events, false);
    sections.push_back(std::move(events));

    if (!m_session.averages().empty()) {
        InspectorSection averages;
        averages.id = "averages";
        averages.title = "Averages";
        averages.chip = std::to_string(m_session.averages().size());
        averages.chip_severity = StatusSeverity::Positive;
        for (const BrowseAverage& average : m_session.averages()) {
            const double level = average.events > 0 ? static_cast<double>(average.evoked.nave) / average.events : -1.0;
            averages.rows.push_back(InspectorRow{average.name, std::format("N {} of {}", average.evoked.nave, average.events), StatusSeverity::Neutral, true, level});
        }
        const EpochParameters& parameters = m_session.epoch_parameters();
        averages.rows.push_back(InspectorRow{"Epochs", std::format("{:g} to {:g} s", parameters.tmin, parameters.tmax), StatusSeverity::Neutral, true, -1.0});
        // Why epochs were dropped, as epochs.plot_drop_log counts them: the most frequent reasons
        std::map<std::string, int> reasons;
        for (const BrowseAverage& average : m_session.averages()) {
            for (const auto& [sample, entry] : average.dropped) {
                for (const std::string& reason : entry) {
                    ++reasons[reason];
                }
            }
        }
        std::vector<std::pair<std::string, int>> frequent(reasons.begin(), reasons.end());
        std::ranges::stable_sort(frequent, [](const auto& a, const auto& b) { return a.second > b.second; });
        for (std::size_t k = 0; k < std::min<std::size_t>(frequent.size(), 3); ++k) {
            averages.rows.push_back(InspectorRow{"Dropped: " + frequent[k].first, std::format("{} epochs", frequent[k].second), StatusSeverity::Neutral, true, -1.0});
        }
        keep(averages, true);
        sections.push_back(std::move(averages));
    }

    if (const std::optional<BrowseCovariance>& covariance = m_session.covariance()) {
        InspectorSection cov;
        cov.id = "covariance";
        cov.title = "Noise covariance";
        cov.chip = covariance->source;
        cov.chip_severity = StatusSeverity::Positive;
        cov.rows.push_back(InspectorRow{"Channels", std::to_string(covariance->covariance.names.size()), StatusSeverity::Neutral, true, -1.0});
        cov.rows.push_back(InspectorRow{"Degrees of freedom", std::to_string(covariance->covariance.nfree), StatusSeverity::Neutral, true, -1.0});
        cov.rows.push_back(InspectorRow{covariance->source == "raw" ? "Segments" : "Epochs", std::to_string(covariance->segments), StatusSeverity::Neutral, true, -1.0});
        if (!covariance->event_ids.empty()) {
            std::string ids;
            for (const int id : covariance->event_ids) {
                ids += (ids.empty() ? "" : ", ") + std::to_string(id);
            }
            cov.rows.push_back(InspectorRow{"Event ids", ids, StatusSeverity::Neutral, true, -1.0});
        }
        keep(cov, true);
        sections.push_back(std::move(cov));
    }
    // Titled after what it shows: the recording's file
    m_frame.shell().set_inspector(utf8_from_path(m_session.file().filename()), std::move(sections), true);
}

//=============================================================================================================

void BrowseWindow::build_projector_form()
{
    auto form = std::make_unique<SettingsForm>();
    int index = 0;
    for (const Projection& proj : m_session.projectors()) {
        form->add_bool(std::format("proj.{}", index), proj.desc, proj.active);
        ++index;
    }
    if (m_session.projectors().empty()) {
        form->add_info("none", "No projectors", "Compute them in the SSP step");
    }
    form->add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (m_applyingForm || !value || !key.starts_with("proj.")) {
            return;
        }
        if (const bool* on = std::get_if<bool>(&*value)) {
            const int projector = std::atoi(key.substr(5).c_str());
            m_application.post([this, projector, enabled = *on]() { run("browse.proj.toggle", JSONObject{{"index", projector}, {"on", enabled}}); });
        }
    });
    auto view = std::make_unique<FormView>(*form, panel_theme(m_theme));
    view->set_text_metrics(&m_frame.text_metrics());
    // The inspector takes the new view before the old one goes: it must never keep the old one
    std::swap(m_projectorForm, form);
    std::swap(m_projectorView, view);
    std::vector<InspectorSection> sections = m_frame.shell().inspector_sections();
    for (InspectorSection& section : sections) {
        if (section.client != nullptr && section.client == view.get()) {
            section.client = m_projectorView.get();
        }
    }
    m_frame.shell().set_inspector(m_frame.shell().inspector_title(), std::move(sections), true);
}

//=============================================================================================================

void BrowseWindow::build_events_form()
{
    auto form = std::make_unique<SettingsForm>();
    form->add_action("events.find", "Find events on the stimulus channel", "Events");
    add_secondary(*form, "events.save", "Save events\xE2\x80\xA6", "Events");
    const Eigen::MatrixXi& events = m_session.events();
    const Eigen::Index shown = std::min<Eigen::Index>(events.rows(), 200);
    for (Eigen::Index i = 0; i < shown; ++i) {
        const std::string name = known_event_name(m_session, events(i, 2));
        add_secondary(*form, std::format("event.{}", i),
                      std::format("{:9.3f} s   id {}{}", (events(i, 0) - m_session.first_sample()) / m_session.sfreq(), events(i, 2), name.empty() ? std::string() : "  " + name),
                      std::format("Event list ({} of {})", shown, events.rows()));
    }
    int index = 0;
    for (const Annotation& annotation : m_session.annotations()) {
        add_secondary(*form, std::format("annotation.{}", index++), std::format("{:9.3f} s   {:.2f} s   {}", annotation.onset, annotation.duration, annotation.description),
                      "Annotations");
    }
    form->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        m_application.post([this, key]() {
            if (key == "events.find") {
                find_events();
            } else if (key == "events.save") {
                m_frame.trigger("browse.events.save");
            } else if (key.starts_with("event.")) {
                run("browse.events.jump", JSONObject{{"index", std::atoi(key.substr(6).c_str())}});
            } else if (key.starts_with("annotation.")) {
                const auto annotationIndex = static_cast<std::size_t>(std::atoi(key.substr(11).c_str()));
                if (annotationIndex < m_session.annotations().size()) {
                    const Annotation& annotation = m_session.annotations()[annotationIndex];
                    run("browse.view", JSONObject{{"start", std::max(0.0, annotation.onset - 1.0)}, {"duration", m_session.view().duration}});
                }
            }
        });
    });
    auto view = std::make_unique<FormView>(*form, panel_theme(m_theme));
    view->set_text_metrics(&m_frame.text_metrics());
    std::swap(m_eventsForm, form);
    std::swap(m_eventsView, view);
    if (const WorkbenchTile* tile = m_frame.workspace().tile("events")) {
        WorkbenchTile updated = *tile;
        updated.client = m_eventsView.get();
        m_frame.workspace().update_tile(updated);
    }
}

//=============================================================================================================

std::vector<RailEntry> BrowseWindow::rail_entries() const
{
    // The rail is the tool palette; each step's panel opens from the stepper (the chrome commands rail.<panel> still
    // show the panels), what the recording holds is in the inspector
    return {RailEntry{"help", Icon::Help, "Help", 0, true}};
}

//=============================================================================================================

void BrowseWindow::set_up_tools()
{
    ToolRegistry& tools = m_frame.shell().tools();
    tools.set_tools(trace_tool_descriptions());
    add_trace_tool_options(tools);
    // The actions of a span; those of the zoom go to the focused traces (ToolTarget::tool_action)
    tools.options(std::string(trace_tool::span))->add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (!value) {
            m_application.post([this, key]() { span_action(key); });
        }
    });
    m_traces->set_tools(&tools, [this](const std::string& what, int first, int last, int row) { analyse(what, first, last, row); });
}

//=============================================================================================================

void BrowseWindow::analyse(const std::string& what, int first, int last, int row)
{
    // The type of the channel asked on, else the one of the averages
    std::string type = m_session.view().evoked_type.empty() ? std::string("grad") : m_session.view().evoked_type;
    if (const std::optional<TraceSource::Channel> channel = row >= 0 ? m_traces->client().channels().channel(row) : std::nullopt) {
        type = channel->type_label == "MEG grad" ? "grad" : channel->type_label == "MEG mag" ? "mag"
            : channel->type_label == "EEG"                                                   ? "eeg"
                                                                                             : type;
    }
    const bool spectrum = what == "spectrum";
    const std::string failed = spectrum ? m_analysis->show_spectrum(first, last, type) : m_analysis->show_topomap(first, last, type);
    if (!failed.empty()) {
        m_frame.notify(spectrum ? "No spectrum" : "No topography", failed, StatusSeverity::Warning);
        return;
    }
    const std::string id = spectrum ? "spectrum" : "topomap";
    TileWorkspace& workspace = m_frame.workspace();
    // The traces keep the focus and the tool
    const std::string focused = workspace.layout().focused_tile();
    if (workspace.tile(id) == nullptr) {
        WorkbenchTile tile = tile_of(id, spectrum ? "Spectrum" : "Topography", spectrum ? Icon::Activity : Icon::Topomap,
                                     spectrum ? static_cast<RenderSurfaceClient*>(&m_analysis->spectrum_view()) : &m_analysis->topomap_view(), spectrum ? "PSD" : "Topo");
        tile.closable = true;
        // A tab beside the other result or the averages, which leaves the traces their width; else right of them
        std::string target = "raw";
        for (const char* other : {spectrum ? "topomap" : "spectrum", "averages", "covariance"}) {
            if (target == "raw" && workspace.layout().contains(other)) {
                target = other;
            }
        }
        m_frame.add_view(std::move(tile), target, target == "raw" ? DockSide::Right : DockSide::Center);
    } else if (workspace.is_hidden(id)) {
        m_frame.window_layout().show(id);
    }
    if (const WorkbenchTile* shown = workspace.tile(id)) {
        WorkbenchTile tile = *shown;
        tile.badge = spectrum ? m_analysis->spectrum_title() : m_analysis->topomap_title();
        workspace.update_tile(tile);
    }
    // Shown in front of its stack
    workspace.focus_tile(id);
    if (!focused.empty() && focused != id) {
        workspace.focus_tile(focused);
    }
}

//=============================================================================================================

void BrowseWindow::span_action(const std::string& action)
{
    const std::optional<std::pair<int, int>> span = m_traces->client().tool_span();
    if (!span || !m_session.is_open()) {
        return;
    }
    const auto [first, last] = *span;
    const double t0 = (first - m_session.first_sample()) / m_session.sfreq();
    const double t1 = (last - m_session.first_sample()) / m_session.sfreq();
    if (action == "clear") {
        m_traces->client().clear_tool_span();
    } else if (action == "annotate") {
        const SettingsForm* annotate = m_frame.shell().tools().options(std::string(trace_tool::annotate));
        run("browse.annotations.add", JSONObject{{"onset", t0}, {"duration", (last - first + 1) / m_session.sfreq()}, {"description", annotate != nullptr ? annotation_description(*annotate) : std::string("BAD_")}});
    } else if (action == "spectrum" || action == "topomap") {
        analyse(action, first, last, -1);
    } else if (action == "save") {
        // The span as a raw file of its own, as raw.crop(tmin, tmax).save
        FileDialogRequest request;
        request.kind = FileDialogRequest::Kind::Save;
        request.title = "Save the span as";
        request.filters = {FileDialogFilter{"Raw FIFF", "fif"}};
        RenderSurface* host = m_frame.root().surface();
        const bool shown = host != nullptr && host->show_file_dialog(request, [this, t0, t1](const std::vector<std::string>& paths) {
            if (!paths.empty()) {
                m_application.post([this, file = paths.front(), t0, t1]() { run("browse.raw.save", JSONObject{{"file", file}, {"tmin", t0}, {"tmax", t1}}); });
            }
        });
        if (!shown) {
            m_frame.notify("Save the span", std::format("Run browse.raw.save with tmin {:.3f} and tmax {:.3f}", t0, t1), StatusSeverity::Info);
        }
    }
}

//=============================================================================================================

std::unique_ptr<SettingsForm> BrowseWindow::side_form(const std::string& id, std::string& title)
{
    auto form = std::make_unique<SettingsForm>();
    const std::string step = id == "step" ? m_commands.step() : std::string();
    const auto control = [&form](const std::string& key, const std::string& label, double value, double minimum, double maximum, double stepSize, int decimals,
                                 const std::string& unit, const std::string& group, const std::string& description) {
        ControlDescription c;
        c.id = key;
        c.kind = ControlDescription::Kind::Double;
        c.label = label;
        c.group = group;
        c.description = description;
        c.value = value;
        c.minimum = minimum;
        c.maximum = maximum;
        c.step = stepSize;
        c.decimals = decimals;
        c.unit = unit;
        add_controls(*form, std::span<const ControlDescription>(&c, 1));
    };
    if (id == "recording") {
        // The file actions; the inspector, titled after the file, shows what is in it
        title = "Recording";
        if (m_session.is_open()) {
            form->add_info("file", "File", utf8_from_path(m_session.file().filename()), "Files");
        }
        form->add_action("open", "Open raw data\xE2\x80\xA6", "Files");
        add_secondary(*form, "sample", "Open the MNE sample data", "Files");
        add_secondary(*form, "save.raw", "Save raw data\xE2\x80\xA6", "Files");
        add_secondary(*form, "close", "Close", "Files");
    } else if (id == "selections") {
        title = "Channels and bad channels";
        form->add_info("hint", "Bad channels", "A click on a channel name marks it bad or good; bad channels are left out of projectors, rejection and covariance.",
                       "Bad channels");
        for (const std::string& bad : m_session.bads()) {
            add_secondary(*form, "good." + bad, std::format("{}  \xE2\x80\x94 mark good", bad), "Bad channels");
        }
        add_secondary(*form, "bads.save", "Save bad channels\xE2\x80\xA6", "Bad channels");
        add_secondary(*form, "bads.load", "Load bad channels\xE2\x80\xA6", "Bad channels");
        add_secondary(*form, "bads.apply", "Apply bad channels to the file", "Bad channels");
        for (const auto& [name, channels] : m_session.selections()) {
            add_secondary(*form, "selection." + name, std::format("{}{}  ({})", name == m_session.view().selection ? "\xE2\x96\xB8 " : "", name, channels.size()), "Selections");
            // The selection shown is chosen already
            form->set_enabled("selection." + name, name != m_session.view().selection, "Shown now");
        }
    } else if (id == "events") {
        title = "Events and annotations";
        form->add_action("events.find", "Find events on " + (m_session.default_stim_channel().empty() ? std::string("the stimulus channel") : m_session.default_stim_channel()), "Events");
        add_secondary(*form, "events.next", "Next event", "Events");
        add_secondary(*form, "events.previous", "Previous event", "Events");
        add_secondary(*form, "events.add", "Add an event\xE2\x80\xA6", "Events");
        add_secondary(*form, "events.load", "Load events\xE2\x80\xA6", "Files");
        add_secondary(*form, "events.save", "Save events\xE2\x80\xA6", "Files");
        add_secondary(*form, "annotations.save", "Save annotations\xE2\x80\xA6", "Files");
        form->add_info("hint", "Annotations", "A drag with the right button on the traces annotates a span; 'BAD' spans are left out of averages and covariances.",
                       "Annotations");
    } else if (id == "projectors") {
        title = "Signal-space projection";
        int index = 0;
        for (const Projection& proj : m_session.projectors()) {
            form->add_bool(std::format("proj.{}", index++), proj.desc, proj.active, "Projectors");
        }
        form->add_action("proj.compute", "Compute projectors from the data\xE2\x80\xA6", "Compute");
        add_secondary(*form, "proj.eeg", "Add the average EEG reference", "Compute");
        add_secondary(*form, "proj.load", "Load projectors\xE2\x80\xA6", "Files");
        add_secondary(*form, "proj.save", "Save projectors\xE2\x80\xA6", "Files");
    } else if (step == "filter") {
        title = "Filter";
        add_filter_form(*form, m_session, m_filterError);
    } else if (step == "average") {
        title = "Averaging";
        const EpochParameters& parameters = m_session.epoch_parameters();
        control("average.tmin", "Epoch start", parameters.tmin, -5.0, 0.0, 0.01, 3, "s", "Epochs", "Start relative to the event.");
        control("average.tmax", "Epoch end", parameters.tmax, 0.0, 10.0, 0.01, 3, "s", "Epochs", "End relative to the event.");
        form->add_bool("average.proj", "Apply projectors", parameters.proj, "Epochs");
        form->add_bool("average.baseline", "Baseline", parameters.baseline, "Epochs");
        if (parameters.baseline) {
            // The baseline as mne.Epochs takes it: from the start of the epoch where none is given
            control("average.baseline_min", "Baseline start", parameters.baseline_min.value_or(parameters.tmin), -5.0, 10.0, 0.01, 3, "s", "Epochs",
                    "Start of the baseline; within the epoch.");
            control("average.baseline_max", "Baseline end", parameters.baseline_max.value_or(parameters.tmax), -5.0, 10.0, 0.01, 3, "s", "Epochs",
                    "End of the baseline; within the epoch.");
        }
        if (!m_averageError.empty()) {
            form->add_info("average.error", "Not changed", m_averageError, "Epochs");
            form->set_tone("average.error", SettingField::Tone::Negative);
        }
        const auto limit = [&](const std::map<std::string, double>& limits, const std::string& type) {
            const auto found = limits.find(type);
            return found != limits.end() ? found->second / browse_display_unit(type) : 0.0;
        };
        const std::vector<std::tuple<std::string, std::string, std::string, double>> types{
            {"grad", "Gradiometers", "fT/cm", 100000.0}, {"mag", "Magnetometers", "fT", 100000.0}, {"eeg", "EEG", "\xC2\xB5V", 10000.0}, {"eog", "EOG", "\xC2\xB5V", 10000.0}, {"ecg", "ECG", "mV", 10.0}};
        // One row per event id: averaged or not and the name of its condition; ids of one name average together
        std::map<int, int> counts;
        for (Eigen::Index i = 0; i < m_session.events().rows(); ++i) {
            ++counts[m_session.events()(i, 2)];
        }
        const std::vector<BrowseCondition> conditions = m_session.conditions();
        for (const auto& [eventId, count] : counts) {
            const auto condition = std::ranges::find_if(conditions, [eventId](const BrowseCondition& c) { return std::ranges::find(c.event_ids, eventId) != c.event_ids.end(); });
            form->add_bool(std::format("condition.{}.on", eventId), std::format("Id {} \xC2\xB7 {} events", eventId, count), condition != conditions.end(), "Conditions");
            SettingField name;
            name.key = std::format("condition.{}.name", eventId);
            name.kind = SettingField::Kind::Text;
            name.label = "Name";
            name.default_value = condition != conditions.end() ? condition->name : m_session.event_name(eventId);
            name.group = "Conditions";
            name.commit = SettingField::Commit::WhenFinished;
            name.enabled_if = std::format("condition.{}.on", eventId);
            name.tooltip = "Ids of the same name are averaged together.";
            form->add(std::move(name));
        }
        if (counts.empty()) {
            form->add_info("conditions.none", "Conditions", "No events: find them in the Events step", "Conditions");
        } else {
            form->add_info("conditions.hint", "Combine IDs", "Give them the same name", "Conditions");
        }
        if (!m_conditionsError.empty()) {
            form->add_info("conditions.error", "Not changed", m_conditionsError, "Conditions");
            form->set_tone("conditions.error", SettingField::Tone::Negative);
        }
        form->add_action("average.run", conditions.size() == 1 ? std::string("Average 1 condition") : std::format("Average {} conditions", conditions.size()), "Average");
        add_secondary(*form, "average.save", "Save averages\xE2\x80\xA6", "Average");
        for (const auto& [type, label, unit, maximum] : types) {
            control("average.reject_" + type, label, limit(parameters.reject, type), 0.0, maximum, maximum / 1000.0, type == "ecg" ? 3 : 1, unit, "Rejection", "Peak to peak above it; 0 for none.");
        }
        for (const auto& [type, label, unit, maximum] : types) {
            control("average.flat_" + type, label, limit(parameters.flat, type), 0.0, maximum, maximum / 10000.0, type == "ecg" ? 3 : 1, unit, "Flatness", "Peak to peak below it; 0 for none.");
        }
    } else if (step == "covariance") {
        title = "Noise covariance";
        form->add_action("covariance.raw", "From the raw data (0.2 s segments)", "Compute");
        add_secondary(*form, "covariance.epochs", "From the epochs before the stimulus", "Compute");
        std::string ids;
        for (const BrowseCondition& condition : m_session.conditions()) {
            for (const int eventId : condition.event_ids) {
                ids += (ids.empty() ? "" : ", ") + std::to_string(eventId);
            }
        }
        form->add_info("covariance.conditions", "Event IDs", ids.empty() ? "Find events first" : ids, "Compute");
        add_secondary(*form, "covariance.choose", "Choose the conditions\xE2\x80\xA6", "Compute");
        add_secondary(*form, "covariance.save", "Save covariance\xE2\x80\xA6", "Files");
        form->add_info("hint", "Method", "Empirical, good channels only", "Compute");
    } else if (step == "save") {
        title = "Save";
        for (const auto& [kind, value] : m_session.unsaved()) {
            const std::string shown = kind == "Bad channels" ? std::format("{} channels", m_session.bads().size()) : value;
            form->add_info("unsaved." + kind, kind, shown + ", not saved", "Not saved");
        }
        add_secondary(*form, "bads.save", "Bad channels\xE2\x80\xA6", "Files");
        add_secondary(*form, "events.save", "Events\xE2\x80\xA6", "Files");
        add_secondary(*form, "annotations.save", "Annotations\xE2\x80\xA6", "Files");
        add_secondary(*form, "proj.save", "Projectors\xE2\x80\xA6", "Files");
        add_secondary(*form, "average.save", "Averages\xE2\x80\xA6", "Files");
        add_secondary(*form, "covariance.save", "Noise covariance\xE2\x80\xA6", "Files");
        // What browse.raw.save writes by default: the active filter applied, else the data as recorded
        form->add_action("save.raw",
                         m_session.filter().applies() ? std::format("Raw data, filtered {}\xE2\x80\xA6", filter_text(m_session.filter())) : std::string("Raw data, unfiltered\xE2\x80\xA6"),
                         "Files");
        add_secondary(*form, "session.save", "Session\xE2\x80\xA6", "Files");
    } else if (id == "help") {
        title = "About MNE Browse";
        m_frame.add_about(*form, "Raw data as MNE-C's mne_browse_raw; filters, events, projectors, averages and covariances are computed as MNE-Python "
                                 "computes them. Every action is a command (Ctrl+K), reachable by agents through mne_mcp.");
    } else {
        return nullptr;
    }
    form->add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (m_applyingForm) {
            return;
        }
        // Snapshot text edits before the next click can replace the panel. Dispatch after the form's own handling.
        const JSONArray edited = key.starts_with("condition.") ? conditions_of_form() : JSONArray{};
        m_application.post([this, key, value, edited]() {
            const auto number = [&]() {
                return value ? (std::get_if<double>(&*value) ? *std::get_if<double>(&*value) : (std::get_if<int>(&*value) ? *std::get_if<int>(&*value) : 0.0)) : 0.0;
            };
            if (key == "open") {
                m_frame.trigger("browse.open");
            } else if (key == "sample") {
                run("browse.sample.open");
            } else if (key == "close") {
                run("browse.close");
            } else if (key == "save.raw") {
                m_frame.trigger("browse.raw.save");
            } else if (key == "session.save") {
                m_frame.trigger("app.save");
            } else if (key.starts_with("good.")) {
                run("browse.bads.set", JSONObject{{"channel", key.substr(5)}, {"bad", false}});
            } else if (key == "bads.save" || key == "bads.load" || key == "events.load" || key == "events.save" || key == "annotations.save" || key == "proj.load" ||
                       key == "proj.save" || key == "average.save" || key == "covariance.save" || key == "events.add" || key == "proj.compute") {
                m_frame.trigger("browse." + key);
            } else if (key == "bads.apply") {
                run("browse.bads.apply");
            } else if (key.starts_with("selection.")) {
                run("browse.selection", JSONObject{{"name", key.substr(10)}});
            } else if (key == "events.find") {
                find_events();
            } else if (key == "events.next" || key == "events.previous") {
                run("browse.events.jump", JSONObject{{"direction", key == "events.next" ? "next" : "previous"}});
            } else if (key.starts_with("proj.") && value && std::get_if<bool>(&*value)) {
                run("browse.proj.toggle", JSONObject{{"index", std::atoi(key.substr(5).c_str())}, {"on", *std::get_if<bool>(&*value)}});
            } else if (key == "proj.eeg") {
                run("browse.proj.eeg_reference");
            } else if (const std::optional<JSONObject> filterParams = filter_form_params(key, value, m_session)) {
                if (ask_first("browse.filter", *filterParams)) {
                    refresh_side_panel();
                } else {
                    apply_filter_edit(*filterParams);
                }
            } else if (key.starts_with("average.") && key != "average.run" && key != "average.save") {
                // Only the field changed: browse.average.parameters keeps the others
                const std::string name = key.substr(8);
                JSONObject params;
                if (name == "baseline" || name == "proj") {
                    params.insert(name, value && std::get_if<bool>(&*value) && std::get<bool>(*value));
                } else {
                    params.insert(name, number());
                }
                const CommandOutcome done = m_application.run("browse.average.parameters", params);
                m_averageError = done ? std::string() : done.error().message;
                refresh_side_panel();
            } else if (key.starts_with("condition.")) {
                const CommandOutcome done = m_application.run("browse.average.conditions", JSONObject{{"conditions", edited}});
                m_conditionsError = done ? std::string() : done.error().message;
                refresh_side_panel();
            } else if (key == "average.run") {
                run("browse.average");
            } else if (key == "covariance.raw") {
                run("browse.covariance.raw");
            } else if (key == "covariance.epochs") {
                run("browse.covariance.epochs", JSONObject{{"tmax", 0.0}});
            } else if (key == "covariance.choose") {
                run("browse.step", JSONObject{{"step", "average"}});
            }
        });
    });
    return form;
}

//=============================================================================================================

void BrowseWindow::apply_filter_edit(const JSONObject& params)
{
    const CommandOutcome done = m_application.run("browse.filter", params);
    m_filterError = done ? std::string() : done.error().message;
    if (!done) {
        m_frame.notify("Filter not changed", done.error().message, StatusSeverity::Negative);
    }
    refresh_side_panel();
}

//=============================================================================================================

JSONArray BrowseWindow::conditions_of_form() const
{
    // The ids averaged, grouped by the names of their rows in the order of the ids
    std::vector<BrowseCondition> named;
    if (m_sideForm) {
        const std::map<std::string, SettingValue> values = m_sideForm->values();
        std::set<int> ids;
        for (Eigen::Index i = 0; i < m_session.events().rows(); ++i) {
            ids.insert(m_session.events()(i, 2));
        }
        for (const int id : ids) {
            const auto on = values.find(std::format("condition.{}.on", id));
            if (on == values.end() || !std::get_if<bool>(&on->second) || !*std::get_if<bool>(&on->second)) {
                continue;
            }
            const auto text = values.find(std::format("condition.{}.name", id));
            std::string name = text != values.end() && std::get_if<std::string>(&text->second) ? std::string(trimmed(*std::get_if<std::string>(&text->second))) : std::string();
            if (name.empty()) {
                name = m_session.event_name(id);
            }
            const auto found = std::ranges::find(named, name, &BrowseCondition::name);
            if (found != named.end()) {
                found->event_ids.push_back(id);
            } else {
                named.push_back(BrowseCondition{name, {id}});
            }
        }
    }
    return browse_conditions_json(named);
}

//=============================================================================================================

void BrowseWindow::show_side_panel(const std::string& requested, bool toggle)
{
    // In a step whose panel is a tool, the step's panel is that tool
    const std::string tool = requested == "step" ? tool_panel_of(m_commands.step()) : std::string();
    const std::string& id = tool.empty() ? requested : tool;
    if (toggle && id == "help" && m_frame.shell().panel_client("help") != nullptr) {
        // Its entry again: Help leaves the dock
        m_frame.shell().remove_panel("help");
        m_helpView.reset();
        m_helpForm.reset();
        return;
    }
    if (toggle && id == m_sidePanel) {
        m_sidePanel.clear();
        m_frame.shell().set_side_panel({}, nullptr);
        m_frame.shell().set_rail(rail_entries(), {});
        return;
    }
    std::string title;
    std::unique_ptr<SettingsForm> form = side_form(id, title);
    if (!form) {
        return;
    }
    if (id == "help") {
        // A panel of its own in the dock, beside the step's
        auto view = std::make_unique<FormView>(*form, panel_theme(m_theme));
        view->set_text_metrics(&m_frame.text_metrics());
        m_frame.shell().set_panel("help", title, view.get());
        std::swap(m_helpForm, form);
        std::swap(m_helpView, view);
        return;
    }
    m_sidePanel = id;
    auto view = std::make_unique<FormView>(*form, panel_theme(m_theme));
    view->set_text_metrics(&m_frame.text_metrics());
    m_frame.shell().set_rail(rail_entries(), id);
    m_frame.shell().set_side_panel(title, view.get());
    // The shell shows the new view; the old one may go now
    std::swap(m_sideForm, form);
    std::swap(m_sideView, view);
}

//=============================================================================================================

void BrowseWindow::refresh_side_panel()
{
    build_events_form();
    if (m_sidePanel.empty()) {
        m_frame.shell().set_rail(rail_entries(), {});
        return;
    }
    const double offset = m_sideView ? m_sideView->scroll_offset() : 0.0;
    show_side_panel(m_sidePanel, false);
    if (m_sideView) {
        m_sideView->set_scroll_offset(offset);
    }
}

//=============================================================================================================

JSONObject BrowseWindow::inspect() const
{
    JSONArray tiles;
    for (const char* id : kTiles) {
        if (const WorkbenchTile* tile = m_frame.workspace().tile(id)) {
            tiles.append(JSONObject{{"id", std::string(id)}, {"badge", tile->badge}, {"shown", tile->client != nullptr}});
        }
    }
    // What the Probe and Select span tools showed
    for (const char* id : {"spectrum", "topomap"}) {
        if (const WorkbenchTile* tile = m_frame.workspace().tile(id)) {
            tiles.append(JSONObject{{"id", std::string(id)}, {"badge", tile->badge}, {"shown", tile->client != nullptr}});
        }
    }
    const BrowseView& view = m_session.view();
    const auto [first, last] = m_traces->loaded();
    JSONObject analysis;
    if (m_cancelAnalysis) {
        analysis = JSONObject{{"job", m_jobId}, {"epochs_read", m_epochsRead}, {"cancelling", m_cancelAnalysis->load()}};
    }
    return JSONObject{{"open", m_session.is_open()},
                      {"analysis", analysis},
                      {"file", utf8_from_path(m_session.file())},
                      {"step", m_commands.step()},
                      {"side_panel", m_sidePanel},
                      {"tiles", tiles},
                      {"loaded", JSONArray{first, last}},
                      {"overview_ready", m_traces->overview_ready()},
                      {"view", JSONObject{{"start", view.start}, {"duration", view.duration}, {"selection", view.selection}, {"butterfly", view.butterfly}, {"evoked_type", view.evoked_type}, {"evoked_layout", view.evoked_layout}}}};
}
