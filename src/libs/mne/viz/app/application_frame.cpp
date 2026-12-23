//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     application_frame.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ApplicationFrame: the window of an Application, every action dispatched through its registry.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "application_frame.h"

#include "application.h"
#include "window_endpoint.h"
#include "workbench_root.h"

#include <mne/base/raster_image.h>
#include <mne/base/string_utils.h>
#include <mne/engine/agent_grant.h>
#include <mne/engine/application_instance.h>
#include <mne/engine/command_registry.h>
#include <mne/engine/control_channel.h>
#include <mne/engine/project_links.h>
#include <mne/engine/update_check.h>
#include <mne/viz/figures/font_library.h>
#include <mne/viz/figures/font_text_metrics.h>
#include <mne/viz/forms/control_description.h>
#include <mne/viz/host/render_surface.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <format>
#include <optional>
#include <ranges>
#include <string>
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

/** The frame's entries of the standard menus; "*" is where the application's go. */
const std::vector<std::pair<std::string, std::vector<std::string>>>& frame_menu_layouts()
{
    static const std::vector<std::pair<std::string, std::vector<std::string>>> kLayouts{
        {"File", {"*", "-", "app.open", "app.save", "-", "app.quit"}},
        {"Edit", {"edit.undo", "edit.redo", "-", "*"}},
        {"View", {"*", "-", "view.zoom_in", "view.zoom_out", "view.zoom_fit", "-", "Tools", "-", "Panels", "ui.sidebar.toggle", "ui.inspector.toggle", "ui.dock.toggle", "Tiles", "-", "view.palette", "view.theme"}},
        {"Window", {"ui.layout.next", "ui.layout.previous", "-", "Arrange", "-", "*", "-", "ui.layout.reset"}},
        {"Window/Arrange", {"ui.layout.tabs", "-", "ui.layout.columns", "ui.layout.rows", "ui.layout.grid", "-", "ui.layout.float", "ui.layout.dock", "-", "ui.dock.reset"}},
        {"Help", {"app.help", "-", "app.link.documentation", "app.link.release_notes", "app.link.report_issue", "app.link.forum", "MNE-CPP on the Web", "-", "*", "-", "app.update.check", "app.diagnostics", "Agents", "-", "app.about"}},
        {"Help/MNE-CPP on the Web", {"app.link.website", "app.link.github", "app.link.releases", "-", "app.link.cite", "app.link.licence", "app.link.third_party"}},
    };
    return kLayouts;
}

/** The id of the button that runs the command of a generated form. */
constexpr const char* kRunControl = "__run";

/** @return @p time on this computer's clock, e.g. "21 Dec 2026, 15:02". */
std::string local_time_text(std::chrono::system_clock::time_point time)
{
    const std::time_t seconds = std::chrono::system_clock::to_time_t(time);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    constexpr std::array<const char*, 12> kMonths{"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    return std::format("{} {} {}, {:02}:{:02}", local.tm_mday, kMonths[static_cast<std::size_t>(std::clamp(local.tm_mon, 0, 11))], local.tm_year + 1900, local.tm_hour,
                       local.tm_min);
}

/** @return @p folder for a row of a panel: the home folder as "~", the middle of a long one as "…". */
std::string shown_folder(const std::string& folder)
{
    std::string shown = folder;
    const char* home = std::getenv("HOME"); // NOLINT(concurrency-mt-unsafe): read-only
    if (home != nullptr && *home != '\0' && shown.starts_with(home)) {
        shown = "~" + shown.substr(std::string_view(home).size());
    }
    constexpr std::size_t kLongest = 40;
    std::vector<std::string_view> parts;
    for (const auto part : std::views::split(std::string_view(shown), '/')) {
        parts.emplace_back(part.begin(), part.end());
    }
    if (shown.size() <= kLongest || parts.size() <= 4) {
        return shown;
    }
    return std::format("{}/{}/\xE2\x80\xA6/{}/{}", parts[0], parts[1], parts[parts.size() - 2], parts.back());
}

/** @return @p text with its first letter as a capital, e.g. "Stable". */
std::string capitalised(std::string text)
{
    if (!text.empty() && text[0] >= 'a' && text[0] <= 'z') {
        text[0] = static_cast<char>(text[0] - 'a' + 'A');
    }
    return text;
}

/** @return The theme of a form in the side panel: on the panel's surface. */
Theme form_theme(const Theme& theme)
{
    Theme panel = theme;
    panel.background = theme.surface;
    panel.padding = 12.0;
    return panel;
}

/**
 * @return @p icon resampled to @p side x @p side pixels by area: each pixel is the mean of the part of the icon it
 *         covers, so the mark stays sharp where a bilinear lookup would skip pixels of a large icon.
 */
Image brand_image_of(const RasterImage& icon, int side)
{
    Image image = Image::transparent(side, side);
    const double sx = static_cast<double>(icon.width()) / side;
    const double sy = static_cast<double>(icon.height()) / side;
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            double r = 0.0;
            double g = 0.0;
            double b = 0.0;
            double area = 0.0;
            const double x0 = x * sx;
            const double x1 = (x + 1) * sx;
            const double y0 = y * sy;
            const double y1 = (y + 1) * sy;
            for (int v = static_cast<int>(y0); v < std::min(icon.height(), static_cast<int>(std::ceil(y1))); ++v) {
                const double wy = std::min(y1, v + 1.0) - std::max(y0, static_cast<double>(v));
                for (int u = static_cast<int>(x0); u < std::min(icon.width(), static_cast<int>(std::ceil(x1))); ++u) {
                    const double w = wy * (std::min(x1, u + 1.0) - std::max(x0, static_cast<double>(u)));
                    const RGB c = icon.pixel(u, v);
                    r += w * c.r;
                    g += w * c.g;
                    b += w * c.b;
                    area += w;
                }
            }
            if (area > 0.0) {
                image.set_pixel(x, y, Color{static_cast<std::uint8_t>(std::lround(r / area)), static_cast<std::uint8_t>(std::lround(g / area)), static_cast<std::uint8_t>(std::lround(b / area)), 255});
            }
        }
    }
    return image;
}

