//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2012-2026 MNE-CPP Authors
 *
 * @file     kmeans.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>
 * @since    0.1.0
 * @date     December 2012
 * @brief    K-means partitional clustering with multiple distance metrics, initialisations and empty-cluster policies.
 *
 * Lloyd-style K-means partitions @c n p-dimensional samples into @c k
 * clusters by alternating an assignment step (each point goes to the
 * nearest centroid under the selected metric) with an update step
 * (centroid ← mean of its members) until the total within-cluster
 * distortion stops decreasing or the iteration cap is hit. Per-iteration
 * cost is @c O(n*k*p), which dominates everything else in mne_math and
 * makes the algorithm suitable for the cortical-patch decimation and
 * dipole-cluster prior workflows that consume it inside mne_inv.
 *
 * The implementation mirrors MATLAB's @c kmeans/@c kmeans2 in feature
 * set: five distance metrics (squared Euclidean, city-block, cosine,
 * correlation, Hamming) selectable via @ref mne::KMeansDistance "KMeansDistance", three
 * seeding strategies (random sample, uniform within data range,
 * subsample-then-cluster) via @ref mne::KMeansStart "KMeansStart", multiple replicates
 * with best-of selection, and three empty-cluster policies (error,
 * drop, singleton-from-farthest-point) via @ref mne::KMeansEmptyAction "KMeansEmptyAction". An
 * optional online update phase performs single-point Lloyd moves after
 * the batch loop converges and is enabled by default to escape shallow
 * local minima.
 *
 * Reference: Lloyd (1982) "Least squares quantization in PCM";
 * Arthur & Vassilvitskii (2007) for the seeding intuition.
 */

#ifndef MATH_KMEANS_H
#define MATH_KMEANS_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "math_global.h"
#include "matrix.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <random>
#include <string>
#include <cstdint>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// ENUMS
//=============================================================================================================

/** @brief Distance metric for K-Means clustering. */
enum class KMeansDistance
{
    SquaredEuclidean, /**< Squared Euclidean distance (default). */
    CityBlock,        /**< Manhattan / city-block distance. */
    Cosine,           /**< Cosine distance. */
    Correlation,      /**< Correlation distance. */
    Hamming           /**< Hamming distance (binary data only). */
};

/** @brief Initialization strategy for K-Means clustering. */
enum class KMeansStart
{
    Sample,  /**< Random sample of data points (default). */
    Uniform, /**< Uniform random within data range. */
    Cluster  /**< Sub-sample then cluster. */
};

/** @brief Action to take when a K-Means cluster becomes empty. */
enum class KMeansEmptyAction
{
    Error,    /**< Fail the replicate; calculate() fails if every replicate does. */
    Drop,     /**< Drop the empty cluster: its centroid and distances become NaN. */
    Singleton /**< Move the point farthest from its centroid into it (default, as in MATLAB). */
};

//=============================================================================================================
/**
 * Lloyd-style K-means partitional clustering with configurable distance
 * metric, seeding strategy, replicate count, empty-cluster policy and
 * optional online refinement phase.
 *
 * @brief Lloyd-style K-means clustering with configurable metric, seeding and replicates.
 *
 * Cluster unlabelled trials by the log power of each channel:
 *
 * @snippet ex_decoding/main.cpp cluster_trials
 */
class MATHSHARED_EXPORT KMeans
{
public:
    //=========================================================================================================
    /**
     * Constructs a KMeans algorithm object.
     *
     * @param[in] distance   (optional) K-Means distance measure: "sqeuclidean" (default), "cityblock" , "cosine", "correlation", "hamming".
     * @param[in] start      (optional) Cluster initialization: "sample" (default), "uniform", "cluster".
     * @param[in] replicates (optional) Number of K-Means replicates, which are generated. Best is returned.
     * @param[in] emptyact   (optional) What happens if a cluster goes empty: "error", "drop", "singleton" (default).
     * @param[in] online     (optional) If centroids should be updated during iterations: true (default), false.
     * @param[in] maxit      (optional) Maximal number of iterations per replicate; 100 by default.
     */
    explicit KMeans(const std::string& distance = "sqeuclidean",
                    const std::string& start = "sample",
                    std::int32_t replicates = 1,
                    const std::string& emptyact = "singleton",
                    bool online = true,
                    std::int32_t maxit = 100);

