//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_preprocess.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Preprocessing of raw data in MNE Analyze: the analyze.preprocess.* commands (filter, resample, Maxwell
 *           filter with the bad channels, SSP projectors, ICA, bad-channel interpolation) on mne_dsp, each a job
 *           that writes a new recording next to its input and opens it (undoable).
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_commands.h"
#include "analyze_inverse.h"
#include "analyze_schema.h"
#include "analyze_session.h"
#include <mne/core/core.h>
#include <mne/dsp/dsp.h>
#include <mne/dsp/filter/filter_design.h>
#include <mne/dsp/raw_filter.h>
#include <mne/engine/engine.h>
#include <mne/io/io.h>
#include <mne/ml/model_store.h>
#include <mne/mna/mna.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <chrono>
#include <cmath>
#include <expected>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

using Outcome = std::expected<JSONValue, CommandError>;

/** @return The error of work that was cancelled: it ends at its next step, before it writes anything. */
CommandError cancelled_error()
{
    return CommandError{"cancelled", "cancelled", "run it again to start it anew"};
}

/** A recording read whole. */
struct LoadedRaw
{
    Info info;
    MatrixXd data;
    int first_samp = 0;
    Annotations annotations; /**< As Raw::annotations, written back with the data as raw.save does. */
};

std::expected<LoadedRaw, CommandError> read_recording(const std::filesystem::path& path)
{
    Expected<Raw> raw = read_raw(path);
    if (!raw) {
        return std::unexpected(analyze_error_of(raw.error()));
    }
    LoadedRaw recording;
    MatrixXd times;
    if (raw->last_samp < raw->first_samp || !raw->read_raw_segment(recording.data, times, raw->first_samp, raw->last_samp)) {
        return std::unexpected(CommandError{"failed", std::format("the data of {} cannot be read", utf8_from_path(path.filename())), {}});
    }
    recording.info = raw->info;
    recording.first_samp = raw->first_samp;
    recording.annotations = raw->annotations;
    return recording;
}

Outcome write_recording(const LoadedRaw& recording, const std::filesystem::path& path)
{
    if (Expected<void> written = save_raw(path, recording.info, recording.first_samp, recording.data, recording.annotations); !written) {
        return std::unexpected(analyze_error_of(written.error()));
    }
    return JSONValue(utf8_from_path(path));
}

std::unexpected<CommandError> invalid_history(std::string message)
{
    return std::unexpected(CommandError{"invalid_params", std::move(message), "Choose a result from analyze.history.list, its original recording and a new output file."});
}

void record_step(const std::string& command, const JSONObject& params, const std::string& inputHash, const std::string& outputHash,
                 const JSONObject& result, bool enabled, JSONArray& steps)
{
    PipelineNode node;
    node.id = std::format("step-{}", steps.size() + 1);
    node.op_type = command;
    node.attributes = params.without({"file", "measurement", "overwrite"});
    node.tool_version = MNE_CPP_VERSION;
    if (enabled) {
        node.executed_at = std::chrono::time_point_cast<std::chrono::milliseconds>(std::chrono::system_clock::now());
    } else {
        node.extras.insert("enabled", false);
    }
    node.dirty = false;
    PipelinePort input;
    input.name = "measurement";
    input.data_kind = PortDataKind::FiffRaw;
    if (!steps.empty()) {
        input.source_node_id = steps[steps.size() - 1]["id"].to_std_string();
        input.source_port_name = "result";
    }
    node.inputs.push_back(input);
    PipelinePort output;
    output.name = "result";
    output.direction = PortDirection::Output;
    output.data_kind = command == "analyze.evoked.average" ? PortDataKind::Evoked : (command == "analyze.covariance.compute" ? PortDataKind::Covariance : PortDataKind::FiffRaw);
    output.cached_result_hash = outputHash;
    node.outputs.push_back(output);
    node.verification.provenance.input_hashes["measurement"] = inputHash;
    node.verification.provenance.mne_cpp_version = node.tool_version;
    node.extras.insert("output_sha256", outputHash);
    node.extras.insert("result", result.without({"file"}));
    steps.append(node.to_json());
}

Outcome run_step(const viz::JobContext& job, const viz::JobPlan::Work& work, const std::string& command,
                 const JSONObject& params, const std::string& inputHash, JSONArray& steps)
{
    if (job.cancelled()) {
        return std::unexpected(cancelled_error());
    }
    const auto result = work(job);
    if (!result) {
        return result;
    }
    const auto digest = file_sha256(path_from_utf8((*result)["file"].to_string()));
    if (!digest) {
        return std::unexpected(analyze_error_of(digest.error()));
    }
    record_step(command, params, inputHash, *digest, result->to_object(), true, steps);
    return result;
}

JSONArray strings_json(const std::vector<std::string>& values)
{
    JSONArray out;
    for (const std::string& value : values) {
        out.append(value);
    }
    return out;
}

// GCC 14 at -O3 takes the integers moved into the array for uninitialised strings or vectors (as in
// AnalyzeCoregistration::to_json()); no other compiler does
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
JSONArray ints_json(const std::vector<int>& values)
{
    JSONArray out;
    for (const int value : values) {
        out.append(value);
    }
    return out;
}
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif

std::vector<double> numbers_of(const JSONValue& value)
{
    std::vector<double> numbers;
    for (const JSONValue& number : value.to_array(JSONArray())) {
        numbers.push_back(number.to_double());
    }
    return numbers;
}

/** The output next to the input: <stem><suffix>_raw.fif. */
std::filesystem::path beside(const std::filesystem::path& input, const std::string& suffix)
{
    return input.parent_path() / path_from_utf8(analyze_fiff_stem(input) + suffix + "_raw.fif");
}

/** The channels of a topography with the largest absolute weights, largest first. */
JSONArray peak_channels(const Eigen::VectorXd& weights, const StringList& names, Index count)
{
    std::vector<Index> order(static_cast<std::size_t>(weights.size()));
    for (Index k = 0; k < weights.size(); ++k) {
        order[static_cast<std::size_t>(k)] = k;
    }
    std::ranges::sort(order, [&weights](Index a, Index b) { return std::abs(weights(a)) > std::abs(weights(b)); });
    JSONArray peaks;
    for (Index k = 0; k < std::min<Index>(count, weights.size()); ++k) {
        peaks.append(names[static_cast<std::size_t>(order[static_cast<std::size_t>(k)])]);
    }
    return peaks;
}

} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

std::expected<std::filesystem::path, CommandError> AnalyzeCommands::recording_input(const JSONObject& params) const
{
    const std::string given = params["measurement"].to_std_string();
    if (!given.empty()) {
        if (const AnalyzeSession::File* file = m_session.file(given)) {
            if (file->content->kind != AnalyzeFileKind::Raw) {
                return std::unexpected(CommandError{"invalid_params", "The measurement is not raw data.", "Choose a raw file id from analyze.files."});
            }
            return file->content->path;
        }
        std::filesystem::path path = path_from_utf8(given);
        if (std::error_code error; !std::filesystem::is_regular_file(path, error)) {
            return std::unexpected(CommandError{"not_found", std::format("there is no raw data for measurement {}", given),
                                                "give an opened file's id (analyze.files) or a raw FIFF file that exists; empty for the raw data opened last"});
        }
        return path;
    }
    for (auto it = m_session.files().rbegin(); it != m_session.files().rend(); ++it) {
        if (it->content->kind == AnalyzeFileKind::Raw) {
            return it->content->path;
        }
    }
    return std::unexpected(CommandError{"not_found", "no raw data", "open raw data first"});
}

