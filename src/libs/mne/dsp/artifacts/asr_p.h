//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     asr_p.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Private, opt-in windowed artifact subspace reconstruction for EEG (T32.2).
 */

#ifndef DSP_ASR_P_H
#define DSP_ASR_P_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/math/linalg_kernels.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mne::detail
{

/**
 * Frozen, rectangular-window ASR. Construct explicitly on a worker, never on the acquisition callback:
 * processing allocates and diagonalizes a channel matrix per window. Archive the original input directly;
 * a reconstruction is a separate, optional estimate, not a replacement for the recording. Copy the instance
 * to checkpoint the calibration, sample clock and pending samples for deterministic replay.
 *
 * In each non-overlapping window, take the principal axes of the second moment about the calibration
 * mean. Reject an axis v only if its RMS exceeds cutoff times sqrt(v^T C v), then predict the complete
 * signal from the retained projections using calibration covariance C. If no axis survives, return raw
 * only with NoRetainedDirection. WithinThreshold likewise returns raw only, not a quality guarantee.
 *
 * This variant uses a reviewed clean run rather than robust automatic calibration, an RMS ratio rather
 * than a fitted burst distribution, and no spectral weighting or cross-fade. Short bursts can be
 * diluted, boundaries can introduce steps and genuine activity in rejected directions can be lost. It is
 * not a reproduction of any specific ASR toolbox. Record the clean run, settings and version with results.
 * @since 3.0.0
 */
class ASR
{
    static_assert(!Eigen::MatrixXd::IsRowMajor);

public:
    static constexpr int version = 1;

    enum class Status
    {
        WithinThreshold,
        Reconstructed,
        NoRetainedDirection,
        NumericalFailure,
        Incomplete,
        Gap,
        InvalidSample
    };

    /** A Gap marks the first sample after a jump and carries no data. @since 3.0.0 */
    struct Result
    {
        std::int64_t first;
        Status status;
        Eigen::MatrixXd raw;
        Eigen::Index rejected = 0;
        std::optional<Eigen::MatrixXd> reconstruction = {}; /**< Present only for Reconstructed. */
    };

    /**
     * Fit the channel mean and population covariance C once on finite, contiguous, artifact-free EEG
     * (2–64 independent channels x samples). Use identical channel order, reference, units, filtering and
     * sample rate throughout. Reduce rank before fitting, e.g. for average-referenced EEG. Require at least
     * one window and more observations than channels; use a much longer representative baseline in practice.
     *
     * Choose the window (2–4096 samples) for the latency budget and cutoff > 1 on calibration data only.
     * For example, 64 at 256 Hz with cutoff 4 tests a quarter-second RMS against four times baseline RMS
     * in the same spatial direction; this is not a universal EEG threshold. Larger cutoffs reject less.
     * @since 3.0.0
     */
    ASR(const Eigen::Ref<const Eigen::MatrixXd>& clean, int window, double cutoff)
    : m_dCutoff(cutoff)
    {
        if (clean.rows() < 2 || clean.rows() > 64 || window < 2 || window > 4096 || clean.cols() < window ||
            clean.cols() <= clean.rows() || !clean.allFinite() || !std::isfinite(cutoff) || cutoff <= 1.0) {
            throw std::invalid_argument("Invalid ASR calibration or settings");
        }
        m_vecMean = clean.rowwise().mean();
        const Eigen::MatrixXd centered = clean.colwise() - m_vecMean;
        m_matCov = (centered * centered.transpose()) / static_cast<double>(clean.cols());
        if (!m_matCov.allFinite()) {
            throw std::invalid_argument("Non-finite ASR covariance");
        }
        Vector<double> values(static_cast<std::size_t>(clean.rows()));
        Matrix<double> vectors(values.size(), values.size());
        if (!linalg::eigh(MatrixView<const double>(m_matCov.data(), values.size(), values.size()), values.view(), vectors.view()) ||
            values[0] <= 1e-8 * values[values.size() - 1]) {
            throw std::invalid_argument("ASR needs full-rank calibration with condition number below 1e8");
        }
        m_matWindow = Eigen::MatrixXd::Zero(clean.rows(), window);
    }

    /**
     * Consume chronological blocks with nonnegative absolute sample numbers. A full W-sample window is
     * available at first + W - 1 (delay W - 1 down to 0 samples, excluding transport and computation).
     * Gaps and non-finite samples flush partial data raw and restart accumulation, never the frozen model.
     * Overlapping blocks or malformed input throw without advancing the stream. Call reset() at end of run.
     * @since 3.0.0
     */
    [[nodiscard]] std::vector<Result> process(std::int64_t first, const Eigen::Ref<const Eigen::MatrixXd>& block)
    {
        if (block.rows() != m_matWindow.rows() || first < 0 || block.cols() - 1 > std::numeric_limits<std::int64_t>::max() - first ||
            (block.cols() > 0 && first <= m_iLast)) {
            throw std::invalid_argument("Invalid ASR block or sample number");
        }
        std::vector<Result> results;
        if (block.cols() > 0 && m_iLast >= 0 && first - 1 != m_iLast) {
            if (auto tail = reset()) {
                results.push_back(std::move(*tail));
            }
            results.push_back({first, Status::Gap, Eigen::MatrixXd(block.rows(), 0)});
        }
        for (Eigen::Index i = 0; i < block.cols(); ++i) {
            if (!block.col(i).allFinite()) {
                if (auto tail = reset()) {
                    results.push_back(std::move(*tail));
                }
                results.push_back({first + i, Status::InvalidSample, block.col(i)});
            } else {
                m_matWindow.col(m_iUsed++) = block.col(i);
                if (m_iUsed == m_matWindow.cols()) {
                    results.push_back(evaluate(first + i - (m_iUsed - 1)));
                    m_iUsed = 0;
                }
            }
            m_iLast = first + i;
        }
        return results;
    }

    /** Return any incomplete window unchanged and clear the clock; retain calibration. @since 3.0.0 */
    [[nodiscard]] std::optional<Result> reset()
    {
        std::optional<Result> tail;
        if (m_iUsed > 0) {
            tail = Result{m_iLast - (m_iUsed - 1), Status::Incomplete, m_matWindow.leftCols(m_iUsed)};
        }
        m_iLast = -1;
        m_iUsed = 0;
        return tail;
    }

private:
    Result evaluate(std::int64_t first) const
    {
        Result result{first, Status::NumericalFailure, m_matWindow};
        // Keep offsets relative to calibration: subtracting each window's mean would hide sustained steps.
        const Eigen::MatrixXd signal = m_matWindow.colwise() - m_vecMean;
        const Eigen::MatrixXd moment = (signal * signal.transpose()) / static_cast<double>(signal.cols());
        if (!moment.allFinite()) {
            return result;
        }
        Vector<double> values(static_cast<std::size_t>(signal.rows()));
        Eigen::MatrixXd vectors(signal.rows(), signal.rows());
        if (!linalg::eigh(MatrixView<const double>(moment.data(), values.size(), values.size()), values.view(),
                          MatrixView<double>(vectors.data(), values.size(), values.size()))) {
            return result;
        }
        Eigen::MatrixXd kept(signal.rows(), signal.rows());
        Eigen::Index count = 0;
        for (Eigen::Index i = 0; i < signal.rows(); ++i) {
            const auto direction = vectors.col(i);
            const double baseline = direction.dot(m_matCov * direction);
            if (!std::isfinite(baseline) || baseline <= 0.0) {
                return result;
            }
            if (std::sqrt(std::max(0.0, values[static_cast<std::size_t>(i)])) <= m_dCutoff * std::sqrt(baseline)) {
                kept.col(count++) = direction;
            }
        }
        result.rejected = signal.rows() - count;
        if (count == signal.rows() || count == 0) {
            result.status = count == 0 ? Status::NoRetainedDirection : Status::WithinThreshold;
            return result;
        }
        // For calibration mixing M M^T = C and retained axes V, ASR's M (V^T M)^+ V^T equals
        // C V (V^T C V)^-1 V^T. Solve the positive definite system, not an orthogonal zeroing of bad PCs.
        const auto axes = kept.leftCols(count);
        const Eigen::MatrixXd cross = m_matCov * axes;
        const Eigen::MatrixXd gram = axes.transpose() * cross;
        Matrix<double> lower(static_cast<std::size_t>(count), static_cast<std::size_t>(count));
        if (!linalg::cholesky(MatrixView<const double>(gram.data(), count, count), lower.view())) {
            return result;
        }
        // For Gram = L L^T, whiten each side separately with L, then multiply.
        const auto solve = [&lower](const Eigen::MatrixXd& rhs, Eigen::MatrixXd& solution) {
            return linalg::triangular_matrix_matrix_left_solve(lower.view(), linalg::lower_triangle, linalg::explicit_diagonal,
                                                               MatrixView<const double>(rhs.data(), rhs.rows(), rhs.cols()),
                                                               MatrixView<double>(solution.data(), solution.rows(), solution.cols()));
        };
        Eigen::MatrixXd mixing(count, signal.rows()), projected(count, signal.cols());
        if (!solve(cross.transpose(), mixing) || !solve(axes.transpose() * signal, projected)) {
            return result;
        }
        Eigen::MatrixXd estimate = mixing.transpose() * projected;
        estimate.colwise() += m_vecMean;
        if (estimate.allFinite()) {
            result.status = Status::Reconstructed;
            result.reconstruction = std::move(estimate);
        }
        return result;
    }

    double m_dCutoff;
    Eigen::VectorXd m_vecMean;
    Eigen::MatrixXd m_matCov;
    Eigen::MatrixXd m_matWindow;
    Eigen::Index m_iUsed = 0;
    std::int64_t m_iLast = -1;
};

} // namespace mne::detail

#endif // DSP_ASR_P_H
