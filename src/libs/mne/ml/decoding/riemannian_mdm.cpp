//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     riemannian_mdm.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Affine-invariant covariance distances, class means and labelled geodesic updates.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "riemannian_mdm.h"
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
#include <limits>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace
{

using Eigen::MatrixXd;
using mne::MatrixView;
using Dense = mne::Matrix<double>;
using View = mne::MatrixView<const double>;

static_assert(!MatrixXd::IsRowMajor);

// Reject numerically zero pivots relative to each channel's variance, not to an absolute power threshold.
Dense factor(View matrix)
{
    Dense lower(matrix.extent(0), matrix.extent(1));
    if (!mne::linalg::cholesky(matrix, lower.view())) {
        throw std::invalid_argument("RiemannianMDM: covariance is not positive definite");
    }
    for (std::size_t i = 0; i < matrix.extent(0); ++i) {
        if (lower[i, i] * lower[i, i] <= std::numeric_limits<double>::epsilon() * matrix[i, i]) {
            throw std::invalid_argument("RiemannianMDM: numerically singular covariance");
        }
    }
    return lower;
}

Dense checked_trial(View trial, std::size_t channels)
{
    if (!channels || trial.extent(0) != channels || trial.extent(1) != channels || !trial.data_handle()) {
        throw std::invalid_argument("RiemannianMDM: expected a square covariance in the calibration channel space");
    }
    if (!std::ranges::all_of(std::span(trial.data_handle(), trial.size()), [](double value) { return std::isfinite(value); })) {
        throw std::invalid_argument("RiemannianMDM: expected finite covariance with positive variances");
    }
    Dense matrix(channels, channels);
    for (std::size_t i = 0; i < channels; ++i) {
        if (trial[i, i] <= 0.0) {
            throw std::invalid_argument("RiemannianMDM: expected finite covariance with positive variances");
        }
        matrix[i, i] = trial[i, i];
        for (std::size_t j = 0; j < i; ++j) {
            const double tolerance = 1e-12 * std::sqrt(trial[i, i]) * std::sqrt(trial[j, j]);
            if (std::abs(trial[i, j] - trial[j, i]) > tolerance) {
                throw std::invalid_argument("RiemannianMDM: asymmetric covariance");
            }
            matrix[i, j] = matrix[j, i] = std::midpoint(trial[i, j], trial[j, i]);
        }
    }
    factor(matrix.view());
    return matrix;
}

// Round-off from two triangular solves or a spectral product need not be exactly symmetric.
std::pair<Eigen::VectorXd, MatrixXd> symmetric_spectrum(const MatrixXd& matrix)
{
    const MatrixXd symmetric = 0.5 * matrix + 0.5 * matrix.transpose();
    Eigen::VectorXd values(matrix.rows());
    MatrixXd vectors(matrix.rows(), matrix.cols());
    const auto n = static_cast<std::size_t>(matrix.rows());
    if (!mne::linalg::eigh(View(symmetric.data(), n, n), {values.data(), n}, MatrixView<double>(vectors.data(), n, n))) {
        throw std::runtime_error("RiemannianMDM: symmetric eigensolver failed");
    }
    return {std::move(values), std::move(vectors)};
}

// With G = L L^T, L^-1 is a whitening transform. It differs from G^-1/2 only by an orthogonal factor.
MatrixXd relative_log(View lower, View trial)
{
    using namespace mne::linalg;
    const auto n = static_cast<Eigen::Index>(lower.extent(0));
    MatrixXd left(n, n), whitened(n, n);
    if (!triangular_matrix_matrix_left_solve(lower, lower_triangle, explicit_diagonal, trial, MatrixView<double>(left.data(), n, n))) {
        throw std::runtime_error("RiemannianMDM: left whitening solve failed");
    }
    left.transposeInPlace();
    if (!triangular_matrix_matrix_left_solve(lower, lower_triangle, explicit_diagonal, View(left.data(), n, n), MatrixView<double>(whitened.data(), n, n)) ||
        !whitened.allFinite()) {
        throw std::runtime_error("RiemannianMDM: right whitening solve failed");
    }
    const auto [values, vectors] = symmetric_spectrum(whitened);
    if (values.minCoeff() <= 0.0) {
        throw std::runtime_error("RiemannianMDM: cannot resolve positive relative eigenvalues");
    }
    return vectors * values.array().log().matrix().asDiagonal() * vectors.transpose();
}

Dense advance_mean(View lower, const MatrixXd& tangent, double step)
{
    const auto [values, vectors] = symmetric_spectrum(tangent);
    MatrixXd basis(vectors.rows(), vectors.cols());
    if (!mne::linalg::matrix_product(lower, View(vectors.data(), vectors.rows(), vectors.cols()), MatrixView<double>(basis.data(), basis.rows(), basis.cols()))) {
        throw std::runtime_error("RiemannianMDM: incompatible tangent basis");
    }
    const MatrixXd moved = basis * (step * values.array()).exp().matrix().asDiagonal() * basis.transpose();
    Dense result(lower.extent(0), lower.extent(1));
    for (Eigen::Index j = 0; j < moved.cols(); ++j) {
        for (Eigen::Index i = j; i < moved.rows(); ++i) {
            const double value = 0.5 * moved(i, j) + 0.5 * moved(j, i);
            if (!std::isfinite(value)) {
                throw std::runtime_error("RiemannianMDM: exponential map overflow");
            }
            result[i, j] = result[j, i] = value;
        }
    }
    return result;
}

Dense class_mean(const std::vector<Dense>& trials)
{
    if (trials.size() == 1) {
        return trials.front();
    }
    // The Karcher equation is zero average whitened log. Backtrack if a full step overshoots
    // for widely dispersed covariances; never publish an unconverged iterate.
    Dense candidate = trials.front();
    Dense acceptedFactor;
    MatrixXd direction;
    double residual = std::numeric_limits<double>::infinity();
    double step = 1.0;
    for (int iteration = 0; iteration < 128; ++iteration) {
        Dense lower = factor(candidate.view());
        const auto n = static_cast<Eigen::Index>(candidate.extent(0));
        MatrixXd tangent = MatrixXd::Zero(n, n);
        for (const Dense& trial : trials) {
            tangent += relative_log(lower.view(), trial.view());
        }
        tangent /= static_cast<double>(trials.size());
        const double norm = tangent.norm();
        if (!std::isfinite(norm)) {
            throw std::runtime_error("RiemannianMDM: non-finite mean residual");
        }
        if (norm <= 1e-10) {
            return candidate;
        }
        if (norm < residual) {
            acceptedFactor = std::move(lower);
            direction = std::move(tangent);
            residual = norm;
        } else {
            step *= 0.5;
        }
        candidate = advance_mean(acceptedFactor.view(), direction, step);
    }
    throw std::runtime_error("RiemannianMDM: class mean did not converge");
}

} // namespace

