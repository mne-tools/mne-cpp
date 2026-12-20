//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     digitize_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    DigitizeWindow: the window of MNE Digitize on the shared application frame (D49) in the teal of its icon -
 *           welcome screen, steps, the head in 3-D, the next point, the list of points, inspector and status bar - and
 *           the registration of the digitize.* commands with undo and redo in an application.
 */

#ifndef MNE_DIGITIZE_WINDOW_H
#define MNE_DIGITIZE_WINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "digitize_scene.h"
#include "digitize_views.h"

#include <digitize_session.h>

#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <memory>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @return The description of MNE Digitize: its program mne_digitize, title, icon and the teal accent of its icon.
 *
 * @since 3.0.0
 */
viz::ApplicationDescription digitize_application_description();

//=============================================================================================================
/**
 * Registers the digitize.* commands of a session in an application, every change of the digitization with undo and
 * redo (the session's history), and the session's place in the session document (section "digitize").
 *
 * @param[in] application   The application.
 * @param[in] session       The session; it outlives the application's commands.
 *
 * @return Nothing, or the registry's error.
 *
 * @since 3.0.0
 */
EngineExpected<void> register_digitize_commands(viz::Application& application, DigitizeSession& session);

//=============================================================================================================
/**
 * @brief Fills an ApplicationFrame with the chrome and the views of MNE Digitize and keeps them with the session.
 * Every action - a step, a welcome card, a button of the inspector, a point clicked - runs a digitize.* command through
 * the registry, so the window, the palette, the control channel and agents do the same. The window polls the
 * digitizer in every frame.
 *
 * @since 3.0.0
 */
class DigitizeWindow
{
public:
    //=========================================================================================================
    /**
     * @param[in] frame         The frame; the window fills it.
     * @param[in] application   The application.
     * @param[in] session       The session; it outlives the window.
     */
    DigitizeWindow(viz::ApplicationFrame& frame, viz::Application& application, DigitizeSession& session);

    ~DigitizeWindow();

    DigitizeWindow(const DigitizeWindow&) = delete;
    DigitizeWindow& operator=(const DigitizeWindow&) = delete;

    /** @return The window's state for ui.inspect: step, tiles shown, point selected, side panel, inspector, scene. */
    [[nodiscard]] JSONObject inspect() const;

    //=========================================================================================================
    /**
     * Runs a command of the window's chrome that is no registry command.
     *
     * @param[in] command   E.g. "step.fiducials", "welcome.preset.simulated", "rail.help", "point.repeat".
     *
     * @return Whether it is one of the window's.
     */
    bool chrome_command(const std::string& command);

    /** @return The head in 3-D. */
    [[nodiscard]] DigitizeScene& scene()
    {
        return *m_scene;
    }

    /** @return The next point. */
    [[nodiscard]] DigitizeNextFigure& next()
    {
        return *m_next;
    }

    /** @return The list of points. */
    [[nodiscard]] DigitizePointsFigure& points()
    {
        return *m_points;
    }

    /** @return The form with the actions of the digitizer ("take", "verify", "connect", "disconnect"). */
    [[nodiscard]] viz::SettingsForm& actions_form()
    {
        return *m_actionsForm;
    }

    /** @return The form of the montage and the coils, generated from digitize.montage and digitize.hpi_coils. */
    [[nodiscard]] viz::SettingsForm& setup_form()
    {
        return *m_setupForm;
    }

    /** @return The form of the point selected ("repeat", "remove", "skip"). */
    [[nodiscard]] viz::SettingsForm& point_form()
    {
        return *m_pointForm;
    }

private:
    void on_change(DigitizeSession::Change change);
    void apply_theme(const viz::Theme& theme);
    void run(const std::string& id, const JSONObject& params = {});
    void show_tiles(bool shown);
    void select(const std::string& label);
    [[nodiscard]] std::string current_step() const;
    void build_forms();
    void read_forms();
    void update_identity();
    void update_steps();
    void update_welcome();
    void update_status();
    void update_inspector();
    void show_side_panel(const std::string& id);
    [[nodiscard]] std::vector<viz::RailEntry> rail_entries() const;

    viz::ApplicationFrame& m_frame;
    viz::Application& m_application;
    DigitizeSession& m_session;
    viz::Theme m_theme;
    int m_listener = 0;

    std::unique_ptr<DigitizeScene> m_scene;
    std::unique_ptr<DigitizeNextFigure> m_next;
    std::unique_ptr<viz::FigureView> m_nextView;
    std::unique_ptr<DigitizePointsFigure> m_points;
    std::unique_ptr<viz::FigureView> m_pointsView;

    std::unique_ptr<viz::SettingsForm> m_actionsForm;
    std::unique_ptr<viz::FormView> m_actionsView;
    std::unique_ptr<viz::SettingsForm> m_setupForm;
    std::unique_ptr<viz::FormView> m_setupView;
    std::unique_ptr<viz::SettingsForm> m_pointForm;
    std::unique_ptr<viz::FormView> m_pointView;
    /** A panel of the dock: its form and the view of it, which goes first. */
    struct PanelContent
    {
        std::unique_ptr<viz::SettingsForm> form;
        std::unique_ptr<viz::FormView> view;
    };
    std::map<std::string, PanelContent> m_panels; // The panels of the dock by id
    std::string m_sidePanel;                      // The panel shown last
    std::vector<std::string> m_recent;
    bool m_tilesShown = false;
    bool m_applying = false;
};

} // namespace mne

#endif // MNE_DIGITIZE_WINDOW_H
