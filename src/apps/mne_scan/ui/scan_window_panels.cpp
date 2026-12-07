//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_window_panels.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    ScanWindow: device presets, generated device and node panels, the inspector, events, recent setups and
 *           the helpers the window's files share.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_modality_views.h"
#include "scan_panels.h"
#include "scan_signal_views.h"
#include "scan_window.h"
#include "scan_window_private.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <utility>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace mne::viz;

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Theme mne::scan_panel_theme(const Theme& theme, bool inspector)
{
    // In the inspector a panel lies on the inspector's surface, in a tile on a light well
    Theme panel = theme;
    panel.background = inspector ? theme.surface : theme.surface_sunken;
    panel.padding = inspector ? 12.0 : theme.padding;
    return panel;
}

//=============================================================================================================

std::string mne::scan_clock_text(double seconds)
{
    const auto total = static_cast<std::int64_t>(std::max(0.0, seconds));
    return std::format("{:02}:{:02}:{:02}", total / 3600, (total / 60) % 60, total % 60);
}

//=============================================================================================================

std::string mne::scan_bytes_text(double bytes)
{
    if (bytes >= 1e12) {
        return std::format("{:.1f} TB", bytes / 1e12);
    }
    if (bytes >= 1e9) {
        return std::format("{:.0f} GB", bytes / 1e9);
    }
    if (bytes >= 1e6) {
        return std::format("{:.1f} MB", bytes / 1e6);
    }
    return std::format("{:.0f} kB", bytes / 1e3);
}

//=============================================================================================================

void mne::scan_apply_trace_theme(TraceBrowserClient& browser, const Theme& theme)
{
    browser.set_background_color(theme.surface);
    TraceBrowserClient::Colors colors;
    colors.ruler_time = theme.surface;
    colors.ruler_stim = theme.surface_sunken;
    colors.label_background = theme.surface;
    colors.overview_background = theme.surface_sunken;
    colors.track = theme.surface_sunken;
    colors.thumb = theme.border_strong;
    colors.thumb_pressed = theme.muted_text;
    colors.rule = theme.border;
    colors.edge = theme.border;
    colors.divider = theme.separator;
    colors.track_edge = theme.border;
    colors.text = theme.text;
    colors.header_text = theme.text;
    colors.stim_text = theme.muted_text;
    colors.muted_text = theme.muted_text;
    colors.subtle_text = theme.subtle_text;
    colors.tick_major = theme.muted_text;
    colors.tick_minor = theme.border_strong;
    colors.tick_label = theme.muted_text;
    colors.level_track = theme.separator;
    colors.selection = with_alpha(theme.accent_subtle, 200);
    colors.button = theme.surface_sunken;
    colors.button_active = theme.accent_subtle;
    colors.button_pressed = theme.border;
    colors.button_edge = theme.border;
    colors.button_text = theme.text;
    colors.overview_text = with_alpha(theme.muted_text, 200);
    colors.overview_empty_text = theme.subtle_text;
    browser.set_colors(colors);
}

//=============================================================================================================