/** @return The parameter a dialog of the host chooses: "file" or "folder" when it is the command's only parameter without a default; empty otherwise. */
std::string chosen_parameter(const RegistryCommand& command)
{
    const JSONObject properties = command.params["properties"].to_object(JSONObject());
    for (const char* chosen : {"file", "folder"}) {
        if (!properties.contains(chosen)) {
            continue;
        }
        const bool alone = std::ranges::all_of(properties, [chosen](const auto& property) {
            const auto& [name, schema] = property;
            return name == chosen || schema.to_object(JSONObject()).contains("default");
        });
        return alone ? std::string(chosen) : std::string();
    }
    return {};
}

/** @return Whether a command's only parameter without a default is a file. */
bool takes_a_file(const RegistryCommand& command)
{
    return chosen_parameter(command) == "file";
}

/** @return The file filters of a command's file dialog: ui_hints "file_filters" ([{"name", "pattern"}]), else sessions. */
std::vector<FileDialogFilter> file_filters(const RegistryCommand& command)
{
    std::vector<FileDialogFilter> filters;
    for (const JSONValue& filter : command.ui_hints["file_filters"].to_array(JSONArray())) {
        filters.push_back(FileDialogFilter{filter["name"].to_std_string(), filter["pattern"].to_std_string()});
    }
    if (filters.empty()) {
        filters = {FileDialogFilter{"Sessions", "json"}, FileDialogFilter{"All files", "*"}};
    }
    return filters;
}

