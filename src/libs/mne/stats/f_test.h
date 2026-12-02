//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     f_test.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    One-way ANOVA F-test with exact p-values for comparing two or more independent groups.
 *
 * Provides a one-way ANOVA on a list of @c k matrices, each holding
 * @c n_g observations of the same set of variables. For each variable
 * (column) the routine partitions the total sum-of-squares into the
 * between-group and within-group components and forms
 * @f$F = \mathrm{MS}_\text{between} / \mathrm{MS}_\text{within}@f$ with
 * @c k-1 numerator and @c N-k denominator degrees of freedom, where
 * @c N = sum of all @c n_g.
 *
 * The null hypothesis is equality of the group means; the alternative is
 * that at least one group mean differs. P-values come from the exact F
 * CDF expressed via the regularised incomplete beta function that
 * @ref mne::TTest already exposes, so the two test families
 * remain numerically consistent. The F-statistic is also the natural
 * cluster-forming statistic for @ref mne::ClusterPermutationTest::fTestPermutationTest.
 *
 * Reference: Fisher (1925), Statistical Methods for Research Workers,
 * chapter 7.
 */

#ifndef STATS_F_TEST_H
#define STATS_F_TEST_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stats_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Provides F-test / one-way ANOVA implementation. The test returns an FTest that holds its F-statistics, p-values
 * and degrees of freedom, as mne.stats.f_oneway returns F and p.
 *
 * @brief One-way ANOVA F-test with exact p-values via the regularised incomplete beta function.
 *
 * @snippet ex_stats/main.cpp f_test_usage
 */
class STATSSHARED_EXPORT FTest
{
public:
    //=========================================================================================================
    /**
     * One-way ANOVA F-test.
     *
     * @param[in] groups  Vector of matrices, each n_observations x n_variables.
     *
     * @return FTest with F-statistics, p-values, and degrees of freedom.
     */
    static FTest oneWay(const std::vector<Eigen::MatrixXd>& groups);

    //=========================================================================================================
    /**
     * Compute the CDF of the F-distribution using the regularized incomplete beta function.
     *
     * @param[in] f    The F-value.
     * @param[in] df1  Numerator degrees of freedom.
     * @param[in] df2  Denominator degrees of freedom.
     *
     * @return The probability P(F <= f).
     */
    static double fCdf(double f, int df1, int df2);

    //=========================================================================================================
    // Results, set by the static functions that run the test

    Eigen::MatrixXd matFstat; /**< F-statistics. */
    Eigen::MatrixXd matPval;  /**< p-values. */
    int dfBetween = 0;        /**< Between-groups degrees of freedom. */
    int dfWithin = 0;         /**< Within-groups degrees of freedom. */
};

} // namespace mne

#endif // STATS_F_TEST_H
