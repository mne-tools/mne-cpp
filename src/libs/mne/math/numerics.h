//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     numerics.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    General numerical helpers: GCD, log2, histogram binning, baseline rescaling, sparsity tests.
 *
 * @ref mne::Numerics groups the scalar / per-vector numerical
 * primitives that almost every other library needs but that have no
 * natural home in Eigen or @ref mne::Linalg "Linalg": the Euclidean GCD,
 * integer log2 and @c nchoose2 combinatorics used to size connectivity
 * containers, the sparsity heuristic that decides whether a dense
 * vector should be promoted to an Eigen sparse matrix, fixed-width
 * histogram binning over arbitrary ranges, and the @c rescale routine
 * that applies the standard MNE baseline corrections
 * ("logratio", "ratio", "zscore", "mean", "percent") in-place.
 *
 * @c rescale is the most important entry point: it locates the
 * (a, b) baseline window in @p times via @c std::lower_bound, computes
 * the per-row baseline summary in @c O(m*n_b), and applies the chosen
 * transform in @c O(m*n) with no allocation. The same routine is used
 * by DISP, EVOKED averaging and the source-estimate pipelines so
 * results stay byte-identical regardless of which front-end produced
 * the data.
 */

#ifndef NUMERICS_H
#define NUMERICS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "matrix.h"
#include <mne/base/realtime.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <string_view>
#include <utility>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Static numerical helpers: integer GCD and log2, @c nchoose2,
 * sparsity test, fixed-width histogram binning and time-series
 * baseline rescaling shared across mne_math, DISP and the evoked /
 * source-estimate pipelines.
 *
 * @brief Static scalar/per-vector numerical helpers (GCD, log2, histograms, baseline rescaling).
 *
 * @snippet ex_math/main.cpp numerics_rescale
 */
class MATHSHARED_EXPORT Numerics
{
public:
    //=========================================================================================================
    /**
     * Destroys the Numerics object.
     */
    ~Numerics() = default;

    //=========================================================================================================
    /**
     * Finds the Greatest Common Divisor (GCD) of two integer values.
     *
     * @param[in] iA    First input integer.
     * @param[in] iB    Second input integer.
     *
     * @return The Greatest Common Divisor (GCD) of iA and iB.
     */
    static int gcd(int iA, int iB);

    //=========================================================================================================
    /**
     * Determines if a given data (stored as vector v) are representing a sparse matrix.
     *
     * @param[in] v      Data to be tested.
     *
     * @return true if sparse, false otherwise.
     */
    static bool issparse(VectorView<const double> v);

    //=========================================================================================================
    /**
     * Calculates the combination of n over 2 (nchoosek(n,2)).
     *
     * @param[in] n  The number of elements which should be combined with each other (n over 2).
     *
     * @return The number of combinations.
     */
    static int nchoose2(int n);

    //=========================================================================================================
    /**
     * Value a chi^2 variable exceeds with probability @p p (@c scipy.stats.chi2.isf).
     *
     * @param[in] p     Upper-tail probability.
     * @param[in] dof   Degrees of freedom.
     *
     * @return The quantile.
     */
    static double chi2Isf(double p, int dof);

    //=========================================================================================================
    /**
     * Rescale (baseline correct) data.
     *
     * @param[in,out] data       Data matrix (m x n_time).
     * @param[in] times          Time instants in seconds.
     * @param[in] baseline       If baseline is (a, b) the interval is between "a (s)" and "b (s)".
     *                           If a and b are equal, use interval between the beginning of the data and time 0.
     * @param[in] mode           Baseline correction mode:
     *                           "logratio" | "ratio" | "zscore" | "mean" | "percent".
     *
     * @return True on success; false without modifying data for invalid mode, shape or an empty baseline.
     * @since 3.0.0
     */
    static bool rescale(MatrixView<double> data, VectorView<const float> times, std::pair<float, float> baseline,
                        std::string_view mode) noexcept MNE_NONBLOCKING;

    /**
     * @param[in] d Input value.
     * @return The base-two logarithm of d.
     */
    template<typename T>
    static double log2(T d)
    {
        return std::log(d) / std::log(2);
    }

    /**
     * Count nonzero samples in equal-width bins, including the right edge in the last bin. A pair of zero
     * limits derives the range from the samples, optionally symmetric about zero. The output holds one more
     * edge than count. Empty input or a nonpositive bin count leaves both outputs unchanged.
     * @param[in] samples Values to bin.
     * @param[in] symmetric Centre an automatically derived range at zero.
     * @param[in] bins Number of equal-width bins.
     * @param[out] edges Bin boundaries in ascending order.
     * @param[out] counts Sample count in each interval.
     * @param[in] lower Lower bound of a supplied range.
     * @param[in] upper Upper bound of a supplied range.
     * @since 3.0.0
     */
    template<typename T>
    static void histcounts(VectorView<const T> samples, bool symmetric, int bins, Vector<double>& edges, Vector<int>& counts,
                           double lower = 0.0, double upper = 0.0);

    template<typename T>
    static void histcounts(MatrixView<const T> samples, bool symmetric, int bins, Vector<double>& edges, Vector<int>& counts,
                           double lower = 0.0, double upper = 0.0)
    {
        histcounts<T>(VectorView<const T>(samples.data_handle(), samples.size()), symmetric, bins, edges, counts, lower, upper);
    }
};
} // namespace mne

#endif // NUMERICS_H