/** @return A dialog for ui.inspect: what it asks, its facts and the labels of its buttons. */
JSONObject dialog_json(const ConfirmationDialog& dialog)
{
    JSONArray details;
    for (const InspectorRow& row : dialog.details) {
        details.append(JSONObject{{"label", row.label}, {"value", row.value}});
    }
    JSONObject buttons{{"cancel", dialog.cancel_label}, {"confirm", dialog.confirm_label}};
    if (!dialog.alternative_label.empty()) {
        buttons.insert("alternative", dialog.alternative_label);
    }
    return JSONObject{{"id", dialog.id}, {"title", dialog.title}, {"message", dialog.message}, {"details", details}, {"buttons", buttons}};
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

ApplicationFrame::ApplicationFrame(Application& application, Options options)
: m_application(application)
, m_options(std::move(options))
, m_theme(m_options.dark ? Theme::dark(application.description().accent) : Theme::light(application.description().accent))
, m_workspace(m_theme)
, m_shell(m_workspace, m_theme)
, m_windowLayout(m_shell, application.session().settings_dir() / "layout.json")
, m_metrics(std::make_unique<FontTextMetrics>(FontLibrary::shared()))
, m_commandsChanged(std::make_shared<std::atomic<bool>>(true))
{
    WorkbenchRoot::Callbacks callbacks;
    callbacks.menus = [this]() {
        return menus();
    };
    callbacks.trigger = [this](const std::string& command) {
        trigger(command);
    };
    callbacks.resized = [this](const RenderSurfaceSize& size) {
        m_hostSize = size;
    };
    m_root = std::make_unique<WorkbenchRoot>(m_shell, std::move(callbacks));
    m_root->set_drawn_menus(m_options.drawn_menus);
    m_root->set_text_metrics(m_metrics.get());

    const ApplicationDescription& description = m_application.description();
    m_shell.set_identity(description.title, "", "");
    m_shell.set_record_shown(false);
    // The icon compiled into the program, else the one of the resources, at twice the side of the mark
    if (!description.icon_png.empty() || !description.icon.empty()) {
        const Expected<RasterImage> logo = !description.icon_png.empty() ? RasterImage::decode_png(description.icon_png) : RasterImage::load_png(description.icon);
        if (logo) {
            m_shell.set_brand_image(std::make_shared<Image>(brand_image_of(*logo, static_cast<int>(2.0 * WorkbenchShell::brand_mark_size))));
        }
    }
    WorkbenchShell::Callbacks shell;
    shell.command = [this](const std::string& command) {
        on_command(command);
    };
    m_shell.set_callbacks(shell);
    m_workspace.set_empty_text("No views open", "Every command of " + description.title + " is in the palette (Ctrl+K).");

    // The menus as on every desktop: the frame's entries around the application's ("*")
    for (const auto& [menu, layout] : frame_menu_layouts()) {
        m_commands.set_menu_layout(menu, layout);
    }
    m_commands.set_palette_filter([](const RegistryCommand& command) {
        // The ui.* entries are the window's control endpoint, for scripts and agents; the layout's are for people too
        return command.kind != "status" && command.kind != "parameter" && (!command.id.starts_with("ui.") || command.ui_hints["palette"].to_bool(false));
    });
    // Hiding, showing and resetting tiles, the side panel and the inspector mode are undoable
    m_windowLayout.set_undo_hook([this](const std::string& label, std::function<void()> undo, std::function<void()> redo) {
        m_application.history().push(UndoableChange{"ui.layout", label, std::move(undo), std::move(redo)});
    });
    m_application.attach_frame(this);
    m_endpoint = std::make_unique<WindowEndpoint>(*this, m_application.registry(), description.program);
    // Registry changes and the history (which entries apply) reach the palette and the menus at the next update
    const std::shared_ptr<std::atomic<bool>> changed = m_commandsChanged;
    m_registryListener = m_application.registry().subscribe([changed](std::uint64_t) { changed->store(true); });
    m_application.history().set_listener([changed]() { changed->store(true); });
    refresh_commands();
}

//=============================================================================================================

ApplicationFrame::~ApplicationFrame()
{
    m_windowLayout.set_undo_hook({});
    m_application.history().set_listener({});
    m_application.registry().unsubscribe(m_registryListener);
    m_endpoint.reset();
    m_shell.set_side_panel({}, nullptr, false);
    // The dock lets go of its panels before their views go, also of the command's form
    m_shell.clear_panels();
    m_formView.reset();
    m_form.reset();
    m_root.reset();
    m_application.attach_frame(nullptr);
}

//=============================================================================================================

bool ApplicationFrame::add_view(WorkbenchTile tile, const std::string& target, DockSide side)
{
    return m_workspace.add_tile(std::move(tile), target, side);
}

//=============================================================================================================

void ApplicationFrame::notify(const std::string& title, const std::string& message, StatusSeverity severity)
{
    ToastMessage toast;
    toast.id = "notice";
    toast.title = title;
    toast.message = message.size() > 240 ? message.substr(0, 240) + "\xE2\x80\xA6" : message;
    toast.severity = severity;
    m_shell.show_toast(toast);
}

//=============================================================================================================

const std::string& ApplicationFrame::host_name() const noexcept
{
    return m_options.host;
}

//=============================================================================================================

bool ApplicationFrame::copy_to_clipboard(const std::string& text)
{
    RenderSurface* surface = m_shell.surface();
    if (surface == nullptr || m_options.host == "headless") {
        return false;
    }
    surface->set_clipboard_text(text);
    return true;
}

//=============================================================================================================

void ApplicationFrame::set_version_editor(std::function<void(VersionCard& card)> editor)
{
    m_versionEditor = std::move(editor);
    refresh_version();
}

//=============================================================================================================

void ApplicationFrame::refresh_version()
{
    const DiagnosticFacts facts = m_application.diagnostic_facts();
    const UpdateChecker& updates = m_application.update_checker();
    const UpdateStatus status = updates.status();
    VersionCard card;
    card.version = facts.version;
    card.channel = capitalised(facts.channel);
    card.channel_severity = facts.channel == "stable" ? StatusSeverity::Positive : (facts.channel == "beta" ? StatusSeverity::Info : StatusSeverity::Warning);
    card.title = "MNE-CPP " + facts.version;
    const auto last = updates.last_check();
    card.subtitle = card.channel + " channel \xC2\xB7 " + (last ? "last checked " + local_time_text(*last) : std::string("not checked yet"));
    switch (status.state) {
        case UpdateState::Available:
            card.notice = std::format("MNE-CPP {} is available", status.available_version);
            card.notice_severity = StatusSeverity::Info;
            break;
        case UpdateState::Pinned:
            card.notice = std::format("MNE-CPP {} is held back by the administrator", status.available_version);
            card.notice_severity = StatusSeverity::Neutral;
            break;
        case UpdateState::UpToDate:
            card.notice = "MNE-CPP " + facts.version + " is the newest of the channel";
            card.notice_severity = StatusSeverity::Positive;
            break;
        case UpdateState::Failed:
            card.notice = "The last check failed: " + status.message;
            card.notice_severity = StatusSeverity::Warning;
            break;
        default:
            break;
    }
    card.rows = {InspectorRow{"Commit", facts.commit}, InspectorRow{"Built", facts.built, StatusSeverity::Neutral, false},
                 InspectorRow{"Platform", facts.platform, StatusSeverity::Neutral, false}, InspectorRow{"Backend", facts.backend, StatusSeverity::Neutral, false}};
    if (!m_application.registry().withheld("app.link.release_notes")) {
        card.notes = "What changed in MNE-CPP " + facts.version + ", in the release notes.";
        card.notes_actions = {VersionAction{"app.link.release_notes", "What's new in " + facts.version, false, true}};
    }
    if (m_application.registry().withheld("app.update.status")) {
        card.subtitle = card.channel;
    } else {
        card.actions.push_back(VersionAction{"app.update.check", "Check for updates", true, false});
    }
    card.actions.push_back(VersionAction{"app.diagnostics", "Copy diagnostic info", false, false});
    if (m_versionEditor) {
        m_versionEditor(card);
    }
    m_shell.set_version_card(std::move(card));
}

//=============================================================================================================

void ApplicationFrame::add_about(SettingsForm& form, const std::string& what, const std::function<void(SettingsForm& form)>& extra)
{
    const DiagnosticFacts facts = m_application.diagnostic_facts();
    form.add_info("about.version", "Version", "MNE-CPP " + facts.version);
    if (!what.empty()) {
        form.add_info("about.what", "", what);
    }
    if (extra) {
        extra(form);
    }
    form.add_info("about.commit", "Commit", facts.commit, "Build");
    form.add_info("about.built", "Built", facts.built, "Build");
    form.add_info("about.platform", "Platform", facts.platform, "Build");
    form.add_info("about.backend", "Backend", facts.backend, "Build");
    form.add_info("about.channel", "Channel", capitalised(facts.channel), "Installation");
    form.add_info("about.installation", "Installed by", capitalised(facts.installation), "Installation");
    form.add_info("about.location", "Folder", shown_folder(facts.location), "Installation");
    SettingField reveal;
    reveal.key = "about.reveal";
    reveal.kind = SettingField::Kind::Action;
#if defined(__APPLE__)
    reveal.label = "Show in Finder";
#elif defined(_WIN32)
    reveal.label = "Show in Explorer";
#else
    reveal.label = "Show in the file manager";
#endif
    reveal.group = "Installation";
    reveal.secondary = true;
    if (!m_application.registry().withheld("app.reveal_installation")) {
        form.add(std::move(reveal));
    }
    form.add_info("about.licence", "Licence", "BSD-3-Clause \xC2\xB7 MNE-CPP Authors", "Licences");
    for (const char* id : {"licence", "third_party"}) {
        if (!m_application.registry().withheld(std::string("app.link.") + id)) {
            const ProjectLink* link = find_project_link(id);
            form.add_link(std::string("about.link.") + id, std::string(link->label), "Licences", std::string(link->url));
        }
    }
    for (const ProjectLink& link : project_links()) {
        if (link.id != "licence" && link.id != "third_party" && !m_application.registry().withheld("app.link." + std::string(link.id))) {
            form.add_link("about.link." + std::string(link.id), std::string(link.label), "Links", std::string(link.url));
        }
    }
    SettingField copy;
    copy.key = "about.diagnostics";
    copy.kind = SettingField::Kind::Action;
    copy.label = "Copy diagnostic info";
    copy.group = "Help";
    copy.secondary = true;
    form.add(std::move(copy));
    form.add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (value || !key.starts_with("about.")) {
            return;
        }
        // After the form's own handling: the command may rebuild the panel and its form
        const std::string command = key == "about.reveal" ? std::string("app.reveal_installation")
            : key == "about.diagnostics"                  ? std::string("app.diagnostics")
                                                          : "app.link." + key.substr(11);
        m_application.post([this, command]() { trigger(command); });
    });
}

