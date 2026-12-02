//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     directed_transfer_function.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.0
 * @date     April 2026
 * @brief    Directed Transfer Function (Kaminski & Blinowska 1991) between every channel pair, derived from a fitted MVAR transfer function.
 *
 * The DTF normalises each row of the squared MVAR transfer matrix to a
 * unit sum,
 *
 *   DTF_{ij}(f) = |H_{ij}(f)|^2 / sum_k |H_{ik}(f)|^2
 *
 * which can be read as the fraction of the spectral power that channel
 * @c i would have at frequency @c f that originates from channel @c j
 * relative to all other channels in the model. Output is non-negative,
 * bounded by 1, and asymmetric (@c DTF_{ij} != DTF_{ji} in general).
 * Kaminski and Blinowska (Biological Cybernetics, 1991) introduced DTF
 * for multi-channel EEG to track stimulus-driven propagation patterns
 * across cortex, and it remains a popular reference for directed flow in
 * multivariate spectral analysis.
 *
 * Unlike @ref mne::PartialDirectedCoherence, DTF includes both direct and
 * indirect causal pathways: an indirect interaction @c j -> k -> i shows
 * up as a non-zero @c DTF_{ij}. The two metrics are therefore
 * complementary and are usually reported alongside @ref mne::GrangerCausality,
 * with all three computed from the same @ref mne::MVARModel fit.
 */

#ifndef DIRECTEDTRANSFERFUNCTION_H
#define DIRECTEDTRANSFERFUNCTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "../connectivity_global.h"

#include "connectivity_metric.h"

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
class ConnectivityData;

//=============================================================================================================
/**
 * Directed Transfer Function estimator of Kaminski & Blinowska (1991).
 *
 * Computes @c DTF_{ij}(f) = |H_{ij}(f)|^2 / sum_k |H_{ik}(f)|^2 from the
 * transfer matrix @c H delivered by @ref MVARModel and reduces it to a
 * scalar edge weight by averaging over the frequency window defined on
 * @ref ConnectivityMetric. The resulting @ref ConnectivityNetwork is directional and
 * includes both direct and indirect causal pathways - use
 * @ref PartialDirectedCoherence for direct-only flow.
 *
 * @brief Directed Transfer Function estimator (Kaminski & Blinowska 1991); directional, includes indirect paths.
 * @since 2.2.0
 *
 * @snippet ex_connectivity_metrics/main.cpp directed_transfer_function_calculate
 */
class CONNECTIVITYSHARED_EXPORT DirectedTransferFunction : public ConnectivityMetric
{
public:
    //=========================================================================================================
    /**
     * Constructs a DirectedTransferFunction object.
     */
    explicit DirectedTransferFunction();

    //=========================================================================================================
    /**
     * Calculates the Directed Transfer Function between all channel pairs.
     *
     * @param[in] connectivitySettings   The input data and parameters.
     *
     * @return                   The connectivity information in form of a network structure.
     *
     * @since 2.2.0
     */
    static ConnectivityNetwork calculate(ConnectivityData& connectivitySettings);
};

//=============================================================================================================
// INLINE DEFINITIONS
//=============================================================================================================
} // namespace mne

#endif // DIRECTEDTRANSFERFUNCTION_H
