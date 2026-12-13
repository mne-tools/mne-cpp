//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     covariance_estimation.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The noise covariance estimators of mne.compute_covariance(method=...), ported from mne/cov.py and the
 *           scikit-learn estimators it uses.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "covariance_estimation.h"

#include <mne/core/projection.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Eigenvalues>
#include <Eigen/LU>
#include <Eigen/SVD>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <limits>
#include <numbers>
#include <stdexcept>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

constexpr double kEps = std::numeric_limits<double>::epsilon();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

/** The data channel types in the order of mne's _DATA_CH_TYPES_SPLIT. */
constexpr std::array<std::string_view, 13> kDataTypes = {"mag", "grad", "eeg", "csd", "seeg", "ecog", "dbs", "hbo", "hbr",
                                                         "fnirs_cw_amplitude", "fnirs_fd_ac_amplitude", "fnirs_fd_phase", "fnirs_od"};

/** The names of the methods in the order of CovarianceMethod. */
constexpr std::array<std::string_view, 8> kMethodNames = {"empirical", "diagonal_fixed", "shrinkage", "shrunk", "ledoit_wolf", "oas", "pca", "factor_analysis"};

/** @return The scaling of a channel type of mne.defaults.DEFAULTS["scalings"]. */
double default_scaling(std::string_view type)
{
    if (type == "mag") {
        return 1e15;
    }
    if (type == "grad") {
        return 1e13;
    }
    if (type == "csd" || type == "seeg") {
        return 1e3;
    }
    if (type == "eeg" || type == "ecog" || type == "dbs" || type == "hbo" || type == "hbr") {
        return 1e6;
    }
    return 1.0;
}

/** The channels of a type, as mne's _picks_by_type lists them. */
struct TypePicks
{
    std::string type;
    std::vector<Index> picks;
};

/** @return The channels per data type in the order of _DATA_CH_TYPES_SPLIT, mag and grad as "meg" if combined. */
std::vector<TypePicks> picks_by_type(const std::vector<std::string>& types, bool meg_combined)
{
    std::vector<TypePicks> list;
    for (const std::string_view type : kDataTypes) {
        TypePicks picks{std::string(type), {}};
        for (Index k = 0; k < std::ssize(types); ++k) {
            if (types[static_cast<std::size_t>(k)] == type) {
                picks.picks.push_back(k);
            }
        }
        list.push_back(std::move(picks));
    }
    if (meg_combined && !list[0].picks.empty() && !list[1].picks.empty()) {
        TypePicks meg{"meg", list[0].picks};
        meg.picks.insert(meg.picks.end(), list[1].picks.begin(), list[1].picks.end());
        std::ranges::sort(meg.picks);
        list.erase(list.begin(), list.begin() + 2);
        list.insert(list.begin(), std::move(meg));
    }
    std::erase_if(list, [](const TypePicks& picks) { return picks.picks.empty(); });
    return list;
}

/** @return The rows and columns @p picks of @p matrix (with repeats). */
MatrixXd submatrix(const MatrixXd& matrix, const std::vector<Index>& picks)
{
    const auto m = static_cast<Index>(picks.size());
    MatrixXd sub(m, m);
    for (Index i = 0; i < m; ++i) {
        for (Index j = 0; j < m; ++j) {
            sub(i, j) = matrix(picks[static_cast<std::size_t>(i)], picks[static_cast<std::size_t>(j)]);
        }
    }
    return sub;
}

/** @return The columns @p picks of @p matrix (with repeats). */
MatrixXd columns(const MatrixXd& matrix, const std::vector<Index>& picks)
{
    MatrixXd out(matrix.rows(), static_cast<Index>(picks.size()));
    for (Index j = 0; j < out.cols(); ++j) {
        out.col(j) = matrix.col(picks[static_cast<std::size_t>(j)]);
    }
    return out;
}

/** @return The SSP operator of every projector (active or not) over @p names, as mne's make_projector; the number of its vectors in @p count. */
MatrixXd projector_of(const std::vector<Projection>& projs, const StringList& names, int& count)
{
    std::vector<Projection> all = projs;
    for (Projection& proj : all) {
        proj.active = true;
    }
    MatrixXd proj;
    count = names.empty() ? 0 : Projection::make_projector(all, names, proj, {});
    if (names.empty()) {
        proj.resize(0, 0);
    }
    return proj;
}

/** @return The pseudo-inverse of a symmetric matrix, as scipy.linalg.pinvh: eigenvalues above max|s| * n * eps inverted. */
MatrixXd pinvh(const MatrixXd& a)
{
    const SelfAdjointEigenSolver<MatrixXd> solver(a);
    const VectorXd& s = solver.eigenvalues();
    const double cutoff = s.cwiseAbs().maxCoeff() * static_cast<double>(a.rows()) * kEps;
    MatrixXd b = MatrixXd::Zero(a.rows(), a.cols());
    for (Index i = 0; i < s.size(); ++i) {
        if (std::abs(s(i)) > cutoff) {
            const VectorXd& u = solver.eigenvectors().col(i);
            b.noalias() += (u / s(i)) * u.transpose();
        }
    }
    return b;
}

