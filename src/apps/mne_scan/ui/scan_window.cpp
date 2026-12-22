//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_window.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanWindow: the connection to the service, the workflow, the commands and the chrome.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_window.h"

#include "scan_modality_views.h"
#include "scan_panels.h"
#include "scan_signal_views.h"
#include "scan_window_private.h"
#include <digitize_scene.h>
#include <digitize_session.h>
#include <digitize_views.h>
#include <mne/viz/app/window_endpoint.h>
#include <mne/viz/workbench/panel_dock.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <format>
#include <fstream>
#include <map>
#include <ranges>
#include <string_view>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

namespace
{

/** The manual of MNE Scan, which Help › MNE Scan Help opens. */
constexpr std::string_view kManual = "https://mne-cpp.github.io/docs/manual/scan";

/** The cycle through the views: Control-Tab on macOS, where Command-Tab switches applications, Ctrl+Tab elsewhere. */
#if defined(__APPLE__)
constexpr std::string_view kNextView = "Meta+Tab";
constexpr std::string_view kPreviousView = "Meta+Shift+Tab";
#else
constexpr std::string_view kNextView = "Ctrl+Tab";
constexpr std::string_view kPreviousView = "Ctrl+Shift+Tab";
#endif

} // namespace

//=============================================================================================================
// ScanWindow: construction and the frame loop
//=============================================================================================================

ScanWindow::ScanWindow(Options options)
: m_options(std::move(options))
, m_theme(m_options.dark ? Theme::dark() : Theme::light())
, m_workspace(m_theme)
, m_shell(m_workspace, m_theme)
, m_windowLayout(m_shell, user_settings_dir() / "mne_scan" / "layout.json")
, m_link(m_options.service)
{
    if (m_options.resources.empty()) {
        m_options.resources = resource_path("mne_scan");
    }
    if (m_options.sample_data.empty()) {
        m_options.sample_data = resource_path("data/MNE-sample-data");
    }
    m_metrics = std::make_unique<FontTextMetrics>(FontLibrary::shared());
    WorkbenchRoot::Callbacks root;
    root.menus = [this]() {
        return menus();
    };
    root.trigger = [this](const std::string& command) {
        trigger(command);
    };
    root.resized = [this](const RenderSurfaceSize& size) {
        m_hostSize = size;
    };
    m_root = std::make_unique<WorkbenchRoot>(m_shell, std::move(root));
    m_root->set_drawn_menus(m_options.drawn_menus);
    m_root->set_text_metrics(m_metrics.get());

    // The square "Sc" artwork of MNE Scan is the logo in the top bar
    if (auto logo = RasterImage::load_png(m_options.resources / "images" / "mne_scan_logo_128.png")) {
        auto image = std::make_shared<Image>(Image::transparent(logo->width(), logo->height()));
        for (int y = 0; y < logo->height(); ++y) {
            for (int x = 0; x < logo->width(); ++x) {
                const RGB c = logo->pixel(x, y);
                image->set_pixel(x, y, Color{c.r, c.g, c.b, 255});
            }
        }
        m_logo = image;
        m_shell.set_brand_image(m_logo);
    }

    m_devicePanel = std::make_unique<ScanListPanel>(m_theme, "devices", "Filter devices");
    m_devicePanel->set_handler([this](const std::string& id) { select_preset(id); });
    m_pipelinePanel = std::make_unique<ScanListPanel>(m_theme, "pipeline", std::string());
    m_pipelinePanel->set_empty_text("Load a setup to see its pipeline");
    m_pipelinePanel->set_handler([this](const std::string& id) {
        m_shell.set_inspector(id, {}, true);
        update_inspector();
    });
    m_eventPanel = std::make_unique<ScanListPanel>(m_theme, "events", "Filter events");
    m_eventPanel->set_empty_text("No events yet");
    m_aboutPanel = std::make_unique<ScanAboutPanel>(m_theme, m_logo, m_options.version);
    if (std::ifstream in(m_options.resources / "contributors.json"); in) {
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        m_aboutPanel->set_contributors(JSONDocument::from_json(text).object());
    }

    // Settings and notes are generated forms like every panel
    m_settingsForm = std::make_unique<SettingsForm>();
    {
        ControlDescription theme;
        theme.id = "theme";
        theme.kind = ControlDescription::Kind::Choice;
        theme.label = "Theme";
        theme.group = "Display";
        theme.choices = {SettingChoice{"light", "Light"}, SettingChoice{"dark", "Dark"}};
        theme.value = std::string(m_theme.is_dark ? "dark" : "light");
        ControlDescription line;
        line.id = "line";
        line.kind = ControlDescription::Kind::Choice;
        line.label = "Line frequency";
        line.group = "Signal quality";
        line.choices = {SettingChoice{"50", "50 Hz"}, SettingChoice{"60", "60 Hz"}};
        line.value = std::string("50");
        ControlDescription limit;
        limit.id = "hpi_limit";
        limit.kind = ControlDescription::Kind::Double;
        limit.label = "Head movement limit";
        limit.group = "Signal quality";
        limit.value = 5.0;
        limit.minimum = 1.0;
        limit.maximum = 20.0;
        limit.step = 0.5;
        limit.decimals = 1;
        limit.unit = "mm";
        ControlDescription agents;
        agents.id = "agents_always";
        agents.kind = ControlDescription::Kind::Bool;
        agents.label = "Always allow agents to act in MNE Scan";
        agents.group = "Agents";
        agents.description = "Every new acquisition service lets agents act without asking, except for stimulation, which needs the grant of the session; "
                             "off asks again (D67)";
        agents.value = false;
        ControlDescription recording;
        recording.id = "recording_format";
        recording.kind = ControlDescription::Kind::Choice;
        recording.label = "Recording format";
        recording.group = "Recording";
        recording.description = "FIFF writes the graph output. BIDS records all source inputs continuously at native rates, MEG as FIFF and fNIRS as SNIRF.";
        recording.choices = {SettingChoice{"fiff", "FIFF (graph)"}, SettingChoice{"bids", "BIDS (EEG: FIFF)"}, SettingChoice{"bids-brainvision", "BIDS (EEG: BrainVision)"}};
        recording.value = std::string("fiff");
        const std::array<ControlDescription, 5> settings = {theme, line, limit, recording, agents};
        add_controls(*m_settingsForm, settings);
        // What agents may do is the operator's decision: the window's control endpoint refuses these fields to agents
        // (D67); the recording folder and the limits a stimulation protocol is confirmed with
        SettingField folder;
        folder.key = "recording_folder";
        folder.kind = SettingField::Kind::Directory;
        folder.label = "Recording folder";
        folder.group = "Recording by agents";
        folder.tooltip = "Agents record only below this folder, never over an existing file";
        folder.default_value = std::string();
        folder.commit = SettingField::Commit::WhenFinished;
        m_settingsForm->add(folder);
        const auto add_limit = [this](const char* key, const char* label, double value, double minimum, double maximum, const char* unit, const char* tooltip) {
            SettingField field;
            field.key = key;
            field.kind = SettingField::Kind::Double;
            field.label = label;
            field.group = "Stimulation limits";
            field.tooltip = tooltip;
            field.default_value = value;
            field.minimum = minimum;
            field.maximum = maximum;
            field.step = minimum;
            field.decimals = 1;
            field.unit = unit;
            field.commit = SettingField::Commit::WhenFinished;
            m_settingsForm->add(field);
        };
        add_limit("stim_max_rate", "Maximum rate", 10.0, 0.1, 1000.0, " Hz", "The most stimuli per second a confirmed protocol may run at");
        add_limit("stim_max_duration", "Total duration", 60.0, 1.0, 3600.0, " s", "The maximum total duration: the most seconds of stimulation of a confirmed protocol, over all its runs");
        add_limit("stim_max_intensity", "Maximum intensity", 2.0, 0.1, 1000.0, "", "The highest intensity of a stimulus, in the unit of the protocol (e.g. mA)");
        for (const char* key : {"agents_always", "recording_folder", "stim_max_rate", "stim_max_duration", "stim_max_intensity"}) {
            SettingField field = *m_settingsForm->field(key);
            field.consent = true;
            m_settingsForm->add(field);
        }
    }
    m_settingsForm->add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (!value) {
            return;
        }
        if (key == "theme") {
            set_dark(std::get<std::string>(*value) == "dark");
        } else if (key == "line") {
            for (auto& [id, view] : m_views) {
                if (auto* spectrum = dynamic_cast<ScanSpectrumView*>(view.get())) {
                    spectrum->set_line_frequency(std::stod(std::get<std::string>(*value)));
                }
            }
        } else if (key == "agents_always") {
            // The operator's remembered grant: a person's decision through the window, never a command of agents
            if (const bool always = std::get<bool>(*value); always != m_agentsRemembered) {
                call("control.remember", JSONObject{{"always", always}}, [this, always](const JSONValue&) { m_agentsRemembered = always; });
            }
        } else if (key == "recording_format") {
            m_recordingFormat = std::get<std::string>(*value);
        } else if (key == "recording_folder") {
            // The operator's recording folder, below which agents record
            const std::string folder = std::get<std::string>(*value);
            if (!folder.empty() && folder != m_recordingFolder) {
                call("recording.folder.set", JSONObject{{"folder", folder}}, [this, folder](const JSONValue&) { m_recordingFolder = folder; });
            }
        } else if (key == "hpi_limit") {
            for (auto& [id, view] : m_views) {
                if (auto* hpi = dynamic_cast<ScanHeadPositionView*>(view.get())) {
                    hpi->set_limit(std::get<double>(*value));
                }
            }
        }
    });
    m_settingsView = std::make_unique<FormView>(*m_settingsForm, scan_panel_theme(m_theme, true));
    m_notesForm = std::make_unique<SettingsForm>();
    m_notesForm->add_text("note", "Note", "", "Add a note");
    m_notesForm->add_action("add_note", "Add note to the recording", "Add a note");
    m_notesForm->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        if (key == "add_note") {
            const std::string text = m_notesForm->get<std::string>("note");
            if (!text.empty()) {
                call("marker.add", JSONObject{{"label", text}, {"code", 0}});
                m_notesForm->set_value("note", std::string());
            }
        }
    });
    m_notesView = std::make_unique<FormView>(*m_notesForm, scan_panel_theme(m_theme, true));

    WorkbenchShell::Callbacks callbacks;
    callbacks.command = [this](const std::string& command) {
        on_command(command);
    };
    m_shell.set_callbacks(callbacks);
    TileWorkspace::Callbacks tiles = m_workspace.callbacks();
    tiles.view_kind_changed = [this](const std::string& tile, int kind) {
        on_view_kind(tile, kind);
    };
    tiles.quick_control = [this](const std::string& tile, const std::string& control, QuickControlAction action, int value) {
        on_quick_control(tile, control, action, value);
    };
    tiles.layout_changed = [this]() {
        m_layoutChangedAt = m_now;
    };
    tiles.tile_closed = [this](const std::string& tile) {
        m_tileKinds.erase(tile);
        m_layoutChangedAt = m_now;
    };
    m_workspace.set_callbacks(tiles);
    m_workspace.set_empty_text("No views open", "Add a view from the palette (Ctrl+K) or choose a layout in the View menu.");

    m_shell.set_identity("MNE Scan", "", "");
    // The tools of the traces that read them; Scan edits nothing in a recording, so neither Annotate nor Event, and a
    // span has nothing to do. M stays the marker key: Measure is chosen in the palette and has no key here
    std::vector<ToolDescription> tools = trace_tool_descriptions(false, false, false);
    for (ToolDescription& tool : tools) {
        if (tool.key == U'M') {
            tool.key = 0;
        }
    }
    m_shell.tools().set_tools(std::move(tools));
    add_trace_tool_options(m_shell.tools(), TraceSpanActions{false, false, false, false});
    m_shell.set_rail({RailEntry{"sources", Icon::Plug, "Sources", 0, false}, RailEntry{"pipeline", Icon::Pipeline, "Pipeline", 0, false},
                      RailEntry{"events", Icon::Flag, "Events", 0, false}, RailEntry{"notes", Icon::Notes, "Notes", 0, false},
                      RailEntry{"help", Icon::Help, "Help", 0, true},
                      RailEntry{"settings", Icon::Sliders, "Settings", 0, true}});
    m_recent = scan_read_recent_setups();
    // View › Panels follows the panels of the dock
    m_panelsListener = m_shell.subscribe_panels([this]() { update_palette_and_menus(); });
    build_window_commands();
    update_palette_and_menus();
    update_chrome();
}

