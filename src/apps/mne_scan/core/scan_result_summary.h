//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     scan_result_summary.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The peaks of the evoked responses and source estimates MNE Scan publishes, for the JSON summaries of
 *           observe.result, so scripts, agents and the workflow scenarios compare them with MNE-Python.
 */

#ifndef MNE_SCAN_RESULT_SUMMARY_H
#define MNE_SCAN_RESULT_SUMMARY_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class EvokedSet;
class SourceSpaces;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The evoked responses of a set with their peaks per channel type, as mne.Evoked.get_peak(ch_type, mode="abs",
 * return_amplitude=True) finds them: the good channels of the type (bad ones left out), the largest absolute value
 * over channels and times, the first in channel order on a tie.
 *
 * @param[in] set   The evoked responses and their measurement info.
 *
 * @return [{"comment", "nave", "tmin", "tmax", "samples", "peaks": {"grad"|"mag"|"eeg": {"channel", "time" (s),
 *         "sample" (index into the response), "value" (signed, T/m, T or V)}}}], a type only if the response has good
 *         channels of it.
 *
 * @since 3.0.0
 */
JSONArray evoked_peaks_json(const EvokedSet& set);

//=============================================================================================================
/**
 * Where the largest absolute value of a source estimate lies on the cortex or in the volume of its source space.
 *
 * @param[in] values        One value per source, the vertices of the source spaces in their order (left, then right).
 * @param[in] spaces        The source spaces of the estimate's forward solution.
 * @param[in] subjects_dir  The FreeSurfer subjects folder with <subject>/label/lh.aparc.annot and rh.aparc.annot; empty
 *                          or without the annotation, the peak has no label. A source space without the name of its
 *                          subject takes the first subject whose annotation has as many vertices as its surface.
 *
 * @return {"source" (index into the estimate), "value", "magnitude" (|value|), "space" ("surface" or "volume"),
 *         "hemisphere" ("lh" or "rh", a surface only), "vertex" (of the cortical surface or the volume grid),
 *         "position_mm", "frame" ("MRI (surface RAS)" or "head", the frame of the source space), "subject", "label"
 *         (aparc, e.g. "superiortemporal-lh", a surface only)}, or an empty object if the estimate does not fit the
 *         source spaces.
 *
 * @since 3.0.0
 */
JSONObject estimate_peak_json(const Eigen::VectorXd& values, const SourceSpaces& spaces, const std::filesystem::path& subjects_dir);

} // namespace mne

#endif // MNE_SCAN_RESULT_SUMMARY_H