//=============================================================================================================

viz::JobPlan::Finish AnalyzeCommands::open_recording_result(const std::string& command, const std::string& label, AnalyzeFileKind output)
{
    return [this, command, label, output](const JSONValue& result) -> Outcome {
        JSONObject json = result.to_object(JSONObject());
        const std::filesystem::path file = path_from_utf8(json["file"].to_std_string());
        const std::string before = m_session.selected_file();
        Expected<std::vector<std::string>> ids = m_session.open_file(file);
        if (!ids) {
            json.insert("open_error", std::string(ids.error().what()));
            return JSONValue(json);
        }
        json.insert("id", ids->front());
        const auto processing = result["processing"].to_array();
        m_session.set_processing(ids->front(), processing);
        m_session.select_file(ids->front());
        m_session.set_step(output == AnalyzeFileKind::Raw ? "data" : "covariance");
        auto current = std::make_shared<std::string>(ids->front());
        m_application.history().push(viz::UndoableChange{.command = command,
                                                         .label = label,
                                                         .undo =
                                                             [this, current, before]() {
                                                                 m_session.close_file(*current);
                                                                 m_session.select_file(before);
                                                                 m_application.session().set_dirty();
                                                             },
                                                         .redo =
                                                             [this, current, file, processing]() {
                                                                 // Under the id the result named: agents hold it
                                                                 if (Expected<std::vector<std::string>> again = m_session.reopen_file(file, *current); again) {
                                                                     *current = again->front();
                                                                     m_session.set_processing(*current, processing);
                                                                     m_session.select_file(*current);
                                                                 }
                                                                 m_application.session().set_dirty();
                                                             }});
        m_application.session().set_dirty();
        return JSONValue(json);
    };
}

//=============================================================================================================

namespace
{
const std::string undone = " Opens the result and selects it; edit.undo closes it again.";

JSONObject preprocess_schema(std::initializer_list<std::pair<const std::string, JSONValue>> more)
{
    JSONObject properties{{"measurement", analyze_file_property("Raw data", "An opened file's id or a raw FIFF; empty for the raw data opened last.")}};
    for (const auto& [key, value] : more) {
        properties.insert(key, value);
    }
    properties.insert("file", analyze_file_property("File", "Where to write the result; empty for a file next to the data."));
    properties.insert("overwrite", analyze_overwrite_property());
    return analyze_object_schema(properties);
}
} // namespace

