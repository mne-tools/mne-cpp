//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_window.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    AnalyzeWindow: the window of MNE Analyze on the shared application frame (D49, D55) in the look of the
 *           MNE Scan hub - welcome screen, the cookbook's steps, rail, palette, tiles, inspector and status bar in the
 *           magenta of the MNE Analyze icon - with its views: the brain, the multimodal scene of MNE Inspect, the MRI
 *           viewer, the evoked responses, the raw data and the File contents tile.
 */

#ifndef MNE_ANALYZE_WINDOW_H
#define MNE_ANALYZE_WINDOW_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_brain_scene.h"
#include "analyze_tools.h"
#include "analyze_views.h"

#include <analyze_session.h>

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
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

class AnalyzeWindow;

//=============================================================================================================
/**
 * @brief What an application adds to the window of MNE Analyze's views beside them, e.g. MNE Inspect its library
 * (T27.2): tiles, cards of the welcome screen, rail entries with their side panels, sections of the inspector,
 * commands of the chrome and its state in ui.inspect. Every hook but tiles() and has_content() adds nothing by
 * default.
 *
 * @since 3.0.0
 */
class AnalyzeWindowExtension
{
public:
    virtual ~AnalyzeWindowExtension() = default;

    /** @param[in] window The window it is part of; it calls AnalyzeWindow::refresh() when its content changed. @since 3.0.0 */
    virtual void attach(AnalyzeWindow& window) = 0;

    /** @return Its tiles, in the order they are added; their clients outlive the window's use of them. @since 3.0.0 */
    [[nodiscard]] virtual std::vector<viz::WorkbenchTile> tiles() = 0;

    /** @return Whether it has something to show, so the tiles are shown though nothing is open. @since 3.0.0 */
    [[nodiscard]] virtual bool has_content() const = 0;

    /** @return Cards of the welcome screen before the profile's ("welcome.preset.<id>"). @since 3.0.0 */
    [[nodiscard]] virtual std::vector<viz::PresetCard> welcome_cards() const
    {
        return {};
    }

    /** @return Entries of the rail before Files ("rail.<id>"). @since 3.0.0 */
    [[nodiscard]] virtual std::vector<viz::RailEntry> rail_entries() const
    {
        return {};
    }

    //=========================================================================================================
    /**
     * @param[in] id    A rail entry.
     *
     * @return The title and the content of its side panel; nothing for an entry not its own.
     *
     * @since 3.0.0
     */
    virtual std::optional<std::pair<std::string, viz::RenderSurfaceClient*>> side_panel(const std::string& id)
    {
        static_cast<void>(id);
        return std::nullopt;
    }

    /** @return Sections of the inspector before the window's own. @since 3.0.0 */
    [[nodiscard]] virtual std::vector<viz::InspectorSection> inspector_sections()
    {
        return {};
    }

    /** @return The inspector's title while it shows something of its own; empty otherwise. @since 3.0.0 */
    [[nodiscard]] virtual std::string inspector_title() const
    {
        return {};
    }

    /** @param[in] command A command of the chrome. @return Whether it is its own and was run. @since 3.0.0 */
    virtual bool chrome_command(const std::string& command)
    {
        static_cast<void>(command);
        return false;
    }

    /** @return Its state in ui.inspect. @since 3.0.0 */
    [[nodiscard]] virtual JSONObject inspect() const
    {
        return {};
    }

    /** @param[in] theme The theme now. @since 3.0.0 */
    virtual void apply_theme(const viz::Theme& theme)
    {
        static_cast<void>(theme);
    }
};

//=============================================================================================================
/**
 * @brief What an application on the core and the views of MNE Analyze shows of them: MNE Analyze with the cookbook,
 * or MNE Inspect, the quick viewer without it (D62).
 *
 * @since 3.0.0
 */