namespace mne
{

void RiemannianMDM::fit(std::span<const MatrixView<const double>> covariances, VectorView<const int> labels)
{
    if (labels.empty() || covariances.size() != labels.size()) {
        throw std::invalid_argument("RiemannianMDM: expected one covariance per label");
    }
    const auto channels = covariances.front().extent(0);
    std::map<int, std::vector<Dense>> groups;
    for (std::size_t i = 0; i < labels.size(); ++i) {
        groups[labels[i]].push_back(checked_trial(covariances[i], channels));
    }
    if (groups.size() < 2) {
        throw std::invalid_argument("RiemannianMDM: at least two classes required");
    }
    std::map<int, Dense> means;
    for (const auto& [label, trials] : groups) {
        means.emplace(label, class_mean(trials));
    }
    m_mapMeans.swap(means);
}

std::map<int, double> RiemannianMDM::distances(MatrixView<const double> covariance) const
{
    if (m_mapMeans.empty()) {
        throw std::logic_error("RiemannianMDM: fit before predicting");
    }
    const Dense trial = checked_trial(covariance, m_mapMeans.begin()->second.extent(0));
    std::map<int, double> result;
    for (const auto& [label, mean] : m_mapMeans) {
        const Dense lower = factor(mean.view());
        result.emplace(label, relative_log(lower.view(), trial.view()).norm());
    }
    return result;
}

int RiemannianMDM::predict(MatrixView<const double> covariance) const
{
    const auto scores = distances(covariance);
    return std::min_element(scores.begin(), scores.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
}

MatrixView<const double> RiemannianMDM::classMean(int label) const&
{
    if (m_mapMeans.empty()) {
        throw std::logic_error("RiemannianMDM: fit before accessing a class mean");
    }
    const auto it = m_mapMeans.find(label);
    if (it == m_mapMeans.end()) {
        throw std::invalid_argument("RiemannianMDM: unknown class label");
    }
    return it->second.view();
}

void RiemannianMDM::updateSupervised(MatrixView<const double> covariance, int trueLabel, double step)
{
    const auto prototype = classMean(trueLabel);
    if (!std::isfinite(step) || step < 0.0 || step > 1.0) {
        throw std::invalid_argument("RiemannianMDM: step must be in [0, 1]");
    }
    Dense trial = checked_trial(covariance, prototype.extent(0));
    if (step == 0.0) {
        return;
    }
    if (step < 1.0) {
        const Dense lower = factor(prototype);
        trial = advance_mean(lower.view(), relative_log(lower.view(), trial.view()), step);
        factor(trial.view());
    }
    m_mapMeans.at(trueLabel) = std::move(trial);
}

} // namespace mne