std::vector<std::string> mne::scan_read_recent_setups()
{
    std::vector<std::string> files;
    std::ifstream in(user_settings_dir() / "mne_scan" / "recent.json");
    if (!in) {
        return files;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const JSONDocument document = JSONDocument::from_json(text);
    const JSONArray recent = document.object()["recent"].to_array();
    for (const JSONValue& file : recent) {
        const std::string path(file.to_string());
        if (!path.empty() && std::filesystem::exists(path)) {
            files.push_back(path);
        }
    }
    return files;
}

//=============================================================================================================

void mne::scan_write_recent_setups(const std::vector<std::string>& files)
{
    std::error_code error;
    const std::filesystem::path dir = user_settings_dir() / "mne_scan";
    std::filesystem::create_directories(dir, error);
    std::ofstream out(dir / "recent.json");
    out << JSONDocument(JSONObject{{"recent", JSONArray::from_string_list(files)}}).to_json();
}

//=============================================================================================================

std::string mne::scan_source_label(std::string_view uri)
{
    const std::size_t separator = uri.find("://");
    const std::string_view scheme = separator == std::string_view::npos ? std::string_view() : uri.substr(0, separator + 3);
    std::string_view target = uri.substr(scheme.size());
    target = target.substr(0, target.find_first_of("?#"));
    while (!target.empty() && (target.back() == '/' || target.back() == '\\')) {
        target.remove_suffix(1);
    }
    const std::size_t slash = target.find_last_of("/\\");
    if (target.empty() || slash == std::string_view::npos) {
        return std::string(uri);
    }
    return std::string(scheme) + std::string(target.substr(slash + 1));
}

//=============================================================================================================

std::string mne::scan_setup_modality(const JSONObject& setup)
{
    std::string uris;
    std::string types;
    for (const JSONValue& source : setup["sources"].to_array()) {
        uris += std::string(source["attributes"]["uri"].to_string()) + " ";
        types += std::string(source["type"].to_string()) + " ";
    }
    for (const JSONValue& node : setup["graph"]["nodes"].to_array()) {
        types += std::string(node["op_type"].to_string()) + " ";
    }
    const auto has = [](const std::string& text, std::string_view what) {
        return text.find(what) != std::string::npos;
    };
    if (has(uris, "blochsim") || has(types, "mri_reconstruction_stream")) {
        return "mri";
    }
    if (has(types, "volume_folder_source")) {
        return "rtfmri";
    }
    if (has(uris, "fnirs=")) {
        return "fnirs";
    }
    if (has(uris, "fus=")) {
        return "fus";
    }
    if (has(types, "head_position_stream") && !has(types, "evoked_stream")) {
        return "hpi";
    }
    if (has(uris, "sample_audvis") || has(uris, "meg=") || has(uris, "neuromag")) {
        return "meg";
    }
    return "eeg";
}

//=============================================================================================================

RecentSetup mne::scan_describe_setup(const std::string& file)
{
    RecentSetup setup;
    setup.title = std::filesystem::path(file).stem().string();
    setup.icon = Icon::Folder;
    std::ifstream in(file);
    if (in) {
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const JSONObject project = JSONDocument::from_json(text).object();
        const std::string name(project["name"].to_string());
        if (!name.empty()) {
            setup.title = name;
        }
        const JSONObject first = project["setups"].to_array().size() > 0 ? project["setups"].to_array().at(0).to_object() : JSONObject();
        std::string types;
        for (const JSONValue& node : first["graph"]["nodes"].to_array()) {
            types += std::string(node["op_type"].to_string()) + " ";
        }
        const auto has = [](const std::string& text, std::string_view what) {
            return text.find(what) != std::string::npos;
        };
        const std::string modality = scan_setup_modality(first);
        if (modality == "mri") {
            setup.tags = {"MRI"};
            setup.icon = Icon::Magnet;
        } else if (modality == "rtfmri") {
            setup.tags = {"fMRI"};
            setup.icon = Icon::Image;
        } else if (modality == "fnirs") {
            setup.tags = {"fNIRS"};
            setup.icon = Icon::Droplet;
        } else if (modality == "fus") {
            setup.tags = {"fUS"};
            setup.icon = Icon::Ultrasound;
        } else if (modality == "hpi") {
            setup.tags = {"MEG", "HPI"};
            setup.icon = Icon::Head;
        } else if (modality == "meg") {
            setup.tags = {"MEG", "EEG"};
            setup.icon = Icon::Head;
        } else {
            setup.tags = {"EEG"};
            setup.icon = Icon::Activity;
        }
        std::vector<std::string> parts;
        for (const auto& [type, label] : {std::pair{"evoked_stream", "averaging"}, std::pair{"head_position_stream", "HPI"}, std::pair{"covariance_stream", "covariance"},
                                          std::pair{"mri_reconstruction_stream", "reconstruction"}, std::pair{"connectivity_stream", "connectivity"},
                                          std::pair{"source_estimate_stream", "source estimate"}, std::pair{"recording_output", "recording"}}) {
            if (has(types, type)) {
                parts.emplace_back(label);
            }
        }
        for (std::size_t i = 0; i < parts.size() && i < 3; ++i) {
            setup.subtitle += (i == 0 ? "" : " \xC2\xB7 ") + parts[i];
        }
    }
    std::error_code error;
    const auto changed = std::filesystem::last_write_time(file, error);
    if (!error) {
        const auto age = std::chrono::duration_cast<std::chrono::hours>(std::filesystem::file_time_type::clock::now() - changed).count();
        setup.when = age < 24 ? "Today" : (age < 48 ? "Yesterday" : std::format("{} days ago", age / 24));
    }
    return setup;
}

//=============================================================================================================
// Devices
//=============================================================================================================

void ScanWindow::select_preset(const std::string& id)
{
    const auto preset = std::ranges::find_if(m_presets, [&](const JSONValue& p) { return p["id"].to_string() == id; });
    if (preset == m_presets.end()) {
        m_selectedPreset = id;
        return;
    }
    m_selectedPreset = id;
    std::vector<ScanListRow> rows = m_devicePanel->rows();
    for (ScanListRow& row : rows) {
        row.selected = row.id == id;
    }
    m_devicePanel->set_rows(std::move(rows));
    // The preset's parameters as a generated form, with the button that opens it in the service. The old view
    // leaves the workspace first, then goes before its form, from which it unregisters its listener
    if (m_workspace.tile("preset") != nullptr) {
        m_workspace.remove_tile("preset");
    }
    m_presetView.reset();
    m_presetForm = std::make_unique<SettingsForm>();
    std::vector<ControlDescription> controls;
    for (const JSONValue& parameter : (*preset)["parameters"].to_array()) {
        ControlDescription control;
        control.id = std::string(parameter["name"].to_string());
        control.label = std::string(parameter["label"].to_string(control.id));
        control.description = std::string(parameter["description"].to_string());
        control.group = "Connection";
        const std::string type(parameter["type"].to_string());
        const std::string value(parameter["default"].to_string());
        if (type == "bool") {
            control.kind = ControlDescription::Kind::Bool;
            control.value = value == "1" || value == "true";
        } else if (type == "int" || type == "double") {
            const double number = value.empty() ? 0.0 : std::strtod(value.c_str(), nullptr);
            control.kind = type == "int" ? ControlDescription::Kind::Int : ControlDescription::Kind::Double;
            control.minimum = 0.0;
            control.maximum = std::max(10.0, std::abs(number) * 4.0);
            control.step = type == "int" ? 1.0 : 0.1;
            control.decimals = type == "int" ? 0 : 1;
            control.value = type == "int" ? SettingValue(static_cast<int>(std::lround(number))) : SettingValue(number);
        } else if (parameter.to_object().contains("options")) {
            control.kind = ControlDescription::Kind::Choice;
            for (const std::string& option : parameter["options"].to_array().to_string_list()) {
                control.choices.push_back(SettingChoice{option, option});
            }
            control.value = value;
        } else {
            control.kind = ControlDescription::Kind::Text;
            control.value = value;
            if (type == "file" && value.empty() && id == "fiff_replay") {
                control.value = (m_options.sample_data / "MEG" / "sample" / "sample_audvis_raw.fif").string();
            }
        }
        if (type == "file") {
            // A file is chosen with the host's file dialog (the browse button of a Path field) or typed
            add_controls(*m_presetForm, controls);
            controls.clear();
            m_presetForm->add_path(control.id, control.label, std::get<std::string>(control.value), "FIFF files (*.fif *.fiff);;All files (*)", control.group);
            continue;
        }
        controls.push_back(std::move(control));
    }
    ControlDescription connect;
    connect.id = "device.connect";
    connect.kind = ControlDescription::Kind::Command;
    connect.label = "Connect";
    connect.group = "Connection";
    connect.description = "Opens the device in the acquisition service and loads its setup";
    controls.push_back(connect);
    add_controls(*m_presetForm, controls);
    m_presetForm->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        if (key == "device.connect") {
            open_selected_preset();
        }
    });
    m_presetView = std::make_unique<FormView>(*m_presetForm, scan_panel_theme(m_theme, false));
    m_presetView->set_text_metrics(m_metrics.get());
    if (m_step == "devices") {
        show_device_panels();
    }
}

