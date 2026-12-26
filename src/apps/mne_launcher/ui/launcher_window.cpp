//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     launcher_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    LauncherWindow: MNE Launcher on the shared application frame.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "launcher_window.h"

#include <mne/base/base.h>
#include <mne/ml/model_store.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <ranges>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

// The icons compiled in by mne_embed_resource() (ui/CMakeLists.txt)
namespace mne
{
std::span<const std::uint8_t> launcher_icon_png();
std::span<const std::uint8_t> launcher_icon_scan_png();
std::span<const std::uint8_t> launcher_icon_analyze_png();
std::span<const std::uint8_t> launcher_icon_browse_png();
std::span<const std::uint8_t> launcher_icon_anonymize_png();
std::span<const std::uint8_t> launcher_icon_digitize_png();
std::span<const std::uint8_t> launcher_icon_inspect_png();
std::span<const std::uint8_t> launcher_icon_tools_png();
std::span<const std::uint8_t> launcher_icon_sdk_png();
std::span<const std::uint8_t> launcher_icon_sample_data_png();
std::span<const std::uint8_t> launcher_icon_models_png();
std::span<const std::uint8_t> launcher_icon_python_env_png();
std::span<const std::uint8_t> launcher_icon_runtime_png();
} // namespace mne

namespace
{

/** The applications with a control channel, whose grant of agents the operator may remember (D67). */
constexpr std::array<std::pair<std::string_view, std::string_view>, 7> kGrantedApps = {
    std::pair{"mne_analyze", "MNE Analyze"}, std::pair{"mne_browse", "MNE Browse"}, std::pair{"mne_inspect", "MNE Inspect"},
    std::pair{"mne_anonymize_gui", "MNE Anonymize"}, std::pair{"mne_digitize", "MNE Digitize"}, std::pair{"mne_scan", "MNE Scan"},
    std::pair{"mne_launcher", "MNE-CPP"}};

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

Theme panel_theme(const Theme& theme)
{
    Theme panel = theme;
    panel.background = theme.surface;
    panel.padding = 10.0;
    return panel;
}

std::string capitalized(std::string text)
{
    if (!text.empty()) {
        text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    }
    return text;
}

std::string plural(std::size_t count, const char* one, const char* many)
{
    return std::format("{} {}", count, count == 1 ? one : many);
}

/** @return @p folder with the home folder written as "~" (macOS, Linux). */
std::string shown_folder(const std::string& folder)
{
#if !defined(_WIN32)
    const char* variable = std::getenv("HOME"); // NOLINT(concurrency-mt-unsafe): read-only
    std::string_view home = variable != nullptr ? variable : "";
    while (home.size() > 1 && home.ends_with('/')) {
        home.remove_suffix(1);
    }
    if (home.size() > 1 && folder.starts_with(home) && (folder.size() == home.size() || folder[home.size()] == '/')) {
        return "~" + folder.substr(home.size());
    }
#endif
    return folder;
}

/** @return @p folder for a row of a panel: its first two and last two parts around an ellipsis when it is long. */
std::string short_folder(const std::string& folder)
{
    const std::string shown = shown_folder(folder);
    constexpr std::size_t kLongest = 40;
    if (shown.size() <= kLongest) {
        return shown;
    }
    std::vector<std::string_view> parts;
    for (const auto part : std::views::split(std::string_view(shown), '/')) {
        parts.emplace_back(part.begin(), part.end());
    }
    if (parts.size() <= 4) {
        return shown;
    }
    return std::format("{}/{}/\xE2\x80\xA6/{}/{}", parts[0], parts[1], parts[parts.size() - 2], parts.back());
}

/** @return The day of an ISO 8601 time, e.g. "2026-12-12T06:00:00Z" as "12 Dec 2026"; @p iso itself if it is none. */
std::string shown_day(const std::string& iso)
{
    constexpr std::array<const char*, 12> kMonths{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    if (iso.size() < 10) {
        return iso;
    }
    const int month = to_int(iso.substr(5, 2)).value_or(0);
    const int day = to_int(iso.substr(8, 2)).value_or(0);
    if (day < 1 || month < 1 || month > 12) {
        return iso;
    }
    return std::format("{} {} {}", day, kMonths[static_cast<std::size_t>(month - 1)], iso.substr(0, 4));
}

/** @return The local time now as "hh:mm:ss", for the alert centre. */
std::string local_clock_time()
{
    const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    return std::format("{:02}:{:02}:{:02}", local.tm_hour, local.tm_min, local.tm_sec);
}

/** The name of a component, for messages. */
std::string name_of(const LauncherCatalog& catalog, const std::string& id)
{
    const LauncherCard* card = catalog.find(id);
    if (card == nullptr && catalog.self() != nullptr && catalog.self()->id == id) {
        // The launcher is MNE-CPP to people
        return "MNE-CPP";
    }
    return card != nullptr ? card->name : id;
}

std::string names_of(const LauncherCatalog& catalog, const std::vector<std::string>& ids)
{
    std::vector<std::string> names;
    for (const std::string& id : ids) {
        names.push_back(name_of(catalog, id));
    }
    return join(names, ", ");
}

/** The label of a job for people, e.g. "Install MNE Scan". */
std::string job_label(const std::string& command, const std::vector<std::string>& ids, const LauncherCatalog& catalog)
{
    const std::string names = ids.empty() ? std::string("every component") : names_of(catalog, ids);
    if (command == "launcher.install") {
        return "Install " + names;
    }
    if (command == "launcher.update") {
        return "Update " + names;
    }
    if (command == "launcher.update_all") {
        return "Update all";
    }
    if (command == "launcher.remove") {
        return "Remove " + names;
    }
    if (command == "launcher.repair") {
        return "Repair " + names;
    }
    return "Roll back " + names;
}

std::string_view client_key(McpClient client)
{
    return mcp_client_id(client);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

viz::ApplicationDescription mne::launcher_application_description()
{
    viz::ApplicationDescription description;
    description.program = "mne_launcher";
    description.title = "MNE-CPP";
    description.component = "launcher";
    description.summary = "  MNE-CPP's launcher: installs, updates and opens every part of MNE-CPP - the applications, the command-line tools,\n"
                          "  the SDK, data and models - from the signed catalog of a channel (launcher.*), managed from its icon in the menu\n"
                          "  bar or tray; mne_launcher is its twin without a window.\n";
    description.icon_png = launcher_icon_png();
    description.project_argument = "session.json";
    description.project_help = "open this session (app.save writes one)";
    description.options_synopsis = "[--background [--no-tray]] [--settings] [--restart] [--root DIR] [--manifest URL]";
    description.options_help = "  --background    the background process: update checks, downloads, the menu-bar or tray icon and the MCP gateway\n"
                               "  --no-tray       with --background: no tray icon (servers, tests)\n"
                               "  --settings      open on the settings\n"
                               "  --restart       started by \"Update MNE-CPP and restart\": switch to the staged version once the old one ended\n"
                               "  --root DIR      keep components and records in DIR (portable installs, tests); also MNE_LAUNCHER_ROOT\n"
                               "  --manifest URL  the catalog: a URL or file, {channel} for the channel (mirrors, tests)\n";
    description.accent = ThemeAccent::Logo;
    return description;
}

//=============================================================================================================

int mne::run_launcher_background(LauncherBackgroundService::Options options, std::span<const viz::TrayBackend> trays, const std::atomic<bool>& interrupted)
{
    LauncherBackgroundService service(std::move(options));
    // A second background process ends before it shows an icon
    if (auto started = service.start(); !started) {
        std::fputs(std::format("mne_launcher_gui: {}\n", started.error().message).c_str(), stderr);
        return started.error().code == "running" || started.error().code == "off" ? 0 : 1;
    }
    std::unique_ptr<viz::TrayIcon> icon;
    LauncherMenuState first;
    first.version = service.menu_state().version;
    viz::TrayIconOptions trayOptions = launcher_tray_options(first);
    trayOptions.tooltip = "MNE-CPP";
    for (const viz::TrayBackend& backend : trays) {
        if (backend.make != nullptr && (icon = backend.make(trayOptions))) {
            break;
        }
    }
    const LauncherBackgroundService::Wait wait = [&icon, &interrupted](std::chrono::milliseconds timeout) -> std::optional<std::string> {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (!interrupted.load() && std::chrono::steady_clock::now() < deadline) {
            const auto slice = std::min<std::chrono::milliseconds>(std::chrono::milliseconds(icon ? 1000 : 250),
                                                                   std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()));
            if (!icon) {
                std::this_thread::sleep_for(slice);
            } else if (std::optional<std::string> chosen = icon->wait(slice)) {
                return chosen;
            }
        }
        return std::nullopt;
    };
    const auto menu_changed = [&icon, &service](const std::vector<BackgroundMenuItem>& /*items*/, const std::string& tooltip) {
        if (!icon) {
            return;
        }
        const viz::TrayIconOptions changed = launcher_tray_options(service.menu_state());
        icon->set_menu(changed.menu);
        icon->set_tooltip(tooltip);
        icon->set_icon(changed.icon);
    };
    return service.run(wait, menu_changed, interrupted);
}

//=============================================================================================================

EngineExpected<void> mne::register_launcher_commands(viz::Application& application, LauncherSession& session)
{
    std::vector<LauncherCommand> commands = launcher_commands(session.launcher(), session.turns());
    LauncherCommand::Work update;
    // The menu Components of the window (LA-008): what the cards and the palette do, for a person who looks in the menus
    const std::map<std::string, std::string, std::less<>> menus{{"launcher.update_all", "Components/Update All"}, {"launcher.install", "Components/Install"}, {"launcher.update", "Components/Update"}, {"launcher.repair", "Components/Repair"}, {"launcher.rollback", "Components/Roll Back"}, {"launcher.remove", "Components/Remove"}, {"launcher.channel", "Components/Channel"}, {"launcher.scope", "Components/Install For"}};
    for (LauncherCommand& command : commands) {
        if (command.entry.id == "launcher.update") {
            update = command.work;
        }
        if (const auto menu = menus.find(command.entry.id); menu != menus.end()) {
            command.entry.menu_path = menu->second;
        }
    }
    for (LauncherCommand& command : commands) {
        if (!command.work) {
            const std::string id = command.entry.id;
            if (id == "launcher.channel" || id == "launcher.scope") {
                // A new channel has another catalog; a new scope shows in the settings
                command.entry.handler = [&session, handler = std::move(command.entry.handler), id](const JSONObject& params) -> CommandOutcome {
                    CommandOutcome outcome = handler(params);
                    if (outcome && params.contains("value")) {
                        session.refresh(id == "launcher.channel");
                    }
                    return outcome;
                };
            }
            if (EngineExpected<void> added = application.add_command(std::move(command.entry)); !added) {
                return added;
            }
            continue;
        }
        const std::string id = command.entry.id;
        if (id == "launcher.update_all") {
            // The window's Update all: the components the catalog shows; MNE-CPP itself updates with its own entry
            command.entry.description = "Updates every installed component with a newer version in the channel; MNE-CPP itself (the component launcher) "
                                        "updates with launcher.update and restarts (Update MNE-CPP and restart).";
            command.work = [update](const JSONObject& params, const LauncherTask& task) -> CommandOutcome {
                if (params["components"].to_array().empty()) {
                    return JSONValue(JSONObject{{"installed", JSONArray{}}, {"unchanged", JSONArray{}}});
                }
                return update(params, task);
            };
        }
        EngineExpected<void> added = application.add_job_command(
            std::move(command.entry), [&session, work = std::move(command.work), id](const JSONObject& params) -> std::expected<JobPlan, CommandError> {
                std::vector<std::string> ids = params["components"].to_array().to_string_list();
                JSONObject planned = params;
                if (id == "launcher.update_all") {
                    ids = session.catalog().updates();
                    planned.insert("components", JSONArray::from_string_list(ids));
                }
                // Checked before the job once the catalog is read: a component the channel does not offer, or one
                // not installed, failed only in the job, after the command had answered
                if (!session.refreshing() && !session.catalog().cards().empty()) {
                    for (const std::string& component : ids) {
                        const LauncherCard* card = component == "launcher" ? session.catalog().self() : session.catalog().find(component);
                        if (card == nullptr) {
                            return std::unexpected(CommandError{"not_found", std::format("the catalog has no component '{}'", component),
                                                                "launcher.list with available: true lists the components of the channel"});
                        }
                        if (id != "launcher.install" && !card->is_installed()) {
                            return std::unexpected(
                                CommandError{"not_installed", std::format("{} is not installed", component), std::format("install it first: launcher.install {}", component)});
                        }
                    }
                }
                const std::string job = session.next_job();
                LauncherTask task = session.task_for(job, ids);
                JobPlan plan;
                plan.label = job_label(id, ids, session.catalog());
                plan.work = [&session, work, arguments = std::move(planned), task, job, id](const JobContext& context) -> std::expected<JSONValue, CommandError> {
                    LauncherTask own = task;
                    own.cancelled = [&context, cancelled = task.cancelled]() {
                        return context.cancelled() || (cancelled && cancelled());
                    };
                    own.progress = [&context, progress = task.progress](const LauncherProgress& at) {
                        if (progress) {
                            progress(at);
                        }
                        context.progress(at.total > 0 ? static_cast<double>(std::min(at.done, at.total)) / static_cast<double>(at.total) : 0.0, at.message);
                    };
                    CommandOutcome outcome = work(arguments, own);
                    session.job_ended(job, id, outcome);
                    return outcome;
                };
                return plan;
            });
        if (!added) {
            return added;
        }
    }

    // One update check (LA-006): Help › Check for Updates reads the channel's catalog again, as the window's refresh does,
    // and the frame's check reads the same catalog of the same channel
    if (std::optional<CommandEntry> check = application.registry().find("app.update.check")) {
        check->description = "Reads the catalog of MNE-CPP's channel again: the window then shows the updates of the components and of MNE-CPP itself "
                             "(the same as the window's refresh); returns the update status of MNE-CPP, with wait_s once it is known. Refused while "
                             "a device is open or a recording runs. Installs nothing.";
        check->handler = [&session, handler = std::move(check->handler)](const JSONObject& params) -> CommandOutcome {
            CommandOutcome outcome = handler(params);
            if (outcome) {
                session.refresh(true);
            }
            return outcome;
        };
        if (EngineExpected<void> replaced = application.registry().add(std::move(*check), true); !replaced) {
            return replaced;
        }
    }

    for (CommandEntry& entry : background_commands(session.background())) {
        if (entry.id != "launcher.background.status") {
            entry.handler = [&session, handler = std::move(entry.handler)](const JSONObject& params) -> CommandOutcome {
                CommandOutcome outcome = handler(params);
                session.changed(LauncherSession::Change::Background);
                return outcome;
            };
        }
        if (EngineExpected<void> added = application.add_command(std::move(entry)); !added) {
            return added;
        }
    }

    CommandEntry view;
    view.id = "launcher.view";
    view.label = "Catalog view";
    view.group = "Launcher";
    view.description = "How the window shows the catalog: layout grid or list, the kinds shown, a search (words every component shown contains; \"\" shows all) and the "
                       "component shown in the inspector (\"\" for none). Without parameters it reports the view: the components shown in the sections "
                       "Installed and Available, the updates and the busy ones.";
    view.kind = CommandKind::Parameter;
    view.effects = EffectObserve;
    view.params = JSONObject{{"type", "object"},
                             {"properties", JSONObject{{"layout", JSONObject{{"type", "string"}, {"enum", JSONArray{"grid", "list"}}, {"description", "Cards in a grid or rows of a list."}}}, {"show", JSONObject{{"type", "string"}, {"enum", JSONArray{"all", "applications", "tools", "data"}}, {"description", "The kinds shown: all, applications, tools (with the SDK and the runtime) or data (with models and Python)."}}}, {"query", JSONObject{{"type", "string"}, {"description", "Words the components shown contain."}}}, {"selected", JSONObject{{"type", "string"}, {"description", "The component shown in the inspector."}}}}},
                             {"additionalProperties", false}};
    view.result = JSONObject{{"type", "object"}};
    view.source = "application";
    view.ui_hints = JSONObject{{"reveals", "catalog"}};
    view.examples = {JSONObject{}, JSONObject{{"layout", "list"}}, JSONObject{{"show", "applications"}}, JSONObject{{"query", "scan"}}, JSONObject{{"selected", "mne_analyze"}}};
    view.handler = [&session](const JSONObject& params) -> CommandOutcome {
        LauncherCatalog& catalog = session.catalog();
        if (params["layout"].is_string()) {
            catalog.set_layout(parse_catalog_layout(params["layout"].to_string()).value_or(CatalogLayout::Grid));
        }
        if (params["query"].is_string()) {
            catalog.set_query(params["query"].to_std_string());
        }
        if (params["show"].is_string()) {
            catalog.set_show(params["show"].to_std_string());
        }
        if (params["selected"].is_string()) {
            const std::string selected = params["selected"].to_std_string();
            if (!selected.empty() && catalog.find(selected) == nullptr) {
                return std::unexpected(CommandError{.code = "not_found", .message = std::format("the catalog has no component '{}'", selected), .hint = "launcher.list names them."});
            }
            catalog.set_selected(selected);
        }
        if (!params.empty()) {
            session.changed(LauncherSession::Change::Catalog);
        }
        return JSONValue(catalog.to_json());
    };
    return application.add_command(std::move(view));
}

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

struct LauncherWindow::UBMDownload
{
    std::string size = "xtiny";
    std::string status = "Meta FAIR · CC BY-NC 4.0";
    JSONObject pending;
    bool busy = false;
    std::jthread worker;
};

LauncherWindow::LauncherWindow(ApplicationFrame& frame, Application& application, LauncherSession& session, std::span<const TrayBackend> trays)
: m_frame(frame)
, m_application(application)
, m_session(session)
, m_theme(frame.theme())
{
    m_ubm = std::make_shared<UBMDownload>();
    m_figure = std::make_unique<LauncherCatalogFigure>(session.catalog(),
                                                       [this](const std::string& action, const std::string& id, const std::string& value) { act(action, id, value); });
    m_figure->set_text_metrics(&frame.text_metrics());
    // The applications' icons and the components' of the same family (resources/components)
    const std::array<std::pair<const char*, std::span<const std::uint8_t> (*)()>, 12> icons{{{"mne_scan", &launcher_icon_scan_png},
                                                                                             {"mne_analyze", &launcher_icon_analyze_png},
                                                                                             {"mne_browse", &launcher_icon_browse_png},
                                                                                             {"mne_anonymize", &launcher_icon_anonymize_png},
                                                                                             {"mne_digitize", &launcher_icon_digitize_png},
                                                                                             {"mne_inspect", &launcher_icon_inspect_png},
                                                                                             {"tools", &launcher_icon_tools_png},
                                                                                             {"sdk", &launcher_icon_sdk_png},
                                                                                             {"sample-data", &launcher_icon_sample_data_png},
                                                                                             {"models", &launcher_icon_models_png},
                                                                                             {"python-env", &launcher_icon_python_env_png},
                                                                                             {"runtime", &launcher_icon_runtime_png}}};
    for (const auto& [id, png] : icons) {
        m_figure->set_icon(id, png());
    }
    m_view = std::make_unique<FigureView>(*m_figure, m_theme);
    m_view->set_text_metrics(&frame.text_metrics());

    m_detailsForm = std::make_unique<SettingsForm>();
    for (const auto& [key, label] : std::array<std::pair<const char*, const char*>, 4>{{{"primary", "Open"}, {"repair", "Repair"}, {"rollback", "Roll back"}, {"remove", "Remove"}}}) {
        SettingField field;
        field.key = key;
        field.kind = SettingField::Kind::Action;
        field.label = label;
        field.secondary = std::string(key) != "primary";
        m_detailsForm->add(field);
    }
    // Its pages on the web
    for (const auto& [key, label] : std::array<std::pair<const char*, const char*>, 3>{{{"manual", "Manual"}, {"notes", "Release notes"}, {"source", "Source"}}}) {
        m_detailsForm->add_link(key, label, "On the web");
    }
    m_detailsForm->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        const std::string selected = m_session.catalog().selected();
        // The form changes while the command runs
        m_application.post([this, key, selected]() { act(key == "primary" ? "primary" : "menu." + key, selected, key); });
    });
    m_detailsView = std::make_unique<FormView>(*m_detailsForm, panel_theme(m_theme));
    m_detailsView->set_text_metrics(&frame.text_metrics());

