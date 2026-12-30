//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_scripts.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Portable, declarative replay scripts for Analyze recording branches.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_commands.h"
#include "analyze_schema.h"
#include <mne/base/base.h>
#include <mne/engine/engine.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <format>
#include <fstream>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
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
constexpr std::string_view kFormat = "mne-analyze/recording-1";
constexpr std::string_view kSourceFormat = "mne-analyze/source-1";
constexpr std::string_view kRecipeFormat = "mne-analyze/recording-recipe-1";
constexpr std::string_view kSourceRecipeFormat = "mne-analyze/source-recipe-1";
constexpr std::size_t kMaxBytes = 1024 * 1024;
constexpr std::size_t kMaxSteps = 256;

std::unexpected<CommandError> invalid_script(std::string reason)
{
    return std::unexpected(CommandError{"invalid_params", std::move(reason), "Export a recording branch or a recomputed dSPM inverse from this version of Analyze."});
}

bool valid_digest(std::string_view value)
{
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

bool recording_result(AnalyzeFileKind kind)
{
    return kind == AnalyzeFileKind::Raw || kind == AnalyzeFileKind::Evoked || kind == AnalyzeFileKind::Covariance;
}

} // namespace

std::expected<JSONDocument, CommandError> mne::read_analyze_json(const std::filesystem::path& path, std::size_t maxBytes)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return std::unexpected(CommandError{"not_found", "Input document not found.", "Choose an existing local JSON file."});
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error || size == 0 || size > maxBytes) {
        return std::unexpected(CommandError{"invalid_params", "Invalid input document size.", std::format("Choose a nonempty JSON file of at most {} MiB.", maxBytes / (1024 * 1024))});
    }
    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size)) || input.peek() != std::char_traits<char>::eof()) {
        return std::unexpected(CommandError{"io_error", "Could not read the complete JSON document.", "Check permissions and that the file is not being edited."});
    }
    // The general JSON reader keeps the last duplicate. A script must never have ambiguous bindings or settings.
    struct ScriptKeys final : JSONHandler
    {
        std::vector<std::set<std::string>> objects;
        bool duplicate = false;
        void on_start_object() override
        {
            objects.emplace_back();
        }
        void on_end_object() override
        {
            objects.pop_back();
        }
        void on_key(std::string_view key) override
        {
            if (!objects.back().emplace(key).second) {
                duplicate = true;
            }
        }
    } keys;
    JSONStreamParser::Options options;
    options.singleDocument = true;
    JSONStreamParser parser(options);
    parser.set_handler(&keys);
    if (bytes.starts_with("\xEF\xBB\xBF")) {
        bytes.erase(0, 3);
    }
    if (!parser.feed(bytes) || !parser.finish() || keys.duplicate) {
        return std::unexpected(CommandError{"invalid_params", "Invalid JSON document.", "Provide one JSON object with no duplicate keys."});
    }
    return JSONDocument::from_json(bytes);
}

