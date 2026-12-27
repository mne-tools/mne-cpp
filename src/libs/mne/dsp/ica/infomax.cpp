//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     infomax.cpp
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    Definition of infomax().
 */

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "infomax.h"

#include <mne/math/random_state.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Dense>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

//=============================================================================================================
// USED NAMESPACES
//=============================================================================================================

using namespace mne;
using Eigen::Index;
using Eigen::MatrixXd;
using Eigen::RowVectorXd;
using Eigen::VectorXd;

//=============================================================================================================
// DEFINE STATICS AND LOCAL METHODS
//=============================================================================================================

namespace
{

/** Fisher kurtosis of every row with population moments, as scipy.stats.kurtosis(x, axis=1). */
VectorXd row_kurtosis(const MatrixXd& x)
{
    VectorXd kurt(x.rows());
    for (Index r = 0; r < x.rows(); ++r) {
        const Eigen::ArrayXd centred = x.row(r).array() - x.row(r).mean();
        const double m2 = centred.square().mean();
        const double m4 = centred.square().square().mean();
        kurt(r) = m2 > 0.0 ? m4 / (m2 * m2) - 3.0 : std::numeric_limits<double>::quiet_NaN();
    }
    return kurt;
}

/** The signs of the extended infomax with the first n_subgauss sources sub-Gaussian. */
RowVectorXd initial_signs(Index n, int nSubgauss)
{
    RowVectorXd signs = RowVectorXd::Ones(n);
    for (Index k = 0; k < std::min<Index>(nSubgauss, n); ++k) {
        signs(k) = -1.0;
    }
    return signs;
}

/** The weights as numpy flattens them (row by row). */
RowVectorXd flattened(const MatrixXd& m)
{
    RowVectorXd flat(m.size());
    for (Index r = 0; r < m.rows(); ++r) {
        for (Index c = 0; c < m.cols(); ++c) {
            flat(r * m.cols() + c) = m(r, c);
        }
    }
    return flat;
}

double sign_of(double value)
{
    return value > 0.0 ? 1.0 : (value < 0.0 ? -1.0 : 0.0);
}

} // namespace

//=============================================================================================================
// DEFINE GLOBAL METHODS
//=============================================================================================================