//=============================================================================================================

void ScanWindow::open_selected_preset()
{
    const auto preset = std::ranges::find_if(m_presets, [&](const JSONValue& p) { return p["id"].to_string() == m_selectedPreset; });
    if (preset == m_presets.end() || !m_presetForm) {
        return;
    }
    JSONObject values;
    for (const auto& [key, value] : m_presetForm->values()) {
        if (key == "device.connect") {
            continue;
        }
        std::visit(
            [&](const auto& v) {
                using V = std::decay_t<decltype(v)>;
                if constexpr (std::is_same_v<V, bool>) {
                    values.insert(key, std::string(v ? "1" : "0"));
                } else if constexpr (std::is_same_v<V, std::string>) {
                    values.insert(key, v);
                } else {
                    values.insert(key, std::format("{}", v));
                }
            },
            value);
    }
    const std::string setup((*preset)["setup"].to_string("default"));
    const std::string name = m_selectedPreset;
    if (m_serviceState == "running") {
        call("scan.stop", {}, [this](const JSONValue& status) {
            apply_stopped(status);
            open_selected_preset();
        });
        return;
    }
    if ((*preset)["uri"].to_string().empty()) {
        // A setup preset opens no device: its setup's source reads the data, e.g. the folder a scanner exports into
        ToastMessage toast;
        toast.id = "connected";
        toast.title = std::format("{} ready", (*preset)["name"].to_string(name));
        toast.message = std::string((*preset)["description"].to_string());
        toast.severity = StatusSeverity::Positive;
        m_shell.show_toast(toast);
        m_openedDevice.clear();
        load_setup((m_options.resources / "setups" / (setup + ".mna")).string(), {}, "devices");
        return;
    }
    call("device.open", JSONObject{{"preset", m_selectedPreset}, {"values", values}}, [this, setup, name](const JSONValue& device) {
        m_openedDevice = std::string(device["name"].to_string(name));
        ToastMessage toast;
        toast.id = "connected";
        toast.title = std::format("{} connected", device["name"].to_string(name));
        toast.message = "Its controls are in the device panel. Check the signals before you record.";
        toast.severity = StatusSeverity::Positive;
        m_shell.show_toast(toast);
        // The preset's setup reads from the opened device
        const std::filesystem::path file = m_options.resources / "setups" / (setup + ".mna");
        const std::filesystem::path fallback = m_options.resources / "setups" / (setup == "default" ? "scan_default.mna" : setup + ".mna");
        load_setup((std::filesystem::exists(file) ? file : fallback).string(), std::string(device["uri"].to_string()), "devices");
    });
}

