//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2018-2026 MNE-CPP Authors
 *
 * @file     cross_correlation.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Juan GPC <jgarciaprieto@mgh.harvard.edu>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     January 2018
 * @brief    Time-lagged cross-correlation between every channel pair, computed via the inverse FFT of the cross-spectrum.
 *
 * For two zero-mean signals @c x and @c y the cross-correlation is
 *
 *   c_{xy}(tau) = E[ x[t] * y[t + tau] ]
 *
 * which by the Wiener-Khinchin theorem equals the inverse Fourier
 * transform of the cross-spectrum @c S_{xy}(f). This implementation
 * therefore reuses the DPSS-tapered FFTs computed by the spectral metrics
 * and runs an @c IFFT on @c S_{xy} to obtain @c c_{xy}(tau) for all lags
 * in @c [-Nfft/2, Nfft/2); the edge weight stored on the @ref mne::ConnectivityNetwork is
 * the maximum absolute correlation over the lag axis, which gives a
 * lag-robust scalar similarity measure suitable for detecting delayed
 * coupling that zero-lag @ref mne::Correlation would miss.
 *
 * Like @ref mne::Correlation this is a broadband time-domain estimator with no
 * rejection of volume conduction or common-reference mixing; the lag at
 * which the maximum occurs can however be inspected separately and used
 * as a coarse conduction-delay estimate.
 */

#ifndef CONNECTIVITY_CROSS_CORRELATION_H
#define CONNECTIVITY_CROSS_CORRELATION_H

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
 * Computes the time-lagged cross-correlation between every channel pair via
 * the inverse FFT of the DPSS-tapered cross-spectrum, and reduces it to
 * the maximum absolute correlation over the lag axis.
 *
 * Per-trial computations run on the global @ref mne::ThreadPool
 * and are accumulated under a single mutex. The estimator is broadband
 * and does not reject zero-lag mixing, but - unlike @ref Correlation -
 * is sensitive to delayed coupling because the lag axis is searched.
 *
 * @brief Time-lagged cross-correlation estimator; broadband, sensitive to delayed coupling.
 *
 * @snippet ex_connectivity_metrics/main.cpp cross_correlation_calculate
 */
class CONNECTIVITYSHARED_EXPORT CrossCorrelation : public ConnectivityMetric
{
public:
    //=========================================================================================================
    /**
     * Constructs a CrossCorrelation object.
     */
    explicit CrossCorrelation();

    //=========================================================================================================
    /**
     * Calculates the cross correlation between the rows of the data matrix.
     *
     * @param[in] connectivitySettings   The input data and parameters.
     *
     * @return                   The connectivity information in form of a network structure.
     */
    static ConnectivityNetwork calculate(ConnectivityData& connectivitySettings);

protected:
    //=========================================================================================================
    /**
     * Calculates the connectivity matrix for a given input data matrix based on the cross correlation coefficient.
     *
     * @param[in]   inputData           The input data.
     * @param[out]   matDist             The sum of all edge weights.
     * @param[in]   mutex               The mutex used to safely access matDist.
     * @param[in]   iNfft               The FFT length.
     * @param[in]   tapers              The taper information.
     * @param[in] keepTrialData         Whether to keep the tapered spectra and cross-spectra of the trial.
     */
    static void compute(ConnectivityData::IntermediateTrialData& inputData,
                        Eigen::MatrixXd& matDist,
                        std::mutex& mutex,
                        int iNfft,
                        const std::pair<Eigen::MatrixXd, Eigen::VectorXd>& tapers,
                        bool keepTrialData);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // namespace mne

#endif // CONNECTIVITY_CROSS_CORRELATION_H
