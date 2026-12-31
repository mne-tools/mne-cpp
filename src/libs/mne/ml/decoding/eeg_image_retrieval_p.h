//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eeg_image_retrieval_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline ridge retrieval of unseen images from single-participant EEG trials.
 */

#ifndef ML_DECODING_EEG_IMAGE_RETRIEVAL_P_H
#define ML_DECODING_EEG_IMAGE_RETRIEVAL_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "image_retrieval_p.h"
#include <mne/base/error.h>
#include <mne/math/linalg_kernels.h>
#include <mne/math/matrix.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace mne::detail
{
/** Stable identities across all presentations and conditions. @since 3.0.0 */
struct ImageIdentity
{
    std::uint32_t image;
    std::uint32_t conceptId;
};

/** One EEG epoch starting on the original sensor sample clock. @since 3.0.0 */
struct ImageTrial
{
    std::int64_t begin;
    std::uint32_t image;
    bool heldOut;
};

/** Trial-weighted and image-weighted metrics over the same fixed gallery. @since 3.0.0 */
struct EEGImageRetrieval
{
    std::vector<std::uint32_t> training;
    std::vector<std::uint32_t> test;
    std::vector<std::uint32_t> candidates;
    std::vector<std::uint32_t> averagedImages;
    std::vector<std::size_t> repetitions;
    std::vector<double> targetCosines;
    std::size_t sharedConcepts = 0;
    ImageRetrievalResult single;
    ImageRetrievalResult averaged;
};

/**
 * Fit a single-participant backward ridge model. Each column of eeg is one channel-by-time
 * epoch flattened in identical order. Each column of features is one fixed image descriptor.
 * The gallery contains every non-training image in manifest order, including distractors.
 * Scale EEG coordinates on training trials only. Predict unit image vectors with an unpenalized
 * intercept. Rank by cosine, averaging raw predictions before normalization for repeated images.
 * Set conceptDisjoint to reject every shared concept, including those of gallery distractors.
 * @since 3.0.0
 */
[[nodiscard]] inline Expected<EEGImageRetrieval> retrieve_eeg_images(std::span<const ImageIdentity> images, MatrixView<const double> features,
                                                                     std::span<const ImageTrial> trials, MatrixView<const double> eeg, std::size_t samples,
                                                                     bool conceptDisjoint, double ridge, std::size_t k)
{
    if (!samples || !std::in_range<std::int64_t>(samples) || !eeg.extent(0) || eeg.extent(0) % samples || trials.size() != eeg.extent(1) ||
        features.extent(0) < 2 || images.size() != features.extent(1) || !(ridge > 0.0 && std::isfinite(ridge))) {
        return fail(ErrorCode::InvalidArgument, "Check the EEG epoch and image descriptor shapes and a positive finite ridge penalty");
    }
    const auto dimensions = features.extent(0);
    std::unordered_map<std::uint32_t, std::size_t> columns;
    Matrix<double> normalized(dimensions, images.size());
    for (std::size_t i = 0; i < images.size(); ++i) {
        if (!columns.emplace(images[i].image, i).second) {
            return fail(ErrorCode::InvalidArgument, "Duplicate image ID {}", images[i].image);
        }
        double norm = 0;
        for (std::size_t j = 0; j < dimensions; ++j) {
            norm = std::hypot(norm, features[j, i]);
        }
        if (!(norm > 0.0 && std::isfinite(norm))) {
            return fail(ErrorCode::InvalidArgument, "Image {} needs a nonzero finite descriptor", images[i].image);
        }
        for (std::size_t j = 0; j < dimensions; ++j) {
            normalized[j, i] = features[j, i] / norm;
        }
    }

    EEGImageRetrieval result;
    std::unordered_set<std::uint32_t> trainingImages, trainingConcepts, overlap;
    std::vector<std::size_t> train, test;
    std::int64_t end = 0;
    for (std::size_t i = 0; i < trials.size(); ++i) {
        const auto& trial = trials[i];
        if (!columns.contains(trial.image) || trial.begin < end || trial.begin > std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(samples)) {
            return fail(ErrorCode::InvalidArgument, "EEG trials need known images and ordered, non-overlapping sample intervals");
        }
        end = trial.begin + static_cast<std::int64_t>(samples);
        if (trial.heldOut) {
            test.push_back(i);
            result.test.push_back(trial.image);
        } else {
            train.push_back(i);
            result.training.push_back(trial.image);
            trainingImages.insert(trial.image);
            trainingConcepts.insert(images[columns.at(trial.image)].conceptId);
        }
    }
    if (trainingImages.size() < 2 || test.empty()) {
        return fail(ErrorCode::InvalidArgument, "Provide at least two distinct training images and held-out EEG trials");
    }
    std::unordered_map<std::uint32_t, std::size_t> rows;
    for (const auto& item : images) {
        if (!trainingImages.contains(item.image)) {
            if (trainingConcepts.contains(item.conceptId)) {
                overlap.insert(item.conceptId);
            }
            rows.emplace(item.image, result.candidates.size());
            result.candidates.push_back(item.image);
        }
    }
    result.sharedConcepts = overlap.size();
    if (conceptDisjoint && !overlap.empty()) {
        return fail(ErrorCode::InvalidArgument, "The concept-disjoint gallery shares {} concepts with training", overlap.size());
    }
    if (rows.size() < 2 || !k || k > rows.size()) {
        return fail(ErrorCode::InvalidArgument, "Use at least two gallery images and k between one and the gallery size");
    }
    std::unordered_map<std::uint32_t, std::size_t> groups;
    for (const auto image : result.test) {
        if (!rows.contains(image)) {
            return fail(ErrorCode::InvalidArgument, "Keep all presentations of image {} in one split", image);
        }
        if (groups.emplace(image, groups.size()).second) {
            result.averagedImages.push_back(image);
            result.repetitions.push_back(0);
        }
        ++result.repetitions[groups.at(image)];
    }

    const auto predictors = eeg.extent(0);
    Matrix<double> x(train.size(), predictors), z(test.size(), predictors);
    bool varying = false;
    for (std::size_t j = 0; j < predictors; ++j) {
        const double anchor = eeg[j, train.front()];
        double mean = 0;
        for (const auto t : train) {
            mean += eeg[j, t] - anchor;
        }
        mean /= static_cast<double>(train.size());
        double norm = 0;
        for (const auto t : train) {
            norm = std::hypot(norm, (eeg[j, t] - anchor) - mean);
        }
        const auto sd = norm / std::sqrt(static_cast<double>(train.size()));
        if (!std::isfinite(sd)) {
            return fail(ErrorCode::InvalidArgument, "Check training samples for nonfinite values");
        }
        varying |= sd > 0;
        for (std::size_t i = 0; i < train.size(); ++i) {
            x[i, j] = sd > 0 ? ((eeg[j, train[i]] - anchor) - mean) / sd : 0.0;
        }
        for (std::size_t i = 0; i < test.size(); ++i) {
            const double value = eeg[j, test[i]];
            z[i, j] = sd > 0 ? ((value - anchor) - mean) / sd : 0.0;
            if (!std::isfinite(value) || !std::isfinite(z[i, j])) {
                return fail(ErrorCode::InvalidArgument, "Check held-out samples for nonfinite values");
            }
        }
    }
    if (!varying) {
        return fail(ErrorCode::InvalidArgument, "All training EEG coordinates are constant");
    }

    Matrix<double> y(train.size(), dimensions);
    Vector<double> intercept(dimensions);
    for (std::size_t j = 0; j < dimensions; ++j) {
        double mean = 0;
        for (const auto id : result.training) {
            mean += normalized[j, columns.at(id)];
        }
        intercept[j] = mean / static_cast<double>(train.size());
        for (std::size_t i = 0; i < train.size(); ++i) {
            y[i, j] = normalized[j, columns.at(result.training[i])] - intercept[j];
        }
    }
    const auto components = std::min(train.size(), predictors);
    Matrix<double> u(train.size(), components), vt(components, predictors);
    Vector<double> singular(components);
    if (!linalg::svd(x.view(), u.view(), singular.view(), vt.view())) {
        return fail(ErrorCode::InvalidArgument, "Could not factor the training EEG");
    }
    auto projected = u.T() * y;
    for (std::size_t i = 0; i < components; ++i) {
        const double scale = std::hypot(singular[i], std::sqrt(ridge));
        for (std::size_t j = 0; j < dimensions; ++j) {
            projected[i, j] *= (singular[i] / scale) / scale;
        }
    }
    auto predictions = z * (vt.T() * projected);
    Matrix<double> averages(groups.size(), dimensions);
    std::fill_n(averages.data_handle(), groups.size() * dimensions, 0.0);
    for (std::size_t i = 0; i < test.size(); ++i) {
        const auto group = groups.at(result.test[i]);
        for (std::size_t j = 0; j < dimensions; ++j) {
            predictions[i, j] += intercept[j];
            averages[group, j] += predictions[i, j] / static_cast<double>(result.repetitions[group]);
        }
    }
    Matrix<double> gallery(rows.size(), dimensions);
    for (std::size_t c = 0; c < result.candidates.size(); ++c) {
        const auto col = columns.at(result.candidates[c]);
        for (std::size_t j = 0; j < dimensions; ++j) {
            gallery[c, j] = normalized[j, col];
        }
    }
    const auto evaluate = [&](Matrix<double>& queries, std::span<const std::uint32_t> ids, bool single) -> Expected<ImageRetrievalResult> {
        for (std::size_t i = 0; i < ids.size(); ++i) {
            double norm = 0;
            for (std::size_t j = 0; j < dimensions; ++j) {
                norm = std::hypot(norm, queries[i, j]);
            }
            if (!(norm > 0.0 && std::isfinite(norm))) {
                return fail(ErrorCode::InvalidArgument, "Undefined cosine for image {}. Check the EEG signal and descriptor variation", ids[i]);
            }
            for (std::size_t j = 0; j < dimensions; ++j) {
                queries[i, j] /= norm;
            }
        }
        const auto scores = gallery * queries.T();
        if (single) {
            for (std::size_t i = 0; i < ids.size(); ++i) {
                result.targetCosines.push_back(std::clamp(scores[rows.at(ids[i]), i], -1.0, 1.0));
            }
        }
        return evaluate_image_retrieval(result.training, ids, result.candidates, scores.view(), k);
    };
    auto single = evaluate(predictions, result.test, true);
    if (!single) {
        return std::unexpected(single.error());
    }
    auto averaged = evaluate(averages, result.averagedImages, false);
    if (!averaged) {
        return std::unexpected(averaged.error());
    }
    result.single = std::move(*single);
    result.averaged = std::move(*averaged);
    return result;
}
} // namespace mne::detail

#endif // ML_DECODING_EEG_IMAGE_RETRIEVAL_P_H