//=============================================================================================================

ScanWindow::~ScanWindow()
{
    if (m_endpoint) {
        m_endpoint->close();
    }
    if (m_linkState == ScanServiceLink::State::Connected && m_layoutChangedAt >= 0) {
        save_workspace();
    }
    m_shell.unsubscribe_panels(m_panelsListener);
    m_shell.set_side_panel({}, nullptr, false);
    m_shell.clear_panels();
    m_shell.set_inspector({}, {}, false);
    clear_tiles();
    m_root.reset();
}

//=============================================================================================================

void ScanWindow::set_host(ApplicationHostHooks hooks)
{
    m_host = std::move(hooks);
}

//=============================================================================================================

RenderSurfaceClient& ScanWindow::root()
{
    return *m_root;
}

//=============================================================================================================

Point ScanWindow::shell_origin() const
{
    return m_root->shell_origin();
}

//=============================================================================================================

WorkbenchShell& ScanWindow::shell()
{
    return m_shell;
}

//=============================================================================================================

TileWorkspace& ScanWindow::workspace()
{
    return m_workspace;
}

//=============================================================================================================

WindowLayout& ScanWindow::window_layout()
{
    return m_windowLayout;
}

//=============================================================================================================

ScanServiceLink& ScanWindow::link()
{
    return m_link;
}

//=============================================================================================================

const ScanCommandModel& ScanWindow::commands() const
{
    return m_commands;
}

//=============================================================================================================

viz::SettingsForm& ScanWindow::settings_form()
{
    return *m_settingsForm;
}

//=============================================================================================================

std::optional<std::uint32_t> ScanWindow::command_effects(const std::string& command) const
{
    const RegistryCommand* entry = m_commands.find(command);
    if (entry == nullptr) {
        return std::nullopt;
    }
    std::uint32_t effects = 0;
    for (std::uint32_t bit = 1; bit <= EffectConsent; bit <<= 1U) {
        const std::vector<std::string> names = effect_names(bit);
        if (!names.empty() && std::ranges::find(entry->effects, names.front()) != entry->effects.end()) {
            effects |= bit;
        }
    }
    return effects;
}

//=============================================================================================================

void ScanWindow::sync_endpoint_grant(const JSONObject& grant)
{
    ControlServer* server = m_endpoint ? m_endpoint->server() : nullptr;
    if (server == nullptr || !grant.contains("remembered")) {
        return;
    }
    const AgentGrant now = server->agent_grant();
    if (const bool remembered = grant["remembered"].to_bool(false); remembered != now.remembered) {
        static_cast<void>(server->set_remembered(remembered));
    }
    const std::string session(grant["session"].to_string("none"));
    if (session == "granted" && now.session != SessionGrant::Granted) {
        server->grant_agents(true);
    } else if (session == "revoked" && now.session != SessionGrant::Revoked) {
        server->grant_agents(false);
    }
}

//=============================================================================================================

bool ScanWindow::last_frame_unchanged() const
{
    return m_root->unchanged();
}

//=============================================================================================================

std::string ScanWindow::title() const
{
    return "MNE Scan";
}

//=============================================================================================================

std::vector<std::string> ScanWindow::frame_kinds() const
{
    return {"unchanged", "live data (Record)", "other"};
}

//=============================================================================================================

std::string ScanWindow::frame_kind() const
{
    if (last_frame_unchanged()) {
        return "unchanged";
    }
    if (m_step == "record" && m_status["state"].to_string() == "running") {
        return "live data (Record)";
    }
    return "other";
}

//=============================================================================================================

WindowEndpoint* ScanWindow::endpoint()
{
    return m_endpoint.get();
}

//=============================================================================================================

void ScanWindow::start()
{
    m_link.start();
    m_linkState = ScanServiceLink::State::Connecting;
    if (m_options.control && !m_endpoint) {
        m_endpoint = std::make_unique<WindowEndpoint>(*this, kEndpointApplication);
        // Agents may do through the window what the service lets them: the grant remembered for MNE Scan
        m_endpoint->set_grant_program("mne_scan");
        if (auto opened = m_endpoint->open(m_options.version); !opened) {
            ToastMessage toast;
            toast.id = "endpoint";
            toast.title = "No control endpoint";
            toast.message = opened.error().message;
            toast.severity = StatusSeverity::Warning;
            m_shell.show_toast(toast);
            m_endpoint.reset();
        }
    }
    update_chrome();
}

//=============================================================================================================

void ScanWindow::post(std::function<void()> task)
{
    const std::lock_guard lock(m_postMutex);
    m_posted.push_back(std::move(task));
}

//=============================================================================================================

void ScanWindow::update(std::int64_t now_ms)
{
    m_now = now_ms;
    // The panels of the dock in front without content yet, also before the first frame
    m_shell.request_panels();
    std::deque<std::function<void()>> posted;
    {
        const std::lock_guard lock(m_postMutex);
        posted.swap(m_posted);
    }
    for (const std::function<void()>& task : posted) {
        task();
    }
    if (!m_retiredForms.empty()) {
        // The inspector lets go of replaced forms before they are destroyed
        update_inspector();
        m_retiredForms.clear();
    }

    const ScanServiceLink::State state = m_link.state();
    if (state != m_linkState) {
        m_linkState = state;
        if (state == ScanServiceLink::State::Connected) {
            on_connected();
        } else if (state == ScanServiceLink::State::Failed) {
            ToastMessage toast;
            toast.id = "service";
            toast.title = "Acquisition service unavailable";
            toast.message = m_link.error();
            toast.severity = StatusSeverity::Negative;
            toast.action_label = "Retry";
            toast.duration_ms = 0;
            m_shell.show_toast(toast);
        }
        update_chrome();
    }
    if ((m_shell.panel_menu_state() != m_panelMenuState || m_windowLayout.tile_menu_state() != m_tileMenuState) && m_host.menus_changed) {
        // The View menu's check marks of the panels and tiles follow them
        m_host.menus_changed();
    }
    m_link.drain([this](const ScanServiceLink::Notification& notification) { on_notification(notification); });
    if (m_registryDirty && m_now - m_registryRequested > 300) {
        refresh_registry();
    }
    if (m_linkState != ScanServiceLink::State::Connected) {
        return;
    }
    // Live streams: read the rings every frame, redraw the views at most 20 times a second
    bool arrived = false;
    for (auto& [node, stream] : m_streams) {
        arrived = stream->pull() > 0 || arrived;
    }
    if (arrived) {
        refresh_live_views(now_ms);
    }
    fetch_results(now_ms);
    refresh_digitization(now_ms);
    // The recording clock runs between two status notifications
    if (m_shell.recording() == RecordingState::Recording) {
        const double elapsed = m_status["recording"]["elapsed"].to_double(0.0) * 1000.0 + static_cast<double>(now_ms - m_statusAt);
        m_shell.set_recording(RecordingState::Recording, static_cast<std::int64_t>(elapsed), m_recordedFile);
    }
    if (m_layoutChangedAt >= 0 && now_ms - m_layoutChangedAt > 1500) {
        m_layoutChangedAt = -1;
        save_workspace();
    }
}

//=============================================================================================================
// Connection and service state
//=============================================================================================================

void ScanWindow::call(const std::string& method, JSONObject params, std::function<void(const JSONValue&)> done, bool quiet)
{
    // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): the link owns the callback until it ran
    m_link.call(method, std::move(params), [this, method, onSuccess = std::move(done), quiet](const CommandOutcome& outcome) {
        if (!outcome) {
            if (!quiet) {
                show_error(std::format("{} failed", method), outcome.error());
            }
            return;
        }
        if (onSuccess) {
            onSuccess(*outcome);
        }
    });
}

//=============================================================================================================

void ScanWindow::show_error(const std::string& title, const CommandError& error)
{
    ToastMessage toast;
    toast.id = "error";
    toast.title = title;
    toast.message = error.hint.empty() ? error.message : error.message + ". " + error.hint;
    toast.severity = StatusSeverity::Negative;
    toast.duration_ms = 8000;
    m_shell.show_toast(toast);
}

//=============================================================================================================

void ScanWindow::on_connected()
{
    if (!m_options.project.empty()) {
        load_setup(std::filesystem::absolute(m_options.project).string());
        m_options.project.clear();
    }
    refresh_registry();
    refresh_presets();
    call("observe.status", {}, [this](const JSONValue& status) { apply_status(status.to_object()); });
    call("setup.get", {}, [this](const JSONValue& setup) { apply_setup(setup.to_object()); }, true);
    call("observe.events", JSONObject{{"after", 0}, {"limit", 200}}, [this](const JSONValue& result) {
        for (const JSONValue& event : result["events"].to_array()) {
            apply_event(event.to_object());
        }
    });
}

//=============================================================================================================

void ScanWindow::refresh_registry()
{
    m_registryDirty = false;
    m_registryRequested = m_now;
    call("control.registry", {}, [this](const JSONValue& registry) {
        m_commands.set_registry(registry.to_object());
        update_palette_and_menus();
        // Registry changes (a device opened, a setup loaded) regenerate the panels
        show_device_panels();
        update_inspector();
    });
}

//=============================================================================================================

void ScanWindow::refresh_presets()
{
    call("preset.list", {}, [this](const JSONValue& result) {
        m_presets = result["presets"].to_array();
        std::vector<ScanListRow> rows;
        rows.reserve(m_presets.size());
        for (const JSONValue& preset : m_presets) {
            ScanListRow row;
            row.id = std::string(preset["id"].to_string());
            row.title = std::string(preset["name"].to_string());
            const std::string modality(preset["modality"].to_string());
            const std::string scheme(preset["scheme"].to_string());
            const bool hardware = preset["hardware"].to_bool(false);
            row.group = !hardware ? "Streams, files and simulators" : (modality.find("meg") == 0 ? "MEG" : "Amplifiers");
            row.icon = !hardware ? (scheme == "fiff" ? Icon::Play : (scheme == "lsl" ? Icon::Activity : (scheme == "blochsim" ? Icon::Magnet : (scheme.empty() ? Icon::Image : Icon::Sparkle))))
                                 : (modality.find("meg") == 0 ? Icon::Head : Icon::Plug);
            // A setup preset opens no device: its setup's source reads the data (e.g. a folder watch)
            row.detail = scheme.empty() ? std::format("setup  \xC2\xB7  {}", modality) : std::format("{}://  \xC2\xB7  {}", scheme, modality);
            row.selected = row.id == m_selectedPreset;
            rows.push_back(std::move(row));
        }
        std::ranges::stable_sort(rows, {}, [](const ScanListRow& row) { return row.group == "Amplifiers" ? 0 : (row.group == "MEG" ? 1 : 2); });
        m_devicePanel->set_rows(std::move(rows));
        update_welcome();
    });
}

//=============================================================================================================