void AnalyzeCommands::register_preprocess_commands()
{
    const auto with = preprocess_schema;

    //=========================================================================================================
    // Filter
    //=========================================================================================================

    CommandEntry filter;
    filter.id = "analyze.preprocess.filter";
    filter.label = "Filter the raw data";
    filter.group = "Preprocessing";
    filter.menu_path = "Preprocessing/Filter\xE2\x80\xA6";
    filter.description = "Filters the data channels of raw data as raw.filter(l_freq, h_freq, ...) and raw.notch_filter(notch, ...) do: FIR (MNE-Python's "
                         "default: firwin, Hamming window, automatic length and transition bands, zero phase) or IIR (a Butterworth of the given order, "
                         "forward and backward with scipy's sosfiltfilt and MNE-Python's padding); any other design of mne_dsp's create_filter "
                         "(FIR window method or equiripple, IIR Butterworth, Chebyshev I and II, elliptic, Bessel, with their parameters and phase) "
                         "and notch (FIR band-stop or iirnotch) by design and notch_design, as MNE Browse stores them. l_freq above h_freq is a "
                         "band-stop. Writes <stem>_filt_raw.fif." +
        undone;
    filter.params = with({{"l_freq", analyze_number_property("High-pass", "High-pass edge in Hz; 0 for none.", 0.0, 0.0, 1000.0, "Hz")},
                          {"h_freq", analyze_number_property("Low-pass", "Low-pass edge in Hz; 0 for none.", 40.0, 0.0, 1000.0, "Hz")},
                          {"notch", JSONObject{{"type", "array"}, {"title", "Notch"}, {"items", JSONObject{{"type", "number"}}}, {"description", "Line frequencies in Hz to remove (FIR)."}}},
                          {"method", analyze_enum_schema({"fir", "iir"}, "fir (MNE-Python's default) or iir (Butterworth).", "fir")},
                          {"order", analyze_number_property("IIR order", "Order of the Butterworth filter (method iir).", 4, 1, 16)},
                          {"design", JSONObject{{"type", "object"}, {"title", "Design"}, {"description", "The band filter's design, as raw_filter_json writes it: family (fir_window, fir_equiripple, butter, "
                                                                                                         "cheby1, cheby2, ellip, bessel), phase, fir_design, window, kaiser_beta, length, "
                                                                                                         "l_trans_bandwidth, h_trans_bandwidth, passband_ripple, stopband_attenuation, order; "
                                                                                                         "overrides method and order."}}},
                          {"notch_design", JSONObject{{"type", "object"}, {"title", "Notch design"}, {"description", "The notch's design: method (fir, iir), notch_width, trans_bandwidth, length, quality, phase."}}}});
    filter.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"l_freq\", \"h_freq\", \"notch\", \"method\", \"channels\", "
                                          "\"length\" (FIR taps) or \"padlen\" (IIR padding), \"design\", \"notch_design\" (describe_filter)}");
    filter.effects = EffectConfigure | EffectWriteFile;
    filter.examples = {JSONObject{{"l_freq", 1.0}, {"h_freq", 40.0}, {"overwrite", true}}, JSONObject{{"h_freq", 40.0}, {"notch", JSONArray{60.0, 120.0}}, {"overwrite", true}},
                       JSONObject{{"l_freq", 1.0}, {"h_freq", 40.0}, {"method", "iir"}, {"order", 4}, {"overwrite", true}},
                       JSONObject{{"l_freq", 0.5}, {"h_freq", 40.0}, {"design", JSONObject{{"family", "fir_window"}, {"window", "blackman"}, {"phase", "minimum"}}}, {"overwrite", true}}};
    const auto plan_filter = [](const JSONObject& params, const std::filesystem::path& input) -> std::expected<viz::JobPlan, CommandError> {
        RawFilter settings;
        settings.highpass = params["l_freq"].to_double(0.0);
        settings.lowpass = params["h_freq"].to_double(40.0);
        settings.notch = numbers_of(params["notch"]);
        settings.active = true;
        const std::string method = params["method"].to_std_string().empty() ? std::string("fir") : params["method"].to_std_string();
        const int order = static_cast<int>(params["order"].to_integer(4));
        if (method != "fir" && method != "iir") {
            return std::unexpected(CommandError{"invalid_params", std::format("unknown method '{}'", method), "fir or iir"});
        }
        if (method == "iir") {
            settings.design.family = FilterFamily::Butterworth;
            settings.design.order = order;
        }
        if (params.contains("design") || params.contains("notch_design")) {
            Expected<RawFilter> designed = raw_filter_from_json(JSONValue(JSONObject{{"design", params["design"]}, {"notch_design", params["notch_design"]}}), settings);
            if (!designed) {
                return std::unexpected(CommandError{"invalid_params", designed.error().what(), "see the parameter schema of design and notch_design"});
            }
            settings = *designed;
        }
        if (settings.empty()) {
            return std::unexpected(CommandError{"invalid_params", "no band and no notch", "give l_freq, h_freq or notch"});
        }
        // The band against the sampling rate of the recording, before the job reads its data
        const Expected<Info> measured = read_info(input);
        if (!measured) {
            return std::unexpected(analyze_error_of(measured.error(), "give a raw FIFF file that can be read"));
        }
        if (const std::string problem = raw_filter_problem(measured->sfreq, settings); !problem.empty()) {
            return std::unexpected(CommandError{"invalid_params", problem, std::format("the recording is sampled at {:g} Hz: keep the band and the notches below {:g} Hz", measured->sfreq, measured->sfreq / 2.0)});
        }
        auto file = analyze_output_file(params, {});
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Filtering {}", utf8_from_path(input.filename()));
        plan.work = [in = input, out = *file, settings, method](const viz::JobContext& job) -> Outcome {
            job.progress(0.05, std::format("Reading {}", utf8_from_path(in.filename())));
            std::expected<LoadedRaw, CommandError> recording = read_recording(in);
            if (!recording) {
                return std::unexpected(recording.error());
            }
            const double sfreq = recording->info.sfreq;
            if (const std::string problem = raw_filter_problem(sfreq, settings); !problem.empty()) {
                return std::unexpected(CommandError{"invalid_params", problem, "keep the band and the notches below the Nyquist frequency of the recording"});
            }
            const std::vector<int> picks = data_channel_picks(recording->info, true);
            MatrixXd block(static_cast<Index>(picks.size()), recording->data.cols());
            for (std::size_t k = 0; k < picks.size(); ++k) {
                block.row(static_cast<Index>(k)) = recording->data.row(picks[k]);
            }
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.3, "Filtering");
            JSONObject result{{"method", method}, {"channels", static_cast<std::int64_t>(picks.size())}};
            block = filter_raw(block, sfreq, settings);
            if (const Expected<RawFilterDesign> designed = design_raw_filter(sfreq, settings); designed) {
                if (designed->band && designed->band->is_fir()) {
                    result.insert("length", static_cast<std::int64_t>(designed->band->fir.size()));
                } else if (designed->band) {
                    result.insert("padlen", designed->band->padlen);
                }
                result.insert("design", designed->band ? describe_filter(*designed->band) : std::string());
                result.insert("notch_design", designed->notch ? describe_filter(*designed->notch) : std::string());
            }
            for (std::size_t k = 0; k < picks.size(); ++k) {
                recording->data.row(picks[k]) = block.row(static_cast<Index>(k));
            }
            const bool bandStop = settings.highpass > 0.0 && settings.lowpass > 0.0 && settings.highpass > settings.lowpass;
            if (settings.highpass > 0.0 && !bandStop) {
                recording->info.highpass = static_cast<float>(std::max<double>(recording->info.highpass, settings.highpass));
            }
            if (settings.lowpass > 0.0 && !bandStop) {
                recording->info.lowpass = static_cast<float>(std::min<double>(recording->info.lowpass, settings.lowpass));
            }
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.9, std::format("Writing {}", utf8_from_path(out.filename())));
            Outcome written = write_recording(*recording, out);
            if (!written) {
                return written;
            }
            result.insert("file", utf8_from_path(out));
            result.insert("l_freq", settings.highpass);
            result.insert("h_freq", settings.lowpass);
            JSONArray notch;
            for (const double f : settings.notch) {
                notch.append(f);
            }
            result.insert("notch", notch);
            return JSONValue(result);
        };
        return plan;
    };

    //=========================================================================================================
    // Resample
    //=========================================================================================================

    CommandEntry resample;
    resample.id = "analyze.preprocess.resample";
    resample.label = "Resample the raw data";
    resample.group = "Preprocessing";
    resample.menu_path = "Preprocessing/Resample\xE2\x80\xA6";
    resample.description = "Resamples raw data as raw.resample(sfreq) with MNE-Python's defaults: in the frequency domain (or by polyphase filtering), "
                           "the stimulus channels by their first non-zero value of each new sample, the low-pass of the info limited to the new "
                           "Nyquist frequency. Writes <stem>_resamp_raw.fif." +
        undone;
    resample.params = with({{"sfreq", analyze_number_property("Sampling frequency", "The new sampling frequency in Hz.", 100.0, 1.0, 100000.0, "Hz")},
                            {"method", analyze_enum_schema({"fft", "polyphase"}, "fft (MNE-Python's default) or polyphase.", "fft")}});
    resample.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"sfreq\", \"n_times\", \"first_samp\"}");
    resample.effects = EffectConfigure | EffectWriteFile;
    resample.examples = {JSONObject{{"sfreq", 100.0}, {"overwrite", true}}, JSONObject{{"sfreq", 200.0}, {"method", "polyphase"}, {"overwrite", true}}};
    const auto plan_resample = [](const JSONObject& params, const std::filesystem::path& input) -> std::expected<viz::JobPlan, CommandError> {
        const double sfreq = params["sfreq"].to_double(100.0);
        const std::string method = params["method"].to_std_string().empty() ? std::string("fft") : params["method"].to_std_string();
        auto file = analyze_output_file(params, {});
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Resampling {}", utf8_from_path(input.filename()));
        plan.work = [in = input, out = *file, sfreq, method](const viz::JobContext& job) -> Outcome {
            job.progress(0.05, std::format("Reading {}", utf8_from_path(in.filename())));
            std::expected<LoadedRaw, CommandError> recording = read_recording(in);
            if (!recording) {
                return std::unexpected(recording.error());
            }
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.3, "Resampling");
            if (Expected<void> resampled = resample_raw(recording->info, recording->data, recording->first_samp, sfreq, nullptr, method); !resampled) {
                return std::unexpected(analyze_error_of(resampled.error()));
            }
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.9, std::format("Writing {}", utf8_from_path(out.filename())));
            Outcome written = write_recording(*recording, out);
            if (!written) {
                return written;
            }
            return JSONValue(JSONObject{{"file", utf8_from_path(out)},
                                        {"sfreq", static_cast<double>(recording->info.sfreq)},
                                        {"n_times", static_cast<std::int64_t>(recording->data.cols())},
                                        {"first_samp", recording->first_samp}});
        };
        return plan;
    };

    add_recording_job(std::move(filter), plan_filter, AnalyzeFileKind::Raw);
    add_recording_job(std::move(resample), plan_resample, AnalyzeFileKind::Raw);
    register_cleaning_commands();
}

//=============================================================================================================

