//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2017-2026 MNE-CPP Authors
 *
 * @file     connectivity.h
 * @author   Lorenz Esch <lorenz.esch@tu-ilmenau.de>;
 *           Gabriel Motta <gabrielbenmotta@gmail.com>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    0.1.0
 * @date     March 2017
 * @brief    Umbrella include header that exposes the full mne_connectivity public surface in a single include.
 *
 * mne_connectivity computes functional connectivity (coherence, phase-lag and phase-locking measures,
 * correlation, Granger causality, DTF, PDC) and represents the result as a @ref mne::ConnectivityNetwork.
 */

#ifndef CONNECTIVITY_H
#define CONNECTIVITY_H

//=============================================================================================================
// CONNECTIVITY LIBRARY HEADERS
//=============================================================================================================

#include "connectivity_global.h"
#include "metrics/amplitude_envelope_correlation.h"
#include "metrics/connectivity_metric.h"
#include "metrics/correlation.h"
#include "metrics/cross_correlation.h"
#include "metrics/coherency.h"
#include "metrics/coherence.h"
#include "metrics/imag_coherence.h"
#include "metrics/unbiased_squared_phase_lag_index.h"
#include "metrics/phase_locking_value.h"
#include "metrics/weighted_phase_lag_index.h"
#include "metrics/debiased_squared_weighted_phase_lag_index.h"
#include "metrics/phase_lag_index.h"
#include "metrics/mvar_model.h"
#include "metrics/granger_causality.h"
#include "metrics/directed_transfer_function.h"
#include "metrics/partial_directed_coherence.h"
#include "network/connectivity_network.h"
#include "network/network_node.h"
#include "network/network_edge.h"
#include "connectivity_data.h"
#include "compute_connectivity.h"

#endif // CONNECTIVITY_H