namespace
{
std::expected<JSONDocument, CommandError> read_recording_script(const std::filesystem::path& path, bool recipe)
{
    auto document = read_analyze_json(path, kMaxBytes);
    if (!document) {
        return std::unexpected(document.error());
    }
    const auto& script = *document;
    const auto& steps = script["steps"].to_array();
    const bool recording = script.object().size() == 5 && recording_result(analyze_file_kind_from_name(script["output_kind"].to_string()).value_or(AnalyzeFileKind::Unknown));
    if (script["mne_cpp_version"].to_string() != MNE_CPP_VERSION || steps.empty() || steps.size() > kMaxSteps) {
        return invalid_script("Unsupported version or invalid number of steps (1–256).");
    }
    if (recipe) {
        if (script["format"].to_string() == kSourceRecipeFormat) {
            const auto& roles = script["inputs"].to_array();
            if (script.object().size() != 5 || script["output_kind"].to_string() != "inverse" ||
                (roles != JSONArray{"measurement", "forward"} && roles != JSONArray{"measurement", "forward", "covariance"})) {
                return invalid_script("A source recipe requires measurement, forward and only for independent noise, covariance.");
            }
        } else if (!recording || script["format"].to_string() != kRecipeFormat || script["inputs"].to_array() != JSONArray{"measurement"}) {
            return invalid_script("Use a recipe from analyze.recipe.save. Use analyze.history.replay for a fixed script.");
        }
    } else if (((!recording || script["format"].to_string() != kFormat) && script["format"].to_string() != kSourceFormat) || !valid_digest(script["measurement_sha256"].to_string())) {
        return invalid_script("Replay requires a script with the original measurement SHA-256. Use analyze.recipe.apply for a recipe.");
    }
    return document;
}
} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::expected<AnalyzeCommands::SourceBranch, CommandError> AnalyzeCommands::source_stages(const JSONObject& script) const
{
    // source-1 fixes the edges by role: one raw prefix feeds the average and (unless external) covariance.
    // No session IDs, paths, arbitrary node references or executable commands cross the script boundary.
    const bool recipe = script["format"].to_string() == kSourceRecipeFormat;
    const bool external = recipe ? script["inputs"].to_array().size() == 3 : script.contains("covariance_sha256");
    const auto& steps = script["steps"].to_array();
    const std::size_t tail = external ? 3 : 4;
    if (script["output_kind"].to_string() != "inverse" || steps.size() < tail ||
        (!recipe && (script.size() != (external ? 7u : 6u) || !valid_digest(script["forward_sha256"].to_string()) || (external && !valid_digest(script["covariance_sha256"].to_string()))))) {
        return invalid_script("Expected one recording, forward solution and either a computed or an independent covariance.");
    }
    SourceBranch branch;
    branch.variable_inputs = recipe;
    branch.measurement_hash = script["measurement_sha256"].to_std_string();
    branch.forward_hash = script["forward_sha256"].to_std_string();
    branch.covariance_hash = script["covariance_sha256"].to_std_string();
    const auto average = steps.size() - tail;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto& step = steps[i];
        if (step.to_object().size() != 3 || !step["op_type"].is_string() || !step["attributes"].is_object() || !step["enabled"].is_bool() || (i >= average && !step["enabled"].to_bool())) {
            return invalid_script(std::format("Invalid source step {}. Only recording filters and resampling can be bypassed.", i + 1));
        }
        const auto command = step["op_type"].to_std_string();
        const auto attributes = step["attributes"].to_object();
        if (i == steps.size() - 1) {
            branch.snr = attributes["snr"].to_double();
            if (command != "analyze.results.apply_inverse" || attributes.size() != 5 || attributes["method"].to_string() != "dSPM" || !(branch.snr >= 0.1 && branch.snr <= 100.0) ||
                !attributes["condition"].is_number() || attributes["condition"].to_double() != 0 || !attributes["baseline"].to_bool() || attributes["pick_ori"].to_string() != "none") {
                return invalid_script("Use baseline-corrected dSPM, SNR 0.1–100, condition 0 and orientation norm.");
            }
        } else if (i == steps.size() - 2) {
            const auto fraction = [](const JSONValue& value) {
                return value.is_number() && value.to_double() >= 0 && value.to_double() <= 1;
            };
            if (command != "analyze.inverse.make" || attributes.size() != 3 || !fraction(attributes["loose"]) || !fraction(attributes["depth"]) || !attributes["fixed"].is_bool() || (attributes["fixed"].to_bool() && attributes["loose"].to_double() != 0)) {
                return invalid_script("Invalid inverse operation or orientation and depth settings.");
            }
            branch.inverse = attributes;
        } else {
            const auto kind = i < average ? AnalyzeFileKind::Raw : (i == average ? AnalyzeFileKind::Evoked : AnalyzeFileKind::Covariance);
            auto stage = recording_stage(command, attributes, step["enabled"].to_bool(), kind, i + 1);
            if (!stage) {
                return std::unexpected(stage.error());
            }
            if (kind == AnalyzeFileKind::Covariance) {
                branch.noise = std::move(*stage);
            } else {
                branch.average.push_back(std::move(*stage));
            }
        }
    }
    return branch;
}

//=============================================================================================================