    //=========================================================================================================
    /**
     * Constructs a KMeans algorithm object using enum parameters (preferred for performance).
     *
     * @param[in] distance   Distance metric.
     * @param[in] start      Cluster initialization strategy.
     * @param[in] replicates Number of K-Means replicates. Best is returned.
     * @param[in] emptyact   What happens if a cluster goes empty.
     * @param[in] online     If centroids should be updated during iterations.
     * @param[in] maxit      Maximal number of iterations per replicate.
     */
    explicit KMeans(KMeansDistance distance,
                    KMeansStart start = KMeansStart::Sample,
                    std::int32_t replicates = 1,
                    KMeansEmptyAction emptyact = KMeansEmptyAction::Singleton,
                    bool online = true,
                    std::int32_t maxit = 100);

    //=========================================================================================================
    /**
     * Seeds the random choices of the starting centroids, so that equal seeds give equal results
     * (scikit-learn @c random_state, MATLAB @c rng). Unseeded objects draw a random seed.
     *
     * @param[in] value  The seed.
     */
    void seed(std::uint32_t value)
    {
        m_rng.seed(value);
    }

    //=========================================================================================================
    /**
     * Clusters input data X.
     *
     * @param[in] X          Input data (rows = points; cols = p dimensional space).
     * @param[in] kClusters  Number of clusters, from 1 to the number of points.
     * @param[out] idx       Zero-based cluster index for each point, in input order.
     * @param[out] C         Cluster centroids k x p.
     * @param[out] sumD      Sum of distances to the assigned centroid for each cluster.
     * @param[out] D         Point-to-centroid distances (n x k), in the same cluster order as C.
     *
     * @return true on success. Invalid dimensions, aliased C and D, or failure of all replicates leave outputs unchanged.
     * @since 3.0.0
     */
    bool calculate(MatrixView<const double> X,
                   std::int32_t kClusters,
                   Vector<int>& idx,
                   Matrix<double>& C,
                   Vector<double>& sumD,
                   Matrix<double>& D);

    //=========================================================================================================
    /**
     * Clusters input data X from given initial centroids (MATLAB's numeric @c Start), running one replicate.
     *
     * @param[in] X          Input data (rows = points; cols = p dimensional space).
     * @param[in] start      Initial centroids k x p; k is the number of clusters.
     * @param[out] idx       Zero-based cluster index for each point, in input order.
     * @param[out] C         Cluster centroids k x p.
     * @param[out] sumD      Sum of distances to the assigned centroid for each cluster.
     * @param[out] D         Point-to-centroid distances (n x k), in the same cluster order as C.
     *
     * @return true on success. Invalid dimensions, aliased C and D, or failure of all replicates leave outputs unchanged.
     * @since 3.0.0
     */
    bool calculate(MatrixView<const double> X,
                   MatrixView<const double> start,
                   Vector<int>& idx,
                   Matrix<double>& C,
                   Vector<double>& sumD,
                   Matrix<double>& D);

private:
    //=========================================================================================================
    /**
     * Maps a distance string name to the corresponding enum.
     *
     * @param[in] name  Distance name ("sqeuclidean", "cityblock", etc.).
     * @return The matching KMeansDistance enum value.
     */
    static KMeansDistance distanceFromString(const std::string& name);

    //=========================================================================================================
    /**
     * Maps a start-method string name to the corresponding enum.
     *
     * @param[in] name  Start name ("sample", "uniform", "cluster").
     * @return The matching KMeansStart enum value.
     */
    static KMeansStart startFromString(const std::string& name);

    //=========================================================================================================
    /**
     * Maps an empty-action string name to the corresponding enum.
     *
     * @param[in] name  Empty-action name ("error", "drop", "singleton").
     * @return The matching KMeansEmptyAction enum value.
     */
    static KMeansEmptyAction emptyactFromString(const std::string& name);

    KMeansDistance m_distance;    /**< Distance metric to use. */
    KMeansStart m_start;          /**< Initialization strategy. */
    KMeansEmptyAction m_emptyact; /**< Empty-cluster action. */
    std::int32_t m_iReps;         /**< Number of replicates. */
    std::int32_t m_iMaxit;        /**< Max iterations per replicate. */
    bool m_bOnline;               /**< Whether to perform online updates. */

    std::mt19937 m_rng; /**< Mersenne Twister random number generator. */
};
} // NAMESPACE

#endif // MATH_KMEANS_H
