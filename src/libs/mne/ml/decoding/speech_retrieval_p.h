//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     speech_retrieval_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Classical speech retrieval from held-out ridge envelope reconstructions.
 */

#ifndef ML_DECODING_SPEECH_RETRIEVAL_P_H
#define ML_DECODING_SPEECH_RETRIEVAL_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "speech_envelope_p.h"
#include <mne/base/error.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace mne::detail
{
/** Stable identities across calibration and evaluation. Multiple utterances can share a source recording. @since 3.0.0 */
struct SpeechItem
{
    std::uint32_t utterance;
    std::uint32_t sourceAudio;
    std::uint32_t speaker;
};

/** One held-out sensor interval starting at a block-relative sample offset. @since 3.0.0 */
struct SpeechQuery
{
    std::size_t begin;
    std::uint32_t utterance;
};

/** Retrieval counts for a fixed gallery. Index 0 denotes the training speaker, index 1 unseen speakers. @since 3.0.0 */
struct SpeechRetrieval
{
    struct Group
    {
        std::size_t trials = 0;
        std::size_t top1 = 0;
        std::size_t topK = 0;
    };

    /** Gallery indices, one-based target rank and similarity for one held-out observation. @since 3.0.0 */
    struct Trial
    {
        std::size_t target;
        std::optional<std::size_t> winner;
        std::size_t rank;
        double targetCorrelation;
        bool crossSpeaker;
    };

    std::array<Group, 2> speakers;
    std::vector<Trial> trials;
};

/**
 * Rank each reconstructed sensor interval against the same candidate envelopes. One calibration
 * utterance and one listener per block. Keep different listener pairings in separate evaluations.
 * Query labels are used for scoring only. Ties within 1e-12 take the worst tied rank, so duplicated
 * waveforms cannot win by gallery order or ID. Reject undefined comparisons instead of shrinking
 * the pool or skipping difficult trials.
 * @since 3.0.0
 */
[[nodiscard]] inline Expected<SpeechRetrieval> retrieve_speech(const SpeechEnvelopeDecoder::Prediction& prediction, SpeechItem training,
                                                               std::span<const SpeechItem> gallery, std::span<const std::span<const double>> envelopes,
                                                               std::span<const SpeechQuery> queries, std::size_t k)
{
    if (queries.empty() || gallery.size() < 2 || envelopes.size() != gallery.size() || k == 0 || k > gallery.size()) {
        return fail(ErrorCode::InvalidArgument, "Speech retrieval needs queries, at least two labelled candidates and k from 1 through the pool size");
    }
    const auto length = envelopes.front().size();
    std::unordered_map<std::uint32_t, std::size_t> rows;
    for (std::size_t i = 0; i < gallery.size(); ++i) {
        const auto& item = gallery[i];
        if (item.utterance == training.utterance || item.sourceAudio == training.sourceAudio) {
            return fail(ErrorCode::InvalidArgument, "Candidate {} shares an utterance or source recording with training", item.utterance);
        }
        if (!rows.emplace(item.utterance, i).second || envelopes[i].size() != length || length < 3) {
            return fail(ErrorCode::InvalidArgument, "Use unique utterance IDs and equal candidate durations of at least three samples");
        }
    }

    SpeechRetrieval result;
    result.trials.reserve(queries.size());
    std::vector<double> scores(gallery.size());
    std::size_t previousEnd = 0;
    for (const auto& query : queries) {
        const auto target = rows.find(query.utterance);
        if (target == rows.end()) {
            return fail(ErrorCode::InvalidArgument, "Missing candidate for held-out utterance {}", query.utterance);
        }
        if (query.begin < previousEnd || query.begin > prediction.blockSamples || length > prediction.blockSamples - query.begin) {
            return fail(ErrorCode::InvalidArgument, "Use ordered, disjoint queries within the held-out block, including all lag context");
        }
        previousEnd = query.begin + length;
        for (std::size_t i = 0; i < gallery.size(); ++i) {
            const auto r = prediction.windowCorrelation(query.begin, envelopes[i]);
            if (!r) {
                return fail(ErrorCode::InvalidArgument, "Undefined correlation at offset {} for candidate {}. Check for flat signals and at least three valid samples after trimming", query.begin, gallery[i].utterance);
            }
            scores[i] = *r;
        }
        const auto truth = scores[target->second];
        const auto best = std::ranges::max(scores);
        std::size_t rank = 0;
        std::optional<std::size_t> winner;
        bool tied = false;
        for (std::size_t i = 0; i < scores.size(); ++i) {
            rank += scores[i] >= truth - 1e-12;
            if (scores[i] >= best - 1e-12) {
                tied = winner.has_value();
                winner = i;
            }
        }
        const bool crossSpeaker = gallery[target->second].speaker != training.speaker;
        result.trials.push_back({target->second, tied ? std::nullopt : winner, rank, truth, crossSpeaker});
        auto& group = result.speakers[crossSpeaker ? 1 : 0];
        ++group.trials;
        group.top1 += rank == 1;
        group.topK += rank <= k;
    }
    return result;
}

/** Ordered token IDs using the same fixed vocabulary across references and predictions. @since 3.0.0 */
struct SpeechTranscript
{
    std::vector<std::uint32_t> phonemes;
    std::vector<std::uint32_t> words;
};

/** Edit counts and reference lengths, summed over utterances before division. @since 3.0.0 */
struct SpeechErrors
{
    std::size_t phonemeEdits = 0;
    std::size_t phonemes = 0;
    std::size_t wordEdits = 0;
    std::size_t words = 0;
};

/** Unit-cost Levenshtein distance. A missing prediction counts every reference token as deleted. @since 3.0.0 */
[[nodiscard]] inline std::size_t speech_edits(std::span<const std::uint32_t> reference, std::span<const std::uint32_t> hypothesis)
{
    std::vector<std::size_t> row(hypothesis.size() + 1);
    std::iota(row.begin(), row.end(), std::size_t{0});
    for (const auto token : reference) {
        auto diagonal = row[0];
        ++row[0];
        for (std::size_t j = 1; j < row.size(); ++j) {
            const auto above = row[j];
            row[j] = std::min({above + 1, row[j - 1] + 1, diagonal + (token != hypothesis[j - 1])});
            diagonal = above;
        }
    }
    return row.back();
}

/**
 * Compare either the retrieved gallery transcripts or externally supplied hypotheses on the exact
 * same queries. An ambiguous winner emits no tokens. Never concatenate across utterance boundaries.
 * Returns separate within-speaker and cross-speaker counts. The optional work limit bounds the
 * total dynamic programming cells for untrusted jobs.
 * @since 3.0.0
 */
[[nodiscard]] inline Expected<std::array<SpeechErrors, 2>> score_speech_tokens(const SpeechRetrieval& retrieval, std::span<const SpeechTranscript> gallery,
                                                                               std::span<const SpeechTranscript> hypotheses, std::size_t maxCells)
{
    if (retrieval.trials.empty() || (!hypotheses.empty() && hypotheses.size() != retrieval.trials.size())) {
        return fail(ErrorCode::InvalidArgument, "Provide one hypothesis per speech query");
    }
    const SpeechTranscript silence;
    std::array<SpeechErrors, 2> result{};
    for (std::size_t i = 0; i < retrieval.trials.size(); ++i) {
        const auto& trial = retrieval.trials[i];
        if (trial.target >= gallery.size() || (trial.winner && *trial.winner >= gallery.size())) {
            return fail(ErrorCode::InvalidArgument, "Missing speech gallery transcript");
        }
        const auto& reference = gallery[trial.target];
        const auto& retrieved = trial.winner ? gallery[*trial.winner] : silence;
        const auto& prediction = hypotheses.empty() ? retrieved : hypotheses[i];
        if (reference.phonemes.empty() || reference.words.empty()) {
            return fail(ErrorCode::InvalidArgument, "Reference transcripts require phonemes and words");
        }
        const auto consume = [&](std::size_t rows, std::size_t columns) {
            if (columns > maxCells / rows) {
                return false;
            }
            maxCells -= rows * columns;
            return true;
        };
        if (!consume(reference.phonemes.size(), prediction.phonemes.size()) || !consume(reference.words.size(), prediction.words.size())) {
            return fail(ErrorCode::InvalidArgument, "Token alignment exceeds the work limit. Split the experiment into smaller jobs");
        }
        auto& counts = result[trial.crossSpeaker ? 1 : 0];
        counts.phonemeEdits += speech_edits(reference.phonemes, prediction.phonemes);
        counts.phonemes += reference.phonemes.size();
        counts.wordEdits += speech_edits(reference.words, prediction.words);
        counts.words += reference.words.size();
    }
    return result;
}
} // namespace mne::detail

#endif // ML_DECODING_SPEECH_RETRIEVAL_P_H