/** @return The log-determinant of a positive semi-definite matrix, as mne.fixes._logdet: eigenvalues below max * n * eps raised to it. */
double logdet_clamped(const MatrixXd& a)
{
    const VectorXd vals = SelfAdjointEigenSolver<MatrixXd>(a, EigenvaluesOnly).eigenvalues();
    const double tol = vals.maxCoeff() * static_cast<double>(vals.size()) * kEps;
    double sum = 0.0;
    for (Index i = 0; i < vals.size(); ++i) {
        sum += std::log(vals(i) > tol ? vals(i) : tol);
    }
    return sum;
}

/** @return The mean Gaussian log-likelihood of the rows of @p x under the precision @p precision, as mne.cov._gaussian_loglik_scorer. */
double gaussian_loglik(const MatrixXd& precision, const MatrixXd& x)
{
    const double quadratic = (x.cwiseProduct(x * precision)).rowwise().sum().mean();
    return -0.5 * quadratic - 0.5 * (static_cast<double>(x.cols()) * std::log(2.0 * std::numbers::pi) - logdet_clamped(precision));
}

/** The test samples of each fold of scikit-learn's KFold(n_splits) without shuffling: first and count. */
std::vector<std::pair<Index, Index>> kfold(Index n, int splits)
{
    std::vector<std::pair<Index, Index>> folds;
    Index start = 0;
    for (int f = 0; f < splits; ++f) {
        const Index count = n / splits + (f < n % splits ? 1 : 0);
        folds.emplace_back(start, count);
        start += count;
    }
    return folds;
}

/** @return The rows of @p x outside [first, first + count). */
MatrixXd rows_except(const MatrixXd& x, Index first, Index count)
{
    MatrixXd out(x.rows() - count, x.cols());
    out.topRows(first) = x.topRows(first);
    out.bottomRows(x.rows() - first - count) = x.bottomRows(x.rows() - first - count);
    return out;
}

/** A model fitted on samples: its precision, for scoring held-out samples. */
using PrecisionOf = std::function<std::optional<MatrixXd>(const MatrixXd& train)>;

/** @return The mean over the folds of the log-likelihood of the held-out samples, as mne.cov._cross_val; none if a fit fails. */
std::optional<double> cross_val(const MatrixXd& x, int cv, const PrecisionOf& precision_of)
{
    double sum = 0.0;
    const auto folds = kfold(x.rows(), cv);
    for (const auto& [first, count] : folds) {
        const std::optional<MatrixXd> precision = precision_of(rows_except(x, first, count));
        if (!precision) {
            return std::nullopt;
        }
        sum += gaussian_loglik(*precision, x.middleRows(first, count));
    }
    return sum / static_cast<double>(folds.size());
}

/** @return The empirical covariance of samples assumed centred, X^T X / n. */
MatrixXd empirical(const MatrixXd& x)
{
    MatrixXd s = MatrixXd::Zero(x.cols(), x.cols());
    s.selfadjointView<Lower>().rankUpdate(x.transpose());
    s = s.selfadjointView<Lower>();
    return s / static_cast<double>(x.rows());
}

/** The shrinkage of a channel type and the subspace columns it applies to. */
struct TypeShrinkage
{
    std::string type;
    double shrinkage = 0.0;
    std::vector<Index> picks;
};

