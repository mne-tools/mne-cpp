//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2025-2026 MNE-CPP Authors
 *
 * @file     source_connectivity.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     June 2025
 * @brief    Lightweight pairwise source-connectivity container that travels alongside a source estimate.
 *
 * @ref mne::SourceConnectivity stores one @c N×N connectivity matrix
 * between source-space grid points together with its measure name
 * (coherence, imCoh, PLV, PLI, wPLI, Granger, PDC, DTF, ...), direction
 * flag and frequency/time window. The struct is deliberately decoupled
 * from the connectivity library so an @ref mne::SourceEstimate can carry
 * multiple connectivity layers (one per band / window) without pulling
 * in the full CONNECTIVITY graph machinery.
 */

#ifndef INV_SOURCE_CONNECTIVITY_H
#define INV_SOURCE_CONNECTIVITY_H

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Stores a pairwise connectivity measure between source locations (grid points, sEEG contacts, etc.).
 * The matrix is [N x N] where N equals the number of sources in the parent SourceEstimate.
 * Each SourceConnectivity instance represents one metric in one frequency band and time window.
 * For frequency-resolved connectivity, add one entry per band to the parent's connectivity vector.
 *
 * This struct is intentionally lightweight and self-contained — it does not depend on the
 * connectivity library.  Application code can populate it from Network::connectivity_matrix().
 *
 * @brief Pairwise source connectivity matrix with measure, directionality, and frequency/time metadata.
 *
 * @snippet ex_inv_api/main.cpp inv_source_estimate_token_usage
 */
struct SourceConnectivity
{
    Eigen::MatrixXd matrix; /**< [N x N] connectivity values between sources. */
    std::string measure;    /**< Metric name, e.g. "coh", "imcoh", "plv", "pli", "wpli", "granger", "pdc", "dtf". */
    bool directed;          /**< True for directed measures (Granger, PDC, DTF); false for undirected (COH, PLV, PLI). */
    float fmin;             /**< Lower frequency bound (Hz); 0 if broadband / time-domain. */
    float fmax;             /**< Upper frequency bound (Hz); 0 if broadband / time-domain. */
    float tmin;             /**< Start of the time window (s) this connectivity represents. */
    float tmax;             /**< End of the time window (s) this connectivity represents. */

    SourceConnectivity()
    : directed(false)
    , fmin(0.0f)
    , fmax(0.0f)
    , tmin(0.0f)
    , tmax(0.0f)
    {
    }
};

} // NAMESPACE mne_inv

#endif // INV_SOURCE_CONNECTIVITY_H