void ScanWindow::on_notification(const ScanServiceLink::Notification& notification)
{
    if (notification.method == "observe.status") {
        apply_status(notification.params);
    } else if (notification.method == "events.appended") {
        apply_event(notification.params);
    } else if (notification.method == "registry.changed") {
        m_registryDirty = true;
    } else if (notification.method == "control.access") {
        m_agentsMayAct = notification.params["agents_may_act"].to_bool(m_agentsMayAct);
        m_agentsRemembered = notification.params["remembered"].to_bool(m_agentsRemembered);
        m_settingsForm->set_value("agents_always", m_agentsRemembered);
        sync_endpoint_grant(notification.params);
        update_health();
    }
}

//=============================================================================================================

void ScanWindow::apply_status(const JSONObject& status)
{
    const std::string previousState = m_serviceState;
    const std::string previousSetup = m_setupName;
    const std::string previousRecording(m_status["recording"]["state"].to_string("idle"));
    m_status = status;
    m_statusAt = m_now;
    m_serviceState = std::string(status["state"].to_string("idle"));
    m_setupName = std::string(status["setup"].to_string());
    m_agentsMayAct = status["agents_may_act"].to_bool(false);
    m_agentsRemembered = status["agent_grant"]["remembered"].to_bool(false);
    m_settingsForm->set_value("agents_always", m_agentsRemembered);
    sync_endpoint_grant(status["agent_grant"].to_object(JSONObject()));
    if (m_agentsMayAct && m_grantText.empty()) {
        // Allowed when the service started: the grant the operator remembered for MNE Scan
        m_grantText = m_agentsRemembered ? "Agents may act (always allowed in MNE Scan, no stimulation)" : "Agents may act";
    } else if (!m_agentsMayAct) {
        m_grantText.clear();
    }
    const std::string project(status["project"].to_string());
    if (!project.empty()) {
        m_setupFile = project;
    }
    if (m_setupName != previousSetup) {
        call("setup.get", {}, [this](const JSONValue& setup) { apply_setup(setup.to_object()); }, true);
    }
    if (m_serviceState == "running" && previousState != "running") {
        // Display rings exist once the setup is compiled; attach when the acquisition starts
        attach_streams();
    }
    const std::string recording(status["recording"]["state"].to_string("idle"));
    if (recording == "recording") {
        m_recordedFile = std::filesystem::path(std::string(status["recording"]["file"].to_string())).filename().string();
        m_shell.set_recording(RecordingState::Recording, static_cast<std::int64_t>(status["recording"]["elapsed"].to_double(0.0) * 1000.0), m_recordedFile);
    } else if (recording == "paused") {
        m_shell.set_recording(RecordingState::Paused, static_cast<std::int64_t>(status["recording"]["elapsed"].to_double(0.0) * 1000.0), m_recordedFile);
    } else {
        m_shell.set_recording(RecordingState::Idle);
        if (previousRecording == "recording" || previousRecording == "paused") {
            if (m_closeAfterStop && m_host.close) {
                m_host.close();
            }
        }
    }
    if (recording != previousRecording && (m_step == "record" || m_step == "review")) {
        // The Recording section of the inspector says what the banner and the Record control say
        update_inspector();
    }
    update_agent_banners();
    update_chrome();
}

//=============================================================================================================

void ScanWindow::apply_event(const JSONObject& event)
{
    const auto sequence = event["sequence"].to_integer(0);
    if (sequence <= m_lastEvent) {
        return;
    }
    m_lastEvent = sequence;
    m_events.push_back(event);
    while (m_events.size() > 500) {
        m_events.pop_front();
    }
    const std::string kind(event["kind"].to_string());
    if (kind == "parameter") {
        // A parameter changed, by this window, another client or an agent: the generated control follows
        const std::string id = std::format("pipeline/{}/{}", event["data"]["node"].to_string(), event["data"]["parameter"].to_string());
        apply_live_value(id, event["data"]["value"]);
    } else if (kind == "change") {
        const JSONObject& client = event["data"]["client"].to_object();
        const std::string method(event["data"]["method"].to_string());
        if (method.starts_with("devices/") && event["data"]["params"].to_object().contains("value")) {
            apply_live_value(method, event["data"]["params"]["value"]);
        }
        if (client["kind"].to_string() == "agent") {
            // Every change an agent makes is visible (D40)
            ToastMessage toast;
            toast.id = std::format("agent-{}", sequence);
            toast.title = std::format("Agent '{}' acted", client["name"].to_string());
            toast.message = std::string(event["text"].to_string());
            toast.severity = StatusSeverity::Info;
            m_shell.show_toast(toast);
        }
    } else if (kind == "alert") {
        const std::string severity(event["severity"].to_string());
        if (severity == "high" || severity == "medium") {
            ToastMessage toast;
            toast.id = std::format("alert-{}", sequence);
            toast.title = severity == "high" ? "Alarm" : "Attention";
            toast.message = std::string(event["text"].to_string());
            toast.severity = severity == "high" ? StatusSeverity::AlarmHigh : StatusSeverity::AlarmMedium;
            toast.action_label = "Alerts";
            m_shell.show_toast(toast);
        }
        update_alerts();
    } else if (kind == "recording" && event["text"].to_string().starts_with("Recording stopped")) {
        const std::string file(event["data"]["file"].to_string());
        if (!file.empty()) {
            m_reviewFile = file;
        }
    } else if (kind == "session" || kind == "device") {
        update_chrome();
    } else if (kind == "trigger") {
        apply_trigger(event);
    }
    update_strip();
    update_event_panel();
}

//=============================================================================================================

std::deque<JSONObject>::const_iterator ScanWindow::run_events() const
{
    // The events of the current run: those after its "Acquisition started"; samples count from every start anew
    const auto started = std::ranges::find_if(m_events.rbegin(), m_events.rend(), [](const JSONObject& event) {
        return event["kind"].to_string() == "session" && event["text"].to_string().starts_with("Acquisition started");
    });
    return started.base();
}

//=============================================================================================================

void ScanWindow::apply_trigger(const JSONObject& event)
{
    // A trigger the service logged for a source without a stimulus channel, e.g. a task block of fNIRS or fUS: the
    // streams without a stimulus channel take it like the onsets of one
    const std::int64_t sample = event["sample"].to_integer(-1);
    if (sample < 0) {
        return;
    }
    for (auto& [node, stream] : m_streams) {
        if (stream && !stream->has_stimulus_channel()) {
            stream->add_trigger(sample, event["data"]["code"].to_int(0), event["data"]["duration_samples"].to_integer(0));
        }
    }
}

//=============================================================================================================

void ScanWindow::apply_setup(const JSONObject& setup)
{
    m_setup = setup["setup"].to_object(JSONObject());
    const std::string file(setup["file"].to_string());
    if (!file.empty()) {
        m_setupFile = file;
    }
    std::vector<ScanListRow> rows;
    for (const JSONValue& source : m_setup["sources"].to_array()) {
        ScanListRow row;
        row.id = std::string(source["id"].to_string());
        row.group = "Sources";
        row.title = row.id;
        const std::string uri(source["attributes"]["uri"].to_string(source["type"].to_string()));
        row.detail = scan_source_label(uri);
        row.tooltip = uri;
        row.icon = Icon::Plug;
        row.status = m_serviceState == "running" ? StatusSeverity::Positive : StatusSeverity::Neutral;
        rows.push_back(std::move(row));
    }
    for (const JSONValue& node : m_setup["graph"]["nodes"].to_array()) {
        ScanListRow row;
        row.id = std::string(node["id"].to_string());
        row.group = "Processing";
        row.title = row.id;
        row.detail = std::string(node["op_type"].to_string());
        row.icon = row.detail == "display_output" ? Icon::Monitor : (row.detail == "recording_output" ? Icon::Record : Icon::Pipeline);
        rows.push_back(std::move(row));
    }
    m_pipelinePanel->set_rows(std::move(rows));
    if (!m_setupFile.empty() && !m_setupName.empty()) {
        note_recent_setup(m_setupFile);
    }
    m_projectTitle = m_setupFile.empty() ? std::string() : scan_describe_setup(m_setupFile).title;
    m_modality = detect_modality();
    update_chrome();
    if (!m_setupName.empty()) {
        call("workspace.get", {}, [this, revision = m_themeRevision](const JSONValue& result) { take_saved_workspace(result["workspace"].to_object(JSONObject()), revision); }, true);
    }
}

//=============================================================================================================
// Commands
//=============================================================================================================

bool ScanWindow::trigger(const std::string& command)
{
    // Chrome commands (palette, inspector sections, alert centre) are handled by the shell, which reports every command
    m_triggerKnown = true;
    m_shell.trigger(command);
    return m_triggerKnown || m_shell.handles(command);
}

//=============================================================================================================

