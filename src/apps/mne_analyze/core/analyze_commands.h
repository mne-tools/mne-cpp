//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_commands.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The analyze.* commands of MNE Analyze on the shared application frame (D49, D50): opening subjects,
 *           files, projects and the MNE sample data, inspecting files, the workflow step, source estimates, picks
 *           and the undoable view changes, and the session document.
 */

#ifndef MNE_ANALYZE_COMMANDS_H
#define MNE_ANALYZE_COMMANDS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_session.h"

#include <mne/viz/viz.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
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
 * @return The MNE sample data: $MNE_DATASETS_SAMPLE_PATH/MNE-sample-data, resources/data/MNE-sample-data next to
 *         the executable, $MNE_DATA/MNE-sample-data or ~/mne_data/MNE-sample-data, the first that exists; empty for
 *         none.
 *
 * @since 3.0.0
 */
std::filesystem::path analyze_sample_data_dir();

//=============================================================================================================
/**
 * @return The application icon of MNE Analyze ("An" with the magenta wave), 256 x 256 PNG compiled into the program
 *         by mne_embed_resource() from app/resources/images/appIcons/icon_mne-analyze_256x256.png.
 *
 * @since 3.0.0
 */
std::span<const std::uint8_t> analyze_icon_png();

//=============================================================================================================
/**
 * @return The description of MNE Analyze: its program, title, version, icon and the magenta accent of its icon.
 *
 * @since 3.0.0
 */
viz::ApplicationDescription analyze_application_description();

//=============================================================================================================
/**
 * @brief Registers the analyze.* commands of an application on a session, and the session's place in the session
 * document (section "analyze").
 *
 * | Id | Does |
 * |---|---|
 * | analyze.file.open, analyze.file.close, analyze.file.select | Opens a file of any kind (projects with their files), closes it, shows it in the File contents tile |
 * | analyze.files, analyze.file.contents | The opened files; the structure, metadata, channels and frames of one |
 * | analyze.subject.open, analyze.sample.open | Opens a FreeSurfer subject; the MNE sample data with the dSPM of the auditory response |
 * | analyze.project.write | Writes an MNA project of the opened files |
 * | analyze.step | Goes to a step of the cookbook |
 * | analyze.anatomy.source_space, .bem_model, .bem_solution, .head | Sets up the source space, the BEM model and solution, the head surface (jobs) |
 * | analyze.anatomy.watershed, .recon_all, .status | Runs FreeSurfer's mri_watershed and recon-all (jobs); what the step has and can do |
 * | analyze.coreg.digitization, .fiducials, .fiducial | Loads the digitized points of a measurement; sets the MRI fiducials (file, estimated, picked) (undoable) |
 * | analyze.coreg.fit_fiducials, .fit_icp, .omit, .nudge, .trans, .reset | Fits the head to MRI transform as mne coreg does (the ICP as a job), adjusts it (undoable) |
 * | analyze.coreg.save, .fiducials.save, .status | Writes the -trans.fif and the MRI fiducials; the transform with the distances of the points to the scalp |
 * | analyze.forward.compute, .status | Computes the forward solution of a measurement on the source space and BEM (a job); what the step would use |
 * | analyze.preprocess.filter, .resample, .maxwell, .ssp, .ica, .interpolate_bads | Filters, resamples, Maxwell-filters (with the bad channels found), computes ECG and EOG projectors, repairs artifacts with ICA, interpolates bad EEG channels of raw data as MNE-Python (jobs that write and open a new recording; undoable) |
 * | analyze.covariance.compute | Computes the noise covariance of pre-stimulus epochs or empty-room data, regularised (a job) |
 * | analyze.inverse.make | Makes the inverse operator of a forward solution and a noise covariance (a job) |
 * | analyze.results.apply_inverse, analyze.results.peak | Makes a source estimate (MNE, dSPM, sLORETA, eLORETA; norm or normal); where it is largest |
 * | analyze.labels.list, analyze.labels.time_courses | The labels of a parcellation; the estimate's time course in labels (undoable) |
 * | analyze.morph.compute, analyze.morph.show | Morphs the estimate to fsaverage or another subject (a job) and shows it there; goes back (undoable) |
 * | analyze.dipoles.fit | Fits dipoles to evoked responses over a window, as mne.fit_dipole (a job; undoable) |
 * | analyze.dipoles.list, .inspect, .select | The dipoles with their place in the head and the MRI; one in detail; selects one (undoable) |
 * | analyze.dipoles.save, .load | Writes and reads .dip and .bdip files (loading is undoable) |
 * | analyze.ubm.probe | Fits a probe on supplied embeddings, evaluates later events and exports the frozen probe |
 * | analyze.ubm.decode | Encodes raw events with a local UBM model and evaluates a probe on a later recording interval |
 * | analyze.pick | Picks a vertex: label, position in the MRI, value |
 * | analyze.view.* | Surface, hemisphere, preset, time, thresholds, colour map, layers, condition, crosshair (undoable) |
 * | analyze.status, analyze.view.state | The session's state |
 *
 * @since 3.0.0
 */
