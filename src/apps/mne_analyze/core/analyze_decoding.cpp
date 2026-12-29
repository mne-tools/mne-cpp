//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_decoding.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline SSVEP and held-out speech envelope jobs on aligned, named sensor blocks.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_commands.h"
#include "analyze_schema.h"
#include <mne/base/base.h>
#include <mne/engine/engine.h>
#include <mne/math/math.h>
#include <mne/ml/decoding/speech_envelope_p.h>
#include <mne/ml/decoding/ssvep_p.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <limits>
#include <set>
#include <string>
#include <utility>
#include <vector>

using namespace mne;

namespace
{
std::unexpected<CommandError> invalid_data(std::string message)
{
    return std::unexpected(CommandError{"invalid_params", std::move(message), "Check the aligned JSON input, original sample clock and ordered channel rows in the Analyze decoding guide."});
}

struct Block
{
    std::int64_t begin;
    Matrix<double> data;

    std::int64_t end() const
    {
        return begin + static_cast<std::int64_t>(data.extent(1));
    }
};

bool valid_samples(const JSONArray& samples, std::size_t count)
{
    return samples.size() == count && std::ranges::all_of(samples, [](const JSONValue& v) { return v.is_number() && std::isfinite(v.to_double()); });
}

std::expected<Block, CommandError> read_block(const JSONValue& block, const JSONArray& channels)
{
    const auto& rows = block["data"].to_array();
    const auto first = block["begin"].to_integer(-1);
    if (!block["begin"].is_integer() || first < 0 || rows.size() != channels.size() || block["channels"].to_array() != channels) {
        return invalid_data("Provide a nonnegative first sample and one row per channel in identical order across blocks.");
    }
    const auto count = rows[0].to_array().size();
    if (count < 2 || count > 16384 || first > std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(count)) {
        return invalid_data("Use 2–16384 contiguous samples within the original clock range.");
    }
    Matrix<double> data(rows.size(), count);
    for (std::size_t c = 0; c < rows.size(); ++c) {
        const auto& samples = rows[c].to_array();
        if (!valid_samples(samples, count)) {
            return invalid_data("All channels must contain the same number of finite samples.");
        }
        for (std::size_t t = 0; t < count; ++t) {
            data[c, t] = samples[t].to_double();
        }
    }
    return Block{first, std::move(data)};
}

std::vector<double> numbers(const JSONArray& samples)
{
    std::vector<double> values;
    values.reserve(samples.size());
    for (const auto& sample : samples) {
        values.push_back(sample.to_double());
    }
    return values;
}

CommandOutcome decode_ssvep(const JSONObject& input, const JSONObject& params)
{
    if (input.size() != 4 || input["schema"].to_string() != "mne-analyze/ssvep-1" || input["unit"].to_string() != "V" || input["window"].to_object().size() != 3) {
        return invalid_data("Expected one mne-analyze/ssvep-1 EEG window in volts.");
    }
    const auto& channels = input["window"]["channels"].to_array();
    const auto window = read_block(input["window"], channels);
    if (!window) {
        return std::unexpected(window.error());
    }
    const auto frequencies = numbers(params["frequencies"].to_array());
    const auto harmonics = params["harmonics"].to_integer(1);
    const double threshold = params["threshold"].to_double();
    const auto scored = detail::score_ssvep(window->data.view(), window->begin, input["sfreq"].to_double(), frequencies, static_cast<std::size_t>(harmonics), threshold);
    if (!scored) {
        return invalid_data(scored.error().what());
    }
    JSONArray scores;
    for (double score : scored->scores) {
        scores.append(score);
    }
    const auto predicted = scored->predicted;
    const auto summary = predicted ? std::format("{:.3g} Hz · correlation {:.3f}", frequencies[*predicted], scored->scores[*predicted]) : "No decision · below threshold or tied";
    return JSONObject{{"summary", summary}, {"begin", scored->begin}, {"end", scored->end}, {"sfreq", scored->sfreq}, {"channels", channels}, {"rank", static_cast<std::int64_t>(scored->rank)}, {"frequencies", params["frequencies"]}, {"harmonics", harmonics}, {"threshold", threshold}, {"correlations", scores}, {"frequency_hz", predicted ? JSONValue(frequencies[*predicted]) : JSONValue(nullptr)}};
}

CommandOutcome decode_speech(const JSONObject& input, const JSONObject& params, const viz::JobContext& job)
{
    const auto& training = input["training"];
    const auto& heldOut = input["held_out"];
    const auto unit = input["unit"].to_string();
    if (input.size() != 5 || input["schema"].to_string() != "mne-analyze/speech-envelope-1" || (unit != "V" && unit != "T" && unit != "T/m") ||
        training.to_object().size() != 4 || heldOut.to_object().size() != 4) {
        return invalid_data("Expected mne-analyze/speech-envelope-1 with one common sensor unit (V, T or T/m).");
    }
    const auto& channels = training["channels"].to_array();
    const auto train = read_block(training, channels);
    if (!train) {
        return std::unexpected(train.error());
    }
    const auto test = read_block(heldOut, channels);
    if (!test) {
        return std::unexpected(test.error());
    }
    const auto& target = training["envelope"].to_array();
    const auto& candidates = heldOut["candidates"].to_array();
    if (test->begin < train->end() || !valid_samples(target, train->data.extent(1)) || candidates.size() != 2 ||
        !valid_samples(candidates[0].to_array(), test->data.extent(1)) || !valid_samples(candidates[1].to_array(), test->data.extent(1))) {
        return invalid_data("Use strictly separate chronological blocks, one aligned training envelope and two aligned test candidates.");
    }
    const double rate = input["sfreq"].to_double();
    const int first = params["first_lag"].to_int();
    const int last = params["last_lag"].to_int();
    const auto warmup = params["warmup"].to_integer();
    const double ridge = params["ridge"].to_double();
    if (last < first || (last - first + 1) * std::ssize(channels) > 256) {
        return invalid_data("Use increasing inclusive lags with at most 256 channel-lag pairs.");
    }
    detail::SpeechEnvelopeDecoder decoder;
    job.progress(0.2, "Fitting on the training block only");
    if (!decoder.fit(train->data.view(), numbers(target), {rate, first, last, static_cast<std::size_t>(warmup), ridge})) {
        return invalid_data("Cannot fit the ridge model. Check the penalty, lag range and training length.");
    }
    if (job.cancelled()) {
        return std::unexpected(CommandError{"cancelled", "Cancelled", {}});
    }
    job.progress(0.7, "Reconstructing the held-out envelope");
    const auto decoded = decoder.predict(test->data.view(), rate);
    if (!decoded) {
        return invalid_data("The test block does not contain a complete lag window.");
    }
    const auto a = decoded->correlation(numbers(candidates[0].to_array()));
    const auto b = decoded->correlation(numbers(candidates[1].to_array()));
    if (!a || !b) {
        return invalid_data("Correlation needs at least two valid samples and nonconstant envelopes.");
    }
    const auto begin = test->begin + static_cast<std::int64_t>(decoded->firstSample);
    const auto end = begin + static_cast<std::int64_t>(decoded->envelope.size());
    JSONArray envelope;
    for (double sample : decoded->envelope.view()) {
        envelope.append(sample);
    }
    const bool tied = std::abs(*a - *b) < 1e-12;
    return JSONObject{{"summary", std::format("{} · r(A) {:.3f}, r(B) {:.3f}", tied ? "Tie" : (*a > *b ? "A" : "B"), *a, *b)},
                      {"training_end", train->end()},
                      {"begin", begin},
                      {"end", end},
                      {"sfreq", rate},
                      {"channels", channels},
                      {"unit", input["unit"]},
                      {"first_lag", first},
                      {"last_lag", last},
                      {"warmup", warmup},
                      {"ridge", ridge},
                      {"lookahead_s", std::max(0, last) / rate},
                      {"envelope", envelope},
                      {"correlations", JSONArray{*a, *b}},
                      {"candidate", tied ? JSONValue(nullptr) : JSONValue(*a > *b ? "A" : "B")}};
}
} // namespace