void ScanWindow::on_command(const std::string& command)
{
    // A tool of the palette, which the shell chose
    if (command.starts_with("tool.")) {
        return;
    }
    // The layout popover, the dock, its panels and the inspector: kept per step; the shell did the rest
    if (m_windowLayout.handle_command(command) || command.starts_with("dock.") || command == "side.close" || command == "inspector.close") {
        return;
    }
    if (command.starts_with("step.")) {
        go_to_step(command.substr(5));
    } else if (command.starts_with("digitize.action.")) {
        on_digitize_action(command.substr(16));
    } else if (command.starts_with("digitize.select.")) {
        on_digitize_action(command);
    } else if (command == "welcome.preset.replay" || command == "session.replay") {
        replay_sample_data();
    } else if (command == "welcome.preset.connect") {
        go_to_step("devices");
    } else if (command.starts_with("preset.select.")) {
        go_to_step("devices");
        select_preset(command.substr(14));
    } else if (command == "welcome.preset.megin") {
        select_preset("neuromag");
        go_to_step("devices");
    } else if (command.starts_with("example.")) {
        const std::filesystem::path example = m_options.resources / "setups" / (command.substr(8) + ".mna");
        if (std::filesystem::exists(example)) {
            load_setup(example.string());
        }
    } else if (command == "welcome.preset.project" || command == "file.open" || command == "setup.load") {
        open_project();
    } else if (command == "file.save_as") {
        save_project();
    } else if (command.starts_with("welcome.recent.")) {
        const auto index = static_cast<std::size_t>(std::stoul(command.substr(15)));
        if (index < m_recentFiles.size()) {
            load_setup(m_recentFiles[index]);
        }
    } else if (command == "record.toggle" || command == "recording.start") {
        toggle_record();
    } else if (command == "record.stop" || command == "recording.stop") {
        confirm_stop_recording();
    } else if (command == "recording.pause") {
        call("recording.pause", {});
    } else if (command == "recording.resume") {
        call("recording.resume", {});
    } else if (command == "dialog.confirm.stop") {
        call("recording.stop", {}, [this](const JSONValue& result) {
            m_reviewFile = std::string(result["file"].to_string(m_reviewFile));
            JSONObject recording = result.to_object();
            recording.insert("state", "idle");
            m_status.insert("recording", recording);
            m_shell.set_recording(RecordingState::Idle);
            go_to_step("review");
        });
    } else if (command == "dialog.confirm.close_keep") {
        m_closing = true;
        if (m_host.close) {
            m_host.close();
        }
    } else if (command == "dialog.cancel.close_keep") {
        // "Stop recording and close" is the dialog's second choice
        m_closeAfterStop = true;
        call("recording.stop", {});
    } else if (command == "dialog.confirm.scan_stop") {
        call("scan.stop", {});
    } else if (command == "dialog.confirm.grant" || command == "dialog.alternative.grant") {
        grant_agents(true, command == "dialog.alternative.grant");
    } else if (command == "dialog.confirm.revoke" || command == "dialog.alternative.revoke") {
        grant_agents(false, command == "dialog.alternative.revoke");
    } else if (command == "banner.action.agent_recording") {
        // The operator stops a recording an agent started, at once: the file stays whole
        call("recording.stop", {});
    } else if (command == "banner.action.stimulation" || command == "stimulation.stop") {
        // The emergency stop of a stimulation, always at hand while it runs
        call("stimulation.stop", {});
    } else if (command == "dialog.confirm.stimulation") {
        confirm_stimulation(true);
    } else if (command == "dialog.cancel.stimulation") {
        confirm_stimulation(false);
    } else if (command == "dialog.alternative.stimulation") {
        // The limits are set in the settings; the protocol waits under its banner, whose Review shows the dialog again
        show_rail_panel("settings");
    } else if (command == "banner.action.stimulation_proposed") {
        ask_stimulation();
    } else if (command == "dialog.confirm.quit_service") {
        call("scan.quit", {}, {}, true);
    } else if (command.starts_with("marker.add.")) {
        add_marker(command.substr(11));
    } else if (command == "marker.add") {
        add_marker("M");
    } else if (command == "theme.toggle" || command == "status.theme") {
        set_dark(!m_theme.is_dark);
    } else if (command == "theme.dark" || command == "theme.light") {
        set_dark(command == "theme.dark");
    } else if (command.starts_with("rail.")) {
        show_rail_panel(command.substr(5));
    } else if (command.starts_with("view.add.")) {
        add_view(command.substr(9));
    } else if (command == "layout.reset") {
        m_windowLayout.reset();
    } else if (command.starts_with("layout.")) {
        apply_layout(command.substr(7));
    } else if (command == "agent.grant") {
        ConfirmationDialog dialog;
        dialog.id = "grant";
        dialog.title = "Allow agents to act in this session?";
        dialog.message = "Agents connected through mne mcp may then change settings, start and stop the acquisition and record. Every change is shown here and "
                         "written into the recording. You can revoke it at any time.";
        dialog.severity = StatusSeverity::Warning;
        dialog.confirm_label = "Allow for this session";
        dialog.alternative_label = "Always allow agents to act in MNE Scan";
        dialog.acknowledgement = "I stay with the session while an agent acts";
        m_shell.show_dialog(dialog);
    } else if (command == "agent.revoke") {
        if (m_agentsRemembered) {
            ConfirmationDialog dialog;
            dialog.id = "revoke";
            dialog.title = "Make agents observe only?";
            dialog.message = "Agents may act in every new session of MNE Scan (remembered). Make them observe in this session only, or always.";
            dialog.severity = StatusSeverity::Info;
            dialog.confirm_label = "For this session";
            dialog.alternative_label = "Always";
            m_shell.show_dialog(dialog);
        } else {
            grant_agents(false, false);
        }
    } else if (command == "service.quit") {
        ConfirmationDialog dialog;
        dialog.id = "quit_service";
        dialog.title = "Quit the acquisition service?";
        dialog.message = "The acquisition stops and the service ends. A running recording is closed first.";
        dialog.severity = StatusSeverity::Warning;
        dialog.confirm_label = "Quit service";
        dialog.destructive = true;
        m_shell.show_dialog(dialog);
    } else if (command == "window.close") {
        if (request_close() && m_host.close) {
            m_host.close();
        }
    } else if (command == "toast.action.service") {
        m_link.start();
        m_linkState = ScanServiceLink::State::Connecting;
        update_chrome();
    } else if (command.starts_with("alert.acknowledge.")) {
        m_acknowledged.insert(command.substr(18));
        update_alerts();
    } else if (command.starts_with("toast.action.alert")) {
        m_shell.set_alert_centre_open(true);
    } else if (command.starts_with("health.")) {
        on_health(command.substr(7));
    } else if (command == "device.connect") {
        open_selected_preset();
    } else if (command == "device.impedances" || command == "impedance.measure") {
        measure_impedances();
    } else if (command == "device.open") {
        go_to_step("devices");
    } else if (command == "help.about") {
        show_rail_panel("help");
    } else if (command == "app.help") {
        open_manual();
    } else if (command == "review.open") {
        open_review();
    } else if (command == "scan.stop") {
        if (m_status["recording"]["state"].to_string() == "recording") {
            ConfirmationDialog dialog;
            dialog.id = "scan_stop";
            dialog.title = "Stop the acquisition?";
            dialog.message = "A recording is running; stopping the acquisition closes it.";
            dialog.severity = StatusSeverity::Warning;
            dialog.confirm_label = "Stop acquisition";
            dialog.destructive = true;
            m_shell.show_dialog(dialog);
        } else {
            call("scan.stop", {});
        }
    } else {
        m_triggerKnown = run_service_command(command);
    }
}

//=============================================================================================================

bool ScanWindow::run_service_command(const std::string& id)
{
    const RegistryCommand* command = m_commands.find(id);
    if (command == nullptr) {
        return false;
    }
    if (!command->enabled) {
        ToastMessage toast;
        toast.id = "disabled";
        toast.title = command->label + " is not available now";
        toast.message = command->when.empty() ? command->description : "Available while the service is " + command->when + ".";
        toast.severity = StatusSeverity::Info;
        m_shell.show_toast(toast);
        return true;
    }
    if (command->needs_arguments()) {
        // A command with arguments the window has no own dialog for: its generated form in the inspector
        show_command_form(*command);
        return true;
    }
    call(id, {}, [this, label = command->label, observe = command->observe_only()](const JSONValue& result) {
        if (observe) {
            ToastMessage toast;
            toast.id = "result";
            toast.title = label;
            const std::string text = JSONDocument(result.is_object() ? result.to_object() : JSONObject{{"result", result}}).to_json(JSONDocument::Compact);
            toast.message = text.size() > 240 ? text.substr(0, 240) + "\xE2\x80\xA6" : text;
            toast.severity = StatusSeverity::Info;
            m_shell.show_toast(toast);
        }
    });
    return true;
}

//=============================================================================================================

void ScanWindow::go_to_step(const std::string& step)
{
    if (step != "session" && step != "devices" && step != "digitize" && step != "check" && step != "record" && step != "review") {
        return;
    }
    if (step == m_step && (step != "record" || m_layoutApplied)) {
        update_steps();
        return;
    }
    if (m_step == "record" && m_layoutApplied) {
        save_workspace();
    }
    m_step = step;
    clear_tiles();
    m_workspace.set_empty_text(step == "record" || step == "check" ? "Waiting for data" : "No views open",
                               step == "record" || step == "check" ? "The views open when the acquisition delivers its first samples." : "Add a view from the palette (Ctrl+K) or choose a layout in the View menu.");
    m_layoutApplied = false;
    m_shell.set_side_panel({}, nullptr, false);
    m_railActive.clear();
    if (step == "devices") {
        show_rail_panel("sources");
        show_device_panels();
    } else if (step == "digitize") {
        enter_digitize();
    } else if (step == "check") {
        start_unstarted_setup();
        if (main_stream() == nullptr) {
            update_chrome();
            return;
        }
        add_view("traces");
        add_view("spectrum", "raw", DockSide::Right);
        m_layoutApplied = true;
    } else if (step == "record") {
        start_unstarted_setup();
        // The layout follows the streams: wait for the display rings of the setup while it runs
        const auto displays = std::ranges::count_if(m_setup["graph"]["nodes"].to_array(), [](const JSONValue& node) { return node["op_type"].to_string() == "display_output"; });
        const bool waiting = (m_serviceState == "running" || m_serviceState == "ready") && std::cmp_less(m_streams.size(), displays);
        if (waiting || (main_stream() == nullptr && main_image_stream() == nullptr && result_node("image").empty())) {
            update_inspector();
            update_chrome();
            return;
        }
        m_modality = detect_modality();
        if (!m_savedWorkspace.empty()) {
            restore_workspace(m_savedWorkspace);
        } else {
            apply_layout(m_modality);
        }
    } else if (step == "review") {
        open_review();
    }
    enter_layout();
    update_inspector();
    update_chrome();
}

//=============================================================================================================

void ScanWindow::start_unstarted_setup()
{
    if (m_serviceState != "ready") {
        return;
    }
    // A finished run keeps its results until the person or an agent starts the next one: the service's own state
    // decides, not the last one it pushed (up to a second old), which may not have seen the run end yet
    call("scan.status", {}, [this](const JSONValue& status) {
        if (status["state"].to_string() == "ready") {
            call("scan.start", {});
        }
    });
}

//=============================================================================================================

void ScanWindow::enter_layout()
{
    // The tiles the step made are its declaration; what the person hid or moved in it comes back
    TileLayout base = m_workspace.layout();
    for (const TileLayout::ParkedTile& hidden : std::vector<TileLayout::ParkedTile>(base.hidden())) {
        base.show(hidden.tile);
    }
    m_windowLayout.set_base(std::move(base));
    m_windowLayout.enter(m_step == "record" ? "record." + m_modality : m_step);
}

//=============================================================================================================

void ScanWindow::apply_stopped(const JSONValue& status)
{
    // The status of scan.stop, so the next step does not see the acquisition still running before the next poll
    apply_status(status.to_object(JSONObject()));
    if (m_serviceState == "running") {
        m_serviceState = "stopped";
    }
}

//=============================================================================================================

void ScanWindow::load_setup(const std::string& file, const std::string& uri, const std::string& next_step)
{
    JSONObject params{{"file", file}};
    if (!uri.empty()) {
        params.insert("uri", uri);
    }
    if (m_serviceState == "running") {
        call("scan.stop", {}, [this, params, next_step](const JSONValue& status) {
            apply_stopped(status);
            load_setup(std::string(params["file"].to_string()), std::string(params["uri"].to_string()), next_step);
        });
        return;
    }
    ToastMessage toast;
    toast.id = "loading";
    toast.title = "Loading setup";
    toast.message = std::filesystem::path(file).filename().string();
    toast.severity = StatusSeverity::Info;
    toast.duration_ms = 2500;
    m_shell.show_toast(toast);
    m_savedWorkspace = JSONObject();
    call("setup.load", params, [this, next_step](const JSONValue& result) {
        m_setupName = std::string(result["setup"].to_string());
        // New display rings and a new source space come with the setup
        clear_tiles();
        m_sourceSpace.reset();
        m_sourceSpaceRequested = false;
        m_streams.clear();
        m_results.clear();
        m_resultVersions.clear();
        // The helmet of the new setup's MEG system, placed by its fits
        m_helmetSystem.clear();
        m_helmetVersion = 0;
        if (m_digitizeScene) {
            m_digitizeScene->set_helmet(std::nullopt);
        }
        for (auto& [prefix, form] : m_nodeForms) {
            m_retiredForms.push_back(std::move(form));
        }
        m_nodeForms.clear();
        call("setup.get", {}, [this, next_step](const JSONValue& setup) {
            apply_setup(setup.to_object());
            call("workspace.get", {}, [this, next_step, revision = m_themeRevision](const JSONValue& saved) {
                take_saved_workspace(saved["workspace"].to_object(JSONObject()), revision);
                if (next_step == "devices") {
                    show_device_panels();
                    return;
                }
                call("scan.start", {}, [this, next_step](const JSONValue& status) {
                    apply_status(status.to_object());
                    m_step.clear();
                    go_to_step(next_step);
                });
            });
        });
    });
}

//=============================================================================================================

void ScanWindow::replay_sample_data()
{
    const std::filesystem::path setup = m_options.resources / "setups" / "mna_scan_auditory.mna";
    const std::filesystem::path raw = m_options.sample_data / "MEG" / "sample" / "sample_audvis_raw.fif";
    if (!std::filesystem::exists(raw)) {
        ToastMessage toast;
        toast.id = "sample";
        toast.title = "Sample data not found";
        toast.message = "Download MNE-sample-data into resources/data, or open a device or project instead.";
        toast.severity = StatusSeverity::Warning;
        m_shell.show_toast(toast);
        return;
    }
    // Replayed in a loop, so the demonstration does not end after five minutes
    load_setup(setup.string(), "fiff://" + raw.generic_string() + "?realtime=1&loop=1");
}

//=============================================================================================================

