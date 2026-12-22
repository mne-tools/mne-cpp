//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     riemannian_mdm.cpp
 * @author   MNE-CPP Authors <info@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Affine-invariant covariance distances, class means and labelled geodesic updates.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "riemannian_mdm.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Cholesky>
#include <Eigen/Eigenvalues>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace
{

using Eigen::MatrixXd;
using RowMatrix = Eigen::Matrix<double, Eigen::Dynamic, Eigen::Dynamic, Eigen::RowMajor>;

MatrixXd unpack(std::span<const double> values, std::size_t channels)
{
    const auto n = static_cast<Eigen::Index>(channels);
    return Eigen::Map<const RowMatrix>(values.data(), n, n);
}

std::vector<double> pack(const MatrixXd& matrix)
{
    const RowMatrix rows = matrix;
    return {rows.data(), rows.data() + rows.size()};
}

// Reject numerically zero pivots relative to each channel's variance, not to an absolute power threshold.
MatrixXd factor(const MatrixXd& matrix)
{
    const Eigen::LLT<MatrixXd> decomposition(matrix);
    if (decomposition.info() != Eigen::Success) {
        throw std::invalid_argument("RiemannianMDM: covariance is not positive definite");
    }
    const MatrixXd lower = decomposition.matrixL();
    if (!lower.allFinite() || (lower.diagonal().array().square() <= std::numeric_limits<double>::epsilon() * matrix.diagonal().array()).any()) {
        throw std::invalid_argument("RiemannianMDM: numerically singular covariance");
    }
    return lower;
}

MatrixXd checked_trial(std::span<const double> values, std::size_t channels)
{
    if (values.size() != channels * channels) {
        throw std::invalid_argument("RiemannianMDM: wrong trial size");
    }
    MatrixXd matrix = unpack(values, channels);
    if (!matrix.allFinite() || (matrix.diagonal().array() <= 0.0).any()) {
        throw std::invalid_argument("RiemannianMDM: expected finite covariance with positive variances");
    }
    for (Eigen::Index i = 0; i < matrix.rows(); ++i) {
        for (Eigen::Index j = 0; j < i; ++j) {
            const double tolerance = 1e-12 * std::sqrt(matrix(i, i)) * std::sqrt(matrix(j, j));
            if (std::abs(matrix(i, j) - matrix(j, i)) > tolerance) {
                throw std::invalid_argument("RiemannianMDM: asymmetric covariance");
            }
            matrix(i, j) = matrix(j, i) = std::midpoint(matrix(i, j), matrix(j, i));
        }
    }
    factor(matrix);
    return matrix;
}

// With G = L L^T, L^-1 is a whitening transform. It differs from G^-1/2 only by an orthogonal factor.
MatrixXd relative_log(const MatrixXd& lower, const MatrixXd& trial)
{
    const auto triangular = lower.triangularView<Eigen::Lower>();
    const MatrixXd left = triangular.solve(trial);
    const MatrixXd whitened = triangular.solve(left.transpose());
    if (!whitened.allFinite()) {
        throw std::runtime_error("RiemannianMDM: whitening overflow");
    }
    const Eigen::SelfAdjointEigenSolver<MatrixXd> solver(whitened);
    if (solver.info() != Eigen::Success || !solver.eigenvalues().allFinite() || solver.eigenvalues().minCoeff() <= 0.0) {
        throw std::runtime_error("RiemannianMDM: cannot resolve positive relative eigenvalues");
    }
    return solver.eigenvectors() * solver.eigenvalues().array().log().matrix().asDiagonal() * solver.eigenvectors().transpose();
}

MatrixXd advance_mean(const MatrixXd& lower, const MatrixXd& tangent, double step)
{
    const Eigen::SelfAdjointEigenSolver<MatrixXd> solver(tangent);
    if (solver.info() != Eigen::Success) {
        throw std::runtime_error("RiemannianMDM: tangent eigensolver failed");
    }
    const MatrixXd basis = lower * solver.eigenvectors();
    const MatrixXd moved = basis * (step * solver.eigenvalues().array()).exp().matrix().asDiagonal() * basis.transpose();
    const MatrixXd result = 0.5 * moved + 0.5 * moved.transpose();
    if (!result.allFinite()) {
        throw std::runtime_error("RiemannianMDM: exponential map overflow");
    }
    return result;
}

MatrixXd class_mean(const std::vector<MatrixXd>& trials)
{
    if (trials.size() == 1) {
        return trials.front();
    }
    // The Karcher equation is zero average whitened log. Backtrack if a full step overshoots
    // for widely dispersed covariances; never publish an unconverged iterate.
    MatrixXd candidate = trials.front();
    MatrixXd acceptedFactor;
    MatrixXd direction;
    double residual = std::numeric_limits<double>::infinity();
    double step = 1.0;
    for (int iteration = 0; iteration < 128; ++iteration) {
        const MatrixXd lower = factor(candidate);
        MatrixXd tangent = MatrixXd::Zero(candidate.rows(), candidate.cols());
        for (const MatrixXd& trial : trials) {
            tangent += relative_log(lower, trial);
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
            acceptedFactor = lower;
            direction = tangent;
            residual = norm;
        } else {
            step *= 0.5;
        }
        candidate = advance_mean(acceptedFactor, direction, step);
    }
    throw std::runtime_error("RiemannianMDM: class mean did not converge");
}

} // namespace

