//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2016-2026 MNE-CPP Authors
 *
 * @file     sphere.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Ruben Doerfel <doerfelruben@aol.com>
 * @since    0.1.0
 * @date     April 2016
 * @brief    Closed-form (Jennings) and Nelder–Mead implementations of sphere fitting.
 *
 * The algebraic fit solves a 3×3 system of centred moments by LDLT
 * and returns the root mean square distance to the fitted centre.
 *
 * The Nelder–Mead path builds a 4-vertex simplex in @c (cx, cy, cz)
 * space, optimises the radius as the mean distance and hands the geometric residual
 * @f$\sum_i (\|\mathbf{p}_i - \mathbf{c}\| - r)^2@f$ to
 * @ref mne::SimplexAlgorithm::simplex_minimize and returns the
 * refined sphere. It is more robust than the algebraic fit on noisy
 * digitiser data because it minimises the geometric (not algebraic)
 * residual, at the cost of a few hundred function evaluations.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "sphere.h"

#include "private/eigen_bridge.h"
#include "simplex_algorithm.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cmath>
#include <span>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using namespace Eigen;

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Sphere::Sphere(const Vec3<float>& center, float radius)
: m_center(center)
, m_r(radius)
{
}

//=============================================================================================================

Sphere Sphere::fit_sphere(MatrixView<const float> input)
{
    if (input.extent(0) == 0 || input.extent(1) != 3) {
        return Sphere({}, 0.0f);
    }
    const auto points = mne::detail::as_eigen(input);
    const VectorXf& x = points.col(0);
    const VectorXf& y = points.col(1);
    const VectorXf& z = points.col(2);

    VectorXf point_means = points.colwise().mean();

    VectorXf x_mean_free = x.array() - point_means(0);
    VectorXf y_mean_free = y.array() - point_means(1);
    VectorXf z_mean_free = z.array() - point_means(2);

    Matrix3f A;
    A << (x.cwiseProduct(x_mean_free)).mean(), 2 * (x.cwiseProduct(y_mean_free)).mean(), 2 * (x.cwiseProduct(z_mean_free)).mean(),
        0, (y.cwiseProduct(y_mean_free)).mean(), 2 * (y.cwiseProduct(z_mean_free)).mean(),
        0, 0, (z.cwiseProduct(z_mean_free)).mean();

    Matrix3f A_T = A.transpose();
    A += A_T;

    Vector3f b;
    VectorXf sq_sum = x.array().pow(2) + y.array().pow(2) + z.array().pow(2);
    b << (sq_sum.cwiseProduct(x_mean_free)).mean(),
        (sq_sum.cwiseProduct(y_mean_free)).mean(),
        (sq_sum.cwiseProduct(z_mean_free)).mean();

    Vector3f center = A.ldlt().solve(b);

    MatrixX3f tmp(points.rows(), 3);
    tmp.col(0) = x.array() - center(0);
    tmp.col(1) = y.array() - center(1);
    tmp.col(2) = z.array() - center(2);

    const float r = std::sqrt(tmp.array().pow(2).rowwise().sum().mean());

    return Sphere({center[0], center[1], center[2]}, r);
}

//=============================================================================================================

Sphere Sphere::fit_sphere_simplex(MatrixView<const float> points, double simplex_size)
{
    Vec3<float> center{};
    float radius = 0.0f;
    fit_sphere_to_points(points, static_cast<float>(simplex_size), center, radius);
    return Sphere(center, radius);
}

//=============================================================================================================

bool Sphere::fit_sphere_to_points(float** rr, int np, float simplex_size, float* r0, float* R)
{
    if (np <= 0 || !rr || !r0 || !R) {
        return false;
    }

    mne::Matrix<float> points(static_cast<std::size_t>(np), 3);
    for (int k = 0; k < np; ++k) {
        if (!rr[k]) {
            return false;
        }
        for (int axis = 0; axis < 3; ++axis) {
            points[k, axis] = rr[k][axis];
        }
    }

    Vec3<float> center{};
    if (!fit_sphere_to_points(points, simplex_size, center, *R)) {
        return false;
    }
    std::copy(center.begin(), center.end(), r0);
    return true;
}

//=============================================================================================================

bool Sphere::fit_sphere_to_points(MatrixView<const float> rr, float simplex_size, Vec3<float>& r0, float& R)
{
    if (rr.extent(0) == 0 || rr.extent(1) != 3) {
        return false;
    }

    const auto points = mne::detail::as_eigen(rr);
    const VectorXf centroid = points.colwise().mean();
    mne::Matrix<float> vertices(4, 3);
    auto simplex = mne::detail::as_eigen(vertices.view());
    simplex.rowwise() += centroid.transpose();
    for (int k = 0; k < 3; ++k) {
        simplex(k + 1, k) += simplex_size;
    }

    // Eliminate the radius analytically: at a given center it is the mean distance.
    const auto cost = [&points](std::span<const float> vertex) {
        const Eigen::Map<const Vector3f> center(vertex.data());
        const MatrixXf diff = points.rowwise() - center.transpose();
        const VectorXf distances = diff.rowwise().norm();
        const float sum = distances.sum();
        const float sum2 = distances.dot(distances);
        return sum2 - sum * sum / static_cast<float>(points.rows());
    };
    mne::Vector<float> values(4);
    for (int k = 0; k < 4; ++k) {
        values[k] = cost(Vec3<float>{simplex(k, 0), simplex(k, 1), simplex(k, 2)});
    }

    int evaluations = 0;
    if (!SimplexAlgorithm::simplex_minimize<float>(vertices, values, 1e-5f, 0.0f, cost, 500, evaluations)) {
        return false;
    }

    const VectorXf center = simplex.row(0);
    const MatrixXf diff = points.rowwise() - center.transpose();
    R = diff.rowwise().norm().mean();
    r0 = {center[0], center[1], center[2]};
    return true;
}
