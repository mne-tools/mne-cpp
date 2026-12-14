//=============================================================================================================
/**
 * SPDX-License-Identifier: BSD-3-Clause
 * Copyright (c) 2026 MNE-CPP Authors
 *
 * @file     projection_reconstruction.h
 * @author   Christoph Dinh <christoph.dinh@mne-cpp.org>
 * @since    3.0.0
 * @date     December 2026
 * @brief    SSP projectors applied and the projected signal reconstructed in sensor space, as reconstruct_proj.
 *
 * Adapted from the reconstruct_proj of mne/_fiff/proj.py and _map_meg_or_eeg_channels of
 * mne/forward/_field_interpolation.py of MNE-Python (BSD-3-Clause).
 */

#ifndef DSP_PROJECTION_RECONSTRUCTION_H
#define DSP_PROJECTION_RECONSTRUCTION_H

//=============================================================================================================
// INCLUDES
//=============================================================================================================

#include "dsp_global.h"
#include <mne/base/error.h>
#include <mne/core/projection.h>

//=============================================================================================================
// EIGEN INCLUDES
//=============================================================================================================

#include <Eigen/Core>

//=============================================================================================================
// STL INCLUDES
//=============================================================================================================

#include <map>
#include <optional>
#include <string>
#include <vector>

//=============================================================================================================
// FORWARD DECLARATIONS
//=============================================================================================================

namespace mne
{
class Epochs;
class Evoked;
class Forward;
class Info;
} // namespace mne

//=============================================================================================================
// DEFINE NAMESPACE mne
//=============================================================================================================

