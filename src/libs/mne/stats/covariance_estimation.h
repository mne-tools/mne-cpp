//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     covariance_estimation.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The noise covariance estimators of mne.compute_covariance(method=...): empirical, diagonal_fixed,
 *           shrinkage, shrunk, ledoit_wolf, oas, pca, factor_analysis and auto, with the rank handling, the scaling
 *           per channel type and the cross-validated log-likelihood MNE-Python selects the best estimator by.
 *
 * estimate_covariance() does what MNE-Python's _compute_covariance_auto does with the samples of the epochs:
 *
 * 1. The data are scaled per channel type (mag 1e15, grad 1e13, eeg 1e6, as mne.cov._scaled_array).
 * 2. The rank per channel type (MEG combined) is estimated from the projected data (rank=None), taken from the
 *    projectors (rank="info"), the number of channels (rank="full") or given; the data are reduced to the subspace
 *    of that rank as mne.cov._smart_eigh(proj_subspace=True) does.
 * 3. Each method is fitted in the subspace as its scikit-learn counterpart (EmpiricalCovariance, ShrunkCovariance in
 *    a GridSearchCV per channel type, LedoitWolf, OAS, PCA and FactorAnalysis with the number of components chosen by
 *    cross-validation) and, with more than one method, scored by the mean Gaussian log-likelihood of the held-out
 *    folds of a 3-fold KFold (mne.cov._gaussian_loglik_scorer).
 * 4. The covariance is projected back, the bias undone (n / (n - 1)) and the scaling undone.
 *
 * The estimates come back sorted by their log-likelihood, best first, as compute_covariance(return_estimators=True);
 * the first is what compute_covariance returns.
 *
 * Where MNE-Python's result depends on its linear algebra library: when the rank is below the number of channels
 * (projectors), MNE-Python fits the estimators on an orthonormal basis of the subspace that is an arbitrary rotation
 * (the eigenvectors of a projection, whose eigenvalue is 1 for all of them) and assigns the shrinkage of a channel
 * type to basis vectors by their position. The empirical covariance does not depend on that basis; shrunk,
 * ledoit_wolf, oas and diagonal_fixed do, by about 1 % (MNE-Python with scipy's two LAPACK drivers differs by 0.8 % in
 * the shrunk covariance of the sample data). Here the basis is the one Eigen's eigensolver gives for the same
 * projection. With rank="full" or data of full rank no such basis is chosen and every method equals MNE-Python.
 * pca and factor_analysis are fitted exactly (scikit-learn's svd_solver="full" and svd_method="lapack"); MNE-Python's
 * defaults use randomized SVDs for large data, which approximate them.
 */

#ifndef STATS_COVARIANCE_ESTIMATION_H
#define STATS_COVARIANCE_ESTIMATION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stats_global.h"

#include <mne/base/error.h>
#include <mne/core/info.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief A method of mne.compute_covariance.
 *
 * @since 3.0.0
 */
enum class CovarianceMethod
{
    Empirical,     /**< The sample covariance, "empirical". */
    DiagonalFixed, /**< A fraction of the mean variance of each channel type added to its diagonal, "diagonal_fixed". */
    Shrinkage,     /**< Shrunk towards the mean variance with a fixed coefficient, "shrinkage". */
    Shrunk,        /**< Shrunk per channel type with the coefficient of the best cross-validated log-likelihood, "shrunk". */
    LedoitWolf,    /**< Shrunk per channel type with the Ledoit-Wolf coefficient, "ledoit_wolf". */
    Oas,           /**< Shrunk per channel type with the Oracle Approximating Shrinkage coefficient, "oas". */
    Pca,           /**< Probabilistic PCA of the cross-validated number of components, "pca" (rank "full" only). */
    FactorAnalysis /**< Factor analysis of the cross-validated number of factors, "factor_analysis" (rank "full" only). */
};

//=============================================================================================================
/**
 * @return The name of @p method as mne.compute_covariance takes it, e.g. "ledoit_wolf".
 *
 * @param[in] method    The method.
 *
 * @since 3.0.0
 */
[[nodiscard]] STATSSHARED_EXPORT std::string_view covariance_method_name(CovarianceMethod method);

//=============================================================================================================
/**
 * @return The method named @p name as mne.compute_covariance names it; none for an unknown name (and for "auto",
 *         which is a list: auto_covariance_methods()).
 *
 * @param[in] name      The name, e.g. "shrunk".
 *
 * @since 3.0.0
 */
[[nodiscard]] STATSSHARED_EXPORT std::optional<CovarianceMethod> covariance_method_of(std::string_view name);

//=============================================================================================================
/**
 * @brief The rank of mne.compute_covariance(rank=...): estimated from the data (None), from the projectors
 * ("info"), the number of channels ("full"), each optionally given per channel type ("meg", "mag", "grad", "eeg").
 *
 * @since 3.0.0
 */
struct CovarianceRank
{
    /** How the rank of a channel type without a given one is found. */
    enum class Kind
    {
        Estimated, /**< From the singular values of the projected, scaled data (rank=None). */
        Info,      /**< The number of channels less the projectors (rank="info"; no Maxwell filter rank is read). */
        Full       /**< The number of channels (rank="full"). */
    };

    Kind kind = Kind::Estimated;      /**< How a rank not given is found. */
    std::map<std::string, int> ranks; /**< The rank given per channel type ("meg" for magnetometers and gradiometers together). */
};

//=============================================================================================================
/**
 * @return The methods of method="auto" for @p rank: shrunk, diagonal_fixed, empirical and, with rank "full",
 *         factor_analysis.
 *
 * @param[in] rank      The rank.
 *
 * @since 3.0.0
 */
[[nodiscard]] STATSSHARED_EXPORT std::vector<CovarianceMethod> auto_covariance_methods(const CovarianceRank& rank);

//=============================================================================================================
/**
 * @brief The method_params of mne.compute_covariance; empty lists stand for MNE-Python's defaults.
 *
 * @since 3.0.0
 */
struct CovarianceMethodParams
{
    std::map<std::string, double> diagonal_fixed; /**< diagonal_fixed: the fraction per channel type; 0.1 for a type not named. */
    double shrinkage = 0.1;                       /**< shrinkage: the coefficient. */
    std::vector<double> shrunk;                   /**< shrunk: the coefficients to try; empty for np.logspace(-4, 0, 30). */
    std::vector<int> pca;                         /**< pca: the numbers of components to try; empty for 5, 10, ... below the rank. */
    std::vector<int> factor_analysis;             /**< factor_analysis: the numbers of factors to try; empty for 5, 10, ... below the rank. */
    int factor_analysis_max_iter = 1000;          /**< factor_analysis: the most iterations of a fit, as scikit-learn. */
    double factor_analysis_tol = 1e-2;            /**< factor_analysis: the change of the log-likelihood a fit stops at, as scikit-learn. */
};

//=============================================================================================================
/**
 * @brief The arguments of mne.compute_covariance that choose the estimator.
 *
 * @since 3.0.0
 */
struct CovarianceEstimation
{
    std::vector<CovarianceMethod> methods{CovarianceMethod::Empirical}; /**< The methods; with more than one the best by cross-validation. */
    CovarianceMethodParams params;                                      /**< Their parameters. */
    int cv = 3;                                                         /**< The folds of the KFold cross-validation. */
    std::map<std::string, double> scalings;                             /**< The scaling per channel type; mag 1e15, grad 1e13, eeg 1e6 for those not named. */
    CovarianceRank rank;                                                /**< The rank. */
};

//=============================================================================================================
/**
 * @brief The covariance one method estimates, with what it chose.
 *
 * @since 3.0.0
 */
struct CovarianceEstimate
{
    CovarianceMethod method = CovarianceMethod::Empirical; /**< The method. */
    Eigen::MatrixXd data;                                  /**< The covariance, the channels of the info x the channels. */
    std::optional<double> loglik;                          /**< Its mean cross-validated log-likelihood, as cov["loglik"]; none for one method. */
    int nfree = 0;                                         /**< The degrees of freedom, the number of samples less one. */
    std::map<std::string, int> rank;                       /**< The rank per channel type ("meg" for MEG combined) of the subspace. */
    std::vector<std::pair<std::string, double>> shrinkage; /**< shrunk, ledoit_wolf, oas, shrinkage: the coefficient per channel type. */
    std::vector<int> n_components;                         /**< pca, factor_analysis: the numbers of components tried. */
    std::vector<double> scores;                            /**< pca, factor_analysis: their cross-validated log-likelihood, NaN if not tried. */
    int best_n_components = 0;                             /**< pca, factor_analysis: the number chosen. */
};

//=============================================================================================================
/**
 * Estimates the noise covariance of samples by each method of @p estimation, as mne.compute_covariance(epochs,
 * method, method_params, cv, scalings, rank, return_estimators=True) does with the samples of the epochs.
 *
 * @param[in] data          The samples, the channels of @p info x samples (the time windows of the epochs one after
 *                          the other, each event id after the other, as mne.compute_covariance concatenates them).
 * @param[in] info          The measurement info of the rows: good data channels only, the projectors the data were
 *                          projected with (active or not, each counts for the rank).
 * @param[in] estimation    The methods and their parameters.
 *
 * @return The estimates, best log-likelihood first; an error for a method that needs rank "full" (pca,
 *         factor_analysis) with another rank, a rank above the number of channels, too few samples for the folds,
 *         or a channel that is not of a data type.
 *
 * @since 3.0.0
 */
[[nodiscard]] STATSSHARED_EXPORT Expected<std::vector<CovarianceEstimate>> estimate_covariance(const Eigen::MatrixXd& data,
                                                                                               const Info& info,
                                                                                               const CovarianceEstimation& estimation);

} // namespace mne

#endif // STATS_COVARIANCE_ESTIMATION_H
