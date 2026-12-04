//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     average_description.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     November 2026
 * @brief    Batch-averaging descriptors of MNE-C: rejection limits, averaging categories and the description of a job.
 *
 * Ports the three batch-averaging descriptor structs from MNE-C's
 * @c browser_types.h (@ref mne::RejectionParams, @ref mne::AverageCategory,
 * @ref mne::AverageDescription) so the @c mne_browse_raw "ave description"
 * files can be parsed and consumed verbatim. Together they describe
 * artifact-rejection thresholds, per-category timing and trigger logic,
 * and the file-level output settings used by the @c mne_process_raw
 * averaging pipeline.
 */

#ifndef CORE_AVERAGE_DESCRIPTION_H
#define CORE_AVERAGE_DESCRIPTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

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
 * @brief Artifact-rejection thresholds for the MNE-C batch averaging pipeline (gradiometer / magnetometer / EEG / EOG / ECG, peak-to-peak and flatness).
 *
 * Field-for-field port of @c rejDataRec from MNE-C @c browser_types.h.
 * Used by @ref AverageDescription to drive @c mne_process_raw's
 * peak-to-peak and flatness rejection when computing batch evokeds; the
 * default values match the MNE-C defaults so existing "ave description"
 * files keep producing identical results.
 *
 * @snippet ex_bem_source_spaces/main.cpp mne_average_description_usage
 */
struct CORESHARED_EXPORT RejectionParams
{
    float stimIgnore = 0.0f;         /**< Ignore this many seconds around the stimulus. */
    float megGradReject = 2000e-13f; /**< Gradiometer rejection (T/m). */
    float megMagReject = 3e-12f;     /**< Magnetometer rejection (T). */
    float eegReject = 100e-6f;       /**< EEG rejection (V). */
    float eogReject = 150e-6f;       /**< EOG rejection (V). */
    float ecgReject = 0.0f;          /**< ECG rejection (V). */
    float megGradFlat = 0.0f;        /**< Gradiometer flatness (T/m). */
    float megMagFlat = 0.0f;         /**< Magnetometer flatness (T). */
    float eegFlat = 0.0f;            /**< EEG flatness (V). */
    float eogFlat = 0.0f;            /**< EOG flatness (V). */
    float ecgFlat = 0.0f;            /**< ECG flatness (V). */
};

//=============================================================================================================
/**
 * @brief One averaging category in an MNE-C ave-description file: trigger logic, timing window, baseline interval and display color.
 *
 * Port of @c aveCategRec from MNE-C @c browser_types.h. Describes one
 * condition the batch averager produces: which trigger event (with
 * required previous / following events and ignore masks), the epoch time
 * window (@c tmin / @c tmax), the optional baseline interval, and the
 * post-processing flags (baseline correction, std-error vs.\ average,
 * absolute values).
 *
 * @snippet ex_bem_source_spaces/main.cpp mne_average_description_usage
 */
struct CORESHARED_EXPORT AverageCategory
{
    std::string comment;              /**< Description. */
    std::vector<unsigned int> events; /**< The interesting events. */
    unsigned int nextEvent = 0;       /**< Require this event next. */
    unsigned int prevEvent = 0;       /**< Require this event just before. */
    unsigned int ignore = 0;          /**< Which trigger lines to ignore. */
    unsigned int prevIgnore = 0;      /**< Ignore mask for previous event. */
    unsigned int nextIgnore = 0;      /**< Ignore mask for next event. */
    float delay = 0.0f;               /**< Stimulus delay (s). */
    float tmin = -0.2f;               /**< Minimum time (s). */
    float tmax = 0.5f;                /**< Maximum time (s). */
    float bmin = 0.0f;                /**< Baseline min (s). */
    float bmax = 0.0f;                /**< Baseline max (s). */
    bool doBaseline = false;          /**< Should we baseline? */
    bool doStdErr = false;            /**< Compute std error of mean? */
    bool doAbs = false;               /**< Compute absolute values? */
    float color[3] = {0, 0, 0};       /**< Display color (unused in batch). */
};

//=============================================================================================================
/**
 * @brief Top-level MNE-C ave-description record: comment, category list, shared rejection limits and output file paths.
 *
 * Port of @c aveDataRec from MNE-C @c browser_types.h. Owns the list of
 * @ref AverageCategory entries, the shared @ref RejectionParams, the
 * skew-correction flag and the I/O paths (output ave file, event source,
 * log file) so an entire batch-averaging job can be described as one
 * value.
 *
 * @snippet ex_bem_source_spaces/main.cpp mne_average_description_usage
 */
struct CORESHARED_EXPORT AverageDescription
{
    std::string comment;                     /**< Description. */
    std::vector<AverageCategory> categories; /**< The categories. */
    RejectionParams rej;                     /**< Rejection limits. */
    bool fixSkew = false;                    /**< Fix skew on trigger lines. */
    std::string filename;                    /**< Output file. */
    std::string eventFile;                   /**< Read events from here. */
    std::string logFile;                     /**< Save log here. */
};

} // NAMESPACE

#endif // CORE_AVERAGE_DESCRIPTION_H