/** @return The covariance of mne.cov._ShrunkCovariance.fit: each block shrunk, the cross-covariances scaled, those with EEG zero. */
MatrixXd shrunk_fit(const MatrixXd& x, const std::vector<TypeShrinkage>& shrinkages)
{
    MatrixXd cov = empirical(x);
    Matrix<bool, Dynamic, Dynamic> zero = Matrix<bool, Dynamic, Dynamic>::Constant(cov.rows(), cov.cols(), false);
    for (std::size_t a = 0; a < shrinkages.size(); ++a) {
        for (std::size_t b = a + 1; b < shrinkages.size(); ++b) {
            if (shrinkages[a].type == "eeg" || shrinkages[b].type == "eeg") {
                for (const Index i : shrinkages[a].picks) {
                    for (const Index j : shrinkages[b].picks) {
                        zero(i, j) = true;
                        zero(j, i) = true;
                    }
                }
            }
        }
    }
    // Each block as sklearn.covariance.shrunk_covariance; a column picked twice is written last by its last pick, as numpy assigns
    for (const TypeShrinkage& block : shrinkages) {
        MatrixXd sub = submatrix(cov, block.picks);
        const double mu = sub.trace() / static_cast<double>(sub.rows());
        sub *= 1.0 - block.shrinkage;
        sub.diagonal().array() += block.shrinkage * mu;
        for (Index p = 0; p < sub.rows(); ++p) {
            for (Index q = 0; q < sub.cols(); ++q) {
                cov(block.picks[static_cast<std::size_t>(p)], block.picks[static_cast<std::size_t>(q)]) = sub(p, q);
            }
        }
    }
    // The cross-covariances: numpy's cov[np.ix_(i, j)] *= c gathers, multiplies and scatters
    const auto scale = [&cov](const std::vector<Index>& rows, const std::vector<Index>& cols, double c) {
        MatrixXd values(static_cast<Index>(rows.size()), static_cast<Index>(cols.size()));
        for (Index p = 0; p < values.rows(); ++p) {
            for (Index q = 0; q < values.cols(); ++q) {
                values(p, q) = cov(rows[static_cast<std::size_t>(p)], cols[static_cast<std::size_t>(q)]) * c;
            }
        }
        for (Index p = 0; p < values.rows(); ++p) {
            for (Index q = 0; q < values.cols(); ++q) {
                cov(rows[static_cast<std::size_t>(p)], cols[static_cast<std::size_t>(q)]) = values(p, q);
            }
        }
    };
    for (std::size_t a = 0; a < shrinkages.size(); ++a) {
        for (std::size_t b = a + 1; b < shrinkages.size(); ++b) {
            const double c = std::sqrt((1.0 - shrinkages[a].shrinkage) * (1.0 - shrinkages[b].shrinkage));
            scale(shrinkages[a].picks, shrinkages[b].picks, c);
            scale(shrinkages[b].picks, shrinkages[a].picks, c);
        }
    }
    for (Index i = 0; i < cov.rows(); ++i) {
        for (Index j = 0; j < cov.cols(); ++j) {
            if (zero(i, j)) {
                cov(i, j) = 0.0;
            }
        }
    }
    return cov;
}

/** @return The shrinkage of sklearn.covariance.ledoit_wolf_shrinkage(X, assume_centered=True). */
double ledoit_wolf_shrinkage(const MatrixXd& x)
{
    if (x.cols() == 1) {
        return 0.0;
    }
    const auto n = static_cast<double>(x.rows());
    const auto p = static_cast<double>(x.cols());
    const MatrixXd x2 = x.array().square();
    const VectorXd trace = x2.colwise().sum().transpose() / n;
    const double mu = trace.sum() / p;
    const double betaSum = (x2.transpose() * x2).sum();
    const double deltaSum = (x.transpose() * x).array().square().sum() / (n * n);
    double beta = 1.0 / (p * n) * (betaSum / n - deltaSum);
    const double delta = (deltaSum - 2.0 * mu * trace.sum() + p * mu * mu) / p;
    beta = std::min(beta, delta);
    return beta == 0.0 ? 0.0 : beta / delta;
}

/** @return The shrinkage of sklearn.covariance.OAS(assume_centered=True). */
double oas_shrinkage(const MatrixXd& x)
{
    if (x.cols() == 1) {
        return 0.0;
    }
    const auto n = static_cast<double>(x.rows());
    const auto p = static_cast<double>(x.cols());
    const MatrixXd s = empirical(x);
    const double alpha = s.array().square().mean();
    const double mu = s.trace() / p;
    const double num = alpha + mu * mu;
    const double den = (n + 1.0) * (alpha - mu * mu / p);
    return den == 0.0 ? 1.0 : std::min(num / den, 1.0);
}

/** @return The coefficient of the grid with the best mean held-out score of sklearn's ShrunkCovariance.score, as GridSearchCV picks it. */
double shrunk_grid_search(const MatrixXd& x, const std::vector<double>& grid, int cv)
{
    const auto m = static_cast<double>(x.cols());
    std::vector<double> means(grid.size(), 0.0);
    const auto folds = kfold(x.rows(), cv);
    for (const auto& [first, count] : folds) {
        const MatrixXd train = empirical(rows_except(x, first, count));
        const MatrixXd test = empirical(x.middleRows(first, count));
        // A shrunk covariance has the eigenvectors of the empirical one: one eigendecomposition per fold
        const SelfAdjointEigenSolver<MatrixXd> solver(train);
        const VectorXd& lambda = solver.eigenvalues();
        const VectorXd projected = (solver.eigenvectors().transpose() * test * solver.eigenvectors()).diagonal();
        const double mu = train.trace() / m;
        for (std::size_t g = 0; g < grid.size(); ++g) {
            const VectorXd s = (1.0 - grid[g]) * lambda.array() + grid[g] * mu;
            const double cutoff = s.cwiseAbs().maxCoeff() * m * kEps;
            double quadratic = 0.0;
            double logdet = 0.0;
            for (Index i = 0; i < s.size(); ++i) {
                if (std::abs(s(i)) > cutoff && s(i) > 0.0) {
                    quadratic += projected(i) / s(i);
                    logdet -= std::log(s(i));
                } else {
                    // The precision is singular or indefinite: sklearn's fast_logdet gives -inf
                    logdet = -kInf;
                }
            }
            means[g] += 0.5 * (-quadratic + logdet - m * std::log(2.0 * std::numbers::pi));
        }
    }
    // GridSearchCV ranks NaN last and takes the first of the best
    std::size_t best = 0;
    double bestScore = -kInf;
    bool found = false;
    for (std::size_t g = 0; g < grid.size(); ++g) {
        const double mean = means[g] / static_cast<double>(folds.size());
        if (!std::isnan(mean) && (!found || mean > bestScore)) {
            best = g;
            bestScore = mean;
            found = true;
        }
    }
    return grid[best];
}