void AnalyzeCommands::add_recording_job(CommandEntry entry, RecordingPlanner planner, AnalyzeFileKind output)
{
    const auto command = entry.id;
    m_recordingOperations.emplace(command, RecordingOperation{entry.params, planner, output});
    const auto finish = open_recording_result(command, entry.label, output);
    add_job(std::move(entry), [this, planner, command, finish, output](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const auto input = recording_input(params);
        if (!input) {
            return std::unexpected(input.error());
        }
        std::error_code ec;
        const auto source = std::filesystem::absolute(*input, ec).lexically_normal();
        auto target = path_from_utf8(params["file"].to_string());
        if (target.empty()) {
            if (output == AnalyzeFileKind::Raw) {
                target = beside(source, command == "analyze.preprocess.filter" ? "_filt" : "_resamp");
            } else {
                const auto suffix = output == AnalyzeFileKind::Evoked ? "-ave.fif" : (params["source"].to_string() == "raw" ? "_raw-cov.fif" : "-cov.fif");
                target = source.parent_path() / path_from_utf8(analyze_fiff_stem(source) + suffix);
            }
        }
        if (std::filesystem::equivalent(source, target, ec)) {
            return invalid_history("The output must not replace the input recording.");
        }
        auto options = params;
        options.insert("file", utf8_from_path(target));
        auto plan = planner(options, source);
        if (!plan) {
            return plan;
        }
        JSONArray previous;
        for (const auto& file : m_session.files()) {
            if (file.content->path == source) {
                previous = file.processing;
                break;
            }
        }
        plan->work = [work = std::move(plan->work), previous, source, params, command](const viz::JobContext& job) -> Outcome {
            const auto digest = file_sha256(source);
            if (!digest) {
                return std::unexpected(analyze_error_of(digest.error()));
            }
            if (!previous.empty() && previous[previous.size() - 1]["output_sha256"].to_string() != *digest) {
                return invalid_history("The input result has changed on disk. Reopen it before processing.");
            }
            auto steps = previous;
            auto result = run_step(job, work, command, params, *digest, steps);
            if (!result) {
                return result;
            }
            auto json = result->to_object();
            json.insert("processing", std::move(steps));
            return json;
        };
        plan->finish = finish;
        return plan;
    });
}

//=============================================================================================================

std::expected<AnalyzeCommands::RecordingStage, CommandError> AnalyzeCommands::recording_stage(const std::string& command, JSONObject attributes, bool enabled, AnalyzeFileKind expected, std::size_t index) const
{
    const auto operation = m_recordingOperations.find(command);
    if (operation == m_recordingOperations.end() || operation->second.output != expected || (!enabled && expected != AnalyzeFileKind::Raw)) {
        return invalid_history(std::format("Unsupported recording operation or output at step {}.", index));
    }
    if (attributes.contains("measurement") || attributes.contains("file") || attributes.contains("overwrite")) {
        return invalid_history("Processing steps cannot choose input or output files.");
    }
    if (const auto errors = check_json_schema(attributes, operation->second.schema); !errors.empty()) {
        return invalid_history(std::format("Step {}: {}", index, errors.front()));
    }
    return RecordingStage{command, std::move(attributes), operation->second.plan, expected, enabled};
}

//=============================================================================================================

std::expected<std::vector<AnalyzeCommands::RecordingStage>, CommandError> AnalyzeCommands::recording_stages(const AnalyzeSession::File& result, std::size_t step, const JSONObject& edits) const
{
    if (step && !edits.contains("changes") && !edits.contains("enabled") && !edits.contains("move_to")) {
        return invalid_history("Specify parameter changes, an enabled state or a new position for the step.");
    }
    // Project metadata is not a command queue. Resolve only recording planners on the application thread.
    std::vector<RecordingStage> nodes;
    for (std::size_t i = 0; i < result.processing.size(); ++i) {
        const auto& node = result.processing[i];
        const auto expected = i + 1 == result.processing.size() ? result.content->kind : AnalyzeFileKind::Raw;
        if (node["exec_mode"].to_string() != "batch" || !node["attributes"].is_object() ||
            node["output_sha256"].to_string().size() != 64 || (i && node["verification"]["provenance"]["input_hashes"]["measurement"] != result.processing[i - 1]["output_sha256"])) {
            return invalid_history("Unsupported or disconnected processing history.");
        }
        if (node.to_object().contains("enabled") && !node["enabled"].is_bool()) {
            return invalid_history("An operation's enabled state must be true or false.");
        }
        bool enabled = node["enabled"].to_bool(true);
        if (!enabled && (expected != AnalyzeFileKind::Raw || node["output_sha256"] != node["verification"]["provenance"]["input_hashes"]["measurement"])) {
            return invalid_history("A disabled recording operation must pass its input through unchanged.");
        }
        auto attributes = node["attributes"].to_object();
        if (i + 1 == step) {
            if (edits.contains("enabled")) {
                if (expected != AnalyzeFileKind::Raw) {
                    return invalid_history("Only a filter or resampling step can be disabled or re-enabled.");
                }
                enabled = edits["enabled"].to_bool();
            }
            for (const auto& change : edits["changes"].to_object()) {
                attributes.insert(change.key(), change.value());
            }
        }
        auto stage = recording_stage(node["op_type"].to_std_string(), std::move(attributes), enabled, expected, i + 1);
        if (!stage) {
            return std::unexpected(stage.error());
        }
        nodes.push_back(std::move(*stage));
    }
    if (edits.contains("move_to")) {
        const auto position = edits["move_to"].to_integer();
        if (step == 0 || step > nodes.size() || position < 1 || position > std::ssize(nodes) || nodes[step - 1].output != AnalyzeFileKind::Raw ||
            nodes[static_cast<std::size_t>(position - 1)].output != AnalyzeFileKind::Raw) {
            return invalid_history("Move only recording operations, before the average or covariance.");
        }
        const auto from = nodes.begin() + static_cast<std::ptrdiff_t>(step - 1);
        const auto to = nodes.begin() + static_cast<std::ptrdiff_t>(position - 1);
        if (from < to) {
            std::rotate(from, from + 1, to + 1);
        } else if (from > to) {
            std::rotate(to, from, from + 1);
        }
    }
    return nodes;
}

//=============================================================================================================

CommandOutcome AnalyzeCommands::run_recording_stage(const viz::JobContext& job, const RecordingStage& stage, const std::filesystem::path& input,
                                                    const std::filesystem::path& output, const std::string& inputHash, JSONArray& steps)
{
    if (!stage.enabled) {
        if (job.cancelled()) {
            return std::unexpected(cancelled_error());
        }
        const JSONObject bypassed{{"bypassed", true}};
        record_step(stage.command, stage.attributes, inputHash, inputHash, bypassed, false, steps);
        return bypassed;
    }
    auto options = stage.attributes;
    options.insert("file", utf8_from_path(output));
    const auto plan = stage.plan(options, input);
    if (!plan) {
        return std::unexpected(plan.error());
    }
    return run_step(job, plan->work, stage.command, options, inputHash, steps);
}

//=============================================================================================================

