//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_decoding.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline SSVEP, speech envelope and image retrieval jobs on aligned JSON inputs.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "analyze_commands.h"
#include "analyze_schema.h"
#include <mne/base/base.h>
#include <mne/dsp/dsp.h>
#include <mne/dsp/filter/filter_design.h>
#include <mne/engine/engine.h>
#include <mne/math/math.h>
#include <mne/ml/decoding/eeg_image_retrieval_p.h>
#include <mne/ml/decoding/image_retrieval_p.h>
#include <mne/ml/decoding/speech_envelope_p.h>
#include <mne/ml/decoding/speech_retrieval_p.h>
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
#include <optional>
#include <set>
#include <span>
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

constexpr int maxImageIds = 100000;

CommandOutcome evaluate_eeg_retrieval(const JSONObject& input, const JSONObject& params, const viz::JobContext& job)
{
    const auto id = [](const JSONValue& value) {
        return value.is_integer() && std::in_range<std::uint32_t>(value.to_integer());
    };
    const auto& channels = input["channels"].to_array();
    const auto& images = input["images"].to_array();
    const auto& trials = input["trials"].to_array();
    const auto split = input["split"].to_string();
    const auto rate = input["sfreq"].to_double();
    const auto lag = input["first_lag"].to_integer();
    if (input.size() != 10 || !id(input["participant"]) || input["unit"].to_string() != "V" || !std::isfinite(rate) || rate <= 0 ||
        !input["first_lag"].is_integer() || !std::in_range<int>(lag) || (split != "image" && split != "concept") || channels.empty() || channels.size() > 128) {
        return invalid_data("Provide one participant ID, EEG in volts, sfreq in Hz, first_lag in samples, 1–128 channels and split image or concept.");
    }
    std::set<std::string> names;
    for (const auto& channel : channels) {
        if (channel.to_string().empty() || !names.insert(channel.to_std_string()).second) {
            return invalid_data("Use distinct nonempty EEG channel names in acquisition order.");
        }
    }
    const auto dimensions = images[0]["features"].to_array().size();
    const auto samples = trials[0]["data"].to_array()[0].to_array().size();
    if (dimensions < 2 || dimensions > 1024 || images.size() > 8192 || !samples || samples > 1024 / channels.size() || trials.size() > 8192 ||
        images.size() * trials.size() > 16777216) {
        return invalid_data("Use 2–1024 features per image, up to 1024 channel-time values per trial and at most 8192 images and trials with product at most 16777216.");
    }
    std::vector<detail::ImageIdentity> identities;
    for (const auto& image : images) {
        if (image.to_object().size() != 3 || !id(image["id"]) || !id(image["concept"]) || !valid_samples(image["features"].to_array(), dimensions)) {
            return invalid_data("Give every image unsigned 32-bit id and concept values and a finite fixed-length feature vector.");
        }
        identities.push_back({static_cast<std::uint32_t>(image["id"].to_integer()), static_cast<std::uint32_t>(image["concept"].to_integer())});
    }
    std::vector<detail::ImageTrial> epochs;
    for (const auto& trial : trials) {
        const auto& rows = trial["data"].to_array();
        const auto begin = trial["begin"].to_integer();
        if (trial.to_object().size() != 4 || !trial["begin"].is_integer() || begin < lag || (lag < 0 && begin > std::numeric_limits<std::int64_t>::max() + lag) ||
            !id(trial["image"]) || !trial["held_out"].is_bool() || rows.size() != channels.size() ||
            !std::ranges::all_of(rows, [&](const JSONValue& row) { return valid_samples(row.to_array(), samples); })) {
            return invalid_data("Each trial needs an original begin sample, image ID, held_out flag and equal finite EEG rows in channels order.");
        }
        epochs.push_back({begin, static_cast<std::uint32_t>(trial["image"].to_integer()), trial["held_out"].to_bool()});
    }
    Matrix<double> features(dimensions, images.size()), eeg(channels.size() * samples, trials.size());
    for (std::size_t i = 0; i < images.size(); ++i) {
        const auto& values = images[i]["features"].to_array();
        for (std::size_t j = 0; j < dimensions; ++j) {
            features[j, i] = values[j].to_double();
        }
    }
    for (std::size_t i = 0; i < trials.size(); ++i) {
        const auto& rows = trials[i]["data"].to_array();
        for (std::size_t c = 0; c < channels.size(); ++c) {
            const auto& values = rows[c].to_array();
            for (std::size_t j = 0; j < samples; ++j) {
                eeg[c * samples + j, i] = values[j].to_double();
            }
        }
    }
    job.progress(0.35, "Fitting the EEG decoder on training presentations");
    const auto scores = detail::retrieve_eeg_images(identities, features.view(), epochs, eeg.view(), samples, split == "concept", input["ridge"].to_double(), static_cast<std::size_t>(params["k"].to_int()));
    if (!scores) {
        return invalid_data(scores.error().what());
    }
    if (job.cancelled()) {
        return std::unexpected(CommandError{"cancelled", "Cancelled", {}});
    }
    const auto array = [](const auto& values) {
        JSONArray result;
        for (const auto value : values) {
            result.append(value);
        }
        return result;
    };
    const auto& single = scores->single;
    const auto& averaged = scores->averaged;
    JSONObject means{{"test_ids", array(scores->averagedImages)}, {"repetitions", array(scores->repetitions)}, {"ranks", array(averaged.ranks)}, {"median_rank", averaged.medianRank}, {"top1", averaged.top1}, {"topK", averaged.topK}};
    return JSONObject{{"summary", std::format("Top-{} {:.1f}% · averaged {:.1f}%", single.k, 100 * single.topK, 100 * averaged.topK)},
                      {"participant", input["participant"]},
                      {"split", input["split"]},
                      {"shared_concepts", scores->sharedConcepts},
                      {"sfreq", rate},
                      {"unit", "V"},
                      {"channels", channels},
                      {"first_lag", lag},
                      {"samples", samples},
                      {"ridge", input["ridge"]},
                      {"training_ids", array(scores->training)},
                      {"test_ids", array(scores->test)},
                      {"candidate_ids", array(scores->candidates)},
                      {"candidate_count", single.candidateCount},
                      {"k", single.k},
                      {"ranks", array(single.ranks)},
                      {"target_cosines", array(scores->targetCosines)},
                      {"median_rank", single.medianRank},
                      {"top1", single.top1},
                      {"topK", single.topK},
                      {"chance_top1", single.chanceTop1},
                      {"chance_topK", single.chanceTopK},
                      {"averaged", means}};
}

