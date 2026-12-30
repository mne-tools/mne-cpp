//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_batch.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Resume verified Analyze recording recipes on a selection of BIDS runs.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_commands.h"
#include "analyze_schema.h"
#include <mne/base/base.h>
#include <mne/core/core.h>
#include <mne/engine/engine.h>
#include <mne/io/io.h>
#include <mne/ml/model_store.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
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
namespace fs = std::filesystem;

bool matches(const BIDSPath& path, const JSONObject& params)
{
    const auto match = [&](const char* key, const std::string& label) {
        const auto requested = params[key].to_string();
        return requested.empty() || requested == label;
    };
    return match("subject", path.subject()) && match("session", path.session()) && match("task", path.task()) && match("run_label", path.run());
}

std::string portable_path(const fs::path& relative)
{
    const auto bytes = relative.generic_u8string();
    return std::string(bytes.begin(), bytes.end());
}

bool inside(const fs::path& file, const fs::path& root)
{
    const auto relative = file.lexically_relative(root);
    return !relative.empty() && *relative.begin() != "..";
}

std::unexpected<CommandError> batch_error(std::string reason)
{
    return std::unexpected(CommandError{"invalid_params", std::move(reason), "Use a BIDS dataset with single-file raw FIFF recordings and a separate batch output folder."});
}

std::unexpected<CommandError> output_error(std::string reason)
{
    return std::unexpected(CommandError{"io_error", std::move(reason), "Choose a new writable output folder. Existing results are never replaced."});
}

bool write_document(const fs::path& path, const JSONObject& object)
{
    std::ofstream stream(path, std::ios::binary | std::ios::noreplace);
    stream << JSONDocument(object).to_json();
    stream.close();
    return stream.good();
}

CommandOutcome run_one(const BIDSRecording& recording, const fs::path& output, const JSONObject& recipe,
                       const viz::JobContext& job, const auto& process)
{
    const auto& path = recording.path;
    if (to_lower(path.extension()) != ".fif" || !path.split().empty()) {
        return batch_error("Split and non-FIFF recordings cannot be processed by this recipe.");
    }
    std::error_code error;
    const auto source = fs::canonical(path.file_path(), error);
    if (error || !inside(source, path.root()) || !fs::is_regular_file(source, error)) {
        return batch_error("The input is missing or outside the dataset.");
    }
    const auto raw = read_raw(source);
    if (!raw) {
        return std::unexpected(analyze_error_of(raw.error()));
    }
    if (recording.sfreq && std::abs(*recording.sfreq - raw->info.sfreq) > 1e-6 * raw->info.sfreq) {
        return batch_error("The sampling frequency in the sidecar differs from the FIFF header.");
    }
    if (!recording.channels.empty() && (recording.channel_count() != raw->info.nchan || !std::ranges::is_permutation(recording.bads, raw->info.bads))) {
        return batch_error("The channel count or bad-channel list in channels.tsv differs from the FIFF header.");
    }
    const auto digest = file_sha256(source);
    if (!digest) {
        return std::unexpected(analyze_error_of(digest.error()));
    }
    const auto stem = path.file_path().stem();
    if (stem.empty() || stem == "." || stem == "..") {
        return batch_error("Invalid BIDS recording name.");
    }
    const auto folder = output / stem;
    const auto kind = recipe["output_kind"].to_string();
    const std::string name = kind == "raw" ? "result_raw.fif" : (kind == "evoked" ? "result-ave.fif" : "result-cov.fif");
    const auto relative = portable_path(path.file_path().lexically_relative(path.root()));
    JSONObject record{{"input", relative}, {"measurement_sha256", *digest}, {"file", portable_path(stem / name)}};
    if (fs::exists(folder, error)) {
        const auto sidecar = folder / "provenance.json";
        if (fs::is_symlink(folder, error) || fs::is_symlink(sidecar, error) || fs::is_symlink(folder / name, error) || !fs::is_regular_file(folder / name, error)) {
            return output_error("Cannot resume a linked or incomplete result.");
        }
        const auto saved = read_analyze_json(sidecar, 16 * 1024 * 1024);
        const auto result = file_sha256(folder / name);
        if (!saved || !result || (*saved)["recipe"].to_object() != recipe || (*saved)["input"].to_string() != relative || (*saved)["file"] != record["file"] ||
            (*saved)["measurement_sha256"].to_string() != *digest || (*saved)["output_sha256"].to_string() != *result ||
            (*saved)["processing"].to_array().size() != recipe["steps"].to_array().size()) {
            return output_error("The existing result does not match this input, recipe or output digest.");
        }
        record.insert("output_sha256", *result);
        record.insert("state", "reused");
        return record;
    }
    // Stage beside the final run so a single same-volume rename publishes the FIFF and provenance together.
    TemporaryDirectory pending(utf8_from_path(output / ".pending"));
    if (!pending.is_valid()) {
        return output_error("Cannot stage the run in the output folder.");
    }
    const auto result = process(source, pending.file_path(name), *digest);
    if (!result) {
        return std::unexpected(result.error());
    }
    const auto& nodes = (*result)["processing"].to_array();
    const auto after = file_sha256(source);
    if (!after || *after != *digest || nodes.empty()) {
        return batch_error("The input changed during processing or the history is missing.");
    }
    record.insert("output_sha256", nodes[nodes.size() - 1]["output_sha256"]);
    auto provenance = record;
    provenance.insert("recipe", recipe);
    provenance.insert("processing", nodes);
    if (!write_document(pending.file_path("provenance.json"), provenance)) {
        return output_error("Cannot save the run's provenance.");
    }
    if (job.cancelled()) {
        return std::unexpected(CommandError{"cancelled", "Batch cancelled.", {}});
    }
    fs::rename(pending.path(), folder, error);
    if (error) {
        return output_error(error.message());
    }
    pending.set_auto_remove(false);
    record.insert("state", "processed");
    return record;
}
} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

