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

#include <algorithm>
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

std::optional<CommandError> validate_inputs(const auto& inputs)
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

std::expected<JSONObject, CommandError> AnalyzeCommands::source_bindings(const JSONArray& history)
{
    if (history.size() < 3) {
        return invalid_graph("Export the inverse returned by analyze.history.recompute, not an inverse without its source graph.");
    }
    const auto make = history.size() - 2;
    const bool computedNoise = history[make - 1]["op_type"].to_string() == "analyze.covariance.compute";
    if (computedNoise && make < 2) {
        return invalid_graph("The graph has no average.");
    }
    const auto average = make - (computedNoise ? 2 : 1);
    const auto averageId = std::format("step-{}", average + 1);
    const auto& hashes = history[make]["verification"]["provenance"]["input_hashes"];
    JSONObject bindings{{"forward_sha256", hashes["forward"]}};
    if (!computedNoise) {
        bindings.insert("covariance_sha256", hashes["covariance"]);
    }
    // Validate the exact typed edges before reducing the project graph to the fixed script topology.
    for (std::size_t i = 0; i < history.size(); ++i) {
        const auto& node = history[i];
        const auto& inputs = node["verification"]["provenance"]["input_hashes"];
        const auto digest = node["output_sha256"].to_std_string();
        std::string id;
        JSONArray ports;
        JSONObject expected;
        PortDataKind kind = PortDataKind::FiffRaw;
        if (i < make) {
            const auto parent = std::min(i, average);
            id = i > average ? "covariance" : std::format("step-{}", i + 1);
            kind = i < average ? PortDataKind::FiffRaw : (i == average ? PortDataKind::Evoked : PortDataKind::Covariance);
            ports.append(port("measurement", PortDataKind::FiffRaw, parent ? std::format("step-{}", parent) : "").to_json());
            expected.insert("measurement", parent ? history[parent - 1]["output_sha256"] : history[0]["verification"]["provenance"]["input_hashes"]["measurement"]);
            if (!node["enabled"].to_bool(true) && node["output_sha256"] != expected["measurement"]) {
                return invalid_graph("A bypassed step changed the recording.");
            }
        } else if (i == make) {
            id = "inverse";
            kind = PortDataKind::Inverse;
            ports = JSONArray{port("measurement", PortDataKind::Evoked, averageId).to_json(), port("covariance", PortDataKind::Covariance, computedNoise ? "covariance" : "").to_json(), port("forward", PortDataKind::Forward).to_json()};
            expected = JSONObject{{"measurement", history[average]["output_sha256"]}, {"covariance", computedNoise ? history[make - 1]["output_sha256"] : hashes["covariance"]}, {"forward", hashes["forward"]}};
        } else {
            id = "estimate";
            kind = PortDataKind::SourceEstimate;
            ports = JSONArray{port("evoked", PortDataKind::Evoked, averageId).to_json(), port("inverse", PortDataKind::Inverse, "inverse").to_json()};
            expected = JSONObject{{"evoked", history[average]["output_sha256"]}, {"inverse", history[make]["output_sha256"]}};
        }
        auto output = port("result", kind);
        output.direction = PortDirection::Output;
        output.cached_result_hash = digest;
        if (node["id"].to_string() != id || node["exec_mode"].to_string() != "batch" || node["inputs"].to_array() != ports || node["outputs"].to_array() != JSONArray{output.to_json()} ||
            inputs.to_object() != expected || (i <= make && (digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != std::string::npos))) {
            return invalid_graph(std::format("Disconnected or incompatible source graph at step {}.", i + 1));
        }
    }
    return bindings;
}

//=============================================================================================================

