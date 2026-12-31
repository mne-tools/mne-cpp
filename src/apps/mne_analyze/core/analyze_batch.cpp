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
#include <mne/mna/mna.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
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

struct SubjectReport
{
    std::vector<StringList> recordings;
    std::size_t processed = 0;
    std::size_t reused = 0;
    std::size_t failed = 0;
};

bool write_report(const fs::path& path, const viz::Report& report)
{
    std::ofstream stream(path, std::ios::binary | std::ios::noreplace);
    stream << report.to_html();
    stream.close();
    return stream.good();
}

std::expected<JSONObject, CommandError> batch_reports(const fs::path& output, const JSONObject& recipe, const JSONArray& runs, const viz::JobContext& job)
{
    std::map<std::string, SubjectReport> subjects;
    for (const auto& run : runs) {
        auto& subject = subjects[run["subject"].to_std_string()];
        const auto state = run["state"].to_std_string();
        std::string detail;
        if (state == "failed") {
            ++subject.failed;
            detail = run["error"]["code"].to_std_string() + ": " + run["error"]["hint"].to_std_string();
        } else {
            if (state == "processed") {
                ++subject.processed;
            } else {
                ++subject.reused;
            }
            detail = run["file"].to_std_string();
        }
        subject.recordings.push_back({run["input"].to_std_string(), state, detail});
    }
    // Each selection gets a snapshot: resuming a subset must not replace an earlier group report.
    TemporaryDirectory snapshot(utf8_from_path(output / "reports"));
    if (!snapshot.is_valid()) {
        return output_error("Cannot create a report folder. Completed runs remain available for resume.");
    }
    viz::Report group("BIDS batch results");
    group.add_text("Selection", std::format("Recordings: {} · Subjects: {}. Reused results passed input and output digest checks.", runs.size(), subjects.size()));
    std::vector<StringList> rows;
    StringList files;
    JSONArray pages;
    for (const auto& [subject, data] : subjects) {
        if (job.cancelled()) {
            return std::unexpected(CommandError{"cancelled", "Report generation cancelled.", "Resume the same batch to generate reports."});
        }
        const auto filename = std::format("subject-{:03}.html", rows.size() + 1);
        viz::Report page("BIDS recordings · sub-" + subject);
        page.add_table("Recordings", {"Input relative to dataset", "Status", "Result relative to batch folder or recovery hint"}, data.recordings);
        page.add_text("Provenance", "The provenance.json beside each output contains the recording and result digests, settings and processing history. Failed runs have no verified result.");
        if (!write_report(snapshot.file_path(filename), page)) {
            return output_error("Could not finish a subject report. Resume to reuse completed runs.");
        }
        pages.append(JSONObject{{"subject", subject}, {"file", portable_path(snapshot.path().filename() / filename)}});
        files.push_back(filename);
        rows.push_back({"sub-" + subject, std::to_string(data.processed), std::to_string(data.reused), std::to_string(data.failed)});
    }
    if (!group.add_linked_table("Subjects", {"Subject", "Processed", "Reused", "Failed"}, rows, files)) {
        return output_error("Cannot link the subject reports.");
    }
    std::vector<StringList> operations;
    for (const auto& step : recipe["steps"].to_array()) {
        operations.push_back({std::to_string(operations.size() + 1), step["op_type"].to_std_string(), step["enabled"].to_bool() ? "Enabled" : "Bypassed"});
    }
    group.add_table("Recording recipe", {"Step", "Operation", "State"}, operations);
    group.add_text("Interpretation", "Counts describe file processing, not recording quality or group statistics. Check subject reports for failures before pooling data.");
    if (!write_report(snapshot.file_path("index.html"), group)) {
        return output_error("Could not finish the group report. Resume to reuse completed runs.");
    }
    snapshot.set_auto_remove(false);
    return JSONObject{{"group", portable_path(snapshot.path().filename() / "index.html")}, {"subjects", pages}};
}