CommandOutcome evaluate_retrieval(const JSONObject& input, const JSONObject& params, const viz::JobContext& job)
{
    const auto invalid = [](std::string message) {
        return std::unexpected(CommandError{"invalid_params", std::move(message), "Check the original image IDs, held-out split and trial-by-candidate scores in the Analyze decoding guide."});
    };
    if (input["schema"].to_string() == "mne-analyze/eeg-image-retrieval-1") {
        return evaluate_eeg_retrieval(input, params, job);
    }
    if (input.size() != 5 || input["schema"].to_string() != "mne-analyze/image-retrieval-1") {
        return invalid("Expected mne-analyze/image-retrieval-1 with training_ids, test_ids, candidate_ids and scores.");
    }
    const auto readIds = [](const JSONArray& values, std::vector<std::uint32_t>& ids) {
        if (values.empty() || values.size() > maxImageIds) {
            return false;
        }
        ids.reserve(values.size());
        for (const auto& value : values) {
            if (!value.is_integer() || !std::in_range<std::uint32_t>(value.to_integer())) {
                return false;
            }
            ids.push_back(static_cast<std::uint32_t>(value.to_integer()));
        }
        return true;
    };
    std::vector<std::uint32_t> training, test, candidates;
    if (!readIds(input["training_ids"].to_array(), training) || !readIds(input["test_ids"].to_array(), test) || !readIds(input["candidate_ids"].to_array(), candidates)) {
        return invalid(std::format("Each ID list must contain 1–{} integers from 0 through 4294967295.", maxImageIds));
    }
    const auto& rows = input["scores"].to_array();
    if (rows.size() != test.size() || !std::ranges::all_of(rows, [&](const JSONValue& row) { return valid_samples(row.to_array(), candidates.size()); })) {
        return invalid("Provide one score row per test trial with one finite number per candidate in candidate_ids order.");
    }
    // Validate the entire shape before allocating: two long ID lists alone must not determine the allocation.
    Matrix<double> scores(candidates.size(), test.size());
    for (std::size_t t = 0; t < test.size(); ++t) {
        const auto& row = rows[t].to_array();
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            scores[i, t] = row[i].to_double();
        }
    }
    if (job.cancelled()) {
        return std::unexpected(CommandError{"cancelled", "Cancelled", {}});
    }
    job.progress(0.7, "Ranking supplied image scores");
    const auto result = detail::evaluate_image_retrieval(training, test, candidates, scores.view(), static_cast<std::size_t>(params["k"].to_int()));
    if (!result) {
        return invalid(result.error().what());
    }
    JSONArray ranks;
    ranks.reserve(result->ranks.size());
    for (const auto rank : result->ranks) {
        ranks.append(static_cast<std::int64_t>(rank));
    }
    auto summary = std::format("Top-1 {:.1f}%", 100 * result->top1);
    if (result->k > 1) {
        summary += std::format(" · Top-{} {:.1f}%", result->k, 100 * result->topK);
    }
    return JSONObject{{"summary", summary},
                      {"training_ids", input["training_ids"]},
                      {"test_ids", input["test_ids"]},
                      {"candidate_ids", input["candidate_ids"]},
                      {"candidate_count", static_cast<std::int64_t>(result->candidateCount)},
                      {"k", static_cast<std::int64_t>(result->k)},
                      {"ranks", std::move(ranks)},
                      {"median_rank", result->medianRank},
                      {"top1", result->top1},
                      {"topK", result->topK},
                      {"chance_top1", result->chanceTop1},
                      {"chance_topK", result->chanceTopK}};
}