/** The probabilistic PCA of sklearn.decomposition.PCA(svd_solver="full"), from the eigendecomposition of the centred samples. */
struct PcaBasis
{
    MatrixXd vectors;  /**< The eigenvectors, largest first, as columns. */
    VectorXd variance; /**< The explained variance of all min(n, p) components, largest first. */
    Index samples = 0;
};

PcaBasis pca_basis(const MatrixXd& x)
{
    const MatrixXd centred = x.rowwise() - x.colwise().mean();
    MatrixXd gram = MatrixXd::Zero(x.cols(), x.cols());
    gram.selfadjointView<Lower>().rankUpdate(centred.transpose());
    gram = gram.selfadjointView<Lower>();
    const SelfAdjointEigenSolver<MatrixXd> solver(gram);
    PcaBasis basis;
    basis.samples = x.rows();
    basis.vectors = solver.eigenvectors().rowwise().reverse();
    const Index count = std::min(x.rows(), x.cols());
    basis.variance = solver.eigenvalues().reverse().head(count).cwiseMax(0.0) / static_cast<double>(std::max<Index>(x.rows() - 1, 1));
    return basis;
}

/** A PCA model with @p components components: its components (rows), their variances and the noise variance. */
struct PcaModel
{
    MatrixXd components;
    VectorXd variance;
    double noise = 0.0;
};

std::optional<PcaModel> pca_model(const PcaBasis& basis, int components)
{
    const Index count = basis.variance.size();
    if (components < 0 || components > count) {
        return std::nullopt;
    }
    PcaModel model;
    model.components = basis.vectors.leftCols(components).transpose();
    model.variance = basis.variance.head(components);
    model.noise = components < count ? basis.variance.tail(count - components).mean() : 0.0;
    return model;
}

/** @return The covariance of sklearn's PCA.get_covariance. */
MatrixXd pca_covariance(const PcaModel& model)
{
    VectorXd diff(model.variance.size());
    for (Index i = 0; i < diff.size(); ++i) {
        diff(i) = model.variance(i) > model.noise ? model.variance(i) - model.noise : 0.0;
    }
    MatrixXd cov = model.components.transpose() * diff.asDiagonal() * model.components;
    cov.diagonal().array() += model.noise;
    return cov;
}

/** @return The precision of sklearn's PCA.get_precision (matrix inversion lemma). */
MatrixXd pca_precision(const PcaModel& model)
{
    const Index p = model.components.cols();
    if (model.components.rows() == 0) {
        return MatrixXd::Identity(p, p) / model.noise;
    }
    if (model.noise == 0.0) {
        return pca_covariance(model).inverse();
    }
    VectorXd diff(model.variance.size());
    for (Index i = 0; i < diff.size(); ++i) {
        diff(i) = model.variance(i) > model.noise ? model.variance(i) - model.noise : 0.0;
    }
    MatrixXd inner = model.components * model.components.transpose() / model.noise;
    inner.diagonal().array() += diff.array().inverse();
    MatrixXd precision = model.components.transpose() * inner.inverse() * model.components;
    precision /= -(model.noise * model.noise);
    precision.diagonal().array() += 1.0 / model.noise;
    return precision;
}

/** The factor analysis model of sklearn.decomposition.FactorAnalysis(svd_method="lapack"). */
struct FactorModel
{
    MatrixXd components; /**< W, n_components x p. */
    VectorXd psi;        /**< The noise variances. */
};