void AnalyzeCommands::register_decoding_commands()
{
    for (bool speech : {false, true}) {
        CommandEntry entry;
        entry.id = speech ? "analyze.decode.speech_envelope" : "analyze.decode.ssvep";
        entry.label = speech ? "Reconstruct speech envelope" : "Score SSVEP frequencies";
        entry.group = "Decoding";
        entry.description = speech ? "Offline backward ridge model on separate training and held-out sensor blocks. Compare against two aligned envelopes. Positive lags use future samples."
                                   : "Offline harmonic CCA on one EEG window. Returns canonical correlations in candidate order and abstains below threshold or on a tie. No presentation.";
        const auto file = analyze_file_property("Aligned JSON", "Local aligned sensor data, at most 16 MiB.").without({"default"});
        const auto integer = [](const char* title, int minimum, int maximum) {
            return JSONObject{{"type", "integer"}, {"title", title}, {"minimum", minimum}, {"maximum", maximum}};
        };
        if (speech) {
            entry.params = analyze_object_schema(JSONObject{{"file", file}, {"first_lag", integer("First lag", -16383, 16383)}, {"last_lag", integer("Last lag", -16383, 16383)}, {"warmup", integer("Warmup", 0, 16383)}, {"ridge", JSONObject{{"type", "number"}, {"title", "Ridge penalty"}, {"description", "Positive penalty in squared sensor units."}, {"exclusiveMinimum", 0}}}},
                                                 {"file", "first_lag", "last_lag", "ridge"});
            entry.examples = {JSONObject{{"file", "speech.json"}, {"first_lag", -1}, {"last_lag", 1}, {"warmup", 2}, {"ridge", 2.0}}};
        } else {
            auto harmonics = integer("Harmonics", 1, 8);
            harmonics.insert("default", 1);
            entry.params = analyze_object_schema(JSONObject{{"file", file}, {"frequencies", JSONObject{{"type", "array"}, {"title", "Frequencies (Hz)"}, {"items", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}}}, {"minItems", 1}, {"maxItems", 64}}}, {"harmonics", harmonics}, {"threshold", JSONObject{{"type", "number"}, {"title", "Threshold"}, {"description", "Minimum correlation, chosen independently of the test window."}, {"exclusiveMinimum", 0}, {"maximum", 1}}}},
                                                 {"file", "frequencies", "threshold"});
            entry.examples = {JSONObject{{"file", "ssvep.json"}, {"frequencies", JSONArray{8, 12}}, {"harmonics", 1}, {"threshold", 0.8}}};
        }
        entry.result = analyze_result_schema(speech ? "{job, label}; result: reconstructed envelope, original [begin, end), lookahead_s, correlations and candidate A, B or null." : "{job, label}; result: original [begin, end), rank, ordered correlations and frequency_hz or null.");
        entry.effects = EffectConfigure;
        add_job(std::move(entry), [speech](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
            const auto path = path_from_utf8(params["file"].to_string());
            std::error_code error;
            if (!std::filesystem::is_regular_file(path, error)) {
                return std::unexpected(CommandError{"not_found", "Aligned recording not found.", "Choose a local JSON file containing the named sensor rows and sample indices."});
            }
            viz::JobPlan plan;
            plan.label = speech ? "Reconstruct speech envelope" : "Score SSVEP frequencies";
            plan.work = [speech, path, params](const viz::JobContext& job) -> CommandOutcome {
                const auto document = read_analyze_json(path, 16 * 1024 * 1024);
                if (!document) {
                    return std::unexpected(document.error());
                }
                const auto& input = document->object();
                const auto& channels = input[speech ? "training" : "window"]["channels"].to_array();
                const auto rate = input["sfreq"].to_double();
                if (!(rate > 0 && std::isfinite(rate)) || channels.empty() || channels.size() > 128) {
                    return invalid_data("Expected a positive sampling frequency in Hz and 1–128 channel names.");
                }
                std::set<std::string> names;
                for (const auto& name : channels) {
                    if (name.to_string().empty() || !names.insert(name.to_std_string()).second) {
                        return invalid_data("Every sensor row must have a unique, nonempty channel name.");
                    }
                }
                if (job.cancelled()) {
                    return std::unexpected(CommandError{"cancelled", "Cancelled", {}});
                }
                return speech ? decode_speech(input, params, job) : decode_ssvep(input, params);
            };
            return plan;
        });
    }
}
