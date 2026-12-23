//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    BrowseWindow: the chrome and views of MNE Browse on the shared application frame - the steps of
 *           mne_browse_raw's workflow, the rail, the inspector, the status bar, the event strip and the tiles.
 */

#ifndef MNE_BROWSE_WINDOW_H
#define MNE_BROWSE_WINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "browse_analysis.h"
#include "browse_commands.h"
#include "browse_views.h"

#include <browse_session.h>

#include <mne/base/base.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Fills an ApplicationFrame with the chrome and views of MNE Browse and keeps them with the session. Every
 * action of the chrome - a step, a card of the welcome screen, a control of a panel, a click on a channel name, a
 * quick control of a tile - runs a browse.* command through the registry, as the control channel and agents do.
 *
 * The rail holds the tools usable in every step - Recording (the file actions), Channels, Events and SSP - and, in a
 * step with settings of its own (Filter, Average, Covariance, Save), an entry named after the step; a step whose panel
 * is a tool (Data, Channels, Events, SSP) shows and highlights that tool, so no two entries show the same panel. The
 * inspector is titled after the recording's file and shows what is in it.
 *
 * @since 3.0.0
 */
class BrowseWindow
{
public:
    //=========================================================================================================
    /**
     * @param[in] frame         The frame; the window fills it.
     * @param[in] application   The application.
     * @param[in] session       The session; it outlives the window.
     * @param[in] commands      The commands; they outlive the window.
     *
     * @since 3.0.0
     */
    BrowseWindow(viz::ApplicationFrame& frame, viz::Application& application, BrowseSession& session, BrowseCommands& commands);

    ~BrowseWindow();

    BrowseWindow(const BrowseWindow&) = delete;
    BrowseWindow& operator=(const BrowseWindow&) = delete;

    /** @return The window's state for ui.inspect: tiles, step, side panel, loaded samples, views. @since 3.0.0 */
    [[nodiscard]] JSONObject inspect() const;

    //=========================================================================================================
    /**
     * Runs a command of the window's chrome that is no registry command.
     *
     * @param[in] command   E.g. "step.filter", "welcome.preset.sample", "rail.events", "status.theme".
     *
     * @return Whether it is one of the window's.
     *
     * @since 3.0.0
     */
    bool chrome_command(const std::string& command);

    /** @return The traces. @since 3.0.0 */
    [[nodiscard]] BrowseTraces& traces() noexcept
    {
        return *m_traces;
    }

    /** @return The spectrum and the topography the Probe and Select span tools show. @since 3.0.0 */
    [[nodiscard]] const BrowseAnalysis& analysis() const noexcept
    {
        return *m_analysis;
    }

private:
    void on_change(BrowseSession::Change change);
    void on_step(const std::string& step);
    void apply_theme(const viz::Theme& theme);
    void run(const std::string& id, const JSONObject& params = {});
    void find_events();
    void apply_filter_edit(const JSONObject& params);
    bool ask_first(const std::string& id, const JSONObject& params);
    [[nodiscard]] std::vector<viz::InspectorRow> unsaved_rows() const;
    void show_tiles(bool shown);
    void update_tiles();
    void update_identity();
    void update_steps();
    void update_welcome();
    void update_status();
    void on_job(const viz::JobStatus& job);
    void show_status();
    void update_health();
    void update_inspector();
    void update_event_strip();
    void show_side_panel(const std::string& id, bool toggle);
    void refresh_side_panel();
    void build_events_form();
    void build_projector_form();
    void set_up_tools();
    void analyse(const std::string& what, int first, int last, int row);
    void span_action(const std::string& action);
    [[nodiscard]] std::unique_ptr<viz::SettingsForm> side_form(const std::string& id, std::string& title);
    [[nodiscard]] JSONArray conditions_of_form() const;
    [[nodiscard]] std::vector<viz::RailEntry> rail_entries() const;

    viz::ApplicationFrame& m_frame;
    viz::Application& m_application;
    BrowseSession& m_session;
    BrowseCommands& m_commands;
    viz::Theme m_theme;
    int m_listener = 0;
    int m_jobListener = 0;
    std::string m_jobId;
    std::string m_jobLabel;
    int m_epochsRead = 0;
    std::shared_ptr<std::atomic<bool>> m_cancelAnalysis;
    std::vector<viz::StatusItem> m_statusItems;

    std::unique_ptr<BrowseTraces> m_traces;
    std::unique_ptr<BrowseAnalysis> m_analysis;
    std::unique_ptr<BrowseEvokedFigure> m_evoked;
    std::unique_ptr<viz::FigureView> m_evokedView;
    std::unique_ptr<BrowseTopographyFigure> m_topography;
    std::unique_ptr<viz::FigureView> m_topographyView;
    std::unique_ptr<BrowseFilterFigure> m_filter;
    std::unique_ptr<viz::FigureView> m_filterView;
    std::unique_ptr<BrowseCovarianceFigure> m_covariance;
    std::unique_ptr<viz::FigureView> m_covarianceView;
    std::unique_ptr<viz::SettingsForm> m_eventsForm;
    std::unique_ptr<viz::FormView> m_eventsView;
    std::unique_ptr<viz::SettingsForm> m_projectorForm;
    std::unique_ptr<viz::FormView> m_projectorView;
    std::unique_ptr<viz::SettingsForm> m_sideForm;
    std::unique_ptr<viz::FormView> m_sideView;
    std::unique_ptr<viz::SettingsForm> m_helpForm; // The Help panel of the dock
    std::unique_ptr<viz::FormView> m_helpView;
    std::string m_sidePanel;
    std::vector<std::string> m_recent;
    bool m_tilesShown = false;
    bool m_applyingForm = false;
    std::pair<std::string, JSONObject> m_pending;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
    std::optional<JSONObject> m_pendingFilter;
    std::string m_filterError;     /**< Why the last change in the Filter step was not made; empty if it was. */
    std::string m_averageError;    /**< Why the last change of the epochs in the Average step was not made; empty if it was. */
    std::string m_conditionsError; /**< Why the last change of the conditions in the Average step was not made; empty if it was. */
};

} // namespace mne

#endif // MNE_BROWSE_WINDOW_H