void ScanWindow::open_project()
{
    FileDialogRequest request;
    request.title = "Open MNA project";
    request.filters = {FileDialogFilter{"MNA projects", "mna;mnx"}};
    request.location = m_setupFile.empty() ? (m_options.resources / "setups").string() : std::filesystem::path(m_setupFile).parent_path().string();
    choose_file(request, [this](const std::string& file) { load_setup(file); });
}

//=============================================================================================================

void ScanWindow::save_project()
{
    FileDialogRequest request;
    request.kind = FileDialogRequest::Kind::Save;
    request.title = "Save project as";
    request.filters = {FileDialogFilter{"MNA projects", "mna"}, FileDialogFilter{"MNA projects, binary", "mnx"}};
    request.location = m_setupFile;
    choose_file(request, [this](const std::string& file) {
        call("setup.save", JSONObject{{"file", file}}, [this](const JSONValue& saved) {
            m_setupFile = std::string(saved["file"].to_string(m_setupFile));
            note_recent_setup(m_setupFile);
            ToastMessage toast;
            toast.id = "saved";
            toast.title = "Project saved";
            toast.message = std::filesystem::path(m_setupFile).filename().string();
            toast.severity = StatusSeverity::Positive;
            m_shell.show_toast(toast);
            update_chrome();
        });
    });
}

//=============================================================================================================

void ScanWindow::choose_file(const FileDialogRequest& request, std::function<void(const std::string&)> chosen)
{
    // The host's native dialog through the window's surface, in the Qt and the SDL host alike
    RenderSurface* host = m_root->surface();
    const bool shown = host != nullptr && host->show_file_dialog(request, [this, onSelection = std::move(chosen)](const std::vector<std::string>& paths) {
        if (!paths.empty()) {
            post([onSelection, file = paths.front()]() { onSelection(file); });
        }
    });
    if (!shown) {
        ToastMessage toast;
        toast.id = "dialog";
        toast.title = "No file dialog";
        toast.message = "This host has no file dialog; call setup.load or setup.save with a file through the control channel.";
        toast.severity = StatusSeverity::Info;
        m_shell.show_toast(toast);
    }
}

//=============================================================================================================

void ScanWindow::toggle_record()
{
    const std::string state(m_status["recording"]["state"].to_string("idle"));
    if (state == "recording") {
        call("recording.pause", {});
    } else if (state == "paused") {
        call("recording.resume", {});
    } else if (m_setupName.empty()) {
        ToastMessage toast;
        toast.id = "record";
        toast.title = "Nothing to record yet";
        toast.message = "Load a setup or open a device first.";
        toast.severity = StatusSeverity::Info;
        m_shell.show_toast(toast);
    } else {
        const auto start_recording = [this]() {
            call("recording.start", JSONObject{{"format", m_recordingFormat}}, [this](const JSONValue& status) {
                // A recording without a digitization or a head position is allowed and said clearly (D36, D59)
                const JSONArray& warnings = status["digitization"]["warnings"].to_array();
                if (!warnings.empty()) {
                    ToastMessage toast;
                    toast.id = "digitization";
                    toast.title = status["digitization"]["file"].to_string().empty() ? "Recording without a digitization" : "Recording without a head position";
                    toast.message = warnings.at(0).to_std_string();
                    toast.severity = StatusSeverity::Warning;
                    toast.duration_ms = 10000;
                    m_shell.show_toast(toast);
                }
                m_status.insert("recording", status.to_object());
                m_statusAt = m_now;
                m_recordedFile = std::filesystem::path(std::string(status["file"].to_string())).filename().string();
                m_shell.set_recording(RecordingState::Recording, 0, m_recordedFile);
                if (m_step != "record") {
                    go_to_step("record");
                }
            });
        };
        if (m_serviceState != "running") {
            call("scan.start", {}, [start_recording](const JSONValue&) { start_recording(); });
        } else {
            start_recording();
        }
    }
}

//=============================================================================================================

void ScanWindow::confirm_stop_recording()
{
    const JSONObject recording = m_status["recording"].to_object(JSONObject());
    if (recording["state"].to_string("idle") == "idle") {
        return;
    }
    ConfirmationDialog dialog;
    dialog.id = "stop";
    dialog.title = "Stop the recording?";
    dialog.message = "The file is closed and the averages are kept. The acquisition goes on; a new recording starts a new file.";
    dialog.severity = StatusSeverity::Warning;
    dialog.confirm_label = "Stop recording";
    dialog.destructive = true;
    dialog.details = {InspectorRow{"File", std::filesystem::path(std::string(recording["file"].to_string())).filename().string(), StatusSeverity::Neutral, false, -1.0},
                      InspectorRow{"Duration", scan_clock_text(recording["elapsed"].to_double(0.0)), StatusSeverity::Neutral, true, -1.0},
                      InspectorRow{"Size", scan_bytes_text(recording["bytes"].to_double(0.0)), StatusSeverity::Neutral, true, -1.0}};
    m_shell.show_dialog(dialog);
}

//=============================================================================================================

void ScanWindow::add_marker(const std::string& key)
{
    std::string label = "Note";
    std::int64_t code = 0;
    if (key.size() == 1 && key[0] >= '1' && key[0] <= '9') {
        code = key[0] - '0';
        label = marker_label(static_cast<int>(code));
    }
    call("marker.add", JSONObject{{"label", label}, {"code", code}}, [this, label](const JSONValue&) {
        ToastMessage toast;
        toast.id = "marker";
        toast.title = "Marker added";
        toast.message = label + (m_status["recording"]["state"].to_string() == "recording" ? " \xC2\xB7 written into the recording" : "");
        toast.severity = StatusSeverity::Positive;
        toast.duration_ms = 2000;
        m_shell.show_toast(toast);
    });
}

//=============================================================================================================

void ScanWindow::grant_agents(bool act, bool always)
{
    call(act ? "control.grant" : "control.revoke", JSONObject{{"always", always}}, [this, act, always](const JSONValue&) {
        m_agentsMayAct = act;
        if (always) {
            m_agentsRemembered = act;
        }
        if (m_endpoint && m_endpoint->server()) {
            m_endpoint->server()->grant_agents(act);
        }
        const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm local{};
#if defined(_WIN32)
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        m_grantText = act ? std::format("Agents may act since {:02}:{:02}, granted by {}", local.tm_hour, local.tm_min, m_options.service.name) : std::string();
        ToastMessage toast;
        toast.id = "grant";
        toast.title = act ? "Agents may act in this session" : "Agents observe only";
        toast.message = act ? m_grantText : "Agents can read the session but change nothing.";
        toast.severity = act ? StatusSeverity::Warning : StatusSeverity::Positive;
        m_shell.show_toast(toast);
        update_health();
        update_palette_and_menus();
    });
}

//=============================================================================================================

void ScanWindow::update_agent_banners()
{
    // What an agent does that the operator must see while it lasts (D67), each with the button that stops it
    const JSONObject& agents = m_status["agents"].to_object();
    std::vector<ShellBanner> banners;
    const JSONObject& stimulation = agents["stimulation"].to_object();
    const std::string stimulationState(stimulation["state"].to_string("none"));
    const JSONObject& protocol = stimulation["protocol"].to_object();
    if (stimulationState == "running") {
        const JSONObject& run = stimulation["run"].to_object();
        ShellBanner banner;
        banner.id = "stimulation";
        banner.title = "Stimulation running";
        const std::int64_t stimuli = run["stimuli"].to_integer(0);
        banner.detail = std::format("{} by '{}'  \xC2\xB7  {:g} Hz, {:g} {}  \xC2\xB7  {} {}, {:.0f} s of {:g} s", protocol["name"].to_string(),
                                    run["by"]["name"].to_string("operator"), run["rate_hz"].to_double(0.0), run["intensity"].to_double(0.0), protocol["unit"].to_string(),
                                    stimuli, stimuli == 1 ? "stimulus" : "stimuli", run["elapsed_s"].to_double(0.0), run["duration_s"].to_double(0.0));
        banner.severity = StatusSeverity::AlarmHigh;
        banner.action_label = "Stop stimulation";
        banners.push_back(std::move(banner));
    } else if (stimulationState == "proposed") {
        ShellBanner banner;
        banner.id = "stimulation_proposed";
        banner.title = "Stimulation protocol waiting for you";
        banner.detail = std::format("'{}' asks to run {} ({:g} Hz, {:g} {}, {:g} s); nothing stimulates before you confirm it with your limits", stimulation["proposed_by"]["name"].to_string("An agent"),
                                    protocol["name"].to_string(), protocol["rate_hz"].to_double(0.0), protocol["intensity"].to_double(0.0), protocol["unit"].to_string(),
                                    protocol["duration_s"].to_double(0.0));
        banner.severity = StatusSeverity::Warning;
        banner.action_label = "Review\xE2\x80\xA6";
        banner.destructive = false;
        banners.push_back(std::move(banner));
    }
    const JSONObject& recording = agents["recording"].to_object();
    const std::string recordingState(m_status["recording"]["state"].to_string("idle"));
    if (!recording.empty() && (recordingState == "recording" || recordingState == "paused")) {
        const JSONObject& disk = agents["disk"].to_object();
        std::string left;
        if (disk["seconds_left"].is_number()) {
            const double seconds = disk["seconds_left"].to_double(0.0);
            left = seconds >= 3600.0 ? std::format("  \xC2\xB7  disk for {:.1f} h", seconds / 3600.0) : std::format("  \xC2\xB7  disk for {:.0f} min", seconds / 60.0);
        }
        ShellBanner banner;
        banner.id = "agent_recording";
        banner.title = "Recording by agent";
        banner.detail = std::format("'{}' records {}  \xC2\xB7  {:.0f} s{}", recording["by"]["name"].to_string("agent"),
                                    std::filesystem::path(std::string(recording["file"].to_string())).filename().string(), m_status["recording"]["elapsed"].to_double(0.0), left);
        banner.severity = disk["state"].to_string() == "low" ? StatusSeverity::AlarmMedium : StatusSeverity::Warning;
        banner.action_label = "Stop recording";
        banners.push_back(std::move(banner));
    }
    m_shell.set_banners(std::move(banners));
    // A protocol an agent proposes is put before the operator once; the banner's Review shows it again
    const std::string key = stimulationState == "proposed" ? JSONDocument(JSONObject{{"protocol", protocol}, {"by", stimulation["proposed_by"]}}).to_json(JSONDocument::Compact) : std::string();
    if (key.empty()) {
        m_stimulationAsked.clear();
        if (const ConfirmationDialog* shown = m_shell.dialog(); shown != nullptr && shown->id == "stimulation") {
            m_shell.close_dialog();
        }
    } else if (key != m_stimulationAsked && m_shell.dialog() == nullptr) {
        m_stimulationAsked = key;
        ask_stimulation();
    }
    // The operator's recording folder as the service has it
    const std::string folder(agents["recording_folder"].to_string());
    if (folder != m_recordingFolder) {
        m_recordingFolder = folder;
        m_settingsForm->set_value("recording_folder", folder);
    }
}

//=============================================================================================================

