//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     simplex_algorithm.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lars Debor <Lars.Debor@tu-ilmenau.de>
 * @since    0.1.0
 * @date     December 2016
 * @brief    In-place Nelder–Mead simplex minimisation with cost and progress callbacks.
 *
 * Reference: Nelder & Mead (1965) "A simplex method for function minimization";
 * refactored from the mne_simplex_minimize routine in mne_simplex_fit.c.
 */

#ifndef MATH_SIMPLEX_ALGORITHM_H
#define MATH_SIMPLEX_ALGORITHM_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "math_global.h"
#include "matrix.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <concepts>
#include <cstddef>
#include <functional>
#include <span>
#include <type_traits>

namespace mne
{

//=============================================================================================================
/**
 * @brief Derivative-free Nelder–Mead minimisation for sphere and dipole fitting.
 *
 * @snippet ex_math/main.cpp simplex_minimize
 */
class MATHSHARED_EXPORT SimplexAlgorithm
{
public:
    SimplexAlgorithm() = delete;

    /**
     * Minimise a cost by reflection, expansion, contraction and shrinkage. Vertices are not sorted
     * on return: find the minimum of @p y to select the best row. Both callbacks are synchronous;
     * their contiguous vertex spans are valid only for the duration of the call.
     *
     * @tparam T              Scalar type (float or double).
     * @tparam CostFunc       Callable returning T for a std::span<const T> vertex.
     * @tparam ReportFunc     Callable returning bool for (int loop, std::span<const T> vertex,
     *                        double lowestCost, double highestCost, double previousDistance).
     * @param[in,out] p       Column-major simplex with n+1 vertex rows and n parameter columns (n >= 2).
     * @param[in,out] y       Precomputed costs, one per row. Updated together with @p p, even on cancellation.
     * @param[in] ftol        Relative cost tolerance (0 disables it).
     * @param[in] stol        Absolute distance tolerance after five iterations (0 disables it).
     * @param[in] func        Cost function.
     * @param[in] max_eval    Evaluation budget checked between iterations; the last iteration may exceed it.
     * @param[out] neval      Cost evaluations performed, excluding the supplied initial values.
     * @param[in] report      Iteration interval for progress reports (-1 disables reporting).
     * @param[in] report_func Optional reporter. A positive interval first announces row zero at loop zero;
     *                        returning false on a subsequent progress report cancels the search.
     * @return True on convergence, false on invalid dimensions, cancellation or budget exhaustion.
     *         Invalid dimensions leave both buffers unchanged and set @p neval to zero.
     * @since 3.0.0
     */
    template<typename T, typename CostFunc, typename ReportFunc = std::nullptr_t>
    static bool simplex_minimize(MatrixView<T> p, std::span<T> y, T ftol, T stol, CostFunc&& func,
                                 int max_eval, int& neval, int report = -1, ReportFunc&& report_func = nullptr)
        requires(std::same_as<T, float> || std::same_as<T, double>)
    {
        Report<T> progress;
        if constexpr (std::is_class_v<std::remove_cvref_t<ReportFunc>>) {
            progress = std::ref(report_func);
        } else {
            progress = report_func;
        }
        return minimize<T>(p, y, ftol, stol, std::ref(func), max_eval, neval, report, progress);
    }

private:
    template<typename T>
    using Cost = std::function<T(std::span<const T>)>;
    template<typename T>
    using Report = std::function<bool(int, std::span<const T>, double, double, double)>;

    template<typename T>
    static bool minimize(MatrixView<T> vertices, std::span<T> y, T ftol, T stol, const Cost<T>& func,
                         int max_eval, int& neval, int report, const Report<T>& report_func);
};
} // namespace mne

#endif // MATH_SIMPLEX_ALGORITHM_H