void AnalyzeCommands::register_history_commands()
{
    register_recording_scripts();
    register_recompute_command();
    add(CommandEntry{
        .id = "analyze.history.list",
        .label = "Processing history",
        .group = "History",
        .description = "List open raw, evoked, covariance and inverse results with their MNA batch nodes, parameters, version and input/output SHA-256 digests. No files are read or executed.",
        .kind = CommandKind::Status,
        .params = analyze_object_schema(),
        .result = analyze_result_schema("{results: [{id, file, processing: [node, ...]}]}; steps are numbered from 1 within each result."),
        .effects = EffectObserve,
        .handler = [this](const JSONObject&) -> CommandOutcome {
            JSONArray results;
            for (const auto& file : m_session.files()) {
                if (!file.processing.empty()) {
                    results.append(JSONObject{{"id", file.id}, {"file", utf8_from_path(file.content->path)}, {"processing", file.processing}});
                }
            }
            return JSONObject{{"results", results}};
        },
    });

    CommandEntry branch;
    branch.id = "analyze.history.branch";
    branch.label = "Recompute a processing branch";
    branch.group = "History";
    branch.description = "Recompute filtering, resampling and any final evoked average or covariance from the original recording. Change one step (1-based). Writes a new file without replacing the old branch. Undo closes only the new result.";
    branch.params = analyze_object_schema(JSONObject{{"result", analyze_file_property("Result", "An open result id from analyze.history.list.").without({"default"})},
                                                     {"measurement", analyze_file_property("Original recording", "The original raw file or its open id. Its SHA-256 must match the first input.").without({"default"})},
                                                     {"step", JSONObject{{"type", "integer"}, {"minimum", 1}}},
                                                     {"changes", JSONObject{{"type", "object"}, {"description", "Processing parameters to replace at this step; no file or overwrite options."}}},
                                                     {"enabled", JSONObject{{"type", "boolean"}, {"description", "Enable or bypass this recording operation without losing its settings."}}},
                                                     {"move_to", JSONObject{{"type", "integer"}, {"minimum", 1}, {"description", "Final position of this recording operation, before epoching (1-based)."}}},
                                                     {"file", analyze_file_property("New result", "A new FIFF file: _raw.fif, -ave.fif or -cov.fif according to the last step.").without({"default"})}},
                                          {"result", "measurement", "step", "file"});
    branch.result = analyze_result_schema("{job, label}; the job returns the new file, id, final operation result and processing nodes.");
    branch.effects = EffectConfigure | EffectWriteFile;
    branch.examples = {JSONObject{{"result", "f2"}, {"measurement", "f1"}, {"step", 1}, {"changes", JSONObject{{"h_freq", 30.0}}}, {"file", "branch_raw.fif"}}};
    add_job(std::move(branch), [this](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const auto* result = m_session.file(params["result"].to_std_string());
        const auto step = params["step"].to_integer();
        if (!result || step < 1 || step > std::ssize(result->processing) || params["measurement"].to_string().empty() || params["file"].to_string().empty()) {
            return invalid_history("Specify an open result, a step in its history, the original measurement and a new file.");
        }
        auto nodes = recording_stages(*result, static_cast<std::size_t>(step), params);
        if (!nodes) {
            return std::unexpected(nodes.error());
        }
        const auto originalHash = result->processing[0]["verification"]["provenance"]["input_hashes"]["measurement"].to_std_string();
        return plan_recording_replay(params, std::move(*nodes), originalHash, "analyze.history.branch", "Recompute a processing branch");
    });
}

//=============================================================================================================

std::expected<viz::JobPlan, CommandError> AnalyzeCommands::plan_recording_replay(const JSONObject& params, std::vector<RecordingStage> stages, std::optional<std::string> originalHash,
                                                                                 const std::string& command, const std::string& label)
{
    if (stages.empty() || params["measurement"].to_string().empty() || params["file"].to_string().empty()) {
        return invalid_history("Specify a recording, at least one processing step and a new output file.");
    }
    const auto input = recording_input(params);
    if (!input) {
        return std::unexpected(input.error());
    }
    const auto output = analyze_output_file(params, {});
    if (!output) {
        return std::unexpected(output.error());
    }
    viz::JobPlan plan;
    plan.label = std::format("Recomputing {} steps", stages.size());
    plan.finish = open_recording_result(command, label, stages.back().output);
    plan.work = recording_work(std::move(stages), std::move(originalHash), *input, *output);
    return plan;
}

//=============================================================================================================

viz::JobPlan::Work AnalyzeCommands::recording_work(std::vector<RecordingStage> stages, std::optional<std::string> expectedHash,
                                                   std::filesystem::path inputPath, std::filesystem::path outputPath)
{
    return [operations = std::move(stages), originalHash = std::move(expectedHash), source = std::move(inputPath), destination = std::move(outputPath)](const viz::JobContext& job) -> Outcome {
        const auto digest = file_sha256(source);
        if (!digest) {
            return invalid_history("Could not read the recording to calculate its SHA-256.");
        }
        if (originalHash && *digest != *originalHash) {
            return invalid_history("The original measurement does not match the recorded SHA-256.");
        }
        if (!originalHash && std::ranges::none_of(operations, &RecordingStage::enabled) && !read_raw(source)) {
            return invalid_history("A bypassed recipe still requires a raw FIFF recording.");
        }
        TemporaryDirectory scratch("mne-analyze-branch");
        if (!scratch.is_valid()) {
            return std::unexpected(CommandError{"io_error", "Cannot create temporary files.", "Check the temporary directory and available space."});
        }
        JSONArray steps;
        auto current = source;
        auto inputHash = *digest;
        JSONObject last;
        for (const auto& node : operations) {
            const auto suffix = node.output == AnalyzeFileKind::Raw ? "_raw.fif" : (node.output == AnalyzeFileKind::Evoked ? "-ave.fif" : "-cov.fif");
            const auto next = scratch.file_path(std::format("step-{}{}", steps.size() + 1, suffix));
            const auto done = run_recording_stage(job, node, current, next, inputHash, steps);
            if (!done) {
                return done;
            }
            last = done->to_object();
            inputHash = steps[steps.size() - 1]["output_sha256"].to_std_string();
            if (node.enabled) {
                if (current != source) {
                    std::error_code ignored;
                    std::filesystem::remove(current, ignored);
                }
                current = next;
            }
        }
        if (job.cancelled()) {
            return std::unexpected(cancelled_error());
        }
        std::error_code error;
        if (!std::filesystem::copy_file(current, destination, error)) {
            return std::unexpected(CommandError{"io_error", error.message(), "Choose a new writable file for the branch."});
        }
        last.insert("file", utf8_from_path(destination));
        last.insert("processing", steps);
        return last;
    };
}

//=============================================================================================================