//=============================================================================================================

void ApplicationFrame::show_about()
{
    // The old view unregisters from its form when it goes, so it goes first
    m_shell.remove_panel("about");
    m_aboutView.reset();
    m_aboutForm = std::make_unique<SettingsForm>();
    add_about(*m_aboutForm, m_application.description().summary.empty() ? std::string() : std::string(trimmed(m_application.description().summary)));
    m_aboutView = std::make_unique<FormView>(*m_aboutForm, form_theme(m_theme));
    m_aboutView->set_text_metrics(m_metrics.get());
    m_shell.set_panel("about", "About " + title(), m_aboutView.get(), Icon::Info);
    m_shell.show_panel("about");
}

//=============================================================================================================

void ApplicationFrame::set_theme_listener(std::function<void(const Theme& theme)> listener)
{
    m_themeListener = std::move(listener);
}

//=============================================================================================================

void ApplicationFrame::set_chrome_handler(std::function<bool(const std::string& command)> handler)
{
    m_chromeHandler = std::move(handler);
}

//=============================================================================================================

void ApplicationFrame::set_drop_handler(std::function<void(const std::vector<std::filesystem::path>& files)> handler, const std::string& example)
{
    m_dropHandler = std::move(handler);
    if (!example.empty()) {
        if (std::optional<CommandEntry> entry = m_application.registry().find("ui.drop")) {
            entry->examples = {JSONObject{{"files", JSONArray{example}}}};
            static_cast<void>(m_application.registry().add(std::move(*entry), true));
        }
    }
}

//=============================================================================================================

bool ApplicationFrame::accepts_drops() const
{
    return static_cast<bool>(m_dropHandler);
}

//=============================================================================================================

bool ApplicationFrame::drop_files(const std::vector<std::filesystem::path>& files)
{
    if (!m_dropHandler) {
        return false;
    }
    m_dropHandler(files);
    return true;
}

//=============================================================================================================

void ApplicationFrame::set_inspect_handler(std::function<JSONObject()> handler)
{
    m_inspectHandler = std::move(handler);
}

//=============================================================================================================

void ApplicationFrame::set_command_guard(std::function<bool(const std::string& id, const JSONObject& params)> guard)
{
    m_commandGuard = std::move(guard);
}

//=============================================================================================================

void ApplicationFrame::set_unsaved_handler(std::function<std::vector<InspectorRow>()> handler)
{
    m_unsavedHandler = std::move(handler);
}

//=============================================================================================================

void ApplicationFrame::set_save_handler(std::function<void()> handler)
{
    m_saveHandler = std::move(handler);
}

//=============================================================================================================

void ApplicationFrame::set_frame_handler(std::function<void(std::int64_t now_ms)> handler)
{
    m_frameHandler = std::move(handler);
}

//=============================================================================================================

void ApplicationFrame::set_settle_handler(std::function<void()> handler)
{
    m_settleHandler = std::move(handler);
}

//=============================================================================================================

void ApplicationFrame::refresh_commands()
{
    m_commandsChanged->store(false);
    m_commands.set_registry(m_application.registry().to_json());
    m_shell.palette().set_entries(m_commands.palette_entries());
    m_root->refresh_menus();
    if (m_host.menus_changed) {
        m_host.menus_changed();
    }
}

//=============================================================================================================

Application& ApplicationFrame::application() noexcept
{
    return m_application;
}

//=============================================================================================================

WorkbenchShell& ApplicationFrame::shell() noexcept
{
    return m_shell;
}

//=============================================================================================================

void ApplicationFrame::set_menu_layout(const std::string& menu, std::vector<std::string> entries)
{
    std::vector<std::string> layout;
    for (const auto& [name, frame] : frame_menu_layouts()) {
        if (name == menu) {
            layout = frame;
        }
    }
    entries.emplace_back("*");
    const auto rest = std::ranges::find(layout, "*");
    if (rest == layout.end()) {
        layout.insert(layout.begin(), entries.begin(), entries.end());
    } else {
        const auto at = layout.erase(rest);
        layout.insert(at, entries.begin(), entries.end());
    }
    m_commands.set_menu_layout(menu, std::move(layout));
    m_commandsChanged->store(true);
}

//=============================================================================================================

void ApplicationFrame::set_menu_order(std::vector<std::string> order)
{
    m_commands.set_menu_order(std::move(order));
    m_commandsChanged->store(true);
}

//=============================================================================================================

const CommandModel& ApplicationFrame::commands() const noexcept
{
    return m_commands;
}

//=============================================================================================================

WindowEndpoint& ApplicationFrame::endpoint() noexcept
{
    return *m_endpoint;
}

//=============================================================================================================

const TextMetrics& ApplicationFrame::text_metrics() const noexcept
{
    return *m_metrics;
}

