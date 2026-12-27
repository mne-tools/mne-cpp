//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     browse_commands.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The browse.* commands of MNE Browse: every action of mne_browse_raw as a registry command, for menus,
 *           the palette, the panels, the control channel and agents (mne_mcp), with undo and redo for the edits.
 *
 * | Group | Commands |
 * |---|---|
 * | Recording | browse.open, browse.sample.open, browse.close, browse.info, browse.data, browse.raw.save |
 * | Search | browse.ubm.extract, browse.ubm.search |
 * | View | browse.view, browse.scroll, browse.scales, browse.selection, browse.display, browse.step |
 * | Bad channels | browse.bads.set, browse.bads.replace, browse.bads.load, browse.bads.save, browse.bads.apply |
 * | Filter | browse.filter, browse.filter.toggle, browse.filter.response |
 * | Events | browse.events.find, browse.events.list, browse.events.add, browse.events.remove, browse.events.edit, browse.events.jump, browse.events.load, browse.events.save |
 * | Annotations | browse.annotations.add, browse.annotations.remove, browse.annotations.list, browse.annotations.load, browse.annotations.save, browse.ubm.annotate |
 * | Projectors | browse.proj.list, browse.proj.toggle, browse.proj.all, browse.proj.remove, browse.proj.compute, browse.proj.eeg_reference, browse.proj.load, browse.proj.save |
 * | Averaging | browse.average.parameters, browse.average.conditions, browse.average, browse.average.list, browse.average.show, browse.average.load, browse.average.save |
 * | Covariance | browse.covariance.raw, browse.covariance.epochs, browse.covariance.info, browse.covariance.save |
 *
 * The edits (bad channels, filter, events, annotations, projectors, epoch parameters) are undoable; the
 * computations (averages, covariance) keep their result in the session.
 */

#ifndef MNE_BROWSE_COMMANDS_H
#define MNE_BROWSE_COMMANDS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <browse_session.h>

#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A step of the workflow of mne_browse_raw, as the window's stepper shows it.
 *
 * @since 3.0.0
 */
struct BrowseStep
{
    std::string id;          /**< The id, e.g. "filter"; the window reports "step.<id>". */
    std::string label;       /**< The label, e.g. "Filter". */
    std::string tile;        /**< The tile the step brings forward. */
    std::string description; /**< What the step is about. */
};

//=============================================================================================================
/**
 * @return The steps: Data, Channels, Filter, Events, SSP, Average, Covariance and Save.
 *
 * @since 3.0.0
 */
[[nodiscard]] const std::vector<BrowseStep>& browse_steps();

/** @return The name and event IDs of each condition in the format of browse.average.conditions. @since 3.0.0 */
[[nodiscard]] JSONArray browse_conditions_json(const std::vector<BrowseCondition>& conditions);

//=============================================================================================================
/**
 * @return The description of mne_browse: its name, version, icon, the Browse accent and its command line.
 *
 * @since 3.0.0
 */
[[nodiscard]] viz::ApplicationDescription browse_application_description();

//=============================================================================================================
/**
 * @return The application icon of MNE Browse ("Br" with the green wave), 256 x 256 PNG compiled into the program by
 *         mne_embed_resource() from Resources/Images/ApplicationIcons/icon_browse_256x256.png.
 *
 * @since 3.0.0
 */
std::span<const std::uint8_t> browse_icon_png();

//=============================================================================================================
/**
 * @return The raw data of the MNE sample data set (resources/data/MNE-sample-data/MEG/sample/sample_audvis_raw.fif,
 *         or below $MNE_DATA); empty if it is not there.
 *
 * @since 3.0.0
 */
[[nodiscard]] std::filesystem::path browse_sample_raw();

//=============================================================================================================
/**
 * @brief Registers the browse.* commands of a session with an Application and keeps the window's step.
 *
 * @since 3.0.0
 */
class BrowseCommands
{
public:
    //=========================================================================================================
    /**
     * Registers every browse.* command and the session's part of the session document.
     *
     * @param[in] application   The application.
     * @param[in] session       The session; it outlives the commands.
     *
     * @since 3.0.0
     */
    BrowseCommands(viz::Application& application, BrowseSession& session);

    BrowseCommands(const BrowseCommands&) = delete;
    BrowseCommands& operator=(const BrowseCommands&) = delete;

    /** @return The current step of the workflow. @since 3.0.0 */
    [[nodiscard]] const std::string& step() const noexcept
    {
        return m_step;
    }

    //=========================================================================================================
    /**
     * @param[in] listener  Called when browse.step changes the step; empty for none.
     *
     * @since 3.0.0
     */
    void set_step_listener(std::function<void(const std::string& step)> listener);

    /** Attach at job start, before the worker runs. Return false on an epoch boundary to stop. @since 3.0.0 */
    void watch_analysis(std::function<bool()> proceed);

private:
    using Analysis = std::function<std::expected<void, CommandError>(BrowseSession&, const JSONObject&)>;
    using Computation = std::function<CommandOutcome(BrowseSession&, const JSONObject&)>;
    void add_computation(CommandEntry entry, std::optional<BrowseSession::Change> result, Computation compute);
    void add_analysis(CommandEntry entry, BrowseSession::Change result, Analysis compute);
    CommandOutcome commit_analysis(const std::string& command, BrowseSession::Change result, BrowseSession& snapshot);
    void add(CommandEntry entry);
    void add_undoable(CommandEntry entry, viz::Application::UndoableHandler apply);
    void remember(std::string command, std::string label, std::function<void()> undo, std::function<void()> redo);
    [[nodiscard]] std::optional<CommandError> unsaved_error(const JSONObject& params) const;
    void add_recording_commands();
    void add_view_commands();
    void add_bad_channel_commands();
    void add_filter_commands();
    void add_event_commands();
    void add_annotation_commands();
    void add_projector_commands();
    void add_average_commands();
    void add_covariance_commands();
    void add_session_handlers();

    viz::Application& m_application;
    BrowseSession& m_session;
    std::weak_ptr<BrowseSession> m_runningAnalysis;
    std::string m_step = "data";
    std::function<void(const std::string&)> m_stepListener;
};

} // namespace mne

#endif // MNE_BROWSE_COMMANDS_H