    frame.set_chrome_handler([this](const std::string& command) { return chrome_command(command); });
    frame.set_inspect_handler([this]() { return inspect(); });
    frame.set_theme_listener([this](const Theme& theme) { apply_theme(theme); });
    if (!trays.empty()) {
        // The menu's entries run after the frame, as clicks do
        m_menuBar = std::make_unique<LauncherMenuBar>(trays, session.background(), [this](const std::string& id) { m_application.post([this, id]() { menu_command(id); }); });
    }
    frame.set_frame_handler([this](std::int64_t now) {
        // The frame gives the palette the registry's entries again when the registry changes: the components come back
        const std::vector<PaletteEntry>& entries = m_frame.shell().palette().entries();
        if (std::ranges::none_of(entries, [](const PaletteEntry& entry) { return entry.id.starts_with("component."); }) && !m_session.catalog().cards().empty()) {
            m_paletteFor.clear();
            update_palette();
        }
        if (m_menuBar) {
            m_menuBar->update(now);
        }
    });
    m_listener = session.add_listener([this](LauncherSession::Change change) { on_change(change); });
    session.set_job_listener([this](const std::string& command, const CommandOutcome& outcome) { on_job(command, outcome); });

    frame.set_menu_layout("Components", {"launcher.update_all", "-", "launcher.install", "launcher.update", "launcher.repair", "launcher.rollback", "launcher.remove", "-", "launcher.channel", "launcher.scope"});
    frame.shell().set_rail(rail_entries(), "apps");
    // The version popover of the top bar: what MNE-CPP's own catalog says, as About does (LA-003)
    frame.set_version_editor([this](VersionCard& card) { edit_version(card); });
    frame.add_view(tile_of("catalog", "Catalog", Icon::Grid, m_view.get()));
    frame.workspace().set_empty_text("No catalog", "MNE-CPP shows its components here.");
    apply_theme(m_theme);
    update_identity();
    update_status();
    update_inspector();
    update_menu_bar();
    // The status of what is here at once; the channel's catalog from the network on the session's thread
    session.refresh(false);
    session.refresh(true);
}

