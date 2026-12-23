//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2015-2026 MNE-CPP Authors
 *
 * @file     warp.cpp
 * @author   Jana Kiesel <jana.kiesel@tu-ilmenau.de>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Andreas Griesshammer <ag@fieldlineinc.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     November 2015
 * @brief    Thin-plate-spline fit and evaluation kernels and the landmark-file reader.
 *
 * Implements the TPS solver declared in @ref warp.h. Fitting assembles
 * the @c (n+4)×(n+4) block-symmetric matrix
 * @f$\begin{bmatrix}K & P\\P^T & 0\end{bmatrix}@f$ from the pairwise
 * kernel evaluations @f$U(r)=r@f$ and the affine constraints, factorises it
 * once via @c Eigen::FullPivLU, and recovers the warp weights @c w and
 * affine part @c (A, t). Evaluation at @c m new vertices then costs
 * @c O(m*n + m) and is performed batchwise so a complete cortical mesh
 * can be warped in one pass.
 *
 * The companion @ref Warp::readsLm parses the simple @c x y z per-line
 * electrode landmark format used by the MRI-side calibration tools so
 * the class can be driven directly from a digitiser export without
 * needing a separate IO layer.
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "warp.h"
#include "private/eigen_bridge.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/LU>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <fstream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;

namespace
{
using Eigen::MatrixXf;

MatrixXf fit_weights(const Eigen::Ref<const MatrixXf>& source, MatrixView<const float> destination)
{
    if (source.cols() != 3 || destination.extent(1) != 3 || destination.extent(0) != static_cast<std::size_t>(source.rows())) {
        throw std::invalid_argument("Warp requires matching n x 3 landmark sets");
    }

    // K(i,j) = distance between landmarks i and j, P = [1, x, y, z].
    const Eigen::Index n = source.rows();
    MatrixXf system = MatrixXf::Zero(n + 4, n + 4);
    for (Eigen::Index i = 0; i < n; ++i) {
        system.col(i).head(n) = (source.rowwise() - source.row(i)).rowwise().norm();
    }
    system.col(n).head(n).setOnes();
    system.topRightCorner(n, 3) = source;
    system.bottomLeftCorner(4, n) = system.topRightCorner(n, 4).transpose();

    MatrixXf rhs = MatrixXf::Zero(n + 4, 3);
    rhs.topRows(n) = detail::as_eigen(destination);
    Eigen::FullPivLU<MatrixXf> Lu(system);
    return Lu.solve(rhs);
}

//=============================================================================================================

Matrix<float> warp_vertices(MatrixView<const float> vertices, const Eigen::Ref<const MatrixXf>& source, const MatrixXf& weights)
{
    const auto points = detail::as_eigen(vertices);
    Matrix<float> result(vertices.extent(0), 3);
    auto warped = detail::as_eigen(result.view());
    warped.noalias() = points * weights.bottomRows(3);
    warped.rowwise() += weights.row(source.rows());

    MatrixXf kernel(points.rows(), source.rows());
    for (Eigen::Index i = 0; i < points.rows(); ++i) {
        kernel.row(i) = (source.rowwise() - points.row(i)).rowwise().norm().transpose();
    }
    warped.noalias() += kernel * weights.topRows(source.rows());
    return result;
}
} // namespace

//=============================================================================================================
// DEFINE MEMBER METHODS
//=============================================================================================================

Matrix<float> Warp::calculate(MatrixView<const float> source, MatrixView<const float> destination, MatrixView<const float> vertices)
{
    if (vertices.extent(1) != 3) {
        throw std::invalid_argument("Warp requires m x 3 vertices");
    }
    const auto landmarks = detail::as_eigen(source);
    return warp_vertices(vertices, landmarks, fit_weights(landmarks, destination));
}

//=============================================================================================================

void Warp::calculate(MatrixView<const float> source, MatrixView<const float> destination, std::vector<Matrix<float>>& surfaces)
{
    for (const auto& surface : surfaces) {
        if (surface.extent(1) != 3) {
            throw std::invalid_argument("Warp requires m x 3 vertices");
        }
    }
    // The source view may borrow one of the surfaces about to be replaced.
    const Eigen::MatrixXf landmarks = detail::as_eigen(source);
    const auto weights = fit_weights(landmarks, destination);
    for (auto& surface : surfaces) {
        surface = warp_vertices(surface, landmarks, weights);
    }
}

//=============================================================================================================

Matrix<float> Warp::readsLm(const std::string& electrodeFileName)
{
    Matrix<float> electrodes;
    std::ifstream inFile(electrodeFileName);
    std::size_t lineNumber = 0;
    std::string line;
    while (std::getline(inFile, line)) {
        std::vector<std::string> fields;
        std::istringstream stream{line};
        std::string element;
        while (stream >> element) {
            fields.push_back(element);
        }

        if (lineNumber == 0) {
            const double count = std::stod(fields.at(fields.size() - 1));
            if (!(count >= 0 && count < static_cast<double>(std::numeric_limits<std::size_t>::max()))) {
                throw std::out_of_range("Invalid electrode count");
            }
            electrodes = Matrix<float>(static_cast<std::size_t>(count), 3);
        } else {
            if (lineNumber > electrodes.extent(0)) {
                throw std::out_of_range("More electrodes than declared");
            }
            for (std::size_t axis = 0; axis < 3; ++axis) {
                electrodes[lineNumber - 1, axis] = std::stof(fields.at(fields.size() - 3 + axis));
            }
        }
        ++lineNumber;
    }
    return electrodes;
}