std::expected<JSONObject, CommandError> AnalyzeCommands::history_script(const AnalyzeSession::File& result) const
{
    if (result.processing.empty() || result.processing.size() > kMaxSteps) {
        return invalid_script("Choose a branch of 1–256 steps.");
    }
    const bool source = result.content->kind == AnalyzeFileKind::Inverse;
    JSONObject script;
    if (source) {
        auto bindings = source_bindings(result.processing);
        if (!bindings) {
            return std::unexpected(bindings.error());
        }
        script = std::move(*bindings);
    } else if (!recording_result(result.content->kind)) {
        return invalid_script("Unsupported result kind.");
    } else if (const auto stages = recording_stages(result, 0, {}); !stages) {
        return std::unexpected(stages.error());
    }
    const auto digest = result.processing[0]["verification"]["provenance"]["input_hashes"]["measurement"].to_std_string();
    if (!valid_digest(digest)) {
        return invalid_script("The original recording has no valid SHA-256 in this history.");
    }
    JSONArray steps;
    for (const auto& node : result.processing) {
        if (node["tool_version"].to_string() != MNE_CPP_VERSION || (node.to_object().contains("enabled") && !node["enabled"].is_bool())) {
            return invalid_script("This history contains an incompatible step version or bypass state.");
        }
        steps.append(JSONObject{{"op_type", node["op_type"]}, {"attributes", node["attributes"]}, {"enabled", node["enabled"].to_bool(true)}});
    }
    script.insert("format", std::string(source ? kSourceFormat : kFormat));
    script.insert("mne_cpp_version", MNE_CPP_VERSION);
    script.insert("measurement_sha256", digest);
    script.insert("output_kind", std::string(analyze_file_kind_name(result.content->kind)));
    script.insert("steps", steps);
    return script;
}

//=============================================================================================================

