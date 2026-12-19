//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     eeg_reference.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    2.2.1
 * @date     May 2026
 * @brief    EEG re-referencing operators — common-average, single-electrode and REST.
 *
 * Every EEG measurement is implicitly a potential difference between an
 * active electrode and a reference; changing that reference is therefore
 * a linear operation on the data matrix. The functions in this header
 * build and apply the most widely used reference operators: subtraction
 * of a single electrode (or the average of a few), the common-average
 * reference (CAR), and — where a forward model is supplied — the reference
 * electrode standardisation technique (REST) which projects the data to
 * the equivalent reference at infinity.
 *
 * Re-referencing is implemented as a single matrix multiplication so that
 * channel covariances and inverse operators remain valid after re-
 * referencing, provided the same operator is also applied to the noise
 * covariance.
 *
 * @snippet ex_dsp_artifacts/main.cpp set_eeg_reference_usage
 */

#ifndef EEG_REFERENCE_H
#define EEG_REFERENCE_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dsp_global.h"

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Info;
}

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * @brief Re-reference EEG channels to average, specific channel(s), or REST.
 *
 * Only modifies rows of good EEG channels (kind == FIFFV_EEG_CH, not in info.bads), as
 * mne.set_eeg_reference does. Bad and non-EEG channels are left untouched.
 *
 * @param[in,out] data          Data matrix (n_channels x n_times). Modified in-place.
 * @param[in,out] info          Measurement info (identifies EEG channels; receives the projector).
 * @param[in]     refChannels   Reference channel name(s).
 *                              - Empty or "average" -> average reference (mean of all good EEG channels).
 *                              - Single channel name -> re-reference to that channel.
 *                              - Multiple channel names -> re-reference to mean of those channels.
 * @param[in]     projection    Average reference only: append an inactive average-reference projector over
 *                              the good EEG channels to info.projs (mne make_eeg_average_ref_proj) and leave
 *                              the data unchanged. Nothing is added if one is already present
 *                              (has_eeg_average_ref_proj()).
 *
 * As MNE-Python, re-referencing the data marks info.custom_ref_applied (FIFFV_MNE_CUSTOM_REF_ON), adding the projector
 * clears it, and data of another custom reference type (a current source density) are left as they are.
 */
DSPSHARED_EXPORT void set_eeg_reference(Eigen::MatrixXd& data,
                                        mne::Info& info,
                                        const mne::StringList& refChannels = {},
                                        bool projection = false);

//=============================================================================================================
/**
 * Whether the projectors of @p info hold an average reference of every good electrode channel (EEG, ECoG, sEEG,
 * DBS), as MNE-Python's _has_eeg_average_ref_proj: projectors of kind FIFFV_PROJ_ITEM_EEG_AVREF or described
 * "Average ... reference" whose channels together cover them.
 *
 * @param[in] info           Measurement info.
 * @param[in] check_active   Whether only active projectors count (the reference applied to the data).
 *
 * @return Whether there is one; false without good electrode channels.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT bool has_eeg_average_ref_proj(const mne::Info& info, bool check_active = false);

//=============================================================================================================
/**
 * Whether inverse modelling of @p info needs an average reference projector first, as MNE-Python's
 * _needs_eeg_average_ref_proj: no custom reference is applied (info.custom_ref_applied) and it has good electrode
 * channels (EEG, ECoG, sEEG, DBS) but no average reference projector of them. MNE-Python's make_inverse_operator()
 * warns then and apply_inverse() refuses with "EEG average reference (using a projector) is mandatory for modeling";
 * set_eeg_reference(projection = true) adds it. Of data with a custom reference apply_inverse() refuses with "Custom
 * EEG reference is not allowed for inverse modeling" instead.
 *
 * @param[in] info   Measurement info, e.g. picked to the channels of an inverse operator.
 *
 * @return Whether the projector is missing.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT bool needs_eeg_average_ref_proj(const mne::Info& info);

//=============================================================================================================
/**
 * @brief Add reference channel(s) back as zero-filled rows.
 *
 * When EEG data was recorded with a physical reference electrode, that channel
 * is implicit (all zeros after re-referencing). This function adds it back explicitly
 * so it can participate in average re-referencing or source localization.
 *
 * @param[in,out] data      Data matrix. Rows are added at the end.
 * @param[in,out] info      Measurement info. New EEG channels are appended.
 * @param[in]     chNames   Names of the reference channel(s) to add.
 */
DSPSHARED_EXPORT void add_reference_channels(Eigen::MatrixXd& data,
                                             mne::Info& info,
                                             const mne::StringList& chNames);

//=============================================================================================================
/**
 * @brief Create bipolar derivations from EEG channels.
 *
 * Creates new bipolar channels by subtracting cathode from anode for each pair.
 * The original channels are replaced with the bipolar derivations.
 *
 * @param[in,out] data      Data matrix. Replaced with bipolar derivation rows.
 * @param[in,out] info      Measurement info. Updated with new bipolar channel info.
 * @param[in]     anodes    List of anode channel names.
 * @param[in]     cathodes  List of cathode channel names (same length as anodes).
 * @param[in]     dropOriginals  If true, remove the original anode/cathode channels
 *                               from the output (default: true).
 */
DSPSHARED_EXPORT void set_bipolar_reference(Eigen::MatrixXd& data,
                                            mne::Info& info,
                                            const mne::StringList& anodes,
                                            const mne::StringList& cathodes,
                                            bool dropOriginals = true);

} // namespace mne

#endif // EEG_REFERENCE_H
