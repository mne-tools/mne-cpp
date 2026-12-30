//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     image_retrieval_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline image-disjoint retrieval metrics for supplied similarity scores.
 */

#ifndef ML_DECODING_IMAGE_RETRIEVAL_P_H
#define ML_DECODING_IMAGE_RETRIEVAL_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/error.h>
#include <mne/math/math_global.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace mne::detail
{
/** Trial-weighted retrieval accuracy and uniform random ranking baselines, all as fractions. @since 3.0.0 */
struct ImageRetrievalResult
{
    std::size_t candidateCount = 0;
    std::size_t k = 0;
    std::vector<std::size_t> ranks; /**< One-based target ranks in test trial order. */
    double medianRank = 0.0;
    double top1 = 0.0;
    double topK = 0.0;
    double chanceTop1 = 0.0;
    double chanceTopK = 0.0;
};

/**
 * Evaluate supplied scores only: no model fitting, neural decoding or evidence of human performance.
 * Use the same image IDs across splits (not trial numbers or concept labels). Every repetition counts
 * as a separate query, without trial averaging. Higher scores win; exact ties favour the smaller image
 * ID regardless of candidate order. This checks image disjointness, not concept disjointness.
 *
 * @param[in] training   Nonempty list of image IDs used for training, possibly repeated.
 * @param[in] test       Nonempty list of held-out target IDs in trial order, possibly repeated.
 * @param[in] candidates At least two unique non-training IDs, including every test target.
 * @param[in] scores     Finite candidate-by-test-trial matrix, one row per candidate in the given order.
 * @param[in] k          Retrieval cutoff from 1 through the candidate count.
 * @return Trial ranks and summary, or InvalidArgument for an invalid split, gallery, score matrix or cutoff.
 * @since 3.0.0
 */
[[nodiscard]] inline Expected<ImageRetrievalResult> evaluate_image_retrieval(std::span<const std::uint32_t> training, std::span<const std::uint32_t> test,
                                                                             std::span<const std::uint32_t> candidates, MatrixView<const double> scores, std::size_t k)
{
    if (training.empty() || test.empty()) {
        return fail(ErrorCode::InvalidArgument, "Image retrieval requires both training and held-out image IDs");
    }
    if (candidates.size() < 2 || k == 0 || k > candidates.size()) {
        return fail(ErrorCode::InvalidArgument, "Image retrieval requires at least two candidates and 1 <= k <= candidate count");
    }
    if (scores.extent(0) != candidates.size() || scores.extent(1) != test.size()) {
        return fail(ErrorCode::InvalidArgument, "Expected {} candidate rows by {} test trials", candidates.size(), test.size());
    }

    std::unordered_map<std::uint32_t, std::size_t> rows;
    for (std::size_t i = 0; i < candidates.size(); ++i) {
        if (!rows.emplace(candidates[i], i).second) {
            return fail(ErrorCode::InvalidArgument, "Duplicate candidate image {}", candidates[i]);
        }
    }
    for (const auto image : training) {
        if (rows.contains(image)) {
            return fail(ErrorCode::InvalidArgument, "Held-out candidate image {} also occurs in training", image);
        }
    }

    ImageRetrievalResult result;
    result.candidateCount = candidates.size();
    result.k = k;
    result.ranks.reserve(test.size());
    std::size_t hits1 = 0, hitsK = 0;
    for (std::size_t t = 0; t < test.size(); ++t) {
        const auto target = rows.find(test[t]);
        if (target == rows.end()) {
            return fail(ErrorCode::InvalidArgument, "Missing candidate for test image {}", test[t]);
        }
        const double truth = scores[target->second, t];
        std::size_t rank = 1;
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            const double score = scores[i, t];
            if (!std::isfinite(score)) {
                return fail(ErrorCode::InvalidArgument, "Nonfinite score for image {} at test trial {}", candidates[i], t);
            }
            if (score > truth || (score == truth && candidates[i] < test[t])) {
                ++rank;
            }
        }
        result.ranks.push_back(rank);
        hits1 += rank == 1;
        hitsK += rank <= k;
    }

    auto sorted = result.ranks;
    std::ranges::sort(sorted);
    result.medianRank = (static_cast<double>(sorted[(test.size() - 1) / 2]) + static_cast<double>(sorted[test.size() / 2])) / 2.0;
    result.top1 = static_cast<double>(hits1) / static_cast<double>(test.size());
    result.topK = static_cast<double>(hitsK) / static_cast<double>(test.size());
    result.chanceTop1 = 1.0 / static_cast<double>(candidates.size());
    result.chanceTopK = static_cast<double>(k) / static_cast<double>(candidates.size());
    return result;
}
} // namespace mne::detail

#endif // ML_DECODING_IMAGE_RETRIEVAL_P_H