CommandOutcome decode_ssvep(const JSONObject& input, const JSONObject& params, const viz::JobContext& job)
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
    const auto frequency = [&](std::optional<std::size_t> index) {
        return index ? JSONValue(frequencies[*index]) : JSONValue(nullptr);
    };
    JSONObject result{{"begin", scored->begin}, {"end", scored->end}, {"sfreq", scored->sfreq}, {"channels", channels}, {"rank", static_cast<std::int64_t>(scored->rank)}, {"frequencies", params["frequencies"]}, {"harmonics", harmonics}, {"threshold", threshold}, {"correlations", scores}, {"frequency_hz", frequency(scored->predicted)}};
    const auto edges = numbers(params["filter_bank"].to_array());
    if (edges.empty()) {
        result.insert("summary", scored->predicted ? std::format("{:.3g} Hz · correlation {:.3f}", frequencies[*scored->predicted], scored->scores[*scored->predicted]) : "No decision · below threshold or tied");
        return result;
    }
    if (edges.size() < 3 || !(edges.front() > 0 && edges.back() < scored->sfreq / 2) || !std::ranges::is_sorted(edges) || std::ranges::adjacent_find(edges) != edges.end()) {
        return invalid_data("Filter bank: provide 2–8 increasing low edges followed by one higher common cutoff below Nyquist, in Hz.");
    }
    // Remove the initial offset so a flat channel stays exactly zero through the filter. Each band
    // starts from the same samples, never from the preceding band's output.
    auto centered = window->data;
    const auto samples = centered.extent(1);
    for (std::size_t row = 0; row < centered.extent(0); ++row) {
        const double offset = centered[row, 0];
        for (std::size_t i = 0; i < samples; ++i) {
            centered[row, i] -= offset;
        }
    }
    std::vector<double> combined(frequencies.size(), 0.0);
    double total = 0;
    JSONArray bands;
    FilterDesign design;
    design.family = FilterFamily::Butterworth;
    design.order = 4;
    for (std::size_t band = 0; band + 1 < edges.size(); ++band) {
        if (job.cancelled()) {
            return std::unexpected(CommandError{"cancelled", "Cancelled", {}});
        }
        job.progress(static_cast<double>(band + 1) / static_cast<double>(edges.size()), "Scoring SSVEP subbands");
        const auto filter = create_filter(scored->sfreq, edges[band], edges.back(), design);
        if (!filter || filter->sos.empty()) {
            return invalid_data("Cannot design the requested SSVEP band-pass filter.");
        }
        auto filtered = centered;
        iir_filter_data(filtered.view(), filter->sos, filter->padlen);
        const auto subband = detail::score_ssvep(filtered.view(), window->begin, scored->sfreq, frequencies, static_cast<std::size_t>(harmonics), threshold);
        if (!subband) {
            return invalid_data(subband.error().what());
        }
        const double weight = std::pow(static_cast<double>(band + 1), -1.25) + 0.25;
        total += weight;
        JSONArray correlations;
        for (std::size_t i = 0; i < frequencies.size(); ++i) {
            const double rho = subband->scores[i];
            correlations.append(rho);
            combined[i] += weight * rho * rho;
        }
        bands.append(JSONObject{{"low_hz", edges[band]}, {"high_hz", edges.back()}, {"weight", weight}, {"pad_samples", std::min(static_cast<int>(samples) - 1, filter->padlen)}, {"correlations", correlations}});
    }
    // A weighted RMS preserves the usual sum-of-squares ranking and a 0–1 scale for abstention.
    JSONArray rms;
    for (double& score : combined) {
        score = std::sqrt(score / total);
        rms.append(score);
    }
    const auto predicted = detail::ssvep_choice(combined, threshold, samples);
    result.insert("filter_bank", JSONObject{{"bands", bands}, {"scores", rms}, {"frequency_hz", frequency(predicted)}, {"causal", false}});
    result.insert("summary", predicted ? std::format("{:.3g} Hz · FBCCA {:.3f}", frequencies[*predicted], combined[*predicted]) : "FBCCA · no decision");
    return result;
}