//=============================================================================================================

void ScanWindow::show_device_panels()
{
    if (m_step != "devices") {
        return;
    }
    for (const std::string id : {"preset", "device", "impedance"}) {
        if (m_workspace.tile(id) != nullptr) {
            m_workspace.remove_tile(id);
        }
    }
    const std::vector<std::string> devices = m_commands.device_names();
    if (!devices.empty()) {
        const std::string device = std::ranges::find(devices, m_openedDevice) != devices.end() ? m_openedDevice : devices.front();
        NodeForm& form = node_form("devices/" + device + "/", false);
        WorkbenchTile tile;
        tile.id = "device";
        tile.title = device;
        tile.icon = Icon::Plug;
        for (const JSONValue& opened : m_status["devices"].to_array()) {
            if (opened["name"].to_string() == device) {
                const JSONArray& streams = opened["streams"].to_array();
                if (streams.size() > 0) {
                    tile.badge = std::format("{} ch \xC2\xB7 {:.0f} Hz", streams.at(0)["channels"].to_integer(0), streams.at(0)["sfreq"].to_double(0.0));
                }
                tile.status = opened["state"].to_string() == "running" ? StatusSeverity::Positive : StatusSeverity::Info;
                tile.status_text = opened["state"].to_string() == "running" ? "Acquiring" : "Connected";
            }
        }
        tile.client = form.view.get();
        tile.closable = false;
        QuickControl impedances;
        impedances.id = "impedances";
        impedances.kind = QuickControl::Kind::Action;
        impedances.label = "Impedances";
        impedances.icon = Icon::Target;
        impedances.tooltip = "Measure the electrode impedances";
        impedances.enabled = m_serviceState != "running";
        tile.quick_controls = {impedances};
        m_workspace.add_tile(tile);
        if (m_impedanceView && m_impedanceView->count() > 0) {
            WorkbenchTile impedance;
            impedance.id = "impedance";
            impedance.title = "Impedances";
            impedance.icon = Icon::Target;
            impedance.view_kinds = {"Head", "List"};
            const int high = m_impedanceView->count() - m_impedanceView->good();
            impedance.badge = std::format("{} electrodes", m_impedanceView->count());
            impedance.status = high > 0 ? StatusSeverity::Warning : StatusSeverity::Positive;
            impedance.status_text = high > 0 ? std::format("{} high", high) : "All good";
            impedance.client = m_impedanceView.get();
            m_workspace.add_tile(impedance, "device", DockSide::Right);
        }
    } else if (m_presetView) {
        WorkbenchTile tile;
        tile.id = "preset";
        const auto preset = std::ranges::find_if(m_presets, [&](const JSONValue& p) { return p["id"].to_string() == m_selectedPreset; });
        tile.title = preset == m_presets.end() ? m_selectedPreset : std::string((*preset)["name"].to_string());
        tile.badge = preset == m_presets.end() ? std::string() : ((*preset)["scheme"].to_string().empty() ? std::string("setup") : std::string((*preset)["scheme"].to_string()) + "://");
        tile.icon = Icon::Plug;
        tile.client = m_presetView.get();
        tile.closable = false;
        m_workspace.add_tile(tile);
    } else {
        m_workspace.set_empty_text("Choose a device", "Pick an amplifier, a MEG system, a stream or a simulator in the list on the left.");
    }
}

//=============================================================================================================

