//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     coherency.h
 * @author   Daniel Strohmeier <daniel.strohmeier@gmail.com>;
 *           Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     April 2018
 * @brief    Complex coherency between every channel pair and its two reductions: magnitude (coherence) and imaginary part (imaginary coherence).
 *
 * Coherency is the normalised cross-spectrum,
 *
 *   Coh_{xy}(f) = S_{xy}(f) / sqrt(S_{xx}(f) * S_{yy}(f))
 *
 * a complex-valued quantity whose magnitude is the classical coherence in
 * [0, 1] and whose argument is the average phase lag between the two
 * signals at frequency @c f. Splitting it into real and imaginary parts is
 * the basis of the volume-conduction-robust imaginary-coherence estimator
 * of Nolte et al. (NeuroImage, 2004): only non-zero phase lag (i.e. true
 * interaction with finite conduction delay) survives projection onto the
 * imaginary axis, while instantaneous common-reference / volume-conduction
 * mixing contributes only to the real axis and is rejected.
 *
 * The per-trial workhorse @c mne::Coherency::compute "Coherency::compute" computes DPSS tapered
 * spectra and accumulates the cross-spectral and auto-spectral sums into
 * the shared @ref mne::ConnectivityData::IntermediateSumData. The two
 * public reductions, @ref mne::Coherency::calculateAbs "calculateAbs" and @ref mne::Coherency::calculateImag "calculateImag", then divide
 * by the running auto-spectral norms and average over the frequency window
 * defined on @ref mne::ConnectivityMetric to produce the scalar edge weights of the
 * returned @ref mne::ConnectivityNetwork.
 */

#ifndef COHERENCY_H
#define COHERENCY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../connectivity_global.h"
#include "connectivity_metric.h"
#include "../connectivity_data.h"
#include "../network/network_edge.h"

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
 * Shared core of the coherence / imaginary-coherence family.
 *
 * @c mne::Coherency::compute "compute" fills the per-trial DPSS spectra and accumulates the cross-
 * and auto-spectral sums in @ref ConnectivityData::IntermediateSumData.
 * The two public reductions then collapse the complex coherency to a real
 * scalar per channel pair: @ref calculateAbs returns |Coh_{xy}(f)|^2
 * (classical magnitude-squared coherence, symmetric, sensitive to
 * zero-lag mixing) and @ref calculateImag returns |Im(Coh_{xy}(f))|, the
 * volume-conduction-robust imaginary coherence of Nolte et al. (2004).
 *
 * @brief Complex coherency core; produces magnitude-squared and imaginary-part reductions for downstream metrics.
 *
 * @snippet ex_connectivity_metrics/main.cpp coherency_calculate_abs
 */
class CONNECTIVITYSHARED_EXPORT Coherency : public ConnectivityMetric
{
public:
    //=========================================================================================================
    /**
     * Constructs a Coherency object.
     */
    explicit Coherency();

    //=========================================================================================================
    /**
     * Calculates the absolute value of coherency of the rows of the data matrix.
     *
     * @param[out]   finalNetwork          The resulting network.
     * @param[in]   connectivitySettings  The input data and parameters.
     */
    static void calculateAbs(ConnectivityNetwork& finalNetwork,
                             ConnectivityData& connectivitySettings);

    //=========================================================================================================
    /**
     * Calculates the imaginary part of coherency of the rows of the data matrix.
     *
     * @param[out]   finalNetwork          The resulting network.
     * @param[in]   connectivitySettings  The input data and parameters.
     */
    static void calculateImag(ConnectivityNetwork& finalNetwork,
                              ConnectivityData& connectivitySettings);

private:
    //=========================================================================================================
    /**
     * Computes the coherency values. This function gets called in parallel.
     *
     * @param[in]   inputData           The input data.
     * @param[out]   matPsdSum           The sum of all PSD matrices for each trial.
     * @param[out]   vecPairCsdSum       The sum of all CSD matrices for each trial.
     * @param[in]   mutex               The mutex used to safely access matPsdSum and vecPairCsdSum.
     * @param[in]   iNRows              The number of rows.
     * @param[in]   iNFreqs             The number of frequenciy bins.
     * @param[in]   iNfft               The FFT length.
     * @param[in]   tapers              The taper information.
     * @param[in] binStart              First frequency bin of the half spectrum to use.
     * @param[in] binAmount             Number of frequency bins to use.
     * @param[in] keepTrialData         Whether to keep the tapered spectra and cross-spectra of the trial.
     */
    static void compute(ConnectivityData::IntermediateTrialData& inputData,
                        Eigen::MatrixXd& matPsdSum,
                        std::vector<std::pair<int, Eigen::MatrixXcd>>& vecPairCsdSum,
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
     * Returns the edges of one row of the cross-spectra, coherency weighted by @p weight. This function gets
     * called in parallel; the caller adds the rows to the network in order.
     */
    static std::vector<NetworkEdge> rowEdges(const std::pair<int, Eigen::MatrixXcd>& pairInput,
                                             const Eigen::MatrixXd& matPsdSum,
                                             bool imaginary);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // namespace mne

#endif // COHERENCY_H