void AnalyzeCommands::register_recording_scripts()
{
    const auto file = [](const std::string& title, const std::string& help) {
        return analyze_file_property(title, help).without({"default"});
    };
    for (const bool recipe : {false, true}) {
        add(CommandEntry{
            .id = recipe ? "analyze.recipe.save" : "analyze.history.export",
            .label = recipe ? "Save analysis recipe" : "Export analysis script",
            .group = recipe ? "Recipes" : "History",
            .description = recipe ? "Save processing settings, step order and bypass states for another recording or dSPM graph. A recipe names its variable inputs instead of fixing their digests." : "Save a recording branch or a recomputed dSPM graph as JSON with input SHA-256 digests, version, settings, order and bypass states. No paths, sample arrays or cached results are required for replay.",
            .kind = CommandKind::Command,
            .params = analyze_object_schema(JSONObject{{"result", file("Result", "An open raw, evoked, covariance or recomputed inverse ID from analyze.history.list.")}, {"file", file(recipe ? "Recipe" : "Script", "A new .json file.")}}, {"result", "file"}),
            .result = analyze_result_schema(recipe ? "{file, output_kind, steps, inputs}" : "{file, output_kind, steps, measurement_sha256}"),
            .effects = EffectWriteFile,
            .examples = {JSONObject{{"result", "f3"}, {"file", recipe ? "average-recipe.json" : "auditory.json"}}},
            .handler = [this, recipe](const JSONObject& params) -> CommandOutcome {
                const auto* result = m_session.file(params["result"].to_std_string());
                if (!result) {
                    return invalid_script("Choose an open processing result.");
                }
                auto script = history_script(*result);
                if (!script) {
                    return std::unexpected(script.error());
                }
                const bool source = result->content->kind == AnalyzeFileKind::Inverse;
                if (source) {
                    if (const auto validated = source_stages(*script); !validated) {
                        return std::unexpected(validated.error());
                    }
                }
                if (recipe) {
                    JSONArray roles{"measurement"};
                    if (source) {
                        roles.append("forward");
                        if (script->contains("covariance_sha256")) {
                            roles.append("covariance");
                        }
                    }
                    *script = script->without({"measurement_sha256", "forward_sha256", "covariance_sha256"});
                    script->insert("format", std::string(source ? kSourceRecipeFormat : kRecipeFormat));
                    script->insert("inputs", roles);
                }
                const auto bytes = JSONDocument(*script).to_json();
                if (bytes.empty() || bytes.size() > kMaxBytes || to_lower(utf8_from_path(path_from_utf8(params["file"].to_string()).extension())) != ".json") {
                    return invalid_script("The script must fit in a new .json file of at most 1 MiB.");
                }
                const auto destination = analyze_output_file(params, {});
                if (!destination) {
                    return std::unexpected(destination.error());
                }
                std::ofstream output(*destination, std::ios::binary | std::ios::noreplace);
                if (!output) {
                    return std::unexpected(CommandError{"io_error", "Cannot create the recording script.", "Choose a new writable .json file."});
                }
                output << bytes;
                output.close();
                if (!output) {
                    std::error_code ignored;
                    std::filesystem::remove(*destination, ignored);
                    return std::unexpected(CommandError{"io_error", "Could not finish the recording script.", "Check available space."});
                }
                const auto binding = recipe ? "inputs" : "measurement_sha256";
                return JSONObject{{"file", utf8_from_path(*destination)}, {"output_kind", (*script)["output_kind"]}, {"steps", static_cast<std::int64_t>(result->processing.size())}, {binding, (*script)[binding]}};
            },
        });

        CommandEntry replay;
        if (recipe) {
            replay.id = "analyze.recipe.apply";
            replay.label = "Apply analysis recipe";
            replay.group = "Recipes";
            replay.description = "Process another raw FIFF recording with a saved recipe. For dSPM bind a matching forward solution and any independent noise covariance explicitly. The new history records the actual input digests.";
            replay.params = analyze_object_schema(JSONObject{{"recipe", file("Recipe", "A JSON file from analyze.recipe.save.")}, {"measurement", file("Recording", "A raw FIFF file or open raw ID.")}, {"file", file("New result", "A new _raw.fif, -ave.fif or -cov.fif file for a recording recipe.")}, {"directory", file("Source folder", "A new directory instead of a file for dSPM.")}, {"forward", file("Forward", "Open matching forward solution ID for dSPM.")}, {"covariance", file("Noise", "Open covariance ID only for independent noise.")}}, {"recipe", "measurement"});
            replay.result = analyze_result_schema("{job, label}; the job returns a recording result or the evoked, covariance and inverse IDs and dSPM peak, with processing nodes.");
            replay.examples = {JSONObject{{"recipe", "average-recipe.json"}, {"measurement", "MEG/sample/sample_audvis_raw.fif"}, {"file", "second-ave.fif"}}};
        } else {
            replay.id = "analyze.history.replay";
            replay.label = "Replay analysis script";
            replay.group = "History";
            replay.description = "Reproduce a recording branch or dSPM graph in a new session. Checks the version and each input SHA-256. For dSPM give a directory and open forward ID instead of a file; give a covariance ID only for independent noise.";
            replay.params = analyze_object_schema(JSONObject{{"script", file("Script", "A JSON file from analyze.history.export.")}, {"measurement", file("Original recording", "The matching raw file or open ID.")}, {"file", file("New recording result", "A new _raw.fif, -ave.fif or -cov.fif file.")}, {"directory", file("New source branch", "A new output directory for dSPM.")}, {"forward", file("Forward solution", "Open forward ID for dSPM.")}, {"covariance", file("Independent noise", "Open covariance ID only for a separate noise input.")}}, {"script", "measurement"});
            replay.result = analyze_result_schema("{job, label}; the job returns processing nodes and either the new file and id or evoked, covariance and inverse IDs and the dSPM peak.");
            replay.examples = {JSONObject{{"script", "auditory.json"}, {"measurement", "MEG/sample/sample_audvis_raw.fif"}, {"file", "replayed-ave.fif"}}};
        }
        replay.effects = EffectConfigure | EffectWriteFile;
        add_job(std::move(replay), [this, recipe](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
            const auto script = read_recording_script(path_from_utf8(params[recipe ? "recipe" : "script"].to_string()), recipe);
            if (!script) {
                return std::unexpected(script.error());
            }
            if ((*script)["format"].to_string() == kSourceFormat || (*script)["format"].to_string() == kSourceRecipeFormat) {
                auto branch = source_stages(script->object());
                if (!branch) {
                    return std::unexpected(branch.error());
                }
                return plan_source_branch(params, std::move(*branch));
            }
            if (params.contains("forward") || params.contains("covariance") || params.contains("directory")) {
                return invalid_script("For a recording script provide only script, measurement and file.");
            }
            const auto kind = analyze_file_kind_from_name((*script)["output_kind"].to_string()).value_or(AnalyzeFileKind::Unknown);
            const auto suffix = kind == AnalyzeFileKind::Raw ? "_raw.fif" : (kind == AnalyzeFileKind::Evoked ? "-ave.fif" : "-cov.fif");
            if (!to_lower(params["file"].to_std_string()).ends_with(suffix)) {
                return invalid_script(std::format("The new file for this script must end with {}.", suffix));
            }
            auto stages = script_stages(*script);
            if (!stages) {
                return std::unexpected(stages.error());
            }
            if (recipe) {
                return plan_recording_replay(params, std::move(*stages), std::nullopt, "analyze.recipe.apply", "Apply recording recipe");
            }
            return plan_recording_replay(params, std::move(*stages), (*script)["measurement_sha256"].to_std_string(), "analyze.history.replay", "Replay recording script");
        });
    }
    register_batch_command();
}