//=============================================================================================================

LauncherWindow::~LauncherWindow()
{
    m_session.remove_listener(m_listener);
    m_session.set_job_listener({});
}

//=============================================================================================================

LauncherCatalogFigure& LauncherWindow::catalog() noexcept
{
    return *m_figure;
}

//=============================================================================================================

SettingsForm* LauncherWindow::settings_form() noexcept
{
    const auto it = m_panels.find("settings");
    return it != m_panels.end() && m_frame.shell().panel_client("settings") != nullptr ? it->second.form.get() : nullptr;
}

//=============================================================================================================

SettingsForm& LauncherWindow::details_form() noexcept
{
    return *m_detailsForm;
}

//=============================================================================================================

SettingsForm* LauncherWindow::about_form() noexcept
{
    const auto it = m_panels.find("about");
    return it != m_panels.end() && m_frame.shell().panel_client("about") != nullptr ? it->second.form.get() : nullptr;
}

//=============================================================================================================

LauncherMenuBar* LauncherWindow::menu_bar() noexcept
{
    return m_menuBar.get();
}

//=============================================================================================================

std::string LauncherWindow::version() const
{
    const std::string& running = m_session.catalog().launcher_version();
    return running.empty() ? m_application.description().version : running;
}

//=============================================================================================================

LauncherMenuState LauncherWindow::menu_state() const
{
    const LauncherCatalog& listing = m_session.catalog();
    LauncherMenuState state;
    state.version = version();
    for (const LauncherCard& card : listing.cards()) {
        if (card.is_installed() && card.opens()) {
            state.applications.emplace_back(card.id, card.name);
        }
    }
    std::ranges::sort(state.applications, [](const auto& a, const auto& b) { return to_lower(a.second) < to_lower(b.second); });
    const std::vector<std::string> updates = listing.updates();
    state.updates = updates.size();
    state.downloaded = std::ranges::all_of(updates, [&listing](const std::string& id) { return listing.find(id)->downloaded; });
    state.self_update = listing.self_update();
    state.agents = m_session.agents().allowed.value_or(false);
    state.checked = listing.state() == CatalogState::Current;
    return state;
}

//=============================================================================================================

void LauncherWindow::update_menu_bar()
{
    if (m_menuBar) {
        m_menuBar->set_state(menu_state());
    }
}

//=============================================================================================================

void LauncherWindow::menu_command(const std::string& id)
{
    if (id == "open") {
        if (m_menuBar) {
            m_menuBar->show_windows();
        }
    } else if (id.starts_with("open.")) {
        act("open", id.substr(5), {});
    } else if (id == "updates") {
        if (m_menuBar) {
            m_menuBar->show_windows();
        }
        show_side_panel("apps");
        run("launcher.view", JSONObject{{"query", ""}, {"show", "all"}});
    } else if (id == "update_all") {
        act("update_all", {}, {});
    } else if (id == "check") {
        act("refresh", {}, {});
    } else if (id == "self_update") {
        update_and_restart();
    } else if (id.starts_with("link.")) {
        // A page of MNE-CPP: the menu is the person's, so it opens (but never in a test, may_open_externally())
        const std::string url = m_application.link_url(id.substr(5));
        if (const Expected<void> opened = open_web_page(url); !opened && opened.error().code != ErrorCode::Unsupported) {
            fail("The web page did not open", opened.error().what());
        }
    } else if (id == "settings") {
        if (m_menuBar) {
            m_menuBar->show_windows();
        }
        show_side_panel("settings");
    } else if (id == "quit") {
        m_application.request_quit();
    }
}

//=============================================================================================================