ScanWindow::NodeForm& ScanWindow::node_form(const std::string& prefix, bool inspector)
{
    const std::vector<std::string> ids = m_commands.live_entries(prefix);
    auto& slot = m_nodeForms[prefix];
    if (slot && slot->ids == ids) {
        return *slot;
    }
    if (slot) {
        m_retiredForms.push_back(std::move(slot));
    }
    slot = std::make_unique<NodeForm>();
    slot->prefix = prefix;
    slot->ids = ids;
    slot->form = std::make_unique<SettingsForm>();
    std::vector<ControlDescription> controls;
    controls.reserve(ids.size());
    for (const std::string& id : ids) {
        if (const ScanCommand* command = m_commands.find(id)) {
            ControlDescription control = ScanCommandModel::control_of(*command, JSONValue(nullptr));
            if (prefix.starts_with("pipeline/")) {
                control.group.clear();
            }
            controls.push_back(std::move(control));
        }
    }
    add_controls(*slot->form, controls);
    // Changes go back to the service as commands; values the service reports come in without echo
    slot->form->add_listener([this](const std::string& key, const std::optional<SettingValue>& value) {
        if (m_applyingValues) {
            return;
        }
        const ScanCommand* command = m_commands.find(key);
        if (command == nullptr) {
            return;
        }
        if (!value) {
            call(key, {}, [this, key](const JSONValue&) { read_live_values(key, *m_nodeForms[std::string(key.substr(0, key.rfind('/') + 1))]->form); });
            return;
        }
        call(key, JSONObject{{"value", ScanCommandModel::json_of(*command, *value)}}, [](const JSONValue&) {});
    });
    slot->view = std::make_unique<FormView>(*slot->form, scan_panel_theme(m_theme, inspector));
    slot->view->set_text_metrics(m_metrics.get());
    read_live_values(prefix, *slot->form);
    return *slot;
}

//=============================================================================================================

void ScanWindow::read_live_values(const std::string& prefix, SettingsForm& form)
{
    for (const std::string& id : m_commands.live_entries(prefix)) {
        const ScanCommand* command = m_commands.find(id);
        if (command == nullptr || (command->kind != "parameter" && command->kind != "status")) {
            continue;
        }
        call(
            id, {},
            [this, id, &form](const JSONValue& result) {
                if (form.field(id) != nullptr) {
                    apply_live_value(id, ScanCommandModel::value_of_result(result));
                }
            },
            true);
    }
}

//=============================================================================================================

void ScanWindow::apply_live_value(const std::string& id, const JSONValue& value)
{
    const ScanCommand* command = m_commands.find(id);
    const auto slot = m_nodeForms.find(id.substr(0, id.rfind('/') + 1));
    if (command == nullptr || slot == m_nodeForms.end() || slot->second->form->field(id) == nullptr) {
        return;
    }
    ControlDescription control = ScanCommandModel::control_of(*command, value);
    if (slot->second->prefix.starts_with("pipeline/")) {
        control.group.clear();
    }
    m_applyingValues = true;
    update_control(*slot->second->form, control);
    m_applyingValues = false;
}

//=============================================================================================================

void ScanWindow::measure_impedances()
{
    const std::vector<std::string> devices = m_commands.device_names();
    call("device.impedances", JSONObject{{"name", m_openedDevice.empty() && !devices.empty() ? devices.front() : m_openedDevice}}, [this](const JSONValue& result) {
        std::vector<ScanImpedanceView::Electrode> electrodes;
        const ScanStreamData* stream = main_stream();
        for (const JSONValue& e : result["electrodes"].to_array()) {
            ScanImpedanceView::Electrode electrode;
            electrode.name = std::string(e["name"].to_string());
            electrode.kohm = e["ohms"].to_double(0.0) / 1000.0;
            if (stream != nullptr) {
                const int c = stream->index_of(electrode.name);
                if (c >= 0 && stream->channels()[static_cast<std::size_t>(c)].has_position) {
                    electrode.has_position = true;
                    electrode.position = stream->channels()[static_cast<std::size_t>(c)].position;
                }
            }
            electrodes.push_back(std::move(electrode));
        }
        if (!m_impedanceView) {
            m_impedanceView = std::make_unique<ScanImpedanceView>(m_theme);
            m_impedanceView->set_text_metrics(m_metrics.get());
        }
        m_impedanceView->set_electrodes(std::move(electrodes));
        if (m_step != "devices") {
            go_to_step("devices");
        } else {
            show_device_panels();
        }
    });
}

//=============================================================================================================
// Inspector
//=============================================================================================================