struct AnalyzeWindowProfile
{
    std::string title{"MNE Analyze"}; /**< The application's name in the window. */
    /** What it is for, under the welcome screen's title and in its About panel. */
    std::string summary{"Source analysis of MEG and EEG along the MNE cookbook - from the subject's anatomy to source estimates on the cortex - and an "
                        "inspector of every file MNE reads."};
    bool cookbook = true;                        /**< The cookbook's steps with their side panels, its rail entry and the movie export; false for a viewer. */
    bool find_subject = false;                   /**< Whether a file opened while no subject is open also opens the subject it lies beside (analyze_subject_beside()). */
    std::vector<std::string> file_actions{};     /**< Registry commands offered under the opened files, e.g. handing them over to another application. */
    AnalyzeWindowExtension* extension = nullptr; /**< What the application adds to the window; it outlives the window. @since 3.0.0 */
    std::string layout{};                        /**< Explicit TileLayout JSON; empty for the cookbook's steps or the viewer's content-based arrangement. @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief Fills an ApplicationFrame with the chrome and the views of MNE Analyze and keeps them with the session.
 *
 * Every action of the chrome - a step, a card or recent session of the welcome screen, a control of the inspector, a
 * pick in the brain or the MRI - runs an analyze.* command through the registry, so the window, the palette, the
 * control channel and agents do the same. The window outlives its frame: it never touches the frame after the frame
 * is gone.
 *
 * @since 3.0.0
 */
class AnalyzeWindow
{
public:
    //=========================================================================================================
    /**
     * @param[in] frame         The frame; the window fills it.
     * @param[in] application   The application.
     * @param[in] session       The session; it outlives the window.
     * @param[in] profile       What the window shows: MNE Analyze's by default.
     */
    AnalyzeWindow(viz::ApplicationFrame& frame, viz::Application& application, AnalyzeSession& session, AnalyzeWindowProfile profile = {});

    ~AnalyzeWindow();

    AnalyzeWindow(const AnalyzeWindow&) = delete;
    AnalyzeWindow& operator=(const AnalyzeWindow&) = delete;

    //=========================================================================================================
    /**
     * Opens files of any kind and FreeSurfer subject folders as the command line and files dropped on the window
     * do: a subject folder with analyze.subject.open, every other path with analyze.file.open, in their order; with
     * AnalyzeWindowProfile::find_subject a file's subject too while none is open. What fails is reported in a toast.
     *
     * @param[in] paths     The files and folders.
     *
     * @return How many of them opened.
     *
     * @since 3.0.0
     */
    std::size_t open_paths(const std::vector<std::filesystem::path>& paths);

    //=========================================================================================================
    /**
     * Shows what the profile's extension has now: its tiles (with the views when it has content though nothing is
     * open), the welcome screen, the rail and the inspector.
     *
     * @since 3.0.0
     */
    void refresh();

    /** @return What the window shows. @since 3.0.0 */
    [[nodiscard]] const AnalyzeWindowProfile& profile() const
    {
        return m_profile;
    }

    /** @return The window's state for ui.inspect: tiles shown, step, scenes, MRI, evoked, inspector sections. */
    [[nodiscard]] JSONObject inspect() const;

    /** @return The brain scene. */
    [[nodiscard]] AnalyzeBrainScene& brain()
    {
        return *m_brain;
    }

    /** @return The multimodal scene of MNE Inspect. */
    [[nodiscard]] AnalyzeBrainScene& multimodal()
    {
        return *m_multimodal;
    }

    /** @return The MRI viewer. */
    [[nodiscard]] AnalyzeMriFigure& mri()
    {
        return *m_mriFigure;
    }

    /** @return The form of the Anatomy step's side panel; nullptr while it is not shown. */
    [[nodiscard]] viz::SettingsForm* anatomy_form()
    {
        return m_sidePanel == "anatomy" ? m_anatomyForm.get() : nullptr;
    }

    /** @return The form of the Alignment step's side panel; nullptr while it is not shown. */
    [[nodiscard]] viz::SettingsForm* alignment_form()
    {
        return m_sidePanel == "alignment" ? m_alignmentForm.get() : nullptr;
    }

    /**
     * @return The form of the side panel of a step of A4 and A5 (Forward, Covariance, Inverse, Labels, Morph, Movie,
     *         Dipoles); nullptr while none is shown.
     *
     * @since 3.0.0
     */
    [[nodiscard]] viz::SettingsForm* cookbook_form()
    {
        return m_sidePanel.starts_with("cookbook.") ? m_stepForm.get() : nullptr;
    }