bool matches_history(const JSONArray& history, const JSONObject& recipe, std::string inputHash, const std::string& outputHash)
{
    const auto& steps = recipe["steps"].to_array();
    if (history.empty() || history.size() != steps.size()) {
        return false;
    }
    // A valid outer digest does not establish that the recorded processing graph belongs to this run.
    PipelinePort input;
    input.name = "measurement";
    input.data_kind = PortDataKind::FiffRaw;
    PipelinePort output;
    output.name = "result";
    output.direction = PortDirection::Output;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const auto& step = steps[i];
        const auto& node = history[i];
        const auto& provenance = node["verification"]["provenance"];
        const auto id = std::format("step-{}", i + 1);
        const auto command = step["op_type"].to_string();
        const auto digest = node["output_sha256"].to_std_string();
        output.data_kind = command == "analyze.evoked.average" ? PortDataKind::Evoked : (command == "analyze.covariance.compute" ? PortDataKind::Covariance : PortDataKind::FiffRaw);
        output.cached_result_hash = digest;
        if (node["id"].to_string() != id || node["op_type"] != step["op_type"] || node["attributes"] != step["attributes"] ||
            node["exec_mode"].to_string() != "batch" || !node["dirty"].is_bool() || node["dirty"].to_bool() ||
            node["tool_version"] != recipe["mne_cpp_version"] || provenance["mne_cpp_version"] != recipe["mne_cpp_version"] ||
            provenance["input_hashes"].to_object() != JSONObject{{"measurement", inputHash}} ||
            node["inputs"].to_array() != JSONArray{input.to_json()} || node["outputs"].to_array() != JSONArray{output.to_json()} ||
            digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != std::string::npos) {
            return false;
        }
        const bool enabled = step["enabled"].to_bool();
        if ((node.to_object().contains("enabled") && !node["enabled"].is_bool()) || node["enabled"].to_bool(true) != enabled ||
            (!enabled && digest != inputHash)) {
            return false;
        }
        input.source_node_id = id;
        input.source_port_name = "result";
        inputHash = digest;
    }
    return inputHash == outputHash;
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
    const auto matches_rate = [rate = raw->info.sfreq](double hz) {
        return std::isfinite(hz) && hz > 0 && std::abs(hz - rate) <= 1e-6 * rate;
    };
    if (recording.sfreq && !matches_rate(*recording.sfreq)) {
        return batch_error("The sampling frequency in the sidecar differs from the FIFF header.");
    }
    if (!recording.channels.empty()) {
        // Check the selected run before cache lookup. A FIFF digest cannot detect edits to its sidecars.
        const auto channels = BIDSChannel::read_tsv(recording.channels);
        const auto conflict = [](std::string reason) {
            return std::unexpected(CommandError{"invalid_params", std::move(reason), "Check channels.tsv against the original FIFF header, then resume the batch."});
        };
        if (channels.size() != raw->info.ch_names.size()) {
            return conflict(std::format("channels.tsv lists {} channels but the FIFF header contains {}.", channels.size(), raw->info.ch_names.size()));
        }
        std::vector<std::string> bads;
        for (std::size_t i = 0; i < channels.size(); ++i) {
            const auto& channel = channels[i];
            if (channel.name != raw->info.ch_names[i]) {
                return conflict(std::format("Channel {} is '{}' in channels.tsv but '{}' in the FIFF header.", i + 1, channel.name, raw->info.ch_names[i]));
            }
            if (!channel.samplingFreq.empty() && !matches_rate(to_double(channel.samplingFreq).value_or(0.0))) {
                return conflict(std::format("Channel '{}' has sampling_frequency '{}' in channels.tsv. The FIFF sampling rate is {} Hz.", channel.name, channel.samplingFreq, raw->info.sfreq));
            }
            if (iequals(channel.status, "bad")) {
                bads.push_back(channel.name);
            }
        }
        if (!std::ranges::is_permutation(bads, raw->info.bads)) {
            return conflict("The bad-channel list in channels.tsv differs from the FIFF header.");
        }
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
    JSONObject record{{"subject", path.subject()}, {"input", relative}, {"measurement_sha256", *digest}, {"file", portable_path(stem / name)}};
    if (fs::exists(folder, error)) {
        const auto sidecar = folder / "provenance.json";
        if (fs::is_symlink(folder, error) || fs::is_symlink(sidecar, error) || fs::is_symlink(folder / name, error) || !fs::is_regular_file(folder / name, error)) {
            return output_error("Cannot resume a linked or incomplete result.");
        }
        const auto saved = read_analyze_json(sidecar, 16 * 1024 * 1024);
        const auto result = file_sha256(folder / name);
        if (!saved || !result || (*saved)["recipe"].to_object() != recipe || (*saved)["input"].to_string() != relative || (*saved)["file"] != record["file"] ||
            (*saved)["measurement_sha256"].to_string() != *digest || (*saved)["output_sha256"].to_string() != *result) {
            return output_error("The existing result does not match this input, recipe or output digest.");
        }
        if ((*saved)["subject"].to_string() != path.subject() || !matches_history((*saved)["processing"].to_array(), recipe, *digest, *result)) {
            return output_error("The saved processing history does not connect this recording to the result with the selected recipe.");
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

std::expected<void, CommandError> export_events(const BIDSRecording& source, const BIDSPath& target, const Raw& raw)
{
    if (source.events_file.empty()) {
        return {};
    }
    std::vector<std::string> headers;
    auto rows = BIDSTSVFile::read_tsv(source.events_file, headers);
    if (headers.size() < 2 || headers[0] != "onset" || headers[1] != "duration") {
        return batch_error("The event table must start with onset and duration in seconds.");
    }
    // BIDS onsets are relative to the first stored sample, not the acquisition clock. Only the
    // optional sample column changes grid. Do not round the onset or invent an event at a boundary.
    const bool hasSample = std::ranges::contains(headers, "sample");
    const double last = static_cast<double>(raw.last_samp) - raw.first_samp;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        auto& row = rows[i];
        const auto invalid = [&](std::string_view column) {
            return std::unexpected(CommandError{"invalid_params",
                                                std::format("{}: event {} has an invalid {}.", utf8_from_path(source.events_file.filename()), i + 1, column),
                                                "Use finite seconds or n/a for onset and duration in events.tsv. Duration cannot be negative. Then resume the batch."});
        };
        const auto duration = BIDSTSVFile::value(row, "duration");
        if (duration != "n/a") {
            const auto length = to_double(duration);
            if (!length || !std::isfinite(*length) || *length < 0.0) {
                return invalid("duration");
            }
        }
        const auto onset = BIDSTSVFile::value(row, "onset");
        const auto seconds = to_double(onset);
        if (onset != "n/a" && (!seconds || !std::isfinite(*seconds))) {
            return invalid("onset");
        }
        if (hasSample) {
            // A pre-recording event less than half a sample before zero rounds to negative zero.
            const auto sample = seconds && *seconds >= 0.0 ? std::nearbyint(*seconds * raw.info.sfreq) : -1.0;
            row["sample"] = sample >= 0 && sample <= last ? std::to_string(static_cast<std::int64_t>(sample)) : "n/a";
        }
    }
    const auto events = target.events_tsv_path().file_path();
    if (!BIDSTSVFile::write_tsv(events, headers, rows)) {
        return output_error("Cannot save derivative event timing.");
    }
    auto dictionary = source.events_file;
    dictionary.replace_extension(".json");
    std::error_code error;
    if (fs::exists(dictionary, error)) {
        auto copy = events;
        copy.replace_extension(".json");
        if (!fs::copy_file(dictionary, copy, error)) {
            return output_error("Cannot save the event column descriptions.");
        }
    }
    return {};
}

std::expected<void, CommandError> export_derivatives(const fs::path& destination, const fs::path& batch, const JSONObject& recipe,
                                                     const std::vector<const BIDSRecording*>& selected, const JSONArray& runs, const viz::JobContext& job)
{
    TemporaryDirectory pending(utf8_from_path(destination.parent_path() / ".mne-analyze"));
    if (!pending.is_valid()) {
        return output_error("Cannot stage the derivative dataset beside its destination.");
    }
    const auto sourceRoot = selected.front()->path.root().lexically_relative(destination);
    if (sourceRoot.empty()) {
        return batch_error("Choose a derivative location on the same volume as the source dataset for relative provenance links.");
    }
    const JSONObject generator{{"Name", "MNE-CPP"}, {"Version", recipe["mne_cpp_version"]}, {"Description", "MNE Analyze recording recipe"}};
    const JSONObject metadata{{"Name", "MNE Analyze processed MEG"}, {"DatasetType", "derivative"}, {"BIDSVersion", "1.9.0"}, {"GeneratedBy", JSONArray{generator}}, {"DatasetLinks", JSONObject{{"raw", portable_path(sourceRoot)}}}};
    if (!write_document(pending.file_path("dataset_description.json"), metadata)) {
        return output_error("Cannot write the BIDS derivative dataset description.");
    }
    // Shared participants and scans tables are written serially, after all recording jobs have joined.
    for (std::size_t i = 0; i < selected.size(); ++i) {
        if (job.cancelled()) {
            return std::unexpected(CommandError{"cancelled", "Derivative export cancelled.", "Resume the same batch to reuse completed runs."});
        }
        const auto& run = runs[i];
        const auto file = batch / path_from_utf8(run["file"].to_string());
        auto raw = read_raw(file);
        if (!raw) {
            return std::unexpected(analyze_error_of(raw.error()));
        }
        auto target = selected[i]->path;
        target.set_root(pending.path());
        target.set_description("preproc");
        BIDSRawData data;
        data.raw = std::move(*raw);
        const auto written = data.write(target, file);
        std::error_code metadataError;
        if (written != target || !fs::is_regular_file(target.coordsystem_json_path().file_path(), metadataError) ||
            !fs::is_regular_file(target.channels_tsv_path().file_path(), metadataError)) {
            return output_error("Cannot export the processed MEG recording and its coordinate and channel sidecars.");
        }
        const auto events = export_events(*selected[i], target, data.raw);
        if (!events) {
            return std::unexpected(events.error());
        }
        const auto digest = file_sha256(target.file_path());
        if (!digest || *digest != run["output_sha256"].to_string()) {
            return output_error("The exported FIFF does not match the verified batch result.");
        }
        const auto sidecar = target.sidecar_json_path().file_path();
        const auto saved = read_analyze_json(sidecar, 1024 * 1024);
        if (!saved) {
            return std::unexpected(saved.error());
        }
        auto description = saved->object();
        description.insert("Sources", JSONArray{"bids:raw:" + run["input"].to_std_string()});
        description.insert("MNECPPInputSHA256", run["measurement_sha256"]);
        description.insert("MNECPPOutputSHA256", *digest);
        description.insert("MNECPPRecipe", recipe);
        description.insert("MNECPPFirstSample", data.raw.first_samp);
        for (const auto& step : recipe["steps"].to_array()) {
            if (step["enabled"].to_bool() && step["op_type"].to_string() == "analyze.preprocess.filter") {
                description.insert("SoftwareFilters", JSONObject{{"MNE-CPP", JSONObject{{"Steps", recipe["steps"]}}}});
                break;
            }
        }
        if (!write_text_file(sidecar, JSONDocument(description).to_json())) {
            return output_error("Cannot record derivative provenance.");
        }
    }
    std::error_code error;
    if (job.cancelled()) {
        return std::unexpected(CommandError{"cancelled", "Derivative export cancelled.", "Resume the same batch to reuse completed runs."});
    }
    if (fs::exists(destination, error) || error) {
        return output_error("The derivative destination is no longer available.");
    }
    fs::rename(pending.path(), destination, error);
    if (error) {
        return output_error(error.message());
    }
    pending.set_auto_remove(false);
    return {};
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
        std::vector<const BIDSRecording*> selected;
        for (const auto& recording : dataset->recordings()) {
            if (matches(recording.path, params)) {
                selected.push_back(&recording);
            }
        }
        if (selected.empty()) {
            return batch_error("No BIDS recording matches the specified labels.");
        }
        fs::path derivatives;
        if (!params["derivatives"].to_string().empty()) {
            if (recipe["output_kind"].to_string() != "raw" || std::ranges::any_of(selected, [](const auto* item) {
                    return item->path.datatype() != "meg" || item->path.task().empty() || !item->path.description().empty();
                })) {
                return batch_error("Derivative export requires a raw recording recipe and MEG inputs with task labels and no existing description entity.");
            }
            const auto requestedPath = fs::absolute(path_from_utf8(params["derivatives"].to_string()), error);
            if (error || fs::is_symlink(requestedPath, error)) {
                return output_error("Choose a new derivative directory, not a symbolic link.");
            }
            derivatives = fs::weakly_canonical(requestedPath, error);
            if (error || fs::exists(derivatives, error) || error || !fs::is_directory(derivatives.parent_path(), error) ||
                inside(derivatives, root) || inside(derivatives, output)) {
                return output_error("Choose a new derivative directory beside the dataset, outside the input and batch trees.");
            }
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
        // Each worker writes only its assigned slots. Assemble the report in dataset order after joining,
        // even when an earlier recording finishes later or fails.
        std::vector<CommandOutcome> outcomes(selected.size());
        std::vector<std::exception_ptr> exceptions(selected.size());
        std::atomic<std::size_t> next{0};
        const auto worker = [&](std::size_t) noexcept {
            while (!job.cancelled()) {
                const auto i = next.fetch_add(1, std::memory_order_relaxed);
                if (i >= selected.size()) {
                    return;
                }
                try {
                    outcomes[i] = run_one(*selected[i], output, recipe, job, [&](const auto& source, const auto& target, const std::string& digest) {
                        return recording_work(stages, digest, source, target)(job);
                    });
                } catch (...) {
                    exceptions[i] = std::current_exception();
                }
            }
        };
        const auto requested = std::min(selected.size(), static_cast<std::size_t>(params["jobs"].to_integer(1)));
        if (requested > 1) {
            auto& pool = ThreadPool::global();
            pool.parallel_for(0, std::min(requested, pool.thread_count()), worker);
        } else {
            worker(0);
        }
        if (job.cancelled()) {
            return std::unexpected(CommandError{"cancelled", "Batch cancelled.", "Run again with the same folder to reuse completed runs."});
        }
        JSONArray runs;
        std::int64_t processed = 0, reused = 0, failed = 0;
        for (std::size_t i = 0; i < selected.size(); ++i) {
            const auto& recording = *selected[i];
            auto& result = outcomes[i];
            if (exceptions[i]) {
                result = std::unexpected(CommandError{"failed", "The recording could not be processed.", "Check the recording and available memory, then retry with one job."});
            }
            if (!result) {
                ++failed;
                runs.append(JSONObject{{"subject", recording.path.subject()}, {"input", portable_path(recording.path.file_path().lexically_relative(root))}, {"state", "failed"}, {"error", result.error().to_json()}});
            } else {
                if ((*result)["state"].to_string() == "reused") {
                    ++reused;
                } else {
                    ++processed;
                }
                runs.append(*result);
            }
        }
        auto reports = batch_reports(output, recipe, runs, job);
        if (!reports) {
            return std::unexpected(reports.error());
        }
        JSONObject summary{{"processed", processed}, {"reused", reused}, {"failed", failed}, {"runs", runs}, {"reports", std::move(*reports)}};
        if (!derivatives.empty() && failed == 0) {
            const auto exported = export_derivatives(derivatives, output, recipe, selected, runs, job);
            if (!exported) {
                return std::unexpected(exported.error());
            }
            summary.insert("derivatives", utf8_from_path(derivatives));
        }
        return summary;
    };
    return plan;
}