void ScanWindow::update_inspector()
{
    if (m_step == "session" || m_step == "devices" || m_setupName.empty()) {
        m_shell.set_inspector({}, {}, false);
        return;
    }
    std::map<std::string, bool> expanded;
    for (const InspectorSection& section : m_shell.inspector_sections()) {
        expanded[section.id] = section.expanded;
    }
    std::vector<InspectorSection> sections;
    // Recording
    const JSONObject recording = m_status["recording"].to_object(JSONObject());
    if (m_step == "record" || m_step == "review") {
        InspectorSection section;
        section.id = "recording";
        section.title = "Recording";
        const std::string state(recording["state"].to_string("idle"));
        section.chip = state == "recording" ? "Recording" : (state == "paused" ? "Paused" : "Not recording");
        section.chip_severity = state == "recording" ? StatusSeverity::Negative : (state == "paused" ? StatusSeverity::Warning : StatusSeverity::Neutral);
        const std::string file = std::filesystem::path(std::string(recording["file"].to_string())).filename().string();
        section.rows = {InspectorRow{"File", file.empty() ? "\xE2\x80\x94" : file, StatusSeverity::Neutral, false, -1.0},
                        InspectorRow{"Duration", scan_clock_text(recording["elapsed"].to_double(0.0)), StatusSeverity::Neutral, true, -1.0},
                        InspectorRow{"Size", scan_bytes_text(recording["bytes"].to_double(0.0)), StatusSeverity::Neutral, true, -1.0}};
        const double free = recording["free_bytes"].to_double(0.0);
        if (free > 0.0) {
            section.rows.push_back(InspectorRow{"Free disk", scan_bytes_text(free), free < 5e9 ? StatusSeverity::Warning : StatusSeverity::Neutral, true, -1.0});
        }
        if (recording["lost"].to_integer(0) > 0) {
            section.rows.push_back(InspectorRow{"Lost samples", std::to_string(recording["lost"].to_integer(0)), StatusSeverity::Warning, true, -1.0});
        }
        sections.push_back(std::move(section));
    }
    // Every node with live parameters, its controls generated from the registry
    std::vector<std::string> nodes = m_commands.parameter_nodes();
    std::ranges::stable_sort(nodes, {}, [this](const std::string& node) {
        const std::string type = node_type(node);
        return type == "evoked_stream" ? 0 : (type == "filter_stream" || type == "noise_reduction_stream" ? 1 : (type == "display_output" || type == "recording_output" ? 9 : 5));
    });
    for (const std::string& node : nodes) {
        const std::string type = node_type(node);
        if (type == "display_output" || type == "recording_output" || (m_step == "check" && type != "filter_stream" && type != "noise_reduction_stream")) {
            continue;
        }
        NodeForm& form = node_form("pipeline/" + node + "/", true);
        InspectorSection section;
        section.id = node;
        const ScanCommand* first = form.ids.empty() ? nullptr : m_commands.find(form.ids.front());
        section.title = first != nullptr && !first->group.empty() ? first->group : node;
        section.chip = m_serviceState == "running" ? "Running" : m_serviceState;
        section.chip_severity = m_serviceState == "running" ? StatusSeverity::Positive : StatusSeverity::Neutral;
        section.client = form.view.get();
        section.client_height = std::min(420.0, 16.0 + 50.0 * static_cast<double>(form.form->fields().size()));
        section.expanded = !expanded.contains(node) ? type == "evoked_stream" || type == "filter_stream" : expanded[node];
        sections.push_back(std::move(section));
    }
    // Signal quality
    InspectorSection quality = quality_section();
    if (!quality.rows.empty()) {
        sections.push_back(std::move(quality));
    }
    // Agents (D40): who may act, since when, granted by whom
    InspectorSection agents;
    agents.id = "agents";
    agents.title = "Automation";
    agents.chip = m_agentsMayAct ? "Agents act" : "Observe only";
    agents.chip_severity = m_agentsMayAct ? StatusSeverity::Warning : StatusSeverity::Positive;
    int connected = 0;
    for (const JSONValue& client : m_status["clients"].to_array()) {
        connected += client["kind"].to_string() == "agent" ? 1 : 0;
    }
    agents.rows = {InspectorRow{"Agents connected", std::to_string(connected), StatusSeverity::Neutral, true, -1.0},
                   InspectorRow{"Access", m_agentsMayAct ? m_grantText : "Observe only (grant in Help \xE2\x80\xBA Agents)", m_agentsMayAct ? StatusSeverity::Warning : StatusSeverity::Neutral,
                                false, -1.0}};
    agents.expanded = expanded.contains("agents") ? expanded["agents"] : false;
    sections.push_back(std::move(agents));
    for (InspectorSection& section : sections) {
        if (expanded.contains(section.id) && section.id != "agents") {
            section.expanded = expanded[section.id];
        }
    }
    m_shell.set_inspector(m_step == "check" ? "Check" : "Session", std::move(sections), true);
}

//=============================================================================================================