namespace mne
{

void RiemannianMDM::fit(std::span<const double> covariances, std::size_t channels, std::span<const int> labels)
{
    if (channels == 0 || channels > covariances.size() / channels || labels.empty()) {
        throw std::invalid_argument("RiemannianMDM: invalid calibration dimensions");
    }
    const std::size_t entries = channels * channels;
    if (covariances.size() % entries != 0 || covariances.size() / entries != labels.size()) {
        throw std::invalid_argument("RiemannianMDM: expected one covariance per label");
    }
    std::map<int, std::vector<MatrixXd>> groups;
    for (std::size_t i = 0; i < labels.size(); ++i) {
        groups[labels[i]].push_back(checked_trial(covariances.subspan(i * entries, entries), channels));
    }
    if (groups.size() < 2) {
        throw std::invalid_argument("RiemannianMDM: at least two classes required");
    }
    std::map<int, std::vector<double>> means;
    for (const auto& [label, trials] : groups) {
        means.emplace(label, pack(class_mean(trials)));
    }
    m_mapMeans.swap(means);
    m_nChannels = channels;
}

std::map<int, double> RiemannianMDM::distances(std::span<const double> covariance) const
{
    if (m_mapMeans.empty()) {
        throw std::logic_error("RiemannianMDM: fit before predicting");
    }
    const MatrixXd trial = checked_trial(covariance, m_nChannels);
    std::map<int, double> result;
    for (const auto& [label, mean] : m_mapMeans) {
        const MatrixXd lower = factor(unpack(mean, m_nChannels));
        result.emplace(label, relative_log(lower, trial).norm());
    }
    return result;
}

int RiemannianMDM::predict(std::span<const double> covariance) const
{
    const auto scores = distances(covariance);
    return std::min_element(scores.begin(), scores.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
}

std::span<const double> RiemannianMDM::classMean(int label) const
{
    if (m_mapMeans.empty()) {
        throw std::logic_error("RiemannianMDM: fit before accessing a class mean");
    }
    const auto it = m_mapMeans.find(label);
    if (it == m_mapMeans.end()) {
        throw std::invalid_argument("RiemannianMDM: unknown class label");
    }
    return it->second;
}

void RiemannianMDM::updateSupervised(std::span<const double> covariance, int trueLabel, double step)
{
    const auto prototype = classMean(trueLabel);
    if (!std::isfinite(step) || step < 0.0 || step > 1.0) {
        throw std::invalid_argument("RiemannianMDM: step must be in [0, 1]");
    }
    MatrixXd trial = checked_trial(covariance, m_nChannels);
    if (step == 0.0) {
        return;
    }
    if (step < 1.0) {
        const MatrixXd lower = factor(unpack(prototype, m_nChannels));
        trial = advance_mean(lower, relative_log(lower, trial), step);
        factor(trial);
    }
    m_mapMeans.at(trueLabel) = pack(trial);
}

} // namespace mne