void AnalyzeCommands::register_cleaning_commands()
{
    const auto with = preprocess_schema;
    const auto raw_input = [this](const JSONObject& params) {
        return recording_input(params);
    };
    const auto opened = [this](const std::string& command, const std::string& label) {
        return open_recording_result(command, label, AnalyzeFileKind::Raw);
    };
    //=========================================================================================================
    // Maxwell filter
    //=========================================================================================================

    CommandEntry maxwell;
    maxwell.id = "analyze.preprocess.maxwell";
    maxwell.label = "Maxwell-filter the raw data";
    maxwell.group = "Preprocessing";
    maxwell.menu_path = "Preprocessing/Maxwell Filter (SSS)\xE2\x80\xA6";
    maxwell.description = "Finds the noisy and flat MEG channels as mne.preprocessing.find_bad_channels_maxwell(raw, limit, duration, min_count) and Maxwell-filters raw data as "
                          "mne.preprocessing.maxwell_filter: SSS, or tSSS with st_duration, about the sphere fitted to the head shape, with the "
                          "fine calibration and the cross-talk compensation if given; the bad MEG channels are reconstructed. Writes "
                          "<stem>_sss_raw.fif." +
        undone;
    maxwell.params = with({{"find_bads", analyze_bool_property("Find bad channels", "Find the noisy and flat MEG channels first and mark them bad.", true)},
                           {"calibration", analyze_file_property("Fine calibration", "MaxFilter's fine calibration (.dat); empty for none.")},
                           {"cross_talk", analyze_file_property("Cross-talk", "MaxFilter's cross-talk compensation (FIFF); empty for none.")},
                           {"st_duration", analyze_number_property("tSSS window", "The tSSS window in s; 0 for SSS.", 0.0, 0.0, 600.0, "s")},
                           {"st_correlation", analyze_number_property("tSSS correlation", "The correlation limit of tSSS.", 0.98, 0.0, 1.0)},
                           {"duration", analyze_number_property("Chunk", "The chunks the bad channel search scores, s.", 5.0, 0.5, 600.0, "s")},
                           {"min_count", analyze_number_property("Chunks bad", "The chunks a channel must be noisy or flat in to be bad.", 5, 1, 1000)},
                           {"limit", analyze_number_property("Limit", "The z-score from which a channel is noisy in a chunk.", 7.0, 1.0, 100.0)},
                           {"int_order", analyze_number_property("Internal order", "Order of the internal expansion.", 8, 1, 12)},
                           {"ext_order", analyze_number_property("External order", "Order of the external expansion.", 3, 0, 8)}});
    maxwell.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"noisy\", \"flat\", \"bads\" (reconstructed), \"origin\" "
                                           "(head frame, mm), \"n_use_in\", \"condition\", \"tsss\"}");
    maxwell.effects = EffectConfigure | EffectWriteFile;
    maxwell.examples = {JSONObject{{"overwrite", true}}, JSONObject{{"calibration", "SSS/sss_cal_mgh.dat"}, {"cross_talk", "SSS/ct_sparse_mgh.fif"}, {"st_duration", 10.0}, {"overwrite", true}}};
    add_job(std::move(maxwell), [raw_input, opened](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const std::expected<std::filesystem::path, CommandError> input = raw_input(params);
        if (!input) {
            return std::unexpected(input.error());
        }
        MaxwellFilterParams settings;
        settings.calibration = path_from_utf8(params["calibration"].to_std_string());
        settings.cross_talk = path_from_utf8(params["cross_talk"].to_std_string());
        // Checked before the job: one that is not there failed only in the job, after the command had answered
        for (const auto& [given, what] : {std::pair{settings.calibration, "fine calibration"}, std::pair{settings.cross_talk, "cross-talk compensation"}}) {
            if (std::error_code error; !given.empty() && !std::filesystem::is_regular_file(given, error)) {
                return std::unexpected(CommandError{"not_found", std::format("the {} {} is not there", what, utf8_from_path(given)),
                                                    "give MaxFilter's calibration (.dat) and cross-talk (.fif) files of the recording's system, e.g. "
                                                    "SSS/sss_cal_mgh.dat and SSS/ct_sparse_mgh.fif of the sample data, or leave them empty"});
            }
        }
        settings.int_order = static_cast<int>(params["int_order"].to_integer(8));
        settings.ext_order = static_cast<int>(params["ext_order"].to_integer(3));
        if (const double duration = params["st_duration"].to_double(0.0); duration > 0.0) {
            settings.st_duration = duration;
        }
        settings.st_correlation = params["st_correlation"].to_double(0.98);
        const bool findBads = params["find_bads"].to_bool(true);
        BadChannelsMaxwellParams search;
        search.maxwell = settings;
        search.maxwell.st_duration.reset();
        search.duration = params["duration"].to_double(5.0);
        search.min_count = static_cast<int>(params["min_count"].to_integer(5));
        search.limit = params["limit"].to_double(7.0);
        auto file = analyze_output_file(params, beside(*input, "_sss"));
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Maxwell-filtering {}", utf8_from_path(input->filename()));
        plan.work = [in = *input, out = *file, settings, findBads, search](const viz::JobContext& job) -> Outcome {
            job.progress(0.05, std::format("Reading {}", utf8_from_path(in.filename())));
            std::expected<LoadedRaw, CommandError> recording = read_recording(in);
            if (!recording) {
                return std::unexpected(recording.error());
            }
            JSONObject result;
            if (findBads) {
                if (job.cancelled()) {
                    return std::unexpected(cancelled_error());
                }
                job.progress(0.2, "Finding the noisy and flat MEG channels");
                Info clean = recording->info;
                std::erase_if(clean.bads, [&clean](const std::string& name) {
                    const int index = clean.channelIndex(name);
                    return index >= 0 && clean.chs[static_cast<std::size_t>(index)].kind == FIFFV_MEG_CH;
                });
                Expected<BadChannelsMaxwell> found = BadChannelsMaxwell::find(recording->data, clean, search);
                if (!found) {
                    return std::unexpected(analyze_error_of(found.error()));
                }
                result.insert("noisy", strings_json(found->noisy));
                result.insert("flat", strings_json(found->flat));
                clean.bads.insert(clean.bads.end(), found->noisy.begin(), found->noisy.end());
                clean.bads.insert(clean.bads.end(), found->flat.begin(), found->flat.end());
                recording->info.bads = clean.bads;
            }
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.5, settings.st_duration ? "Applying tSSS" : "Applying SSS");
            Expected<MaxwellFilter::Basis> basis = compute_maxwell_basis(recording->info, settings);
            if (!basis) {
                return std::unexpected(analyze_error_of(basis.error()));
            }
            std::vector<std::string> reconstructed;
            for (std::size_t k = 0; k < basis->meg_picks.size(); ++k) {
                if (!basis->good_mask[k]) {
                    reconstructed.push_back(recording->info.ch_names[static_cast<std::size_t>(basis->meg_picks[k])]);
                }
            }
            Info filtered;
            Expected<MatrixXd> data = maxwell_filter(recording->info, recording->data, settings, &filtered);
            if (!data) {
                return std::unexpected(analyze_error_of(data.error()));
            }
            recording->data = std::move(*data);
            recording->info = std::move(filtered);
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.9, std::format("Writing {}", utf8_from_path(out.filename())));
            Outcome written = write_recording(*recording, out);
            if (!written) {
                return written;
            }
            result.insert("file", utf8_from_path(out));
            result.insert("bads", strings_json(reconstructed));
            result.insert("origin", JSONArray{basis->origin.x() * 1000.0, basis->origin.y() * 1000.0, basis->origin.z() * 1000.0});
            result.insert("n_use_in", basis->n_use_in);
            result.insert("condition", basis->condition);
            result.insert("tsss", settings.st_duration.has_value());
            return JSONValue(result);
        };
        plan.finish = opened("analyze.preprocess.maxwell", "Maxwell-filter the raw data");
        return plan;
    });

    //=========================================================================================================
    // SSP projectors
    //=========================================================================================================

    CommandEntry ssp;
    ssp.id = "analyze.preprocess.ssp";
    ssp.label = "Compute ECG or EOG projectors";
    ssp.group = "Preprocessing";
    ssp.menu_path = "Preprocessing/SSP Projectors\xE2\x80\xA6";
    ssp.description = "Computes SSP projectors of the heart beats or the blinks as mne.preprocessing.compute_proj_ecg and compute_proj_eog: the "
                      "events found in the ECG (or the magnetometers) or the EOG channel, the band-passed data averaged around them, n_grad, "
                      "n_mag and n_eeg principal vectors; with reject off as the SSP tutorial. Writes them to <stem>_ecg-proj.fif or "
                      "<stem>_eog-proj.fif and opens it.";
    {
        JSONObject properties{{"measurement", analyze_file_property("Raw data", "An opened file's id or a raw FIFF; empty for the raw data opened last.")},
                              {"kind", analyze_enum_schema({"ecg", "eog"}, "ecg: heart beats; eog: blinks.", "ecg")},
                              {"n_grad", analyze_number_property("Gradiometer vectors", "Vectors of the gradiometers.", 1, 0, 10)},
                              {"n_mag", analyze_number_property("Magnetometer vectors", "Vectors of the magnetometers.", 1, 0, 10)},
                              {"n_eeg", analyze_number_property("EEG vectors", "Vectors of the EEG channels.", 0, 0, 10)},
                              {"reject", analyze_bool_property("Reject", "Reject epochs by MNE-Python's default peak-to-peak limits.", false)},
                              {"file", analyze_file_property("File", "Where to write the projectors; empty for <stem>_<kind>-proj.fif.")},
                              {"overwrite", analyze_overwrite_property()}};
        ssp.params = analyze_object_schema(properties);
    }
    ssp.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"kind\", \"events\", \"projectors\": [{\"desc\", \"peak\"}]}");
    ssp.effects = EffectConfigure | EffectWriteFile;
    ssp.examples = {JSONObject{{"kind", "ecg"}, {"overwrite", true}}, JSONObject{{"kind", "eog"}, {"n_eeg", 1}, {"overwrite", true}}};
    add_job(std::move(ssp), [raw_input, opened](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const std::expected<std::filesystem::path, CommandError> input = raw_input(params);
        if (!input) {
            return std::unexpected(input.error());
        }
        const std::string kind = params["kind"].to_std_string().empty() ? std::string("ecg") : params["kind"].to_std_string();
        if (kind != "ecg" && kind != "eog") {
            return std::unexpected(CommandError{"invalid_params", std::format("unknown kind '{}'", kind), "ecg or eog"});
        }
        ArtifactProjectionParams settings = kind == "ecg" ? ArtifactProjectionParams::ecg() : ArtifactProjectionParams::eog();
        settings.nGrad = static_cast<int>(params["n_grad"].to_integer(1));
        settings.nMag = static_cast<int>(params["n_mag"].to_integer(1));
        settings.nEeg = static_cast<int>(params["n_eeg"].to_integer(0));
        if (!params["reject"].to_bool(false)) {
            settings.dGradReject = settings.dMagReject = settings.dEegReject = settings.dEogReject = 0.0;
        }
        auto file = analyze_output_file(params, input->parent_path() / path_from_utf8(analyze_fiff_stem(*input) + "_" + kind + "-proj.fif"));
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Computing the {} projectors of {}", kind == "ecg" ? "ECG" : "EOG", utf8_from_path(input->filename()));
        plan.work = [in = *input, out = *file, settings, kind](const viz::JobContext& job) -> Outcome {
            job.progress(0.05, std::format("Reading {}", utf8_from_path(in.filename())));
            std::expected<LoadedRaw, CommandError> recording = read_recording(in);
            if (!recording) {
                return std::unexpected(recording.error());
            }
            const Info& info = recording->info;
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.4, "Finding the events and averaging");
            const std::vector<int> events =
                kind == "ecg" ? ArtifactDetector::detectEcg(recording->data, info, info.sfreq) : ArtifactDetector::detectEog(recording->data, info, info.sfreq);
            std::vector<Projection> projs = kind == "ecg" ? ArtifactDetector::computeProjEcg(recording->data, info, info.sfreq, settings)
                                                          : ArtifactDetector::computeProjEog(recording->data, info, info.sfreq, settings);
            projs.erase(projs.begin(), projs.begin() + static_cast<std::ptrdiff_t>(std::min(projs.size(), info.projs.size())));
            if (projs.empty()) {
                return std::unexpected(CommandError{"not_found", std::format("no {} event or epoch to compute projectors from", kind), "use the other kind or another recording"});
            }
            for (Projection& proj : projs) {
                proj.active = false;
            }
            std::unique_ptr<FIFFStream> stream = FIFFStream::start_file(out);
            if (!stream) {
                return std::unexpected(CommandError{"failed", std::format("cannot write {}", utf8_from_path(out)), {}});
            }
            stream->write_proj(projs);
            stream->end_file();
            JSONArray described;
            for (const Projection& proj : projs) {
                described.append(JSONObject{{"desc", proj.desc}, {"peak", peak_channels(proj.data.data.row(0).transpose(), proj.data.col_names, 1)[0]}});
            }
            return JSONValue(JSONObject{{"file", utf8_from_path(out)}, {"kind", kind}, {"events", static_cast<std::int64_t>(events.size())}, {"projectors", described}});
        };
        plan.finish = opened("analyze.preprocess.ssp", "Compute projectors");
        return plan;
    });

    //=========================================================================================================
    // ICA
    //=========================================================================================================

    CommandEntry ica;
    ica.id = "analyze.preprocess.ica";
    ica.label = "Repair artifacts with ICA";
    ica.group = "Preprocessing";
    ica.menu_path = "Preprocessing/ICA\xE2\x80\xA6";
    ica.description = "Repairs blinks and heart beats as the MNE-Python tutorial \"Repairing artifacts with ICA\": mne.preprocessing.ICA(n_components, "
                      "method, random_state) fitted on a copy high-pass filtered at l_freq, the components of the EOG and of the ECG found "
                      "(ica.find_bads_eog, ica.find_bads_ecg(method=\"correlation\", threshold=\"auto\") as the tutorial, or \"ctps\") and removed "
                      "by ica.apply. Writes <stem>_ica_raw.fif with the cleaned data." +
        undone;
    ica.params = with({{"n_components", analyze_number_property("Components", "The ICA components.", 15, 2, 200)},
                       {"method", analyze_enum_schema({"fastica", "infomax", "extended-infomax"}, "The ICA algorithm.", "fastica")},
                       {"random_state", analyze_number_property("Seed", "The seed of the random numbers (numpy.random.RandomState).", 97, 0, 4294967295.0)},
                       {"l_freq", analyze_number_property("High-pass", "High-pass of the copy ICA is fitted on, Hz.", 1.0, 0.0, 100.0, "Hz")},
                       {"exclude", JSONObject{{"type", "array"}, {"title", "Exclude"}, {"items", JSONObject{{"type", "integer"}}}, {"description", "Components to remove besides those found."}}},
                       {"find_eog", analyze_bool_property("EOG components", "Find the components of the EOG and remove them.", true)},
                       {"find_ecg", analyze_bool_property("ECG components", "Find the components of the ECG and remove them.", true)},
                       {"ecg_method", analyze_enum_schema({"correlation", "ctps"}, "How find_bads_ecg scores: correlation (the tutorial's) or ctps (its default).", "correlation")}});
    ica.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"n_components\", \"n_iter\", \"eog\", \"ecg\", \"excluded\", "
                                       "\"components\": [{\"index\", \"labels\", \"peaks\" (channels of the largest weights)}]}");
    ica.effects = EffectConfigure | EffectWriteFile;
    ica.examples = {JSONObject{{"overwrite", true}}, JSONObject{{"n_components", 20}, {"method", "infomax"}, {"overwrite", true}}};
    add_job(std::move(ica), [raw_input, opened](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const std::expected<std::filesystem::path, CommandError> input = raw_input(params);
        if (!input) {
            return std::unexpected(input.error());
        }
        ICAParameters settings;
        settings.n_components = static_cast<int>(params["n_components"].to_integer(15));
        const std::string method = params["method"].to_std_string().empty() ? std::string("fastica") : params["method"].to_std_string();
        if (method != "fastica" && method != "infomax" && method != "extended-infomax") {
            return std::unexpected(CommandError{"invalid_params", std::format("unknown method '{}'", method), "fastica, infomax or extended-infomax"});
        }
        settings.method = method == "fastica" ? "fastica" : "infomax";
        settings.extended = method == "extended-infomax";
        settings.random_state = static_cast<std::uint32_t>(params["random_state"].to_integer(97));
        const double lFreq = params["l_freq"].to_double(1.0);
        std::vector<int> exclude;
        for (const JSONValue& index : params["exclude"].to_array(JSONArray())) {
            exclude.push_back(static_cast<int>(index.to_integer()));
        }
        const bool findEog = params["find_eog"].to_bool(true);
        const bool findEcg = params["find_ecg"].to_bool(true);
        const std::string ecgMethod = params["ecg_method"].to_std_string().empty() ? std::string("correlation") : params["ecg_method"].to_std_string();
        if (ecgMethod != "correlation" && ecgMethod != "ctps") {
            return std::unexpected(CommandError{"invalid_params", std::format("unknown ecg_method '{}'", ecgMethod), "correlation or ctps"});
        }
        auto file = analyze_output_file(params, beside(*input, "_ica"));
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("ICA of {}", utf8_from_path(input->filename()));
        plan.work = [in = *input, out = *file, settings, lFreq, exclude, findEog, findEcg, ecgMethod](const viz::JobContext& job) -> Outcome {
            job.progress(0.05, std::format("Reading {}", utf8_from_path(in.filename())));
            std::expected<LoadedRaw, CommandError> recording = read_recording(in);
            if (!recording) {
                return std::unexpected(recording.error());
            }
            const Info& info = recording->info;
            MatrixXd filtered = recording->data;
            if (lFreq > 0.0) {
                if (job.cancelled()) {
                    return std::unexpected(cancelled_error());
                }
                job.progress(0.15, std::format("High-pass filtering a copy at {} Hz", lFreq));
                const std::vector<int> picks = data_channel_picks(info, true);
                MatrixXd block(static_cast<Index>(picks.size()), filtered.cols());
                for (std::size_t k = 0; k < picks.size(); ++k) {
                    block.row(static_cast<Index>(k)) = filtered.row(picks[k]);
                }
                block = FIRFilter::filterData(block, info.sfreq, lFreq, -1.0);
                for (std::size_t k = 0; k < picks.size(); ++k) {
                    filtered.row(picks[k]) = block.row(static_cast<Index>(k));
                }
            }
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.3, "Fitting ICA");
            Expected<ICA> fitted = ICA::fit(info, filtered, settings);
            if (!fitted) {
                return std::unexpected(analyze_error_of(fitted.error()));
            }
            std::set<int> removed(exclude.begin(), exclude.end());
            JSONObject result{{"n_components", fitted->n_components}, {"n_iter", fitted->n_iter}};
            if (findEog) {
                if (job.cancelled()) {
                    return std::unexpected(cancelled_error());
                }
                job.progress(0.7, "Finding the EOG components");
                if (Expected<ICABads> eog = fitted->find_bads_eog(info, recording->data); eog) {
                    removed.insert(eog->indices.begin(), eog->indices.end());
                    result.insert("eog", ints_json(eog->indices));
                } else {
                    result.insert("eog_error", std::string(eog.error().what()));
                }
            }
            if (findEcg) {
                if (job.cancelled()) {
                    return std::unexpected(cancelled_error());
                }
                job.progress(0.75, "Finding the ECG components");
                if (Expected<ICABads> ecg = fitted->find_bads_ecg(info, recording->data, {}, -1.0, ecgMethod); ecg) {
                    removed.insert(ecg->indices.begin(), ecg->indices.end());
                    result.insert("ecg", ints_json(ecg->indices));
                } else {
                    result.insert("ecg_error", std::string(ecg.error().what()));
                }
            }
            const std::vector<int> excluded(removed.begin(), removed.end());
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.8, "Removing the components");
            Expected<MatrixXd> cleaned = fitted->apply(info, recording->data, excluded);
            if (!cleaned) {
                return std::unexpected(analyze_error_of(cleaned.error()));
            }
            recording->data = std::move(*cleaned);
            // Where each removed component lands: the channels of its largest weights
            const MatrixXd components = fitted->get_components();
            JSONArray described;
            for (const int index : excluded) {
                if (index < 0 || index >= components.cols()) {
                    continue;
                }
                JSONArray labels;
                for (const auto& [label, indices] : fitted->labels) {
                    if (std::ranges::find(indices, index) != indices.end()) {
                        labels.append(label);
                    }
                }
                described.append(JSONObject{{"index", index}, {"labels", labels}, {"peaks", peak_channels(components.col(index), fitted->info.ch_names, 5)}});
            }
            result.insert("excluded", ints_json(excluded));
            result.insert("components", described);
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.9, std::format("Writing {}", utf8_from_path(out.filename())));
            Outcome written = write_recording(*recording, out);
            if (!written) {
                return written;
            }
            result.insert("file", utf8_from_path(out));
            return JSONValue(result);
        };
        plan.finish = opened("analyze.preprocess.ica", "Repair artifacts with ICA");
        return plan;
    });

    //=========================================================================================================
    // Bad channel interpolation
    //=========================================================================================================

    CommandEntry interpolate;
    interpolate.id = "analyze.preprocess.interpolate_bads";
    interpolate.label = "Interpolate the bad EEG channels";
    interpolate.group = "Preprocessing";
    interpolate.menu_path = "Preprocessing/Interpolate Bad Channels\xE2\x80\xA6";
    interpolate.description = "Interpolates the bad EEG channels from the good ones by spherical splines about the sphere fitted to the head shape, as "
                              "raw.interpolate_bads(reset_bads) does for EEG (bad MEG channels are reconstructed by analyze.preprocess.maxwell). "
                              "Writes <stem>_interp_raw.fif." +
        undone;
    interpolate.params = with({{"reset_bads", analyze_bool_property("Reset bads", "Remove the interpolated channels from the bad channels.", true)}});
    interpolate.result = analyze_result_schema("{\"job\", \"label\"}; the job's result: {\"file\", \"id\", \"interpolated\", \"bads\" (left)}");
    interpolate.effects = EffectConfigure | EffectWriteFile;
    interpolate.examples = {JSONObject{{"overwrite", true}}, JSONObject{{"reset_bads", false}, {"overwrite", true}}};
    add_job(std::move(interpolate), [raw_input, opened](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
        const std::expected<std::filesystem::path, CommandError> input = raw_input(params);
        if (!input) {
            return std::unexpected(input.error());
        }
        const bool reset = params["reset_bads"].to_bool(true);
        auto file = analyze_output_file(params, beside(*input, "_interp"));
        if (!file) {
            return std::unexpected(file.error());
        }
        viz::JobPlan plan;
        plan.label = std::format("Interpolating the bad EEG channels of {}", utf8_from_path(input->filename()));
        plan.work = [in = *input, out = *file, reset](const viz::JobContext& job) -> Outcome {
            job.progress(0.05, std::format("Reading {}", utf8_from_path(in.filename())));
            std::expected<LoadedRaw, CommandError> recording = read_recording(in);
            if (!recording) {
                return std::unexpected(recording.error());
            }
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.5, "Interpolating");
            Expected<std::vector<std::string>> interpolated = interpolate_bads(recording->info, recording->data, reset);
            if (!interpolated) {
                return std::unexpected(analyze_error_of(interpolated.error()));
            }
            if (job.cancelled()) {
                return std::unexpected(cancelled_error());
            }
            job.progress(0.9, std::format("Writing {}", utf8_from_path(out.filename())));
            Outcome written = write_recording(*recording, out);
            if (!written) {
                return written;
            }
            return JSONValue(JSONObject{{"file", utf8_from_path(out)}, {"interpolated", strings_json(*interpolated)}, {"bads", strings_json(recording->info.bads)}});
        };
        plan.finish = opened("analyze.preprocess.interpolate_bads", "Interpolate the bad EEG channels");
        return plan;
    });
}