void LauncherWindow::update_and_restart()
{
    const std::string version = m_session.catalog().self_update();
    if (version.empty()) {
        const SelfUpdate self = self_update_state();
        m_frame.notify(self.label, self.reason, StatusSeverity::Info);
        return;
    }
    m_restartAfterUpdate = true;
    m_frame.notify("Updating MNE-CPP to " + version, "MNE-CPP restarts when the update is in place.", StatusSeverity::Info);
    run("launcher.update", JSONObject{{"components", JSONArray{"launcher"}}});
}

//=============================================================================================================

LauncherWindow::SelfUpdate LauncherWindow::self_update_state() const
{
    const LauncherCatalog& listing = m_session.catalog();
    if (const std::string newer = listing.self_update(); !newer.empty()) {
        return SelfUpdate{.label = "Update MNE-CPP to " + newer + " and restart", .enabled = !listing.busy(), .reason = "Busy: wait for the download or installation"};
    }
    if (listing.state() == CatalogState::Unchecked || listing.state() == CatalogState::Unavailable) {
        return SelfUpdate{.label = "MNE-CPP " + version() + ": not checked",
                          .enabled = false,
                          .reason = listing.state() == CatalogState::Unchecked ? "The catalog of the " + listing.channel() + " channel was not read yet"
                                                                               : capitalized(listing.manifest_error())};
    }
    // A newer MNE-CPP that this one cannot update to: it was not installed from the channel
    if (const LauncherCard* self = listing.self(); self != nullptr && !self->available.empty() && compare_versions(self->available, version()) > 0) {
        return SelfUpdate{.label = "MNE-CPP " + self->available + " is available",
                          .enabled = false,
                          .reason = "This MNE-CPP was not installed from the channel; install " + self->available + " from https://mne-cpp.github.io/download"};
    }
    return SelfUpdate{.label = "MNE-CPP " + version() + " is the newest",
                      .enabled = false,
                      .reason = "The newest MNE-CPP of the " + listing.channel() + " channel" +
                          (listing.state() == CatalogState::Stale ? " at the last check, " + shown_day(listing.published()) : std::string())};
}

//=============================================================================================================

void LauncherWindow::edit_version(VersionCard& card) const
{
    const LauncherCatalog& listing = m_session.catalog();
    card.subtitle = card.channel + " channel \xC2\xB7 catalog " + catalog_text();
    const SelfUpdate self = self_update_state();
    if (const std::string newer = listing.self_update(); !newer.empty()) {
        card.notice = "MNE-CPP " + newer + " is available";
        card.notice_severity = StatusSeverity::Info;
        card.actions.insert(card.actions.begin(), VersionAction{"launcher.self_update", "Update and restart", true, false});
        for (std::size_t i = 1; i < card.actions.size(); ++i) {
            card.actions[i].primary = false;
        }
    } else {
        card.notice = self.label;
        card.notice_severity = listing.state() == CatalogState::Current ? StatusSeverity::Positive : StatusSeverity::Warning;
    }
}

//=============================================================================================================

std::string LauncherWindow::catalog_text() const
{
    const LauncherCatalog& listing = m_session.catalog();
    switch (listing.state()) {
        case CatalogState::Current:
            return "verified, published " + shown_day(listing.published());
        case CatalogState::Stale:
            return "could not be read; the one of " + shown_day(listing.published()) + " is shown";
        case CatalogState::Unavailable:
            return listing.manifest_unpublished() ? std::string("the channel is not published") : std::string("cannot be read");
        case CatalogState::Unchecked:
            break;
    }
    return m_session.refreshing() ? std::string("being read") : std::string("not read yet");
}

//=============================================================================================================

std::string LauncherWindow::background_text(const JSONObject& background, bool brief) const
{
    // What is so, not what was asked for (LA-003): running, registered to start at login, or only started by this window
    if (background["running"].to_bool()) {
        if (brief) {
            return "on";
        }
        return std::format("runs (pid {}){}", background["pid"].to_integer(), background["gateway"]["open"].to_bool() ? ", MCP gateway ready" : "");
    }
    if (!background["enabled"].to_bool()) {
        return "off";
    }
    if (background["autostart"]["registered"].to_bool()) {
        return brief ? "at login" : "starts at the next login";
    }
    if (m_menuBar) {
        return brief ? "when closed" : "starts when this window closes";
    }
    return brief ? "not running" : "on, but not running";
}

//=============================================================================================================

void LauncherWindow::fail(const std::string& title, const std::string& hint, const std::string& detail)
{
    m_frame.notify(title, hint, StatusSeverity::Negative);
    // The alert centre keeps it until it is acknowledged (LA-005, FR-008)
    std::vector<AlertEntry> alerts = m_frame.shell().alerts();
    AlertEntry entry;
    entry.id = std::format("launcher.{}", ++m_alertCount);
    entry.priority = StatusSeverity::Negative;
    entry.title = title;
    entry.detail = detail.empty() ? hint : detail + (hint.empty() ? std::string() : " " + hint);
    entry.time = local_clock_time();
    alerts.push_back(std::move(entry));
    // The newest 50
    constexpr std::size_t kKept = 50;
    if (alerts.size() > kKept) {
        alerts.erase(alerts.begin(), alerts.end() - static_cast<std::ptrdiff_t>(kKept));
    }
    m_frame.shell().set_alerts(std::move(alerts));
}

//=============================================================================================================

void LauncherWindow::alert_catalog()
{
    const LauncherCatalog& listing = m_session.catalog();
    if (listing.state() != CatalogState::Stale && listing.state() != CatalogState::Unavailable) {
        if (listing.state() == CatalogState::Current) {
            m_catalogAlert.clear();
        }
        return;
    }
    // Once per cause, not at every check that fails again
    if (listing.manifest_error() == m_catalogAlert) {
        return;
    }
    m_catalogAlert = listing.manifest_error();
    fail(listing.manifest_unpublished() ? "The " + listing.channel() + " channel has no catalog" : "The catalog of the " + listing.channel() + " channel cannot be read",
         listing.manifest_hint(), capitalized(listing.manifest_error()) + ".");
}

//=============================================================================================================

void LauncherWindow::choose_channel(const std::string& channel)
{
    if (channel == m_session.catalog().channel()) {
        return;
    }
    if (channel == "stable") {
        run("launcher.channel", JSONObject{{"value", channel}});
        return;
    }
    // A pre-release channel is a decision of the person: say what it brings (LA-008)
    m_pendingChannel = channel;
    ConfirmationDialog dialog;
    dialog.id = "launcher.channel";
    dialog.title = channel == "beta" ? std::string("Follow the beta channel?") : std::string("Follow the nightly channel?");
    dialog.message = channel == "beta" ? std::string("Beta brings the next release before it is final, to try it. Its versions are tested less than the stable "
                                                     "ones; the stable channel takes you back at its next release.")
                                       : std::string("Nightly brings every night's build of the development branch. It may be broken on any day: use it "
                                                     "to try a fix, not for measurements.");
    dialog.severity = StatusSeverity::Warning;
    dialog.confirm_label = channel == "beta" ? std::string("Follow beta") : std::string("Follow nightly");
    dialog.details = {row_of("Now", capitalized(m_session.catalog().channel())), row_of("Then", capitalized(channel))};
    m_frame.shell().show_dialog(dialog);
}

//=============================================================================================================

void LauncherWindow::start_ubm(bool download)
{
    if (m_ubm->busy || (download && m_ubm->pending.empty())) {
        return;
    }
    auto reviewed = std::exchange(m_ubm->pending, {});
    m_ubm->busy = true;
    m_ubm->status = download ? "Starting download…" : "Checking Hugging Face…";
    read_settings();
    const auto lifetime = std::weak_ptr(m_ubm);
    m_ubm->worker = std::jthread([this, lifetime, app = &m_application, launcher = m_session.launcher(), turns = m_session.turns(),
                                  size = m_ubm->size, release = std::move(reviewed), download](std::stop_token stop) {
        LauncherTask task;
        task.cancelled = [stop] {
            return stop.stop_requested();
        };
        task.progress = [this, app, lifetime, last = -1](const LauncherProgress& at) mutable {
            if (at.message != "model.safetensors" || !at.total) {
                return;
            }
            const int percent = static_cast<int>(100.0 * static_cast<double>(std::min(at.done, at.total)) / static_cast<double>(at.total));
            if (percent != last) {
                last = percent;
                app->post([this, lifetime, percent] {
                    if (!lifetime.expired()) {
                        m_ubm->status = percent < 100 ? std::format("Downloading… {}%", percent) : "Verifying SHA-256…";
                        read_settings();
                    }
                });
            }
        };
        const auto work = [&]() -> LauncherExpected<JSONObject> {
            const std::unique_lock lock(*turns, std::try_to_lock);
            if (!lock.owns_lock()) {
                return std::unexpected(LauncherError{"busy", "Launcher is busy", "Finish the current update, then try again.", {}});
            }
            if (!download) {
                return launcher->latest_ubm(size, task);
            }
            const auto consent = HumanConsent::fromDialog(release["model_id"].to_std_string(), release["licence"].to_std_string());
            return launcher->install_ubm(release, consent, task);
        };
        app->post([this, lifetime, download, outcome = work()] {
            if (!lifetime.expired()) {
                finish_ubm(download, outcome);
            }
        });
    });
}

