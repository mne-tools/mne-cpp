//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     covariance_description.h
 * @author   Matti Hamalainen <msh@nmr.mgh.harvard.edu>;
 *           Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.0.0
 * @date     February 2026
 * @brief    MNE-C covariance description: the time windows and rejection limits of a noise-covariance computation.
 *
 * Mirrors the covariance description entries used by @c mne_process_raw (@c --cov) to declare
 * covariance computations (events, time range, baseline, rejection thresholds), so the existing
 * description files continue to drive mne-cpp's batch processing without reformatting. Beside
 * @ref average_description.h, which describes averaging the same way.
 */

#ifndef CORE_COVARIANCE_DESCRIPTION_H
#define CORE_COVARIANCE_DESCRIPTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "average_description.h"
#include "core_global.h"

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * Covariance matrix computation definition.
 * Ported from covDefRec (MNE-C browser_types.h).
 *
 * @snippet ex_mne_api/main.cpp mne_cov_description_usage
 */
struct CORESHARED_EXPORT CovDefinition
{
    std::vector<unsigned int> events; /**< The interesting events. */
    unsigned int ignore = 0;          /**< Which trigger lines to ignore. */
    float delay = 0.0f;               /**< Apply this delay to the stimulus time point. */
    float tmin = -0.2f;               /**< Minimum time (s). */
    float tmax = 0.0f;                /**< Maximum time (s). */
    float bmin = 0.0f;                /**< Baseline min (s). */
    float bmax = 0.0f;                /**< Baseline max (s). */
    bool doBaseline = false;          /**< Should we baseline first? */
};

//=============================================================================================================
/**
 * Covariance matrix computation specification.
 * Ported from covDataRec (MNE-C browser_types.h).
 *
 * @snippet ex_mne_api/main.cpp mne_cov_description_usage
 */
struct CORESHARED_EXPORT CovDescription
{
    std::vector<CovDefinition> defs; /**< Definition sections. */
    mne::RejectionParams rej;        /**< Rejection limits. */
    bool removeSampleMean = true;    /**< Remove the mean at each sample. */
    bool fixSkew = false;            /**< Fix skew on trigger lines. */
    std::string filename;            /**< Output file. */
    std::string eventFile;           /**< Read events from here. */
    std::string logFile;             /**< Save log here. */
};

} // namespace mne

#endif // CORE_COVARIANCE_DESCRIPTION_H
