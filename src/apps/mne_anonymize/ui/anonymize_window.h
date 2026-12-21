//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     anonymize_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnonymizeWindow: the window of MNE Anonymize on the shared application frame (D49) in the look of the
 *           MNE Scan hub in the violet of its icon - welcome screen, steps, rail, palette, tiles, inspector and
 *           status bar - and the registration of the anonymize.* commands in an application.
 */

#ifndef MNE_ANONYMIZE_WINDOW_H
#define MNE_ANONYMIZE_WINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "anonymize_views.h"

#include <anonymize_session.h>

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
 * @return The description of MNE Anonymize: its program mne_anonymize_gui, title, icon and the violet accent of
 *         its icon.
 *
 * @since 3.0.0
 */
viz::ApplicationDescription anonymize_application_description();

//=============================================================================================================
/**
 * Registers the anonymize.* commands of a session in an application - anonymize.options and anonymize.output with
 * undo and redo - and the session's place in the session document (section "anonymize").
 *
 * @param[in] application   The application.
 * @param[in] session       The session; it outlives the application's commands.
 *
 * @return Nothing, or the registry's error.
 *
 * @since 3.0.0
 */
EngineExpected<void> register_anonymize_commands(viz::Application& application, AnonymizeSession& session);

//=============================================================================================================
/**
 * @brief Fills an ApplicationFrame with the chrome and the views of MNE Anonymize and keeps them with the session.
 * Every action - a step, a welcome card, an option of the inspector, the Write button, a file clicked - runs an
 * anonymize.* command through the registry, so the window, the palette, the control channel, agents and mne_anonymize
 * do the same.
 *
 * @since 3.0.0
 */
class AnonymizeWindow
{
public:
    //=========================================================================================================
    /**
     * @param[in] frame         The frame; the window fills it.
     * @param[in] application   The application.
     * @param[in] session       The session; it outlives the window.
     */
    AnonymizeWindow(viz::ApplicationFrame& frame, viz::Application& application, AnonymizeSession& session);

    ~AnonymizeWindow();

    AnonymizeWindow(const AnonymizeWindow&) = delete;
    AnonymizeWindow& operator=(const AnonymizeWindow&) = delete;

    /** @return The window's state for ui.inspect: tiles shown, file shown, side panel, inspector sections. */
    [[nodiscard]] JSONObject inspect() const;

    //=========================================================================================================
    /**
     * Runs a command of the window's chrome that is no registry command.
     *
     * @param[in] command   E.g. "step.open", "welcome.preset.open", "rail.fields", "dialog.confirm.overwrite".
     *
     * @return Whether it is one of the window's.
     */
    bool chrome_command(const std::string& command);

    /** @return The options generated from anonymize.options. */
    [[nodiscard]] viz::SettingsForm& options_form()
    {
        return *m_optionsForm;
    }

    /** @return The output generated from anonymize.output. */
    [[nodiscard]] viz::SettingsForm& output_form()
    {
        return *m_outputForm;
    }

    /** @return The form with the Write button ("write"). */
    [[nodiscard]] viz::SettingsForm& write_form()
    {
        return *m_writeForm;
    }

    /** @return The fields of the file shown. */
    [[nodiscard]] AnonymizeFieldsFigure& fields()
    {
        return *m_fields;
    }

    /** @return The opened files. */
    [[nodiscard]] AnonymizeFilesFigure& files()
    {
        return *m_files;
    }

private:
    void on_change(AnonymizeSession::Change change);
    void apply_theme(const viz::Theme& theme);
    void run(const std::string& id, const JSONObject& params = {});
    void write();
    void show_tiles(bool shown);
    [[nodiscard]] std::string layout_step() const;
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
    AnonymizeSession& m_session;
    viz::Theme m_theme;
    int m_listener = 0;

    std::unique_ptr<AnonymizeFieldsFigure> m_fields;
    std::unique_ptr<viz::FigureView> m_fieldsView;
    std::unique_ptr<AnonymizeFilesFigure> m_files;
    std::unique_ptr<viz::FigureView> m_filesView;
    std::unique_ptr<AnonymizeLogFigure> m_log;
    std::unique_ptr<viz::FigureView> m_logView;

    std::unique_ptr<viz::SettingsForm> m_optionsForm;
    std::unique_ptr<viz::FormView> m_optionsView;
    std::unique_ptr<viz::SettingsForm> m_outputForm;
    std::unique_ptr<viz::FormView> m_outputView;
    std::unique_ptr<viz::SettingsForm> m_writeForm;
    std::unique_ptr<viz::FormView> m_writeView;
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
    std::vector<std::string> m_optionErrors; // What is wrong with the option typed last; the session keeps its options
};

} // namespace mne

#endif // MNE_ANONYMIZE_WINDOW_H
