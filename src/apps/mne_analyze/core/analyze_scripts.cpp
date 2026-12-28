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
constexpr std::size_t kMaxBytes = 1024 * 1024;
constexpr std::size_t kMaxSteps = 256;

std::unexpected<CommandError> invalid_script(std::string reason)
{
    return std::unexpected(CommandError{"invalid_params", std::move(reason), "Use analyze.history.export on a raw, average or covariance result from this version of Analyze."});
}

bool valid_digest(std::string_view value)
{
    return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

bool recording_result(AnalyzeFileKind kind)
{
    return kind == AnalyzeFileKind::Raw || kind == AnalyzeFileKind::Evoked || kind == AnalyzeFileKind::Covariance;
}

std::expected<JSONDocument, CommandError> read_recording_script(const std::filesystem::path& path)
{
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return std::unexpected(CommandError{"not_found", "Recording script not found.", "Choose a local JSON file from analyze.history.export."});
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error || size == 0 || size > kMaxBytes) {
        return invalid_script("Expected a nonempty recording script of at most 1 MiB.");
    }
    std::ifstream input(path, std::ios::binary);
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(size)) || input.peek() != std::char_traits<char>::eof()) {
        return std::unexpected(CommandError{"io_error", "Could not read the complete recording script.", "Check permissions and that the file is not being edited."});
    }
    auto script = JSONDocument::from_json(bytes);
    const auto& steps = script["steps"].to_array();
    if (script.object().size() != 5 || script["format"].to_string() != kFormat || script["mne_cpp_version"].to_string() != MNE_CPP_VERSION ||
        !valid_digest(script["measurement_sha256"].to_string()) || steps.empty() || steps.size() > kMaxSteps || !recording_result(analyze_file_kind_from_name(script["output_kind"].to_string()).value_or(AnalyzeFileKind::Unknown))) {
        return invalid_script("Invalid recording script, unsupported version or invalid number of steps (1–256).");
    }
    return script;
}
} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

void AnalyzeCommands::register_recording_scripts()
{
    const auto file = [](const std::string& title, const std::string& help) {
        return analyze_file_property(title, help).without({"default"});
    };
    add(CommandEntry{
        .id = "analyze.history.export",
        .label = "Export recording script",
        .group = "History",
        .description = "Save one recording branch as JSON, including its input SHA-256, software version, parameters, order and bypass states. No file paths, sample arrays or cached results are required for replay.",
        .kind = CommandKind::Command,
        .params = analyze_object_schema(JSONObject{{"result", file("Result", "An open raw, evoked or covariance ID from analyze.history.list.")}, {"file", file("Script", "A new .json file.")}}, {"result", "file"}),
        .result = analyze_result_schema("{file, output_kind, steps, measurement_sha256}"),
        .effects = EffectWriteFile,
        .examples = {JSONObject{{"result", "f3"}, {"file", "auditory.json"}}},
        .handler = [this](const JSONObject& params) -> CommandOutcome {
            const auto* result = m_session.file(params["result"].to_std_string());
            if (!result || !recording_result(result->content->kind) || result->processing.empty() || result->processing.size() > kMaxSteps) {
                return invalid_script("Choose a recording branch of 1–256 steps, ending in raw data, an average or a covariance.");
            }
            const auto stages = recording_stages(*result, 0, {});
            if (!stages) {
                return std::unexpected(stages.error());
            }
            const auto digest = result->processing[0]["verification"]["provenance"]["input_hashes"]["measurement"].to_std_string();
            if (!valid_digest(digest)) {
                return invalid_script("The original recording has no valid SHA-256 in this history.");
            }
            JSONArray steps;
            for (const auto& stage : *stages) {
                if (result->processing[steps.size()]["tool_version"].to_string() != MNE_CPP_VERSION) {
                    return invalid_script("This history contains a step from another software version.");
                }
                steps.append(JSONObject{{"op_type", stage.command}, {"attributes", stage.attributes}, {"enabled", stage.enabled}});
            }
            const auto kind = std::string(analyze_file_kind_name(result->content->kind));
            const auto bytes = JSONDocument(JSONObject{{"format", std::string(kFormat)}, {"mne_cpp_version", MNE_CPP_VERSION}, {"measurement_sha256", digest}, {"output_kind", kind}, {"steps", steps}}).to_json();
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
            return JSONObject{{"file", utf8_from_path(*destination)}, {"output_kind", kind}, {"steps", static_cast<std::int64_t>(steps.size())}, {"measurement_sha256", digest}};
        },
    });

    CommandEntry replay;
    replay.id = "analyze.history.replay";
    replay.label = "Replay recording script";
    replay.group = "History";
    replay.description = "Run an exported JSON recording script against the original recording, even in a new session. Checks version and SHA-256. Only registered recording operations are permitted. Writes a new FIFF result and opens its history.";
    replay.params = analyze_object_schema(JSONObject{{"script", file("Script", "A JSON file from analyze.history.export.")}, {"measurement", file("Original recording", "The matching raw file or open ID.")}, {"file", file("New result", "A new _raw.fif, -ave.fif or -cov.fif file matching the script output.")}}, {"script", "measurement", "file"});
    replay.result = analyze_result_schema("{job, label}; the job returns the new file, id, operation result and processing nodes.");
    replay.effects = EffectConfigure | EffectWriteFile;
    replay.examples = {JSONObject{{"script", "auditory.json"}, {"measurement", "MEG/sample/sample_audvis_raw.fif"}, {"file", "replayed-ave.fif"}}};
    add_job(std::move(replay), [this](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const auto script = read_recording_script(path_from_utf8(params["script"].to_string()));
        if (!script) {
            return std::unexpected(script.error());
        }
        const auto kind = analyze_file_kind_from_name((*script)["output_kind"].to_string()).value_or(AnalyzeFileKind::Unknown);
        const auto suffix = kind == AnalyzeFileKind::Raw ? "_raw.fif" : (kind == AnalyzeFileKind::Evoked ? "-ave.fif" : "-cov.fif");
        if (!to_lower(params["file"].to_std_string()).ends_with(suffix)) {
            return invalid_script(std::format("The new file for this script must end with {}.", suffix));
        }
        const auto& steps = (*script)["steps"].to_array();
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
        return plan_recording_replay(params, std::move(stages), (*script)["measurement_sha256"].to_std_string(), "analyze.history.replay", "Replay recording script");
    });
}
