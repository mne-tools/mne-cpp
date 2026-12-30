//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     ssvep_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Offline canonical correlations for one SSVEP analysis window.
 */

#ifndef ML_DECODING_SSVEP_P_H
#define ML_DECODING_SSVEP_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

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
#include <numbers>
#include <optional>
#include <span>
#include <vector>

namespace mne::detail
{
/** One decision with exact half-open support [begin, end) on the original sample clock. @since 3.0.0 */
struct SSVEPDecision
{
    std::int64_t begin = 0;
    std::int64_t end = 0;
    double sfreq = 0.0;                   /**< Original sampling rate in Hz. */
    std::size_t rank = 0;                 /**< Numerical rank after centring each channel. */
    std::vector<double> scores;           /**< Largest canonical correlations in candidate order, not probabilities. */
    std::optional<std::size_t> predicted; /**< Candidate index, absent for no control or an ambiguous maximum. */
};

/** Require a unique maximum above the fixed decision threshold, including for combined bands. @since 3.0.0 */
[[nodiscard]] inline std::optional<std::size_t> ssvep_choice(std::span<const double> scores, double threshold, std::size_t samples)
{
    const auto best = std::ranges::max_element(scores);
    const double tolerance = std::numeric_limits<double>::epsilon() * static_cast<double>(samples);
    if (best == scores.end() || *best < threshold || std::ranges::count_if(scores, [best, tolerance](double score) { return *best - score <= tolerance; }) != 1) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(best - scores.begin());
}

/** Orthonormal temporal basis of the centred rows, using the usual dimension-scaled SVD cutoff. @since 3.0.0 */
[[nodiscard]] inline std::optional<Matrix<double>> ssvep_basis(MatrixView<const double> rows)
{
    const auto samples = rows.extent(1);
    const auto channels = rows.extent(0);
    Matrix<double> centered(samples, channels);
    for (std::size_t c = 0; c < channels; ++c) {
        // Subtract an anchor first so even a non-binary constant offset leaves exactly zero variance.
        double sum = 0.0;
        for (std::size_t t = 0; t < samples; ++t) {
            centered[t, c] = rows[c, t] - rows[c, 0];
            sum += centered[t, c];
        }
        const double mean = sum / static_cast<double>(samples);
        for (std::size_t t = 0; t < samples; ++t) {
            centered[t, c] -= mean;
        }
    }
    const auto k = std::min(samples, channels);
    Matrix<double> u(samples, k), vt(k, channels);
    Vector<double> s(k);
    if (!linalg::svd(centered, u.view(), s.view(), vt.view())) {
        return std::nullopt;
    }
    const double cutoff = std::numeric_limits<double>::epsilon() * static_cast<double>(std::max(samples, channels)) * s[0];
    std::size_t rank = 0;
    while (rank < k && s[rank] > cutoff) {
        ++rank;
    }
    if (rank == k) {
        return u;
    }
    if (rank == 0) {
        return Matrix<double>(samples, 0);
    }
    Matrix<double> basis(samples, rank);
    std::copy_n(u.data_handle(), basis.size(), basis.data_handle());
    return basis;
}

/**
 * Score one contiguous offline window by CCA against paired sine and cosine references. The caller selects
 * the latency-adjusted window and fixes the threshold independently of the test data. A flat window yields
 * zero scores. Abstain below threshold or on a numerical tie (e.g. candidates sharing a harmonic).
 *
 * @param[in] data          Finite channels by samples, at most 128 by 16384.
 * @param[in] firstSample   Nonnegative original sample index of column zero.
 * @param[in] sfreq         Original sampling rate in Hz.
 * @param[in] frequencies   1–64 distinct positive fundamentals in Hz, all harmonics strictly below Nyquist.
 * @param[in] harmonics     Number of harmonics including the fundamental (1–8).
 * @param[in] threshold     Minimum accepted canonical correlation in (0, 1].
 * @return Scores and decision, or InvalidArgument for invalid inputs, degenerate references or a window
 *         too short to avoid forced intersection of the two centred subspaces.
 * @since 3.0.0
 */
[[nodiscard]] inline Expected<SSVEPDecision> score_ssvep(MatrixView<const double> data, std::int64_t firstSample, double sfreq,
                                                         std::span<const double> frequencies, std::size_t harmonics, double threshold)
{
    const auto samples = data.extent(1);
    if (!data.extent(0) || data.extent(0) > 128 || !samples || samples > 16384 || firstSample < 0 ||
        firstSample > std::numeric_limits<std::int64_t>::max() - static_cast<std::int64_t>(samples)) {
        return fail(ErrorCode::InvalidArgument, "Invalid SSVEP window or sample range");
    }
    if (!(sfreq > 0.0 && std::isfinite(sfreq)) || frequencies.empty() || frequencies.size() > 64 || !harmonics || harmonics > 8 || !(threshold > 0.0 && threshold <= 1.0)) {
        return fail(ErrorCode::InvalidArgument, "Invalid SSVEP sampling rate, candidate count, harmonic count or threshold");
    }
    for (double f : frequencies) {
        if (!(f > 0.0 && f * static_cast<double>(harmonics) < sfreq / 2.0) || std::ranges::count(frequencies, f) != 1) {
            return fail(ErrorCode::InvalidArgument, "SSVEP frequencies must be distinct and all harmonics strictly between DC and Nyquist");
        }
    }

    const auto signal = ssvep_basis(data);
    if (!signal) {
        return fail(ErrorCode::InvalidArgument, "Cannot decompose SSVEP data; check for nonfinite samples");
    }
    const auto rank = signal->extent(1);
    const auto components = 2 * harmonics;
    if (rank + components >= samples) {
        return fail(ErrorCode::InvalidArgument, "Too few SSVEP samples for the signal rank and harmonic count");
    }
    SSVEPDecision result{firstSample, firstSample + static_cast<std::int64_t>(samples), sfreq, rank, std::vector<double>(frequencies.size()), std::nullopt};
    const double tolerance = std::numeric_limits<double>::epsilon() * static_cast<double>(samples);
    const auto signalT = signal->T();
    Matrix<double> reference(components, samples);
    const auto k = std::min(rank, components);
    Matrix<double> u(rank, k), vt(k, components);
    Vector<double> s(k);
    for (std::size_t i = 0; i < frequencies.size(); ++i) {
        // An absolute time shift only rotates each sine/cosine pair. Local phase preserves large sample IDs.
        const double omega = 2.0 * std::numbers::pi * (frequencies[i] / sfreq);
        for (std::size_t t = 0; t < samples; ++t) {
            for (std::size_t h = 0; h < harmonics; ++h) {
                const double phase = omega * static_cast<double>(t * (h + 1));
                reference[2 * h, t] = std::sin(phase);
                reference[2 * h + 1, t] = std::cos(phase);
            }
        }
        const auto basis = ssvep_basis(reference);
        if (!basis || basis->extent(1) != components) {
            return fail(ErrorCode::InvalidArgument, "Rank-deficient SSVEP reference at {} Hz", frequencies[i]);
        }
        if (rank == 0) {
            continue;
        }
        // Principal angles give the canonical correlations without forming or inverting a covariance.
        const auto overlap = signalT * *basis;
        if (!linalg::svd(overlap, u.view(), s.view(), vt.view())) {
            return fail(ErrorCode::InvalidArgument, "Cannot compute SSVEP correlations at {} Hz", frequencies[i]);
        }
        // Preserve orthogonality and perfect matches at the endpoints of the threshold range.
        if (s[0] > tolerance) {
            result.scores[i] = s[0] >= 1.0 - tolerance ? 1.0 : s[0];
        }
    }
    result.predicted = ssvep_choice(result.scores, threshold, samples);
    return result;
}
} // namespace mne::detail

#endif // ML_DECODING_SSVEP_P_H