Expected<MatrixXd> mne::infomax(const MatrixXd& data, const InfomaxParameters& parameters, int* n_iter)
{
    // Adapted from mne.preprocessing.infomax (MNE-Python, BSD-3-Clause)
    RandomState rng(parameters.random_state);
    constexpr double maxWeight = 1e8;
    constexpr double restartFac = 0.9;
    constexpr double minLRate = 1e-10;
    constexpr double degconst = 180.0 / std::numbers::pi;
    constexpr double extmomentum = 0.5;
    constexpr double signsbias = 0.02;
    constexpr int signcountThreshold = 25;
    constexpr double signcountStep = 2.0;

    const Index nSamples = data.rows();
    const Index nFeatures = data.cols();
    if (nSamples < 3 || nFeatures < 1) {
        return std::unexpected(Error(ErrorCode::InvalidArgument, "infomax needs at least 3 samples and one feature"));
    }
    if (!data.allFinite() || !std::isfinite(parameters.l_rate) || parameters.l_rate < 0.0) {
        return fail(ErrorCode::InvalidArgument, "infomax: need finite data and a finite nonnegative learning rate");
    }
    // log(1) would yield an infinite default rate that no restart can reduce.
    if (nFeatures == 1 && parameters.l_rate == 0.0) {
        return fail(ErrorCode::InvalidArgument, "infomax: specify a positive learning rate for a single feature");
    }
    if (parameters.block > nSamples) {
        return fail(ErrorCode::InvalidArgument, "infomax: block size {} exceeds {} samples", parameters.block, nSamples);
    }
    double lRate = parameters.l_rate > 0.0 ? parameters.l_rate : 0.01 / std::log(static_cast<double>(nFeatures) * static_cast<double>(nFeatures));
    const Index block = parameters.block > 0 ? parameters.block : static_cast<Index>(std::floor(std::sqrt(static_cast<double>(nSamples) / 3.0)));
    const Index nblock = nSamples / block;
    const Index lastt = (nblock - 1) * block + 1;

    MatrixXd weights = MatrixXd::Identity(nFeatures, nFeatures);
    const MatrixXd bi = static_cast<double>(block) * MatrixXd::Identity(nFeatures, nFeatures);
    VectorXd bias = VectorXd::Zero(nFeatures);
    const MatrixXd startweights = weights;
    MatrixXd oldweights = startweights;
    int step = 0;
    int maxIter = parameters.max_iter;
    int countSmallAngle = 0;
    bool wtsBlowup = false;
    long long blockno = 0;
    int signcount = 0;
    double extBlocks = parameters.ext_blocks;
    const double initialExtBlocks = extBlocks;
    const bool extended = parameters.extended;
    RowVectorXd signs;
    RowVectorXd oldsigns;
    VectorXd oldKurt;
    Index kurtSize = std::min<Index>(parameters.kurt_size, nSamples);
    if (extended) {
        signs = initial_signs(nFeatures, parameters.n_subgauss);
        oldKurt = VectorXd::Zero(nFeatures);
        oldsigns = RowVectorXd::Zero(nFeatures);
    }
    // olddelta starts as the scalar 1.0 of MNE-Python; it is a vector from the first pass on
    RowVectorXd olddelta = RowVectorXd::Ones(nFeatures * nFeatures);
    double oldchange = 0.0;

    MatrixXd blockData(block, nFeatures);
    while (step < maxIter) {
        const std::vector<Index> permute = rng.random_permutation(nSamples);
        for (Index t = 0; t < lastt; t += block) {
            for (Index b = 0; b < block; ++b) {
                blockData.row(b) = data.row(permute[static_cast<std::size_t>(t + b)]);
            }
            MatrixXd u = blockData * weights;
            u.rowwise() += bias.transpose();
            if (extended) {
                const MatrixXd y = u.array().tanh().matrix();
                const MatrixXd uty = u.transpose() * y;
                const MatrixXd utu = u.transpose() * u;
                weights += lRate * (weights * (bi - (uty.array().rowwise() * signs.array()).matrix() - utu));
                if (parameters.use_bias) {
                    bias += lRate * (y.colwise().sum().transpose() * -2.0);
                }
            } else {
                const MatrixXd y = (1.0 / (1.0 + (-u.array()).exp())).matrix();
                const MatrixXd oneMinus = (1.0 - 2.0 * y.array()).matrix();
                weights += lRate * (weights * (bi + u.transpose() * oneMinus));
                if (parameters.use_bias) {
                    bias += lRate * oneMinus.colwise().sum().transpose();
                }
            }
            if (!weights.allFinite() || weights.cwiseAbs().maxCoeff() > maxWeight) {
                wtsBlowup = true;
            }
            ++blockno;
            if (wtsBlowup) {
                break;
            }
            if (extended && extBlocks > 0.0 && std::fmod(static_cast<double>(blockno), extBlocks) == 0.0) {
                MatrixXd tpartact;
                if (kurtSize < nSamples) {
                    const auto draws = rng.uniform(0.0, 1.0, static_cast<std::size_t>(kurtSize));
                    MatrixXd rows(kurtSize, nFeatures);
                    for (Index k = 0; k < kurtSize; ++k) {
                        rows.row(k) = data.row(static_cast<Index>(std::floor(draws[static_cast<std::size_t>(k)] * static_cast<double>(nSamples - 1))));
                    }
                    tpartact = (rows * weights).transpose();
                } else {
                    tpartact = (data * weights).transpose();
                }
                VectorXd kurt = row_kurtosis(tpartact);
                kurt = extmomentum * oldKurt + (1.0 - extmomentum) * kurt;
                oldKurt = kurt;
                for (Index k = 0; k < nFeatures; ++k) {
                    signs(k) = sign_of(kurt(k) + signsbias);
                }
                const Index ndiff = ((signs - oldsigns).array() != 0.0).count();
                signcount = ndiff == 0 ? signcount + 1 : 0;
                oldsigns = signs;
                if (signcount >= signcountThreshold) {
                    extBlocks = std::trunc(extBlocks * signcountStep);
                    signcount = 0;
                }
            }
        }
        if (!wtsBlowup) {
            const RowVectorXd delta = flattened(weights - oldweights);
            ++step;
            double angledelta = 0.0;
            const double change = delta.squaredNorm();
            if (step > 2) {
                angledelta = std::acos(delta.dot(olddelta) / std::sqrt(change * oldchange)) * degconst;
            }
            oldweights = weights;
            if (angledelta > parameters.anneal_deg) {
                lRate *= parameters.anneal_step;
                olddelta = delta;
                oldchange = change;
                countSmallAngle = 0;
            } else {
                if (step == 1) {
                    olddelta = delta;
                    oldchange = change;
                }
                if (parameters.n_small_angle >= 0) {
                    ++countSmallAngle;
                    if (countSmallAngle > parameters.n_small_angle) {
                        maxIter = step;
                    }
                }
            }
            if (step > 2 && change < parameters.w_change) {
                step = maxIter;
            } else if (change > parameters.blowup) {
                lRate *= parameters.blowup_fac;
            }
        } else {
            step = 0;
            wtsBlowup = false;
            blockno = 1;
            lRate *= restartFac;
            weights = startweights;
            oldweights = startweights;
            olddelta = RowVectorXd::Zero(nFeatures * nFeatures);
            bias = VectorXd::Zero(nFeatures);
            extBlocks = initialExtBlocks;
            if (extended) {
                signs = initial_signs(nFeatures, parameters.n_subgauss);
                oldsigns = RowVectorXd::Zero(nFeatures);
            }
            if (!std::isfinite(lRate) || lRate <= minLRate) {
                return std::unexpected(Error(ErrorCode::InvalidArgument, "infomax: the unmixing matrix might not be invertible (the weights blew up)"));
            }
        }
    }
    if (n_iter) {
        *n_iter = step;
    }
    return MatrixXd(weights.transpose());
}