void AnalyzeCommands::register_recompute_command()
{
    CommandEntry entry;
    entry.id = "analyze.history.recompute";
    entry.label = "Recompute through dSPM";
    entry.group = "History";
    entry.description = "Edit a recording step, average, noise covariance, inverse or dSPM SNR. Use the step number in the recomputed inverse history. Independent noise and unchanged upstream results are reused. Undo restores the previous view and keeps the files.";
    const auto field = [](const std::string& title, const std::string& help) {
        return analyze_file_property(title, help).without({"default"});
    };
    entry.params = analyze_object_schema(JSONObject{{"result", field("Inverse", "Open inverse ID from analyze.inverse.make or a previous recomputation.")},
                                                    {"measurement", field("Original recording", "Original raw ID or path before processing.")},
                                                    {"evoked", field("Average", "Open average ID used as the inverse measurement.")},
                                                    {"covariance", field("Noise covariance", "Open covariance ID used for the inverse.")},
                                                    {"forward", field("Forward solution", "Open forward solution ID used for the inverse.")},
                                                    {"step", JSONObject{{"type", "integer"}, {"minimum", 1}}},
                                                    {"changes", JSONObject{{"type", "object"}, {"description", "Parameters to replace at the 1-based step. For an initial inverse use a recording or average step from the evoked history."}}},
                                                    {"enabled", JSONObject{{"type", "boolean"}, {"description", "Enable or bypass this recording operation without losing its settings."}}},
                                                    {"move_to", JSONObject{{"type", "integer"}, {"minimum", 1}, {"description", "Final position of this recording operation, before epoching (1-based)."}}},
                                                    {"directory", field("New branch", "New directory for the recomputed FIFF files.")}},
                                         {"result", "measurement", "evoked", "covariance", "forward", "step", "directory"});
    entry.result = analyze_result_schema("{job, label}; the job returns evoked, covariance and inverse IDs, reused roles, the processing graph and the dSPM peak.");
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
        if (!result || !evoked || !covariance || !forward || params["measurement"].to_string().empty() || step < 1 || evoked->processing.empty()) {
            return invalid_graph("Specify the inverse, its three inputs and a step of the processing history.");
        }
        if (m_session.morph_shown() || (!m_session.subject().empty() && ((!forward->subject.empty() && forward->subject != m_session.subject().name) || (!result->subject.empty() && result->subject != m_session.subject().name)))) {
            return invalid_graph("Show the original subject of the forward and inverse before recomputing.");
        }
        const auto& history = result->processing;
        if (history.empty()) {
            return invalid_graph("This inverse has no recorded inputs. Make the operator from the average first.");
        }
        const auto last = history.size() - 1;
        const bool graph = last && history[last]["op_type"].to_string() == "analyze.results.apply_inverse";
        const auto averageStep = std::ssize(evoked->processing);
        if (step > (graph ? std::ssize(history) : averageStep)) {
            return invalid_graph("Choose an existing step. For a standalone inverse use the average's recording history first.");
        }
        if (step >= averageStep && (params.contains("move_to") || params.contains("enabled") || params["changes"].to_object().empty())) {
            return invalid_graph("Only recording steps can be bypassed or moved. Supply changes for this downstream step.");
        }
        const auto& inverse = history[graph ? last - 1 : last];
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
        std::vector<SourceInput> prior{{"average", evoked->content->path, hashes["measurement"].to_std_string()}, {"inverse", result->content->path, inverse["output_sha256"].to_std_string()}};
        auto planned = recording_stages(*evoked, step <= averageStep ? static_cast<std::size_t>(step) : 0, params);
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
                auto validated = recording_stages(*covariance, step == averageStep + 1 ? cov.size() : 0, params.without({"move_to", "enabled"}));
                if (!validated) {
                    return std::unexpected(validated.error());
                }
                noise = std::move(validated->back());
            } else if (cov[cov.size() - 1]["attributes"]["source"].to_string() != "raw") {
                return invalid_graph("The epoch covariance was computed from a different recording.");
            }
        }
        if (noise) {
            prior.push_back({"noise covariance", covariance->content->path, hashes["covariance"].to_std_string()});
        }
        SourceBranch branch{std::move(*planned), std::move(noise), attributes.to_object(), original, hashes["forward"].to_std_string(), hashes["covariance"].to_std_string()};
        SourceCache cache;
        if (graph) {
            auto script = history_script(*result);
            if (!script) {
                return std::unexpected(script.error());
            }
            const auto makeStep = averageStep + (branch.noise ? 2 : 1);
            if (makeStep != static_cast<std::int64_t>(last) || script->contains("covariance_sha256") == branch.noise.has_value()) {
                return invalid_graph("The supplied histories do not match the dependencies of this source graph.");
            }
            for (std::size_t i = 0; i < evoked->processing.size(); ++i) {
                if (history[i] != evoked->processing[i]) {
                    return invalid_graph("The average history differs from the recorded branch.");
                }
            }
            if (branch.noise && history[evoked->processing.size()].to_object().without({"id"}) != cov[cov.size() - 1].to_object().without({"id"})) {
                return invalid_graph("The covariance history differs from the recorded branch.");
            }
            if (step >= makeStep) {
                const auto index = static_cast<std::size_t>(step - 1);
                auto steps = (*script)["steps"].to_array();
                auto node = steps[index].to_object();
                auto options = node["attributes"].to_object();
                for (const auto& change : params["changes"].to_object()) {
                    options.insert(change.key(), change.value());
                }
                node.insert("attributes", options);
                steps[index] = node;
                script->insert("steps", steps);
            }
            const auto checked = source_stages(*script);
            if (!checked) {
                return std::unexpected(checked.error());
            }
            branch.inverse = checked->inverse;
            branch.snr = checked->snr;
            if (step > makeStep) {
                cache.inverse = result->content->path;
                cache.inverse_node = inverse.to_object();
            }
        }
        // An intermediate FIFF recording is temporary. Rewriting it creates new file IDs, so regenerate
        // both epoch products from that one stream rather than joining two different provenance chains.
        if (step > averageStep + (branch.noise ? 1 : 0)) {
            cache.average = evoked->content->path;
            cache.average_steps = evoked->processing;
            if (branch.noise) {
                cache.covariance = covariance->content->path;
                cache.covariance_steps = cov;
            }
        }
        return plan_source_branch(params, std::move(branch), std::move(prior), std::move(cache));
    });
}