CommandOutcome verify_audio_clock(const JSONValue& input, const Block& block, double rate, const char* name)
{
    const auto& pairs = input.to_array();
    if (pairs.size() < 2 || pairs.size() > block.data.extent(1)) {
        return invalid_data(std::format("Provide audio_clock.{} anchors at the first and last sensor samples and optionally between them.", name));
    }
    std::vector<detail::SpeechEnvelopeDecoder::ClockAnchor> anchors;
    anchors.reserve(pairs.size());
    for (const auto& pair : pairs) {
        const auto& values = pair.to_array();
        if (values.size() != 2 || !values[0].is_integer() || !values[1].is_number() || values[0].to_integer() < block.begin || values[0].to_integer() >= block.end()) {
            return invalid_data(std::format("Each audio_clock.{} anchor needs [original sensor sample, audio seconds from nominal block start].", name));
        }
        anchors.push_back({static_cast<std::size_t>(values[0].to_integer() - block.begin), values[1].to_double()});
    }
    const auto clock = detail::SpeechEnvelopeDecoder::checkClock(anchors, block.data.extent(1), rate);
    if (!clock) {
        return invalid_data(std::format("Use strictly increasing sensor samples and audio timestamps spanning the first through last {} samples.", name));
    }
    if (!clock->aligned()) {
        return invalid_data(std::format("The {} audio clock differs by up to {:.6g} samples ({:+.6g} ppm drift). Realign the envelopes before fitting. Every anchor must be within half a sample.", name, clock->maxErrorSamples, clock->driftPpm));
    }
    return JSONObject{{"anchors", static_cast<int>(anchors.size())}, {"offset_samples", clock->offsetSamples}, {"max_error_samples", clock->maxErrorSamples}, {"drift_ppm", clock->driftPpm}};
}

CommandOutcome score_attention(const JSONValue& evaluation, const detail::SpeechEnvelopeDecoder::Prediction& decoded,
                               std::span<const double> a, std::span<const double> b, const Block& test, double rate, JSONObject result)
{
    const auto& lengths = evaluation["window_samples"].to_array();
    if (evaluation.to_object().size() != 2 || lengths.empty() || lengths.size() > 32) {
        return invalid_data("Provide attention.intervals and 1 to 32 increasing window_samples lengths.");
    }
    std::vector<detail::SpeechEnvelopeDecoder::AttentionInterval> intervals;
    auto previousEnd = test.begin;
    for (const auto& interval : evaluation["intervals"].to_array()) {
        const auto begin = interval["begin"].to_integer();
        const auto end = interval["end"].to_integer();
        const auto label = interval["attended"].to_string();
        if (interval.to_object().size() != 3 || !interval["begin"].is_integer() || !interval["end"].is_integer() ||
            begin < previousEnd || end <= begin || end > test.end() || (label != "A" && label != "B")) {
            return invalid_data("Use ordered, disjoint [begin, end) intervals on the held-out sample clock with attended A or B.");
        }
        intervals.push_back({static_cast<std::size_t>(begin - test.begin), static_cast<std::size_t>(end - test.begin), label == "A" ? 0u : 1u});
        previousEnd = end;
    }
    JSONArray scores;
    int previous = 0;
    for (const auto& length : lengths) {
        if (!length.is_integer() || length.to_integer() <= previous || length.to_integer() > static_cast<std::int64_t>(decoded.blockSamples)) {
            return invalid_data("Use increasing positive integer window_samples lengths within the held-out block.");
        }
        previous = length.to_int();
        const auto score = decoded.attention(a, b, intervals, static_cast<std::size_t>(previous));
        if (!score) {
            return invalid_data("Each duration needs a complete window per speaker and at least three samples after warmup and lag trimming in every window.");
        }
        const auto counts = [](const auto& pair) {
            return JSONArray{static_cast<int>(pair[0]), static_cast<int>(pair[1])};
        };
        const auto mean = [&](double value) {
            return score->paired ? JSONValue(value) : JSONValue(nullptr);
        };
        const auto seconds = previous / rate;
        if (!std::isfinite(seconds)) {
            return invalid_data("The window duration in seconds exceeds the numeric range. Check sfreq in Hz.");
        }
        scores.append(JSONObject{{"window_samples", previous}, {"duration_s", seconds}, {"scored_samples", previous - static_cast<int>(decoded.blockSamples - decoded.envelope.size())}, {"windows", counts(score->windows)}, {"correct", counts(score->correct)}, {"abstained", counts(score->abstained)}, {"balanced_accuracy", score->balancedAccuracy}, {"paired_windows", static_cast<int>(score->paired)}, {"attended_r", mean(score->attended)}, {"ignored_r", mean(score->ignored)}, {"shuffled_r", mean(score->shuffled)}});
    }
    result.insert("attention", scores);
    result.insert("summary", std::format("Balanced accuracy {:.1f}% at {:.3g} s", 100.0 * scores[0]["balanced_accuracy"].to_double(), scores[0]["duration_s"].to_double()));
    return result;
}