void ScanWindow::ask_stimulation()
{
    const JSONObject& stimulation = m_status["agents"]["stimulation"].to_object();
    if (stimulation["state"].to_string() != "proposed") {
        return;
    }
    const JSONObject& protocol = stimulation["protocol"].to_object();
    const std::string unit(protocol["unit"].to_string());
    const double maxRate = m_settingsForm->get<double>("stim_max_rate");
    const double maxDuration = m_settingsForm->get<double>("stim_max_duration");
    const double maxIntensity = m_settingsForm->get<double>("stim_max_intensity");
    const bool above = protocol["rate_hz"].to_double(0.0) > maxRate || protocol["duration_s"].to_double(0.0) > maxDuration || protocol["intensity"].to_double(0.0) > maxIntensity;
    ConfirmationDialog dialog;
    dialog.id = "stimulation";
    dialog.title = std::format("Run the stimulation protocol of '{}'?", stimulation["proposed_by"]["name"].to_string("an agent"));
    dialog.message = std::format("{}{}It stimulates within your limits only, in this session; more is refused, every stimulus is logged, and you stop it at any time.",
                                 protocol["description"].to_string(), protocol["description"].to_string().empty() ? "" : " ");
    dialog.severity = StatusSeverity::AlarmMedium;
    dialog.confirm_label = "Confirm with these limits";
    dialog.cancel_label = "Decline";
    dialog.alternative_label = "Set limits\xE2\x80\xA6";
    dialog.acknowledgement = "I stay with the person while it stimulates";
    // Few, short rows: the dialog shows them whole above its acknowledgement
    dialog.details = {InspectorRow{"Protocol", std::format("{} on {}", protocol["name"].to_string(), protocol["target"].to_string()), StatusSeverity::Neutral, false, -1.0},
                      InspectorRow{"Train", std::format("{:g} Hz for {:g} s, {} stimuli", protocol["rate_hz"].to_double(0.0), protocol["duration_s"].to_double(0.0), protocol["stimuli"].to_integer(0)),
                                   StatusSeverity::Neutral, true, -1.0},
                      InspectorRow{"Intensity", std::format("{:g} {}, {:g} ms pulses", protocol["intensity"].to_double(0.0), unit, protocol["pulse_ms"].to_double(0.0)), StatusSeverity::Neutral, true, -1.0},
                      InspectorRow{above ? "Your limits (exceeded)" : "Your limits", std::format("{:g} Hz, {:g} s, {:g} {}", maxRate, maxDuration, maxIntensity, unit),
                                   above ? StatusSeverity::Warning : StatusSeverity::Positive, true, -1.0}};
    m_shell.show_dialog(dialog);
}

//=============================================================================================================

void ScanWindow::confirm_stimulation(bool confirm)
{
    if (!confirm) {
        call("stimulation.reject", {});
        return;
    }
    call("stimulation.confirm",
         JSONObject{{"max_rate_hz", m_settingsForm->get<double>("stim_max_rate")},
                    {"max_duration_s", m_settingsForm->get<double>("stim_max_duration")},
                    {"max_intensity", m_settingsForm->get<double>("stim_max_intensity")}},
         [this](const JSONValue&) {
             ToastMessage toast;
             toast.id = "stimulation";
             toast.title = "Stimulation protocol confirmed";
             toast.message = "The agent may stimulate within your limits; Stop stimulation in the banner ends it at any time.";
             toast.severity = StatusSeverity::Warning;
             m_shell.show_toast(toast);
         });
}

//=============================================================================================================

bool ScanWindow::request_close()
{
    if (m_closing) {
        return true;
    }
    const std::string recording(m_status["recording"]["state"].to_string("idle"));
    if (m_linkState != ScanServiceLink::State::Connected || (recording != "recording" && recording != "paused")) {
        return true;
    }
    // Closing the window never stops a recording silently: the operator decides
    ConfirmationDialog dialog;
    dialog.id = "close_keep";
    dialog.title = "The service is recording";
    dialog.message = "The acquisition service keeps recording when the window closes; open MNE Scan again to return to it. Or stop the recording before closing.";
    dialog.severity = StatusSeverity::Warning;
    dialog.confirm_label = "Keep recording and close";
    dialog.cancel_label = "Stop recording and close";
    dialog.details = {InspectorRow{"File", m_recordedFile, StatusSeverity::Neutral, false, -1.0},
                      InspectorRow{"Duration", scan_clock_text(m_status["recording"]["elapsed"].to_double(0.0)), StatusSeverity::Neutral, true, -1.0}};
    m_shell.show_dialog(dialog);
    return false;
}

//=============================================================================================================

void ScanWindow::set_dark(bool dark)
{
    if (dark == m_theme.is_dark) {
        return;
    }
    m_theme = dark ? Theme::dark() : Theme::light();
    ++m_themeRevision;
    if (!m_savedWorkspace.empty()) {
        m_savedWorkspace.insert("theme", std::string(dark ? "dark" : "light"));
    }
    m_shell.set_theme(m_theme);
    for (auto& [id, view] : m_views) {
        view->changed();
    }
    for (ScanView* panel : std::initializer_list<ScanView*>{m_devicePanel.get(), m_pipelinePanel.get(), m_eventPanel.get(), m_aboutPanel.get()}) {
        panel->changed();
    }
    m_settingsView->set_theme(scan_panel_theme(m_theme, true));
    m_notesView->set_theme(scan_panel_theme(m_theme, true));
    if (m_presetView) {
        m_presetView->set_theme(scan_panel_theme(m_theme, false));
    }
    if (m_deviceView) {
        m_deviceView->set_theme(scan_panel_theme(m_theme, false));
    }
    for (auto& [node, form] : m_nodeForms) {
        form->view->set_theme(scan_panel_theme(m_theme, true));
    }
    if (m_reviewBuffer) {
        m_reviewBuffer->reload_channels(false);
    }
    if (m_reviewBrowser) {
        scan_apply_trace_theme(*m_reviewBrowser, m_theme);
        m_reviewBrowser->data_changed();
    }
    apply_digitize_theme();
    m_settingsForm->set_value("theme", std::string(dark ? "dark" : "light"));
    update_chrome();
    m_layoutChangedAt = m_now;
}

//=============================================================================================================

void ScanWindow::show_rail_panel(const std::string& id)
{
    // Every panel is a tab of the dock: the instrument's (sources, pipeline, events, notes) and Help and Settings,
    // which the rail's foot opens
    RenderSurfaceClient* client = nullptr;
    std::string title;
    if (id == "sources") {
        client = m_devicePanel.get();
        title = "Sources";
    } else if (id == "pipeline") {
        client = m_pipelinePanel.get();
        title = "Pipeline";
    } else if (id == "events") {
        client = m_eventPanel.get();
        title = "Events";
    } else if (id == "notes") {
        client = m_notesView.get();
        title = "Notes";
    } else if (id == "help") {
        client = m_aboutPanel.get();
        title = "Help";
    } else if (id == "settings") {
        client = m_settingsView.get();
        title = "Settings";
    }
    if (client == nullptr) {
        return;
    }
    m_railActive = id;
    m_shell.set_panel(id, title, client);
    m_shell.show_panel(id);
}

//=============================================================================================================

void ScanWindow::on_health(const std::string& id)
{
    if (id == "hpi") {
        m_workspace.focus_tile("hpi");
    } else if (id == "agent") {
        trigger(m_agentsMayAct ? "agent.revoke" : "agent.grant");
    } else if (id == "service" && m_linkState == ScanServiceLink::State::Failed) {
        trigger("toast.action.service");
    }
}

//=============================================================================================================
// Chrome
//=============================================================================================================

std::vector<RailEntry> ScanWindow::rail_entries() const
{
    const auto alerts = static_cast<int>(std::ranges::count_if(m_events, [](const JSONObject& e) { return e["kind"].to_string() == "alert"; }));
    return {RailEntry{"sources", Icon::Plug, "Sources", 0, false}, RailEntry{"pipeline", Icon::Pipeline, "Pipeline", 0, false},
            RailEntry{"events", Icon::Flag, "Events", std::min(alerts, 99), false}, RailEntry{"notes", Icon::Notes, "Notes", 0, false},
            RailEntry{"help", Icon::Help, "Help", 0, true},
            RailEntry{"settings", Icon::Sliders, "Settings", 0, true}};
}

//=============================================================================================================

void ScanWindow::open_manual()
{
    // The web browser only for a person at a shown window: never headless (--window), in tests, workflow runs and
    // sweeps (may_open_externally()), as app.help of the frame
    if (m_options.host == "headless" || !may_open_externally()) {
        ToastMessage toast;
        toast.id = "manual";
        toast.title = "The manual of MNE Scan";
        toast.message = std::string(kManual);
        toast.severity = StatusSeverity::Info;
        m_shell.show_toast(toast);
        return;
    }
#if defined(__APPLE__)
    const std::filesystem::path opener = "open";
#elif defined(_WIN32)
    const std::filesystem::path opener = "explorer";
#else
    const std::filesystem::path opener = "xdg-open";
#endif
    const std::array<std::string, 1> arguments{std::string(kManual)};
    if (!start_detached_process(opener, arguments)) {
        ToastMessage toast;
        toast.id = "manual";
        toast.title = "No web browser opened the manual";
        toast.message = std::string(kManual);
        toast.severity = StatusSeverity::Warning;
        m_shell.show_toast(toast);
    }
}

//=============================================================================================================