namespace mne
{

//=============================================================================================================
/**
 * The rank of the field covariance through which reconstruct_proj() with a forward solution inverts, as the rank of
 * mne.Evoked.reconstruct_proj(forward=...): by default estimated for every channel type (MEG, or magnetometers and
 * gradiometers when only one of them is there, and EEG) from the singular values of its projected and scaled field
 * covariance (rank=None); with @ref from_info the channels of the type less the projectors that apply to them
 * (rank="info"); @ref ranks sets the rank of a type ("meg", "mag", "grad", "eeg"), the others as before (a dict).
 * rank="full" does not exist: the covariance has lost rank by the projection.
 *
 * @snippet ex_dsp_maxwell/main.cpp reconstruct_proj_forward_usage
 *
 * @since 3.0.0
 */
struct DSPSHARED_EXPORT ReconstructionRank
{
    bool from_info = false;           /**< The rank of the info, as rank="info". */
    int sss_rank = -1;                /**< With from_info: the MEG rank of Maxwell-filtered data, the SSS components kept ((in order + 1)² - 1 less those left out, as _get_rank_sss); -1 for the MEG channels. */
    std::map<std::string, int> ranks; /**< The rank of a channel type ("meg", "mag", "grad" or "eeg"). */
};

//=============================================================================================================
/**
 * Applies SSP projectors and reconstructs the projected signal in sensor space, as mne.io.Raw.reconstruct_proj,
 * mne.Epochs.reconstruct_proj and mne.Evoked.reconstruct_proj (geometry-based, forward=None; the overloads with a
 * Forward use a forward solution instead): @p projs, or all
 * projectors of @p info when there are none, are applied to the data and marked active; then the good MEG channels
 * and the good EEG channels each are mapped onto themselves through the field of a sphere about @p origin
 * (FieldMap::computeSensorMapping()), which restores the part of the field that the projectors removed but a
 * spherical head can produce. A channel kind none of @p projs applies to is left alone; EEG data with an average
 * reference keep it. The bad channels are projected but not reconstructed.
 *
 * For raw data, pass the data read without projectors (Raw::read_raw_segment() before
 * Raw::activate_projections()) and Raw::info.
 *
 * MNE-Python 1.13.2 has no working Raw and Epochs variant: mne.io.Raw.reconstruct_proj and
 * mne.Epochs.reconstruct_proj raise AttributeError after they have applied the projectors (they write to
 * self.data, which only Evoked has). This one computes for raw data and every epoch what
 * mne.Evoked.reconstruct_proj computes for the same data and info.
 *
 * @param[in, out] info     The measurement info (positions of the channels, bads, dev_head_t, digitization); its
 *                          projectors applied are marked active.
 * @param[in, out] data     The recording, one row per channel of @p info.
 * @param[in]      projs    The projectors to apply, each one of @p info; none for all of them.
 * @param[in]      fast     Whether the Legendre series has 50 terms (mode "fast") rather than 100 ("accurate").
 * @param[in]      origin   The origin of the sphere in the head frame (m); none for "auto", the sphere fitted to
 *                          the head shape (fit_sphere_to_headshape()).
 *
 * @return The channels reconstructed, or why none (rows that are not the channels, a projector that is not one of
 *         @p info, no origin from the head shape, coils without definitions).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<std::vector<std::string>> reconstruct_proj(Info& info,
                                                                     Eigen::MatrixXd& data,
                                                                     const std::optional<std::vector<Projection>>& projs = std::nullopt,
                                                                     bool fast = false,
                                                                     const std::optional<Eigen::Vector3d>& origin = std::nullopt);

//=============================================================================================================
/**
 * reconstruct_proj() of evoked data, as mne.Evoked.reconstruct_proj.
 *
 * @param[in, out] evoked   The evoked data and their info.
 * @param[in]      projs    The projectors to apply, each one of the info; none for all of them.
 * @param[in]      fast     Whether the Legendre series has 50 terms (mode "fast") rather than 100 ("accurate").
 * @param[in]      origin   The origin of the sphere in the head frame (m); none for the sphere fitted to the head shape.
 *
 * @return The channels reconstructed, or why none.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<std::vector<std::string>> reconstruct_proj(Evoked& evoked,
                                                                     const std::optional<std::vector<Projection>>& projs = std::nullopt,
                                                                     bool fast = false,
                                                                     const std::optional<Eigen::Vector3d>& origin = std::nullopt);

//=============================================================================================================
/**
 * reconstruct_proj() of every epoch with one mapping, as mne.Epochs.reconstruct_proj.
 *
 * @param[in, out] epochs   The epochs, one row per channel of @p info.
 * @param[in, out] info     The measurement info of the epochs.
 * @param[in]      projs    The projectors to apply, each one of @p info; none for all of them.
 * @param[in]      fast     Whether the Legendre series has 50 terms (mode "fast") rather than 100 ("accurate").
 * @param[in]      origin   The origin of the sphere in the head frame (m); none for the sphere fitted to the head shape.
 *
 * @return The channels reconstructed, or why none.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<std::vector<std::string>> reconstruct_proj(Epochs& epochs,
                                                                     Info& info,
                                                                     const std::optional<std::vector<Projection>>& projs = std::nullopt,
                                                                     bool fast = false,
                                                                     const std::optional<Eigen::Vector3d>& origin = std::nullopt);

//=============================================================================================================
/**
 * reconstruct_proj() through a forward solution rather than the field of a sphere, as
 * reconstruct_proj(forward=forward, rank=rank) of MNE-Python: for the good MEG and the good EEG channels each, the
 * field covariance L Lᵀ of their rows L of @p forward (FieldMap::computeFieldCovarianceMapping()), inverted through
 * @p rank singular values.
 *
 * @param[in, out] info      The measurement info; its projectors applied are marked active.
 * @param[in, out] data      The recording, one row per channel of @p info.
 * @param[in]      forward   The forward solution; it holds every good MEG and EEG channel (names compared as
 *                           same_channel() does).
 * @param[in]      projs     The projectors to apply, each one of @p info; none for all of them.
 * @param[in]      rank      The rank of the field covariance.
 *
 * @return The channels reconstructed, or why none (also a channel the forward solution lacks, a rank above the
 *         channels of its type).
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<std::vector<std::string>> reconstruct_proj(Info& info,
                                                                     Eigen::MatrixXd& data,
                                                                     const Forward& forward,
                                                                     const std::optional<std::vector<Projection>>& projs = std::nullopt,
                                                                     const ReconstructionRank& rank = {});

//=============================================================================================================
/**
 * reconstruct_proj() of evoked data through a forward solution, as mne.Evoked.reconstruct_proj(forward=...).
 *
 * @param[in, out] evoked    The evoked data and their info.
 * @param[in]      forward   The forward solution.
 * @param[in]      projs     The projectors to apply, each one of the info; none for all of them.
 * @param[in]      rank      The rank of the field covariance.
 *
 * @return The channels reconstructed, or why none.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<std::vector<std::string>> reconstruct_proj(Evoked& evoked,
                                                                     const Forward& forward,
                                                                     const std::optional<std::vector<Projection>>& projs = std::nullopt,
                                                                     const ReconstructionRank& rank = {});

//=============================================================================================================
/**
 * reconstruct_proj() of every epoch through a forward solution, as mne.Epochs.reconstruct_proj(forward=...).
 *
 * @param[in, out] epochs    The epochs, one row per channel of @p info.
 * @param[in, out] info      The measurement info of the epochs.
 * @param[in]      forward   The forward solution.
 * @param[in]      projs     The projectors to apply, each one of @p info; none for all of them.
 * @param[in]      rank      The rank of the field covariance.
 *
 * @return The channels reconstructed, or why none.
 *
 * @since 3.0.0
 */
DSPSHARED_EXPORT Expected<std::vector<std::string>> reconstruct_proj(Epochs& epochs,
                                                                     Info& info,
                                                                     const Forward& forward,
                                                                     const std::optional<std::vector<Projection>>& projs = std::nullopt,
                                                                     const ReconstructionRank& rank = {});

} // namespace mne

#endif // DSP_PROJECTION_RECONSTRUCTION_H