CommandOutcome evaluate_transcripts(const JSONValue& input, const detail::SpeechRetrieval& scores, std::size_t candidateCount)
{
    const auto read = [](const JSONArray& rows, std::size_t count, bool reference) -> std::optional<std::vector<detail::SpeechTranscript>> {
        if (rows.size() != count) {
            return std::nullopt;
        }
        const auto tokens = [reference](const JSONValue& value, std::vector<std::uint32_t>& ids) {
            const auto& sequence = value.to_array();
            if (!value.is_array() || (reference && sequence.empty()) || sequence.size() > 2048) {
                return false;
            }
            for (const auto& token : sequence) {
                if (!token.is_integer() || !std::in_range<std::uint32_t>(token.to_integer())) {
                    return false;
                }
                ids.push_back(static_cast<std::uint32_t>(token.to_integer()));
            }
            return true;
        };
        std::vector<detail::SpeechTranscript> result(rows.size());
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (rows[i].to_object().size() != 2 || !tokens(rows[i]["phonemes"], result[i].phonemes) || !tokens(rows[i]["words"], result[i].words)) {
                return std::nullopt;
            }
        }
        return result;
    };
    const auto gallery = read(input["gallery"].to_array(), candidateCount, true);
    if (!gallery || (input.to_object().size() != 1 && input.to_object().size() != 4)) {
        return invalid_data("Provide one transcript per gallery item with 1–2048 unsigned 32-bit phonemes and words. Include all three external comparisons or none.");
    }
    const auto group = [](const detail::SpeechErrors& values) -> JSONValue {
        if (!values.words) {
            return nullptr;
        }
        return JSONObject{{"phoneme_edits", values.phonemeEdits}, {"phonemes", values.phonemes}, {"word_edits", values.wordEdits}, {"words", values.words}, {"per", static_cast<double>(values.phonemeEdits) / static_cast<double>(values.phonemes)}, {"wer", static_cast<double>(values.wordEdits) / static_cast<double>(values.words)}};
    };
    JSONObject result;
    for (const std::string name : {"retrieved", "neural_only", "language_only", "combined"}) {
        std::vector<detail::SpeechTranscript> hypotheses;
        if (name != "retrieved") {
            if (input.to_object().size() == 1) {
                break;
            }
            auto supplied = read(input[name].to_array(), scores.trials.size(), false);
            if (!supplied) {
                return invalid_data(std::format("Supply one {} transcript per query with up to 2048 unsigned 32-bit phonemes and words. Empty arrays represent silence.", name));
            }
            hypotheses = std::move(*supplied);
        }
        const auto counts = detail::score_speech_tokens(scores, *gallery, hypotheses, 16777216);
        if (!counts) {
            return invalid_data(counts.error().what());
        }
        result.insert(name, JSONObject{{"within_speaker", group((*counts)[0])}, {"cross_speaker", group((*counts)[1])}});
    }
    return result;
}

