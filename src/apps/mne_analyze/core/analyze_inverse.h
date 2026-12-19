//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     analyze_inverse.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    The Forward, Covariance and Inverse steps of MNE Analyze: the names of the files they write.
 */

#ifndef MNE_ANALYZE_INVERSE_H
#define MNE_ANALYZE_INVERSE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include <mne/base/base.h>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @param[in] file  A FIFF file, e.g. sample_audvis_raw.fif or sample_audvis-ave.fif.
 *
 * @return Its name without the extension and without the ending MNE gives its kind ("-ave", "-raw", "_raw", "-fwd",
 *         "-cov", "-inv"): "sample_audvis", "sample_audvis".
 *
 * @since 3.0.0
 */
std::string analyze_fiff_stem(const std::filesystem::path& file);

//=============================================================================================================
/**
 * @param[in] source_space  The source space file, e.g. sample-oct-6-src.fif.
 *
 * @return The spacing in its name, e.g. "oct-6", "ico-4", "all"; the stem without "-src" if it names none.
 *
 * @since 3.0.0
 */
std::string analyze_source_space_spacing(const std::filesystem::path& source_space);

//=============================================================================================================
/**
 * @param[in] measurement   The measurement whose sensors the forward solution is computed for.
 * @param[in] source_space  The source space.
 * @param[in] meg           Whether MEG is included.
 * @param[in] eeg           Whether EEG is included.
 *
 * @return The forward solution file next to the measurement, named as MNE-C's mne_do_forward_solution and the MNE
 *         sample data name it: <stem>-meg-eeg-oct-6-fwd.fif.
 *
 * @since 3.0.0
 */
std::filesystem::path analyze_forward_file(const std::filesystem::path& measurement, const std::filesystem::path& source_space, bool meg, bool eeg);

//=============================================================================================================
/**
 * @param[in] forward   The forward solution.
 * @param[in] fixed     Whether the operator has fixed orientations.
 *
 * @return The inverse operator file next to the forward solution: <stem>-inv.fif, <stem>-fixed-inv.fif.
 *
 * @since 3.0.0
 */
std::filesystem::path analyze_inverse_file(const std::filesystem::path& forward, bool fixed);

//=============================================================================================================
/**
 * @param[in] result    The result of analyze.covariance.compute.
 *
 * @return What estimated the covariance, for the Covariance step: the method kept and, when several were tried,
 *         its cross-validated log-likelihood and those of the others, e.g. "shrunk, log-likelihood -1466.6
 *         (empirical -1574.6)"; ", regularised" when the empirical covariance was regularised; empty without a method.
 *
 * @since 3.0.0
 */
std::string analyze_covariance_summary(const JSONValue& result);

//=============================================================================================================
/**
 * The message of MNE-Python's apply_inverse() for EEG without the average reference projector (_check_reference).
 *
 * @since 3.0.0
 */
inline constexpr std::string_view kAnalyzeEegReferenceMessage = "EEG average reference (using a projector) is mandatory for modeling";

//=============================================================================================================
/**
 * The message of MNE-Python's apply_inverse() for EEG of a custom reference (info["custom_ref_applied"],
 * _check_reference).
 *
 * @since 3.0.0
 */
inline constexpr std::string_view kAnalyzeCustomReferenceMessage = "Custom EEG reference is not allowed for inverse modeling";

//=============================================================================================================
/**
 * Why the EEG of a measurement cannot be inverse modelled, as MNE-Python's _check_reference(inst, ch_names): the
 * measurement's good electrode channels among @p channels have no average reference projector
 * (needs_eeg_average_ref_proj(), kAnalyzeEegReferenceMessage) or hold a custom reference (Info::custom_ref_applied,
 * kAnalyzeCustomReferenceMessage). The average reference projector cures both (analyze.evoked.eeg_reference, as
 * MNE-Python's set_eeg_reference(projection=True), which clears custom_ref_applied).
 *
 * @param[in] info       The measurement info, e.g. of the evoked responses.
 * @param[in] channels   The channels of the inverse operator or the forward solution; empty for every channel.
 *
 * @return kAnalyzeEegReferenceMessage, kAnalyzeCustomReferenceMessage or empty when the EEG can be modelled.
 *
 * @since 3.0.0
 */
std::string_view analyze_eeg_reference_issue(const Info& info, const std::vector<std::string>& channels);

//=============================================================================================================
/**
 * @param[in] info       The measurement info, e.g. of the evoked responses.
 * @param[in] channels   The channels of the inverse operator or the forward solution; empty for every channel.
 *
 * @return Whether the EEG of a measurement cannot be inverse modelled (analyze_eeg_reference_issue()).
 *
 * @since 3.0.0
 */
bool analyze_needs_eeg_reference(const Info& info, const std::vector<std::string>& channels);

//=============================================================================================================
/**
 * @param[in] info       The measurement info.
 * @param[in] channels   The channels of the inverse operator or the forward solution; empty for every channel.
 * @param[in] file       The file of the measurement, named in the message.
 *
 * @return The message of analyze_eeg_reference_issue() of the measurement, beginning with the issue; empty for none.
 *
 * @since 3.0.0
 */
std::string analyze_eeg_reference_error(const Info& info, const std::vector<std::string>& channels, const std::string& file);

//=============================================================================================================
/**
 * @param[in] message   An error message.
 *
 * @return Whether it is one of analyze_eeg_reference_issue(), which the average reference projector cures.
 *
 * @since 3.0.0
 */
bool analyze_is_eeg_reference_error(std::string_view message);

//=============================================================================================================
/**
 * The name of the evoked responses with the EEG average reference projector added (analyze.evoked.eeg_reference):
 * "<stem>-avgref-ave.fif" beside @p evoked, e.g. sample_audvis-avgref-ave.fif.
 *
 * @param[in] evoked   The evoked responses.
 *
 * @return The file.
 *
 * @since 3.0.0
 */
std::filesystem::path analyze_eeg_reference_file(const std::filesystem::path& evoked);

} // namespace mne

#endif // MNE_ANALYZE_INVERSE_H