//=============================================================================================================

const std::string& ApplicationFrame::form_command() const noexcept
{
    return m_formCommand;
}

//=============================================================================================================

SettingsForm* ApplicationFrame::command_form() noexcept
{
    return m_form.get();
}

//=============================================================================================================

JSONObject ApplicationFrame::layout_json() const
{
    return JSONDocument::from_json(m_workspace.layout().to_json()).object();
}

//=============================================================================================================

bool ApplicationFrame::apply_layout(const JSONObject& layout)
{
    if (layout.empty()) {
        return false;
    }
    std::optional<TileLayout> parsed = TileLayout::from_json(JSONDocument(layout).to_json(JSONDocument::Compact));
    return parsed && m_workspace.set_layout(std::move(*parsed));
}

//=============================================================================================================

void ApplicationFrame::reset_layout()
{
    m_windowLayout.reset();
}

//=============================================================================================================

RenderSurfaceClient& ApplicationFrame::root()
{
    return *m_root;
}

//=============================================================================================================

Point ApplicationFrame::shell_origin() const
{
    return m_root->shell_origin();
}

//=============================================================================================================

TileWorkspace& ApplicationFrame::workspace()
{
    return m_workspace;
}

//=============================================================================================================

WindowLayout& ApplicationFrame::window_layout()
{
    return m_windowLayout;
}

//=============================================================================================================

std::string ApplicationFrame::title() const
{
    return m_application.description().title;
}

//=============================================================================================================

void ApplicationFrame::set_host(ApplicationHostHooks hooks)
{
    m_host = std::move(hooks);
}

//=============================================================================================================

void ApplicationFrame::set_examples_of_tiles()
{
    // The examples of the commands that name a tile or a layout are this application's: its first tile and the layout
    // of its tiles, or of those it shows later (its base layout, e.g. MNE Browse's once a recording is open)
    std::vector<std::string> tiles = m_workspace.tile_ids();
    JSONObject layout = layout_json();
    if (tiles.empty() && m_windowLayout.base()) {
        tiles = m_windowLayout.base()->tiles();
        layout = JSONDocument::from_json(m_windowLayout.base()->to_json()).object();
    }
    if (tiles.empty()) {
        return;
    }
    const std::string example = !m_exampleTile.empty() && std::ranges::find(tiles, m_exampleTile) != tiles.end() ? m_exampleTile : tiles.front();
    CommandRegistry& registry = m_application.registry();
    const auto set_examples = [&registry](const char* command, std::vector<JSONObject> examples) {
        if (std::optional<CommandEntry> entry = registry.find(command)) {
            entry->examples = std::move(examples);
            static_cast<void>(registry.add(std::move(*entry), true));
        }
    };
    m_endpoint->set_example_tile(example);
    set_examples("view.focus", {JSONObject{{"tile", example}}});
    set_examples("view.maximise", {JSONObject{{"tile", example}}});
    set_examples("view.layout", {JSONObject{{"layout", layout}}});
    for (const auto& [id, examples] : m_commandExamples) {
        m_endpoint->set_examples(id, examples);
    }
}

//=============================================================================================================

void ApplicationFrame::set_command_examples(std::string id, std::vector<JSONObject> examples)
{
    m_commandExamples.insert_or_assign(std::move(id), std::move(examples));
}

//=============================================================================================================

void ApplicationFrame::set_example_tile(std::string tile)
{
    m_exampleTile = std::move(tile);
}

//=============================================================================================================

void ApplicationFrame::start()
{
    if (m_started) {
        return;
    }
    m_started = true;
    set_examples_of_tiles();
    refresh_version();
    if (!m_windowLayout.has_base()) {
        m_windowLayout.set_base(m_workspace.layout());
    }
    if (m_options.control) {
        if (auto opened = m_application.open_control(m_options.agents_may_act); !opened) {
            notify("No control channel", opened.error().message, StatusSeverity::Warning);
        }
    }
    if (!m_options.project.empty()) {
        if (const CommandOutcome opened = m_application.run("app.open", JSONObject{{"file", m_options.project}}); !opened) {
            notify("The session does not open", opened.error().message, StatusSeverity::Negative);
        }
    }
}

//=============================================================================================================

std::string ApplicationFrame::agent_badge() const
{
    const ControlServer* server = m_endpoint->server();
    const AgentGrant grant = server != nullptr ? server->agent_grant() : AgentGrant{};
    if (grant.level() == AgentGrantLevel::Session) {
        return grant.remembered ? "Agents may act (always)" : "Agents may act";
    }
    if (grant.level() == AgentGrantLevel::Remembered) {
        return "Agents may act (always, no stimulation)";
    }
    return {};
}

//=============================================================================================================

void ApplicationFrame::update_agent_badge()
{
    // "Agents may act" in the status bar while they may, with the way to make them observe; nothing while they observe
    std::string badge = agent_badge();
    if (badge == m_agentBadge) {
        return;
    }
    m_agentBadge = badge;
    std::vector<StatusItem> items;
    if (!badge.empty()) {
        items.push_back(StatusItem{.id = "agent_grant",
                                   .text = badge,
                                   .icon = Icon::Sparkle,
                                   .severity = StatusSeverity::Warning,
                                   .mono = false,
                                   .right = true,
                                   .tooltip = "Agents on the control channel may change " + title() + ". Click to make them observe only."});
    }
    m_shell.set_frame_status(std::move(items));
}

//=============================================================================================================

void ApplicationFrame::update(std::int64_t now_ms)
{
    m_application.process_posted();
    if (m_frameHandler) {
        m_frameHandler(now_ms);
    }
    if (m_commandsChanged->load()) {
        refresh_commands();
    } else if ((m_shell.panel_menu_state() != m_panelMenuState || m_windowLayout.tile_menu_state() != m_tileMenuState) && m_host.menus_changed) {
        // The View menu's check marks of the panels and tiles follow them
        m_host.menus_changed();
    }
    update_agent_badge();
    // The panels of the dock in front without content yet, also before the first frame
    m_shell.request_panels();
    // Without a window no host ticks the chrome: panels slide in all the same, so ui.screenshot shows them at rest
    if (m_options.host == "headless") {
        m_root->tick(now_ms);
    }
}

