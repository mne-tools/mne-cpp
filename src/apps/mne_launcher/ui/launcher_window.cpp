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

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <format>
#include <map>
#include <optional>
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
} // namespace mne

namespace
{

constexpr const char* kDot = " \xC2\xB7 ";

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

/** The name of a component, for messages. */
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

std::string name_of(const LauncherCatalog& catalog, const std::string& id)
{
    const LauncherCard* card = catalog.find(id);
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

/** The pixel coverage of a shape given by a test, with 4 x 4 samples. */
template<typename Inside>
double coverage(int x, int y, const Inside& inside)
{
    int hits = 0;
    for (int sy = 0; sy < 4; ++sy) {
        for (int sx = 0; sx < 4; ++sx) {
            hits += inside(x + (sx + 0.5) / 4.0, y + (sy + 0.5) / 4.0) ? 1 : 0;
        }
    }
    return hits / 16.0;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

viz::ApplicationDescription mne::launcher_application_description()
{
    viz::ApplicationDescription description;
    description.program = "mne_launcher";
    description.title = "MNE Launcher";
    description.summary = "  Installs, updates and opens every part of MNE-CPP - the applications, the command-line tools, the SDK,\n"
                          "  data and models - from the signed catalog of a channel (launcher.*); mne_launcher is its twin without a window.\n";
    description.icon_png = launcher_icon_png();
    description.project_argument = "session.json";
    description.project_help = "open this session (app.save writes one)";
    description.options_synopsis = "[--background [--no-tray]] [--root DIR] [--manifest URL]";
    description.options_help = "  --background    the background process: update checks, downloads, the tray icon and the MCP gateway\n"
                               "  --no-tray       with --background: no tray icon (servers, tests)\n"
                               "  --root DIR      keep components and records in DIR (portable installs, tests); also MNE_LAUNCHER_ROOT\n"
                               "  --manifest URL  the catalog: a URL or file, {channel} for the channel (mirrors, tests)\n";
    description.accent = ThemeAccent::Orange;
    return description;
}

//=============================================================================================================

viz::Image mne::launcher_tray_image(bool badge)
{
    constexpr int kSide = 64;
    Image image = Image::transparent(kSide, kSide);
    const Color orange{232, 100, 26};
    // The rising trail: a cubic Bezier sampled densely, a point at its end
    std::vector<Point> trail;
    for (int i = 0; i <= 200; ++i) {
        const double t = i / 200.0;
        const double u = 1.0 - t;
        trail.push_back(Point{u * u * u * 10.0 + 3.0 * u * u * t * 26.0 + 3.0 * u * t * t * 38.0 + t * t * t * 46.0,
                              u * u * u * 50.0 + 3.0 * u * u * t * 49.0 + 3.0 * u * t * t * 42.0 + t * t * t * 24.0});
    }
    const auto in_square = [](double x, double y) {
        const double r = 14.0;
        const double dx = std::max({2.0 + r - x, x - (62.0 - r), 0.0});
        const double dy = std::max({2.0 + r - y, y - (62.0 - r), 0.0});
        return x >= 2.0 && x <= 62.0 && y >= 2.0 && y <= 62.0 && dx * dx + dy * dy <= r * r;
    };
    const auto in_trail = [&trail](double x, double y) {
        if ((x - 46.0) * (x - 46.0) + (y - 24.0) * (y - 24.0) <= 49.0) {
            return true;
        }
        return std::ranges::any_of(trail, [x, y](const Point& p) { return (x - p.x) * (x - p.x) + (y - p.y) * (y - p.y) <= 3.2 * 3.2; });
    };
    const auto in_badge = [](double x, double y, double r) {
        return (x - 53.0) * (x - 53.0) + (y - 11.0) * (y - 11.0) <= r * r;
    };
    for (int y = 0; y < kSide; ++y) {
        for (int x = 0; x < kSide; ++x) {
            const double square = coverage(x, y, in_square);
            const double white = std::min(square, coverage(x, y, in_trail));
            double r = orange.r * (square - white) + 255.0 * white;
            double g = orange.g * (square - white) + 255.0 * white;
            double b = orange.b * (square - white) + 255.0 * white;
            double a = square;
            if (badge) {
                // A white ring with a blue dot in the upper right corner
                const double ring = coverage(x, y, [&](double px, double py) { return in_badge(px, py, 11.0); });
                const double dot = coverage(x, y, [&](double px, double py) { return in_badge(px, py, 8.0); });
                r = r * (1.0 - ring) + 255.0 * (ring - dot) + 20.0 * dot;
                g = g * (1.0 - ring) + 255.0 * (ring - dot) + 94.0 * dot;
                b = b * (1.0 - ring) + 255.0 * (ring - dot) + 180.0 * dot;
                a = std::max(a, ring);
            }
            if (a > 0.0) {
                image.set_pixel(x, y, Color{static_cast<std::uint8_t>(std::lround(r / a)), static_cast<std::uint8_t>(std::lround(g / a)), static_cast<std::uint8_t>(std::lround(b / a)), static_cast<std::uint8_t>(std::lround(a * 255.0))});
            }
        }
    }
    return image;
}

//=============================================================================================================

int mne::run_launcher_background(LauncherBackgroundService::Options options, std::span<const viz::TrayBackend> trays, const std::atomic<bool>& interrupted)
{
    LauncherBackgroundService service(std::move(options));
    std::unique_ptr<viz::TrayIcon> icon;
    viz::TrayIconOptions trayOptions;
    trayOptions.tooltip = "MNE Launcher";
    trayOptions.icon = launcher_tray_image(false);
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
    const auto menu_changed = [&icon](const std::vector<BackgroundMenuItem>& items, const std::string& tooltip) {
        if (!icon) {
            return;
        }
        std::vector<viz::TrayMenuItem> menu;
        bool updates = false;
        for (const BackgroundMenuItem& item : items) {
            menu.push_back(viz::TrayMenuItem{.id = item.id, .label = item.label, .enabled = item.enabled});
            updates = updates || (item.id == "updates" && item.enabled);
        }
        icon->set_menu(menu);
        icon->set_tooltip(tooltip);
        icon->set_icon(launcher_tray_image(updates));
    };
    return service.run(wait, menu_changed, interrupted);
}

//=============================================================================================================

EngineExpected<void> mne::register_launcher_commands(viz::Application& application, LauncherSession& session)
{
    for (LauncherCommand& command : launcher_commands(session.launcher(), session.turns())) {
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
        EngineExpected<void> added = application.add_job_command(
            std::move(command.entry), [&session, work = std::move(command.work), id](const JSONObject& params) -> std::expected<JobPlan, CommandError> {
                std::vector<std::string> ids = params["components"].to_array().to_string_list();
                if (id == "launcher.update_all") {
                    ids = session.catalog().updates();
                }
                const std::string job = session.next_job();
                LauncherTask task = session.task_for(job, ids);
                JobPlan plan;
                plan.label = job_label(id, ids, session.catalog());
                plan.work = [&session, work, params, task, job, id](const JobContext& context) -> std::expected<JSONValue, CommandError> {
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
                    CommandOutcome outcome = work(params, own);
                    session.job_ended(job, id, outcome);
                    return outcome;
                };
                return plan;
            });
        if (!added) {
            return added;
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

LauncherWindow::LauncherWindow(ApplicationFrame& frame, Application& application, LauncherSession& session)
: m_frame(frame)
, m_application(application)
, m_session(session)
, m_theme(frame.theme())
{
    m_figure = std::make_unique<LauncherCatalogFigure>(session.catalog(),
                                                       [this](const std::string& action, const std::string& id, const std::string& value) { act(action, id, value); });
    m_figure->set_text_metrics(&frame.text_metrics());
    const std::array<std::pair<const char*, std::span<const std::uint8_t> (*)()>, 7> icons{{{"mne_scan", &launcher_icon_scan_png},
                                                                                            {"mne_analyze", &launcher_icon_analyze_png},
                                                                                            {"mne_browse", &launcher_icon_browse_png},
                                                                                            {"mne_anonymize", &launcher_icon_anonymize_png},
                                                                                            {"mne_digitize", &launcher_icon_digitize_png},
                                                                                            {"mne_inspect", &launcher_icon_inspect_png},
                                                                                            {"launcher", &launcher_icon_png}}};
    for (const auto& [id, png] : icons) {
        m_figure->set_icon(id, png());
    }
    m_view = std::make_unique<FigureView>(*m_figure, m_theme);
    m_view->set_text_metrics(&frame.text_metrics());

    m_detailsForm = std::make_unique<SettingsForm>();
    for (const auto& [key, label] : std::array<std::pair<const char*, const char*>, 5>{
             {{"primary", "Open"}, {"notes", "Release notes"}, {"repair", "Repair"}, {"rollback", "Roll back"}, {"remove", "Remove"}}}) {
        SettingField field;
        field.key = key;
        field.kind = SettingField::Kind::Action;
        field.label = label;
        field.secondary = std::string(key) != "primary";
        m_detailsForm->add(field);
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
    frame.set_frame_handler([this](std::int64_t) {
        // The frame gives the palette the registry's entries again when the registry changes: the components come back
        const std::vector<PaletteEntry>& entries = m_frame.shell().palette().entries();
        if (std::ranges::none_of(entries, [](const PaletteEntry& entry) { return entry.id.starts_with("component."); }) && !m_session.catalog().cards().empty()) {
            m_paletteFor.clear();
            update_palette();
        }
    });
    m_listener = session.add_listener([this](LauncherSession::Change change) { on_change(change); });
    session.set_job_listener([this](const std::string& command, const CommandOutcome& outcome) { on_job(command, outcome); });

    frame.shell().set_rail(rail_entries(), "apps");
    frame.add_view(tile_of("catalog", "Catalog", Icon::Grid, m_view.get()));
    frame.workspace().set_empty_text("No catalog", "MNE Launcher shows the components of MNE-CPP here.");
    apply_theme(m_theme);
    update_identity();
    update_status();
    update_inspector();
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
    return m_sidePanel == "settings" ? m_panelForm.get() : nullptr;
}

//=============================================================================================================

SettingsForm& LauncherWindow::details_form() noexcept
{
    return *m_detailsForm;
}

//=============================================================================================================

void LauncherWindow::run(const std::string& id, const JSONObject& params)
{
    const CommandOutcome done = m_application.run(id, params);
    if (!done) {
        const CommandError& error = done.error();
        m_frame.notify(error.message.empty() ? id + " failed" : capitalized(error.message), error.hint, StatusSeverity::Negative);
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
            m_frame.notify(capitalized(opened.error().message), opened.error().hint, StatusSeverity::Negative);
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
        m_frame.notify("Checking for updates", "MNE Launcher reads the catalog of the " + listing.channel() + " channel.", StatusSeverity::Info);
    } else if (action == "channel") {
        run("launcher.channel", JSONObject{{"value", value}});
    } else if (action == "search") {
        m_frame.shell().open_palette();
    } else if (action == "clear_search") {
        run("launcher.view", JSONObject{{"query", ""}});
    } else if (action == "cancel") {
        m_session.cancel(value);
    } else if (action == "menu.details") {
        run("launcher.view", JSONObject{{"selected", id}});
    } else if (action == "menu.notes" && card != nullptr && !card->release_notes_url.empty()) {
        const std::string& url = card->release_notes_url;
        if (m_session.environment().open_url) {
            m_session.environment().open_url(url);
        } else if (url.starts_with("http://") || url.starts_with("https://")) {
            std::ignore = open_with_default_application(path_from_utf8(url));
        }
        m_frame.notify("Release notes of " + card->name, url, StatusSeverity::Info);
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
    if (command.starts_with("rail.")) {
        show_side_panel(command.substr(5));
        return true;
    }
    if (command.starts_with("component.")) {
        // An entry of the palette: component.<open|install|update|show>.<id>
        const std::string rest = command.substr(10);
        const std::size_t dot = rest.find('.');
        if (dot == std::string::npos) {
            return false;
        }
        const std::string verb = rest.substr(0, dot);
        const std::string id = rest.substr(dot + 1);
        if (verb == "show") {
            act("menu.details", id, {});
        } else if (verb == "open") {
            act("open", id, {});
        } else {
            act("primary", id, {});
        }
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
    if (change == LauncherSession::Change::Catalog || change == LauncherSession::Change::Progress) {
        m_figure->refresh();
        update_identity();
        update_inspector();
        update_palette();
    }
    if (m_sidePanel == "settings" || m_sidePanel == "about") {
        if (m_sidePanel == "about" && change != LauncherSession::Change::Progress) {
            show_side_panel("about");
        } else {
            read_settings();
        }
    }
    update_status();
}

//=============================================================================================================

void LauncherWindow::on_job(const std::string& command, const CommandOutcome& outcome)
{
    if (!outcome) {
        const CommandError& error = outcome.error();
        if (error.code == "cancelled") {
            m_frame.notify("Stopped", "The download resumes where it stopped next time.", StatusSeverity::Info);
        } else {
            m_frame.notify(capitalized(error.message), error.hint, StatusSeverity::Negative);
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
    if (m_panelView) {
        m_panelView->set_theme(panel_theme(theme));
    }
    update_status();
}

//=============================================================================================================

std::vector<RailEntry> LauncherWindow::rail_entries() const
{
    const auto updates = static_cast<int>(m_session.catalog().updates().size());
    return {RailEntry{"apps", Icon::Grid, "Catalog", updates, false}, RailEntry{"settings", Icon::Sliders, "Settings", 0, true},
            RailEntry{"about", Icon::Info, "About", 0, true}};
}

//=============================================================================================================

void LauncherWindow::show_side_panel(const std::string& id)
{
    if (id == "apps") {
        // The catalog fills the window
        m_sidePanel.clear();
        m_frame.shell().set_rail(rail_entries(), "apps");
        m_frame.shell().set_side_panel({}, nullptr);
        return;
    }
    auto form = std::make_unique<SettingsForm>();
    std::string title;
    if (id == "settings") {
        title = "Settings";
        build_settings(*form);
    } else if (id == "about") {
        title = "About MNE Launcher";
        const LauncherCatalog& listing = m_session.catalog();
        const JSONObject background = m_session.background_status();
        form->add_info("version", "Version", listing.launcher_version().empty() ? m_application.description().version : listing.launcher_version());
        form->add_info("what", "MNE Launcher",
                       "Installs, updates and opens every part of MNE-CPP from the signed catalog of a channel. Every action is also a command (Ctrl+K), "
                       "reachable by agents through mne_mcp; mne_launcher does the same without a window.");
        form->add_info("channel", "Channel", capitalized(listing.channel()) + (listing.published().empty() ? std::string() : ", published " + listing.published()));
        form->add_info("folder", "Components", listing.components_folder().empty() ? std::string("\xE2\x80\x94") : shown_folder(listing.components_folder()));
        const JSONValue& schedule = background["schedule"];
        form->add_info("background", "Background",
                       background["running"].to_bool() ? std::format("runs (pid {}), next check {}", background["pid"].to_integer(),
                                                                     schedule["next_check"].to_string().empty() ? std::string("soon") : schedule["next_check"].to_std_string())
                                                       : (background["enabled"].to_bool() ? std::string("on, starts at the next login") : std::string("off")));
        form->add_info("license", "License", "BSD-3-Clause \xC2\xB7 MNE-CPP Authors");
    } else {
        return;
    }
    m_sidePanel = id;
    // The old view unregisters from its form when it goes, so it must go before the form: locals end in reverse order
    const auto previousForm = std::move(m_panelForm);
    const auto previousView = std::move(m_panelView);
    m_panelForm = std::move(form);
    m_panelView = std::make_unique<FormView>(*m_panelForm, panel_theme(m_theme));
    m_panelView->set_text_metrics(&m_frame.text_metrics());
    m_frame.shell().set_rail(rail_entries(), id);
    m_frame.shell().set_side_panel(title, m_panelView.get());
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

    segmented("scope", "Install for", {SettingChoice{"user", "Only me"}, SettingChoice{"all", "Everyone"}}, "Installation");
    form.add_info("folder", "Folder", "", "Installation");

    toggle("background", "Run in the background", "Checks for updates once a day, downloads them, shows the tray icon and keeps the MCP gateway ready", "Background");
    toggle("metered", "Download on metered connections", "Also on mobile data and connections with a limit", "Background");
    toggle("install", "Install updates when nothing runs", "Downloaded updates are installed when the component does not run and MNE Scan does not acquire",
           "Background");
    form.add_info("background_state", "", "", "Background");

    toggle("agents", "Let AI agents use MNE-CPP apps", "Agents reach the applications through the MCP gateway mne_mcp; off removes it from every client", "AI agents");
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
    if (key == "channel") {
        run("launcher.channel", JSONObject{{"value", text()}});
    } else if (key == "scope") {
        run("launcher.scope", JSONObject{{"value", text()}});
    } else if (key == "check") {
        act("refresh", {}, {});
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
    } else if (key.starts_with("client.")) {
        const std::optional<McpClient> client = parse_mcp_client(key.substr(7));
        if (!client) {
            return;
        }
        const bool present = mcp_client_state(*client, m_session.environment().clients).has_entry;
        Expected<McpClientEdit> edit = present ? m_session.remove_from_client(*client) : m_session.add_to_client(*client);
        if (!edit) {
            m_frame.notify(std::format("{} was not changed", mcp_client_name(*client)), edit.error().what(), StatusSeverity::Negative);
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
    if (m_sidePanel != "settings" || !m_panelForm) {
        return;
    }
    SettingsForm& form = *m_panelForm;
    const LauncherCatalog& listing = m_session.catalog();
    m_applying = true;
    form.set_value("channel", listing.channel());
    form.set_enabled("channel", !listing.channel_managed());
    form.set_value("scope", listing.default_scope());
    form.set_value("folder", shown_folder(listing.components_folder()));
    const JSONObject background = m_session.background_status();
    const JSONValue& settings = background["settings"];
    form.set_value("background", background["enabled"].to_bool());
    form.set_enabled("background", !background["managed"].to_bool());
    form.set_value("metered", settings["downloads"].to_string() == "always");
    form.set_value("install", settings["install"].to_bool());
    form.set_enabled("metered", background["enabled"].to_bool());
    form.set_enabled("install", background["enabled"].to_bool());
    std::string state = background["running"].to_bool() ? std::string("Runs") : (background["enabled"].to_bool() ? std::string("Starts at the next login") : std::string("Off"));
    if (background["autostart"]["registered"].to_bool()) {
        state += std::string(kDot) + "starts at login";
    }
    if (background["gateway"]["open"].to_bool()) {
        state += std::string(kDot) + "MCP gateway ready";
    }
    form.set_value("background_state", state);
    const AgentConsent consent = m_session.agents();
    const bool agents = consent.allowed.value_or(false);
    form.set_value("agents", agents);
    form.set_enabled("agents", !consent.managed);
    for (const McpClientState& client : m_session.clients()) {
        const std::string key = "client." + std::string(client_key(client.client));
        const std::string name(mcp_client_name(client.client));
        form.set_label(key, client.has_entry ? "Remove from " + name : (client.detected ? "Add to " + name : "Add to " + name + " (not found)"));
        form.set_enabled(key, agents || client.has_entry);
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
    m_detailsForm->set_enabled("notes", !card->release_notes_url.empty());
    m_detailsForm->set_enabled("repair", managed && free);
    m_detailsForm->set_label("rollback", card->previous.empty() ? std::string("Roll back") : "Roll back to " + card->previous);
    m_detailsForm->set_enabled("rollback", managed && free && !card->previous.empty());
    m_detailsForm->set_enabled("remove", managed && free);
}

//=============================================================================================================

void LauncherWindow::update_identity()
{
    m_frame.shell().set_identity("MNE Launcher", {}, {});
    m_frame.shell().set_rail(rail_entries(), m_sidePanel.empty() ? std::string("apps") : m_sidePanel);
}

//=============================================================================================================

void LauncherWindow::update_status()
{
    const LauncherCatalog& listing = m_session.catalog();
    const std::size_t updates = listing.updates().size();
    const JSONObject background = m_session.background_status();
    const bool agents = m_session.agents().allowed.value_or(false);
    std::vector<StatusItem> items;
    items.push_back(status_of("channel", capitalized(listing.channel()) + " channel", Icon::Signal));
    items.push_back(status_of("installed", plural(listing.installed().size(), "installed", "installed"), Icon::Layers));
    items.push_back(status_of("updates", updates == 0 ? std::string("Up to date") : plural(updates, "update", "updates"), Icon::Download,
                              updates == 0 ? StatusSeverity::Positive : StatusSeverity::Info));
    if (listing.busy()) {
        items.push_back(status_of("busy", "Working", Icon::Refresh, StatusSeverity::Info));
    }
    items.push_back(status_of("background", background["running"].to_bool() ? std::string("Background: on") : (background["enabled"].to_bool() ? std::string("Background: at login") : std::string("Background: off")),
                              Icon::Clock, StatusSeverity::Neutral, true, "The background process: update checks, downloads, the tray icon and the MCP gateway"));
    items.push_back(status_of("agents", agents ? std::string("Agents: on") : std::string("Agents: off"), Icon::Sparkle, agents ? StatusSeverity::Positive : StatusSeverity::Neutral,
                              true, "Whether AI agents may use MNE-CPP apps"));
    items.push_back(status_of("theme", m_theme.name, m_theme.is_dark ? Icon::Moon : Icon::Sun, StatusSeverity::Neutral, true, "Switch theme"));
    items.push_back(status_of("version", "MNE Launcher " + m_application.description().version, std::nullopt, StatusSeverity::Neutral, true));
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