    /** @return The selected branch's editing controls, once the History panel has opened. @since 3.0.0 */
    [[nodiscard]] viz::SettingsForm* history_form()
    {
        return m_historyForm.get();
    }

    /** @return The tile of the dipoles over time. @since 3.0.0 */
    [[nodiscard]] const AnalyzeDipoleFigure& dipole_courses() const
    {
        return *m_dipoleFigure;
    }

    /** @return The label time courses tile. @since 3.0.0 */
    [[nodiscard]] const AnalyzeLabelFigure& labels() const
    {
        return *m_labelFigure;
    }

    /** @return The MRI fiducial a click on the scalp or in the MRI sets: "lpa", "nasion", "rpa", or empty for none. */
    [[nodiscard]] const std::string& picking_fiducial() const
    {
        return m_pickFiducial;
    }

    /** @return The evoked responses. */
    [[nodiscard]] AnalyzeEvokedFigure& evoked()
    {
        return *m_evokedFigure;
    }

    //=========================================================================================================
    /**
     * Runs a command of the window's chrome that is no registry command.
     *
     * @param[in] command   E.g. "step.results", "welcome.preset.sample", "rail.files", "status.theme", or "view.select.<id>", which
     *                      opens the list of the select box of a command of the inspector's View section.
     *
     * @return Whether it is one of the window's.
     */
    bool chrome_command(const std::string& command);

private:
    bool run_ok(const std::string& id, const JSONObject& params = {});
    void offer(const viz::ToastMessage& toast, const std::string& command, const JSONObject& params);
    void report_failure(const std::string& id, const CommandError& error);
    void tell_subject_notes();
    void on_change(AnalyzeSession::Change change);
    void apply_theme(const viz::Theme& theme);
    void run(const std::string& id, const JSONObject& params = {});
    void open_sample_data();
    void show_tiles(bool shown, bool filesChanged = false);
    void update_viewer_layout();
    [[nodiscard]] bool has_content() const;
    void update_scene_tiles();
    void open_raw();
    void update_identity();
    void update_steps();
    void update_welcome();
    void update_status();
    void update_health();
    void update_inspector();
    void update_rail();
    void show_side_panel(const std::string& id);
    void build_history_form();
    void build_workspace_form(const std::string& section, const std::string& operation);
    void build_view_form();
    void read_view_form();
    void build_step_form();
    void build_anatomy_form();
    void update_anatomy_form();
    void build_alignment_form();
    void update_alignment_form();
    void build_cookbook_form(const std::string& step);
    void update_cookbook_form();
    void register_movie_command();
    void register_comparison_command();
    void add_command_controls(viz::SettingsForm& form, const std::string& id, const std::string& group, const std::string& result, const std::string& unavailable);
    void run_form_command(const viz::SettingsForm& form, const std::string& key);
    void show_job(viz::SettingsForm& form, const std::string& key, const std::string& cancel, const std::string& step);
    bool pick_fiducial(const Eigen::Vector3d& point);
    void set_up_tools();
    void on_job(const viz::JobStatus& job);
    void focus_view_of_selection();
    [[nodiscard]] std::vector<viz::RailEntry> rail_entries() const;
    [[nodiscard]] std::string rail_active() const;
    [[nodiscard]] static bool is_step_panel(const std::string& panel);

    viz::ApplicationFrame& m_frame;
    viz::Application& m_application;
    AnalyzeSession& m_session;
    AnalyzeWindowProfile m_profile;
    viz::Theme m_theme;
    int m_listener = 0;