//=============================================================================================================

std::expected<viz::JobPlan, CommandError> AnalyzeCommands::plan_source_branch(const JSONObject& params, SourceBranch branch, std::vector<SourceInput> prior, SourceCache cachedInputs)
{
    const bool replay = prior.empty();
    const bool recipe = branch.variable_inputs;
    const auto* forward = m_session.file(params["forward"].to_std_string());
    const auto* covariance = m_session.file(params["covariance"].to_std_string());
    if (!forward || forward->content->kind != AnalyzeFileKind::Forward || params["measurement"].to_string().empty() || params["directory"].to_string().empty() || params.contains("file")) {
        return invalid_graph("Specify the original recording, an open forward solution ID and a new branch directory, not an output file.");
    }
    if (m_session.morph_shown() || (!m_session.subject().empty() && !forward->subject.empty() && forward->subject != m_session.subject().name)) {
        return invalid_graph("Show the original subject of the forward solution before processing.");
    }
    const auto raw = recording_input(params);
    if (!raw) {
        return std::unexpected(raw.error());
    }
    prior.push_back({"original recording", *raw, branch.measurement_hash});
    prior.push_back({"forward solution", forward->content->path, branch.forward_hash});
    std::filesystem::path externalNoise;
    std::string covarianceId;
    if (!branch.noise) {
        if (!covariance || covariance->content->kind != AnalyzeFileKind::Covariance) {
            return invalid_graph("Specify the open ID of the independent noise covariance.");
        }
        externalNoise = covariance->content->path;
        covarianceId = covariance->id;
        prior.push_back({"noise covariance", externalNoise, branch.covariance_hash});
    } else if (replay && params.contains("covariance")) {
        return invalid_graph("This script computes the noise covariance from the recording. Omit covariance.");
    }
    std::error_code ec;
    const auto folder = std::filesystem::absolute(path_from_utf8(params["directory"].to_string()), ec).lexically_normal();
    if (ec || folder.filename().empty() || std::filesystem::exists(folder, ec) || ec) {
        return invalid_graph("Choose a new branch directory inside an existing writable folder.");
    }
    const auto prepared = std::make_shared<PreparedBranch>();
    viz::JobPlan plan;
    plan.label = recipe ? "Apply dSPM recipe" : (replay ? "Replay through dSPM" : "Recompute through dSPM");
    plan.work = [prepared, inputs = std::move(prior), recipe, folder, stages = std::move(branch.average), noise = std::move(branch.noise), settings = std::move(branch.inverse), subject = m_session.subject(), original = *raw, originalHash = std::move(branch.measurement_hash), forwardPath = forward->content->path, externalNoise, snr = branch.snr, cache = std::move(cachedInputs)](const viz::JobContext& job) mutable -> CommandOutcome {
        prepared->context.emplace(job);
        if (recipe) {
            // The declarative recipe holds roles, not digests. Bind once on the worker and verify
            // these exact files again before publishing, just as for fixed replay.
            for (auto& input : inputs) {
                if (job.cancelled()) {
                    return std::unexpected(CommandError{"cancelled", "cancelled", {}});
                }
                const auto hash = file_sha256(input.path);
                if (!hash) {
                    return std::unexpected(analyze_error_of(hash.error()));
                }
                input.digest = *hash;
            }
            originalHash = inputs.front().digest;
        } else if (const auto error = validate_inputs(inputs)) {
            return std::unexpected(*error);
        }
        TemporaryDirectory scratch("mne-analyze-recording");
        prepared->directory = std::make_unique<TemporaryDirectory>(utf8_from_path(folder.parent_path() / ".mne-analyze"));
        if (!scratch.is_valid() || !prepared->directory->is_valid()) {
            return std::unexpected(CommandError{"io_error", "Cannot stage the processing branch.", "Check the temporary directory, output parent and available space."});
        }
        const auto stem = utf8_from_path(folder.filename());
        auto recording = original;
        auto digest = originalHash;
        JSONArray prefix;
        const bool needsRecording = cache.average.empty() || (noise && cache.covariance.empty());
        for (std::size_t i = 0; needsRecording && i + 1 < stages.size(); ++i) {
            const auto next = scratch.file_path(std::format("stage-{}_raw.fif", i + 1));
            const auto done = run_recording_stage(job, stages[i], recording, next, digest, prefix);
            if (!done) {
                return done;
            }
            if (stages[i].enabled) {
                if (recording != original) {
                    std::error_code ignored;
                    std::filesystem::remove(recording, ignored);
                }
                recording = next;
            }
            digest = prefix[i]["output_sha256"].to_std_string();
        }
        JSONArray reused;
        const auto reuse = [&](const char* role, const std::filesystem::path& source, const std::filesystem::path& target, const JSONValue& node) -> std::optional<CommandError> {
            if (job.cancelled()) {
                return CommandError{"cancelled", "cancelled", {}};
            }
            std::error_code error;
            if (!std::filesystem::copy_file(source, target, error)) {
                return CommandError{"io_error", error.message(), "Check the branch directory and available space."};
            }
            const auto hash = file_sha256(target);
            if (!hash || *hash != node["output_sha256"].to_string()) {
                return CommandError{"invalid_params", std::format("The cached {} changed.", role), "Reopen the unchanged result."};
            }
            reused.append(role);
            return std::nullopt;
        };
        auto average = cache.average.empty() ? prefix : cache.average_steps;
        const auto avePath = prepared->directory->file_path(stem + "-ave.fif");
        if (!cache.average.empty()) {
            if (auto error = reuse("evoked", cache.average, avePath, average[average.size() - 1])) {
                return std::unexpected(*error);
            }
        } else if (auto done = run_recording_stage(job, stages.back(), recording, avePath, digest, average); !done) {
            return done;
        }
        JSONArray covarianceSteps;
        auto covPath = externalNoise;
        if (noise) {
            covarianceSteps = cache.covariance.empty() ? prefix : cache.covariance_steps;
            covPath = prepared->directory->file_path(stem + "-cov.fif");
            if (!cache.covariance.empty()) {
                if (auto error = reuse("covariance", cache.covariance, covPath, covarianceSteps[covarianceSteps.size() - 1])) {
                    return std::unexpected(*error);
                }
            } else if (auto done = run_recording_stage(job, *noise, recording, covPath, digest, covarianceSteps); !done) {
                return done;
            }
        } else {
            reused.append("covariance");
        }
        const auto invPath = prepared->directory->file_path(stem + "-inv.fif");
        JSONValue inverseNode = cache.inverse_node;
        if (!cache.inverse.empty()) {
            if (auto error = reuse("inverse", cache.inverse, invPath, inverseNode)) {
                return std::unexpected(*error);
            }
        } else {
            const auto made = inverse_work(forwardPath, covPath, avePath, invPath, settings, true)(job);
            if (!made) {
                return made;
            }
            inverseNode = (*made)["processing"][0];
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
        auto request = staged.plan_estimate("dSPM", snr, 0, true, false);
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
        const auto graph = source_graph(average, covarianceSteps, inverseNode, computed->estimate);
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
        return JSONObject{{"processing", graph}, {"reused", reused}};
    };
    plan.finish = [this, prepared, folder, revision = m_session.revision(), covarianceId, label = plan.label, command = recipe ? "analyze.recipe.apply" : (replay ? "analyze.history.replay" : "analyze.history.recompute")](const JSONValue& outcome) -> CommandOutcome {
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
        m_application.history().push(viz::UndoableChange{.command = command, .label = label, .undo = [this, files, kept, before, stepBefore]() {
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
}