viz::JobPlan AnalyzeCommands::batch_plan(const JSONObject& params, JSONObject recipeDocument, std::vector<RecordingStage> validatedStages)
{
    viz::JobPlan plan;
    plan.label = "Run BIDS recipe";
    plan.work = [params, recipe = std::move(recipeDocument), stages = std::move(validatedStages)](const viz::JobContext& job) -> CommandOutcome {
        std::error_code error;
        const auto root = fs::canonical(path_from_utf8(params["bids_root"].to_string()), error);
        if (error || params["bids_root"].to_string().empty() || params["directory"].to_string().empty()) {
            return batch_error("Choose both a dataset and an output folder.");
        }
        const auto destination = fs::absolute(path_from_utf8(params["directory"].to_string()), error);
        if (error) {
            return output_error(error.message());
        }
        const auto output = fs::weakly_canonical(destination, error);
        if (error || inside(output, root) || inside(root, output)) {
            return batch_error("Input and output trees must be separate.");
        }
        const auto dataset = BIDSDataset::read(root);
        if (!dataset) {
            return std::unexpected(analyze_error_of(dataset.error()));
        }
        const auto& recordings = dataset->recordings();
        if (std::ranges::none_of(recordings, [&](const auto& item) { return matches(item.path, params); })) {
            return batch_error("No BIDS recording matches the specified labels.");
        }
        const JSONObject manifest{{"format", "mne-analyze/batch-1"}, {"recipe", recipe}};
        const auto marker = output / "batch.json";
        if (fs::create_directory(output, error)) {
            if (!write_document(marker, manifest)) {
                return output_error("Cannot save the batch recipe.");
            }
        } else {
            const auto saved = read_analyze_json(marker, 2 * 1024 * 1024);
            if (error || !saved || saved->object() != manifest) {
                return output_error("Choose a new directory or resume with the original recipe and version.");
            }
        }
        JSONArray runs;
        std::int64_t processed = 0, reused = 0, failed = 0;
        for (const auto& recording : recordings) {
            if (!matches(recording.path, params)) {
                continue;
            }
            if (job.cancelled()) {
                return std::unexpected(CommandError{"cancelled", "Batch cancelled.", "Run again with the same folder to reuse completed runs."});
            }
            const auto result = run_one(recording, output, recipe, job, [&](const auto& source, const auto& target, const std::string& digest) {
                return recording_work(stages, digest, source, target)(job);
            });
            if (!result) {
                if (job.cancelled()) {
                    return std::unexpected(result.error());
                }
                ++failed;
                runs.append(JSONObject{{"input", portable_path(recording.path.file_path().lexically_relative(root))}, {"state", "failed"}, {"error", result.error().to_json()}});
            } else {
                if ((*result)["state"].to_string() == "reused") {
                    ++reused;
                } else {
                    ++processed;
                }
                runs.append(*result);
            }
        }
        return JSONObject{{"processed", processed}, {"reused", reused}, {"failed", failed}, {"runs", runs}};
    };
    return plan;
}
