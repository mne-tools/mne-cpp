//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     t_test.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Frequentist Student's t-tests with exact p-values via the regularised incomplete beta function.
 *
 * Provides the three single-sample / paired / two-sample independent
 * variants of Student's t-test that the rest of mne_stats needs. All three
 * test the null hypothesis that the mean (or mean difference) equals
 * @c mu, with the alternative selected via @ref mne::TestTail
 * (left, right, both). The statistic is the textbook
 * @f$t = (\bar{x}-\mu) / (s/\sqrt{n})@f$ with @c n-1 / @c n-1 / @c n_A+n_B-2
 * degrees of freedom; columns of the input matrix are tested in parallel
 * so a (n_obs x n_features) array produces a single row of t-values and
 * p-values in one call.
 *
 * The p-value is computed from the exact Student-t CDF, evaluated via
 * the regularised incomplete beta function @f$I_x(a,b)@f$ with the
 * Lentz continued-fraction recursion of Numerical Recipes 6.4; no
 * normal-approximation fallback is used. The CDF and incomplete-beta
 * routines are exposed as @c public so @ref mne::FTest can reuse
 * them for its F-distribution implementation.
 *
 * References: Student (1908), Biometrika 6(1); Press et al., Numerical
 * Recipes 3rd ed., section 6.4.
 */

#ifndef STATS_T_TEST_H
#define STATS_T_TEST_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stats_global.h"
#include "stats_types.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Provides t-test implementations: one-sample, paired, and independent two-sample. Each test returns a TTest that
 * holds its t-statistics, p-values and degrees of freedom, as mne.stats.ttest_1samp_no_p returns t.
 *
 * @brief One-sample, paired and independent two-sample Student t-tests with exact p-values via the regularised incomplete beta function.
 *
 * @snippet ex_stats/main.cpp t_test_usage
 */
class STATSSHARED_EXPORT TTest
{
public:
    //=========================================================================================================
    /**
     * One-sample t-test. Each column of data is tested against mu.
     *
     * @param[in] data   Matrix of observations (rows = observations, cols = variables).
     * @param[in] mu     Hypothesized mean (default 0.0).
     * @param[in] tail   Tail type for the test.
     *
     * @return TTest with t-statistics, p-values, and degrees of freedom.
     */
    static TTest oneSample(const Eigen::MatrixXd& data,
                           double mu = 0.0,
                           TestTail tail = TestTail::Both);

    //=========================================================================================================
    /**
     * Paired t-test. Tests dataA - dataB against 0.
     *
     * @param[in] dataA  Matrix of observations for condition A.
     * @param[in] dataB  Matrix of observations for condition B (same dimensions as dataA).
     * @param[in] tail   Tail type for the test.
     *
     * @return TTest with t-statistics, p-values, and degrees of freedom.
     */
    static TTest paired(const Eigen::MatrixXd& dataA,
                        const Eigen::MatrixXd& dataB,
                        TestTail tail = TestTail::Both);

    //=========================================================================================================
    /**
     * Independent two-sample t-test.
     *
     * @param[in] dataA  Matrix of observations for group A (rows = observations, cols = variables).
     * @param[in] dataB  Matrix of observations for group B (same number of columns as dataA).
     * @param[in] tail   Tail type for the test.
     *
     * @return TTest with t-statistics, p-values, and degrees of freedom.
     */
    static TTest independent(const Eigen::MatrixXd& dataA,
                             const Eigen::MatrixXd& dataB,
                             TestTail tail = TestTail::Both);

    //=========================================================================================================
    /**
     * One-sample sign-flip permutation t-test with max-statistic correction, as
     * mne.stats.permutation_t_test. Every column is tested against 0; the p-values compare each t
     * with the distribution of the maximum |t| over all columns.
     *
     * @param[in] data           Observations (rows = samples, cols = tests).
     * @param[in] nPermutations  Number of permutations including the observed data; when it exceeds the
     *                           number of distinct sign flips, all of them are used (exact test).
     * @param[in] tail           Tail type for the test.
     * @param[in] seed           Seed for the random subset of sign flips.
     *
     * @return TTest with t-statistics (1 x n_tests), corrected p-values and n - 1 degrees of freedom.
     */
    static TTest permutation(const Eigen::MatrixXd& data,
                             int nPermutations = 10000,
                             TestTail tail = TestTail::Both,
                             unsigned int seed = 0);

    //=========================================================================================================
    /**
     * Compute the CDF of the t-distribution using the regularized incomplete beta function.
     *
     * @param[in] t   The t-value.
     * @param[in] df  Degrees of freedom.
     *
     * @return The probability P(T <= t).
     */
    static double tCdf(double t, int df);

    //=========================================================================================================
    /**
     * Regularized incomplete beta function I_x(a, b).
     * Public because it is also used by FTest.
     *
     * @param[in] x   Upper integration limit in [0, 1].
     * @param[in] a   First shape parameter (positive).
     * @param[in] b   Second shape parameter (positive).
     * @return I_x(a, b) in [0, 1]; 0 for x at or below 0 and 1 for x at or above 1.
     */
    static double regularizedBeta(double x, double a, double b);

    //=========================================================================================================
    // Results, set by the static functions that run the test

    Eigen::MatrixXd matTstat; /**< t-statistics (same shape as input columns). */
    Eigen::MatrixXd matPval;  /**< p-values. */
    int degreesOfFreedom = 0; /**< Degrees of freedom. */

private:
    //=========================================================================================================
    /**
     * Continued fraction expansion for regularized incomplete beta function.
     */
    static double betaCf(double x, double a, double b);

    //=========================================================================================================
    /**
     * Log of the Beta function: ln(B(a,b)) = lnGamma(a) + lnGamma(b) - lnGamma(a+b).
     */
    static double logBeta(double a, double b);

    //=========================================================================================================
    /**
     * Convert t-statistic and df to a p-value based on tail type.
     */
    static double tToPval(double t, int df, TestTail tail);
};

} // namespace mne

#endif // STATS_T_TEST_H
