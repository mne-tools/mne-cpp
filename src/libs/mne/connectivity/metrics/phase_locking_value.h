//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     phase_locking_value.h
 * @author   Daniel Strohmeier <daniel.strohmeier@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     April 2018
 * @brief    Phase Locking Value (Lachaux, Rodriguez, Martinerie & Varela 1999) between every channel pair.
 *
 * The Phase Locking Value is the resultant length of the unit-modulus
 * cross-spectrum sample distribution,
 *
 *   PLV_{xy}(f) = | E[ S_{xy}(f) / |S_{xy}(f)| ] |
 *
 * with output in @c [0, 1]: 1 means the instantaneous phase difference
 * @c phi_x(f) - phi_y(f) is constant across trials (perfect inter-trial
 * phase locking at frequency @c f) and 0 means the phase differences are
 * uniformly distributed on the unit circle. Lachaux et al. (Human Brain
 * Mapping, 1999) introduced PLV to detect transient phase coupling
 * between visual-cortex sites in single-trial intracranial recordings
 * without the amplitude bias that affects coherence-based measures.
 *
 * Unlike imaginary coherence and the PLI family, PLV does not project out
 * the zero-lag component of the phase distribution: it is therefore
 * sensitive to genuine instantaneous coupling but cannot distinguish it
 * from common-reference / volume-conduction mixing. PLV is the right
 * choice for source-space analyses (where volume conduction is largely
 * absorbed into the inverse operator) and for paradigms in which zero-lag
 * locking is a hypothesis of interest; in sensor-space EEG/MEG it should
 * be reported alongside @ref mne::ImagCoherence or @ref mne::WeightedPhaseLagIndex.
 */

#ifndef CONNECTIVITY_PHASE_LOCKING_VALUE_H
#define CONNECTIVITY_PHASE_LOCKING_VALUE_H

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
 * Computes the Phase Locking Value of Lachaux et al. (HBM 1999).
 *
 * Each cross-spectral sample is divided by its magnitude (yielding a unit
 * complex number that encodes only the instantaneous phase difference)
 * and averaged across trials; PLV is the magnitude of that average. Per-
 * trial normalised cross-spectra are accumulated in
 * @ref ConnectivityData::IntermediateSumData and the resulting edge
 * weights are averaged over the frequency window defined on
 * @ref ConnectivityMetric.
 *
 * @brief Phase Locking Value estimator (Lachaux et al. 1999); amplitude-independent phase coupling, sensitive to zero-lag.
 *
 * @snippet ex_connectivity_metrics/main.cpp phase_locking_value_calculate
 */
class CONNECTIVITYSHARED_EXPORT PhaseLockingValue : public ConnectivityMetric
{
public:
    //=========================================================================================================
    /**
     * Constructs a PhaseLockingValue object.
     */
    explicit PhaseLockingValue();

    //=========================================================================================================
    /**
     * Calculates the phase locking value between the rows of the data matrix.
     *
     * @param[in] connectivitySettings   The input data and parameters.
     *
     * @return                   The connectivity information in form of a network structure.
     */
    static ConnectivityNetwork calculate(ConnectivityData& connectivitySettings);

protected:
    //=========================================================================================================
    /**
     * Computes the PLV values. This function gets called in parallel.
     *
     * @param[in] inputData                  The input data.
     * @param[out] vecPairCsdSum              The sum of all CSD matrices for each trial.
     * @param[out] vecPairCsdNormalizedSum    The sum of all normalized CSD matrices for each trial.
     * @param[in] mutex                      The mutex used to safely access vecPairCsdSum.
     * @param[in] iNRows                     The number of rows.
     * @param[in] iNFreqs                    The number of frequenciy bins.
     * @param[in] iNfft                      The FFT length.
     * @param[in] tapers                     The taper information.
     * @param[in] binStart                   First frequency bin of the half spectrum to use.
     * @param[in] binAmount                  Number of frequency bins to use.
     * @param[in] keepTrialData              Whether to keep the tapered spectra and cross-spectra of the trial.
     */
    static void compute(ConnectivityData::IntermediateTrialData& inputData,
                        std::vector<std::pair<int, Eigen::MatrixXcd>>& vecPairCsdSum,
                        std::vector<std::pair<int, Eigen::MatrixXcd>>& vecPairCsdNormalizedSum,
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
     * Reduces the PLV computation to a final result.
     *
     * @param[out] connectivitySettings   The input data.
     * @param[in] finalNetwork           The final network.
     */
    static void computePLV(ConnectivityData& connectivitySettings,
                           ConnectivityNetwork& finalNetwork);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // namespace mne

#endif // CONNECTIVITY_PHASE_LOCKING_VALUE_H