//=============================================================================================================

bool ApplicationFrame::trigger(const std::string& command)
{
    // The shell handles its chrome (palette, toasts, dialogs) and reports every command; the commands it starts that
    // compute on are kept for take_started_jobs()
    m_startedJobs.clear();
    m_triggering = true;
    m_triggerKnown = true;
    m_shell.trigger(command);
    m_triggering = false;
    return m_triggerKnown || m_shell.handles(command);
}

//=============================================================================================================

void ApplicationFrame::on_command(const std::string& command)
{
    if (command == "window.close") {
        if (request_close()) {
            close_window();
        }
        return;
    }
    if (command == "dialog.confirm.close") {
        m_closing = true;
        close_window();
        return;
    }
    if (command == "dialog.alternative.close") {
        // Save: the application's own way, or the session document and then close
        if (m_saveHandler) {
            m_saveHandler();
        } else if (const RegistryCommand* save = m_commands.find("app.save")) {
            run_command(*save, {}, [this](bool saved) {
                if (saved && !(m_unsavedHandler && !m_unsavedHandler().empty())) {
                    m_closing = true;
                    close_window();
                }
            });
        }
        return;
    }
    // The person's decisions on agents (EffectConsent): for this session or always, granted or revoked
    if (command == "dialog.confirm.grant" || command == "dialog.alternative.grant" || command == "dialog.confirm.revoke" || command == "dialog.alternative.revoke") {
        if (const RegistryCommand* consent = m_commands.find(command.ends_with(".grant") ? "app.grant_agents" : "app.revoke_agents")) {
            run_command(*consent, command.starts_with("dialog.alternative.") ? JSONObject{{"always", true}} : JSONObject{});
        }
        return;
    }
    if (command == "status.agent_grant") {
        // The badge "Agents may act": a click offers to make them observe
        on_command("app.revoke_agents");
        return;
    }
    if (command == "dock.close.command") {
        // The form of a command closed with its tab
        close_form();
        return;
    }
    if (m_windowLayout.handle_command(command) || command.starts_with("dock.") || command == "inspector.close") {
        return;
    }
    if (m_commandsChanged->load()) {
        // Whether a command applies may have changed since the last update, e.g. edit.redo after edit.undo
        refresh_commands();
    }
    const RegistryCommand* entry = m_commands.find(command);
    if (entry == nullptr) {
        m_triggerKnown = m_chromeHandler && m_chromeHandler(command);
        return;
    }
    if (!entry->enabled) {
        notify(entry->label + " is not available now", entry->description);
        return;
    }
    if (command == "app.about") {
        // The application's Help or About panel says what it is, its version and licence; shown, it stays. Without
        // one the frame shows its own.
        for (const char* panel : {"help", "about"}) {
            if (std::ranges::any_of(m_shell.rail_entries(), [panel](const RailEntry& rail) { return rail.id == panel; })) {
                if (!m_shell.panel_shown(panel)) {
                    m_shell.trigger(std::string("rail.") + panel);
                }
                return;
            }
        }
        show_about();
        return;
    }
    if (command == "app.grant_agents") {
        const ControlServer* server = m_endpoint->server();
        if (server != nullptr && server->agent_grant().refused) {
            notify("Agents may not act in MNE-CPP", "The administrator's policy or the consent switch refuses agents (agents.allowed); MNE Launcher's Settings change the switch.");
            return;
        }
        ConfirmationDialog dialog;
        dialog.id = "grant";
        dialog.title = "Allow agents to act in this session?";
        dialog.message = "Agents connected through mne_mcp may then run every command of " + title() +
            ", not only observe. You can revoke it at any time. \"Always\" lets them act in every new instance of " + title() +
            " as well, except for stimulation.";
        dialog.severity = StatusSeverity::Warning;
        dialog.confirm_label = "Allow for this session";
        dialog.alternative_label = "Always allow agents to act in " + title();
        m_shell.show_dialog(dialog);
        return;
    }
    if (command == "app.revoke_agents") {
        const ControlServer* server = m_endpoint->server();
        if (server != nullptr && server->agent_grant().remembered) {
            ConfirmationDialog dialog;
            dialog.id = "revoke";
            dialog.title = "Make agents observe only?";
            dialog.message = "Agents may act in every new instance of " + title() + " (remembered). Make them observe in this session only, or always.";
            dialog.severity = StatusSeverity::Info;
            dialog.confirm_label = "For this session";
            dialog.alternative_label = "Always";
            m_shell.show_dialog(dialog);
            return;
        }
    }
    if (command == "app.agents") {
        // The settings of agents: the toggle "Always allow agents to act" as it is now
        const ControlServer* server = m_endpoint->server();
        RegistryCommand shown = *entry;
        JSONObject remember = shown.params["properties"]["remember"].to_object(JSONObject());
        remember.insert("default", server != nullptr && server->agent_grant().remembered);
        JSONObject properties = shown.params["properties"].to_object(JSONObject());
        properties.insert("remember", remember);
        shown.params.insert("properties", properties);
        shown.params.insert("required", JSONArray{"remember"});
        ask_arguments(shown);
        return;
    }
    if (entry->needs_arguments()) {
        ask_arguments(*entry);
        return;
    }
    run_command(*entry, {});
}

//=============================================================================================================