CommandOutcome rank_speech(const JSONValue& input, const JSONArray& candidates, const detail::SpeechEnvelopeDecoder::Prediction& decoded,
                           const Block& test, JSONObject result, const JSONValue& transcripts)
{
    const auto& gallery = input["gallery"].to_array();
    const auto& trials = input["queries"].to_array();
    const auto k = input["k"].to_integer();
    if (input.to_object().size() != 6 || !input["k"].is_integer() || k < 1 || !std::in_range<std::size_t>(k) ||
        gallery.size() < 2 || gallery.size() != candidates.size() || trials.empty()) {
        return invalid_data("Provide retrieval training, training_listener, test_listener, gallery, queries and positive integer k. Match each candidate to one gallery item.");
    }
    const auto id = [](const JSONValue& value) {
        return value.is_integer() && std::in_range<std::uint32_t>(value.to_integer());
    };
    const auto item = [&](const JSONValue& value) -> std::optional<detail::SpeechItem> {
        if (value.to_object().size() != 3 || !id(value["utterance"]) || !id(value["source_audio"]) || !id(value["speaker"])) {
            return std::nullopt;
        }
        return detail::SpeechItem{static_cast<std::uint32_t>(value["utterance"].to_integer()), static_cast<std::uint32_t>(value["source_audio"].to_integer()), static_cast<std::uint32_t>(value["speaker"].to_integer())};
    };
    const auto training = item(input["training"]);
    if (!training || !id(input["training_listener"]) || !id(input["test_listener"])) {
        return invalid_data("Use unsigned 32-bit listener, utterance, source_audio and speaker IDs for speech retrieval.");
    }
    const auto length = candidates[0].to_array().size();
    if (length < 3 || length > decoded.blockSamples || trials.size() > decoded.blockSamples / length || gallery.size() > 16777216 / decoded.blockSamples) {
        return invalid_data("Use non-overlapping queries with at least three samples each and at most 16777216 candidate-by-held-out samples.");
    }
    std::vector<detail::SpeechItem> items;
    std::vector<std::vector<double>> storage;
    std::vector<std::span<const double>> envelopes;
    storage.reserve(gallery.size());
    for (std::size_t i = 0; i < gallery.size(); ++i) {
        const auto candidate = item(gallery[i]);
        if (!candidate || !valid_samples(candidates[i].to_array(), length)) {
            return invalid_data("Provide equal-length finite candidate rows and one utterance, source_audio and speaker ID per gallery item.");
        }
        items.push_back(*candidate);
        storage.push_back(numbers(candidates[i].to_array()));
        envelopes.emplace_back(storage.back());
    }
    std::vector<detail::SpeechQuery> queries;
    for (const auto& trial : trials) {
        const auto first = trial["begin"].to_integer();
        if (trial.to_object().size() != 2 || !trial["begin"].is_integer() || first < test.begin || first >= test.end() || !id(trial["utterance"])) {
            return invalid_data("Provide a held-out sample begin and target utterance ID for every retrieval query.");
        }
        queries.push_back({static_cast<std::size_t>(first - test.begin), static_cast<std::uint32_t>(trial["utterance"].to_integer())});
    }
    const auto scores = detail::retrieve_speech(decoded, *training, items, envelopes, queries, static_cast<std::size_t>(k));
    if (!scores) {
        return invalid_data(scores.error().what());
    }
    JSONArray ranks;
    JSONArray correlations;
    JSONArray winners;
    for (const auto& trial : scores->trials) {
        ranks.append(trial.rank);
        correlations.append(trial.targetCorrelation);
        winners.append(trial.winner ? JSONValue(items[*trial.winner].utterance) : JSONValue(nullptr));
    }
    if (!transcripts.is_undefined()) {
        const auto comparisons = evaluate_transcripts(transcripts, *scores, gallery.size());
        if (!comparisons) {
            return std::unexpected(comparisons.error());
        }
        result.insert("transcript_errors", *comparisons);
    }
    const auto group = [](const detail::SpeechRetrieval::Group& values) -> JSONValue {
        if (!values.trials) {
            return nullptr;
        }
        const auto n = static_cast<double>(values.trials);
        return JSONObject{{"trials", values.trials}, {"top1", static_cast<double>(values.top1) / n}, {"topK", static_cast<double>(values.topK) / n}};
    };
    const auto pool = static_cast<double>(gallery.size());
    const bool sameListener = input["training_listener"].to_integer() == input["test_listener"].to_integer();
    result.insert("retrieval", JSONObject{{"manifest", input}, {"candidate_count", gallery.size()}, {"window_samples", length}, {"same_listener", sameListener}, {"retrieved_utterances", winners}, {"ranks", ranks}, {"target_correlations", correlations}, {"chance_top1", 1.0 / pool}, {"chance_topK", static_cast<double>(k) / pool}, {"within_speaker", group(scores->speakers[0])}, {"cross_speaker", group(scores->speakers[1])}});
    result.insert("summary", std::format("Top-{} hits {}/{} across {} candidates", k, scores->speakers[0].topK + scores->speakers[1].topK, queries.size(), gallery.size()));
    return result;
}

