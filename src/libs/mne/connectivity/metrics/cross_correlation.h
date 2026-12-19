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
 * @brief    Peak normalised cross-correlation between every channel pair, the mean over the trials.
 *
 * For two signals @c x and @c y of a trial, their means removed, the normalised cross-correlation at lag @c tau is
 *
 *   r_{xy}(tau) = sum_t x[t + tau] * y[t] / (||x|| * ||y||),
 *
 * scipy.signal.correlate(x, y, mode="full") divided by the norms (MATLAB's xcorr(x, y, "coeff")), in [-1, 1] and 1 at
 * lag 0 of a signal with itself. The edge weight stored on the @ref mne::ConnectivityNetwork is the peak of |r_{xy}|
 * over all lags, averaged over the trials: a measure in [0, 1] that, unlike the zero-lag @ref mne::Correlation, also
 * finds delayed or inverted coupling. It has no counterpart in MNE-Python or mne-connectivity.
 *
 * Like @ref mne::Correlation this is a broadband time-domain estimator with no rejection of volume conduction or
 * common-reference mixing: band-pass the data first for a band.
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
 * Computes the peak over all lags of the absolute normalised cross-correlation of every channel pair of each trial,
 * scipy.signal.correlate(x, y, mode="full") of the demeaned rows divided by their norms, and averages it over the
 * trials. Per-trial computations run on the global @ref mne::ThreadPool.
 *
 * @brief Peak normalised cross-correlation (MATLAB's xcorr "coeff"); broadband, sensitive to delayed coupling.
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
     * Calculates the peak absolute normalised cross-correlation of every pair of rows of a trial.
     *
     * @param[in] inputData      The trial.
     *
     * @return                   The peaks, rows x rows; 0 for a constant row.
     */
    static Eigen::MatrixXd compute(const ConnectivityData::IntermediateTrialData& inputData);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // namespace mne

#endif // CONNECTIVITY_CROSS_CORRELATION_H
