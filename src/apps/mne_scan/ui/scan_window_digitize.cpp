//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_window_digitize.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Digitize step of the MNE Scan window (D59): the views of MNE Digitize on a mirror of the service's
 *           digitization, and the digitize.* commands of the service.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "scan_window.h"
#include "scan_window_private.h"
#include <digitize_scene.h>
#include <digitize_session.h>
#include <digitize_templates.h>
#include <digitize_views.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <array>
#include <filesystem>
#include <format>
#include <functional>
#include <optional>
#include <vector>
#include <string_view>
#include <utility>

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

/** How often the window asks the service for its digitization and stylus while the Digitize step is shown, ms. */
constexpr std::int64_t kDigitizePoll = 100;

/** The tiles of the Digitize step. */
constexpr std::array<const char*, 3> kDigitizeTiles{"digitize_head", "digitize_next", "digitize_points"};

/** @return "1 point" or "3 points". */
std::string count_text(int count, std::string_view one, std::string_view many)
{
    return std::format("{} {}", count, count == 1 ? one : many);
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void ScanWindow::enter_digitize()
{
    if (!m_digitizeMirror) {
        m_digitizeMirror = std::make_unique<DigitizeSession>();
        m_digitizeMirror->ensure_surface();
        const Dispatcher dispatcher = [this](std::function<void()> task) {
            post(std::move(task));
        };
        m_digitizeScene = std::make_unique<DigitizeScene>(*m_digitizeMirror, dispatcher);
        m_digitizeScene->view().set_text_metrics(m_metrics.get());
        m_digitizeScene->set_theme(m_theme);
        m_digitizeNext = std::make_unique<DigitizeNextFigure>(*m_digitizeMirror);
        m_digitizeNextView = std::make_unique<FigureView>(*m_digitizeNext, m_theme);
        m_digitizePoints = std::make_unique<DigitizePointsFigure>(*m_digitizeMirror);
        m_digitizePointsView = std::make_unique<FigureView>(*m_digitizePoints, m_theme);
        for (FigureView* view : {m_digitizeNextView.get(), m_digitizePointsView.get()}) {
            view->set_text_metrics(m_metrics.get());
            view->set_background(m_theme.surface);
        }
        m_digitizeNext->set_theme(m_theme);
        m_digitizePoints->set_theme(m_theme);
        m_digitizePoints->set_click_handler([this](const std::string& label) { on_digitize_action("digitize.select." + label); });
        m_digitizeMirror->add_listener([this](DigitizeSession::Change change) {
            m_digitizeScene->update(change);
            m_digitizeNext->refresh();
            if (change == DigitizeSession::Change::Stylus || change == DigitizeSession::Change::View) {
                return;
            }
            if (!m_digitizePoints->selected().empty() && !m_digitizeMirror->digitization().find(m_digitizePoints->selected())) {
                m_digitizePoints->set_selected(std::string());
            }
            m_digitizePoints->refresh();
            update_digitize_form();
            if (m_step == "digitize") {
                update_inspector();
                update_steps();
            }
        });

        m_digitizeForm = std::make_unique<SettingsForm>();
        m_digitizeForm->add_flag("connected");
        m_digitizeForm->add_flag("selected");
        const auto action = [this](const char* key, const char* label, const char* visible, bool secondary) {
            SettingField field;
            field.key = key;
            field.kind = SettingField::Kind::Action;
            field.label = label;
            field.visible_if = visible;
            field.secondary = secondary;
            m_digitizeForm->add(std::move(field));
        };
        action("connect_simulated", "Connect simulated digitizer", "!connected", false);
        action("connect_polhemus", "Connect Polhemus Fastrak", "!connected", true);
        action("take", "Take point", "connected", false);
        action("take_all", "Take every point", "connected", true);
        action("verify", "Check reference sensor", "connected", true);
        action("repeat", "Take again", "selected", true);
        action("remove", "Remove", "selected", true);
        action("load", "Use digitization of file\xE2\x80\xA6", "", true);
        action("save", "Save digitization\xE2\x80\xA6", "", true);
        action("disconnect", "Disconnect digitizer", "connected", true);
        action("check", "Continue to Check", "", false);
        m_digitizeForm->add_listener([this](const std::string& key, const std::optional<SettingValue>&) {
            // The form may change while the command runs
            post([this, key]() { on_digitize_action(key); });
        });
        m_digitizeFormView = std::make_unique<FormView>(*m_digitizeForm, scan_panel_theme(m_theme, true));
        m_digitizeFormView->set_text_metrics(m_metrics.get());
    }
    for (const char* id : kDigitizeTiles) {
        if (m_workspace.tile(id) != nullptr) {
            m_workspace.remove_tile(id);
        }
    }
    const auto tile_of = [](const char* id, const char* title, Icon icon, RenderSurfaceClient* client) {
        WorkbenchTile tile;
        tile.id = id;
        tile.title = title;
        tile.icon = icon;
        tile.client = client;
        tile.closable = false;
        return tile;
    };
    m_workspace.add_tile(tile_of("digitize_head", "Head", Icon::Head, &m_digitizeScene->view()));
    m_workspace.add_tile(tile_of("digitize_next", "Next point", Icon::Target, m_digitizeNextView.get()), "digitize_head", DockSide::Right);
    m_workspace.add_tile(tile_of("digitize_points", "Points", Icon::Notes, m_digitizePointsView.get()), "digitize_next", DockSide::Bottom);
    update_digitize_form();
    m_digitizePolled = -kDigitizePoll;
    refresh_digitization(m_now);
}

//=============================================================================================================

void ScanWindow::refresh_digitization(std::int64_t now_ms)
{
    if (m_step != "digitize" || !m_digitizeMirror) {
        return;
    }
    refresh_helmet(now_ms);
    if (m_digitizePending || now_ms - m_digitizePolled < kDigitizePoll) {
        return;
    }
    m_digitizePending = true;
    m_digitizePolled = now_ms;
    m_link.call("digitize.session", JSONObject{{"since", static_cast<std::int64_t>(m_digitizeMirror->revision())}}, [this](const CommandOutcome& outcome) {
        m_digitizePending = false;
        if (outcome && m_digitizeMirror) {
            static_cast<void>(m_digitizeMirror->mirror(outcome->to_object()));
        }
    });
}

//=============================================================================================================

void ScanWindow::refresh_helmet(std::int64_t now_ms)
{
    // The MEG helmet around the head, where the newest fit of the head position puts it
    const std::string node = result_node("head_position");
    if (node.empty() || m_helmetPending || now_ms - m_helmetPolled < 1000 || m_helmetSystem == "none") {
        return;
    }
    m_helmetPending = true;
    m_helmetPolled = now_ms;
    if (m_helmetSystem.empty()) {
        m_link.call("stream.info", JSONObject{{"node", node}}, [this](const CommandOutcome& outcome) {
            m_helmetPending = false;
            std::vector<int> coils;
            if (outcome) {
                for (const JSONValue& channel : (*outcome)["channels"].to_array()) {
                    if (channel["type"].to_string() == "grad" || channel["type"].to_string() == "mag") {
                        coils.push_back(static_cast<int>(channel["coil_type"].to_integer(0)));
                    }
                }
            }
            const std::string system = meg_helmet_system(coils);
            m_helmetSystem = system.empty() ? std::string("none") : system;
        });
        return;
    }
    m_link.call("observe.result", JSONObject{{"node", node}, {"name", "head_position"}}, [this](const CommandOutcome& outcome) {
        m_helmetPending = false;
        if (!outcome || !m_digitizeScene) {
            return;
        }
        const JSONObject summary = (*outcome)["summary"].to_object();
        const std::int64_t version = summary["version"].to_integer(0);
        const JSONArray& values = summary["dev_head_t"].to_array();
        if (version == m_helmetVersion || values.size() != 16) {
            return;
        }
        m_helmetVersion = version;
        Eigen::Matrix4d transform;
        for (int i = 0; i < 16; ++i) {
            transform(i / 4, i % 4) = values.at(static_cast<std::size_t>(i)).to_double();
        }
        Expected<DigitizeHelmet> helmet = meg_helmet_surface(m_helmetSystem, transform);
        m_digitizeScene->set_helmet(helmet ? std::optional<DigitizeHelmet>(std::move(*helmet)) : std::nullopt);
    });
}

//=============================================================================================================

void ScanWindow::run_digitize(const std::string& id, JSONObject params)
{
    call(id, std::move(params), [this](const JSONValue&) {
        // The change shows with the next answer of digitize.session, at once
        m_digitizePolled = m_now - kDigitizePoll;
        refresh_digitization(m_now);
    });
}

//=============================================================================================================

void ScanWindow::on_digitize_action(const std::string& key)
{
    const std::string selected = m_digitizePoints ? m_digitizePoints->selected() : std::string();
    if (key.starts_with("digitize.select.")) {
        // A point clicked in the list, or named by the command: selected, or no longer
        const std::string label = key.substr(16);
        m_digitizePoints->set_selected(selected == label ? std::string() : label);
        m_digitizePoints->refresh();
        update_digitize_form();
        update_inspector();
    } else if (key == "connect_simulated") {
        // The simulated stylus touches the head of the recording the setup replays, if it does, or a head made of the
        // montage
        JSONObject params{{"device", "simulated"}};
        const auto path_of = [](std::string_view uri) {
            return uri.starts_with("fiff://") ? std::string(uri.substr(7, uri.find('?') == std::string_view::npos ? std::string_view::npos : uri.find('?') - 7)) : std::string();
        };
        for (const JSONValue& source : m_setup["sources"].to_array()) {
            const std::string replayed = path_of(source["attributes"]["uri"].to_string());
            for (const JSONValue& device : m_status["devices"].to_array()) {
                const std::string file = path_of(device["uri"].to_string());
                if (!replayed.empty() && file.ends_with(replayed) && !params.contains("head")) {
                    params.insert("head", file);
                }
            }
        }
        call("digitize.connect", params, [this, head = std::string(params["head"].to_string())](const JSONValue&) {
            // The electrodes of that recording are the montage; none when it has none
            if (head.empty()) {
                run_digitize("digitize.montage", JSONObject{{"montage", "standard_1020"}});
                return;
            }
            m_link.call("digitize.montage", JSONObject{{"file", head}}, [this](const CommandOutcome& outcome) {
                if (!outcome) {
                    run_digitize("digitize.montage", JSONObject{{"montage", "none"}});
                } else {
                    run_digitize("digitize.status");
                }
            });
        });
    } else if (key == "connect_polhemus") {
        run_digitize("digitize.connect", JSONObject{{"device", "polhemus://"}});
    } else if (key == "disconnect") {
        run_digitize("digitize.disconnect");
    } else if (key == "take") {
        run_digitize("digitize.take");
    } else if (key == "take_all") {
        run_digitize("digitize.take", JSONObject{{"count", 1000}});
    } else if (key == "verify") {
        run_digitize("digitize.verify", JSONObject{{"label", "Nasion"}});
    } else if (key == "load" || key == "save") {
        if (const RegistryCommand* command = m_commands.find(key == "load" ? "digitize.load" : "digitize.save")) {
            show_command_form(*command);
        }
    } else if ((key == "repeat" || key == "remove") && !selected.empty()) {
        run_digitize("digitize." + key, JSONObject{{"label", selected}});
    } else if (key == "check") {
        go_to_step("check");
    }
}

//=============================================================================================================

void ScanWindow::update_digitize_form()
{
    if (!m_digitizeForm || !m_digitizeMirror) {
        return;
    }
    const HeadDigitization& digitization = m_digitizeMirror->digitization();
    const std::string device = m_digitizeMirror->device();
    const bool connected = !device.empty();
    const std::string selected = m_digitizePoints->selected();
    m_digitizeForm->set_value("connected", connected);
    m_digitizeForm->set_value("selected", !selected.empty());
    m_digitizeForm->set_label("take", std::format("Take {}", digitization.next_target().label));
    m_digitizeForm->set_enabled("take_all", device == "simulated");
    m_digitizeForm->set_enabled("verify", digitization.count(FIFFV_POINT_CARDINAL) == 3);
    m_digitizeForm->set_enabled("save", digitization.reference_to_head().has_value());
    m_digitizeForm->set_label("repeat", std::format("Take {} again", selected));
    m_digitizeForm->set_label("remove", std::format("Remove {}", selected));
}

//=============================================================================================================

std::vector<InspectorSection> ScanWindow::digitize_sections() const
{
    std::vector<InspectorSection> sections;
    if (!m_digitizeMirror) {
        return sections;
    }
    const HeadDigitization& digitization = m_digitizeMirror->digitization();
    const std::string device = m_digitizeMirror->device();

    InspectorSection points;
    points.id = "digitization";
    points.title = "Digitization";
    const bool frame = digitization.reference_to_head().has_value();
    points.chip = digitization.complete() ? "Complete" : (frame ? "Head frame" : "Optional");
    points.chip_severity = digitization.complete() ? StatusSeverity::Positive : (frame ? StatusSeverity::Info : StatusSeverity::Neutral);
    const int electrodes = static_cast<int>(digitization.montage().electrodes.size());
    points.rows = {InspectorRow{"Fiducials", std::format("{} of 3", digitization.count(FIFFV_POINT_CARDINAL)), StatusSeverity::Neutral, true, -1.0},
                   InspectorRow{"HPI coils", std::format("{} of {}", digitization.count(FIFFV_POINT_HPI), digitization.hpi_count()), StatusSeverity::Neutral, true, -1.0},
                   InspectorRow{"EEG electrodes", std::format("{} of {}", digitization.count(FIFFV_POINT_EEG), electrodes), StatusSeverity::Neutral, true, -1.0},
                   InspectorRow{"Head shape", count_text(digitization.count(FIFFV_POINT_EXTRA), "point", "points"), StatusSeverity::Neutral, true, -1.0},
                   InspectorRow{"Montage", digitization.montage().name, StatusSeverity::Neutral, false, -1.0}};
    for (const DigitizationWarning& warning : digitization.warnings()) {
        points.rows.push_back(InspectorRow{warning.label.empty() ? std::string("Check") : warning.label, warning.message, StatusSeverity::Warning, false, -1.0});
    }
    if (!frame) {
        // D36: digitizing is optional, the recording then keeps the device's points
        points.rows.push_back(InspectorRow{"Without it",
                                           "The recording keeps the device's digitizer points and head position; MEG source analysis needs the fiducials, the HPI coils "
                                           "and a fit of the head position.",
                                           StatusSeverity::Info, false, -1.0});
    }
    sections.push_back(std::move(points));

    InspectorSection digitizer;
    digitizer.id = "digitizer";
    digitizer.title = "Digitizer";
    digitizer.chip = device.empty() ? "Not connected" : (device == "simulated" ? "Simulated" : "Polhemus Fastrak");
    digitizer.chip_severity = device.empty() ? StatusSeverity::Neutral : StatusSeverity::Positive;
    digitizer.rows = {InspectorRow{"Device", device.empty() ? std::string("\xE2\x80\x94") : m_digitizeMirror->device_description(), StatusSeverity::Neutral, false, -1.0},
                      InspectorRow{"Next point", digitization.next_target().label, StatusSeverity::Neutral, false, -1.0}};
    digitizer.client = m_digitizeFormView.get();
    const auto shown = std::ranges::count_if(m_digitizeForm->fields(), [this](const SettingField& field) { return m_digitizeForm->is_visible(field.key); });
    digitizer.client_height = 16.0 + 40.0 * static_cast<double>(shown);
    sections.push_back(std::move(digitizer));

    return sections;
}

//=============================================================================================================

void ScanWindow::apply_digitize_theme()
{
    if (!m_digitizeMirror) {
        return;
    }
    for (FigureView* view : {m_digitizeNextView.get(), m_digitizePointsView.get()}) {
        view->set_theme(m_theme);
        view->set_background(m_theme.surface);
    }
    m_digitizeNext->set_theme(m_theme);
    m_digitizePoints->set_theme(m_theme);
    m_digitizeScene->set_theme(m_theme);
    m_digitizeFormView->set_theme(scan_panel_theme(m_theme, true));
}

//=============================================================================================================

JSONObject ScanWindow::inspect_digitize() const
{
    if (!m_digitizeMirror) {
        return JSONObject();
    }
    const HeadDigitization& digitization = m_digitizeMirror->digitization();
    const JSONObject scene = m_digitizeScene->inspect();
    return JSONObject{{"device", m_digitizeMirror->device()},
                      {"revision", static_cast<std::int64_t>(m_digitizeMirror->revision())},
                      {"montage_electrodes", static_cast<std::int64_t>(digitization.montage().electrodes.size())},
                      {"points", static_cast<std::int64_t>(digitization.points().size())},
                      {"next", digitization.next_target().label},
                      {"head_frame", digitization.reference_to_head().has_value()},
                      {"complete", digitization.complete()},
                      {"selected", m_digitizePoints->selected()},
                      {"helmet", scene.contains("helmet")},
                      {"scene", scene}};
}