InspectorSection ScanWindow::quality_section() const
{
    InspectorSection quality;
    quality.id = "quality";
    quality.title = "Signal quality";
    const ScanStreamData* stream = main_stream();
    if (stream == nullptr) {
        return quality;
    }
    std::string bads;
    int badCount = 0;
    for (const ScanChannel& channel : stream->channels()) {
        if (channel.bad) {
            bads += (bads.empty() ? "" : ", ") + channel.name;
            ++badCount;
        }
    }
    if (bads.size() > 40) {
        bads = bads.substr(0, 38) + "\xE2\x80\xA6";
    }
    quality.rows.push_back(InspectorRow{"Bad channels", badCount == 0 ? "none" : bads, badCount == 0 ? StatusSeverity::Positive : StatusSeverity::Warning, false, -1.0});
    for (const auto& [id, view] : m_views) {
        if (const auto* spectrum = dynamic_cast<const ScanSpectrumView*>(view.get())) {
            for (const ScanChannelType type : {ScanChannelType::EEG, ScanChannelType::Grad}) {
                if (const std::optional<double> noise = spectrum->line_noise_db(type)) {
                    quality.rows.push_back(InspectorRow{std::format("Line noise ({})", type == ScanChannelType::EEG ? "EEG" : "MEG"), std::format("{:+.0f} dB", *noise),
                                                        *noise > 20.0 ? StatusSeverity::Warning : StatusSeverity::Positive, true, -1.0});
                    break;
                }
            }
            break;
        }
    }
    for (const auto& [id, view] : m_views) {
        if (const auto* hpi = dynamic_cast<const ScanHeadPositionView*>(view.get()); hpi && hpi->worst_goodness() >= 0.0) {
            quality.rows.push_back(InspectorRow{"HPI goodness", std::format("{:.3f}", hpi->worst_goodness()), hpi->worst_goodness() >= 0.98 ? StatusSeverity::Positive : StatusSeverity::Warning,
                                                true, std::clamp(hpi->worst_goodness(), 0.0, 1.0)});
        } else if (const auto* optodes = dynamic_cast<const ScanOptodeView*>(view.get())) {
            const int poor = optodes->poor_channels();
            quality.rows.push_back(InspectorRow{"Coupling (SCI < 0.5)", std::format("{} channels", poor), poor > 0 ? StatusSeverity::Warning : StatusSeverity::Positive, true, -1.0});
        }
    }
    const std::int64_t overruns = static_cast<std::int64_t>(stream->overruns());
    // Frames the window skipped because it drew too slowly; the recording keeps every sample
    quality.rows.push_back(InspectorRow{"View frames skipped", std::to_string(overruns), StatusSeverity::Neutral, true, -1.0});
    quality.chip = badCount > 0 ? std::format("{} bad", badCount) : "Good";
    quality.chip_severity = badCount > 0 ? StatusSeverity::Warning : StatusSeverity::Positive;
    return quality;
}

//=============================================================================================================

void ScanWindow::update_inspector_quality()
{
    std::vector<InspectorSection> sections = m_shell.inspector_sections();
    const auto it = std::ranges::find(sections, std::string("quality"), &InspectorSection::id);
    if (it == sections.end()) {
        return;
    }
    InspectorSection quality = quality_section();
    quality.expanded = it->expanded;
    *it = std::move(quality);
    m_shell.set_inspector(m_step == "check" ? "Check" : "Session", std::move(sections), true);
}

//=============================================================================================================

void ScanWindow::show_command_form(const ScanCommand& command)
{
    // The command's parameters as a generated form in the inspector, with a button that runs it
    m_commandId = command.id;
    // The previous form and its view live until the inspector let go of the view; the view goes first, as it
    // unregisters its listener from the form
    const std::unique_ptr<SettingsForm> previousForm = std::move(m_commandForm);
    const std::unique_ptr<FormView> previousView = std::move(m_commandView);
    m_commandForm = std::make_unique<SettingsForm>();
    std::vector<ControlDescription> controls;
    const JSONObject properties = command.params["properties"].to_object(JSONObject());
    for (const std::string& key : properties.keys()) {
        ScanCommand parameter;
        parameter.id = key;
        parameter.label = std::string(properties[key]["title"].to_string(key));
        parameter.description = std::string(properties[key]["description"].to_string());
        parameter.kind = "parameter";
        parameter.params = JSONObject{{"properties", JSONObject{{"value", properties[key]}}}};
        ControlDescription control = ScanCommandModel::control_of(parameter, JSONValue(nullptr));
        if (control.kind == ControlDescription::Kind::Status) {
            control.kind = ControlDescription::Kind::Text;
            control.value = std::string();
        }
        controls.push_back(std::move(control));
    }
    ControlDescription run;
    run.id = "__run";
    run.kind = ControlDescription::Kind::Command;
    run.label = command.label;
    controls.push_back(run);
    add_controls(*m_commandForm, controls);
    m_commandForm->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
        if (key != "__run") {
            return;
        }
        const ScanCommand* target = m_commands.find(m_commandId);
        if (target == nullptr) {
            return;
        }
        JSONObject params;
        const JSONObject properties = target->params["properties"].to_object(JSONObject());
        for (const auto& [name, value] : m_commandForm->values()) {
            if (name == "__run" || !properties.contains(name)) {
                continue;
            }
            ScanCommand parameter;
            parameter.params = JSONObject{{"properties", JSONObject{{"value", properties[name]}}}};
            const JSONValue json = ScanCommandModel::json_of(parameter, value);
            if (!(json.is_string() && json.to_string().empty())) {
                params.insert(name, json);
            }
        }
        call(m_commandId, params, [this](const JSONValue&) {
            ToastMessage toast;
            toast.id = "command";
            toast.title = "Done";
            toast.message = m_commandId;
            toast.severity = StatusSeverity::Positive;
            toast.duration_ms = 2500;
            m_shell.show_toast(toast);
        });
    });
    m_commandView = std::make_unique<FormView>(*m_commandForm, scan_panel_theme(m_theme, true));
    m_commandView->set_text_metrics(m_metrics.get());
    InspectorSection section;
    section.id = "command";
    section.title = command.label;
    section.chip = command.group;
    section.client = m_commandView.get();
    section.client_height = 24.0 + 50.0 * static_cast<double>(controls.size());
    m_shell.set_inspector(command.label, {section}, true);
}

