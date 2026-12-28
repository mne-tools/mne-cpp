//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_recompute.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Recompute a shared recording branch through the inverse and its cortical estimate.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_commands.h"
#include "analyze_schema.h"
#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/ml/model_store.h>
#include <mne/mna/mna.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <chrono>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

std::unexpected<CommandError> invalid_graph(std::string message)
{
    return std::unexpected(CommandError{"invalid_params", std::move(message), "Choose the original recording and the exact open inputs of the inverse in analyze.history.list."});
}

struct Dependency
{
    std::string role;
    std::filesystem::path path;
    std::string digest;
};

std::optional<CommandError> validate_inputs(const std::vector<Dependency>& inputs)
{
    for (const auto& input : inputs) {
        const auto hash = file_sha256(input.path);
        if (!hash || *hash != input.digest) {
            return CommandError{"invalid_params", std::format("The {} does not match the recorded SHA-256.", input.role), "Use the unchanged file that produced this branch."};
        }
    }
    return std::nullopt;
}

PipelinePort port(std::string name, PortDataKind kind, const std::string& source = {})
{
    PipelinePort result;
    result.name = std::move(name);
    result.data_kind = kind;
    if (!source.empty()) {
        result.source_node_id = source;
        result.source_port_name = "result";
    }
    return result;
}

JSONArray source_graph(const JSONArray& average, const JSONArray& covariance, const JSONValue& made, const AnalyzeEstimate& estimate)
{
    JSONArray graph = average;
    const auto& evoked = average[average.size() - 1];
    const auto averageId = evoked["id"].to_std_string();
    if (!covariance.empty()) {
        auto node = covariance[covariance.size() - 1].to_object();
        node.insert("id", "covariance");
        graph.append(node);
    }
    auto inverse = PipelineNode::from_json(made.to_object());
    inverse.inputs = {port("measurement", PortDataKind::Evoked, averageId), port("covariance", PortDataKind::Covariance, covariance.empty() ? "" : "covariance"), port("forward", PortDataKind::Forward)};
    auto output = port("result", PortDataKind::Inverse);
    output.direction = PortDirection::Output;
    output.cached_result_hash = made["output_sha256"].to_std_string();
    inverse.outputs = {output};
    graph.append(inverse.to_json());
    PipelineNode apply;
    apply.id = "estimate";
    apply.op_type = "analyze.results.apply_inverse";
    apply.attributes = JSONObject{{"method", estimate.method}, {"snr", estimate.snr}, {"condition", 0}, {"baseline", true}, {"pick_ori", "none"}};
    apply.inputs = {port("evoked", PortDataKind::Evoked, averageId), port("inverse", PortDataKind::Inverse, inverse.id)};
    auto stc = port("result", PortDataKind::SourceEstimate);
    stc.direction = PortDirection::Output;
    apply.outputs = {stc};
    apply.tool_version = MNE_CPP_VERSION;
    apply.executed_at = std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
    apply.dirty = false;
    apply.verification.provenance.mne_cpp_version = apply.tool_version;
    apply.verification.provenance.input_hashes["evoked"] = evoked["output_sha256"].to_std_string();
    apply.verification.provenance.input_hashes["inverse"] = output.cached_result_hash;
    apply.extras.insert("result", JSONObject{{"samples", static_cast<std::int64_t>(estimate.stc.data.cols())}, {"sources", static_cast<std::int64_t>(estimate.stc.data.rows())}});
    graph.append(apply.to_json());
    return graph;
}

