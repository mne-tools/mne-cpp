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

} // namespace mne

#endif // MNE_ANALYZE_INVERSE_H