//=============================================================================================================

std::expected<std::vector<AnalyzeCommands::RecordingStage>, CommandError> AnalyzeCommands::script_stages(const JSONDocument& script) const
{
    const auto kind = analyze_file_kind_from_name(script["output_kind"].to_string()).value_or(AnalyzeFileKind::Unknown);
    const auto& steps = script["steps"].to_array();
    std::vector<RecordingStage> stages;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto& step = steps[i];
        if (step.to_object().size() != 3 || !step["op_type"].is_string() || !step["attributes"].is_object() || !step["enabled"].is_bool()) {
            return invalid_script(std::format("Step {} must contain only op_type, attributes and enabled.", i + 1));
        }
        auto stage = recording_stage(step["op_type"].to_std_string(), step["attributes"].to_object(), step["enabled"].to_bool(), i + 1 == steps.size() ? kind : AnalyzeFileKind::Raw, i + 1);
        if (!stage) {
            return std::unexpected(stage.error());
        }
        stages.push_back(std::move(*stage));
    }
    return stages;
}

//=============================================================================================================

void AnalyzeCommands::register_batch_command()
{
    CommandEntry entry;
    entry.id = "analyze.batch.run";
    entry.label = "BIDS recipe";
    entry.group = "Batch";
    entry.description = "Apply a recording recipe to matching single-file FIFF runs. Uses embedded FIFF metadata and triggers. Resume only verified results; report failures per recording in BIDS path order, even with parallel jobs.";
    JSONObject fields{{"recipe", analyze_file_property("Recipe", "A recording recipe from analyze.recipe.save.").without({"default"})},
                      {"bids_root", analyze_file_property("BIDS root", "The source dataset.").without({"default"})},
                      {"directory", analyze_file_property("Output folder", "A new folder outside the source tree or a matching previous batch.").without({"default"})}};
    for (const auto& [key, title] : {std::pair{"subject", "Subject"}, {"session", "Session"}, {"task", "Task"}, {"run_label", "Run"}}) {
        fields.insert(key, JSONObject{{"type", "string"}, {"title", title}, {"description", "Exact BIDS label without its prefix, keeping leading zeros. Empty selects all."}});
    }
    fields.insert("jobs", JSONObject{{"type", "integer"}, {"minimum", 1}, {"default", 1}, {"title", "Parallel jobs"}, {"description", "Maximum recordings in memory at once, limited by the shared thread pool. Leave at 1 for large files."}});
    fields.insert("derivatives", analyze_file_property("Derivatives", "Optional new folder for a BIDS derivative snapshot of a complete raw MEG selection. Leave blank for batch results only."));
    entry.params = analyze_object_schema(fields, {"recipe", "bids_root", "directory"});
    entry.result = analyze_result_schema("{job, label}; the job returns processed, reused, failed, ordered runs with digests or structured errors, reports.group and reports.subjects relative to the batch folder, and the requested derivatives directory only after complete publication.");
    entry.effects = EffectConfigure | EffectWriteFile;
    entry.examples = {JSONObject{{"recipe", "resample.json"}, {"bids_root", "study"}, {"directory", "derivatives"}}};
    add_job(std::move(entry), [this](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const auto script = read_recording_script(path_from_utf8(params["recipe"].to_string()), true);
        if (!script) {
            return std::unexpected(script.error());
        }
        if ((*script)["format"].to_string() == kSourceRecipeFormat) {
            return invalid_script("Source recipes require explicit per-recording inputs. Use analyze.recipe.apply with a matching forward solution.");
        }
        auto stages = script_stages(*script);
        if (!stages) {
            return std::unexpected(stages.error());
        }
        return batch_plan(params, script->object(), std::move(*stages));
    });
}