void ScanWindow::build_window_commands()
{
    const auto command = [](std::string id, std::string label, std::string group, std::string shortcut, std::string description, Icon icon, std::string menu) {
        WindowCommand c;
        c.entry.id = std::move(id);
        c.entry.label = std::move(label);
        c.entry.group = std::move(group);
        c.entry.shortcut = std::move(shortcut);
        c.entry.description = std::move(description);
        c.entry.icon = icon;
        c.menu_path = std::move(menu);
        return c;
    };
    std::vector<WindowCommand> commands = {
        command("session.replay", "Replay sample data", "Session", "", "The MNE sample recording through the auditory pipeline", Icon::Play, "File/Replay Sample Data"),
        command("file.open", "Open project\xE2\x80\xA6", "Session", "Ctrl+O", "An MNA project with its setups and workspace", Icon::Folder, "File/Open Project\xE2\x80\xA6"),
        command("file.save_as", "Save project as\xE2\x80\xA6", "Session", "Ctrl+Shift+S", "The setup with the parameters in effect and the workspace", Icon::Download,
                "File/Save Project As\xE2\x80\xA6"),
        command("window.close", "Close window", "Session", "Ctrl+W", "The acquisition service keeps running", Icon::Close, "File/Close Window"),
        command("service.quit", "Quit acquisition service\xE2\x80\xA6", "Session", "", "Stops the acquisition and ends the service", Icon::Stop, "File/Quit Acquisition Service\xE2\x80\xA6"),
        command("step.session", "Go to Session", "Workflow", "", "Presets, recent setups, projects", Icon::Home, "Go/Session"),
        command("step.devices", "Go to Devices", "Workflow", "", "Choose and connect devices", Icon::Plug, "Go/Devices"),
        command("step.digitize", "Go to Digitize", "Workflow", "", "Fiducials, HPI coils, electrodes and head shape (optional)", Icon::Head, "Go/Digitize"),
        command("step.check", "Go to Check", "Workflow", "", "Signal quality before recording", Icon::CheckCircle, "Go/Check"),
        command("step.record", "Go to Record", "Workflow", "", "Live views of the modality", Icon::Record, "Go/Record"),
        command("step.review", "Go to Review", "Workflow", "", "The recorded file and the results", Icon::Eye, "Go/Review"),
        command("record.toggle", "Start, pause or resume recording", "Recording", "Ctrl+R", "Record graph FIFF or a BIDS session as selected in Settings", Icon::Record, "Recording/Record"),
        command("record.stop", "Stop recording\xE2\x80\xA6", "Recording", "Ctrl+Shift+R", "Asks for confirmation", Icon::Stop, "Recording/Stop Recording\xE2\x80\xA6"),
        command("marker.add.M", "Add event marker", "Events", "", "A note at the current time, also in the recording", Icon::Flag, "Recording/Add Marker"),
        command("view.add.traces", "Add view: Raw traces", "Views", "", "", Icon::Wave, "View/Add View/Raw Traces"),
        command("view.add.spectrum", "Add view: Spectrum", "Views", "", "", Icon::Wave, "View/Add View/Spectrum"),
        command("view.add.butterfly", "Add view: Butterfly", "Views", "", "Evoked responses of all channels", Icon::Activity, "View/Add View/Butterfly"),
        command("view.add.layout", "Add view: Averages on the sensor layout", "Views", "", "", Icon::Grid, "View/Add View/Averages on the Sensor Layout"),
        command("view.add.topography", "Add view: Topography", "Views", "", "Field map at the peak", Icon::Topomap, "View/Add View/Topography"),
        command("view.add.covariance", "Add view: Covariance", "Views", "", "", Icon::Grid, "View/Add View/Covariance"),
        command("view.add.head_position", "Add view: Head position", "Views", "", "", Icon::Head, "View/Add View/Head Position"),
        command("view.add.connectivity", "Add view: Connectivity", "Views", "", "", Icon::Pipeline, "View/Add View/Connectivity"),
        command("view.add.sources", "Add view: Source estimate", "Views", "", "dSPM, sLORETA or MNE on the cortex", Icon::Brain, "View/Add View/Source Estimate"),
        command("view.add.kspace", "Add view: k-space", "Views", "", "", Icon::Cube, "View/Add View/k-space"),
        command("view.add.image", "Add view: Reconstructed frame", "Views", "", "", Icon::Image, "View/Add View/Reconstructed Frame"),
        command("view.add.closed_loop", "Add view: Closed loop", "Views", "", "", Icon::Zap, "View/Add View/Closed Loop"),
        command("view.add.slices", "Add view: Volume slices", "Views", "", "Real-time fMRI", Icon::Image, "View/Add View/Volume Slices"),
        command("view.add.optodes", "Add view: Optodes", "Views", "", "fNIRS signal quality", Icon::Target, "View/Add View/Optodes"),
        command("view.add.haemoglobin", "Add view: Haemoglobin", "Views", "", "HbO and HbR", Icon::Droplet, "View/Add View/Haemoglobin"),
        command("view.add.block_average", "Add view: Block average", "Views", "", "", Icon::Activity, "View/Add View/Block Average"),
        command("view.add.doppler", "Add view: Power Doppler", "Views", "", "Functional ultrasound", Icon::Ultrasound, "View/Add View/Power Doppler"),
        command("arrange.next", "Next view", "Layouts", std::string(kNextView), "Every tab of a stack in turn", Icon::ChevronRight, "Window/Next View"),
        command("arrange.previous", "Previous view", "Layouts", std::string(kPreviousView), "", Icon::ChevronLeft, "Window/Previous View"),
        command("arrange.tabs", "Consolidate all to tabs", "Layouts", "", "Every view as a tab of the focused view's stack", Icon::Layers,
                "Window/Arrange/Consolidate All to Tabs"),
        command("arrange.columns", "Tile all in columns", "Layouts", "", "", Icon::SplitHorizontal, "Window/Arrange/Tile All in Columns"),
        command("arrange.rows", "Tile all in rows", "Layouts", "", "", Icon::SplitVertical, "Window/Arrange/Tile All in Rows"),
        command("arrange.grid", "Tile all in a grid", "Layouts", "", "", Icon::Grid, "Window/Arrange/Tile All in a Grid"),
        command("arrange.float_all", "Float all in windows", "Layouts", "", "Every view in a window of its own", Icon::Detach, "Window/Arrange/Float All in Windows"),
        command("arrange.dock_all", "Dock all", "Layouts", "", "", Icon::Dock, "Window/Arrange/Dock All"),
        command("layout.reset", "Reset layout", "Layouts", "", "The layout of the modality", Icon::Grid, "Window/Layout/Reset"),
        command("layout.meg", "Layout: MEG/EEG evoked", "Layouts", "", "", Icon::Grid, "Window/Layout/MEG and EEG Evoked"),
        command("layout.eeg", "Layout: EEG clinical", "Layouts", "", "", Icon::Grid, "Window/Layout/EEG Clinical"),
        command("layout.hpi", "Layout: Head position", "Layouts", "", "", Icon::Grid, "Window/Layout/Head Position"),
        command("layout.mri", "Layout: MRI closed loop", "Layouts", "", "", Icon::Grid, "Window/Layout/MRI Closed Loop"),
        command("layout.rtfmri", "Layout: Real-time fMRI", "Layouts", "", "", Icon::Grid, "Window/Layout/Real-time fMRI"),
        command("layout.fnirs", "Layout: fNIRS", "Layouts", "", "", Icon::Grid, "Window/Layout/fNIRS"),
        command("layout.fus", "Layout: Functional ultrasound", "Layouts", "", "", Icon::Grid, "Window/Layout/Functional Ultrasound"),
        command("panel.side_panel", "Toggle step panel", "Layouts", std::string(WorkbenchShell::side_panel_shortcut), "The panel of the step, in the dock at the right",
                Icon::Sliders, "View/Step Panel"),
        command("panel.inspector", "Toggle inspector", "Layouts", std::string(WorkbenchShell::inspector_shortcut), "In the dock at the right", Icon::Info,
                "View/Inspector"),
        command("panel.dock", "Collapse panels", "Layouts", std::string(WorkbenchShell::dock_shortcut), "The dock at the right to its icons, or open again",
                Icon::PanelRight, "View/Collapse Panels"),
        command("dock.reset", "Reset panels", "Layouts", "", "The panels in the dock as at first", Icon::PanelRight, "Window/Arrange/Reset Panels"),
        command("theme.toggle", m_theme.is_dark ? "Switch to Light" : "Switch to Dark", "Display", "", "Low glare for dim rooms", m_theme.is_dark ? Icon::Sun : Icon::Moon,
                "View/Toggle Theme"),
        command("device.impedances", "Measure impedances", "Devices", "", "Not while acquiring", Icon::Target, ""),
        command(m_agentsMayAct ? "agent.revoke" : "agent.grant", m_agentsMayAct ? "Make agents observe only" : "Allow agents to act in this session\xE2\x80\xA6", "Automation", "",
                m_agentsMayAct ? m_grantText : "Observe-only by default", Icon::Sparkle, "Help/Agents"),
        command("app.help", "MNE Scan Help", "Help", "F1", "The manual in the web browser", Icon::Help, "Help/MNE Scan Help"),
        command("help.about", "About MNE Scan", "Help", "", "Version and contributors", Icon::Info, "Help/About MNE Scan"),
    };
    // The bundled example setups, one command each
    std::error_code error;
    std::vector<std::filesystem::path> examples;
    for (const auto& entry : std::filesystem::directory_iterator(m_options.resources / "setups", error)) {
        if (entry.path().extension() == ".mna" && entry.path().stem() != "scan_default") {
            examples.push_back(entry.path());
        }
    }
    std::ranges::sort(examples);
    for (const std::filesystem::path& example : examples) {
        const RecentSetup described = scan_describe_setup(example.string());
        commands.push_back(command("example." + example.stem().string(), "Open example: " + described.title, "Examples", "", described.subtitle, Icon::Folder,
                                   "File/Examples/" + described.title));
    }
    // The tools of the palette, as in the other applications
    for (const ToolDescription& tool : m_shell.tools().tools()) {
        commands.push_back(command("tool." + tool.id, tool.label, "Tools", "", tool.help, tool.icon, "View/Tools/" + tool.label));
    }
    // The panels of the dock, in its order, with Ctrl+1 to Ctrl+9
    int number = 1;
    for (const DockGroup& group : m_shell.dock().groups()) {
        for (const std::string& panel : group.panels) {
            if (panel == "command") {
                continue;
            }
            const std::string label = panel == "step" ? std::string("Step Panel") : m_shell.panel_title(panel);
            const std::string shortcut = number <= 9 ? std::format("Ctrl+{}", number) : std::string();
            ++number;
            commands.push_back(command("dock.tab." + panel, label, "Panels", shortcut, "Shows the panel in the dock at the right", m_shell.panel_icon(panel), "View/Panels/" + label));
        }
    }
    m_commands.set_window_commands(std::move(commands));
}

//=============================================================================================================

void ScanWindow::update_palette_and_menus()
{
    build_window_commands();
    std::vector<PaletteEntry> entries = m_commands.palette_entries();
    for (PaletteEntry& entry : entries) {
        // The marker keys of the event strip add markers; the registry's "M" would take the key first
        if (entry.id == "marker.add") {
            entry.shortcut.clear();
        }
        if (entry.id == "recording.start" || entry.id == "recording.stop") {
            entry.shortcut.clear();
        }
    }
    m_shell.palette().set_entries(std::move(entries));
    m_root->refresh_menus();
    if (m_host.menus_changed) {
        m_host.menus_changed();
    }
}

//=============================================================================================================

std::vector<MenuItemDescription> ScanWindow::menus() const
{
    std::vector<MenuItemDescription> menus = m_commands.menus();
    m_shell.mark_panel_menu_items(menus);
    m_panelMenuState = m_shell.panel_menu_state();
    m_windowLayout.add_tile_menu(menus);
    m_tileMenuState = m_windowLayout.tile_menu_state();
    return menus;
}

//=============================================================================================================

std::vector<PaletteEntry> ScanWindow::palette_entries() const
{
    return m_commands.palette_entries();
}

//=============================================================================================================

void ScanWindow::update_chrome()
{
    update_steps();
    update_status_bar();
    update_health();
    update_strip();
    update_alerts();
    update_welcome();
    // Subject and protocol: the setup and the project it came from
    if (m_setupName.empty()) {
        m_shell.set_identity("MNE Scan", "", "");
    } else {
        const std::string file = m_setupFile.empty() ? std::string() : std::filesystem::path(m_setupFile).filename().string();
        m_shell.set_identity("MNE Scan", m_projectTitle.empty() ? setup_title() : m_projectTitle, file.empty() ? setup_title() : setup_title() + " \xC2\xB7 " + file);
    }
    m_shell.set_record_enabled(!m_setupName.empty() && m_linkState == ScanServiceLink::State::Connected);
}

//=============================================================================================================

void ScanWindow::update_steps()
{
    const std::array<std::pair<const char*, const char*>, 6> names = {std::pair{"session", "Session"}, std::pair{"devices", "Devices"}, std::pair{"digitize", "Digitize"},
                                                                      std::pair{"check", "Check"}, std::pair{"record", "Record"}, std::pair{"review", "Review"}};
    const auto current = static_cast<std::size_t>(std::distance(names.begin(), std::ranges::find_if(names, [&](const auto& n) { return m_step == n.first; })));
    const bool connected = m_linkState == ScanServiceLink::State::Connected;
    const bool loaded = !m_setupName.empty();
    std::vector<WorkflowStep> steps;
    steps.reserve(names.size());
    for (std::size_t i = 0; i < names.size(); ++i) {
        WorkflowStep step;
        step.id = names.at(i).first;
        step.label = names.at(i).second;
        if (i == current) {
            step.state = WorkflowStep::State::Current;
        } else if (i < current) {
            step.state = WorkflowStep::State::Done;
        } else if (!connected || ((i == 3 || i == 4) && !loaded)) { // Review without a recording says what to do
            step.state = WorkflowStep::State::Blocked;
        } else {
            step.state = WorkflowStep::State::Upcoming;
        }
        steps.push_back(std::move(step));
    }
    m_shell.set_steps(std::move(steps));
}

//=============================================================================================================