CommandOutcome decode_speech(const JSONObject& input, const JSONObject& params, const viz::JobContext& job)
{
    const auto& training = input["training"];
    const auto& heldOut = input["held_out"];
    const auto unit = input["unit"].to_string();
    const bool retrieval = input.contains("retrieval");
    const auto fields = 5u + input.contains("attention") + input.contains("audio_clock") + retrieval + (retrieval && input.contains("transcripts"));
    if (retrieval && input.contains("attention")) {
        return invalid_data("Select either a retrieval gallery or attention intervals in one envelope job.");
    }
    if (input.size() != fields || input["schema"].to_string() != "mne-analyze/speech-envelope-1" || (unit != "V" && unit != "T" && unit != "T/m") ||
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
    if (test->begin < train->end() || !valid_samples(target, train->data.extent(1))) {
        return invalid_data("Use strictly separate chronological blocks and one aligned training envelope.");
    }
    if (!retrieval && (candidates.size() != 2 || !valid_samples(candidates[0].to_array(), test->data.extent(1)) || !valid_samples(candidates[1].to_array(), test->data.extent(1)))) {
        return invalid_data("Supply two aligned test candidate envelopes.");
    }
    const double rate = input["sfreq"].to_double();
    JSONObject clocks;
    if (input.contains("audio_clock")) {
        const auto& clock = input["audio_clock"];
        if (clock.to_object().size() != 2) {
            return invalid_data("Include both training and held_out anchors in audio_clock.");
        }
        for (const auto& [name, block] : {std::pair{"training", &*train}, std::pair{"held_out", &*test}}) {
            const auto checked = verify_audio_clock(clock[name], *block, rate, name);
            if (!checked) {
                return std::unexpected(checked.error());
            }
            clocks.insert(name, *checked);
        }
    }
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
    const auto begin = test->begin + static_cast<std::int64_t>(decoded->firstSample);
    const auto end = begin + static_cast<std::int64_t>(decoded->envelope.size());
    JSONArray envelope;
    for (double sample : decoded->envelope.view()) {
        envelope.append(sample);
    }
    JSONObject result{{"training_end", train->end()},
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
                      {"envelope", envelope}};
    if (input.contains("audio_clock")) {
        result.insert("audio_clock", clocks);
    }
    if (retrieval) {
        return rank_speech(input["retrieval"], candidates, *decoded, *test, std::move(result), input["transcripts"]);
    }
    const auto firstCandidate = numbers(candidates[0].to_array());
    const auto secondCandidate = numbers(candidates[1].to_array());
    if (input.contains("attention")) {
        return score_attention(input["attention"], *decoded, firstCandidate, secondCandidate, *test, rate, std::move(result));
    }
    const auto a = decoded->correlation(firstCandidate);
    const auto b = decoded->correlation(secondCandidate);
    if (!a || !b) {
        return invalid_data("Correlation needs at least two valid samples and nonconstant envelopes.");
    }
    const bool tied = std::abs(*a - *b) < 1e-12;
    result.insert("summary", std::format("{} · r(A) {:.3f}, r(B) {:.3f}", tied ? "Tie" : (*a > *b ? "A" : "B"), *a, *b));
    result.insert("correlations", JSONArray{*a, *b});
    result.insert("candidate", tied ? JSONValue(nullptr) : JSONValue(*a > *b ? "A" : "B"));
    return result;
}
} // namespace

