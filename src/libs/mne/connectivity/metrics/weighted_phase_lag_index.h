//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     weighted_phase_lag_index.h
 * @author   Daniel Strohmeier <daniel.strohmeier@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     April 2018
 * @brief    Weighted Phase Lag Index (Vinck, Oostenveld, van Wingerden, Battaglia & Pennartz 2011) between every channel pair.
 *
 * The weighted PLI replaces the unweighted sign average used by @ref mne::PhaseLagIndex
 * with an imaginary-part-magnitude-weighted version,
 *
 *   wPLI_{xy}(f) = | E[ Im(S_{xy}(f)) ] | / E[ |Im(S_{xy}(f))| ]
 *
 * Vinck et al. (NeuroImage 2011) showed that this estimator dominates the
 * plain PLI on three counts: it is less sensitive to phase fluctuations
 * around the zero-lag line (because near-zero @c Im(S_{xy}) values
 * contribute proportionally little to both numerator and denominator), it
 * has lower sample-size bias, and it has higher statistical power to
 * detect genuine non-zero lag interactions in noisy MEG/EEG. Like PLI and
 * imaginary coherence, the construction guarantees rejection of zero-lag
 * volume-conduction / common-reference mixing.
 *
 * The output is bounded in @c [0, 1] and is still positively biased for
 * small numbers of trials. The squared, debiased variant
 * @ref mne::DebiasedSquaredWeightedPhaseLagIndex - also from Vinck et al.
 * (2011) - removes that small-sample bias analytically and should be
 * preferred when the trial count is low.
 */

#ifndef CONNECTIVITY_WEIGHTED_PHASE_LAG_INDEX_H
#define CONNECTIVITY_WEIGHTED_PHASE_LAG_INDEX_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../connectivity_global.h"
#include "connectivity_metric.h"
#include "../connectivity_data.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <vector>
#include <utility>
#include <mutex>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
// mne FORWARD DECLARATIONS
//=============================================================================================================

class ConnectivityNetwork;

//=============================================================================================================
/**
 * Computes the Weighted Phase Lag Index of Vinck et al. (NeuroImage 2011).
 *
 * Each channel pair is reduced to
 * @c |sum Im(S_{xy})| / sum |Im(S_{xy})|, weighting every cross-spectrum
 * sample by the magnitude of its imaginary part. This down-weights
 * near-zero-lag samples that dominate the bias of the plain @ref PhaseLagIndex
 * and yields higher detection power for true delayed interactions while
 * preserving the volume-conduction rejection property. Per-trial sums are
 * accumulated in @ref ConnectivityData::IntermediateSumData and shared
 * with @ref DebiasedSquaredWeightedPhaseLagIndex when both metrics are
 * requested in one batch.
 *
 * @brief Weighted Phase Lag Index estimator (Vinck et al. 2011); volume-conduction-robust with lower bias than PLI.
 *
 * @snippet ex_connectivity_metrics/main.cpp weighted_phase_lag_index_calculate
 */
class CONNECTIVITYSHARED_EXPORT WeightedPhaseLagIndex : public ConnectivityMetric
{
public:
    //=========================================================================================================
    /**
     * Constructs a WeightedPhaseLagIndex object.
     */
    explicit WeightedPhaseLagIndex();

    //=========================================================================================================
    /**
     * Calculates the WPLI between the rows of the data matrix.
     *
     * @param[in] connectivitySettings   The input data and parameters.
     *
     * @return                   The connectivity information in form of a network structure.
     */
    static ConnectivityNetwork calculate(ConnectivityData& connectivitySettings);

protected:
    //=========================================================================================================
    /**
     * Computes the WPLI values. This function gets called in parallel.
     *
     * @param[in] inputData              The input data.
     * @param[out] vecPairCsdSum          The sum of all CSD matrices for each trial.
     * @param[out] vecPairCsdImagAbsSum   The sum of all imag abs CSD matrices for each trial.
     * @param[in] mutex                  The mutex used to safely access vecPairCsdSum.
     * @param[in] iNRows                 The number of rows.
     * @param[in] iNFreqs                The number of frequenciy bins.
     * @param[in] iNfft                  The FFT length.
     * @param[in] tapers                 The taper information.
     * @param[in] binStart               First frequency bin of the half spectrum to use.
     * @param[in] binAmount              Number of frequency bins to use.
     * @param[in] keepTrialData          Whether to keep the tapered spectra and cross-spectra of the trial.
     */
    static void compute(ConnectivityData::IntermediateTrialData& inputData,
                        std::vector<std::pair<int, Eigen::MatrixXcd>>& vecPairCsdSum,
                        std::vector<std::pair<int, Eigen::MatrixXd>>& vecPairCsdImagAbsSum,
                        std::mutex& mutex,
                        int iNRows,
                        int iNFreqs,
                        int iNfft,
                        const std::pair<Eigen::MatrixXd, Eigen::VectorXd>& tapers,
                        int binStart,
                        int binAmount,
                        bool keepTrialData);

    //=========================================================================================================
    /**
     * Reduces the WPLI computation to a final result.
     *
     * @param[out] connectivitySettings   The input data.
     * @param[in] finalNetwork           The final network.
     */
    static void computeWPLI(ConnectivityData& connectivitySettings,
                            ConnectivityNetwork& finalNetwork);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // namespace mne

#endif // CONNECTIVITY_WEIGHTED_PHASE_LAG_INDEX_H