//=============================================================================================================

void LauncherWindow::finish_ubm(bool download, const LauncherExpected<JSONObject>& outcome)
{
    m_ubm->busy = false;
    if (!outcome) {
        const auto& error = outcome.error();
        const bool cancelled = error.code == "cancelled";
        m_ubm->status = cancelled ? "Cancelled" : "Check failed";
        if (!cancelled) {
            fail(download ? "Model download failed" : "Model lookup failed", error.message, error.hint);
        }
    } else if (download) {
        m_ubm->status = std::format("Verified · {}", (*outcome)["revision"].to_string().substr(0, 10));
        m_frame.notify("UBM checkpoint downloaded", (*outcome)["folder"].to_std_string(), StatusSeverity::Info);
    } else if (!m_frame.shell().dialog() && settings_form()) {
        m_ubm->pending = *outcome;
        m_ubm->status = "Review the licence";
        ConfirmationDialog dialog;
        dialog.id = "launcher.ubm";
        dialog.title = "Download UBM " + m_ubm->size + "?";
        dialog.message = (*outcome)["notice"].to_std_string();
        const auto bytes = (*outcome)["bytes"].to_integer();
        dialog.details = {row_of("Source", "Meta FAIR on Hugging Face"),
                          row_of("Revision", std::string((*outcome)["revision"].to_string().substr(0, 12))),
                          row_of("Download", bytes < 100000 ? std::format("{} bytes", bytes) : std::format("{:.1f} MB", static_cast<double>(bytes) / 1e6)),
                          row_of("Licence", "CC BY-NC 4.0")};
        dialog.acknowledgement = "I accept CC BY-NC 4.0 for noncommercial use.";
        dialog.confirm_label = "Download";
        m_frame.shell().show_dialog(dialog);
    } else {
        m_ubm->status = "Review again to download";
    }
    read_settings();
}

//=============================================================================================================

void LauncherWindow::restart()
{
    // The background process runs the old version: it ends, and the new window shows the icon and starts it again
    // when it closes
    const std::shared_ptr<const LauncherBackgroundControl>& background = m_session.background();
    if (const LauncherBackgroundState state = LauncherBackgroundState::read(background->state_file); state.running()) {
        std::ignore = background->stop ? background->stop(state.pid) : terminate_process(state.pid, false);
    }
    const LauncherEnvironment& environment = m_session.environment();
    std::vector<std::string> arguments{"--restart"};
    if (!environment.autostart.root.empty()) {
        arguments.insert(arguments.end(), {"--root", utf8_from_path(environment.launcher.user_layout.components)});
    }
    const std::filesystem::path program = launcher_program(*m_session.launcher(), environment.program, true);
    if (const Expected<std::int64_t> started = environment.start ? environment.start(program, arguments) : start_detached_process(program, arguments); !started) {
        fail("MNE-CPP does not restart", started.error().what());
        return;
    }
    m_restarting = true;
    m_application.request_quit();
}

//=============================================================================================================

bool LauncherWindow::leave()
{
    return !m_restarting && m_menuBar && m_menuBar->leave();
}

//=============================================================================================================

void LauncherWindow::run(const std::string& id, const JSONObject& params)
{
    const CommandOutcome done = m_application.run(id, params);
    if (!done) {
        const CommandError& error = done.error();
        fail(error.message.empty() ? id + " failed" : capitalized(error.message), error.hint);
    }
}

//=============================================================================================================

void LauncherWindow::act(const std::string& action, const std::string& id, const std::string& value)
{
    const LauncherCatalog& listing = m_session.catalog();
    const LauncherCard* card = listing.find(id);
    if (action == "primary" && card != nullptr) {
        const std::string primary = card->primary();
        if (primary == "update") {
            run("launcher.update", JSONObject{{"components", JSONArray{id}}});
        } else if (primary == "install") {
            run("launcher.install", JSONObject{{"components", JSONArray{id}}});
        } else if (primary == "open") {
            act("open", id, value);
        }
    } else if (action == "open" && card != nullptr) {
        const CommandOutcome opened = m_application.run("launcher.open", JSONObject{{"component", id}});
        if (opened) {
            m_frame.notify("Opening " + card->name, {}, StatusSeverity::Info);
        } else {
            fail(capitalized(opened.error().message), opened.error().hint);
        }
    } else if (action == "select") {
        run("launcher.view", JSONObject{{"selected", listing.selected() == id ? std::string() : id}});
    } else if (action == "layout") {
        run("launcher.view", JSONObject{{"layout", id}});
    } else if (action == "show") {
        run("launcher.view", JSONObject{{"show", id}});
    } else if (action == "update_all") {
        run("launcher.update_all");
    } else if (action == "refresh") {
        m_session.refresh(true);
        m_frame.notify("Checking for updates", "MNE-CPP reads the catalog of the " + listing.channel() + " channel.", StatusSeverity::Info);
    } else if (action == "channel") {
        choose_channel(value);
    } else if (action == "search") {
        m_frame.shell().open_palette();
    } else if (action == "clear_search") {
        run("launcher.view", JSONObject{{"query", ""}});
    } else if (action == "cancel") {
        m_session.cancel(value);
    } else if (action == "menu.details") {
        run("launcher.view", JSONObject{{"selected", id}});
    } else if ((action == "menu.manual" || action == "menu.notes" || action == "menu.source") && card != nullptr) {
        // Its pages on the web, in the browser only for a person (may_open_externally())
        const std::string& url = action == "menu.manual" ? card->manual_url : (action == "menu.notes" ? card->release_notes_url : card->source_url);
        if (url.empty()) {
            return;
        }
        if (m_session.environment().open_url) {
            m_session.environment().open_url(url);
        } else if (const Expected<void> opened = open_web_page(url); !opened && opened.error().code != ErrorCode::Unsupported) {
            fail("The web page did not open", opened.error().what());
            return;
        }
        m_frame.notify(std::format("{} of {}", action == "menu.manual" ? "Manual" : (action == "menu.notes" ? "Release notes" : "Source"), card->name), url, StatusSeverity::Info);
    } else if (action == "menu.repair") {
        run("launcher.repair", JSONObject{{"components", JSONArray{id}}});
    } else if (action == "menu.rollback") {
        run("launcher.rollback", JSONObject{{"components", JSONArray{id}}});
    } else if (action == "menu.remove") {
        run("launcher.remove", JSONObject{{"components", JSONArray{id}}});
    } else if (action == "menu.install_user" || action == "menu.install_all") {
        run("launcher.install", JSONObject{{"components", JSONArray{id}}, {"scope", action == "menu.install_all" ? "all" : "user"}});
    }
}

//=============================================================================================================

bool LauncherWindow::chrome_command(const std::string& command)
{
    if (command == "launcher.self_update") {
        // Update MNE-CPP and restart, from the version popover
        update_and_restart();
        return true;
    }
    if (command.starts_with("rail.")) {
        show_side_panel(command.substr(5));
        return true;
    }
    if (command.starts_with("component.")) {
        // An entry of the palette: component.<open|install|update|show>.<id>; component.menu.<id> opens the card's
        // "..." menu, as its button does (keyboard, automation)
        const std::string rest = command.substr(10);
        const std::size_t dot = rest.find('.');
        if (dot == std::string::npos) {
            return false;
        }
        const std::string verb = rest.substr(0, dot);
        const std::string id = rest.substr(dot + 1);
        if (verb == "show") {
            act("menu.details", id, {});
        } else if (verb == "menu") {
            return m_figure->open_menu(id);
        } else if (verb == "open") {
            act("open", id, {});
        } else {
            act("primary", id, {});
        }
        return true;
    }
    if (command == "dialog.confirm.launcher.ubm") {
        start_ubm(true);
        return true;
    }
    if (command == "dialog.cancel.launcher.ubm") {
        m_ubm->pending = {};
        m_ubm->status = "No download started";
        read_settings();
        return true;
    }
    if (command == "dialog.confirm.launcher.channel") {
        const std::string channel = std::exchange(m_pendingChannel, {});
        run("launcher.channel", JSONObject{{"value", channel}});
        read_settings();
        return true;
    }
    if (command == "dialog.cancel.launcher.channel") {
        m_pendingChannel.clear();
        // The settings show the channel followed again
        read_settings();
        return true;
    }
    if (command == "status.theme") {
        run("view.theme");
        return true;
    }
    if (command == "status.updates") {
        run("launcher.view", JSONObject{{"query", ""}});
        return true;
    }
    if (command == "status.background" || command == "status.agents") {
        show_side_panel("settings");
        return true;
    }
    return false;
}