//=============================================================================================================
// Events and setups
//=============================================================================================================

void ScanWindow::update_event_panel()
{
    std::vector<ScanListRow> rows;
    for (auto it = m_events.rbegin(); it != m_events.rend() && rows.size() < 200; ++it) {
        const JSONObject& event = *it;
        const std::string kind(event["kind"].to_string());
        if (kind == "client" || kind == "parameter") {
            continue;
        }
        ScanListRow row;
        row.id = std::to_string(event["sequence"].to_integer());
        row.title = std::string(event["text"].to_string());
        row.detail = kind;
        const std::string time(event["time"].to_string());
        row.badge = time.size() >= 19 ? time.substr(11, 8) : time;
        const std::string severity(event["severity"].to_string());
        row.status = severity == "high" ? StatusSeverity::AlarmHigh : (severity == "medium" ? StatusSeverity::AlarmMedium : StatusSeverity::Neutral);
        row.icon = kind == "marker" ? Icon::Flag
            : kind == "trigger"     ? Icon::Zap
            : kind == "alert"       ? Icon::AlertTriangle
            : kind == "recording"   ? Icon::Record
            : kind == "change"      ? Icon::Sliders
                                    : Icon::Info;
        if (kind == "change" && event["data"]["client"]["kind"].to_string() == "agent") {
            row.icon = Icon::Sparkle;
            row.detail = "agent";
        }
        rows.push_back(std::move(row));
    }
    m_eventPanel->set_rows(std::move(rows));
    m_shell.set_rail(rail_entries(), m_railActive);
}

//=============================================================================================================

void ScanWindow::note_recent_setup(const std::string& file)
{
    if (!m_recent.empty() && m_recent.front() == file) {
        return;
    }
    std::erase(m_recent, file);
    m_recent.insert(m_recent.begin(), file);
    if (m_recent.size() > 8) {
        m_recent.resize(8);
    }
    scan_write_recent_setups(m_recent);
}

//=============================================================================================================

std::string ScanWindow::node_type(const std::string& node) const
{
    for (const JSONValue& n : m_setup["graph"]["nodes"].to_array()) {
        if (n["id"].to_string() == node) {
            return std::string(n["op_type"].to_string());
        }
    }
    return {};
}

//=============================================================================================================

std::string ScanWindow::condition_name(const std::string& comment) const
{
    // Setups name their event codes (attribute "event_names" of an evoked_stream), e.g. 1 = "Auditory left"
    for (const JSONValue& node : m_setup["graph"]["nodes"].to_array()) {
        const JSONObject names = node["attributes"]["event_names"].to_object(JSONObject());
        if (names.contains(comment)) {
            return std::string(names[comment].to_string());
        }
    }
    return comment;
}

//=============================================================================================================

std::string ScanWindow::marker_label(int code) const
{
    std::string name = condition_name(std::to_string(code));
    if (name != std::to_string(code)) {
        return name;
    }
    return code == 1 ? "Standard" : (code == 2 ? "Deviant" : std::format("Event {}", code));
}

//=============================================================================================================

std::string ScanWindow::setup_title() const
{
    const std::string description(m_setup["description"].to_string());
    std::string name = m_setupName;
    std::ranges::replace(name, '_', ' ');
    return name.empty() ? description : name;
}
