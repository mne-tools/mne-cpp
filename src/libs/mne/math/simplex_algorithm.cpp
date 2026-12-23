//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     simplex_algorithm.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Nelder–Mead iteration from simplex_algorithm.h, with private mapped arithmetic.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "simplex_algorithm.h"

#include "private/eigen_bridge.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <limits>

using namespace mne;

//=============================================================================================================

template<typename T>
bool SimplexAlgorithm::minimize(MatrixView<T> vertices, std::span<T> y, T ftol, T stol, const Cost<T>& func,
                                int max_eval, int& neval, int report, const Report<T>& report_func)
{
    neval = 0;
    const auto dimensions = vertices.extent(1);
    if (dimensions < 2 || dimensions >= std::numeric_limits<int>::max() || vertices.extent(0) != dimensions + 1 || y.size() != vertices.extent(0)) {
        return false;
    }

    auto p = detail::as_eigen(vertices);
    const int ndim = static_cast<int>(dimensions);
    const int mpts = ndim + 1;
    Eigen::VectorX<T> psum = p.colwise().sum();
    Vector<T> vertex(dimensions);
    Eigen::Map<Eigen::VectorX<T>> trial(vertex.data_handle(), ndim);

    const auto try_vertex = [&](int high, T factor) {
        const T fac1 = (T(1) - factor) / static_cast<T>(ndim);
        const T fac2 = fac1 - factor;
        trial = psum * fac1 - p.row(high).transpose() * fac2;
        const T value = func(vertex.view());
        ++neval;
        if (value < y[high]) {
            y[high] = value;
            psum += trial - p.row(high).transpose();
            p.row(high) = trial;
        }
        return value;
    };

    if (report_func && report > 0) {
        trial = p.row(0);
        report_func(0, vertex.view(), -1.0, -1.0, 0.0);
    }

    double distanceSquared = 0.0;
    for (int count = 0, loop = 1;; ++count, ++loop) {
        // Preserve the original tie breaking, including the choice of row one for equal minima.
        int low = 1;
        int high = y[1] > y[2] ? 1 : 2;
        int nextHigh = high == 1 ? 2 : 1;
        for (int i = 0; i < mpts; ++i) {
            if (y[i] < y[low])
                low = i;
            if (y[i] > y[high]) {
                nextHigh = high;
                high = i;
            } else if (y[i] > y[nextHigh] && i != high) {
                nextHigh = i;
            }
        }
        const T rtol = T(2) * std::fabs(y[high] - y[low]) / (std::fabs(y[high]) + std::fabs(y[low]));
        if (report_func && count == report) {
            trial = p.row(low);
            if (!report_func(loop, vertex.view(), y[low], y[high], std::sqrt(distanceSquared)))
                return false;
            count = 0;
        }
        if (rtol < ftol)
            return true;
        if (neval >= max_eval)
            return false;
        if (stol > 0) {
            distanceSquared = (p.row(low) - p.row(high)).squaredNorm();
            if (loop > 5 && std::sqrt(distanceSquared) < stol)
                return true;
        }

        const T reflected = try_vertex(high, T(-1));
        if (reflected <= y[low]) {
            try_vertex(high, T(2));
        } else if (reflected >= y[nextHigh]) {
            const T saved = y[high];
            if (try_vertex(high, T(0.5)) >= saved) {
                for (int i = 0; i < mpts; ++i) {
                    if (i != low) {
                        trial = T(0.5) * (p.row(i) + p.row(low));
                        p.row(i) = trial;
                        y[i] = func(vertex.view());
                    }
                }
                neval += ndim;
                psum = p.colwise().sum();
            }
        }
    }
}

template MATHSHARED_EXPORT bool SimplexAlgorithm::minimize<float>(MatrixView<float>, std::span<float>, float, float, const Cost<float>&, int, int&, int, const Report<float>&);
template MATHSHARED_EXPORT bool SimplexAlgorithm::minimize<double>(MatrixView<double>, std::span<double>, double, double, const Cost<double>&, int, int&, int, const Report<double>&);