//=============================================================================================================

void LauncherWindow::on_change(LauncherSession::Change change)
{
    if (change == LauncherSession::Change::Catalog) {
        alert_catalog();
    }
    if (change == LauncherSession::Change::Catalog) {
        m_frame.refresh_version();
    }
    if (change == LauncherSession::Change::Catalog || change == LauncherSession::Change::Progress) {
        m_figure->refresh();
        update_identity();
        update_inspector();
        update_palette();
    }
    if (change != LauncherSession::Change::Progress) {
        update_menu_bar();
    }
    // The panels of the dock follow the catalog
    if (about_form() != nullptr && change != LauncherSession::Change::Progress) {
        show_side_panel("about");
    }
    read_settings();
    update_status();
}

//=============================================================================================================

void LauncherWindow::on_job(const std::string& command, const CommandOutcome& outcome)
{
    if (m_restartAfterUpdate && command == "launcher.update") {
        m_restartAfterUpdate = false;
        if (outcome) {
            restart();
            return;
        }
    }
    if (!outcome) {
        const CommandError& error = outcome.error();
        if (error.code == "cancelled") {
            m_frame.notify("Stopped", "The download resumes where it stopped next time.", StatusSeverity::Info);
        } else {
            fail(capitalized(error.message), error.hint);
        }
        return;
    }
    const JSONValue& result = *outcome;
    const LauncherCatalog& listing = m_session.catalog();
    std::vector<std::string> done;
    for (const JSONValue& item : result["installed"].to_array()) {
        done.push_back(std::format("{} {}", name_of(listing, item["id"].to_std_string()), item["version"].to_string()));
    }
    for (const JSONValue& item : result["rolled_back"].to_array()) {
        done.push_back(std::format("{} {}", name_of(listing, item["id"].to_std_string()), item["version"].to_string()));
    }
    for (const JSONValue& item : result["repaired"].to_array()) {
        done.push_back(name_of(listing, item["id"].to_std_string()));
    }
    std::string title;
    if (command == "launcher.install") {
        title = "Installed";
    } else if (command == "launcher.update" || command == "launcher.update_all") {
        title = done.empty() ? "Everything is up to date" : "Updated";
    } else if (command == "launcher.remove") {
        title = "Removed";
        done = {names_of(listing, result["removed"].to_array().to_string_list())};
    } else if (command == "launcher.repair") {
        title = done.empty() ? "Every file is intact" : "Repaired";
    } else {
        title = "Rolled back";
    }
    m_frame.notify(title, join(done, ", "), StatusSeverity::Positive);
}

//=============================================================================================================

void LauncherWindow::apply_theme(const Theme& theme)
{
    m_theme = theme;
    m_view->set_theme(theme);
    m_view->set_background(theme.background);
    m_figure->set_theme(theme);
    m_detailsView->set_theme(panel_theme(theme));
    for (auto& [id, panel] : m_panels) {
        if (panel.view) {
            panel.view->set_theme(panel_theme(theme));
        }
    }
    update_status();
}

//=============================================================================================================

std::vector<RailEntry> LauncherWindow::rail_entries() const
{
    // No tools and no panel above the foot: the catalog fills the window, Settings and About open in the dock
    return {RailEntry{"settings", Icon::Sliders, "Settings", 0, true}, RailEntry{"about", Icon::Info, "About", 0, true}};
}

//=============================================================================================================

void LauncherWindow::show_side_panel(const std::string& id)
{
    if (id == "apps") {
        // The catalog fills the window: the dock lets its panels go
        m_sidePanel.clear();
        m_frame.shell().remove_panel("settings");
        m_frame.shell().remove_panel("about");
        return;
    }
    auto form = std::make_unique<SettingsForm>();
    std::string title;
    if (id == "settings") {
        title = "Settings";
        build_settings(*form);
    } else if (id == "about") {
        title = "About MNE-CPP";
        const LauncherCatalog& listing = m_session.catalog();
        const JSONObject background = m_session.background_status();
        const SelfUpdate self = self_update_state();
        // Version, build, installation, licences, the links of MNE-CPP and Copy diagnostic info, as in every
        // application; after the version what MNE-CPP's update and its catalog are
        m_frame.add_about(*form, "Installs, updates and opens MNE-CPP.", [&](SettingsForm& about) {
            // A button only when there is something to do; else what was found
            if (self.enabled) {
                SettingField update;
                update.key = "self_update";
                update.kind = SettingField::Kind::Action;
                update.label = self.label;
                about.add(update);
            } else {
                about.add_info("self_update", "Updates", self.label);
            }
            about.add_info("catalog", "Catalog", catalog_text(), "Catalog");
            const std::size_t updates = listing.updates().size();
            about.add_info("updates", "Component updates",
                           listing.state() == CatalogState::Current || listing.state() == CatalogState::Stale ? (updates == 0 ? std::string("none") : plural(updates, "update", "updates"))
                                                                                                              : std::string("not checked"),
                           "Catalog");
            about.add_info("folder", "Components", listing.components_folder().empty() ? std::string("\xE2\x80\x94") : short_folder(listing.components_folder()), "Catalog");
            about.add_info("background", "Background", capitalized(background_text(background, true)), "Catalog");
        });
        form->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
            if (key == "self_update") {
                // The form changes while the command runs
                m_application.post([this]() { update_and_restart(); });
            }
        });
    } else {
        return;
    }
    m_sidePanel = id;
    // The old view unregisters from its form when it goes, so it must go before the form: locals end in reverse order
    PanelContent& panel = m_panels[id];
    const auto previousForm = std::move(panel.form);
    const auto previousView = std::move(panel.view);
    panel.form = std::move(form);
    panel.view = std::make_unique<FormView>(*panel.form, panel_theme(m_theme));
    panel.view->set_text_metrics(&m_frame.text_metrics());
    m_frame.shell().set_panel(id, id == "settings" ? std::string("Settings") : std::string("About"), panel.view.get());
    if (id == "settings") {
        read_settings();
    }
}

//=============================================================================================================

void LauncherWindow::build_settings(SettingsForm& form)
{
    const auto toggle = [&form](const std::string& key, const std::string& label, const std::string& tooltip, const std::string& group) {
        SettingField field;
        field.key = key;
        field.kind = SettingField::Kind::Bool;
        field.label = label;
        field.tooltip = tooltip;
        field.default_value = false;
        field.style = SettingField::Style::Switch;
        field.group = group;
        field.persistent = false;
        form.add(field);
    };
    const auto segmented = [&form](const std::string& key, const std::string& label, std::vector<SettingChoice> choices, const std::string& group) {
        SettingField field;
        field.key = key;
        field.kind = SettingField::Kind::Choice;
        field.label = label;
        field.choices = std::move(choices);
        field.default_value = field.choices.front().value;
        field.style = SettingField::Style::Segmented;
        field.group = group;
        field.persistent = false;
        form.add(field);
    };
    segmented("channel", "Channel", {SettingChoice{"stable", "Stable"}, SettingChoice{"beta", "Beta"}, SettingChoice{"nightly", "Nightly"}}, "Updates");
    SettingField check;
    check.key = "check";
    check.kind = SettingField::Kind::Action;
    check.label = "Check for updates";
    check.secondary = true;
    check.group = "Updates";
    form.add(check);
    SettingField update;
    update.key = "self_update";
    update.kind = SettingField::Kind::Action;
    update.label = "Update MNE-CPP";
    update.group = "Updates";
    update.secondary = true;
    form.add(update);
    form.add_info("catalog", "Catalog", "", "Updates");

    segmented("scope", "Install for", {SettingChoice{"user", "Only me"}, SettingChoice{"all", "Everyone"}}, "Installation");
    form.add_info("folder", "Folder", "", "Installation");

    segmented("ubm_size", "Model size", {{"xtiny", "XTiny"}, {"tiny", "Tiny"}, {"small", "Small"}, {"base", "Base"}}, "Universal Brain Model");
    form.add_info("ubm_status", "", "", "Universal Brain Model");
    form.add_link("ubm_licence", "Read the CC BY-NC 4.0 licence", "Universal Brain Model");
    SettingField model;
    model.key = "ubm_download";
    model.label = "Review latest checkpoint";
    model.kind = SettingField::Kind::Action;
    model.group = "Universal Brain Model";
    model.tooltip = "Check Meta FAIR's latest release. No weights are downloaded until you confirm the licence.";
    form.add(model);

    toggle("background", "Run in the background", "Keeps MNE-CPP in the menu bar when its window closes: checks for updates once a day, downloads them and keeps the MCP gateway ready",
           "Background");
    toggle("metered", "Download on metered connections", "Also on mobile data and connections with a limit", "Background");
    toggle("install", "Install updates when nothing runs", "Downloaded updates are installed when the component does not run and MNE Scan does not acquire",
           "Background");
    form.add_info("background_state", "", "", "Background");

    toggle("agents", "Let AI agents use MNE-CPP apps", "Agents reach the applications through the MCP gateway mne_mcp; off removes it from every client", "AI agents");
    for (const auto& [program, name] : kGrantedApps) {
        toggle("act." + std::string(program), "Always allow agents to act in " + std::string(name),
               "Every new window of " + std::string(name) + " lets agents act without asking (never stimulation in MNE Scan); off asks again",
               "AI agents");
    }
    for (const McpClient client : mcp_clients()) {
        SettingField field;
        field.key = "client." + std::string(client_key(client));
        field.kind = SettingField::Kind::Action;
        field.label = "Add to " + std::string(mcp_client_name(client));
        field.secondary = true;
        field.group = "AI agents";
        form.add(field);
    }
    form.add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (m_applying) {
            return;
        }
        const SettingValue chosen = value.value_or(SettingValue(false));
        // The form changes while the command runs
        m_application.post([this, key, chosen]() { on_setting(key, chosen); });
    });
}