std::optional<FactorModel> factor_model(const MatrixXd& x, int components, int max_iter, double tol)
{
    const Index p = x.cols();
    if (components < 0 || components > p) {
        return std::nullopt;
    }
    const auto n = static_cast<double>(x.rows());
    const MatrixXd centred = x.rowwise() - x.colwise().mean();
    const VectorXd var = centred.colwise().squaredNorm().transpose() / n;
    MatrixXd s = MatrixXd::Zero(p, p);
    s.selfadjointView<Lower>().rankUpdate(centred.transpose());
    s = s.selfadjointView<Lower>();
    s /= n;
    constexpr double small = 1e-12;
    const double llconst = static_cast<double>(p) * std::log(2.0 * std::numbers::pi) + components;
    const Index count = std::min(x.rows(), p);
    FactorModel model;
    VectorXd psi = VectorXd::Ones(p);
    double old = -kInf;
    for (int iter = 0; iter < max_iter; ++iter) {
        const VectorXd sqrtPsi = psi.array().sqrt() + small;
        // The squared singular values of X / (sqrt(psi) sqrt(n)) are the eigenvalues of the whitened covariance
        const MatrixXd whitened = sqrtPsi.cwiseInverse().asDiagonal() * s * sqrtPsi.cwiseInverse().asDiagonal();
        const SelfAdjointEigenSolver<MatrixXd> solver(whitened);
        const VectorXd lambda = solver.eigenvalues().reverse().cwiseMax(0.0);
        const MatrixXd vectors = solver.eigenvectors().rowwise().reverse();
        const VectorXd top = lambda.head(components);
        const double unexplained = count > components ? lambda.segment(components, count - components).sum() : 0.0;
        model.components = (top.array() - 1.0).cwiseMax(0.0).sqrt().matrix().asDiagonal() * vectors.leftCols(components).transpose();
        model.components = model.components * sqrtPsi.asDiagonal();
        double ll = llconst + top.array().log().sum();
        ll += unexplained + psi.array().log().sum();
        ll *= -n / 2.0;
        model.psi = psi;
        if (ll - old < tol) {
            break;
        }
        old = ll;
        psi = (var - model.components.colwise().squaredNorm().transpose()).cwiseMax(small);
        model.psi = psi;
    }
    return model;
}

/** @return The covariance of sklearn's FactorAnalysis.get_covariance. */
MatrixXd factor_covariance(const FactorModel& model)
{
    MatrixXd cov = model.components.transpose() * model.components;
    cov.diagonal() += model.psi;
    return cov;
}

/** @return The precision of sklearn's FactorAnalysis.get_precision (matrix inversion lemma). */
MatrixXd factor_precision(const FactorModel& model)
{
    const Index p = model.psi.size();
    if (model.components.rows() == 0) {
        return model.psi.cwiseInverse().asDiagonal();
    }
    if (model.components.rows() == p) {
        return factor_covariance(model).inverse();
    }
    MatrixXd inner = model.components * model.psi.cwiseInverse().asDiagonal() * model.components.transpose();
    inner.diagonal().array() += 1.0;
    MatrixXd precision = model.components.transpose() * inner.inverse() * model.components;
    for (Index i = 0; i < p; ++i) {
        for (Index j = 0; j < p; ++j) {
            precision(i, j) = precision(i, j) / model.psi(i) / -model.psi(j);
        }
    }
    precision.diagonal() += model.psi.cwiseInverse();
    return precision;
}

/** The number of components chosen by mne.cov._auto_low_rank_model. */
struct LowRankChoice
{
    std::vector<int> candidates;
    std::vector<double> scores;
    int best = 0;
};

