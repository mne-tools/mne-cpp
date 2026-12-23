//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     numerics.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     March 2026
 * @brief    Implementations of GCD, sparsity test, histogram binning and baseline rescaling.
 *
 * Implements the static helpers declared in @ref numerics.h. The GCD
 * uses the standard Euclidean recursion and runs in
 * @c O(log min(a,b)); the sparsity heuristic counts non-zeros against a
 * fixed density threshold so callers can decide whether to promote a
 * dense vector to an Eigen sparse matrix; the histogram binner divides
 * [min,max] into equal-width bins and increments counts in a single
 * pass.
 *
 * @c Numerics::rescale dispatches on the baseline-mode string
 * ("logratio", "ratio", "zscore", "mean", "percent") and applies the
 * transform in place across the (m x n_time) data matrix using the
 * per-row mean (and, for zscore, standard deviation) computed over the
 * baseline window resolved against @p times.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "numerics.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;


//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

int Numerics::gcd(int iA, int iB)
{
    if (iB == 0) {
        return iA;
    }

    return gcd(iB, iA % iB);
}

//=============================================================================================================

bool Numerics::issparse(VectorView<const double> v)
{
    std::size_t zeros = 0;
    for (const double value : v) {
        if (value == 0.0 && ++zeros > v.size() / 2) {
            return true;
        }
    }
    return false;
}

//=============================================================================================================

int Numerics::nchoose2(int n)
{
    int t_iNumOfCombination = static_cast<int>(n * (n - 1) * 0.5);

    return t_iNumOfCombination;
}

//=============================================================================================================

double Numerics::chi2Isf(double p, int dof)
{
    // P(a, x) summed from its power series (A&S 6.5.29), the quantile bisected; Q = 1 - P keeps
    // ~1e-13 relative accuracy for the p = 1e-3 the inverse SNR estimates use.
    const double a = 0.5 * dof;
    auto upperTail = [a](double chi2) {
        const double x = 0.5 * chi2;
        double term = 1.0;
        double sum = 1.0;
        for (int n = 1; n < 100000 && term > 1e-17 * sum; ++n) {
            term *= x / (a + n);
            sum += term;
        }
        return 1.0 - sum * std::exp(a * std::log(x) - x - std::lgamma(a + 1.0));
    };
    double lo = 0.0;
    double hi = dof + 10.0 * std::sqrt(2.0 * dof) + 50.0;
    while (upperTail(hi) > p)
        hi *= 2.0;
    for (int i = 0; i < 200 && hi - lo > 1e-14 * hi; ++i) {
        const double mid = 0.5 * (lo + hi);
        (upperTail(mid) > p ? lo : hi) = mid;
    }
    return 0.5 * (lo + hi);
}

//=============================================================================================================

bool Numerics::rescale(MatrixView<double> data, VectorView<const float> times, std::pair<float, float> baseline,
                       std::string_view mode) noexcept MNE_NONBLOCKING
{
    constexpr std::array<std::string_view, 5> modes{"logratio", "ratio", "zscore", "mean", "percent"};
    if (data.extent(1) != times.size() || times.empty() || std::ranges::find(modes, mode) == modes.end()) {
        return false;
    }
    const bool toZero = baseline.first == baseline.second;
    const auto begin = toZero ? times.begin() : std::lower_bound(times.begin(), times.end(), baseline.first);
    const auto end = std::upper_bound(times.begin(), times.end(), toZero ? 0.0f : baseline.second);
    if (begin >= end) {
        return false;
    }
    const auto first = static_cast<std::size_t>(begin - times.begin());
    const auto last = static_cast<std::size_t>(end - times.begin());
    const double count = static_cast<double>(last - first);
    for (std::size_t r = 0; r < data.extent(0); ++r) {
        double mean = 0.0;
        for (std::size_t c = first; c < last; ++c) {
            mean += data[r, c];
        }
        mean /= count;
        double scale = 1.0;
        if (mode == "zscore") {
            double sum = 0.0;
            for (std::size_t c = first; c < last; ++c) {
                const double delta = data[r, c] - mean;
                sum += delta * delta;
            }
            scale = std::sqrt(sum / count);
        }
        for (std::size_t c = 0; c < data.extent(1); ++c) {
            double& value = data[r, c];
            if (mode == "logratio") {
                value = std::log10(value / mean);
            } else if (mode == "ratio") {
                value /= mean;
            } else if (mode == "percent") {
                value = (value - mean) / mean;
            } else {
                value = (value - mean) / scale;
            }
        }
    }
    return true;
}

//=============================================================================================================

template<typename T>
void Numerics::histcounts(VectorView<const T> samples, bool symmetric, int bins, Vector<double>& edges, Vector<int>& counts,
                          double lower, double upper)
{
    if (samples.empty() || bins <= 0) {
        return;
    }
    const auto size = static_cast<std::size_t>(bins);
    if (lower == 0.0 && upper == 0.0) {
        const auto bounds = std::ranges::minmax(samples);
        lower = static_cast<double>(bounds.min);
        upper = static_cast<double>(bounds.max);
        if (symmetric) {
            upper = std::max(std::abs(lower), std::abs(upper));
            lower = -upper;
        }
    }
    edges = Vector<double>(size + 1);
    counts = Vector<int>(size);
    const double width = (upper - lower) / bins;
    for (std::size_t i = 0; i < size; ++i) {
        edges[i] = lower + static_cast<double>(i) * width;
    }
    edges[size] = upper;
    for (const auto value : samples) {
        if (value != 0 && value >= lower && value <= upper) {
            const auto limits = edges.view();
            const auto it = std::upper_bound(limits.begin() + 1, limits.end() - 1, value);
            ++counts[static_cast<std::size_t>(it - limits.begin() - 1)];
        }
    }
}

template MATHSHARED_EXPORT void Numerics::histcounts<float>(VectorView<const float>, bool, int, Vector<double>&, Vector<int>&, double, double);
template MATHSHARED_EXPORT void Numerics::histcounts<double>(VectorView<const double>, bool, int, Vector<double>&, Vector<int>&, double, double);
template MATHSHARED_EXPORT void Numerics::histcounts<int>(VectorView<const int>, bool, int, Vector<double>&, Vector<int>&, double, double);