//=============================================================================================================

void LauncherWindow::on_setting(const std::string& key, const SettingValue& value)
{
    const auto flag = [&value]() {
        return std::holds_alternative<bool>(value) && std::get<bool>(value);
    };
    const auto text = [&value]() {
        return std::holds_alternative<std::string>(value) ? std::get<std::string>(value) : std::string();
    };
    if (key == "ubm_licence") {
        const std::string url = "https://creativecommons.org/licenses/by-nc/4.0/";
        if (m_session.environment().open_url) {
            m_session.environment().open_url(url);
        } else if (auto opened = open_web_page(url); !opened) {
            fail("The licence did not open", url);
        }
    } else if (key == "ubm_size" && !m_ubm->busy && m_ubm->pending.empty()) {
        m_ubm->size = text();
        m_ubm->status = "Meta FAIR · CC BY-NC 4.0";
    } else if (key == "ubm_download") {
        if (m_ubm->busy) {
            m_ubm->worker.request_stop();
        } else if (m_ubm->pending.empty()) {
            start_ubm(false);
        }
    } else if (key == "channel") {
        choose_channel(text());
    } else if (key == "scope") {
        run("launcher.scope", JSONObject{{"value", text()}});
    } else if (key == "check") {
        act("refresh", {}, {});
    } else if (key == "self_update") {
        update_and_restart();
    } else if (key == "background") {
        run(flag() ? "launcher.background.enable" : "launcher.background.disable");
    } else if (key == "metered") {
        std::ignore = m_session.set_background_setting("background_downloads", flag() ? "always" : "unmetered");
    } else if (key == "install") {
        std::ignore = m_session.set_background_setting("background_install", flag());
    } else if (key == "agents") {
        if (Expected<void> set = m_session.set_agents(flag()); !set) {
            m_frame.notify("The administrator decides it", set.error().what(), StatusSeverity::Warning);
        } else {
            m_frame.notify(flag() ? "AI agents may use MNE-CPP apps" : "AI agents may not use MNE-CPP apps",
                           flag() ? "Add MNE-CPP to your MCP client below." : "MNE-CPP was removed from every MCP client.", StatusSeverity::Info);
        }
    } else if (key.starts_with("act.")) {
        // The operator's remembered grant of agents in an application: a person's decision, never a command (D67)
        if (Expected<void> set = m_session.set_remembered_grant(key.substr(4), flag()); !set) {
            fail("The grant was not changed", set.error().what());
        }
    } else if (key.starts_with("client.")) {
        const std::optional<McpClient> client = parse_mcp_client(key.substr(7));
        if (!client) {
            return;
        }
        const bool present = mcp_client_state(*client, m_session.environment().clients).has_entry;
        Expected<McpClientEdit> edit = present ? m_session.remove_from_client(*client) : m_session.add_to_client(*client);
        if (!edit) {
            fail(std::format("{} was not changed", mcp_client_name(*client)), edit.error().what());
        } else {
            m_frame.notify(std::format("{} {} {}", present ? "Removed MNE-CPP from" : "Added MNE-CPP to", mcp_client_name(*client), present ? "" : "(restart it)"),
                           utf8_from_path(edit->config_file), StatusSeverity::Positive);
        }
    }
    read_settings();
}

//=============================================================================================================

void LauncherWindow::read_settings()
{
    SettingsForm* shown = settings_form();
    if (shown == nullptr) {
        return;
    }
    SettingsForm& form = *shown;
    const LauncherCatalog& listing = m_session.catalog();
    m_applying = true;
    form.set_value("channel", listing.channel());
    form.set_enabled("channel", !listing.channel_managed(), "Set by your organization");
    const SelfUpdate self = self_update_state();
    form.set_label("self_update", self.label);
    form.set_enabled("self_update", self.enabled, self.reason);
    form.set_value("catalog", catalog_text());
    form.set_value("scope", listing.default_scope());
    form.set_value("folder", short_folder(listing.components_folder()));
    form.set_value("ubm_size", m_ubm->size);
    form.set_value("ubm_status", m_ubm->status);
    form.set_enabled("ubm_size", !m_ubm->busy && m_ubm->pending.empty());
    form.set_label("ubm_download", m_ubm->busy ? "Cancel" : "Review latest checkpoint");
    const JSONObject background = m_session.background_status();
    const JSONValue& settings = background["settings"];
    form.set_value("background", background["enabled"].to_bool());
    form.set_enabled("background", !background["managed"].to_bool(), "Set by your organization");
    form.set_value("metered", settings["downloads"].to_string() == "always");
    form.set_value("install", settings["install"].to_bool());
    form.set_enabled("metered", background["enabled"].to_bool(), "Switch \"Run in the background\" on to choose");
    form.set_enabled("install", background["enabled"].to_bool(), "Switch \"Run in the background\" on to choose");
    form.set_value("background_state", capitalized(background_text(background, false)));
    const AgentConsent consent = m_session.agents();
    const bool agents = consent.allowed.value_or(false);
    form.set_value("agents", agents);
    form.set_enabled("agents", !consent.managed, "Set by your organization");
    for (const std::string_view program : kGrantedApps | std::views::keys) {
        const std::string key = "act." + std::string(program);
        // Only a refusal (the switch off, or the policy) makes a remembered grant void; unset, agents may be granted
        form.set_value(key, m_session.remembered_grant(program));
        form.set_enabled(key, consent.allowed.value_or(true));
    }
    for (const McpClientState& client : m_session.clients()) {
        const std::string key = "client." + std::string(client_key(client.client));
        const std::string name(mcp_client_name(client.client));
        form.set_label(key, client.has_entry ? "Remove from " + name : (client.detected ? "Add to " + name : "Add to " + name + " (not found)"));
        form.set_enabled(key, agents || client.has_entry, "Switch \"Let AI agents use MNE-CPP apps\" on to choose");
    }
    m_applying = false;
}

//=============================================================================================================

void LauncherWindow::read_details()
{
    const LauncherCard* card = m_session.catalog().find(m_session.catalog().selected());
    if (card == nullptr) {
        return;
    }
    const std::string primary = card->primary();
    const bool free = !m_session.catalog().busy() && m_session.catalog().locked_out().empty();
    const bool managed = card->is_installed() && (card->origin == "launcher" || card->origin.empty());
    std::string label = "Open";
    if (primary == "update") {
        label = "Update to " + card->available;
    } else if (primary == "install") {
        label = "Install " + launcher_size_text(card->size);
    } else if (primary == "installed") {
        label = "Up to date";
    } else if (primary == "unavailable") {
        label = "Not offered here";
    }
    m_detailsForm->set_label("primary", label);
    m_detailsForm->set_enabled("primary", (primary == "open" || free) && primary != "installed" && primary != "unavailable" && !card->busy());
    m_detailsForm->set_enabled("manual", !card->manual_url.empty());
    m_detailsForm->set_enabled("notes", !card->release_notes_url.empty());
    m_detailsForm->set_enabled("source", !card->source_url.empty());
    m_detailsForm->set_enabled("repair", managed && free, !managed ? "Not installed by MNE Launcher" : "Busy or running: wait or close it");
    // After a rollback the version kept is the newer one: going back to it is no rollback
    const bool newer = !card->previous.empty() && compare_versions(card->previous, card->installed) > 0;
    m_detailsForm->set_label("rollback", card->previous.empty() ? std::string("Roll back") : (newer ? "Switch back to " : "Roll back to ") + card->previous);
    m_detailsForm->set_enabled("rollback", managed && free && !card->previous.empty(),
                               !managed ? "Not installed by MNE Launcher" : card->previous.empty() ? "No earlier version kept"
                                                                                                   : "Busy or running: wait or close it");
    m_detailsForm->set_enabled("remove", managed && free, !managed ? "Not installed by MNE Launcher" : "Busy or running: wait or close it");
}