/** @return The cross-validated choice of the number of components; none if every score is NaN. */
std::optional<LowRankChoice> auto_low_rank(const MatrixXd& x, std::vector<int> candidates, const std::function<std::optional<double>(int)>& score_of)
{
    if (candidates.empty()) {
        for (int n = 5; n < x.cols(); n += 5) {
            candidates.push_back(n);
        }
    }
    LowRankChoice choice;
    choice.candidates = candidates;
    choice.scores.assign(candidates.size(), kNaN);
    for (std::size_t ii = 0; ii < candidates.size(); ++ii) {
        // A fit that fails (more components than samples) counts as an infinite score, which ends the search
        const double score = score_of(candidates[ii]).value_or(kInf);
        if (std::isinf(score) || score > 0.0) {
            break;
        }
        choice.scores[ii] = score;
        if (ii >= 3 && choice.scores[ii - 2] - choice.scores[ii - 3] < 0.0 && choice.scores[ii - 1] - choice.scores[ii - 2] < 0.0) {
            break;
        }
    }
    std::optional<std::size_t> best;
    for (std::size_t ii = 0; ii < choice.scores.size(); ++ii) {
        if (!std::isnan(choice.scores[ii]) && (!best || choice.scores[ii] > choice.scores[*best])) {
            best = ii;
        }
    }
    if (!best) {
        return std::nullopt;
    }
    choice.best = choice.candidates[*best];
    return choice;
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

std::string_view mne::covariance_method_name(CovarianceMethod method)
{
    return kMethodNames[static_cast<std::size_t>(method)];
}

//=============================================================================================================

std::optional<CovarianceMethod> mne::covariance_method_of(std::string_view name)
{
    for (std::size_t i = 0; i < kMethodNames.size(); ++i) {
        if (kMethodNames[i] == name) {
            return static_cast<CovarianceMethod>(i);
        }
    }
    return std::nullopt;
}

//=============================================================================================================

std::vector<CovarianceMethod> mne::auto_covariance_methods(const CovarianceRank& rank)
{
    std::vector<CovarianceMethod> methods{CovarianceMethod::Shrunk, CovarianceMethod::DiagonalFixed, CovarianceMethod::Empirical};
    if (rank.kind == CovarianceRank::Kind::Full) {
        methods.push_back(CovarianceMethod::FactorAnalysis);
    }
    return methods;
}

//=============================================================================================================

Expected<std::vector<CovarianceEstimate>> mne::estimate_covariance(const MatrixXd& data, const Info& info, const CovarianceEstimation& estimation)
{
    const Index n = data.rows();
    const Index samples = data.cols();
    if (n == 0 || n != static_cast<Index>(info.ch_names.size())) {
        return fail(ErrorCode::InvalidArgument, "{} rows of samples for the {} channels of the measurement info", n, info.ch_names.size());
    }
    if (estimation.methods.empty()) {
        return fail(ErrorCode::InvalidArgument, "no covariance method");
    }
    const bool fullRank = estimation.rank.kind == CovarianceRank::Kind::Full;
    for (const CovarianceMethod method : estimation.methods) {
        if ((method == CovarianceMethod::Pca || method == CovarianceMethod::FactorAnalysis) && !fullRank) {
            return fail(ErrorCode::InvalidArgument, "{} can so far only be used with rank \"full\"", covariance_method_name(method));
        }
    }
    const bool crossValidated = estimation.methods.size() > 1 || std::ranges::any_of(estimation.methods, [](CovarianceMethod m) {
                                    return m == CovarianceMethod::Shrunk || m == CovarianceMethod::Pca || m == CovarianceMethod::FactorAnalysis;
                                });
    if (estimation.cv < 2 || (crossValidated && samples < estimation.cv) || samples < 2) {
        return fail(ErrorCode::InvalidArgument, "{} samples cannot be split into {} folds", samples, estimation.cv);
    }

    // The channel types and the scaling of each channel
    std::vector<std::string> types(static_cast<std::size_t>(n));
    VectorXd scale(n);
    for (Index k = 0; k < n; ++k) {
        std::string type;
        try {
            type = info.channel_type(static_cast<std::int32_t>(k));
        } catch (const std::invalid_argument&) {
            type.clear();
        }
        if (std::ranges::find(kDataTypes, type) == kDataTypes.end()) {
            return fail(ErrorCode::InvalidArgument, "{} is not a data channel", info.ch_names[static_cast<std::size_t>(k)]);
        }
        const auto given = estimation.scalings.find(type);
        scale(k) = given != estimation.scalings.end() ? given->second : default_scaling(type);
        types[static_cast<std::size_t>(k)] = std::move(type);
    }

    // The rank per channel type, MEG combined, as mne.rank._compute_rank
    std::map<std::string, int> rank;
    for (const TypePicks& block : picks_by_type(types, true)) {
        const auto m = static_cast<int>(block.picks.size());
        if (const auto given = estimation.rank.ranks.find(block.type); given != estimation.rank.ranks.end()) {
            if (given->second > m) {
                return fail(ErrorCode::InvalidArgument, "rank[\"{}\"]={} exceeds the number of channels ({})", block.type, given->second, m);
            }
            rank[block.type] = given->second;
            continue;
        }
        StringList names;
        for (const Index k : block.picks) {
            names.push_back(info.ch_names[static_cast<std::size_t>(k)]);
        }
        int projectors = 0;
        const MatrixXd proj = projector_of(info.projs, names, projectors);
        if (estimation.rank.kind == CovarianceRank::Kind::Full) {
            rank[block.type] = m;
        } else if (estimation.rank.kind == CovarianceRank::Kind::Info) {
            rank[block.type] = m - projectors;
        } else {
            MatrixXd x(m, samples);
            for (int i = 0; i < m; ++i) {
                x.row(i) = data.row(block.picks[static_cast<std::size_t>(i)]);
            }
            if (projectors > 0) {
                x = (proj * x).eval();
            }
            for (int i = 0; i < m; ++i) {
                x.row(i) *= scale(block.picks[static_cast<std::size_t>(i)]);
            }
            const VectorXd s = BDCSVD<MatrixXd>(x).singularValues();
            const double tol = static_cast<double>(s.size()) * s.maxCoeff() * kEps;
            rank[block.type] = static_cast<int>((s.array() > tol).count());
        }
    }

    // The scaled samples (samples x channels, as scikit-learn takes them) and their subspace of that rank, as
    // mne.cov._smart_eigh(proj_subspace=True)
    MatrixXd scaled = data.transpose();
    for (Index k = 0; k < n; ++k) {
        scaled.col(k) *= scale(k);
    }
    int totalRank = 0;
    for (const auto& [type, r] : rank) {
        totalRank += r;
    }
    MatrixXd eigvec = MatrixXd::Identity(n, n);
    std::vector<bool> mask(static_cast<std::size_t>(n), true);
    if (totalRank != n) {
        MatrixXd c = MatrixXd::Zero(n, n);
        c.selfadjointView<Lower>().rankUpdate(scaled.transpose());
        c = c.selfadjointView<Lower>();
        int projectors = 0;
        const MatrixXd proj = projector_of(info.projs, info.ch_names, projectors);
        if (projectors > 0) {
            c = (proj * c * proj.transpose()).eval();
        }
        eigvec.setZero();
        for (const TypePicks& block : picks_by_type(types, true)) {
            const auto m = static_cast<Index>(block.picks.size());
            const auto found = rank.find(block.type);
            const int thisRank = found != rank.end() ? found->second : rank["meg"];
            const SelfAdjointEigenSolver<MatrixXd> solver(submatrix(c, block.picks));
            // MNE keeps the largest thisRank eigenvectors (all of them for a rank of 0, as eig[:-0] is empty)
            const Index dropped = thisRank <= 0 || thisRank >= m ? 0 : m - thisRank;
            MatrixXd p = MatrixXd::Identity(m, m);
            p.noalias() -= solver.eigenvectors().leftCols(dropped) * solver.eigenvectors().leftCols(dropped).transpose();
            const SelfAdjointEigenSolver<MatrixXd> subspace(p);
            for (Index i = 0; i < m; ++i) {
                const Index row = block.picks[static_cast<std::size_t>(i)];
                mask[static_cast<std::size_t>(row)] = i >= dropped;
                for (Index j = 0; j < m; ++j) {
                    eigvec(row, block.picks[static_cast<std::size_t>(j)]) = subspace.eigenvectors()(j, i);
                }
            }
        }
    }
    std::vector<Index> used;
    for (Index k = 0; k < n; ++k) {
        if (mask[static_cast<std::size_t>(k)]) {
            used.push_back(k);
        }
    }
    const auto dim = static_cast<Index>(used.size());
    MatrixXd basis(dim, n);
    for (Index c = 0; c < dim; ++c) {
        basis.row(c) = eigvec.row(used[static_cast<std::size_t>(c)]);
    }
    const MatrixXd x = scaled * basis.transpose();

    // The channel types of the subspace as MNE maps them: np.searchsorted(used, picks)
    std::vector<TypePicks> subPicks;
    for (TypePicks block : picks_by_type(types, false)) {
        for (Index& pick : block.picks) {
            pick = std::min<Index>(std::ranges::lower_bound(used, pick) - used.begin(), dim - 1);
        }
        subPicks.push_back(std::move(block));
    }
    std::vector<std::string> subTypes(static_cast<std::size_t>(dim));
    for (Index c = 0; c < dim; ++c) {
        subTypes[static_cast<std::size_t>(c)] = types[static_cast<std::size_t>(used[static_cast<std::size_t>(c)])];
    }
    const auto diagonal_fixed = [&estimation, &subTypes](const MatrixXd& train) {
        MatrixXd cov = empirical(train);
        cov = (0.5 * (cov + cov.transpose())).eval();
        for (const TypePicks& block : picks_by_type(subTypes, false)) {
            const auto given = estimation.params.diagonal_fixed.find(block.type);
            const double reg = given != estimation.params.diagonal_fixed.end() ? given->second : 0.1;
            if (reg == 0.0) {
                continue;
            }
            double sigma = 0.0;
            for (const Index k : block.picks) {
                sigma += cov(k, k);
            }
            sigma /= static_cast<double>(block.picks.size());
            for (const Index k : block.picks) {
                cov(k, k) += reg * sigma;
            }
        }
        return cov;
    };

    std::vector<CovarianceEstimate> estimates;
    for (const CovarianceMethod method : estimation.methods) {
        CovarianceEstimate estimate;
        estimate.rank = rank;
        MatrixXd cov;
        PrecisionOf precision_of;
        std::vector<TypeShrinkage> shrinkages;
        const auto per_type = [&](const std::function<double(const MatrixXd&)>& shrinkage_of) {
            for (const TypePicks& block : subPicks) {
                shrinkages.push_back(TypeShrinkage{block.type, shrinkage_of(columns(x, block.picks)), block.picks});
            }
        };
        switch (method) {
            case CovarianceMethod::Empirical:
                cov = empirical(x);
                precision_of = [](const MatrixXd& train) -> std::optional<MatrixXd> {
                    return pinvh(empirical(train));
                };
                break;
            case CovarianceMethod::DiagonalFixed:
                cov = diagonal_fixed(x);
                precision_of = [&diagonal_fixed](const MatrixXd& train) -> std::optional<MatrixXd> {
                    return pinvh(diagonal_fixed(train));
                };
                break;
            case CovarianceMethod::Shrinkage: {
                std::vector<Index> all(static_cast<std::size_t>(dim));
                for (Index c = 0; c < dim; ++c) {
                    all[static_cast<std::size_t>(c)] = c;
                }
                shrinkages.push_back(TypeShrinkage{"all", estimation.params.shrinkage, std::move(all)});
                break;
            }
            case CovarianceMethod::Shrunk: {
                std::vector<double> grid = estimation.params.shrunk;
                if (grid.empty()) {
                    for (int i = 0; i < 30; ++i) {
                        grid.push_back(std::pow(10.0, -4.0 + 4.0 * i / 29.0));
                    }
                }
                per_type([&grid, &estimation](const MatrixXd& picked) { return shrunk_grid_search(picked, grid, estimation.cv); });
                break;
            }
            case CovarianceMethod::LedoitWolf:
                per_type(ledoit_wolf_shrinkage);
                break;
            case CovarianceMethod::Oas:
                per_type(oas_shrinkage);
                break;
            case CovarianceMethod::Pca: {
                std::vector<PcaBasis> folds;
                for (const auto& [first, count] : kfold(x.rows(), estimation.cv)) {
                    folds.push_back(pca_basis(rows_except(x, first, count)));
                }
                const std::optional<LowRankChoice> choice = auto_low_rank(x, estimation.params.pca, [&](int components) -> std::optional<double> {
                    double sum = 0.0;
                    std::size_t f = 0;
                    for (const auto& [first, count] : kfold(x.rows(), estimation.cv)) {
                        const std::optional<PcaModel> model = pca_model(folds[f++], components);
                        if (!model) {
                            return std::nullopt;
                        }
                        sum += gaussian_loglik(pca_precision(*model), x.middleRows(first, count));
                    }
                    return sum / static_cast<double>(folds.size());
                });
                if (!choice) {
                    return fail(ErrorCode::InvalidArgument, "every pca score is NaN");
                }
                const std::optional<PcaModel> model = pca_model(pca_basis(x), choice->best);
                if (!model) {
                    return fail(ErrorCode::InvalidArgument, "pca with {} components does not fit {} samples", choice->best, x.rows());
                }
                cov = pca_covariance(*model);
                const int best = choice->best;
                precision_of = [best](const MatrixXd& train) -> std::optional<MatrixXd> {
                    const std::optional<PcaModel> fitted = pca_model(pca_basis(train), best);
                    return fitted ? std::optional<MatrixXd>(pca_precision(*fitted)) : std::nullopt;
                };
                estimate.n_components = choice->candidates;
                estimate.scores = choice->scores;
                estimate.best_n_components = best;
                break;
            }
            case CovarianceMethod::FactorAnalysis: {
                const int maxIter = estimation.params.factor_analysis_max_iter;
                const double tol = estimation.params.factor_analysis_tol;
                const auto precision_with = [maxIter, tol](int components) {
                    return [components, maxIter, tol](const MatrixXd& train) -> std::optional<MatrixXd> {
                        const std::optional<FactorModel> fitted = factor_model(train, components, maxIter, tol);
                        return fitted ? std::optional<MatrixXd>(factor_precision(*fitted)) : std::nullopt;
                    };
                };
                const std::optional<LowRankChoice> choice = auto_low_rank(x, estimation.params.factor_analysis, [&](int components) {
                    return cross_val(x, estimation.cv, precision_with(components));
                });
                if (!choice) {
                    return fail(ErrorCode::InvalidArgument, "every factor_analysis score is NaN");
                }
                const std::optional<FactorModel> model = factor_model(x, choice->best, maxIter, tol);
                if (!model) {
                    return fail(ErrorCode::InvalidArgument, "factor_analysis with {} factors does not fit", choice->best);
                }
                cov = factor_covariance(*model);
                precision_of = precision_with(choice->best);
                estimate.n_components = choice->candidates;
                estimate.scores = choice->scores;
                estimate.best_n_components = choice->best;
                break;
            }
        }
        if (!shrinkages.empty()) {
            cov = shrunk_fit(x, shrinkages);
            precision_of = [shrinkages](const MatrixXd& train) -> std::optional<MatrixXd> {
                return pinvh(shrunk_fit(train, shrinkages));
            };
            for (const TypeShrinkage& block : shrinkages) {
                estimate.shrinkage.emplace_back(block.type, block.shrinkage);
            }
        }
        if (estimation.methods.size() > 1) {
            estimate.loglik = cross_val(x, estimation.cv, precision_of);
        }
        // Back to the channels, the bias of 1 / n undone, the scaling undone
        MatrixXd full = basis.transpose() * cov * basis;
        full *= static_cast<double>(samples) / static_cast<double>(std::max<Index>(samples - 1, 1));
        for (Index i = 0; i < n; ++i) {
            for (Index j = 0; j < n; ++j) {
                full(i, j) /= scale(i) * scale(j);
            }
        }
        estimate.method = method;
        estimate.data = std::move(full);
        estimate.nfree = static_cast<int>(samples - 1);
        estimates.push_back(std::move(estimate));
    }
    // Best log-likelihood first, as compute_covariance sorts them (a stable sort)
    std::ranges::stable_sort(estimates, [](const CovarianceEstimate& a, const CovarianceEstimate& b) {
        return a.loglik.value_or(-kInf) > b.loglik.value_or(-kInf);
    });
    return estimates;
}