void AnalyzeCommands::register_decoding_commands()
{
    enum class Task
    {
        Ssvep,
        Speech,
        Retrieval
    };
    const auto integer = [](const char* title, int minimum, int maximum) {
        return JSONObject{{"type", "integer"}, {"title", title}, {"minimum", minimum}, {"maximum", maximum}};
    };
    for (const auto task : {Task::Ssvep, Task::Speech, Task::Retrieval}) {
        CommandEntry entry;
        entry.group = "Decoding";
        const auto file = analyze_file_property(task == Task::Retrieval ? "Retrieval JSON" : "Aligned JSON", task == Task::Retrieval ? "Local EEG trials with fixed image features or supplied scores, at most 16 MiB." : "Local aligned sensor data, at most 16 MiB.").without({"default"});
        if (task == Task::Retrieval) {
            entry.id = "analyze.decode.image_retrieval";
            entry.label = "Evaluate image retrieval";
            entry.description = "Fit an EEG ridge decoder or rank supplied scores for held-out images. Higher scores win. Exact ties favour the smaller image ID.";
            entry.params = analyze_object_schema(JSONObject{{"file", file}, {"k", integer("Top k", 1, maxImageIds)}}, {"file", "k"});
            entry.examples = {JSONObject{{"file", "image-retrieval.json"}, {"k", 5}}};
            entry.result = analyze_result_schema("{job, label}; result: training_ids, test_ids, candidate_ids, candidate_count, k, one-based ranks, median_rank, top1, topK, chance_top1 and chance_topK as fractions. EEG jobs add participant, split, shared_concepts, target_cosines and averaged metrics.");
        } else if (task == Task::Speech) {
            entry.id = "analyze.decode.speech_envelope";
            entry.label = "Reconstruct speech envelope";
            entry.description = "Offline backward ridge model on separate training and held-out sensor blocks. Compare against two aligned envelopes. Positive lags use future samples.";
            entry.result = analyze_result_schema("{job, label}; result: reconstructed envelope, original [begin, end), lookahead_s, correlations and candidate A, B or null. Optional audio_clock checks alignment and drift. Optional attention intervals replace the global choice with balanced accuracy, counts and control correlations by duration. Alternatively retrieval ranks candidate utterances by envelope correlation, separating seen and unseen speakers.");
            entry.params = analyze_object_schema(JSONObject{{"file", file}, {"first_lag", integer("First lag", -16383, 16383)}, {"last_lag", integer("Last lag", -16383, 16383)}, {"warmup", integer("Warmup", 0, 16383)}, {"ridge", JSONObject{{"type", "number"}, {"title", "Ridge penalty"}, {"description", "Positive penalty in squared sensor units."}, {"exclusiveMinimum", 0}}}},
                                                 {"file", "first_lag", "last_lag", "ridge"});
            entry.examples = {JSONObject{{"file", "speech.json"}, {"first_lag", -1}, {"last_lag", 1}, {"warmup", 2}, {"ridge", 2.0}}};
        } else {
            entry.id = "analyze.decode.ssvep";
            entry.label = "Score SSVEP frequencies";
            entry.description = "Offline harmonic CCA on one EEG window. Optional filter_bank adds zero-phase subband scores and a weighted RMS decision. Abstains below threshold or on a tie. No presentation.";
            entry.result = analyze_result_schema("{job, label}; result: original [begin, end), rank, raw correlations and frequency_hz or null. Optional filter_bank: bands, scores, frequency_hz or null and causal=false.");
            auto harmonics = integer("Harmonics", 1, 8);
            harmonics.insert("default", 1);
            const JSONObject bank{{"type", "array"}, {"title", "Bank (Hz)"}, {"description", "Optional increasing low edges and one shared upper cutoff, e.g. 6, 14, 25. Adds offline filter-bank CCA alongside raw CCA."}, {"items", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}}}, {"maxItems", 9}};
            entry.params = analyze_object_schema(JSONObject{{"file", file}, {"frequencies", JSONObject{{"type", "array"}, {"title", "Frequencies (Hz)"}, {"items", JSONObject{{"type", "number"}, {"exclusiveMinimum", 0}}}, {"minItems", 1}, {"maxItems", 64}}}, {"filter_bank", bank}, {"harmonics", harmonics}, {"threshold", JSONObject{{"type", "number"}, {"title", "Threshold"}, {"description", "Minimum correlation, chosen independently of the test window."}, {"exclusiveMinimum", 0}, {"maximum", 1}}}},
                                                 {"file", "frequencies", "threshold"});
            entry.examples = {JSONObject{{"file", "ssvep.json"}, {"frequencies", JSONArray{8, 12}}, {"harmonics", 1}, {"threshold", 0.8}}};
        }
        entry.effects = EffectConfigure;
        const auto label = entry.label;
        add_job(std::move(entry), [task, label](const JSONObject& params) -> std::expected<viz::JobPlan, CommandError> {
            const auto path = path_from_utf8(params["file"].to_string());
            std::error_code error;
            if (!std::filesystem::is_regular_file(path, error)) {
                if (task == Task::Retrieval) {
                    return std::unexpected(CommandError{"not_found", "Image retrieval file not found.", "Choose local JSON with EEG and image features or image IDs with aligned scores."});
                }
                return std::unexpected(CommandError{"not_found", "Aligned recording not found.", "Choose a local JSON file containing the named sensor rows and sample indices."});
            }
            viz::JobPlan plan;
            plan.label = label;
            plan.work = [task, path, params](const viz::JobContext& job) -> CommandOutcome {
                const auto document = read_analyze_json(path, 16 * 1024 * 1024);
                if (!document) {
                    return std::unexpected(document.error());
                }
                if (job.cancelled()) {
                    return std::unexpected(CommandError{"cancelled", "Cancelled", {}});
                }
                const auto& input = document->object();
                if (task == Task::Retrieval) {
                    return evaluate_retrieval(input, params, job);
                }
                const bool speech = task == Task::Speech;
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
                return speech ? decode_speech(input, params, job) : decode_ssvep(input, params, job);
            };
            return plan;
        });
    }
}
