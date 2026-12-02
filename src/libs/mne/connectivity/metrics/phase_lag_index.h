//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     phase_lag_index.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Daniel Strohmeier <daniel.strohmeier@gmail.com>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     January 2018
 * @brief    Phase Lag Index (Stam, Nolte & Daffertshofer 2007) between every channel pair.
 *
 * The Phase Lag Index measures the asymmetry of the cross-spectral phase
 * distribution about zero,
 *
 *   PLI_{xy}(f) = | E[ sign( Im( S_{xy}(f) ) ) ] |
 *
 * with output in @c [0, 1]: 0 means phase differences are symmetric about
 * 0 or pi (i.e. dominated by zero-lag mixing) and 1 means the phase lag
 * always has the same sign (perfect, consistently lagged or leading
 * interaction). Stam, Nolte and Daffertshofer (Human Brain Mapping, 2007)
 * introduced PLI specifically to suppress the spurious connectivity that
 * volume conduction and common-reference effects produce in EEG/MEG
 * sensor-space coherence: any pair of channels driven by the same source
 * with constant gains has a phase difference of exactly 0 or pi and
 * therefore PLI = 0 by construction.
 *
 * PLI shares the anti-leakage property of imaginary coherence but, being
 * amplitude-independent, is more robust to amplitude artefacts at the cost
 * of being biased upward for small samples and discontinuous around the
 * zero-phase line. The weighted variants @ref mne::WeightedPhaseLagIndex and
 * @ref mne::DebiasedSquaredWeightedPhaseLagIndex (Vinck et al., 2011) and the
 * sample-bias correction @ref mne::UnbiasedSquaredPhaseLagIndex address those
 * shortcomings.
 */

#ifndef CONNECTIVITY_PHASE_LAG_INDEX_H
#define CONNECTIVITY_PHASE_LAG_INDEX_H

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
 * Computes the Phase Lag Index of Stam, Nolte & Daffertshofer (2007).
 *
 * For every channel pair the estimator averages @c sign(Im(S_{xy}(f)))
 * across DPSS-tapered trial spectra and returns the magnitude of that
 * average. Zero-lag mixing (volume conduction, common reference) yields
 * sign = 0 and is rejected; consistently lagged or leading interactions
 * yield magnitudes close to 1. The per-trial accumulation is parallelised
 * over trials on the global @ref mne::ThreadPool and reduced under a single mutex.
 *
 * @brief Phase Lag Index estimator (Stam et al. 2007); rejects zero-lag volume-conduction mixing.
 *
 * @snippet ex_connectivity_metrics/main.cpp phase_lag_index_calculate
 */
class CONNECTIVITYSHARED_EXPORT PhaseLagIndex : public ConnectivityMetric
{
public:
    //=========================================================================================================
    /**
     * Constructs a PhaseLagIndex object.
     */
    explicit PhaseLagIndex();

    //=========================================================================================================
    /**
     * Calculates the PLI between the rows of the data matrix.
     *
     * @param[in] connectivitySettings   The input data and parameters.
     *
     * @return                   The connectivity information in form of a network structure.
     */
    static ConnectivityNetwork calculate(ConnectivityData& connectivitySettings);

protected:
    //=========================================================================================================
    /**
     * Computes the PLI values. This function gets called in parallel.
     *
     * @param[in] inputData              The input data.
     * @param[out] vecPairCsdSum          The sum of all CSD matrices for each trial.
     * @param[out] vecPairCsdImagSignSum  The sum of all imag sign CSD matrices for each trial.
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
                        std::vector<std::pair<int, Eigen::MatrixXd>>& vecPairCsdImagSignSum,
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
     * Reduces the PLI computation to a final result.
     *
     * @param[out] connectivitySettings   The input data.
     * @param[in] finalNetwork           The final network.
     */
    static void computePLI(ConnectivityData& connectivitySettings,
                           ConnectivityNetwork& finalNetwork);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // namespace mne

#endif // CONNECTIVITY_PHASE_LAG_INDEX_H