class AnalyzeCommands
{
public:
    //=========================================================================================================
    /**
     * Registers the commands.
     *
     * @param[in] application   The application; it outlives the commands.
     * @param[in] session       The session; it outlives the commands.
     * @param[in] sample_data   The MNE sample data; empty for analyze_sample_data_dir().
     */
    AnalyzeCommands(viz::Application& application, AnalyzeSession& session, std::filesystem::path sample_data = {});

    AnalyzeCommands(const AnalyzeCommands&) = delete;
    AnalyzeCommands& operator=(const AnalyzeCommands&) = delete;

    /** @return The MNE sample data used; empty if there is none. */
    [[nodiscard]] const std::filesystem::path& sample_data() const
    {
        return m_sampleData;
    }

    /** @return The errors of registering the commands; empty when every command registered. */
    [[nodiscard]] const std::vector<std::string>& errors() const
    {
        return m_errors;
    }

private:
    void add(CommandEntry entry);
    void add_view(CommandEntry entry, std::function<std::expected<AnalyzeViewState, CommandError>(const JSONObject& params, AnalyzeViewState view)> change);
    using CoregChange = std::function<std::expected<JSONValue, CommandError>(const JSONObject& params, AnalyzeCoregistration& coreg)>;

    void add_job(CommandEntry entry, viz::Application::JobHandler plan);
    void add_compute(CommandEntry entry, viz::Application::ComputeHandler plan);
    using EstimateShown = std::function<std::expected<JSONValue, CommandError>(AnalyzeSession::EstimateState replaced)>;
    [[nodiscard]] viz::ComputePlan estimate_plan(AnalyzeSession::EstimateRequest request, EstimateShown shown);
    void add_coreg(CommandEntry entry, std::string label, CoregChange change);
    void push_coreg_undo(const std::string& id, const std::string& label, const AnalyzeCoregistration& before, const AnalyzeCoregistration& after,
                         std::optional<std::pair<AnalyzeViewState, AnalyzeViewState>> views = std::nullopt);
    void show_anatomy(const std::filesystem::path& file, const std::string& layer, JSONObject& result);
    void register_anatomy_commands();
    void register_coreg_commands();
    using RecordingPlanner = std::expected<viz::JobPlan, CommandError> (*)(const JSONObject&, const std::filesystem::path&);
    struct RecordingOperation
    {
        JSONObject schema;
        RecordingPlanner plan;
        AnalyzeFileKind output;
    };
    std::map<std::string, RecordingOperation> m_recordingOperations;
    void add_recording_job(CommandEntry entry, RecordingPlanner planner, AnalyzeFileKind output);
    [[nodiscard]] std::expected<std::filesystem::path, CommandError> recording_input(const JSONObject& params) const;
    [[nodiscard]] viz::JobPlan::Finish open_recording_result(const std::string& command, const std::string& label, AnalyzeFileKind output);
    void register_inverse_commands();
    void register_preprocess_commands();
    void register_cleaning_commands();
    void register_decoding_commands();
    struct RecordingStage
    {
        std::string command;
        JSONObject attributes;
        RecordingPlanner plan;
        AnalyzeFileKind output;
        bool enabled = true;
    };
    [[nodiscard]] std::expected<RecordingStage, CommandError> recording_stage(const std::string& command, JSONObject attributes, bool enabled, AnalyzeFileKind expected, std::size_t index) const;
    [[nodiscard]] std::expected<std::vector<RecordingStage>, CommandError> recording_stages(const AnalyzeSession::File& result, std::size_t step, const JSONObject& edits) const;
    [[nodiscard]] std::expected<viz::JobPlan, CommandError> plan_recording_replay(const JSONObject& params, std::vector<RecordingStage> stages, std::optional<std::string> originalHash,
                                                                                  const std::string& command, const std::string& label);
    struct SourceInput
    {
        std::string role;
        std::filesystem::path path;
        std::string digest;
    };
    struct SourceBranch
    {
        std::vector<RecordingStage> average;
        std::optional<RecordingStage> noise;
        JSONObject inverse;
        std::string measurement_hash;
        std::string forward_hash;
        std::string covariance_hash;
        double snr = 3.0;
        bool variable_inputs = false;
    };
    struct SourceCache
    {
        std::filesystem::path average;
        std::filesystem::path covariance;
        std::filesystem::path inverse;
        JSONArray average_steps;
        JSONArray covariance_steps;
        JSONObject inverse_node;
    };
    [[nodiscard]] static std::expected<JSONObject, CommandError> source_bindings(const JSONArray& history);
    [[nodiscard]] std::expected<JSONObject, CommandError> history_script(const AnalyzeSession::File& result) const;
    [[nodiscard]] std::expected<SourceBranch, CommandError> source_stages(const JSONObject& script) const;
    [[nodiscard]] std::expected<viz::JobPlan, CommandError> plan_source_branch(const JSONObject& params, SourceBranch branch, std::vector<SourceInput> prior = {}, SourceCache cachedInputs = {});
    void register_recording_scripts();
    void register_batch_command();
    [[nodiscard]] std::expected<std::vector<RecordingStage>, CommandError> script_stages(const JSONDocument& script) const;
    [[nodiscard]] static viz::JobPlan::Work recording_work(std::vector<RecordingStage> stages, std::optional<std::string> expectedHash,
                                                           std::filesystem::path inputPath, std::filesystem::path outputPath);
    [[nodiscard]] static viz::JobPlan batch_plan(const JSONObject& params, JSONObject recipeDocument, std::vector<RecordingStage> validatedStages);
    [[nodiscard]] static viz::JobPlan::Work inverse_work(const std::filesystem::path& forward, const std::filesystem::path& covariance,
                                                         const std::filesystem::path& measurement, const std::filesystem::path& output, const JSONObject& params, bool checkGeometry);
    void register_history_commands();
    static std::expected<JSONValue, CommandError> run_recording_stage(const viz::JobContext& job, const RecordingStage& stage, const std::filesystem::path& input,
                                                                      const std::filesystem::path& output, const std::string& inputHash, JSONArray& steps);
    void register_recompute_command();
    void register_results_commands();
    void register_dipole_commands();
    void push_dipoles_undo(const std::string& command, const std::string& label, std::optional<AnalyzeDipoles> before, AnalyzeViewState view_before);
    void show_dipole(int index, bool face = false);
    void register_file_commands();
    void register_workflow_commands();
    void register_view_commands();

    viz::Application& m_application;
    AnalyzeSession& m_session;
    std::filesystem::path m_sampleData;
    std::vector<std::string> m_errors;
};

} // namespace mne

#endif // MNE_ANALYZE_COMMANDS_H