struct PreparedBranch
{
    std::unique_ptr<TemporaryDirectory> directory;
    std::optional<viz::JobContext> context;
    std::vector<AnalyzeSession::File> files;
    AnalyzeSession::EstimateRequest request;
    AnalyzeSession::ComputedEstimate computed;
};

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void AnalyzeCommands::register_recompute_command()
{
    CommandEntry entry;
    entry.id = "analyze.history.recompute";
    entry.label = "Recompute through dSPM";
    entry.group = "History";
    entry.description = "Edit a recording step once, rebuild its average, noise covariance and inverse, and show dSPM (SNR 3). All IDs must match the inverse. A separate empty-room covariance is reused. Undo restores the previous view and keeps the files.";
    const auto field = [](const std::string& title, const std::string& help) {
        return analyze_file_property(title, help).without({"default"});
    };
    entry.params = analyze_object_schema(JSONObject{{"result", field("Inverse", "Open inverse ID from analyze.inverse.make or a previous recomputation.")},
                                                    {"measurement", field("Original recording", "Original raw ID or path before processing.")},
                                                    {"evoked", field("Average", "Open average ID used as the inverse measurement.")},
                                                    {"covariance", field("Noise covariance", "Open covariance ID used for the inverse.")},
                                                    {"forward", field("Forward solution", "Open forward solution ID used for the inverse.")},
                                                    {"step", JSONObject{{"type", "integer"}, {"minimum", 1}}},
                                                    {"changes", JSONObject{{"type", "object"}, {"description", "Recording parameters to replace at the 1-based step."}}},
                                                    {"enabled", JSONObject{{"type", "boolean"}, {"description", "Enable or bypass this recording operation without losing its settings."}}},
                                                    {"move_to", JSONObject{{"type", "integer"}, {"minimum", 1}, {"description", "Final position of this recording operation, before epoching (1-based)."}}},
                                                    {"directory", field("New branch", "New directory for the recomputed FIFF files.")}},
                                         {"result", "measurement", "evoked", "covariance", "forward", "step", "directory"});
    entry.result = analyze_result_schema("{job, label}; the job returns evoked, covariance and inverse IDs, the processing graph and the dSPM peak.");
    entry.examples = {JSONObject{{"result", "f7"}, {"measurement", "f1"}, {"evoked", "f4"}, {"covariance", "f5"}, {"forward", "f6"}, {"step", 1}, {"changes", JSONObject{{"h_freq", 30}}}, {"directory", "comparison-30Hz"}}};
    entry.effects = EffectConfigure | EffectWriteFile;
    add_job(std::move(entry), [this](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const auto find = [this, &params](const char* key, AnalyzeFileKind kind) {
            const auto* file = m_session.file(params[key].to_std_string());
            return file && file->content->kind == kind ? file : nullptr;
        };
        const auto* result = find("result", AnalyzeFileKind::Inverse);
        const auto* evoked = find("evoked", AnalyzeFileKind::Evoked);
        const auto* covariance = find("covariance", AnalyzeFileKind::Covariance);
        const auto* forward = find("forward", AnalyzeFileKind::Forward);
        const auto step = params["step"].to_integer();
        if (!result || !evoked || !covariance || !forward || params["measurement"].to_string().empty() || step < 1 || step >= std::ssize(evoked->processing)) {
            return invalid_graph("Specify the inverse, its three inputs and a filter or resampling step before the average.");
        }
        if (m_session.morph_shown() || (!m_session.subject().empty() && ((!forward->subject.empty() && forward->subject != m_session.subject().name) || (!result->subject.empty() && result->subject != m_session.subject().name)))) {
            return invalid_graph("Show the original subject of the forward and inverse before recomputing.");
        }
        const auto raw = recording_input(params);
        if (!raw) {
            return std::unexpected(raw.error());
        }
        const auto& history = result->processing;
        if (history.empty()) {
            return invalid_graph("This inverse has no recorded inputs. Make the operator from the average first.");
        }
        const auto last = history.size() - 1;
        const auto& inverse = history[last && history[last]["op_type"].to_string() == "analyze.results.apply_inverse" ? last - 1 : last];
        const auto& hashes = inverse["verification"]["provenance"]["input_hashes"];
        const auto& attributes = inverse["attributes"];
        const auto fraction = [](const JSONValue& value) {
            return value.is_number() && value.to_double() >= 0 && value.to_double() <= 1;
        };
        if (inverse["op_type"].to_string() != "analyze.inverse.make" || inverse["exec_mode"].to_string() != "batch" || !fraction(attributes["loose"]) || !fraction(attributes["depth"]) || !attributes["fixed"].is_bool() ||
            hashes["measurement"] != evoked->processing[evoked->processing.size() - 1]["output_sha256"]) {
            return invalid_graph("The inverse does not describe this average and a supported inverse operation.");
        }
        const auto original = evoked->processing[0]["verification"]["provenance"]["input_hashes"]["measurement"].to_std_string();
        const std::vector<Dependency> inputs{{"original recording", *raw, original}, {"average", evoked->content->path, hashes["measurement"].to_std_string()}, {"noise covariance", covariance->content->path, hashes["covariance"].to_std_string()}, {"forward solution", forward->content->path, hashes["forward"].to_std_string()}, {"inverse", result->content->path, inverse["output_sha256"].to_std_string()}};
        auto planned = recording_stages(*evoked, static_cast<std::size_t>(step), params);
        if (!planned) {
            return std::unexpected(planned.error());
        }
        std::optional<RecordingStage> noise;
        const auto& cov = covariance->processing;
        if (!cov.empty()) {
            if (cov[cov.size() - 1]["output_sha256"] != hashes["covariance"]) {
                return invalid_graph("The covariance history does not match the inverse.");
            }
            if (cov[0]["verification"]["provenance"]["input_hashes"]["measurement"].to_string() == original) {
                if (cov.size() != evoked->processing.size()) {
                    return invalid_graph("The average and covariance do not share the recording steps.");
                }
                for (std::size_t i = 0; i + 1 < cov.size(); ++i) {
                    if (cov[i] != evoked->processing[i]) {
                        return invalid_graph("The average and covariance come from different branches.");
                    }
                }
                auto validated = recording_stages(*covariance, 0, {});
                if (!validated) {
                    return std::unexpected(validated.error());
                }
                noise = std::move(validated->back());
            } else if (cov[cov.size() - 1]["attributes"]["source"].to_string() != "raw") {
                return invalid_graph("The epoch covariance was computed from a different recording.");
            }
        }
        std::error_code ec;
        const auto folder = std::filesystem::absolute(path_from_utf8(params["directory"].to_string()), ec).lexically_normal();
        if (ec || folder.filename().empty() || std::filesystem::exists(folder, ec) || ec) {
            return invalid_graph("Choose a new branch directory inside an existing writable folder.");
        }
        const auto prepared = std::make_shared<PreparedBranch>();
        viz::JobPlan plan;
        plan.label = "Recomputing the recording, epochs and dSPM";
        plan.work = [prepared, inputs, folder, stages = std::move(*planned), noise, settings = attributes.to_object(), subject = m_session.subject()](const viz::JobContext& job) -> CommandOutcome {
            prepared->context.emplace(job);
            if (const auto error = validate_inputs(inputs)) {
                return std::unexpected(*error);
            }
            TemporaryDirectory scratch("mne-analyze-recording");
            prepared->directory = std::make_unique<TemporaryDirectory>(utf8_from_path(folder.parent_path() / ".mne-analyze"));
            if (!scratch.is_valid() || !prepared->directory->is_valid()) {
                return std::unexpected(CommandError{"io_error", "Cannot stage the processing branch.", "Check the temporary directory, output parent and available space."});
            }
            const auto stem = utf8_from_path(folder.filename());
            auto recording = inputs[0].path;
            auto digest = inputs[0].digest;
            JSONArray prefix;
            for (std::size_t i = 0; i + 1 < stages.size(); ++i) {
                const auto next = scratch.file_path(std::format("stage-{}_raw.fif", i + 1));
                const auto done = run_recording_stage(job, stages[i], recording, next, digest, prefix);
                if (!done) {
                    return done;
                }
                if (stages[i].enabled) {
                    if (recording != inputs[0].path) {
                        std::error_code ignored;
                        std::filesystem::remove(recording, ignored);
                    }
                    recording = next;
                }
                digest = prefix[i]["output_sha256"].to_std_string();
            }
            auto average = prefix;
            const auto avePath = prepared->directory->file_path(stem + "-ave.fif");
            if (auto done = run_recording_stage(job, stages.back(), recording, avePath, digest, average); !done) {
                return done;
            }
            JSONArray covarianceSteps;
            auto covPath = inputs[2].path;
            if (noise) {
                covarianceSteps = prefix;
                covPath = prepared->directory->file_path(stem + "-cov.fif");
                if (auto done = run_recording_stage(job, *noise, recording, covPath, digest, covarianceSteps); !done) {
                    return done;
                }
            }
            const auto invPath = prepared->directory->file_path(stem + "-inv.fif");
            const auto made = inverse_work(inputs[3].path, covPath, avePath, invPath, settings, true)(job);
            if (!made) {
                return made;
            }
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            // Only the staged files participate in planning; the application's selection cannot supply a fallback.
            AnalyzeSession staged;
            for (const auto& path : {avePath, covPath, invPath}) {
                if (!noise && path == covPath) {
                    continue;
                }
                const auto opened = staged.open_file(path);
                if (!opened) {
                    return std::unexpected(analyze_error_of(opened.error()));
                }
            }
            auto request = staged.plan_estimate("dSPM", 3.0, 0, true, false);
            if (!request) {
                return std::unexpected(analyze_error_of(request.error()));
            }
            request->subject = subject;
            auto computed = AnalyzeSession::compute_estimate(*request);
            if (!computed) {
                return std::unexpected(analyze_error_of(computed.error()));
            }
            if (const auto error = validate_inputs(inputs)) {
                return std::unexpected(*error);
            }
            const auto graph = source_graph(average, covarianceSteps, (*made)["processing"][0], computed->estimate);
            prepared->files = staged.files();
            for (auto& file : prepared->files) {
                auto content = std::make_shared<AnalyzeFileContent>(*file.content);
                content->path = folder / content->path.filename();
                file.content = content;
                file.id.clear();
                if (content->kind == AnalyzeFileKind::Evoked) {
                    file.processing = average;
                    request->evoked = content;
                } else if (content->kind == AnalyzeFileKind::Inverse) {
                    file.processing = graph;
                    file.subject = subject.name;
                    request->inverse = content;
                } else {
                    file.processing = covarianceSteps;
                }
            }
            prepared->request = std::move(*request);
            prepared->computed = std::move(*computed);
            return JSONObject{{"processing", graph}};
        };
        plan.finish = [this, prepared, folder, revision = m_session.revision(), covarianceId = covariance->id](const JSONValue& outcome) -> CommandOutcome {
            if (prepared->context->cancelled()) {
                return std::unexpected(CommandError{"cancelled", "cancelled", {}});
            }
            if (m_session.revision() != revision) {
                return invalid_graph("The document or selection changed during recomputation. No results were added.");
            }
            std::error_code error;
            if (std::filesystem::exists(folder, error) || error) {
                return invalid_graph("The branch directory is already in use.");
            }
            std::filesystem::rename(prepared->directory->path(), folder, error);
            if (error) {
                return std::unexpected(CommandError{"io_error", error.message(), "Choose a new writable branch directory."});
            }
            prepared->directory->set_auto_remove(false);
            const auto before = m_session.selected_file();
            const auto stepBefore = m_session.step();
            auto files = std::make_shared<std::vector<AnalyzeSession::File>>(std::move(prepared->files));
            m_session.append_results(*files);
            auto& request = prepared->request;
            request.evoked_id = prepared->computed.estimate.evoked_id = files->front().id;
            request.inverse_id = prepared->computed.estimate.inverse_id = files->back().id;
            auto replaced = m_session.show_estimate(request, std::move(prepared->computed));
            if (!replaced) {
                for (const auto& file : *files) {
                    m_session.close_file(file.id);
                }
                m_session.select_file(before);
                for (const auto& file : *files) {
                    std::filesystem::remove(file.content->path, error);
                }
                std::filesystem::remove(folder, error);
                return std::unexpected(analyze_error_of(replaced.error()));
            }
            m_session.set_step("results");
            auto kept = std::make_shared<AnalyzeSession::EstimateState>(std::move(*replaced));
            m_application.history().push(viz::UndoableChange{.command = "analyze.history.recompute", .label = "Recompute through dSPM", .undo = [this, files, kept, before, stepBefore]() {
                    m_session.exchange_estimate(*kept);
                    for (const auto& file : *files) {
                        m_session.close_file(file.id);
                    }
                    m_session.select_file(before);
                    m_session.set_step(stepBefore);
                    m_application.session().set_dirty(); }, .redo = [this, files, kept]() {
                    m_session.append_results(*files);
                    m_session.exchange_estimate(*kept);
                    m_session.set_step("results");
                    m_application.session().set_dirty(); }});
            m_application.session().set_dirty();
            auto json = outcome.to_object();
            json.insert("evoked", request.evoked_id);
            json.insert("covariance", files->size() == 3 ? files->at(1).id : covarianceId);
            json.insert("inverse", request.inverse_id);
            if (const auto peak = m_session.peak()) {
                json.insert("peak", peak->to_json());
            }
            return json;
        };
        return plan;
    });
}