void ScanWindow::update_status_bar()
{
    std::vector<StatusItem> items;
    StatusItem service;
    service.id = "service";
    switch (m_linkState) {
        case ScanServiceLink::State::Idle:
            service.text = "Not connected";
            service.severity = StatusSeverity::Neutral;
            break;
        case ScanServiceLink::State::Connecting:
            service.text = "Connecting to the acquisition service\xE2\x80\xA6";
            service.severity = StatusSeverity::Info;
            break;
        case ScanServiceLink::State::Connected: {
            const std::optional<ApplicationInstance> instance = m_link.instance();
            service.text = std::format("Acquisition service \xC2\xB7 pid {} \xC2\xB7 {}", instance ? instance->pid : 0, m_serviceState);
            service.severity = m_serviceState == "running" ? StatusSeverity::Positive : StatusSeverity::Info;
            service.tooltip = instance ? std::format("{}:{}", instance->host, instance->port) : std::string();
            break;
        }
        case ScanServiceLink::State::Failed:
            service.text = "Acquisition service unavailable";
            service.severity = StatusSeverity::Negative;
            service.tooltip = m_link.error();
            break;
    }
    items.push_back(service);
    if (!m_setupFile.empty()) {
        // The project the service has loaded, not a name of the window's own
        StatusItem project;
        project.id = "project";
        project.text = std::filesystem::path(m_setupFile).filename().string();
        project.icon = Icon::Folder;
        project.tooltip = m_setupFile;
        items.push_back(project);
    }
    StatusItem theme;
    theme.id = "theme";
    theme.text = m_theme.name;
    theme.icon = m_theme.is_dark ? Icon::Moon : Icon::Sun;
    theme.right = true;
    theme.tooltip = "Switch theme";
    items.push_back(theme);
    StatusItem version;
    version.id = "version";
    version.text = "MNE Scan " + m_options.version;
    version.right = true;
    items.push_back(version);
    if (m_status.contains("latency") && m_serviceState == "running") {
        const JSONObject& latency = m_status["latency"].to_object();
        StatusItem block;
        block.id = "latency";
        block.text = std::format("Block {:.1f} ms p99", latency["p99_us"].to_double(0.0) / 1000.0);
        block.mono = true;
        block.right = true;
        block.tooltip = "Processing time of a block, 99th percentile";
        items.push_back(block);
        StatusItem lost;
        lost.id = "lost";
        const std::int64_t dropped = m_status["run"]["lost"].to_integer(0);
        lost.text = std::format("Lost {}", dropped);
        lost.mono = true;
        lost.right = true;
        lost.severity = dropped > 0 ? StatusSeverity::Warning : StatusSeverity::Neutral;
        items.push_back(lost);
    }
    m_shell.set_status(std::move(items));
}

//=============================================================================================================

void ScanWindow::update_health()
{
    std::vector<HealthIndicator> health;
    if (m_linkState == ScanServiceLink::State::Connected && !m_setupName.empty()) {
        const double sfreq = m_status["run"]["sfreq"].to_double(0.0);
        const std::int64_t lost = m_status["run"]["lost"].to_integer(0);
        if (sfreq > 0.0) {
            // Slow streams (fNIRS, volumes at their TR) keep their decimals
            health.push_back(HealthIndicator{"data", "Data", sfreq < 10.0 ? std::format("{:.2g} Hz", sfreq) : std::format("{:.0f} Hz", sfreq),
                                             m_serviceState != "running" ? StatusSeverity::Neutral : (lost > 0 ? StatusSeverity::Warning : StatusSeverity::Positive),
                                             std::format("{} \xC2\xB7 {} samples lost", m_serviceState, lost)});
        }
        for (const auto& [id, view] : m_views) {
            if (const auto* hpi = dynamic_cast<const ScanHeadPositionView*>(view.get()); hpi && hpi->displacement() >= 0.0) {
                const double limit = m_settingsForm->get<double>("hpi_limit", 5.0);
                health.push_back(HealthIndicator{"hpi", "HPI", std::format("{:.1f} mm", hpi->displacement()),
                                                 hpi->displacement() > limit ? StatusSeverity::AlarmMedium : StatusSeverity::Positive, "Head displacement from the reference fit"});
                break;
            }
        }
        const double free = m_status["recording"]["free_bytes"].to_double(0.0);
        if (free > 0.0) {
            health.push_back(HealthIndicator{"disk", "Disk", scan_bytes_text(free), free < 5e9 ? StatusSeverity::Warning : StatusSeverity::Positive, "Free space of the output folder"});
        }
    }
    // Agents: observe-only by default; the chip shows when one is connected or allowed to act
    int agents = 0;
    for (const JSONValue& client : m_status["clients"].to_array()) {
        agents += client["kind"].to_string() == "agent" ? 1 : 0;
    }
    if (agents > 0 || m_agentsMayAct) {
        health.push_back(HealthIndicator{"agent", "Agent", m_agentsMayAct ? "may act" : "observes", m_agentsMayAct ? StatusSeverity::Warning : StatusSeverity::Info,
                                         m_agentsMayAct ? m_grantText : std::format("{} agent(s) connected, observe-only", agents)});
    }
    m_shell.set_health(std::move(health));
}

//=============================================================================================================

void ScanWindow::update_strip()
{
    EventStripContent strip;
    ScanStreamData* stream = main_stream();
    if (m_setupName.empty() || stream == nullptr || stream->frames() == 0) {
        m_shell.set_event_strip(strip);
        return;
    }
    const double now = stream->time_of(stream->frames() - 1);
    strip.start = now - 60.0;
    strip.end = now;
    strip.now = now;
    strip.keys = {MarkerKey{"1", marker_label(1), m_theme.accent_foreground}, MarkerKey{"2", marker_label(2), m_theme.trace_color(Theme::TraceType::EOG)},
                  MarkerKey{"M", "Note", m_theme.lime}};
    // Names of the codes of logged triggers, e.g. "Task" for the blocks of fNIRS and fUS
    std::map<std::int64_t, std::string> names;
    const auto first = run_events();
    for (const JSONObject& event : std::ranges::subrange(first, m_events.cend())) {
        if (event["kind"].to_string() == "trigger") {
            std::string name(event["data"]["label"].to_string());
            if (!name.empty()) {
                name.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(name.front())));
                names[event["data"]["code"].to_integer(0)] = std::move(name);
            }
        }
    }
    int triggers = 0;
    int blocks = 0;
    for (const ScanStreamData::Trigger& trigger : stream->triggers()) {
        const double time = stream->time_of(trigger.frame);
        const double duration = static_cast<double>(trigger.duration) / stream->sfreq();
        if (time + duration < strip.start) {
            continue;
        }
        const auto name = names.find(trigger.code);
        const Color color = trigger.duration > 0 ? m_theme.accent_foreground : (trigger.code == 2 || trigger.code == 4 ? m_theme.trace_color(Theme::TraceType::EOG) : m_theme.accent_foreground);
        strip.markers.push_back(TimelineMarker{time, name != names.end() ? name->second : std::to_string(trigger.code), color, false, trigger.duration > 0 ? duration : 0.0});
        ++(trigger.duration > 0 ? blocks : triggers);
    }
    const double sfreq = m_status["run"]["sfreq"].to_double(0.0);
    int markers = 0;
    for (const JSONObject& event : std::ranges::subrange(first, m_events.cend())) {
        const std::string kind(event["kind"].to_string());
        const std::int64_t sample = event["sample"].to_integer(-1);
        if ((kind != "marker" && !(kind == "change" && event["data"]["client"]["kind"].to_string() == "agent")) || sample < 0 || sfreq <= 0.0) {
            continue;
        }
        const double time = static_cast<double>(sample) / sfreq;
        if (time >= strip.start && time <= strip.end) {
            strip.markers.push_back(TimelineMarker{time, kind == "marker" ? std::string(event["text"].to_string()) : "Agent", kind == "marker" ? m_theme.lime : m_theme.alarm_low, true, 0.0});
            ++markers;
        }
    }
    const auto counted = [](int n, std::string_view one, std::string_view many) {
        return std::format("{} {}", n, n == 1 ? one : many);
    };
    strip.summary = std::format("{} \xC2\xB7 {} in the last minute", blocks > 0 ? counted(blocks, "block", "blocks") : counted(triggers, "trigger", "triggers"),
                                counted(markers, "marker", "markers"));
    m_shell.set_event_strip(std::move(strip));
}

//=============================================================================================================

void ScanWindow::update_alerts()
{
    std::vector<AlertEntry> alerts;
    for (const JSONObject& event : m_events) {
        if (event["kind"].to_string() != "alert") {
            continue;
        }
        const std::string severity(event["severity"].to_string());
        AlertEntry alert;
        alert.id = std::to_string(event["sequence"].to_integer());
        alert.priority = severity == "high" ? StatusSeverity::AlarmHigh : (severity == "medium" ? StatusSeverity::AlarmMedium : StatusSeverity::AlarmLow);
        alert.title = std::string(event["text"].to_string());
        alert.detail = JSONDocument(event["data"].to_object(JSONObject())).to_json(JSONDocument::Compact);
        const std::string time(event["time"].to_string());
        alert.time = time.size() >= 19 ? time.substr(11, 8) : time;
        alert.acknowledged = m_acknowledged.contains(alert.id);
        alerts.push_back(std::move(alert));
    }
    m_shell.set_alerts(std::move(alerts));
}

//=============================================================================================================

void ScanWindow::update_welcome()
{
    if (m_step != "session") {
        m_shell.set_welcome(std::nullopt);
        return;
    }
    WelcomeContent welcome;
    welcome.title = "Welcome to MNE Scan";
    welcome.subtitle = "Start a session from a preset or a recent setup. Acquisition runs as a service, so the window can close without stopping a recording.";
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
    welcome.presets = {card("replay", "Replay sample data", "Stream the MNE sample recording (MEG and EEG, auditory and visual stimuli) through the full pipeline.", Icon::Play, true,
                            "Start replay"),
                       card("connect", "Connect device", "Choose an amplifier, a MEG system, a stream or a simulator. Scan opens it in the acquisition service.", Icon::Plug, false,
                            "Choose device"),
                       card("megin", "MEGIN TRIUX / Vectorview", "Connect to the DACQ of the acquisition workstation, with HPI and MaxShield.", Icon::Head, false, "Connect"),
                       card("project", "Open project", "Open an MNA project with its setups, presets and workspace.", Icon::Folder, false, "Open\xE2\x80\xA6")};
    m_recentFiles.clear();
    for (const std::string& file : m_recent) {
        if (m_recentFiles.size() >= 4) {
            break;
        }
        RecentSetup setup = scan_describe_setup(file);
        setup.id = std::to_string(m_recentFiles.size());
        m_recentFiles.push_back(file);
        welcome.recent.push_back(std::move(setup));
    }
    // The bundled setups fill the list for a first start, in a fixed order: every modality is one click away (the
    // sample replay is the first card)
    std::error_code error;
    std::vector<std::filesystem::path> examples;
    for (const auto& entry : std::filesystem::directory_iterator(m_options.resources / "setups", error)) {
        const std::string stem = entry.path().stem().string();
        if (entry.path().extension() == ".mna" && stem != "scan_default" && stem != "mna_scan_auditory") {
            examples.push_back(entry.path());
        }
    }
    static constexpr std::array<std::string_view, 5> kOrder = {"scan_dspm", "scan_mri", "scan_rtfmri", "scan_fnirs", "scan_fus"};
    const auto rank = [](const std::filesystem::path& path) {
        const std::string stem = path.stem().string();
        return std::ranges::find(kOrder, stem) - kOrder.begin();
    };
    std::ranges::sort(examples, [&rank](const std::filesystem::path& a, const std::filesystem::path& b) { return rank(a) != rank(b) ? rank(a) < rank(b) : a < b; });
    for (const std::filesystem::path& path : examples) {
        if (m_recentFiles.size() >= 4) {
            break;
        }
        const std::string file = path.string();
        if (std::ranges::find(m_recentFiles, file) != m_recentFiles.end()) {
            continue;
        }
        RecentSetup setup = scan_describe_setup(file);
        setup.id = std::to_string(m_recentFiles.size());
        setup.when = "Example";
        m_recentFiles.push_back(file);
        welcome.recent.push_back(std::move(setup));
    }
    welcome.footer = "Every action is also in the command palette";
    m_shell.set_welcome(std::move(welcome));
}
