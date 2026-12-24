//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     multiple_comparison_correction.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Family-wise error and false-discovery-rate corrections for mass-univariate p-value maps.
 *
 * Provides the three multiple-comparison adjustments most commonly
 * reported in M/EEG papers: classical Bonferroni
 * (@f$p^* = \min(np, 1)@f$), the Holm-Bonferroni step-down procedure
 * that is no more conservative than Bonferroni while controlling
 * the family-wise error rate under arbitrary dependence, and the
 * Benjamini-Hochberg FDR step-up procedure that controls the expected
 * proportion of false discoveries rather than the probability of any.
 *
 * The Benjamini-Yekutieli variant allows arbitrary dependence. Cluster-based
 * correction for spatially structured data lives in @ref mne::ClusterPermutationTest.
 *
 * References: Holm (1979), Scandinavian Journal of Statistics 6(2);
 * Benjamini & Hochberg (1995), JRSS-B 57(1); Benjamini & Yekutieli (2001),
 * Annals of Statistics 29(4).
 */

#ifndef STATS_MULTIPLE_COMPARISON_CORRECTION_H
#define STATS_MULTIPLE_COMPARISON_CORRECTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "stats_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cstdint>
#include <span>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Family-wise error and false discovery rate adjustments for one family of tests.
 *
 * Supply the entire family as a contiguous sequence. Corrected values and optional rejection
 * masks keep the original indices, including ties. For a channel-by-time map, use the same
 * storage order and dimensions to interpret the results. An empty family gives empty outputs.
 * All methods throw std::invalid_argument for non-finite probabilities or values outside [0, 1],
 * including the significance level.
 *
 * @snippet ex_stats/main.cpp multiple_comparison_correction_usage
 */
class STATSSHARED_EXPORT MultipleComparisonCorrection
{
public:
    //=========================================================================================================
    /**
     * One byte per hypothesis in input order: 1 for rejection, 0 otherwise.
     * @since 3.0.0
     */
    using RejectMask = std::vector<std::uint8_t>;

    /**
     * Dependence assumed by the FDR correction (mne's method "indep" / "negcorr").
     */
    enum class FdrMethod
    {
        Independent,         /**< Benjamini-Hochberg: independent or positively correlated tests. */
        NegativelyCorrelated /**< Benjamini-Yekutieli: arbitrary dependence. */
    };

    //=========================================================================================================
    /**
     * Bonferroni correction as mne.stats.bonferroni_correction: corrected_p = min(p * n, 1.0).
     *
     * @param[in]  pValues  Raw p-values.
     * @param[in]  alpha    Significance level for @p reject.
     * @param[out] reject   If not null, receives corrected_p < alpha.
     *
     * @return Corrected p-values in input order.
     * @since 3.0.0
     */
    static std::vector<double> bonferroni(std::span<const double> pValues, double alpha = 0.05, RejectMask* reject = nullptr);

    //=========================================================================================================
    /**
     * Holm-Bonferroni step-down correction.
     *
     * @param[in] pValues  Raw p-values.
     *
     * @return Corrected p-values in input order.
     * @since 3.0.0
     */
    [[nodiscard]] static std::vector<double> holmBonferroni(std::span<const double> pValues);

    //=========================================================================================================
    /**
     * False Discovery Rate correction as mne.stats.fdr_correction.
     *
     * @param[in]  pValues  Raw p-values.
     * @param[in]  alpha    False discovery rate for @p reject.
     * @param[in]  method   Benjamini-Hochberg or Benjamini-Yekutieli.
     * @param[out] reject   If not null, rejects through the last rank strictly below its threshold.
     *
     * @return Corrected p-values in input order.
     * @since 3.0.0
     */
    static std::vector<double> fdr(std::span<const double> pValues,
                                   double alpha = 0.05,
                                   FdrMethod method = FdrMethod::Independent,
                                   RejectMask* reject = nullptr);
};

} // namespace mne

#endif // STATS_MULTIPLE_COMPARISON_CORRECTION_H