    std::unique_ptr<AnalyzeTools> m_brainTools;
    std::unique_ptr<AnalyzeTools> m_multimodalTools;
    std::unique_ptr<AnalyzeTools> m_mriTools;
    std::unique_ptr<AnalyzeBrainScene> m_brain;
    std::unique_ptr<AnalyzeBrainScene> m_multimodal;
    std::unique_ptr<AnalyzeMriFigure> m_mriFigure;
    std::unique_ptr<viz::FigureView> m_mriView;
    std::unique_ptr<AnalyzeEvokedFigure> m_evokedFigure;
    std::unique_ptr<viz::FigureView> m_evokedView;
    std::unique_ptr<AnalyzeLabelFigure> m_labelFigure;
    std::unique_ptr<viz::FigureView> m_labelView;
    std::unique_ptr<AnalyzeDipoleFigure> m_dipoleFigure;
    std::unique_ptr<viz::FigureView> m_dipoleView;
    std::unique_ptr<AnalyzeEmptyFigure> m_brainEmpty;
    std::unique_ptr<viz::FigureView> m_brainEmptyView;
    std::unique_ptr<AnalyzeEmptyFigure> m_multimodalEmpty;
    std::unique_ptr<viz::FigureView> m_multimodalEmptyView;
    std::unique_ptr<AnalyzeTimelineFigure> m_timeline;
    std::unique_ptr<viz::FigureView> m_timelineView;
    std::int64_t m_lastFrame = -1;     /**< The clock of the last frame, for playback. */
    std::optional<double> m_scrubFrom; /**< The time before the timeline was dragged. */
    AnalyzeViewState m_shownView;      /**< The view the chrome last showed. */
    std::shared_ptr<AnalyzeStructurePanel> m_structure;
    std::unique_ptr<viz::PanelView> m_structureView;
    std::unique_ptr<viz::TraceBuffer> m_rawBuffer;
    std::unique_ptr<viz::TraceBrowserClient> m_rawBrowser;
    std::shared_ptr<const AnalyzeFileContent> m_rawFile; /**< A new preview on a reread, even of the same path. */

    std::unique_ptr<viz::SettingsForm> m_viewForm;
    std::unique_ptr<viz::FormView> m_viewFormView;
    std::unique_ptr<AnalyzeCookbookFigure> m_cookbook;
    std::unique_ptr<viz::FigureView> m_cookbookView;
    std::unique_ptr<viz::FigureView> m_cookbookStepView; // The cookbook as the panel of a step of a later package
    std::unique_ptr<viz::SettingsForm> m_anatomyForm;
    std::unique_ptr<viz::FormView> m_anatomyFormView;
    std::unique_ptr<viz::SettingsForm> m_alignmentForm;
    std::unique_ptr<viz::FormView> m_alignmentFormView;
    std::unique_ptr<viz::SettingsForm> m_stepForm;
    std::unique_ptr<viz::FormView> m_stepFormView;
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true); /**< Tells the frames of a movie job whether the window is still there. */
    std::optional<JSONObject> m_lastMovie;
    std::map<std::string, std::pair<std::string, JSONObject>> m_toastActions; /**< The command and parameters of the action of each toast shown, by toast id. */
    std::uint64_t m_notesTold = 0;                                            /**< The AnalyzeSession::subject_notes_serial() of the notes told. */
    std::string m_pickFiducial;
    std::optional<viz::JobStatus> m_job;
    std::map<std::string, viz::JobStatus> m_stepJobs;
    int m_jobListener = 0;
    std::unique_ptr<viz::SettingsForm> m_filesForm;
    std::unique_ptr<viz::FormView> m_filesFormView;
    std::unique_ptr<viz::SettingsForm> m_workspaceForm;
    std::unique_ptr<viz::FormView> m_workspaceView;
    std::string m_decodingJob;
    std::uint64_t m_decodingRevision = 0;
    std::unique_ptr<viz::SettingsForm> m_historyForm;
    std::unique_ptr<viz::FormView> m_historyView;
    std::unique_ptr<viz::SettingsForm> m_helpForm; // The Help panel of the dock
    std::unique_ptr<viz::FormView> m_helpView;
    std::string m_sidePanel; // The panel of the step: "anatomy", "alignment", "cookbook.<step>" or "step"
    std::vector<std::string> m_recent;
    bool m_tilesShown = false;
    bool m_applyingForm = false;
};

} // namespace mne

#endif // MNE_ANALYZE_WINDOW_H