//=============================================================================================================

void LauncherWindow::update_identity()
{
    m_frame.shell().set_identity("MNE-CPP", {}, {});
    m_frame.shell().set_rail(rail_entries(), {});
}

//=============================================================================================================

void LauncherWindow::update_status()
{
    const LauncherCatalog& listing = m_session.catalog();
    const std::size_t updates = listing.updates().size();
    const JSONObject background = m_session.background_status();
    const AgentConsent consent = m_session.agents();
    std::vector<StatusItem> items;
    items.push_back(status_of("channel", capitalized(listing.channel()) + " channel", Icon::Signal));
    const auto installed = std::ranges::count_if(listing.cards(), [](const LauncherCard& card) { return card.is_installed(); });
    items.push_back(status_of("installed", plural(static_cast<std::size_t>(installed), "installed", "installed"), Icon::Layers));
    // Only what was checked is claimed (LA-003)
    std::string updatesText = plural(updates, "update", "updates");
    StatusSeverity updatesSeverity = StatusSeverity::Info;
    std::string updatesTip = "Updates of the installed components in the " + listing.channel() + " channel";
    switch (listing.state()) {
        case CatalogState::Unchecked:
            updatesText = m_session.refreshing() ? std::string("Checking\xE2\x80\xA6") : std::string("Not checked");
            updatesSeverity = StatusSeverity::Neutral;
            updatesTip = "The catalog of the " + listing.channel() + " channel was not read yet";
            break;
        case CatalogState::Unavailable:
            updatesText = listing.manifest_unpublished() ? std::string("No catalog") : std::string("Catalog unreachable");
            updatesSeverity = StatusSeverity::Warning;
            updatesTip = capitalized(listing.manifest_error());
            break;
        case CatalogState::Stale:
            if (updates == 0) {
                updatesText = "Not checked";
            }
            updatesSeverity = StatusSeverity::Warning;
            updatesTip = capitalized(listing.manifest_error()) + "; the catalog of " + shown_day(listing.published()) + " is shown";
            break;
        case CatalogState::Current:
            if (updates == 0) {
                updatesText = installed == 0 ? std::string("Nothing to update") : std::string("Up to date");
                updatesSeverity = installed == 0 ? StatusSeverity::Neutral : StatusSeverity::Positive;
            }
            break;
    }
    items.push_back(status_of("updates", updatesText, Icon::Download, updatesSeverity, false, updatesTip));
    if (listing.busy()) {
        items.push_back(status_of("busy", "Working", Icon::Refresh, StatusSeverity::Info));
    }
    items.push_back(status_of("background", "Background: " + background_text(background, true), Icon::Clock, StatusSeverity::Neutral, true,
                              "The background process (update checks, downloads, the menu-bar icon and the MCP gateway): " + background_text(background, false)));
    // What applies: on (MNE-CPP is offered to the MCP clients), off (refused, by the switch or the administrator), or
    // unset, where agents of an MCP client set up by hand may use the apps as each grants them
    std::string agentsText = "Agents: allowed";
    std::string agentsTip = "Agents of an MCP client you set up yourself may use MNE-CPP apps, observing until an app lets them act; Settings add MNE-CPP to your clients";
    StatusSeverity agentsSeverity = StatusSeverity::Info;
    if (consent.allowed.has_value() && *consent.allowed) {
        agentsText = "Agents: on";
        agentsTip = "AI agents may use MNE-CPP apps, observing until an app lets them act";
        agentsSeverity = StatusSeverity::Positive;
    } else if (consent.allowed.has_value()) {
        agentsText = "Agents: off";
        agentsTip = consent.managed ? "The administrator refuses AI agents the use of MNE-CPP apps" : "AI agents may not use MNE-CPP apps; Settings change it";
        agentsSeverity = StatusSeverity::Neutral;
    }
    items.push_back(status_of("agents", agentsText, Icon::Sparkle, agentsSeverity, true, agentsTip));
    items.push_back(status_of("theme", m_theme.name, m_theme.is_dark ? Icon::Moon : Icon::Sun, StatusSeverity::Neutral, true, "Switch theme"));
    m_frame.shell().set_status(std::move(items));
}

//=============================================================================================================

void LauncherWindow::update_inspector()
{
    const LauncherCatalog& listing = m_session.catalog();
    const LauncherCard* card = listing.find(listing.selected());
    if (card == nullptr) {
        m_frame.shell().set_inspector({}, {}, false);
        return;
    }
    std::map<std::string, bool> expanded;
    for (const InspectorSection& section : m_frame.shell().inspector_sections()) {
        expanded[section.id] = section.expanded;
    }
    InspectorSection about;
    about.id = "component";
    about.title = card->name;
    about.chip = card->is_installed() ? (card->update ? std::string("Update") : std::string("Installed")) : std::string("Available");
    about.chip_severity = card->is_installed() ? (card->update ? StatusSeverity::Info : StatusSeverity::Positive) : StatusSeverity::Neutral;
    about.rows.push_back(row_of("What", card->description));
    if (card->is_installed()) {
        about.rows.push_back(row_of("Version", card->installed));
    }
    if (!card->available.empty()) {
        about.rows.push_back(row_of(card->is_installed() ? "In the channel" : "Version", card->available, card->update ? StatusSeverity::Info : StatusSeverity::Neutral));
    }
    if (!card->previous.empty()) {
        about.rows.push_back(row_of("Kept for rollback", card->previous));
    }
    if (card->is_installed()) {
        about.rows.push_back(row_of("For", card->scope == "all" ? std::string("everyone on this computer") : std::string("you")));
        if (!card->origin.empty() && card->origin != "launcher") {
            about.rows.push_back(row_of("Installed by", "the " + card->origin));
        }
    }
    if (card->size > 0) {
        about.rows.push_back(row_of("Download", launcher_size_text(card->size)));
    }
    for (const std::string& program : card->running) {
        about.rows.push_back(row_of("Runs", program, StatusSeverity::Positive));
    }
    if (card->busy()) {
        about.rows.push_back(row_of("Now", card->stage + (card->fraction >= 0.0 ? std::format(" {:.0f}%", card->fraction * 100.0) : std::string()), StatusSeverity::Info));
    }
    InspectorSection actions;
    actions.id = "actions";
    actions.title = "Actions";
    read_details();
    actions.client = m_detailsView.get();
    actions.client_height = 5.0 * 44.0 + 12.0;
    std::vector<InspectorSection> sections{std::move(about), std::move(actions)};
    for (InspectorSection& section : sections) {
        section.expanded = expanded.contains(section.id) ? expanded[section.id] : true;
    }
    m_frame.shell().set_inspector(card->name, std::move(sections), true);
}

//=============================================================================================================

void LauncherWindow::update_palette()
{
    // The components and what can be done with them, besides the registry's commands
    std::string key;
    for (const LauncherCard& card : m_session.catalog().cards()) {
        key += card.id + ":" + card.primary() + ";";
    }
    if (key == m_paletteFor) {
        return;
    }
    m_paletteFor = key;
    std::vector<PaletteEntry> entries = m_frame.commands().palette_entries();
    for (const LauncherCard& card : m_session.catalog().cards()) {
        const std::string primary = card.primary();
        PaletteEntry entry;
        entry.group = "Components";
        entry.description = card.description;
        entry.keywords = {card.id, card.kind};
        if (primary == "open" || primary == "update") {
            PaletteEntry open = entry;
            open.id = "component.open." + card.id;
            open.label = "Open " + card.name;
            open.icon = Icon::Play;
            entries.push_back(std::move(open));
        }
        if (primary == "install" || primary == "update") {
            PaletteEntry change = entry;
            change.id = (primary == "install" ? "component.install." : "component.update.") + card.id;
            change.label = primary == "install" ? "Install " + card.name : "Update " + card.name + " to " + card.available;
            change.icon = Icon::Download;
            entries.push_back(std::move(change));
        }
        PaletteEntry show = entry;
        show.id = "component.show." + card.id;
        show.label = "Show " + card.name;
        show.icon = Icon::Info;
        entries.push_back(std::move(show));
    }
    m_frame.shell().palette().set_entries(std::move(entries));
}

//=============================================================================================================

JSONObject LauncherWindow::inspect() const
{
    JSONArray menu;
    for (const MenuItemDescription& item : m_figure->menu_items()) {
        if (!item.separator) {
            menu.append(JSONObject{{"id", item.id}, {"label", item.label}, {"enabled", item.enabled}});
        }
    }
    return JSONObject{{"catalog", m_session.catalog().to_json()},
                      {"side_panel", m_sidePanel},
                      {"menu", JSONObject{{"owner", m_figure->menu_owner()}, {"items", menu}}},
                      {"cards", static_cast<std::int64_t>(m_figure->drawn().size())}};
}
