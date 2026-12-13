//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     bad_channels_lof.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    Bad-channel detection via the Local Outlier Factor (LOF) algorithm.
 *
 * LOF (Breunig et al., SIGMOD 2000) scores each channel by the ratio between the average local reachability density
 * of its @c k nearest channels and its own. As mne.preprocessing.find_bad_channels_lof, the features of a channel
 * are its samples (Euclidean distances between the time courses of the channels of one type) and channels whose
 * factor reaches the threshold (default 1.5) are bad. The factor is that of scikit-learn's LocalOutlierFactor.
 *
 * @snippet ex_dsp_artifacts/main.cpp find_bad_channels_lof_usage
 */

#ifndef BAD_CHANNELS_LOF_H
#define BAD_CHANNELS_LOF_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/dsp/dsp_global.h>
#include <mne/base/error.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Parameters for LOF bad channel detection.
 *
 * @snippet ex_dsp_artifacts/main.cpp find_bad_channels_lof_usage
 */
struct DSPSHARED_EXPORT BadChannelsLOFParams
{
    int iNNeighbors = 20;    /**< Number of neighbours (n_neighbors); at most the number of channels minus one is used. */
    double dThreshold = 1.5; /**< Channels whose factor is at least this are bad (threshold). */
    mne::StringList picks;   /**< Channel types or names as Info::pick, of one channel type; empty picks "data". @since 3.0.0 */
};

//=============================================================================================================
/**
 * @brief Finds bad channels with the Local Outlier Factor as mne.preprocessing.find_bad_channels_lof.
 *
 * @param[in]  data      Data matrix (n_channels x n_times).
 * @param[in]  info      Info of the data; its bad channels are left out.
 * @param[in]  params    LOF parameters.
 * @param[out] scores    If not null, the negative factor of every picked channel (scikit-learn's
 *                       negative_outlier_factor_, MNE-Python's return_scores).
 *
 * @return The bad channels, or why there are none: data not matching the info, a pick that is no channel or
 *         type, picks of more than one channel type or fewer than two channels.
 */
DSPSHARED_EXPORT Expected<mne::StringList> find_bad_channels_lof(const Eigen::MatrixXd& data,
                                                                 const mne::Info& info,
                                                                 const BadChannelsLOFParams& params = BadChannelsLOFParams(),
                                                                 Eigen::VectorXd* scores = nullptr);

//=============================================================================================================
/**
 * @brief Local Outlier Factor of every sample, as scikit-learn's @c LocalOutlierFactor computes it.
 *
 * Breunig et al. (2000): the ratio of the neighbours' mean local reachability density to the sample's own,
 * from the @p n_neighbors nearest samples by Euclidean distance (at most n_samples - 1 of them), with the
 * reachability density 1 / (mean reachability distance + 1e-10) of scikit-learn. A header template, so float
 * features on an embedded target are scored in float. Adapted from Skigen (MIT, Copyright (c) 2026 The Skigen
 * Contributors).
 *
 * @param[in] features      Feature matrix, n_samples x n_features.
 * @param[in] n_neighbors   Number of neighbours.
 *
 * @return The factor of each sample, n_samples (-negative_outlier_factor_); values well above 1 mark outliers. All
 *         ones for fewer than two samples or no neighbours.
 */
template<class Derived>
Eigen::Matrix<typename Derived::Scalar, Eigen::Dynamic, 1> local_outlier_factor(const Eigen::MatrixBase<Derived>& features, int n_neighbors)
{
    using Scalar = typename Derived::Scalar;
    using Vector = Eigen::Matrix<Scalar, Eigen::Dynamic, 1>;
    const Eigen::Index n = features.rows();
    const Eigen::Index k = std::min<Eigen::Index>(n_neighbors, n - 1);
    if (k < 1) {
        return Vector::Ones(n);
    }

    Eigen::Matrix<Scalar, Eigen::Dynamic, Eigen::Dynamic> dist = Eigen::Matrix<Scalar, Eigen::Dynamic, Eigen::Dynamic>::Zero(n, n);
    for (Eigen::Index i = 0; i < n; ++i) {
        for (Eigen::Index j = i + 1; j < n; ++j) {
            dist(i, j) = dist(j, i) = (features.row(i) - features.row(j)).norm();
        }
    }

    // The k nearest neighbours of each sample, itself excluded, and its k-distance
    std::vector<Eigen::Index> neighbours(static_cast<std::size_t>(n * k));
    Vector kDistance(n);
    std::vector<Eigen::Index> order(static_cast<std::size_t>(n));
    for (Eigen::Index i = 0; i < n; ++i) {
        std::iota(order.begin(), order.end(), Eigen::Index(0));
        std::swap(order[0], order[static_cast<std::size_t>(i)]);
        std::sort(order.begin() + 1, order.end(), [&dist, i](Eigen::Index a, Eigen::Index b) { return dist(i, a) < dist(i, b); });
        std::copy_n(order.begin() + 1, k, neighbours.begin() + i * k);
        kDistance(i) = dist(i, order[static_cast<std::size_t>(k)]);
    }
    const auto neighbour = [&neighbours, k](Eigen::Index i, Eigen::Index j) {
        return neighbours[static_cast<std::size_t>(i * k + j)];
    };

    // Local reachability density, then the ratio of the neighbours' densities to the sample's own
    Vector lrd(n);
    for (Eigen::Index i = 0; i < n; ++i) {
        Scalar reach = 0;
        for (Eigen::Index j = 0; j < k; ++j) {
            reach += std::max(kDistance(neighbour(i, j)), dist(i, neighbour(i, j)));
        }
        lrd(i) = Scalar(1) / (reach / static_cast<Scalar>(k) + Scalar(1e-10));
    }
    Vector lof(n);
    for (Eigen::Index i = 0; i < n; ++i) {
        Scalar neighbourLrd = 0;
        for (Eigen::Index j = 0; j < k; ++j) {
            neighbourLrd += lrd(neighbour(i, j));
        }
        lof(i) = neighbourLrd / static_cast<Scalar>(k) / lrd(i);
    }
    return lof;
}

//=============================================================================================================
/**
 * @brief Compute LOF scores for a feature matrix.
 *
 * local_outlier_factor() in double precision.
 *
 * @param[in] features   Feature matrix (n_points x n_features).
 * @param[in] k          Number of neighbours.
 *
 * @return LOF score for each point (n_points x 1). Values > 1 indicate outliers.
 */
DSPSHARED_EXPORT Eigen::VectorXd compute_lof_scores(const Eigen::MatrixXd& features,
                                                    int k);

} // namespace mne

#endif // BAD_CHANNELS_LOF_H
