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

#include <array>
#include <cstddef>
#include <cstdint>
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

    std::array<Group, 2> speakers;
    std::vector<std::size_t> ranks;
    std::vector<double> targetCorrelations;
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
    result.ranks.reserve(queries.size());
    result.targetCorrelations.reserve(queries.size());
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
        std::size_t rank = 0;
        for (double score : scores) {
            rank += score >= truth - 1e-12;
        }
        result.ranks.push_back(rank);
        result.targetCorrelations.push_back(truth);
        auto& group = result.speakers[gallery[target->second].speaker != training.speaker ? 1 : 0];
        ++group.trials;
        group.top1 += rank == 1;
        group.topK += rank <= k;
    }
    return result;
}
} // namespace mne::detail

#endif // ML_DECODING_SPEECH_RETRIEVAL_P_H