void ApplicationFrame::run_command(const RegistryCommand& command, const JSONObject& params, std::function<void(bool succeeded)> after)
{
    if (m_commandGuard && !m_commandGuard(command.id, params)) {
        return;
    }
    const std::string id = command.id;
    const std::string label = command.label.empty() ? command.id : command.label;
    const bool observe = command.observe_only();
    const bool file = takes_a_file(command);
    const bool writes = std::ranges::find(command.effects, std::string("write_file")) != command.effects.end();
    // Started, not run: a command that computes long computes on in the background and its outcome comes at a later
    // update, the frame drawing meanwhile; the others end at once
    const std::optional<std::string> job = m_application.start(
        id, params, [this, alive = std::weak_ptr<bool>(m_alive), id, label, observe, file, writes, params, onComplete = std::move(after)](const CommandOutcome& outcome) {
            if (alive.expired()) {
                return;
            }
            if (onComplete) {
                onComplete(outcome.has_value());
            }
            if (!outcome) {
                // A command whose file is optional asks for one when it has none, e.g. the first app.save
                if (outcome.error().code == "invalid_params" && file && params.empty()) {
                    if (const RegistryCommand* again = m_commands.find(id)) {
                        ask_arguments(*again);
                    }
                    return;
                }
                const CommandError& error = outcome.error();
                notify(label + " failed", error.hint.empty() ? error.message : error.message + ". " + error.hint, StatusSeverity::Negative);
                return;
            }
            if (observe) {
                const std::string text = JSONDocument(outcome->is_object() ? outcome->to_object() : JSONObject{{"result", *outcome}}).to_json(JSONDocument::Compact);
                notify(label, text);
            } else if (writes && outcome->is_object() && outcome->to_object().contains("file")) {
                // What was written and where, so a save is never silent
                const std::string written = (*outcome)["summary"].to_std_string();
                notify(label, written.empty() ? std::format("Wrote {}", (*outcome)["file"].to_std_string()) : written, StatusSeverity::Positive);
            }
        });
    if (job && m_triggering) {
        m_startedJobs.push_back(*job);
    }
}

//=============================================================================================================

std::vector<std::string> ApplicationFrame::take_started_jobs()
{
    return std::exchange(m_startedJobs, {});
}

//=============================================================================================================

JSONArray ApplicationFrame::wait_for_jobs(const std::vector<std::string>& jobs, std::chrono::milliseconds timeout)
{
    const auto until = std::chrono::steady_clock::now() + timeout;
    JSONArray states;
    for (const std::string& job : jobs) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now());
        if (const std::optional<JobStatus> status = m_application.wait_job(job, std::max(left, std::chrono::milliseconds(0)))) {
            states.append(status->to_json());
        }
    }
    return states;
}

//=============================================================================================================

void ApplicationFrame::ask_arguments(const RegistryCommand& command)
{
    if (const std::string chosen = chosen_parameter(command); !chosen.empty()) {
        // The host's file or folder dialog where it has one; otherwise the generated form with a text field
        FileDialogRequest request;
        const bool writes = std::ranges::find(command.effects, "write_file") != command.effects.end();
        request.kind = chosen == "folder" ? FileDialogRequest::Kind::Folder : (writes ? FileDialogRequest::Kind::Save : FileDialogRequest::Kind::Open);
        request.title = command.label;
        if (chosen == "file") {
            request.filters = file_filters(command);
        }
        // ui_hints "file_many": several files may be chosen, the first as "file", the others as "files"
        request.many = request.kind == FileDialogRequest::Kind::Open && command.ui_hints["file_many"].to_bool(false);
        RenderSurface* host = m_root->surface();
        const bool shown = host != nullptr && host->show_file_dialog(request, [this, id = command.id, chosen](const std::vector<std::string>& paths) {
            if (!paths.empty()) {
                JSONObject params{{chosen, paths.front()}};
                if (paths.size() > 1) {
                    params.insert("files", JSONArray::from_string_list(std::vector<std::string>(paths.begin() + 1, paths.end())));
                }
                post([this, id, params]() {
                    if (const RegistryCommand* selectedCommand = m_commands.find(id)) {
                        run_command(*selectedCommand, params);
                    }
                });
            }
        });
        if (shown) {
            return;
        }
    }
    // The command's parameters as a generated form in the side panel, with a button that runs it
    close_form();
    m_formCommand = command.id;
    ++m_formSerial;
    m_form = std::make_unique<SettingsForm>();
    std::vector<ControlDescription> controls = CommandModel::argument_controls(command);
    ControlDescription run;
    run.id = kRunControl;
    run.kind = ControlDescription::Kind::Command;
    run.label = command.label.empty() ? command.id : command.label;
    controls.push_back(run);
    add_controls(*m_form, controls);
    m_form->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        if (key != kRunControl) {
            return;
        }
        // The form goes once the command ran, so the command runs after its listener returned
        post([this, id = m_formCommand, serial = m_formSerial]() {
            const RegistryCommand* target = m_commands.find(id);
            if (target == nullptr || m_form == nullptr || serial != m_formSerial) {
                return;
            }
            const JSONObject params = CommandModel::arguments_of(*target, m_form->values());
            if (!m_application.computes(id)) {
                close_form();
                run_command(*target, params);
                return;
            }
            // A command that computes in the background: its form stays with the button busy until the result is
            // committed, then goes; after an error the button runs it again
            const std::string label = m_form->field(kRunControl) != nullptr ? m_form->field(kRunControl)->label : id;
            m_form->set_enabled(kRunControl, false);
            m_form->set_label(kRunControl, "Running\xE2\x80\xA6");
            run_command(*target, params, [this, serial, label](bool succeeded) {
                if (m_form == nullptr || serial != m_formSerial) {
                    return;
                }
                if (succeeded) {
                    close_form();
                    return;
                }
                m_form->set_label(kRunControl, label);
                m_form->set_enabled(kRunControl, true);
            });
        });
    });
    m_formView = std::make_unique<FormView>(*m_form, form_theme(m_theme));
    m_formView->set_text_metrics(m_metrics.get());
    // A panel of its own in the dock, beside the step's: closed with its tab, its Cancel or when it ran
    m_shell.set_panel("command", run.label, m_formView.get(), Icon::Command);
    m_shell.show_panel("command");
}

//=============================================================================================================

void ApplicationFrame::close_form()
{
    if (!m_form) {
        return;
    }
    m_shell.remove_panel("command");
    m_formView.reset();
    m_form.reset();
    m_formCommand.clear();
}

//=============================================================================================================

void ApplicationFrame::close_window()
{
    if (m_host.close) {
        m_host.close();
    } else {
        // Without a host the frame belongs to the headless runner, which ends
        m_application.request_quit();
    }
}

//=============================================================================================================

std::vector<MenuItemDescription> ApplicationFrame::menus() const
{
    std::vector<MenuItemDescription> menus = m_commands.menus();
    m_shell.mark_panel_menu_items(menus);
    m_panelMenuState = m_shell.panel_menu_state();
    m_windowLayout.add_tile_menu(menus);
    m_tileMenuState = m_windowLayout.tile_menu_state();
    return menus;
}

//=============================================================================================================

std::vector<PaletteEntry> ApplicationFrame::palette_entries() const
{
    return m_commands.palette_entries();
}

//=============================================================================================================

bool ApplicationFrame::request_close()
{
    std::vector<InspectorRow> unsaved = m_unsavedHandler ? m_unsavedHandler() : std::vector<InspectorRow>{};
    const bool dirty = m_application.session().dirty();
    if (m_closing || (!dirty && unsaved.empty())) {
        return true;
    }
    ConfirmationDialog dialog;
    dialog.id = "close";
    dialog.title = std::format("Quit {} without saving?", title());
    if (unsaved.empty()) {
        dialog.message = "The session (the open files, what was done with them and the layout) has changes that are not saved. Save keeps them in a "
                         "session file.";
    } else {
        dialog.message = "This work is not saved and is lost when you quit. Save\xE2\x80\xA6 shows where to save it.";
        if (dirty && unsaved.size() < 5) {
            unsaved.push_back(InspectorRow{.label = "Session", .value = "changed", .severity = StatusSeverity::Neutral, .mono = false, .level = -1.0});
        }
    }
    dialog.details = std::move(unsaved);
    dialog.severity = StatusSeverity::Warning;
    dialog.confirm_label = "Quit without saving";
    dialog.alternative_label = "Save\xE2\x80\xA6";
    dialog.destructive = true;
    m_shell.show_dialog(dialog);
    return false;
}

//=============================================================================================================

const Theme& ApplicationFrame::theme() const
{
    return m_theme;
}

//=============================================================================================================

void ApplicationFrame::set_dark(bool dark)
{
    if (dark == m_theme.is_dark) {
        return;
    }
    const ThemeAccent accent = m_application.description().accent;
    m_theme = dark ? Theme::dark(accent) : Theme::light(accent);
    m_shell.set_theme(m_theme);
    if (m_formView) {
        m_formView->set_theme(form_theme(m_theme));
    }
    if (m_aboutView) {
        m_aboutView->set_theme(form_theme(m_theme));
    }
    if (m_themeListener) {
        m_themeListener(m_theme);
    }
}

//=============================================================================================================

JSONObject ApplicationFrame::inspect()
{
    JSONArray tiles;
    for (const std::string& id : m_workspace.layout().tiles()) {
        if (const WorkbenchTile* tile = m_workspace.tile(id)) {
            tiles.append(JSONObject{{"id", id}, {"title", tile->title}, {"view_kind", tile->view_kind}});
        }
    }
    JSONArray toasts;
    for (const std::string& toast : m_shell.toasts()) {
        toasts.append(toast);
    }
    JSONArray toastTitles;
    for (const std::string& title : m_shell.toast_titles()) {
        toastTitles.append(title);
    }
    const ConfirmationDialog* dialog = m_shell.dialog();
    const ControlServer* server = m_endpoint->server();
    const ApplicationSession& session = m_application.session();
    JSONObject inspected{{"application", m_application.description().program},
                         {"title", title()},
                         {"host", m_options.host},
                         {"theme", std::string(m_theme.is_dark ? "dark" : "light")},
                         {"tiles", tiles},
                         {"focused", m_workspace.layout().focused_tile()},
                         {"palette_open", m_shell.palette().is_open()},
                         {"menu_open", m_root->menu_open()},
                         {"dialog", dialog ? JSONValue(dialog_json(*dialog)) : JSONValue(nullptr)},
                         {"form", m_formCommand},
                         {"toasts", toasts},
                         {"toast_titles", toastTitles},
                         {"session", JSONObject{{"file", utf8_from_path(session.file())}, {"dirty", session.dirty()}}},
                         {"history", m_application.history().to_json()},
                         {"control", JSONObject{{"open", server != nullptr}, {"agents_may_act", server != nullptr && server->agents_may_act()}, {"grant", server != nullptr ? JSONValue(server->agent_grant().to_json()) : JSONValue(nullptr)}, {"badge", agent_badge()}}}};
    if (m_inspectHandler) {
        inspected.insert("state", m_inspectHandler());
    }
    return inspected;
}

//=============================================================================================================

std::optional<Image> ApplicationFrame::screenshot(const std::string& tile, int width, int height, double ratio)
{
    if (m_settleHandler) {
        m_settleHandler();
    }
    const RenderSurfaceSize host = m_hostSize;
    std::optional<Image> image = render_window_image(*m_root, m_workspace, *m_metrics, host, tile, width, height, ratio);
    m_hostSize = host;
    return image;
}

//=============================================================================================================

void ApplicationFrame::post(std::function<void()> task)
{
    m_application.post(std::move(task));
}

//=============================================================================================================

bool ApplicationFrame::last_frame_unchanged() const
{
    return m_root->unchanged();
}
